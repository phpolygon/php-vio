<?php

/**
 * @generate-class-entries
 * @generate-function-entries
 */

/**
 * Create a new VIO rendering context.
 *
 * @param string $backend Backend name ("auto", "opengl", "vulkan", "metal", "d3d11", "d3d12", "null")
 * @param array $options Configuration options. Unknown keys are ignored (width / height default 800 / 600, title "php-vio",
 *                       vsync and debug default to the ini values vio.vsync / vio.debug, samples = MSAA of
 *                       the swapchain (OpenGL, Metal; D3D / Vulkan ignore it),
 *                       headless, headless_hardware => true keeps a headless D3D11 / D3D12 context on the
 *                       GPU instead of WARP, frame_count (D3D12 only, clamped to 2..3, default 2),
 *                       prefer => 'performance'|'quality'|'compat' and require => VIO_FEATURE_*[] rank and
 *                       filter the candidates of backend "auto" (bad values: warning + false),
 *                       benchmark => true runs a calibration pass over the best three candidates
 *                       (benchmark_cache => cache directory, benchmark_frames => frames, default 120),
 *                       shader_cache (set per process, not per context) => directory for the on-disk shader /
 *                       pipeline cache: DXBC per HLSL stage on D3D11/D3D12, OpenGL >= 4.1 program
 *                       binaries, the Vulkan pipeline cache — a warm start skips the compiles,
 *                       frame_latency => 1..16: waitable swapchain capping the CPU's run-ahead,
 *                       1 = lowest input latency; D3D11 / D3D12 and Metal (1..3 frames in flight),
 *                       0 / absent = driver default,
 *                       hdr_output => true|1|2: HDR10 backbuffer (RGB10A2, ST 2084) on D3D11 / D3D12 / Vulkan /
 *                       Metal when the display is in HDR mode (2 = force); the 2D batch PQ-encodes its output,
 *                       hdr_paper_white => nits that display white maps to (default 200),
 *                       hdr_composite => true: with HDR10 active (D3D12), draws to the screen blend in an
 *                       SDR layer that vio_end PQ-encodes once, so alpha blending (antialiased text) looks
 *                       as on SDR; the 2D batch and the application's own resolve must then not encode.
 *                       vio_swapchain_info()['hdr_composite'] says whether it is in use,
 *                       shader_model => 6: compile D3D12 shaders with DXC to DXIL (needs dxcompiler.dll +
 *                       dxil.dll, optionally located via dxc_dir => directory; falls back to FXC 5.1). The
 *                       profile is the highest 6.x the device and DXC accept; 60..69 or 610 (6.10) pins it
 *                       (62 = SM 6.2, clamped to that maximum; 50..59 = FXC 5.1; without the option the
 *                       environment variable VIO_D3D12_SHADER_MODEL applies). SM 6 enables subgroup
 *                       operations (VIO_FEATURE_SUBGROUP) on devices with wave ops),
 *                       msl_version => 21: pin the Metal Shading Language version (major * 10 + minor,
 *                       2.0 .. the OS maximum; default the maximum, or VIO_METAL_MSL_VERSION),
 *                       agility_sdk => directory holding the D3D12 Agility SDK's D3D12Core.dll
 *                       (absolute, or relative to php.exe's directory): the D3D12 device comes from
 *                       that runtime (ID3D12SDKConfiguration1::CreateDeviceFactory) instead of the OS
 *                       one - needed for work graphs / SM 6.8+ on most Windows builds;
 *                       agility_sdk_version => the SDK version D3D12Core.dll exports (default: read
 *                       from the DLL). Falls back to the OS runtime with a warning,
 *                       adapter => int|string: the adapter to open - its position in
 *                       vio_adapters()[backend] or part of its name (case-insensitive, e.g. 'Intel').
 *                       D3D11, D3D12 and Vulkan; an explicit choice also keeps headless D3D off WARP
 *                       (choose the software adapter by name for WARP). Metal takes part of the
 *                       device name (or VIO_METAL_ADAPTER) on Macs with two GPUs. No match = false
 *                       with a warning. OpenGL uses the system's device.)
 * @return VioContext|false The context, or false with a warning when the backend is unknown or unavailable, a bad
 * 'prefer' / 'require' / 'adapter' value is given, no backend ('auto': none) provides the required features or
 * opens a device, or the device or window cannot be created. 'auto' falls back to the next candidate before failing.
 *
 * Only one context per GPU backend can be alive at a time: while one is, another
 * vio_create() for that backend returns false with a warning. Call vio_destroy() first, or use
 * vio_window() for a further window.
 */
function vio_create(string $backend = "auto", array $options = []): VioContext|false {}

/**
 * Destroy a VIO context and free all associated resources: its further windows (VioWindow), upscalers, the 2D renderer, the device and the platform window. Also happens automatically when the object
 * is freed. The context must not be used afterwards.
 */
function vio_destroy(VioContext $context): void {}

/**
 * Check if the window should close: true after the user closed it (and vio_on_close() did not veto)
 * or after vio_close(). Typical main loop condition.
 */
function vio_should_close(VioContext|VioWindow $context): bool {}

/**
 * Request the window to close: only sets the should-close flag read by vio_should_close(). Nothing is
 * destroyed; call vio_destroy() for that.
 */
function vio_close(VioContext|VioWindow $context): void {}

/**
 * Process pending window and input events once, without waiting (vio_wait_events() waits).
 * Updates the input state read by vio_key_*, vio_mouse_*, vio_gamepad_*, runs the registered vio_on_*
 * callbacks and delivers accessibility actions, webview events, tray and menu events.
 * Call it once per frame.
 */
function vio_poll_events(VioContext $context): void {}

/**
 * What the active window platform can do (DESKTOP-APP-PLAN):
 * ['name' => 'cocoa', 'wait_events' => bool, 'cursor_shapes', 'custom_cursor',
 *  'window_icon', 'size_limits', 'aspect_ratio', 'floating', 'opacity',
 *  'open_url', 'reveal_file', 'file_drop', 'file_dialog', 'file_dialog_button_label', 'message_box',
 *  'menu_bar', 'popup_menu', 'notifications', 'progress', 'tray', 'ime_preedit',
 *  'window_parent', 'accessibility', 'webview']. A false entry makes the matching call
 * return false without a warning ('notifications', 'progress', 'tray' and 'file_dialog' can
 * also be false only because the session has no service for them right now).
 *
 * @return array<string, string|bool>
 */
function vio_platform_info(): array {}

/**
 * Set the cursor over the window to a standard shape (VIO_CURSOR_SHAPE_*).
 * Anything else throws a ValueError.
 */
function vio_set_cursor(VioContext|VioWindow $context, int $shape): bool {}

/**
 * Set the cursor over the window to an RGBA image (top row first, 1..256
 * pixels a side, exactly width * height * 4 bytes) with its hot spot, given in pixels from the top left
 * and inside the image (default 0, 0); vio_set_cursor() goes back to a shape. Wrong sizes, byte length or hot spot
 * throw a ValueError. Returns false where the platform has no custom cursors.
 */
function vio_set_cursor_image(VioContext|VioWindow $context, string $rgba, int $width, int $height, int $hot_x = 0, int $hot_y = 0): bool {}

/**
 * Set the window icon from RGBA images of several sizes; the platform picks
 * the best one per use. [] restores the default. On macOS this is the Dock
 * icon (windows have none); Wayland has no icons. At most 16 images, each 1..1024 pixels per side with
 * exactly width * height * 4 bytes (ValueError otherwise).
 *
 * @param list<array{data: string, width: int, height: int}> $images
 */
function vio_set_window_icon(VioContext|VioWindow $context, array $images): bool {}

/**
 * Limit the window size (logical pixels as in vio_window_size; any value below 1 = no limit).
 * ValueError when a minimum exceeds a set maximum.
 * The user cannot resize past them, and vio_set_window_size() clamps to them
 * on every platform (the return value says whether the platform enforces them
 * for the user too).
 */
function vio_set_window_size_limits(VioContext|VioWindow $context, int $min_width, int $min_height, int $max_width = -1, int $max_height = -1): bool {}

/**
 * Keep the window's aspect ratio while the user resizes; both numbers 1..65535, or 0, 0 to free it
 * (ValueError otherwise).
 */
function vio_set_window_aspect_ratio(VioContext|VioWindow $context, int $numerator, int $denominator): bool {}

/**
 * Keep the window above other windows (tool palettes).
 */
function vio_set_window_floating(VioContext|VioWindow $context, bool $floating): bool {}

/**
 * Whole-window opacity 0.0 (transparent) .. 1.0 (opaque); anything else throws a ValueError.
 * Returns false where the platform cannot do it.
 */
function vio_set_window_opacity(VioContext|VioWindow $context, float $opacity): bool {}

/**
 * Open a URL in its default application (browser, mail client). It needs a
 * scheme and no control characters; file: URLs are refused (use
 * vio_reveal_file), both with a ValueError. Returns whether the opener started.
 * VIO_OPEN_COMMAND replaces the opener on macOS and Linux.
 */
function vio_open_url(string $url): bool {}

/**
 * Show a file in the file manager (Explorer and Finder select it, Linux opens
 * its folder). false when the file does not exist or the platform cannot do it. An empty path or one with
 * control characters throws a ValueError.
 */
function vio_reveal_file(string $path): bool {}

/**
 * Show the system's file dialog (modal) and return the chosen paths, null when
 * the user cancels, false when the platform has none (vio_platform_info()
 * ['file_dialog']; Linux needs the FileChooser portal on the session bus).
 *
 * Options: 'mode' => 'open' (default) | 'save' | 'folder', 'multiple' => bool
 * (default false; open/folder), 'title' => string, 'button_label' => string (the accept button, literal text;
 * empty or absent: the system's own; vio_platform_info()['file_dialog_button_label']), 'default_path' => a folder or (save) a
 * file, 'filters' => [['name' => 'Images', 'extensions' => ['png', 'jpg']], ...]
 * (at most 32 filters, at most 256 extensions in all; each filter needs a string 'name' and a non-empty
 * list of bare extensions without dot, '*', '?', ';', ',', slash or space). Unknown keys are ignored; bad values
 * throw a ValueError (unknown 'mode', 'multiple' with 'save', non-string or NUL-containing 'title' /
 * 'button_label' / 'default_path', malformed 'filters').
 *
 * @param array{mode?: string, multiple?: bool, title?: string, button_label?: string, default_path?: string,
 *              filters?: list<array{name: string, extensions: list<string>}>} $options
 * @return list<string>|null|false
 */
function vio_file_dialog(VioContext|VioWindow $context, array $options = []): array|false|null {}

/**
 * Show a modal message box and return the index of the pressed button
 * (closing it with Escape picks the last button), false when the platform has
 * none. Options: 'buttons' => 1..3 non-empty labels (default ['OK']), 'kind' => 'info'
 * (default) | 'warning' | 'error' | 'question'. A wrong number or type of labels or an unknown 'kind' throws a
 * ValueError.
 *
 * @param array{buttons?: list<string>, kind?: string} $options
 */
function vio_message_box(VioContext|VioWindow $context, string $title, string $message, array $options = []): int|false {}

/**
 * Set the window's menu bar (macOS: the application's, after the app menu
 * vio adds - About, Hide, Quit; Quit asks vio_on_close). $menus is a list of
 * ['label' => 'File', 'children' => [...]]; an item is ['id' => 'save',
 * 'label' => 'Save', 'shortcut' => 'Primary+S', 'enabled' => bool (default true),
 * 'checked' => bool (default false)], a submenu ['label', 'children', 'enabled'], a separator
 * ['separator' => true]. Every label is a non-empty string. Ids are non-empty strings and unique
 * (ValueError otherwise). A shortcut is modifiers joined by '+' and one key: Primary (Cmd on macOS, Ctrl
 * elsewhere), Ctrl, Shift, Alt/Option, Cmd/Super/Meta; the key is a letter, a digit, F1..F24 or one of Enter,
 * Esc, Tab, Space, Backspace, Delete, Insert, Home, End, PageUp, PageDown, Up, Down, Left, Right, Comma,
 * Period, Minus, Slash, Equal. $on_select gets the chosen id (from vio_poll_events). [] removes the
 * menu bar. false where the platform has none (Linux: draw your own).
 * Each top-level entry needs non-empty 'children' (no separator at top level); depth at most 8,
 * at most 4096 items; an unparsable shortcut or any other malformed entry throws a ValueError.
 *
 * @param list<array<string, mixed>> $menus
 * @param callable(string): void $on_select
 */
function vio_menu_bar(VioContext $context, array $menus, callable $on_select): bool {}

/**
 * Choose a menu bar item through the same path as a click (tests); true when it was delivered, false when
 * there is no such id or no menu bar.
 */
function vio_inject_menu(VioContext $context, string $id): bool {}

/**
 * Show a context menu (modal) at x, y in the cursor space of
 * vio_mouse_position() and return the chosen id, null when dismissed, false
 * where the platform has none. $items is a non-empty list of items as in vio_menu_bar() (items,
 * submenus and separators, not top-level menus); an empty or malformed list throws a ValueError.
 *
 * @param list<array<string, mixed>> $items
 */
function vio_popup_menu(VioContext $context, array $items, float $x, float $y): string|false|null {}

/**
 * Show a desktop notification. $title must be non-empty, title and body must not contain NUL bytes (ValueError
 * otherwise). Options: 'icon' => path or theme icon name
 * (Linux), 'id' => a key of 1..63 bytes: a notification with the same id replaces the last
 * one. Returns whether it was shown; false where there are none right now (vio_platform_info()
 * ['notifications']): Linux needs a notification service on the session bus,
 * macOS an app bundle. vio.app_id names the application on Linux.
 *
 * @param array{icon?: string, id?: string} $options
 */
function vio_notify(string $title, string $body = '', array $options = []): bool {}

/**
 * Progress on the window's taskbar button / the Dock icon / the launcher
 * entry: 0.0 .. 1.0 (ValueError outside), null hides it. $state: 'normal' (default), 'paused', 'error',
 * 'indeterminate' (needs no value; other names throw a ValueError). false where the platform has none
 * (vio_platform_info()['progress']). Linux needs vio.app_id (the .desktop id).
 */
function vio_set_progress(VioContext|VioWindow $context, ?float $progress, string $state = 'normal'): bool {}

/**
 * Show or update the process's tray icon (one per process; a second call replaces the first). Options: 'icon' =>
 * a list of RGBA images as in vio_set_window_icon (none: the platform's),
 * 'tooltip' => string, 'menu' => items as in vio_popup_menu, 'on_select' =>
 * callable(string $id) for a menu choice, 'on_click' => callable() for a
 * click (Windows left click; macOS and Linux open the menu instead). Events
 * arrive from vio_poll_events / vio_wait_events. false where there is no tray
 * (Linux without a StatusNotifierWatcher, e.g. GNOME without an extension).
 * Malformed options (images, menu items, non-callable callbacks, a non-string tooltip) throw a ValueError.
 * The icon goes away with vio_tray_remove() or at the end of the request.
 *
 * @param array{icon?: list<array{data: string, width: int, height: int}>, tooltip?: string,
 *              menu?: list<array>, on_select?: callable(string): void, on_click?: callable(): void} $options
 */
function vio_tray(array $options): bool {}

/**
 * Remove the tray icon; false when there was none.
 */
function vio_tray_remove(): bool {}

/**
 * Called while the IME composes text (Japanese, Chinese, Korean, dead keys):
 * the composition and the selected range in codepoints (start == end: the
 * caret); '' when it is committed or cancelled. Draw it at the text cursor;
 * the committed text arrives through vio_on_char / vio_chars_typed as usual.
 * vio_platform_info()['ime_preedit'] says whether the platform reports it.
 *
 * @param callable(string, int, int): void $callback
 */
function vio_on_preedit(VioContext|VioWindow $context, callable $callback): void {}

/**
 * The window's accessibility tree for screen readers (AccessKit). Keys of $update: 'nodes' (list of nodes),
 * 'root' (id of the root node; defaults to the first node of the first update) and 'focus' (id of the focused
 * node). The first update needs nodes; later ones carry only the nodes that changed (a sent node replaces the
 * earlier one with that id, so repeat all its properties). A node:
 * 'id' (non-empty string, unique in the update) and 'role' (required), optional 'label' and 'description'
 * (strings), 'value' (string or number), 'bounds' [x, y, width, height] in window coordinates (no negative
 * size), 'children' (list of ids), 'actions' (list of action names), 'checked' (bool or 'mixed'), 'disabled'
 * (bool), 'range' [min, max] (for numeric values, e.g. a slider).
 * Roles: unknown, window, dialog, alert_dialog, button, check_box, radio_button, switch, text_input,
 * multiline_text_input, search_input, password_input, label, image, link, list, list_item, list_box,
 * list_box_option, menu, menu_bar, menu_item, menu_item_check_box, menu_item_radio, tab, tab_list, tab_panel,
 * slider, spin_button, progress_indicator, combo_box, group, heading, paragraph, scroll_view, alert, status,
 * toolbar, tooltip, tree, tree_item, table, row, cell, column_header, row_header, generic, pane, document,
 * canvas, splitter.
 * Actions: click, focus, blur, expand, collapse, increment, decrement, set_value, scroll_into_view,
 * show_context_menu (reported to vio_on_a11y_action).
 * Children, 'root' and 'focus' must be nodes of the tree; a wrong type, unknown role or action, duplicate id
 * or dangling reference throws a TypeError / ValueError. Returns false where
 * vio_platform_info()['accessibility'] is false (nothing is stored then) or the adapter could not start.
 *
 * @param array{root?: string, focus?: string, nodes?: list<array<string, mixed>>} $update
 */
function vio_a11y_update(VioContext|VioWindow $context, array $update): bool {}

/**
 * Called when assistive technology asks for an action on a node: its id, the
 * action ('click', 'focus', 'set_value', ...) and its value (string, number or null).
 *
 * @param callable(string, string, mixed): void $callback
 */
function vio_on_a11y_action(VioContext|VioWindow $context, callable $callback): void {}

/**
 * A system webview (WKWebView, WPE WebKit / WebKitGTK; WebView2 on Windows is not implemented yet) as a child view of the window, above its swapchain.
 * Options: 'url' => string to load first (no control characters), 'bounds' => [x, y, width, height] in logical
 * units (width / height 1..16384; without: the whole client area, following resizes), 'devtools' => bool
 * (default false), 'transparent' => bool (default false), 'schemes' => [name => callback].
 * Requests to the custom 'schemes' go to PHP in this process, from vio_poll_events / vio_wait_events:
 * the callback gets ['id', 'method', 'url', 'headers', 'body'] and returns ['status' => int (100..599, default 200),
 * 'headers' => [name => string|list of strings], 'body' => string|list of chunks|iterable streamed one chunk per poll|null]
 * or a string body (status 200). Returning null keeps the request open until vio_webview_respond().
 * Set-Cookie headers go to vio's cookie jar. A scheme without a handler answers 404, a throwing callback 500.
 * At most 16 schemes; names are 1..32 characters of lowercase letters, digits, '+', '-', '.', start with a letter
 * and are none of http, https, file, ftp, about, data, blob, javascript, ws, wss, mailto, view-source; every
 * handler must be callable (TypeError / ValueError otherwise, as for a bad url or bounds).
 * false where vio_platform_info()['webview'] is false, the context is not initialized or the engine could not
 * create the view. The webview keeps its window alive.
 *
 * @param array{url?: string, bounds?: array{int|float, int|float, int|float, int|float}|null, devtools?: bool, transparent?: bool, schemes?: array<string, callable(array): (array|string|null)>} $options
 */
function vio_webview(VioContext|VioWindow $window, array $options = []): VioWebview|false {}

/**
 * Load another URL (no control characters, ValueError otherwise). Returns whether the engine accepted it.
 * Throws a ValueError for a destroyed webview.
 */
function vio_webview_navigate(VioWebview $webview, string $url): bool {}

/**
 * Run script in the page (asynchronously; answer through window.vio.postMessage). The script must not contain NUL
 * bytes (ValueError). Returns whether the engine accepted it.
 */
function vio_webview_eval(VioWebview $webview, string $js): bool {}

/**
 * Answer a scheme request later: when the scheme callback returns null the request stays open (the page waits) and
 * is finished by this call with the same array|string a callback would have returned (redirects, cookies and
 * chunked bodies work as usual). $id is the 'id' of the request array. false: unknown id, already answered, or the
 * page cancelled it. Call it from the thread that polls events; a worker thread wakes that loop with vio_wake().
 * Throws a ValueError for a destroyed webview.
 *
 * @param array{status?: int, headers?: array, body?: string|iterable}|string $response
 */
function vio_webview_respond(VioWebview $webview, int $id, array|string $response): bool {}

/**
 * Place the webview at [x, y, width, height] (logical units, width / height 1..16384, else ValueError), or null
 * for the whole client area (following window resizes). Returns whether the engine applied it.
 *
 * @param array{int|float, int|float, int|float, int|float}|null $bounds
 */
function vio_webview_bounds(VioWebview $webview, ?array $bounds): bool {}

/**
 * Called with the JSON text of every window.vio.postMessage(value) of the page (from vio_poll_events /
 * vio_wait_events); null removes it. Anything not callable throws a TypeError.
 *
 * @param (callable(string): void)|null $callback
 */
function vio_webview_on_message(VioWebview $webview, ?callable $callback): void {}

/**
 * Called with 'navigated' ['url'], 'title' ['title'] and 'new_window' ['url'] (a page asked for a new
 * window; the engine opens none). Without a callback, http(s) links for a new window open in the browser.
 * null removes the callback; anything not callable throws a TypeError.
 *
 * @param (callable(string, array): void)|null $callback
 */
function vio_webview_on_event(VioWebview $webview, ?callable $callback): void {}

/**
 * Close the webview now; later calls on it throw a ValueError.
 */
function vio_webview_destroy(VioWebview $webview): void {}

/**
 * A composition through the same path as the platform's (tests). -1 = after
 * the text; start <= end <= the text's length in codepoints. A text with NUL bytes or a bad range throws a
 * ValueError.
 */
function vio_inject_preedit(VioContext|VioWindow $context, string $text, int $start = -1, int $end = -1): void {}

/**
 * Where the text being composed is (window coordinates as vio_mouse_position),
 * so the IME puts its candidate window next to it. Width and height must not be negative (ValueError).
 * Returns false where the platform has no IME support.
 */
function vio_ime_rect(VioContext|VioWindow $context, int $x, int $y, int $width, int $height): bool {}

/**
 * Turn the IME on (text fields) or off (game controls: keys go straight
 * through).
 */
function vio_ime_enable(VioContext|VioWindow $context, bool $enabled): bool {}

/**
 * Like vio_poll_events(), but first blocks until an event arrives, $timeout
 * seconds pass (< 0: no timeout) or vio_wake() is called. An idle desktop app
 * loops on this instead of vio_poll_events() and renders only when something
 * changed. The wait may end early on OS events vio ignores. During an input
 * replay it does not block.
 */
function vio_wait_events(VioContext $context, float $timeout = -1.0): void {}

/**
 * Wake a vio_wait_events() (from any thread). A wake while nobody waits makes
 * the next vio_wait_events() return at once; vio_poll_events() leaves it pending.
 */
function vio_wake(): void {}

/**
 * A further window on the context's device (VIO_FEATURE_MULTI_WINDOW, otherwise false).
 * Render into it with vio_begin($context, ['window' => $window]); window, input and size
 * functions take it in place of the context.
 * 'parent' (the context or one of its windows) keeps the window above it and closes it with it;
 * 'modal' => true also blocks the parent's input while the window is open (ValueError without 'parent',
 * or with a parent of another context). Defaults: 640x480 (1..16384, else ValueError), empty title (string,
 * TypeError otherwise), the context's vsync / headless. False with a warning past VIO_MAX_WINDOWS windows, and
 * silently false when the platform window or its swapchain cannot be created.
 * @param array{width?: int, height?: int, title?: string, headless?: bool, vsync?: bool, parent?: VioContext|VioWindow|null, modal?: bool} $options
 */
function vio_window(VioContext $context, array $options = []): VioWindow|false {}

/**
 * Close a window now (swapchain and platform window); every function refuses it afterwards (ValueError). Returns
 * true, or false with a warning when a frame rendering into it is still open (call vio_end() first).
 */
function vio_destroy_window(VioWindow $window): bool {}

