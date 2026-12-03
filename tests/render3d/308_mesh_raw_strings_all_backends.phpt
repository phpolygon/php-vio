--TEST--
vio_mesh from raw strings: packed float32 'vertices' and packed uint16 / uint32 'indices' build the same mesh as the PHP arrays (index width, interleaved layout, adjacency, rendering); bad lengths, widths and out-of-range indices are rejected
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
/* A baked mesh already holds the vertex / index bytes; 'vertices' => string
 * (packed little-endian float32, interleaved per 'layout') and 'indices' =>
 * string ('index_type' declares the packed width, default uint32) are used in
 * place. The mesh must behave exactly like the array form. */
$W = 24;
/* position (vec3) + colour (vec3), interleaved */
$verts = [-0.9,-0.9,0, 1,0,0,   0.9,-0.9,0, 0,1,0,   0.9,0.9,0, 0,0,1,   -0.9,0.9,0, 1,1,0];
$idx = [0,1,2, 0,2,3];
$layout = [VIO_FLOAT3, VIO_FLOAT3];
$rawV = pack('g*', ...$verts);
$raw16 = pack('v*', ...$idx);
$raw32 = pack('V*', ...$idx);
/* the same quad as six unindexed vertices */
$flat = [];
foreach ($idx as $i) array_push($flat, ...array_slice($verts, $i * 6, 6));

function draw_px($ctx, $pipe, $mesh): string {
    vio_clear($ctx, 0, 0, 0, 1);
    vio_begin($ctx);
    vio_bind_pipeline($ctx, $pipe);
    vio_draw($ctx, $mesh);
    vio_end($ctx);
    return vio_read_pixels($ctx);
}

