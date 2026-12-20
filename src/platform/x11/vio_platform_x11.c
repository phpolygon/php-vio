/*
 * php-vio - X11 platform (NATIVE-PLATFORM-PLAN Phase 3, OPEN-ITEMS A3)
 *
 * Linux without GLFW: Xlib windows, keys through the XKB key names (the
 * physical position, independent of the layout - GLFW's mapping), text
 * through XIM / Xutf8LookupString, detectable auto-repeat, mouse buttons and
 * wheels, a grabbed and warped pointer for VIO_CURSOR_DISABLED, monitors and
 * video modes through XRandR (one monitor of the screen size without it),
 * fullscreen through _NET_WM_STATE_FULLSCREEN plus an XRandR mode switch,
 * gamepads through evdev (/dev/input/event*), the Vulkan Xlib surface, and
 * OpenGL through GLX - libGL is opened at run time, so the build needs only
 * the x11 and xrandr headers. The slots keep GLFW's X11 semantics: sizes in
 * pixels, content scale from Xft.dpi, visible windows scaled to it.
 */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "php.h"

#ifdef HAVE_X11

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/Xatom.h>
#include <X11/Xresource.h>
#include <X11/XKBlib.h>
#include <X11/extensions/Xrandr.h>
#include <dlfcn.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <locale.h>
#include <math.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#ifdef HAVE_VULKAN
#define VK_USE_PLATFORM_XLIB_KHR
#include <vulkan/vulkan.h>
#endif

#include "../../../include/vio_platform.h"
#include "../../../include/vio_constants.h"
#include "../../vio_input.h"
#include "../vio_shell.h"
#include "../linux/vio_uri_list.h"
#include "../linux/vio_desktop_linux.h"
#include "../linux/vio_webview_linux.h"
#include <X11/cursorfont.h>

/* ── Display, errors ──────────────────────────────────────────────── */

static Display *x11_dpy;
static int      x11_screen;
static Window   x11_root;
static XContext x11_ctx;
static XIM      x11_im;
static int      x11_error_code;
static Atom     x11_wm_delete, x11_wm_protocols, x11_net_wm_state, x11_net_fullscreen,
                x11_net_max_h, x11_net_max_v, x11_motif_hints, x11_net_workarea, x11_net_active, x11_wm_state;
/* XDND (file drops, protocol version 5) */
static Atom     x11_xdnd_aware, x11_xdnd_enter, x11_xdnd_position, x11_xdnd_status, x11_xdnd_leave, x11_xdnd_drop,
                x11_xdnd_finished, x11_xdnd_selection, x11_xdnd_type_list, x11_xdnd_copy, x11_uri_list;
static struct { Window source; int version; int accept; double x, y; } x11_dnd;
static Cursor   x11_blank_cursor;
static int      x11_randr, x11_randr_event;

/* Xlib's default handler exits the process; a failed GLX rung or a stale
 * window must only be recorded. */
static int x11_error_handler(Display *d, XErrorEvent *e)
{
    (void)d;
    x11_error_code = e->error_code;
    return 0;
}

static int x11_open(void)
{
    if (x11_dpy) return 1;
    XInitThreads();
    x11_dpy = XOpenDisplay(NULL);
    if (!x11_dpy) return 0;
    XSetErrorHandler(x11_error_handler);
    x11_screen = DefaultScreen(x11_dpy);
    x11_root = RootWindow(x11_dpy, x11_screen);
    x11_ctx = XUniqueContext();
    x11_wm_delete      = XInternAtom(x11_dpy, "WM_DELETE_WINDOW", False);
    x11_wm_protocols   = XInternAtom(x11_dpy, "WM_PROTOCOLS", False);
    x11_wm_state       = XInternAtom(x11_dpy, "WM_STATE", False);
    x11_xdnd_aware     = XInternAtom(x11_dpy, "XdndAware", False);
    x11_xdnd_enter     = XInternAtom(x11_dpy, "XdndEnter", False);
    x11_xdnd_position  = XInternAtom(x11_dpy, "XdndPosition", False);
    x11_xdnd_status    = XInternAtom(x11_dpy, "XdndStatus", False);
    x11_xdnd_leave     = XInternAtom(x11_dpy, "XdndLeave", False);
    x11_xdnd_drop      = XInternAtom(x11_dpy, "XdndDrop", False);
    x11_xdnd_finished  = XInternAtom(x11_dpy, "XdndFinished", False);
    x11_xdnd_selection = XInternAtom(x11_dpy, "XdndSelection", False);
    x11_xdnd_type_list = XInternAtom(x11_dpy, "XdndTypeList", False);
    x11_xdnd_copy      = XInternAtom(x11_dpy, "XdndActionCopy", False);
    x11_uri_list       = XInternAtom(x11_dpy, "text/uri-list", False);
    x11_net_wm_state   = XInternAtom(x11_dpy, "_NET_WM_STATE", False);
    x11_net_fullscreen = XInternAtom(x11_dpy, "_NET_WM_STATE_FULLSCREEN", False);
    x11_net_max_h      = XInternAtom(x11_dpy, "_NET_WM_STATE_MAXIMIZED_HORZ", False);
    x11_net_max_v      = XInternAtom(x11_dpy, "_NET_WM_STATE_MAXIMIZED_VERT", False);
    x11_motif_hints    = XInternAtom(x11_dpy, "_MOTIF_WM_HINTS", False);
    x11_net_workarea   = XInternAtom(x11_dpy, "_NET_WORKAREA", False);
    x11_net_active     = XInternAtom(x11_dpy, "_NET_ACTIVE_WINDOW", False);
    Bool supported = False;
    XkbSetDetectableAutoRepeat(x11_dpy, True, &supported);   /* repeats: press, press, ..., release */
    int err_base = 0;
    x11_randr = XRRQueryExtension(x11_dpy, &x11_randr_event, &err_base);
    if (x11_randr) {
        int major = 0, minor = 0;
        XRRQueryVersion(x11_dpy, &major, &minor);
        x11_randr = major > 1 || (major == 1 && minor >= 3);   /* GetScreenResourcesCurrent, primary output */
    }
    XSetLocaleModifiers("");
    x11_im = XOpenIM(x11_dpy, NULL, NULL, NULL);
    char none[1] = { 0 };
    Pixmap pm = XCreateBitmapFromData(x11_dpy, x11_root, none, 1, 1);
    XColor black;
    memset(&black, 0, sizeof(black));
    x11_blank_cursor = XCreatePixmapCursor(x11_dpy, pm, pm, &black, &black, 0, 0);
    XFreePixmap(x11_dpy, pm);
    return 1;
}

/* ── Keyboard: XKB key names -> VIO_KEY_* (GLFW's table) ─────────── */

static short x11_keycodes[256];

static int x11_key_by_name(const char *n)
{
    static const struct { const char *name; int key; } t[] = {
        {"TLDE", VIO_KEY_GRAVE_ACCENT}, {"AE01", VIO_KEY_1}, {"AE02", VIO_KEY_2}, {"AE03", VIO_KEY_3}, {"AE04", VIO_KEY_4},
        {"AE05", VIO_KEY_5}, {"AE06", VIO_KEY_6}, {"AE07", VIO_KEY_7}, {"AE08", VIO_KEY_8}, {"AE09", VIO_KEY_9},
        {"AE10", VIO_KEY_0}, {"AE11", VIO_KEY_MINUS}, {"AE12", VIO_KEY_EQUAL},
        {"AD01", VIO_KEY_Q}, {"AD02", VIO_KEY_W}, {"AD03", VIO_KEY_E}, {"AD04", VIO_KEY_R}, {"AD05", VIO_KEY_T},
        {"AD06", VIO_KEY_Y}, {"AD07", VIO_KEY_U}, {"AD08", VIO_KEY_I}, {"AD09", VIO_KEY_O}, {"AD10", VIO_KEY_P},
        {"AD11", VIO_KEY_LEFT_BRACKET}, {"AD12", VIO_KEY_RIGHT_BRACKET},
        {"AC01", VIO_KEY_A}, {"AC02", VIO_KEY_S}, {"AC03", VIO_KEY_D}, {"AC04", VIO_KEY_F}, {"AC05", VIO_KEY_G},
        {"AC06", VIO_KEY_H}, {"AC07", VIO_KEY_J}, {"AC08", VIO_KEY_K}, {"AC09", VIO_KEY_L}, {"AC10", VIO_KEY_SEMICOLON},
        {"AC11", VIO_KEY_APOSTROPHE},
        {"AB01", VIO_KEY_Z}, {"AB02", VIO_KEY_X}, {"AB03", VIO_KEY_C}, {"AB04", VIO_KEY_V}, {"AB05", VIO_KEY_B},
        {"AB06", VIO_KEY_N}, {"AB07", VIO_KEY_M}, {"AB08", VIO_KEY_COMMA}, {"AB09", VIO_KEY_PERIOD}, {"AB10", VIO_KEY_SLASH},
        {"BKSL", VIO_KEY_BACKSLASH}, {"LSGT", 162 /* WORLD_2 */},
        {"SPCE", VIO_KEY_SPACE}, {"ESC", VIO_KEY_ESCAPE}, {"RTRN", VIO_KEY_ENTER}, {"TAB", VIO_KEY_TAB},
        {"BKSP", VIO_KEY_BACKSPACE}, {"INS", VIO_KEY_INSERT}, {"DELE", VIO_KEY_DELETE},
        {"RGHT", VIO_KEY_RIGHT}, {"LEFT", VIO_KEY_LEFT}, {"DOWN", VIO_KEY_DOWN}, {"UP", VIO_KEY_UP},
        {"PGUP", VIO_KEY_PAGE_UP}, {"PGDN", VIO_KEY_PAGE_DOWN}, {"HOME", VIO_KEY_HOME}, {"END", VIO_KEY_END},
        {"CAPS", VIO_KEY_CAPS_LOCK}, {"SCLK", VIO_KEY_SCROLL_LOCK}, {"NMLK", VIO_KEY_NUM_LOCK},
        {"PRSC", VIO_KEY_PRINT_SCREEN}, {"PAUS", VIO_KEY_PAUSE},
        {"FK01", VIO_KEY_F1}, {"FK02", VIO_KEY_F2}, {"FK03", VIO_KEY_F3}, {"FK04", VIO_KEY_F4}, {"FK05", VIO_KEY_F5},
        {"FK06", VIO_KEY_F6}, {"FK07", VIO_KEY_F7}, {"FK08", VIO_KEY_F8}, {"FK09", VIO_KEY_F9}, {"FK10", VIO_KEY_F10},
        {"FK11", VIO_KEY_F11}, {"FK12", VIO_KEY_F12}, {"FK13", 302}, {"FK14", 303}, {"FK15", 304}, {"FK16", 305},
        {"FK17", 306}, {"FK18", 307}, {"FK19", 308}, {"FK20", 309}, {"FK21", 310}, {"FK22", 311}, {"FK23", 312},
        {"FK24", 313}, {"FK25", 314},
        {"KP0", VIO_KEY_KP_0}, {"KP1", VIO_KEY_KP_1}, {"KP2", VIO_KEY_KP_2}, {"KP3", VIO_KEY_KP_3}, {"KP4", VIO_KEY_KP_4},
        {"KP5", VIO_KEY_KP_5}, {"KP6", VIO_KEY_KP_6}, {"KP7", VIO_KEY_KP_7}, {"KP8", VIO_KEY_KP_8}, {"KP9", VIO_KEY_KP_9},
        {"KPDL", VIO_KEY_KP_DECIMAL}, {"KPDV", VIO_KEY_KP_DIVIDE}, {"KPMU", VIO_KEY_KP_MULTIPLY},
        {"KPSU", VIO_KEY_KP_SUBTRACT}, {"KPAD", VIO_KEY_KP_ADD}, {"KPEN", VIO_KEY_KP_ENTER}, {"KPEQ", VIO_KEY_KP_EQUAL},
        {"LFSH", VIO_KEY_LEFT_SHIFT}, {"LCTL", VIO_KEY_LEFT_CONTROL}, {"LALT", VIO_KEY_LEFT_ALT}, {"LWIN", VIO_KEY_LEFT_SUPER},
        {"RTSH", VIO_KEY_RIGHT_SHIFT}, {"RCTL", VIO_KEY_RIGHT_CONTROL}, {"RALT", VIO_KEY_RIGHT_ALT}, {"LVL3", VIO_KEY_RIGHT_ALT},
        {"MDSW", VIO_KEY_RIGHT_ALT}, {"RWIN", VIO_KEY_RIGHT_SUPER}, {"MENU", VIO_KEY_MENU}, {"COMP", VIO_KEY_MENU},
    };
    for (size_t i = 0; i < sizeof(t) / sizeof(t[0]); i++) if (strncmp(n, t[i].name, XkbKeyNameLength) == 0) return t[i].key;
    return VIO_KEY_UNKNOWN;
}

