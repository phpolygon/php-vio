--TEST--
The bound graphics pipeline and storage buffer survive draws and compute dispatches on every backend
--EXTENSIONS--
vio
--SKIPIF--
<?php
$any = false;
foreach (vio_backends() as $b) {
    if ($b === 'null') continue;
    $c = @vio_create($b, ["width" => 8, "height" => 8, "headless" => true, "vsync" => false]);
    if (!$c) continue;
    if (vio_supports_feature($c, VIO_FEATURE_3D_PIPELINE) && vio_supports_feature($c, VIO_FEATURE_COMPUTE)) $any = true;
    vio_destroy($c);
}
if (!$any) die("skip no backend with a 3D pipeline and compute");
?>
--FILE--
<?php
/* One frame, four draws with a dispatch in the middle of each pair and nothing
 * bound again in between. The kernel writes through binding 0, the slot the
 * second pipeline's vertex shader reads its colour from. Each cell is one draw. */
$VS = "#version 450\nlayout(location=0) in vec2 aPos;\nuniform vec2 u_cell;\n"
    . "void main(){ gl_Position = vec4(aPos * 0.2 + u_cell, 0.0, 1.0); }";
$FS = "#version 450\nlayout(location=0) out vec4 o;\nvoid main(){ o = vec4(1.0, 0.0, 0.0, 1.0); }";
$VSB = "#version 450\nlayout(location=0) in vec2 aPos;\nlayout(std430, binding = 0) readonly buffer C { vec4 col[]; };\n"
    . "layout(location=0) out vec3 vCol;\nuniform vec2 u_cell;\n"
    . "void main(){ vCol = col[gl_InstanceIndex].rgb; gl_Position = vec4(aPos * 0.2 + u_cell, 0.0, 1.0); }";
$FSB = "#version 450\nlayout(location=0) in vec3 vCol;\nlayout(location=0) out vec4 o;\nvoid main(){ o = vec4(vCol, 1.0); }";
$CS = "#version 450\nlayout(local_size_x = 1) in;\nlayout(std430, binding = 0) buffer B { uint v[]; };\nvoid main(){ v[0] += 1u; }";

function cell(int $i): array { return [-0.75 + 0.5 * $i, 0.75]; }

function run_backend(string $name): string {
    global $VS, $FS, $VSB, $FSB, $CS;
    $ctx = @vio_create($name, ['width' => 64, 'height' => 64, 'headless' => true, 'vsync' => false]);
    if ($ctx && vio_backend_name($ctx) !== $name) { vio_destroy($ctx); $ctx = null; }
    if (!$ctx) return "skip (unavailable)";
    if ($name === 'opengl' && (vio_gl_info($ctx)['glsl'] ?? 450) < 450) { vio_destroy($ctx); return "skip (GLSL < 450)"; }
    if (!vio_supports_feature($ctx, VIO_FEATURE_3D_PIPELINE) || !vio_supports_feature($ctx, VIO_FEATURE_COMPUTE)) {
        vio_destroy($ctx);
        return "skip (no 3D pipeline or compute)";
    }

    $mk = fn ($vs, $fs) => vio_pipeline($ctx, ['shader' => vio_shader($ctx, ['vertex' => $vs, 'fragment' => $fs]), 'depth_test' => false, 'cull_mode' => VIO_CULL_NONE]);
    $mesh = vio_mesh($ctx, ['vertices' => [-1, -1, 1, -1, 1, 1, -1, 1], 'indices' => [0, 1, 2, 0, 2, 3], 'layout' => [['location' => 0, 'components' => 2]]]);
    $cp = vio_compute_pipeline($ctx, ['source' => $CS]);
    $counter = vio_storage_buffer($ctx, ['size' => 16, 'data' => str_repeat("\0", 16), 'stride' => 4]);
    vio_compute_bind_buffer($ctx, $cp, $counter, 0, VIO_COMPUTE_WRITE);
    $p = $mk($VS, $FS);
    $storage = vio_supports_feature($ctx, VIO_FEATURE_VERTEX_STORAGE);
    if ($storage) {
        $ps = $mk($VSB, $FSB);
        $colors = vio_storage_buffer($ctx, ['size' => 16, 'data' => pack('f4', 0, 1, 0, 1), 'stride' => 16]);
    }

    $err = [];
    foreach (['sync' => false, 'async' => true] as $mode => $async) {
        vio_clear($ctx, 0, 0, 0, 1);
        vio_begin($ctx);
        $want = [0 => 'ff0000', 1 => 'ff0000'];
        vio_bind_pipeline($ctx, $p);
        vio_set_uniform($ctx, 'u_cell', cell(0));
        vio_draw($ctx, $mesh);
        vio_compute_dispatch($ctx, $cp, 1, 1, 1, ['async' => $async]);
        vio_set_uniform($ctx, 'u_cell', cell(1));
        vio_draw($ctx, $mesh);
        if ($storage) {
            vio_bind_pipeline($ctx, $ps);
            vio_bind_storage_buffer($ctx, $colors, 0, VIO_COMPUTE_READ);
            vio_set_uniform($ctx, 'u_cell', cell(2));
            vio_draw_instanced_from_buffer($ctx, $mesh, 1);
            vio_compute_dispatch($ctx, $cp, 1, 1, 1, ['async' => $async]);
            vio_set_uniform($ctx, 'u_cell', cell(3));
            vio_draw_instanced_from_buffer($ctx, $mesh, 1);
            $want += [2 => '00ff00', 3 => '00ff00'];
        }
        vio_end($ctx);

        $px = vio_read_pixels($ctx);
        foreach ($want as $i => $c) {
            [$x, $y] = cell($i);
            $got = bin2hex(substr($px, ((int)((1 - ($y * 0.5 + 0.5)) * 64) * 64 + (int)(($x * 0.5 + 0.5) * 64)) * 4, 3));
            if ($got !== $c) $err[] = "$mode cell $i: $got, want $c";
        }
    }
    $n = unpack('V', vio_storage_buffer_read($ctx, $counter))[1];
    $dispatches = $storage ? 4 : 2;
    if ($n !== $dispatches) $err[] = "kernel ran $n times, want $dispatches";
    vio_destroy($ctx);
    return $err ? "FAIL\n  " . implode("\n  ", $err) : "OK";
}

foreach (['opengl', 'd3d11', 'd3d12', 'vulkan', 'metal'] as $b) echo "$b: ", run_backend($b), "\n";
echo "DONE\n";
?>
--EXPECTF--
opengl: %r(OK|skip \(.*\))%r
d3d11: %r(OK|skip \(.*\))%r
d3d12: %r(?:\[d3d12\] [^\r\n]*\r?\n)*(?:OK|skip \(.*\))%r
vulkan: %r(OK|skip \(.*\))%r
metal: %r(OK|skip \(.*\))%r
DONE
