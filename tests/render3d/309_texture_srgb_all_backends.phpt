--TEST--
sRGB textures ('srgb' => true): vio_texture (data / file / array / stored and generated mips / BC1 / BC3 / BC7), vio_texture_ktx2 sRGB containers and vio_texture_load_async linearise in the sampler, mips are filtered in linear space, the default stays UNORM
--DESCRIPTION--
The render target is the (UNORM) headless backbuffer, so a sample reads back the
value the shader got: an sRGB texel 128 arrives as 55 (linear 0.2158), the same
byte without 'srgb' as 128. A black / white checker averaged in linear space is
stored as 188 and sampled as 128; a gamma-space average stores 128 and samples
as 55. Alpha is never converted. Every backend that opens, plus hardware D3D12
('d3d12_hw') where a GPU adapter exists.
--EXTENSIONS--
vio
--SKIPIF--
<?php
$any = false;
foreach (vio_backends() as $b) {
    if ($b === 'null') continue;
    $c = @vio_create($b, ["width" => 8, "height" => 8, "headless" => true, "vsync" => false]);
    if (!$c) continue;
    if (vio_supports_feature($c, VIO_FEATURE_3D_PIPELINE) && vio_supports_feature($c, VIO_FEATURE_TEXTURE_SRGB)) $any = true;
    vio_destroy($c);
}
if (!$any) die("skip no backend with sRGB textures");
?>
--FILE--
<?php
const W = 16;
function near(array $c, array $want, int $tol = 3): bool { foreach ($want as $i => $v) if (abs($c[$i] - $v) > $tol) return false; return true; }
function rgba(int $r, int $g, int $b, int $a, int $n): string { return str_repeat(chr($r) . chr($g) . chr($b) . chr($a), $n); }
/* 1-texel black / white checker, alpha following the colour. */
function checker(int $n): string {
    $s = '';
    for ($y = 0; $y < $n; $y++) for ($x = 0; $x < $n; $x++) $s .= (($x + $y) & 1) ? "\xFF\xFF\xFF\xFF" : "\x00\x00\x00\x00";
    return $s;
}
/* BC7 mode 6 block with both endpoints (v, v, v, v) and all indices 0; v even. */
function bc7_solid(int $v): string {
    $bits = '0000001';                                   // mode 6, LSB first
    $put = function (int $x, int $n) use (&$bits) { for ($i = 0; $i < $n; $i++) $bits .= ($x >> $i) & 1; };
    for ($i = 0; $i < 8; $i++) $put($v >> 1, 7);         // R0 R1 G0 G1 B0 B1 A0 A1
    $put(0, 2);                                          // P0 P1
    $bits = str_pad($bits, 128, '0');
    $out = '';
    foreach (str_split($bits, 8) as $byte) $out .= chr(bindec(strrev($byte)));
    return $out;
}
/* Minimal KTX2 writer (levels stored smallest-first, 8-byte aligned). */
function ktx2(int $vkFormat, int $w, int $h, array $levels, int $faces = 1): string {
    $n = count($levels);
    $hdr = "\xABKTX 20\xBB\r\n\x1A\n" . pack('V9', $vkFormat, 1, $w, $h, 0, 0, $faces, $n, 0);
    $dfdOff = 80 + $n * 24;
    $dfd = pack('V', 4);
    $dataStart = ($dfdOff + strlen($dfd) + 7) & ~7;
    $blob = '';
    $offsets = [];
    for ($l = $n - 1; $l >= 0; $l--) {
        while ((($dataStart + strlen($blob)) % 8) !== 0) $blob .= "\0";
        $offsets[$l] = $dataStart + strlen($blob);
        $blob .= $levels[$l];
    }
    $index = pack('V4', $dfdOff, strlen($dfd), 0, 0) . pack('P2', 0, 0);
    $lvl = '';
    for ($l = 0; $l < $n; $l++) $lvl .= pack('P3', $offsets[$l], strlen($levels[$l]), strlen($levels[$l]));
    return str_pad($hdr . $index . $lvl . $dfd, $dataStart, "\0") . $blob;
}
/* Uncompressed 32-bit TGA, top-left origin (stb_image reads it without zlib). */
function tga(int $w, int $h, string $rgba): string {
    $bgra = '';
    foreach (str_split($rgba, 4) as $p) $bgra .= $p[2] . $p[1] . $p[0] . $p[3];
    return pack('C3v2Cv4C2', 0, 0, 2, 0, 0, 0, 0, 0, $w, $h, 32, 0x28) . $bgra;
}
/* Run $make with warnings collected: [result, number of warnings]. */
function quiet(callable $make): array {
    $n = 0;
    set_error_handler(function () use (&$n) { $n++; return true; });
    $r = $make();
    restore_error_handler();
    return [$r, $n];
}

