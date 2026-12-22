--TEST--
Shader cache: a warm cache skips GLSL, HLSL and reflection translation (#169)
--EXTENSIONS--
vio
--SKIPIF--
<?php
$any = false;
foreach (['opengl', 'd3d11', 'd3d12', 'vulkan', 'metal'] as $b) {
    $c = @vio_create($b, ["width" => 8, "height" => 8, "headless" => true, "vsync" => false]);
    if ($c) { $any = true; vio_destroy($c); }
}
if (!$any) die("skip no GPU backend");
?>
--FILE--
<?php
/* vio_shader_cache_stats()['translations'] counts the translation steps that
 * really ran (glslang, SPIRV-Cross to HLSL, reflection). With a filled cache a
 * second context must run none of them and still produce the same shader:
 * same pixels, same uniforms by name, same reflection. */
const W = 16;

$vs = <<<'GLSL'
#version 450
layout(location = 0) in vec3 aPos;
layout(location = 0) out vec2 vUv;
uniform float u_scale;
void main() { vUv = aPos.xy * 0.5 + 0.5; gl_Position = vec4(aPos * u_scale, 1.0); }
GLSL;
$fs = <<<'GLSL'
#version 450
layout(location = 0) in vec2 vUv;
layout(location = 0) out vec4 o;
struct Light { vec3 color; float power; };
uniform Light u_lights[2];
uniform sampler2D u_first;
uniform sampler2D u_second;
void main() {
    o = vec4(u_lights[1].color * u_lights[1].power, 1.0) * texture(u_second, vUv)
      + vec4(texture(u_first, vUv).r, 0.0, 0.0, 0.0);
}
GLSL;

function px(string $p): array { $o = (8 * W + 8) * 4; return [ord($p[$o]), ord($p[$o + 1]), ord($p[$o + 2])]; }

function render($ctx, string $vs, string $fs): array {
    $shader = vio_shader($ctx, ['vertex' => $vs, 'fragment' => $fs, 'format' => VIO_SHADER_GLSL]);
    if (!$shader) return ['no shader', null];
    $pipe = vio_pipeline($ctx, ['shader' => $shader, 'depth_test' => false, 'cull_mode' => VIO_CULL_NONE]);
    $quad = vio_mesh($ctx, ['vertices' => [-1,-1,0, 1,-1,0, 1,1,0, -1,1,0], 'indices' => [0,1,2, 0,2,3], 'layout' => [VIO_FLOAT3]]);
    $black = vio_texture($ctx, ['data' => "\0\0\0\xff", 'width' => 1, 'height' => 1]);
    $white = vio_texture($ctx, ['data' => "\xff\xff\xff\xff", 'width' => 1, 'height' => 1]);
    vio_begin($ctx);
    vio_clear($ctx, 0, 0, 0, 1);
    vio_bind_pipeline($ctx, $pipe);
    vio_set_uniform($ctx, 'u_scale', 1.0);
    vio_set_uniform($ctx, 'u_lights[1].color', [0.0, 1.0, 1.0]);
    vio_set_uniform($ctx, 'u_lights[1].power', 1.0);
    vio_set_uniform($ctx, 'u_first', 3);
    vio_set_uniform($ctx, 'u_second', 1);
    vio_bind_texture($ctx, $black, 3);
    vio_bind_texture($ctx, $white, 1);
    vio_draw($ctx, $quad);
    vio_end($ctx);
    return [px(vio_read_pixels($ctx)), vio_shader_reflect($shader)];
}

function translations(): int { return vio_shader_cache_stats()['translations']; }

function run_backend(string $name, string $dir, string $vs, string $fs): string {
    $opts = ["width" => W, "height" => W, "headless" => true, "vsync" => false, "shader_cache" => $dir];
    $ctx = @vio_create($name, $opts);
    if (!$ctx) return "skip (unavailable)";
    if (!vio_supports_feature($ctx, VIO_FEATURE_3D_PIPELINE)) { vio_destroy($ctx); return "skip (no 3D)"; }
    foreach (glob($dir . '/*') ?: [] as $f) @unlink($f);
    $fail = [];
    $t0 = translations();
    [$cold, $coldReflect] = render($ctx, $vs, $fs);
    vio_destroy($ctx);
    if ($cold !== [0, 255, 255]) $fail[] = "cold draw " . json_encode($cold);
    if (translations() <= $t0) $fail[] = "cold run counted no translation";

    $ctx = vio_create($name, $opts);
    $t1 = translations();
    [$warm, $warmReflect] = render($ctx, $vs, $fs);
    if (translations() !== $t1) $fail[] = "warm run still translated " . (translations() - $t1) . " times";
    if ($warm !== $cold) $fail[] = "warm draw " . json_encode($warm);
    if ($warmReflect !== $coldReflect) $fail[] = "warm reflection differs";

    /* Another source is another entry. */
    $t2 = translations();
    [$other] = render($ctx, $vs, str_replace('* texture(u_second, vUv)', '* texture(u_second, vUv) * 0.0', $fs));
    if (translations() <= $t2) $fail[] = "changed source was served from the cache";
    if ($other !== [0, 0, 0]) $fail[] = "changed source draw " . json_encode($other);
    vio_destroy($ctx);

    /* A large source must stay cheap to look up (the key once took quadratic
     * time: a minute for this one). */
    $big = $fs . "\n/* " . str_repeat('padding ', 64000) . "*/\n";
    $ctx = vio_create($name, $opts);
    render($ctx, $vs, $big);
    vio_destroy($ctx);
    $ctx = vio_create($name, $opts);
    $start = hrtime(true);
    [$bigWarm] = render($ctx, $vs, $big);
    $seconds = (hrtime(true) - $start) / 1e9;
    if ($bigWarm !== $cold) $fail[] = "large source draw " . json_encode($bigWarm);
    if ($seconds > 10.0) $fail[] = sprintf("large source took %.1f s warm", $seconds);
    vio_destroy($ctx);

    /* Damaged entries are ignored: truncated and bit-flipped. */    foreach (['truncate', 'flip'] as $damage) {
        foreach (glob($dir . '/*.vtc') ?: [] as $f) {
            $d = file_get_contents($f);
            if ($damage === 'truncate') $d = substr($d, 0, intdiv(strlen($d), 2));
            else $d[strlen($d) - 1] = chr(ord($d[strlen($d) - 1]) ^ 0x5a);
            file_put_contents($f, $d);
        }
        $ctx = vio_create($name, $opts);
        $t3 = translations();
        [$after] = render($ctx, $vs, $fs);
        if (translations() <= $t3) $fail[] = "$damage: damaged entry was used";
        if ($after !== $cold) $fail[] = "$damage: draw " . json_encode($after);
        vio_destroy($ctx);
    }
    return $fail ? "FAIL\n  " . implode("\n  ", $fail) : "OK";
}

$dir = sys_get_temp_dir() . '/vio-translation-cache-' . getmypid();
@mkdir($dir);
foreach (['opengl', 'd3d11', 'd3d12', 'vulkan', 'metal'] as $b) {
    echo "$b: ", run_backend($b, $dir, $vs, $fs), "\n";
}
foreach (glob($dir . '/*') ?: [] as $f) @unlink($f);
@rmdir($dir);
echo "DONE\n";
?>
--EXPECTREGEX--
opengl: (OK|skip \([^)]*\))
d3d11: (OK|skip \([^)]*\))
d3d12: (OK|skip \([^)]*\))
vulkan: (OK|skip \([^)]*\))
metal: (OK|skip \([^)]*\))
DONE
