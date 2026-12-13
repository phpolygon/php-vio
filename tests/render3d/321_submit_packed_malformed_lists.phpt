--TEST--
vio_submit_packed / vio_uniform_set reject malformed input with ValueError before drawing anything: truncated or inconsistent lists, bad indices, overrunning offsets, bad tables, bad uniform values; outside a frame it warns and returns 0
--EXTENSIONS--
vio
--FILE--
<?php
$W = 32; $H = 32;
const NONE16 = 0xFFFF;
const NONE32 = 0xFFFFFFFF;
function rec(array $r): string {
    return pack('CCvvvvvVVVVVgggx12', $r['op'] ?? 0, $r['flags'] ?? 0, $r['mesh'] ?? 0, $r['pipe'] ?? NONE16, $r['us'] ?? NONE16,
        $r['ts'] ?? NONE16, $r['ib'] ?? NONE16, $r['xf'] ?? NONE32, $r['prev'] ?? NONE32, $r['first'] ?? 0, $r['count'] ?? 0,
        $r['data'] ?? 0, 0.0, 0.0, 0.0);
}
function packed_list(array $recs, array $blob, array $hdr = []): string {
    $b = pack('g*', ...$blob);
    return pack('VvvVV', $hdr['magic'] ?? 0x314B5056, $hdr['version'] ?? 1, $hdr['flags'] ?? 0, $hdr['count'] ?? count($recs), $hdr['blob'] ?? strlen($b))
         . implode('', array_map('rec', $recs)) . $b;
}
function lit(string $px): int { $n = 0; $bg = substr($px, 0, 4); for ($i = 0; $i < strlen($px); $i += 4) if (substr($px, $i, 4) !== $bg) $n++; return $n; }