/* Keycodes XKB has no known name for: the unshifted keysym decides. */
static int x11_key_by_keysym(KeySym ks)
{
    if (ks >= XK_a && ks <= XK_z) return VIO_KEY_A + (int)(ks - XK_a);
    if (ks >= XK_0 && ks <= XK_9) return VIO_KEY_0 + (int)(ks - XK_0);
    switch (ks) {
        case XK_Escape: return VIO_KEY_ESCAPE;       case XK_Return: return VIO_KEY_ENTER;
        case XK_Tab: return VIO_KEY_TAB;             case XK_BackSpace: return VIO_KEY_BACKSPACE;
        case XK_space: return VIO_KEY_SPACE;         case XK_Shift_L: return VIO_KEY_LEFT_SHIFT;
        case XK_Shift_R: return VIO_KEY_RIGHT_SHIFT; case XK_Control_L: return VIO_KEY_LEFT_CONTROL;
        case XK_Control_R: return VIO_KEY_RIGHT_CONTROL; case XK_Alt_L: return VIO_KEY_LEFT_ALT;
        case XK_Alt_R: case XK_ISO_Level3_Shift: return VIO_KEY_RIGHT_ALT;
        case XK_Super_L: return VIO_KEY_LEFT_SUPER;  case XK_Super_R: return VIO_KEY_RIGHT_SUPER;
        case XK_Left: return VIO_KEY_LEFT;           case XK_Right: return VIO_KEY_RIGHT;
        case XK_Up: return VIO_KEY_UP;               case XK_Down: return VIO_KEY_DOWN;
    }
    return VIO_KEY_UNKNOWN;
}

static void x11_keytable_init(void)
{
    for (int i = 0; i < 256; i++) x11_keycodes[i] = VIO_KEY_UNKNOWN;
    XkbDescPtr desc = XkbGetMap(x11_dpy, 0, XkbUseCoreKbd);
    if (desc && XkbGetNames(x11_dpy, XkbKeyNamesMask | XkbKeyAliasesMask, desc) == Success && desc->names) {
        for (int kc = desc->min_key_code; kc <= desc->max_key_code && kc < 256; kc++) {
            char name[XkbKeyNameLength + 1];
            memcpy(name, desc->names->keys[kc].name, XkbKeyNameLength);
            name[XkbKeyNameLength] = 0;
            int key = x11_key_by_name(name);
            /* an alias (e.g. "LatQ" for AD01) names the real key */
            for (int a = 0; key == VIO_KEY_UNKNOWN && a < desc->names->num_key_aliases; a++) {
                if (strncmp(desc->names->key_aliases[a].real, name, XkbKeyNameLength) == 0) {
                    char alias[XkbKeyNameLength + 1];
                    memcpy(alias, desc->names->key_aliases[a].alias, XkbKeyNameLength);
                    alias[XkbKeyNameLength] = 0;
                    key = x11_key_by_name(alias);
                }
            }
            x11_keycodes[kc] = (short)key;
        }
        XkbFreeNames(desc, XkbKeyNamesMask | XkbKeyAliasesMask, True);
    }
    if (desc) XkbFreeKeyboard(desc, 0, True);
    for (int kc = 8; kc < 256; kc++) {
        if (x11_keycodes[kc] != VIO_KEY_UNKNOWN) continue;
        x11_keycodes[kc] = (short)x11_key_by_keysym(XkbKeycodeToKeysym(x11_dpy, (KeyCode)kc, 0, 0));
    }
}

static int x11_mods(unsigned int state)
{
    int m = 0;
    if (state & ShiftMask)   m |= VIO_MOD_SHIFT;
    if (state & ControlMask) m |= VIO_MOD_CONTROL;
    if (state & Mod1Mask)    m |= VIO_MOD_ALT;
    if (state & Mod4Mask)    m |= VIO_MOD_SUPER;
    if (state & LockMask)    m |= VIO_MOD_CAPS_LOCK;
    if (state & Mod2Mask)    m |= VIO_MOD_NUM_LOCK;
    return m;
}

/* ── GLX (libGL at run time) ──────────────────────────────────────── */

typedef struct __GLXFBConfigRec *x11_GLXFBConfig;
typedef struct __GLXcontextRec  *x11_GLXContext;
typedef x11_GLXFBConfig *(*x11_glXChooseFBConfig_t)(Display *, int, const int *, int *);
typedef XVisualInfo *(*x11_glXGetVisualFromFBConfig_t)(Display *, x11_GLXFBConfig);
typedef x11_GLXContext (*x11_glXCreateContextAttribsARB_t)(Display *, x11_GLXFBConfig, x11_GLXContext, Bool, const int *);
typedef x11_GLXContext (*x11_glXCreateNewContext_t)(Display *, x11_GLXFBConfig, int, x11_GLXContext, Bool);
typedef Bool (*x11_glXMakeCurrent_t)(Display *, Drawable, x11_GLXContext);
typedef void (*x11_glXDestroyContext_t)(Display *, x11_GLXContext);
typedef void (*x11_glXSwapBuffers_t)(Display *, Drawable);
typedef void *(*x11_glXGetProcAddress_t)(const unsigned char *);
typedef void (*x11_glXSwapIntervalEXT_t)(Display *, Drawable, int);
typedef int  (*x11_glXSwapIntervalMESA_t)(unsigned int);
typedef int  (*x11_glXSwapIntervalSGI_t)(int);
typedef x11_GLXContext (*x11_glXGetCurrentContext_t)(void);
typedef Drawable (*x11_glXGetCurrentDrawable_t)(void);

#define X11_GLX_RGBA_TYPE           0x8014
#define X11_GLX_X_RENDERABLE        0x8012
#define X11_GLX_DRAWABLE_TYPE       0x8010
#define X11_GLX_WINDOW_BIT          0x0001
#define X11_GLX_RENDER_TYPE         0x8011
#define X11_GLX_RGBA_BIT            0x0001
#define X11_GLX_X_VISUAL_TYPE       0x22
#define X11_GLX_TRUE_COLOR          0x8002
#define X11_GLX_DOUBLEBUFFER        5
#define X11_GLX_RED_SIZE            8
#define X11_GLX_GREEN_SIZE          9
#define X11_GLX_BLUE_SIZE           10
#define X11_GLX_ALPHA_SIZE          11
#define X11_GLX_DEPTH_SIZE          12
#define X11_GLX_STENCIL_SIZE        13
#define X11_GLX_SAMPLE_BUFFERS      100000
#define X11_GLX_SAMPLES             100001
#define X11_GLX_CONTEXT_MAJOR       0x2091
#define X11_GLX_CONTEXT_MINOR       0x2092
#define X11_GLX_CONTEXT_PROFILE     0x9126
#define X11_GLX_CONTEXT_CORE_BIT    0x0001

static void *x11_libgl;
static struct {
    x11_glXChooseFBConfig_t          ChooseFBConfig;
    x11_glXGetVisualFromFBConfig_t   GetVisualFromFBConfig;
    x11_glXCreateContextAttribsARB_t CreateContextAttribsARB;
    x11_glXCreateNewContext_t        CreateNewContext;
    x11_glXMakeCurrent_t             MakeCurrent;
    x11_glXDestroyContext_t          DestroyContext;
    x11_glXSwapBuffers_t             SwapBuffers;
    x11_glXGetProcAddress_t          GetProcAddress;
    x11_glXSwapIntervalEXT_t         SwapIntervalEXT;
    x11_glXSwapIntervalMESA_t        SwapIntervalMESA;
    x11_glXSwapIntervalSGI_t         SwapIntervalSGI;
    x11_glXGetCurrentContext_t       GetCurrentContext;
    x11_glXGetCurrentDrawable_t      GetCurrentDrawable;
} glx;

static int x11_glx_load(void)
{
    if (x11_libgl) return 1;
    x11_libgl = dlopen("libGL.so.1", RTLD_LAZY | RTLD_GLOBAL);
    if (!x11_libgl) x11_libgl = dlopen("libGL.so", RTLD_LAZY | RTLD_GLOBAL);
    if (!x11_libgl) return 0;
    glx.ChooseFBConfig        = (x11_glXChooseFBConfig_t)dlsym(x11_libgl, "glXChooseFBConfig");
    glx.GetVisualFromFBConfig = (x11_glXGetVisualFromFBConfig_t)dlsym(x11_libgl, "glXGetVisualFromFBConfig");
    glx.CreateNewContext      = (x11_glXCreateNewContext_t)dlsym(x11_libgl, "glXCreateNewContext");
    glx.MakeCurrent           = (x11_glXMakeCurrent_t)dlsym(x11_libgl, "glXMakeCurrent");
    glx.DestroyContext        = (x11_glXDestroyContext_t)dlsym(x11_libgl, "glXDestroyContext");
    glx.SwapBuffers           = (x11_glXSwapBuffers_t)dlsym(x11_libgl, "glXSwapBuffers");
    glx.GetCurrentContext     = (x11_glXGetCurrentContext_t)dlsym(x11_libgl, "glXGetCurrentContext");
    glx.GetCurrentDrawable    = (x11_glXGetCurrentDrawable_t)dlsym(x11_libgl, "glXGetCurrentDrawable");
    glx.GetProcAddress        = (x11_glXGetProcAddress_t)dlsym(x11_libgl, "glXGetProcAddressARB");
    if (!glx.GetProcAddress) glx.GetProcAddress = (x11_glXGetProcAddress_t)dlsym(x11_libgl, "glXGetProcAddress");
    if (!glx.ChooseFBConfig || !glx.GetVisualFromFBConfig || !glx.MakeCurrent || !glx.SwapBuffers || !glx.GetProcAddress) {
        dlclose(x11_libgl);
        x11_libgl = NULL;
        return 0;
    }
    glx.CreateContextAttribsARB = (x11_glXCreateContextAttribsARB_t)glx.GetProcAddress((const unsigned char *)"glXCreateContextAttribsARB");
    glx.SwapIntervalEXT  = (x11_glXSwapIntervalEXT_t)glx.GetProcAddress((const unsigned char *)"glXSwapIntervalEXT");
    glx.SwapIntervalMESA = (x11_glXSwapIntervalMESA_t)glx.GetProcAddress((const unsigned char *)"glXSwapIntervalMESA");
    glx.SwapIntervalSGI  = (x11_glXSwapIntervalSGI_t)glx.GetProcAddress((const unsigned char *)"glXSwapIntervalSGI");
    return 1;
}

static void *x11_gl_get_proc_address(const char *name)
{
    if (!x11_glx_load()) return NULL;
    void *p = glx.GetProcAddress((const unsigned char *)name);
    return p ? p : dlsym(x11_libgl, name);
}

static x11_GLXFBConfig x11_choose_fbconfig(int samples)
{
    if (!x11_glx_load()) return NULL;
    for (int pass = 0; pass < 2; pass++) {
        int ms = pass == 0 && samples > 1;
        int attrs[] = {
            X11_GLX_X_RENDERABLE, True, X11_GLX_DRAWABLE_TYPE, X11_GLX_WINDOW_BIT, X11_GLX_RENDER_TYPE, X11_GLX_RGBA_BIT,
            X11_GLX_X_VISUAL_TYPE, X11_GLX_TRUE_COLOR, X11_GLX_DOUBLEBUFFER, True,
            X11_GLX_RED_SIZE, 8, X11_GLX_GREEN_SIZE, 8, X11_GLX_BLUE_SIZE, 8, X11_GLX_ALPHA_SIZE, 8,
            X11_GLX_DEPTH_SIZE, 24, X11_GLX_STENCIL_SIZE, 8,
            X11_GLX_SAMPLE_BUFFERS, ms ? 1 : 0, X11_GLX_SAMPLES, ms ? samples : 0,
            None
        };
        int n = 0;
        x11_GLXFBConfig *list = glx.ChooseFBConfig(x11_dpy, x11_screen, attrs, &n);
        if (list && n > 0) {
            x11_GLXFBConfig c = list[0];
            XFree(list);
            return c;
        }
        if (list) XFree(list);
        if (!ms) break;
    }
    return NULL;
}

/* ── Window state ─────────────────────────────────────────────────── */

typedef struct _vio_x11_window {
    Window           win;
    Colormap         cmap;
    XIC              ic;
    int              ic_callbacks;   /* ic reports the composition (vio_on_preedit), else the IM draws it */
    int              ic_wanted;      /* the app drew the composition when ic was made */
    x11_GLXContext   glrc;
    int              should_close;
    int              headless;
    int              decorated;
    int              auto_iconify;
    int              cursor_mode;
    double           cursor_x, cursor_y;     /* virtual position while DISABLED */
    int              warp_x, warp_y;
    int              fb_w, fb_h;
    int              monitor;                /* fullscreen monitor index, -1 windowed */
    RRCrtc           saved_crtc;
    RRMode           saved_mode;
    unsigned char    keys_down[256];
    Cursor           cursor;                 /* client cursor, 0 = parent's */
    unsigned int    *pre;                    /* IME composition (codepoints), XIM preedit callbacks */
    int              pre_n, pre_cap, pre_caret;
    int              ime_off;
    XIMCallback      pre_cb[4];              /* start, done, draw, caret: client_data = this window */
    int              cursor_owned;           /* from an image: XFreeCursor */
    int              min_w, min_h, max_w, max_h, aspect_num, aspect_den;   /* 0 = none */
    vio_input_state *input;
} vio_x11_window;

static vio_input_state *x11_input(vio_x11_window *w)
{
    return (w && w->input && !w->input->replaying) ? w->input : NULL;
}

