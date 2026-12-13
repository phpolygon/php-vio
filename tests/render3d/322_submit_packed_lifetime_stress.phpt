--TEST--
vio_submit_packed keeps nothing alive after the call (tables, meshes, pipelines, textures, uniform sets and buffers can be freed mid-frame and the frame still renders), and a 1000-draw list matches the one-by-one calls
--EXTENSIONS--
vio
--FILE--
<?php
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
function lit(string $px): int { $n = 0; $bg = substr($px, 0, 4); for ($i = 0; $i < strlen($px); $i += 4) if (substr($px, $i, 4) !== $bg) $n++; return $n; }
function xf(float $s, float $tx, float $ty): array {
    return [$s, 0.0, 0.0, 0.0,  0.0, $s, 0.0, 0.0,  0.0, 0.0, 1.0, 0.0,  $tx, $ty, 0.0, 1.0,  1.0, 0.0, 0.0,  0.0, 1.0, 0.0,  0.0, 0.0, 1.0];
}

$VS = "#version 450\nlayout(location=0) in vec2 aPos;\nlayout(location=0) out vec2 uv;\nuniform mat4 u_model;\n"
    . "void main(){ uv = aPos * 0.5 + 0.5; gl_Position = u_model * vec4(aPos, 0.0, 1.0); }";
$FS_FLAT = "#version 450\nlayout(location=0) in vec2 uv;\nlayout(location=0) out vec4 o;\nuniform vec4 u_tint;\nvoid main(){ o = u_tint; }";
$FS_TEX  = "#version 450\nlayout(location=0) in vec2 uv;\nlayout(location=0) out vec4 o;\nuniform vec4 u_tint;\nuniform sampler2D u_tex;\nvoid main(){ o = texture(u_tex, uv) * u_tint; }";

function scene($ctx, string $VS, string $FS_FLAT, string $FS_TEX): array {
    $quad = vio_mesh($ctx, ['vertices' => [-1,-1, 1,-1, 1,1, -1,1], 'indices' => [0,1,2, 0,2,3], 'layout' => [VIO_FLOAT2]]);
    $base = ['depth_test' => false, 'cull_mode' => VIO_CULL_NONE];
    $flat = vio_pipeline($ctx, ['shader' => vio_shader($ctx, ['vertex' => $VS, 'fragment' => $FS_FLAT])] + $base);
    $tex  = vio_pipeline($ctx, ['shader' => vio_shader($ctx, ['vertex' => $VS, 'fragment' => $FS_TEX])] + $base);
    $texs = [];
    for ($k = 0; $k < 4; $k++) {
        $c = [[255, 0, 0], [0, 255, 0], [0, 0, 255], [255, 255, 0]][$k];
        $texs[] = vio_texture($ctx, ['data' => str_repeat(chr($c[0]) . chr($c[1]) . chr($c[2]) . "\xFF", 4), 'width' => 2, 'height' => 2, 'filter' => VIO_FILTER_NEAREST]);
    }
    $sets = [];
    for ($k = 0; $k < 8; $k++) $sets[] = ['u_tint' => [0.2 + 0.1 * $k, 1.0 - 0.1 * $k, 0.3, 1.0], 'u_tex' => 0];
    return [$quad, $flat, $tex, $texs, $sets];
}

