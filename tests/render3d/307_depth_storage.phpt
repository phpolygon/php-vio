--TEST--
'depth_only' + 'storage' render targets (VIO_FEATURE_DEPTH_STORAGE, AGILITY-1621-PLAN phase 3): a compute kernel reads the drawn depth and writes depth that later draws test against, inside a frame and outside; backends without the feature refuse the option
--EXTENSIONS--
vio
--FILE--
<?php
const N = 32;

$VS = "#version 450\nlayout(location=0) in vec3 a_pos;\nuniform float u_z;\nvoid main(){ gl_Position = vec4(a_pos.xy, u_z, 1.0); }";
$FS = "#version 450\nvoid main(){ }";
$VSQ = "#version 450\nlayout(location=0) in vec3 a_pos;\nvoid main(){ gl_Position = vec4(a_pos, 1.0); }";
$FSQ = "#version 450\nuniform sampler2D u_depth;\nlayout(location=0) out vec4 o;\n"
     . "void main(){ o = vec4(texelFetch(u_depth, ivec2(gl_FragCoord.xy), 0).r, 0.0, 0.0, 1.0); }";
/* copy the depth into a buffer as 0..1000 */
$READ = "#version 450\nlayout(local_size_x = 8, local_size_y = 8) in;\n"
      . "layout(binding = 0, r32f) uniform image2D u_depth;\n"
      . "layout(std430, binding = 1) writeonly buffer O { uint o[]; };\n"
      . "void main(){ ivec2 p = ivec2(gl_GlobalInvocationID.xy); o[p.y * 32 + p.x] = uint(imageLoad(u_depth, p).r * 1000.0 + 0.5); }";
/* read-modify-write: columns 16..23 become 0.1, 24..31 become 0.9, the left half is halved */
$WRITE = "#version 450\nlayout(local_size_x = 8, local_size_y = 8) in;\n"
       . "layout(binding = 0, r32f) uniform image2D u_depth;\n"
       . "void main(){ ivec2 p = ivec2(gl_GlobalInvocationID.xy);\n"
       . "  float d = p.x < 16 ? imageLoad(u_depth, p).r * 0.5 : (p.x < 24 ? 0.1 : 0.9);\n"
       . "  imageStore(u_depth, p, vec4(d)); }";

function bands(array $v): array
{
    /* one value per band of 8 columns, taken in row 16 */
    return [$v[16 * N + 4], $v[16 * N + 20], $v[16 * N + 28]];
}