/* ── Monitors (XRandR) ────────────────────────────────────────────── */

#define X11_MAX_MONITORS 16

typedef struct {
    RROutput output;
    RRCrtc   crtc;
    int      x, y, w, h;
    char     name[128];
    int      primary;
} x11_monitor;

static x11_monitor x11_monitors[X11_MAX_MONITORS];
static int         x11_monitor_n;

static void x11_monitors_refresh(void)
{
    x11_monitor_n = 0;
    if (!x11_open()) return;
    if (x11_randr) {
        XRRScreenResources *sr = XRRGetScreenResourcesCurrent(x11_dpy, x11_root);
        RROutput primary = XRRGetOutputPrimary(x11_dpy, x11_root);
        for (int i = 0; sr && i < sr->noutput && x11_monitor_n < X11_MAX_MONITORS; i++) {
            XRROutputInfo *oi = XRRGetOutputInfo(x11_dpy, sr, sr->outputs[i]);
            if (oi && oi->connection == RR_Connected && oi->crtc) {
                XRRCrtcInfo *ci = XRRGetCrtcInfo(x11_dpy, sr, oi->crtc);
                if (ci && ci->width > 0 && ci->height > 0) {
                    x11_monitor *m = &x11_monitors[x11_monitor_n++];
                    memset(m, 0, sizeof(*m));
                    m->output = sr->outputs[i];
                    m->crtc = oi->crtc;
                    m->x = ci->x; m->y = ci->y;
                    m->w = (int)ci->width; m->h = (int)ci->height;
                    snprintf(m->name, sizeof(m->name), "%s", oi->name ? oi->name : "");
                    m->primary = sr->outputs[i] == primary;
                }
                if (ci) XRRFreeCrtcInfo(ci);
            }
            if (oi) XRRFreeOutputInfo(oi);
        }
        if (sr) XRRFreeScreenResources(sr);
    }
    if (x11_monitor_n == 0) {   /* no RandR outputs (Xvfb, old servers): the screen is the monitor */
        x11_monitor *m = &x11_monitors[x11_monitor_n++];
        memset(m, 0, sizeof(*m));
        m->w = DisplayWidth(x11_dpy, x11_screen);
        m->h = DisplayHeight(x11_dpy, x11_screen);
        snprintf(m->name, sizeof(m->name), "Display");
        m->primary = 1;
    }
    /* primary first, as GLFW orders them */
    for (int i = 1; i < x11_monitor_n; i++) {
        if (x11_monitors[i].primary) {
            x11_monitor t = x11_monitors[0];
            x11_monitors[0] = x11_monitors[i];
            x11_monitors[i] = t;
            break;
        }
    }
    if (!x11_monitors[0].primary) x11_monitors[0].primary = 1;
}

static int x11_monitor_count(void)
{
    x11_monitors_refresh();
    return x11_monitor_n;
}

static int x11_primary_monitor(void)
{
    x11_monitors_refresh();
    return x11_monitor_n > 0 ? 0 : -1;
}

static float x11_content_scale_value(void)
{
    float dpi = 96.0f;
    if (!x11_open()) return 1.0f;
    char *rms = XResourceManagerString(x11_dpy);
    if (rms) {
        XrmInitialize();
        XrmDatabase db = XrmGetStringDatabase(rms);
        if (db) {
            XrmValue value;
            char *type = NULL;
            if (XrmGetResource(db, "Xft.dpi", "Xft.Dpi", &type, &value) && type && strcmp(type, "String") == 0) {
                dpi = (float)atof(value.addr);
            }
            XrmDestroyDatabase(db);
        }
    }
    return dpi > 0.0f ? dpi / 96.0f : 1.0f;
}

static int x11_mode_refresh(const XRRModeInfo *mi)
{
    if (!mi->hTotal || !mi->vTotal) return 0;
    return (int)lround((double)mi->dotClock / ((double)mi->hTotal * (double)mi->vTotal));
}

static void x11_fill_bits(vio_video_mode *m)
{
    int depth = DefaultDepth(x11_dpy, x11_screen);
    int c = depth >= 24 ? 8 : depth == 16 ? 5 : depth / 3;
    m->red_bits = c;
    m->green_bits = depth == 16 ? 6 : c;
    m->blue_bits = c;
}

static int x11_monitor_desc(int index, vio_monitor_desc *out)
{
    memset(out, 0, sizeof(*out));
    x11_monitors_refresh();
    if (index < 0 || index >= x11_monitor_n) return -1;
    x11_monitor *m = &x11_monitors[index];
    snprintf(out->name, sizeof(out->name), "%s", m->name);
    out->x = m->x; out->y = m->y;
    out->work_x = m->x; out->work_y = m->y; out->work_width = m->w; out->work_height = m->h;
    /* the desktop's work area, intersected with the monitor */
    Atom type;
    int format;
    unsigned long n = 0, after = 0;
    unsigned char *data = NULL;
    if (XGetWindowProperty(x11_dpy, x11_root, x11_net_workarea, 0, 4, False, XA_CARDINAL,
                           &type, &format, &n, &after, &data) == Success && data && n >= 4 && format == 32) {
        long *wa = (long *)data;
        int x0 = (int)wa[0] > m->x ? (int)wa[0] : m->x;
        int y0 = (int)wa[1] > m->y ? (int)wa[1] : m->y;
        int x1 = (int)(wa[0] + wa[2]) < m->x + m->w ? (int)(wa[0] + wa[2]) : m->x + m->w;
        int y1 = (int)(wa[1] + wa[3]) < m->y + m->h ? (int)(wa[1] + wa[3]) : m->y + m->h;
        if (x1 > x0 && y1 > y0) { out->work_x = x0; out->work_y = y0; out->work_width = x1 - x0; out->work_height = y1 - y0; }
    }
    if (data) XFree(data);
    out->scale_x = out->scale_y = x11_content_scale_value();
    out->mode.width = m->w;
    out->mode.height = m->h;
    out->mode.refresh_hz = 60;
    x11_fill_bits(&out->mode);
    if (x11_randr && m->crtc) {
        XRRScreenResources *sr = XRRGetScreenResourcesCurrent(x11_dpy, x11_root);
        XRRCrtcInfo *ci = sr ? XRRGetCrtcInfo(x11_dpy, sr, m->crtc) : NULL;
        for (int i = 0; ci && i < sr->nmode; i++) {
            if (sr->modes[i].id == ci->mode) out->mode.refresh_hz = x11_mode_refresh(&sr->modes[i]);
        }
        if (ci) XRRFreeCrtcInfo(ci);
        if (sr) XRRFreeScreenResources(sr);
    }
    out->primary = m->primary;
    return 0;
}

static int x11_mode_cmp(const void *a, const void *b)
{
    const vio_video_mode *x = (const vio_video_mode *)a, *y = (const vio_video_mode *)b;
    long ax = (long)x->width * x->height, ay = (long)y->width * y->height;
    if (ax != ay) return ax < ay ? -1 : 1;
    if (x->width != y->width) return x->width - y->width;
    return x->refresh_hz - y->refresh_hz;
}

static int x11_video_modes(int index, vio_video_mode *out, int max)
{
    x11_monitors_refresh();
    if (index < 0 || index >= x11_monitor_n || max <= 0) return 0;
    x11_monitor *m = &x11_monitors[index];
    int n = 0;
    if (x11_randr && m->output) {
        XRRScreenResources *sr = XRRGetScreenResourcesCurrent(x11_dpy, x11_root);
        XRROutputInfo *oi = sr ? XRRGetOutputInfo(x11_dpy, sr, m->output) : NULL;
        for (int i = 0; oi && i < oi->nmode && n < max; i++) {
            for (int k = 0; k < sr->nmode; k++) {
                const XRRModeInfo *mi = &sr->modes[k];
                if (mi->id != oi->modes[i] || (mi->modeFlags & RR_Interlace)) continue;
                vio_video_mode v;
                v.width = (int)mi->width; v.height = (int)mi->height; v.refresh_hz = x11_mode_refresh(mi);
                x11_fill_bits(&v);
                int dup = 0;
                for (int d = 0; d < n && !dup; d++) dup = memcmp(&out[d], &v, sizeof(v)) == 0;
                if (!dup) out[n++] = v;
            }
        }
        if (oi) XRRFreeOutputInfo(oi);
        if (sr) XRRFreeScreenResources(sr);
    }
    if (n == 0) {
        vio_monitor_desc md;
        if (x11_monitor_desc(index, &md) == 0) out[n++] = md.mode;
    }
    qsort(out, (size_t)n, sizeof(out[0]), x11_mode_cmp);
    return n;
}

/* ── Window lifecycle ─────────────────────────────────────────────── */

static int x11_keytable_ready;

/* ── IME composition: XIM preedit callbacks (DESKTOP-APP-PLAN Phase 3b) ── */

static void x11_pre_report(vio_x11_window *w)
{
    char *u = (char *)malloc((size_t)w->pre_n * 4 + 1);
    if (!u) return;
    size_t k = 0;
    for (int i = 0; i < w->pre_n; i++) {   /* UTF-32 -> UTF-8 */
        unsigned int c = w->pre[i];
        if (c < 0x80) u[k++] = (char)c;
        else if (c < 0x800) { u[k++] = (char)(0xC0 | (c >> 6)); u[k++] = (char)(0x80 | (c & 0x3F)); }
        else if (c < 0x10000) { u[k++] = (char)(0xE0 | (c >> 12)); u[k++] = (char)(0x80 | ((c >> 6) & 0x3F)); u[k++] = (char)(0x80 | (c & 0x3F)); }
        else { u[k++] = (char)(0xF0 | (c >> 18)); u[k++] = (char)(0x80 | ((c >> 12) & 0x3F)); u[k++] = (char)(0x80 | ((c >> 6) & 0x3F)); u[k++] = (char)(0x80 | (c & 0x3F)); }
    }
    u[k] = 0;
    int caret = w->pre_caret < 0 ? 0 : (w->pre_caret > w->pre_n ? w->pre_n : w->pre_caret);
    vio_input_preedit_event(w->input, u, w->pre_n ? caret : 0, w->pre_n ? caret : 0);
    free(u);
}

static int x11_pre_start(XIC ic, XPointer data, XPointer call)
{
    (void)ic; (void)call;
    vio_x11_window *w = (vio_x11_window *)data;
    w->pre_n = 0;
    w->pre_caret = 0;
    return -1;   /* no length limit */
}

static void x11_pre_done(XIC ic, XPointer data, XPointer call)
{
    (void)ic; (void)call;
    vio_x11_window *w = (vio_x11_window *)data;
    if (w->pre_n) { w->pre_n = 0; vio_input_preedit_event(w->input, "", 0, 0); }
}

/* replace chg_length characters at chg_first with the callback's text */
static void x11_pre_draw(XIC ic, XPointer data, XPointer call)
{
    (void)ic;
    vio_x11_window *w = (vio_x11_window *)data;
    XIMPreeditDrawCallbackStruct *d = (XIMPreeditDrawCallbackStruct *)call;
    if (!d) return;
    unsigned int ins[256];
    int ins_n = 0;
    if (d->text) {
        if (d->text->encoding_is_wchar) {
            for (int i = 0; i < d->text->length && ins_n < 256 && d->text->string.wide_char; i++) ins[ins_n++] = (unsigned int)d->text->string.wide_char[i];
        } else if (d->text->string.multi_byte) {   /* the locale's multibyte text */
            wchar_t wc[256];
            size_t n = mbstowcs(wc, d->text->string.multi_byte, 256);
            for (size_t i = 0; n != (size_t)-1 && i < n && ins_n < 256; i++) ins[ins_n++] = (unsigned int)wc[i];
        }
    }
    int first = d->chg_first < 0 ? 0 : (d->chg_first > w->pre_n ? w->pre_n : d->chg_first);
    int del = d->chg_length < 0 ? 0 : (first + d->chg_length > w->pre_n ? w->pre_n - first : d->chg_length);
    int n = w->pre_n - del + ins_n;
    if (n > w->pre_cap) {
        unsigned int *g = (unsigned int *)realloc(w->pre, (size_t)n * sizeof(unsigned int));
        if (!g) return;
        w->pre = g;
        w->pre_cap = n;
    }
    memmove(w->pre + first + ins_n, w->pre + first + del, (size_t)(w->pre_n - first - del) * sizeof(unsigned int));
    memcpy(w->pre + first, ins, (size_t)ins_n * sizeof(unsigned int));
    w->pre_n = n;
    w->pre_caret = d->caret;
    x11_pre_report(w);
}

static void x11_pre_caret(XIC ic, XPointer data, XPointer call)
{
    (void)ic;
    vio_x11_window *w = (vio_x11_window *)data;
    XIMPreeditCaretCallbackStruct *c = (XIMPreeditCaretCallbackStruct *)call;
    if (!c) return;
    if (c->direction == XIMAbsolutePosition) w->pre_caret = c->position;
    else if (c->direction == XIMForwardChar) w->pre_caret++;
    else if (c->direction == XIMBackwardChar) w->pre_caret--;
    x11_pre_report(w);
}