/**
 * Called when the user asks to close the window (close button, Alt+F4, Cmd+Q
 * on the window). Return false to keep it open; anything else (including nothing, or a throw) closes it
 * (vio_should_close() becomes true). Without a callback the window closes. While a modal child window is open the
 * request is ignored. A callback that is not callable throws a TypeError.
 *
 * @param callable(): (bool|null) $callback
 */
function vio_on_close(VioContext|VioWindow $context, callable $callback): void {}

/**
 * Called when the window gains (true) or loses (false) keyboard focus.
 *
 * @param callable(bool): void $callback
 */
function vio_on_focus(VioContext|VioWindow $context, callable $callback): void {}

/**
 * Called when the window is minimized (true) or restored (false). Wayland
 * reports no minimization.
 *
 * @param callable(bool): void $callback
 */
function vio_on_minimize(VioContext|VioWindow $context, callable $callback): void {}

/**
 * Called when the window's content scale changes (moved to a monitor with
 * another DPI), with the new vio_content_scale() values.
 *
 * @param callable(float, float): void $callback
 */
function vio_on_scale(VioContext|VioWindow $context, callable $callback): void {}

/**
 * Called when the OS wants the window's content drawn again (exposed, or
 * during a live resize, which blocks the event loop on Windows and macOS).
 * Render a frame from the callback to keep the window filled while resizing.
 *
 * @param callable(): void $callback
 */
function vio_on_refresh(VioContext|VioWindow $context, callable $callback): void {}

/**
 * Called when files are dropped on the window: their paths (UTF-8) and the
 * drop point in the cursor space of vio_mouse_position().
 * vio_platform_info()['file_drop'] says whether the platform delivers drops.
 *
 * @param callable(list<string>, float, float): void $callback
 */
function vio_on_drop(VioContext|VioWindow $context, callable $callback): void {}

/**
 * Begin a new frame. Must be paired with vio_end(). Warns and does nothing when the context is not initialized or
 * a frame is already open. It also advances the per-frame input state (just pressed / released, mouse delta,
 * scroll, typed text).
 *
 * 'present' (VIO_FEATURE_EXPLICIT_PRESENT, every backend): true = vio_end puts
 * the frame on the screen, also when a render target was bound before
 * vio_begin (treated as bound right after it) or is still bound at the end;
 * false = no swapchain image is acquired, nothing is presented and
 * vio_read_pixels keeps returning the last presented frame - for frames that
 * only render into targets (warm-up, probes). Without the option each backend
 * keeps its old rule: a target still bound at vio_end skips the present, and on
 * Vulkan a target bound before vio_begin does too (deprecated, E_DEPRECATED once).
 *
 * 'window' => VioWindow renders the frame into that window of the context
 * (VIO_FEATURE_MULTI_WINDOW); vio_end presents it, the main window is untouched. A non-VioWindow throws a
 * TypeError, a window of another context or a closed one a ValueError.
 *
 * @param array{present?: bool, window?: VioWindow|null} $options
 */
function vio_begin(VioContext $context, array $options = []): void {}

/**
 * End the current frame and present it. Nothing is presented when a render target is still
 * bound or vio_begin() was called with 'present' => false; a frame begun with 'window' is
 * presented to that window. Warns and does nothing when the context is not initialized or no frame is open.
 */
function vio_end(VioContext $context): void {}

/**
 * Block until the GPU has finished all submitted work (like glFinish): OpenGL
 * glFinish, D3D11 event query, D3D12 fence wait, Metal waitUntilCompleted on the
 * last presented command buffer. A no-op on Vulkan and the null backend. Use it
 * for CPU-side timing or before reading results the GPU wrote; not needed per
 * frame. Warns (and does nothing) when the context is not initialized.
 */
function vio_gpu_flush(VioContext $context): void {}

/**
 * Clear the color and depth of the current target.
 *
 * Inside a frame it clears the bound target (the screen or the bound render target) immediately and
 * does not change the remembered screen color. Before vio_begin() it only remembers the color, which
 * is applied to the screen at the start of the frame.
 *
 * @param float $r Red 0.0..1.0 (default 0.1).
 * @param float $g Green 0.0..1.0 (default 0.1).
 * @param float $b Blue 0.0..1.0 (default 0.1).
 * @param float $a Alpha 0.0..1.0 (default 1.0).
 */
function vio_clear(VioContext $context, float $r = 0.1, float $g = 0.1, float $b = 0.1, float $a = 1.0): void {}

/**
 * Check if a key is currently held down. The state is updated by vio_poll_events() / vio_wait_events(). Returns
 * false for a value that is no key.
 *
 * @param int $key A VIO_KEY_* constant.
 */
function vio_key_pressed(VioContext|VioWindow $context, int $key): bool {}

/**
 * Check if a key went down since the previous frame (true for exactly one frame, not while held; the frame
 * boundary is vio_begin()). Returns false for a value that is no key.
 *
 * @param int $key A VIO_KEY_* constant.
 */
function vio_key_just_pressed(VioContext|VioWindow $context, int $key): bool {}

/**
 * Check if a key was released since the previous frame (true for exactly one frame; the frame boundary is
 * vio_begin()). Returns false for a value that is no key.
 *
 * @param int $key A VIO_KEY_* constant.
 */
function vio_key_released(VioContext|VioWindow $context, int $key): bool {}

/**
 * Get the cursor position in logical window pixels, origin top left.
 *
 * @return array{0: float, 1: float} [x, y]
 */
function vio_mouse_position(VioContext|VioWindow $context): array {}

/**
 * Get the cursor movement since the last frame in logical pixels. With VIO_CURSOR_DISABLED this is the
 * raw relative motion (mouse look).
 *
 * @return array{0: float, 1: float} [dx, dy]
 */
function vio_mouse_delta(VioContext|VioWindow $context): array {}

/**
 * Check if a mouse button is currently pressed. Returns false for a value that is no button. On touch devices
 * the first finger counts as VIO_MOUSE_LEFT.
 *
 * @param int $button A VIO_MOUSE_* constant.
 */
function vio_mouse_button(VioContext|VioWindow $context, int $button): bool {}

/**
 * Get the scroll wheel movement accumulated for this frame.
 *
 * @return array{0: float, 1: float} [horizontal, vertical]
 */
function vio_mouse_scroll(VioContext|VioWindow $context): array {}

/**
 * Number of active touches this frame. Always 0 on platforms without a
 * touch surface (macOS, Linux, Windows desktop). Driven by platform
 * backends on iOS / iPadOS, or by vio_touch_inject() for tests.
 */
function vio_touch_count(VioContext|VioWindow $context): int {}

/**
 * Return the active touch at compacted index $idx (0..vio_touch_count-1),
 * or null when out of range. Active touches are returned in slot order
 * with inactive slots skipped, so the index is stable within a single
 * frame but NOT across frames - track touches by 'id' for that. Coordinates
 * are in logical window pixels like vio_mouse_position(); 'delta_x' / 'delta_y' are the movement since the
 * previous frame.
 *
 * Phase values: VIO_TOUCH_BEGAN (1), VIO_TOUCH_MOVED (2),
 * VIO_TOUCH_STATIONARY (3), VIO_TOUCH_ENDED (4), VIO_TOUCH_CANCELLED (5).
 *
 * @return array{id: int, x: float, y: float, phase: int, delta_x: float, delta_y: float}|null
 */
function vio_touch_get(VioContext|VioWindow $context, int $index): ?array {}

/**
 * Inject a synthetic touch event. Used by tests and headless replays;
 * production touch events come from the platform backend. A began touch also
 * moves the mouse position to it and presses VIO_MOUSE_LEFT, like a real touch.
 *
 * Coordinates are in framebuffer pixels (same space as the cursor
 * callback), default 0. Phase must be VIO_TOUCH_BEGAN / MOVED / ENDED / CANCELLED
 * (VIO_TOUCH_STATIONARY is rejected). At most 11 touches are active. Returns true on success;
 * false when BEGAN finds no free slot or the id is already active, or the phase is unknown.
 */
function vio_touch_inject(VioContext|VioWindow $context, int $id, int $phase, float $x = 0.0, float $y = 0.0): bool {}

/**
 * Set cursor mode: VIO_CURSOR_NORMAL (0), VIO_CURSOR_DISABLED (1), VIO_CURSOR_HIDDEN (2).
 * Disabled mode hides the cursor, confines it, and enables raw mouse motion for FPS controls.
 * Any other value means VIO_CURSOR_NORMAL.
 */
function vio_set_cursor_mode(VioContext|VioWindow $context, int $mode): void {}

/**
 * Register a callback for key events, called from vio_poll_events() / vio_wait_events().
 * $action is VIO_PRESS, VIO_RELEASE or VIO_REPEAT, $mods a bit mask of VIO_MOD_*. Replaces a callback
 * set before. A value that is not callable only raises a warning and keeps the old callback.
 *
 * @param callable(int $key, int $action, int $mods): void $callback
 */
function vio_on_key(VioContext|VioWindow $context, callable $callback): void {}

/**
 * Register a callback for window resize events (new size in logical window pixels), called from
 * vio_poll_events() / vio_wait_events(). Replaces a callback set before. A value that is not callable only
 * raises a warning and keeps the old callback.
 *
 * @param callable(int $width, int $height): void $callback
 */
function vio_on_resize(VioContext|VioWindow $context, callable $callback): void {}

/**
 * Register a callback for character input events (Unicode codepoints), called from vio_poll_events() /
 * vio_wait_events(). Replaces a callback set before. A value that is not callable only raises a warning and
 * keeps the old callback.
 *
 * @param callable(int $codepoint): void $callback
 */
function vio_on_char(VioContext|VioWindow $context, callable $callback): void {}

/**
 * Get the text typed since the last frame as a UTF-8 string (layout, dead keys and IME applied).
 * Use this for text fields; use vio_key_pressed() for game controls.
 */
function vio_chars_typed(VioContext|VioWindow $context): string {}

/**
 * Number of on-screen-keyboard backspaces since the last call (read-and-clear).
 * Non-zero only on iOS; 0 on desktop (physical Backspace uses the key API).
 */
function vio_ime_backspaces(VioContext|VioWindow $context): int {}

/**
 * Read the clipboard as UTF-8 text. Process-wide, no context needed.
 *
 * The active platform's system clipboard (Win32, Cocoa, X11, GLFW); "" when
 * it is empty or holds no text. Platforms without one (null, Wayland, iOS)
 * and a system clipboard that cannot be reached use a process-local
 * clipboard that vio_clipboard_set() writes to. Line endings are not
 * converted (text copied in Windows apps usually carries "\r\n").
 */
function vio_clipboard_get(): string {}

/**
 * Write UTF-8 text to the clipboard. Process-wide, no context needed. Always returns true.
 *
 * Writes the system clipboard where the platform has one and always the
 * process-local fallback. C-string semantics: the text ends at the first NUL
 * byte. On X11 the clipboard is served by this process - other clients can
 * paste it while the game keeps polling events and until it exits.
 */
function vio_clipboard_set(string $text): bool {}

/**
 * The character a printable key types in the current keyboard layout, lower
 * case and without modifiers (glfwGetKeyName semantics).
 *
 * VIO_KEY_* constants name physical key positions after the US layout; this
 * maps them back to the keycap - VIO_KEY_Y is "z" on a German layout - so
 * shortcuts like Ctrl+Z can follow the layout. Returns null for keys that type
 * nothing printable (Shift, arrows, dead keys) and on platforms that do not
 * know the layout (null, Wayland, iOS). Process-wide, no context needed.
 */
function vio_key_name(int $key): ?string {}

/**
 * Show the on-screen keyboard (iOS). No-op on desktop. Call on text-field focus.
 */
function vio_keyboard_show(VioContext $context): void {}

/**
 * Hide the on-screen keyboard (iOS). No-op on desktop. Call on text-field blur.
 */
function vio_keyboard_hide(VioContext $context): void {}

/**
 * Toggle between fullscreen on the primary monitor (its native mode) and a window of the size the
 * context was created with. Does nothing without a window.
 */
function vio_toggle_fullscreen(VioContext $context): void {}

/**
 * Set the window title. Does nothing without a window (headless, null platform).
 *
 * @param string $title UTF-8 title.
 */
function vio_set_title(VioContext|VioWindow $context, string $title): void {}

/**
 * Switch to borderless windowed mode (maximized, no decorations).
 *
 * Remembers the current windowed position and size so vio_set_windowed() can restore them.
 * Does nothing without a window.
 */
function vio_set_borderless(VioContext $context): void {}

/**
 * Switch to windowed mode: leaves fullscreen or borderless, restores decorations and the saved window
 * position and size (or the creation size, at position 100, 100). Does nothing without a window.
 */
function vio_set_windowed(VioContext $context): void {}

/**
 * Switch to exclusive fullscreen mode. Does nothing without a window.
 *
 * The current windowed position and size are remembered for vio_set_windowed(). A custom size applies
 * only when both $width and $height are > 0, otherwise the monitor's native mode is used.
 *
 * @param int $monitor Monitor index (from vio_monitors); -1 or out of range = primary monitor.
 * @param int $width   Desired fullscreen width in pixels; 0 = the monitor's
 *                     native mode. Should be a mode listed by vio_video_modes;
 *                     the platform falls back to the closest supported mode otherwise.
 * @param int $height  Desired fullscreen height in pixels; 0 = native mode.
 * @param int $refresh Desired refresh rate in Hz; 0 = the chosen mode's own rate (also applies to the
 *                     native size).
 */
function vio_set_fullscreen(VioContext $context, int $monitor = -1, int $width = 0, int $height = 0, int $refresh = 0): void {}

/**
 * Whether the window auto-minimizes when a fullscreen window loses focus.
 *
 * vio forces this OFF at window creation so pressing Print Screen, opening the
 * snipping tool or alt-tabbing no longer drops fullscreen players to the
 * desktop (screenshots previously only worked in windowed/borderless). Returns
 * the GLFW default (true) when there is no window (null backend).
 */
function vio_get_auto_iconify(VioContext $context): bool {}

/**
 * Get the window size in logical coordinates (framebuffer / content scale).
 *
 * DPI-independent, so layout constants keep their meaning on a scaled monitor
 * while rendering stays at the native physical resolution. Use
 * vio_framebuffer_size for the pixel dimensions. Headless contexts report the size they were
 * created with; without a window the creation size (800 x 600 if none was given).
 *
 * @return array{0: int, 1: int} [width, height]
 */
function vio_window_size(VioContext|VioWindow $context): array {}

/**
 * Returns the platform-native window handle as an integer:
 *   - macOS:   NSWindow* — pass to Metal\CAMetalLayer::createFromWindow().
 *   - Windows: HWND.
 *   - Linux:   X11 Window XID, on Wayland the wl_surface pointer.
 *
 * Returns 0 if no window exists or the platform is unsupported.
 */
function vio_native_window_handle(VioContext|VioWindow $context): int {}

/**
 * Get the framebuffer size in pixels (window size times the content scale; headless contexts report
 * the size they were created with). A minimized window reports [0, 0].
 *
 * @return array{0: int, 1: int} [width, height]
 */
function vio_framebuffer_size(VioContext|VioWindow $context): array {}

/**
 * Get the window content scale (HiDPI factor per axis; 1.0 for headless contexts).
 *
 * @return array{0: float, 1: float} [x scale, y scale]
 */
function vio_content_scale(VioContext|VioWindow $context): array {}

/**
 * Get information about the primary monitor: native video mode (physical
 * pixels), work area (excludes the taskbar), content scale and name. Without a monitor
 * (null platform) the sizes are 0, the scales 1.0 and the name "".
 *
 * @return array{width:int, height:int, refresh_rate:int, work_x:int, work_y:int, work_width:int, work_height:int, scale_x:float, scale_y:float, name:string}
 */
function vio_monitor_info(VioContext $context): array {}

/**
 * Enumerate all connected monitors (an empty list without any). Each entry has its index (usable with
 * vio_set_fullscreen), name, primary flag, virtual-desktop position, native
 * video mode (physical pixels), work area, refresh rate and content scale.
 *
 * @return list<array{index:int, name:string, primary:bool, x:int, y:int, width:int, height:int, refresh_rate:int, work_x:int, work_y:int, work_width:int, work_height:int, scale_x:float, scale_y:float}>
 */
function vio_monitors(VioContext $context): array {}

/**
 * Enumerate the video modes (resolutions + refresh rates) a monitor supports,
 * for offering a fullscreen resolution picker. Duplicate (width, height,
 * refresh) combinations are collapsed; modes are returned ascending (at most 512 are read from the
 * platform). Pass a mode's width/height/refresh back into vio_set_fullscreen.
 *
 * @param int $monitor Monitor index (from vio_monitors); -1 or out of range = primary monitor.
 * @return list<array{width:int, height:int, refresh_rate:int}> Empty when there is no monitor.
 */
function vio_video_modes(VioContext $context, int $monitor = -1): array {}

/**
 * Get the pixel ratio (framebuffer width / window width). Always 1.0 for headless contexts.
 */
function vio_pixel_ratio(VioContext|VioWindow $context): float {}

/**
 * Create a mesh from vertex data.
 *
 * The 'layout' key defines the vertex attribute layout. Two formats are supported:
 *
 * **Flat format (legacy)** - array of VIO_FLOAT* constants, attributes assigned to
 * sequential locations starting at 0:
 * ```php
 * 'layout' => [VIO_FLOAT3, VIO_FLOAT4]  // location 0: vec3, location 1: vec4
 * ```
 *
 * **Dict format** - array of associative arrays with explicit location and component count.
 * Stride and offsets are computed automatically from the sequential attribute sizes:
 * ```php
 * 'layout' => [
 *     ['location' => 0, 'components' => 3, 'type' => VIO_FLOAT3],  // position
 *     ['location' => 1, 'components' => 3, 'type' => VIO_FLOAT3],  // normal
 *     ['location' => 2, 'components' => 2, 'type' => VIO_FLOAT2],  // uv
 * ]
 * ```
 *
 * Each dict entry accepts:
 * - 'location' (int, 0-15) - vertex attribute location, defaults to sequential index
 * - 'components' (int, 1-4) - number of float components per vertex
 * - 'type' (int, optional) - VIO_FLOAT1..VIO_FLOAT4, used as fallback if 'components' is omitted;
 *   with neither, 3 components
 * An entry with a location outside 0-15 or components outside 1-4 is skipped with a warning; at most 16
 * attributes are read.
 *
 * If no layout is provided, defaults to position-only (vec3, location 0).
 *
 * @param array $config Mesh configuration:
 *   - 'vertices' (float[]|string) - flat interleaved vertex data (required): a float array,
 *     or a string of packed little-endian float32 (pack('g*', ...)) holding whole vertices
 *     of the layout; the string is read in place, no PHP array is built
 *   - 'layout' (array) - vertex attribute layout (optional, see above)
 *   - 'indices' (int[]|string, optional) - index buffer. An int array is stored as uint16
 *     when every index is < 65536 (half the index bandwidth), else uint32. A string holds
 *     packed little-endian uint16 (pack('v*', ...)) or uint32 (pack('V*', ...)) indices,
 *     keeps that width and is range-checked against the vertex count
 *   - 'index_type' (int, optional) - for an int array VIO_INDEX_UINT32 forces 32-bit
 *     indices; for a string it declares the packed width, VIO_INDEX_UINT16 or
 *     VIO_INDEX_UINT32 (default)
 *   - 'adjacency' (bool, optional) - the indices describe plain primitives; vio builds the
 *     adjacency index list for VIO_*_ADJACENCY topologies (each vertex duplicated per triangle)
 * @return VioMesh|false Mesh object, or false (with a warning) on failure: no or empty 'vertices',
 *   a data length that is not a whole number of vertices, an unusable layout, a bad index string or
 *   an out-of-range index, or 'adjacency' on something that is not a triangle list
 */
function vio_mesh(VioContext $context, array $config): VioMesh|false {}

/**
 * Bytes per index of a mesh's index buffer: 2 (uint16), 4 (uint32), 0 when the
 * mesh is not indexed.
 */
function vio_mesh_index_bytes(VioMesh $mesh): int {}

/**
 * GPU time of the most recently completed frame in milliseconds — the span
 * between the frame's first and last GPU command (D3D11/D3D12 timestamp
 * queries, GL_TIMESTAMP, vkCmdWriteTimestamp, Metal GPUStartTime/GPUEndTime).
 * Trails the CPU by one to two frames. -1.0 when the backend has no
 * timestamps (VIO_FEATURE_GPU_TIMESTAMP) or no frame has finished yet.
 */
function vio_gpu_frame_time(VioContext $context): float {}

/**
 * Named GPU timestamp inside the open frame. It closes a section that began at
 * the previous vio_gpu_timestamp of the frame (or at vio_begin):
 *
 *   vio_begin($ctx);
 *   ... shadow passes ...   vio_gpu_timestamp($ctx, 'shadows');
 *   ... main pass ...       vio_gpu_timestamp($ctx, 'main');
 *   vio_end($ctx);
 *
 * Up to 32 marks per frame. Returns false outside a frame, past the limit, or
 * when the backend has no GPU timestamps (VIO_FEATURE_GPU_TIMESTAMP). Names are
 * 1 to 47 bytes without NUL (ValueError otherwise).
 */
function vio_gpu_timestamp(VioContext $context, string $name): bool {}

/**
 * GPU milliseconds of each named section of the most recently completed frame,
 * in mark order: ['shadows' => 1.8, 'main' => 4.2]. A name used twice in one
 * frame adds up. Like vio_gpu_frame_time() it trails the CPU by one to two
 * frames; [] until such a frame has completed, false when the backend has no
 * GPU timestamps.
 *
 * @return array<string, float>|false
 */
function vio_gpu_timings(VioContext $context): array|false {}

/**
 * Counters of the on-disk shader cache (vio_create 'shader_cache'), cumulative
 * for the process: ['dir' => ?string (null when no cache directory is set), 'hits' => int,
 * 'misses' => int, 'stores' => int, 'translations' => int]. 'translations' counts
 * the cacheable translation steps that ran: GLSL to SPIR-V, SPIR-V to HLSL and
 * the reflection passes. With a filled cache these are read from disk. Not counted
 * and not cached: SPIR-V to GLSL (OpenGL) and SPIR-V to MSL (Metal).
 * Tessellation HLSL is counted, but not cached.
 */
function vio_shader_cache_stats(): array {}

/**
 * What the presentation path runs with: ['buffer_count' => int, 'frame_latency' => int
 * (0 = driver default), 'waitable' => bool (frame-latency waitable object in use),
 * 'hdr_output' => bool (HDR10 backbuffer), 'format' => int (0 RGBA8, 8 RGB10A2),
 * 'shader_model' => int (D3D12: 6 with DXC / DXIL, 5 with FXC; D3D11: 5; 0 elsewhere),
 * 'shader_model_version' => int (compile profile as major * 10 + minor: D3D12 60..69, 610 for 6.10, with DXC,
 * 51 with FXC; D3D11 50; 0 elsewhere), 'agility_sdk' => int (D3D12: the Agility SDK version
 * the device runs on, 0 = OS runtime; 0 elsewhere), 'hdr_composite' => bool (HDR composite layer in use)].
 */
function vio_swapchain_info(VioContext $context): array {}

/**
 * API level the backend negotiated and what it can do there - the Metal
 * language ladder (MSL 4.x -> 2.0, pinned with vio_create(['msl_version' => 21])
 * or VIO_METAL_MSL_VERSION): ['backend' => string, 'api' => string ('Metal 4'),
 * 'device' => string, 'shading_language' => string ('MSL'),
 * 'shading_language_version' => int (in use, major * 10 + minor),
 * 'shading_language_max' => int (highest the OS accepts), 'families' => string[]
 * ('apple7', 'mac2', 'metal3', ...), 'caps' => array<string, bool> (device support
 * AND minimum language version), 'vendor_id' => int (PCI vendor, 0x10005 = Mesa,
 * 0 = unknown), 'vendor' => string, 'driver' => string, 'device_type' => string
 * ('discrete' | 'integrated' | 'software' | 'unknown'), 'vram_bytes' => int].
 * D3D11 / D3D12 report the feature level and HLSL shader model, Vulkan the SPIR-V
 * version of the instance / device API, OpenGL the GLSL version. False without a
 * device. 'selected_by' => 'explicit' | 'priority' (plain 'auto') | 'score' | 'benchmark'
 * ('auto' with prefer / require), 'candidates' => the vio_rank_backends()
 * ranking of a scored 'auto' ([] otherwise).
 * 'conventions' => ['rt_origin_top' => bool (row 0 of a target = NDC +Y),
 * 'clip_z_remap' => bool (vio maps the GLSL clip z [-w, w] to the API's [0, w]:
 * D3D, Vulkan, and Metal since 2.40), 'depth_stored' => '(ndc_z + 1) / 2' (what
 * the depth buffer holds for GLSL clip z on every backend - no per-backend
 * conversion)]. 'samplers' => ['total' => texture units per stage - the
 * backend's own limit (OpenGL GL_MAX_TEXTURE_IMAGE_UNITS, D3D11 / Metal 16,
 * D3D12 16 with FXC and up to one frame's slice of the sampler heap with
 * 'shader_model' => 6, 128 on WARP, Vulkan the device's descriptor limits),
 * 'regular' / 'comparison' => the same (any unit may compare), 'comparison_base'
 * => 0, 'textures' / 'sampler_states' => the raw per-stage limits]. A shader
 * reading more units than 'total' fails with a warning. Until
 * SAMPLER-LIMITS-PLAN: 16 in all, D3D12 / Vulkan split 12 regular + 4
 * comparison (8 / 8 up to 2.39). Absent keys = an older vio.
 */
