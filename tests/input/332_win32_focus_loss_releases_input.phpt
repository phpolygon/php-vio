--TEST--
Win32 platform: losing the keyboard focus releases every held key and mouse button
--EXTENSIONS--
vio
--SKIPIF--
<?php
if (PHP_OS_FAMILY !== 'Windows') die('skip Win32 platform');
if (vio_platform() !== 'win32') die('skip active platform is ' . vio_platform());
if (!extension_loaded('ffi') && !is_file(dirname(PHP_BINARY) . '/ext/php_ffi.dll')) die('skip FFI not available');
?>
--FILE--
<?php
/* The releases of keys held while the focus moves away (Ctrl+Shift+Esc,
 * Alt+Tab) go to the other window, so the keys stayed held for good. Real
 * window messages through FFI in a child process, see test 134. */
$child = <<<'PHP'
<?php
$ctx = vio_create('auto', ['width' => 64, 'height' => 64, 'headless' => true]);
if (!$ctx) { echo "no context\n"; exit; }
$hwnd = vio_native_window_handle($ctx);
$user32 = FFI::cdef('int PostMessageW(intptr_t hwnd, unsigned int msg, uintptr_t wparam, intptr_t lparam);', 'user32.dll');

const WM_KILLFOCUS = 0x0008, WM_KEYDOWN = 0x0100, WM_LBUTTONDOWN = 0x0201;
$post = fn(int $msg, int $w, int $l) => $user32->PostMessageW($hwnd, $msg, $w, $l);

$log = [];
vio_on_key($ctx, function ($key, $action) use (&$log) { $log[] = "$key/$action"; });
$poll = function () use ($ctx, &$log) { $log = []; vio_poll_events($ctx); return implode(' ', $log); };
$held = fn() => ' LCTRL=' . json_encode(vio_key_pressed($ctx, VIO_KEY_LEFT_CONTROL))
    . ' A=' . json_encode(vio_key_pressed($ctx, VIO_KEY_A))
    . ' LMB=' . json_encode(vio_mouse_button($ctx, VIO_MOUSE_LEFT));

$post(WM_KEYDOWN, 0x11, 1 | (0x1D << 16));
$post(WM_KEYDOWN, 0x41, 1 | (0x1E << 16));
$post(WM_LBUTTONDOWN, 1, 10 | (10 << 16));
echo "held:      ", $poll(), $held(), "\n";
$post(WM_KILLFOCUS, 0, 0);
echo "focus out: ", $poll(), $held(), "\n";
$post(WM_KILLFOCUS, 0, 0);
echo "again:     ", $poll(), $held(), "\n";
vio_destroy($ctx);
PHP;

$file = tempnam(sys_get_temp_dir(), 'vio332');
file_put_contents($file, $child);
$ffi = extension_loaded('ffi') ? '' : '-d extension=' . escapeshellarg(dirname(PHP_BINARY) . '/ext/php_ffi.dll');
$cmd = escapeshellarg(PHP_BINARY) . ' -n -d extension_dir=' . escapeshellarg(ini_get('extension_dir'))
     . ' -d extension=vio ' . $ffi . ' -d ffi.enable=1 ' . escapeshellarg($file) . ' 2>&1';
passthru($cmd);
unlink($file);
?>
--EXPECT--
held:      341/1 65/1 LCTRL=true A=true LMB=true
focus out: 65/0 341/0 LCTRL=false A=false LMB=false
again:      LCTRL=false A=false LMB=false