/* Whether the app draws the composition (vio_on_preedit). */
static int x11_app_draws_preedit(vio_x11_window *w)
{
    return w->input && w->input->has_window_cb[VIO_WINDOW_CB_PREEDIT];
}

/* An input context with preedit callbacks when the app draws the composition
 * and the input method offers them, else one where the input method shows it. */
static XIC x11_create_ic(vio_x11_window *w)
{
    XIMStyles *styles = NULL;
    int callbacks = 0;
    w->ic_callbacks = 0;
    w->ic_wanted = x11_app_draws_preedit(w);
    if (x11_app_draws_preedit(w) && !XGetIMValues(x11_im, XNQueryInputStyle, &styles, NULL) && styles) {
        for (int i = 0; i < styles->count_styles; i++)
            if (styles->supported_styles[i] == (XIMPreeditCallbacks | XIMStatusNothing)) callbacks = 1;
        XFree(styles);
    }
    if (callbacks) {
        w->pre_cb[0].client_data = (XPointer)w; w->pre_cb[0].callback = (XIMProc)(void *)x11_pre_start;
        w->pre_cb[1].client_data = (XPointer)w; w->pre_cb[1].callback = (XIMProc)x11_pre_done;
        w->pre_cb[2].client_data = (XPointer)w; w->pre_cb[2].callback = (XIMProc)x11_pre_draw;
        w->pre_cb[3].client_data = (XPointer)w; w->pre_cb[3].callback = (XIMProc)x11_pre_caret;
        XVaNestedList attrs = XVaCreateNestedList(0, XNPreeditStartCallback, &w->pre_cb[0], XNPreeditDoneCallback, &w->pre_cb[1],
                                                  XNPreeditDrawCallback, &w->pre_cb[2], XNPreeditCaretCallback, &w->pre_cb[3], NULL);
        XIC ic = XCreateIC(x11_im, XNInputStyle, XIMPreeditCallbacks | XIMStatusNothing, XNClientWindow, w->win,
                           XNFocusWindow, w->win, XNPreeditAttributes, attrs, NULL);
        XFree(attrs);
        if (ic) { w->ic_callbacks = 1; return ic; }
    }
    return XCreateIC(x11_im, XNInputStyle, XIMPreeditNothing | XIMStatusNothing, XNClientWindow, w->win, XNFocusWindow, w->win, NULL);
}

static int x11_set_ime_rect(vio_window_handle h, int x, int y, int width, int height)
{
    vio_x11_window *w = (vio_x11_window *)h;
    if (!w || !w->ic) return w != NULL;
    (void)width;
    XPoint spot = { (short)x, (short)(y + height) };   /* the baseline below the text */
    XVaNestedList attrs = XVaCreateNestedList(0, XNSpotLocation, &spot, NULL);
    XSetICValues(w->ic, XNPreeditAttributes, attrs, NULL);   /* honoured by input methods that place their window */
    XFree(attrs);
    return 1;
}

static int x11_set_ime_enabled(vio_window_handle h, int enabled)
{
    vio_x11_window *w = (vio_x11_window *)h;
    if (!w) return 0;
    w->ime_off = !enabled;
    if (w->ic) {
        if (enabled) XSetICFocus(w->ic);
        else { XUnsetICFocus(w->ic); if (w->pre_n) { w->pre_n = 0; vio_input_preedit_event(w->input, "", 0, 0); } }
    }
    return 1;
}
static Cursor x11_shape_cursor[VIO_PLATFORM_SHAPE_COUNT];   /* shared standard cursors */

static int x11_init(void)
{
    if (!x11_open()) return 0;   /* no display yet (MINIT without DISPLAY): create_window tries again */
    if (!x11_keytable_ready) {
        x11_keytable_init();
        x11_keytable_ready = 1;
    }
    return 1;
}

static void x11_clip_shutdown(void);

static void x11_shutdown(void)
{
    if (!x11_dpy) return;
    x11_clip_shutdown();
    if (x11_im) { XCloseIM(x11_im); x11_im = NULL; }
    if (x11_blank_cursor) { XFreeCursor(x11_dpy, x11_blank_cursor); x11_blank_cursor = 0; }
    for (int i = 0; i < VIO_PLATFORM_SHAPE_COUNT; i++) if (x11_shape_cursor[i]) { XFreeCursor(x11_dpy, x11_shape_cursor[i]); x11_shape_cursor[i] = 0; }
    XCloseDisplay(x11_dpy);
    x11_dpy = NULL;
    x11_keytable_ready = 0;
}

static void x11_set_decorations(vio_x11_window *w, int on)
{
    struct { unsigned long flags, functions, decorations; long input_mode; unsigned long status; } hints;
    memset(&hints, 0, sizeof(hints));
    hints.flags = 2;   /* MWM_HINTS_DECORATIONS */
    hints.decorations = on ? 1 : 0;
    XChangeProperty(x11_dpy, w->win, x11_motif_hints, x11_motif_hints, 32, PropModeReplace,
                    (unsigned char *)&hints, sizeof(hints) / sizeof(long));
}

static void x11_wait_mapped(vio_x11_window *w)
{
    XEvent ev;
    for (int i = 0; i < 200; i++) {   /* at most ~1 s: a window manager may be slow to map */
        if (XCheckTypedWindowEvent(x11_dpy, w->win, MapNotify, &ev)) return;
        struct timespec ts = { 0, 5 * 1000 * 1000 };
        nanosleep(&ts, NULL);
    }
}

static vio_window_handle x11_create_window(vio_config *cfg, const char *backend_name)
{
    {
        if (!x11_init()) {
            php_error_docref(NULL, E_WARNING, "X11: cannot open display \"%s\"", getenv("DISPLAY") ? getenv("DISPLAY") : "");
            return NULL;
        }
    }
    vio_x11_window *w = (vio_x11_window *)calloc(1, sizeof(vio_x11_window));
    if (!w) return NULL;
    w->headless = cfg->headless;
    w->decorated = !cfg->headless;
    w->monitor = -1;
    w->fb_w = w->fb_h = -1;

    int width  = cfg->width  > 0 ? cfg->width  : 800;
    int height = cfg->height > 0 ? cfg->height : 600;
    if (!cfg->headless) {   /* GLFW_SCALE_TO_MONITOR */
        float s = x11_content_scale_value();
        width = (int)lroundf((float)width * s);
        height = (int)lroundf((float)height * s);
    }

    int is_gl = backend_name && strcmp(backend_name, "opengl") == 0;
    x11_GLXFBConfig fbc = NULL;
    Visual *visual = DefaultVisual(x11_dpy, x11_screen);
    int depth = DefaultDepth(x11_dpy, x11_screen);
    XVisualInfo *vi = NULL;
    if (is_gl) {
        fbc = x11_choose_fbconfig(cfg->samples);
        vi = fbc ? glx.GetVisualFromFBConfig(x11_dpy, fbc) : NULL;
        if (!vi) {
            php_error_docref(NULL, E_WARNING, "X11: no GLX framebuffer configuration (RGBA8, depth 24, stencil 8)");
            free(w);
            return NULL;
        }
        visual = vi->visual;
        depth = vi->depth;
    }
    w->cmap = XCreateColormap(x11_dpy, x11_root, visual, AllocNone);
    XSetWindowAttributes swa;
    memset(&swa, 0, sizeof(swa));
    swa.colormap = w->cmap;
    swa.border_pixel = 0;
    swa.event_mask = StructureNotifyMask | KeyPressMask | KeyReleaseMask | PointerMotionMask | ButtonPressMask |
                     ButtonReleaseMask | EnterWindowMask | LeaveWindowMask | FocusChangeMask | ExposureMask |
                     PropertyChangeMask;
    x11_error_code = 0;
    w->win = XCreateWindow(x11_dpy, x11_root, 0, 0, (unsigned)width, (unsigned)height, 0, depth, InputOutput, visual,
                           CWBorderPixel | CWColormap | CWEventMask, &swa);
    if (vi) XFree(vi);
    XSync(x11_dpy, False);
    if (!w->win || x11_error_code) {
        php_error_docref(NULL, E_WARNING, "X11: XCreateWindow failed (error %d)", x11_error_code);
        if (w->cmap) XFreeColormap(x11_dpy, w->cmap);
        free(w);
        return NULL;
    }
    XSaveContext(x11_dpy, w->win, x11_ctx, (XPointer)w);
    XSetWMProtocols(x11_dpy, w->win, &x11_wm_delete, 1);
    {
        Atom version = 5;   /* XdndAware: file drops */
        XChangeProperty(x11_dpy, w->win, x11_xdnd_aware, XA_ATOM, 32, PropModeReplace, (unsigned char *)&version, 1);
    }
    const char *title = cfg->title ? cfg->title : "php-vio";
    Xutf8SetWMProperties(x11_dpy, w->win, title, title, NULL, 0, NULL, NULL, NULL);
    if (!w->decorated) x11_set_decorations(w, 0);
    if (x11_im) {
        w->ic = x11_create_ic(w);
        if (w->ic) {
            unsigned long filter = 0;
            if (XGetICValues(w->ic, XNFilterEvents, &filter, NULL) == NULL) {
                XSelectInput(x11_dpy, w->win, swa.event_mask | (long)filter);
            }
        }
    }

    if (is_gl) {
        if (glx.CreateContextAttribsARB) {
            static const int ladder[][2] = { {4, 6}, {4, 5}, {4, 3}, {4, 1}, {3, 3}, {3, 2}, {3, 1}, {3, 0} };
            for (size_t i = 0; i < sizeof(ladder) / sizeof(ladder[0]) && !w->glrc; i++) {
                int core = ladder[i][0] * 10 + ladder[i][1] >= 32;
                int attrs[] = {
                    X11_GLX_CONTEXT_MAJOR, ladder[i][0], X11_GLX_CONTEXT_MINOR, ladder[i][1],
                    core ? X11_GLX_CONTEXT_PROFILE : None, X11_GLX_CONTEXT_CORE_BIT, None
                };
                x11_error_code = 0;
                w->glrc = glx.CreateContextAttribsARB(x11_dpy, fbc, cfg->gl_share ? ((vio_x11_window *)cfg->gl_share)->glrc : NULL, True, attrs);
                XSync(x11_dpy, False);
                if (x11_error_code && w->glrc) { glx.DestroyContext(x11_dpy, w->glrc); w->glrc = NULL; }
            }
        }
        if (!w->glrc && glx.CreateNewContext) w->glrc = glx.CreateNewContext(x11_dpy, fbc, X11_GLX_RGBA_TYPE, cfg->gl_share ? ((vio_x11_window *)cfg->gl_share)->glrc : NULL, True);
        int ok = w->glrc && glx.MakeCurrent(x11_dpy, w->win, w->glrc);
        if (ok) {
            /* the floor is 3.0, like GLFW's ladder */
            typedef const unsigned char *(*x11_glGetString_t)(unsigned int);
            x11_glGetString_t gs = (x11_glGetString_t)x11_gl_get_proc_address("glGetString");
            const char *ver = gs ? (const char *)gs(0x1F02) : NULL;
            ok = ver && atoi(ver) >= 3;
        }
        if (!ok) {
            php_error_docref(NULL, E_WARNING, "X11: no OpenGL context >= 3.0 available");
            if (w->glrc) { glx.MakeCurrent(x11_dpy, None, NULL); glx.DestroyContext(x11_dpy, w->glrc); }
            if (w->ic) XDestroyIC(w->ic);
            XDeleteContext(x11_dpy, w->win, x11_ctx);
            XDestroyWindow(x11_dpy, w->win);
            XFreeColormap(x11_dpy, w->cmap);
            free(w);
            return NULL;
        }
        if (glx.SwapIntervalEXT) glx.SwapIntervalEXT(x11_dpy, w->win, cfg->vsync ? 1 : 0);
        else if (glx.SwapIntervalMESA) glx.SwapIntervalMESA(cfg->vsync ? 1 : 0);
        else if (glx.SwapIntervalSGI && cfg->vsync) glx.SwapIntervalSGI(1);
    }

    if (!cfg->headless) {
        /* centre on the primary monitor */
        vio_monitor_desc md;
        if (x11_monitor_desc(0, &md) == 0) {
            XMoveWindow(x11_dpy, w->win, md.work_x + (md.work_width - width) / 2, md.work_y + (md.work_height - height) / 2);
        }
        XMapRaised(x11_dpy, w->win);
        x11_wait_mapped(w);
    }
    XFlush(x11_dpy);
    w->fb_w = width;
    w->fb_h = height;
    return w;
}

static void x11_restore_mode(vio_x11_window *w)
{
    if (!w->saved_crtc || !x11_randr) return;
    XRRScreenResources *sr = XRRGetScreenResourcesCurrent(x11_dpy, x11_root);
    XRRCrtcInfo *ci = sr ? XRRGetCrtcInfo(x11_dpy, sr, w->saved_crtc) : NULL;
    if (ci) {
        XRRSetCrtcConfig(x11_dpy, sr, w->saved_crtc, CurrentTime, ci->x, ci->y, w->saved_mode, ci->rotation, ci->outputs, ci->noutput);
        XRRFreeCrtcInfo(ci);
    }
    if (sr) XRRFreeScreenResources(sr);
    w->saved_crtc = 0;
}