function run_backend(string $name): string {
    global $W, $H;
    $ctx = @vio_create($name, ['width' => $W, 'height' => $H, 'headless' => true, 'vsync' => false]);
    if ($ctx && vio_backend_name($ctx) !== $name) { vio_destroy($ctx); $ctx = null; }
    if (!$ctx) return "skip (unavailable)";
    if (!vio_supports_feature($ctx, VIO_FEATURE_3D_PIPELINE)) { vio_destroy($ctx); return "skip (no 3D pipeline)"; }

    $VS = "#version 450\nlayout(location=0) in vec2 aPos;\nuniform mat4 u_model;\nvoid main(){ gl_Position = u_model * vec4(aPos, 0.0, 1.0); }";
    $FS = "#version 450\nlayout(location=0) out vec4 o;\nuniform vec4 u_tint;\nvoid main(){ o = u_tint; }";
    $quad = vio_mesh($ctx, ['vertices' => [-1,-1, 1,-1, 1,1, -1,1], 'indices' => [0,1,2, 0,2,3], 'layout' => [VIO_FLOAT2]]);
    $pipe = vio_pipeline($ctx, ['shader' => vio_shader($ctx, ['vertex' => $VS, 'fragment' => $FS]), 'depth_test' => false, 'cull_mode' => VIO_CULL_NONE]);
    $tex = vio_texture($ctx, ['data' => str_repeat("\xFF\xFF\xFF\xFF", 4), 'width' => 2, 'height' => 2]);
    $uset = vio_uniform_set($ctx, ['u_tint' => [1.0, 0.0, 0.0, 1.0]]);
    $ubuf = vio_uniform_buffer($ctx, ['size' => 64, 'binding' => 0]);
    $tables = ['meshes' => [$quad], 'pipelines' => [$pipe], 'uniform_sets' => [$uset], 'texture_sets' => [[0 => $tex]]];
    $ident = [1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0];
    $blob = array_merge($ident, [1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0], $ident);   // xform at 0 (25), prev at 25 (16)
    $good = ['pipe' => 0, 'us' => 0, 'xf' => 0];
    $out = [];

    vio_clear($ctx, 0.1, 0.1, 0.1, 1.0);
    vio_begin($ctx);
    $check = function (string $label, string $list, ?array $t = null) use ($ctx, $tables, &$out) {
        try {
            vio_submit_packed($ctx, $list, $t ?? $tables);
            $out[] = "$label: no exception";
        } catch (ValueError $e) {
            if (strpos($e->getMessage(), 'vio_submit_packed()') !== 0) $out[] = "$label: unexpected message " . $e->getMessage();
        }
    };

    /* A valid list first: it draws and returns the record count. */
    if (vio_submit_packed($ctx, packed_list([$good], $blob), $tables) !== 1) $out[] = "valid list did not return 1";
    if (vio_submit_packed($ctx, packed_list([], []), []) !== 0) $out[] = "empty list did not return 0";
    $valid = packed_list([$good], $blob);

    /* Header / framing. */
    $check('empty string', '');
    $check('15 bytes', substr($valid, 0, 15));
    $check('bad magic', packed_list([$good], $blob, ['magic' => 0x314B5057]));
    $check('bad version', packed_list([$good], $blob, ['version' => 2]));
    $check('header flags', packed_list([$good], $blob, ['flags' => 1]));
    $check('count too big', packed_list([$good], $blob, ['count' => 2]));
    $check('count too small', packed_list([$good, $good], $blob, ['count' => 1]));
    $check('count 2^32-1', packed_list([$good], $blob, ['count' => 0xFFFFFFFF]));
    $check('blob 2^32-4 (overflow in 32 bit)', packed_list([$good], $blob, ['blob' => 0xFFFFFFFC]));
    $check('blob_len not a multiple of 4', substr(packed_list([$good], $blob, ['blob' => strlen(pack('g*', ...$blob)) - 2]), 0, -2));
    $check('truncated record', substr($valid, 0, 16 + 30));
    $check('truncated blob', substr($valid, 0, -4));
    $check('trailing byte', $valid . "\0");

    /* Records. */
    $check('mesh index', packed_list([['mesh' => 1] + $good], $blob));
    $check('pipeline index', packed_list([['pipe' => 1] + $good], $blob));
    $check('uniform set index', packed_list([['us' => 1] + $good], $blob));
    $check('texture set index', packed_list([['ts' => 1] + $good], $blob));
    $check('unknown op', packed_list([['op' => 3] + $good], $blob));
    $check('unknown flag', packed_list([['flags' => 32] + $good], $blob));
    $check('xform overruns the blob by one float', packed_list([['xf' => count($blob) - 24] + $good], $blob));
    $check('prev overruns the blob', packed_list([['prev' => count($blob) - 15, 'flags' => 4] + $good], $blob));
    $check('has_prev without prev_off', packed_list([['flags' => 4] + $good], $blob));
    $check('prev_off without has_prev', packed_list([['prev' => 25] + $good], $blob));
    $check('op 0 with an instance count', packed_list([['count' => 1] + $good], $blob));
    $check('op 1 count 0', packed_list([['op' => 1, 'count' => 0] + $good], $blob));
    $check('op 1 data overrun', packed_list([['op' => 1, 'count' => 3, 'data' => 0] + $good], $blob));
    $check('op 1 first_instance + count overrun', packed_list([['op' => 1, 'count' => 1, 'first' => 2, 'data' => 0] + $good], $blob));
    $check('op 1 data_off 2^32-1', packed_list([['op' => 1, 'count' => 1, 'data' => 0xFFFFFFFF] + $good], $blob));
    $check('op 2 without instance buffers', packed_list([['op' => 2, 'count' => 1, 'ib' => 0] + $good], $blob));
    $check('op 2 first_instance', packed_list([['op' => 2, 'count' => 1, 'first' => 1, 'ib' => 0] + $good], $blob), $tables + ['instance_buffers' => []]);
    $reserved = $valid;
    $reserved[16 + 50] = "\x01";
    $check('reserved bytes', $reserved);

    /* Nothing from the broken lists above may have reached the target except the valid one at the start;
     * a bad record after a good one must not draw the good one either. */
    $mid = packed_list([$good, ['mesh' => 9] + $good], $blob);
    vio_end($ctx);
    vio_clear($ctx, 0.1, 0.1, 0.1, 1.0);
    vio_begin($ctx);
    $check('bad record after a good one', $mid);
    vio_end($ctx);
    if (lit(vio_read_pixels($ctx)) !== 0) $out[] = "a rejected list drew something";
    vio_begin($ctx);

    /* Tables. */
    $check('meshes not a list', $valid, ['meshes' => [5 => $quad]] + $tables);
    $check('meshes entry wrong type', $valid, ['meshes' => ['x']] + $tables);
    $check('pipelines entry wrong type', $valid, ['pipelines' => [$quad]] + $tables);
    $check('uniform_sets entry wrong type', $valid, ['uniform_sets' => [$pipe]] + $tables);
    $check('texture_sets entry not an array', $valid, ['texture_sets' => [$tex]] + $tables);
    $check('texture set with a string key', $valid, ['texture_sets' => [['x' => $tex]]] + $tables);
    $check('texture set with a negative unit', $valid, ['texture_sets' => [[-1 => $tex]]] + $tables);
    $check('texture set with a non-texture', $valid, ['texture_sets' => [[0 => $quad]]] + $tables);
    $check('instance_buffers entry not a storage buffer', $valid, ['instance_buffers' => [$ubuf]] + $tables);
    $check('names not an array', $valid, ['names' => 'u_model'] + $tables);
    $check('names entry empty', $valid, ['names' => ['model' => '']] + $tables);
    $check('meshes not an array', $valid, ['meshes' => 3] + $tables);

    /* Outside a frame: a warning, 0, no exception. */
    vio_end($ctx);
    $warned = null;
    set_error_handler(function ($no, $str) use (&$warned) { $warned = $str; return true; });
    $r = vio_submit_packed($ctx, $valid, $tables);
    restore_error_handler();
    if ($r !== 0 || $warned === null || strpos($warned, 'vio_begin') === false) $out[] = "outside a frame: returned " . var_export($r, true) . ", warning " . var_export($warned, true);

    /* vio_uniform_set. */
    $bad = [
        'int key' => [0 => 1.0], 'empty name' => ['' => 1.0], 'string value' => ['u_a' => 'x'], 'bool value' => ['u_a' => true],
        'null value' => ['u_a' => null], 'array of strings' => ['u_a' => ['x']], 'empty array' => ['u_a' => []],
        'array of 17' => ['u_a' => array_fill(0, 17, 1.0)], 'nested mixed' => ['u_a' => [[1.0, 2.0], 3.0]],
        'nested with a string' => ['u_a' => [[1.0, 'x']]], 'object value' => ['u_a' => new stdClass],
    ];
    foreach ($bad as $label => $u) {
        try { vio_uniform_set($ctx, $u); $out[] = "uniform set $label: no exception"; }
        catch (ValueError $e) { if (strpos($e->getMessage(), 'vio_uniform_set()') !== 0) $out[] = "uniform set $label: message " . $e->getMessage(); }
    }
    $okSets = [[], ['u_a' => 1], ['u_a' => 1.5], ['u_a' => [1, 2.5, 3]], ['u_a' => array_fill(0, 16, 0.5)], ['u_a' => [[1.0, 0.0, 0.0], [0.0, 1.0, 0.0], [0.0, 0.0, 1.0]]]];
    foreach ($okSets as $i => $u) {
        $s = vio_uniform_set($ctx, $u);
        if (!($s instanceof VioUniformSet)) $out[] = "uniform set #$i did not build";
    }
    try { $x = clone vio_uniform_set($ctx, []); $out[] = "uniform set is cloneable"; } catch (Error $e) { }

    vio_destroy($ctx);
    return $out ? "FAIL\n  " . implode("\n  ", $out) : "OK";
}

foreach (['opengl', 'd3d11', 'd3d12', 'vulkan', 'metal'] as $b) echo "$b: ", run_backend($b), "\n";
echo "DONE\n";
?>
--EXPECTF--
opengl: %r(OK|skip \(.*\))%r
d3d11: %r(OK|skip \(.*\))%r
d3d12: %r(OK|skip \(.*\))%r
vulkan: %r(OK|skip \(.*\))%r
metal: %r(OK|skip \(.*\))%r
DONE
