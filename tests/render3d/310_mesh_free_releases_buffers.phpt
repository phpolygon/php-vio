--TEST--
A freed VioMesh gives its GPU buffers back (D3D11 / D3D12): meshes created, drawn and dropped in a loop do not grow the process, also when dropped mid-frame, and the context stays usable
--DESCRIPTION--
D3D11 and D3D12 created a VioMesh's vertex and index buffers through
create_buffer and never destroyed them. The headless context runs on WARP, whose
buffers live in process memory, so the leak shows in the private bytes: 60 meshes
of 4 MB each (240 MB) dropped one by one must not stay behind. Also covered: a
mesh dropped between vio_begin and vio_end after its draw (the frame is still
recording) and a mesh that outlives its context.
--EXTENSIONS--
vio
--SKIPIF--
<?php
if (PHP_OS_FAMILY !== 'Windows') die('skip Direct3D (Windows) only');
if (!function_exists('shell_exec')) die('skip shell_exec unavailable');
$any = false;
foreach (['d3d11', 'd3d12'] as $b) {
    $c = @vio_create($b, ['width' => 8, 'height' => 8, 'headless' => true, 'vsync' => false]);
    if (!$c) continue;
    $any = true;
    vio_destroy($c);
}
if (!$any) die('skip no Direct3D backend');
?>
--FILE--
<?php
const W = 16;
const CHURN = 60;
const MESH_FLOATS = 1048576;   // 4 MB of float32 vertices

function private_bytes(): int {
    return (int)trim((string)shell_exec('powershell -NoProfile -NonInteractive -Command "(Get-Process -Id ' . getmypid() . ').PrivateMemorySize64"'));
}

$quadV = [-1,-1,0, 1,-1,0, 1,1,0, -1,1,0];
$big = array_fill(0, MESH_FLOATS - (MESH_FLOATS % 3), 0.0);   // only the first 4 vertices are indexed
foreach ($quadV as $i => $v) $big[$i] = (float)$v;

function run_backend(string $name): string {
    global $big, $quadV;
    $ctx = @vio_create($name, ['width' => W, 'height' => W, 'headless' => true, 'vsync' => false]);
    if (!$ctx) return "skip (unavailable)";
    if (vio_backend_name($ctx) !== $name) { vio_destroy($ctx); return "skip (unavailable)"; }
    $fail = [];
    $vs = "#version 450\nlayout(location=0) in vec3 aPos;\nvoid main(){ gl_Position = vec4(aPos, 1.0); }";
    $fs = "#version 450\nlayout(location=0) out vec4 o;\nvoid main(){ o = vec4(0.0, 1.0, 0.0, 1.0); }";
    $pipe = vio_pipeline($ctx, ['shader' => vio_shader($ctx, ['vertex' => $vs, 'fragment' => $fs]), 'depth_test' => false, 'cull_mode' => VIO_CULL_NONE]);
    $o = ((W >> 1) * W + (W >> 1)) * 4;

    $churn = function (int $n) use ($ctx, $pipe, $big): void {
        for ($i = 0; $i < $n; $i++) {
            $m = vio_mesh($ctx, ['vertices' => $big, 'indices' => [0, 1, 2, 0, 2, 3], 'layout' => [VIO_FLOAT3]]);
            vio_clear($ctx, 0, 0, 0, 1);
            vio_begin($ctx);
            vio_bind_pipeline($ctx, $pipe);
            vio_draw($ctx, $m);
            unset($m);                     // the draw is recorded, the frame has not ended
            vio_end($ctx);
        }
        /* Empty frames: D3D12 releases parked buffers once their frames have passed. */
        for ($i = 0; $i < 4; $i++) { vio_begin($ctx); vio_end($ctx); }
    };

    $churn(10);                            // warm up: rings, allocator pools
    $before = private_bytes();
    $churn(CHURN);
    $grown = (private_bytes() - $before) / 1048576;
    if ($before <= 0) $fail[] = "could not read the process size";
    if ($grown > 100) $fail[] = sprintf("%d dropped meshes of 4 MB left %.0f MB behind", CHURN, $grown);

    $churn(1);
    $keep = vio_mesh($ctx, ['vertices' => $quadV, 'indices' => [0, 1, 2, 0, 2, 3], 'layout' => [VIO_FLOAT3]]);
    vio_clear($ctx, 0, 0, 0, 1);
    vio_begin($ctx);
    vio_bind_pipeline($ctx, $pipe);
    vio_draw($ctx, $keep);
    vio_end($ctx);
    if (ord(vio_read_pixels($ctx)[$o + 1]) < 200) $fail[] = "a mesh created after the churn does not draw";

    /* Dropped after its draw, inside the frame that must still show it. */
    vio_clear($ctx, 0, 0, 0, 1);
    vio_begin($ctx);
    vio_bind_pipeline($ctx, $pipe);
    vio_draw($ctx, $keep);
    unset($keep);
    vio_end($ctx);
    if (ord(vio_read_pixels($ctx)[$o + 1]) < 200) $fail[] = "the frame lost the mesh that was dropped after its draw";

    $late = vio_mesh($ctx, ['vertices' => $quadV, 'indices' => [0, 1, 2], 'layout' => [VIO_FLOAT3]]);
    unset($pipe, $churn);
    vio_destroy($ctx);
    unset($late);                          // freed after its context is gone: must not crash
    return $fail ? "FAIL\n  " . implode("\n  ", $fail) : "OK";
}

foreach (['d3d11', 'd3d12'] as $b) {
    echo "$b: ", run_backend($b), "\n";
}
echo "DONE\n";
?>
--EXPECTF--
d3d11: %r(OK|skip \(.*\))%r
d3d12: %r(?:\[d3d12\] [^\r\n]*\r?\n)*(?:OK|skip \(.*\))%r
DONE