function run_backend(string $name): string {
    global $W, $verts, $idx, $layout, $rawV, $raw16, $raw32, $flat;
    $ctx = @vio_create($name, ["width" => $W, "height" => $W, "headless" => true, "vsync" => false]);
    if (!$ctx) return "skip (unavailable)";
    if (!vio_supports_feature($ctx, VIO_FEATURE_3D_PIPELINE)) { vio_destroy($ctx); return "skip (no 3D)"; }
    $fail = [];
    $fmt = $name === 'opengl' ? VIO_SHADER_GLSL_RAW : VIO_SHADER_GLSL;
    $vs = "#version 450\nlayout(location=0) in vec3 aPos;\nlayout(location=1) in vec3 aCol;\nlayout(location=0) out vec3 vCol;\n"
        . "void main(){ vCol = aCol; gl_Position = vec4(aPos, 1.0); }";
    $fs = "#version 450\nlayout(location=0) in vec3 vCol;\nlayout(location=0) out vec4 o;\nvoid main(){ o = vec4(vCol, 1.0); }";
    if ($name === 'opengl') {
        $vs = str_replace(['#version 450', 'layout(location=0) out vec3 vCol;'], ['#version 330 core', 'out vec3 vCol;'], $vs);
        $fs = str_replace(['#version 450', 'layout(location=0) in vec3 vCol;'], ['#version 330 core', 'in vec3 vCol;'], $fs);
    }
    $pipe = vio_pipeline($ctx, ['shader' => vio_shader($ctx, ['vertex' => $vs, 'fragment' => $fs, 'format' => $fmt]), 'depth_test' => false, 'cull_mode' => VIO_CULL_NONE]);

    $copyV = $rawV . '';
    $ref   = vio_mesh($ctx, ['vertices' => $verts, 'indices' => $idx, 'layout' => $layout]);
    $m16   = vio_mesh($ctx, ['vertices' => $rawV, 'indices' => $raw16, 'index_type' => VIO_INDEX_UINT16, 'layout' => $layout]);
    $m32   = vio_mesh($ctx, ['vertices' => $rawV, 'indices' => $raw32, 'layout' => $layout]);
    $mixA  = vio_mesh($ctx, ['vertices' => $rawV, 'indices' => $idx, 'layout' => $layout]);          // raw vertices, array indices
    $mixB  = vio_mesh($ctx, ['vertices' => $verts, 'indices' => $raw16, 'index_type' => VIO_INDEX_UINT16, 'layout' => $layout]);
    $mflat = vio_mesh($ctx, ['vertices' => pack('g*', ...$flat), 'layout' => $layout]);              // raw, unindexed
    $meshes = ['uint16' => $m16, 'uint32' => $m32, 'raw+array' => $mixA, 'array+raw' => $mixB, 'unindexed' => $mflat];
    if (!$ref || in_array(false, $meshes, true)) { vio_destroy($ctx); return "FAIL: a mesh was not created"; }
    if (vio_mesh_index_bytes($m16) !== 2) $fail[] = "raw uint16 indices should report 2, got " . vio_mesh_index_bytes($m16);
    if (vio_mesh_index_bytes($m32) !== 4) $fail[] = "raw uint32 indices should keep 4, got " . vio_mesh_index_bytes($m32);
    if (vio_mesh_index_bytes($mixA) !== 2) $fail[] = "array indices should narrow to 2, got " . vio_mesh_index_bytes($mixA);
    if (vio_mesh_index_bytes($mflat) !== 0) $fail[] = "unindexed mesh should report 0";

    $want = draw_px($ctx, $pipe, $ref);
    foreach ($meshes as $label => $m) {
        if (draw_px($ctx, $pipe, $m) !== $want) $fail[] = "$label raw mesh renders differently from the array mesh";
    }
    $o = ((int)($W / 2) * $W + (int)($W / 2)) * 4;
    if (ord($want[$o]) + ord($want[$o + 1]) + ord($want[$o + 2]) < 100) $fail[] = "reference quad is black in the centre";
    if ($copyV !== $rawV || strlen($raw16) !== 12) $fail[] = "source strings changed";

    /* Adjacency is built from a uint32 copy of the raw indices. */
    foreach (['uint16' => [$raw16, VIO_INDEX_UINT16, 2], 'uint32' => [$raw32, VIO_INDEX_UINT32, 4]] as $label => [$bytes, $type, $width]) {
        $adj = vio_mesh($ctx, ['vertices' => $rawV, 'indices' => $bytes, 'index_type' => $type, 'layout' => $layout, 'adjacency' => true]);
        if (!$adj) $fail[] = "adjacency from raw $label indices failed";
        elseif (vio_mesh_index_bytes($adj) !== $width) $fail[] = "adjacency $label index width " . vio_mesh_index_bytes($adj);
    }

    /* Rejections: each one a warning and false, no crash. */
    $warn = [];
    set_error_handler(function (int $no, string $msg) use (&$warn) { $warn[] = $msg; return true; });
    $bad = [
        'odd vertex bytes'           => ['vertices' => $rawV . "x", 'layout' => $layout],
        'not a vertex multiple'      => ['vertices' => pack('g*', 0, 0, 0, 1), 'layout' => $layout],
        'index out of range 16'      => ['vertices' => $rawV, 'indices' => pack('v*', 0, 1, 4), 'index_type' => VIO_INDEX_UINT16, 'layout' => $layout],
        'index out of range 32'      => ['vertices' => $rawV, 'indices' => pack('V*', 0, 1, 0xFFFFFFFF), 'layout' => $layout],
        'index bytes not a multiple' => ['vertices' => $rawV, 'indices' => $raw16 . "x", 'index_type' => VIO_INDEX_UINT16, 'layout' => $layout],
        'unknown index width'        => ['vertices' => $rawV, 'indices' => $raw16, 'index_type' => 3, 'layout' => $layout],
        'vertices of a wrong type'   => ['vertices' => 42, 'layout' => $layout],
        'no vertices'                => ['layout' => $layout],
        'empty vertex string'        => ['vertices' => '', 'layout' => $layout],
        'unusable layout'            => ['vertices' => $rawV, 'layout' => [['location' => 99, 'components' => 3]]],
    ];
    foreach ($bad as $label => $cfg) {
        $n = count($warn);
        $r = vio_mesh($ctx, $cfg);
        if ($r !== false) $fail[] = "$label: expected false";
        if (count($warn) === $n) $fail[] = "$label: expected a warning";
    }
    restore_error_handler();

    unset($ref, $m16, $m32, $mixA, $mixB, $mflat, $meshes, $adj, $pipe);
    vio_destroy($ctx);
    return $fail ? "FAIL\n  " . implode("\n  ", $fail) : "OK";
}

foreach (['opengl', 'd3d11', 'd3d12', 'metal', 'vulkan'] as $b) {
    echo "$b: ", run_backend($b), "\n";
}
echo "DONE\n";
?>
--EXPECTF--
opengl: %r(OK|skip \(.*\))%r
d3d11: %r(OK|skip \(.*\))%r
d3d12: %r(OK|skip \(.*\))%r
metal: %r(OK|skip \(.*\))%r
vulkan: %r(OK|skip \(.*\))%r
DONE
