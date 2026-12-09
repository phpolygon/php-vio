--TEST--
D3D12: a frame that fills its constant-buffer slice does not write into the slice of the frame still in flight
--EXTENSIONS--
vio
--SKIPIF--
<?php
if (!in_array('d3d12', vio_backends(), true)) die('skip d3d12 not compiled in');
$c = @vio_create('d3d12', ['width' => 8, 'height' => 8, 'headless' => true]);
if (!$c) die('skip d3d12 unavailable');
vio_destroy($c);
?>
--INI--
memory_limit=256M
--FILE--
<?php
/* The upload heap is split into one slice per frame in flight. vio_draw bounded its
 * allocations by the heap, not by the slice, so a busy frame ran on into the slice of
 * the previous frame while the GPU was still reading it. Here frame A keeps the GPU
 * busy and then draws with a green uniform; frame B, recorded right behind it, pushes
 * more red constant blocks than one slice holds. Frame A must stay green. */
$ctx = vio_create('d3d12', ['width' => 8, 'height' => 8, 'headless' => true, 'vsync' => false]);
$VS = "#version 450\nlayout(location=0) in vec3 aPos;\nvoid main(){ gl_Position = vec4(aPos, 1.0); }";
$tri = vio_mesh($ctx, ['vertices' => [-1,-1,0, 3,-1,0, -1,3,0], 'layout' => [VIO_FLOAT3]]);

$pipeline = function (string $fs) use ($ctx, $VS) {
    $sh = vio_shader($ctx, ['vertex' => $VS, 'fragment' => $fs]);
    return vio_pipeline($ctx, ['shader' => $sh, 'depth_test' => false, 'cull_mode' => VIO_CULL_NONE]);
};
/* 64,000 bytes of fragment constants: about 260 draws fill a 16 MB slice. */
$big = $pipeline("#version 450\nuniform vec4 u_block[4000];\nuniform int u_at;\n"
    . "layout(location=0) out vec4 o;\nvoid main(){ o = u_block[u_at]; }");
$stall = $pipeline("#version 450\nuniform int u_iterations;\nlayout(location=0) out vec4 o;\n"
    . "void main(){ float a = gl_FragCoord.x; for (int i = 0; i < u_iterations; i++) a = fract(a * 1.37 + 0.11);\n"
    . "o = vec4(a, 0.0, 0.0, 1.0); }");

$busy = vio_render_target($ctx, ['width' => 512, 'height' => 512]);
$victim = vio_render_target($ctx, ['width' => 8, 'height' => 8]);
$overflow = vio_render_target($ctx, ['width' => 8, 'height' => 8]);

$stallDraws = function (int $count) use ($ctx, $stall, $busy, $tri) {
    vio_bind_render_target($ctx, $busy);
    vio_bind_pipeline($ctx, $stall);
    vio_set_uniform($ctx, 'u_iterations', 2000);
    for ($i = 0; $i < $count; $i++) vio_draw($ctx, $tri);
};

/* Size the stall from this adapter's speed: aim at roughly 300 ms of GPU work. */
$start = hrtime(true);
vio_begin($ctx);
$stallDraws(2);
vio_unbind_render_target($ctx);
vio_end($ctx);
vio_read_render_target($busy);
$perDraw = max(0.05, (hrtime(true) - $start) / 1e6 / 2);
$stalls = max(2, min(150, (int)ceil(300 / $perDraw)));

$worst = [0, 255, 0];
/* Two rounds, one frame apart, so that in one of them frame B owns the first slice. */
for ($round = 0; $round < 4; $round++) {
    vio_begin($ctx);                       /* frame A */
    $stallDraws($stalls);
    vio_bind_render_target($ctx, $victim);
    vio_clear($ctx, 0, 0, 0, 1);
    vio_bind_pipeline($ctx, $big);
    vio_set_uniform($ctx, 'u_at', 0);
    vio_set_uniform($ctx, 'u_block[0]', [0.0, 1.0, 0.0, 1.0]);
    vio_draw($ctx, $tri);
    vio_unbind_render_target($ctx);
    vio_end($ctx);

    vio_begin($ctx);                       /* frame B */
    vio_bind_render_target($ctx, $overflow);
    vio_bind_pipeline($ctx, $big);
    vio_set_uniform($ctx, 'u_at', 0);
    vio_set_uniform($ctx, 'u_block[0]', [1.0, 0.0, 0.0, 1.0]);
    for ($i = 0; $i < 500; $i++) vio_draw($ctx, $tri);
    vio_unbind_render_target($ctx);
    vio_end($ctx);

    $p = vio_read_render_target($victim);
    $got = [ord($p[0]), ord($p[1]), ord($p[2])];
    if ($got !== [0, 255, 0]) $worst = $got;

    for ($i = 0; $i < $round % 2 + 1; $i++) { vio_begin($ctx); vio_end($ctx); }
}
vio_destroy($ctx);
echo $worst === [0, 255, 0] ? "OK\n" : "FAIL: frame A reads " . json_encode($worst) . " (stall draws $stalls)\n";
?>
--EXPECTF--
%AOK
