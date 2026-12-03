--TEST--
vio_font 'em_size': shaped glyphs are rasterized per EM, matching the HarfBuzz advances; widths and baseline stay, the natural line pitch grows with the glyphs, on every backend
--DESCRIPTION--
The shaped path lays text out with HarfBuzz at $size pixels per EM but, by default,
rasterizes with stb_truetype's pixel-height scale ($size = hhea ascender -
descender), so the glyphs of a font like Arial or Inter come out smaller than the
room their advances reserve. ['em_size' => true] rasterizes per EM.

Checked per size, without and with the option: the rows a capital H covers (per
EM they match vio_text_bitmap(), which has always been per EM; by default they are
smaller by unitsPerEm / (ascender - descender)), the H standing on the same
baseline, identical measured widths and line counts, a natural line pitch (drawn
and measured) larger by the same factor as the glyphs, an identical height with an
explicit 'line_height', a coverage and an SDF atlas, and 'em_size' => false
drawing exactly the default.
--EXTENSIONS--
vio
--INI--
memory_limit=512M
--SKIPIF--
<?php
if (!extension_loaded('vio')) die('skip vio not loaded');
if (!defined('VIO_HAS_SHAPING') || VIO_HAS_SHAPING !== 1) die('skip extension built without HarfBuzz (VIO_HAS_SHAPING=0)');
// Single sfnt files whose ascender - descender differs from unitsPerEm.
foreach (['C:\\Windows\\Fonts\\arial.ttf', '/System/Library/Fonts/Supplemental/Arial.ttf', '/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf', '/usr/share/fonts/dejavu/DejaVuSans.ttf', '/usr/share/fonts/TTF/DejaVuSans.ttf'] as $c) {
    if (is_file($c)) exit;
}
die('skip no suitable system font found');
?>
--FILE--
<?php
$path = null;
foreach (['C:\\Windows\\Fonts\\arial.ttf', '/System/Library/Fonts/Supplemental/Arial.ttf', '/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf', '/usr/share/fonts/dejavu/DejaVuSans.ttf', '/usr/share/fonts/TTF/DejaVuSans.ttf'] as $c) {
    if (is_file($c)) { $path = $c; break; }
}
const W = 256;
const H = 256;
const X = 8.0;
const BASE = 110.0;

/** unitsPerEm / (hhea ascender - descender) of a single sfnt font. */
function em_ratio(string $file): float
{
    $b = file_get_contents($file);
    $tables = [];
    for ($i = 0, $n = unpack('n', $b, 4)[1]; $i < $n; $i++) {
        $tables[substr($b, 12 + 16 * $i, 4)] = unpack('N', $b, 12 + 16 * $i + 8)[1];
    }
    $upem = unpack('n', $b, $tables['head'] + 18)[1];
    $asc = unpack('n', $b, $tables['hhea'] + 4)[1];
    $desc = unpack('n', $b, $tables['hhea'] + 6)[1] - 65536;
    return $upem / ($asc - $desc);
}

function frame(VioContext $ctx, VioFont $font, string $text): string
{
    for ($f = 0; $f < 2; $f++) {
        vio_begin($ctx);
        vio_clear($ctx, 0.0, 0.0, 0.0, 1.0);
        vio_text($ctx, $font, $text, X, BASE, ['color' => 0xFFFFFFFF]);
        vio_draw_2d($ctx);
        vio_end($ctx);
    }
    return (string) vio_read_pixels($ctx);
}

/** @return list<array{0: int, 1: int}> [first row, last row] of every band of inked rows, top down */
function bands(string $px): array
{
    $out = []; $start = null;
    for ($y = 0; $y <= H; $y++) {
        $ink = false;
        for ($x = 0; $y < H && $x < W; $x++) {
            if (ord($px[($y * W + $x) * 4 + 1]) > 96) { $ink = true; break; }
        }
        if ($ink && $start === null) $start = $y;
        if (!$ink && $start !== null) { $out[] = [$start, $y - 1]; $start = null; }
    }
    return $out;
}

var_dump(defined('VIO_HAS_FONT_EM_SIZE') && VIO_HAS_FONT_EM_SIZE === 1);

