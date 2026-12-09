--TEST--
vio_submit_packed instanced records (matrices from the blob incl. first_instance, instances from a storage buffer) render byte-identically to vio_draw_instanced / vio_draw_instanced_from_buffer
--EXTENSIONS--
vio
--FILE--
<?php
/* Op 1: instance matrices in the blob, a run of them (first_instance skips into it).
 * Op 2: instances read from a storage buffer by the vertex shader (VIO_FEATURE_VERTEX_STORAGE).
 * Each list is drawn once by the one-by-one calls and once packed; the readbacks must match
 * byte for byte, and must show something (a blank frame would match too). */
$W = 48; $H = 32;
/* u_use_instancing lives in the vertex stage and moves the picture: Vulkan (v2.50.2) draws nothing
 * from vio_draw_instanced when the fragment stage has a second uniform next to u_tint. */
$VS_INST = "#version 450\nlayout(location=0) in vec2 aPos;\nlayout(location=3) in mat4 aModel;\nuniform vec2 u_shift;\nuniform int u_use_instancing;\n"
         . "void main(){ gl_Position = aModel * vec4(aPos, 0.0, 1.0) + vec4(u_shift + vec2(float(u_use_instancing) * 0.04, 0.0), 0.0, 0.0); }";
$VS_BUF  = "#version 450\nlayout(location=0) in vec2 aPos;\nlayout(std430, binding=0) readonly buffer Instances { mat4 models[]; };\nuniform vec2 u_shift;\nuniform int u_use_instancing;\n"
         . "void main(){ gl_Position = models[gl_InstanceIndex] * vec4(aPos, 0.0, 1.0) + vec4(u_shift + vec2(float(u_use_instancing) * 0.04, 0.0), 0.0, 0.0); }";
$VS_PLAIN = "#version 450\nlayout(location=0) in vec2 aPos;\nuniform mat4 u_model;\nuniform vec2 u_shift;\nuniform int u_use_instancing;\n"
          . "void main(){ gl_Position = u_model * vec4(aPos * 0.1, 0.0, 1.0) + vec4(u_shift + vec2(float(u_use_instancing) * 0.04, 0.0), 0.0, 0.0); }";
$FS = "#version 450\nlayout(location=0) out vec4 o;\nuniform vec4 u_tint;\nvoid main(){ o = u_tint; }";

const NONE16 = 0xFFFF;
const NONE32 = 0xFFFFFFFF;
function rec(array $r): string {
    return pack('CCvvvvvVVVVVgggx12', $r['op'] ?? 0, $r['flags'] ?? 0, $r['mesh'] ?? 0, $r['pipe'] ?? NONE16, $r['us'] ?? NONE16,
        $r['ts'] ?? NONE16, $r['ib'] ?? NONE16, $r['xf'] ?? NONE32, $r['prev'] ?? NONE32, $r['first'] ?? 0, $r['count'] ?? 0,
        $r['data'] ?? 0, 0.0, 0.0, 0.0);
}
function packed_list(array $recs, array $blob): string {
    $b = pack('g*', ...$blob);
    return pack('VvvVV', 0x314B5056, 1, 0, count($recs), strlen($b)) . implode('', array_map('rec', $recs)) . $b;
}
function mat(float $s, float $tx, float $ty): array {
    return [$s, 0.0, 0.0, 0.0,  0.0, $s, 0.0, 0.0,  0.0, 0.0, 1.0, 0.0,  $tx, $ty, 0.0, 1.0];
}
/* Pixels that differ from the (cleared) corner pixel. */
function lit(string $px): int { $n = 0; $bg = substr($px, 0, 4); for ($i = 0; $i < strlen($px); $i += 4) if (substr($px, $i, 4) !== $bg) $n++; return $n; }

function compare(string $label, string $a, string $b, int $W): ?string {
    if ($a === $b) return null;
    $first = 0;
    for ($i = 0; $i < strlen($a); $i++) if ($a[$i] !== $b[$i]) { $first = intdiv($i, 4); break; }
    return sprintf("%s: first differing pixel (%d,%d): single %s, packed %s", $label, $first % $W, intdiv($first, $W),
        bin2hex(substr($a, $first * 4, 4)), bin2hex(substr($b, $first * 4, 4)));
}