function vio_backend_info(VioContext $context): array|false {}

/**
 * Adapters each registered backend can open, without a context:
 * ['<backend>' => [['index' => int, 'name' => string, 'vendor_id' => int,
 * 'vendor' => string, 'device_id' => int, 'driver' => string, 'device_type' =>
 * 'discrete' | 'integrated' | 'software' | 'unknown', 'vram_bytes' => int,
 * 'features' => int[] (VIO_FEATURE_* the hardware supports)], ...], ...].
 * Preferred (discrete) adapters first. OpenGL lists only the adapter of its
 * live context. A backend name limits the scan; an unknown one is a ValueError.
 */
function vio_adapters(?string $backend = null): array {}

/**
 * The ranking vio_create('auto', ['prefer' => ..., 'require' => [...]]) uses:
 * one candidate per backend with its preferred adapter, eligible ones first,
 * then by score - vendor profile (NVIDIA d3d12 > vulkan > d3d11, AMD vulkan >
 * d3d12, older Intel iGPUs d3d11, Apple metal, Linux vulkan > opengl), discrete
 * before integrated, software rasterizers last, feature points by 'prefer'
 * ('performance' default, 'quality', 'compat' = d3d11 / opengl first, no
 * feature points). 'require' (VIO_FEATURE_* list) filters; a feature the
 * backend cannot tell before a context is checked when vio_create opens it.
 * Entries: ['backend', 'adapter' => ?string, 'vendor', 'device_type', 'score',
 * 'eligible' => bool, 'reason' => ?string, 'benchmark_ms' => ?float]. False on
 * a bad option (warning).
 */
function vio_rank_backends(array $options = []): array|false {}

/**
 * Calibration run without a selection (settings menus, tools): the same scene
 * (64 draws into a render target, a post pass, async compute; headless on the
 * GPU, 256 x 256) on the top 'max' (default 3, 1 up to the number of backends) eligible candidates
 * of the ranking ('prefer' / 'require' as for vio_rank_backends). 'frames' (default 120, 1..2000)
 * per candidate; 'cache' => dir (default: the 'shader_cache' option, else the shader cache directory)
 * keeps the result per (backend, adapter, driver, vio version) in vio-benchmark.json and
 * a hit skips the run. Entries ['backend', 'adapter' => ?string, 'driver',
 * 'ms' (wall time per frame, -1 = failed), 'gpu_ms' (median GPU time, -1
 * unknown), 'cached' => bool], fastest first, failed runs last. Candidates beyond 'max' are not
 * listed. False on a bad 'prefer' / 'require' (warning).
 * vio_create('auto', ['benchmark' => true, 'benchmark_cache' => dir,
 * 'benchmark_frames' => n]) picks the fastest (selected_by 'benchmark').
 */
function vio_benchmark_backends(array $options = []): array|false {}

/**
 * Inline ray tracing (VIO_FEATURE_RAY_QUERY or VIO_FEATURE_RAYTRACING): build a bottom-level
 * acceleration structure per distinct mesh (its location-0 positions and indices) and a
 * top-level structure over the instances. Each instance is an array:
 *  - 'mesh' (VioMesh, required): created on this context with location 0 at least float3, at least
 *    3 vertices
 *  - 'transform' (float[16], optional): column-major 4x4, default identity; the last row is ignored
 *  - 'hit_group' (int 0..7, default 0): the RT pipeline hit group
 *  - 'mask' (int 0..255, default 0xFF): rays skip the instance when mask & cull mask is 0
 *  - 'opacity_micromap' (VIO_FEATURE_OPACITY_MICROMAP): ['subdivision' => 0..12 (default 0),
 *    'format' => 2|4 (default 2), 'states' => string, one byte per micro-triangle, 4^subdivision per
 *    triangle in index order], normally the result of vio_opacity_micromap_bake(). A state is 0
 *    transparent or 1 opaque; format 4 also takes 2 unknown-transparent and 3 unknown-opaque. A mesh
 *    carries one map: instances of the same mesh must give the same one.
 * Shaders query it with GL_EXT_ray_query (rayQueryEXT) in the fragment and compute stages, the
 * RT pipeline traces against it.
 *
 * An empty list, a missing 'mesh', a malformed 'transform', 'hit_group' / 'mask' out of range or a
 * malformed micromap throw ValueError. False + warning where the feature is 0, for a mesh without
 * triangle positions, or when the backend cannot build it.
 */
function vio_acceleration_structure(VioContext $context, array $instances): VioAccelerationStructure|false {}

/**
 * Bake an opacity micromap from an alpha texture, no GPU or context needed. Rays
 * through alpha-tested geometry (leaves, fences) then skip the any-hit shader
 * wherever the map already knows the answer.
 *
 * $options: 'uvs' (float[], u, v per vertex, at least three vertices), 'indices' (int[], optional:
 * the mesh's indices, a multiple of 3, each below the vertex count; without them vertices 0, 1, 2
 * form the first triangle and so on),
 * 'data' (string of width * height * channels bytes), 'width', 'height' (1..65536),
 * 'channels' (1 or 4, default 4; the last one holds alpha), 'subdivision'
 * (0..12, default 4: 4^n micro-triangles per triangle), 'format' (2 or 4,
 * default 4), 'threshold' (0..1, default 0.5), 'clamp' (bool, default false:
 * uvs repeat).
 *
 * Format 4 marks a micro-triangle known only if every texel a bilinear lookup
 * inside it can reach lies on one side of the threshold; the rest is unknown
 * and runs the any-hit shader, so the image stays exact. Format 2 needs no
 * any-hit shader: the covered share decides, edges are as coarse as the
 * subdivision. Reads level 0 only; the any-hit shader must not sample lower mips.
 *
 * Returns ['subdivision', 'format', 'states' (one byte per micro-triangle: 0 transparent, 1 opaque,
 * 2 unknown-transparent, 3 unknown-opaque; format 2 only 0 and 1), 'stats' => ['transparent',
 * 'opaque', 'unknown_transparent', 'unknown_opaque']]; pass it as
 * 'opacity_micromap'. ValueError on malformed input or above 256 MiB of states.
 */
function vio_opacity_micromap_bake(array $options): array {}

/**
 * Update an acceleration structure with a new instance list (same format and validation as
 * vio_acceleration_structure). Returns what it did: 'refit' when every instance
 * keeps its mesh and only transforms change (the top level is updated in place -
 * the cheap per-frame path for moving objects), 'rebuild' when the list changes
 * but all meshes are already in the structure (a new top level over the existing
 * bottom levels), 'full' when a mesh is new (everything is built again). The
 * structure keeps its meshes alive for that. Outside vio_begin / vio_end (false +
 * warning inside); synchronous, waits for frames still using it. False + warning too for an
 * empty list, a structure from another backend, or when the backend cannot update it; a malformed
 * instance throws ValueError.
 */
function vio_acceleration_structure_update(VioContext $context, VioAccelerationStructure $accelerationStructure, array $instances): string|false {}

/**
 * Bind an acceleration structure for the following draws and compute
 * dispatches at the GLSL binding (0..31, ValueError otherwise) of the shader's
 * accelerationStructureEXT (VIO_FEATURE_RAY_QUERY). Warns if the structure was built on another
 * backend.
 */
function vio_bind_acceleration_structure(VioContext $context, VioAccelerationStructure $accelerationStructure, int $binding): void {}

/**
 * Ray tracing pipeline (VIO_FEATURE_RAYTRACING): one raygen shader, one or more
 * miss shaders, triangle hit groups and callables (OPEN-ITEMS-PLAN A13).
 * 'miss' => glsl | list<glsl> (traceRayEXT's missIndex picks one), 'hit_groups' =>
 * list<['closest_hit' => glsl, 'any_hit' => glsl?]> (or the single-group keys
 * 'closest_hit' / 'any_hit'; an instance's 'hit_group' plus sbtRecordOffset picks
 * one), 'callables' => list<glsl> (executeCallableEXT(index)), 'records' =>
 * ['raygen' => bytes, 'miss' => list<bytes>, 'hit_groups' => list<bytes>,
 * 'callables' => list<bytes>] - each group's shader record, up to 256 bytes, read
 * as layout(shaderRecordEXT) buffer (D3D12: root constants of a local root
 * signature, ConstantBuffer<T> : register(b0, space1)). At most 8 of each kind
 * (miss and hit_groups at least 1).
 * D3D12 exports: vio_raygen, vio_miss / vio_miss<k>, vio_closest_hit /
 * vio_closest_hit<k> (+ vio_any_hit / vio_any_hit<k>), vio_callable<k>.
 * $desc keys: 'raygen' (GLSL, GL_EXT_ray_tracing, required), 'miss' (required), 'hit_groups' or
 * 'closest_hit' (one of the two is required), 'any_hit' (GLSL, optional), 'max_recursion' (int 1..31,
 * default 1), 'payload_size' (bytes 4..4096, default 32, used by D3D12 only; ValueError outside the
 * range on every backend), 'hlsl' (string, D3D12).
 * Vulkan (VK_KHR_ray_tracing_pipeline) compiles the GLSL stages. D3D12 (DXR 1.0,
 * needs vio_create(['shader_model' => 6])) compiles 'hlsl' as one DXC library
 * (lib_6_3) with the exports vio_raygen, vio_miss, vio_closest_hit and, when
 * 'any_hit' is given, vio_any_hit; the payload struct is the library's own,
 * at most 'payload_size' bytes. HLSL contract: the bound acceleration
 * structure is RaytracingAccelerationStructure at t0, a buffer bound with
 * vio_rt_bind_buffer(..., $binding) is RWStructuredBuffer / RWByteAddressBuffer
 * at u<$binding>; no other resources. GLSL: the accelerationStructureEXT and
 * the std430 buffers at their bindings (set 0).
 * A missing or mistyped key, a list of the wrong length or an oversized record throws ValueError.
 * False + warning where the feature is 0, a stage does not compile or the backend cannot build it.
 */
function vio_rt_pipeline(VioContext $context, array $desc): VioRtPipeline|false {}

/**
 * Bind a storage buffer (vio_storage_buffer) at $binding (0..15, ValueError otherwise; buffers and
 * textures together at most 16 per pipeline) for the following vio_trace_rays of $pipeline. Rebinding
 * a binding replaces it; the pipeline keeps a reference. Warns when the buffer is not a storage buffer
 * or the pipeline was built on another backend. Read the result with vio_storage_buffer_read().
 */
function vio_rt_bind_buffer(VioContext $context, VioRtPipeline $pipeline, VioBuffer $buffer, int $binding): void {}

/**
 * Bind a texture at $binding (1..15, ValueError otherwise; 0 is the acceleration structure) for the
 * following vio_trace_rays of $pipeline: the stages read it as layout(binding =
 * $binding) uniform sampler2D with its own filter / wrap (textureLod - ray tracing
 * stages have no derivatives). D3D12: Texture2D at t<$binding> with a linear /
 * repeat SamplerState at s<$binding>. Rebinding replaces; up to 16 resources
 * (buffers and textures) per pipeline; the pipeline keeps a reference. Warns when the
 * texture has no image on this context or the pipeline was built on another backend.
 */
function vio_rt_bind_texture(VioContext $context, VioRtPipeline $pipeline, VioTexture $texture, int $binding): void {}

/**
 * Launch $width * $height * $depth raygen invocations (gl_LaunchIDEXT /
 * DispatchRaysIndex) against the acceleration structure bound with
 * vio_bind_acceleration_structure(). Each dimension is 1..65536 and the product at most 2^30
 * (ValueError otherwise). Outside vio_begin / vio_end it is
 * synchronous (the buffers are complete on return); inside a frame it is recorded
 * in order with the frame's draws and async compute dispatches - later work of the
 * frame sees its writes, vio_storage_buffer_read() waits for it (mid-frame too).
 * Warns when the pipeline was built on another backend or the backend cannot trace.
 */
function vio_trace_rays(VioContext $context, VioRtPipeline $pipeline, int $width, int $height, int $depth = 1): void {}

/**
 * Slot of $texture in the context's bindless texture table (VIO_FEATURE_BINDLESS,
 * BINDLESS-PLAN.md). Shaders read the table as
 *   layout(set = 1, binding = 0) uniform texture2D vio_textures[];
 *   layout(set = 1, binding = 1) uniform sampler vio_sampler;   // linear, repeat
 *   layout(set = 1, binding = 2) uniform sampler vio_sampler_nearest;         // optional
 *   layout(set = 1, binding = 3) uniform sampler vio_sampler_clamp;           // optional
 *   layout(set = 1, binding = 4) uniform sampler vio_sampler_nearest_clamp;   // optional
 *   layout(set = 1, binding = 5) uniform textureCube vio_cubes[];             // VioCubemap slots
 *   layout(set = 1, binding = 6) uniform texture2DArray vio_texture_arrays[]; // layered VioTexture slots
 *   layout(set = 1, binding = 7) uniform sampler vio_sampler_aniso;           // optional: linear, repeat, 16x anisotropic
 *   layout(set = 1, binding = 8) uniform sampler vio_sampler_aniso_clamp;     // optional: the same, clamped to the edge
 * and index it with nonuniformEXT (GL_EXT_nonuniform_qualifier). The first call adds
 * the texture and keeps it alive until vio_texture_release_index or vio_destroy; later
 * calls return the same slot. 2D textures, texture arrays and cubemaps share the
 * 1024 slots; a slot is read through the array of its kind. 3D textures and
 * render-target wrappers stay out. False (with a warning) without the feature, for a texture that
 * cannot enter the table (3D, render-target wrapper, destroyed) or when all 1024 slots are taken.
 */
function vio_texture_index(VioContext $context, VioTexture|VioCubemap $texture): int|false {}

/**
 * Free the bindless slot of $texture. Frames already recorded may still read it, so
 * the table keeps the entry and the texture for 4 more vio_begin calls; after that
 * the slot is cleared and vio_texture_index hands it out again. The texture can
 * re-enter the table at once (under a new slot). False when it is not in the table.
 */
function vio_texture_release_index(VioContext $context, VioTexture|VioCubemap $texture): bool {}

/**
 * Sampler feedback. Two paths, used together where both exist (A15):
 *   - GLSL (VIO_FEATURE_SAMPLER_FEEDBACK_GLSL, every backend with fragment storage): prepend
 *     VIO_SAMPLER_FEEDBACK_GLSL to the fragment source and call vio_write_feedback($sampler, $uv)
 *     next to the sample; the map lives at fragment storage binding 3.
 *   - hardware (VIO_FEATURE_SAMPLER_FEEDBACK; D3D12 with SM 6.5 + SamplerFeedbackTier 0.9):
 * bind the MinMip feedback map paired with $texture (created on first use) for the
 * following draws; null unbinds. GLSL has no sampler feedback, so the fragment stage is an
 * HLSL override, vio_shader(['vertex' => …, 'fragment' => $glsl, 'hlsl' => ['fragment' => $ps]]),
 * whose `main` declares
 *   FeedbackTexture2D<SAMPLER_FEEDBACK_MIN_MIP> vio_feedback : register(u0, space2);
 * and calls vio_feedback.WriteSamplerFeedback($tex, $sampler, $uv) next to its sample.
 * Texture / sampler registers follow vio's scheme (t0 / s0 for unit 0, cbuffer b0 with the
 * layout of the GLSL fragment uniforms), inputs use the SPIRV-Cross semantics
 * (TEXCOORD<location>), entry point `main`. One map entry covers a region of mip 0: the
 * largest power of two <= half the shorter side, between 4 and 128 texels (128 x 128 =
 * one 64 KB tile of a 32-bit texture). False + warning without the feature or for
 * 3D / array / borrowed textures and textures smaller than 8 x 8.
 */
function vio_sampler_feedback_bind(VioContext $context, ?VioTexture $texture): bool {}

/**
 * Decode the feedback map of $texture: ['regions_x' => int, 'regions_y' => int,
 * 'region' => int (mip-0 texels per region edge), 'min_mip' => list<int|null>] row by row,
 * the lowest mip sampled in each region since the last clear, null = never sampled.
 * Waits for the GPU (also mid-frame, like vio_read_render_target). False + warning without the
 * feature, for a texture that is not a plain 2D texture, or when it has no map yet (vio_sampler_feedback_bind
 * or vio_sampler_feedback_clear creates it).
 */
function vio_sampler_feedback_read(VioContext $context, VioTexture $texture): array|false {}

/**
 * Reset the feedback map of $texture to "never sampled" (creates it if needed). True on success;
 * false + warning without the feature or for a texture that is not a plain 2D texture.
 */
function vio_sampler_feedback_clear(VioContext $context, VioTexture $texture): bool {}

/**
 * Draw a mesh with arguments read from a storage buffer (VIO_FEATURE_INDIRECT_DRAW) -
 * typically written by a compute pass (GPU culling / LOD selection). Per draw record:
 * indexed meshes 5 uint32 {indexCount, instanceCount, firstIndex, baseVertex, firstInstance}
 * (stride 20), unindexed 4 uint32 {vertexCount, instanceCount, firstVertex, firstInstance}
 * (stride 16). $maxDraws consecutive records starting at $offset bytes are issued; a record
 * with instanceCount 0 draws nothing. Create the buffer with vio_storage_buffer(['indirect'
 * => true]) (D3D11 needs the flag). Per-instance data comes from vio_bind_storage_buffer().
 * Must be called between vio_begin and vio_end (warning otherwise). Without the feature an E_NOTICE
 * is raised and nothing is drawn; a warning when offset + maxDraws * stride exceeds the buffer size
 * or a mesh shader is bound. Nothing is drawn, silently, when $args is not a storage buffer, $maxDraws
 * is below 1 or $offset is negative.
 */
function vio_draw_indirect(VioContext $context, VioMesh $mesh, VioBuffer $args, int $maxDraws = 1, int $offset = 0): void {}

/**
 * Launch $x * $y * $z task workgroups of the bound mesh pipeline (VIO_FEATURE_MESH_SHADER) -
 * mesh workgroups directly when the shader has no 'task' stage. Each count 0..65535 (ValueError
 * outside; 0 draws nothing). Between vio_begin and vio_end; warns outside, without the feature, or
 * when the bound pipeline's shader has no 'mesh' stage. D3D12: DispatchMesh (SM 6.5 + MeshShaderTier),
 * Vulkan: vkCmdDrawMeshTasksEXT, Metal: drawMeshThreadgroups (Metal 3, Apple7 / Mac2).
 */
function vio_draw_mesh_tasks(VioContext $context, int $x, int $y = 1, int $z = 1): void {}

/**
 * vio_draw_mesh_tasks with the group counts read from a storage buffer: $maxDraws records of
 * 3 uint32 {x, y, z} (stride 12) starting at $offset bytes (multiple of 4) - typically written
 * by a compute pass. Create the buffer with vio_storage_buffer(['indirect' => true]). Same
 * preconditions and warnings as vio_draw_mesh_tasks, plus a warning when offset + maxDraws * 12
 * exceeds the buffer; nothing is drawn, silently, for a non-storage buffer, $maxDraws below 1 or a
 * negative or unaligned $offset.
 */
function vio_draw_mesh_tasks_indirect(VioContext $context, VioBuffer $args, int $maxDraws = 1, int $offset = 0): void {}

/**
 * Work graph (VIO_FEATURE_WORK_GRAPHS, Shader Model 6.8 node shaders; D3D12 only, false +
 * warning elsewhere). $desc = ['hlsl' => string, 'entry' => string, 'record_size' => int].
 * HLSL only - GLSL has no node shaders. Contract:
 *   - 'hlsl' is a library compiled as lib_6_8 with DXC (shader_model => 6 and dxcompiler.dll);
 *     every [Shader("node")] function in it becomes a node of one graph.
 *   - 'entry' names the node vio_dispatch_graph() feeds (1..255 characters); its input record (the
 *     DispatchNodeInputRecord / ThreadNodeInputRecord / GroupNodeInputRecords struct) is
 *     'record_size' bytes (1..32768) and laid out as the packed records passed in.
 *   - Resources: storage buffers bound with vio_work_graph_bind_buffer() at
 *     RWByteAddressBuffer / RWStructuredBuffer<T> : register(u0..u7) in space 0. No textures,
 *     samplers or constant buffers; pass parameters in the records.
 * A missing or empty 'hlsl' / 'entry' or a 'record_size' outside 1..32768 throws ValueError; a library
 * that does not compile returns false with a warning that carries the compiler message.
 */
function vio_work_graph(VioContext $context, array $desc): VioWorkGraph|false {}

/**
 * Bind a storage buffer (vio_storage_buffer) to register(u$slot) of every node of
 * $graph; $slot is 0..7 (ValueError otherwise). Rebinding a slot replaces it; the graph keeps a
 * reference. After a dispatch the buffer is readable with vio_storage_buffer_read().
 */
function vio_work_graph_bind_buffer(VioContext $context, VioWorkGraph $graph, VioBuffer $buffer, int $slot): void {}

/**
 * Launch $graph with $count records for its entry node ($records holds $count *
 * record_size bytes, D3D12_DISPATCH_MODE_NODE_CPU_INPUT). $count is 1..16777215 and $records must
 * hold at least $count * record_size bytes (ValueError otherwise). Outside vio_begin/vio_end the
 * call waits for the graph to finish; inside a frame it runs in order with the frame's
 * draws and dispatches.
 */
function vio_dispatch_graph(VioContext $context, VioWorkGraph $graph, string $records, int $count): void {}

/**
 * Variable rate shading (VIO_FEATURE_SHADING_RATE, D3D12 VRS Tier 1+): the fragment
 * shader runs once per 1x2 / 2x1 / 2x2 / 4x4 pixel block for every following draw while
 * geometry, depth and the resolution stay untouched - the cheapest performance tier.
 * Sticky until changed (re-armed every frame); set VIO_SHADING_RATE_1X1 before UI and
 * post-processing. $rate is one of VIO_SHADING_RATE_1X1 / 1X2 / 2X1 / 2X2 / 4X4 (anything else warns
 * and returns false). Returns false when the backend has no VRS or the rate is not offered
 * (VIO_SHADING_RATE_4X4 needs the device's additional-rates capability).
 */
function vio_set_shading_rate(VioContext $context, int $rate): bool {}

/**
 * Shading-rate image (VIO_FEATURE_SHADING_RATE_IMAGE, D3D12 VRS Tier 2): one
 * VIO_SHADING_RATE_* byte per screen tile, row by row ($tilesX * $tilesY bytes, the
 * tile edge is vio_shading_rate_tile_size()). Each tile shades at the coarser of its
 * own rate and the set / per-primitive rate (combiner MAX). Sticky across frames like
 * vio_set_shading_rate; null clears it. $tilesX and $tilesY (1..4096) are required with
 * non-null $rates. False where the feature is 0; false + warning when the byte count does not match
 * the tile count or a byte is not a VIO_SHADING_RATE_* value.
 */
function vio_set_shading_rate_image(VioContext $context, ?string $rates, int $tilesX = 0, int $tilesY = 0): bool {}

/**
 * Edge of one shading-rate image tile in pixels (D3D12 ShadingRateImageTileSize:
 * 8, 16 or 32); 0 without VIO_FEATURE_SHADING_RATE_IMAGE.
 */
function vio_shading_rate_tile_size(VioContext $context): int {}

