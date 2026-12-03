--TEST--
Vulkan gives the GPU buffers of a freed VioMesh back, whether it is dropped inside the frame that drew it, between frames while that frame is still in flight, or without further frames; no validation message (when the layer is installed)
--DESCRIPTION--
Vulkan created a VioMesh's vertex and index buffers through create_buffer and
never destroyed them (310 covers the same on D3D11 / D3D12). The buffers are
host visible, so the leak shows in the process memory: 60 meshes of 4 MB each
(240 MB) dropped one by one must not stay behind.

Releasing them must not outrun the GPU: a mesh (or storage buffer) dropped after
vio_end() is still read by the submitted frame, so destroying it right there is
VUID-vkDestroyBuffer-buffer-00922. The second part runs with 'debug' => true
where VK_LAYER_KHRONOS_validation is installed and fails on any message: drops
inside and between frames, a bundle, a vertex-stage storage buffer, meshes that
outlive their context (freed while a second context renders), and a context
destroyed while released buffers are still parked.
--EXTENSIONS--
vio
--SKIPIF--
<?php
if (PHP_OS_FAMILY !== 'Windows' && PHP_OS_FAMILY !== 'Linux') die('skip no process memory reading here');
if (PHP_OS_FAMILY === 'Windows' && !function_exists('shell_exec')) die('skip shell_exec unavailable');
$c = @vio_create('vulkan', ['width' => 8, 'height' => 8, 'headless' => true, 'vsync' => false]);
if (!$c || vio_backend_name($c) !== 'vulkan') die('skip Vulkan unavailable');
vio_destroy($c);
?>
--FILE--
<?php
const W = 16;
const CHURN = 60;
const MESH_FLOATS = 1048575;   // 4 MB of float32 vertices

function process_bytes(): int {
    if (PHP_OS_FAMILY === 'Linux') {
        return preg_match('/^VmRSS:\s+(\d+) kB/m', (string)file_get_contents('/proc/self/status'), $m) ? $m[1] * 1024 : 0;
    }
    return (int)trim((string)shell_exec('powershell -NoProfile -NonInteractive -Command "(Get-Process -Id ' . getmypid() . ').PrivateMemorySize64"'));
}

$quadV = [-1.0,-1.0,0.0, 1.0,-1.0,0.0, 1.0,1.0,0.0, -1.0,1.0,0.0];
$quadI = [0, 1, 2, 0, 2, 3];
$big = array_pad($quadV, MESH_FLOATS, 0.0);   // only the first 4 vertices are indexed
$vs = "#version 450\nlayout(location=0) in vec3 aPos;\nvoid main(){ gl_Position = vec4(aPos, 1.0); }";
$fs = "#version 450\nlayout(location=0) out vec4 o;\nvoid main(){ o = vec4(0.0, 1.0, 0.0, 1.0); }";
/* the same quad, scaled by a vertex-stage storage buffer */
$vsS = "#version 450\nlayout(location=0) in vec3 aPos;\nlayout(std430, binding=3) readonly buffer S { vec4 scale; };\nvoid main(){ gl_Position = vec4(aPos.xy * scale.xy, 0.0, 1.0); }";

$msgs = [];
set_error_handler(function ($no, $str) use (&$msgs) { $msgs[] = $str; return true; });

function open_ctx(bool $debug) {
    $c = @vio_create('vulkan', ['width' => W, 'height' => W, 'headless' => true, 'vsync' => false, 'debug' => $debug]);
    return ($c && vio_backend_name($c) === 'vulkan') ? $c : null;
}

function pipe_for($ctx, string $vs, string $fs) {
    return vio_pipeline($ctx, ['shader' => vio_shader($ctx, ['vertex' => $vs, 'fragment' => $fs]), 'depth_test' => false, 'cull_mode' => VIO_CULL_NONE]);
}

function frame($ctx, $pipe, ?callable $draw = null): void {
    vio_clear($ctx, 0, 0, 0, 1);
    vio_begin($ctx);
    vio_bind_pipeline($ctx, $pipe);
    if ($draw) $draw();
    vio_end($ctx);
}

function green($ctx): bool {
    return ord(vio_read_pixels($ctx)[((W >> 1) * W + (W >> 1)) * 4 + 1]) > 200;
}

$fail = [];