static void x11_destroy_window(vio_window_handle h)
{
    vio_x11_window *w = (vio_x11_window *)h;
    if (!w || !x11_dpy) { free(w); return; }
    w->input = NULL;   /* no callbacks from the teardown (focus loss on destroy) */
    x11_restore_mode(w);
    if (w->cursor_mode == VIO_PLATFORM_CURSOR_DISABLED) XUngrabPointer(x11_dpy, CurrentTime);
    if (w->glrc) {
        if (glx.GetCurrentContext && glx.GetCurrentContext() == w->glrc) glx.MakeCurrent(x11_dpy, None, NULL);
        glx.DestroyContext(x11_dpy, w->glrc);
    }
    if (w->ic) XDestroyIC(w->ic);
    XDeleteContext(x11_dpy, w->win, x11_ctx);
    if (w->cursor_owned && w->cursor) XFreeCursor(x11_dpy, w->cursor);
    free(w->pre);
    XDestroyWindow(x11_dpy, w->win);
    XFreeColormap(x11_dpy, w->cmap);
    XFlush(x11_dpy);
    free(w);
}

static int  x11_should_close(vio_window_handle h) { return h ? ((vio_x11_window *)h)->should_close : 1; }
static void x11_set_should_close(vio_window_handle h, int v) { if (h) ((vio_x11_window *)h)->should_close = v; }

/* ── Events ───────────────────────────────────────────────────────── */

static void x11_utf8_chars(vio_x11_window *w, const char *s, int n)
{
    for (int i = 0; i < n;) {
        unsigned char c = (unsigned char)s[i];
        unsigned int cp;
        int len = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
        if (!len || i + len > n) break;
        cp = len == 1 ? c : len == 2 ? (c & 0x1F) : len == 3 ? (c & 0x0F) : (c & 0x07);
        for (int k = 1; k < len; k++) cp = (cp << 6) | ((unsigned char)s[i + k] & 0x3F);
        i += len;
        if (cp >= 32 && cp != 127 && !(cp >= 0x80 && cp < 0xA0)) vio_input_emit_char(x11_input(w), cp);
    }
}

static void x11_key_event(vio_x11_window *w, XKeyEvent *ke, int press)
{
    int kc = (int)ke->keycode;
    int key = (kc >= 0 && kc < 256) ? x11_keycodes[kc] : VIO_KEY_UNKNOWN;
    int mods = x11_mods(ke->state);
    if (press) {
        int action = (kc < 256 && w->keys_down[kc]) ? VIO_REPEAT : VIO_PRESS;
        if (kc < 256) w->keys_down[kc] = 1;
        vio_input_key_event(x11_input(w), key, action, mods);
        char buf[64];
        KeySym ks = 0;
        int n;
        if (w->ic) {
            Status st = 0;
            n = Xutf8LookupString(w->ic, ke, buf, sizeof(buf) - 1, &ks, &st);
            if (st != XLookupChars && st != XLookupBoth) n = 0;
        } else {
            n = XLookupString(ke, buf, sizeof(buf) - 1, &ks, NULL);   /* Latin-1 */
            for (int i = 0; i < n; i++) {
                unsigned char c = (unsigned char)buf[i];
                if (c >= 32 && c != 127 && !(c >= 0x80 && c < 0xA0)) vio_input_emit_char(x11_input(w), c);
            }
            n = 0;
        }
        if (n > 0) x11_utf8_chars(w, buf, n);
    } else {
        if (kc < 256) w->keys_down[kc] = 0;
        vio_input_key_event(x11_input(w), key, VIO_RELEASE, mods);
    }
}

static void x11_button_event(vio_x11_window *w, XButtonEvent *be, int press)
{
    unsigned int b = be->button;
    if (b >= Button4 && b <= Button4 + 3) {   /* 4/5 vertical, 6/7 horizontal wheel; press only */
        if (!press) return;
        double dx = b == 6 ? 1.0 : b == 7 ? -1.0 : 0.0, dy = b == Button4 ? 1.0 : b == Button5 ? -1.0 : 0.0;
        vio_input_scroll_event(x11_input(w), dx, dy);
        return;
    }
    int idx = b == Button1 ? 0 : b == Button2 ? 2 : b == Button3 ? 1 : (int)b - 8 + 3;   /* 8, 9 -> buttons 4, 5 */
    if (idx < 0 || idx > VIO_MOUSE_LAST) return;
    vio_input_button_event(x11_input(w), idx, press ? VIO_PRESS : VIO_RELEASE);
}

static void x11_warp_center(vio_x11_window *w)
{
    XWindowAttributes wa;
    XGetWindowAttributes(x11_dpy, w->win, &wa);
    w->warp_x = wa.width / 2;
    w->warp_y = wa.height / 2;
    XWarpPointer(x11_dpy, None, w->win, 0, 0, 0, 0, w->warp_x, w->warp_y);
    XFlush(x11_dpy);
}

static void x11_motion_event(vio_x11_window *w, XMotionEvent *me)
{
    if (w->cursor_mode == VIO_PLATFORM_CURSOR_DISABLED) {
        if (me->x == w->warp_x && me->y == w->warp_y) return;   /* our own warp */
        w->cursor_x += me->x - w->warp_x;
        w->cursor_y += me->y - w->warp_y;
        vio_input_cursor_event(x11_input(w), w->cursor_x, w->cursor_y);
        x11_warp_center(w);
        return;
    }
    w->cursor_x = me->x;
    w->cursor_y = me->y;
    vio_input_cursor_event(x11_input(w), (double)me->x, (double)me->y);
}

static int x11_clip_event(XEvent *ev);

/* ICCCM WM_STATE of a window: 1 normal, 3 iconic, -1 unknown. */
static int x11_wm_state_of(Window win)
{
    Atom type;
    int format;
    unsigned long n = 0, after;
    unsigned char *data = NULL;
    int state = -1;
    if (XGetWindowProperty(x11_dpy, win, x11_wm_state, 0, 2, False, x11_wm_state, &type, &format, &n, &after, &data) == Success
        && data && format == 32 && n >= 1) state = (int)((long *)data)[0];
    if (data) XFree(data);
    return state;
}

/* A client message to the drag source (XdndStatus / XdndFinished). */
static void x11_dnd_reply(vio_x11_window *w, Atom type, long l1, long l2, long l3, long l4)
{
    XEvent e;
    memset(&e, 0, sizeof(e));
    e.xclient.type = ClientMessage;
    e.xclient.window = x11_dnd.source;
    e.xclient.message_type = type;
    e.xclient.format = 32;
    e.xclient.data.l[0] = (long)w->win;
    e.xclient.data.l[1] = l1;
    e.xclient.data.l[2] = l2;
    e.xclient.data.l[3] = l3;
    e.xclient.data.l[4] = l4;
    XSendEvent(x11_dpy, x11_dnd.source, False, NoEventMask, &e);
    XFlush(x11_dpy);
}

/* XDND target side: 1 = the message was part of it. */
static int x11_dnd_message(vio_x11_window *w, XClientMessageEvent *m)
{
    if (m->message_type == x11_xdnd_enter) {
        x11_dnd.source = (Window)m->data.l[0];
        x11_dnd.version = (int)((unsigned long)m->data.l[1] >> 24);
        x11_dnd.accept = 0;
        if (m->data.l[1] & 1) {   /* more than three types: read the list */
            Atom type;
            int format;
            unsigned long n = 0, after = 0;
            unsigned char *data = NULL;
            if (XGetWindowProperty(x11_dpy, x11_dnd.source, x11_xdnd_type_list, 0, 1024, False, XA_ATOM,
                                   &type, &format, &n, &after, &data) == Success && data) {
                for (unsigned long i = 0; i < n; i++) x11_dnd.accept |= ((Atom *)data)[i] == x11_uri_list;
            }
            if (data) XFree(data);
        } else {
            for (int i = 2; i < 5; i++) x11_dnd.accept |= (Atom)m->data.l[i] == x11_uri_list;
        }
        return 1;
    }
    if (m->message_type == x11_xdnd_position) {
        int rx = (int)(((unsigned long)m->data.l[2] >> 16) & 0xFFFF), ry = (int)(m->data.l[2] & 0xFFFF), x = 0, y = 0;
        Window child;
        XTranslateCoordinates(x11_dpy, x11_root, w->win, rx, ry, &x, &y, &child);
        x11_dnd.x = x;
        x11_dnd.y = y;
        x11_dnd_reply(w, x11_xdnd_status, x11_dnd.accept ? 1 : 0, 0, 0, x11_dnd.accept ? (long)x11_xdnd_copy : 0);
        return 1;
    }
    if (m->message_type == x11_xdnd_leave) {
        x11_dnd.source = 0;
        return 1;
    }
    if (m->message_type == x11_xdnd_drop) {
        if (!x11_dnd.source) return 1;
        if (!x11_dnd.accept) {
            x11_dnd_reply(w, x11_xdnd_finished, 0, 0, 0, 0);
            x11_dnd.source = 0;
            return 1;
        }
        /* the data arrives as a SelectionNotify on this window */
        XConvertSelection(x11_dpy, x11_xdnd_selection, x11_uri_list, x11_xdnd_selection, w->win,
                          x11_dnd.version >= 1 ? (Time)m->data.l[2] : CurrentTime);
        XFlush(x11_dpy);
        return 1;
    }
    return 0;
}

static void x11_dnd_selection(vio_x11_window *w, XSelectionEvent *se)
{
    if (!x11_dnd.source || se->property != x11_xdnd_selection) return;
    Atom type;
    int format;
    unsigned long n = 0, after = 0;
    unsigned char *data = NULL;
    int ok = 0;
    if (XGetWindowProperty(x11_dpy, w->win, x11_xdnd_selection, 0, 1 << 22, True, AnyPropertyType,
                           &type, &format, &n, &after, &data) == Success && data && format == 8) {
        char **paths = NULL;
        int count = vio_uri_list_paths((const char *)data, n, &paths);
        if (count > 0) {
            vio_input_drop_event(w->input, count, (const char *const *)paths, x11_dnd.x, x11_dnd.y);
            ok = 1;
        }
        vio_uri_list_free(paths, count);
    }
    if (data) XFree(data);
    if (x11_dnd.version >= 2) x11_dnd_reply(w, x11_xdnd_finished, ok, ok ? (long)x11_xdnd_copy : 0, 0, 0);
    x11_dnd.source = 0;
}

static void x11_dispatch(XEvent *ev)
{
    vio_x11_window *fw = NULL;
    /* the app set or dropped vio_on_preedit: an input context of the other style */
    if ((ev->type == KeyPress || ev->type == FocusIn) && x11_im && XFindContext(x11_dpy, ev->xany.window, x11_ctx, (XPointer *)&fw) == 0
        && fw && fw->ic && x11_app_draws_preedit(fw) != fw->ic_wanted) {
        XDestroyIC(fw->ic);
        fw->ic = x11_create_ic(fw);
        if (fw->ic) XSetICFocus(fw->ic);
    }
    fw = NULL;
    if ((ev->type == KeyPress || ev->type == KeyRelease) && XFindContext(x11_dpy, ev->xany.window, x11_ctx, (XPointer *)&fw) == 0
        && fw && fw->ime_off) {
        /* IME off (vio_ime_enable): the key goes straight to the game */
    } else if (XFilterEvent(ev, None)) return;   /* input method */
    if (x11_clip_event(ev)) return;       /* clipboard requests to the helper window */
    vio_x11_window *w = NULL;
    if (XFindContext(x11_dpy, ev->xany.window, x11_ctx, (XPointer *)&w) != 0 || !w) return;
    switch (ev->type) {
        case KeyPress:      x11_key_event(w, &ev->xkey, 1); break;
        case KeyRelease:    x11_key_event(w, &ev->xkey, 0); break;
        case ButtonPress:   x11_button_event(w, &ev->xbutton, 1); break;
        case ButtonRelease: x11_button_event(w, &ev->xbutton, 0); break;
        case MotionNotify:  x11_motion_event(w, &ev->xmotion); break;
        case ConfigureNotify:
            if (ev->xconfigure.width != w->fb_w || ev->xconfigure.height != w->fb_h) {
                w->fb_w = ev->xconfigure.width;
                w->fb_h = ev->xconfigure.height;
                vio_input_resize_event(w->input, w->fb_w, w->fb_h);
            }
            break;
        case ClientMessage:
            if (ev->xclient.message_type == x11_wm_protocols && (Atom)ev->xclient.data.l[0] == x11_wm_delete
                && vio_input_close_request(w->input)) w->should_close = 1;
            else x11_dnd_message(w, &ev->xclient);
            break;
        case SelectionNotify:
            x11_dnd_selection(w, &ev->xselection);
            break;
        case FocusIn:
            if (w->ic) XSetICFocus(w->ic);
            if (w->cursor_mode == VIO_PLATFORM_CURSOR_DISABLED) x11_warp_center(w);
            /* keyboard grabs move the focus temporarily, as GLFW ignores them */
            if (ev->xfocus.mode != NotifyGrab && ev->xfocus.mode != NotifyUngrab) vio_input_focus_event(w->input, 1);
            break;
        case FocusOut:
            if (w->ic) XUnsetICFocus(w->ic);
            if (w->monitor >= 0 && w->auto_iconify) XIconifyWindow(x11_dpy, w->win, x11_screen);
            if (ev->xfocus.mode != NotifyGrab && ev->xfocus.mode != NotifyUngrab) {
                vio_input_focus_event(w->input, 0);
                vio_input_release_held(w->input);
            }
            break;
        case Expose:
            if (ev->xexpose.count == 0) vio_input_refresh_event(w->input);
            break;
        case PropertyNotify:
            if (ev->xproperty.atom == x11_wm_state && ev->xproperty.state == PropertyNewValue) {
                int state = x11_wm_state_of(w->win);
                if (state == IconicState) vio_input_minimize_event(w->input, 1);
                else if (state == NormalState) vio_input_minimize_event(w->input, 0);
            }
            break;
        default:
            break;
    }
}

