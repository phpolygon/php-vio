--TEST--
A freed VioTexture, VioBuffer or VioShader gives its GPU memory back (D3D11 / D3D12 / Vulkan / OpenGL), also when it is dropped mid-frame, while still bound to a compute pipeline or the fragment stage, or after its context is gone
--DESCRIPTION--
vio_texture, vio_storage_buffer and vio_shader release their backend objects
through the destroy_texture_obj / destroy_buffer_obj / destroy_shader_obj slots.
D3D11 set none of them and D3D12 only the texture one, so every such object that
lost its last reference stayed behind: 10 textures of 4 MB per round grew a
D3D11 process by 40 MB, 1000 storage buffers of 4 KB grew a D3D12 process by
68 MB, and every D3D11 context that had compiled a shader kept its device alive.

Memory part: textures and storage buffers are churned inside one context; on D3D
the headless context runs on WARP, whose resources live in process memory. The
process size also moves in steps without a leak behind them: measured on D3D12
with system WARP, one batch of 20 contexts shrank the process by 39 MB and a later
one grew it by 42 MB, and one CI run saw +145 MB where a rerun passed. So one
grown batch is not a leak: a leak grows with every batch, and only growth in three
batches in a row fails.

Lifetime part: releasing must not pull anything away that is still used. A buffer
and a storage image dropped after vio_compute_bind_* are still read and written by
the next dispatch, a buffer bound to the fragment stage survives its context, a
texture dropped after its draw is still shown by that frame, a render target's
attachment texture is borrowed, a pipeline keeps its shader.
--EXTENSIONS--
vio
--SKIPIF--
<?php
if (PHP_OS_FAMILY !== 'Windows' && PHP_OS_FAMILY !== 'Linux') die('skip no process memory reading here');
if (PHP_OS_FAMILY === 'Windows' && !function_exists('shell_exec')) die('skip shell_exec unavailable');
$any = false;
foreach (['d3d11', 'd3d12', 'vulkan', 'opengl'] as $b) {
    $c = @vio_create($b, ['width' => 8, 'height' => 8, 'headless' => true, 'vsync' => false]);
    if (!$c) continue;
    $any = $any || vio_backend_name($c) === $b;
    vio_destroy($c);
}
if (!$any) die('skip no GPU backend');
?>
--FILE--
<?php
const W = 16;
const SIDE = 1024;          // 1024 x 1024 RGBA8 = 4 MB
const BUF = 4194304;        // 4 MB storage buffer
const CHURN = 60;           // 240 MB of each kind

function process_bytes(): int {
    if (PHP_OS_FAMILY === 'Linux') {
        return preg_match('/^VmRSS:\s+(\d+) kB/m', (string)file_get_contents('/proc/self/status'), $m) ? $m[1] * 1024 : 0;
    }
    return (int)trim((string)shell_exec('powershell -NoProfile -NonInteractive -Command "(Get-Process -Id ' . getmypid() . ').PrivateMemorySize64"'));
}

/* Runs $batch until one run leaves the process within the limit; null then, else the smallest of three growths in MB. */
function sustained_growth(callable $batch): ?float {
    $grown = [];
    for ($try = 0; $try < 3; $try++) {
        $before = process_bytes();
        if ($before <= 0) return -1.0;
        $batch();
        $mb = (process_bytes() - $before) / 1048576;
        if ($mb <= 100) return null;
        $grown[] = $mb;
    }
    return min($grown);
}

function open_ctx(string $name) {
    $c = @vio_create($name, ['width' => W, 'height' => W, 'headless' => true, 'vsync' => false]);
    if ($c && vio_backend_name($c) !== $name) { vio_destroy($c); return null; }
    return $c ?: null;
}

const VS = "#version 450\nlayout(location=0) in vec3 aPos;\nlayout(location=0) out vec2 uv;\nvoid main(){ uv = aPos.xy * 0.5 + 0.5; gl_Position = vec4(aPos, 1.0); }";
const FS = "#version 450\nlayout(location=0) in vec2 uv;\nlayout(location=0) out vec4 o;\nlayout(binding=0) uniform sampler2D tex;\nvoid main(){ o = texture(tex, uv); }";

function quad($ctx) {
    return vio_mesh($ctx, ['vertices' => [-1,-1,0, 1,-1,0, 1,1,0, -1,1,0], 'indices' => [0, 1, 2, 0, 2, 3], 'layout' => [VIO_FLOAT3]]);
}

function pipe_for($ctx, string $fs = FS) {
    return vio_pipeline($ctx, ['shader' => vio_shader($ctx, ['vertex' => VS, 'fragment' => $fs]), 'depth_test' => false, 'cull_mode' => VIO_CULL_NONE]);
}