/**
 * Cooperative-matrix shapes (VIO_FEATURE_COOPERATIVE_MATRIX, GL_KHR_cooperative_matrix):
 * the subgroup-scope tiles compute kernels can multiply with coopMatMulAdd, as
 * ['m' => int, 'n' => int, 'k' => int, 'a' => string, 'b' => string, 'c' => string,
 * 'result' => string] (A is M x K, B is K x N, C / result M x N; types 'float16',
 * 'float32', 'sint8', 'uint8', 'sint32', 'bfloat16', ...). Vulkan lists the device's
 * VK_KHR_cooperative_matrix properties, Metal 8 x 8 x 8 simdgroup_matrix shapes;
 * [] without the feature.
 */
function vio_cooperative_matrix_shapes(VioContext $context): array {}

/**
 * Draw a mesh with the bound pipeline (vio_bind_pipeline) and the uniforms / textures set so far.
 * Must be called between vio_begin() and vio_end(). Warns when the bound shader is a mesh shader
 * (use vio_draw_mesh_tasks()).
 */
function vio_draw(VioContext $context, VioMesh $mesh): void {}

/**
 * Draw a filled or outlined rectangle.
 *
 * Must be called between vio_begin() and vio_end() (otherwise a warning is raised and nothing is drawn).
 * The current 2D transform (vio_push_transform) is applied. Draws are queued in the 2D batch and sorted
 * by 'z'; the batch is flushed by vio_draw_2d() or at vio_end().
 *
 * @param VioContext $context Rendering context.
 * @param float $x Left edge.
 * @param float $y Top edge.
 * @param float $width Width.
 * @param float $height Height.
 * @param array|null $options Supported keys:
 *   - 'color' => int         ARGB as 0xAARRGGBB (0xFFFF0000 = opaque red). Default 0xFFFFFFFF (white).
 *   - 'fill' => int          Alias of 'color'; if both are given 'color' wins.
 *   - 'outline' => bool      Draw only the border instead of a filled area. Default false.
 *   - 'line_width' => float  Border thickness in pixels, drawn inside the rectangle. Only with 'outline'. Default 1.0.
 *   - 'z' => float           Sort key; higher values are drawn on top. Default 0.0.
 * @return void
 */
function vio_rect(VioContext $context, float $x, float $y, float $width, float $height, ?array $options = null): void {}

/**
 * Draw a filled or outlined circle.
 *
 * Must be called between vio_begin() and vio_end(). The circle is approximated by a polygon.
 *
 * @param VioContext $context Rendering context.
 * @param float $cx Center X.
 * @param float $cy Center Y.
 * @param float $radius Radius in pixels.
 * @param array|null $options Supported keys:
 *   - 'color' => int         ARGB as 0xAARRGGBB. Default 0xFFFFFFFF (white).
 *   - 'fill' => int          Alias of 'color'; if both are given 'color' wins.
 *   - 'outline' => bool      Draw a ring instead of a filled disc. Default false.
 *   - 'line_width' => float  Ring thickness, centered on the radius. Only with 'outline'. Default 2.0.
 *   - 'segments' => int      Polygon edge count, clamped to 3..128. Default is the built-in circle resolution.
 *   - 'z' => float           Sort key; higher values are drawn on top. Default 0.0.
 * @return void
 */
function vio_circle(VioContext $context, float $cx, float $cy, float $radius, ?array $options = null): void {}

/**
 * Draw a line between two points.
 *
 * Must be called between vio_begin() and vio_end(). The line is drawn as a quad, so any thickness works
 * on every backend. A zero-length line draws nothing.
 *
 * @param VioContext $context Rendering context.
 * @param float $x1 Start X.
 * @param float $y1 Start Y.
 * @param float $x2 End X.
 * @param float $y2 End Y.
 * @param array|null $options Supported keys:
 *   - 'color' => int   ARGB as 0xAARRGGBB. Default 0xFFFFFFFF (white).
 *   - 'width' => float Thickness in pixels. Default 1.0.
 *   - 'z' => float     Sort key; higher values are drawn on top. Default 0.0.
 * @return void
 */
function vio_line(VioContext $context, float $x1, float $y1, float $x2, float $y2, ?array $options = null): void {}

/**
 * Draw a textured sprite.
 *
 * Must be called between vio_begin() and vio_end(). The texture is kept alive until the batch is flushed.
 * Without options the whole texture is drawn at (0, 0) in its native size.
 *
 * @param VioContext $context Rendering context.
 * @param VioTexture $texture Texture to draw.
 * @param array|null $options Supported keys:
 *   - 'x' => float, 'y' => float        Top-left position. Default 0.
 *   - 'width' => float, 'height' => float  Size before scaling. Default the full texture size, also when a source region is set.
 *   - 'scale_x' => float, 'scale_y' => float  Multiplied with width/height. Default 1.0.
 *   - 'color' => int                    ARGB tint multiplied with the texture, 0xAARRGGBB. Default 0xFFFFFFFF (no tint).
 *   - 'src_x' => float, 'src_y' => float, 'src_w' => float, 'src_h' => float
 *                                       Source region in texels (atlas / sprite-sheet cell). Default the whole texture.
 *   - 'z' => float                      Sort key; higher values are drawn on top. Default 0.0.
 * @return void
 */
function vio_sprite(VioContext $context, VioTexture $texture, ?array $options = null): void {}

/**
 * Load a TTF font for text rendering.
 *
 * The glyph atlas is rasterized at $size * $scale physical pixels, while every
 * glyph metric (vio_text positions, vio_text_measure results) is reported in
 * logical $size units. Pass $scale = devicePixelRatio (e.g. framebuffer/logical
 * magnification) so text stays crisp when a transform magnifies it. $scale < 1
 * is clamped to 1.0.
 *
 * @param string $path  TrueType / OpenType file; stream wrappers such as phar:// work.
 * @param float  $size  Font size in logical pixels (hhea ascender - descender, see 'em_size').
 * @param float  $scale Atlas magnification, see above.
 *
 * Options:
 *   'sdf' => true | int  Signed-distance-field atlas: glyph edges stay sharp at any
 *                        magnification (2D transforms, zoomed UI). An int sets the
 *                        spread in atlas pixels (default size*scale/8, 2..32).
 *                        Needs the HarfBuzz build; vio_font_info()['sdf'] reports the
 *                        spread in use (0 = coverage atlas). Rasterize an SDF font
 *                        at 24 px or more: below that, thin strokes come out
 *                        narrower than the coverage glyphs.
 *   'em_size' => true    Rasterize the glyphs per em: $size * $scale px = 1 em, the
 *                        size the HarfBuzz advances are laid out with. By default
 *                        the shaped path rasterizes per pixel height (hhea ascender
 *                        - descender = size), so a font whose ascender - descender
 *                        exceeds its unitsPerEm gets glyphs smaller than their
 *                        advances (Inter 83 %, Noto Sans CJK 69 %, Noto Sans Arabic
 *                        about half) and looks letter-spaced. With the option widths,
 *                        wrapping and the first baseline stay as they are; the
 *                        glyphs, and with them the single-line height of
 *                        vio_text_measure(), grow to match. The natural line height
 *                        (multi-line text, vertical column pitch) grows with them
 *                        to the font's own ascender - descender + line gap per em
 *                        (Inter 1.21 x size, Noto Sans CJK 1.45, Noto Sans Arabic
 *                        2.1); the 'line_height' option of vio_text() overrides it.
 *                        Atlases may be a step larger and hold fewer glyphs once at
 *                        the 4096 px limit.
 *                        Check defined('VIO_HAS_FONT_EM_SIZE') && VIO_HAS_FONT_EM_SIZE;
 *                        vio_font_info()['em_size'] reports it. Needs the HarfBuzz
 *                        build; vio_font_load_async() fonts have no shaping (their
 *                        advances and glyphs both stay per pixel height).
 *
 * @return VioFont|false Font object, or false with a warning when the context is not initialized or
 *   the file cannot be read or is not a TrueType/OpenType font
 */
function vio_font(VioContext $context, string $path, float $size = 24.0, float $scale = 1.0, ?array $options = null): VioFont|false {}

/**
 * Draw text using a loaded font. The text is UTF-8; (x, y) is the left end of the first baseline
 * (top-right corner of the first column with 'vertical'). Must be called between vio_begin() and
 * vio_end() (otherwise a warning is raised and nothing is drawn). The current 2D transform is
 * applied; the glyphs are queued in the 2D batch like vio_sprite().
 *
 * With HarfBuzz shaping enabled (VIO_HAS_SHAPING === 1), '\n' always starts a
 * new line and 'max_width' turns on word wrapping. Without it glyphs are placed one per codepoint,
 * '\n' and 'max_width' have no effect and 'vertical' warns.
 *
 * @param array|null $options Supported keys:
 *   - 'color' => int         ARGB as 0xAARRGGBB. Default 0xFFFFFFFF (white).
 *   - 'z' => float           Sort key; higher values are drawn on top. Default 0.0.
 *   - 'max_width' => float   Soft word wrap at this width in logical pixels; <= 0 (default) = no wrap.
 *   - 'line_height' => float Line distance in logical pixels (column pitch with 'vertical').
 *                            Default 0 = the font's natural line height.
 *   - 'vertical' => bool     HarfBuzz: top-to-bottom columns, upright glyphs with vertical forms;
 *                            (x, y) = top-right corner, '\n' starts the next column to the left,
 *                            max_width is ignored. Default false.
 */
function vio_text(VioContext $context, VioFont $font, string $text, float $x, float $y, ?array $options = null): void {}

/**
 * Draw a filled or outlined rounded rectangle.
 *
 * Must be called between vio_begin() and vio_end().
 *
 * @param VioContext $context Rendering context.
 * @param float $x Left edge.
 * @param float $y Top edge.
 * @param float $width Width.
 * @param float $height Height.
 * @param float $radius Corner radius in pixels, clamped to 0..min(width, height) / 2.
 * @param array|null $options Supported keys:
 *   - 'color' => int         ARGB as 0xAARRGGBB. Default 0xFFFFFFFF (white).
 *   - 'fill' => int          Alias of 'color'; if both are given 'color' wins.
 *   - 'outline' => bool      Draw only the border. Default false.
 *   - 'line_width' => float  Border thickness, centered on the edge. Only with 'outline'. Default 2.0.
 *   - 'z' => float           Sort key; higher values are drawn on top. Default 0.0.
 * @return void
 */
function vio_rounded_rect(VioContext $context, float $x, float $y, float $width, float $height, float $radius, ?array $options = null): void {}

/**
 * Measure the dimensions of a text string without rendering it, in logical pixels.
 *
 * Pass the same wrapping options as vio_text() ('max_width', 'line_height') to
 * measure wrapped/multi-line text. Without shaping (VIO_HAS_SHAPING === 0) the result has no
 * 'lines' key and the options are ignored. False with a warning for an invalid font.
 *
 * @param array|null $options Supported keys:
 *   - 'max_width' => float   Soft word wrap width; <= 0 (default) = no wrap.
 *   - 'line_height' => float Line distance; default 0 = the font's natural line height.
 *   - 'vertical' => bool     Measure top-to-bottom columns (width = columns x line height,
 *                            height = longest column, lines = columns). Default false.
 * @return array{width: float, height: float, lines?: int}|false
 */
function vio_text_measure(VioFont $font, string $text, ?array $options = null): array|false {}

/**
 * True if $font carries a real glyph for the given Unicode $codepoint.
 *
 * Reliable coverage detection for font-fallback routing. Unlike advance width
 * (a font's .notdef box can measure non-zero on some FreeType builds), this
 * reports actual glyph presence via the HarfBuzz nominal-glyph lookup, so a
 * fallback chain never lets the primary font claim an uncovered codepoint.
 */
function vio_font_has_glyph(VioFont $font, int $codepoint): bool {}

/**
 * Glyph atlas of a font: ['glyphs' => int (glyphs in the face; legacy path: packed
 * codepoints), 'rasterized' => int (glyphs in the atlas so far), 'atlas_size' =>
 * int (side in px), 'lazy' => bool, 'sdf' => int (distance-field spread in atlas px,
 * 0 = coverage atlas), 'em_size' => bool (glyphs rasterized per em, see
 * vio_font())]. With HarfBuzz the atlas fills on demand on
 * every backend: vio_text rasterizes new glyphs and uploads only the rectangle
 * they dirtied; vio_text_measure rasterizes nothing. False for an invalid font.
 */
function vio_font_info(VioFont $font): array|false {}

/**
 * Load a font file as a VioFontFace for vio_text_bitmap().
 *
 * Unlike vio_font() it builds no glyph atlas and needs no context, so it is cheap
 * even for a large CJK face and works without a GPU (build tools, worker threads).
 * TrueType, OpenType (CFF) and the first face of a collection (.ttc) are read.
 * Stream wrappers such as phar:// work. False with a warning when the file cannot be read or is
 * not a usable font.
 */
function vio_font_face(string $path): VioFontFace|false {}

/**
 * True if $face carries a real glyph for the Unicode $codepoint (false for a codepoint outside
 * 0..0x10FFFF).
 */
function vio_font_face_has_glyph(VioFontFace $face, int $codepoint): bool {}

/**
 * Lay out one line of text and rasterize it into an 8-bit coverage bitmap.
 *
 * $faces is a face or a fallback chain: the first face that covers a codepoint
 * claims it, and a segment keeps its face while that face covers the next
 * codepoint. With HarfBuzz (VIO_HAS_SHAPING) the line is bidi-resolved and
 * shaped like vio_text() (Arabic joining, ligatures, marks); without it glyphs
 * are placed left to right with kerning. $size is in pixels per em and must be > 0.
 *
 * The bitmap is row-major, top row first, one byte per pixel. Draw it with its
 * pen origin at column 'origin_x' and its baseline at row 'baseline'. 'advance'
 * is the pen advance of the whole line. Text without ink (spaces, an empty string) has width and
 * height 0. ['measure' => true] returns the metrics without 'data'.
 *
 * An empty $faces list or a $size <= 0 throws ValueError, a non-face entry TypeError. False if a face
 * is no longer valid.
 *
 * @param VioFontFace|list<VioFontFace> $faces
 * @param array{measure?: bool}|null $options 'measure' (bool, default false): skip the rasterization
 * @return array{width: int, height: int, origin_x: int, baseline: int, advance: float, data?: string}|false
 */
function vio_text_bitmap(VioFontFace|array $faces, string $text, float $size, ?array $options = null): array|false {}

/**
 * Push a 2D affine transform onto the stack. It is applied to everything drawn by the 2D functions
 * (vio_rect, vio_sprite, vio_text, ...) and to scissor rectangles pushed afterwards. A pushed
 * transform is combined with the one below it (the new one acts first, the older ones on top), so
 * nesting works as expected. The stack holds 32 entries (warning on overflow).
 * Matrix layout: | a b e |  (a,b,c,d = 2x2 rotation/scale, e,f = translation)
 *                | c d f |
 *                | 0 0 1 |
 * A point maps to (a*x + b*y + e, c*x + d*y + f).
 */
function vio_push_transform(VioContext $context, float $a, float $b, float $c, float $d, float $e, float $f): void {}

/**
 * Pop the top 2D transform pushed by vio_push_transform(). Warns when the stack is empty.
 */
function vio_pop_transform(VioContext $context): void {}

/**
 * Push a 2D scissor rectangle (pixels of the current target, x/y = top-left); 2D drawing is clipped to
 * it. The rectangle is mapped through the current 2D transform at push time (corner points only, so
 * scale and translation are exact, a rotation is not). Nested rectangles are intersected with the
 * parent; no overlap leaves an empty scissor that clips everything. The stack holds 32 entries
 * (warning on overflow). Pop it with vio_pop_scissor().
 */
function vio_push_scissor(VioContext $context, float $x, float $y, float $w, float $h): void {}

/**
 * Pop the top 2D scissor rectangle pushed by vio_push_scissor(). Warns when the stack is empty.
 */
function vio_pop_scissor(VioContext $context): void {}

/**
 * Flush all batched 2D draws (vio_rect, vio_circle, vio_line, vio_sprite, vio_text, ...), sorted by their
 * 'z' option. Called automatically at vio_end(); call it earlier to interleave 2D and 3D drawing.
 * Must be called between vio_begin() and vio_end() (warning otherwise).
 */
function vio_draw_2d(VioContext $context): void {}

/**
 * Compile a shader program from vertex and fragment source.
 * Accepts GLSL (compiled to SPIR-V via glslang) or raw SPIR-V binary.
 * Format is auto-detected from SPIR-V magic number if not specified.
 * Every failure (missing or mistyped key, compile error, stage the backend lacks) returns false
 * with a warning; nothing throws.
 *
 * 'format' => VIO_SHADER_AUTO (default) | VIO_SHADER_GLSL | VIO_SHADER_SPIRV | VIO_SHADER_GLSL_RAW.
 *   VIO_SHADER_GLSL_RAW (OpenGL) hands the text to the driver unchanged, without the SPIR-V round
 *   trip; other backends compile it like VIO_SHADER_GLSL.
 *
 * 'view_count' => 2..4 (VIO_FEATURE_MULTIVIEW): a multiview shader (GLSL GL_EXT_multiview,
 *   gl_ViewIndex). Every draw with it runs once per view, view v into layer v of a layered
 *   target ('layers' >= view_count) bound with VIO_RT_ALL_LAYERS. Not with a 'mesh' stage; with
 *   geometry / tessellation stages it needs VIO_FEATURE_MULTIVIEW_GEOMETRY / _TESSELLATION;
 *   refused (warning + false) where the feature is 0.
 *
 * Optional stages (same encoding as 'vertex' / 'fragment'):
 *   'geometry'                     - geometry shader; requires VIO_FEATURE_GEOMETRY
 *   'tess_control' + 'tess_eval'   - tessellation pair (always both); requires VIO_FEATURE_TESSELLATION;
 *                                    the pipeline then draws VIO_PATCHES ('patch_vertices' control points)
 * Backends reporting the feature as 0 (Metal, OpenGL < 3.2 / 4.0, D3D with a SPIRV-Cross that cannot
 * emit the stage - tessellation is not emitted to HLSL at all) return false with a warning, unless the
 * backend has VIO_FEATURE_HLSL_STAGE_OVERRIDE (D3D11 / D3D12) and 'hlsl' supplies the stage:
 *   'hlsl' => ['geometry' | 'tess_control' | 'tess_eval' => HLSL source]
 *     compiled as-is instead of the transpiled GLSL stage (hs_/ds_/gs_5_x, DXIL under shader model 6).
 *     The GLSL stage stays required (GL / Vulkan use it, and its uniforms define the layout): declare
 *     the same uniforms in `cbuffer ... : register(b0)` in the same order - a mismatch warns. Inputs use
 *     the semantics SPIRV-Cross gives the previous stage's outputs (SV_Position, TEXCOORD<location>);
 *     the source outputs D3D clip space (z in [0, w]). Also the way to [instance(N)] on D3D.
 *   'hlsl' => ['fragment' => HLSL source] (D3D12) replaces the fragment stage, e.g. for
 *     WriteSamplerFeedback (see vio_sampler_feedback_bind); the GLSL fragment stage stays required.
 * Geometry stages may use layout(invocations = N) where VIO_FEATURE_GEOMETRY_INSTANCING is 1, and the
 * VIO_*_ADJACENCY topologies (vio_mesh(['adjacency' => true]) builds the TRIANGLES_ADJACENCY indices).
 * Mesh pipelines (VIO_FEATURE_MESH_SHADER, GL_EXT_mesh_shader): 'mesh' => GLSL mesh stage replaces
 * 'vertex' (giving both is refused), 'task' => optional task (amplification / object) stage (needs
 * 'mesh'); draw them with vio_draw_mesh_tasks() / vio_draw_mesh_tasks_indirect(), not vio_draw(). They do
 * not combine with geometry / tessellation stages. The mesh stage's
 * uniforms are set with vio_set_uniform() like vertex uniforms (a task stage shares that block).
 * Both stages read `readonly` storage buffers at bindings 0..3 (vio_bind_storage_buffer), the
 * same buffer under the same binding in task and mesh stage (D3D12: root SRVs t0..t3, space 2).
 * Without the feature 'mesh' returns false with a warning.
 * Portable geometry shaders read input positions from a user varying (`layout(location = N) in vec4 vPos[]`
 * exported by the vertex stage), not from gl_in[].gl_Position, which D3D cannot translate.
 * Uniforms declared in an extra stage are set with
 * vio_set_uniform() like any other; on D3D a texture sampled in an extra stage is bound at the register
 * the fragment-stage sampler map resolves its unit to (declare samplers in the same order per stage).
 *
 * @param array $config ['vertex' => string (required unless 'mesh'), 'fragment' => string (required),
 *                      'geometry' => ?string, 'tess_control' => ?string, 'tess_eval' => ?string,
 *                      'hlsl' => ?array, 'mesh' => ?string, 'task' => ?string,
 *                      'view_count' => int (2..4),
 *                      'format' => int (VIO_SHADER_AUTO|VIO_SHADER_GLSL|VIO_SHADER_SPIRV|VIO_SHADER_GLSL_RAW)]
 * @return VioShader|false Shader object or false on failure
 */
function vio_shader(VioContext $context, array $config): VioShader|false {}

/**
 * Reflect shader resources from the SPIR-V stored in a VioShader.
 *
 * @return array|false Array keyed by stage: 'vertex' and 'fragment' (each present when that stage reflected
 *  successfully; a stage that fails to reflect is skipped with an E_NOTICE), plus 'geometry', 'tess_control'
 *  and 'tess_eval' when the shader has that stage. Every stage array has the lists
 *  'inputs' (items: name, location, binding), 'ubos' (name, set, binding), 'textures' (name, set, binding),
 *  'uniforms' (name, binding) and 'storage_buffers' (name, set, binding). False with a warning when the
 *  shader is not valid or holds no SPIR-V (e.g. a raw GLSL shader).
 */
function vio_shader_reflect(VioShader $shader): array|false {}

/**
 * Create a rendering pipeline with shader and state configuration.
 *
 * @param array $config Only 'shader' is required; every other key is optional.
 *                      ['shader' => VioShader,
 *                       'topology' => int,             // VIO_TRIANGLES (default), VIO_LINES, VIO_POINTS, VIO_PATCHES, adjacency
 *                                                      //   topologies (they need a shader with a 'geometry' stage)
 *                       'cull_mode' => int,            // VIO_CULL_NONE (default), VIO_CULL_BACK, VIO_CULL_FRONT
 *                       'depth_test' => bool,          // default true
 *                       'depth_func' => int,           // VIO_DEPTH_LESS (default) or VIO_DEPTH_LEQUAL
 *                       'depth_write' => bool,         // default true; false keeps testing but stops writing depth
 *                       'blend' => int,                // VIO_BLEND_* , default VIO_BLEND_ALPHA (pass VIO_BLEND_NONE for opaque)
 *                       'color_mask' => int,           // VIO_COLOR_R|G|B|A bits, default VIO_COLOR_RGBA
 *                       'depth_bias' => float,         // default 0
 *                       'slope_scaled_depth_bias' => float, // default 0
 *                       'hdr' => bool,                 // default false; true when drawing into a 'hdr' render target
 *                       'attachments' => int[],        // MRT output formats (VIO_FORMAT_*), at most VIO_MAX_COLOR_ATTACHMENTS (8);
 *                                                      //   only D3D12 needs them (PSO RTV formats); must match the bound render target
 *                       'attachment_blend' => int[], 'attachment_color_mask' => int[],
 *                                                      // MRT: blend mode / VIO_COLOR_* mask PER colour attachment
 *                                                      //   (missing entries fall back to 'blend' / 'color_mask')
 *                       'stencil' => ['func' => VIO_CMP_*, 'ref' => int, 'read_mask' => int, 'write_mask' => int,
 *                                      'pass' => VIO_STENCIL_*, 'fail' => VIO_STENCIL_*, 'depth_fail' => VIO_STENCIL_*,
 *                                      'enabled' => bool],
 *                                                      // stencil test (VIO_FEATURE_STENCIL): giving the array enables it
 *                                                      //   ('enabled' => false switches it off again);
 *                                                      //   defaults ALWAYS / 0 / 0xFF / 0xFF / KEEP. ref and masks are 8 bit.
 *                                                      //   The depth attachment carries 8 stencil bits, vio_clear resets them to 0.
 *                                                      //   Same ops for front + back.
 *                       'patch_vertices' => int]       // control points per patch for VIO_PATCHES (1..32, default 3);
 *                                                      //   a shader with tessellation stages always draws patches
 * @return VioPipeline|false Pipeline object. False with a warning when the context is not initialized, 'shader'
 *  is missing or not a valid VioShader, 'patch_vertices' is outside 1..32, an adjacency topology is used without a
 *  geometry stage, VIO_PATCHES without tessellation stages, or the backend cannot build the pipeline.
 */