static void x11_poll_events(void)
{
    if (!x11_dpy) return;
    /* A round trip first: every event the server generated before it is in
     * the queue afterwards. XPending alone left events another client had
     * sent (XSendEvent) for the next poll (test 214). */
    XSync(x11_dpy, False);
    while (XPending(x11_dpy)) {
        XEvent ev;
        XNextEvent(x11_dpy, &ev);
        if (vio_wvl_x11_event(&ev)) continue;   /* a webview's own window */
        x11_dispatch(&ev);
    }
    vio_linux_dispatch();   /* tray calls on the session bus */
    vio_wvl_pump();
}

static void x11_wait_events(double timeout)
{
    if (!x11_dpy) { vio_platform_wait_wake_only(timeout); return; }
    if (!vio_platform_wake_take()) {
        XFlush(x11_dpy);
        if (!XPending(x11_dpy)) {
            struct pollfd fds[3 + 64] = { { .fd = ConnectionNumber(x11_dpy), .events = POLLIN },
                                          { .fd = vio_platform_wake_fd(), .events = POLLIN },
                                          { .fd = vio_linux_dbus_fd(), .events = POLLIN } };   /* tray clicks */
            int ms = vio_platform_timeout_ms(timeout);
            int n = vio_wvl_poll_begin(fds, 3, 3 + 64, &ms);   /* webview engine sockets */
            while (poll(fds, (nfds_t)n, ms) < 0 && errno == EINTR) {}
            vio_wvl_poll_end(fds, 3, n);
        }
        vio_platform_wake_take();
    }
    x11_poll_events();
}

static void x11_wake(void) { vio_platform_wake_signal(); }

/* ── Sizes, GL ────────────────────────────────────────────────────── */

static void x11_swap_buffers(vio_window_handle h)
{
    vio_x11_window *w = (vio_x11_window *)h;
    if (w && w->glrc) glx.SwapBuffers(x11_dpy, w->win);
}

static void x11_get_size(vio_window_handle h, int *cw, int *ch)
{
    vio_x11_window *w = (vio_x11_window *)h;
    XWindowAttributes wa;
    memset(&wa, 0, sizeof(wa));
    if (w && x11_dpy) XGetWindowAttributes(x11_dpy, w->win, &wa);
    if (cw) *cw = wa.width;
    if (ch) *ch = wa.height;
}

static void x11_get_content_scale(vio_window_handle h, float *sx, float *sy)
{
    (void)h;
    float s = x11_content_scale_value();
    if (sx) *sx = s;
    if (sy) *sy = s;
}

static void x11_get_cursor_pos(vio_window_handle h, double *x, double *y)
{
    vio_x11_window *w = (vio_x11_window *)h;
    if (!w || !x11_dpy) return;
    if (w->cursor_mode == VIO_PLATFORM_CURSOR_DISABLED) {
        if (x) *x = w->cursor_x;
        if (y) *y = w->cursor_y;
        return;
    }
    Window root, child;
    int rx, ry, wx = 0, wy = 0;
    unsigned int mask;
    XQueryPointer(x11_dpy, w->win, &root, &child, &rx, &ry, &wx, &wy, &mask);
    if (x) *x = wx;
    if (y) *y = wy;
}

static int x11_gl_make_current(vio_window_handle h)
{
    vio_x11_window *w = (vio_x11_window *)h;
    if (!x11_libgl) return -1;
    if (!w) return glx.MakeCurrent(x11_dpy, None, NULL) ? 0 : -1;
    return glx.MakeCurrent(x11_dpy, w->win, w->glrc) ? 0 : -1;
}

static void x11_gl_swap_interval(int interval)
{
    if (!x11_libgl) return;
    if (glx.SwapIntervalEXT && glx.GetCurrentDrawable) {
        Drawable d = glx.GetCurrentDrawable();
        if (d) { glx.SwapIntervalEXT(x11_dpy, d, interval); return; }
    }
    if (glx.SwapIntervalMESA) glx.SwapIntervalMESA((unsigned)interval);
    else if (glx.SwapIntervalSGI && interval > 0) glx.SwapIntervalSGI(interval);
}

/* ── Window properties ────────────────────────────────────────────── */

static void x11_set_title(vio_window_handle h, const char *utf8)
{
    vio_x11_window *w = (vio_x11_window *)h;
    if (!w || !utf8) return;
    Xutf8SetWMProperties(x11_dpy, w->win, utf8, utf8, NULL, 0, NULL, NULL, NULL);
    XFlush(x11_dpy);
}

static void x11_set_window_size(vio_window_handle h, int cw, int ch)
{
    vio_x11_window *w = (vio_x11_window *)h;
    if (!w || w->monitor >= 0 || cw <= 0 || ch <= 0) return;
    XResizeWindow(x11_dpy, w->win, (unsigned)cw, (unsigned)ch);
    XSync(x11_dpy, False);
}

static void x11_get_window_pos(vio_window_handle h, int *x, int *y)
{
    vio_x11_window *w = (vio_x11_window *)h;
    int rx = 0, ry = 0;
    Window child;
    if (w) XTranslateCoordinates(x11_dpy, w->win, x11_root, 0, 0, &rx, &ry, &child);
    if (x) *x = rx;
    if (y) *y = ry;
}

static void x11_set_window_pos(vio_window_handle h, int x, int y)
{
    vio_x11_window *w = (vio_x11_window *)h;
    if (!w || w->monitor >= 0) return;
    XMoveWindow(x11_dpy, w->win, x, y);
    XFlush(x11_dpy);
}

static int x11_has_state(vio_x11_window *w, Atom a)
{
    Atom type;
    int format;
    unsigned long n = 0, after = 0;
    unsigned char *data = NULL;
    int found = 0;
    if (XGetWindowProperty(x11_dpy, w->win, x11_net_wm_state, 0, 64, False, XA_ATOM,
                           &type, &format, &n, &after, &data) == Success && data) {
        Atom *atoms = (Atom *)data;
        for (unsigned long i = 0; i < n; i++) found |= atoms[i] == a;
    }
    if (data) XFree(data);
    return found;
}

/* _NET_WM_STATE request to the window manager (add = 1 / remove = 0). */
static void x11_send_state(vio_x11_window *w, int add, Atom a, Atom b)
{
    XEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = ClientMessage;
    ev.xclient.window = w->win;
    ev.xclient.message_type = x11_net_wm_state;
    ev.xclient.format = 32;
    ev.xclient.data.l[0] = add ? 1 : 0;
    ev.xclient.data.l[1] = (long)a;
    ev.xclient.data.l[2] = (long)b;
    ev.xclient.data.l[3] = 1;
    XSendEvent(x11_dpy, x11_root, False, SubstructureNotifyMask | SubstructureRedirectMask, &ev);
    XFlush(x11_dpy);
}

/* ── Window details (DESKTOP-APP-PLAN Phase 1) ────────────────────── */

/* libXcursor (theme cursors and ARGB images), loaded at run time like libGL */
typedef struct { unsigned int version, size, width, height, xhot, yhot, delay; unsigned int *pixels; } x11_XcursorImage;
static struct {
    int tried;
    void *lib;
    Cursor (*LibraryLoadCursor)(Display *, const char *);
    x11_XcursorImage *(*ImageCreate)(int, int);
    void (*ImageDestroy)(x11_XcursorImage *);
    Cursor (*ImageLoadCursor)(Display *, const x11_XcursorImage *);
} xcur;

static int x11_xcursor(void)
{
    if (!xcur.tried) {
        xcur.tried = 1;
        xcur.lib = dlopen("libXcursor.so.1", RTLD_LAZY | RTLD_LOCAL);
        if (xcur.lib) {
            xcur.LibraryLoadCursor = (Cursor (*)(Display *, const char *))dlsym(xcur.lib, "XcursorLibraryLoadCursor");
            xcur.ImageCreate = (x11_XcursorImage *(*)(int, int))dlsym(xcur.lib, "XcursorImageCreate");
            xcur.ImageDestroy = (void (*)(x11_XcursorImage *))dlsym(xcur.lib, "XcursorImageDestroy");
            xcur.ImageLoadCursor = (Cursor (*)(Display *, const x11_XcursorImage *))dlsym(xcur.lib, "XcursorImageLoadCursor");
        }
    }
    return xcur.LibraryLoadCursor && xcur.ImageCreate && xcur.ImageDestroy && xcur.ImageLoadCursor;
}

static void x11_use_cursor(vio_x11_window *w, Cursor c, int owned)
{
    if (w->cursor_owned && w->cursor) XFreeCursor(x11_dpy, w->cursor);
    w->cursor = c;
    w->cursor_owned = owned;
    if (w->cursor_mode == VIO_PLATFORM_CURSOR_NORMAL) XDefineCursor(x11_dpy, w->win, c);
    XFlush(x11_dpy);
}

static int x11_set_cursor_shape(vio_window_handle h, int shape)
{
    vio_x11_window *w = (vio_x11_window *)h;
    if (!w || !x11_dpy || shape < 0 || shape >= VIO_PLATFORM_SHAPE_COUNT) return 0;
    /* theme names (freedesktop cursor spec), then the core cursor font */
    static const char *names[VIO_PLATFORM_SHAPE_COUNT] = {
        "default", "text", "crosshair", "pointer", "ew-resize", "ns-resize", "nwse-resize", "nesw-resize", "all-scroll", "not-allowed",
    };
    static const unsigned int fonts[VIO_PLATFORM_SHAPE_COUNT] = {
        XC_left_ptr, XC_xterm, XC_crosshair, XC_hand2, XC_sb_h_double_arrow, XC_sb_v_double_arrow,
        XC_bottom_right_corner, XC_bottom_left_corner, XC_fleur, XC_X_cursor,
    };
    if (!x11_shape_cursor[shape]) {
        if (x11_xcursor()) x11_shape_cursor[shape] = xcur.LibraryLoadCursor(x11_dpy, names[shape]);
        if (!x11_shape_cursor[shape]) x11_shape_cursor[shape] = XCreateFontCursor(x11_dpy, fonts[shape]);
    }
    if (!x11_shape_cursor[shape]) return 0;
    x11_use_cursor(w, x11_shape_cursor[shape], 0);
    return 1;
}

static int x11_set_cursor_image(vio_window_handle h, const unsigned char *rgba, int width, int height, int hot_x, int hot_y)
{
    vio_x11_window *w = (vio_x11_window *)h;
    if (!w || !x11_dpy || !x11_xcursor()) return 0;
    x11_XcursorImage *img = xcur.ImageCreate(width, height);
    if (!img) return 0;
    img->xhot = (unsigned int)hot_x;
    img->yhot = (unsigned int)hot_y;
    for (int i = 0; i < width * height; i++) {   /* premultiplied ARGB */
        unsigned int a = rgba[i * 4 + 3];
        img->pixels[i] = (a << 24) | ((rgba[i * 4 + 0] * a / 255) << 16) | ((rgba[i * 4 + 1] * a / 255) << 8) | (rgba[i * 4 + 2] * a / 255);
    }
    Cursor c = xcur.ImageLoadCursor(x11_dpy, img);
    xcur.ImageDestroy(img);
    if (!c) return 0;
    x11_use_cursor(w, c, 1);
    return 1;
}

/* _NET_WM_ICON: width, height, ARGB pixels (as longs) per image */
static int x11_set_window_icon(vio_window_handle h, int count, const vio_platform_image *images)
{
    vio_x11_window *w = (vio_x11_window *)h;
    if (!w || !x11_dpy) return 0;
    Atom icon = XInternAtom(x11_dpy, "_NET_WM_ICON", False);
    if (count <= 0) {
        XDeleteProperty(x11_dpy, w->win, icon);
        XFlush(x11_dpy);
        return 1;
    }
    size_t n = 0;
    for (int i = 0; i < count; i++) n += 2 + (size_t)images[i].width * (size_t)images[i].height;
    long *data = (long *)malloc(n * sizeof(long));
    if (!data) return 0;
    long *t = data;
    for (int i = 0; i < count; i++) {
        *t++ = images[i].width;
        *t++ = images[i].height;
        const unsigned char *p = images[i].rgba;
        for (int k = 0; k < images[i].width * images[i].height; k++, p += 4)
            *t++ = (long)(((unsigned long)p[3] << 24) | ((unsigned long)p[0] << 16) | ((unsigned long)p[1] << 8) | p[2]);
    }
    XChangeProperty(x11_dpy, w->win, icon, XA_CARDINAL, 32, PropModeReplace, (unsigned char *)data, (int)n);
    free(data);
    XFlush(x11_dpy);
    return 1;
}

