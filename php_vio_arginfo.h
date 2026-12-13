/* This is a generated file, edit the .stub.php file instead.
 * Stub hash: placeholder - regenerate with build/gen_stub.php */

ZEND_BEGIN_ARG_WITH_RETURN_OBJ_TYPE_MASK_EX(arginfo_vio_create, 0, 0, VioContext, MAY_BE_FALSE)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, backend, IS_STRING, 0, "\"auto\"")
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, options, IS_ARRAY, 0, "[]")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_destroy, 0, 1, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_should_close, 0, 1, _IS_BOOL, 0)
	ZEND_ARG_OBJ_TYPE_MASK(0, context, VioContext|VioWindow, 0, NULL)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_close, 0, 1, IS_VOID, 0)
	ZEND_ARG_OBJ_TYPE_MASK(0, context, VioContext|VioWindow, 0, NULL)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_poll_events, 0, 1, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_begin, 0, 1, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, options, IS_ARRAY, 0, "[]")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_end, 0, 1, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_gpu_flush, 0, 1, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_clear, 0, 1, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, r, IS_DOUBLE, 0, "0.1")
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, g, IS_DOUBLE, 0, "0.1")
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, b, IS_DOUBLE, 0, "0.1")
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, a, IS_DOUBLE, 0, "1.0")
ZEND_END_ARG_INFO()

/* ── Input functions ──────────────────────────────────────────────── */

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_key_pressed, 0, 2, _IS_BOOL, 0)
	ZEND_ARG_OBJ_TYPE_MASK(0, context, VioContext|VioWindow, 0, NULL)
	ZEND_ARG_TYPE_INFO(0, key, IS_LONG, 0)
ZEND_END_ARG_INFO()

#define arginfo_vio_key_just_pressed arginfo_vio_key_pressed
#define arginfo_vio_key_released arginfo_vio_key_pressed

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_mouse_position, 0, 1, IS_ARRAY, 0)
	ZEND_ARG_OBJ_TYPE_MASK(0, context, VioContext|VioWindow, 0, NULL)
ZEND_END_ARG_INFO()

#define arginfo_vio_mouse_delta arginfo_vio_mouse_position
#define arginfo_vio_mouse_scroll arginfo_vio_mouse_position

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_touch_count, 0, 1, IS_LONG, 0)
	ZEND_ARG_OBJ_TYPE_MASK(0, context, VioContext|VioWindow, 0, NULL)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_touch_get, 0, 2, IS_ARRAY, 1)
	ZEND_ARG_OBJ_TYPE_MASK(0, context, VioContext|VioWindow, 0, NULL)
	ZEND_ARG_TYPE_INFO(0, index, IS_LONG, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_touch_inject, 0, 3, _IS_BOOL, 0)
	ZEND_ARG_OBJ_TYPE_MASK(0, context, VioContext|VioWindow, 0, NULL)
	ZEND_ARG_TYPE_INFO(0, id, IS_LONG, 0)
	ZEND_ARG_TYPE_INFO(0, phase, IS_LONG, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, x, IS_DOUBLE, 0, "0.0")
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, y, IS_DOUBLE, 0, "0.0")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_wait_events, 0, 1, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, timeout, IS_DOUBLE, 0, "-1.0")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_OBJ_TYPE_MASK_EX(arginfo_vio_window, 0, 1, VioWindow, MAY_BE_FALSE)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, options, IS_ARRAY, 0, "[]")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_destroy_window, 0, 1, _IS_BOOL, 0)
	ZEND_ARG_OBJ_INFO(0, window, VioWindow, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_wake, 0, 0, IS_VOID, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_on_close, 0, 2, IS_VOID, 0)
	ZEND_ARG_OBJ_TYPE_MASK(0, context, VioContext|VioWindow, 0, NULL)
	ZEND_ARG_TYPE_INFO(0, callback, IS_CALLABLE, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_on_focus, 0, 2, IS_VOID, 0)
	ZEND_ARG_OBJ_TYPE_MASK(0, context, VioContext|VioWindow, 0, NULL)
	ZEND_ARG_TYPE_INFO(0, callback, IS_CALLABLE, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_on_minimize, 0, 2, IS_VOID, 0)
	ZEND_ARG_OBJ_TYPE_MASK(0, context, VioContext|VioWindow, 0, NULL)
	ZEND_ARG_TYPE_INFO(0, callback, IS_CALLABLE, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_on_scale, 0, 2, IS_VOID, 0)
	ZEND_ARG_OBJ_TYPE_MASK(0, context, VioContext|VioWindow, 0, NULL)
	ZEND_ARG_TYPE_INFO(0, callback, IS_CALLABLE, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_on_refresh, 0, 2, IS_VOID, 0)
	ZEND_ARG_OBJ_TYPE_MASK(0, context, VioContext|VioWindow, 0, NULL)
	ZEND_ARG_TYPE_INFO(0, callback, IS_CALLABLE, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_inject_window_event, 0, 2, _IS_BOOL, 0)
	ZEND_ARG_OBJ_TYPE_MASK(0, context, VioContext|VioWindow, 0, NULL)
	ZEND_ARG_TYPE_INFO(0, event, IS_LONG, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, a, IS_DOUBLE, 0, "0.0")
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, b, IS_DOUBLE, 0, "0.0")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_platform_info, 0, 0, IS_ARRAY, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_set_cursor, 0, 2, _IS_BOOL, 0)
	ZEND_ARG_OBJ_TYPE_MASK(0, context, VioContext|VioWindow, 0, NULL)
	ZEND_ARG_TYPE_INFO(0, shape, IS_LONG, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_set_cursor_image, 0, 4, _IS_BOOL, 0)
	ZEND_ARG_OBJ_TYPE_MASK(0, context, VioContext|VioWindow, 0, NULL)
	ZEND_ARG_TYPE_INFO(0, rgba, IS_STRING, 0)
	ZEND_ARG_TYPE_INFO(0, width, IS_LONG, 0)
	ZEND_ARG_TYPE_INFO(0, height, IS_LONG, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, hot_x, IS_LONG, 0, "0")
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, hot_y, IS_LONG, 0, "0")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_set_window_icon, 0, 2, _IS_BOOL, 0)
	ZEND_ARG_OBJ_TYPE_MASK(0, context, VioContext|VioWindow, 0, NULL)
	ZEND_ARG_TYPE_INFO(0, images, IS_ARRAY, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_set_window_size_limits, 0, 3, _IS_BOOL, 0)
	ZEND_ARG_OBJ_TYPE_MASK(0, context, VioContext|VioWindow, 0, NULL)
	ZEND_ARG_TYPE_INFO(0, min_width, IS_LONG, 0)
	ZEND_ARG_TYPE_INFO(0, min_height, IS_LONG, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, max_width, IS_LONG, 0, "-1")
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, max_height, IS_LONG, 0, "-1")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_set_window_aspect_ratio, 0, 3, _IS_BOOL, 0)
	ZEND_ARG_OBJ_TYPE_MASK(0, context, VioContext|VioWindow, 0, NULL)
	ZEND_ARG_TYPE_INFO(0, numerator, IS_LONG, 0)
	ZEND_ARG_TYPE_INFO(0, denominator, IS_LONG, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_set_window_floating, 0, 2, _IS_BOOL, 0)
	ZEND_ARG_OBJ_TYPE_MASK(0, context, VioContext|VioWindow, 0, NULL)
	ZEND_ARG_TYPE_INFO(0, floating, _IS_BOOL, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_set_window_opacity, 0, 2, _IS_BOOL, 0)
	ZEND_ARG_OBJ_TYPE_MASK(0, context, VioContext|VioWindow, 0, NULL)
	ZEND_ARG_TYPE_INFO(0, opacity, IS_DOUBLE, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_open_url, 0, 1, _IS_BOOL, 0)
	ZEND_ARG_TYPE_INFO(0, url, IS_STRING, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_reveal_file, 0, 1, _IS_BOOL, 0)
	ZEND_ARG_TYPE_INFO(0, path, IS_STRING, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_on_drop, 0, 2, IS_VOID, 0)
	ZEND_ARG_OBJ_TYPE_MASK(0, context, VioContext|VioWindow, 0, NULL)
	ZEND_ARG_TYPE_INFO(0, callback, IS_CALLABLE, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_inject_drop, 0, 2, IS_VOID, 0)
	ZEND_ARG_OBJ_TYPE_MASK(0, context, VioContext|VioWindow, 0, NULL)
	ZEND_ARG_TYPE_INFO(0, paths, IS_ARRAY, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, x, IS_DOUBLE, 0, "0.0")
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, y, IS_DOUBLE, 0, "0.0")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_MASK_EX(arginfo_vio_file_dialog, 0, 1, MAY_BE_ARRAY|MAY_BE_FALSE|MAY_BE_NULL)
	ZEND_ARG_OBJ_TYPE_MASK(0, context, VioContext|VioWindow, 0, NULL)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, options, IS_ARRAY, 0, "[]")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_MASK_EX(arginfo_vio_message_box, 0, 3, MAY_BE_LONG|MAY_BE_FALSE)
	ZEND_ARG_OBJ_TYPE_MASK(0, context, VioContext|VioWindow, 0, NULL)
	ZEND_ARG_TYPE_INFO(0, title, IS_STRING, 0)
	ZEND_ARG_TYPE_INFO(0, message, IS_STRING, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, options, IS_ARRAY, 0, "[]")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_menu_bar, 0, 3, _IS_BOOL, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO(0, menus, IS_ARRAY, 0)
	ZEND_ARG_TYPE_INFO(0, on_select, IS_CALLABLE, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_inject_menu, 0, 2, _IS_BOOL, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO(0, id, IS_STRING, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_MASK_EX(arginfo_vio_popup_menu, 0, 4, MAY_BE_STRING|MAY_BE_FALSE|MAY_BE_NULL)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO(0, items, IS_ARRAY, 0)
	ZEND_ARG_TYPE_INFO(0, x, IS_DOUBLE, 0)
	ZEND_ARG_TYPE_INFO(0, y, IS_DOUBLE, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_notify, 0, 1, _IS_BOOL, 0)
	ZEND_ARG_TYPE_INFO(0, title, IS_STRING, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, body, IS_STRING, 0, "\"\"")
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, options, IS_ARRAY, 0, "[]")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_set_progress, 0, 2, _IS_BOOL, 0)
	ZEND_ARG_OBJ_TYPE_MASK(0, context, VioContext|VioWindow, 0, NULL)
	ZEND_ARG_TYPE_INFO(0, progress, IS_DOUBLE, 1)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, state, IS_STRING, 0, "\"normal\"")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_tray, 0, 1, _IS_BOOL, 0)
	ZEND_ARG_TYPE_INFO(0, options, IS_ARRAY, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_tray_remove, 0, 0, _IS_BOOL, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_a11y_update, 0, 2, _IS_BOOL, 0)
	ZEND_ARG_OBJ_TYPE_MASK(0, context, VioContext|VioWindow, 0, NULL)
	ZEND_ARG_TYPE_INFO(0, update, IS_ARRAY, 0)
ZEND_END_ARG_INFO()

#define arginfo_vio_on_a11y_action arginfo_vio_on_preedit

ZEND_BEGIN_ARG_WITH_RETURN_OBJ_TYPE_MASK_EX(arginfo_vio_webview, 0, 1, VioWebview, MAY_BE_FALSE)
	ZEND_ARG_OBJ_TYPE_MASK(0, window, VioContext|VioWindow, 0, NULL)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, options, IS_ARRAY, 0, "[]")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_webview_navigate, 0, 2, _IS_BOOL, 0)
	ZEND_ARG_OBJ_INFO(0, webview, VioWebview, 0)
	ZEND_ARG_TYPE_INFO(0, url, IS_STRING, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_webview_eval, 0, 2, _IS_BOOL, 0)
	ZEND_ARG_OBJ_INFO(0, webview, VioWebview, 0)
	ZEND_ARG_TYPE_INFO(0, js, IS_STRING, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_webview_respond, 0, 3, _IS_BOOL, 0)
	ZEND_ARG_OBJ_INFO(0, webview, VioWebview, 0)
	ZEND_ARG_TYPE_INFO(0, id, IS_LONG, 0)
	ZEND_ARG_TYPE_MASK(0, response, MAY_BE_ARRAY|MAY_BE_STRING, NULL)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_webview_bounds, 0, 2, _IS_BOOL, 0)
	ZEND_ARG_OBJ_INFO(0, webview, VioWebview, 0)
	ZEND_ARG_TYPE_INFO(0, bounds, IS_ARRAY, 1)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_webview_on_message, 0, 2, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, webview, VioWebview, 0)
	ZEND_ARG_TYPE_INFO(0, callback, IS_CALLABLE, 1)