function vio_pipeline(VioContext $context, array $config): VioPipeline|false {}

/**
 * Bind a pipeline (shader plus fixed-function state) for the following draw calls. Call it between vio_begin()
 * and vio_end(); outside a frame it warns and binds nothing. The pipeline stays bound across vio_end() /
 * vio_begin() until another one is bound. An invalid pipeline warns and is ignored.
 */
function vio_bind_pipeline(VioContext $context, VioPipeline $pipeline): void {}

/**
 * Create a 2D texture from an image file or raw pixel data.
 *
 * @param array $config One source is required: ['file' => string] (any image format stb_image reads, converted to
 *                       RGBA8), or ['data' => string, 'width' => int, 'height' => int] (raw bytes, width and height > 0;
 *                       a short string is refused), or - with 'storage' => true - just 'width' and 'height'
 *                       for a zero-filled image. Optional keys:
 *                       'filter' (VIO_FILTER_*, default VIO_FILTER_LINEAR), 'wrap' (VIO_WRAP_*, default VIO_WRAP_REPEAT),
 *                       'mipmaps' (bool, default false: generate a mip chain; ignored when 'mip_levels' > 1 or the format is
 *                         block-compressed),
 *                       'anisotropy' (1..16, anisotropic filtering with a LINEAR filter; off by default, clamped to the range),
 *                       'storage' (bool, default false: usable as a compute image2D target, see vio_compute_bind_image),
 *                       'format' (VIO_FORMAT_RGBA8 default, or VIO_FORMAT_BC1/BC3/BC4/BC5/BC7 or VIO_FORMAT_ASTC_4x4/5x5/6x6/8x8
 *                         for block-compressed 'data'; needs VIO_FEATURE_TEXTURE_COMPRESSION_BC resp. _ASTC),
 *                       'layers' (int 1..2048; > 1: 2D texture array for sampler2DArray; needs VIO_FEATURE_TEXTURE_ARRAY),
 *                       'mip_levels' (int 1..16: levels already contained in 'data', level-major with the layers
 *                         consecutive inside a level, images tightly packed - the KTX2 layout; at most the full chain of the size),
 *                       'srgb' (bool, default false; VIO_FEATURE_TEXTURE_SRGB: the colour channels of the file or
 *                         data are sRGB encoded - native sRGB format, the sampler returns linear values, alpha
 *                         stays linear, generated mips are filtered in linear space; vio_texture_update takes
 *                         sRGB-encoded bytes. RGBA8, BC1, BC3, BC7 and ASTC; not with BC4 / BC5 or 'storage').
 *                       'format', 'layers' and 'mip_levels' need raw 'data' (not 'file' or a zero-filled storage image).
 * @return VioTexture|false Texture object. False with a warning when the context is not initialized, no usable source is
 *  given, the data is too short, a value is out of range or not supported by the backend, or the upload fails.
 */
function vio_texture(VioContext $context, array $config): VioTexture|false {}

/**
 * Create a 3D / volume texture from raw RGBA8 voxel data.
 *
 * Used by Fieldtracing to upload a baked Signed Distance Field volume. The data
 * is width*height*depth*4 bytes, Z-slices in ascending order. All backends
 * (OpenGL, D3D11, D3D12, Metal, Vulkan) report VIO_FEATURE_TEXTURE_3D and create
 * one; a backend that ever lacks the upload path returns false. Bind it with
 * vio_bind_texture() and sample it with a sampler3D.
 *
 * @param array $config ['data' => string, 'width' => int, 'height' => int, 'depth' => int] (all sizes > 0), plus optional
 *   'filter' (VIO_FILTER_*, default LINEAR), 'wrap' (VIO_WRAP_*, default CLAMP), 'anisotropy' (1..16) and 'storage' (bool,
 *   default false): with 'storage' => true the volume is usable as a compute storage image (vio_compute_bind_image),
 *   'data' becomes optional and the volume starts zeroed; without 'storage' 'data' is required.
 * @return VioTexture|false Texture object. False with a warning when the context is not initialized, a required key is
 *  missing, a size is not positive, 'data' is shorter than needed, or the backend has no 3D path / the upload fails.
 */
function vio_texture_3d(VioContext $context, array $config): VioTexture|false {}

/**
 * Create a texture from a KTX2 container held in memory (2D or 2D array; R8, RGBA8,
 * BC1 / BC3 / BC4 / BC5 / BC7 / ASTC; no supercompression). sRGB variants load as
 * UNORM unless 'srgb' => true. The stored mip chain is uploaded as-is.
 *
 * @param string $bytes The whole KTX2 file.
 * @param array|null $options 'mip_offset' (int, drop the N largest levels - texture-quality tiers; clamped to the last level),
 *                            'filter' (default VIO_FILTER_LINEAR), 'wrap' (default VIO_WRAP_REPEAT),
 *                            'anisotropy' (1..16, clamped), 'mipmaps' (bool: generate a chain for a
 *                            single-level uncompressed file), 'srgb' (bool, default false:
 *                            honour an _SRGB container format with a native sRGB texture,
 *                            VIO_FEATURE_TEXTURE_SRGB; a UNORM container stays linear;
 *                            2D textures and arrays only, an sRGB cubemap / 3D file is refused).
 *                            'filter', 'wrap' and 'anisotropy' do not apply to a cubemap result.
 * A cubemap file (faceCount 6) returns a VioCubemap, a 3D file (pixelDepth > 1) a 3D
 * VioTexture - both uncompressed (RGBA8, R8 expands to grey), base = level 'mip_offset';
 * a cube with more levels gets its chain rebuilt.
 * @return VioTexture|VioCubemap|false false (with a warning) for an uninitialized context, an invalid or unsupported
 *  container or format, or a backend that cannot create it
 */
function vio_texture_ktx2(VioContext $context, string $bytes, ?array $options = null): VioTexture|VioCubemap|false {}

/**
 * Bind a texture to a texture unit. $slot is a GL-style unit: each sampler of the shader reads the unit
 * set with vio_set_uniform('name', unit) (default 0 or its layout(binding)); the unit is resolved when
 * drawing, so binding before or after the uniform works. Call it between vio_begin() and vio_end(); outside a
 * frame (or with an invalid texture) it warns and binds nothing.
 */
function vio_bind_texture(VioContext $context, VioTexture $texture, int $slot = 0): void {}

/**
 * Create a uniform buffer. It keeps a CPU copy; feed it to shaders with vio_bind_buffer().
 *
 * @param array $config ['size' => int (required, bytes), 'binding' => int (default 0, the binding point
 *                      vio_bind_buffer() uses when none is given), 'data' => string (optional initial bytes; shorter
 *                      than 'size' leaves the rest zero, longer is cut)]
 * @return VioBuffer|false Buffer object, or false with a warning when the context is not initialized or 'size' is missing
 */
function vio_uniform_buffer(VioContext $context, array $config): VioBuffer|false {}

/**
 * Overwrite bytes of a buffer, starting at $offset. Warns when the data does not fit the buffer
 * (negative offset, or offset + length above its size) or the buffer is not valid, and changes nothing.
 *
 * @param string $data Raw bytes.
 * @param int $offset Byte offset into the buffer.
 */
function vio_update_buffer(VioBuffer $buffer, string $data, int $offset = 0): void {}

/**
 * Bind a buffer to a binding point. Call it between vio_begin() and vio_end() (otherwise it warns).
 *
 * A uniform buffer feeds the named uniform block declared at that binding
 * (`layout(std140, binding = N) uniform Block { ... }`) in every stage of the
 * bound graphics shader, on every backend; each draw reads the contents as of
 * that draw, so vio_update_buffer between two draws gives them different
 * values. Bindings 0..15 (others are not fed to shaders); the binding defaults to the buffer's 'binding'.
 * Only uniform buffers (vio_uniform_buffer) feed shader blocks.
 */
function vio_bind_buffer(VioContext $context, VioBuffer $buffer, int $binding = -1): void {}

/* ── GPU compute primitive (M1: D3D12) ─────────────────────────────────
 *
 * Every vio_compute_* function returns false / no-ops (with an E_NOTICE) when
 * the active backend does not report VIO_FEATURE_COMPUTE, so callers fall back
 * to a CPU path silently.
 */

/**
 * Create a GPU compute pipeline from a GLSL compute shader.
 *
 * Optional backend-native kernels replace the translated GLSL where a feature
 * has no portable form; the GLSL kernel stays required (its reflection gives
 * local_size and the bindings):
 * - 'msl'  => Metal compiles this MSL kernel (MSL 4 tensors, OPEN-ITEMS A17).
 * - 'hlsl' => D3D11 / D3D12 compile this HLSL kernel, entry `main`
 *             (Shader Model 6.9 long vectors, VIO_FEATURE_LONG_VECTOR). Registers
 *             follow the GLSL bindings: Params UBO binding N = bN, storage buffers
 *             and images binding N = tN (VIO_COMPUTE_READ) / uN (writable).
 *
 * Needs VIO_FEATURE_COMPUTE.
 *
 * @param array $config ['source' => string (required, GLSL #version 450 compute shader),
 *                       'msl' => ?string, 'hlsl' => ?string (non-empty strings or null; anything else throws a ValueError)]
 * @return VioComputePipeline|false false with an E_NOTICE when the backend has no compute support, with a warning
 *  when 'source' is missing or the backend fails to build the pipeline
 */
function vio_compute_pipeline(VioContext $context, array $config): VioComputePipeline|false {}

/**
 * Create a storage (UAV/SRV) buffer for compute. Needs VIO_FEATURE_COMPUTE.
 *
 * @param array $config ['size' => int]            // zeroed UAV output
 *                       + 'indirect' => bool      // default false; usable as vio_draw_indirect() argument buffer
 *                       | ['data' => string]       // SRV input (binary)
 *                       , optional ['stride' => int] // element stride in bytes, passed on as given (0 = the backend's
 *                                                    //   default; D3D11 / D3D12 bind with 4). vio_compute_bind_buffer
 *                                                    //   exposes size / stride elements (stride 0 = 4 byte elements).
 * With both 'data' and 'size', 'data' wins (its length is the size).
 * @return VioBuffer|false false with an E_NOTICE when the backend has no compute support; with a warning when neither
 *  'data' nor 'size' is given, the buffer would be zero-length, or the backend cannot create it
 */
function vio_storage_buffer(VioContext $context, array $config): VioBuffer|false {}

/**
 * Bind a storage buffer to a compute pipeline slot. The pipeline keeps a reference to the buffer until the slot is
 * bound again. With an E_NOTICE and no effect when the backend has no compute support; with a warning when the
 * pipeline or buffer is invalid.
 *
 * @param int $slot The GLSL binding number of the buffer block.
 * @param int $access VIO_COMPUTE_READ (SRV t#) or VIO_COMPUTE_WRITE (UAV u#)
 */
function vio_compute_bind_buffer(VioContext $context, VioComputePipeline $pipeline, VioBuffer $buffer, int $slot, int $access): void {}

/**
 * Bind a storage image (a VioTexture created with 'storage' => true) to a
 * compute pipeline slot — GLSL `layout(binding = $slot, rgba8) uniform image2D`
 * (or image3D for vio_texture_3d). Requires VIO_FEATURE_STORAGE_IMAGE (E_NOTICE and no effect without it).
 * vio_render_target_texture() of a render target created with 'storage' => true
 * binds too, in the attachment's own format (`rgba16f`, `r32f`, ...;
 * VIO_FEATURE_RENDER_TARGET_STORAGE). Warns (and binds nothing) when the pipeline or texture is invalid, the texture is
 * not a storage texture, or $slot is outside 0..30. The pipeline keeps a reference to the texture.
 *
 * @param int $access VIO_COMPUTE_READ or VIO_COMPUTE_WRITE
 */
function vio_compute_bind_image(VioContext $context, VioComputePipeline $pipeline, VioTexture $texture, int $slot, int $access): void {}

/**
 * Set the small params constant block (the shader's uniform block at binding 2) that the following
 * dispatches of $pipeline read. Raw bytes in the shader's std140 / std430 layout, e.g. pack("i4f4", ...); the length is
 * not checked against the block. Raises a notice when the backend has no compute support, a warning for an invalid pipeline.
 */
function vio_compute_set_uniforms(VioContext $context, VioComputePipeline $pipeline, string $data): void {}

/**
 * Dispatch the compute pipeline (threadgroup counts; the kernel's local_size is
 * taken from the shader). Synchronous by default. With ['async' => true] inside
 * vio_begin/vio_end the dispatch is recorded into the frame's command stream:
 * later draws of the same frame see its writes, and vio_compute_wait() /
 * vio_storage_buffer_read() block until it has executed. Outside a frame 'async' is
 * ignored and the dispatch runs synchronously. An E_NOTICE and no dispatch when the backend has no compute
 * support, a warning for an invalid pipeline.
 *
 * @param int $gx Threadgroups in X.
 * @param int $gy Threadgroups in Y.
 * @param int $gz Threadgroups in Z.
 * @param array|null $options ['async' => bool] (default false)
 */
function vio_compute_dispatch(VioContext $context, VioComputePipeline $pipeline, int $gx, int $gy, int $gz, ?array $options = null): void {}

/**
 * Block until every async dispatch (vio_compute_dispatch with 'async' => true) of this context has
 * executed. Does nothing when none is pending.
 */
function vio_compute_wait(VioContext $context): void {}

/**
 * Read back a storage buffer's bytes (GPU -> CPU). Blocks on a fence; waits for pending async dispatches.
 *
 * @return string|false Raw bytes (the whole buffer), or false on failure: with an E_NOTICE when the backend has no compute
 *  support, with a warning for an invalid buffer, silently when the backend returns no data.
 */
function vio_storage_buffer_read(VioContext $context, VioBuffer $buffer): string|false {}

/**
 * Writable storage buffer for the fragment stage (VIO_FEATURE_FRAGMENT_STORAGE,
 * OPEN-ITEMS-PLAN A15): $buffer (vio_storage_buffer) at the fragment shader's
 * layout(std430, binding = $binding) buffer block (writes and atomics), for
 * every following draw until changed; null unbinds. vio_storage_buffer_read waits
 * for the draws that wrote it (mid-frame: the frame so far). D3D: the block is a
 * RWByteAddressBuffer at u($binding + 4). The context keeps a reference.
 *
 * @param int $binding 0..3; anything else throws a ValueError.
 * @return bool true when bound. False with a warning without the feature, or when $buffer is not a valid storage buffer
 *  or the backend refuses it.
 */
function vio_bind_fragment_storage_buffer(VioContext $context, ?VioBuffer $buffer, int $binding): bool {}

/**
 * Bind a compute-written storage buffer to the GRAPHICS pipeline so the vertex
 * stage can read it (per-instance model matrices via gl_InstanceIndex) — no
 * GPU->CPU readback. Call between vio_bind_pipeline and
 * vio_draw_instanced_from_buffer. $access is VIO_COMPUTE_READ (read-only).
 * No-op (E_NOTICE) when the backend lacks VIO_FEATURE_VERTEX_STORAGE; warns for an invalid buffer.
 *
 * @param int $binding The GLSL binding number of the buffer block.
 */
function vio_bind_storage_buffer(VioContext $context, VioBuffer $buffer, int $binding, int $access): void {}

/**
 * Instanced draw whose per-instance data comes from a storage buffer bound via
 * vio_bind_storage_buffer, not a per-instance CPU buffer. The vertex shader
 * indexes the bound buffer via gl_InstanceIndex. Eliminates the readback that
 * vio_draw_instanced(...) + vio_storage_buffer_read(...) would otherwise need.
 * Call between vio_begin() and vio_end() (warns otherwise); warns when the bound pipeline is a mesh-shader pipeline;
 * does nothing when $instanceCount is 0 or less.
 * No-op (E_NOTICE) when the backend lacks VIO_FEATURE_VERTEX_STORAGE.
 */
function vio_draw_instanced_from_buffer(VioContext $context, VioMesh $mesh, int $instanceCount): void {}

/**
 * Set a uniform value on the currently bound pipeline shader. Call it between vio_begin() and vio_end() with a
 * pipeline bound (outside a frame it warns).
 * Supports int, float, vec2/3/4 (flat array of 2/3/4 floats), mat3 (9 floats), mat4 (16 floats); a nested array of rows
 * is flattened. At most 16 numbers are read. An int sets an int / bool uniform, or - for a sampler - its texture unit
 * (see vio_bind_texture); pass a float for float uniforms. `name[i]` addresses one element of an array uniform.
 * Silently ignores uniforms not found in the shader.
 */
function vio_set_uniform(VioContext $context, string $name, int|float|array $value): void {}

/**
 * Batch form of vio_set_uniform: apply a map of ['u_name' => value, ...] in a
 * single native call. Each value follows the same rules as vio_set_uniform
 * (int, float, or float array for vec/mat); entries with an integer key are skipped. Avoids the per-uniform PHP->C
 * call overhead on the hot draw path; the resulting cbuffer state is identical. Call it between vio_begin() and
 * vio_end() (outside a frame it warns).
 */
function vio_set_uniforms(VioContext $context, array $uniforms): void {}

/**
 * Batched draw submission: record an ordered list of draws in a SINGLE PHP->C
 * crossing. Each element of $draws is an associative array:
 *
 *   [
 *     'mesh'     => VioMesh,                 // required; a record without a valid mesh draws nothing
 *     'pipeline' => VioPipeline,             // optional; bound only on change
 *     'textures' => [ slot => VioTexture ],  // optional; GL slot => texture
 *     'uniforms' => [ 'u_name' => value ],   // optional; per-draw uniform deltas
 *     'instance_count' => int,               // optional; draws that many instances
 *     'instances'      => string|array,      // with instance_count: packed mat4s (16 floats
 *                                            //   each) as vio_draw_instanced takes them;
 *                                            //   without it: the storage buffer bound with
 *                                            //   vio_bind_storage_buffer (VIO_FEATURE_VERTEX_STORAGE)
 *     'first_instance' => int,               // optional, >= 0: instances skipped in 'instances';
 *                                            //   must be 0 for a storage buffer
 *   ]
 *
 * The instance keys are honoured since VIO_FEATURE_PACKED_SUBMIT; before it a record drew
 * ONE instance whatever it said (probe the flag before relying on them).
 *
 * Records are applied strictly in array order, so the bound shader's sticky
 * cbuffer ends up byte-identical to issuing vio_bind_pipeline / vio_bind_texture
 * / vio_set_uniforms / vio_draw per draw. Must be called between vio_begin and
 * vio_end (otherwise it warns and draws nothing). Collapses the per-draw FFI crossings (and per-call argument
 * parsing) of a heavy opaque submit into one, which is the main CPU/submit bottleneck.
 * Unlike vio_bundle() it does not validate: elements that are not arrays, and invalid pipeline / texture objects, are
 * skipped silently.
 */
function vio_submit_batch(VioContext $context, array $draws): void {}

/**
 * Marshal an ['u_name' => value, ...] array ONCE into an immutable VioUniformSet for
 * vio_submit_packed. Values are int, float, or an array of 1..16 ints/floats (flat, or
 * nested like a matrix's rows) - exactly what vio_set_uniform takes - and are converted
 * to float32 here, so applying the set later writes the same bytes the one-by-one
 * vio_set_uniform calls would. Where each name lives in a shader's constant buffers is
 * resolved on first use per shader. An int that names a sampler is its texture unit.
 * Throws ValueError for a non-string name or a value of another type. Returns false
 * when the context is not initialized.
 */
function vio_uniform_set(VioContext $context, array $uniforms): VioUniformSet|false {}

/**
 * Draw a whole list of draws in ONE PHP->C crossing, without per-draw zval work
 * (VIO_FEATURE_PACKED_SUBMIT). Must be called between vio_begin and vio_end; outside a
 * frame it warns and returns 0. Returns the number of records drawn.
 *
 * $list is a binary string, little endian, built with pack():
 *
 *   header  "VvvVV"            'VPK1' as u32 0x314B5056, u16 version = 1, u16 flags = 0,
 *                              u32 record count, u32 blob length in bytes (multiple of 4)
 *   record  "CCvvvvvVVVVVgggx12"  56 bytes, `count` of them:
 *             u8 op                0 mesh draw, 1 instanced with the matrices in the blob,
 *                                  2 instanced from a storage buffer
 *             u8 flags             1 gbuffer_write, 2 use_instancing, 4 has_prev, 8 has_params,
 *                                  16 invalidate_sticky
 *             u16 mesh_idx         index into $tables['meshes']
 *             u16 pipeline_idx     $tables['pipelines'], 0xFFFF = keep the bound pipeline
 *             u16 uniformset_idx   $tables['uniform_sets'], 0xFFFF = none
 *             u16 texset_idx       $tables['texture_sets'], 0xFFFF = keep the bound textures
 *             u16 instbuf_idx      $tables['instance_buffers'] (op 2)
 *             u32 xform_off        25 floats in the blob: model mat4 (column major) then the
 *                                  mat3 normal matrix (9 floats), 0xFFFFFFFF = none
 *             u32 prev_off         16 floats (previous model matrix), 0xFFFFFFFF = none;
 *                                  set exactly when flag has_prev is
 *             u32 first_instance   op 1: instances skipped at data_off; 0 for ops 0 and 2
 *             u32 instance_count   ops 1 and 2: >= 1; 0 for op 0
 *             u32 data_off         op 1: (first_instance + instance_count) * 16 floats from here
 *             f32 draw_params[3]   written when flag has_params is set
 *             12 reserved bytes, must be zero
 *   blob    float32 values ("g*"); EVERY blob offset above counts floats, not bytes
 *
 * Total length must equal 16 + count * 56 + blob length. A list that is truncated, has
 * the wrong count or magic, an index outside its table, an offset that overruns the blob
 * or reserved bytes that are not zero throws ValueError BEFORE anything is drawn.
 *
 * $tables (every key optional, every entry a list; a list index is the position):
 *   'meshes'           list<VioMesh>
 *   'pipelines'        list<VioPipeline>
 *   'uniform_sets'     list<VioUniformSet>
 *   'texture_sets'     list<array<int, VioTexture>>   texture unit => texture
 *   'instance_buffers' list<VioBuffer>                storage buffers (vio_storage_buffer), bound at
 *                                                     binding 0 for read; op 2 needs
 *                                                     VIO_FEATURE_VERTEX_STORAGE
 *   'names'            array   the managed uniforms; a key sets the uniform name, null/false skips
 *                              that uniform. Defaults: model => u_model, normal_matrix =>
 *                              u_normal_matrix, prev_model => u_prev_model, has_prev => u_has_prev,
 *                              gbuffer_write => u_gbuffer_write, use_instancing => u_use_instancing,
 *                              draw_params => u_draw_params
 * The tables hold no reference beyond the call.
 *
 * Each record does what the one-by-one calls do, in this order and through the same code:
 *   1. vio_bind_pipeline, when pipeline_idx is set and differs from the one this call bound last
 *   2. vio_bind_texture for every unit of the texture set
 *   3. vio_set_uniforms for the uniform set
 *   4. the managed uniforms: model, normal matrix (when xform_off is set), previous model (when
 *      prev_off is set), has_prev, gbuffer_write and use_instancing (the flag bits, 0 or 1) and,
 *      with has_params, draw_params (vec3) - all written through vio_set_uniform
 *   5. vio_draw (op 0), vio_draw_instanced (op 1, matrices at data_off + first_instance * 16) or
 *      vio_bind_storage_buffer + vio_draw_instanced_from_buffer (op 2)
 * so the shader's sticky cbuffer ends up byte-identical. On the typed-register backends the
 * uniform writes are stateless: a value already in the shader's cbuffer shadow is not written
 * again (invalidate_sticky writes everything of that record regardless and marks the shader's
 * buffers dirty). Uniforms of a tessellation or geometry stage that the shader names differently
 * (u_tess_model) are not covered; set them with vio_set_uniform before the call.
 */
function vio_submit_packed(VioContext $context, string $list, array $tables): int {}
/**
 * Persistent instance buffer: packed mat4 instances (64 bytes each, like the matrices string of
 * vio_draw_instanced) that live on the GPU. Create it once from $data, change parts of it with
 * vio_instance_buffer_update(), draw it as often as needed with vio_draw_instanced_buffer() or a
 * vio_submit_batch record ('instances' => $buffer) - the instance bytes are NOT copied again per
 * draw / per frame (vio_draw_instanced copies every call's bytes into a per-frame ring: ~10 MB per
 * frame for a dense street). Native on D3D11 / D3D12 (a GPU-local vertex buffer); the other backends
 * keep a CPU copy and draw from it (same result, no upload saving; vio_instance_buffer_info()['native']
 * tells). $data must be a non-empty multiple of 64 bytes; $capacity (0 or a multiple of 64 at least
 * strlen($data)) reserves a larger buffer whose tail starts zeroed, for buffers that grow by appending
 * (fill it later with vio_instance_buffer_update). Returns false when the backend cannot allocate it.
 */
