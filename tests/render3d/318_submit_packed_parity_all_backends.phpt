--TEST--
vio_submit_packed renders byte-identically to the same draws issued one by one: pipeline switches, a texture set per record, sticky uniform-set deltas, managed per-draw uniforms (model, normal matrix, previous model, flags, params), invalidate_sticky, a texture unit bound before the call
--EXTENSIONS--
vio
--FILE--
<?php
/* Six quads in a 3x2 grid, drawn once with vio_bind_pipeline / vio_bind_texture /
 * vio_set_uniforms / vio_set_uniform / vio_draw and once with one vio_submit_packed call.
 * Both frames are read back and must match byte for byte. Every managed uniform has to
 * reach the picture: the same list with that uniform's name switched off ('names' => null)
 * must differ from the full one, otherwise "identical" would prove nothing. */
$W = 48; $H = 32;
$VS = "#version 450\nlayout(location=0) in vec2 aPos;\nlayout(location=0) out vec2 uv;\nlayout(location=1) out vec3 vn;\nlayout(location=2) out vec2 vprev;\n"
    . "uniform mat4 u_model;\nuniform mat3 u_normal_matrix;\nuniform mat4 u_prev_model;\nuniform int u_has_prev;\n"
    . "void main(){ uv = aPos * 0.5 + 0.5; vn = u_normal_matrix * vec3(0.0, 0.0, 1.0);\n"
    . "  vprev = u_has_prev != 0 ? (u_prev_model * vec4(0.0, 0.0, 0.0, 1.0)).xy : vec2(0.0);\n"
    . "  gl_Position = u_model * vec4(aPos * 0.3, 0.0, 1.0); }";
$FS_COMMON = "layout(location=0) in vec2 uv;\nlayout(location=1) in vec3 vn;\nlayout(location=2) in vec2 vprev;\nlayout(location=0) out vec4 o;\n"
    . "uniform vec4 u_tint;\nuniform float u_bias;\nuniform int u_gbuffer_write;\nuniform int u_use_instancing;\nuniform vec3 u_draw_params;\n";
$FS_MIX = "  o.rgb += vec3(vn.x * 0.4, vprev.x * 0.3 + float(u_gbuffer_write) * 0.15, u_draw_params.x * 0.25 + u_bias + float(u_use_instancing) * 0.1);\n  o.a = 1.0;\n";
$FS_FLAT = "#version 450\n" . $FS_COMMON . "void main(){ o = u_tint;\n" . $FS_MIX . "}";
$FS_TEX  = "#version 450\n" . $FS_COMMON . "uniform sampler2D u_tex;\nvoid main(){ o = texture(u_tex, uv) * u_tint;\n" . $FS_MIX . "}";

function checker(array $a, array $b): string {
    $px = '';
    for ($y = 0; $y < 4; $y++) for ($x = 0; $x < 4; $x++) {
        $c = (($x + $y) & 1) ? $a : $b;
        $px .= chr($c[0]) . chr($c[1]) . chr($c[2]) . chr(255);
    }
    return $px;
}

const NONE16 = 0xFFFF;
const NONE32 = 0xFFFFFFFF;
function rec(array $r): string {
    $p = $r['params'] ?? [0.0, 0.0, 0.0];
    return pack('CCvvvvvVVVVVgggx12', $r['op'] ?? 0, $r['flags'] ?? 0, $r['mesh'] ?? 0, $r['pipe'] ?? NONE16, $r['us'] ?? NONE16,
        $r['ts'] ?? NONE16, $r['ib'] ?? NONE16, $r['xf'] ?? NONE32, $r['prev'] ?? NONE32, $r['first'] ?? 0, $r['count'] ?? 0,
        $r['data'] ?? 0, $p[0], $p[1], $p[2]);
}
function packed_list(array $recs, array $blob): string {
    $b = pack('g*', ...$blob);
    return pack('VvvVV', 0x314B5056, 1, 0, count($recs), strlen($b)) . implode('', array_map('rec', $recs)) . $b;
}