function green($ctx): bool {
    $p = vio_read_pixels($ctx);
    $o = ((W >> 1) * W + (W >> 1)) * 4;
    return ord($p[$o + 1]) > 200 && ord($p[$o]) < 60;
}

function drain($ctx): void {
    for ($i = 0; $i < 4; $i++) { vio_begin($ctx); vio_end($ctx); }
}

function memory(string $name): array {
    $ctx = open_ctx($name);
    $fail = [];
    $pixels = str_repeat("\x00\xff\x00\xff", SIDE * SIDE);
    $zero = str_repeat("\0", BUF);
    $mesh = quad($ctx);
    $pipe = pipe_for($ctx);
    $kinds = [
        'textures' => function (bool $draw) use ($ctx, $pixels, $mesh, $pipe): void {
            $t = vio_texture($ctx, ['width' => SIDE, 'height' => SIDE, 'data' => $pixels]);
            vio_clear($ctx, 0, 0, 0, 1);
            vio_begin($ctx);
            vio_bind_pipeline($ctx, $pipe);
            vio_bind_texture($ctx, $t, 0);
            if ($draw) vio_draw($ctx, $mesh);
            unset($t);                       // recorded, the frame has not ended
            vio_end($ctx);
        },
    ];
    if (vio_supports_feature($ctx, VIO_FEATURE_COMPUTE)) {
        $kinds['storage buffers'] = function () use ($ctx, $zero): void {
            $b = vio_storage_buffer($ctx, ['data' => $zero, 'stride' => 4]);
            vio_begin($ctx);
            vio_end($ctx);
            unset($b);
        };
    }
    foreach ($kinds as $kind => $once) {
        for ($i = 0; $i < 10; $i++) $once(true);    // warm up: rings, allocator pools
        drain($ctx);
        $grown = sustained_growth(function () use ($once, $ctx): void {
            for ($i = 0; $i < CHURN; $i++) $once(true);
            drain($ctx);
        });
        if ($grown !== null) {
            $fail[] = $grown < 0 ? "could not read the process size"
                : sprintf("every batch of %d dropped %s of 4 MB left at least %.0f MB behind", CHURN, $kind, $grown);
        }
        if ($kind === 'textures') {
            $once(true);                             // read right after the frame that drew and dropped it
            if (!green($ctx)) $fail[] = "the frame lost the texture that was dropped after its draw";
        }
    }
    unset($kinds, $once, $mesh, $pipe);
    vio_destroy($ctx);
    return $fail;
}

/* a context that compiled shaders must be gone completely once destroyed */
function contexts(string $name): array {
    $once = function (int $i) use ($name): void {
        $ctx = open_ctx($name);
        $keep = [];
        for ($n = 0; $n < 4; $n++) {
            $keep[] = vio_shader($ctx, ['vertex' => VS, 'fragment' => str_replace('texture(tex, uv)', 'texture(tex, uv) * ' . (1 + $n) . '.0', FS)]);
        }
        unset($keep);
        vio_destroy($ctx);
    };
    for ($i = 0; $i < 6; $i++) $once($i);
    $grown = sustained_growth(function () use ($once): void {
        for ($i = 0; $i < 20; $i++) $once($i);
    });
    return $grown === null ? [] : [sprintf("every batch of 20 destroyed contexts with 4 shaders each left at least %.0f MB behind", $grown)];
}