function vio_instance_buffer(VioContext $context, string $data, int $capacity = 0): VioInstanceBuffer|false {}

/**
 * Overwrite part of a persistent instance buffer: $data (a multiple of 64 bytes) replaces the bytes
 * at byte $offset (a multiple of 64); the range must lie inside the buffer (ValueError otherwise).
 * Order: update outside vio_begin/vio_end or before the frame's first draw that reads the region.
 * Inside a frame the backends differ: D3D12 runs the copy before the whole frame, D3D11 and the
 * CPU-copy backends apply it to the draws recorded after the call. Returns false with a warning
 * once the buffer's context has been destroyed. A buffer is drawn only with its own context.
 */
function vio_instance_buffer_update(VioInstanceBuffer $buffer, string $data, int $offset = 0): bool {}

/**
 * ['bytes' => int, 'instances' => int, 'native' => bool] - native: the instances live in GPU memory.
 */
function vio_instance_buffer_info(VioInstanceBuffer $buffer): array {}

/**
 * vio_draw_instanced() from a persistent instance buffer: draws $instanceCount instances starting at
 * instance $firstInstance of $buffer with the bound pipeline. No instance bytes cross the PHP/C
 * boundary and none are copied. A range outside the buffer throws a ValueError.
 */
function vio_draw_instanced_buffer(VioContext $context, VioMesh $mesh, VioInstanceBuffer $buffer, int $instanceCount, int $firstInstance = 0): void {}

/**
 * Record a static draw sequence once (OPEN-ITEMS A38, BUNDLE-PLAN.md). $records
 * are vio_submit_batch records ('mesh' required; 'pipeline', 'textures' =>
 * [slot (int 0..31) => VioTexture], 'uniforms' => [name => int|float|array] optional); the objects are
 * held by the bundle. A record sets every uniform it relies on: values no
 * record sets are undefined when the bundle plays, and uniforms set between
 * recording and vio_draw_bundle do not change it. Records with 'instance_count' / 'instances' /
 * 'first_instance' are refused (use vio_submit_batch or vio_submit_packed).
 *
 * @param array $records At least one record; an empty list throws a ValueError.
 * @return VioBundle|false The bundle; false with a warning when the context is not initialized. A malformed record
 *  throws a ValueError naming its index.
 */
function vio_bundle(VioContext $context, array $records): VioBundle|false {}

/**
 * Play a bundle inside a frame, into the pass open now (swapchain or render
 * target). Backends with a native recording (vio_bundle_info()['native']) record
 * it for the pass's attachment formats on first use; the others replay the
 * records through the common draw path. The pipeline bound afterwards is
 * undefined: bind one before the next draw.
 *
 * @return bool true once played. False with a warning outside a frame (vio_begin / vio_end).
 */
function vio_draw_bundle(VioContext $context, VioBundle $bundle): bool {}

/**
 * Facts about a bundle: ['draws' => int (number of records), 'native' => bool, 'method' => 'replay' |
 * 'secondary_command_buffer' (Vulkan) | 'bundle' (D3D12) | 'deferred_context' (D3D11)].
 * 'native' becomes true after the first vio_draw_bundle on a backend that records natively; until then (and on
 * OpenGL / Metal) 'method' is 'replay'.
 *
 * @return array{draws: int, native: bool, method: string}
 */
function vio_bundle_info(VioBundle $bundle): array {}

/**
 * Upscale $source (a render target's attachment 0 or a texture) to $target (a
 * render target, or null for the swapchain) inside a frame (OPEN-ITEMS A21,
 * UPSCALE-PLAN.md). Portable fragment passes on every backend with a 3D pipeline
 * and HDR render targets.
 *
 * Options (all optional):
 *   'mode'      => VIO_UPSCALE_SPATIAL (default: edge-adaptive Lanczos-2) |
 *                  VIO_UPSCALE_TEMPORAL (jittered frames accumulated into a history
 *                  kept per context; output alpha is 1)
 *   'sharpness' => 0..1 (default 0.25): contrast-adaptive sharpening, 0 = off
 *   'jitter'    => [x, y] (default [0, 0]): temporal - the sub-pixel offset this frame's projection
 *                  was shifted by, in source pixels (NDC directions, y up), e.g.
 *                  vio_upscale_jitter($frame)
 *   'motion'    => VioRenderTarget|VioTexture at source size: temporal - per pixel
 *                  the UV now minus the UV in the previous frame (y up, = half the
 *                  NDC delta) in .rg; without it the history is not reprojected
 *   'reset'     => true (default false): temporal - drop the history (camera cut)
 *   'native'    => false (default true): skip the platform scaler (MetalFX on Metal, spatial into a
 *                  render target; vio_upscale_info() names it) and run the portable passes
 *
 * The target stays bound afterwards (the swapchain for null); the bound pipeline
 * is undefined.
 *
 * @return bool true when done. False with a warning outside a frame, on a backend without a 3D pipeline / HDR render
 *  targets, or when a pass cannot be set up. Throws a TypeError for a $source that is neither VioRenderTarget nor
 *  VioTexture, and a ValueError for an unknown 'mode', 'sharpness' outside 0..1, a malformed 'jitter' or a 'motion' of
 *  another type.
 */
function vio_upscale(VioContext $context, VioRenderTarget|VioTexture $source, ?VioRenderTarget $target, ?array $options = []): bool {}

/**
 * Sub-pixel jitter for frame $frame of a $phases-long cycle: [x, y] in source
 * pixels (-0.5..0.5), Halton(2, 3). Offset the projection by it (clip.xy +=
 * 2 * jitter / sourceSize * clip.w) and pass it as vio_upscale's 'jitter'.
 *
 * @param int $frame Frame counter (any integer, taken modulo $phases).
 * @param int $phases Length of the cycle, 1..1024 (default 8); anything else throws a ValueError.
 * @return float[] [x, y]
 */
function vio_upscale_jitter(int $frame, int $phases = 8): array {}

/**
 * Which scaler vio_upscale() uses on this context: ['spatial' => 'portable' | 'metalfx', 'temporal' => 'portable']
 * (MetalFX is spatial only, and only into a render target).
 *
 * @return array{spatial: string, temporal: string}
 */
function vio_upscale_info(VioContext $context): array {}

/**
 * Native temporal upscalers on D3D12 and Vulkan (TEMPORAL-S3/S4):
 * AMD FidelityFX FSR 3.1 (VIO_UPSCALER_FSR3, built in) and NVIDIA DLSS Super
 * Resolution (VIO_UPSCALER_DLSS, NVIDIA RTX GPUs) - DLSS is not part of php-vio:
 * it comes from a plugin library (vio_dlss.dll / libvio_dlss.so, the plugin ABI
 * of include/vio_upscale_plugin.h) the game ships together with NVIDIA's
 * nvngx_dlss.dll. VIO_UPSCALER_XESS is reserved. Libraries are looked for on
 * first use: from `vio.ffx_path` / VIO_FFX_PATH (amd_fidelityfx_dx12.dll /
 * amd_fidelityfx_vk.dll) resp. `vio.dlss_plugin_path` / VIO_DLSS_PLUGIN (the
 * plugin) when set (a directory or the file - then the only place searched),
 * otherwise next to the PHP executable, next to php_vio, then PATH; a plugin of
 * another ABI is refused. Without them this returns false - never a warning;
 * vio_upscaler_info()['reason'] says why. VIO_FEATURE_UPSCALER_NATIVE does not
 * initialise a provider that has vio_upscaler_prepare (it can then be true for a
 * GPU NGX refuses later; state 'failed' turns it off); it is set
 * when any provider runs on the device. The DLSS plugin reads `vio.dlss_path`
 * (where nvngx_dlss.dll is), `vio.dlss_project_id` (the game's GUID-like id)
 * and `vio.dlss_engine_version`.
 *
 * @param int $provider A VIO_UPSCALER_* constant (default VIO_UPSCALER_FSR3); anything else throws a ValueError.
 */
function vio_upscaler_supported(VioContext $context, int $provider = VIO_UPSCALER_FSR3): bool {}

/**
 * State of a provider on this device: ['provider' => 'fsr3' | 'dlss', 'backend',
 * 'supported' => bool, 'reason' => why not ('' when supported; DLSS: missing
 * plugin or plugin of another ABI, missing nvngx_dlss.dll, not an RTX GPU,
 * driver too old with the version it needs), 'version' (e.g. '3.1.4', DLSS
 * '310.9.1'; '' when unsupported), 'driver' (graphics driver version the provider checked, '' when
 * none), 'library' (runtime loaded), 'plugin' (the plugin library the provider
 * came from, '' when built in), 'state' ('idle' | 'preparing' | 'ready' | 'failed',
 * see vio_upscaler_prepare), 'timings' (milliseconds per step, what php-vio and
 * the provider measured so far: 'plugin_load', 'first_supported', 'prepare_begin',
 * 'prepare_run', 'create' and the provider's own), 'device' (Vulkan
 * features / extensions device creation enabled for native upscalers), 'live'
 * (upscalers alive on the backend), 'host_bytes' (CPU memory the providers
 * hold)]. With a VioUpscaler also 'valid' (false once destroyed), 'quality', 'render_width',
 * 'render_height' (the size the provider chose for the quality mode - DLSS: NGX
 * optimal settings), 'display_width', 'display_height', 'preset' (the model
 * preset asked for, '' = the provider's default), 'jitter_phases' (length of
 * the jitter cycle) and 'gpu_memory' (bytes). The first look at DLSS on a device
 * initialises NGX for seconds on this thread: call vio_upscaler_prepare before,
 * or pass $probe = false - that never touches the provider, an 'idle' one is
 * reported unsupported and stays 'idle'. While 'preparing' this never blocks.
 *
 * @param VioUpscaler|int $which A VioUpscaler, or a VIO_UPSCALER_* constant (default VIO_UPSCALER_FSR3; anything else
 *  throws a ValueError).
 * @param bool $probe true (default) may start the provider's first-use work on this thread; false only reports what
 *  is already known.
 */
function vio_upscaler_info(VioContext $context, VioUpscaler|int $which = VIO_UPSCALER_FSR3, bool $probe = true): array {}

/**
 * Start a provider's first-use work on a worker thread and return at once, so a
 * running render loop does not stall (DLSS: NGX initialisation, seconds on the
 * first use of a device). True when it started, is running or the provider is
 * already usable; false when it is not usable (vio_upscaler_info: state 'failed'
 * with the reason) or cannot prepare away from this thread (state 'idle': a plugin
 * built before this function, the first supported / info call then blocks as
 * ever; FSR 3.1 needs no preparation). Never a warning; a $provider that is no
 * VIO_UPSCALER_* constant throws a ValueError.
 *
 * Poll vio_upscaler_info($ctx, $provider)['state'] until it leaves 'preparing'.
 * Until then vio_upscaler_supported / _render_size answer false and
 * vio_upscaler_create fails with a warning - none of them waits. Destroying the
 * context waits for the worker. VIO_FEATURE_UPSCALER_PREPARE tells whether a
 * provider can do this on the device.
 */
function vio_upscaler_prepare(VioContext $context, int $provider): bool {}

/**
 * Create an upscaler context. Options:
 *   'display_width', 'display_height' (required): output size, 1..16384
 *   'provider'   => VIO_UPSCALER_FSR3 (default) | VIO_UPSCALER_DLSS
 *   'quality'    => VIO_UPSCALE_NATIVE_AA (1.0; DLSS: DLAA) | QUALITY (1.5, default) |
 *                   BALANCED (1.7) | PERFORMANCE (2.0) | ULTRA_PERFORMANCE (3.0): display /
 *                   render per axis for FSR; DLSS takes NGX's optimal render size
 *                   (vio_upscaler_render_size)
 *   'render_width', 'render_height': largest render size, 1..display size (default from the quality)
 *   'hdr' (linear HDR colour), 'depth_inverted' (1 = near), 'depth_infinite',
 *   'auto_exposure', 'dynamic_resolution', 'jittered_motion' (motion includes
 *   the jitter), 'debug' (the provider checks the API use; messages to stderr) => bool, all default false
 *   'preset'     => one letter or null (default null): the provider's model. DLSS: 'j' | 'k'
 *                   (transformer), 'l' | 'm' (transformer for Ultra Performance /
 *                   Performance), 'e' | 'f' (CNN, deprecated by NVIDIA); null = NGX's
 *                   default per mode (SDK 310.6: K for DLAA / Quality / Balanced, M
 *                   for Performance, L for Ultra Performance). The model is DLSS's
 *                   cost: NVIDIA's table for an RTX 2080 Ti at 2560x1440 gives E/F
 *                   0.62 ms, J/K 1.80 ms, M 3.41 ms, L 5.45 ms. A letter the provider
 *                   does not have: false with a warning (FSR 3.1 has none);
 *                   anything but one letter: ValueError.
 * Unknown 'provider' / 'quality', a display size outside 1..16384 or a render size above the display size
 * throw a ValueError; with only one of render_width / render_height the other comes from the quality.
 * False with a warning when the provider is not supported (see vio_upscaler_info) or cannot create its context.
 * Destroyed by unset() / vio_upscaler_destroy() / vio_destroy().
 *
 * @return VioUpscaler|false
 */
function vio_upscaler_create(VioContext $context, array $options): VioUpscaler|false {}

/**
 * Upscale this frame, between vio_begin and vio_end (recorded on the frame;
 * the bound target stays bound, the bound pipeline too). Inputs are render
 * targets - VioRenderTarget (attachment 0; for 'depth' its depth) or
 * [VioRenderTarget, attachment | VIO_RT_DEPTH] - single-sample 2D, of this context.
 * 'color', 'motion' and 'output' are required:
 *   'color'   render-size colour (jittered)
 *   'depth'   render-size depth (default [$colorTarget, VIO_RT_DEPTH])
 *   'motion'  RG16F: per pixel the previous minus the current position in render
 *             pixels (x right, y down), times 'mv_scale' => [x, y] (default [1, 1])
 *   'output'  display-size target created with 'storage' => true, exactly the upscaler's display size
 *   'reactive', 'transparency' (R8, optional), 'exposure' (1x1 R32F, optional)
 *   'jitter'  => [x, y]: the projection offset this frame in render pixels (x right,
 *                y down; a pixel samples the scene at its centre - jitter), e.g.
 *                vio_upscale_jitter($frame, $info['jitter_phases'])
 *   'reset'   => true on a camera cut (default false)
 *   'sharpness' => 0..1 (default 0 = no sharpening pass), 'frame_time_ms' (default 16.67),
 *   'near' (default 0.1), 'far' (default 1000), 'fov_y' (radians, default pi/3),
 *   'pre_exposure' (> 0, default 1), 'view_to_meters' (default 1),
 *   'render_width', 'render_height' (default: the colour target, at most the
 *   upscaler's render size; they must fit the colour target and the upscaler's render size)
 *
 * @return bool true when dispatched. False with a warning when the upscaler is destroyed or belongs to another
 *  context, outside a frame, or the provider's dispatch fails. Bad inputs (missing or wrong-typed targets, wrong
 *  sizes, 'sharpness' outside 0..1, 'pre_exposure' <= 0, malformed pairs) throw a ValueError or TypeError.
 */
function vio_upscaler_dispatch(VioContext $context, VioUpscaler $upscaler, array $inputs): bool {}

/**
 * Destroy an upscaler now (waits for the GPU work that uses it). Calling it again, or letting the object go,
 * afterwards does nothing; a destroyed upscaler is refused by vio_upscaler_dispatch().
 */
function vio_upscaler_destroy(VioUpscaler $upscaler): void {}

/**
 * The render size a provider wants for a quality mode at a display size on this
 * device, before creating an upscaler: ['width' => , 'height' => ]. DLSS asks
 * NGX for its optimal settings (VIO_UPSCALE_NATIVE_AA = DLAA, the display size);
 * FSR 3.1 uses its fixed ratios. False when the provider is not usable here or
 * does not offer the mode at that size - never a warning. vio_upscaler_create
 * without 'render_width' / 'render_height' uses the same size.
 *
 * @param int $provider A VIO_UPSCALER_* constant.
 * @param int $quality VIO_UPSCALE_NATIVE_AA .. VIO_UPSCALE_ULTRA_PERFORMANCE.
 * @param int $display_width 1..16384
 * @param int $display_height 1..16384
 * A value outside those ranges throws a ValueError.
 * @return array{width: int, height: int}|false
 */
function vio_upscaler_render_size(VioContext $context, int $provider, int $quality, int $display_width, int $display_height): array|false {}
/**
 * Get the name of the backend in use ('opengl', 'd3d11', 'd3d12', 'vulkan', 'metal' or 'null'); an empty string when
 * the context has no backend.
 */
function vio_backend_name(VioContext $context): string {}

/**
 * Texture units of the context (SAMPLER-LIMITS-PLAN), without the cost of
 * vio_backend_info(): ['units' => texture units one shader stage can bind (any
 * of them may sample comparing), 'textures' => the backend's per-stage texture
 * limit, 'sampler_states' => its per-stage sampler limit]. The same values as
 * vio_backend_info()['samplers'].
 *
 * @return array{units: int, textures: int, sampler_states: int}
 */
function vio_texture_units(VioContext $context): array {}

/**
 * Get the number of registered backends.
 */
function vio_backend_count(): int {}

/**
 * Get the names of all registered backends.
 *
 * @return string[]
 */
function vio_backends(): array {}

/**
 * The window system vio runs on (OPEN-ITEMS A1, NATIVE-PLATFORM-PLAN): "glfw", a native
 * layer ("win32", "cocoa", "x11", "wayland") or "null" (no window system: headless / offscreen only).
 * VIO_PLATFORM=<name> in the environment picks one of the built-in platforms.
 */
function vio_platform(): string {}

/**
 * Read the host's thermal pressure level: "nominal", "fair", "serious", "critical" or "unknown".
 *
 * macOS / iOS: NSProcessInfo.thermalState, the OS's own level. Linux: the hottest /sys/class/thermal zone, Windows:
 * the NVIDIA GPU core temperature (NVAPI), else the WMI ACPI thermal zone; on those two the temperature is mapped to a
 * level (>= 95 C critical, >= 87 serious, >= 78 fair, else nominal). "unknown" when the platform has no
 * sensor or no reading is available (many laptops hide the Windows sensor), so callers can fall back to their own metric.
 */
function vio_thermal_state(): string {}

/**
 * Create a video recorder for capturing frames to a video file. Needs a build with FFmpeg (otherwise it warns and
 * returns false). Frames have the size the context was created with.
 *
 * @param array $config ['path' => string (required, output file), 'fps' => int (default 30; non-positive = 30),
 *   'encoder' => 'auto' (default: the platform's hardware encoders - Windows NVENC, AMF, QSV,
 *   Media Foundation; Apple VideoToolbox; Linux NVENC - then libx264) | 'hardware' (no software
 *   fallback) | 'software' (libx264) | an FFmpeg encoder name; 'codec' is the old spelling]
 *   On D3D11 a hardware encoder that takes D3D11 frames gets the frame without a CPU copy
 *   (vio_recorder_info()['zero_copy']).
 * @return VioRecorder|false Recorder object, or false with a warning when the context is not initialized, 'path' is
 *  missing or empty, FFmpeg is not built in, or no encoder could be opened
 */
function vio_recorder(VioContext $context, array $config): VioRecorder|false {}

/**
 * Capture the current frame into the recorder; call it after vio_end() once per frame. The frame has
 * the size the context was created with. False with a warning when the recorder is stopped, the backend
 * cannot be read back, encoding fails, or (zero-copy recorders) the context is not the one the recorder was made for.
 */
function vio_recorder_capture(VioRecorder $recorder, VioContext $context): bool {}

/**
 * Stop recording, flush the encoder and finalize the video file. Does nothing when it is already stopped.
 */
function vio_recorder_stop(VioRecorder $recorder): void {}

/**
 * State of a recorder: ['encoder' => FFmpeg encoder name, 'hardware' => bool, 'zero_copy' => bool (frames reach
 * the encoder without a CPU copy), 'frames' => int (captured so far), 'width' => int, 'height' => int, 'fps' => int,
 * 'recording' => bool (false after vio_recorder_stop)]. False (with a warning) only in a build without FFmpeg.
 */
function vio_recorder_info(VioRecorder $recorder): array|false {}

/**
 * Facts of a video file: ['width' => int, 'height' => int, 'frames' => int (decoded and counted), 'fps' => float,
 * 'codec' => string], false when it is no video FFmpeg can read (also without FFmpeg, with a warning).
 */
function vio_video_info(string $path): array|false {}

/**
 * Frame $index (0-based, a negative index throws a ValueError) of a video decoded to RGBA: ['width' => int,
 * 'height' => int, 'data' => string (width * height * 4 bytes)]. False past the end or when the file cannot be read
 * (also without FFmpeg, with a warning).
 */
function vio_video_frame(string $path, int $index): array|false {}

/**
 * Create a live stream to an RTMP or SRT endpoint (H.264). Needs a build with FFmpeg. Frames have the size the
 * context was created with.
 *
 * @param array $config ['url' => string (required), 'fps' => int (default 30), 'bitrate' => int (bits per second,
 *                      default 2000000), 'codec' => string (FFmpeg encoder name; default and fallback: VideoToolbox
 *                      on macOS, then libx264, then any H.264 encoder), 'format' => string (FFmpeg muxer name; default:
 *                      derived from the URL, else flv)]; non-positive fps / bitrate fall back to the defaults
 * @return VioStream|false Stream object, or false with a warning when the context is not initialized, 'url' is missing,
 *  FFmpeg is not built in, or the connection / encoder cannot be opened
 */
function vio_stream(VioContext $context, array $config): VioStream|false {}

/**
 * Push the current frame to the stream; call it after vio_end() once per frame. The frame has the size
 * the context was created with. False with a warning when the stream is stopped, the backend cannot be
 * read back or encoding / sending fails.
 */
function vio_stream_push(VioStream $stream, VioContext $context): bool {}

/**
 * Stop streaming and close the connection. Does nothing when it is already stopped.
 */
function vio_stream_stop(VioStream $stream): void {}

/**
 * Inject a simulated key event.
 *
 * Takes the same path as a key event from the OS: it updates the key state
 * (vio_key_pressed / _just_pressed / _released) and fires the vio_on_key
 * callback with ($key, $action, $mods). Injections apply immediately. For edges
 * to line up like real input, inject where the loop calls vio_poll_events:
 * vio_begin() snapshots the previous key state, so a press injected after the
 * game read its input this frame shows up as a level next frame, never as an edge.
 *
 * A key press does not produce text. Typed characters are a separate event,
 * as on the OS: follow the key with vio_inject_char().
 *
 * @param int $key A VIO_KEY_* constant; a value outside 0..VIO_KEY_LAST is ignored.
 * @param int $action VIO_PRESS, VIO_RELEASE or VIO_REPEAT (anything else throws a ValueError)
 * @param int $mods   VIO_MOD_* bitmask passed to the vio_on_key callback
 * Throws a ValueError for a closed VioWindow.
 */
function vio_inject_key(VioContext|VioWindow $context, int $key, int $action, int $mods = 0): void {}

/**
 * Inject a simulated cursor move.
 *
 * Coordinates are raw cursor coordinates, as the OS reports them, and go through
 * the same conversion as a real pointer. Headless that conversion is 1:1, so
 * vio_mouse_position() returns exactly what was injected. On a windowed context
 * on a scaled desktop vio_mouse_position() divides by the scale (see
 * vio_content_scale()). vio_mouse_delta() is measured against the position at
 * the last vio_begin(). Throws a ValueError for a closed VioWindow.
 */
function vio_inject_mouse_move(VioContext|VioWindow $context, float $x, float $y): void {}

/**
 * Inject a simulated mouse button event.
 *
 * @param int $button A VIO_MOUSE_* constant.
 * @param int $action VIO_PRESS or VIO_RELEASE (VIO_REPEAT counts as held; anything else throws a ValueError)
 * Throws a ValueError for a closed VioWindow.
 */
function vio_inject_mouse_button(VioContext|VioWindow $context, int $button, int $action): void {}