function run_backend(string $name): string {
    global $W, $H, $VS_INST, $VS_BUF, $VS_PLAIN, $FS;
    $ctx = @vio_create($name, ['width' => $W, 'height' => $H, 'headless' => true, 'vsync' => false]);
    if ($ctx && vio_backend_name($ctx) !== $name) { vio_destroy($ctx); $ctx = null; }
    if (!$ctx) return "skip (unavailable)";
    if (!vio_supports_feature($ctx, VIO_FEATURE_3D_PIPELINE) || !vio_supports_feature($ctx, VIO_FEATURE_INSTANCED_DRAW)) {
        vio_destroy($ctx);
        return "skip (no instanced 3D pipeline)";
    }
    $quad = vio_mesh($ctx, ['vertices' => [-1,-1, 1,-1, 1,1, -1,1], 'indices' => [0,1,2, 0,2,3], 'layout' => [VIO_FLOAT2]]);
    $base = ['depth_test' => false, 'cull_mode' => VIO_CULL_NONE];
    $mk = function (string $vs) use ($ctx, $base, $FS) {
        return vio_pipeline($ctx, ['shader' => vio_shader($ctx, ['vertex' => $vs, 'fragment' => $FS])] + $base);
    };
    $pInst = $mk($VS_INST);
    $pPlain = $mk($VS_PLAIN);
    $out = [];

    /* ---- op 1: blob matrices ---- */
    $blob = [];
    for ($k = 0; $k < 5; $k++) array_push($blob, ...mat(0.1, -0.7 + 0.35 * $k, 0.5));      // 5 instances at 0..79
    array_push($blob, ...mat(1.0, 0.0, -0.5), ...[1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0]);   // xform at 80
    $sets = [['u_tint' => [0.1, 0.5, 0.2, 1.0], 'u_shift' => [0.0, 0.0]], ['u_shift' => [0.0, -0.3]], ['u_tint' => [0.8, 0.8, 0.1, 1.0], 'u_shift' => [0.0, 0.0]]];
    $usets = array_map(fn($s) => vio_uniform_set($ctx, $s), $sets);
    $recs = [
        ['op' => 1, 'pipe' => 0, 'us' => 0, 'flags' => 2, 'first' => 0, 'count' => 3, 'data' => 0],
        ['op' => 1, 'us' => 1, 'flags' => 2, 'first' => 2, 'count' => 2, 'data' => 0],
        ['op' => 0, 'pipe' => 1, 'us' => 2, 'flags' => 0, 'xf' => 80],
        ['op' => 1, 'pipe' => 0, 'flags' => 2 | 16, 'first' => 4, 'count' => 1, 'data' => 0],
    ];
    $tables = ['meshes' => [$quad], 'pipelines' => [$pInst, $pPlain], 'uniform_sets' => $usets];
    $list = packed_list($recs, $blob);
    $slice = fn(int $first, int $count, int $data) => pack('g*', ...array_slice($blob, $data + $first * 16, $count * 16));
    $pipes = [$pInst, $pPlain];

    $frame1 = function (bool $packed) use ($ctx, $list, $tables, $recs, $quad, $pipes, $sets, $blob, $slice): string {
        vio_clear($ctx, 0.1, 0.1, 0.1, 1.0);
        vio_begin($ctx);
        if ($packed) {
            if (vio_submit_packed($ctx, $list, $tables) !== count($recs)) throw new RuntimeException('count');
        } else {
            foreach ($recs as $r) {
                if (isset($r['pipe'])) vio_bind_pipeline($ctx, $pipes[$r['pipe']]);
                if (isset($r['us'])) vio_set_uniforms($ctx, $sets[$r['us']]);
                vio_set_uniform($ctx, 'u_use_instancing', ($r['flags'] & 2) ? 1 : 0);
                if ($r['op'] === 0) {
                    vio_set_uniform($ctx, 'u_model', array_slice($blob, $r['xf'], 16));
                    vio_draw($ctx, $quad);
                } else {
                    vio_draw_instanced($ctx, $quad, $slice($r['first'], $r['count'], $r['data']), $r['count']);
                }
            }
        }
        vio_end($ctx);
        return vio_read_pixels($ctx);
    };
    $single = $frame1(false);
    $packed = $frame1(true);
    if ($e = compare('op 1', $single, $packed, $W)) $out[] = $e;
    if ($frame1(true) !== $packed) $out[] = "op 1: second packed frame differs";
    /* 3 + 2 + 1 instances + one plain quad: far more lit pixels than a single instance. */
    if (lit($packed) < 5 * 12) $out[] = "op 1: picture too empty (" . lit($packed) . " px)";
    /* first_instance matters: the same list with first_instance 0 on record 1 differs. */
    $recs2 = $recs; $recs2[1]['first'] = 0;
    vio_clear($ctx, 0.1, 0.1, 0.1, 1.0);
    vio_begin($ctx);
    vio_submit_packed($ctx, packed_list($recs2, $blob), $tables);
    vio_end($ctx);
    if (vio_read_pixels($ctx) === $packed) $out[] = "op 1: first_instance has no effect";

    /* ---- op 2: storage buffer ---- */
    if (vio_supports_feature($ctx, VIO_FEATURE_VERTEX_STORAGE)) {
        $pBuf = $mk($VS_BUF);
        $m = [];
        for ($k = 0; $k < 4; $k++) array_push($m, ...mat(0.1, -0.5 + 0.33 * $k, 0.1));
        $buf = vio_storage_buffer($ctx, ['data' => pack('g*', ...$m), 'stride' => 4]);
        $recs3 = [
            ['op' => 2, 'pipe' => 0, 'us' => 0, 'flags' => 2, 'ib' => 0, 'count' => 4],
            ['op' => 2, 'us' => 1, 'flags' => 2, 'ib' => 0, 'count' => 2],
        ];
        $tables3 = ['meshes' => [$quad], 'pipelines' => [$pBuf], 'uniform_sets' => $usets, 'instance_buffers' => [$buf]];
        $list3 = packed_list($recs3, []);
        $frame2 = function (bool $packed) use ($ctx, $list3, $tables3, $recs3, $quad, $pBuf, $sets, $buf): string {
            vio_clear($ctx, 0.1, 0.1, 0.1, 1.0);
            vio_begin($ctx);
            if ($packed) {
                if (vio_submit_packed($ctx, $list3, $tables3) !== count($recs3)) throw new RuntimeException('count 3');
            } else {
                vio_bind_pipeline($ctx, $pBuf);
                foreach ($recs3 as $r) {
                    vio_set_uniforms($ctx, $sets[$r['us']]);
                    vio_set_uniform($ctx, 'u_use_instancing', 1);
                    vio_bind_storage_buffer($ctx, $buf, 0, VIO_COMPUTE_READ);
                    vio_draw_instanced_from_buffer($ctx, $quad, $r['count']);
                }
            }
            vio_end($ctx);
            return vio_read_pixels($ctx);
        };
        $s2 = $frame2(false);
        $p2 = $frame2(true);
        if ($e = compare('op 2', $s2, $p2, $W)) $out[] = $e;
        if (lit($p2) < 4 * 12) $out[] = "op 2: picture too empty (" . lit($p2) . " px)";
    }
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
