/*
 * php-vio - Win32 webview (WEBVIEW-PLAN W1): WebView2 as a child of the vio
 * window, above its swapchain.
 *
 * #include'd by vio_platform_win32.c (one translation unit, so it sees the
 * window struct). No SDK at build time: vio_webview2.h is generated from the
 * SDK header (scripts/gen_webview2_header.php). The engine is found at run
 * time - WebView2Loader.dll if one sits beside php.exe / the extension, else
 * EmbeddedBrowserWebView.dll of the installed Evergreen runtime.
 *
 * Custom schemes go through WebResourceRequested. Every request is queued for
 * PHP and holds a deferral until PHP answers. An answer that is complete by
 * the answer is collected until PHP has finished it and handed over as one
 * memory stream (an IStream cannot be read before it is complete: E_PENDING
 * ends the body, blocking starves the engine). All engine callbacks arrive as messages of this thread's pump, so they only run inside
 * poll_events / wait_events (and wake a waiting wait_events by being messages).
 */

#include <shlwapi.h>
#include <shlobj.h>
#include "vio_webview2.h"

#include <stdio.h>

typedef struct _vio_w32_webview vio_w32_webview;

/* ── Small helpers ─────────────────────────────────────────────────── */

static WCHAR *wv2_wide(const char *s)
{
    if (!s) return NULL;
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    if (n <= 0) return NULL;
    WCHAR *w = (WCHAR *)malloc((size_t)n * sizeof(WCHAR));
    if (w) MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
    return w;
}

static const char *wv2_reason(int status)
{
    switch (status) {
        case 200: return "OK";
        case 201: return "Created";
        case 204: return "No Content";
        case 206: return "Partial Content";
        case 301: return "Moved Permanently";
        case 302: return "Found";
        case 303: return "See Other";
        case 304: return "Not Modified";
        case 307: return "Temporary Redirect";
        case 400: return "Bad Request";
        case 401: return "Unauthorized";
        case 403: return "Forbidden";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 419: return "Page Expired";
        case 422: return "Unprocessable Content";
        case 429: return "Too Many Requests";
        case 500: return "Internal Server Error";
        case 503: return "Service Unavailable";
        default:  return status < 400 ? "OK" : "Error";
    }
}

/* ── Hand-written COM objects ──────────────────────────────────────── */

#define WV2_REFCOUNT_METHODS(T) \
    static ULONG STDMETHODCALLTYPE T##_AddRef(void *This) { return (ULONG)InterlockedIncrement(&((T *)This)->ref); } \
    static ULONG STDMETHODCALLTYPE T##_Release(void *This) \
    { \
        LONG r = InterlockedDecrement(&((T *)This)->ref); \
        if (r == 0) T##_free((T *)This); \
        return (ULONG)r; \
    }

/* A callback object: one vtable, Invoke supplied per interface below. */
typedef struct _wv2_handler {
    const void      *vtbl;
    LONG             ref;
    vio_w32_webview *wv;     /* NULL once the webview is gone */
    void            *aux;
    int              async;  /* script handler nobody waits for: it files the script id itself */
    int              done;   /* async: the engine has answered, the slot can be reused */
    unsigned         gen;    /* async: which set_script call this belongs to */
} wv2_handler;

static void wv2_handler_free(wv2_handler *h) { free(h); }
WV2_REFCOUNT_METHODS(wv2_handler)

static wv2_handler *wv2_handler_new(const void *vtbl, vio_w32_webview *wv)
{
    wv2_handler *h = (wv2_handler *)calloc(1, sizeof(*h));
    if (h) { h->vtbl = vtbl; h->ref = 1; h->wv = wv; }
    return h;
}

static int wv2_iid_is(REFIID a, const GUID *own)
{
    return IsEqualIID(a, &IID_IUnknown) || IsEqualIID(a, own);
}