/**
 * Inject a simulated scroll-wheel event.
 *
 * Accumulates into vio_mouse_scroll() the way wheel events do; vio_begin()
 * resets it to zero, so inject before the game reads scroll for the frame.
 * Throws a ValueError for a closed VioWindow.
 */
function vio_inject_scroll(VioContext|VioWindow $context, float $dx, float $dy): void {}

/**
 * Inject a window event through the same path as the OS one.
 *
 * VIO_WINDOW_EVENT_CLOSE runs vio_on_close and returns whether the window
 * closes (false when the callback vetoes it); VIO_WINDOW_EVENT_FOCUS / _MINIMIZE take 1 or 0 in $a;
 * VIO_WINDOW_EVENT_SCALE takes the new scale in $a and $b (> 0);
 * VIO_WINDOW_EVENT_REFRESH runs vio_on_refresh. Focus, minimize and scale fire
 * their callback only on a change. Anything else throws a ValueError, as does a scale <= 0 or a closed VioWindow.
 *
 * @return bool Whether the window closes for VIO_WINDOW_EVENT_CLOSE; true for every other event.
 */
function vio_inject_window_event(VioContext|VioWindow $context, int $event, float $a = 0.0, float $b = 0.0): bool {}

/**
 * Drop files on the window through the same path as a real drop
 * (vio_on_drop). $paths: 1..4096 non-empty strings without NUL bytes, else a ValueError
 * (also thrown for a closed VioWindow).
 *
 * @param list<string> $paths
 * @param float $x Drop point, x, in cursor coordinates.
 * @param float $y Drop point, y, in cursor coordinates.
 */
function vio_inject_drop(VioContext|VioWindow $context, array $paths, float $x = 0.0, float $y = 0.0): void {}

/**
 * Inject typed text.
 *
 * Takes one codepoint (int) or a UTF-8 string. Each codepoint goes through the
 * OS text path: it is appended to vio_chars_typed() and fires the vio_on_char
 * callback. Control characters (Enter, Tab, Backspace, U+0000-U+001F, U+007F)
 * are rejected with a ValueError, because the OS delivers them as keys, not
 * text: use vio_inject_key() for those. Malformed UTF-8 also throws, and nothing
 * is emitted. An empty string emits nothing and returns 0.
 *
 * @return int Number of codepoints emitted
 */
function vio_inject_char(VioContext|VioWindow $context, int|string $input): int {}

/**
 * Connect a virtual gamepad in slot $id (0-15, else a ValueError), or reset the one already there.
 *
 * Gamepads are process-wide, like the vio_gamepad_* readers. While a virtual
 * pad occupies a slot it replaces the physical joystick with that id for every
 * reader: vio_gamepads(), _connected(), _name(), _buttons(), _axes() and
 * _triggers(). It starts with every button released, the sticks centred and the
 * triggers at -1.0 (released, GLFW convention). Virtual pads end with the request.
 *
 * @param string $name Name the pad reports (vio_gamepad_name).
 */
function vio_virtual_gamepad_connect(int $id, string $name = "Virtual Gamepad"): void {}

/**
 * Disconnect the virtual gamepad in slot $id (0..15, ValueError otherwise); a physical one with that id
 * shows again.
 */
function vio_virtual_gamepad_disconnect(int $id): void {}

/**
 * Press or release a button of a virtual gamepad.
 *
 * @param int $id Slot 0..15
 * @param int $button VIO_GAMEPAD_* constant
 * @param int $action VIO_PRESS or VIO_RELEASE (VIO_REPEAT counts as pressed)
 * @throws ValueError for a slot outside 0..15, an unknown button or an action that is not VIO_PRESS / VIO_RELEASE / VIO_REPEAT
 * @throws Error when no virtual gamepad is connected in slot $id
 */
function vio_inject_gamepad_button(int $id, int $button, int $action): void {}

/**
 * Set an axis of a virtual gamepad. The value is clamped to [-1.0, 1.0];
 * triggers use -1.0 for released and 1.0 for fully pressed.
 *
 * @param int $id Slot 0..15
 * @param int $axis VIO_GAMEPAD_AXIS_* constant
 * @throws ValueError for a slot outside 0..15 or an unknown axis
 * @throws Error when no virtual gamepad is connected in slot $id
 */
function vio_inject_gamepad_axis(int $id, int $axis, float $value): void {}

/**
 * Start recording the context's input.
 *
 * Records keys (with mods), typed text, cursor, mouse buttons, scroll and touch,
 * whether it came from the OS or vio_inject_*. Also records gamepads, sampled once
 * per vio_poll_events: connects, disconnects, button and axis changes. Pads
 * already connected are recorded at tick 0. Time is counted in ticks, one per
 * vio_poll_events call since the start. A replay is only as deterministic as the
 * game loop: poll once per frame and advance the simulation with a fixed step.
 * Restarting discards the events recorded so far.
 */
function vio_input_record_start(VioContext $context): void {}

/**
 * Stop recording and return the events.
 *
 * Every entry is an array with 'tick' and 'type' and the fields of its type:
 *   key                ['key', 'action', 'mods']
 *   char               ['codepoint']
 *   cursor             ['x', 'y']          raw cursor coordinates
 *   button             ['button', 'action']
 *   scroll             ['dx', 'dy']
 *   touch              ['id', 'phase', 'x', 'y']
 *   gamepad_connect    ['gamepad', 'name']
 *   gamepad_disconnect ['gamepad']
 *   gamepad_button     ['gamepad', 'button', 'pressed' (bool)]
 *   gamepad_axis       ['gamepad', 'axis', 'value']
 *   end                []                  the tick the recording stopped
 * The array survives json_encode/json_decode and can be written by hand as a
 * bot script. Returns [] if nothing was recording.
 *
 * @return list<array<string, mixed>>
 */
function vio_input_record_stop(VioContext $context): array {}

/**
 * Replay recorded or scripted input.
 *
 * Takes the format of vio_input_record_stop(). Entries are sorted by tick; entries
 * with the same tick keep their order. 'mods' is optional, and so are the
 * coordinates of an ended or cancelled touch. Tick-0 events are delivered
 * immediately. Tick N events are delivered in the Nth vio_poll_events call from
 * here, after the OS events, through the same path as real input (callbacks
 * fire). The replay owns the input while it runs: OS keyboard/mouse events are
 * dropped and physical gamepads are hidden. Gamepad events drive virtual pads,
 * which are disconnected when the replay ends. The replay ends one poll after its
 * last event, or with vio_input_replay_stop(). Starting a replay stops a running one.
 *
 * @param list<array<string, mixed>> $events
 * @throws ValueError naming the first malformed entry; nothing is replayed then
 */
function vio_input_replay(VioContext $context, array $events): void {}

/**
 * Stop a running input replay early: replayed events end and real OS input is delivered again.
 */
function vio_input_replay_stop(VioContext $context): void {}

/**
 * Whether a replay is still running.
 */
function vio_input_replaying(VioContext $context): bool {}

/**
 * Read the framebuffer as raw RGBA bytes, top row first: the most recent frame, also inside a frame
 * (what has been drawn so far). Headless contexts return exactly their size.
 *
 * Given a VioWindow, reads that window; false with a warning while another window's frame is open.
 *
 * @return string|false RGBA pixel data (width * height * 4 bytes), or false with a warning when the context is not
 *  initialized, the window has no framebuffer (minimised), the backend cannot read it back, or another window's frame is open
 */
function vio_read_pixels(VioContext|VioWindow $context): string|false {}

/**
 * Save the current framebuffer as a PNG file. False with a warning when the context is not initialized, the window has no
 * framebuffer (e.g. minimized), the backend cannot read it back, the readback fails or the file cannot be written.
 */
function vio_save_screenshot(VioContext $context, string $path): bool {}

/**
 * Query GPU and system memory information.
 *
 * Returns an associative array:
 *   'name'       => string : GPU description (e.g. "NVIDIA GeForce RTX 3060"),
 *                            '' if unknown (no context open yet).
 *   'vram_bytes' => int    : dedicated video memory in bytes, 0 if unknown.
 *   'ram_bytes'  => int    : total physical system RAM in bytes, 0 if unknown.
 *
 * GPU name/VRAM come from the backend whose device is open (backend vtable
 * slot gpu_info): DXGI adapter on D3D11/D3D12 ("Microsoft Basic Render Driver"
 * on WARP, which headless D3D contexts use), the physical device on Vulkan,
 * MTLDevice on Metal, GL_RENDERER on OpenGL (no VRAM figure). Without a context
 * the name is empty. 'ram_bytes' is filled on every backend.
 *
 * @return array Always an array.
 */
function vio_gpu_info(): array|false {}

/**
 * Compare two images pixel-by-pixel for visual regression testing.
 *
 * A pixel counts as different when any channel differs at all (no per-pixel tolerance). Both images are
 * decoded to RGBA8 (any format stb_image reads, e.g. PNG, JPEG, BMP, TGA).
 *
 * @param string $reference Path of the reference image
 * @param string $current Path of the image to check
 * @param array|null $options ['threshold' => float] largest allowed ratio of different pixels,
 *                            default 0.01 (0.0 = exact match, 1.0 = everything may differ)
 * @return array|false Array with 'passed' (diff_ratio <= threshold), 'diff_ratio', 'diff_pixels',
 *                     'width', 'height', 'diff_data' (RGBA8 string, width * height * 4 bytes: changed pixels
 *                     in red, unchanged ones dimmed grey; pass the array to vio_save_diff_image()).
 *                     When the sizes differ only 'passed' (false), 'diff_ratio' (1.0), 'diff_pixels'
 *                     (reference pixel count) and 'error' are set. False with a warning when an image
 *                     cannot be loaded.
 */
function vio_compare_images(string $reference, string $current, ?array $options = null): array|false {}

/**
 * Save the 'diff_data' of a vio_compare_images() result as a PNG file (changed pixels highlighted).
 *
 * @param array $diff Result of vio_compare_images(); needs 'width', 'height' and 'diff_data'
 * @param string $path Output PNG path
 * @return bool False with a warning when the array lacks those keys or 'diff_data' is not
 *              width * height * 4 bytes (e.g. the result of two images with different sizes); false
 *              without a warning when the file cannot be written.
 */
function vio_save_diff_image(array $diff, string $path): bool {}

/**
 * Get the ids (0..15) of all connected gamepads / joysticks, virtual ones included (see
 * vio_virtual_gamepad_connect()). Pass an id to vio_gamepad_* functions. While an input replay runs
 * (vio_input_replay()) only virtual gamepads are listed.
 *
 * @return int[]
 */
function vio_gamepads(): array {}

/**
 * Check if a gamepad is connected. Ids are 0..15; any other id is simply not connected (false).
 * While an input replay runs, physical gamepads count as not connected.
 */
function vio_gamepad_connected(int $id): bool {}

/**
 * Get the name of a connected gamepad (physical, or a virtual one from vio_virtual_gamepad_connect()),
 * or null when no gamepad is connected in this slot (including ids outside 0..15).
 */
function vio_gamepad_name(int $id): ?string {}

/**
 * Get the button states of a gamepad, indexed by the VIO_GAMEPAD_* button constants (true = pressed).
 * Empty array when the slot is not connected (or the id is outside 0..15). A device without a gamepad
 * mapping returns its raw joystick buttons, indexed by the device's own button number.
 *
 * @return bool[]
 */
function vio_gamepad_buttons(int $id): array {}

/**
 * Get axis values of a gamepad (indexed by VIO_GAMEPAD_AXIS_* constants).
 * Values range from -1.0 to 1.0 (triggers: -1.0 = released, 1.0 = fully pressed). Empty array when the
 * slot is not connected (or the id is outside 0..15). A device without a gamepad mapping returns its raw
 * joystick axes, indexed by the device's own axis number.
 *
 * @return float[]
 */
function vio_gamepad_axes(int $id): array {}

/**
 * Get the trigger values of a gamepad (-1.0 released .. 1.0 fully pressed, as reported by the
 * platform). Both are 0.0 when the slot is not connected or the device has no gamepad mapping.
 *
 * @return array{left: float, right: float}
 */
function vio_gamepad_triggers(int $id): array {}

/**
 * Load an audio file (WAV, MP3, FLAC, Ogg Vorbis, Ogg Opus).
 * Lazily initializes the audio engine on first call (see vio_audio_init() to choose the backend first).
 * Ogg files and paths with a stream wrapper (e.g. phar://) are read into memory and decoded from there.
 *
 * @param string $path File path or stream-wrapper URL
 * @return VioSound|false Sound object, or false with a warning when the engine cannot start or the file
 *                        cannot be read or decoded
 */
function vio_audio_load(string $path): VioSound|false {}

/**
 * Play a loaded sound. Playing restarts the sound from the beginning. Warns (and does nothing) when the
 * sound is not loaded.
 *
 * Spatial options are applied before the sound starts (same rules as the live
 * setters below): 'spatial' => bool (false = plain 2D sound, the listener does not
 * attenuate or pan it), 'relative' => bool (position relative to the listener),
 * 'position' / 'velocity' / 'direction' => [x, y, z] (a list, or an array with 'x', 'y', 'z' keys),
 * 'doppler' => float (>= 0, finite), 'attenuation' => 'none'|'inverse'|'linear'|'exponential'
 * (case-insensitive), 'min_distance' (finite, >= 0), 'max_distance' (>= 0, INF allowed),
 * 'rolloff' (finite, >= 0), 'min_gain' (finite, >= 0), 'max_gain' (>= 0, INF allowed) => float. max_distance
 * must not be less than min_distance, max_gain not less than min_gain (against the sound's current value
 * for a key that is left out). An invalid spatial option throws a ValueError (wrong type: TypeError) and
 * leaves the sound untouched; keys that are left out keep the sound's current value. 'volume', 'loop',
 * 'pan' and 'pitch' are applied as given, without validation (use the live setters for checked values).
 *
 * @param array|null $options ['volume' => float, 'loop' => bool, 'pan' => float, 'pitch' => float, + spatial options];
 *                            keys left out keep the sound's current value; null is the same as leaving it out.
 */
function vio_audio_play(VioSound $sound, ?array $options = null): void {}

/**
 * Stop a sound and rewind it to the beginning. No effect on a sound that is not loaded.
 */
function vio_audio_stop(VioSound $sound): void {}

/**
 * Pause a sound at its current position; vio_audio_resume() continues from there. Does nothing when it
 * is not playing.
 */
function vio_audio_pause(VioSound $sound): void {}

/**
 * Resume a paused sound from where it stopped (also starts a loaded sound that was never played).
 */
function vio_audio_resume(VioSound $sound): void {}

/**
 * Set the volume of a sound (0.0 = silent, 1.0 = full; values above 1.0 amplify, nothing is clamped).
 * No effect on a sound that is not loaded.
 */
function vio_audio_volume(VioSound $sound, float $volume): void {}

/**
 * Check if a sound is currently playing (false when paused, finished or not loaded).
 */
function vio_audio_playing(VioSound $sound): bool {}

/**
 * Set the 3D position of a sound source in world units (see vio_audio_listener() for the listener and
 * vio_audio_spatial() to make a sound 2D). No effect on a sound that is not loaded.
 */
function vio_audio_position(VioSound $sound, float $x, float $y, float $z): void {}

/**
 * Set the audio listener position and facing direction, optionally its up vector
 * (world up, default +Y; give all three components or none – without them the
 * current up vector stays). Needs the audio engine: warns when it is not initialized (vio_audio_init()
 * or the first vio_audio_load()). Throws a ValueError when only some of the up components are given or
 * the up vector is zero.
 */
function vio_audio_listener(float $x, float $y, float $z, float $forward_x, float $forward_y, float $forward_z, ?float $up_x = null, ?float $up_y = null, ?float $up_z = null): void {}

/**
 * Change the pitch of a sound while it plays (1.0 = original, 2.0 = one octave up).
 * Throws a ValueError unless $pitch is finite and > 0. No effect on a sound that is not loaded.
 */
function vio_audio_pitch(VioSound $sound, float $pitch): void {}

/**
 * Change the stereo pan of a sound while it plays (-1.0 = left, 0.0 = centre,
 * 1.0 = right; values outside are clamped, NAN throws a ValueError). Applies after spatialization.
 * No effect on a sound that is not loaded.
 */
function vio_audio_pan(VioSound $sound, float $pan): void {}

/**
 * Set the velocity of a sound source in world units per second (Doppler effect). No effect on a sound
 * that is not loaded.
 */
function vio_audio_velocity(VioSound $sound, float $x, float $y, float $z): void {}

/**
 * Set the direction a sound source faces (used with vio_audio_cone()). No effect on a sound that is not
 * loaded.
 */
function vio_audio_direction(VioSound $sound, float $x, float $y, float $z): void {}

/**
 * Set the Doppler factor of a sound (0.0 = off, 1.0 = physical, default 1.0). Negative or non-finite values
 * throw a ValueError. No effect on a sound that is not loaded.
 */
function vio_audio_doppler(VioSound $sound, float $factor): void {}

/**
 * Set the distance attenuation of a sound. Arguments left null keep their value.
 * Models (OpenAL-style, clamped, name is case-insensitive): 'none', 'inverse' (default), 'linear', 'exponential'.
 * Defaults: min_distance 1, max_distance INF, rolloff 1, min_gain 0, max_gain 1.
 * Throws a ValueError on an unknown model, a negative or non-finite $min_distance / $rolloff / $min_gain
 * (INF is allowed for $max_distance and $max_gain), max < min (distance or gain). No effect on a sound that is
 * not loaded.
 *
 * @param string $model 'none' | 'inverse' | 'linear' | 'exponential'
 * @param float|null $min_distance Distance up to which the sound is not attenuated (world units, >= 0)
 * @param float|null $max_distance Distance beyond which attenuation stops (world units, >= 0, INF = none)
 * @param float|null $rolloff How fast the volume falls off with distance (>= 0)
 * @param float|null $min_gain Lowest gain the attenuation may produce (>= 0)
 * @param float|null $max_gain Highest gain the attenuation may produce (>= 0, INF allowed)
 */
function vio_audio_attenuation(VioSound $sound, string $model, ?float $min_distance = null, ?float $max_distance = null, ?float $rolloff = null, ?float $min_gain = null, ?float $max_gain = null): void {}

/**
 * Switch 3D spatialization of a sound on or off. Off = plain 2D sound: the listener
 * neither attenuates nor pans it (music, UI, voice-over). $relative = true places
 * the sound relative to the listener (position follows the listener); false places it in the world;
 * null keeps it. No effect on a sound that is not loaded.
 */
function vio_audio_spatial(VioSound $sound, bool $enabled, ?bool $relative = null): void {}

/**
 * Directional sound cone in radians: full volume inside $inner_angle, $outer_gain
 * outside $outer_angle, interpolated between (direction from vio_audio_direction()).
 * Throws a ValueError unless 0 <= $inner_angle <= $outer_angle <= 2*M_PI and 0 <= $outer_gain <= 1.
 * No effect on a sound that is not loaded.
 */
function vio_audio_cone(VioSound $sound, float $inner_angle, float $outer_angle, float $outer_gain): void {}

/**
 * Current parameters of a sound. Only 'loaded' is set for a sound that is not loaded. Distances are in world
 * units, 'cursor' and 'length' in seconds (0.0 when unknown), 'max_distance' / 'max_gain' are INF when unlimited,
 * 'attenuation' is the model name as taken by vio_audio_attenuation().
 *
 * @return array{loaded: bool, playing?: bool, looping?: bool, volume?: float, pitch?: float, pan?: float,
 *   spatial?: bool, relative?: bool, position?: array{float, float, float}, velocity?: array{float, float, float},
 *   direction?: array{float, float, float}, doppler?: float, attenuation?: string, min_distance?: float,
 *   max_distance?: float, rolloff?: float, min_gain?: float, max_gain?: float,
 *   cone?: array{inner_angle: float, outer_angle: float, outer_gain: float}, cursor?: float, length?: float}
 */
function vio_audio_state(VioSound $sound): array {}

/**
 * Set the listener velocity in world units per second (Doppler effect). Warns when the audio engine is not
 * initialized.
 */
function vio_audio_listener_velocity(float $x, float $y, float $z): void {}

/**
 * Speed of sound for the Doppler effect in world units per second (default 343.3); must be greater
 * than 0 (ValueError otherwise). Warns when the audio engine is not initialized.
 */
function vio_audio_speed_of_sound(float $speed): void {}

/**
 * Current listener parameters, or false before the audio engine is initialized.
 *
 * @return array{position: array{float, float, float}, direction: array{float, float, float},
 *   up: array{float, float, float}, velocity: array{float, float, float}, speed_of_sound: float,
 *   sample_rate: int, channels: int}|false
 */
function vio_audio_listener_state(): array|false {}

/**
 * Mix the next $frames frames of an offline engine (vio_audio_init(['device' => false]))
 * and return them as interleaved 32-bit float PCM (unpack('g*')). The mix advances only
 * through this call – deterministic, for tests and offline rendering.
 *
 * @param int $frames 0..2880000 (ValueError otherwise); the tail is zero-padded if the engine yields fewer
 * @return string|false false (with a warning) when the engine is not offline
 */
function vio_audio_render(int $frames): string|false {}

/**
 * Initialize the audio engine explicitly, before the first sound (vio_audio_load*
 * otherwise initializes it lazily with the default backends).
 *
 * Options: 'backends' => list of miniaudio backends to try in order (at most 16):
 *   'wasapi', 'dsound', 'winmm', 'coreaudio', 'sndio', 'audio4', 'oss', 'pulseaudio',
 *   'alsa', 'jack', 'aaudio', 'opensl', 'webaudio', 'null'.
 * 'null' is a device without hardware: it consumes audio on its own clock in real
 * time, so loading, decoding and mixing run exactly as with a sound card (headless
 * servers, CI). Without 'backends' the environment variable VIO_AUDIO_BACKEND
 * (comma list, e.g. "null" or "pulseaudio,alsa,null") is used, else miniaudio's
 * default order.
 * 'device' => false starts an offline engine without any device: the mix advances
 * only through vio_audio_render() ('sample_rate' 8000..384000, default 44100;
 * 'channels' 1..8, default 2); vio_audio_backend() then returns 'offline'. 'device' => true (default) is a
 * normal engine; 'sample_rate' and 'channels' are only valid together with 'device' => false.
 *
 * Throws a ValueError for an unknown or empty 'backends' list, 'backends' together with 'device' => false,
 * 'sample_rate' / 'channels' out of range or without 'device' => false (TypeError when 'backends' is not
 * an array).
 *
 * @param array $options ['backends' => list<string>, 'device' => bool, 'sample_rate' => int, 'channels' => int]
 * @return bool true when the engine runs (also when it already runs and the options do not contradict it);
 *   false (with a warning) when it could not start, or when it already runs and 'backends' or a different
 *   'device' was given
 */
function vio_audio_init(array $options = []): bool {}

/**
 * The backend the audio engine plays through ('wasapi', 'coreaudio', 'pulseaudio',
 * 'alsa', 'null', ...), or false before the engine is initialized.
 */
function vio_audio_backend(): string|false {}

/**
 * The miniaudio backends compiled into this build, in default priority order.
 *
 * @return list<string>
 */
function vio_audio_backends(): array {}

/**
 * Load a sound from encoded bytes in memory (any format vio_audio_load() reads).
 * The bytes are kept by the sound until it is freed. Lazily initializes the audio engine like
 * vio_audio_load(). Throws a ValueError for an empty string.
 *
 * @param string $data Encoded audio file contents
 * @return VioSound|false Sound object, or false with a warning when the engine cannot start or the data
 *                        cannot be decoded
 */
function vio_audio_load_data(string $data): VioSound|false {}

/**
 * Audio formats this build decodes and encodes, plus the codec library versions.
 * Lets callers check whether the runtime plays Opus / Vorbis before choosing a format.
 *
 * @return array{decode: list<string>, encode: list<string>, versions: array{opus: string, vorbis: string}}
 *   e.g. ['decode' => ['wav','flac','mp3','vorbis','opus'], 'encode' => ['opus','vorbis'], 'versions' => ['opus' => '...', 'vorbis' => '...']]
 */
function vio_audio_formats(): array {}

/**
 * Probe an audio file without an audio device.
 *
 * @param string $source Path (any PHP stream wrapper, e.g. phar://) or, with ['data' => true], the encoded bytes
 * @param array $options ['data' => bool] true = $source holds the encoded bytes instead of a path (default false)
 * @return array|false ['format' => 'wav'|'flac'|'mp3'|'vorbis'|'opus', 'channels' => int,
 *   'sample_rate' => int (decoded rate; Opus always 48000), 'input_sample_rate' => int (Opus: rate fed to the encoder),
 *   'frames' => int, 'duration' => float (seconds)] or false with a warning if the file cannot be opened or the
 *   data cannot be decoded
 */