$ratio = em_ratio($path);
$face = vio_font_face($path);
$seen = [];
$problems = [];
foreach (['auto', 'metal', 'opengl', 'd3d11', 'd3d12', 'vulkan'] as $candidate) {
    $ctx = @vio_create($candidate, ['width' => W, 'height' => H, 'headless' => true]);
    if (!$ctx) continue;
    $name = vio_backend_name($ctx);
    if (in_array($name, $seen, true) || ($name === 'vulkan' && PHP_OS_FAMILY === 'Darwin')) {
        // MoltenVK headless draws the 2D batch at the display's content scale.
        vio_destroy($ctx);
        continue;
    }
    $seen[] = $name;

    foreach ([24.0, 48.0, 80.0] as $size) {
        $plain = vio_font($ctx, $path, $size);
        $off = vio_font($ctx, $path, $size, 1.0, ['em_size' => false]);
        $em = vio_font($ctx, $path, $size, 1.0, ['em_size' => true]);
        $sdf = vio_font($ctx, $path, $size, 1.0, ['em_size' => true, 'sdf' => true]);
        $at = "$name@$size";

        if (vio_font_info($plain)['em_size'] !== false || vio_font_info($off)['em_size'] !== false
            || vio_font_info($em)['em_size'] !== true || vio_font_info($sdf)['em_size'] !== true) {
            $problems[] = "$at: vio_font_info em_size";
        }

        // Cap height. vio_text_bitmap() rasterizes per EM.
        $cap = vio_text_bitmap($face, 'H', $size)['height'];
        $want = ['default' => [$plain, $cap * $ratio], 'em' => [$em, $cap], 'em+sdf' => [$sdf, $cap]];
        foreach ($want as $mode => [$font, $expected]) {
            $b = bands(frame($ctx, $font, 'H'));
            if (count($b) !== 1) { $problems[] = "$at $mode: H not drawn"; continue; }
            [$top, $bottom] = $b[0];
            $rows = $bottom - $top + 1;
            if (abs($rows - $expected) > 1.5) $problems[] = sprintf('%s %s: cap height %d, expected %.1f', $at, $mode, $rows, $expected);
            if (abs($bottom - (BASE - 1)) > 1) $problems[] = "$at $mode: H ends on row $bottom, baseline " . BASE;
        }
        if (frame($ctx, $plain, "Hg\xC3\x89") !== frame($ctx, $off, "Hg\xC3\x89")) $problems[] = "$at: 'em_size' => false differs from the default";

        // Advances and wrapping do not move; the natural line height follows the
        // glyphs, an explicit one is taken as given.
        $wrap = ['max_width' => $size * 4];
        foreach ([['AVAV To. office', []], ['one two three four five', $wrap], ["H\nH", []], ["H\nH", ['line_height' => $size * 2]]] as [$text, $opts]) {
            $a = vio_text_measure($plain, $text, $opts);
            foreach (['em' => $em, 'em+sdf' => $sdf] as $mode => $font) {
                $m = vio_text_measure($font, $text, $opts);
                if ($m['width'] !== $a['width'] || $m['lines'] !== $a['lines']) $problems[] = "$at $mode: width/lines of " . json_encode($text);
                if ($a['lines'] < 2) continue;
                $expected = isset($opts['line_height']) ? $a['height'] : $a['height'] / $ratio;
                if (abs($m['height'] - $expected) > 0.01) $problems[] = sprintf('%s %s: multi-line height %.2f, expected %.2f', $at, $mode, $m['height'], $expected);
            }
        }
        if ($size < 80.0) { // two lines of the largest size do not fit under the baseline
            $a = bands(frame($ctx, $plain, "H\nH"));
            $m = bands(frame($ctx, $em, "H\nH"));
            if (count($a) !== 2 || count($m) !== 2) $problems[] = "$at: two lines expected, got " . count($a) . ' / ' . count($m);
            elseif (abs(($m[1][1] - $m[0][1]) - ($a[1][1] - $a[0][1]) / $ratio) > 1.5) $problems[] = "$at: line pitch did not follow the glyphs";
        }

        // The single-line height is the ink extent, so it follows the glyphs.
        $ha = vio_text_measure($plain, 'H')['height'];
        $hm = vio_text_measure($em, 'H')['height'];
        if (abs($hm - $cap) > 1.5 || $hm <= $ha) $problems[] = "$at: single-line height $ha / $hm, cap $cap";
        unset($plain, $off, $em, $sdf);
    }
    vio_destroy($ctx);
}
echo $problems ? implode("\n", $problems) : 'OK', "\n";
?>
--EXPECT--
bool(true)
OK