function run_backend(string $name, array $extra, string $tmp): string {
    $ctx = @vio_create($name, ["width" => W, "height" => W, "headless" => true, "vsync" => false] + $extra);
    if (!$ctx) return "skip (unavailable)";
    if ($name === 'opengl' && !in_array('GL_EXT_texture_sRGB', vio_gl_info($ctx)['extensions'] ?? ['GL_EXT_texture_sRGB'], true)) { vio_destroy($ctx); return "skip (no GL_EXT_texture_sRGB)"; }
    if (!vio_supports_feature($ctx, VIO_FEATURE_3D_PIPELINE) || !vio_supports_feature($ctx, VIO_FEATURE_TEXTURE_SRGB)) {
        vio_destroy($ctx);
        return "skip (no sRGB textures)";
    }
    $fail = [];
    $fmt = $name === 'opengl' ? VIO_SHADER_GLSL_RAW : VIO_SHADER_GLSL;
    $vs = "#version 330 core\nlayout(location=0) in vec3 aPos;\nvoid main(){ gl_Position = vec4(aPos, 1.0); }";
    /* o = (r, g, alpha): the third channel shows that alpha is not converted. */
    $fs2d = "#version 330 core\nuniform sampler2D u_tex; uniform float u_lod;\n"
          . "layout(location=0) out vec4 o;\nvoid main(){ vec4 t = textureLod(u_tex, vec2(0.5), u_lod); o = vec4(t.r, t.g, t.a, 1.0); }";
    $fsArr = "#version 330 core\nuniform sampler2DArray u_tex; uniform float u_layer; uniform float u_lod;\n"
           . "layout(location=0) out vec4 o;\nvoid main(){ vec4 t = textureLod(u_tex, vec3(0.5, 0.5, u_layer), u_lod); o = vec4(t.r, t.g, t.a, 1.0); }";
    $p2d  = vio_pipeline($ctx, ['shader' => vio_shader($ctx, ['vertex' => $vs, 'fragment' => $fs2d, 'format' => $fmt]), 'depth_test' => false]);
    $pArr = vio_pipeline($ctx, ['shader' => vio_shader($ctx, ['vertex' => $vs, 'fragment' => $fsArr, 'format' => $fmt]), 'depth_test' => false]);
    $quad = vio_mesh($ctx, ['vertices' => [-1,-1,0, 1,-1,0, 1,1,0, -1,1,0], 'indices' => [0,1,2, 0,2,3], 'layout' => [VIO_FLOAT3]]);

    $sample = static function ($tex, float $lod = 0.0, ?float $layer = null) use ($ctx, $quad, $p2d, $pArr): array {
        vio_clear($ctx, 0, 0, 0, 1);
        vio_begin($ctx);
        vio_bind_pipeline($ctx, $layer === null ? $p2d : $pArr);
        vio_set_uniform($ctx, 'u_tex', 0);
        vio_bind_texture($ctx, $tex, 0);
        vio_set_uniform($ctx, 'u_lod', $lod);
        if ($layer !== null) vio_set_uniform($ctx, 'u_layer', $layer);
        vio_draw($ctx, $quad);
        vio_end($ctx);
        $p = vio_read_pixels($ctx);
        $o = ((W >> 1) * W + (W >> 1)) * 4;
        return [ord($p[$o]), ord($p[$o + 1]), ord($p[$o + 2])];
    };
    $expect = function (string $label, $tex, array $want, float $lod = 0.0, ?float $layer = null, int $tol = 3) use (&$fail, $sample) {
        if (!($tex instanceof VioTexture)) { $fail[] = "$label: texture not created"; return; }
        $got = $sample($tex, $lod, $layer);
        if (!near($got, $want, $tol)) $fail[] = "$label: " . json_encode($got) . ", want " . json_encode($want);
    };

    $LIN = [55, 55, 128];     // sRGB (128,128,128, a=128) sampled
    $RAW = [128, 128, 128];

    /* 1. 'data', plain 2D. */
    $grey = rgba(128, 128, 128, 128, 16);
    $cfg = ['data' => $grey, 'width' => 4, 'height' => 4];
    $expect('default', vio_texture($ctx, $cfg), $RAW);
    $expect('srgb false', vio_texture($ctx, $cfg + ['srgb' => false]), $RAW);
    $expect('srgb data', vio_texture($ctx, $cfg + ['srgb' => true]), $LIN);
    $expect('srgb nearest clamp aniso', vio_texture($ctx, $cfg + ['srgb' => true, 'filter' => VIO_FILTER_NEAREST, 'wrap' => VIO_WRAP_CLAMP, 'anisotropy' => 4]), $LIN);

    /* 2. 'file'. */
    file_put_contents($tmp, tga(4, 4, $grey));
    $expect('file', vio_texture($ctx, ['file' => $tmp]), $RAW);
    $expect('srgb file', vio_texture($ctx, ['file' => $tmp, 'srgb' => true]), $LIN);

    /* 3. Generated mips (plain path): linear average. */
    $chk = ['data' => checker(8), 'width' => 8, 'height' => 8, 'mipmaps' => true];
    $unorm = vio_texture($ctx, $chk);
    $expect('unorm mip 1', $unorm, [128, 128, 128], 1.0);
    $mipped = vio_texture($ctx, $chk + ['srgb' => true]);
    $expect('srgb mip 1', $mipped, [128, 128, 128], 1.0);
    $expect('srgb mip 3', $mipped, [128, 128, 128], 3.0);

    /* 4. Update level 0, regenerate: outside and inside a frame. */
    if ($mipped instanceof VioTexture) {
        foreach (['outside a frame' => false, 'inside a frame' => true] as $label => $inFrame) {
            if (!vio_texture_update($ctx, $mipped, rgba(128, 128, 128, 128, 64))) { $fail[] = "update refused"; continue; }
            if ($inFrame) vio_begin($ctx);
            vio_generate_mipmaps($ctx, $mipped);
            if ($inFrame) vio_end($ctx);
            $expect("regenerated flat $label", $mipped, $LIN, 3.0);
            vio_texture_update($ctx, $mipped, checker(8));
            if ($inFrame) vio_begin($ctx);
            vio_generate_mipmaps($ctx, $mipped);
            if ($inFrame) vio_end($ctx);
            $expect("regenerated checker $label", $mipped, [128, 128, 128], 3.0);
        }
    }

    /* 5. Stored chain and texture arrays (descriptor path). */
    $stored = vio_texture($ctx, ['data' => rgba(255, 0, 0, 255, 4) . rgba(128, 128, 128, 128, 1), 'width' => 2, 'height' => 2,
                                 'mip_levels' => 2, 'filter' => VIO_FILTER_NEAREST, 'srgb' => true]);
    $expect('stored level 0', $stored, [255, 0, 255]);
    $expect('stored level 1', $stored, $LIN, 1.0);
    if (vio_supports_feature($ctx, VIO_FEATURE_TEXTURE_ARRAY)) {
        $arr = vio_texture($ctx, ['data' => checker(8) . rgba(128, 128, 128, 128, 64), 'width' => 8, 'height' => 8,
                                  'layers' => 2, 'mipmaps' => true, 'srgb' => true]);
        $expect('array layer 0 mip 3', $arr, [128, 128, 128], 3.0, 0.0);
        $expect('array layer 1 mip 0', $arr, $LIN, 0.0, 1.0);
        $expect('array layer 1 mip 3', $arr, $LIN, 3.0, 1.0);
    }

    /* 6. Block compressed: BC1 / BC3 (grey 132,130,132 -> 59,57), BC7 (128 -> 55). */
    $bc1 = "\x10\x84\x10\x84\x00\x00\x00\x00";
    $bc3 = "\x80\x80\x00\x00\x00\x00\x00\x00" . $bc1;
    $bc7 = bc7_solid(128);
    if (vio_supports_feature($ctx, VIO_FEATURE_TEXTURE_COMPRESSION_BC)) {
        $bc = fn(string $d, int $f, bool $s) => vio_texture($ctx, ['data' => $d, 'width' => 4, 'height' => 4, 'format' => $f, 'srgb' => $s]);
        $expect('BC1 unorm', $bc($bc1, VIO_FORMAT_BC1, false), [132, 130, 255]);
        $expect('BC1 srgb', $bc($bc1, VIO_FORMAT_BC1, true), [59, 57, 255]);
        $expect('BC3 unorm', $bc($bc3, VIO_FORMAT_BC3, false), [132, 130, 128]);
        $expect('BC3 srgb', $bc($bc3, VIO_FORMAT_BC3, true), [59, 57, 128]);
        $expect('BC7 unorm', $bc($bc7, VIO_FORMAT_BC7, false), $RAW);
        $expect('BC7 srgb', $bc($bc7, VIO_FORMAT_BC7, true), $LIN);
        foreach ([132 => [$bc1, [59, 57]], 134 => [$bc1, [59, 57]], 138 => [$bc3, [59, 57]], 146 => [$bc7, [55, 55]]] as $vk => [$d, $rg]) {
            $f = ktx2($vk, 4, 4, [$d]);
            $expect("KTX2 $vk srgb", vio_texture_ktx2($ctx, $f, ['srgb' => true]), $rg);
            $k = vio_texture_ktx2($ctx, $f);
            if (!($k instanceof VioTexture) || $sample($k)[0] < 125) $fail[] = "KTX2 $vk without the option must stay UNORM";
        }
        foreach ([VIO_FORMAT_BC4, VIO_FORMAT_BC5] as $f) {
            [$r, $n] = quiet(fn() => vio_texture($ctx, ['data' => $bc3, 'width' => 4, 'height' => 4, 'format' => $f, 'srgb' => true]));
            if ($r !== false || !$n) $fail[] = "format $f has no sRGB variant and must be refused";
        }
    }

    /* 7. KTX2 RGBA8: the sRGB container is honoured only with the option, a UNORM one stays linear. */
    $k43 = ktx2(43 /* R8G8B8A8_SRGB */, 4, 4, [$grey]);
    $k37 = ktx2(37 /* R8G8B8A8_UNORM */, 4, 4, [$grey]);
    $expect('KTX2 43', vio_texture_ktx2($ctx, $k43), $RAW);
    $expect('KTX2 43 srgb false', vio_texture_ktx2($ctx, $k43, ['srgb' => false]), $RAW);
    $expect('KTX2 43 srgb', vio_texture_ktx2($ctx, $k43, ['srgb' => true]), $LIN);
    $expect('KTX2 37 srgb', vio_texture_ktx2($ctx, $k37, ['srgb' => true]), $RAW);
    $two = ktx2(43, 2, 2, [rgba(255, 0, 0, 255, 4), rgba(128, 128, 128, 128, 1)]);
    $expect('KTX2 stored level 1', vio_texture_ktx2($ctx, $two, ['srgb' => true, 'filter' => VIO_FILTER_NEAREST]), $LIN, 1.0);
    $expect('KTX2 mip_offset', vio_texture_ktx2($ctx, $two, ['srgb' => true, 'mip_offset' => 1]), $LIN);
    $expect('KTX2 generated mips', vio_texture_ktx2($ctx, ktx2(43, 8, 8, [checker(8)]), ['srgb' => true, 'mipmaps' => true]), [128, 128, 128], 3.0);
    $cube = ktx2(43, 4, 4, [str_repeat($grey, 6)], 6);
    [$r, $n] = quiet(fn() => vio_texture_ktx2($ctx, $cube, ['srgb' => true]));
    if ($r !== false || !$n) $fail[] = "KTX2 sRGB cubemap with 'srgb' must be refused";
    if (vio_supports_feature($ctx, VIO_FEATURE_CUBEMAP) && !(vio_texture_ktx2($ctx, $cube) instanceof VioCubemap)) $fail[] = "KTX2 sRGB cubemap without the option must load as before";

    /* 8. 'storage' cannot be sRGB. */
    [$r, $n] = quiet(fn() => vio_texture($ctx, $cfg + ['srgb' => true, 'storage' => true]));
    if ($r !== false || !$n) $fail[] = "storage + srgb must be refused";

    /* 9. Async load: the option travels in the poll result, which vio_texture takes as is. */
    foreach ([false, true] as $srgb) {
        $h = $srgb ? vio_texture_load_async($tmp, ['srgb' => true]) : vio_texture_load_async($tmp);
        $res = null;
        for ($i = 0; $i < 2000 && ($res = vio_texture_load_poll($h)) === null; $i++) usleep(1000);
        if (!is_array($res)) { $fail[] = "async load failed"; continue; }
        if (array_key_exists('srgb', $res) !== $srgb) $fail[] = "async result keys " . implode(',', array_keys($res));
        $expect('async ' . ($srgb ? 'srgb' : 'default'), vio_texture($ctx, $res), $srgb ? $LIN : $RAW);
    }

    vio_destroy($ctx);
    return $fail ? "FAIL\n  " . implode("\n  ", $fail) : "OK";
}

