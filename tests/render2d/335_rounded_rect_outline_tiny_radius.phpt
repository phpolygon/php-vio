--TEST--
vio_rounded_rect outline with a radius below half the line width keeps all four edges at full width, radius 0 is a rectangle (#167), on every backend
--EXTENSIONS--
vio
--FILE--
<?php
const W = 800;
const H = 260;
const BOX = 40;

$cases = [];
foreach ([1, 2] as $lw)
    foreach ([0.0, 0.5, 1.0, 2.0, 2.5, 3.0] as $radius)
        foreach ([0.0, 0.25, 0.5, 0.75] as $offset) $cases[] = [$lw, $radius, $offset];
foreach ([0.0, 2.0] as $radius)
    foreach ([0.0, 0.5] as $offset) $cases[] = [8, $radius, $offset];

// The wide strokes (the last row) get twice the spacing: their scanlines must not reach a neighbour.
$origin = fn(int $k): array => [10 + ($k % 16) * ($k < 48 ? 48 : 96), 10 + intdiv($k, 16) * 60];

foreach (['opengl', 'd3d11', 'd3d12', 'vulkan', 'metal'] as $backend) {
    $ctx = @vio_create($backend, ['width' => W, 'height' => H, 'headless' => true, 'vsync' => false]);
    if ($ctx && vio_backend_name($ctx) !== $backend) { vio_destroy($ctx); $ctx = null; }
    if (!$ctx) { echo "$backend: skip (unavailable)\n"; continue; }

    vio_clear($ctx, 0, 0, 0, 1);
    vio_begin($ctx);
    foreach ($cases as $k => [$lw, $radius, $offset]) {
        [$x, $y] = $origin($k);
        vio_rounded_rect($ctx, $x + $offset, $y + $offset, BOX, BOX, $radius,
            ['color' => 0xFFFFFFFF, 'outline' => true, 'line_width' => $lw]);
    }
    vio_draw_2d($ctx);
    vio_end($ctx);
    $pixels = vio_read_pixels($ctx);
    $lit = fn(int $x, int $y): int => ord($pixels[($y * W + $x) * 4]) > 127 ? 1 : 0;

    $fail = [];
    foreach ($cases as $k => [$lw, $radius, $offset]) {
        [$x, $y] = $origin($k);
        $mid = BOX / 2;
        $reach = intdiv($lw, 2) + 2;
        $width = ['top' => 0, 'bottom' => 0, 'left' => 0, 'right' => 0];
        for ($d = -$reach; $d <= $reach; $d++) {
            $width['top'] += $lit($x + $mid, $y + $d);
            $width['bottom'] += $lit($x + $mid, $y + BOX + $d);
            $width['left'] += $lit($x + $d, $y + $mid);
            $width['right'] += $lit($x + BOX + $d, $y + $mid);
        }
        $name = "lw=$lw r=$radius offset=$offset";
        foreach ($width as $edge => $n) {
            if ($n !== $lw) $fail[] = "$name: $edge edge is $n px";
        }
        if ($radius == 0.0) { // a rectangle: square corners outside and inside
            $area = 0;
            for ($py = $y - 4; $py < $y + BOX + 8; $py++)
                for ($px = $x - 4; $px < $x + BOX + 4; $px++) $area += $lit($px, $py);
            $want = 4 * BOX * $lw;
            if ($area !== $want) $fail[] = "$name: ring covers $area px instead of $want";
        }
    }
    echo "$backend: ", $fail ? "FAIL (" . count($fail) . ")\n  " . implode("\n  ", array_slice($fail, 0, 12)) : "OK", "\n";
    vio_destroy($ctx);
}
echo "DONE\n";
?>
--EXPECTF--
opengl: %r(OK|skip \(.*\))%r
d3d11: %r(OK|skip \(.*\))%r
d3d12: %r(OK|skip \(.*\))%r
vulkan: %r(OK|skip \(.*\))%r
metal: %r(OK|skip \(.*\))%r
DONE