/* WM_NORMAL_HINTS from the stored limits and ratio, keeping what else is set */
static void x11_update_size_hints(vio_x11_window *w)
{
    XSizeHints *hints = XAllocSizeHints();
    if (!hints) return;
    long supplied = 0;
    XGetWMNormalHints(x11_dpy, w->win, hints, &supplied);
    hints->flags &= ~(PMinSize | PMaxSize | PAspect);
    if (w->min_w > 0 || w->min_h > 0) {
        hints->flags |= PMinSize;
        hints->min_width = w->min_w > 0 ? w->min_w : 1;
        hints->min_height = w->min_h > 0 ? w->min_h : 1;
    }
    if (w->max_w > 0 || w->max_h > 0) {
        hints->flags |= PMaxSize;
        hints->max_width = w->max_w > 0 ? w->max_w : 32767;
        hints->max_height = w->max_h > 0 ? w->max_h : 32767;
    }
    if (w->aspect_num > 0 && w->aspect_den > 0) {
        hints->flags |= PAspect;
        hints->min_aspect.x = hints->max_aspect.x = w->aspect_num;
        hints->min_aspect.y = hints->max_aspect.y = w->aspect_den;
    }
    XSetWMNormalHints(x11_dpy, w->win, hints);
    XFree(hints);
    XFlush(x11_dpy);
}

static int x11_set_size_limits(vio_window_handle h, int min_w, int min_h, int max_w, int max_h)
{
    vio_x11_window *w = (vio_x11_window *)h;
    if (!w || !x11_dpy) return 0;
    w->min_w = min_w > 0 ? min_w : 0;
    w->min_h = min_h > 0 ? min_h : 0;
    w->max_w = max_w > 0 ? max_w : 0;
    w->max_h = max_h > 0 ? max_h : 0;
    x11_update_size_hints(w);
    return 1;
}

static int x11_set_aspect_ratio(vio_window_handle h, int num, int den)
{
    vio_x11_window *w = (vio_x11_window *)h;
    if (!w || !x11_dpy) return 0;
    w->aspect_num = num > 0 && den > 0 ? num : 0;
    w->aspect_den = num > 0 && den > 0 ? den : 0;
    x11_update_size_hints(w);
    return 1;
}

/* _NET_WM_STATE_ABOVE: a request to the window manager once mapped, the
 * property itself before (EWMH: the WM reads it when the window maps). */
static int x11_set_floating(vio_window_handle h, int floating)
{
    vio_x11_window *w = (vio_x11_window *)h;
    if (!w || !x11_dpy) return 0;
    Atom above = XInternAtom(x11_dpy, "_NET_WM_STATE_ABOVE", False);
    XWindowAttributes wa;
    if (XGetWindowAttributes(x11_dpy, w->win, &wa) && wa.map_state != IsUnmapped) {
        x11_send_state(w, floating, above, 0);
        return 1;
    }
    Atom *atoms = NULL, *keep = NULL;
    Atom type;
    int format;
    unsigned long n = 0, after = 0, k = 0;
    unsigned char *data = NULL;
    if (XGetWindowProperty(x11_dpy, w->win, x11_net_wm_state, 0, 64, False, XA_ATOM, &type, &format, &n, &after, &data) == Success && data)
        atoms = (Atom *)data;
    keep = (Atom *)malloc((n + 1) * sizeof(Atom));
    if (!keep) { if (data) XFree(data); return 0; }
    for (unsigned long i = 0; i < n; i++) if (atoms[i] != above) keep[k++] = atoms[i];
    if (floating) keep[k++] = above;
    XChangeProperty(x11_dpy, w->win, x11_net_wm_state, XA_ATOM, 32, PropModeReplace, (unsigned char *)keep, (int)k);
    free(keep);
    if (data) XFree(data);
    XFlush(x11_dpy);
    return 1;
}

/* _NET_WM_WINDOW_OPACITY, read by the compositor */
static int x11_set_opacity(vio_window_handle h, float opacity)
{
    vio_x11_window *w = (vio_x11_window *)h;
    if (!w || !x11_dpy) return 0;
    Atom a = XInternAtom(x11_dpy, "_NET_WM_WINDOW_OPACITY", False);
    if (opacity >= 1.0f) {
        XDeleteProperty(x11_dpy, w->win, a);
    } else {
        unsigned long v = (unsigned long)(opacity * 4294967295.0);
        XChangeProperty(x11_dpy, w->win, a, XA_CARDINAL, 32, PropModeReplace, (unsigned char *)&v, 1);
    }
    XFlush(x11_dpy);
    return 1;
}


/* Linux desktop services over D-Bus (src/platform/linux/vio_desktop_linux.c) */
static int lx_file_dialog(vio_window_handle w, const vio_file_dialog_desc *d, char ***out, int *n) { (void)w; return vio_linux_file_dialog(d, out, n); }
static int lx_set_progress(vio_window_handle w, double value, int state) { (void)w; return vio_linux_set_progress(value, state); }

static int x11_get_attrib(vio_window_handle h, vio_window_attrib a)
{
    vio_x11_window *w = (vio_x11_window *)h;
    if (!w) return 0;
    switch (a) {
        case VIO_WINDOW_DECORATED:    return w->decorated;
        case VIO_WINDOW_MAXIMIZED:    return x11_has_state(w, x11_net_max_h) && x11_has_state(w, x11_net_max_v);
        case VIO_WINDOW_AUTO_ICONIFY: return w->auto_iconify;
        case VIO_WINDOW_FOCUSED: {
            Window focus;
            int revert;
            XGetInputFocus(x11_dpy, &focus, &revert);
            return focus == w->win;
        }
        case VIO_WINDOW_VISIBLE: {
            XWindowAttributes wa;
            XGetWindowAttributes(x11_dpy, w->win, &wa);
            return wa.map_state == IsViewable;
        }
    }
    return 0;
}

static void x11_set_attrib(vio_window_handle h, vio_window_attrib a, int value)
{
    vio_x11_window *w = (vio_x11_window *)h;
    if (!w) return;
    switch (a) {
        case VIO_WINDOW_DECORATED:
            w->decorated = value ? 1 : 0;
            if (w->monitor < 0) x11_set_decorations(w, w->decorated);
            XFlush(x11_dpy);
            break;
        case VIO_WINDOW_AUTO_ICONIFY:
            w->auto_iconify = value ? 1 : 0;
            break;
        case VIO_WINDOW_VISIBLE:
            if (value) XMapWindow(x11_dpy, w->win); else XUnmapWindow(x11_dpy, w->win);
            XFlush(x11_dpy);
            break;
        default:
            break;
    }
}

static void x11_maximize(vio_window_handle h) { if (h) x11_send_state((vio_x11_window *)h, 1, x11_net_max_h, x11_net_max_v); }
static void x11_restore(vio_window_handle h)
{
    vio_x11_window *w = (vio_x11_window *)h;
    if (!w) return;
    x11_send_state(w, 0, x11_net_max_h, x11_net_max_v);
    XMapWindow(x11_dpy, w->win);   /* also de-iconifies */
    XFlush(x11_dpy);
}

static void x11_set_cursor_mode(vio_window_handle h, int mode)
{
    vio_x11_window *w = (vio_x11_window *)h;
    if (!w || w->cursor_mode == mode) return;
    if (w->cursor_mode == VIO_PLATFORM_CURSOR_DISABLED) XUngrabPointer(x11_dpy, CurrentTime);
    if (mode == VIO_PLATFORM_CURSOR_NORMAL) {
        if (w->cursor) XDefineCursor(x11_dpy, w->win, w->cursor);
        else XUndefineCursor(x11_dpy, w->win);
    } else XDefineCursor(x11_dpy, w->win, x11_blank_cursor);
    if (mode == VIO_PLATFORM_CURSOR_DISABLED) {
        double x = 0, y = 0;
        w->cursor_mode = VIO_PLATFORM_CURSOR_NORMAL;
        x11_get_cursor_pos(w, &x, &y);
        w->cursor_x = x;
        w->cursor_y = y;
        XGrabPointer(x11_dpy, w->win, True, ButtonPressMask | ButtonReleaseMask | PointerMotionMask,
                     GrabModeAsync, GrabModeAsync, w->win, x11_blank_cursor, CurrentTime);
        x11_warp_center(w);
    }
    w->cursor_mode = mode;
    XFlush(x11_dpy);
}

static int x11_window_monitor(vio_window_handle h)
{
    return h ? ((vio_x11_window *)h)->monitor : -1;
}

static void x11_set_window_monitor(vio_window_handle h, int monitor, int x, int y, int width, int height, int refresh_hz)
{
    vio_x11_window *w = (vio_x11_window *)h;
    if (!w) return;
    if (monitor >= 0) {
        x11_monitors_refresh();
        if (monitor >= x11_monitor_n) monitor = 0;
        x11_monitor *m = &x11_monitors[monitor];
        /* the closest XRandR mode, when the requested one differs from the current */
        if (x11_randr && m->crtc && (width != m->w || height != m->h)) {
            XRRScreenResources *sr = XRRGetScreenResourcesCurrent(x11_dpy, x11_root);
            XRROutputInfo *oi = sr ? XRRGetOutputInfo(x11_dpy, sr, m->output) : NULL;
            XRRCrtcInfo *ci = sr ? XRRGetCrtcInfo(x11_dpy, sr, m->crtc) : NULL;
            RRMode best = 0;
            long best_score = -1;
            for (int i = 0; oi && i < oi->nmode; i++) {
                for (int k = 0; k < sr->nmode; k++) {
                    const XRRModeInfo *mi = &sr->modes[k];
                    if (mi->id != oi->modes[i] || (mi->modeFlags & RR_Interlace)) continue;
                    long score = labs((long)mi->width - width) * 1000 + labs((long)mi->height - height) * 1000
                               + (refresh_hz > 0 ? labs((long)x11_mode_refresh(mi) - refresh_hz) : 0);
                    if (best_score < 0 || score < best_score) { best_score = score; best = mi->id; }
                }
            }
            if (ci && best && best != ci->mode) {
                if (!w->saved_crtc) { w->saved_crtc = m->crtc; w->saved_mode = ci->mode; }
                XRRSetCrtcConfig(x11_dpy, sr, m->crtc, CurrentTime, ci->x, ci->y, best, ci->rotation, ci->outputs, ci->noutput);
            }
            if (ci) XRRFreeCrtcInfo(ci);
            if (oi) XRRFreeOutputInfo(oi);
            if (sr) XRRFreeScreenResources(sr);
            x11_monitors_refresh();
            m = &x11_monitors[monitor];
        }
        w->monitor = monitor;
        x11_set_decorations(w, 0);
        XMoveResizeWindow(x11_dpy, w->win, m->x, m->y, (unsigned)m->w, (unsigned)m->h);
        XMapRaised(x11_dpy, w->win);
        x11_send_state(w, 1, x11_net_fullscreen, None);
        XSync(x11_dpy, False);
        return;
    }
    x11_send_state(w, 0, x11_net_fullscreen, None);
    x11_restore_mode(w);
    w->monitor = -1;
    x11_set_decorations(w, w->decorated);
    XMoveResizeWindow(x11_dpy, w->win, x, y, (unsigned)(width > 0 ? width : 1), (unsigned)(height > 0 ? height : 1));
    XSync(x11_dpy, False);
}

/* ── Gamepads: evdev (shared with Wayland) ───────────────────────── */

#include "../linux/vio_evdev_gamepad.h"

/* ── Native handles, Vulkan, input ────────────────────────────────── */

static void *x11_native_handle(vio_window_handle h, vio_native_kind kind)
{
    vio_x11_window *w = (vio_x11_window *)h;
    if (!w) return NULL;
    if (kind == VIO_NATIVE_XLIB_WINDOW) return (void *)(uintptr_t)w->win;
    if (kind == VIO_NATIVE_XLIB_DISPLAY) return (void *)x11_dpy;
    return NULL;
}

#ifdef HAVE_VULKAN
static const char **x11_vk_instance_extensions(uint32_t *count)
{
    static const char *ext[] = { "VK_KHR_surface", "VK_KHR_xlib_surface" };
    *count = 2;
    return ext;
}

static int x11_vk_create_surface(vio_window_handle h, void *instance, void *out_surface)
{
    vio_x11_window *w = (vio_x11_window *)h;
    if (!w) return (int)VK_ERROR_INITIALIZATION_FAILED;
    VkXlibSurfaceCreateInfoKHR ci;
    memset(&ci, 0, sizeof(ci));
    ci.sType = VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR;
    ci.dpy = x11_dpy;
    ci.window = w->win;
    return (int)vkCreateXlibSurfaceKHR((VkInstance)instance, &ci, NULL, (VkSurfaceKHR *)out_surface);
}
#endif

static void x11_install_input(vio_window_handle h, vio_input_state *state)
{
    vio_x11_window *w = (vio_x11_window *)h;
    if (w) w->input = state;
}

