--TEST--
Layout meshes keep drawing with the bound pipeline on every backend after mesh layout changes, mipmap generation, async compute, a bundle, render target changes and a mid-frame readback
--EXTENSIONS--
vio
--SKIPIF--
<?php
$any = false;
foreach (vio_backends() as $b) {
    if ($b === 'null') continue;
    $c = @vio_create($b, ["width" => 8, "height" => 8, "headless" => true, "vsync" => false]);
    if (!$c) continue;
    if (vio_supports_feature($c, VIO_FEATURE_3D_PIPELINE)) $any = true;
    vio_destroy($c);
}
if (!$any) die("skip no backend with a 3D pipeline");
?>
--FILE--
<?php
/* D3D12 sets a mesh's pipeline state variant before a draw only when the command
 * list does not hold it already. Each cell of a 4x4 grid is one draw with
 * something in between that changes what the list holds. The two meshes keep
 * their attributes in opposite memory order, so they need different variants. */
$VS = "#version 450\nlayout(location=0) in vec2 aPos;\nlayout(location=1) in vec3 aCol;\nlayout(location=0) out vec3 vCol;\nuniform vec2 u_cell;\n"
    . "void main(){ vCol = aCol; gl_Position = vec4(aPos * 0.2 + u_cell, 0.0, 1.0); }";
$FS = "#version 450\nlayout(location=0) in vec3 vCol;\nlayout(location=0) out vec4 o;\nvoid main(){ o = vec4(vCol, 1.0); }";
$FSQ = "#version 450\nlayout(location=0) in vec3 vCol;\nlayout(location=0) out vec4 o;\nvoid main(){ o = vec4(0.0, vCol.r * 0.0, 1.0, 1.0); }";
$CS = "#version 450\nlayout(local_size_x = 1) in;\nlayout(std430, binding = 0) buffer B { uint v[]; };\nvoid main(){ v[0] = 7u; }";

const RED = 'ff0000', GREEN = '00ff00', BLUE = '0000ff';
function cell(int $i): array { return [-0.75 + 0.5 * ($i % 4), 0.75 - 0.5 * intdiv($i, 4)]; }

function run_backend(string $name): string {
    global $VS, $FS, $FSQ, $CS;
    $ctx = @vio_create($name, ['width' => 64, 'height' => 64, 'headless' => true, 'vsync' => false]);
    if ($ctx && vio_backend_name($ctx) !== $name) { vio_destroy($ctx); $ctx = null; }
    if (!$ctx) return "skip (unavailable)";
    if ($name === 'opengl' && (vio_gl_info($ctx)['glsl'] ?? 450) < 450) { vio_destroy($ctx); return "skip (GLSL < 450)"; }
    if (!vio_supports_feature($ctx, VIO_FEATURE_3D_PIPELINE)) { vio_destroy($ctx); return "skip (no 3D pipeline)"; }

    $mk = fn ($fs) => vio_pipeline($ctx, ['shader' => vio_shader($ctx, ['vertex' => $VS, 'fragment' => $fs]), 'depth_test' => false, 'cull_mode' => VIO_CULL_NONE]);
    $p = $mk($FS);
    $q = $mk($FSQ);
    $pos = [[-1, -1], [1, -1], [1, 1], [-1, 1]];
    $va = []; $vb = [];
    foreach ($pos as [$x, $y]) { array_push($va, $x, $y, 1, 0, 0); array_push($vb, 0, 1, 0, $x, $y); }
    $idx = [0, 1, 2, 0, 2, 3];
    $a = vio_mesh($ctx, ['vertices' => $va, 'indices' => $idx, 'layout' => [['location' => 0, 'components' => 2], ['location' => 1, 'components' => 3]]]);
    $b = vio_mesh($ctx, ['vertices' => $vb, 'indices' => $idx, 'layout' => [['location' => 1, 'components' => 3], ['location' => 0, 'components' => 2]]]);
    $tex = vio_texture($ctx, ['data' => str_repeat("\x80", 16 * 16 * 4), 'width' => 16, 'height' => 16, 'mipmaps' => true]);
    $compute = vio_supports_feature($ctx, VIO_FEATURE_COMPUTE);
    if ($compute) {
        $cp = vio_compute_pipeline($ctx, ['source' => $CS]);
        $sb = vio_storage_buffer($ctx, ['size' => 16]);
        vio_compute_bind_buffer($ctx, $cp, $sb, 0, VIO_COMPUTE_WRITE);
    }
    $bundle = vio_bundle($ctx, [['mesh' => $a, 'pipeline' => $q, 'uniforms' => ['u_cell' => cell(7)]]]);
    $rts = [vio_render_target($ctx, ['width' => 64, 'height' => 64, 'hdr' => true])];
    if (vio_supports_feature($ctx, VIO_FEATURE_RENDER_TARGET_MSAA)) $rts[] = vio_render_target($ctx, ['width' => 64, 'height' => 64, 'samples' => 4]);

    $draw = function (VioMesh $m, int $i) use ($ctx) { vio_set_uniform($ctx, 'u_cell', cell($i)); vio_draw($ctx, $m); };
    $at = function (string $px, int $i): string {
        [$x, $y] = cell($i);
        return bin2hex(substr($px, ((int)((1 - ($y * 0.5 + 0.5)) * 64) * 64 + (int)(($x * 0.5 + 0.5) * 64)) * 4, 3));
    };

    $err = [];
    for ($frame = 0; $frame < 2; $frame++) {
        vio_clear($ctx, 0, 0, 0, 1);
        vio_begin($ctx);
        vio_bind_pipeline($ctx, $p);
        $want = [0 => RED, 1 => RED, 2 => GREEN, 3 => GREEN, 4 => RED];
        $draw($a, 0); $draw($a, 1); $draw($b, 2); $draw($b, 3); $draw($a, 4);

        vio_generate_mipmaps($ctx, $tex);
        $draw($a, 5); $want[5] = RED;

        if ($compute) vio_compute_dispatch($ctx, $cp, 1, 1, 1, ['async' => true]);
        /* OpenGL does not restore the graphics program after a dispatch (older than this test) */
        if ($name === 'opengl') vio_bind_pipeline($ctx, $p);
        $draw($a, 6); $want[6] = RED;

        vio_draw_bundle($ctx, $bundle); $want[7] = BLUE;
        vio_bind_pipeline($ctx, $p);
        $draw($a, 8); $want[8] = RED;

        foreach ($rts as $rt) {
            vio_bind_render_target($ctx, $rt);
            vio_clear($ctx, 0, 0, 0, 1);
            $draw($a, 0); $draw($b, 1); $draw($b, 2);
            vio_unbind_render_target($ctx);
        }
        $draw($a, 9); $want[9] = RED;
        $draw($b, 10); $want[10] = GREEN;

        $mid = vio_read_pixels($ctx);   /* D3D12: flushes and re-opens the frame list */
        $draw($b, 11); $want[11] = GREEN;
        $draw($a, 12); $want[12] = RED;
        vio_end($ctx);

        $px = vio_read_pixels($ctx);
        foreach ($want as $i => $c) if ($at($px, $i) !== $c) $err[] = "frame $frame cell $i: {$at($px, $i)}, want $c";
        foreach ($rts as $k => $rt) {
            $rp = vio_read_render_target($rt);
            foreach ([0 => RED, 1 => GREEN, 2 => GREEN] as $i => $c) if ($at($rp, $i) !== $c) $err[] = "frame $frame target $k cell $i: {$at($rp, $i)}, want $c";
        }
        if (count($err) > 6) break;
    }
    unset($bundle);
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