/* ── 1) memory ─────────────────────────────────────────────────────── */
$ctx = open_ctx(false);
$pipe = pipe_for($ctx, $vs, $fs);
$churn = function (int $n, string $drop) use ($ctx, $pipe, $big, $quadI): void {
    for ($i = 0; $i < $n; $i++) {
        $m = vio_mesh($ctx, ['vertices' => $big, 'indices' => $quadI, 'layout' => [VIO_FLOAT3]]);
        if ($drop !== 'undrawn') {
            vio_clear($ctx, 0, 0, 0, 1);
            vio_begin($ctx);
            vio_bind_pipeline($ctx, $pipe);
            vio_draw($ctx, $m);
            if ($drop === 'in frame') unset($m);      // recorded, not submitted
            vio_end($ctx);
        }
        unset($m);                                    // 'between frames': submitted, maybe still running
    }
    for ($i = 0; $i < 4; $i++) { vio_begin($ctx); vio_end($ctx); }
};
$churn(10, 'in frame');                               // warm up: rings, allocator blocks
foreach (['in frame', 'between frames', 'undrawn'] as $drop) {
    $before = process_bytes();
    $churn(CHURN, $drop);
    $grown = (process_bytes() - $before) / 1048576;
    if ($before <= 0) $fail[] = "could not read the process size";
    if ($grown > 100) $fail[] = sprintf("%d meshes of 4 MB dropped %s left %.0f MB behind", CHURN, $drop, $grown);
}
unset($pipe, $churn);
vio_destroy($ctx);
echo "memory: ", $fail ? "FAIL\n  " . implode("\n  ", $fail) : "OK", "\n";

/* ── 2) lifetimes (validated where the layer exists) ───────────────── */
$fail = [];
$debug = true;
$ctx = open_ctx(true);
if (!$ctx) { $debug = false; $ctx = open_ctx(false); }
$msgs = [];
$pipe = pipe_for($ctx, $vs, $fs);
$mesh = fn ($c) => vio_mesh($c, ['vertices' => $quadV, 'indices' => $quadI, 'layout' => [VIO_FLOAT3]]);

for ($i = 0; $i < 8; $i++) {
    $m = $mesh($ctx);
    frame($ctx, $pipe, function () use ($ctx, &$m) { vio_draw($ctx, $m); $m = null; });
    if (!green($ctx)) { $fail[] = "the frame lost the mesh dropped after its draw ($i)"; break; }
}
for ($i = 0; $i < 8; $i++) {
    $m = $mesh($ctx);
    frame($ctx, $pipe, fn () => vio_draw($ctx, $m));
    unset($m);                                        // right after vio_end
    if (!green($ctx)) { $fail[] = "the frame lost the mesh dropped after vio_end ($i)"; break; }
}
/* two frames in flight, then both meshes go, oldest last */
$a = $mesh($ctx);
$b = $mesh($ctx);
frame($ctx, $pipe, fn () => vio_draw($ctx, $a));
frame($ctx, $pipe, fn () => vio_draw($ctx, $b));
unset($b, $a);
frame($ctx, $pipe);
frame($ctx, $pipe);
/* a bundle that holds the only other reference */
$m = $mesh($ctx);
$bundle = vio_bundle($ctx, [['pipeline' => $pipe, 'mesh' => $m]]);
unset($m);
frame($ctx, $pipe, fn () => vio_draw_bundle($ctx, $bundle));
unset($bundle);
if (!green($ctx)) $fail[] = "the bundle did not draw";
/* storage buffers go through the same destroy path */
if (vio_supports_feature($ctx, VIO_FEATURE_VERTEX_STORAGE)) {
    $pipeS = pipe_for($ctx, $vsS, $fs);
    $m = $mesh($ctx);
    $s = vio_storage_buffer($ctx, ['data' => pack('f4', 1, 1, 0, 0), 'stride' => 16]);
    frame($ctx, $pipeS, function () use ($ctx, $m, $s) { vio_bind_storage_buffer($ctx, $s, 3, VIO_COMPUTE_READ); vio_draw($ctx, $m); });
    unset($s, $m);
    if (!green($ctx)) $fail[] = "the draw through a storage buffer dropped after vio_end is missing";
    unset($pipeS);
}
/* the device still works */
$keep = $mesh($ctx);
frame($ctx, $pipe, fn () => vio_draw($ctx, $keep));
if (!green($ctx)) $fail[] = "a mesh created after the drops does not draw";

/* parked at vio_destroy: dropped after vio_end, no further frame */
$parked = $mesh($ctx);
frame($ctx, $pipe, fn () => vio_draw($ctx, $parked));
unset($parked);
$late = $mesh($ctx);                                  // both outlive the context
$later = $mesh($ctx);
unset($pipe);
vio_destroy($ctx);
unset($keep);

/* freed while a second context has a frame recording / in flight */
$ctx = open_ctx($debug);
$pipe = pipe_for($ctx, $vs, $fs);
$m = $mesh($ctx);
frame($ctx, $pipe, function () use ($ctx, $m, &$late) { vio_draw($ctx, $m); $late = null; });
unset($later);
frame($ctx, $pipe, fn () => vio_draw($ctx, $m));
if (!green($ctx)) $fail[] = "the second context does not draw after old meshes were freed";
/* dropped inside a frame, context destroyed right after */
frame($ctx, $pipe, function () use ($ctx, &$m) { vio_draw($ctx, $m); $m = null; });
unset($pipe);
vio_destroy($ctx);

foreach (array_unique($msgs) as $msg) $fail[] = substr($msg, 0, 400);
echo "lifetimes: ", $fail ? "FAIL\n  " . implode("\n  ", $fail) : "OK", "\n";
echo "DONE\n";
?>
--EXPECT--
memory: OK
lifetimes: OK
DONE
