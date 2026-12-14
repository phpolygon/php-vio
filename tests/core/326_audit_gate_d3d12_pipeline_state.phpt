--TEST--
Audit gate: D3D12 sets pipeline states through vio_d3d12_set_pso() only, and every other change of a command list's state is followed by vio_d3d12_forget_pso()
--EXTENSIONS--
vio
--SKIPIF--
<?php
if (!is_file(__DIR__ . '/../../src/vio_2d.c')) die('skip source tree not available (installed extension)');
?>
--FILE--
<?php
/* apply_mesh_layout skips SetPipelineState when the command list already holds
 * that state. That is only right while vio knows what the list holds: a direct
 * call would leave the tracked value stale and a later draw would keep a foreign
 * pipeline state. */
$root = __DIR__ . '/../../';
$files = ['php_vio.c'];
foreach (new RecursiveIteratorIterator(new RecursiveDirectoryIterator($root . 'src', FilesystemIterator::SKIP_DOTS)) as $f) {
    if (preg_match('/\.(c|h|cpp)$/', $f->getFilename())) $files[] = 'src/' . str_replace('\\', '/', substr($f->getPathname(), strlen($root . 'src') + 1));
}

$direct = [];
$unforgotten = [];
foreach ($files as $file) {
    $code = preg_replace('#/\*.*?\*/#s', '', file_get_contents($root . $file));
    $lines = preg_split('/\R/', preg_replace('#//[^\n]*#', '', $code));
    foreach ($lines as $n => $line) {
        if (preg_match('/GraphicsCommandList\d*_SetPipelineState\s*\(/', $line)) $direct[] = $file;
        /* calls that change the state without naming a pipeline state object */
        if (preg_match('/GraphicsCommandList\d*_(SetPipelineState1|SetProgram|ExecuteBundle|ClearState)\s*\(|GraphicsCommandList\d*_Reset\s*\(\s*vio_d3d12\.cmd_list\b|vio_d3d12\.cmd_list\s*=[^=]|vio_upscale_dispatch_native\s*\(\s*upscaler\b/', $line, $m)
            && str_starts_with($file, 'src/backends/d3d12/')) {
            $next = implode("\n", array_slice($lines, $n + 1, 3));
            /* the upscaler is followed by the graphics restore, which forgets first */
            $want = str_starts_with($m[0], 'vio_upscale') ? 'd3d12_restore_graphics_state_after_compute(' : 'vio_d3d12_forget_pso(';
            if (!str_contains($next, $want)) $unforgotten[] = "$file: " . trim($line);
        }
    }
}

echo "direct SetPipelineState: ", $direct === ['src/backends/d3d12/vio_d3d12.h'] ? "OK (only the helper)" : "FAIL " . implode(', ', $direct), "\n";
echo "other state changes: ", $unforgotten ? "FAIL\n  " . implode("\n  ", $unforgotten) : "OK", "\n";
$src = file_get_contents($root . 'src/backends/d3d12/vio_d3d12.c');
$restore = strstr($src, "static void d3d12_restore_graphics_state_after_compute(void)\r\n{") ?: strstr($src, "static void d3d12_restore_graphics_state_after_compute(void)\n{");
echo "restore forgets first: ", preg_match('/^[^\n]*\n\{\s*vio_d3d12_forget_pso\(\);/', (string)$restore) ? "OK" : "FAIL", "\n";
?>
--EXPECT--
direct SetPipelineState: OK (only the helper)
other state changes: OK
restore forgets first: OK