$tmp = __DIR__ . '/309_srgb_tmp.tga';
foreach (['opengl', 'd3d11', 'd3d12', 'metal', 'vulkan'] as $b) {
    echo "$b: ", run_backend($b, [], $tmp), "\n";
}
/* Hardware D3D12 (headless WARP is the default): only where a GPU adapter exists. */
$hw = @vio_create('d3d12', ['width' => 4, 'height' => 4, 'headless' => true, 'headless_hardware' => true]);
$gpu = false;
if ($hw) {
    $gpu = !str_contains((string)(vio_gpu_info()['name'] ?? ''), 'Basic Render');
    vio_destroy($hw);
}
echo "d3d12_hw: ", $gpu ? run_backend('d3d12', ['headless_hardware' => true], $tmp) : "skip (no GPU adapter)", "\n";
echo "DONE\n";
?>
--CLEAN--
<?php @unlink(__DIR__ . '/309_srgb_tmp.tga'); ?>
--EXPECTF--
opengl: %r(OK|skip \(.*\))%r
d3d11: %r(OK|skip \(.*\))%r
d3d12: %r(OK|skip \(.*\))%r
metal: %r(OK|skip \(.*\))%r
vulkan: %r(OK|skip \(.*\))%r
d3d12_hw: %r(OK|skip \(.*\))%r
DONE
