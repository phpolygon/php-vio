--TEST--
Win32 platform: AltGr's synthetic left Control never stays held, even when one of its messages slips past the filter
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
/* AltGr arrives as a fake left Control followed by the right Alt. The fake is
 * recognised by looking at the message queued right behind it. An auto-repeat
 * of the fake that is read before its right Alt is queued got through and set
 * left Control, while the matching release was filtered: Control stayed held
 * for good, so every typed character looked like a shortcut. The messages are
 * real window messages (PostMessageW through FFI, child process, see test 134);
 * polling between two posts reproduces the split. */
$child = <<<'PHP'
<?php
$ctx = vio_create('auto', ['width' => 64, 'height' => 64, 'headless' => true]);
if (!$ctx) { echo "no context\n"; exit; }
$hwnd = vio_native_window_handle($ctx);
$user32 = FFI::cdef('int PostMessageW(intptr_t hwnd, unsigned int msg, uintptr_t wparam, intptr_t lparam);', 'user32.dll');

const WM_KEYDOWN = 0x0100, WM_KEYUP = 0x0101, WM_SYSKEYDOWN = 0x0104, WM_SYSKEYUP = 0x0105;
const EXT = 1 << 24, ALT = 1 << 29, WAS_DOWN = 1 << 30, UP = (1 << 30) | (1 << 31);
const CTRL = 1 | (0x1D << 16), RALT = 1 | (0x38 << 16) | EXT;

$post = fn(int $msg, int $vk, int $l) => $user32->PostMessageW($hwnd, $msg, $vk, $l);
$ctrlDown = fn(int $flags = 0) => $post(WM_KEYDOWN, 0x11, CTRL | $flags);
$ctrlUp   = fn() => $post(WM_KEYUP, 0x11, CTRL | UP);
$altDown  = fn(int $flags = 0) => $post(WM_SYSKEYDOWN, 0x12, RALT | ALT | $flags);
$altUp    = fn() => $post(WM_SYSKEYUP, 0x12, RALT | UP);

$log = [];
vio_on_key($ctx, function ($key, $action) use (&$log) { $log[] = "$key/$action"; });
$poll = function () use ($ctx, &$log) { $log = []; vio_poll_events($ctx); return implode(' ', $log); };
$held = fn() => ' LCTRL=' . json_encode(vio_key_pressed($ctx, VIO_KEY_LEFT_CONTROL))
    . ' RALT=' . json_encode(vio_key_pressed($ctx, VIO_KEY_RIGHT_ALT));

/* the normal case: both halves queued together, no Control at all */
$ctrlDown(); $altDown();
echo "altgr down:     ", $poll(), $held(), "\n";
$ctrlUp(); $altUp();
echo "altgr up:       ", $poll(), $held(), "\n";

/* the bug: one auto-repeat of the fake Control is read on its own */
$ctrlDown(); $altDown(); $poll();
$ctrlDown(WAS_DOWN); $poll();
$altDown(WAS_DOWN); $poll();
$ctrlUp(); $altUp();
echo "slipped repeat: ", $poll(), $held(), "\n";

/* the first press read on its own */
$ctrlDown(); $poll();
$altDown(); $poll();
$ctrlUp(); $altUp();
echo "slipped press:  ", $poll(), $held(), "\n";

/* no fake release at all: the right Alt release clears what slipped through */
$ctrlDown(); $poll();
$altDown(); $poll();
$altUp();
echo "no fake up:     ", $poll(), $held(), "\n";

/* a real left Control keeps working */
$ctrlDown();
echo "ctrl down:      ", $poll(), $held(), "\n";
$ctrlUp();
echo "ctrl up:        ", $poll(), $held(), "\n";
vio_destroy($ctx);
PHP;

$file = tempnam(sys_get_temp_dir(), 'vio331');
file_put_contents($file, $child);
$ffi = extension_loaded('ffi') ? '' : '-d extension=' . escapeshellarg(dirname(PHP_BINARY) . '/ext/php_ffi.dll');
$cmd = escapeshellarg(PHP_BINARY) . ' -n -d extension_dir=' . escapeshellarg(ini_get('extension_dir'))
     . ' -d extension=vio ' . $ffi . ' -d ffi.enable=1 ' . escapeshellarg($file) . ' 2>&1';
passthru($cmd);
unlink($file);
?>
--EXPECT--
altgr down:     346/1 LCTRL=false RALT=true
altgr up:       346/0 LCTRL=false RALT=false
slipped repeat: 341/0 346/0 LCTRL=false RALT=false
slipped press:  341/0 346/0 LCTRL=false RALT=false
no fake up:     341/0 346/0 LCTRL=false RALT=false
ctrl down:      341/1 LCTRL=true RALT=false
ctrl up:        341/0 LCTRL=false RALT=false