ZEND_END_ARG_INFO()

#define arginfo_vio_webview_on_event arginfo_vio_webview_on_message

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_webview_destroy, 0, 1, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, webview, VioWebview, 0)
ZEND_END_ARG_INFO()


ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_on_preedit, 0, 2, IS_VOID, 0)
	ZEND_ARG_OBJ_TYPE_MASK(0, context, VioContext|VioWindow, 0, NULL)
	ZEND_ARG_TYPE_INFO(0, callback, IS_CALLABLE, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_inject_preedit, 0, 2, IS_VOID, 0)
	ZEND_ARG_OBJ_TYPE_MASK(0, context, VioContext|VioWindow, 0, NULL)
	ZEND_ARG_TYPE_INFO(0, text, IS_STRING, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, start, IS_LONG, 0, "-1")
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, end, IS_LONG, 0, "-1")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_ime_rect, 0, 5, _IS_BOOL, 0)
	ZEND_ARG_OBJ_TYPE_MASK(0, context, VioContext|VioWindow, 0, NULL)
	ZEND_ARG_TYPE_INFO(0, x, IS_LONG, 0)
	ZEND_ARG_TYPE_INFO(0, y, IS_LONG, 0)
	ZEND_ARG_TYPE_INFO(0, width, IS_LONG, 0)
	ZEND_ARG_TYPE_INFO(0, height, IS_LONG, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_ime_enable, 0, 2, _IS_BOOL, 0)
	ZEND_ARG_OBJ_TYPE_MASK(0, context, VioContext|VioWindow, 0, NULL)
	ZEND_ARG_TYPE_INFO(0, enabled, _IS_BOOL, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_set_cursor_mode, 0, 2, IS_VOID, 0)
	ZEND_ARG_OBJ_TYPE_MASK(0, context, VioContext|VioWindow, 0, NULL)
	ZEND_ARG_TYPE_INFO(0, mode, IS_LONG, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_mouse_button, 0, 2, _IS_BOOL, 0)
	ZEND_ARG_OBJ_TYPE_MASK(0, context, VioContext|VioWindow, 0, NULL)
	ZEND_ARG_TYPE_INFO(0, button, IS_LONG, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_on_key, 0, 2, IS_VOID, 0)
	ZEND_ARG_OBJ_TYPE_MASK(0, context, VioContext|VioWindow, 0, NULL)
	ZEND_ARG_TYPE_INFO(0, callback, IS_CALLABLE, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_on_resize, 0, 2, IS_VOID, 0)
	ZEND_ARG_OBJ_TYPE_MASK(0, context, VioContext|VioWindow, 0, NULL)
	ZEND_ARG_TYPE_INFO(0, callback, IS_CALLABLE, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_on_char, 0, 2, IS_VOID, 0)
	ZEND_ARG_OBJ_TYPE_MASK(0, context, VioContext|VioWindow, 0, NULL)
	ZEND_ARG_TYPE_INFO(0, callback, IS_CALLABLE, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_chars_typed, 0, 1, IS_STRING, 0)
	ZEND_ARG_OBJ_TYPE_MASK(0, context, VioContext|VioWindow, 0, NULL)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_ime_backspaces, 0, 1, IS_LONG, 0)
	ZEND_ARG_OBJ_TYPE_MASK(0, context, VioContext|VioWindow, 0, NULL)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_clipboard_get, 0, 0, IS_STRING, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_clipboard_set, 0, 1, _IS_BOOL, 0)
	ZEND_ARG_TYPE_INFO(0, text, IS_STRING, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_key_name, 0, 1, IS_STRING, 1)
	ZEND_ARG_TYPE_INFO(0, key, IS_LONG, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_keyboard_show, 0, 1, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_keyboard_hide, 0, 1, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_toggle_fullscreen, 0, 1, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_set_title, 0, 2, IS_VOID, 0)
	ZEND_ARG_OBJ_TYPE_MASK(0, context, VioContext|VioWindow, 0, NULL)
	ZEND_ARG_TYPE_INFO(0, title, IS_STRING, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_set_borderless, 0, 1, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_set_windowed, 0, 1, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_set_fullscreen, 0, 1, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, monitor, IS_LONG, 0, "-1")
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, width, IS_LONG, 0, "0")
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, height, IS_LONG, 0, "0")
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, refresh, IS_LONG, 0, "0")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_get_auto_iconify, 0, 1, _IS_BOOL, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_window_size, 0, 1, IS_ARRAY, 0)
	ZEND_ARG_OBJ_TYPE_MASK(0, context, VioContext|VioWindow, 0, NULL)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_native_window_handle, 0, 1, IS_LONG, 0)
	ZEND_ARG_OBJ_TYPE_MASK(0, context, VioContext|VioWindow, 0, NULL)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_framebuffer_size, 0, 1, IS_ARRAY, 0)
	ZEND_ARG_OBJ_TYPE_MASK(0, context, VioContext|VioWindow, 0, NULL)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_content_scale, 0, 1, IS_ARRAY, 0)
	ZEND_ARG_OBJ_TYPE_MASK(0, context, VioContext|VioWindow, 0, NULL)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_monitor_info, 0, 1, IS_ARRAY, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_monitors, 0, 1, IS_ARRAY, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_video_modes, 0, 1, IS_ARRAY, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, monitor, IS_LONG, 0, "-1")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_pixel_ratio, 0, 1, IS_DOUBLE, 0)
	ZEND_ARG_OBJ_TYPE_MASK(0, context, VioContext|VioWindow, 0, NULL)
ZEND_END_ARG_INFO()

/* ── Mesh/Draw functions ──────────────────────────────────────────── */

