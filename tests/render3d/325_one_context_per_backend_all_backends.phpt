--TEST--
One live context per D3D / Vulkan / Metal backend: a second one is refused, the first keeps working
--EXTENSIONS--
vio
--FILE--
<?php
/* These backends hold one device per process. A second context used to initialise
 * over the first: D3D12 hung, D3D11 and D3D12 crashed once one of the two was
 * destroyed, Vulkan stopped delivering pixels. OpenGL keeps allowing it (065). */
$opts = ['width' => 16, 'height' => 16, 'headless' => true];

$warned = [];
set_error_handler(function (int $no, string $msg) use (&$warned) { $warned[] = $msg; return true; });
$create = function (string $name, array $extra = []) use ($opts, &$warned) {
    $warned = [];
    return vio_create($name, $opts + $extra);
};
$red = function (VioContext $c, float $r): int {
    vio_clear($c, $r, 0, 0, 1);
    vio_begin($c);
    vio_end($c);
    return ord(vio_read_pixels($c)[0]);
};

function run_backend(string $name, Closure $create, Closure $red, array &$warned): string
{
    $a = $create($name);
    if (!$a) return 'skip (unavailable)';
    if (vio_backend_name($a) !== $name) { vio_destroy($a); return 'skip (unavailable)'; }
    $fail = [];
    for ($i = 0; $i < 3; $i++) $red($a, 1.0);   // the D3D12 hang needed presented frames

    if ($create($name) !== false) $fail[] = 'second context was created';
    if (!str_contains(implode('|', $warned), 'only one per backend')) $fail[] = 'no warning for the second context';
    if ($red($a, 1.0) !== 255) $fail[] = 'first context changed after the refusal';

    vio_destroy($a);
    $b = $create($name);
    if (!$b) return 'FAIL: no context after vio_destroy';
    if (abs($red($b, 0.5) - 128) > 1) $fail[] = 'the context after vio_destroy does not render';

    /* Dropping the last reference releases it too. */
    unset($b);
    $c = $create($name);
    if (!$c) return 'FAIL: no context after unset';
    if ($red($c, 1.0) !== 255) $fail[] = 'the context after unset does not render';
    vio_destroy($c);

    /* A create that fails part way through leaves nothing taken. */
    if ($create($name, ['adapter' => 999]) !== false) $fail[] = 'adapter 999 accepted';
    $d = $create($name);
    if (!$d) return 'FAIL: a failed create kept the backend taken';
    vio_destroy($d);

    return $fail ? 'FAIL: ' . implode('; ', $fail) : 'OK';
}

foreach (['d3d11', 'd3d12', 'metal', 'vulkan'] as $name) {
    echo "$name: ", run_backend($name, $create, $red, $warned), "\n";
}

$g1 = $create('opengl');
$g2 = $g1 && vio_backend_name($g1) === 'opengl' ? $create('opengl') : null;
echo 'opengl allows several: ', $g2 === null ? 'skip (unavailable)' : ($g2 ? 'yes' : 'no'), "\n";
$n1 = $create('null');
$n2 = $create('null');
echo 'null allows several: ', ($n1 && $n2 ? 'yes' : 'no'), "\n";
?>
--EXPECTF--
d3d11: %r(?:OK|skip \(.*\))%r
d3d12: %r(?:OK|skip \(.*\))%r
metal: %r(?:OK|skip \(.*\))%r
vulkan: %r(?:OK|skip \(.*\))%r
opengl allows several: %r(?:yes|skip \(unavailable\))%r
null allows several: yes