function run_backend(string $name): string {
    global $W, $H, $VS, $FS_FLAT, $FS_TEX;
    $ctx = @vio_create($name, ['width' => $W, 'height' => $H, 'headless' => true, 'vsync' => false]);
    if ($ctx && vio_backend_name($ctx) !== $name) { vio_destroy($ctx); $ctx = null; }
    if (!$ctx) return "skip (unavailable)";
    if (!vio_supports_feature($ctx, VIO_FEATURE_3D_PIPELINE)) { vio_destroy($ctx); return "skip (no 3D pipeline)"; }
    if (!vio_supports_feature($ctx, VIO_FEATURE_PACKED_SUBMIT)) { vio_destroy($ctx); return "FAIL\n  VIO_FEATURE_PACKED_SUBMIT is 0 with a 3D pipeline"; }

    $quad = vio_mesh($ctx, ['vertices' => [-1,-1, 1,-1, 1,1, -1,1], 'indices' => [0,1,2, 0,2,3], 'layout' => [VIO_FLOAT2]]);
    $base = ['depth_test' => false, 'cull_mode' => VIO_CULL_NONE];
    $flat = vio_pipeline($ctx, ['shader' => vio_shader($ctx, ['vertex' => $VS, 'fragment' => $FS_FLAT])] + $base);
    $tex  = vio_pipeline($ctx, ['shader' => vio_shader($ctx, ['vertex' => $VS, 'fragment' => $FS_TEX])] + $base);
    $t1 = vio_texture($ctx, ['data' => checker([255, 0, 0], [0, 0, 255]), 'width' => 4, 'height' => 4, 'filter' => VIO_FILTER_NEAREST]);
    $t2 = vio_texture($ctx, ['data' => checker([0, 255, 0], [255, 255, 0]), 'width' => 4, 'height' => 4, 'filter' => VIO_FILTER_NEAREST]);

    $setA = ['u_tint' => [1.0, 0.5, 0.25, 1.0], 'u_bias' => 0.1];
    $setB = ['u_bias' => 0.35];
    $setC = ['u_tint' => [1.0, 1.0, 1.0, 1.0], 'u_tex' => 0, 'u_bias' => 0.2];
    $setD = ['u_tint' => [0.5, 0.5, 0.5, 1.0]];
    $sets = [vio_uniform_set($ctx, $setA), vio_uniform_set($ctx, $setB), vio_uniform_set($ctx, $setC), vio_uniform_set($ctx, $setD)];
    $plain = [$setA, $setB, $setC, $setD];

    /* The blob: per record 25 floats (model mat4 column-major, normal mat3) at 25 * i, then
     * two previous-model matrices at 150 and 166. Values are deliberately not float32-exact. */
    $blob = [];
    for ($i = 0; $i < 6; $i++) {
        $tx = -0.66 + 0.66 * ($i % 3); $ty = $i < 3 ? 0.5 : -0.5;
        array_push($blob, 1.0, 0.0, 0.0, 0.0,  0.0, 1.0, 0.0, 0.0,  0.0, 0.0, 1.0, 0.0,  $tx, $ty, 0.0, 1.0);
        array_push($blob, 1.0, 0.0, 0.0,  0.0, 1.0, 0.0,  0.1 + 0.15 * $i, 1 / 3, 0.5);
    }
    array_push($blob, 1.0, 0.0, 0.0, 0.0,  0.0, 1.0, 0.0, 0.0,  0.0, 0.0, 1.0, 0.0,  0.3, 0.0, 0.0, 1.0);    // prev 0 at 150
    array_push($blob, 1.0, 0.0, 0.0, 0.0,  0.0, 1.0, 0.0, 0.0,  0.0, 0.0, 1.0, 0.0,  -0.2, 0.0, 0.0, 1.0);   // prev 1 at 166
    $G = 1; $P = 4; $PA = 8; $INV = 16;
    $recs = [
        ['pipe' => 0, 'us' => 0, 'xf' => 0,   'flags' => $G],
        ['us' => 1, 'xf' => 25,               'flags' => $P, 'prev' => 150],
        ['pipe' => 1, 'ts' => 0, 'us' => 2, 'xf' => 50, 'flags' => $PA, 'params' => [0.4, 0.0, 0.0]],
        ['xf' => 75,                          'flags' => $G | $P, 'prev' => 166],
        ['ts' => 1, 'us' => 3, 'xf' => 100,   'flags' => $INV],
        ['pipe' => 0, 'xf' => 125],
    ];
    $tables = ['meshes' => [$quad], 'pipelines' => [$flat, $tex], 'uniform_sets' => $sets, 'texture_sets' => [[0 => $t1], [0 => $t2]]];
    $list = packed_list($recs, $blob);

    $frame = function (?string $mode, array $names = []) use ($ctx, $recs, $tables, $list, $plain, $blob, $t1, $t2, $flat, $tex, $quad): string {
        vio_clear($ctx, 0.1, 0.1, 0.1, 1.0);
        vio_begin($ctx);
        vio_bind_texture($ctx, $t2, 0);   // bound before the call; record 2 replaces it
        if ($mode === 'packed') {
            $t = $tables;
            if ($names) {
                $t['names'] = $names;
                /* The shaders' cbuffers are sticky: park the switched-off uniform at a neutral value first,
                 * or the frames before this one leave their last value behind. */
                $neutral = ['model' => ['u_model', array_fill(0, 16, 0.0)], 'normal_matrix' => ['u_normal_matrix', array_fill(0, 9, 0.0)],
                            'prev_model' => ['u_prev_model', array_fill(0, 16, 0.0)], 'has_prev' => ['u_has_prev', 0],
                            'gbuffer_write' => ['u_gbuffer_write', 0], 'draw_params' => ['u_draw_params', [0.0, 0.0, 0.0]]];
                foreach ($names as $k => $_) {
                    foreach ([$flat, $tex] as $p) {
                        vio_bind_pipeline($ctx, $p);
                        vio_set_uniform($ctx, $neutral[$k][0], $neutral[$k][1]);
                    }
                }
            }
            $n = vio_submit_packed($ctx, $list, $t);
            if ($n !== count($recs)) throw new RuntimeException("returned $n");
        } else {
            $pipes = [$flat, $tex];
            $tsets = [[0 => $t1], [0 => $t2]];
            foreach ($recs as $r) {
                if (isset($r['pipe'])) vio_bind_pipeline($ctx, $pipes[$r['pipe']]);
                if (isset($r['ts'])) foreach ($tsets[$r['ts']] as $slot => $tx) vio_bind_texture($ctx, $tx, $slot);
                if (isset($r['us'])) vio_set_uniforms($ctx, $plain[$r['us']]);
                $x = $r['xf'];
                vio_set_uniform($ctx, 'u_model', array_slice($blob, $x, 16));
                vio_set_uniform($ctx, 'u_normal_matrix', array_slice($blob, $x + 16, 9));
                if (isset($r['prev'])) vio_set_uniform($ctx, 'u_prev_model', array_slice($blob, $r['prev'], 16));
                $fl = $r['flags'] ?? 0;
                vio_set_uniform($ctx, 'u_has_prev', ($fl & 4) ? 1 : 0);
                vio_set_uniform($ctx, 'u_gbuffer_write', ($fl & 1) ? 1 : 0);
                vio_set_uniform($ctx, 'u_use_instancing', ($fl & 2) ? 1 : 0);
                if ($fl & 8) vio_set_uniform($ctx, 'u_draw_params', $r['params']);
                vio_draw($ctx, $quad);
            }
        }
        vio_end($ctx);
        return vio_read_pixels($ctx);
    };

    $single = $frame(null);
    $packed = $frame('packed');
    $out = [];
    if (strlen($single) !== $W * $H * 4) return "FAIL\n  readback size " . strlen($single);
    if ($single !== $packed) {
        $first = -1;
        for ($i = 0; $i < strlen($single); $i++) if ($single[$i] !== $packed[$i]) { $first = intdiv($i, 4); break; }
        $out[] = sprintf("first differing pixel (%d,%d): single %s, packed %s", $first % $W, intdiv($first, $W),
            bin2hex(substr($single, $first * 4, 4)), bin2hex(substr($packed, $first * 4, 4)));
    }
    /* A second packed frame reuses the (now resolved) uniform sets and must not change. */
    if ($frame('packed') !== $packed) $out[] = "second packed frame differs";
    /* Every managed uniform reaches the picture. */
    foreach (['model', 'normal_matrix', 'prev_model', 'has_prev', 'gbuffer_write', 'use_instancing', 'draw_params'] as $k) {
        if ($k === 'use_instancing') continue;   // 0 on every record of this list; test 318 covers it
        if ($frame('packed', [$k => null]) === $packed) $out[] = "managed uniform '$k' does not reach the picture";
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