function vio_audio_info(string $source, array $options = []): array|false {}

/**
 * Decode an audio file to interleaved PCM without an audio device.
 *
 * @param string $source Path (any PHP stream wrapper) or, with ['data' => true], the encoded bytes
 * @param array $options ['data' => bool (default false), 'format' => 's16' (default, signed 16-bit LE) | 'f32' (32-bit float LE)];
 *   any other 'format' value throws a ValueError
 * @return array|false vio_audio_info() fields plus 'pcm' => string (interleaved, 'frames' * 'channels' samples), or
 *   false with a warning when the source cannot be opened or decoded
 */
function vio_audio_decode(string $source, array $options = []): array|false {}

/**
 * Encode interleaved signed 16-bit little-endian PCM (pack('v*') / pack('s*')) to Ogg Opus or Ogg Vorbis.
 * Output is deterministic for identical input and options.
 *
 * Opus: $sampleRate must be 8000, 12000, 16000, 24000 or 48000 (resample first).
 *   Options: 'bitrate' => int bits/s, 500..512000 (default 48000 mono / 96000 stereo), 'application' => 'audio'|'voip'|'lowdelay' ('audio'),
 *   'signal' => 'auto'|'voice'|'music' ('auto'), 'complexity' => 0..10 (10), 'vbr' => bool (true), 'frame_ms' => 10|20|40|60 (20),
 *   'serial' => int Ogg stream serial.
 * Vorbis: sample rate 1000..192000. Options: 'quality' => -0.1..1.0 (0.5 = oggenc -q5), 'bitrate' => int (managed ABR instead of quality),
 *   'serial' => int.
 * Without 'serial' (or 0) the Ogg serial is derived from the PCM, so the bytes stay deterministic.
 *
 * $channels must be 1 or 2 and the PCM length a multiple of 2 * $channels, an unknown codec / 'application' /
 * 'signal' is a ValueError, a non-int integer option a TypeError. Unsupported sample rate, bitrate / complexity /
 * frame_ms / quality out of range or empty PCM give a warning and false.
 *
 * @param string $pcm Interleaved signed 16-bit little-endian samples
 * @param int $sampleRate Sample rate of the PCM in Hz
 * @param int $channels 1 or 2
 * @param string $codec 'opus' or 'vorbis'
 * @param array $options Codec options, see above
 * @return string|false The .opus / .ogg file bytes, or false (with a warning) on failure
 */
function vio_audio_encode(string $pcm, int $sampleRate, int $channels, string $codec = 'opus', array $options = []): string|false {}

/**
 * List all registered plugin names.
 *
 * @return string[] Array of registered plugin names
 */
function vio_plugins(): array {}

/**
 * Get detailed information about a registered plugin.
 *
 * @param string $name Plugin name
 * @return array{name: string, description: string, version: string, api_version: int, type: int, types: list<string>}|false
 *   'type' is the bit mask of VIO_PLUGIN_TYPE_* flags, 'types' the same as names ('output', 'input', 'filter',
 *   'generic'). False (no warning) if no plugin of that name is registered.
 */
function vio_plugin_info(string $name): array|false {}

/**
 * Start loading a texture file asynchronously in a background thread. The file is decoded to RGBA8
 * (any format stb_image reads, e.g. PNG, JPEG, BMP, TGA); the GPU texture is not created here, hand the
 * poll result to vio_texture().
 *
 * @param string $path Path to the image file (plain file path, no stream wrappers)
 * @param array $options 'srgb' (bool): the image is sRGB encoded; the poll result then
 *                       carries 'srgb' => true, so it can be passed to vio_texture() as is
 * @return resource|false Async load handle (poll it with vio_texture_load_poll()), or false with a warning
 *                        when the thread cannot be created. An unreadable file shows up as false from the poll.
 */
function vio_texture_load_async(string $path, array $options = []): mixed {}

/**
 * Poll an async texture load for completion.
 *
 * Returns null if still loading, false on failure (unreadable or undecodable file), or an array with
 * 'width' (int), 'height' (int) and 'data' (RGBA8 string, width * height * 4 bytes) keys (plus 'srgb' => true
 * when requested) on success.
 * The result is returned once: the handle is consumed and later polls return false.
 *
 * @param resource $handle Handle from vio_texture_load_async()
 * @return array|null|false Load result, null if pending, false on failure
 */
function vio_texture_load_poll(mixed $handle): array|null|false {}

/**
 * Start loading a TTF/OTF font asynchronously in a background thread.
 *
 * The CPU-heavy work — reading the file and rasterizing the multi-range glyph
 * atlas with stb_truetype — runs on a worker thread, so loading large fallback
 * fonts (e.g. CJK NotoSansSC/KR, ~13 MB / ~32k glyphs) no longer stalls the
 * render thread. The GPU upload is deferred to vio_font_load_poll(), which must
 * be called on the render thread. The result is a legacy-path font (codepoint-keyed atlas, no HarfBuzz
 * shaping), see vio_font() for the shaped variant.
 *
 * @param VioContext $context Context whose backend receives the atlas (must be initialized, else a warning and false)
 * @param string $path  Path to the TTF/OTF file (plain file path, no stream wrappers); an unreadable
 *                      file shows up as false from the poll
 * @param float  $size  Logical pixel size the atlas represents
 * @param float  $scale devicePixelRatio - atlas rasterized at $size * $scale,
 *                      metrics reported in logical $size units (clamped to >= 1)
 * @return resource|false Async load handle (poll it with vio_font_load_poll()), or false with a warning when
 *                        the context is not initialized or the thread cannot be created
 */
function vio_font_load_async(VioContext $context, string $path, float $size = 24.0, float $scale = 1.0): mixed {}

/**
 * Poll an async font load for completion.
 *
 * Returns null while still loading, false on failure (unreadable or invalid font), or a ready-to-use VioFont
 * once the worker has finished. The font's atlas is uploaded to the GPU inside
 * this call, so it must run on the render thread (a current GL/Metal/D3D/Vulkan
 * context). The returned VioFont is interchangeable with one from vio_font().
 * The result is returned once: the handle is consumed and later polls return false.
 *
 * @param resource $handle Handle from vio_font_load_async()
 * @return VioFont|null|false The font, null if pending, false on failure
 */
function vio_font_load_poll(mixed $handle): VioFont|null|false {}

/**
 * Get the dimensions and format of a texture.
 *
 * @return array{0: int, 1: int, 2: int, 3: int} [width in pixels, height in pixels, number of array layers
 *   (1 for a plain texture), VIO_FORMAT_* the data was uploaded as]
 */
function vio_texture_size(VioTexture $texture): array {}

/**
 * Upload a sub-region (default: whole texture) into an existing 2D texture.
 * $data is width*height*bytes-per-pixel bytes, top-down, tightly packed (4 bytes per pixel, 1 for a
 * single-channel texture). A width / height <= 0 extends to the texture edge. False with a warning for
 * an invalid context or texture, a render-target, 3D, array or block-compressed texture, a region outside
 * the texture, or too little data; false with a notice when the backend cannot update textures.
 *
 * @param int $x Left edge of the region in pixels
 * @param int $y Top edge of the region in pixels
 * @param int $width Region width in pixels (<= 0 = to the right edge)
 * @param int $height Region height in pixels (<= 0 = to the bottom edge)
 * @return bool true on success
 */
function vio_texture_update(VioContext $context, VioTexture $texture, string $data, int $x = 0, int $y = 0, int $width = 0, int $height = 0): bool {}

/* ── 3D: Render targets, cubemaps, instancing, viewport ──────────── */

/**
 * Set the viewport rectangle in pixels of the current target (vio_viewports() sets several). Warns when the
 * context is not initialized.
 *
 * @param int $x Left edge.
 * @param int $y Vertical origin, passed to the backend unchanged (no flip is applied).
 * @param int $width Width.
 * @param int $height Height.
 */
function vio_viewport(VioContext $context, int $x, int $y, int $width, int $height): void {}

/**
 * Set several viewports at once (VIO_FEATURE_MULTI_VIEWPORT, up to VIO_MAX_VIEWPORTS = 16).
 * Same coordinate convention as vio_viewport(). gl_ViewportIndex in the geometry stage,
 * or in the vertex stage with VIO_FEATURE_VERTEX_LAYER, picks the viewport per primitive;
 * primitives that do not write it use viewport 0. vio_viewport() returns to one viewport.
 * Typical use: every CSM cascade into one shadow atlas in a single pass.
 * False with a warning for an uninitialized context, an empty list, more than VIO_MAX_VIEWPORTS entries, an entry
 * that is not [x, y, width, height] (exactly four values) with width / height > 0, or more than one entry without the
 * feature; also false when the backend fails to apply them. A single entry works on every backend.
 *
 * @param array $viewports [[x, y, width, height], ...]
 */
function vio_viewports(VioContext $context, array $viewports): bool {}

/**
 * Flush point between 3D and 2D drawing (parallel to vio_draw_2d() for 2D): resets the backend's bound
 * draw state so 2D batches or a render target switch start clean. Must be called between vio_begin()
 * and vio_end() (warns otherwise and does nothing).
 */
function vio_draw_3d(VioContext $context): void {}

/**
 * Draw a mesh multiple times using GPU instancing with the bound pipeline (vio_bind_pipeline()).
 * Must be called between vio_begin() and vio_end() (warns otherwise). Does nothing for $instanceCount <= 0;
 * warns when $matrices holds too few values or is neither array nor string. Not for mesh-shader pipelines
 * (use vio_draw_mesh_tasks()).
 *
 * @param array|string $matrices Flat array of 4x4 model matrices (16 floats per instance),
 *                               or packed binary string (pack('f*', ...)) for zero-copy fast path;
 *                               extra values are ignored
 * @param int $instanceCount Number of instances to draw; the matrices must hold at least that many
 */
function vio_draw_instanced(VioContext $context, VioMesh $mesh, array|string $matrices, int $instanceCount): void {}

/**
 * Create an offscreen render target (FBO). Warns and returns false when the context is not initialized, an option is
 * not supported by the backend (the warning names the feature) or the backend cannot create the target.
 *
 * $config keys (all optional):
 *   'width', 'height' => int, default 1024 each
 *   'hdr' => bool, RGBA16F colour instead of RGBA8 (default false; ignored with 'attachments')
 *   'depth_only' => bool, a depth-only target without colour (shadow maps; default false)
 *   'samples' => int, MSAA sample count 1..8, default 1 (values above 8 are clamped to 8; the backend rounds down to a
 *       supported count; MSAA resolves into the sampled texture when the target is left)
 *   'cube' => bool, cube target of square faces; 'size' => int sets both width and height (default: 'width'). Bind one face
 *       with vio_bind_render_target($ctx, $rt, $face). Needs VIO_FEATURE_RENDER_TARGET_CUBE (with 'depth_only' a depth cube,
 *       VIO_FEATURE_RENDER_TARGET_LAYERED); single attachment.
 *   'mipmaps' => bool, full mip chain: for a colour cube target (build it with vio_generate_mipmaps()) and for a plain 2D
 *       'depth_only' target (Hi-Z chain, VIO_FEATURE_DEPTH_MIPMAPS, forces 'samples' to 1); ignored for other targets
 *   'depth_reduction' => VIO_DEPTH_REDUCE_MAX (default) | VIO_DEPTH_REDUCE_MIN, only with 'depth_only': how a multisampled
 *       depth target resolves into the sampled depth and how a Hi-Z chain reduces each level (anything else: warning + false)
 *   'attachments' => int[], MRT: 1..VIO_MAX_COLOR_ATTACHMENTS (8) VIO_FORMAT_* colour attachments (VIO_FORMAT_RGBA8 ..
 *       VIO_FORMAT_RGB10A2; fragment layout(location = i) out); more than one needs VIO_FEATURE_MRT (Vulkan:
 *       maxColorAttachments of the device). Not with 'cube' or 'layers'.
 *   'storage' => bool, colour attachments double as compute storage images:
 *       vio_compute_bind_image($ctx, $cp, vio_render_target_texture($rt, $i), ...) (GLSL image2D with the attachment's
 *       format qualifier, e.g. rgba16f). Single-sample 2D colour targets only; needs VIO_FEATURE_RENDER_TARGET_STORAGE
 *       (D3D12, Vulkan). Dispatch async inside the frame or sync outside it. Vulkan stores RGBA8 as R8G8B8A8 there (the
 *       2D batch skips such targets). With 'depth_only': the depth buffer itself is the storage image (r32f, read and
 *       write), stored as D32 float without stencil; single-sample 2D, no mipmaps. Needs VIO_FEATURE_DEPTH_STORAGE
 *       (D3D12 with UAVs of depth, Agility SDK 1.621, device dependent).
 *   'layers' => int, 1..64 (1 = no array; anything else: warning + false): 2D array target (colour or depth_only, every layer
 *       with its own depth; single attachment, single-sampled, no mips). Bind one layer with
 *       vio_bind_render_target($ctx, $rt, $layer), read it with vio_read_render_target($rt, $layer), sample the whole
 *       array as sampler2DArray via vio_render_target_texture(). Not with 'cube'. Needs VIO_FEATURE_RENDER_TARGET_LAYERED.
 *   'rate_map' => ['x' => [q, ...], 'y' => [q, ...]], sampling quality 0 < q <= 1 of 1..16 equal zones per axis. With
 *       VIO_FEATURE_RASTER_RATE_MAP (Metal) low-quality zones render with fewer samples into a smaller physical target,
 *       resolved into the texture when the pass leaves the target; elsewhere full rate (see vio_render_target_size()).
 *       Plain 2D colour targets only; a malformed map or a combination with cube, layers, depth_only, samples or
 *       attachments throws a ValueError.
 *
 * @param array $config Target configuration, see above
 * @return VioRenderTarget|false Render target, or false on failure (see above)
 */
function vio_render_target(VioContext $context, array $config): VioRenderTarget|false {}

/**
 * Logical and physical size of a render target.
 *
 * @return array{width: int, height: int, physical_width: int, physical_height: int, rate_map: bool}
 *   the logical size and the size the GPU renders at (smaller only with an active rate map, otherwise equal);
 *   'rate_map' tells whether a rate map is active
 */
function vio_render_target_size(VioRenderTarget $target): array {}

/**
 * Bind a render target for subsequent draw calls (redirects rendering to FBO). May also be called before
 * vio_begin(); the bind then takes effect with the frame. Warns (and binds nothing) when the context is not
 * initialized, the target was destroyed, or $face / $level do not fit the target.
 *
 * @param int $face  -1: the whole target (cube / array: face / layer 0; $level is ignored). 0..5: one cube face,
 *                   0..N-1: one array layer, at mip $level (warning on a plain target or out of range).
 *                   VIO_RT_ALL_LAYERS: every face /
 *                   layer at once (level 0 only, cube or array targets, VIO_FEATURE_LAYERED_RENDER) - gl_Layer in the
 *                   geometry stage, or in the vertex stage with VIO_FEATURE_VERTEX_LAYER
 *                   (#extension GL_ARB_shader_viewport_layer_array), picks the destination per
 *                   primitive; vio_clear clears every layer. Single-pass cube / cascaded shadows.
 * @param int $level Mip level of the face / layer to render into (0 = base level), only with $face >= 0
 */
function vio_bind_render_target(VioContext $context, VioRenderTarget $target, int $face = -1, int $level = 0): void {}

/**
 * Unbind the current render target: drawing goes to the screen (or the headless surface) again. Warns when the
 * context is not initialized.
 */
function vio_unbind_render_target(VioContext $context): void {}

/**
 * Get the depth or color texture from a render target for sampling.
 *
 * Returns the depth texture for depth-only targets, colour attachment $attachment
 * otherwise. VIO_RT_DEPTH selects the depth of a colour target (plain or MRT):
 * VIO_FEATURE_RENDER_TARGET_DEPTH_SAMPLE, single-sample 2D targets only (no
 * 'samples', 'cube', 'layers', active 'rate_map'); sampled NEAREST with a white
 * border like a shadow map, readable after the target is unbound or another one
 * is bound. The texture is borrowed: the render target owns it (the returned object keeps the target alive).
 * Cube targets are not accepted (use vio_render_target_cubemap()). An array target ('layers') returns the
 * whole array as one array texture.
 *
 * Warns and returns false for a destroyed target, an attachment outside 0..n-1 (a depth_only target only has 0),
 * VIO_RT_DEPTH on an unsupported target, or a cube target.
 *
 * @param int $attachment 0..n-1, or VIO_RT_DEPTH
 * @return VioTexture|false Texture object or false on failure
 */
function vio_render_target_texture(VioRenderTarget $target, int $attachment = 0): VioTexture|false {}

/**
 * Cube render target ('cube' => true) colour attachment as a bindable cubemap (for a depth_only cube the
 * depth). Borrowed: the render target owns the texture (the returned object keeps the target alive).
 * Warns and returns false when $target is not a valid cube target or the backend does not support it.
 */
function vio_render_target_cubemap(VioRenderTarget $target): VioCubemap|false {}

/**
 * CPU readback of a render target as top-down RGBA8 (width*height*4 bytes).
 * Depth-only targets return depth as a grey ramp; cube targets read one face.
 * Works inside a frame. False with a warning for a destroyed target, a $face on a target that is neither cube nor
 * array (or past its last layer), an out-of-range $attachment, 'raw' on a depth_only target, or a failed readback.
 *
 * ['raw' => true]: the colour attachment's texels in its own format instead -
 * width * height * bytes-per-texel (RGBA16F 8, RGBA32F 16, RG16F / R32F /
 * R11G11B10F / RGB10A2 / RGBA8 4, R16F 2, R8 1), top-down, bit-exact and
 * unclamped (halves / floats little endian, packed formats as one uint32,
 * RGBA8 in R, G, B, A order on every backend). Not for depth_only targets.
 *
 * @param int $face -1 = the whole target; 0..5 / 0..N-1: the cube face / array layer to read
 * @param int $attachment Colour attachment index 0..n-1 (MRT)
 * @param array|null $options ['raw' => bool] (default false)
 */
function vio_read_render_target(VioRenderTarget $target, int $face = -1, int $attachment = 0, ?array $options = null): string|false {}

/**
 * Build the full mip chain of a texture, cubemap or render-target colour
 * attachment created with 'mipmaps' => true. Gated on VIO_FEATURE_MIPMAP_GEN. Safe inside a frame.
 * Returns true on success. False with a warning for an uninitialized context; false with a notice when
 * the backend lacks VIO_FEATURE_MIPMAP_GEN; false without a message for a destroyed object, an array
 * render target, a depth-only target without a mip chain or a depth cube, or when the backend fails. Any other
 * object type throws a TypeError.
 */
function vio_generate_mipmaps(VioContext $context, VioRenderTarget|VioTexture|VioCubemap $object): bool {}

/**
 * Create a cubemap texture from 6 face images or raw pixel data.
 *
 * File-based: $config = ['faces' => string[6]] (paths in +X,-X,+Y,-Y,+Z,-Z order; any format stb_image reads). With
 * 'width' and 'height' a 'faces' entry that is exactly width*height*4 bytes long is taken as a raw RGBA8 string instead
 * of a path. All faces must have the size of the first one.
 * Procedural: $config = ['pixels' => array[6], 'width' => int, 'height' => int] (one flat array of RGBA byte values
 * 0..255 per face; a short face is zero-filled, 'width' and 'height' are required)
 * 'faces' and 'pixels' need exactly 6 entries ('faces' wins when both are given). 'mipmaps' => true (default false)
 * builds the full mip chain.
 *
 * @param array $config Cubemap configuration
 * @return VioCubemap|false Cubemap object, or false with a warning for an uninitialized context, a missing or malformed
 *                          'faces' / 'pixels', an unreadable face or a failed upload
 */
function vio_cubemap(VioContext $context, array $config): VioCubemap|false {}

/**
 * Bind a cubemap to a texture unit (a GL-style unit like vio_bind_texture(): the samplerCube whose
 * uniform is set to that unit reads it). Must be called between vio_begin() and vio_end(); warns and does
 * nothing outside a frame or for a destroyed cubemap.
 *
 * @param int $slot Texture unit
 */
function vio_bind_cubemap(VioContext $context, VioCubemap $cubemap, int $slot = 0): void {}

/**
 * Set the window size in logical coordinates.
 *
 * The same space vio_window_size reports and vio_create takes, so a size set
 * here reads back unchanged. On a scaled monitor that is not the same as the
 * platform's screen coordinates; the conversion happens internally. The size is clamped to the limits set
 * with vio_set_window_size_limits(). Warns when the context is not initialized; throws a ValueError for a
 * closed VioWindow and a TypeError for another type.
 */
function vio_set_window_size(VioContext|VioWindow $context, int $width, int $height): void {}

/**
 * Diagnostics for the OpenGL backend (issue #3 part 3).
 *
 * Returns an array describing the runtime OpenGL context — version,
 * GLSL level, renderer/vendor strings, the extension list, a map of
 * capability flags and the raw subgroup limits. Returns false (no warning) on
 * non-OpenGL backends or before the context is set up.
 *
 * @return array{
 *   version: string,
 *   glsl: int,
 *   renderer: string,
 *   vendor: string,
 *   profile: string,
 *   extensions: string[],
 *   features: array<string, bool>,
 *   subgroup_stages: int,
 *   subgroup_features: int,
 *   subgroup_size: int,
 * }|false
 *   'version' is "major.minor" of the context, 'glsl' the GLSL version number (e.g. 430), 'profile' always "core".
 *   'features' has the keys compute_shader, tessellation, separate_shader_objects, debug_output, dsa,
 *   buffer_storage, texture_storage, texture_swizzle, subgroup, subgroup_quad, barycentrics, atomic64, float16,
 *   draw_parameters, compute_derivatives and multiview. The three 'subgroup_*' values are the raw
 *   GL_KHR_shader_subgroup limits (0 without the extension or compute).
 */
function vio_gl_info(VioContext $context): array|false {}

/**
 * Query whether the context's backend supports a VIO_FEATURE_* capability.
 * Returns false on backends that don't implement the feature, including
 * unrecognized constants.
 */
function vio_supports_feature(VioContext $context, int $feature): bool {}

/**
 * How the context's backend provides a VIO_FEATURE_* capability.
 * 'supported' equals vio_supports_feature(); 'emulated' is true when the feature
 * is reached by other means than the API's own stage or call (e.g. Metal runs a
 * GLSL geometry shader as compute kernels, Metal multiview draws instances), and
 * 'method' then names how. Emulated paths work, but usually cost more than on a
 * backend that has the feature natively.
 *
 * @return array{supported: bool, emulated: bool, method: ?string}
 */
function vio_feature_info(VioContext $context, int $feature): array {}

/**
 * Convenience alias for vio_render_target() with explicit width / height (issue #4). Returns an object
 * interchangeable with the existing API; failure is reported like vio_render_target() (warning + false).
 *
 * Only these $options keys are read, everything else is ignored (use vio_render_target() for the other
 * options): 'format' => 'rgba16f' (HDR colour; any other string keeps RGBA8), 'depth' => bool (false = depth-only
 * target, true / absent = colour target), 'samples' => int (MSAA, see vio_render_target()).
 *
 * @param array $options ['format' => string, 'depth' => bool, 'samples' => int]
 */
function vio_create_render_target(VioContext $context, int $width, int $height, array $options = []): VioRenderTarget|false {}

/**
 * Switch the active draw target: same as vio_bind_render_target() with a target (same warnings), or
 * vio_unbind_render_target() with null. Does not touch the vio_push_render_target() stack.
 */
function vio_set_render_target(VioContext $context, ?VioRenderTarget $target): void {}

/**
 * Release the GPU resources of a render target immediately instead of when the object is freed.
 * The target is unusable afterwards (binding, sampling or reading it warns). Textures handed out by
 * vio_render_target_texture() must not be used after this.
 */
function vio_destroy_render_target(VioRenderTarget $target): void {}

/**
 * Push $target onto the render target stack and bind it (as vio_bind_render_target() does, same warnings).
 * The stack holds at most 8 entries; pushing a ninth warns and replaces the top. Pair with vio_pop_render_target().
 */
function vio_push_render_target(VioContext $context, VioRenderTarget $target): void {}

/**
 * Pop the top of the render target stack and bind the entry below it (the screen when the stack is
 * empty afterwards). Warns and restores the screen when the stack was already empty.
 */
function vio_pop_render_target(VioContext $context): void {}