function lifetimes(string $name): array {
    $fail = [];
    $ctx = open_ctx($name);
    $mesh = quad($ctx);

    /* the pipeline keeps the shader that went out of scope inside pipe_for() */
    $pipe = pipe_for($ctx);
    $t = vio_texture($ctx, ['width' => 4, 'height' => 4, 'data' => str_repeat("\x00\xff\x00\xff", 16)]);
    $draw = function ($ctx, $pipe, $mesh, &$tex, bool $drop = false): void {
        vio_clear($ctx, 0, 0, 0, 1);
        vio_begin($ctx);
        vio_bind_pipeline($ctx, $pipe);
        vio_bind_texture($ctx, $tex, 0);
        vio_draw($ctx, $mesh);
        if ($drop) $tex = null;
        vio_end($ctx);
    };
    $draw($ctx, $pipe, $mesh, $t, true);
    if (!green($ctx)) $fail[] = "the frame lost the texture dropped after its draw";

    /* a render target's attachment is borrowed: dropping the wrapper keeps the target */
    $rt = vio_render_target($ctx, ['width' => W, 'height' => W]);
    for ($i = 0; $i < 3; $i++) {
        vio_begin($ctx);
        vio_bind_render_target($ctx, $rt);
        vio_clear($ctx, 0, 1, 0, 1);
        vio_unbind_render_target($ctx);
        vio_end($ctx);
        $att = vio_render_target_texture($rt);
        $draw($ctx, $pipe, $mesh, $att, true);
        if (!green($ctx)) { $fail[] = "the render target attachment is gone after its wrapper was dropped ($i)"; break; }
    }
    unset($att, $rt);

    if (vio_supports_feature($ctx, VIO_FEATURE_COMPUTE)) {
        /* bound, then dropped: the dispatch still reads and writes them */
        $cs = "#version 450\nlayout(local_size_x=1) in;\nlayout(std430, binding=0) readonly buffer I { uint a[]; };\nlayout(std430, binding=1) buffer O { uint b[]; };\nvoid main(){ b[0] = a[0] * 3u; }";
        $cp = vio_compute_pipeline($ctx, ['source' => $cs]);
        $out = vio_storage_buffer($ctx, ['size' => 16, 'stride' => 4]);
        $in = vio_storage_buffer($ctx, ['data' => pack('V4', 14, 0, 0, 0), 'stride' => 4]);
        vio_compute_bind_buffer($ctx, $cp, $in, 0, VIO_COMPUTE_READ);
        vio_compute_bind_buffer($ctx, $cp, $out, 1, VIO_COMPUTE_WRITE);
        unset($in);
        $noise = [];
        for ($i = 0; $i < 8; $i++) $noise[] = vio_storage_buffer($ctx, ['data' => pack('V4', 999, 0, 0, 0), 'stride' => 4]);
        vio_compute_dispatch($ctx, $cp, 1, 1, 1);
        vio_compute_wait($ctx);
        $got = unpack('V', vio_storage_buffer_read($ctx, $out))[1];
        if ($got !== 42) $fail[] = "a bound input buffer that was dropped reads $got instead of 42";
        /* rebinding a slot lets go of the old buffer, the pipeline outlives its bindings */
        $in = vio_storage_buffer($ctx, ['data' => pack('V4', 5, 0, 0, 0), 'stride' => 4]);
        vio_compute_bind_buffer($ctx, $cp, $in, 0, VIO_COMPUTE_READ);
        unset($in, $noise);
        vio_compute_dispatch($ctx, $cp, 1, 1, 1);
        vio_compute_wait($ctx);
        $got = unpack('V', vio_storage_buffer_read($ctx, $out))[1];
        if ($got !== 15) $fail[] = "a rebound input buffer reads $got instead of 15";
        unset($cp, $out);
    }

    /* bound to the fragment stage while the context goes away: the next context draws */
    if (vio_supports_feature($ctx, VIO_FEATURE_FRAGMENT_STORAGE)) {
        $s = vio_storage_buffer($ctx, ['data' => str_repeat("\0", 64), 'stride' => 4]);
        vio_bind_fragment_storage_buffer($ctx, $s, 1);
        unset($s);
    }
    $late = vio_texture($ctx, ['width' => 4, 'height' => 4, 'data' => str_repeat("\x00\xff\x00\xff", 16)]);
    $lateBuf = vio_supports_feature($ctx, VIO_FEATURE_COMPUTE) ? vio_storage_buffer($ctx, ['size' => 16, 'stride' => 4]) : null;
    $lateShader = vio_shader($ctx, ['vertex' => VS, 'fragment' => FS]);
    unset($mesh, $pipe, $draw, $t);
    vio_destroy($ctx);

    $ctx = open_ctx($name);
    $mesh = quad($ctx);
    $pipe = pipe_for($ctx);
    unset($late, $lateBuf, $lateShader);             // freed after their context is gone
    $t = vio_texture($ctx, ['width' => 4, 'height' => 4, 'data' => str_repeat("\x00\xff\x00\xff", 16)]);
    vio_clear($ctx, 0, 0, 0, 1);
    vio_begin($ctx);
    vio_bind_pipeline($ctx, $pipe);
    vio_bind_texture($ctx, $t, 0);
    vio_draw($ctx, $mesh);
    vio_end($ctx);
    if (!green($ctx)) $fail[] = "the second context does not draw";
    unset($t, $mesh, $pipe);
    vio_destroy($ctx);
    return $fail;
}

$only = getenv('VIO_TEST_ONLY_BACKEND') ?: null;
foreach (['d3d11', 'd3d12', 'vulkan', 'opengl'] as $b) {
    if ($only !== null && $only !== $b) continue;
    $c = open_ctx($b);
    if (!$c) { echo "$b: skip (unavailable)\n"; continue; }
    vio_destroy($c);
    $fail = array_merge(memory($b), contexts($b), lifetimes($b));
    echo "$b: ", $fail ? "FAIL\n  " . implode("\n  ", $fail) : "OK", "\n";
}
echo "DONE\n";
?>
--EXPECTF--
d3d11: %r(OK|skip \(.*\))%r
d3d12: %r(?:\[d3d12\] [^\r\n]*\r?\n)*(?:OK|skip \(.*\))%r
vulkan: %r(OK|skip \(.*\))%r
opengl: %r(OK|skip \(.*\))%r
DONE