/* ── Clipboard: the CLIPBOARD selection (ICCCM) ───────────────────────
 * An unmapped helper window owns the selection while vio holds the text and
 * answers other clients' SelectionRequests from x11_dispatch (TARGETS,
 * UTF8_STRING, STRING) - so they are served while the game polls events.
 * Reading a foreign selection converts it to UTF8_STRING on the helper and
 * waits up to 500 ms for the SelectionNotify; INCR transfers (> ~256 KB)
 * are not supported and read as empty. */

static Window x11_clip_win;
static char  *x11_clip_text;
static Atom   x11_clip_atom, x11_clip_utf8, x11_clip_targets, x11_clip_prop, x11_clip_incr;

static int x11_clip_ready(void)
{
    if (!x11_dpy && !x11_open()) return 0;
    if (!x11_clip_win) {
        x11_clip_atom    = XInternAtom(x11_dpy, "CLIPBOARD", False);
        x11_clip_utf8    = XInternAtom(x11_dpy, "UTF8_STRING", False);
        x11_clip_targets = XInternAtom(x11_dpy, "TARGETS", False);
        x11_clip_prop    = XInternAtom(x11_dpy, "VIO_CLIPBOARD", False);
        x11_clip_incr    = XInternAtom(x11_dpy, "INCR", False);
        x11_clip_win = XCreateSimpleWindow(x11_dpy, x11_root, 0, 0, 1, 1, 0, 0, 0);
        if (!x11_clip_win) return 0;
    }
    return 1;
}

static void x11_clip_shutdown(void)
{
    if (x11_clip_win) { XDestroyWindow(x11_dpy, x11_clip_win); x11_clip_win = 0; }
    free(x11_clip_text);
    x11_clip_text = NULL;
}

static int x11_clip_event(XEvent *ev)
{
    if (!x11_clip_win) return 0;
    if (ev->type == SelectionClear && ev->xselectionclear.window == x11_clip_win) {
        free(x11_clip_text);   /* another client took the clipboard */
        x11_clip_text = NULL;
        return 1;
    }
    if (ev->type != SelectionRequest || ev->xselectionrequest.owner != x11_clip_win) return 0;
    XSelectionRequestEvent *rq = &ev->xselectionrequest;
    XSelectionEvent reply;
    memset(&reply, 0, sizeof(reply));
    reply.type = SelectionNotify;
    reply.display = rq->display;
    reply.requestor = rq->requestor;
    reply.selection = rq->selection;
    reply.target = rq->target;
    reply.time = rq->time;
    reply.property = None;
    Atom prop = rq->property != None ? rq->property : rq->target;   /* obsolete clients */
    if (x11_clip_text && rq->selection == x11_clip_atom) {
        if (rq->target == x11_clip_targets) {
            Atom targets[3] = { x11_clip_targets, x11_clip_utf8, XA_STRING };
            XChangeProperty(x11_dpy, rq->requestor, prop, XA_ATOM, 32, PropModeReplace,
                            (unsigned char *)targets, 3);
            reply.property = prop;
        } else if (rq->target == x11_clip_utf8 || rq->target == XA_STRING) {
            XChangeProperty(x11_dpy, rq->requestor, prop, rq->target, 8, PropModeReplace,
                            (unsigned char *)x11_clip_text, (int)strlen(x11_clip_text));
            reply.property = prop;
        }
    }
    XSendEvent(x11_dpy, rq->requestor, False, 0, (XEvent *)&reply);
    XFlush(x11_dpy);
    return 1;
}

static int x11_clipboard_set(const char *utf8)
{
    if (!x11_clip_ready()) return 0;
    size_t n = strlen(utf8 ? utf8 : "");
    char *copy = (char *)malloc(n + 1);
    if (!copy) return 0;
    memcpy(copy, utf8 ? utf8 : "", n + 1);
    free(x11_clip_text);
    x11_clip_text = copy;
    XSetSelectionOwner(x11_dpy, x11_clip_atom, x11_clip_win, CurrentTime);
    XFlush(x11_dpy);
    return XGetSelectionOwner(x11_dpy, x11_clip_atom) == x11_clip_win;
}

static int x11_clipboard_get(char **out_utf8)
{
    *out_utf8 = NULL;
    if (!x11_clip_ready()) return 0;
    Window owner = XGetSelectionOwner(x11_dpy, x11_clip_atom);
    if (owner == None) return 1;
    if (owner == x11_clip_win) {
        if (x11_clip_text) {
            size_t n = strlen(x11_clip_text);
            char *copy = (char *)malloc(n + 1);
            if (copy) { memcpy(copy, x11_clip_text, n + 1); *out_utf8 = copy; }
        }
        return 1;
    }
    XDeleteProperty(x11_dpy, x11_clip_win, x11_clip_prop);
    XConvertSelection(x11_dpy, x11_clip_atom, x11_clip_utf8, x11_clip_prop, x11_clip_win, CurrentTime);
    XFlush(x11_dpy);
    XEvent ev;
    int got = 0;
    for (int i = 0; i < 500 && !got; i++) {
        if (XCheckTypedWindowEvent(x11_dpy, x11_clip_win, SelectionNotify, &ev)) { got = 1; break; }
        struct timespec ts = { 0, 1000000 };
        nanosleep(&ts, NULL);
    }
    if (!got || ev.xselection.property == None) return 1;
    Atom type = None;
    int format = 0;
    unsigned long count = 0, rest = 0;
    unsigned char *data = NULL;
    if (XGetWindowProperty(x11_dpy, x11_clip_win, x11_clip_prop, 0, 0x7FFFFFF, True, AnyPropertyType,
                           &type, &format, &count, &rest, &data) == Success && data) {
        if (type != x11_clip_incr && format == 8) {
            char *copy = (char *)malloc(count + 1);
            if (copy) { memcpy(copy, data, count); copy[count] = 0; *out_utf8 = copy; }
        }
        XFree(data);
    }
    return 1;
}

/* ── Keyboard layout: the level-0 keysym of the key in the active group.
 * Latin-1 and Unicode keysyms only; legacy non-Latin keysyms read as NULL. */
static const char *x11_key_name(int key)
{
    static char name[8];
    if (!x11_dpy) return NULL;
    int keycode = -1;
    for (int kc = 0; kc < 256; kc++) {
        if (x11_keycodes[kc] == key) { keycode = kc; break; }
    }
    if (keycode < 0) return NULL;
    XkbStateRec state;
    memset(&state, 0, sizeof(state));
    XkbGetState(x11_dpy, XkbUseCoreKbd, &state);
    KeySym ks = XkbKeycodeToKeysym(x11_dpy, (KeyCode)keycode, state.group, 0);
    unsigned long cp;
    if ((ks >= 0x20 && ks <= 0x7e) || (ks >= 0xa0 && ks <= 0xff)) cp = (unsigned long)ks;
    else if (ks >= 0x1000100 && ks <= 0x110ffff) cp = (unsigned long)(ks - 0x1000000);
    else return NULL;
    if (cp >= 'A' && cp <= 'Z') cp += 32;
    else if (cp >= 0xc0 && cp <= 0xde && cp != 0xd7) cp += 32;
    int n = 0;
    if (cp < 0x80) { name[n++] = (char)cp; }
    else if (cp < 0x800) { name[n++] = (char)(0xc0 | (cp >> 6)); name[n++] = (char)(0x80 | (cp & 0x3f)); }
    else if (cp < 0x10000) { name[n++] = (char)(0xe0 | (cp >> 12)); name[n++] = (char)(0x80 | ((cp >> 6) & 0x3f)); name[n++] = (char)(0x80 | (cp & 0x3f)); }
    else { name[n++] = (char)(0xf0 | (cp >> 18)); name[n++] = (char)(0x80 | ((cp >> 12) & 0x3f)); name[n++] = (char)(0x80 | ((cp >> 6) & 0x3f)); name[n++] = (char)(0x80 | (cp & 0x3f)); }
    name[n] = 0;
    return name;
}

/* vio_window 'parent' / 'modal': WM_TRANSIENT_FOR and _NET_WM_STATE_MODAL (the
 * property itself before the window is mapped, a request to the WM after). */
static int x11_set_parent(vio_window_handle h, vio_window_handle ph, int modal)
{
    vio_x11_window *w = (vio_x11_window *)h, *p = (vio_x11_window *)ph;
    if (!w || !w->win) return 0;
    if (!p) {
        XDeleteProperty(x11_dpy, w->win, XA_WM_TRANSIENT_FOR);
        XFlush(x11_dpy);
        return 1;
    }
    XSetTransientForHint(x11_dpy, w->win, p->win);
    if (modal) {
        Atom m = XInternAtom(x11_dpy, "_NET_WM_STATE_MODAL", False);
        XWindowAttributes wa;
        if (XGetWindowAttributes(x11_dpy, w->win, &wa) && wa.map_state == IsUnmapped) {
            XChangeProperty(x11_dpy, w->win, x11_net_wm_state, XA_ATOM, 32, PropModeAppend, (unsigned char *)&m, 1);
        } else {
            x11_send_state(w, 1, m, 0);
        }
    }
    XFlush(x11_dpy);
    return 1;
}

static void *x11_webview_create(vio_window_handle h, const vio_webview_desc *d)
{
    return h ? vio_wvl_create(h, d, ((vio_x11_window *)h)->headless) : NULL;
}

static const vio_platform vio_platform_x11 = {
    .name                 = "x11",
    .init                 = x11_init,
    .shutdown             = x11_shutdown,
    .create_window        = x11_create_window,
    .destroy_window       = x11_destroy_window,
    .should_close         = x11_should_close,
    .set_should_close     = x11_set_should_close,
    .poll_events          = x11_poll_events,
    .wait_events          = x11_wait_events,
    .wake                 = x11_wake,
    .swap_buffers         = x11_swap_buffers,
    .get_framebuffer_size = x11_get_size,
    .get_window_size      = x11_get_size,   /* pixels on X11, as with GLFW */
    .get_content_scale    = x11_get_content_scale,
    .get_cursor_pos       = x11_get_cursor_pos,
    .gl_make_current      = x11_gl_make_current,
    .gl_swap_interval     = x11_gl_swap_interval,
    .gl_get_proc_address  = x11_gl_get_proc_address,
    .set_title            = x11_set_title,
    .set_window_size      = x11_set_window_size,
    .get_window_pos       = x11_get_window_pos,
    .set_window_pos       = x11_set_window_pos,
    .get_attrib           = x11_get_attrib,
    .set_attrib           = x11_set_attrib,
    .maximize             = x11_maximize,
    .restore              = x11_restore,
    .set_cursor_mode      = x11_set_cursor_mode,
    .window_monitor       = x11_window_monitor,
    .set_window_monitor   = x11_set_window_monitor,
    .monitor_count        = x11_monitor_count,
    .primary_monitor      = x11_primary_monitor,
    .monitor_desc         = x11_monitor_desc,
    .video_modes          = x11_video_modes,
    .joystick_present     = evdev_joystick_present,
    .joystick_is_gamepad  = evdev_joystick_present,
    .joystick_name        = evdev_pad_name,
    .gamepad_name         = evdev_pad_name,
    .gamepad_state        = evdev_gamepad_state,
    .joystick_buttons     = evdev_joystick_buttons,
    .joystick_axes        = evdev_joystick_axes,
    .native_handle        = x11_native_handle,
#ifdef HAVE_VULKAN
    .vk_instance_extensions = x11_vk_instance_extensions,
    .vk_create_surface      = x11_vk_create_surface,
#endif
    .install_input        = x11_install_input,
    .clipboard_get        = x11_clipboard_get,
    .clipboard_set        = x11_clipboard_set,
    .key_name             = x11_key_name,
    .set_cursor_shape     = x11_set_cursor_shape,
    .set_cursor_image     = x11_set_cursor_image,
    .set_window_icon      = x11_set_window_icon,
    .set_size_limits      = x11_set_size_limits,
    .set_aspect_ratio     = x11_set_aspect_ratio,
    .set_floating         = x11_set_floating,
    .set_opacity          = x11_set_opacity,
    .open_url             = vio_shell_open_url,
    .reveal_file          = vio_shell_reveal_file,
    .accepts_drops        = 1,
    .available            = vio_linux_available,
    .file_dialog          = lx_file_dialog,
    .notify               = vio_linux_notify,
    .set_progress         = lx_set_progress,
    .set_tray             = vio_linux_set_tray,
    .ime_preedit          = 1,
    .set_ime_rect         = x11_set_ime_rect,
    .set_ime_enabled      = x11_set_ime_enabled,
    .set_parent           = x11_set_parent,
    .webview_create       = x11_webview_create,
    .webview_destroy      = vio_wvl_destroy,
    .webview_navigate     = vio_wvl_navigate,
    .webview_eval         = vio_wvl_eval,
    .webview_set_bounds   = vio_wvl_set_bounds,
    .webview_set_script   = vio_wvl_set_script,
    .webview_reply_head   = vio_wvl_reply_head,
    .webview_reply_data   = vio_wvl_reply_data,
    .webview_reply_end    = vio_wvl_reply_end,
    .webview_reply_fail   = vio_wvl_reply_fail,
};

void vio_platform_x11_register(void)
{
    vio_register_platform(&vio_platform_x11);
}

#endif /* HAVE_X11 */
