--TEST--
Win32: a vio window re-parented into a vio window of ANOTHER process survives: the message pump must not read the foreign window's GWLP_USERDATA (a pointer valid only in the other process) and keeps rendering
--EXTENSIONS--
vio
--SKIPIF--
<?php
if (PHP_OS_FAMILY !== 'Windows') die('skip Win32 only');
$ffi = false;
foreach ([PHP_EXTENSION_DIR . '/php_ffi.dll', dirname(PHP_BINARY) . '/ext/php_ffi.dll'] as $f) if (is_file($f)) $ffi = true;
if (!$ffi && !extension_loaded('ffi')) die('skip ffi extension not available');
$ctx = @vio_create('auto', ['width' => 64, 'height' => 48, 'headless' => true]);
if (!$ctx || !vio_native_window_handle($ctx)) die('skip no native window (no desktop session)');
?>
--CONFLICTS--
win32_window_parenting
--FILE--
<?php
/* Host (this process) owns a vio window; a child PHP process creates its own vio window and SetParent()s it
 * into the host's window, then renders frames. Both windows share the vio window class, so the child's
 * GA_ROOT lookup lands on a window whose GWLP_USERDATA is a pointer into THIS process. */
$child = <<<'PHP'
<?php
$ctx = @vio_create('auto', ['width' => 64, 'height' => 48, 'headless' => true]);
$win = vio_native_window_handle($ctx);
$u = FFI::cdef('intptr_t SetParent(intptr_t child, intptr_t parent); intptr_t GetAncestor(intptr_t w, unsigned flags); intptr_t GetWindowLongPtrW(intptr_t w, int idx); intptr_t SetWindowLongPtrW(intptr_t w, int idx, intptr_t v); int PostMessageW(intptr_t w, unsigned msg, uintptr_t wp, intptr_t lp);', 'user32.dll');
$host = (int)getenv('VIO_TEST_HOST_HWND');
echo "created\n";
/* what an embedding host does: re-parent the top-level window and make it a real child window */
$u->SetParent($win, $host);
$style = $u->GetWindowLongPtrW($win, -16);
$u->SetWindowLongPtrW($win, -16, ($style & ~0x80000000) | 0x40000000);   /* - WS_POPUP + WS_CHILD */
echo 'rooted in host ', (int)($u->GetAncestor($win, 2 /* GA_ROOT */) === $host), "\n";
$frames = 0;
for ($i = 0; $i < 60; $i++) {
    $u->PostMessageW($win, 0x0400 /* WM_USER: reaches the pump's window lookup */, 0, 0);
    vio_begin($ctx);
    vio_clear($ctx, 0.2, 0.4, 0.6, 1.0);
    vio_end($ctx);
    vio_poll_events($ctx);
    $frames++;
}
echo "frames $frames\n";
vio_destroy($ctx);
echo "done\n";
PHP;
$host = vio_create('auto', ['width' => 64, 'height' => 48, 'headless' => true]);
$hwnd = vio_native_window_handle($host);
$dir = sys_get_temp_dir() . DIRECTORY_SEPARATOR . 'vio334-' . getmypid();
@mkdir($dir);
file_put_contents("$dir/child.php", $child);
$env = getenv();
$env['VIO_PLATFORM'] = 'win32';
$env['VIO_TEST_HOST_HWND'] = (string)$hwnd;
$args = '-n -d extension_dir=' . escapeshellarg(ini_get('extension_dir')) . ' -d extension=vio';
foreach ([PHP_EXTENSION_DIR . '/php_ffi.dll', dirname(PHP_BINARY) . '/ext/php_ffi.dll'] as $f) {
    if (is_file($f)) { $args .= ' -d extension=' . escapeshellarg($f); break; }
}
$cmd = escapeshellarg(PHP_BINARY) . " $args " . escapeshellarg("$dir/child.php");
$p = proc_open($cmd, [1 => ['file', "$dir/out.txt", 'w'], 2 => ['file', "$dir/err.txt", 'w']], $pipes, null, $env);
$end = microtime(true) + 60;
/* the host must keep pumping: SetParent sends messages to the host's thread */
while (proc_get_status($p)['running'] && microtime(true) < $end) { vio_poll_events($host); usleep(2000); }
$timedOut = proc_get_status($p)['running'];
if ($timedOut) proc_terminate($p, 9);
$code = proc_close($p);
$out = trim((string)file_get_contents("$dir/out.txt"));
$err = trim((string)file_get_contents("$dir/err.txt"));
vio_destroy($host);
@unlink("$dir/child.php"); @unlink("$dir/out.txt"); @unlink("$dir/err.txt"); @rmdir($dir);
echo $timedOut ? "TIMEOUT\n" : '';
echo $out, "\n";
echo $err === '' ? '' : "stderr: $err\n";
echo 'exit ', $timedOut ? 'n/a' : ($code === 0 ? 0 : sprintf('0x%08X', $code & 0xFFFFFFFF)), "\n";
?>
--EXPECT--
created
rooted in host 1
frames 60
done
exit 0