ZEND_BEGIN_ARG_WITH_RETURN_OBJ_TYPE_MASK_EX(arginfo_vio_mesh, 0, 2, VioMesh, MAY_BE_FALSE)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO(0, config, IS_ARRAY, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_draw, 0, 2, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_OBJ_INFO(0, mesh, VioMesh, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_mesh_index_bytes, 0, 1, IS_LONG, 0)
	ZEND_ARG_OBJ_INFO(0, mesh, VioMesh, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_gpu_frame_time, 0, 1, IS_DOUBLE, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_gpu_timestamp, 0, 2, _IS_BOOL, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO(0, name, IS_STRING, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_MASK_EX(arginfo_vio_gpu_timings, 0, 1, MAY_BE_ARRAY|MAY_BE_FALSE)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_shader_cache_stats, 0, 0, IS_ARRAY, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_swapchain_info, 0, 1, IS_ARRAY, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_texture_release_index, 0, 2, _IS_BOOL, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_OBJ_TYPE_MASK(0, texture, VioTexture|VioCubemap, 0, NULL)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_MASK_EX(arginfo_vio_texture_index, 0, 2, MAY_BE_LONG|MAY_BE_FALSE)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_OBJ_TYPE_MASK(0, texture, VioTexture|VioCubemap, 0, NULL)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_sampler_feedback_bind, 0, 2, _IS_BOOL, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_OBJ_INFO(0, texture, VioTexture, 1)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_MASK_EX(arginfo_vio_sampler_feedback_read, 0, 2, MAY_BE_ARRAY|MAY_BE_FALSE)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_OBJ_INFO(0, texture, VioTexture, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_sampler_feedback_clear, 0, 2, _IS_BOOL, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_OBJ_INFO(0, texture, VioTexture, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_MASK_EX(arginfo_vio_backend_info, 0, 1, MAY_BE_ARRAY|MAY_BE_FALSE)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_MASK_EX(arginfo_vio_font_info, 0, 1, MAY_BE_ARRAY|MAY_BE_FALSE)
	ZEND_ARG_OBJ_INFO(0, font, VioFont, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_MASK_EX(arginfo_vio_rank_backends, 0, 0, MAY_BE_ARRAY|MAY_BE_FALSE)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, options, IS_ARRAY, 0, "[]")
ZEND_END_ARG_INFO()

#define arginfo_vio_benchmark_backends arginfo_vio_rank_backends

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_adapters, 0, 0, IS_ARRAY, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, backend, IS_STRING, 1, "null")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_set_shading_rate_image, 0, 2, _IS_BOOL, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO(0, rates, IS_STRING, 1)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, tilesX, IS_LONG, 0, "0")
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, tilesY, IS_LONG, 0, "0")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_shading_rate_tile_size, 0, 1, IS_LONG, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_cooperative_matrix_shapes, 0, 1, IS_ARRAY, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_OBJ_TYPE_MASK_EX(arginfo_vio_acceleration_structure, 0, 2, VioAccelerationStructure, MAY_BE_FALSE)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO(0, instances, IS_ARRAY, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_MASK_EX(arginfo_vio_acceleration_structure_update, 0, 3, MAY_BE_STRING|MAY_BE_FALSE)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_OBJ_INFO(0, accelerationStructure, VioAccelerationStructure, 0)
	ZEND_ARG_TYPE_INFO(0, instances, IS_ARRAY, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_bind_acceleration_structure, 0, 3, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_OBJ_INFO(0, accelerationStructure, VioAccelerationStructure, 0)
	ZEND_ARG_TYPE_INFO(0, binding, IS_LONG, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_draw_mesh_tasks, 0, 2, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO(0, x, IS_LONG, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, y, IS_LONG, 0, "1")
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, z, IS_LONG, 0, "1")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_draw_mesh_tasks_indirect, 0, 2, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_OBJ_INFO(0, args, VioBuffer, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, maxDraws, IS_LONG, 0, "1")
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, offset, IS_LONG, 0, "0")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_OBJ_TYPE_MASK_EX(arginfo_vio_rt_pipeline, 0, 2, VioRtPipeline, MAY_BE_FALSE)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO(0, desc, IS_ARRAY, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_OBJ_TYPE_MASK_EX(arginfo_vio_work_graph, 0, 2, VioWorkGraph, MAY_BE_FALSE)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO(0, desc, IS_ARRAY, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_rt_bind_buffer, 0, 4, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_OBJ_INFO(0, pipeline, VioRtPipeline, 0)
	ZEND_ARG_OBJ_INFO(0, buffer, VioBuffer, 0)
	ZEND_ARG_TYPE_INFO(0, binding, IS_LONG, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_rt_bind_texture, 0, 4, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_OBJ_INFO(0, pipeline, VioRtPipeline, 0)
	ZEND_ARG_OBJ_INFO(0, texture, VioTexture, 0)
	ZEND_ARG_TYPE_INFO(0, binding, IS_LONG, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_trace_rays, 0, 4, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_OBJ_INFO(0, pipeline, VioRtPipeline, 0)
	ZEND_ARG_TYPE_INFO(0, width, IS_LONG, 0)
	ZEND_ARG_TYPE_INFO(0, height, IS_LONG, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, depth, IS_LONG, 0, "1")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_work_graph_bind_buffer, 0, 4, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_OBJ_INFO(0, graph, VioWorkGraph, 0)
	ZEND_ARG_OBJ_INFO(0, buffer, VioBuffer, 0)
	ZEND_ARG_TYPE_INFO(0, slot, IS_LONG, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_dispatch_graph, 0, 4, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_OBJ_INFO(0, graph, VioWorkGraph, 0)
	ZEND_ARG_TYPE_INFO(0, records, IS_STRING, 0)
	ZEND_ARG_TYPE_INFO(0, count, IS_LONG, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_set_shading_rate, 0, 2, _IS_BOOL, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO(0, rate, IS_LONG, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_draw_indirect, 0, 3, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_OBJ_INFO(0, mesh, VioMesh, 0)
	ZEND_ARG_OBJ_INFO(0, args, VioBuffer, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, maxDraws, IS_LONG, 0, "1")
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, offset, IS_LONG, 0, "0")
ZEND_END_ARG_INFO()

/* ── Shader/Pipeline functions ────────────────────────────────────── */

ZEND_BEGIN_ARG_WITH_RETURN_OBJ_TYPE_MASK_EX(arginfo_vio_shader, 0, 2, VioShader, MAY_BE_FALSE)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO(0, config, IS_ARRAY, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_OBJ_TYPE_MASK_EX(arginfo_vio_pipeline, 0, 2, VioPipeline, MAY_BE_FALSE)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO(0, config, IS_ARRAY, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_bind_pipeline, 0, 2, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_OBJ_INFO(0, pipeline, VioPipeline, 0)
ZEND_END_ARG_INFO()

/* ── Texture functions ───────────────────────────────────────────── */

ZEND_BEGIN_ARG_WITH_RETURN_OBJ_TYPE_MASK_EX(arginfo_vio_texture, 0, 2, VioTexture, MAY_BE_FALSE)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO(0, config, IS_ARRAY, 0)
ZEND_END_ARG_INFO()

#define arginfo_vio_texture_3d arginfo_vio_texture

ZEND_BEGIN_ARG_WITH_RETURN_OBJ_TYPE_MASK_EX(arginfo_vio_texture_ktx2, 0, 2, VioTexture|VioCubemap, MAY_BE_FALSE)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO(0, bytes, IS_STRING, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, options, IS_ARRAY, 1, "null")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_bind_texture, 0, 2, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_OBJ_INFO(0, texture, VioTexture, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, slot, IS_LONG, 0, "0")
ZEND_END_ARG_INFO()

/* ── Buffer functions ────────────────────────────────────────────── */

ZEND_BEGIN_ARG_WITH_RETURN_OBJ_TYPE_MASK_EX(arginfo_vio_uniform_buffer, 0, 2, VioBuffer, MAY_BE_FALSE)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO(0, config, IS_ARRAY, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_update_buffer, 0, 2, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, buffer, VioBuffer, 0)
	ZEND_ARG_TYPE_INFO(0, data, IS_STRING, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, offset, IS_LONG, 0, "0")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_bind_buffer, 0, 2, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_OBJ_INFO(0, buffer, VioBuffer, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, binding, IS_LONG, 0, "-1")
ZEND_END_ARG_INFO()

/* ── GPU compute functions ───────────────────────────────────────── */

ZEND_BEGIN_ARG_WITH_RETURN_OBJ_TYPE_MASK_EX(arginfo_vio_compute_pipeline, 0, 2, VioComputePipeline, MAY_BE_FALSE)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO(0, config, IS_ARRAY, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_OBJ_TYPE_MASK_EX(arginfo_vio_storage_buffer, 0, 2, VioBuffer, MAY_BE_FALSE)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO(0, config, IS_ARRAY, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_compute_bind_buffer, 0, 5, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_OBJ_INFO(0, pipeline, VioComputePipeline, 0)
	ZEND_ARG_OBJ_INFO(0, buffer, VioBuffer, 0)
	ZEND_ARG_TYPE_INFO(0, slot, IS_LONG, 0)
	ZEND_ARG_TYPE_INFO(0, access, IS_LONG, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_compute_bind_image, 0, 5, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_OBJ_INFO(0, pipeline, VioComputePipeline, 0)
	ZEND_ARG_OBJ_INFO(0, texture, VioTexture, 0)
	ZEND_ARG_TYPE_INFO(0, slot, IS_LONG, 0)
	ZEND_ARG_TYPE_INFO(0, access, IS_LONG, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_compute_set_uniforms, 0, 3, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_OBJ_INFO(0, pipeline, VioComputePipeline, 0)
	ZEND_ARG_TYPE_INFO(0, data, IS_STRING, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_compute_dispatch, 0, 5, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_OBJ_INFO(0, pipeline, VioComputePipeline, 0)
	ZEND_ARG_TYPE_INFO(0, gx, IS_LONG, 0)
	ZEND_ARG_TYPE_INFO(0, gy, IS_LONG, 0)
	ZEND_ARG_TYPE_INFO(0, gz, IS_LONG, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, options, IS_ARRAY, 1, "null")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_compute_wait, 0, 1, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_MASK_EX(arginfo_vio_storage_buffer_read, 0, 2, MAY_BE_STRING|MAY_BE_FALSE)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_OBJ_INFO(0, buffer, VioBuffer, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_bind_fragment_storage_buffer, 0, 3, _IS_BOOL, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_OBJ_INFO(0, buffer, VioBuffer, 1)
	ZEND_ARG_TYPE_INFO(0, binding, IS_LONG, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_bind_storage_buffer, 0, 4, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_OBJ_INFO(0, buffer, VioBuffer, 0)
	ZEND_ARG_TYPE_INFO(0, binding, IS_LONG, 0)
	ZEND_ARG_TYPE_INFO(0, access, IS_LONG, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_draw_instanced_from_buffer, 0, 3, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_OBJ_INFO(0, mesh, VioMesh, 0)
	ZEND_ARG_TYPE_INFO(0, instanceCount, IS_LONG, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_set_uniform, 0, 3, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO(0, name, IS_STRING, 0)
	ZEND_ARG_INFO(0, value)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_set_uniforms, 0, 2, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO(0, uniforms, IS_ARRAY, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_submit_batch, 0, 2, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO(0, draws, IS_ARRAY, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_OBJ_TYPE_MASK_EX(arginfo_vio_uniform_set, 0, 2, VioUniformSet, MAY_BE_FALSE)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO(0, uniforms, IS_ARRAY, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_submit_packed, 0, 3, IS_LONG, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO(0, list, IS_STRING, 0)
	ZEND_ARG_TYPE_INFO(0, tables, IS_ARRAY, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_OBJ_TYPE_MASK_EX(arginfo_vio_instance_buffer, 0, 2, VioInstanceBuffer, MAY_BE_FALSE)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO(0, data, IS_STRING, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, capacity, IS_LONG, 0, "0")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_instance_buffer_update, 0, 2, _IS_BOOL, 0)
	ZEND_ARG_OBJ_INFO(0, buffer, VioInstanceBuffer, 0)
	ZEND_ARG_TYPE_INFO(0, data, IS_STRING, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, offset, IS_LONG, 0, "0")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_instance_buffer_info, 0, 1, IS_ARRAY, 0)
	ZEND_ARG_OBJ_INFO(0, buffer, VioInstanceBuffer, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_draw_instanced_buffer, 0, 4, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_OBJ_INFO(0, mesh, VioMesh, 0)
	ZEND_ARG_OBJ_INFO(0, buffer, VioInstanceBuffer, 0)
	ZEND_ARG_TYPE_INFO(0, instanceCount, IS_LONG, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, firstInstance, IS_LONG, 0, "0")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_OBJ_TYPE_MASK_EX(arginfo_vio_bundle, 0, 2, VioBundle, MAY_BE_FALSE)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO(0, records, IS_ARRAY, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_draw_bundle, 0, 2, _IS_BOOL, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_OBJ_INFO(0, bundle, VioBundle, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_bundle_info, 0, 1, IS_ARRAY, 0)
	ZEND_ARG_OBJ_INFO(0, bundle, VioBundle, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_upscale, 0, 3, _IS_BOOL, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_OBJ_TYPE_MASK(0, source, VioRenderTarget|VioTexture, 0, NULL)
	ZEND_ARG_OBJ_INFO(0, target, VioRenderTarget, 1)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, options, IS_ARRAY, 1, "[]")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_opacity_micromap_bake, 0, 1, IS_ARRAY, 0)
	ZEND_ARG_TYPE_INFO(0, options, IS_ARRAY, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_upscale_jitter, 0, 1, IS_ARRAY, 0)
	ZEND_ARG_TYPE_INFO(0, frame, IS_LONG, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, phases, IS_LONG, 0, "8")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_upscale_info, 0, 1, IS_ARRAY, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_upscaler_supported, 0, 1, _IS_BOOL, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, provider, IS_LONG, 0, "VIO_UPSCALER_FSR3")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_upscaler_prepare, 0, 2, _IS_BOOL, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO(0, provider, IS_LONG, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_upscaler_info, 0, 1, IS_ARRAY, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_OBJ_TYPE_MASK(0, which, VioUpscaler, MAY_BE_LONG, "VIO_UPSCALER_FSR3")
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, probe, _IS_BOOL, 0, "true")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_OBJ_TYPE_MASK_EX(arginfo_vio_upscaler_create, 0, 2, VioUpscaler, MAY_BE_FALSE)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO(0, options, IS_ARRAY, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_upscaler_dispatch, 0, 3, _IS_BOOL, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_OBJ_INFO(0, upscaler, VioUpscaler, 0)
	ZEND_ARG_TYPE_INFO(0, inputs, IS_ARRAY, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_upscaler_destroy, 0, 1, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, upscaler, VioUpscaler, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_MASK_EX(arginfo_vio_upscaler_render_size, 0, 5, MAY_BE_ARRAY|MAY_BE_FALSE)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO(0, provider, IS_LONG, 0)
	ZEND_ARG_TYPE_INFO(0, quality, IS_LONG, 0)
	ZEND_ARG_TYPE_INFO(0, display_width, IS_LONG, 0)
	ZEND_ARG_TYPE_INFO(0, display_height, IS_LONG, 0)
ZEND_END_ARG_INFO()
/* ── 2D API functions ────────────────────────────────────────────── */

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_rect, 0, 5, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO(0, x, IS_DOUBLE, 0)
	ZEND_ARG_TYPE_INFO(0, y, IS_DOUBLE, 0)
	ZEND_ARG_TYPE_INFO(0, width, IS_DOUBLE, 0)
	ZEND_ARG_TYPE_INFO(0, height, IS_DOUBLE, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, options, IS_ARRAY, 1, "null")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_circle, 0, 4, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO(0, cx, IS_DOUBLE, 0)
	ZEND_ARG_TYPE_INFO(0, cy, IS_DOUBLE, 0)
	ZEND_ARG_TYPE_INFO(0, radius, IS_DOUBLE, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, options, IS_ARRAY, 1, "null")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_line, 0, 5, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO(0, x1, IS_DOUBLE, 0)
	ZEND_ARG_TYPE_INFO(0, y1, IS_DOUBLE, 0)
	ZEND_ARG_TYPE_INFO(0, x2, IS_DOUBLE, 0)
	ZEND_ARG_TYPE_INFO(0, y2, IS_DOUBLE, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, options, IS_ARRAY, 1, "null")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_sprite, 0, 2, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_OBJ_INFO(0, texture, VioTexture, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, options, IS_ARRAY, 1, "null")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_OBJ_TYPE_MASK_EX(arginfo_vio_font, 0, 2, VioFont, MAY_BE_FALSE)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO(0, path, IS_STRING, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, size, IS_DOUBLE, 0, "24.0")
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, scale, IS_DOUBLE, 0, "1.0")
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, options, IS_ARRAY, 1, "null")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_text, 0, 5, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_OBJ_INFO(0, font, VioFont, 0)
	ZEND_ARG_TYPE_INFO(0, text, IS_STRING, 0)
	ZEND_ARG_TYPE_INFO(0, x, IS_DOUBLE, 0)
	ZEND_ARG_TYPE_INFO(0, y, IS_DOUBLE, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, options, IS_ARRAY, 1, "null")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_rounded_rect, 0, 6, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO(0, x, IS_DOUBLE, 0)
	ZEND_ARG_TYPE_INFO(0, y, IS_DOUBLE, 0)
	ZEND_ARG_TYPE_INFO(0, width, IS_DOUBLE, 0)
	ZEND_ARG_TYPE_INFO(0, height, IS_DOUBLE, 0)
	ZEND_ARG_TYPE_INFO(0, radius, IS_DOUBLE, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, options, IS_ARRAY, 1, "null")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_MASK_EX(arginfo_vio_text_measure, 0, 2, MAY_BE_ARRAY|MAY_BE_FALSE)
	ZEND_ARG_OBJ_INFO(0, font, VioFont, 0)
	ZEND_ARG_TYPE_INFO(0, text, IS_STRING, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, options, IS_ARRAY, 1, "null")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_font_has_glyph, 0, 2, _IS_BOOL, 0)
	ZEND_ARG_OBJ_INFO(0, font, VioFont, 0)
	ZEND_ARG_TYPE_INFO(0, codepoint, IS_LONG, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_OBJ_TYPE_MASK_EX(arginfo_vio_font_face, 0, 1, VioFontFace, MAY_BE_FALSE)
	ZEND_ARG_TYPE_INFO(0, path, IS_STRING, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_font_face_has_glyph, 0, 2, _IS_BOOL, 0)
	ZEND_ARG_OBJ_INFO(0, face, VioFontFace, 0)
	ZEND_ARG_TYPE_INFO(0, codepoint, IS_LONG, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_MASK_EX(arginfo_vio_text_bitmap, 0, 3, MAY_BE_ARRAY|MAY_BE_FALSE)
	ZEND_ARG_OBJ_TYPE_MASK(0, faces, VioFontFace, MAY_BE_ARRAY, NULL)
	ZEND_ARG_TYPE_INFO(0, text, IS_STRING, 0)
	ZEND_ARG_TYPE_INFO(0, size, IS_DOUBLE, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, options, IS_ARRAY, 1, "null")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_push_transform, 0, 7, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO(0, a, IS_DOUBLE, 0)
	ZEND_ARG_TYPE_INFO(0, b, IS_DOUBLE, 0)
	ZEND_ARG_TYPE_INFO(0, c, IS_DOUBLE, 0)
	ZEND_ARG_TYPE_INFO(0, d, IS_DOUBLE, 0)
	ZEND_ARG_TYPE_INFO(0, e, IS_DOUBLE, 0)
	ZEND_ARG_TYPE_INFO(0, f, IS_DOUBLE, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_pop_transform, 0, 1, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_push_scissor, 0, 5, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO(0, x, IS_DOUBLE, 0)
	ZEND_ARG_TYPE_INFO(0, y, IS_DOUBLE, 0)
	ZEND_ARG_TYPE_INFO(0, w, IS_DOUBLE, 0)
	ZEND_ARG_TYPE_INFO(0, h, IS_DOUBLE, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_pop_scissor, 0, 1, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_draw_2d, 0, 1, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
ZEND_END_ARG_INFO()

/* ── Shader reflection ──────────────────────────────────────────── */

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_MASK_EX(arginfo_vio_shader_reflect, 0, 1, MAY_BE_ARRAY|MAY_BE_FALSE)
	ZEND_ARG_OBJ_INFO(0, shader, VioShader, 0)
ZEND_END_ARG_INFO()

/* ── Audio functions ─────────────────────────────────────────────── */

ZEND_BEGIN_ARG_WITH_RETURN_OBJ_TYPE_MASK_EX(arginfo_vio_audio_load, 0, 1, VioSound, MAY_BE_FALSE)
	ZEND_ARG_TYPE_INFO(0, path, IS_STRING, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_audio_play, 0, 1, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, sound, VioSound, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, options, IS_ARRAY, 1, "null")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_audio_stop, 0, 1, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, sound, VioSound, 0)
ZEND_END_ARG_INFO()

#define arginfo_vio_audio_pause arginfo_vio_audio_stop
#define arginfo_vio_audio_resume arginfo_vio_audio_stop

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_audio_volume, 0, 2, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, sound, VioSound, 0)
	ZEND_ARG_TYPE_INFO(0, volume, IS_DOUBLE, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_audio_playing, 0, 1, _IS_BOOL, 0)
	ZEND_ARG_OBJ_INFO(0, sound, VioSound, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_audio_position, 0, 4, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, sound, VioSound, 0)
	ZEND_ARG_TYPE_INFO(0, x, IS_DOUBLE, 0)
	ZEND_ARG_TYPE_INFO(0, y, IS_DOUBLE, 0)
	ZEND_ARG_TYPE_INFO(0, z, IS_DOUBLE, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_audio_listener, 0, 6, IS_VOID, 0)
	ZEND_ARG_TYPE_INFO(0, x, IS_DOUBLE, 0)
	ZEND_ARG_TYPE_INFO(0, y, IS_DOUBLE, 0)
	ZEND_ARG_TYPE_INFO(0, z, IS_DOUBLE, 0)
	ZEND_ARG_TYPE_INFO(0, forward_x, IS_DOUBLE, 0)
	ZEND_ARG_TYPE_INFO(0, forward_y, IS_DOUBLE, 0)
	ZEND_ARG_TYPE_INFO(0, forward_z, IS_DOUBLE, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, up_x, IS_DOUBLE, 1, "null")
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, up_y, IS_DOUBLE, 1, "null")
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, up_z, IS_DOUBLE, 1, "null")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_audio_pitch, 0, 2, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, sound, VioSound, 0)
	ZEND_ARG_TYPE_INFO(0, pitch, IS_DOUBLE, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_audio_pan, 0, 2, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, sound, VioSound, 0)
	ZEND_ARG_TYPE_INFO(0, pan, IS_DOUBLE, 0)
ZEND_END_ARG_INFO()

#define arginfo_vio_audio_velocity arginfo_vio_audio_position
#define arginfo_vio_audio_direction arginfo_vio_audio_position

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_audio_doppler, 0, 2, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, sound, VioSound, 0)
	ZEND_ARG_TYPE_INFO(0, factor, IS_DOUBLE, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_audio_attenuation, 0, 2, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, sound, VioSound, 0)
	ZEND_ARG_TYPE_INFO(0, model, IS_STRING, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, min_distance, IS_DOUBLE, 1, "null")
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, max_distance, IS_DOUBLE, 1, "null")
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, rolloff, IS_DOUBLE, 1, "null")
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, min_gain, IS_DOUBLE, 1, "null")
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, max_gain, IS_DOUBLE, 1, "null")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_audio_spatial, 0, 2, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, sound, VioSound, 0)
	ZEND_ARG_TYPE_INFO(0, enabled, _IS_BOOL, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, relative, _IS_BOOL, 1, "null")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_audio_cone, 0, 4, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, sound, VioSound, 0)
	ZEND_ARG_TYPE_INFO(0, inner_angle, IS_DOUBLE, 0)
	ZEND_ARG_TYPE_INFO(0, outer_angle, IS_DOUBLE, 0)
	ZEND_ARG_TYPE_INFO(0, outer_gain, IS_DOUBLE, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_audio_state, 0, 1, IS_ARRAY, 0)
	ZEND_ARG_OBJ_INFO(0, sound, VioSound, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_audio_listener_velocity, 0, 3, IS_VOID, 0)
	ZEND_ARG_TYPE_INFO(0, x, IS_DOUBLE, 0)
	ZEND_ARG_TYPE_INFO(0, y, IS_DOUBLE, 0)
	ZEND_ARG_TYPE_INFO(0, z, IS_DOUBLE, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_audio_speed_of_sound, 0, 1, IS_VOID, 0)
	ZEND_ARG_TYPE_INFO(0, speed, IS_DOUBLE, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_MASK_EX(arginfo_vio_audio_listener_state, 0, 0, MAY_BE_ARRAY|MAY_BE_FALSE)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_MASK_EX(arginfo_vio_audio_render, 0, 1, MAY_BE_STRING|MAY_BE_FALSE)
	ZEND_ARG_TYPE_INFO(0, frames, IS_LONG, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_audio_init, 0, 0, _IS_BOOL, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, options, IS_ARRAY, 0, "[]")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_MASK_EX(arginfo_vio_audio_backend, 0, 0, MAY_BE_STRING|MAY_BE_FALSE)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_audio_backends, 0, 0, IS_ARRAY, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_OBJ_TYPE_MASK_EX(arginfo_vio_audio_load_data, 0, 1, VioSound, MAY_BE_FALSE)
	ZEND_ARG_TYPE_INFO(0, data, IS_STRING, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_audio_formats, 0, 0, IS_ARRAY, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_MASK_EX(arginfo_vio_audio_info, 0, 1, MAY_BE_ARRAY|MAY_BE_FALSE)
	ZEND_ARG_TYPE_INFO(0, source, IS_STRING, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, options, IS_ARRAY, 0, "[]")
ZEND_END_ARG_INFO()

#define arginfo_vio_audio_decode arginfo_vio_audio_info

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_MASK_EX(arginfo_vio_audio_encode, 0, 3, MAY_BE_STRING|MAY_BE_FALSE)
	ZEND_ARG_TYPE_INFO(0, pcm, IS_STRING, 0)
	ZEND_ARG_TYPE_INFO(0, sampleRate, IS_LONG, 0)
	ZEND_ARG_TYPE_INFO(0, channels, IS_LONG, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, codec, IS_STRING, 0, "\"opus\"")
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, options, IS_ARRAY, 0, "[]")
ZEND_END_ARG_INFO()

/* ── Input injection functions ────────────────────────────────────── */

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_inject_key, 0, 3, IS_VOID, 0)
	ZEND_ARG_OBJ_TYPE_MASK(0, context, VioContext|VioWindow, 0, NULL)
	ZEND_ARG_TYPE_INFO(0, key, IS_LONG, 0)
	ZEND_ARG_TYPE_INFO(0, action, IS_LONG, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, mods, IS_LONG, 0, "0")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_inject_mouse_move, 0, 3, IS_VOID, 0)
	ZEND_ARG_OBJ_TYPE_MASK(0, context, VioContext|VioWindow, 0, NULL)
	ZEND_ARG_TYPE_INFO(0, x, IS_DOUBLE, 0)
	ZEND_ARG_TYPE_INFO(0, y, IS_DOUBLE, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_inject_mouse_button, 0, 3, IS_VOID, 0)
	ZEND_ARG_OBJ_TYPE_MASK(0, context, VioContext|VioWindow, 0, NULL)
	ZEND_ARG_TYPE_INFO(0, button, IS_LONG, 0)
	ZEND_ARG_TYPE_INFO(0, action, IS_LONG, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_inject_scroll, 0, 3, IS_VOID, 0)
	ZEND_ARG_OBJ_TYPE_MASK(0, context, VioContext|VioWindow, 0, NULL)
	ZEND_ARG_TYPE_INFO(0, dx, IS_DOUBLE, 0)
	ZEND_ARG_TYPE_INFO(0, dy, IS_DOUBLE, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_inject_char, 0, 2, IS_LONG, 0)
	ZEND_ARG_OBJ_TYPE_MASK(0, context, VioContext|VioWindow, 0, NULL)
	ZEND_ARG_TYPE_MASK(0, input, MAY_BE_LONG|MAY_BE_STRING, NULL)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_virtual_gamepad_connect, 0, 1, IS_VOID, 0)
	ZEND_ARG_TYPE_INFO(0, id, IS_LONG, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, name, IS_STRING, 0, "\"Virtual Gamepad\"")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_virtual_gamepad_disconnect, 0, 1, IS_VOID, 0)
	ZEND_ARG_TYPE_INFO(0, id, IS_LONG, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_inject_gamepad_button, 0, 3, IS_VOID, 0)
	ZEND_ARG_TYPE_INFO(0, id, IS_LONG, 0)
	ZEND_ARG_TYPE_INFO(0, button, IS_LONG, 0)
	ZEND_ARG_TYPE_INFO(0, action, IS_LONG, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_inject_gamepad_axis, 0, 3, IS_VOID, 0)
	ZEND_ARG_TYPE_INFO(0, id, IS_LONG, 0)
	ZEND_ARG_TYPE_INFO(0, axis, IS_LONG, 0)
	ZEND_ARG_TYPE_INFO(0, value, IS_DOUBLE, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_input_record_start, 0, 1, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_input_record_stop, 0, 1, IS_ARRAY, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_input_replay, 0, 2, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO(0, events, IS_ARRAY, 0)
ZEND_END_ARG_INFO()

#define arginfo_vio_input_replay_stop arginfo_vio_input_record_start

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_input_replaying, 0, 1, _IS_BOOL, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
ZEND_END_ARG_INFO()

/* ── Headless / Screenshot functions ─────────────────────────────── */

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_MASK_EX(arginfo_vio_read_pixels, 0, 1, MAY_BE_STRING|MAY_BE_FALSE)
	ZEND_ARG_OBJ_TYPE_MASK(0, context, VioContext|VioWindow, 0, NULL)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_save_screenshot, 0, 2, _IS_BOOL, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO(0, path, IS_STRING, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_MASK_EX(arginfo_vio_gpu_info, 0, 0, MAY_BE_ARRAY|MAY_BE_FALSE)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_MASK_EX(arginfo_vio_compare_images, 0, 2, MAY_BE_ARRAY|MAY_BE_FALSE)
	ZEND_ARG_TYPE_INFO(0, reference, IS_STRING, 0)
	ZEND_ARG_TYPE_INFO(0, current, IS_STRING, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, options, IS_ARRAY, 1, "null")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_save_diff_image, 0, 2, _IS_BOOL, 0)
	ZEND_ARG_TYPE_INFO(0, diff, IS_ARRAY, 0)
	ZEND_ARG_TYPE_INFO(0, path, IS_STRING, 0)
ZEND_END_ARG_INFO()

/* ── Video recording functions ────────────────────────────────────── */

ZEND_BEGIN_ARG_WITH_RETURN_OBJ_TYPE_MASK_EX(arginfo_vio_recorder, 0, 2, VioRecorder, MAY_BE_FALSE)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO(0, config, IS_ARRAY, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_recorder_capture, 0, 2, _IS_BOOL, 0)
	ZEND_ARG_OBJ_INFO(0, recorder, VioRecorder, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_recorder_stop, 0, 1, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, recorder, VioRecorder, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_MASK_EX(arginfo_vio_recorder_info, 0, 1, MAY_BE_ARRAY|MAY_BE_FALSE)
	ZEND_ARG_OBJ_INFO(0, recorder, VioRecorder, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_MASK_EX(arginfo_vio_video_info, 0, 1, MAY_BE_ARRAY|MAY_BE_FALSE)
	ZEND_ARG_TYPE_INFO(0, path, IS_STRING, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_MASK_EX(arginfo_vio_video_frame, 0, 2, MAY_BE_ARRAY|MAY_BE_FALSE)
	ZEND_ARG_TYPE_INFO(0, path, IS_STRING, 0)
	ZEND_ARG_TYPE_INFO(0, index, IS_LONG, 0)
ZEND_END_ARG_INFO()

/* ── Streaming functions ──────────────────────────────────────────── */

ZEND_BEGIN_ARG_WITH_RETURN_OBJ_TYPE_MASK_EX(arginfo_vio_stream, 0, 2, VioStream, MAY_BE_FALSE)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO(0, config, IS_ARRAY, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_stream_push, 0, 2, _IS_BOOL, 0)
	ZEND_ARG_OBJ_INFO(0, stream, VioStream, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_stream_stop, 0, 1, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, stream, VioStream, 0)
ZEND_END_ARG_INFO()

/* ── Gamepad functions ────────────────────────────────────────────── */

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_gamepads, 0, 0, IS_ARRAY, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_gamepad_connected, 0, 1, _IS_BOOL, 0)
	ZEND_ARG_TYPE_INFO(0, id, IS_LONG, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_gamepad_name, 0, 1, IS_STRING, 1)
	ZEND_ARG_TYPE_INFO(0, id, IS_LONG, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_gamepad_buttons, 0, 1, IS_ARRAY, 0)
	ZEND_ARG_TYPE_INFO(0, id, IS_LONG, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_gamepad_axes, 0, 1, IS_ARRAY, 0)
	ZEND_ARG_TYPE_INFO(0, id, IS_LONG, 0)
ZEND_END_ARG_INFO()

#define arginfo_vio_gamepad_triggers arginfo_vio_gamepad_axes

/* ── Backend info functions ───────────────────────────────────────── */

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_backend_name, 0, 1, IS_STRING, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_texture_units, 0, 1, IS_ARRAY, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_backend_count, 0, 0, IS_LONG, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_backends, 0, 0, IS_ARRAY, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_platform, 0, 0, IS_STRING, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_thermal_state, 0, 0, IS_STRING, 0)
ZEND_END_ARG_INFO()

/* ── Plugin functions ────────────────────────────────────────────── */

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_plugins, 0, 0, IS_ARRAY, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_MASK_EX(arginfo_vio_plugin_info, 0, 1, MAY_BE_ARRAY|MAY_BE_FALSE)
	ZEND_ARG_TYPE_INFO(0, name, IS_STRING, 0)
ZEND_END_ARG_INFO()

/* ── Async texture loading ───────────────────────────────────────── */

ZEND_BEGIN_ARG_INFO_EX(arginfo_vio_texture_load_async, 0, 0, 1)
	ZEND_ARG_TYPE_INFO(0, path, IS_STRING, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, options, IS_ARRAY, 0, "[]")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(arginfo_vio_texture_load_poll, 0, 0, 1)
	ZEND_ARG_INFO(0, handle)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(arginfo_vio_font_load_async, 0, 0, 2)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO(0, path, IS_STRING, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, size, IS_DOUBLE, 0, "24.0")
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, scale, IS_DOUBLE, 0, "1.0")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(arginfo_vio_font_load_poll, 0, 0, 1)
	ZEND_ARG_INFO(0, handle)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_texture_size, 0, 1, IS_ARRAY, 0)
	ZEND_ARG_OBJ_INFO(0, texture, VioTexture, 0)
ZEND_END_ARG_INFO()

/* ── 3D: Render targets, cubemaps, instancing, viewport ──────────── */

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_viewports, 0, 2, _IS_BOOL, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO(0, viewports, IS_ARRAY, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_viewport, 0, 5, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO(0, x, IS_LONG, 0)
	ZEND_ARG_TYPE_INFO(0, y, IS_LONG, 0)
	ZEND_ARG_TYPE_INFO(0, width, IS_LONG, 0)
	ZEND_ARG_TYPE_INFO(0, height, IS_LONG, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_draw_3d, 0, 1, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_draw_instanced, 0, 4, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_OBJ_INFO(0, mesh, VioMesh, 0)
	ZEND_ARG_TYPE_MASK(0, matrices, MAY_BE_ARRAY|MAY_BE_STRING, NULL)
	ZEND_ARG_TYPE_INFO(0, instanceCount, IS_LONG, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_OBJ_TYPE_MASK_EX(arginfo_vio_render_target, 0, 2, VioRenderTarget, MAY_BE_FALSE)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO(0, config, IS_ARRAY, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_bind_render_target, 0, 2, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_OBJ_INFO(0, target, VioRenderTarget, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, face, IS_LONG, 0, "-1")
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, level, IS_LONG, 0, "0")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_unbind_render_target, 0, 1, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_texture_update, 0, 3, _IS_BOOL, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_OBJ_INFO(0, texture, VioTexture, 0)
	ZEND_ARG_TYPE_INFO(0, data, IS_STRING, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, x, IS_LONG, 0, "0")
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, y, IS_LONG, 0, "0")
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, width, IS_LONG, 0, "0")
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, height, IS_LONG, 0, "0")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_MASK_EX(arginfo_vio_read_render_target, 0, 1, MAY_BE_STRING|MAY_BE_FALSE)
	ZEND_ARG_OBJ_INFO(0, target, VioRenderTarget, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, face, IS_LONG, 0, "-1")
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, attachment, IS_LONG, 0, "0")
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, options, IS_ARRAY, 1, "null")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_OBJ_TYPE_MASK_EX(arginfo_vio_render_target_cubemap, 0, 1, VioCubemap, MAY_BE_FALSE)
	ZEND_ARG_OBJ_INFO(0, target, VioRenderTarget, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_generate_mipmaps, 0, 2, _IS_BOOL, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_OBJ_TYPE_MASK(0, object, VioRenderTarget|VioTexture|VioCubemap, 0, NULL)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_OBJ_TYPE_MASK_EX(arginfo_vio_render_target_texture, 0, 1, VioTexture, MAY_BE_FALSE)
	ZEND_ARG_OBJ_INFO(0, target, VioRenderTarget, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, attachment, IS_LONG, 0, "0")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_render_target_size, 0, 1, IS_ARRAY, 0)
	ZEND_ARG_OBJ_INFO(0, target, VioRenderTarget, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_OBJ_TYPE_MASK_EX(arginfo_vio_cubemap, 0, 2, VioCubemap, MAY_BE_FALSE)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO(0, config, IS_ARRAY, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_bind_cubemap, 0, 2, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_OBJ_INFO(0, cubemap, VioCubemap, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, slot, IS_LONG, 0, "0")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_set_window_size, 0, 3, IS_VOID, 0)
	ZEND_ARG_OBJ_TYPE_MASK(0, context, VioContext|VioWindow, 0, NULL)
	ZEND_ARG_TYPE_INFO(0, width, IS_LONG, 0)
	ZEND_ARG_TYPE_INFO(0, height, IS_LONG, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_MASK_EX(arginfo_vio_gl_info, 0, 1, MAY_BE_ARRAY|MAY_BE_FALSE)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_supports_feature, 0, 2, _IS_BOOL, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO(0, feature, IS_LONG, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_feature_info, 0, 2, IS_ARRAY, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO(0, feature, IS_LONG, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_OBJ_TYPE_MASK_EX(arginfo_vio_create_render_target, 0, 3, VioRenderTarget, MAY_BE_FALSE)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_TYPE_INFO(0, width, IS_LONG, 0)
	ZEND_ARG_TYPE_INFO(0, height, IS_LONG, 0)
	ZEND_ARG_TYPE_INFO_WITH_DEFAULT_VALUE(0, options, IS_ARRAY, 0, "[]")
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_set_render_target, 0, 2, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_OBJ_INFO(0, target, VioRenderTarget, 1)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_destroy_render_target, 0, 1, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, target, VioRenderTarget, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_push_render_target, 0, 2, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
	ZEND_ARG_OBJ_INFO(0, target, VioRenderTarget, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_pop_render_target, 0, 1, IS_VOID, 0)
	ZEND_ARG_OBJ_INFO(0, context, VioContext, 0)
ZEND_END_ARG_INFO()

/* ── Function declarations ────────────────────────────────────────── */

ZEND_FUNCTION(vio_create);
ZEND_FUNCTION(vio_destroy);
ZEND_FUNCTION(vio_should_close);
ZEND_FUNCTION(vio_close);
ZEND_FUNCTION(vio_poll_events);
ZEND_FUNCTION(vio_ime_enable);
ZEND_FUNCTION(vio_ime_rect);
ZEND_FUNCTION(vio_inject_preedit);
ZEND_FUNCTION(vio_on_preedit);
ZEND_FUNCTION(vio_on_a11y_action);
ZEND_FUNCTION(vio_a11y_update);
ZEND_FUNCTION(vio_webview);
ZEND_FUNCTION(vio_webview_navigate);
ZEND_FUNCTION(vio_webview_eval);
ZEND_FUNCTION(vio_webview_respond);
ZEND_FUNCTION(vio_webview_bounds);
ZEND_FUNCTION(vio_webview_on_message);
ZEND_FUNCTION(vio_webview_on_event);
ZEND_FUNCTION(vio_webview_destroy);
ZEND_FUNCTION(vio_tray_remove);
ZEND_FUNCTION(vio_tray);
ZEND_FUNCTION(vio_set_progress);
ZEND_FUNCTION(vio_notify);
ZEND_FUNCTION(vio_popup_menu);
ZEND_FUNCTION(vio_inject_menu);
ZEND_FUNCTION(vio_menu_bar);
ZEND_FUNCTION(vio_message_box);
ZEND_FUNCTION(vio_file_dialog);
ZEND_FUNCTION(vio_inject_drop);
ZEND_FUNCTION(vio_on_drop);
ZEND_FUNCTION(vio_platform_info);
ZEND_FUNCTION(vio_set_cursor);
ZEND_FUNCTION(vio_set_cursor_image);
ZEND_FUNCTION(vio_set_window_icon);
ZEND_FUNCTION(vio_set_window_size_limits);
ZEND_FUNCTION(vio_set_window_aspect_ratio);
ZEND_FUNCTION(vio_set_window_floating);
ZEND_FUNCTION(vio_set_window_opacity);
ZEND_FUNCTION(vio_open_url);
ZEND_FUNCTION(vio_reveal_file);
ZEND_FUNCTION(vio_wait_events);
ZEND_FUNCTION(vio_wake);
ZEND_FUNCTION(vio_window);
ZEND_FUNCTION(vio_destroy_window);
ZEND_FUNCTION(vio_on_close);
ZEND_FUNCTION(vio_on_focus);
ZEND_FUNCTION(vio_on_minimize);
ZEND_FUNCTION(vio_on_scale);
ZEND_FUNCTION(vio_on_refresh);
ZEND_FUNCTION(vio_inject_window_event);
ZEND_FUNCTION(vio_begin);
ZEND_FUNCTION(vio_end);
ZEND_FUNCTION(vio_gpu_flush);
ZEND_FUNCTION(vio_clear);
ZEND_FUNCTION(vio_key_pressed);
ZEND_FUNCTION(vio_key_just_pressed);
ZEND_FUNCTION(vio_key_released);
ZEND_FUNCTION(vio_mouse_position);
ZEND_FUNCTION(vio_mouse_delta);
ZEND_FUNCTION(vio_mouse_button);
ZEND_FUNCTION(vio_mouse_scroll);
ZEND_FUNCTION(vio_touch_count);
ZEND_FUNCTION(vio_touch_get);
ZEND_FUNCTION(vio_touch_inject);
ZEND_FUNCTION(vio_set_cursor_mode);
ZEND_FUNCTION(vio_on_key);
ZEND_FUNCTION(vio_on_resize);
ZEND_FUNCTION(vio_on_char);
ZEND_FUNCTION(vio_chars_typed);
ZEND_FUNCTION(vio_ime_backspaces);
ZEND_FUNCTION(vio_clipboard_get);
ZEND_FUNCTION(vio_clipboard_set);
ZEND_FUNCTION(vio_key_name);
ZEND_FUNCTION(vio_keyboard_show);
ZEND_FUNCTION(vio_keyboard_hide);
ZEND_FUNCTION(vio_toggle_fullscreen);
ZEND_FUNCTION(vio_set_title);
ZEND_FUNCTION(vio_set_borderless);
ZEND_FUNCTION(vio_set_windowed);
ZEND_FUNCTION(vio_set_fullscreen);
ZEND_FUNCTION(vio_get_auto_iconify);
ZEND_FUNCTION(vio_window_size);
ZEND_FUNCTION(vio_native_window_handle);
ZEND_FUNCTION(vio_framebuffer_size);
ZEND_FUNCTION(vio_content_scale);
ZEND_FUNCTION(vio_monitor_info);
ZEND_FUNCTION(vio_monitors);
ZEND_FUNCTION(vio_video_modes);
ZEND_FUNCTION(vio_pixel_ratio);
ZEND_FUNCTION(vio_mesh);
ZEND_FUNCTION(vio_draw);
ZEND_FUNCTION(vio_mesh_index_bytes);
ZEND_FUNCTION(vio_gpu_frame_time);
ZEND_FUNCTION(vio_gpu_timestamp);
ZEND_FUNCTION(vio_gpu_timings);
ZEND_FUNCTION(vio_shader_cache_stats);
ZEND_FUNCTION(vio_swapchain_info);
ZEND_FUNCTION(vio_backend_info);
ZEND_FUNCTION(vio_adapters);
ZEND_FUNCTION(vio_rank_backends);
ZEND_FUNCTION(vio_benchmark_backends);
ZEND_FUNCTION(vio_texture_index);
ZEND_FUNCTION(vio_texture_release_index);
ZEND_FUNCTION(vio_sampler_feedback_bind);
ZEND_FUNCTION(vio_sampler_feedback_read);
ZEND_FUNCTION(vio_sampler_feedback_clear);
ZEND_FUNCTION(vio_acceleration_structure);
ZEND_FUNCTION(vio_acceleration_structure_update);
ZEND_FUNCTION(vio_bind_acceleration_structure);
ZEND_FUNCTION(vio_draw_mesh_tasks);
ZEND_FUNCTION(vio_draw_mesh_tasks_indirect);
ZEND_FUNCTION(vio_rt_pipeline);
ZEND_FUNCTION(vio_rt_bind_buffer);
ZEND_FUNCTION(vio_rt_bind_texture);
ZEND_FUNCTION(vio_trace_rays);
ZEND_FUNCTION(vio_work_graph);
ZEND_FUNCTION(vio_work_graph_bind_buffer);
ZEND_FUNCTION(vio_dispatch_graph);
ZEND_FUNCTION(vio_draw_indirect);
ZEND_FUNCTION(vio_set_shading_rate);
ZEND_FUNCTION(vio_set_shading_rate_image);
ZEND_FUNCTION(vio_shading_rate_tile_size);
ZEND_FUNCTION(vio_cooperative_matrix_shapes);
ZEND_FUNCTION(vio_rect);
ZEND_FUNCTION(vio_circle);
ZEND_FUNCTION(vio_line);
ZEND_FUNCTION(vio_sprite);
ZEND_FUNCTION(vio_font);
ZEND_FUNCTION(vio_text);
ZEND_FUNCTION(vio_draw_2d);
ZEND_FUNCTION(vio_rounded_rect);
ZEND_FUNCTION(vio_text_measure);
ZEND_FUNCTION(vio_font_has_glyph);
ZEND_FUNCTION(vio_font_info);
ZEND_FUNCTION(vio_font_face);
ZEND_FUNCTION(vio_font_face_has_glyph);
ZEND_FUNCTION(vio_text_bitmap);
ZEND_FUNCTION(vio_push_transform);
ZEND_FUNCTION(vio_pop_transform);
ZEND_FUNCTION(vio_push_scissor);
ZEND_FUNCTION(vio_pop_scissor);
ZEND_FUNCTION(vio_shader);
ZEND_FUNCTION(vio_pipeline);
ZEND_FUNCTION(vio_bind_pipeline);
ZEND_FUNCTION(vio_texture);
ZEND_FUNCTION(vio_texture_3d);
ZEND_FUNCTION(vio_texture_ktx2);
ZEND_FUNCTION(vio_bind_texture);
ZEND_FUNCTION(vio_uniform_buffer);
ZEND_FUNCTION(vio_update_buffer);
ZEND_FUNCTION(vio_bind_buffer);
ZEND_FUNCTION(vio_compute_pipeline);
ZEND_FUNCTION(vio_storage_buffer);
ZEND_FUNCTION(vio_compute_bind_buffer);
ZEND_FUNCTION(vio_compute_bind_image);
ZEND_FUNCTION(vio_compute_set_uniforms);
ZEND_FUNCTION(vio_compute_dispatch);
ZEND_FUNCTION(vio_compute_wait);
ZEND_FUNCTION(vio_storage_buffer_read);
ZEND_FUNCTION(vio_bind_fragment_storage_buffer);
ZEND_FUNCTION(vio_bind_storage_buffer);
ZEND_FUNCTION(vio_draw_instanced_from_buffer);
ZEND_FUNCTION(vio_set_uniform);
ZEND_FUNCTION(vio_set_uniforms);
ZEND_FUNCTION(vio_submit_batch);
ZEND_FUNCTION(vio_uniform_set);
ZEND_FUNCTION(vio_submit_packed);
ZEND_FUNCTION(vio_instance_buffer);
ZEND_FUNCTION(vio_instance_buffer_update);
ZEND_FUNCTION(vio_instance_buffer_info);
ZEND_FUNCTION(vio_draw_instanced_buffer);
ZEND_FUNCTION(vio_bundle);
ZEND_FUNCTION(vio_draw_bundle);
ZEND_FUNCTION(vio_bundle_info);
ZEND_FUNCTION(vio_upscale);
ZEND_FUNCTION(vio_opacity_micromap_bake);
ZEND_FUNCTION(vio_upscale_jitter);
ZEND_FUNCTION(vio_upscale_info);
ZEND_FUNCTION(vio_upscaler_supported);
ZEND_FUNCTION(vio_upscaler_prepare);
ZEND_FUNCTION(vio_upscaler_info);
ZEND_FUNCTION(vio_upscaler_create);
ZEND_FUNCTION(vio_upscaler_dispatch);
ZEND_FUNCTION(vio_upscaler_destroy);
ZEND_FUNCTION(vio_upscaler_render_size);
ZEND_FUNCTION(vio_shader_reflect);
ZEND_FUNCTION(vio_audio_load);
ZEND_FUNCTION(vio_audio_play);
ZEND_FUNCTION(vio_audio_stop);
ZEND_FUNCTION(vio_audio_pause);
ZEND_FUNCTION(vio_audio_resume);
ZEND_FUNCTION(vio_audio_volume);
ZEND_FUNCTION(vio_audio_playing);
ZEND_FUNCTION(vio_audio_position);
ZEND_FUNCTION(vio_audio_listener);
ZEND_FUNCTION(vio_audio_init);
ZEND_FUNCTION(vio_audio_backend);
ZEND_FUNCTION(vio_audio_backends);
ZEND_FUNCTION(vio_audio_load_data);
ZEND_FUNCTION(vio_audio_formats);
ZEND_FUNCTION(vio_audio_info);
ZEND_FUNCTION(vio_audio_decode);
ZEND_FUNCTION(vio_audio_encode);
ZEND_FUNCTION(vio_audio_pitch);
ZEND_FUNCTION(vio_audio_pan);
ZEND_FUNCTION(vio_audio_velocity);
ZEND_FUNCTION(vio_audio_direction);
ZEND_FUNCTION(vio_audio_doppler);
ZEND_FUNCTION(vio_audio_attenuation);
ZEND_FUNCTION(vio_audio_spatial);
ZEND_FUNCTION(vio_audio_cone);
ZEND_FUNCTION(vio_audio_state);
ZEND_FUNCTION(vio_audio_listener_velocity);
ZEND_FUNCTION(vio_audio_speed_of_sound);
ZEND_FUNCTION(vio_audio_listener_state);
ZEND_FUNCTION(vio_audio_render);
ZEND_FUNCTION(vio_recorder);
ZEND_FUNCTION(vio_recorder_capture);
ZEND_FUNCTION(vio_recorder_stop);
ZEND_FUNCTION(vio_recorder_info);
ZEND_FUNCTION(vio_video_info);
ZEND_FUNCTION(vio_video_frame);
ZEND_FUNCTION(vio_stream);
ZEND_FUNCTION(vio_stream_push);
ZEND_FUNCTION(vio_stream_stop);
ZEND_FUNCTION(vio_inject_key);
ZEND_FUNCTION(vio_inject_mouse_move);
ZEND_FUNCTION(vio_inject_mouse_button);
ZEND_FUNCTION(vio_inject_scroll);
ZEND_FUNCTION(vio_inject_char);
ZEND_FUNCTION(vio_virtual_gamepad_connect);
ZEND_FUNCTION(vio_virtual_gamepad_disconnect);
ZEND_FUNCTION(vio_inject_gamepad_button);
ZEND_FUNCTION(vio_inject_gamepad_axis);
ZEND_FUNCTION(vio_input_record_start);
ZEND_FUNCTION(vio_input_record_stop);
ZEND_FUNCTION(vio_input_replay);
ZEND_FUNCTION(vio_input_replay_stop);
ZEND_FUNCTION(vio_input_replaying);
ZEND_FUNCTION(vio_read_pixels);
ZEND_FUNCTION(vio_save_screenshot);
ZEND_FUNCTION(vio_gpu_info);
ZEND_FUNCTION(vio_compare_images);
ZEND_FUNCTION(vio_save_diff_image);
ZEND_FUNCTION(vio_gamepads);
ZEND_FUNCTION(vio_gamepad_connected);
ZEND_FUNCTION(vio_gamepad_name);
ZEND_FUNCTION(vio_gamepad_buttons);
ZEND_FUNCTION(vio_gamepad_axes);
ZEND_FUNCTION(vio_gamepad_triggers);
ZEND_FUNCTION(vio_backend_name);
ZEND_FUNCTION(vio_texture_units);
ZEND_FUNCTION(vio_backend_count);
ZEND_FUNCTION(vio_backends);
ZEND_FUNCTION(vio_platform);
ZEND_FUNCTION(vio_thermal_state);
ZEND_FUNCTION(vio_plugins);
ZEND_FUNCTION(vio_plugin_info);
ZEND_FUNCTION(vio_texture_load_async);
ZEND_FUNCTION(vio_texture_load_poll);
ZEND_FUNCTION(vio_font_load_async);
ZEND_FUNCTION(vio_font_load_poll);
ZEND_FUNCTION(vio_texture_size);
ZEND_FUNCTION(vio_viewport);
ZEND_FUNCTION(vio_viewports);
ZEND_FUNCTION(vio_draw_3d);
ZEND_FUNCTION(vio_draw_instanced);
ZEND_FUNCTION(vio_render_target);
ZEND_FUNCTION(vio_bind_render_target);
ZEND_FUNCTION(vio_unbind_render_target);
ZEND_FUNCTION(vio_render_target_texture);
ZEND_FUNCTION(vio_render_target_size);
ZEND_FUNCTION(vio_render_target_cubemap);
ZEND_FUNCTION(vio_read_render_target);
ZEND_FUNCTION(vio_texture_update);
ZEND_FUNCTION(vio_generate_mipmaps);
ZEND_FUNCTION(vio_cubemap);
ZEND_FUNCTION(vio_bind_cubemap);
ZEND_FUNCTION(vio_set_window_size);
ZEND_FUNCTION(vio_gl_info);
ZEND_FUNCTION(vio_supports_feature);
ZEND_FUNCTION(vio_feature_info);
ZEND_FUNCTION(vio_create_render_target);
ZEND_FUNCTION(vio_set_render_target);
ZEND_FUNCTION(vio_destroy_render_target);
ZEND_FUNCTION(vio_push_render_target);
ZEND_FUNCTION(vio_pop_render_target);

static const zend_function_entry ext_functions[] = {
	ZEND_FE(vio_create, arginfo_vio_create)
	ZEND_FE(vio_destroy, arginfo_vio_destroy)
	ZEND_FE(vio_should_close, arginfo_vio_should_close)
	ZEND_FE(vio_close, arginfo_vio_close)
	ZEND_FE(vio_poll_events, arginfo_vio_poll_events)
	ZEND_FE(vio_ime_enable, arginfo_vio_ime_enable)
	ZEND_FE(vio_ime_rect, arginfo_vio_ime_rect)
	ZEND_FE(vio_inject_preedit, arginfo_vio_inject_preedit)
	ZEND_FE(vio_on_preedit, arginfo_vio_on_preedit)
	ZEND_FE(vio_on_a11y_action, arginfo_vio_on_a11y_action)
	ZEND_FE(vio_a11y_update, arginfo_vio_a11y_update)
	ZEND_FE(vio_webview, arginfo_vio_webview)
	ZEND_FE(vio_webview_navigate, arginfo_vio_webview_navigate)
	ZEND_FE(vio_webview_eval, arginfo_vio_webview_eval)
	ZEND_FE(vio_webview_respond, arginfo_vio_webview_respond)
	ZEND_FE(vio_webview_bounds, arginfo_vio_webview_bounds)
	ZEND_FE(vio_webview_on_message, arginfo_vio_webview_on_message)
	ZEND_FE(vio_webview_on_event, arginfo_vio_webview_on_event)
	ZEND_FE(vio_webview_destroy, arginfo_vio_webview_destroy)
	ZEND_FE(vio_tray_remove, arginfo_vio_tray_remove)
	ZEND_FE(vio_tray, arginfo_vio_tray)
	ZEND_FE(vio_set_progress, arginfo_vio_set_progress)
	ZEND_FE(vio_notify, arginfo_vio_notify)
	ZEND_FE(vio_popup_menu, arginfo_vio_popup_menu)
	ZEND_FE(vio_inject_menu, arginfo_vio_inject_menu)
	ZEND_FE(vio_menu_bar, arginfo_vio_menu_bar)
	ZEND_FE(vio_message_box, arginfo_vio_message_box)
	ZEND_FE(vio_file_dialog, arginfo_vio_file_dialog)
	ZEND_FE(vio_inject_drop, arginfo_vio_inject_drop)
	ZEND_FE(vio_on_drop, arginfo_vio_on_drop)
	ZEND_FE(vio_platform_info, arginfo_vio_platform_info)
	ZEND_FE(vio_set_cursor, arginfo_vio_set_cursor)
	ZEND_FE(vio_set_cursor_image, arginfo_vio_set_cursor_image)
	ZEND_FE(vio_set_window_icon, arginfo_vio_set_window_icon)
	ZEND_FE(vio_set_window_size_limits, arginfo_vio_set_window_size_limits)
	ZEND_FE(vio_set_window_aspect_ratio, arginfo_vio_set_window_aspect_ratio)
	ZEND_FE(vio_set_window_floating, arginfo_vio_set_window_floating)
	ZEND_FE(vio_set_window_opacity, arginfo_vio_set_window_opacity)
	ZEND_FE(vio_open_url, arginfo_vio_open_url)
	ZEND_FE(vio_reveal_file, arginfo_vio_reveal_file)
	ZEND_FE(vio_wait_events, arginfo_vio_wait_events)
	ZEND_FE(vio_wake, arginfo_vio_wake)
	ZEND_FE(vio_window, arginfo_vio_window)
	ZEND_FE(vio_destroy_window, arginfo_vio_destroy_window)
	ZEND_FE(vio_on_close, arginfo_vio_on_close)
	ZEND_FE(vio_on_focus, arginfo_vio_on_focus)
	ZEND_FE(vio_on_minimize, arginfo_vio_on_minimize)
	ZEND_FE(vio_on_scale, arginfo_vio_on_scale)
	ZEND_FE(vio_on_refresh, arginfo_vio_on_refresh)
	ZEND_FE(vio_inject_window_event, arginfo_vio_inject_window_event)
	ZEND_FE(vio_begin, arginfo_vio_begin)
	ZEND_FE(vio_end, arginfo_vio_end)
	ZEND_FE(vio_gpu_flush, arginfo_vio_gpu_flush)
	ZEND_FE(vio_clear, arginfo_vio_clear)
	ZEND_FE(vio_key_pressed, arginfo_vio_key_pressed)
	ZEND_FE(vio_key_just_pressed, arginfo_vio_key_just_pressed)
	ZEND_FE(vio_key_released, arginfo_vio_key_released)
	ZEND_FE(vio_mouse_position, arginfo_vio_mouse_position)
	ZEND_FE(vio_mouse_delta, arginfo_vio_mouse_delta)
	ZEND_FE(vio_mouse_button, arginfo_vio_mouse_button)
	ZEND_FE(vio_mouse_scroll, arginfo_vio_mouse_scroll)
	ZEND_FE(vio_touch_count, arginfo_vio_touch_count)
	ZEND_FE(vio_touch_get, arginfo_vio_touch_get)
	ZEND_FE(vio_touch_inject, arginfo_vio_touch_inject)
	ZEND_FE(vio_set_cursor_mode, arginfo_vio_set_cursor_mode)
	ZEND_FE(vio_on_key, arginfo_vio_on_key)
	ZEND_FE(vio_on_resize, arginfo_vio_on_resize)
	ZEND_FE(vio_on_char, arginfo_vio_on_char)
	ZEND_FE(vio_chars_typed, arginfo_vio_chars_typed)
	ZEND_FE(vio_ime_backspaces, arginfo_vio_ime_backspaces)
	ZEND_FE(vio_clipboard_get, arginfo_vio_clipboard_get)
	ZEND_FE(vio_clipboard_set, arginfo_vio_clipboard_set)
	ZEND_FE(vio_key_name, arginfo_vio_key_name)
	ZEND_FE(vio_keyboard_show, arginfo_vio_keyboard_show)
	ZEND_FE(vio_keyboard_hide, arginfo_vio_keyboard_hide)
	ZEND_FE(vio_toggle_fullscreen, arginfo_vio_toggle_fullscreen)
	ZEND_FE(vio_set_title, arginfo_vio_set_title)
	ZEND_FE(vio_set_borderless, arginfo_vio_set_borderless)
	ZEND_FE(vio_set_windowed, arginfo_vio_set_windowed)
	ZEND_FE(vio_set_fullscreen, arginfo_vio_set_fullscreen)
	ZEND_FE(vio_get_auto_iconify, arginfo_vio_get_auto_iconify)
	ZEND_FE(vio_window_size, arginfo_vio_window_size)
	ZEND_FE(vio_native_window_handle, arginfo_vio_native_window_handle)
	ZEND_FE(vio_framebuffer_size, arginfo_vio_framebuffer_size)
	ZEND_FE(vio_content_scale, arginfo_vio_content_scale)
	ZEND_FE(vio_monitor_info, arginfo_vio_monitor_info)
	ZEND_FE(vio_monitors, arginfo_vio_monitors)
	ZEND_FE(vio_video_modes, arginfo_vio_video_modes)
	ZEND_FE(vio_pixel_ratio, arginfo_vio_pixel_ratio)
	ZEND_FE(vio_mesh, arginfo_vio_mesh)
	ZEND_FE(vio_draw, arginfo_vio_draw)
	ZEND_FE(vio_mesh_index_bytes, arginfo_vio_mesh_index_bytes)
	ZEND_FE(vio_gpu_frame_time, arginfo_vio_gpu_frame_time)
	ZEND_FE(vio_gpu_timestamp, arginfo_vio_gpu_timestamp)
	ZEND_FE(vio_gpu_timings, arginfo_vio_gpu_timings)
	ZEND_FE(vio_shader_cache_stats, arginfo_vio_shader_cache_stats)
	ZEND_FE(vio_swapchain_info, arginfo_vio_swapchain_info)
	ZEND_FE(vio_backend_info, arginfo_vio_backend_info)
	ZEND_FE(vio_adapters, arginfo_vio_adapters)
	ZEND_FE(vio_rank_backends, arginfo_vio_rank_backends)
	ZEND_FE(vio_benchmark_backends, arginfo_vio_benchmark_backends)
	ZEND_FE(vio_texture_index, arginfo_vio_texture_index)
	ZEND_FE(vio_texture_release_index, arginfo_vio_texture_release_index)
	ZEND_FE(vio_sampler_feedback_bind, arginfo_vio_sampler_feedback_bind)
	ZEND_FE(vio_sampler_feedback_read, arginfo_vio_sampler_feedback_read)
	ZEND_FE(vio_sampler_feedback_clear, arginfo_vio_sampler_feedback_clear)
	ZEND_FE(vio_acceleration_structure, arginfo_vio_acceleration_structure)
	ZEND_FE(vio_acceleration_structure_update, arginfo_vio_acceleration_structure_update)
	ZEND_FE(vio_bind_acceleration_structure, arginfo_vio_bind_acceleration_structure)
	ZEND_FE(vio_draw_mesh_tasks, arginfo_vio_draw_mesh_tasks)
	ZEND_FE(vio_draw_mesh_tasks_indirect, arginfo_vio_draw_mesh_tasks_indirect)
	ZEND_FE(vio_rt_pipeline, arginfo_vio_rt_pipeline)
	ZEND_FE(vio_rt_bind_buffer, arginfo_vio_rt_bind_buffer)
	ZEND_FE(vio_rt_bind_texture, arginfo_vio_rt_bind_texture)
	ZEND_FE(vio_trace_rays, arginfo_vio_trace_rays)
	ZEND_FE(vio_work_graph, arginfo_vio_work_graph)
	ZEND_FE(vio_work_graph_bind_buffer, arginfo_vio_work_graph_bind_buffer)
	ZEND_FE(vio_dispatch_graph, arginfo_vio_dispatch_graph)
	ZEND_FE(vio_draw_indirect, arginfo_vio_draw_indirect)
	ZEND_FE(vio_set_shading_rate, arginfo_vio_set_shading_rate)
	ZEND_FE(vio_set_shading_rate_image, arginfo_vio_set_shading_rate_image)
	ZEND_FE(vio_shading_rate_tile_size, arginfo_vio_shading_rate_tile_size)
	ZEND_FE(vio_cooperative_matrix_shapes, arginfo_vio_cooperative_matrix_shapes)
	ZEND_FE(vio_rect, arginfo_vio_rect)
	ZEND_FE(vio_circle, arginfo_vio_circle)
	ZEND_FE(vio_line, arginfo_vio_line)
	ZEND_FE(vio_sprite, arginfo_vio_sprite)
	ZEND_FE(vio_font, arginfo_vio_font)
	ZEND_FE(vio_text, arginfo_vio_text)
	ZEND_FE(vio_draw_2d, arginfo_vio_draw_2d)
	ZEND_FE(vio_rounded_rect, arginfo_vio_rounded_rect)
	ZEND_FE(vio_text_measure, arginfo_vio_text_measure)
	ZEND_FE(vio_font_has_glyph, arginfo_vio_font_has_glyph)
	ZEND_FE(vio_font_info, arginfo_vio_font_info)
	ZEND_FE(vio_font_face, arginfo_vio_font_face)
	ZEND_FE(vio_font_face_has_glyph, arginfo_vio_font_face_has_glyph)
	ZEND_FE(vio_text_bitmap, arginfo_vio_text_bitmap)
	ZEND_FE(vio_push_transform, arginfo_vio_push_transform)
	ZEND_FE(vio_pop_transform, arginfo_vio_pop_transform)
	ZEND_FE(vio_push_scissor, arginfo_vio_push_scissor)
	ZEND_FE(vio_pop_scissor, arginfo_vio_pop_scissor)
	ZEND_FE(vio_shader, arginfo_vio_shader)
	ZEND_FE(vio_pipeline, arginfo_vio_pipeline)
	ZEND_FE(vio_bind_pipeline, arginfo_vio_bind_pipeline)
	ZEND_FE(vio_texture, arginfo_vio_texture)
	ZEND_FE(vio_texture_3d, arginfo_vio_texture_3d)
	ZEND_FE(vio_texture_ktx2, arginfo_vio_texture_ktx2)
	ZEND_FE(vio_bind_texture, arginfo_vio_bind_texture)
	ZEND_FE(vio_uniform_buffer, arginfo_vio_uniform_buffer)
	ZEND_FE(vio_update_buffer, arginfo_vio_update_buffer)
	ZEND_FE(vio_bind_buffer, arginfo_vio_bind_buffer)
	ZEND_FE(vio_compute_pipeline, arginfo_vio_compute_pipeline)
	ZEND_FE(vio_storage_buffer, arginfo_vio_storage_buffer)
	ZEND_FE(vio_compute_bind_buffer, arginfo_vio_compute_bind_buffer)
	ZEND_FE(vio_compute_bind_image, arginfo_vio_compute_bind_image)
	ZEND_FE(vio_compute_set_uniforms, arginfo_vio_compute_set_uniforms)
	ZEND_FE(vio_compute_dispatch, arginfo_vio_compute_dispatch)
	ZEND_FE(vio_compute_wait, arginfo_vio_compute_wait)
	ZEND_FE(vio_storage_buffer_read, arginfo_vio_storage_buffer_read)
	ZEND_FE(vio_bind_fragment_storage_buffer, arginfo_vio_bind_fragment_storage_buffer)
	ZEND_FE(vio_bind_storage_buffer, arginfo_vio_bind_storage_buffer)
	ZEND_FE(vio_draw_instanced_from_buffer, arginfo_vio_draw_instanced_from_buffer)
	ZEND_FE(vio_set_uniform, arginfo_vio_set_uniform)
	ZEND_FE(vio_set_uniforms, arginfo_vio_set_uniforms)
	ZEND_FE(vio_submit_batch, arginfo_vio_submit_batch)
	ZEND_FE(vio_uniform_set, arginfo_vio_uniform_set)
	ZEND_FE(vio_submit_packed, arginfo_vio_submit_packed)
	ZEND_FE(vio_instance_buffer, arginfo_vio_instance_buffer)
	ZEND_FE(vio_instance_buffer_update, arginfo_vio_instance_buffer_update)
	ZEND_FE(vio_instance_buffer_info, arginfo_vio_instance_buffer_info)
	ZEND_FE(vio_draw_instanced_buffer, arginfo_vio_draw_instanced_buffer)
	ZEND_FE(vio_bundle, arginfo_vio_bundle)
	ZEND_FE(vio_draw_bundle, arginfo_vio_draw_bundle)
	ZEND_FE(vio_bundle_info, arginfo_vio_bundle_info)
	ZEND_FE(vio_upscale, arginfo_vio_upscale)
	ZEND_FE(vio_opacity_micromap_bake, arginfo_vio_opacity_micromap_bake)
	ZEND_FE(vio_upscale_jitter, arginfo_vio_upscale_jitter)
	ZEND_FE(vio_upscale_info, arginfo_vio_upscale_info)
	ZEND_FE(vio_upscaler_supported, arginfo_vio_upscaler_supported)
	ZEND_FE(vio_upscaler_prepare, arginfo_vio_upscaler_prepare)
	ZEND_FE(vio_upscaler_info, arginfo_vio_upscaler_info)
	ZEND_FE(vio_upscaler_create, arginfo_vio_upscaler_create)
	ZEND_FE(vio_upscaler_dispatch, arginfo_vio_upscaler_dispatch)
	ZEND_FE(vio_upscaler_destroy, arginfo_vio_upscaler_destroy)
	ZEND_FE(vio_upscaler_render_size, arginfo_vio_upscaler_render_size)
	ZEND_FE(vio_shader_reflect, arginfo_vio_shader_reflect)
	ZEND_FE(vio_audio_load, arginfo_vio_audio_load)
	ZEND_FE(vio_audio_play, arginfo_vio_audio_play)
	ZEND_FE(vio_audio_stop, arginfo_vio_audio_stop)
	ZEND_FE(vio_audio_pause, arginfo_vio_audio_pause)
	ZEND_FE(vio_audio_resume, arginfo_vio_audio_resume)
	ZEND_FE(vio_audio_volume, arginfo_vio_audio_volume)
	ZEND_FE(vio_audio_playing, arginfo_vio_audio_playing)
	ZEND_FE(vio_audio_position, arginfo_vio_audio_position)
	ZEND_FE(vio_audio_listener, arginfo_vio_audio_listener)
	ZEND_FE(vio_audio_init, arginfo_vio_audio_init)
	ZEND_FE(vio_audio_backend, arginfo_vio_audio_backend)
	ZEND_FE(vio_audio_backends, arginfo_vio_audio_backends)
	ZEND_FE(vio_audio_load_data, arginfo_vio_audio_load_data)
	ZEND_FE(vio_audio_formats, arginfo_vio_audio_formats)
	ZEND_FE(vio_audio_info, arginfo_vio_audio_info)
	ZEND_FE(vio_audio_decode, arginfo_vio_audio_decode)
	ZEND_FE(vio_audio_encode, arginfo_vio_audio_encode)
	ZEND_FE(vio_audio_pitch, arginfo_vio_audio_pitch)
	ZEND_FE(vio_audio_pan, arginfo_vio_audio_pan)
	ZEND_FE(vio_audio_velocity, arginfo_vio_audio_velocity)
	ZEND_FE(vio_audio_direction, arginfo_vio_audio_direction)
	ZEND_FE(vio_audio_doppler, arginfo_vio_audio_doppler)
	ZEND_FE(vio_audio_attenuation, arginfo_vio_audio_attenuation)
	ZEND_FE(vio_audio_spatial, arginfo_vio_audio_spatial)
	ZEND_FE(vio_audio_cone, arginfo_vio_audio_cone)
	ZEND_FE(vio_audio_state, arginfo_vio_audio_state)
	ZEND_FE(vio_audio_listener_velocity, arginfo_vio_audio_listener_velocity)
	ZEND_FE(vio_audio_speed_of_sound, arginfo_vio_audio_speed_of_sound)
	ZEND_FE(vio_audio_listener_state, arginfo_vio_audio_listener_state)
	ZEND_FE(vio_audio_render, arginfo_vio_audio_render)
	ZEND_FE(vio_recorder, arginfo_vio_recorder)
	ZEND_FE(vio_recorder_capture, arginfo_vio_recorder_capture)
	ZEND_FE(vio_recorder_stop, arginfo_vio_recorder_stop)
	ZEND_FE(vio_recorder_info, arginfo_vio_recorder_info)
	ZEND_FE(vio_video_info, arginfo_vio_video_info)
	ZEND_FE(vio_video_frame, arginfo_vio_video_frame)
	ZEND_FE(vio_stream, arginfo_vio_stream)
	ZEND_FE(vio_stream_push, arginfo_vio_stream_push)
	ZEND_FE(vio_stream_stop, arginfo_vio_stream_stop)
	ZEND_FE(vio_inject_key, arginfo_vio_inject_key)
	ZEND_FE(vio_inject_mouse_move, arginfo_vio_inject_mouse_move)
	ZEND_FE(vio_inject_mouse_button, arginfo_vio_inject_mouse_button)
	ZEND_FE(vio_inject_scroll, arginfo_vio_inject_scroll)
	ZEND_FE(vio_inject_char, arginfo_vio_inject_char)
	ZEND_FE(vio_virtual_gamepad_connect, arginfo_vio_virtual_gamepad_connect)
	ZEND_FE(vio_virtual_gamepad_disconnect, arginfo_vio_virtual_gamepad_disconnect)
	ZEND_FE(vio_inject_gamepad_button, arginfo_vio_inject_gamepad_button)
	ZEND_FE(vio_inject_gamepad_axis, arginfo_vio_inject_gamepad_axis)
	ZEND_FE(vio_input_record_start, arginfo_vio_input_record_start)
	ZEND_FE(vio_input_record_stop, arginfo_vio_input_record_stop)
	ZEND_FE(vio_input_replay, arginfo_vio_input_replay)
	ZEND_FE(vio_input_replay_stop, arginfo_vio_input_replay_stop)
	ZEND_FE(vio_input_replaying, arginfo_vio_input_replaying)
	ZEND_FE(vio_read_pixels, arginfo_vio_read_pixels)
	ZEND_FE(vio_save_screenshot, arginfo_vio_save_screenshot)
	ZEND_FE(vio_gpu_info, arginfo_vio_gpu_info)
	ZEND_FE(vio_compare_images, arginfo_vio_compare_images)
	ZEND_FE(vio_save_diff_image, arginfo_vio_save_diff_image)
	ZEND_FE(vio_gamepads, arginfo_vio_gamepads)
	ZEND_FE(vio_gamepad_connected, arginfo_vio_gamepad_connected)
	ZEND_FE(vio_gamepad_name, arginfo_vio_gamepad_name)
	ZEND_FE(vio_gamepad_buttons, arginfo_vio_gamepad_buttons)
	ZEND_FE(vio_gamepad_axes, arginfo_vio_gamepad_axes)
	ZEND_FE(vio_gamepad_triggers, arginfo_vio_gamepad_triggers)
	ZEND_FE(vio_backend_name, arginfo_vio_backend_name)
	ZEND_FE(vio_texture_units, arginfo_vio_texture_units)
	ZEND_FE(vio_backend_count, arginfo_vio_backend_count)
	ZEND_FE(vio_backends, arginfo_vio_backends)
	ZEND_FE(vio_platform, arginfo_vio_platform)
	ZEND_FE(vio_thermal_state, arginfo_vio_thermal_state)
	ZEND_FE(vio_plugins, arginfo_vio_plugins)
	ZEND_FE(vio_plugin_info, arginfo_vio_plugin_info)
	ZEND_FE(vio_texture_load_async, arginfo_vio_texture_load_async)
	ZEND_FE(vio_texture_load_poll, arginfo_vio_texture_load_poll)
	ZEND_FE(vio_font_load_async, arginfo_vio_font_load_async)
	ZEND_FE(vio_font_load_poll, arginfo_vio_font_load_poll)
	ZEND_FE(vio_texture_size, arginfo_vio_texture_size)
	ZEND_FE(vio_viewport, arginfo_vio_viewport)
	ZEND_FE(vio_viewports, arginfo_vio_viewports)
	ZEND_FE(vio_draw_3d, arginfo_vio_draw_3d)
	ZEND_FE(vio_draw_instanced, arginfo_vio_draw_instanced)
	ZEND_FE(vio_render_target, arginfo_vio_render_target)
	ZEND_FE(vio_bind_render_target, arginfo_vio_bind_render_target)
	ZEND_FE(vio_unbind_render_target, arginfo_vio_unbind_render_target)
	ZEND_FE(vio_render_target_texture, arginfo_vio_render_target_texture)
	ZEND_FE(vio_render_target_size, arginfo_vio_render_target_size)
	ZEND_FE(vio_render_target_cubemap, arginfo_vio_render_target_cubemap)
	ZEND_FE(vio_read_render_target, arginfo_vio_read_render_target)
	ZEND_FE(vio_texture_update, arginfo_vio_texture_update)
	ZEND_FE(vio_generate_mipmaps, arginfo_vio_generate_mipmaps)
	ZEND_FE(vio_cubemap, arginfo_vio_cubemap)
	ZEND_FE(vio_bind_cubemap, arginfo_vio_bind_cubemap)
	ZEND_FE(vio_set_window_size, arginfo_vio_set_window_size)
	ZEND_FE(vio_gl_info, arginfo_vio_gl_info)
	ZEND_FE(vio_supports_feature, arginfo_vio_supports_feature)
	ZEND_FE(vio_feature_info, arginfo_vio_feature_info)
	ZEND_FE(vio_create_render_target, arginfo_vio_create_render_target)
	ZEND_FE(vio_set_render_target, arginfo_vio_set_render_target)
	ZEND_FE(vio_destroy_render_target, arginfo_vio_destroy_render_target)
	ZEND_FE(vio_push_render_target, arginfo_vio_push_render_target)
	ZEND_FE(vio_pop_render_target, arginfo_vio_pop_render_target)
	ZEND_FE_END
};
