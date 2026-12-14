<?php
/**
 * Micro-benchmark: 800 draws submitted one by one vs. as ONE vio_submit_packed() call.
 *
 * Measures the CPU time spent inside the submit calls only (hrtime around the calls, headless
 * target, backend native, default d3d12); vio_begin / vio_end / GPU time are outside the timed
 * region. Not part of the test suite.
 *
 *   php -d extension=vio examples/bench_submit_packed.php [backend=d3d12] [frames=200] [draws=800]
 *   php -d extension=vio examples/bench_submit_packed.php d3d12 1      # one-iteration smoke run
 */
$backend = $argv[1] ?? 'd3d12';
$frames  = max(1, (int) ($argv[2] ?? 200));
$draws   = max(1, (int) ($argv[3] ?? 800));
$W = 256; $H = 256;

$ctx = vio_create($backend, ['width' => $W, 'height' => $H, 'headless' => true, 'vsync' => false]);
if (!$ctx || vio_backend_name($ctx) !== $backend) { fwrite(STDERR, "backend $backend unavailable\n"); exit(1); }
if (!vio_supports_feature($ctx, VIO_FEATURE_PACKED_SUBMIT)) { fwrite(STDERR, "no VIO_FEATURE_PACKED_SUBMIT\n"); exit(1); }

$VS = "#version 450\nlayout(location=0) in vec2 aPos;\nuniform mat4 u_model;\nvoid main(){ gl_Position = u_model * vec4(aPos, 0.0, 1.0); }";
$FS = "#version 450\nlayout(location=0) out vec4 o;\nuniform vec4 u_tint;\nvoid main(){ o = u_tint; }";
$quad = vio_mesh($ctx, ['vertices' => [-1,-1, 1,-1, 1,1, -1,1], 'indices' => [0,1,2, 0,2,3], 'layout' => [VIO_FLOAT2]]);
$pipe = vio_pipeline($ctx, ['shader' => vio_shader($ctx, ['vertex' => $VS, 'fragment' => $FS]), 'depth_test' => false, 'cull_mode' => VIO_CULL_NONE]);

$tints = [];
for ($k = 0; $k < 8; $k++) $tints[] = ['u_tint' => [0.1 * $k, 1.0 - 0.1 * $k, 0.5, 1.0]];
$usets = array_map(fn($t) => vio_uniform_set($ctx, $t), $tints);

$blob = [];
$models = [];
for ($i = 0; $i < $draws; $i++) {
    $m = [0.01, 0, 0, 0, 0, 0.01, 0, 0, 0, 0, 1, 0, -0.95 + 0.05 * ($i % 40), -0.95 + 0.05 * intdiv($i, 40), 0, 1];
    $models[] = $m;
    array_push($blob, ...$m, ...[1, 0, 0, 0, 1, 0, 0, 0, 1]);
}
$records = '';
for ($i = 0; $i < $draws; $i++) {
    $records .= pack('CCvvvvvVVVVVgggx12', 0, 0, 0, $i === 0 ? 0 : 0xFFFF, $i % 8, 0xFFFF, 0xFFFF, 25 * $i, 0xFFFFFFFF, 0, 0, 0, 0.0, 0.0, 0.0);
}
$b = pack('g*', ...$blob);
$list = pack('VvvVV', 0x314B5056, 1, 0, $draws, strlen($b)) . $records . $b;
$tables = ['meshes' => [$quad], 'pipelines' => [$pipe], 'uniform_sets' => $usets];

function timed_frames(int $frames, VioContext $ctx, callable $submit): array {
    $t = [];
    for ($f = 0; $f < $frames; $f++) {
        vio_clear($ctx, 0.1, 0.1, 0.1, 1.0);
        vio_begin($ctx);
        $a = hrtime(true);
        $submit();
        $t[] = hrtime(true) - $a;
        vio_end($ctx);
    }
    sort($t);
    return $t;
}

$single = function () use ($ctx, $pipe, $quad, $models, $tints, $draws) {
    vio_bind_pipeline($ctx, $pipe);
    for ($i = 0; $i < $draws; $i++) {
        vio_set_uniforms($ctx, $tints[$i % 8]);
        vio_set_uniform($ctx, 'u_model', $models[$i]);
        vio_draw($ctx, $quad);
    }
};
$packed = function () use ($ctx, $list, $tables) { vio_submit_packed($ctx, $list, $tables); };

timed_frames(min(5, $frames), $ctx, $single);          // warm-up (shader/PSO creation, caches)
timed_frames(min(5, $frames), $ctx, $packed);
$a = timed_frames($frames, $ctx, $single);
$p = timed_frames($frames, $ctx, $packed);

$med = fn(array $t) => $t[intdiv(count($t), 2)] / 1000.0;
printf("backend %s, %d draws/frame, %d frames\n", $backend, $draws, $frames);
printf("one by one : median %.1f us/frame (%.3f us/draw)\n", $med($a), $med($a) / $draws);
printf("packed     : median %.1f us/frame (%.3f us/draw)\n", $med($p), $med($p) / $draws);
printf("ratio      : %.2fx\n", $med($a) / max(1e-9, $med($p)));
