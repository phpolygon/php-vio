--TEST--
Audit: every native platform releases the held input when it loses the keyboard focus
--EXTENSIONS--
vio
--FILE--
<?php
/* Only the Win32 handler can be driven by a test on every host (test 332), so
 * the other native layers are checked in the source. GLFW releases the keys
 * itself and is not listed. */
$handlers = [
    'win32/vio_platform_win32.c'     => '/case WM_KILLFOCUS:.*?break;/s',
    'cocoa/vio_platform_cocoa.m'     => '/- \(void\)windowDidResignKey:.*?\n\}/s',
    'x11/vio_platform_x11.c'         => '/case FocusOut:.*?break;/s',
    'wayland/vio_platform_wayland.c' => '/static void wl_keyboard_leave\(.*?\n\}/s',
];
foreach ($handlers as $file => $pattern) {
    $source = str_replace("\r\n", "\n", file_get_contents(__DIR__ . '/../../src/platform/' . $file));
    $ok = preg_match($pattern, $source, $m) && str_contains($m[0], 'vio_input_release_held(');
    echo dirname($file), ': ', $ok ? 'releases' : 'KEEPS HELD INPUT', "\n";
}
?>
--EXPECT--
win32: releases
cocoa: releases
x11: releases
wayland: releases