function run(string $name): string
{
    global $VS, $FS, $VSQ, $FSQ, $READ, $WRITE;
    $ctx = @vio_create($name, ['width' => N, 'height' => N, 'headless' => true, 'vsync' => false]);
    if ($ctx && vio_backend_name($ctx) !== $name) { vio_destroy($ctx); $ctx = null; }
    if (!$ctx) return "skip (unavailable)";
    $warn = [];
    set_error_handler(function ($no, $msg) use (&$warn) { $warn[] = $msg; return true; });

    if (!vio_supports_feature($ctx, VIO_FEATURE_DEPTH_STORAGE)) {
        $rt = vio_render_target($ctx, ['width' => N, 'height' => N, 'depth_only' => true, 'storage' => true]);
        $ok = $rt === false && $warn && str_contains($warn[0], 'VIO_FEATURE_DEPTH_STORAGE');
        restore_error_handler();
        vio_destroy($ctx);
        if (!$ok) return "FAIL: option not refused";
        return getenv('VIO_REQUIRE_DEPTH_STORAGE') && str_contains((string) getenv('VIO_REQUIRE_DEPTH_STORAGE'), $name)
            ? "FAIL: feature required" : "skip (refused)";
    }

    $fail = [];
    foreach ([['samples' => 4], ['mipmaps' => true], ['cube' => true, 'size' => N], ['layers' => 2]] as $opt) {
        $warn = [];
        if (vio_render_target($ctx, $opt + ['width' => N, 'height' => N, 'depth_only' => true, 'storage' => true]) !== false || !$warn) {
            $fail[] = 'accepted ' . json_encode($opt);
        }
    }
    $warn = [];

    $rt = vio_render_target($ctx, ['width' => N, 'height' => N, 'depth_only' => true, 'storage' => true]);
    $plain = vio_render_target($ctx, ['width' => N, 'height' => N, 'depth_only' => true]);
    $color = vio_render_target($ctx, ['width' => N, 'height' => N]);
    $depth = vio_render_target_texture($rt);
    $pipe = vio_pipeline($ctx, ['shader' => vio_shader($ctx, ['vertex' => $VS, 'fragment' => $FS]), 'depth_test' => true, 'cull_mode' => VIO_CULL_NONE]);
    $show = vio_pipeline($ctx, ['shader' => vio_shader($ctx, ['vertex' => $VSQ, 'fragment' => $FSQ]), 'depth_test' => false, 'cull_mode' => VIO_CULL_NONE]);
    $full = vio_mesh($ctx, ['vertices' => [-1,-1,0, 3,-1,0, -1,3,0], 'layout' => [VIO_FLOAT3]]);
    $left = vio_mesh($ctx, ['vertices' => [-1,-1,0, 0,-1,0, 0,1,0, -1,-1,0, 0,1,0, -1,1,0], 'layout' => [VIO_FLOAT3]]);

    $read = vio_compute_pipeline($ctx, ['source' => $READ]);
    $write = vio_compute_pipeline($ctx, ['source' => $WRITE]);
    $buf = vio_storage_buffer($ctx, ['size' => N * N * 4]);
    vio_compute_bind_image($ctx, $read, $depth, 0, VIO_COMPUTE_READ);
    vio_compute_bind_buffer($ctx, $read, $buf, 1, VIO_COMPUTE_WRITE);
    vio_compute_bind_image($ctx, $write, $depth, 0, VIO_COMPUTE_WRITE);
    $depths = function () use ($ctx, $read, $buf): array {
        vio_compute_dispatch($ctx, $read, N / 8, N / 8, 1);
        return array_values(unpack('V*', vio_storage_buffer_read($ctx, $buf)));
    };
    $draw = function (VioMesh $mesh, float $ndc) use ($ctx, $pipe): void {
        vio_bind_pipeline($ctx, $pipe);
        vio_set_uniform($ctx, 'u_z', $ndc);
        vio_draw($ctx, $mesh);
    };
    $near = fn(array $got, array $want) => max(array_map(fn($a, $b) => abs($a - $b), $got, $want)) <= 4;

    /* stored depth is (ndc_z + 1) / 2 on every backend: left half 0.5, rest cleared */
    vio_begin($ctx);
    vio_bind_render_target($ctx, $rt);
    vio_clear($ctx, 0, 0, 0, 1);
    $draw($left, 0.0);
    vio_unbind_render_target($ctx);
    vio_end($ctx);
    $got = bands($depths());
    if (!$near($got, [500, 1000, 1000])) $fail[] = 'drawn depth ' . json_encode($got);

    /* outside a frame: compute rewrites the depth, then a draw at 0.75 depth-tests against it */
    vio_compute_dispatch($ctx, $write, N / 8, N / 8, 1);
    $got = bands($depths());
    if (!$near($got, [250, 100, 900])) $fail[] = 'compute depth ' . json_encode($got);
    vio_begin($ctx);
    vio_bind_render_target($ctx, $rt);
    $draw($full, 0.5);
    vio_unbind_render_target($ctx);
    vio_end($ctx);
    $got = bands($depths());
    if (!$near($got, [250, 100, 750])) $fail[] = 'depth test against compute depth ' . json_encode($got);

    /* inside one frame: clear, compute write (async), draw, sample the result in a colour pass;
     * a plain D24S8 depth target before and after keeps its own pipeline variant */
    vio_begin($ctx);
    vio_bind_render_target($ctx, $plain);
    vio_clear($ctx, 0, 0, 0, 1);
    $draw($full, 0.2);
    vio_bind_render_target($ctx, $rt);
    vio_clear($ctx, 0, 0, 0, 1);
    $draw($left, 0.0);
    vio_unbind_render_target($ctx);
    vio_compute_dispatch($ctx, $write, N / 8, N / 8, 1, ['async' => true]);
    vio_bind_render_target($ctx, $rt);
    $draw($full, 0.5);
    vio_bind_render_target($ctx, $plain);
    $draw($full, 0.0);
    vio_bind_render_target($ctx, $color);
    vio_bind_pipeline($ctx, $show);
    vio_bind_texture($ctx, $depth, 0);
    vio_set_uniform($ctx, 'u_depth', 0);
    vio_draw($ctx, $full);
    vio_unbind_render_target($ctx);
    vio_end($ctx);
    $px = vio_read_render_target($color);
    $got = [ord($px[(16 * N + 4) * 4]), ord($px[(16 * N + 20) * 4]), ord($px[(16 * N + 28) * 4])];
    if (!$near($got, [64, 26, 191])) $fail[] = 'sampled depth ' . json_encode($got);
    $ramp = vio_read_render_target($rt);
    $got = [ord($ramp[(16 * N + 4) * 4]), ord($ramp[(16 * N + 20) * 4]), ord($ramp[(16 * N + 28) * 4])];
    if (!$near($got, [63, 25, 191])) $fail[] = 'readback ' . json_encode($got);
    $ramp = vio_read_render_target($plain);
    $got = ord($ramp[(16 * N + 4) * 4]);
    if (abs($got - 127) > 2) $fail[] = "plain depth target $got";
    if ($warn) $fail[] = 'warnings: ' . implode(' / ', array_unique($warn));

    /* no stencil plane: a stencil pipeline says so */
    $warn = [];
    $st = vio_pipeline($ctx, ['shader' => vio_shader($ctx, ['vertex' => $VS, 'fragment' => $FS]), 'cull_mode' => VIO_CULL_NONE,
        'stencil' => ['func' => VIO_CMP_ALWAYS, 'ref' => 1, 'pass' => VIO_STENCIL_REPLACE]]);
    vio_begin($ctx);
    vio_bind_render_target($ctx, $rt);
    vio_bind_pipeline($ctx, $st);
    vio_set_uniform($ctx, 'u_z', 0.0);
    vio_draw($ctx, $full);
    vio_unbind_render_target($ctx);
    vio_end($ctx);
    if (!str_contains(implode(' ', $warn), 'no stencil')) $fail[] = 'stencil pipeline silent: ' . implode(' / ', $warn);

    /* freed inside the frame that used it */
    vio_begin($ctx);
    $tmp = vio_render_target($ctx, ['width' => N, 'height' => N, 'depth_only' => true, 'storage' => true]);
    vio_bind_render_target($ctx, $tmp);
    $draw($full, 0.0);
    vio_unbind_render_target($ctx);
    unset($tmp);
    vio_end($ctx);

    restore_error_handler();
    vio_destroy($ctx);

    return $fail ? 'FAIL: ' . implode('; ', $fail) : 'OK';
}

foreach (['null', 'opengl', 'd3d11', 'd3d12', 'vulkan', 'metal'] as $b) {
    echo "$b: ", run($b), "\n";
}
?>
--EXPECTF--
null: %r(OK|skip \(.*\))%r
opengl: %r(OK|skip \(.*\))%r
d3d11: %r(OK|skip \(.*\))%r
d3d12: %r(OK|skip \(.*\))%r
vulkan: %r(OK|skip \(.*\))%r
metal: %r(OK|skip \(.*\))%r