function run_backend(string $name): string {
    global $VS, $FS_FLAT, $FS_TEX;
    $W = 64; $H = 64;
    $ctx = @vio_create($name, ['width' => $W, 'height' => $H, 'headless' => true, 'vsync' => false]);
    if ($ctx && vio_backend_name($ctx) !== $name) { vio_destroy($ctx); $ctx = null; }
    if (!$ctx) return "skip (unavailable)";
    if (!vio_supports_feature($ctx, VIO_FEATURE_3D_PIPELINE)) { vio_destroy($ctx); return "skip (no 3D pipeline)"; }
    $out = [];
    [$quad, $flat, $tex, $texs, $sets] = scene($ctx, $VS, $FS_FLAT, $FS_TEX);

    /* 1000 draws on a 40 x 25 grid of small quads; pipeline switches every 50, texture sets and uniform sets cycle. */
    $N = 1000;
    $blob = [];
    $recs = [];
    for ($i = 0; $i < $N; $i++) {
        array_push($blob, ...xf(0.02, -0.95 + 0.0475 * ($i % 40), -0.95 + 0.075 * intdiv($i, 40)));
        $r = ['xf' => 25 * $i, 'us' => $i % 8];
        if ($i % 50 === 0) $r['pipe'] = intdiv($i, 50) % 2;
        if ($i % 7 === 0) $r['ts'] = $i % 4;
        $recs[] = $r;
    }
    $list = packed_list($recs, $blob);
    $uniformSets = array_map(fn($s) => vio_uniform_set($ctx, $s), $sets);
    $tables = ['meshes' => [$quad], 'pipelines' => [$flat, $tex], 'uniform_sets' => $uniformSets, 'texture_sets' => array_map(fn($t) => [0 => $t], $texs)];

    $frame = function (bool $packed) use ($ctx, $list, $tables, $recs, $blob, $quad, $flat, $tex, $texs, $sets): string {
        vio_clear($ctx, 0.1, 0.1, 0.1, 1.0);
        vio_begin($ctx);
        vio_bind_pipeline($ctx, $flat);       // both paths start from the same bound pipeline (record 0 binds $flat again)
        if ($packed) {
            if (vio_submit_packed($ctx, $list, $tables) !== count($recs)) throw new RuntimeException('count');
        } else {
            $pipes = [$flat, $tex];
            foreach ($recs as $r) {
                if (isset($r['pipe'])) vio_bind_pipeline($ctx, $pipes[$r['pipe']]);
                if (isset($r['ts'])) vio_bind_texture($ctx, $texs[$r['ts']], 0);
                vio_set_uniforms($ctx, $sets[$r['us']]);
                vio_set_uniform($ctx, 'u_model', array_slice($blob, $r['xf'], 16));
                vio_draw($ctx, $quad);
            }
        }
        vio_end($ctx);
        return vio_read_pixels($ctx);
    };
    $single = $frame(false);
    $packed = $frame(true);
    if ($single !== $packed) {
        $first = 0;
        for ($i = 0; $i < strlen($single); $i++) if ($single[$i] !== $packed[$i]) { $first = intdiv($i, 4); break; }
        $out[] = sprintf("1000 draws: first differing pixel (%d,%d)", $first % $W, intdiv($first, $W));
    }
    if (lit($packed) < 300) $out[] = "1000 draws: only " . lit($packed) . " lit pixels";
    for ($k = 0; $k < 20; $k++) if ($frame(true) !== $packed) { $out[] = "1000 draws: repeated frame $k differs"; break; }

    /* Lifetime: free everything the call used while the frame is still open, then finish it. The
     * packed draws are already recorded; the picture must equal the reference. */
    $wm = WeakReference::create($quad);
    $wp = WeakReference::create($flat);
    $wt = WeakReference::create($texs[0]);
    $ws = WeakReference::create($uniformSets[0]);
    vio_clear($ctx, 0.1, 0.1, 0.1, 1.0);
    vio_begin($ctx);
    vio_bind_texture($ctx, $texs[3], 0);
    vio_submit_packed($ctx, $list, $tables);
    unset($tables, $uniformSets, $quad, $flat, $tex, $texs, $frame);
    gc_collect_cycles();
    vio_end($ctx);
    $after = vio_read_pixels($ctx);
    if ($after !== $packed) $out[] = "frame after freeing the objects differs from the reference";
    foreach (['mesh' => $wm, 'pipeline' => $wp, 'texture' => $wt, 'uniform set' => $ws] as $label => $w) {
        if ($w->get() !== null) $out[] = "$label still alive after unset (the call kept a reference)";
    }

    /* The storage buffer of an op 2 record is freed mid-frame too. */
    if (vio_supports_feature($ctx, VIO_FEATURE_VERTEX_STORAGE)) {
        $vsb = "#version 450\nlayout(location=0) in vec2 aPos;\nlayout(std430, binding=0) readonly buffer Instances { mat4 models[]; };\n"
             . "void main(){ gl_Position = models[gl_InstanceIndex] * vec4(aPos, 0.0, 1.0); }";
        $q = vio_mesh($ctx, ['vertices' => [-1,-1, 1,-1, 1,1, -1,1], 'indices' => [0,1,2, 0,2,3], 'layout' => [VIO_FLOAT2]]);
        $p = vio_pipeline($ctx, ['shader' => vio_shader($ctx, ['vertex' => $vsb, 'fragment' => "#version 450\nlayout(location=0) out vec4 o;\nuniform vec4 u_tint;\nvoid main(){ o = u_tint; }"]), 'depth_test' => false, 'cull_mode' => VIO_CULL_NONE]);
        $m = [];
        for ($k = 0; $k < 3; $k++) array_push($m, ...array_slice(xf(0.15, -0.6 + 0.6 * $k, 0.0), 0, 16));
        $buf = vio_storage_buffer($ctx, ['data' => pack('g*', ...$m), 'stride' => 4]);
        $us = vio_uniform_set($ctx, ['u_tint' => [1.0, 1.0, 0.0, 1.0]]);
        $l = packed_list([['op' => 2, 'count' => 3, 'ib' => 0, 'pipe' => 0, 'us' => 0]], []);
        $t = ['meshes' => [$q], 'pipelines' => [$p], 'uniform_sets' => [$us], 'instance_buffers' => [$buf]];
        $draw = function (bool $free) use ($ctx, $l, &$t, &$q, &$p, &$buf, &$us): string {
            vio_clear($ctx, 0.1, 0.1, 0.1, 1.0);
            vio_begin($ctx);
            vio_submit_packed($ctx, $l, $t);
            if ($free) { $t = null; $buf = null; $q = null; $p = null; $us = null; gc_collect_cycles(); }
            vio_end($ctx);
            return vio_read_pixels($ctx);
        };
        $ref = $draw(false);
        if (lit($ref) < 3 * 20) $out[] = "op 2 lifetime: reference picture too empty";
        $wb = WeakReference::create($buf);
        $freed = $draw(true);
        if ($freed !== $ref) $out[] = "op 2 lifetime: frame differs after freeing the buffer";
        if ($wb->get() !== null) $out[] = "op 2 lifetime: buffer still alive";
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