#define WV2_HANDLER_QI(NAME, IIDNAME) \
    static HRESULT STDMETHODCALLTYPE NAME##_QI(void *This, REFIID riid, void **out) \
    { \
        if (wv2_iid_is(riid, &VIO_WV2_IID_##IIDNAME)) { *out = This; wv2_handler_AddRef(This); return S_OK; } \
        *out = NULL; \
        return E_NOINTERFACE; \
    }

/* ── The webview ───────────────────────────────────────────────────── */

typedef struct _wv2_request {
    uint64_t                                   id;
    ICoreWebView2WebResourceRequestedEventArgs *args;
    ICoreWebView2Deferral                      *deferral;
    int                                        status;
    char                                       *headers;   /* "Name: Value\r\n" list, malloc */
    int                                        has_head;
    int                                        done;       /* deferral completed */
    unsigned char                              *buf;       /* body until it is handed over */
    size_t                                     len, cap;
    int                                        ended;
    struct _wv2_request                        *next;
} wv2_request;

struct _vio_w32_webview {
    vio_win32_window        *win;
    void                    *user;
    ICoreWebView2Environment *env;
    ICoreWebView2Controller *ctl;
    ICoreWebView2           *core;
    HRESULT                  env_hr, ctl_hr;
    int                      env_done, ctl_done, script_done;
    WCHAR                   *script_id;      /* the extra script, malloc */
    wv2_request             *requests;
    uint64_t                 next_id;
    int                      has_bounds, bx, by, bw, bh;
    EventRegistrationToken   tok_msg, tok_res, tok_load, tok_title, tok_newwin;
    char                    *title;
    vio_w32_webview         *next;
    wv2_handler             *handlers[8];
    int                      handler_count;
    unsigned                 script_gen;     /* bumped by every set_script */
    wv2_handler             *async[16];      /* set_script calls the engine has not answered yet */
};

static vio_w32_webview *wv2_list;

/* ── Requests ──────────────────────────────────────────────────────── */

static wv2_request *wv2_find(vio_w32_webview *wv, uint64_t id)
{
    for (wv2_request *r = wv->requests; r; r = r->next) if (r->id == id) return r;
    return NULL;
}

static void wv2_request_drop(vio_w32_webview *wv, wv2_request *req)
{
    for (wv2_request **pp = &wv->requests; *pp; pp = &(*pp)->next) {
        if (*pp == req) { *pp = req->next; break; }
    }
    if (req->deferral) {
        if (!req->done) req->deferral->lpVtbl->Complete(req->deferral);
        req->deferral->lpVtbl->Release(req->deferral);
    }
    if (req->args) req->args->lpVtbl->Release(req->args);
    free(req->headers);
    free(req->buf);
    free(req);
}

/* Hand the finished answer to the engine as a memory stream. */
static int wv2_respond(vio_w32_webview *wv, wv2_request *req)
{
    if (req->done || !req->has_head || !req->args) return 0;
    IStream *content = SHCreateMemStream(req->buf, (UINT)req->len);
    free(req->buf);
    req->buf = NULL;
    req->len = req->cap = 0;
    if (!content) return 0;

    WCHAR *headers = wv2_wide(req->headers ? req->headers : "");
    WCHAR *reason = wv2_wide(wv2_reason(req->status));
    ICoreWebView2WebResourceResponse *res = NULL;
    HRESULT hr = wv->env->lpVtbl->CreateWebResourceResponse(wv->env, content, req->status, reason, headers, &res);
    free(headers);
    free(reason);
    content->lpVtbl->Release(content);
    if (FAILED(hr) || !res) return 0;
    req->args->lpVtbl->put_Response(req->args, res);
    res->lpVtbl->Release(res);
    req->deferral->lpVtbl->Complete(req->deferral);
    req->done = 1;
    return 1;
}

/* ── Event handlers ────────────────────────────────────────────────── */

/* environment / controller / script completion: nested pumps wait on these flags */
WV2_HANDLER_QI(wv2_env_done, ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler)
static HRESULT STDMETHODCALLTYPE wv2_env_done_Invoke(void *This, HRESULT hr, ICoreWebView2Environment *env)
{
    vio_w32_webview *wv = ((wv2_handler *)This)->wv;
    if (!wv) return S_OK;
    if (SUCCEEDED(hr) && env) { wv->env = env; env->lpVtbl->AddRef(env); }
    wv->env_hr = hr;
    wv->env_done = 1;
    return S_OK;
}
static const ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandlerVtbl wv2_env_done_vtbl = {
    wv2_env_done_QI, wv2_handler_AddRef, wv2_handler_Release, wv2_env_done_Invoke };

WV2_HANDLER_QI(wv2_ctl_done, ICoreWebView2CreateCoreWebView2ControllerCompletedHandler)
static HRESULT STDMETHODCALLTYPE wv2_ctl_done_Invoke(void *This, HRESULT hr, ICoreWebView2Controller *ctl)
{
    vio_w32_webview *wv = ((wv2_handler *)This)->wv;
    if (!wv) return S_OK;
    if (SUCCEEDED(hr) && ctl) {
        wv->ctl = ctl;
        ctl->lpVtbl->AddRef(ctl);
        ctl->lpVtbl->get_CoreWebView2(ctl, &wv->core);
    }
    wv->ctl_hr = hr;
    wv->ctl_done = 1;
    return S_OK;
}
static const ICoreWebView2CreateCoreWebView2ControllerCompletedHandlerVtbl wv2_ctl_done_vtbl = {
    wv2_ctl_done_QI, wv2_handler_AddRef, wv2_handler_Release, wv2_ctl_done_Invoke };

WV2_HANDLER_QI(wv2_script_done, ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler)
static HRESULT STDMETHODCALLTYPE wv2_script_done_Invoke(void *This, HRESULT hr, LPCWSTR id)
{
    wv2_handler *h = (wv2_handler *)This;
    if (!h->wv) return S_OK;
    if (h->async) {
        /* The engine only answers once the page it is loading is released, so a caller that waited here
         * would deadlock with a request it has not answered yet. A newer set_script supersedes this one:
         * its script is removed again at once, the current one is remembered for the next replacement. */
        if (SUCCEEDED(hr) && id) {
            if (h->gen == h->wv->script_gen) {
                free(h->wv->script_id);
                h->wv->script_id = _wcsdup(id);
            } else if (h->wv->core) {
                h->wv->core->lpVtbl->RemoveScriptToExecuteOnDocumentCreated(h->wv->core, id);
            }
        }
        h->done = 1;
        return S_OK;
    }
    if (SUCCEEDED(hr) && id && h->aux) {   /* aux: where to keep the id of the extra script */
        WCHAR **slot = (WCHAR **)h->aux;
        free(*slot);
        *slot = _wcsdup(id);
    }
    h->wv->script_done = 1;
    return S_OK;
}
static const ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandlerVtbl wv2_script_done_vtbl = {
    wv2_script_done_QI, wv2_handler_AddRef, wv2_handler_Release, wv2_script_done_Invoke };

/* WebResourceRequested: queue the request for PHP, keep the deferral */
WV2_HANDLER_QI(wv2_res, ICoreWebView2WebResourceRequestedEventHandler)
static HRESULT STDMETHODCALLTYPE wv2_res_Invoke(void *This, ICoreWebView2 *sender, ICoreWebView2WebResourceRequestedEventArgs *args)
{
    vio_w32_webview *wv = ((wv2_handler *)This)->wv;
    (void)sender;
    if (!wv) return S_OK;

    ICoreWebView2WebResourceRequest *rq = NULL;
    if (FAILED(args->lpVtbl->get_Request(args, &rq)) || !rq) return S_OK;
    wv2_request *req = (wv2_request *)calloc(1, sizeof(*req));
    if (!req) { rq->lpVtbl->Release(rq); return S_OK; }
    req->id = ++wv->next_id;
    if (FAILED(args->lpVtbl->GetDeferral(args, &req->deferral))) { free(req); rq->lpVtbl->Release(rq); return S_OK; }
    req->args = args;
    args->lpVtbl->AddRef(args);
    req->next = wv->requests;
    wv->requests = req;

    LPWSTR uri = NULL, method = NULL;
    rq->lpVtbl->get_Uri(rq, &uri);
    rq->lpVtbl->get_Method(rq, &method);
    char *uri8 = uri ? w32_utf8(uri) : NULL, *method8 = method ? w32_utf8(method) : NULL;

    /* headers */
    vio_webview_header *hdr = NULL;
    char **hold = NULL;
    int hn = 0, hcap = 0;
    ICoreWebView2HttpRequestHeaders *headers = NULL;
    if (SUCCEEDED(rq->lpVtbl->get_Headers(rq, &headers)) && headers) {
        ICoreWebView2HttpHeadersCollectionIterator *it = NULL;
        if (SUCCEEDED(headers->lpVtbl->GetIterator(headers, &it)) && it) {
            BOOL has = FALSE;
            it->lpVtbl->get_HasCurrentHeader(it, &has);
            while (has) {
                LPWSTR n = NULL, v = NULL;
                if (SUCCEEDED(it->lpVtbl->GetCurrentHeader(it, &n, &v)) && n && v) {
                    if (hn == hcap) {
                        hcap = hcap ? hcap * 2 : 16;
                        hdr = (vio_webview_header *)realloc(hdr, (size_t)hcap * sizeof(*hdr));
                        hold = (char **)realloc(hold, (size_t)hcap * 2 * sizeof(char *));
                    }
                    hold[hn * 2] = w32_utf8(n);
                    hold[hn * 2 + 1] = w32_utf8(v);
                    hdr[hn].name = hold[hn * 2];
                    hdr[hn].value = hold[hn * 2 + 1];
                    hn++;
                }
                if (n) CoTaskMemFree(n);
                if (v) CoTaskMemFree(v);
                BOOL more = FALSE;
                it->lpVtbl->MoveNext(it, &more);
                it->lpVtbl->get_HasCurrentHeader(it, &has);
            }
            it->lpVtbl->Release(it);
        }
        headers->lpVtbl->Release(headers);
    }

    /* body */
    unsigned char *body = NULL;
    size_t blen = 0, bcap = 0;
    IStream *content = NULL;
    if (SUCCEEDED(rq->lpVtbl->get_Content(rq, &content)) && content) {
        unsigned char chunk[65536];
        ULONG n = 0;
        while (SUCCEEDED(content->lpVtbl->Read(content, chunk, sizeof(chunk), &n)) && n > 0) {
            if (blen + n > bcap) {
                bcap = bcap ? bcap * 2 : 65536;
                while (bcap < blen + n) bcap *= 2;
                body = (unsigned char *)realloc(body, bcap);
            }
            memcpy(body + blen, chunk, n);
            blen += n;
        }
        content->lpVtbl->Release(content);
    }

    COREWEBVIEW2_WEB_RESOURCE_CONTEXT ctx = COREWEBVIEW2_WEB_RESOURCE_CONTEXT_OTHER;
    args->lpVtbl->get_ResourceContext(args, &ctx);

    vio_webview_request_event(wv->user, req->id, method8 ? method8 : "GET", uri8 ? uri8 : "", hdr, hn, body, blen,
                              ctx == COREWEBVIEW2_WEB_RESOURCE_CONTEXT_DOCUMENT);

    for (int i = 0; i < hn * 2; i++) free(hold[i]);
    free(hold);
    free(hdr);
    free(body);
    free(uri8);
    free(method8);
    if (uri) CoTaskMemFree(uri);
    if (method) CoTaskMemFree(method);
    rq->lpVtbl->Release(rq);
    return S_OK;
}
static const ICoreWebView2WebResourceRequestedEventHandlerVtbl wv2_res_vtbl = {
    wv2_res_QI, wv2_handler_AddRef, wv2_handler_Release, wv2_res_Invoke };

/* window.chrome.webview.postMessage(string) */
WV2_HANDLER_QI(wv2_msg, ICoreWebView2WebMessageReceivedEventHandler)
static HRESULT STDMETHODCALLTYPE wv2_msg_Invoke(void *This, ICoreWebView2 *sender, ICoreWebView2WebMessageReceivedEventArgs *args)
{
    vio_w32_webview *wv = ((wv2_handler *)This)->wv;
    (void)sender;
    LPWSTR s = NULL;
    if (!wv || FAILED(args->lpVtbl->TryGetWebMessageAsString(args, &s)) || !s) return S_OK;
    char *u = w32_utf8(s);
    if (u) { vio_webview_message_event(wv->user, u, strlen(u)); free(u); }
    CoTaskMemFree(s);
    return S_OK;
}
static const ICoreWebView2WebMessageReceivedEventHandlerVtbl wv2_msg_vtbl = {
    wv2_msg_QI, wv2_handler_AddRef, wv2_handler_Release, wv2_msg_Invoke };

WV2_HANDLER_QI(wv2_load, ICoreWebView2ContentLoadingEventHandler)
static HRESULT STDMETHODCALLTYPE wv2_load_Invoke(void *This, ICoreWebView2 *sender, ICoreWebView2ContentLoadingEventArgs *args)
{
    vio_w32_webview *wv = ((wv2_handler *)This)->wv;
    (void)args;
    LPWSTR src = NULL;
    if (!wv || FAILED(sender->lpVtbl->get_Source(sender, &src)) || !src) return S_OK;
    char *u = w32_utf8(src);
    if (u) { vio_webview_nav_event(wv->user, VIO_WEBVIEW_EV_NAVIGATED, u); free(u); }
    CoTaskMemFree(src);
    return S_OK;
}
static const ICoreWebView2ContentLoadingEventHandlerVtbl wv2_load_vtbl = {
    wv2_load_QI, wv2_handler_AddRef, wv2_handler_Release, wv2_load_Invoke };

WV2_HANDLER_QI(wv2_title, ICoreWebView2DocumentTitleChangedEventHandler)
static HRESULT STDMETHODCALLTYPE wv2_title_Invoke(void *This, ICoreWebView2 *sender, IUnknown *args)
{
    vio_w32_webview *wv = ((wv2_handler *)This)->wv;
    (void)args;
    LPWSTR t = NULL;
    if (!wv || FAILED(sender->lpVtbl->get_DocumentTitle(sender, &t)) || !t) return S_OK;
    char *u = w32_utf8(t);
    if (u && u[0] && !(wv->title && strcmp(wv->title, u) == 0)) {
        free(wv->title);
        wv->title = _strdup(u);
        vio_webview_nav_event(wv->user, VIO_WEBVIEW_EV_TITLE, u);
    }
    free(u);
    CoTaskMemFree(t);
    return S_OK;
}
static const ICoreWebView2DocumentTitleChangedEventHandlerVtbl wv2_title_vtbl = {
    wv2_title_QI, wv2_handler_AddRef, wv2_handler_Release, wv2_title_Invoke };

/* window.open / target=_blank: reported, never opened */
WV2_HANDLER_QI(wv2_newwin, ICoreWebView2NewWindowRequestedEventHandler)
static HRESULT STDMETHODCALLTYPE wv2_newwin_Invoke(void *This, ICoreWebView2 *sender, ICoreWebView2NewWindowRequestedEventArgs *args)
{
    vio_w32_webview *wv = ((wv2_handler *)This)->wv;
    (void)sender;
    if (!wv) return S_OK;
    args->lpVtbl->put_Handled(args, TRUE);
    LPWSTR uri = NULL;
    if (SUCCEEDED(args->lpVtbl->get_Uri(args, &uri)) && uri) {
        char *u = w32_utf8(uri);
        if (u) { vio_webview_nav_event(wv->user, VIO_WEBVIEW_EV_NEW_WINDOW, u); free(u); }
        CoTaskMemFree(uri);
    }
    return S_OK;
}
static const ICoreWebView2NewWindowRequestedEventHandlerVtbl wv2_newwin_vtbl = {
    wv2_newwin_QI, wv2_handler_AddRef, wv2_handler_Release, wv2_newwin_Invoke };

/* ── Environment options: custom scheme registrations ──────────────── */

typedef struct _wv2_scheme {
    const ICoreWebView2CustomSchemeRegistrationVtbl *vtbl;
    LONG   ref;
    WCHAR *name;
    WCHAR *origin;      /* allowed origin: the scheme itself, "scheme://*" */
} wv2_scheme;

static void wv2_scheme_free(wv2_scheme *s) { free(s->name); free(s->origin); free(s); }
WV2_REFCOUNT_METHODS(wv2_scheme)

static HRESULT STDMETHODCALLTYPE wv2_scheme_QI(void *This, REFIID riid, void **out)
{
    if (wv2_iid_is(riid, &VIO_WV2_IID_ICoreWebView2CustomSchemeRegistration)) { *out = This; wv2_scheme_AddRef(This); return S_OK; }
    *out = NULL;
    return E_NOINTERFACE;
}
static HRESULT STDMETHODCALLTYPE wv2_scheme_get_SchemeName(void *This, LPWSTR *v)
{
    *v = (LPWSTR)CoTaskMemAlloc((wcslen(((wv2_scheme *)This)->name) + 1) * sizeof(WCHAR));
    if (!*v) return E_OUTOFMEMORY;
    wcscpy(*v, ((wv2_scheme *)This)->name);
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE wv2_scheme_get_True(void *This, BOOL *v) { (void)This; *v = TRUE; return S_OK; }
static HRESULT STDMETHODCALLTYPE wv2_scheme_put_Ignore(void *This, BOOL v) { (void)This; (void)v; return S_OK; }
static HRESULT STDMETHODCALLTYPE wv2_scheme_GetAllowedOrigins(void *This, UINT32 *count, LPWSTR **origins)
{
    wv2_scheme *s = (wv2_scheme *)This;
    LPWSTR *arr = (LPWSTR *)CoTaskMemAlloc(sizeof(LPWSTR));
    if (!arr) return E_OUTOFMEMORY;
    arr[0] = (LPWSTR)CoTaskMemAlloc((wcslen(s->origin) + 1) * sizeof(WCHAR));
    if (!arr[0]) { CoTaskMemFree(arr); return E_OUTOFMEMORY; }
    wcscpy(arr[0], s->origin);
    *count = 1;
    *origins = arr;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE wv2_scheme_SetAllowedOrigins(void *This, UINT32 count, LPCWSTR *origins)
{
    (void)This; (void)count; (void)origins;
    return S_OK;
}
static const ICoreWebView2CustomSchemeRegistrationVtbl wv2_scheme_vtbl = {
    wv2_scheme_QI, wv2_scheme_AddRef, wv2_scheme_Release,
    wv2_scheme_get_SchemeName, wv2_scheme_get_True /* TreatAsSecure */, wv2_scheme_put_Ignore,
    wv2_scheme_GetAllowedOrigins, wv2_scheme_SetAllowedOrigins,
    wv2_scheme_get_True /* HasAuthorityComponent */, wv2_scheme_put_Ignore,
};

typedef struct _wv2_options {
    const ICoreWebView2EnvironmentOptionsVtbl  *vtbl;      /* first: the pointer handed to the engine */
    const ICoreWebView2EnvironmentOptions4Vtbl *vtbl4;
    LONG         ref;
    wv2_scheme **schemes;
    int          scheme_count;
} wv2_options;

#define WV2_OPT(This) ((wv2_options *)(This))
#define WV2_OPT4(This) ((wv2_options *)((char *)(This) - offsetof(wv2_options, vtbl4)))

static void wv2_options_free(wv2_options *o)
{
    for (int i = 0; i < o->scheme_count; i++) wv2_scheme_Release(o->schemes[i]);
    free(o->schemes);
    free(o);
}
WV2_REFCOUNT_METHODS(wv2_options)

static HRESULT STDMETHODCALLTYPE wv2_options_QI(void *This, REFIID riid, void **out)
{
    wv2_options *o = WV2_OPT(This);
    if (wv2_iid_is(riid, &VIO_WV2_IID_ICoreWebView2EnvironmentOptions)) { *out = &o->vtbl; }
    else if (IsEqualIID(riid, &VIO_WV2_IID_ICoreWebView2EnvironmentOptions4)) { *out = &o->vtbl4; }
    else { *out = NULL; return E_NOINTERFACE; }
    wv2_options_AddRef(o);
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE wv2_options_QI4(void *This, REFIID riid, void **out) { return wv2_options_QI(WV2_OPT4(This), riid, out); }
static ULONG STDMETHODCALLTYPE wv2_options_AddRef4(void *This) { return wv2_options_AddRef(WV2_OPT4(This)); }
static ULONG STDMETHODCALLTYPE wv2_options_Release4(void *This) { return wv2_options_Release(WV2_OPT4(This)); }

static HRESULT wv2_empty_string(LPWSTR *v)
{
    *v = (LPWSTR)CoTaskMemAlloc(sizeof(WCHAR));
    if (!*v) return E_OUTOFMEMORY;
    (*v)[0] = 0;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE wv2_options_get_Empty(void *This, LPWSTR *v) { (void)This; return wv2_empty_string(v); }
static HRESULT STDMETHODCALLTYPE wv2_options_put_Ignore(void *This, LPCWSTR v) { (void)This; (void)v; return S_OK; }
static HRESULT STDMETHODCALLTYPE wv2_options_get_Version(void *This, LPWSTR *v)
{
    static const WCHAR ver[] = L"94.0.992.31";   /* the oldest runtime with custom scheme registrations */
    (void)This;
    *v = (LPWSTR)CoTaskMemAlloc(sizeof(ver));
    if (!*v) return E_OUTOFMEMORY;
    memcpy(*v, ver, sizeof(ver));
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE wv2_options_get_False(void *This, BOOL *v) { (void)This; *v = FALSE; return S_OK; }
static HRESULT STDMETHODCALLTYPE wv2_options_put_IgnoreB(void *This, BOOL v) { (void)This; (void)v; return S_OK; }

static HRESULT STDMETHODCALLTYPE wv2_options_GetSchemes(void *This, UINT32 *count, ICoreWebView2CustomSchemeRegistration ***out)
{
    wv2_options *o = WV2_OPT4(This);
    *count = (UINT32)o->scheme_count;
    *out = NULL;
    if (!o->scheme_count) return S_OK;
    ICoreWebView2CustomSchemeRegistration **arr =
        (ICoreWebView2CustomSchemeRegistration **)CoTaskMemAlloc((size_t)o->scheme_count * sizeof(void *));
    if (!arr) return E_OUTOFMEMORY;
    for (int i = 0; i < o->scheme_count; i++) {
        arr[i] = (ICoreWebView2CustomSchemeRegistration *)o->schemes[i];
        wv2_scheme_AddRef(o->schemes[i]);
    }
    *out = arr;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE wv2_options_SetSchemes(void *This, UINT32 count, ICoreWebView2CustomSchemeRegistration **regs)
{
    (void)This; (void)count; (void)regs;
    return S_OK;
}

static const ICoreWebView2EnvironmentOptionsVtbl wv2_options_vtbl = {
    wv2_options_QI, wv2_options_AddRef, wv2_options_Release,
    wv2_options_get_Empty, wv2_options_put_Ignore,      /* AdditionalBrowserArguments */
    wv2_options_get_Empty, wv2_options_put_Ignore,      /* Language */
    wv2_options_get_Version, wv2_options_put_Ignore,    /* TargetCompatibleBrowserVersion */
    wv2_options_get_False, wv2_options_put_IgnoreB,     /* AllowSingleSignOnUsingOSPrimaryAccount */
};
static const ICoreWebView2EnvironmentOptions4Vtbl wv2_options4_vtbl = {
    wv2_options_QI4, wv2_options_AddRef4, wv2_options_Release4,
    wv2_options_GetSchemes, wv2_options_SetSchemes,
};

static wv2_options *wv2_options_new(const vio_webview_desc *d)
{
    wv2_options *o = (wv2_options *)calloc(1, sizeof(*o));
    if (!o) return NULL;
    o->vtbl = &wv2_options_vtbl;
    o->vtbl4 = &wv2_options4_vtbl;
    o->ref = 1;
    if (d->scheme_count) o->schemes = (wv2_scheme **)calloc((size_t)d->scheme_count, sizeof(wv2_scheme *));
    for (int i = 0; i < d->scheme_count && o->schemes; i++) {
        wv2_scheme *s = (wv2_scheme *)calloc(1, sizeof(*s));
        if (!s) break;
        s->vtbl = &wv2_scheme_vtbl;
        s->ref = 1;
        s->name = wv2_wide(d->schemes[i]);
        size_t n = wcslen(s->name) + 4;
        s->origin = (WCHAR *)malloc((n + 1) * sizeof(WCHAR));
        swprintf(s->origin, n + 1, L"%ls://*", s->name);
        o->schemes[o->scheme_count++] = s;
    }
    return o;
}

/* ── Finding and starting the engine ───────────────────────────────── */

typedef HRESULT (STDAPICALLTYPE *wv2_create_env_fn)(PCWSTR browserDir, PCWSTR userDataDir, IUnknown *options,
                                                    ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler *handler);
typedef HRESULT (STDAPICALLTYPE *wv2_create_env_internal_fn)(BOOL checkRunning, int runtimeType, PCWSTR userDataDir,
                                                             IUnknown *options,
                                                             ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler *handler);

static wv2_create_env_fn          wv2_create_env;
static wv2_create_env_internal_fn wv2_create_env_internal;
static int                        wv2_probed, wv2_ready;
static char                       wv2_reason_buf[256];

static int wv2_runtime_dll(WCHAR *out, size_t cap)
{
    static const WCHAR *keys[] = {
        L"SOFTWARE\\WOW6432Node\\Microsoft\\EdgeUpdate\\Clients\\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}",
        L"SOFTWARE\\Microsoft\\EdgeUpdate\\Clients\\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}",
    };
    HKEY roots[] = { HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER };
    for (int r = 0; r < 2; r++) {
        for (int k = 0; k < 2; k++) {
            HKEY h;
            if (RegOpenKeyExW(roots[r], keys[k], 0, KEY_READ | KEY_WOW64_64KEY, &h) != ERROR_SUCCESS) continue;
            WCHAR ver[64];
            DWORD n = sizeof(ver), type = 0;
            LONG rc = RegQueryValueExW(h, L"pv", NULL, &type, (BYTE *)ver, &n);
            RegCloseKey(h);
            if (rc != ERROR_SUCCESS || type != REG_SZ) continue;
            WCHAR base[MAX_PATH];
            const WCHAR *envs[] = { L"ProgramFiles(x86)", L"ProgramFiles", L"LOCALAPPDATA" };
            const WCHAR *sub[] = { L"\\Microsoft\\EdgeWebView\\Application\\", L"\\Microsoft\\EdgeWebView\\Application\\",
                                   L"\\Microsoft\\EdgeWebView\\Application\\" };
            for (int e = 0; e < 3; e++) {
                if (!GetEnvironmentVariableW(envs[e], base, MAX_PATH)) continue;
                _snwprintf(out, cap, L"%ls%ls%ls\\EBWebView\\x64\\EmbeddedBrowserWebView.dll", base, sub[e], ver);
                out[cap - 1] = 0;
                if (GetFileAttributesW(out) != INVALID_FILE_ATTRIBUTES) return 1;
            }
        }
    }
    return 0;
}

static int wv2_probe(void)
{
    if (wv2_probed) return wv2_ready;
    wv2_probed = 1;

    HMODULE loader = LoadLibraryW(L"WebView2Loader.dll");
    if (loader) {
        wv2_create_env = (wv2_create_env_fn)GetProcAddress(loader, "CreateCoreWebView2EnvironmentWithOptions");
        if (wv2_create_env) { wv2_ready = 1; return 1; }
    }
    WCHAR dll[MAX_PATH * 2];
    if (!wv2_runtime_dll(dll, sizeof(dll) / sizeof(dll[0]))) {
        snprintf(wv2_reason_buf, sizeof(wv2_reason_buf), "the WebView2 runtime is not installed");
        return 0;
    }
    HMODULE rt = LoadLibraryW(dll);
    if (rt) wv2_create_env_internal = (wv2_create_env_internal_fn)GetProcAddress(rt, "CreateWebViewEnvironmentWithOptionsInternal");
    if (!wv2_create_env_internal) {
        snprintf(wv2_reason_buf, sizeof(wv2_reason_buf), "the WebView2 runtime cannot be loaded");
        return 0;
    }
    wv2_ready = 1;
    return 1;
}

/* A user data folder per scheme set: an environment with other options cannot share one. */
static WCHAR *wv2_user_data(const vio_webview_desc *d)
{
    WCHAR base[MAX_PATH], exe[MAX_PATH];
    if (GetEnvironmentVariableW(L"VIO_WEBVIEW2_USER_DATA", base, MAX_PATH) == 0) {
        if (!GetEnvironmentVariableW(L"LOCALAPPDATA", base, MAX_PATH)) return NULL;
        wcscat(base, L"\\php-vio\\WebView2");
    }
    GetModuleFileNameW(NULL, exe, MAX_PATH);
    WCHAR *name = wcsrchr(exe, L'\\');
    name = name ? name + 1 : exe;
    WCHAR *dot = wcsrchr(name, L'.');
    if (dot) *dot = 0;
    unsigned h = 2166136261u;
    for (int i = 0; i < d->scheme_count; i++) for (const char *c = d->schemes[i]; *c; c++) h = (h ^ (unsigned char)*c) * 16777619u;
    WCHAR *out = (WCHAR *)malloc(MAX_PATH * 2 * sizeof(WCHAR));
    if (!out) return NULL;
    _snwprintf(out, MAX_PATH * 2, L"%ls\\%ls-%08x", base, name, h);
    out[MAX_PATH * 2 - 1] = 0;
    SHCreateDirectoryExW(NULL, out, NULL);
    return out;
}

/* Run this thread's messages until *flag is set (the engine answers through them). */
static int wv2_wait(const int *flag, DWORD timeout_ms)
{
    DWORD end = GetTickCount() + timeout_ms;
    while (!*flag) {
        MSG msg;
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (*flag) break;
        DWORD left = end - GetTickCount();
        if ((int)left <= 0) return 0;
        MsgWaitForMultipleObjectsEx(0, NULL, left < 50 ? left : 50, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    }
    return 1;
}

/* ── Bridge script ─────────────────────────────────────────────────── */

static const WCHAR wv2_bridge[] =
    L"(function () {"
    L"  if (window.vio) return;"
    L"  var w = window.chrome.webview;"
    L"  window.vio = Object.freeze({ postMessage: function (v) { w.postMessage(JSON.stringify(v === undefined ? null : v)); } });"
    L"  Object.defineProperty(window, '__vioPost', { value: function (s) { w.postMessage(String(s)); } });"
    L"})();";

static void wv2_keep(vio_w32_webview *wv, wv2_handler *h)
{
    if (h && wv->handler_count < 8) wv->handlers[wv->handler_count++] = h;
}

static int wv2_add_script(vio_w32_webview *wv, const WCHAR *js, WCHAR **id_slot)
{
    wv2_handler *h = wv2_handler_new(&wv2_script_done_vtbl, wv);
    if (!h) return 0;
    h->aux = id_slot;
    wv->script_done = 0;
    HRESULT hr = wv->core->lpVtbl->AddScriptToExecuteOnDocumentCreated(wv->core, js, (ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler *)h);
    int ok = SUCCEEDED(hr) && wv2_wait(&wv->script_done, 10000);
    h->wv = NULL;
    wv2_handler_Release(h);
    return ok;
}

/* Register a document-start script without waiting for the engine's answer. */
static int wv2_add_script_async(vio_w32_webview *wv, const WCHAR *js)
{
    int slot = -1;
    for (int i = 0; i < 16; i++) {
        wv2_handler *o = wv->async[i];
        if (o && o->done) { wv2_handler_Release(o); wv->async[i] = NULL; o = NULL; }
        if (!o && slot < 0) slot = i;
    }
    if (slot < 0) return wv2_add_script(wv, js, &wv->script_id);   /* sixteen in flight: wait for this one */
    wv2_handler *h = wv2_handler_new(&wv2_script_done_vtbl, wv);
    if (!h) return 0;
    h->async = 1;
    h->gen = wv->script_gen;
    HRESULT hr = wv->core->lpVtbl->AddScriptToExecuteOnDocumentCreated(wv->core, js, (ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler *)h);
    if (FAILED(hr)) { h->wv = NULL; wv2_handler_Release(h); return 0; }
    wv->async[slot] = h;
    return 1;
}

/* ── Placement ─────────────────────────────────────────────────────── */

static void wv2_place(vio_w32_webview *wv)
{
    if (!wv->ctl) return;
    RECT r;
    if (wv->has_bounds) {
        float s = (float)w32_window_dpi(wv->win->hwnd) / 96.0f;
        r.left = (LONG)(wv->bx * s);
        r.top = (LONG)(wv->by * s);
        r.right = r.left + (LONG)(wv->bw * s);
        r.bottom = r.top + (LONG)(wv->bh * s);
    } else {
        GetClientRect(wv->win->hwnd, &r);
    }
    wv->ctl->lpVtbl->put_Bounds(wv->ctl, r);
}

/* WM_SIZE of a window: the webviews that fill it follow */
static void w32_webview_resize(HWND hwnd)
{
    for (vio_w32_webview *wv = wv2_list; wv; wv = wv->next) {
        if (wv->win && wv->win->hwnd == hwnd && !wv->has_bounds) wv2_place(wv);
    }
}

/* ── Platform slots ────────────────────────────────────────────────── */

static void *w32_webview_create(vio_window_handle h, const vio_webview_desc *d)
{
    vio_win32_window *w = (vio_win32_window *)h;
    if (!w || !w->hwnd || !wv2_probe()) return NULL;
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

    vio_w32_webview *wv = (vio_w32_webview *)calloc(1, sizeof(*wv));
    if (!wv) return NULL;
    wv->win = w;
    wv->user = d->user;
    wv->has_bounds = d->has_bounds;
    wv->bx = d->x; wv->by = d->y; wv->bw = d->width; wv->bh = d->height;
    wv->next = wv2_list;
    wv2_list = wv;

    WCHAR *data = wv2_user_data(d);
    wv2_options *opts = wv2_options_new(d);
    wv2_handler *eh = wv2_handler_new(&wv2_env_done_vtbl, wv);
    HRESULT hr = E_FAIL;
    if (data && opts && eh) {
        if (wv2_create_env) hr = wv2_create_env(NULL, data, (IUnknown *)opts, (ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler *)eh);
        else hr = wv2_create_env_internal(TRUE, 0, data, (IUnknown *)opts, (ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler *)eh);
    }
    int ok = SUCCEEDED(hr) && wv2_wait(&wv->env_done, 30000) && SUCCEEDED(wv->env_hr) && wv->env;
    if (!ok) php_error_docref(NULL, E_WARNING, "vio_webview: creating the WebView2 environment failed (0x%08lx)", (unsigned long)(SUCCEEDED(hr) ? wv->env_hr : hr));
    if (eh) { eh->wv = NULL; wv2_handler_Release(eh); }
    if (opts) wv2_options_Release(opts);
    free(data);

    if (ok) {
        wv2_handler *ch = wv2_handler_new(&wv2_ctl_done_vtbl, wv);
        hr = ch ? wv->env->lpVtbl->CreateCoreWebView2Controller(wv->env, w->hwnd, (ICoreWebView2CreateCoreWebView2ControllerCompletedHandler *)ch) : E_OUTOFMEMORY;
        ok = SUCCEEDED(hr) && wv2_wait(&wv->ctl_done, 30000) && SUCCEEDED(wv->ctl_hr) && wv->ctl && wv->core;
        if (!ok) php_error_docref(NULL, E_WARNING, "vio_webview: creating the WebView2 controller failed (0x%08lx)", (unsigned long)(SUCCEEDED(hr) ? wv->ctl_hr : hr));
        if (ch) { ch->wv = NULL; wv2_handler_Release(ch); }
    }
    if (!ok) goto fail;

    ICoreWebView2Settings *settings = NULL;
    if (SUCCEEDED(wv->core->lpVtbl->get_Settings(wv->core, &settings)) && settings) {
        settings->lpVtbl->put_AreDevToolsEnabled(settings, d->devtools ? TRUE : FALSE);
        settings->lpVtbl->put_AreDefaultContextMenusEnabled(settings, d->devtools ? TRUE : FALSE);
        settings->lpVtbl->put_IsStatusBarEnabled(settings, FALSE);
        settings->lpVtbl->Release(settings);
    }
    if (d->transparent) {
        ICoreWebView2Controller2 *c2 = NULL;
        if (SUCCEEDED(wv->ctl->lpVtbl->QueryInterface(wv->ctl, &VIO_WV2_IID_ICoreWebView2Controller2, (void **)&c2)) && c2) {
            COREWEBVIEW2_COLOR clear = { 0, 0, 0, 0 };
            c2->lpVtbl->put_DefaultBackgroundColor(c2, clear);
            c2->lpVtbl->Release(c2);
        }
    }

    /* events */
    wv2_handler *hm = wv2_handler_new(&wv2_msg_vtbl, wv), *hr_ = wv2_handler_new(&wv2_res_vtbl, wv),
                *hl = wv2_handler_new(&wv2_load_vtbl, wv), *ht = wv2_handler_new(&wv2_title_vtbl, wv),
                *hn = wv2_handler_new(&wv2_newwin_vtbl, wv);
    wv2_keep(wv, hm); wv2_keep(wv, hr_); wv2_keep(wv, hl); wv2_keep(wv, ht); wv2_keep(wv, hn);
    if (hm) wv->core->lpVtbl->add_WebMessageReceived(wv->core, (ICoreWebView2WebMessageReceivedEventHandler *)hm, &wv->tok_msg);
    if (hr_) wv->core->lpVtbl->add_WebResourceRequested(wv->core, (ICoreWebView2WebResourceRequestedEventHandler *)hr_, &wv->tok_res);
    if (hl) wv->core->lpVtbl->add_ContentLoading(wv->core, (ICoreWebView2ContentLoadingEventHandler *)hl, &wv->tok_load);
    if (ht) wv->core->lpVtbl->add_DocumentTitleChanged(wv->core, (ICoreWebView2DocumentTitleChangedEventHandler *)ht, &wv->tok_title);
    if (hn) wv->core->lpVtbl->add_NewWindowRequested(wv->core, (ICoreWebView2NewWindowRequestedEventHandler *)hn, &wv->tok_newwin);
    for (int i = 0; i < d->scheme_count; i++) {
        WCHAR *filter = wv2_wide(d->schemes[i]);
        if (!filter) continue;
        WCHAR pattern[256];
        _snwprintf(pattern, 256, L"%ls://*", filter);
        pattern[255] = 0;
        wv->core->lpVtbl->AddWebResourceRequestedFilter(wv->core, pattern, COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL);
        free(filter);
    }

    wv2_add_script(wv, wv2_bridge, NULL);
    if (d->script && d->script[0]) {
        WCHAR *js = wv2_wide(d->script);
        if (js) { wv2_add_script(wv, js, &wv->script_id); free(js); }
    }

    wv2_place(wv);
    wv->ctl->lpVtbl->put_IsVisible(wv->ctl, TRUE);
    {
        WCHAR *url = wv2_wide(d->url ? d->url : "about:blank");
        if (url) { wv->core->lpVtbl->Navigate(wv->core, url); free(url); }
    }
    return wv;

fail:
    {
        for (vio_w32_webview **pp = &wv2_list; *pp; pp = &(*pp)->next) if (*pp == wv) { *pp = wv->next; break; }
        if (wv->ctl) { wv->ctl->lpVtbl->Close(wv->ctl); wv->ctl->lpVtbl->Release(wv->ctl); }
        if (wv->core) wv->core->lpVtbl->Release(wv->core);
        if (wv->env) wv->env->lpVtbl->Release(wv->env);
        free(wv);
    }
    return NULL;
}

static void w32_webview_destroy(void *p)
{
    vio_w32_webview *wv = (vio_w32_webview *)p;
    if (!wv) return;
    for (vio_w32_webview **pp = &wv2_list; *pp; pp = &(*pp)->next) if (*pp == wv) { *pp = wv->next; break; }
    for (int i = 0; i < wv->handler_count; i++) { wv->handlers[i]->wv = NULL; }
    for (int i = 0; i < 16; i++) if (wv->async[i]) wv->async[i]->wv = NULL;
    if (wv->core) {
        wv->core->lpVtbl->remove_WebMessageReceived(wv->core, wv->tok_msg);
        wv->core->lpVtbl->remove_WebResourceRequested(wv->core, wv->tok_res);
        wv->core->lpVtbl->remove_ContentLoading(wv->core, wv->tok_load);
        wv->core->lpVtbl->remove_DocumentTitleChanged(wv->core, wv->tok_title);
        wv->core->lpVtbl->remove_NewWindowRequested(wv->core, wv->tok_newwin);
    }
    while (wv->requests) wv2_request_drop(wv, wv->requests);
    for (int i = 0; i < wv->handler_count; i++) wv2_handler_Release(wv->handlers[i]);
    for (int i = 0; i < 16; i++) if (wv->async[i]) wv2_handler_Release(wv->async[i]);
    if (wv->ctl) { wv->ctl->lpVtbl->Close(wv->ctl); wv->ctl->lpVtbl->Release(wv->ctl); }
    if (wv->core) wv->core->lpVtbl->Release(wv->core);
    if (wv->env) wv->env->lpVtbl->Release(wv->env);
    free(wv->script_id);
    free(wv->title);
    free(wv);
}

static int w32_webview_navigate(void *p, const char *url)
{
    vio_w32_webview *wv = (vio_w32_webview *)p;
    WCHAR *w = wv2_wide(url);
    if (!wv || !w) { free(w); return 0; }
    HRESULT hr = wv->core->lpVtbl->Navigate(wv->core, w);
    free(w);
    return SUCCEEDED(hr);
}

static int w32_webview_eval(void *p, const char *js)
{
    vio_w32_webview *wv = (vio_w32_webview *)p;
    WCHAR *w = wv2_wide(js);
    if (!wv || !w) { free(w); return 0; }
    HRESULT hr = wv->core->lpVtbl->ExecuteScript(wv->core, w, NULL);
    free(w);
    return SUCCEEDED(hr);
}

static int w32_webview_set_bounds(void *p, int has_bounds, int x, int y, int width, int height)
{
    vio_w32_webview *wv = (vio_w32_webview *)p;
    wv->has_bounds = has_bounds;
    wv->bx = x; wv->by = y; wv->bw = width; wv->bh = height;
    wv2_place(wv);
    return 1;
}

static int w32_webview_set_script(void *p, const char *js)
{
    vio_w32_webview *wv = (vio_w32_webview *)p;
    wv->script_gen++;
    if (wv->script_id) {
        wv->core->lpVtbl->RemoveScriptToExecuteOnDocumentCreated(wv->core, wv->script_id);
        free(wv->script_id);
        wv->script_id = NULL;
    }
    if (js && js[0]) {
        WCHAR *w = wv2_wide(js);
        if (w) { wv2_add_script_async(wv, w); free(w); }
    }
    return 1;
}

static int w32_webview_reply_head(void *p, uint64_t id, int status, const vio_webview_header *h, int count)
{
    vio_w32_webview *wv = (vio_w32_webview *)p;
    wv2_request *req = wv2_find(wv, id);
    if (!req || req->done || req->has_head) return 0;
    size_t need = 1;
    for (int i = 0; i < count; i++) need += strlen(h[i].name) + strlen(h[i].value) + 4;
    req->headers = (char *)malloc(need);
    if (!req->headers) return 0;
    char *o = req->headers;
    for (int i = 0; i < count; i++) o += sprintf(o, "%s: %s\r\n", h[i].name, h[i].value);
    *o = 0;
    req->status = status;
    req->has_head = 1;
    return 1;
}

static int w32_webview_reply_data(void *p, uint64_t id, const void *data, size_t len)
{
    vio_w32_webview *wv = (vio_w32_webview *)p;
    wv2_request *req = wv2_find(wv, id);
    if (!req || !len) return req != NULL;
    if (req->done) return 0;
    if (req->len + len > req->cap) {
        size_t cap = req->cap ? req->cap : 65536;
        while (cap < req->len + len) cap *= 2;
        unsigned char *nb = (unsigned char *)realloc(req->buf, cap);
        if (!nb) return 0;
        req->buf = nb;
        req->cap = cap;
    }
    memcpy(req->buf + req->len, data, len);
    req->len += len;
    return 1;
}

static int w32_webview_reply_end(void *p, uint64_t id)
{
    vio_w32_webview *wv = (vio_w32_webview *)p;
    wv2_request *req = wv2_find(wv, id);
    if (!req) return 0;
    req->ended = 1;
    if (!req->done) {
        int ok = wv2_respond(wv, req);
        wv2_request_drop(wv, req);
        return ok;
    }
    return 1;
}

static int w32_webview_reply_fail(void *p, uint64_t id)
{
    vio_w32_webview *wv = (vio_w32_webview *)p;
    wv2_request *req = wv2_find(wv, id);
    if (!req) return 0;
    wv2_request_drop(wv, req);   /* completes the deferral without a response: a network error */
    return 1;
}

static int w32_available(int feature)
{
    if (feature == VIO_PLATFORM_FEATURE_WEBVIEW) return wv2_probe();
    return 1;
}
