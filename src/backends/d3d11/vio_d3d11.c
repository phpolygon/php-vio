/*
 * php-vio - Direct3D 11 Backend implementation
 *
 * Uses D3D11 immediate-mode rendering with DXGI 1.2 swapchain.
 * Shaders: GLSL -> SPIR-V -> HLSL (SM 5.0) via SPIRV-Cross -> DXBC via D3DCompile.
 */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "php.h"

#ifdef HAVE_D3D11

#define COBJMACROS
#define INITGUID
#include <d3d11.h>
#include <dxgi1_2.h>
#include <d3dcompiler.h>

#include "../../../include/vio_platform.h"

#include "vio_d3d11.h"
#include "../vio_d3d_common.h"
#include "../vio_d3d_shader_check.h"
#include "../../vio_shader_cache.h"
#include "../../vio_texture.h"
#include "../../vio_font.h"
#include "../../vio_texfmt.h"
#include "../../vio_shader_reflect.h"
#include "../../vio_shader_compiler.h"  /* vio_compile_glsl_stage_to_spirv — geometry / tessellation stages */
#include "../../vio_tess_hlsl.h"

static HRESULT d3d11_compile_cached(const char *src, const char *entry_tag, const char *profile,
                                    UINT flags, ID3DBlob **out_blob);
#include <string.h>
#include <stdlib.h>

vio_d3d11_state vio_d3d11 = {0};

/* Currently bound pipeline (for vertex stride in draw calls) */
static vio_d3d11_pipeline *d3d11_current_pipeline = NULL;
/* Input layout last set on the context and the pipeline it came from. */
static ID3D11InputLayout  *d3d11_current_il = NULL;
static vio_d3d11_pipeline *d3d11_current_il_owner = NULL;

/* Forward declarations for SPIRV-Cross HLSL transpilation (in vio_shader_reflect.c) */
extern char *vio_spirv_to_hlsl(const uint32_t *spirv, size_t spirv_size,
                                int shader_model, char **error_msg);
/* Forward declaration for GLSL -> SPIR-V (in vio_shader_compiler.c) */
extern uint32_t *vio_compile_glsl_to_spirv(const char *source, int stage,
                                            size_t *out_size, char **error_msg);
/* Forward declaration for GLSL compute -> SPIR-V (in vio_shader_compiler.c) */
extern uint32_t *vio_compile_glsl_compute_to_spirv(const char *source,
                                                   size_t *out_size, char **error_msg);

/* ── Helpers ──────────────────────────────────────────────────────── */
/* vio_format_to_dxgi, vio_format_byte_size, vio_usage_to_semantic from vio_d3d_common.h */

static D3D11_PRIMITIVE_TOPOLOGY vio_topology_to_d3d11(vio_topology t, int patch_vertices)
{
    switch (t) {
        case VIO_TRIANGLES:      return D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
        case VIO_TRIANGLE_STRIP: return D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP;
        case VIO_LINES:          return D3D11_PRIMITIVE_TOPOLOGY_LINELIST;
        case VIO_LINE_STRIP:     return D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP;
        case VIO_POINTS:         return D3D11_PRIMITIVE_TOPOLOGY_POINTLIST;
        case VIO_LINES_ADJACENCY:          return D3D11_PRIMITIVE_TOPOLOGY_LINELIST_ADJ;
        case VIO_LINE_STRIP_ADJACENCY:     return D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP_ADJ;
        case VIO_TRIANGLES_ADJACENCY:      return D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST_ADJ;
        case VIO_TRIANGLE_STRIP_ADJACENCY: return D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP_ADJ;
        case VIO_TRIANGLE_FAN:   return D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST; /* no native fan */
        case VIO_PATCHES: {
            /* N_CONTROL_POINT_PATCHLIST values are contiguous from 1 (=33). */
            int n = patch_vertices > 0 ? patch_vertices : 3;
            if (n > 32) n = 32;
            return (D3D11_PRIMITIVE_TOPOLOGY)(D3D11_PRIMITIVE_TOPOLOGY_1_CONTROL_POINT_PATCHLIST + (n - 1));
        }
        default:                 return D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
    }
}

/* ── Create render target & depth views ───────────────────────────── */

static int d3d11_create_views(void)
{
    HRESULT hr;
    ID3D11Texture2D *back_buffer = NULL;

    /* Get back buffer from swapchain */
    hr = IDXGISwapChain1_GetBuffer(vio_d3d11.swapchain, 0,
                                    &IID_ID3D11Texture2D, (void **)&back_buffer);
    if (FAILED(hr)) {
        php_error_docref(NULL, E_WARNING, "D3D11: Failed to get back buffer (0x%08lx)", hr);
        return -1;
    }

    hr = ID3D11Device_CreateRenderTargetView(vio_d3d11.device,
                                              (ID3D11Resource *)back_buffer,
                                              NULL, &vio_d3d11.rtv);
    ID3D11Texture2D_Release(back_buffer);
    if (FAILED(hr)) {
        php_error_docref(NULL, E_WARNING, "D3D11: Failed to create RTV (0x%08lx)", hr);
        return -1;
    }

    /* Create depth-stencil buffer */
    D3D11_TEXTURE2D_DESC depth_desc = {0};
    depth_desc.Width = vio_d3d11.width;
    depth_desc.Height = vio_d3d11.height;
    depth_desc.MipLevels = 1;
    depth_desc.ArraySize = 1;
    depth_desc.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
    depth_desc.SampleDesc.Count = 1;
    depth_desc.SampleDesc.Quality = 0;
    depth_desc.Usage = D3D11_USAGE_DEFAULT;
    depth_desc.BindFlags = D3D11_BIND_DEPTH_STENCIL;

    hr = ID3D11Device_CreateTexture2D(vio_d3d11.device, &depth_desc,
                                       NULL, &vio_d3d11.depth_buffer);
    if (FAILED(hr)) {
        php_error_docref(NULL, E_WARNING, "D3D11: Failed to create depth buffer (0x%08lx)", hr);
        return -1;
    }

    hr = ID3D11Device_CreateDepthStencilView(vio_d3d11.device,
                                              (ID3D11Resource *)vio_d3d11.depth_buffer,
                                              NULL, &vio_d3d11.dsv);
    if (FAILED(hr)) {
        php_error_docref(NULL, E_WARNING, "D3D11: Failed to create DSV (0x%08lx)", hr);
        return -1;
    }

    return 0;
}

static void d3d11_release_views(void)
{
    if (vio_d3d11.rtv) {
        ID3D11RenderTargetView_Release(vio_d3d11.rtv);
        vio_d3d11.rtv = NULL;
    }
    if (vio_d3d11.dsv) {
        ID3D11DepthStencilView_Release(vio_d3d11.dsv);
        vio_d3d11.dsv = NULL;
    }
    if (vio_d3d11.depth_buffer) {
        ID3D11Texture2D_Release(vio_d3d11.depth_buffer);
        vio_d3d11.depth_buffer = NULL;
    }
    /* Mirror + staging must be recreated at the new size after a swapchain resize.
     * Both are dropped together so they can never disagree on dimensions. */
    if (vio_d3d11.readback_mirror) {
        ID3D11Texture2D_Release(vio_d3d11.readback_mirror);
        vio_d3d11.readback_mirror = NULL;
    }
    if (vio_d3d11.readback_staging) {
        ID3D11Texture2D_Release(vio_d3d11.readback_staging);
        vio_d3d11.readback_staging = NULL;
    }
    vio_d3d11.readback_w = 0;
    vio_d3d11.readback_h = 0;
}

/* ── Lifecycle ────────────────────────────────────────────────────── */

static int d3d11_init(vio_config *cfg)
{
    vio_hlsl_set_16bit_types(0);   /* FXC 5.0 has no native 16-bit types; undo a D3D12 SM 6.2 context */
    HRESULT hr;
    UINT create_flags = 0;

    if (cfg->debug) {
        create_flags |= D3D11_CREATE_DEVICE_DEBUG;
        vio_d3d11.debug_enabled = 1;
    }

    D3D_FEATURE_LEVEL requested_levels[] = {
        D3D_FEATURE_LEVEL_11_1,
        D3D_FEATURE_LEVEL_11_0,
    };

    /* Use WARP if headless (software renderer, no GPU needed).
     * VIO_D3D_HEADLESS_HARDWARE=1 keeps the GPU for headless contexts, so the
     * headless test suite can cover hardware-only paths. */
    const char *hw_env = getenv("VIO_D3D_HEADLESS_HARDWARE");
    D3D_DRIVER_TYPE driver_type = cfg->headless && !cfg->headless_hardware && !(hw_env && *hw_env && strcmp(hw_env, "0") != 0)
        ? D3D_DRIVER_TYPE_WARP
        : D3D_DRIVER_TYPE_HARDWARE;
    IDXGIAdapter1 *chosen = NULL;
    if (cfg->adapter_name[0]) {
        /* Explicit choice ('adapter' option): the first adapter whose name contains it. */
        IDXGIFactory1 *f1 = NULL;
        if (SUCCEEDED(CreateDXGIFactory1(&IID_IDXGIFactory1, (void **)&f1))) {
            for (UINT i = 0; IDXGIFactory1_EnumAdapters1(f1, i, &chosen) != DXGI_ERROR_NOT_FOUND; i++) {
                DXGI_ADAPTER_DESC1 desc;
                char name[256];
                IDXGIAdapter1_GetDesc1(chosen, &desc);
                if (WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, name, (int)sizeof(name), NULL, NULL) <= 0) name[0] = '\0';
                if (vio_adapter_name_matches(name, cfg->adapter_name)) {
                    if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) vio_d3d_load_warp();
                    break;
                }
                IDXGIAdapter1_Release(chosen);
                chosen = NULL;
            }
            IDXGIFactory1_Release(f1);
        }
        if (!chosen) {
            php_error_docref(NULL, E_WARNING, "D3D11: adapter '%s' not found", cfg->adapter_name);
            return -1;
        }
        driver_type = D3D_DRIVER_TYPE_UNKNOWN;
    }
    if (driver_type == D3D_DRIVER_TYPE_WARP) vio_d3d_load_warp();

    hr = D3D11CreateDevice(
        (IDXGIAdapter *)chosen,         /* adapter (NULL = default) */
        driver_type,
        NULL,                           /* software module */
        create_flags,
        requested_levels, 2,
        D3D11_SDK_VERSION,
        &vio_d3d11.device,
        &vio_d3d11.feature_level,
        &vio_d3d11.context
    );
    if (chosen) IDXGIAdapter1_Release(chosen);

    if (FAILED(hr)) {
        php_error_docref(NULL, E_WARNING, "D3D11: Failed to create device (0x%08lx)", hr);
        return -1;
    }

    /* The adapter the device runs on (vio_gpu_info). */
    {
        IDXGIDevice *dxgi_device = NULL;
        if (SUCCEEDED(ID3D11Device_QueryInterface(vio_d3d11.device, &IID_IDXGIDevice, (void **)&dxgi_device))) {
            IDXGIAdapter *adapter = NULL;
            if (SUCCEEDED(IDXGIDevice_GetAdapter(dxgi_device, &adapter))) {
                DXGI_ADAPTER_DESC ad;
                if (SUCCEEDED(IDXGIAdapter_GetDesc(adapter, &ad))) {
                    vio_d3d11.vram_bytes = (uint64_t)ad.DedicatedVideoMemory;
                    vio_dxgi_adapter_identity(adapter, &vio_d3d11.vendor_id, vio_d3d11.driver,
                                              sizeof(vio_d3d11.driver), &vio_d3d11.software_adapter);
                    if (WideCharToMultiByte(CP_UTF8, 0, ad.Description, -1, vio_d3d11.gpu_name,
                                            (int)sizeof(vio_d3d11.gpu_name), NULL, NULL) <= 0)
                        vio_d3d11.gpu_name[0] = '\0';
                }
                IDXGIAdapter_Release(adapter);
            }
            IDXGIDevice_Release(dxgi_device);
        }
    }

    /* Debug interface */
    if (vio_d3d11.debug_enabled) {
        ID3D11Device_QueryInterface(vio_d3d11.device, &IID_ID3D11Debug,
                                     (void **)&vio_d3d11.debug_interface);
    }

    /* Create DXGI factory */
    hr = CreateDXGIFactory1(&IID_IDXGIFactory2, (void **)&vio_d3d11.factory);
    if (FAILED(hr)) {
        php_error_docref(NULL, E_WARNING, "D3D11: Failed to create DXGI factory (0x%08lx)", hr);
        return -1;
    }

    /* Probe DXGI_FEATURE_PRESENT_ALLOW_TEARING once. Requires IDXGIFactory5
     * (Windows 10 1511+); on older DXGI the QI simply fails and we keep the
     * vsync-throttled behaviour. Never assume the feature — a driver/OS without
     * it will fail Present() outright if the flag is passed. */
    {
        IDXGIFactory5 *factory5 = NULL;
        if (SUCCEEDED(IDXGIFactory2_QueryInterface(vio_d3d11.factory,
                                                   &IID_IDXGIFactory5,
                                                   (void **)&factory5))) {
            BOOL allow_tearing = FALSE;
            HRESULT thr = IDXGIFactory5_CheckFeatureSupport(
                factory5,
                DXGI_FEATURE_PRESENT_ALLOW_TEARING,
                &allow_tearing,
                sizeof(allow_tearing));
            /* CheckFeatureSupport can succeed and still leave the out-param
             * untouched on some drivers — require both. */
            vio_d3d11.tearing_supported = (SUCCEEDED(thr) && allow_tearing) ? 1 : 0;
            IDXGIFactory5_Release(factory5);
        }
    }

    /* Identity 4x4 matrix used as a dummy per-instance vertex buffer for
     * non-instanced draws. SPIRV-Cross'ed shaders reference vertex slot 1
     * for mat4 instance columns (locations 3..6); binding this buffer to
     * slot 1 makes the shader read identity for those attributes. */
    {
        const float identity[16] = {
            1.0f, 0.0f, 0.0f, 0.0f,
            0.0f, 1.0f, 0.0f, 0.0f,
            0.0f, 0.0f, 1.0f, 0.0f,
            0.0f, 0.0f, 0.0f, 1.0f,
        };
        D3D11_BUFFER_DESC ib_desc = {0};
        ib_desc.ByteWidth = sizeof(identity);
        ib_desc.Usage = D3D11_USAGE_IMMUTABLE;
        ib_desc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        D3D11_SUBRESOURCE_DATA ib_data = { .pSysMem = identity };
        ID3D11Device_CreateBuffer(vio_d3d11.device, &ib_desc, &ib_data,
                                   &vio_d3d11.identity_instance_buf);
    }

    vio_d3d11.vsync = cfg->vsync;
    /* GPU timestamps (GAP-PHASE5 Block 3) — optional. */
    vio_d3d11.last_gpu_ms = -1.0;
    vio_d3d11.ts_available = 1;
    vio_d3d11.ts_result_valid = 0;
    memset(vio_d3d11.ts_marks, 0, sizeof(vio_d3d11.ts_marks));
    for (int i = 0; i < 3; i++) {
        D3D11_QUERY_DESC dq = {0}; dq.Query = D3D11_QUERY_TIMESTAMP_DISJOINT;
        D3D11_QUERY_DESC tq = {0}; tq.Query = D3D11_QUERY_TIMESTAMP;
        if (FAILED(ID3D11Device_CreateQuery(vio_d3d11.device, &dq, &vio_d3d11.ts_disjoint[i]))
            || FAILED(ID3D11Device_CreateQuery(vio_d3d11.device, &tq, &vio_d3d11.ts_begin[i]))
            || FAILED(ID3D11Device_CreateQuery(vio_d3d11.device, &tq, &vio_d3d11.ts_end[i]))) {
            vio_d3d11.ts_available = 0;
            break;
        }
    }

    vio_d3d11.initialized = 1;
    return 0;
}

static void d3d11_dmip_release(void);
static void d3d11_bundles_sweep(void);

/* Swapchain fields per window (DESKTOP-APP-PLAN Phase 4), see d3d11_set_swapchain. */
typedef struct _vio_d3d11_swapchain {
    IDXGISwapChain1        *swapchain;
    UINT                    swapchain_flags;
    HANDLE                  frame_latency_waitable;
    int                     frame_latency;
    DXGI_FORMAT             swapchain_format;
    int                     hdr_output;
    float                   hdr_paper_white;
    int                     present_failed_once;
    ID3D11RenderTargetView *rtv;
    ID3D11DepthStencilView *dsv;
    ID3D11Texture2D        *depth_buffer;
    ID3D11Texture2D        *readback_mirror;
    ID3D11Texture2D        *readback_staging;
    UINT                    readback_w, readback_h;
    int                     width, height, vsync, latency_wait_skip;
    void                   *platform_window;
} vio_d3d11_swapchain;

static vio_d3d11_swapchain  d3d11_main_sc;
static vio_d3d11_swapchain *d3d11_cur_sc;   /* NULL: the main window's fields are loaded */

static void d3d11_apply_vs_storage(void);
static void d3d11_unbind_vs_storage(void);
static void d3d11_release_vs_storage_srv(void);

static void d3d11_shutdown(void)
{
    d3d11_bundles_sweep();
    d3d11_dmip_release();
    if (vio_d3d11.frame_latency_waitable) { CloseHandle(vio_d3d11.frame_latency_waitable); vio_d3d11.frame_latency_waitable = NULL; }
    for (int i = 0; i < 3; i++) {
        if (vio_d3d11.ts_disjoint[i]) { ID3D11Query_Release(vio_d3d11.ts_disjoint[i]); vio_d3d11.ts_disjoint[i] = NULL; }
        if (vio_d3d11.ts_begin[i])    { ID3D11Query_Release(vio_d3d11.ts_begin[i]);    vio_d3d11.ts_begin[i] = NULL; }
        if (vio_d3d11.ts_end[i])      { ID3D11Query_Release(vio_d3d11.ts_end[i]);      vio_d3d11.ts_end[i] = NULL; }
        for (int m = 0; m < VIO_GPU_MARKS_MAX; m++)
            if (vio_d3d11.ts_mark[i][m]) { ID3D11Query_Release(vio_d3d11.ts_mark[i][m]); vio_d3d11.ts_mark[i][m] = NULL; }
    }
    if (!vio_d3d11.initialized) return;
    d3d11_release_vs_storage_srv();

    /* Ensure GPU is idle before releasing */
    if (vio_d3d11.context) {
        ID3D11DeviceContext_ClearState(vio_d3d11.context);
        ID3D11DeviceContext_Flush(vio_d3d11.context);
    }

    if (vio_d3d11.identity_instance_buf) {
        ID3D11Buffer_Release(vio_d3d11.identity_instance_buf);
        vio_d3d11.identity_instance_buf = NULL;
    }
    if (vio_d3d11.draw_instance_buf) {
        ID3D11Buffer_Release(vio_d3d11.draw_instance_buf);
        vio_d3d11.draw_instance_buf = NULL;
    }
    vio_d3d11.draw_instance_buf_capacity = 0;

    /* Release cached constant buffers */
    for (int i = 0; i < VIO_D3D11_CB_CACHE_SLOTS; i++) {
        if (vio_d3d11.cb_cache[i].buffer) {
            ID3D11Buffer_Release(vio_d3d11.cb_cache[i].buffer);
            vio_d3d11.cb_cache[i].buffer = NULL;
            vio_d3d11.cb_cache[i].capacity = 0;
        }
    }

    d3d11_release_views();

    if (vio_d3d11.swapchain) {
        IDXGISwapChain1_Release(vio_d3d11.swapchain);
        vio_d3d11.swapchain = NULL;
    }
    if (vio_d3d11.debug_interface) {
        ID3D11Debug_Release(vio_d3d11.debug_interface);
        vio_d3d11.debug_interface = NULL;
    }
    if (vio_d3d11.context) {
        ID3D11DeviceContext_Release(vio_d3d11.context);
        vio_d3d11.context = NULL;
    }
    if (vio_d3d11.factory) {
        IDXGIFactory2_Release(vio_d3d11.factory);
        vio_d3d11.factory = NULL;
    }
    if (vio_d3d11.device) {
        ID3D11Device_Release(vio_d3d11.device);
        vio_d3d11.device = NULL;
    }

    d3d11_current_pipeline = NULL;
    memset(&vio_d3d11, 0, sizeof(vio_d3d11));
    memset(&d3d11_main_sc, 0, sizeof(d3d11_main_sc));
    d3d11_cur_sc = NULL;
}

/* ── Surface & Window ─────────────────────────────────────────────── */

static void *d3d11_create_surface(vio_config *cfg)
{
    /* The platform window's HWND carries the swapchain. */
    HWND hwnd = vio_d3d11.platform_window ? (HWND)vio_plat()->native_handle(vio_d3d11.platform_window, VIO_NATIVE_HWND) : NULL;
    if (!hwnd) {
        php_error_docref(NULL, E_WARNING, "D3D11: no window to present into");
        return NULL;
    }

    /* HDR10 (GAP-PHASE5 Block 6): 10-bit backbuffer when asked for and the
     * window's display is in HDR mode (or forced). */
    int want_hdr = cfg->hdr_output == 2
        || (cfg->hdr_output == 1 && vio_d3d_hwnd_output_is_hdr((IDXGIFactory1 *)vio_d3d11.factory, hwnd));
    vio_d3d11.swapchain_format = want_hdr ? DXGI_FORMAT_R10G10B10A2_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM;
    vio_d3d11.hdr_paper_white = cfg->hdr_paper_white > 0.0f ? cfg->hdr_paper_white : 200.0f;
    vio_d3d11.hdr_output = 0;

    DXGI_SWAP_CHAIN_DESC1 sc_desc = {0};
    sc_desc.Width = cfg->width;
    sc_desc.Height = cfg->height;
    sc_desc.Format = vio_d3d11.swapchain_format;
    sc_desc.Stereo = FALSE;
    sc_desc.SampleDesc.Count = 1;
    sc_desc.SampleDesc.Quality = 0;
    sc_desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sc_desc.BufferCount = 2;
    sc_desc.Scaling = DXGI_SCALING_STRETCH;
    sc_desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    sc_desc.AlphaMode = DXGI_ALPHA_MODE_UNSPECIFIED;

    /* ALLOW_TEARING only when the factory reported support. Setting it blindly
     * makes CreateSwapChainForHwnd fail with DXGI_ERROR_INVALID_CALL on systems
     * that lack the feature. Cache the exact flag set: d3d11_resize() must pass
     * the identical value to ResizeBuffers or the resize fails / the swapchain
     * silently loses its tearing capability. */
    vio_d3d11.swapchain_flags = vio_d3d11.tearing_supported
        ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING
        : 0u;
    if (cfg->frame_latency > 0) {
        vio_d3d11.swapchain_flags |= DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
    }
    sc_desc.Flags = vio_d3d11.swapchain_flags;

    HRESULT hr = IDXGIFactory2_CreateSwapChainForHwnd(
        vio_d3d11.factory,
        (IUnknown *)vio_d3d11.device,
        hwnd,
        &sc_desc,
        NULL,  /* fullscreen desc */
        NULL,  /* restrict output */
        &vio_d3d11.swapchain
    );

    if (FAILED(hr)) {
        php_error_docref(NULL, E_WARNING, "D3D11: Failed to create swapchain (0x%08lx)", hr);
        return NULL;
    }
    if (want_hdr) {
        IDXGISwapChain3 *sc3 = NULL;
        if (SUCCEEDED(IDXGISwapChain1_QueryInterface(vio_d3d11.swapchain, &IID_IDXGISwapChain3, (void **)&sc3)) && sc3) {
            UINT support = 0;
            if (SUCCEEDED(IDXGISwapChain3_CheckColorSpaceSupport(sc3, DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020, &support))
                && (support & DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT)
                && SUCCEEDED(IDXGISwapChain3_SetColorSpace1(sc3, DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020))) {
                vio_d3d11.hdr_output = 1;
            }
            IDXGISwapChain3_Release(sc3);
        }
        if (!vio_d3d11.hdr_output && cfg->hdr_output == 2) vio_d3d11.hdr_output = 1;
    }
    if (cfg->frame_latency > 0) {
        /* Waitable swapchain (GAP-PHASE5 Block 5): IDXGISwapChain2 for the cap +
         * waitable object; begin_frame waits on it. */
        IDXGISwapChain2 *sc2 = NULL;
        if (SUCCEEDED(IDXGISwapChain1_QueryInterface(vio_d3d11.swapchain, &IID_IDXGISwapChain2, (void **)&sc2)) && sc2) {
            IDXGISwapChain2_SetMaximumFrameLatency(sc2, (UINT)cfg->frame_latency);
            vio_d3d11.frame_latency_waitable = IDXGISwapChain2_GetFrameLatencyWaitableObject(sc2);
            vio_d3d11.frame_latency = vio_d3d11.frame_latency_waitable ? cfg->frame_latency : 0;
            IDXGISwapChain2_Release(sc2);
        }
    }

    /* Disable ALT+Enter fullscreen toggle. This is also a hard requirement for
     * ALLOW_TEARING: DXGI's automatic alt-enter handler would call
     * SetFullscreenState() behind our back, and a fullscreen-exclusive swapchain
     * must never be presented with DXGI_PRESENT_ALLOW_TEARING (INVALID_CALL).
     * With NO_ALT_ENTER set and no SetFullscreenState() call anywhere in this
     * backend, the swapchain is windowed for its entire lifetime — vio's
     * "fullscreen" (vio_set_fullscreen / vio_set_borderless in php_vio.c) is a
     * GLFW window/monitor change, which DXGI still sees as windowed. */
    IDXGIFactory2_MakeWindowAssociation(vio_d3d11.factory, hwnd, DXGI_MWA_NO_ALT_ENTER);

    vio_d3d11.width = cfg->width;
    vio_d3d11.height = cfg->height;

    if (d3d11_create_views() != 0) {
        return NULL;
    }

    return vio_d3d11.swapchain;
}

static void d3d11_destroy_surface(void *surface)
{
    (void)surface;
    d3d11_release_views();

    if (vio_d3d11.swapchain) {
        IDXGISwapChain1_Release(vio_d3d11.swapchain);
        vio_d3d11.swapchain = NULL;
    }
}

/* ── Further windows (DESKTOP-APP-PLAN Phase 4) ──────────────────────
 * The swapchain fields of vio_d3d11, one record per window. set_swapchain
 * stores the active window's fields into its record and loads the other's;
 * everything else keeps reading vio_d3d11. */

static void d3d11_sc_store(vio_d3d11_swapchain *r)
{
    r->swapchain = vio_d3d11.swapchain;             r->swapchain_flags = vio_d3d11.swapchain_flags;
    r->frame_latency_waitable = vio_d3d11.frame_latency_waitable; r->frame_latency = vio_d3d11.frame_latency;
    r->swapchain_format = vio_d3d11.swapchain_format; r->hdr_output = vio_d3d11.hdr_output;
    r->hdr_paper_white = vio_d3d11.hdr_paper_white; r->present_failed_once = vio_d3d11.present_failed_once;
    r->rtv = vio_d3d11.rtv; r->dsv = vio_d3d11.dsv;  r->depth_buffer = vio_d3d11.depth_buffer;
    r->readback_mirror = vio_d3d11.readback_mirror; r->readback_staging = vio_d3d11.readback_staging;
    r->readback_w = vio_d3d11.readback_w;           r->readback_h = vio_d3d11.readback_h;
    r->width = vio_d3d11.width; r->height = vio_d3d11.height; r->vsync = vio_d3d11.vsync;
    r->latency_wait_skip = vio_d3d11.latency_wait_skip;
    r->platform_window = vio_d3d11.platform_window;
}

static void d3d11_sc_load(const vio_d3d11_swapchain *r)
{
    vio_d3d11.swapchain = r->swapchain;             vio_d3d11.swapchain_flags = r->swapchain_flags;
    vio_d3d11.frame_latency_waitable = r->frame_latency_waitable; vio_d3d11.frame_latency = r->frame_latency;
    vio_d3d11.swapchain_format = r->swapchain_format; vio_d3d11.hdr_output = r->hdr_output;
    vio_d3d11.hdr_paper_white = r->hdr_paper_white; vio_d3d11.present_failed_once = r->present_failed_once;
    vio_d3d11.rtv = r->rtv; vio_d3d11.dsv = r->dsv;  vio_d3d11.depth_buffer = r->depth_buffer;
    vio_d3d11.readback_mirror = r->readback_mirror; vio_d3d11.readback_staging = r->readback_staging;
    vio_d3d11.readback_w = r->readback_w;           vio_d3d11.readback_h = r->readback_h;
    vio_d3d11.width = r->width; vio_d3d11.height = r->height; vio_d3d11.vsync = r->vsync;
    vio_d3d11.latency_wait_skip = r->latency_wait_skip;
    vio_d3d11.platform_window = r->platform_window;
    if (!vio_d3d11.current_bound_rt) {   /* between frames the current target is the swapchain's */
        vio_d3d11.current_rtv = vio_d3d11.current_rtvs[0] = vio_d3d11.rtv;
        vio_d3d11.current_rtv_count = 1;
        vio_d3d11.current_dsv = vio_d3d11.dsv;
        vio_d3d11.current_rt_width = vio_d3d11.width;
        vio_d3d11.current_rt_height = vio_d3d11.height;
    }
}

static void d3d11_set_swapchain(void *swapchain)
{
    vio_d3d11_swapchain *target = swapchain ? (vio_d3d11_swapchain *)swapchain : &d3d11_main_sc;
    vio_d3d11_swapchain *cur = d3d11_cur_sc ? d3d11_cur_sc : &d3d11_main_sc;
    if (target == cur) return;
    d3d11_sc_store(cur);
    d3d11_sc_load(target);
    d3d11_cur_sc = target == &d3d11_main_sc ? NULL : target;
}

static void d3d11_destroy_swapchain(void *swapchain);

static void *d3d11_create_swapchain(void *platform_window, const vio_config *cfg)
{
    if (!vio_d3d11.initialized || !vio_d3d11.device || !platform_window) return NULL;
    vio_d3d11_swapchain *rec = (vio_d3d11_swapchain *)calloc(1, sizeof(*rec));
    if (!rec) return NULL;
    vio_d3d11_swapchain *prev = d3d11_cur_sc ? d3d11_cur_sc : &d3d11_main_sc;
    d3d11_sc_store(prev);
    vio_d3d11_swapchain blank;
    memset(&blank, 0, sizeof(blank));
    blank.platform_window = platform_window;
    blank.vsync = cfg->vsync;
    d3d11_sc_load(&blank);
    vio_config c = *cfg;
    void *ok = d3d11_create_surface(&c);
    d3d11_sc_store(rec);
    d3d11_sc_load(prev);
    if (!ok) {
        d3d11_destroy_swapchain(rec);
        return NULL;
    }
    return rec;
}

static void d3d11_destroy_swapchain(void *swapchain)
{
    vio_d3d11_swapchain *rec = (vio_d3d11_swapchain *)swapchain;
    if (!rec) return;
    if (d3d11_cur_sc == rec) d3d11_set_swapchain(NULL);
    if (vio_d3d11.context) {
        /* nothing may stay bound to its views */
        ID3D11DeviceContext_OMSetRenderTargets(vio_d3d11.context, 0, NULL, NULL);
        ID3D11DeviceContext_Flush(vio_d3d11.context);
    }
    if (rec->rtv) ID3D11RenderTargetView_Release(rec->rtv);
    if (rec->dsv) ID3D11DepthStencilView_Release(rec->dsv);
    if (rec->depth_buffer) ID3D11Texture2D_Release(rec->depth_buffer);
    if (rec->readback_mirror) ID3D11Texture2D_Release(rec->readback_mirror);
    if (rec->readback_staging) ID3D11Texture2D_Release(rec->readback_staging);
    if (rec->frame_latency_waitable) CloseHandle(rec->frame_latency_waitable);
    if (rec->swapchain) IDXGISwapChain1_Release(rec->swapchain);
    free(rec);
}

static void d3d11_resize(int width, int height)
{
    /* Skip no-op resizes, missing swapchain, and minimised (0x0) windows —
     * ResizeBuffers to a zero dimension fails. */
    if (!vio_d3d11.swapchain || width <= 0 || height <= 0 ||
        (width == vio_d3d11.width && height == vio_d3d11.height)) {
        return;
    }

    /* Must release all references to back buffer before resizing */
    ID3D11DeviceContext_OMSetRenderTargets(vio_d3d11.context, 0, NULL, NULL);
    d3d11_release_views();

    /* CRITICAL: the flag set passed here must be identical to the one the
     * swapchain was created with (vio_d3d11.swapchain_flags). ResizeBuffers does
     * not "keep" flags the way it keeps buffer count (0) and format (UNKNOWN) —
     * it REPLACES them. Passing 0 here on a swapchain created with
     * ALLOW_TEARING silently strips the tearing capability, and every subsequent
     * Present() with DXGI_PRESENT_ALLOW_TEARING then fails with
     * DXGI_ERROR_INVALID_CALL (frames stop reaching the screen after the first
     * window resize / fullscreen toggle). */
    HRESULT hr = IDXGISwapChain1_ResizeBuffers(vio_d3d11.swapchain,
                                                0,  /* keep buffer count */
                                                width, height,
                                                DXGI_FORMAT_UNKNOWN,  /* keep format */
                                                vio_d3d11.swapchain_flags);
    if (FAILED(hr)) {
        php_error_docref(NULL, E_WARNING, "D3D11: Failed to resize buffers (0x%08lx)", hr);
        return;
    }

    vio_d3d11.width = width;
    vio_d3d11.height = height;
    d3d11_create_views();
}

/* ── Pipeline ─────────────────────────────────────────────────────── */

/* Fill one render-target blend description from a vio blend mode + VIO_COLOR_*
 * write mask. Used for RenderTarget[0] (the classic single state, replicated to
 * every attachment by the runtime) and, with IndependentBlendEnable, per
 * attachment when the pipeline carries 'attachment_blend' / 'attachment_color_mask'. */
static void d3d11_fill_rt_blend(D3D11_RENDER_TARGET_BLEND_DESC *b, int blend, int cm)
{
    UINT8 wm = 0; /* cm is taken literally: 0 = write nothing (masked-off attachment) */
    if (cm & VIO_COLOR_R) wm |= D3D11_COLOR_WRITE_ENABLE_RED;
    if (cm & VIO_COLOR_G) wm |= D3D11_COLOR_WRITE_ENABLE_GREEN;
    if (cm & VIO_COLOR_B) wm |= D3D11_COLOR_WRITE_ENABLE_BLUE;
    if (cm & VIO_COLOR_A) wm |= D3D11_COLOR_WRITE_ENABLE_ALPHA;
    b->RenderTargetWriteMask = wm;
    b->BlendEnable = FALSE;
    b->BlendOp = b->BlendOpAlpha = D3D11_BLEND_OP_ADD;
    b->SrcBlend = D3D11_BLEND_ONE; b->DestBlend = D3D11_BLEND_ZERO;
    b->SrcBlendAlpha = D3D11_BLEND_ONE; b->DestBlendAlpha = D3D11_BLEND_ZERO;
    switch (blend) {
        case VIO_BLEND_ALPHA:
            b->BlendEnable = TRUE;
            b->SrcBlend = D3D11_BLEND_SRC_ALPHA; b->DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
            b->SrcBlendAlpha = D3D11_BLEND_ONE;  b->DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA; break;
        case VIO_BLEND_ADDITIVE:
            b->BlendEnable = TRUE;
            b->SrcBlend = D3D11_BLEND_SRC_ALPHA; b->DestBlend = D3D11_BLEND_ONE;
            b->SrcBlendAlpha = D3D11_BLEND_ONE;  b->DestBlendAlpha = D3D11_BLEND_ONE; break;
        case VIO_BLEND_PREMULTIPLIED:
            b->BlendEnable = TRUE;
            b->SrcBlend = D3D11_BLEND_ONE;       b->DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
            b->SrcBlendAlpha = D3D11_BLEND_ONE;  b->DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA; break;
        case VIO_BLEND_MULTIPLY:
            b->BlendEnable = TRUE;
            b->SrcBlend = D3D11_BLEND_DEST_COLOR; b->DestBlend = D3D11_BLEND_ZERO;
            b->SrcBlendAlpha = D3D11_BLEND_DEST_ALPHA; b->DestBlendAlpha = D3D11_BLEND_ZERO; break;
        case VIO_BLEND_SCREEN:
            b->BlendEnable = TRUE;
            b->SrcBlend = D3D11_BLEND_ONE;       b->DestBlend = D3D11_BLEND_INV_SRC_COLOR;
            b->SrcBlendAlpha = D3D11_BLEND_ONE;  b->DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA; break;
        case VIO_BLEND_MIN:
            b->BlendEnable = TRUE;
            b->BlendOp = b->BlendOpAlpha = D3D11_BLEND_OP_MIN;
            b->SrcBlend = b->DestBlend = b->SrcBlendAlpha = b->DestBlendAlpha = D3D11_BLEND_ONE; break;
        case VIO_BLEND_MAX:
            b->BlendEnable = TRUE;
            b->BlendOp = b->BlendOpAlpha = D3D11_BLEND_OP_MAX;
            b->SrcBlend = b->DestBlend = b->SrcBlendAlpha = b->DestBlendAlpha = D3D11_BLEND_ONE; break;
        default: break;
    }
}

static void *d3d11_create_pipeline(vio_pipeline_desc *desc)
{
    HRESULT hr;
    vio_d3d11_pipeline *pipeline = calloc(1, sizeof(vio_d3d11_pipeline));
    if (!pipeline) return NULL;

    vio_d3d11_shader *shader = (vio_d3d11_shader *)desc->shader;
    if (!shader) {
        free(pipeline);
        return NULL;
    }
    pipeline->views = desc->view_count > 1 ? (UINT)desc->view_count : 1;

    pipeline->vs = shader->vs;
    pipeline->ps = shader->ps;
    pipeline->gs = shader->gs;
    pipeline->hs = shader->hs;
    pipeline->ds = shader->ds;
    /* AddRef so pipeline survives shader destruction */
    if (pipeline->vs) ID3D11VertexShader_AddRef(pipeline->vs);
    if (pipeline->ps) ID3D11PixelShader_AddRef(pipeline->ps);
    if (pipeline->gs) ID3D11GeometryShader_AddRef(pipeline->gs);
    /* The hull shader's InputPatch size has to match the draw's patch size;
     * vio_shader built it for layout(vertices = N), other sizes get a variant. */
    ID3D11HullShader *hs_variant = NULL;
    if (shader->tess_tcs && desc->patch_vertices > 0 && (uint32_t)desc->patch_vertices != shader->hs_input_points) {
        vio_tess_hlsl_desc td = { shader->tess_tcs, shader->tess_tcs_size, shader->tess_tes, shader->tess_tes_size,
                                  (uint32_t)desc->patch_vertices, 50, 0 };
        char *err = NULL;
        char *hlsl = vio_tess_to_hlsl(VIO_STAGE_TESS_CONTROL, &td, &err);
        ID3DBlob *blob = NULL;
        if (hlsl && SUCCEEDED(d3d11_compile_cached(hlsl, "HS", "hs_5_0", shader->compile_flags, &blob))) {
            if (FAILED(ID3D11Device_CreateHullShader(vio_d3d11.device, ID3D10Blob_GetBufferPointer(blob),
                                                     ID3D10Blob_GetBufferSize(blob), NULL, &hs_variant))) hs_variant = NULL;
            ID3D10Blob_Release(blob);
        } else if (!hlsl) {
            php_error_docref(NULL, E_WARNING, "D3D11: hull shader for %d control points: %s", desc->patch_vertices, err ? err : "unknown");
        }
        free(hlsl);
        free(err);
    }
    if (hs_variant) pipeline->hs = hs_variant;
    else if (pipeline->hs) ID3D11HullShader_AddRef(pipeline->hs);
    if (pipeline->ds) ID3D11DomainShader_AddRef(pipeline->ds);
    /* A hull stage only accepts control-point patch lists. */
    pipeline->topology = vio_topology_to_d3d11(
        shader->hs ? VIO_PATCHES : desc->topology, desc->patch_vertices);

    /* Input layout from vertex attributes.
     * Separate per-vertex (slot 0, locations 0-2) from per-instance (slot 1, locations 3-6). */
    if (desc->vertex_attrib_count > 0 && desc->vertex_layout) {
        /* Count per-vertex vs per-instance attributes */
        int per_vertex_count = 0;
        int per_instance_count = 0;
        for (int i = 0; i < desc->vertex_attrib_count; i++) {
            if (desc->vertex_layout[i].location >= 3 && desc->vertex_layout[i].location <= 6)
                per_instance_count++;
            else
                per_vertex_count++;
        }

        int total_elements = desc->vertex_attrib_count;
        D3D11_INPUT_ELEMENT_DESC *elements = calloc(total_elements,
                                                     sizeof(D3D11_INPUT_ELEMENT_DESC));
        /* Per-element semantic names for matrix columns: SPIRV-Cross emits
         * `TEXCOORD{base}_{column}` for `in mat4` inputs, i.e. semantic name
         * "TEXCOORD3_" with index 0..3, not TEXCOORD3..6. */
        char (*sem_names)[24] = calloc(total_elements, sizeof(*sem_names));
        int *element_loc = calloc(total_elements, sizeof(int));
        UINT vertex_offset = 0;
        UINT instance_offset = 0;

        for (int i = 0; i < desc->vertex_attrib_count; i++) {
            int loc = desc->vertex_layout[i].location;
            if (element_loc) element_loc[i] = loc;
            elements[i].SemanticName = vio_usage_to_semantic(desc->vertex_layout[i].usage);
            elements[i].SemanticIndex = loc;
            if (sem_names && desc->vertex_layout[i].matrix_columns > 1) {
                int base = loc - desc->vertex_layout[i].matrix_column;
                snprintf(sem_names[i], sizeof(sem_names[i]), "%s%d_", elements[i].SemanticName, base);
                elements[i].SemanticName = sem_names[i];
                elements[i].SemanticIndex = (UINT)desc->vertex_layout[i].matrix_column;
            }
            elements[i].Format = vio_format_to_dxgi(desc->vertex_layout[i].format);

            if (loc >= 3 && loc <= 6) {
                /* Per-instance attribute (mat4 columns) — InputSlot 1 */
                elements[i].InputSlot = 1;
                elements[i].AlignedByteOffset = (loc - 3) * 16;  /* 4 floats per column */
                elements[i].InputSlotClass = D3D11_INPUT_PER_INSTANCE_DATA;
                elements[i].InstanceDataStepRate = pipeline->views;   /* one step per user instance */
            } else {
                /* Per-vertex attribute — InputSlot 0 */
                elements[i].InputSlot = 0;
                elements[i].AlignedByteOffset = vertex_offset;
                elements[i].InputSlotClass = D3D11_INPUT_PER_VERTEX_DATA;
                elements[i].InstanceDataStepRate = 0;
                vertex_offset += vio_format_byte_size(desc->vertex_layout[i].format);
            }
        }
        pipeline->vertex_stride = vertex_offset;

        hr = ID3D11Device_CreateInputLayout(vio_d3d11.device,
                                             elements, total_elements,
                                             ID3D10Blob_GetBufferPointer(shader->vs_blob),
                                             ID3D10Blob_GetBufferSize(shader->vs_blob),
                                             &pipeline->input_layout);
        if (FAILED(hr)) {
            free(elements);
            free(sem_names);
            free(element_loc);
            php_error_docref(NULL, E_WARNING, "D3D11: Failed to create input layout (0x%08lx)", hr);
            free(pipeline);
            return NULL;
        }
        /* Kept for the input layouts of other mesh layouts (d3d11_apply_mesh_layout). */
        pipeline->elements = elements;
        pipeline->element_loc = element_loc;
        pipeline->sem_names = sem_names;
        pipeline->element_count = total_elements;
        pipeline->vs_blob = shader->vs_blob;
        ID3D10Blob_AddRef(pipeline->vs_blob);
    }

    /* Rasterizer state */
    D3D11_RASTERIZER_DESC raster_desc = {0};
    raster_desc.FillMode = D3D11_FILL_SOLID;
    switch (desc->cull_mode) {
        case VIO_CULL_NONE:  raster_desc.CullMode = D3D11_CULL_NONE; break;
        case VIO_CULL_BACK:  raster_desc.CullMode = D3D11_CULL_BACK; break;
        case VIO_CULL_FRONT: raster_desc.CullMode = D3D11_CULL_FRONT; break;
    }
    raster_desc.FrontCounterClockwise = TRUE;  /* Match OpenGL/Vulkan winding */
    raster_desc.DepthClipEnable = TRUE;
    raster_desc.DepthBias = (INT)desc->depth_bias;
    raster_desc.SlopeScaledDepthBias = desc->slope_scaled_depth_bias;
    raster_desc.DepthBiasClamp = 0.0f;

    ID3D11Device_CreateRasterizerState(vio_d3d11.device, &raster_desc,
                                        &pipeline->rasterizer_state);

    /* Depth-stencil state */
    D3D11_DEPTH_STENCIL_DESC ds_desc = {0};
    ds_desc.DepthEnable = desc->depth_test ? TRUE : FALSE;
    ds_desc.DepthWriteMask = (desc->depth_test && desc->depth_write) ? D3D11_DEPTH_WRITE_MASK_ALL
                                                                       : D3D11_DEPTH_WRITE_MASK_ZERO;
    ds_desc.DepthFunc = (desc->depth_func == VIO_DEPTH_LEQUAL)
        ? D3D11_COMPARISON_LESS_EQUAL
        : D3D11_COMPARISON_LESS;
    /* Stencil (VIO_FEATURE_STENCIL): the swapchain / RT depth is D24S8 already. */
    if (desc->stencil_enable) {
        ds_desc.StencilEnable = TRUE;
        ds_desc.StencilReadMask = (UINT8)desc->stencil_read_mask;
        ds_desc.StencilWriteMask = (UINT8)desc->stencil_write_mask;
        ds_desc.FrontFace.StencilFunc = vio_d3d_compare_func(desc->stencil_func);
        ds_desc.FrontFace.StencilPassOp = vio_d3d_stencil_op(desc->stencil_pass_op);
        ds_desc.FrontFace.StencilFailOp = vio_d3d_stencil_op(desc->stencil_fail_op);
        ds_desc.FrontFace.StencilDepthFailOp = vio_d3d_stencil_op(desc->stencil_depth_fail_op);
        ds_desc.BackFace = ds_desc.FrontFace;
    }
    pipeline->stencil_ref = (UINT)desc->stencil_ref;

    ID3D11Device_CreateDepthStencilState(vio_d3d11.device, &ds_desc,
                                          &pipeline->depth_stencil_state);

    /* Blend state (see d3d11_fill_rt_blend; per attachment when the pipeline asks). */
    D3D11_BLEND_DESC blend_desc = {0};
    if (desc->per_attachment) {
        blend_desc.IndependentBlendEnable = TRUE;
        for (int ai = 0; ai < VIO_MAX_COLOR_ATTACHMENTS; ai++) {
            d3d11_fill_rt_blend(&blend_desc.RenderTarget[ai], desc->attachment_blend[ai], desc->attachment_mask[ai]);
        }
    } else {
        d3d11_fill_rt_blend(&blend_desc.RenderTarget[0], (int)desc->blend, desc->color_mask ? desc->color_mask : VIO_COLOR_RGBA);
    }

    ID3D11Device_CreateBlendState(vio_d3d11.device, &blend_desc, &pipeline->blend_state);

    return pipeline;
}

static void d3d11_destroy_pipeline(void *pipeline_ptr)
{
    vio_d3d11_pipeline *p = (vio_d3d11_pipeline *)pipeline_ptr;
    if (!p) return;

    if (d3d11_current_pipeline == p) d3d11_current_pipeline = NULL;
    if (p->vs)                 ID3D11VertexShader_Release(p->vs);
    if (p->ps)                 ID3D11PixelShader_Release(p->ps);
    if (p->gs)                 ID3D11GeometryShader_Release(p->gs);
    if (p->hs)                 ID3D11HullShader_Release(p->hs);
    if (p->ds)                 ID3D11DomainShader_Release(p->ds);
    if (p->input_layout)       ID3D11InputLayout_Release(p->input_layout);
    for (int i = 0; i < p->il_variant_count; i++)
        if (p->il_variants[i].il) ID3D11InputLayout_Release(p->il_variants[i].il);
    if (d3d11_current_il_owner == p) d3d11_current_il_owner = NULL;
    if (p->vs_blob) ID3D10Blob_Release(p->vs_blob);
    free(p->elements);
    free(p->element_loc);
    free(p->sem_names);
    if (p->rasterizer_state)   ID3D11RasterizerState_Release(p->rasterizer_state);
    if (p->depth_stencil_state) ID3D11DepthStencilState_Release(p->depth_stencil_state);
    if (p->blend_state)        ID3D11BlendState_Release(p->blend_state);
    free(p);
}

/* The input layout for the mesh about to be drawn: the pipeline's own for a
 * mesh without a declared layout, otherwise a variant whose per-vertex
 * elements sit at the mesh's offsets (OPEN-ITEMS-PLAN A31). */
static ID3D11InputLayout *d3d11_input_layout_for(vio_d3d11_pipeline *p, const vio_mesh_layout *ml)
{
    if (!ml || !ml->key || !p->elements || !p->vs_blob) return p->input_layout;
    for (int i = 0; i < p->il_variant_count; i++)
        if (p->il_variants[i].key == ml->key) return p->il_variants[i].il;
    if (p->il_variant_count >= 8) return p->input_layout;
    D3D11_INPUT_ELEMENT_DESC *e = malloc(sizeof(*e) * (size_t)p->element_count);
    if (!e) return p->input_layout;
    memcpy(e, p->elements, sizeof(*e) * (size_t)p->element_count);
    for (int i = 0; i < p->element_count; i++)
        if (e[i].InputSlot == 0)
            e[i].AlignedByteOffset = (UINT)vio_mesh_layout_offset(ml, p->element_loc[i], (int)e[i].AlignedByteOffset);
    ID3D11InputLayout *il = NULL;
    HRESULT hr = ID3D11Device_CreateInputLayout(vio_d3d11.device, e, (UINT)p->element_count,
                                                ID3D10Blob_GetBufferPointer(p->vs_blob), ID3D10Blob_GetBufferSize(p->vs_blob), &il);
    free(e);
    if (FAILED(hr) || !il) {
        php_error_docref(NULL, E_WARNING, "D3D11: input layout for the mesh layout failed (0x%08lx)", hr);
        return p->input_layout;
    }
    p->il_variants[p->il_variant_count].key = ml->key;
    p->il_variants[p->il_variant_count].il = il;
    p->il_variant_count++;
    return il;
}

static void d3d11_apply_mesh_layout(const vio_mesh_layout *ml)
{
    vio_d3d11_pipeline *p = d3d11_current_pipeline;
    if (!p || !vio_d3d11.context) return;
    ID3D11InputLayout *il = d3d11_input_layout_for(p, ml);
    if (il != d3d11_current_il || d3d11_current_il_owner != p) {
        ID3D11DeviceContext_IASetInputLayout(vio_d3d11.context, il);
        d3d11_current_il = il;
        d3d11_current_il_owner = p;
    }
}

static void d3d11_bind_pipeline(void *pipeline_ptr)
{
    vio_d3d11_pipeline *p = (vio_d3d11_pipeline *)pipeline_ptr;
    if (!p) return;

    d3d11_current_pipeline = p;
    ID3D11DeviceContext_IASetInputLayout(vio_d3d11.context, p->input_layout);
    d3d11_current_il = p->input_layout;
    d3d11_current_il_owner = p;
    ID3D11DeviceContext_IASetPrimitiveTopology(vio_d3d11.context, p->topology);
    ID3D11DeviceContext_VSSetShader(vio_d3d11.context, p->vs, NULL, 0);
    ID3D11DeviceContext_PSSetShader(vio_d3d11.context, p->ps, NULL, 0);
    /* Always (re)set the optional stages: a NULL unbinds whatever the previous
     * pipeline left on the context, otherwise a stale GS / HS / DS would keep
     * running for every later draw. */
    ID3D11DeviceContext_GSSetShader(vio_d3d11.context, p->gs, NULL, 0);
    ID3D11DeviceContext_HSSetShader(vio_d3d11.context, p->hs, NULL, 0);
    ID3D11DeviceContext_DSSetShader(vio_d3d11.context, p->ds, NULL, 0);
    ID3D11DeviceContext_RSSetState(vio_d3d11.context, p->rasterizer_state);
    ID3D11DeviceContext_OMSetDepthStencilState(vio_d3d11.context, p->depth_stencil_state, p->stencil_ref);

    float blend_factor[4] = {0, 0, 0, 0};
    ID3D11DeviceContext_OMSetBlendState(vio_d3d11.context, p->blend_state, blend_factor, 0xFFFFFFFF);
}

/* ── Resources: Buffers ───────────────────────────────────────────── */

static void *d3d11_create_buffer(vio_buffer_desc *desc)
{
    vio_d3d11_buffer *buf = calloc(1, sizeof(vio_d3d11_buffer));
    if (!buf) return NULL;

    buf->type = desc->type;
    buf->size = desc->size;
    buf->binding = desc->binding;
    buf->stride = desc->stride;

    D3D11_BUFFER_DESC bd = {0};
    bd.ByteWidth = (UINT)desc->size;
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.CPUAccessFlags = 0;

    switch (desc->type) {
        case VIO_BUFFER_VERTEX:
            bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
            break;
        case VIO_BUFFER_INDEX:
            bd.BindFlags = D3D11_BIND_INDEX_BUFFER;
            break;
        case VIO_BUFFER_UNIFORM:
            bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            bd.Usage = D3D11_USAGE_DYNAMIC;
            bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            /* Constant buffers must be 16-byte aligned */
            bd.ByteWidth = (bd.ByteWidth + 15) & ~15;
            break;
        case VIO_BUFFER_STORAGE:
            /* Always raw: spirv-cross transpiles every GLSL `buffer { T x[]; }` to a
             * (RW)ByteAddressBuffer, in every stage, so the SRV/UAV are raw
             * BUFFEREX/BUFFER views. A structured buffer (the former choice for a
             * stride > 4) cannot take a raw view, and a structured view made raw
             * loads past element 0 read 0 on hardware - vec4 arrays came back as
             * their first element only. (A caller's own HLSL StructuredBuffer<T>
             * with a stride > 4 is D3D12 only.) Bindable as SRV and UAV. */
            bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
            {
                /* Raw byte-address view: ByteWidth must be a multiple of 4. */
                bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
                /* vio_draw_indirect() argument buffer (raw only — D3D11 forbids the
                 * flag on structured buffers). */
                if (desc->indirect) bd.MiscFlags |= D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS;
                bd.ByteWidth = (bd.ByteWidth + 3u) & ~3u;
                buf->size = bd.ByteWidth;
            }
            break;
    }

    D3D11_SUBRESOURCE_DATA init_data = {0};
    D3D11_SUBRESOURCE_DATA *init_ptr = NULL;
    if (desc->data) {
        init_data.pSysMem = desc->data;
        init_ptr = &init_data;
    }

    HRESULT hr = ID3D11Device_CreateBuffer(vio_d3d11.device, &bd, init_ptr, &buf->buffer);
    if (FAILED(hr)) {
        php_error_docref(NULL, E_WARNING, "D3D11: Failed to create buffer (0x%08lx)", hr);
        free(buf);
        return NULL;
    }

    return buf;
}

static void d3d11_update_buffer(void *buffer_ptr, const void *data, size_t size, size_t offset)
{
    vio_d3d11_buffer *buf = (vio_d3d11_buffer *)buffer_ptr;
    if (!buf || !buf->buffer || !data || size == 0) return;
    if (buf->type != VIO_BUFFER_UNIFORM) buf->fs_dirty = 1;   /* the next read_buffer copies it again */

    if (buf->type == VIO_BUFFER_UNIFORM) {
        /* A dynamic constant buffer is only ever written whole (WRITE_DISCARD
         * drops everything outside the written range). */
        if (offset != 0) return;
        /* Dynamic buffers: Map/Unmap */
        D3D11_MAPPED_SUBRESOURCE mapped = {0};
        HRESULT hr = ID3D11DeviceContext_Map(vio_d3d11.context,
                                              (ID3D11Resource *)buf->buffer,
                                              0, D3D11_MAP_WRITE_DISCARD, 0, &mapped);
        if (SUCCEEDED(hr)) {
            memcpy(mapped.pData, data, size);
            ID3D11DeviceContext_Unmap(vio_d3d11.context,
                                      (ID3D11Resource *)buf->buffer, 0);
        }
    } else {
        /* Default buffers: UpdateSubresource over the [offset, offset+size) range. */
        if (buf->size > 0) {
            if (offset >= buf->size) return;
            if (size > buf->size - offset) size = buf->size - offset;
        }
        D3D11_BOX box = { (UINT)offset, 0, 0, (UINT)(offset + size), 1, 1 };
        ID3D11DeviceContext_UpdateSubresource(vio_d3d11.context,
                                              (ID3D11Resource *)buf->buffer,
                                              0, &box, data, 0, 0);
    }
}

static void d3d11_destroy_buffer(void *buffer_ptr)
{
    vio_d3d11_buffer *buf = (vio_d3d11_buffer *)buffer_ptr;
    if (!buf) return;

    if (buf->readback_staging) ID3D11Buffer_Release(buf->readback_staging);
    if (buf->fs_uav) ID3D11UnorderedAccessView_Release(buf->fs_uav);
    if (buf->buffer) ID3D11Buffer_Release(buf->buffer);
    free(buf);
}

/* ── Resources: Textures ──────────────────────────────────────────── */

/* srgb (desc->srgb) picks the _SRGB twin: the sampler linearises and
 * GenerateMips filters in linear space. */
static DXGI_FORMAT d3d11_texfmt(int fmt, int srgb)
{
    switch (fmt) {
        case VIO_FORMAT_BC1: return srgb ? DXGI_FORMAT_BC1_UNORM_SRGB : DXGI_FORMAT_BC1_UNORM;
        case VIO_FORMAT_BC3: return srgb ? DXGI_FORMAT_BC3_UNORM_SRGB : DXGI_FORMAT_BC3_UNORM;
        case VIO_FORMAT_BC4: return DXGI_FORMAT_BC4_UNORM;
        case VIO_FORMAT_BC5: return DXGI_FORMAT_BC5_UNORM;
        case VIO_FORMAT_BC7: return srgb ? DXGI_FORMAT_BC7_UNORM_SRGB : DXGI_FORMAT_BC7_UNORM;
        case VIO_FORMAT_R8:  return DXGI_FORMAT_R8_UNORM;
        default:             return srgb ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : DXGI_FORMAT_R8G8B8A8_UNORM;
    }
}

static void d3d11_texture_sampler(vio_d3d11_texture *tex, const vio_texture_desc *desc);

/* Texture arrays / block-compressed data / explicit mip chains (GAP-PHASE5
 * Block 9). Data is level-major with the layers consecutive inside a level;
 * D3D11 wants one D3D11_SUBRESOURCE_DATA per (layer, mip) at index
 * layer * mips + mip. A single uncompressed level with `mipmaps` is uploaded
 * per layer and completed with GenerateMips. */
static void *d3d11_create_texture_ex(vio_texture_desc *desc)
{
    int layers = desc->layers > 1 ? desc->layers : 1;
    int levels = desc->mip_levels > 1 ? desc->mip_levels : 1;
    int compressed = vio_texfmt_is_compressed(desc->format);
    int gen = !compressed && desc->mipmaps && levels == 1;
    vio_d3d11_texture *tex = calloc(1, sizeof(vio_d3d11_texture));
    if (!tex) return NULL;
    tex->width = desc->width;
    tex->height = desc->height;
    tex->layers = layers;

    D3D11_TEXTURE2D_DESC td = {0};
    td.Width = (UINT)desc->width;
    td.Height = (UINT)desc->height;
    td.MipLevels = gen ? 0 : (UINT)levels;
    td.ArraySize = (UINT)layers;
    td.Format = d3d11_texfmt(desc->format, desc->srgb);
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    if (gen) {
        td.BindFlags |= D3D11_BIND_RENDER_TARGET;
        td.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
    }

    D3D11_SUBRESOURCE_DATA *init = NULL;
    if (!gen && desc->data) {
        init = calloc((size_t)layers * (size_t)levels, sizeof(*init));
        if (!init) { free(tex); return NULL; }
        const uint8_t *p = (const uint8_t *)desc->data;
        int lw = desc->width, lh = desc->height;
        for (int l = 0; l < levels; l++) {
            UINT pitch = (UINT)vio_texfmt_row_pitch(desc->format, lw);
            size_t image = vio_texfmt_image_size(desc->format, lw, lh);
            for (int a = 0; a < layers; a++) {
                init[(size_t)a * levels + l].pSysMem = p;
                init[(size_t)a * levels + l].SysMemPitch = pitch;
                p += image;
            }
            lw = lw > 1 ? lw / 2 : 1;
            lh = lh > 1 ? lh / 2 : 1;
        }
    }
    HRESULT hr = ID3D11Device_CreateTexture2D(vio_d3d11.device, &td, init, &tex->texture);
    free(init);
    if (FAILED(hr)) {
        free(tex);
        return NULL;
    }

    D3D11_SHADER_RESOURCE_VIEW_DESC srv_desc = {0};
    srv_desc.Format = td.Format;
    if (layers > 1) {
        srv_desc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
        srv_desc.Texture2DArray.MipLevels = gen ? (UINT)-1 : (UINT)levels;
        srv_desc.Texture2DArray.ArraySize = (UINT)layers;
    } else {
        srv_desc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        srv_desc.Texture2D.MipLevels = gen ? (UINT)-1 : (UINT)levels;
    }
    hr = ID3D11Device_CreateShaderResourceView(vio_d3d11.device, (ID3D11Resource *)tex->texture, &srv_desc, &tex->srv);
    if (FAILED(hr)) {
        ID3D11Texture2D_Release(tex->texture);
        free(tex);
        return NULL;
    }

    if (gen && desc->data) {
        int mips = vio_texfmt_full_mip_count(desc->width, desc->height);
        const uint8_t *p = (const uint8_t *)desc->data;
        size_t image = vio_texfmt_image_size(desc->format, desc->width, desc->height);
        for (int a = 0; a < layers; a++) {
            ID3D11DeviceContext_UpdateSubresource(vio_d3d11.context, (ID3D11Resource *)tex->texture,
                                                  (UINT)(a * mips), NULL, p, (UINT)vio_texfmt_row_pitch(desc->format, desc->width), 0);
            p += image;
        }
        ID3D11DeviceContext_GenerateMips(vio_d3d11.context, tex->srv);
    }

    d3d11_texture_sampler(tex, desc);
    return tex;
}

static void *d3d11_create_texture(vio_texture_desc *desc)
{
    if (desc->layers > 1 || desc->mip_levels > 1 || vio_texfmt_is_compressed(desc->format)) {
        return d3d11_create_texture_ex(desc);
    }
    vio_d3d11_texture *tex = calloc(1, sizeof(vio_d3d11_texture));
    if (!tex) return NULL;

    tex->width = desc->width;
    tex->height = desc->height;
    tex->layers = 1;

    D3D11_TEXTURE2D_DESC td = {0};
    td.Width = desc->width;
    td.Height = desc->height;
    td.MipLevels = desc->mipmaps ? 0 : 1;
    td.ArraySize = 1;
    td.Format = d3d11_texfmt(desc->single_channel ? VIO_FORMAT_R8 : VIO_FORMAT_RGBA8, desc->srgb);
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    if (desc->storage) td.BindFlags |= D3D11_BIND_UNORDERED_ACCESS;
    if (desc->mipmaps) {
        td.BindFlags |= D3D11_BIND_RENDER_TARGET;
        td.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
    }

    D3D11_SUBRESOURCE_DATA init_data = {0};
    D3D11_SUBRESOURCE_DATA *init_ptr = NULL;
    if (desc->data) {
        init_data.pSysMem = desc->data;
        init_data.SysMemPitch = desc->width * (desc->single_channel ? 1 : 4);
        init_ptr = desc->mipmaps ? NULL : &init_data; /* GenerateMips needs SRV first */
    }

    HRESULT hr = ID3D11Device_CreateTexture2D(vio_d3d11.device, &td,
                                               init_ptr, &tex->texture);
    if (FAILED(hr)) {
        free(tex);
        return NULL;
    }

    /* Shader resource view */
    D3D11_SHADER_RESOURCE_VIEW_DESC srv_desc = {0};
    srv_desc.Format = td.Format;
    srv_desc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    srv_desc.Texture2D.MipLevels = desc->mipmaps ? (UINT)-1 : 1;

    hr = ID3D11Device_CreateShaderResourceView(vio_d3d11.device,
                                                (ID3D11Resource *)tex->texture,
                                                &srv_desc, &tex->srv);
    if (FAILED(hr)) {
        ID3D11Texture2D_Release(tex->texture);
        free(tex);
        return NULL;
    }

    /* Upload data and generate mipmaps if needed */
    if (desc->mipmaps && desc->data) {
        ID3D11DeviceContext_UpdateSubresource(vio_d3d11.context,
                                              (ID3D11Resource *)tex->texture,
                                              0, NULL, desc->data,
                                              desc->width * 4, 0);
        ID3D11DeviceContext_GenerateMips(vio_d3d11.context, tex->srv);
    }

    /* Storage image: UAV on mip 0 for compute image2D access (RWTexture2D). */
    if (desc->storage) {
        D3D11_UNORDERED_ACCESS_VIEW_DESC uav_desc = {0};
        uav_desc.Format = td.Format;
        uav_desc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
        uav_desc.Texture2D.MipSlice = 0;
        ID3D11Device_CreateUnorderedAccessView(vio_d3d11.device, (ID3D11Resource *)tex->texture,
                                               &uav_desc, &tex->uav);
    }

    d3d11_texture_sampler(tex, desc);
    return tex;
}

/* Sampler state of a vio_texture: filter / wrap / anisotropy from the descriptor. */
static void d3d11_texture_sampler(vio_d3d11_texture *tex, const vio_texture_desc *desc)
{
    D3D11_SAMPLER_DESC sampler_desc = {0};
    sampler_desc.Filter = (desc->filter == VIO_FILTER_NEAREST)
        ? D3D11_FILTER_MIN_MAG_MIP_POINT
        : D3D11_FILTER_MIN_MAG_MIP_LINEAR;

    switch (desc->wrap) {
        case VIO_WRAP_REPEAT: sampler_desc.AddressU = sampler_desc.AddressV = sampler_desc.AddressW = D3D11_TEXTURE_ADDRESS_WRAP; break;
        case VIO_WRAP_CLAMP:  sampler_desc.AddressU = sampler_desc.AddressV = sampler_desc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP; break;
        case VIO_WRAP_MIRROR: sampler_desc.AddressU = sampler_desc.AddressV = sampler_desc.AddressW = D3D11_TEXTURE_ADDRESS_MIRROR; break;
    }
    /* vio_texture(['anisotropy' => N]): D3D11_FILTER_ANISOTROPIC only makes
     * sense with a LINEAR base filter (point sampling has no anisotropy). */
    sampler_desc.MaxAnisotropy = 1;
    if (desc->anisotropy > 1 && desc->filter != VIO_FILTER_NEAREST) {
        sampler_desc.Filter = D3D11_FILTER_ANISOTROPIC;
        sampler_desc.MaxAnisotropy = desc->anisotropy > 16 ? 16 : (UINT)desc->anisotropy;
    }
    sampler_desc.MaxLOD = D3D11_FLOAT32_MAX;

    ID3D11Device_CreateSamplerState(vio_d3d11.device, &sampler_desc, &tex->sampler);
}

/* Create a 3D / volume texture (Fieldtracing SDF). Mirrors d3d11_create_texture
 * but with a Texture3D resource + a TEXTURE3D SRV; the bind path (d3d11_bind_texture)
 * is unchanged because it binds tex->srv / tex->sampler, which are dimension-agnostic. */
/* vio_texture_update: sub-rectangle upload into a DEFAULT-usage 2D texture. */
static int d3d11_update_texture(void *tex_obj, const void *pixels, int x, int y, int w, int h)
{
    vio_texture_object *t = (vio_texture_object *)tex_obj;
    vio_d3d11_texture *dt = t ? (vio_d3d11_texture *)t->backend_texture : NULL;
    if (!dt || !dt->texture || !vio_d3d11.context) return -1;
    D3D11_BOX box = { (UINT)x, (UINT)y, 0, (UINT)(x + w), (UINT)(y + h), 1 };
    UINT bpp = (t->channels == 1) ? 1 : 4;
    ID3D11DeviceContext_UpdateSubresource(vio_d3d11.context, (ID3D11Resource *)dt->texture, 0, &box,
                                          pixels, (UINT)w * bpp, 0);
    return 0;
}

/* Glyph atlas filled on demand (A33): the atlas is an R8 texture from
 * create_texture (single_channel); the sub-region upload is update_texture's. */
static int d3d11_update_font_atlas(void *font_obj, const unsigned char *r8, int x, int y, int w, int h)
{
    vio_font_object *font = (vio_font_object *)font_obj;
    vio_texture_object shim;
    if (!font || !font->atlas_backend_texture || !r8) return -1;
    memset(&shim, 0, sizeof(shim));
    shim.backend_texture = font->atlas_backend_texture;
    shim.channels = 1;
    shim.width = font->atlas_w;
    shim.height = font->atlas_h;
    return d3d11_update_texture(&shim, r8, x, y, w, h);
}

static void *d3d11_create_texture_3d(vio_texture_desc *desc)
{
    if (desc->depth <= 0) return NULL;

    vio_d3d11_texture *tex = calloc(1, sizeof(vio_d3d11_texture));
    if (!tex) return NULL;

    tex->width = desc->width;
    tex->height = desc->height;
    tex->depth = desc->depth;

    D3D11_TEXTURE3D_DESC td = {0};
    td.Width = desc->width;
    td.Height = desc->height;
    td.Depth = desc->depth;
    td.MipLevels = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    if (desc->storage) td.BindFlags |= D3D11_BIND_UNORDERED_ACCESS;

    D3D11_SUBRESOURCE_DATA init_data = {0};
    D3D11_SUBRESOURCE_DATA *init_ptr = NULL;
    if (desc->data) {
        init_data.pSysMem = desc->data;
        init_data.SysMemPitch = (UINT)desc->width * 4;                       /* row pitch */
        init_data.SysMemSlicePitch = (UINT)desc->width * (UINT)desc->height * 4; /* slice pitch */
        init_ptr = &init_data;
    }

    HRESULT hr = ID3D11Device_CreateTexture3D(vio_d3d11.device, &td, init_ptr, &tex->texture3d);
    if (FAILED(hr)) {
        free(tex);
        return NULL;
    }

    D3D11_SHADER_RESOURCE_VIEW_DESC srv_desc = {0};
    srv_desc.Format = td.Format;
    srv_desc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE3D;
    srv_desc.Texture3D.MipLevels = 1;
    if (desc->storage) {
        D3D11_UNORDERED_ACCESS_VIEW_DESC uav_desc = {0};
        uav_desc.Format = td.Format;
        uav_desc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE3D;
        uav_desc.Texture3D.MipSlice = 0;
        uav_desc.Texture3D.FirstWSlice = 0;
        uav_desc.Texture3D.WSize = (UINT)desc->depth;
        ID3D11Device_CreateUnorderedAccessView(vio_d3d11.device, (ID3D11Resource *)tex->texture3d,
                                               &uav_desc, &tex->uav);
    }

    hr = ID3D11Device_CreateShaderResourceView(vio_d3d11.device,
                                               (ID3D11Resource *)tex->texture3d,
                                               &srv_desc, &tex->srv);
    if (FAILED(hr)) {
        ID3D11Texture3D_Release(tex->texture3d);
        free(tex);
        return NULL;
    }

    D3D11_SAMPLER_DESC sampler_desc = {0};
    sampler_desc.Filter = (desc->filter == VIO_FILTER_NEAREST)
        ? D3D11_FILTER_MIN_MAG_MIP_POINT
        : D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    D3D11_TEXTURE_ADDRESS_MODE am;
    switch (desc->wrap) {
        case VIO_WRAP_REPEAT: am = D3D11_TEXTURE_ADDRESS_WRAP; break;
        case VIO_WRAP_MIRROR: am = D3D11_TEXTURE_ADDRESS_MIRROR; break;
        default:              am = D3D11_TEXTURE_ADDRESS_CLAMP; break;
    }
    sampler_desc.AddressU = sampler_desc.AddressV = sampler_desc.AddressW = am;
    sampler_desc.MaxAnisotropy = 1;
    if (desc->anisotropy > 1 && desc->filter != VIO_FILTER_NEAREST) {
        sampler_desc.Filter = D3D11_FILTER_ANISOTROPIC;
        sampler_desc.MaxAnisotropy = desc->anisotropy > 16 ? 16 : (UINT)desc->anisotropy;
    }
    sampler_desc.MaxLOD = D3D11_FLOAT32_MAX;
    ID3D11Device_CreateSamplerState(vio_d3d11.device, &sampler_desc, &tex->sampler);

    return tex;
}

static void d3d11_destroy_texture(void *texture_ptr)
{
    vio_d3d11_texture *tex = (vio_d3d11_texture *)texture_ptr;
    if (!tex) return;

    if (tex->sampler_cmp) ID3D11SamplerState_Release(tex->sampler_cmp);
    if (tex->sampler) ID3D11SamplerState_Release(tex->sampler);
    if (tex->uav) ID3D11UnorderedAccessView_Release(tex->uav);
    if (tex->srv) ID3D11ShaderResourceView_Release(tex->srv);
    if (tex->texture3d) ID3D11Texture3D_Release(tex->texture3d);
    if (tex->texture) ID3D11Texture2D_Release(tex->texture);
    free(tex);
}

/* Object destructors invoked from Zend free_object handlers; mirror the
 * destroy_mesh / destroy_cubemap slots in the vtable. Each takes the full
 * Zend object pointer so the backend can free whichever D3D11 fields it
 * populated. */

#include "../../vio_cubemap.h"
#include "../../vio_font.h"
#include "../../vio_render_target.h"
#include "../../vio_mesh.h"  /* vio_mesh_object — draw_instanced_from_storage reads mesh->backend_vb/stride/index_count */

static void d3d11_destroy_cubemap(void *cm_ptr)
{
    vio_cubemap_object *cm = (vio_cubemap_object *)cm_ptr;
    if (cm->d3d11_sampler) {
        ID3D11SamplerState_Release((ID3D11SamplerState *)cm->d3d11_sampler);
        cm->d3d11_sampler = NULL;
    }
    if (cm->d3d11_sampler_cmp) {
        ID3D11SamplerState_Release((ID3D11SamplerState *)cm->d3d11_sampler_cmp);
        cm->d3d11_sampler_cmp = NULL;
    }
    /* vio_render_target_cubemap wrapper: the RT owns texture + SRV. */
    if (cm->borrowed) {
        cm->d3d11_srv = NULL;
        cm->d3d11_texture = NULL;
        return;
    }
    if (cm->d3d11_srv) {
        ID3D11ShaderResourceView_Release((ID3D11ShaderResourceView *)cm->d3d11_srv);
        cm->d3d11_srv = NULL;
    }
    if (cm->d3d11_texture) {
        ID3D11Texture2D_Release((ID3D11Texture2D *)cm->d3d11_texture);
        cm->d3d11_texture = NULL;
    }
}

static void d3d11_destroy_font_atlas(void *font_ptr)
{
    vio_font_object *font = (vio_font_object *)font_ptr;
    if (font->atlas_backend_texture) {
        d3d11_destroy_texture(font->atlas_backend_texture);
        font->atlas_backend_texture = NULL;
    }
}

static void d3d11_destroy_render_target(void *rt_ptr)
{
    vio_render_target_object *rt = (vio_render_target_object *)rt_ptr;
    if (rt->backend_type != VIO_RT_BACKEND_D3D11) return;

    /* Drop cached backend-texture wrappers first. They borrow the RT's SRV
     * (no extra AddRef), so we only release the samplers + the
     * vio_d3d11_texture struct itself. The actual SRV release happens a
     * few lines below as part of the regular RT teardown. */
    for (int i = 0; i < 2; i++) {
        vio_d3d11_texture **slot = i == 0
            ? (vio_d3d11_texture **)&rt->d3d11_color_backend_texture
            : (vio_d3d11_texture **)&rt->d3d11_depth_backend_texture;
        vio_d3d11_texture *bt = *slot;
        if (bt) {
            if (bt->sampler)     ID3D11SamplerState_Release(bt->sampler);
            if (bt->sampler_cmp) ID3D11SamplerState_Release(bt->sampler_cmp);
            free(bt);
            *slot = NULL;
        }
    }
    if (rt->d3d11_depth_srv) {
        ID3D11ShaderResourceView_Release((ID3D11ShaderResourceView *)rt->d3d11_depth_srv);
        rt->d3d11_depth_srv = NULL;
    }
    /* MRT attachments 1..n (index 0 is released through the scalars below). */
    for (int i = 1; i < VIO_MAX_COLOR_ATTACHMENTS; i++) {
        vio_d3d11_texture *bt = (vio_d3d11_texture *)rt->d3d11_color_backend_textures[i];
        if (bt) {
            if (bt->sampler)     ID3D11SamplerState_Release(bt->sampler);
            if (bt->sampler_cmp) ID3D11SamplerState_Release(bt->sampler_cmp);
            free(bt);
            rt->d3d11_color_backend_textures[i] = NULL;
        }
        if (rt->d3d11_color_srvs[i]) { ID3D11ShaderResourceView_Release((ID3D11ShaderResourceView *)rt->d3d11_color_srvs[i]); rt->d3d11_color_srvs[i] = NULL; }
        if (rt->d3d11_rtvs[i])       { ID3D11RenderTargetView_Release((ID3D11RenderTargetView *)rt->d3d11_rtvs[i]);       rt->d3d11_rtvs[i] = NULL; }
        if (rt->d3d11_color_texs[i]) { ID3D11Texture2D_Release((ID3D11Texture2D *)rt->d3d11_color_texs[i]);               rt->d3d11_color_texs[i] = NULL; }
    }
    rt->d3d11_color_backend_textures[0] = NULL;
    rt->d3d11_color_srvs[0] = NULL; rt->d3d11_rtvs[0] = NULL; rt->d3d11_color_texs[0] = NULL;
    if (rt->d3d11_color_srv) {
        ID3D11ShaderResourceView_Release((ID3D11ShaderResourceView *)rt->d3d11_color_srv);
        rt->d3d11_color_srv = NULL;
    }
    if (rt->d3d11_rtv) {
        ID3D11RenderTargetView_Release((ID3D11RenderTargetView *)rt->d3d11_rtv);
        rt->d3d11_rtv = NULL;
    }
    if (rt->d3d11_face_dsvs) {
        /* Layered targets: d3d11_dsv is entry 0 of this array. */
        ID3D11DepthStencilView **dsvs = (ID3D11DepthStencilView **)rt->d3d11_face_dsvs;
        int n = vio_rt_layer_count(rt) + 1;   /* + the all-layers DSV */
        for (int i = 0; i < n; i++) if (dsvs[i]) ID3D11DepthStencilView_Release(dsvs[i]);
        free(dsvs);
        rt->d3d11_face_dsvs = NULL;
        rt->d3d11_dsv = NULL;
    }
    if (rt->d3d11_dsv) {
        ID3D11DepthStencilView_Release((ID3D11DepthStencilView *)rt->d3d11_dsv);
        rt->d3d11_dsv = NULL;
    }
    if (rt->d3d11_color_tex) {
        ID3D11Texture2D_Release((ID3D11Texture2D *)rt->d3d11_color_tex);
        rt->d3d11_color_tex = NULL;
    }
    if (rt->d3d11_depth_tex) {
        ID3D11Texture2D_Release((ID3D11Texture2D *)rt->d3d11_depth_tex);
        rt->d3d11_depth_tex = NULL;
    }
    /* Cube face RTVs + MSAA textures (GAP-PLAN Phase 2 / 3). */
    if (rt->d3d11_face_rtvs) {
        ID3D11RenderTargetView **faces = (ID3D11RenderTargetView **)rt->d3d11_face_rtvs;
        int n = vio_rt_layer_count(rt) * (rt->mip_levels > 0 ? rt->mip_levels : 1) + 1;   /* + the all-layers RTV */
        for (int i = 0; i < n; i++) if (faces[i]) ID3D11RenderTargetView_Release(faces[i]);
        free(faces);
        rt->d3d11_face_rtvs = NULL;
    }
    if (rt->d3d11_msaa_color_tex) {
        ID3D11Texture2D_Release((ID3D11Texture2D *)rt->d3d11_msaa_color_tex);
        rt->d3d11_msaa_color_tex = NULL;
    }
    for (int i = 1; i < VIO_MAX_COLOR_ATTACHMENTS; i++) {
        if (rt->d3d11_msaa_color_texs[i]) { ID3D11Texture2D_Release((ID3D11Texture2D *)rt->d3d11_msaa_color_texs[i]); rt->d3d11_msaa_color_texs[i] = NULL; }
    }
    if (rt->d3d11_msaa_dsv) { ID3D11DepthStencilView_Release((ID3D11DepthStencilView *)rt->d3d11_msaa_dsv); rt->d3d11_msaa_dsv = NULL; }
    if (rt->d3d11_msaa_depth_srv) { ID3D11ShaderResourceView_Release((ID3D11ShaderResourceView *)rt->d3d11_msaa_depth_srv); rt->d3d11_msaa_depth_srv = NULL; }
    if (rt->d3d11_msaa_face_rtvs || rt->d3d11_msaa_face_dsvs) {
        ID3D11RenderTargetView **r = (ID3D11RenderTargetView **)rt->d3d11_msaa_face_rtvs;
        ID3D11DepthStencilView **d = (ID3D11DepthStencilView **)rt->d3d11_msaa_face_dsvs;
        for (int l = 0; l <= vio_rt_layer_count(rt); l++) {
            if (r && r[l]) ID3D11RenderTargetView_Release(r[l]);
            if (d && d[l]) ID3D11DepthStencilView_Release(d[l]);
        }
        free(r); free(d);
        rt->d3d11_msaa_face_rtvs = rt->d3d11_msaa_face_dsvs = NULL;
    }
    if (rt->d3d11_msaa_depth_tex) {
        ID3D11Texture2D_Release((ID3D11Texture2D *)rt->d3d11_msaa_depth_tex);
        rt->d3d11_msaa_depth_tex = NULL;
    }
    if (vio_d3d11.current_bound_rt == rt) vio_d3d11.current_bound_rt = NULL;
    if (vio_d3d11.pending_bound_rt == rt) vio_d3d11.pending_bound_rt = NULL;
}

/* ── Render targets (GAP-PLAN Phase 2: moved out of php_vio.c) ──────
 *
 * D3D11 is immediate-mode: binding a target is OMSetRenderTargets on the one
 * device context. A bind requested BEFORE vio_begin() is deferred
 * (pending_bound_rt) because d3d11_begin_frame() re-binds the backbuffer;
 * vio_begin() re-applies it via vio_d3d11_apply_pending_render_target(). */

static void d3d11_rt_set_viewport(int w, int h)
{
    D3D11_VIEWPORT vp = {0};
    vp.Width = (float)w;
    vp.Height = (float)h;
    vp.MinDepth = 0.0f;
    vp.MaxDepth = 1.0f;
    ID3D11DeviceContext_RSSetViewports(vio_d3d11.context, 1, &vp);
}

/* Unbind every PS SRV: a resource cannot be bound as SRV and RTV/DSV at the
 * same time (post-process passes read one target while writing another). */
static void d3d11_rt_unbind_srvs(void)
{
    ID3D11ShaderResourceView *null_srvs[8] = {NULL};
    ID3D11DeviceContext_PSSetShaderResources(vio_d3d11.context, 0, 8, null_srvs);
}

/* Resolve a multisampled target into its single-sample texture so the SRV /
 * readback sees the final image. No-op for single-sample targets. */
static int d3d11_resolve_depth_msaa(vio_render_target_object *rt);

static void d3d11_rt_resolve_msaa(vio_render_target_object *rt)
{
    if (rt->d3d11_msaa_dsv) {   /* depth_only MSAA (A24) */
        if (rt->d3d11_msaa_dirty) d3d11_resolve_depth_msaa(rt);
        rt->d3d11_msaa_dirty = 0;
        return;
    }
    if (rt->d3d11_msaa_face_rtvs) {
        /* Cube / array: the layer(s) the MS views rendered into, into mip 0 of the face. */
        if (!rt->d3d11_msaa_dirty || !rt->d3d11_color_tex || !rt->d3d11_msaa_color_tex) return;
        int layers = vio_rt_layer_count(rt), mips = rt->mip_levels > 0 ? rt->mip_levels : 1;
        int first = rt->d3d11_msaa_layer < 0 ? 0 : rt->d3d11_msaa_layer;
        int last = rt->d3d11_msaa_layer < 0 ? layers - 1 : rt->d3d11_msaa_layer;
        for (int l = first; l <= last; l++) {
            ID3D11DeviceContext_ResolveSubresource(vio_d3d11.context, (ID3D11Resource *)rt->d3d11_color_tex, (UINT)(l * mips),
                (ID3D11Resource *)rt->d3d11_msaa_color_tex, (UINT)l, vio_pixel_format_to_dxgi(rt->formats[0]));
        }
        rt->d3d11_msaa_dirty = 0;
        return;
    }
    if (!rt->d3d11_msaa_color_tex || !rt->d3d11_color_tex || !rt->d3d11_msaa_dirty) return;
    /* Every attachment (A24: MRT targets are multisampled per attachment). */
    int n = rt->attachment_count > 0 ? rt->attachment_count : 1;
    for (int i = 0; i < n && i < VIO_MAX_COLOR_ATTACHMENTS; i++) {
        void *ms = i == 0 ? rt->d3d11_msaa_color_tex : rt->d3d11_msaa_color_texs[i];
        if (!ms || !rt->d3d11_color_texs[i]) continue;
        ID3D11DeviceContext_ResolveSubresource(vio_d3d11.context,
            (ID3D11Resource *)rt->d3d11_color_texs[i], 0, (ID3D11Resource *)ms, 0,
            vio_pixel_format_to_dxgi(rt->formats[i]));
    }
    rt->d3d11_msaa_dirty = 0;
}

/* Make `rt` the active target on the immediate context (in-frame path). Cube
 * targets bind face 0 / level 0 (vio_bind_render_target without a face). */
static void d3d11_apply_render_target_bind(vio_render_target_object *rt)
{
    /* Bind-to-bind chains never see an unbind: resolve the target being left. */
    if (vio_d3d11.current_bound_rt && vio_d3d11.current_bound_rt != rt)
        d3d11_rt_resolve_msaa((vio_render_target_object *)vio_d3d11.current_bound_rt);
    ID3D11DepthStencilView *dsv = (ID3D11DepthStencilView *)rt->d3d11_dsv;
    d3d11_rt_unbind_srvs();

    if (rt->depth_only) {
        if (rt->d3d11_msaa_dsv) {
            dsv = (ID3D11DepthStencilView *)rt->d3d11_msaa_dsv;
            rt->d3d11_msaa_dirty = 1;
        }
        ID3D11DeviceContext_OMSetRenderTargets(vio_d3d11.context, 0, NULL, dsv);
        vio_d3d11.current_rtv = NULL;
        vio_d3d11.current_rtv_count = 0;
    } else if ((rt->is_cube || rt->layers > 1) && rt->d3d11_msaa_face_rtvs) {
        if (rt->d3d11_msaa_dirty && rt->d3d11_msaa_layer != 0) d3d11_rt_resolve_msaa(rt);
        ID3D11RenderTargetView *rtv = ((ID3D11RenderTargetView **)rt->d3d11_msaa_face_rtvs)[0];
        dsv = ((ID3D11DepthStencilView **)rt->d3d11_msaa_face_dsvs)[0];
        ID3D11DeviceContext_OMSetRenderTargets(vio_d3d11.context, 1, &rtv, dsv);
        vio_d3d11.current_rtv = rtv;
        vio_d3d11.current_rtvs[0] = rtv;
        vio_d3d11.current_rtv_count = 1;
        rt->d3d11_msaa_layer = 0;
        rt->d3d11_msaa_dirty = 1;
        rt->bound_face = 0;
        rt->bound_level = 0;
    } else if (rt->is_cube || rt->layers > 1) {
        ID3D11RenderTargetView **faces = (ID3D11RenderTargetView **)rt->d3d11_face_rtvs;
        ID3D11RenderTargetView *rtv = faces ? faces[0] : NULL;
        ID3D11DeviceContext_OMSetRenderTargets(vio_d3d11.context, rtv ? 1 : 0, rtv ? &rtv : NULL, dsv);
        vio_d3d11.current_rtv = rtv;
        vio_d3d11.current_rtvs[0] = rtv;
        vio_d3d11.current_rtv_count = 1;
        rt->bound_face = 0;
        rt->bound_level = 0;
    } else {
        /* All colour attachments at once (MRT); index 0 == d3d11_rtv. */
        int n = rt->attachment_count > 0 ? rt->attachment_count : 1;
        if (n > VIO_MAX_COLOR_ATTACHMENTS) n = VIO_MAX_COLOR_ATTACHMENTS;
        ID3D11RenderTargetView *rtvs[VIO_MAX_COLOR_ATTACHMENTS] = { (ID3D11RenderTargetView *)rt->d3d11_rtv };
        for (int ai = 1; ai < n; ai++) rtvs[ai] = (ID3D11RenderTargetView *)rt->d3d11_rtvs[ai];
        ID3D11DeviceContext_OMSetRenderTargets(vio_d3d11.context, (UINT)n, rtvs, dsv);
        vio_d3d11.current_rtv = rtvs[0];
        for (int ai = 0; ai < n; ai++) vio_d3d11.current_rtvs[ai] = rtvs[ai];
        vio_d3d11.current_rtv_count = n;
        if (rt->d3d11_msaa_color_tex) rt->d3d11_msaa_dirty = 1;
    }
    vio_d3d11.current_dsv = dsv;
    vio_d3d11.current_rt_width = rt->width;
    vio_d3d11.current_rt_height = rt->height;
    vio_d3d11.current_bound_rt = rt;
    d3d11_rt_set_viewport(rt->width, rt->height);
}

void vio_d3d11_apply_pending_render_target(void)
{
    if (!vio_d3d11.initialized || !vio_d3d11.pending_bound_rt) return;
    vio_render_target_object *prt = (vio_render_target_object *)vio_d3d11.pending_bound_rt;
    vio_d3d11.pending_bound_rt = NULL;
    if (prt->valid && prt->backend_type == VIO_RT_BACKEND_D3D11) {
        d3d11_apply_render_target_bind(prt);
    }
}

static void d3d11_bind_render_target(void *rt_ptr)
{
    vio_render_target_object *rt = (vio_render_target_object *)rt_ptr;
    if (!rt || !vio_d3d11.initialized || rt->backend_type != VIO_RT_BACKEND_D3D11) return;
    if (vio_d3d11.in_frame) {
        d3d11_apply_render_target_bind(rt);
    } else {
        /* Called before vio_begin() (the warm-render "bind then begin" order):
         * d3d11_begin_frame() would clobber an immediate bind, so defer it —
         * vio_begin() re-applies it after begin_frame(). Storing (not applying)
         * keeps the normal path a strict no-op. */
        vio_d3d11.pending_bound_rt = rt;
    }
}

static void d3d11_unbind_render_target(unsigned int default_fbo, int width, int height)
{
    (void)default_fbo; (void)width; (void)height;
    if (!vio_d3d11.initialized || !vio_d3d11.context) return;

    /* Drop any deferred (pre-begin) bind so a stale pending target can't leak
     * into a later, unrelated frame. */
    vio_d3d11.pending_bound_rt = NULL;

    /* A multisampled target becomes samplable only after the resolve. */
    if (vio_d3d11.current_bound_rt) {
        d3d11_rt_resolve_msaa((vio_render_target_object *)vio_d3d11.current_bound_rt);
    }
    vio_d3d11.current_bound_rt = NULL;

    /* Restore main backbuffer RTV + DSV */
    vio_d3d11.current_rtv = vio_d3d11.rtv;
    vio_d3d11.current_rtvs[0] = vio_d3d11.rtv;
    vio_d3d11.current_rtv_count = 1;
    vio_d3d11.current_dsv = vio_d3d11.dsv;
    vio_d3d11.current_rt_width = vio_d3d11.width;
    vio_d3d11.current_rt_height = vio_d3d11.height;
    ID3D11DeviceContext_OMSetRenderTargets(vio_d3d11.context, 1, &vio_d3d11.rtv, vio_d3d11.dsv);
    d3d11_rt_set_viewport(vio_d3d11.width, vio_d3d11.height);
}

static int d3d11_bind_render_target_face(void *rt_ptr, int face, int level)
{
    vio_render_target_object *rt = (vio_render_target_object *)rt_ptr;
    if (!rt || !vio_d3d11.initialized || rt->backend_type != VIO_RT_BACKEND_D3D11) return -1;
    int layers = vio_rt_layer_count(rt);
    int all = face == VIO_RT_ALL_LAYERS;
    if ((!rt->is_cube && rt->layers <= 1) || level < 0 || level >= rt->mip_levels) return -1;
    if (all ? level != 0 : (face < 0 || face >= layers)) return -1;
    ID3D11RenderTargetView **faces = (ID3D11RenderTargetView **)rt->d3d11_face_rtvs;
    ID3D11DepthStencilView **dsvs = (ID3D11DepthStencilView **)rt->d3d11_face_dsvs;
    /* VIO_RT_ALL_LAYERS: the views behind the per-layer ones span every slice;
     * SV_RenderTargetArrayIndex picks the destination. */
    int rtv_index = all ? layers * rt->mip_levels : face * rt->mip_levels + level;
    ID3D11RenderTargetView *rtv = NULL;
    if (!rt->depth_only) {
        if (!faces) return -1;
        rtv = faces[rtv_index];
        if (!rtv) return -1;
    }

    if (vio_d3d11.current_bound_rt && vio_d3d11.current_bound_rt != rt)
        d3d11_rt_resolve_msaa((vio_render_target_object *)vio_d3d11.current_bound_rt);
    d3d11_rt_unbind_srvs();
    /* MSAA (A24): level 0 renders into the layer of the MS array; leaving a
     * layer (or going to a smaller level) resolves it first. */
    int ms_layer = all ? -1 : face;
    if (rt->d3d11_msaa_face_rtvs && rt->d3d11_msaa_dirty && (level != 0 || rt->d3d11_msaa_layer != ms_layer)) d3d11_rt_resolve_msaa(rt);
    if (rt->d3d11_msaa_face_rtvs && level == 0) {
        rtv = ((ID3D11RenderTargetView **)rt->d3d11_msaa_face_rtvs)[all ? layers : face];
        dsvs = (ID3D11DepthStencilView **)rt->d3d11_msaa_face_dsvs;
        rt->d3d11_msaa_layer = ms_layer;
        rt->d3d11_msaa_dirty = 1;
    }
    /* Every layer has its own depth slice, at level 0 only; smaller levels
     * render without depth (same contract as OpenGL / Metal). */
    ID3D11DepthStencilView *dsv = (level == 0 && dsvs) ? dsvs[all ? layers : face] : NULL;
    ID3D11DeviceContext_OMSetRenderTargets(vio_d3d11.context, rtv ? 1 : 0, rtv ? &rtv : NULL, dsv);
    int w = rt->width >> level, h = rt->height >> level;
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    vio_d3d11.current_rtv = rtv;
    vio_d3d11.current_rtvs[0] = rtv;
    vio_d3d11.current_rtv_count = rtv ? 1 : 0;
    vio_d3d11.current_dsv = dsv;
    vio_d3d11.current_rt_width = w;
    vio_d3d11.current_rt_height = h;
    vio_d3d11.current_bound_rt = rt;
    vio_d3d11.pending_bound_rt = NULL;
    d3d11_rt_set_viewport(w, h);
    rt->bound_face = face;   /* VIO_RT_ALL_LAYERS for a layered bind */
    rt->bound_level = level;
    return 0;
}

/* Sampler shared by cube targets handed out as VioCubemap and by CPU
 * cubemaps: linear / clamp, trilinear when the texture has mips. */
static ID3D11SamplerState *d3d11_create_cube_sampler(void)
{
    D3D11_SAMPLER_DESC sd = {0};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxAnisotropy = 1;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    ID3D11SamplerState *s = NULL;
    ID3D11Device_CreateSamplerState(vio_d3d11.device, &sd, &s);
    return s;
}

static int d3d11_create_render_target(void *rt_ptr, int width, int height, int hdr, int depth_only)
{
    vio_render_target_object *rt = (vio_render_target_object *)rt_ptr;
    (void)hdr;   /* rt->formats[0] already encodes it */
    if (!rt || !vio_d3d11.initialized || width <= 0 || height <= 0) return -1;
    HRESULT hr;
    int attachment_count = rt->attachment_count > 0 ? rt->attachment_count : 1;
    if (attachment_count > VIO_MAX_COLOR_ATTACHMENTS) attachment_count = VIO_MAX_COLOR_ATTACHMENTS;
    int mips = rt->is_cube && rt->mip_levels > 0 ? rt->mip_levels : 1;
    int want_samples = rt->samples;   /* cube / array MSAA below (A24) */
    int layers = vio_rt_layer_count(rt);
    int layered = layers > 1;

    /* Clamp the requested MSAA count to what the device offers for RGBA8.
     * Cube / depth-only targets stay single-sample (no resolve path). */
    UINT samples = 1;
    if (!layered && !depth_only && rt->samples > 1) {
        UINT want = rt->samples > 8 ? 8 : (UINT)rt->samples;
        for (UINT s = want; s > 1; s >>= 1) {
            UINT quality = 0;
            if (SUCCEEDED(ID3D11Device_CheckMultisampleQualityLevels(vio_d3d11.device,
                    vio_pixel_format_to_dxgi(rt->formats[0]), s, &quality)) && quality > 0) {
                samples = s;
                break;
            }
        }
    }
    rt->samples = (int)samples;

    /* Depth texture (multisampled when the colour is) */
    D3D11_TEXTURE2D_DESC depth_desc = {0};
    depth_desc.Width = width;
    depth_desc.Height = height;
    /* depth_only + 'mipmaps' (A26): the chain vio_generate_mipmaps reduces into. */
    depth_desc.MipLevels = (depth_only && !layered && rt->mip_levels > 1) ? (UINT)rt->mip_levels : 1;
    depth_desc.ArraySize = (UINT)layers;   /* cube / array: a depth slice per layer */
    depth_desc.Format = DXGI_FORMAT_R24G8_TYPELESS;
    depth_desc.SampleDesc.Count = samples;
    depth_desc.Usage = D3D11_USAGE_DEFAULT;
    depth_desc.BindFlags = D3D11_BIND_DEPTH_STENCIL | (samples == 1 ? D3D11_BIND_SHADER_RESOURCE : 0);
    depth_desc.MiscFlags = rt->is_cube ? D3D11_RESOURCE_MISC_TEXTURECUBE : 0;

    ID3D11Texture2D *depth_tex = NULL;
    hr = ID3D11Device_CreateTexture2D(vio_d3d11.device, &depth_desc, NULL, &depth_tex);
    if (FAILED(hr)) {
        php_error_docref(NULL, E_WARNING, "D3D11: Failed to create depth texture (0x%08lx)", hr);
        return -1;
    }

    ID3D11DepthStencilView *dsv = NULL;
    if (layered) {
        /* One DSV per layer; d3d11_dsv aliases layer 0. */
        ID3D11DepthStencilView **dsvs = calloc((size_t)layers + 1, sizeof(*dsvs));
        if (!dsvs) { ID3D11Texture2D_Release(depth_tex); return -1; }
        rt->d3d11_depth_tex = depth_tex;
        rt->d3d11_face_dsvs = dsvs;
        rt->backend_type = VIO_RT_BACKEND_D3D11;   /* from here on the destructor releases what exists */
        for (int l = 0; l < layers; l++) {
            D3D11_DEPTH_STENCIL_VIEW_DESC dd = {0};
            dd.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
            dd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DARRAY;
            dd.Texture2DArray.FirstArraySlice = (UINT)l;
            dd.Texture2DArray.ArraySize = 1;
            hr = ID3D11Device_CreateDepthStencilView(vio_d3d11.device, (ID3D11Resource *)depth_tex, &dd, &dsvs[l]);
            if (FAILED(hr)) {
                php_error_docref(NULL, E_WARNING, "D3D11: Failed to create layer DSV (0x%08lx)", hr);
                return -1;
            }
        }
        {
            /* Entry `layers`: every slice at once (VIO_RT_ALL_LAYERS). */
            D3D11_DEPTH_STENCIL_VIEW_DESC dd = {0};
            dd.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
            dd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DARRAY;
            dd.Texture2DArray.ArraySize = (UINT)layers;
            hr = ID3D11Device_CreateDepthStencilView(vio_d3d11.device, (ID3D11Resource *)depth_tex, &dd, &dsvs[layers]);
            if (FAILED(hr)) {
                php_error_docref(NULL, E_WARNING, "D3D11: Failed to create layered DSV (0x%08lx)", hr);
                return -1;
            }
        }
        dsv = dsvs[0];
        rt->d3d11_dsv = dsv;
    } else {
        D3D11_DEPTH_STENCIL_VIEW_DESC dsv_desc = {0};
        dsv_desc.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
        dsv_desc.ViewDimension = samples > 1 ? D3D11_DSV_DIMENSION_TEXTURE2DMS : D3D11_DSV_DIMENSION_TEXTURE2D;
        hr = ID3D11Device_CreateDepthStencilView(vio_d3d11.device, (ID3D11Resource *)depth_tex, &dsv_desc, &dsv);
        if (FAILED(hr)) {
            ID3D11Texture2D_Release(depth_tex);
            php_error_docref(NULL, E_WARNING, "D3D11: Failed to create DSV (0x%08lx)", hr);
            return -1;
        }
        rt->d3d11_dsv = dsv;
        rt->d3d11_depth_tex = depth_tex;
        rt->backend_type = VIO_RT_BACKEND_D3D11;   /* from here on the destructor releases what exists */
    }

    /* SRV for depth (shadow-map sampling); not available on a multisampled depth.
     * Layered targets sample the whole depth cube / array. */
    if (samples == 1) {
        D3D11_SHADER_RESOURCE_VIEW_DESC srv_desc = {0};
        srv_desc.Format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
        if (rt->is_cube) {
            srv_desc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBE;
            srv_desc.TextureCube.MipLevels = 1;
        } else if (layered) {
            srv_desc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
            srv_desc.Texture2DArray.MipLevels = 1;
            srv_desc.Texture2DArray.ArraySize = (UINT)layers;
        } else {
            srv_desc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            srv_desc.Texture2D.MipLevels = depth_desc.MipLevels;
        }
        ID3D11ShaderResourceView *depth_srv = NULL;
        ID3D11Device_CreateShaderResourceView(vio_d3d11.device, (ID3D11Resource *)depth_tex, &srv_desc, &depth_srv);
        rt->d3d11_depth_srv = depth_srv;
    }

    if (!depth_only && layered) {
        /* Cube: a 6-slice array with the full mip chain, one RTV per (face, mip),
         * a TEXTURECUBE SRV over all mips (textureLod by roughness). Array
         * ('layers' => N): N slices, one RTV per layer, a TEXTURE2DARRAY SRV. */
        DXGI_FORMAT dxfmt = vio_pixel_format_to_dxgi(rt->formats[0]);
        D3D11_TEXTURE2D_DESC cd = {0};
        cd.Width = width; cd.Height = height;
        cd.MipLevels = (UINT)mips;
        cd.ArraySize = (UINT)layers;
        cd.Format = dxfmt;
        cd.SampleDesc.Count = 1;
        cd.Usage = D3D11_USAGE_DEFAULT;
        cd.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        cd.MiscFlags = (rt->is_cube ? D3D11_RESOURCE_MISC_TEXTURECUBE : 0) | (mips > 1 ? D3D11_RESOURCE_MISC_GENERATE_MIPS : 0);
        ID3D11Texture2D *cube = NULL;
        hr = ID3D11Device_CreateTexture2D(vio_d3d11.device, &cd, NULL, &cube);
        if (FAILED(hr)) {
            php_error_docref(NULL, E_WARNING, "D3D11: Failed to create cube colour texture (0x%08lx)", hr);
            return -1;
        }
        rt->d3d11_color_tex = cube;
        rt->d3d11_color_texs[0] = cube;

        ID3D11RenderTargetView **faces = calloc((size_t)layers * mips + 1, sizeof(*faces));
        if (!faces) return -1;
        rt->d3d11_face_rtvs = faces;
        for (int f = 0; f < layers; f++) {
            for (int l = 0; l < mips; l++) {
                D3D11_RENDER_TARGET_VIEW_DESC rd = {0};
                rd.Format = dxfmt;
                rd.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
                rd.Texture2DArray.MipSlice = (UINT)l;
                rd.Texture2DArray.FirstArraySlice = (UINT)f;
                rd.Texture2DArray.ArraySize = 1;
                hr = ID3D11Device_CreateRenderTargetView(vio_d3d11.device, (ID3D11Resource *)cube, &rd, &faces[f * mips + l]);
                if (FAILED(hr)) {
                    php_error_docref(NULL, E_WARNING, "D3D11: Failed to create cube face RTV (0x%08lx)", hr);
                    return -1;
                }
            }
        }
        {
            /* Entry layers * mips: every slice of level 0 (VIO_RT_ALL_LAYERS). */
            D3D11_RENDER_TARGET_VIEW_DESC rd = {0};
            rd.Format = dxfmt;
            rd.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
            rd.Texture2DArray.ArraySize = (UINT)layers;
            hr = ID3D11Device_CreateRenderTargetView(vio_d3d11.device, (ID3D11Resource *)cube, &rd, &faces[layers * mips]);
            if (FAILED(hr)) {
                php_error_docref(NULL, E_WARNING, "D3D11: Failed to create layered RTV (0x%08lx)", hr);
                return -1;
            }
        }

        D3D11_SHADER_RESOURCE_VIEW_DESC sd = {0};
        sd.Format = dxfmt;
        if (rt->is_cube) {
            sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBE;
            sd.TextureCube.MostDetailedMip = 0;
            sd.TextureCube.MipLevels = (UINT)mips;
        } else {
            sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
            sd.Texture2DArray.MipLevels = (UINT)mips;
            sd.Texture2DArray.ArraySize = (UINT)layers;
        }
        ID3D11ShaderResourceView *srv = NULL;
        ID3D11Device_CreateShaderResourceView(vio_d3d11.device, (ID3D11Resource *)cube, &sd, &srv);
        rt->d3d11_color_srv = srv;
        rt->d3d11_color_srvs[0] = srv;
    } else if (!depth_only) {
        /* One colour texture + RTV + SRV per attachment (MRT). Index 0 also
         * fills the legacy scalar slots. With MSAA the RTV targets a
         * multisampled texture and the SRV reads the single-sample resolve. */
        for (int ai = 0; ai < attachment_count; ai++) {
            DXGI_FORMAT dxfmt = vio_pixel_format_to_dxgi(rt->formats[ai]);
            D3D11_TEXTURE2D_DESC color_desc = {0};
            color_desc.Width = width;
            color_desc.Height = height;
            color_desc.MipLevels = 1;
            color_desc.ArraySize = 1;
            color_desc.Format = dxfmt;
            color_desc.SampleDesc.Count = 1;
            color_desc.Usage = D3D11_USAGE_DEFAULT;
            color_desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;

            ID3D11Texture2D *color_tex = NULL;
            hr = ID3D11Device_CreateTexture2D(vio_d3d11.device, &color_desc, NULL, &color_tex);
            if (FAILED(hr)) {
                php_error_docref(NULL, E_WARNING, "D3D11: Failed to create color texture %d (0x%08lx)", ai, hr);
                return -1;
            }
            rt->d3d11_color_texs[ai] = color_tex;

            ID3D11Resource *rtv_res = (ID3D11Resource *)color_tex;
            /* Every attachment multisampled with the depth (A24; before, only
             * attachment 0 was, and the mismatched MRT bind drew nothing). */
            if (samples > 1) {
                D3D11_TEXTURE2D_DESC ms = color_desc;
                ms.SampleDesc.Count = samples;
                ms.BindFlags = D3D11_BIND_RENDER_TARGET;
                ID3D11Texture2D *ms_tex = NULL;
                hr = ID3D11Device_CreateTexture2D(vio_d3d11.device, &ms, NULL, &ms_tex);
                if (FAILED(hr)) {
                    php_error_docref(NULL, E_WARNING, "D3D11: Failed to create MSAA colour texture (0x%08lx)", hr);
                    return -1;
                }
                if (ai == 0) rt->d3d11_msaa_color_tex = ms_tex;
                else rt->d3d11_msaa_color_texs[ai] = ms_tex;
                rtv_res = (ID3D11Resource *)ms_tex;
            }

            ID3D11RenderTargetView *rtv = NULL;
            hr = ID3D11Device_CreateRenderTargetView(vio_d3d11.device, rtv_res, NULL, &rtv);
            if (FAILED(hr)) {
                php_error_docref(NULL, E_WARNING, "D3D11: Failed to create RTV %d (0x%08lx)", ai, hr);
                return -1;
            }
            rt->d3d11_rtvs[ai] = rtv;

            ID3D11ShaderResourceView *color_srv = NULL;
            D3D11_SHADER_RESOURCE_VIEW_DESC color_srv_desc = {0};
            color_srv_desc.Format = dxfmt;
            color_srv_desc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            color_srv_desc.Texture2D.MipLevels = 1;
            ID3D11Device_CreateShaderResourceView(vio_d3d11.device, (ID3D11Resource *)color_tex, &color_srv_desc, &color_srv);
            rt->d3d11_color_srvs[ai] = color_srv;
        }
        rt->d3d11_rtv       = rt->d3d11_rtvs[0];
        rt->d3d11_color_tex = rt->d3d11_color_texs[0];
        rt->d3d11_color_srv = rt->d3d11_color_srvs[0];
    }

    /* Defined initial contents (colour 0, depth 1.0) like GL / Metal, so a
     * target that is bound and drawn into without an explicit clear still
     * depth-tests. */
    {
        float zero[4] = {0, 0, 0, 0};
        if (layered) {
            ID3D11RenderTargetView **faces = (ID3D11RenderTargetView **)rt->d3d11_face_rtvs;
            for (int i = 0; faces && i < layers * mips; i++) {
                if (faces[i]) ID3D11DeviceContext_ClearRenderTargetView(vio_d3d11.context, faces[i], zero);
            }
        } else {
            for (int ai = 0; ai < attachment_count && !depth_only; ai++) {
                if (rt->d3d11_rtvs[ai]) ID3D11DeviceContext_ClearRenderTargetView(vio_d3d11.context, (ID3D11RenderTargetView *)rt->d3d11_rtvs[ai], zero);
            }
        }
        if (layered) {
            ID3D11DepthStencilView **dsvs = (ID3D11DepthStencilView **)rt->d3d11_face_dsvs;
            for (int l = 0; l < layers; l++) {
                ID3D11DeviceContext_ClearDepthStencilView(vio_d3d11.context, dsvs[l], D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);
            }
        } else {
            ID3D11DeviceContext_ClearDepthStencilView(vio_d3d11.context, dsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);
        }
    }
    /* depth_only MSAA (A24): a multisampled R24G8 depth with its own DSV and a
     * TEXTURE2DMS SRV; the resolve shader reduces its samples into the plain depth. */
    if (depth_only && !layered && rt->mip_levels <= 1 && want_samples > 1) {
        UINT ms = 1;
        for (UINT s = want_samples > 8 ? 8 : (UINT)want_samples; s > 1; s >>= 1) {
            UINT q = 0;
            if (SUCCEEDED(ID3D11Device_CheckMultisampleQualityLevels(vio_d3d11.device, DXGI_FORMAT_D24_UNORM_S8_UINT, s, &q)) && q > 0) { ms = s; break; }
        }
        if (ms > 1) {
            D3D11_TEXTURE2D_DESC td = {0};
            td.Width = width; td.Height = height; td.MipLevels = 1; td.ArraySize = 1;
            td.Format = DXGI_FORMAT_R24G8_TYPELESS; td.SampleDesc.Count = ms; td.Usage = D3D11_USAGE_DEFAULT;
            td.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
            ID3D11Texture2D *mt = NULL;
            ID3D11DepthStencilView *mdsv = NULL;
            ID3D11ShaderResourceView *msrv = NULL;
            D3D11_DEPTH_STENCIL_VIEW_DESC dv = {0};
            dv.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
            dv.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DMS;
            D3D11_SHADER_RESOURCE_VIEW_DESC sv = {0};
            sv.Format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
            sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMS;
            if (SUCCEEDED(ID3D11Device_CreateTexture2D(vio_d3d11.device, &td, NULL, &mt)) &&
                SUCCEEDED(ID3D11Device_CreateDepthStencilView(vio_d3d11.device, (ID3D11Resource *)mt, &dv, &mdsv)) &&
                SUCCEEDED(ID3D11Device_CreateShaderResourceView(vio_d3d11.device, (ID3D11Resource *)mt, &sv, &msrv))) {
                ID3D11DeviceContext_ClearDepthStencilView(vio_d3d11.context, mdsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);
                rt->d3d11_msaa_depth_tex = mt;
                rt->d3d11_msaa_dsv = mdsv;
                rt->d3d11_msaa_depth_srv = msrv;
                rt->samples = (int)ms;
            } else {
                if (msrv) ID3D11ShaderResourceView_Release(msrv);
                if (mdsv) ID3D11DepthStencilView_Release(mdsv);
                if (mt) ID3D11Texture2D_Release(mt);
            }
        }
    }
    /* Cube / array MSAA (A24): a multisampled colour + depth array beside the
     * single-sample cube / array; level-0 binds render into its layer, leaving
     * the layer resolves it into the face. */
    if (layered && !depth_only && want_samples > 1) {
        DXGI_FORMAT dxfmt = vio_pixel_format_to_dxgi(rt->formats[0]);
        UINT ms = 1;
        for (UINT s = want_samples > 8 ? 8 : (UINT)want_samples; s > 1; s >>= 1) {
            UINT q = 0;
            if (SUCCEEDED(ID3D11Device_CheckMultisampleQualityLevels(vio_d3d11.device, dxfmt, s, &q)) && q > 0) { ms = s; break; }
        }
        if (ms > 1) {
            D3D11_TEXTURE2D_DESC cd = {0};
            cd.Width = width; cd.Height = height; cd.MipLevels = 1; cd.ArraySize = (UINT)layers;
            cd.Format = dxfmt; cd.SampleDesc.Count = ms; cd.Usage = D3D11_USAGE_DEFAULT; cd.BindFlags = D3D11_BIND_RENDER_TARGET;
            D3D11_TEXTURE2D_DESC dd = cd;
            dd.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
            dd.BindFlags = D3D11_BIND_DEPTH_STENCIL;
            ID3D11Texture2D *ctex = NULL, *dtex = NULL;
            ID3D11RenderTargetView **rtvs = calloc((size_t)layers + 1, sizeof(*rtvs));
            ID3D11DepthStencilView **dsvs = calloc((size_t)layers + 1, sizeof(*dsvs));
            int ok = rtvs && dsvs
                && SUCCEEDED(ID3D11Device_CreateTexture2D(vio_d3d11.device, &cd, NULL, &ctex))
                && SUCCEEDED(ID3D11Device_CreateTexture2D(vio_d3d11.device, &dd, NULL, &dtex));
            for (int l = 0; ok && l <= layers; l++) {
                D3D11_RENDER_TARGET_VIEW_DESC rd = {0};
                rd.Format = dxfmt;
                rd.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DMSARRAY;
                rd.Texture2DMSArray.FirstArraySlice = l < layers ? (UINT)l : 0;
                rd.Texture2DMSArray.ArraySize = l < layers ? 1 : (UINT)layers;
                D3D11_DEPTH_STENCIL_VIEW_DESC sd = {0};
                sd.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
                sd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DMSARRAY;
                sd.Texture2DMSArray.FirstArraySlice = rd.Texture2DMSArray.FirstArraySlice;
                sd.Texture2DMSArray.ArraySize = rd.Texture2DMSArray.ArraySize;
                ok = SUCCEEDED(ID3D11Device_CreateRenderTargetView(vio_d3d11.device, (ID3D11Resource *)ctex, &rd, &rtvs[l]))
                  && SUCCEEDED(ID3D11Device_CreateDepthStencilView(vio_d3d11.device, (ID3D11Resource *)dtex, &sd, &dsvs[l]));
            }
            if (ok) {
                float zero[4] = {0, 0, 0, 0};
                ID3D11DeviceContext_ClearRenderTargetView(vio_d3d11.context, rtvs[layers], zero);
                ID3D11DeviceContext_ClearDepthStencilView(vio_d3d11.context, dsvs[layers], D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);
                rt->d3d11_msaa_color_tex = ctex;
                rt->d3d11_msaa_depth_tex = dtex;
                rt->d3d11_msaa_face_rtvs = rtvs;
                rt->d3d11_msaa_face_dsvs = dsvs;
                rt->d3d11_msaa_layer = 0;
                rt->samples = (int)ms;
            } else {
                for (int l = 0; l <= layers; l++) {
                    if (rtvs && rtvs[l]) ID3D11RenderTargetView_Release(rtvs[l]);
                    if (dsvs && dsvs[l]) ID3D11DepthStencilView_Release(dsvs[l]);
                }
                free(rtvs); free(dsvs);
                if (ctex) ID3D11Texture2D_Release(ctex);
                if (dtex) ID3D11Texture2D_Release(dtex);
            }
        }
    }
    rt->bound_face = layered ? 0 : -1;
    return 0;
}

static int d3d11_render_target_cubemap(void *rt_ptr, void *cm_obj)
{
    vio_render_target_object *rt = (vio_render_target_object *)rt_ptr;
    vio_cubemap_object *cm = (vio_cubemap_object *)cm_obj;
    if (!rt || !cm || !rt->is_cube) return -1;
    /* depth_only: the depth cube (TEXTURECUBE SRV over the R24 plane). */
    void *tex = rt->depth_only ? rt->d3d11_depth_tex : rt->d3d11_color_tex;
    void *srv = rt->depth_only ? rt->d3d11_depth_srv : rt->d3d11_color_srv;
    if (!tex || !srv) return -1;
    /* Borrowed: the RT keeps ownership of texture + SRV; the cubemap owns
     * only its sampler (d3d11_destroy_cubemap honours cm->borrowed). */
    cm->d3d11_texture = tex;
    cm->d3d11_srv     = srv;
    cm->d3d11_sampler = d3d11_create_cube_sampler();
    if (rt->depth_only) {
        /* samplerCubeShadow: SampleCmp needs a comparison sampler (LESS_EQUAL,
         * linear PCF); samplerCube .r keeps the plain one. */
        D3D11_SAMPLER_DESC sd = {0};
        sd.Filter = D3D11_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.ComparisonFunc = D3D11_COMPARISON_LESS_EQUAL;
        sd.MaxAnisotropy = 1;
        sd.MaxLOD = D3D11_FLOAT32_MAX;
        ID3D11SamplerState *cmp = NULL;
        ID3D11Device_CreateSamplerState(vio_d3d11.device, &sd, &cmp);
        cm->d3d11_sampler_cmp = cmp;
    }
    cm->mipmaps       = rt->mip_levels > 1;
    cm->borrowed      = 1;
    cm->resolution    = rt->width;
    cm->backend_type  = 2;
    return 0;
}

/* Depth mip chain (A26): each level is the max / min of the 2x2 texels below
 * (odd sizes fold the extra column / row into the last texel), written as
 * SV_Depth by a full-screen triangle; the pass reads the level below through
 * a single-mip SRV while a DSV on the level being built is bound. */
static const char *d3d11_dmip_vs_src =
    "float4 main(uint id : SV_VertexID) : SV_Position {\n"
    "    float2 p = float2((id << 1) & 2, id & 2);\n"
    "    return float4(p * 2.0 - 1.0, 0.0, 1.0);\n"
    "}\n";
static const char *d3d11_dmip_ps_src =
    "Texture2D<float> src : register(t0);\n"
    "cbuffer P : register(b0) { int4 sizes; int4 mode; };\n"
    "float main(float4 pos : SV_Position) : SV_Depth {\n"
    "    int2 o = int2(pos.xy);\n"
    "    int2 n = int2((o.x == sizes.z - 1 && (sizes.x & 1) == 1 && sizes.x > 1) ? 3 : 2,\n"
    "                  (o.y == sizes.w - 1 && (sizes.y & 1) == 1 && sizes.y > 1) ? 3 : 2);\n"
    "    float d = mode.x == 0 ? 0.0 : 1.0;\n"
    "    [unroll] for (int y = 0; y < 3; y++) [unroll] for (int x = 0; x < 3; x++) {\n"
    "        if (x < n.x && y < n.y) {\n"
    "            float s = src.Load(int3(min(o * 2 + int2(x, y), sizes.xy - 1), 0));\n"
    "            d = mode.x == 0 ? max(d, s) : min(d, s);\n"
    "        }\n"
    "    }\n"
    "    return d;\n"
    "}\n";

static const char *d3d11_dmip_resolve_src =
    "Texture2DMS<float> src : register(t0);\n"
    "cbuffer P : register(b0) { int4 sizes; int4 mode; };\n"
    "float main(float4 pos : SV_Position) : SV_Depth {\n"
    "    int2 p = int2(pos.xy);\n"
    "    float d = mode.x == 0 ? 0.0 : 1.0;\n"
    "    for (int s = 0; s < mode.y; s++) { float v = src.Load(p, s); d = mode.x == 0 ? max(d, v) : min(d, v); }\n"
    "    return d;\n"
    "}\n";

static const char *d3d11_copy_ps_src =
    "Texture2D<float4> src : register(t0);\n"
    "float4 main(float4 pos : SV_Position) : SV_Target { return src.Load(int3(int2(pos.xy), 0)); }\n";

static int d3d11_dmip_init(void)
{
    if (vio_d3d11.dmip_ps) return 0;
    ID3DBlob *vs = NULL, *ps = NULL;
    UINT flags = D3DCOMPILE_OPTIMIZATION_LEVEL3;
    if (FAILED(d3d11_compile_cached(d3d11_dmip_vs_src, "vio_depth_mip_vs", "vs_5_0", flags, &vs))) return -1;
    if (FAILED(d3d11_compile_cached(d3d11_dmip_ps_src, "vio_depth_mip_ps", "ps_5_0", flags, &ps))) { ID3D10Blob_Release(vs); return -1; }
    HRESULT hr = ID3D11Device_CreateVertexShader(vio_d3d11.device, ID3D10Blob_GetBufferPointer(vs), ID3D10Blob_GetBufferSize(vs), NULL, &vio_d3d11.dmip_vs);
    if (SUCCEEDED(hr)) hr = ID3D11Device_CreatePixelShader(vio_d3d11.device, ID3D10Blob_GetBufferPointer(ps), ID3D10Blob_GetBufferSize(ps), NULL, &vio_d3d11.dmip_ps);
    ID3D10Blob_Release(vs);
    ID3D10Blob_Release(ps);
    ID3DBlob *rps = NULL;
    if (SUCCEEDED(hr) && SUCCEEDED(d3d11_compile_cached(d3d11_dmip_resolve_src, "vio_depth_resolve_ps", "ps_5_0", flags, &rps))) {
        ID3D11Device_CreatePixelShader(vio_d3d11.device, ID3D10Blob_GetBufferPointer(rps), ID3D10Blob_GetBufferSize(rps), NULL, &vio_d3d11.dmip_resolve_ps);
        ID3D10Blob_Release(rps);
    }
    ID3DBlob *cps = NULL;
    if (SUCCEEDED(hr) && SUCCEEDED(d3d11_compile_cached(d3d11_copy_ps_src, "vio_texel_copy_ps", "ps_5_0", flags, &cps))) {
        ID3D11Device_CreatePixelShader(vio_d3d11.device, ID3D10Blob_GetBufferPointer(cps), ID3D10Blob_GetBufferSize(cps), NULL, &vio_d3d11.dmip_copy_ps);
        ID3D10Blob_Release(cps);
    }
    D3D11_BUFFER_DESC bd = {0};
    bd.ByteWidth = 32;
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    if (SUCCEEDED(hr)) hr = ID3D11Device_CreateBuffer(vio_d3d11.device, &bd, NULL, &vio_d3d11.dmip_cb);
    D3D11_DEPTH_STENCIL_DESC dd = {0};
    dd.DepthEnable = TRUE;
    dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    dd.DepthFunc = D3D11_COMPARISON_ALWAYS;
    if (SUCCEEDED(hr)) hr = ID3D11Device_CreateDepthStencilState(vio_d3d11.device, &dd, &vio_d3d11.dmip_dss);
    D3D11_RASTERIZER_DESC rd = {0};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.DepthClipEnable = TRUE;
    if (SUCCEEDED(hr)) hr = ID3D11Device_CreateRasterizerState(vio_d3d11.device, &rd, &vio_d3d11.dmip_rs);
    if (FAILED(hr)) {
        php_error_docref(NULL, E_WARNING, "D3D11: depth mip pass setup failed (0x%08lx)", hr);
        if (vio_d3d11.dmip_ps) { ID3D11PixelShader_Release(vio_d3d11.dmip_ps); vio_d3d11.dmip_ps = NULL; }
        return -1;
    }
    return 0;
}

static void d3d11_dmip_release(void)
{
    if (vio_d3d11.dmip_vs)  { ID3D11VertexShader_Release(vio_d3d11.dmip_vs); vio_d3d11.dmip_vs = NULL; }
    if (vio_d3d11.dmip_ps)  { ID3D11PixelShader_Release(vio_d3d11.dmip_ps); vio_d3d11.dmip_ps = NULL; }
    if (vio_d3d11.dmip_resolve_ps) { ID3D11PixelShader_Release(vio_d3d11.dmip_resolve_ps); vio_d3d11.dmip_resolve_ps = NULL; }
    if (vio_d3d11.dmip_copy_ps) { ID3D11PixelShader_Release(vio_d3d11.dmip_copy_ps); vio_d3d11.dmip_copy_ps = NULL; }
    if (vio_d3d11.dmip_cb)  { ID3D11Buffer_Release(vio_d3d11.dmip_cb); vio_d3d11.dmip_cb = NULL; }
    if (vio_d3d11.dmip_dss) { ID3D11DepthStencilState_Release(vio_d3d11.dmip_dss); vio_d3d11.dmip_dss = NULL; }
    if (vio_d3d11.dmip_rs)  { ID3D11RasterizerState_Release(vio_d3d11.dmip_rs); vio_d3d11.dmip_rs = NULL; }
}

/* The context state the vio-internal depth passes (A24 / A26) change, saved and
 * restored around them. */
typedef struct {
    ID3D11RenderTargetView *rtvs[VIO_MAX_COLOR_ATTACHMENTS];
    ID3D11DepthStencilView *dsv;
    ID3D11VertexShader *vs; ID3D11PixelShader *ps; ID3D11GeometryShader *gs; ID3D11HullShader *hs; ID3D11DomainShader *ds;
    ID3D11InputLayout *il; D3D11_PRIMITIVE_TOPOLOGY topo;
    ID3D11DepthStencilState *dss; UINT ref;
    ID3D11RasterizerState *rs;
    ID3D11ShaderResourceView *srv; ID3D11Buffer *cb;
    ID3D11BlendState *bs; FLOAT bf[4]; UINT mask;
    D3D11_VIEWPORT vp[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE]; UINT vp_n;
} d3d11_saved_state;

static void d3d11_state_save(d3d11_saved_state *s)
{
    ID3D11DeviceContext *c = vio_d3d11.context;
    memset(s, 0, sizeof(*s));
    s->vp_n = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
    ID3D11DeviceContext_OMGetRenderTargets(c, VIO_MAX_COLOR_ATTACHMENTS, s->rtvs, &s->dsv);
    ID3D11DeviceContext_VSGetShader(c, &s->vs, NULL, NULL);
    ID3D11DeviceContext_PSGetShader(c, &s->ps, NULL, NULL);
    ID3D11DeviceContext_GSGetShader(c, &s->gs, NULL, NULL);
    ID3D11DeviceContext_HSGetShader(c, &s->hs, NULL, NULL);
    ID3D11DeviceContext_DSGetShader(c, &s->ds, NULL, NULL);
    ID3D11DeviceContext_IAGetInputLayout(c, &s->il);
    ID3D11DeviceContext_IAGetPrimitiveTopology(c, &s->topo);
    ID3D11DeviceContext_OMGetDepthStencilState(c, &s->dss, &s->ref);
    ID3D11DeviceContext_RSGetState(c, &s->rs);
    ID3D11DeviceContext_PSGetShaderResources(c, 0, 1, &s->srv);
    ID3D11DeviceContext_PSGetConstantBuffers(c, 0, 1, &s->cb);
    ID3D11DeviceContext_RSGetViewports(c, &s->vp_n, s->vp);
    ID3D11DeviceContext_OMGetBlendState(c, &s->bs, s->bf, &s->mask);
}

static void d3d11_state_restore(d3d11_saved_state *s)
{
    ID3D11DeviceContext *c = vio_d3d11.context;
    ID3D11DeviceContext_OMSetRenderTargets(c, VIO_MAX_COLOR_ATTACHMENTS, s->rtvs, s->dsv);
    ID3D11DeviceContext_VSSetShader(c, s->vs, NULL, 0);
    ID3D11DeviceContext_PSSetShader(c, s->ps, NULL, 0);
    ID3D11DeviceContext_GSSetShader(c, s->gs, NULL, 0);
    ID3D11DeviceContext_HSSetShader(c, s->hs, NULL, 0);
    ID3D11DeviceContext_DSSetShader(c, s->ds, NULL, 0);
    ID3D11DeviceContext_IASetInputLayout(c, s->il);
    ID3D11DeviceContext_IASetPrimitiveTopology(c, s->topo);
    ID3D11DeviceContext_OMSetDepthStencilState(c, s->dss, s->ref);
    ID3D11DeviceContext_RSSetState(c, s->rs);
    ID3D11DeviceContext_PSSetShaderResources(c, 0, 1, &s->srv);
    ID3D11DeviceContext_PSSetConstantBuffers(c, 0, 1, &s->cb);
    if (s->vp_n) ID3D11DeviceContext_RSSetViewports(c, s->vp_n, s->vp);
    ID3D11DeviceContext_OMSetBlendState(c, s->bs, s->bf, s->mask);
    if (s->bs) ID3D11BlendState_Release(s->bs);
    for (int i = 0; i < VIO_MAX_COLOR_ATTACHMENTS; i++) if (s->rtvs[i]) ID3D11RenderTargetView_Release(s->rtvs[i]);
    if (s->dsv) ID3D11DepthStencilView_Release(s->dsv);
    if (s->vs) ID3D11VertexShader_Release(s->vs);
    if (s->ps) ID3D11PixelShader_Release(s->ps);
    if (s->gs) ID3D11GeometryShader_Release(s->gs);
    if (s->hs) ID3D11HullShader_Release(s->hs);
    if (s->ds) ID3D11DomainShader_Release(s->ds);
    if (s->il) ID3D11InputLayout_Release(s->il);
    if (s->dss) ID3D11DepthStencilState_Release(s->dss);
    if (s->rs) ID3D11RasterizerState_Release(s->rs);
    if (s->srv) ID3D11ShaderResourceView_Release(s->srv);
    if (s->cb) ID3D11Buffer_Release(s->cb);
}

/* depth_only MSAA (A24): each texel's samples reduced (max / min, the target's
 * depth_reduction) into the single-sample depth by a full-screen triangle. */
static int d3d11_resolve_depth_msaa(vio_render_target_object *rt)
{
    ID3D11DeviceContext *c = vio_d3d11.context;
    if (!rt->d3d11_msaa_depth_srv || !rt->d3d11_dsv || d3d11_dmip_init() != 0 || !vio_d3d11.dmip_resolve_ps) return -1;
    d3d11_saved_state saved;
    d3d11_state_save(&saved);
    ID3D11ShaderResourceView *srv = (ID3D11ShaderResourceView *)rt->d3d11_msaa_depth_srv, *null_srv = NULL;
    int cb[8] = { rt->width, rt->height, rt->width, rt->height, rt->depth_reduction == VIO_DEPTH_REDUCE_MIN ? 1 : 0, rt->samples, 0, 0 };
    D3D11_VIEWPORT vp = { 0.0f, 0.0f, (float)rt->width, (float)rt->height, 0.0f, 1.0f };
    ID3D11DeviceContext_VSSetShader(c, vio_d3d11.dmip_vs, NULL, 0);
    ID3D11DeviceContext_PSSetShader(c, vio_d3d11.dmip_resolve_ps, NULL, 0);
    ID3D11DeviceContext_GSSetShader(c, NULL, NULL, 0);
    ID3D11DeviceContext_HSSetShader(c, NULL, NULL, 0);
    ID3D11DeviceContext_DSSetShader(c, NULL, NULL, 0);
    ID3D11DeviceContext_IASetInputLayout(c, NULL);
    ID3D11DeviceContext_IASetPrimitiveTopology(c, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11DeviceContext_OMSetDepthStencilState(c, vio_d3d11.dmip_dss, 0);
    ID3D11DeviceContext_RSSetState(c, vio_d3d11.dmip_rs);
    ID3D11DeviceContext_PSSetConstantBuffers(c, 0, 1, &vio_d3d11.dmip_cb);
    ID3D11DeviceContext_OMSetRenderTargets(c, 0, NULL, (ID3D11DepthStencilView *)rt->d3d11_dsv);
    ID3D11DeviceContext_PSSetShaderResources(c, 0, 1, &srv);
    ID3D11DeviceContext_UpdateSubresource(c, (ID3D11Resource *)vio_d3d11.dmip_cb, 0, NULL, cb, 0, 0);
    ID3D11DeviceContext_RSSetViewports(c, 1, &vp);
    ID3D11DeviceContext_Draw(c, 3, 0);
    ID3D11DeviceContext_PSSetShaderResources(c, 0, 1, &null_srv);
    d3d11_state_restore(&saved);
    return 0;
}

static int d3d11_generate_depth_mips(vio_render_target_object *rt)
{
    ID3D11DeviceContext *c = vio_d3d11.context;
    if (!rt->d3d11_depth_tex || rt->mip_levels < 2 || d3d11_dmip_init() != 0) return -1;
    if (vio_d3d11.current_bound_rt == rt) d3d11_unbind_render_target(0, 0, 0);

    d3d11_saved_state saved;
    d3d11_state_save(&saved);

    ID3D11DeviceContext_VSSetShader(c, vio_d3d11.dmip_vs, NULL, 0);
    ID3D11DeviceContext_PSSetShader(c, vio_d3d11.dmip_ps, NULL, 0);
    ID3D11DeviceContext_GSSetShader(c, NULL, NULL, 0);
    ID3D11DeviceContext_HSSetShader(c, NULL, NULL, 0);
    ID3D11DeviceContext_DSSetShader(c, NULL, NULL, 0);
    ID3D11DeviceContext_IASetInputLayout(c, NULL);
    ID3D11DeviceContext_IASetPrimitiveTopology(c, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11DeviceContext_OMSetDepthStencilState(c, vio_d3d11.dmip_dss, 0);
    ID3D11DeviceContext_RSSetState(c, vio_d3d11.dmip_rs);
    ID3D11DeviceContext_PSSetConstantBuffers(c, 0, 1, &vio_d3d11.dmip_cb);

    int ok = 1;
    ID3D11ShaderResourceView *null_srv = NULL;
    for (int l = 1; l < rt->mip_levels && ok; l++) {
        int sw = rt->width >> (l - 1), sh = rt->height >> (l - 1), dw = rt->width >> l, dh = rt->height >> l;
        if (sw < 1) sw = 1;
        if (sh < 1) sh = 1;
        if (dw < 1) dw = 1;
        if (dh < 1) dh = 1;
        D3D11_DEPTH_STENCIL_VIEW_DESC dd = {0};
        dd.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
        dd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
        dd.Texture2D.MipSlice = (UINT)l;
        D3D11_SHADER_RESOURCE_VIEW_DESC sd = {0};
        sd.Format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
        sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        sd.Texture2D.MostDetailedMip = (UINT)(l - 1);
        sd.Texture2D.MipLevels = 1;
        ID3D11DepthStencilView *dsv = NULL;
        ID3D11ShaderResourceView *srv = NULL;
        if (FAILED(ID3D11Device_CreateDepthStencilView(vio_d3d11.device, (ID3D11Resource *)rt->d3d11_depth_tex, &dd, &dsv)) ||
            FAILED(ID3D11Device_CreateShaderResourceView(vio_d3d11.device, (ID3D11Resource *)rt->d3d11_depth_tex, &sd, &srv))) {
            ok = 0;
        } else {
            int cb[8] = { sw, sh, dw, dh, rt->depth_reduction == VIO_DEPTH_REDUCE_MIN ? 1 : 0, 0, 0, 0 };
            D3D11_VIEWPORT vp = { 0.0f, 0.0f, (float)dw, (float)dh, 0.0f, 1.0f };
            ID3D11DeviceContext_PSSetShaderResources(c, 0, 1, &null_srv);
            ID3D11DeviceContext_OMSetRenderTargets(c, 0, NULL, dsv);
            ID3D11DeviceContext_PSSetShaderResources(c, 0, 1, &srv);
            ID3D11DeviceContext_UpdateSubresource(c, (ID3D11Resource *)vio_d3d11.dmip_cb, 0, NULL, cb, 0, 0);
            ID3D11DeviceContext_RSSetViewports(c, 1, &vp);
            ID3D11DeviceContext_Draw(c, 3, 0);
        }
        if (dsv) ID3D11DepthStencilView_Release(dsv);
        if (srv) ID3D11ShaderResourceView_Release(srv);
    }
    ID3D11DeviceContext_PSSetShaderResources(c, 0, 1, &null_srv);

    d3d11_state_restore(&saved);
    return ok ? 0 : -1;
}

static int d3d11_generate_mipmaps(void *obj, int kind)
{
    if (!obj || !vio_d3d11.initialized) return -1;
    ID3D11ShaderResourceView *srv = NULL;
    switch (kind) {
        case 0: {
            vio_render_target_object *rt = (vio_render_target_object *)obj;
            if (rt->backend_type != VIO_RT_BACKEND_D3D11) return -1;
            if (rt->depth_only) return d3d11_generate_depth_mips(rt);
            if (!rt->is_cube || rt->mip_levels <= 1) return 0;   /* nothing to build */
            srv = (ID3D11ShaderResourceView *)rt->d3d11_color_srv;
            break;
        }
        case 1: {
            vio_texture_object *t = (vio_texture_object *)obj;
            vio_d3d11_texture *dt = (vio_d3d11_texture *)t->backend_texture;
            if (!dt || !dt->srv) return -1;
            if (!dt->texture) return 0;   /* borrowed RT wrapper / 3D volume: no chain */
            D3D11_TEXTURE2D_DESC td; ID3D11Texture2D_GetDesc(dt->texture, &td);
            if (td.MipLevels <= 1 || !(td.MiscFlags & D3D11_RESOURCE_MISC_GENERATE_MIPS)) return 0;
            srv = dt->srv;
            break;
        }
        case 2: {
            vio_cubemap_object *cm = (vio_cubemap_object *)obj;
            if (!cm->d3d11_srv || !cm->mipmaps) return cm->d3d11_srv ? 0 : -1;
            srv = (ID3D11ShaderResourceView *)cm->d3d11_srv;
            break;
        }
        default: return -1;
    }
    /* GenerateMips reads level 0 of a resource that may still be bound as the
     * render target — unbind SRVs/RTVs first so the runtime does not have to
     * break the hazard for us. */
    if (kind == 0 && vio_d3d11.current_bound_rt == obj) {
        d3d11_unbind_render_target(0, 0, 0);
    }
    ID3D11DeviceContext_GenerateMips(vio_d3d11.context, srv);
    return 0;
}

static int d3d11_read_render_target(void *rt_ptr, int face, int attachment, void *out_rgba)
{
    vio_render_target_object *rt = (vio_render_target_object *)rt_ptr;
    if (!rt || rt->backend_type != VIO_RT_BACKEND_D3D11 || !vio_d3d11.initialized) return -1;
    int n = rt->attachment_count > 0 ? rt->attachment_count : 1;
    if (attachment < 0 || attachment >= n) return -1;

    if (!rt->depth_only) d3d11_rt_resolve_msaa(rt);

    ID3D11Texture2D *src = rt->depth_only ? (ID3D11Texture2D *)rt->d3d11_depth_tex
                         : (attachment == 0 ? (ID3D11Texture2D *)rt->d3d11_color_tex
                                            : (ID3D11Texture2D *)rt->d3d11_color_texs[attachment]);
    if (!src) return -1;
    D3D11_TEXTURE2D_DESC sd;
    ID3D11Texture2D_GetDesc(src, &sd);
    UINT subresource = 0;
    if (rt->is_cube || rt->layers > 1) {
        int f = face >= 0 ? face : (rt->bound_face >= 0 ? rt->bound_face : 0);
        subresource = (UINT)f * sd.MipLevels;
    }
    sd.Usage = D3D11_USAGE_STAGING; sd.BindFlags = 0; sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    sd.MiscFlags = 0; sd.MipLevels = 1; sd.ArraySize = 1; sd.SampleDesc.Count = 1;
    ID3D11Texture2D *staging = NULL;
    if (FAILED(ID3D11Device_CreateTexture2D(vio_d3d11.device, &sd, NULL, &staging))) return -1;
    ID3D11DeviceContext_CopySubresourceRegion(vio_d3d11.context, (ID3D11Resource *)staging, 0, 0, 0, 0,
                                              (ID3D11Resource *)src, subresource, NULL);
    D3D11_MAPPED_SUBRESOURCE m = {0};
    if (FAILED(ID3D11DeviceContext_Map(vio_d3d11.context, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &m))) {
        ID3D11Texture2D_Release(staging);
        return -1;
    }
    unsigned char *out = (unsigned char *)out_rgba;
    int w = rt->width, h = rt->height;
    if (rt->depth_only) {
        for (int y = 0; y < h; y++) {
            const unsigned char *row = (const unsigned char *)m.pData + (size_t)y * m.RowPitch;
            unsigned char *dst = out + (size_t)y * w * 4;
            /* R24G8_TYPELESS: low 24 bits = depth */
            for (int x = 0; x < w; x++) {
                uint32_t v; memcpy(&v, row + x * 4, 4); v &= 0x00FFFFFFu;
                unsigned char g = (unsigned char)((v * 255ULL) / 0x00FFFFFFu);
                dst[x*4+0] = dst[x*4+1] = dst[x*4+2] = g; dst[x*4+3] = 255;
            }
        }
    } else {
        vio_rt_copy_texels(rt, rt->formats[attachment], 0, m.pData, (size_t)m.RowPitch, w, h, out);   /* RGBA8, or 'raw' texels */
    }
    ID3D11DeviceContext_Unmap(vio_d3d11.context, (ID3D11Resource *)staging, 0);
    ID3D11Texture2D_Release(staging);
    return 0;
}

/* CPU cubemap upload (six RGBA8 faces): a TEXTURECUBE array, full mip chain
 * via GenerateMips when cm->mipmaps is set. Face order +X,-X,+Y,-Y,+Z,-Z. */
static int d3d11_upload_cubemap(void *cm_obj, int width, int height, const void *face_rgba[6])
{
    vio_cubemap_object *cm = (vio_cubemap_object *)cm_obj;
    if (!cm || !vio_d3d11.initialized || width <= 0 || height <= 0) return -1;

    D3D11_TEXTURE2D_DESC tex_desc = {0};
    tex_desc.Width = width;
    tex_desc.Height = height;
    tex_desc.MipLevels = cm->mipmaps ? 0 : 1;   /* 0 => full chain */
    tex_desc.ArraySize = 6;
    tex_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    tex_desc.SampleDesc.Count = 1;
    tex_desc.Usage = D3D11_USAGE_DEFAULT;
    tex_desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | (cm->mipmaps ? D3D11_BIND_RENDER_TARGET : 0);
    tex_desc.MiscFlags = D3D11_RESOURCE_MISC_TEXTURECUBE | (cm->mipmaps ? D3D11_RESOURCE_MISC_GENERATE_MIPS : 0);

    /* Initial data can only be supplied for every subresource; with a mip
     * chain we create empty and UpdateSubresource level 0 of each face. */
    D3D11_SUBRESOURCE_DATA init_data[6];
    for (int i = 0; i < 6; i++) {
        init_data[i].pSysMem = face_rgba[i];
        init_data[i].SysMemPitch = (UINT)width * 4;
        init_data[i].SysMemSlicePitch = 0;
    }
    ID3D11Texture2D *tex = NULL;
    HRESULT hr = ID3D11Device_CreateTexture2D(vio_d3d11.device, &tex_desc, cm->mipmaps ? NULL : init_data, &tex);
    if (FAILED(hr)) {
        php_error_docref(NULL, E_WARNING, "D3D11: Failed to create cubemap texture (0x%08lx)", hr);
        return -1;
    }
    D3D11_TEXTURE2D_DESC actual; ID3D11Texture2D_GetDesc(tex, &actual);
    if (cm->mipmaps) {
        for (int f = 0; f < 6; f++) {
            if (!face_rgba[f]) continue;
            ID3D11DeviceContext_UpdateSubresource(vio_d3d11.context, (ID3D11Resource *)tex,
                (UINT)f * actual.MipLevels, NULL, face_rgba[f], (UINT)width * 4, 0);
        }
    }

    D3D11_SHADER_RESOURCE_VIEW_DESC srv_desc = {0};
    srv_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    srv_desc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBE;
    srv_desc.TextureCube.MostDetailedMip = 0;
    srv_desc.TextureCube.MipLevels = actual.MipLevels;
    ID3D11ShaderResourceView *srv = NULL;
    hr = ID3D11Device_CreateShaderResourceView(vio_d3d11.device, (ID3D11Resource *)tex, &srv_desc, &srv);
    if (FAILED(hr)) {
        php_error_docref(NULL, E_WARNING, "D3D11: Failed to create cubemap SRV (0x%08lx)", hr);
        ID3D11Texture2D_Release(tex);
        return -1;
    }
    if (cm->mipmaps) ID3D11DeviceContext_GenerateMips(vio_d3d11.context, srv);

    cm->d3d11_texture = tex;
    cm->d3d11_srv     = srv;
    cm->d3d11_sampler = d3d11_create_cube_sampler();
    cm->resolution    = width;
    cm->mipmaps       = actual.MipLevels > 1;
    cm->backend_type  = 2;
    return 0;
}

/* ── Shaders ──────────────────────────────────────────────────────── */

/* D3DCompile with the on-disk DXBC cache (GAP-PHASE5 Block 4) — D3D12 twin. */
static HRESULT d3d11_compile_cached(const char *src, const char *entry_tag, const char *profile,
                                    UINT flags, ID3DBlob **out)
{
    uint64_t key = 0;
    int use_cache = vio_shader_cache_dir() != NULL;
    if (use_cache) {
        key = vio_shader_cache_hash(profile, src, strlen(src));
        key = vio_shader_cache_hash_more(key, &flags, sizeof(flags));
        size_t len = 0;
        void *data = vio_shader_cache_load(key, "dxbc", &len);
        if (data) {
            if (SUCCEEDED(D3DCreateBlob(len, out)) && *out) {
                memcpy(ID3D10Blob_GetBufferPointer(*out), data, len);
                free(data);
                return S_OK;
            }
            free(data);
        }
    }
    ID3DBlob *error_blob = NULL;
    HRESULT hr = D3DCompile(src, strlen(src), entry_tag, NULL, NULL, "main", profile, flags, 0, out, &error_blob);
    if (FAILED(hr)) {
        php_error_docref(NULL, E_WARNING, "D3D11: %s compile failed: %s", profile,
                          error_blob ? (char *)ID3D10Blob_GetBufferPointer(error_blob) : "unknown");
        if (error_blob) ID3D10Blob_Release(error_blob);
        return hr;
    }
    if (error_blob) ID3D10Blob_Release(error_blob);
    if (use_cache && *out) {
        vio_shader_cache_store(key, "dxbc", ID3D10Blob_GetBufferPointer(*out), ID3D10Blob_GetBufferSize(*out));
    }
    return S_OK;
}

/* One optional stage (geometry / hull / domain): SPIR-V or GLSL -> HLSL ->
 * DXBC blob. `format` selects the transpile path exactly like the VS / PS
 * code below (HLSL source is passed through for VIO_SHADER_HLSL / MSL). */
static ID3DBlob *d3d11_compile_stage_blob(const void *data, size_t size, int stage, int fixup_depth,
                                          const char *profile, const char *label,
                                          UINT compile_flags, vio_shader_format format,
                                          const char *hlsl_override)
{
    const char *hlsl = NULL;
    char *allocated = NULL;
    if (hlsl_override) {
        /* 'hlsl' => [stage => source] (VIO_FEATURE_HLSL_STAGE_OVERRIDE): compiled
         * as given; `data` is the GLSL stage's SPIR-V, used only to check the
         * cbuffer layout below. */
        hlsl = hlsl_override;
    } else if (format == VIO_SHADER_GLSL || format == VIO_SHADER_GLSL_RAW || format == VIO_SHADER_AUTO) {
        char *err = NULL;
        uint32_t *spirv = NULL;
        size_t spirv_size = 0;
        int free_spirv = 0;
        int is_spirv = (size >= 4 && *(const uint32_t *)data == 0x07230203);
        if (is_spirv) {
            spirv = (uint32_t *)data;
            spirv_size = size;
        } else {
            spirv = vio_compile_glsl_stage_to_spirv((const char *)data, stage, &spirv_size, &err);
            if (!spirv) {
                php_error_docref(NULL, E_WARNING, "D3D11: %s GLSL->SPIR-V failed: %s", label, err ? err : "unknown");
                if (err) free(err);
                return NULL;
            }
            free_spirv = 1;
        }
        allocated = vio_spirv_to_hlsl_ex(spirv, spirv_size, 50, fixup_depth, &err);
        if (free_spirv) free(spirv);
        if (!allocated) {
            php_error_docref(NULL, E_WARNING, "D3D11: %s SPIR-V->HLSL failed: %s", label, err ? err : "unknown");
            if (err) free(err);
            return NULL;
        }
        hlsl = allocated;
    } else {
        hlsl = (const char *)data;
    }

    /* Same compile path as VS / PS, including the on-disk DXBC cache. */
    ID3DBlob *blob = NULL;
    HRESULT hr = d3d11_compile_cached(hlsl, label, profile, compile_flags, &blob);
    if (allocated) free(allocated);
    if (SUCCEEDED(hr) && hlsl_override && size >= 4 && *(const uint32_t *)data == 0x07230203) {
        vio_d3d_check_override_cbuffer(blob, data, size, "D3D11", label);
    }
    return SUCCEEDED(hr) ? blob : NULL;
}

static void *d3d11_compile_shader(vio_shader_desc *desc)
{
    vio_d3d11_shader *shader = calloc(1, sizeof(vio_d3d11_shader));
    if (!shader) return NULL;

    HRESULT hr;
    const char *hlsl_vs = NULL;
    const char *hlsl_ps = NULL;
    char *allocated_vs = NULL;
    char *allocated_ps = NULL;

    if (desc->format == VIO_SHADER_GLSL || desc->format == VIO_SHADER_GLSL_RAW || desc->format == VIO_SHADER_AUTO) {
        /* GLSL/SPIR-V -> HLSL pipeline */
        char *err = NULL;
        uint32_t *vs_spirv = NULL;
        uint32_t *ps_spirv = NULL;
        size_t vs_spirv_size = 0, ps_spirv_size = 0;
        int free_vs_spirv = 0, free_ps_spirv = 0;

        /* Check if data is already SPIR-V (magic number 0x07230203) */
        int vs_is_spirv = (desc->vertex_size >= 4 &&
            *(const uint32_t *)desc->vertex_data == 0x07230203);
        int ps_is_spirv = (desc->fragment_size >= 4 &&
            *(const uint32_t *)desc->fragment_data == 0x07230203);

        if (vs_is_spirv) {
            vs_spirv = (uint32_t *)desc->vertex_data;
            vs_spirv_size = desc->vertex_size;
        } else {
            vs_spirv = vio_compile_glsl_to_spirv(
                (const char *)desc->vertex_data, 0, &vs_spirv_size, &err);
            if (!vs_spirv) {
                php_error_docref(NULL, E_WARNING, "D3D11: VS GLSL->SPIR-V failed: %s", err ? err : "unknown");
                if (err) free(err);
                free(shader);
                return NULL;
            }
            free_vs_spirv = 1;
        }

        if (ps_is_spirv) {
            ps_spirv = (uint32_t *)desc->fragment_data;
            ps_spirv_size = desc->fragment_size;
        } else {
            ps_spirv = vio_compile_glsl_to_spirv(
                (const char *)desc->fragment_data, 1, &ps_spirv_size, &err);
            if (!ps_spirv) {
                php_error_docref(NULL, E_WARNING, "D3D11: PS GLSL->SPIR-V failed: %s", err ? err : "unknown");
                if (err) free(err);
                if (free_vs_spirv) free(vs_spirv);
                free(shader);
                return NULL;
            }
            free_ps_spirv = 1;
        }

        /* SPIR-V -> HLSL (Shader Model 5.0). The GL->D3D depth fixup goes on the
         * LAST stage that writes gl_Position (GS, else DS, else VS). */
        int vs_is_last = !desc->geometry_data && !desc->tess_eval_data;
        allocated_vs = vio_spirv_to_hlsl_ex(vs_spirv, vs_spirv_size, 50, vs_is_last, &err);
        if (free_vs_spirv) free(vs_spirv);
        if (!allocated_vs) {
            php_error_docref(NULL, E_WARNING, "D3D11: VS SPIR-V->HLSL failed: %s", err ? err : "unknown");
            if (err) free(err);
            if (free_ps_spirv) free(ps_spirv);
            free(shader);
            return NULL;
        }

        allocated_ps = vio_spirv_to_hlsl(ps_spirv, ps_spirv_size, 50, &err);
        if (free_ps_spirv) free(ps_spirv);
        if (!allocated_ps) {
            php_error_docref(NULL, E_WARNING, "D3D11: PS SPIR-V->HLSL failed: %s", err ? err : "unknown");
            if (err) free(err);
            free(allocated_vs);
            free(shader);
            return NULL;
        }

        hlsl_vs = allocated_vs;
        hlsl_ps = allocated_ps;
    } else {
        /* Assume HLSL source passed directly */
        hlsl_vs = (const char *)desc->vertex_data;
        hlsl_ps = (const char *)desc->fragment_data;
    }

    /* Compile HLSL -> DXBC */
    /* FXC defaults to OPTIMIZATION_LEVEL1; LEVEL3 is the release codegen the
     * driver-side JIT benefits from (GAP-PLAN 2.8). Debug builds keep the
     * un-optimised, symbol-carrying blob for PIX / RenderDoc. */
    UINT compile_flags = D3DCOMPILE_OPTIMIZATION_LEVEL3;
    if (vio_d3d11.debug_enabled) {
        compile_flags = D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION;
    }

    hr = d3d11_compile_cached(hlsl_vs, "vs_main", "vs_5_0", compile_flags, &shader->vs_blob);
    if (FAILED(hr)) goto fail;

    hr = d3d11_compile_cached(hlsl_ps, "ps_main", "ps_5_0", compile_flags, &shader->ps_blob);
    if (FAILED(hr)) goto fail;

    /* Create shader objects */
    hr = ID3D11Device_CreateVertexShader(vio_d3d11.device,
                                          ID3D10Blob_GetBufferPointer(shader->vs_blob),
                                          ID3D10Blob_GetBufferSize(shader->vs_blob),
                                          NULL, &shader->vs);
    if (FAILED(hr)) goto fail;

    hr = ID3D11Device_CreatePixelShader(vio_d3d11.device,
                                         ID3D10Blob_GetBufferPointer(shader->ps_blob),
                                         ID3D10Blob_GetBufferSize(shader->ps_blob),
                                         NULL, &shader->ps);
    if (FAILED(hr)) goto fail;

    /* GLSL tessellation without an HLSL override: vio translates both stages
     * together (vio_tess_hlsl.c) and keeps their SPIR-V for hull shader
     * variants per patch size (d3d11_create_pipeline). */
    shader->compile_flags = compile_flags;
    int tess_generated = desc->tess_control_data && desc->tess_eval_data &&
        (!desc->tess_control_hlsl || !desc->tess_eval_hlsl) &&
        (desc->format == VIO_SHADER_GLSL || desc->format == VIO_SHADER_GLSL_RAW || desc->format == VIO_SHADER_AUTO);
    if (tess_generated) {
        char *err = NULL;
        shader->tess_tcs = vio_tess_stage_spirv(desc->tess_control_data, desc->tess_control_size, VIO_STAGE_TESS_CONTROL,
                                                &shader->tess_tcs_size, &err);
        if (shader->tess_tcs)
            shader->tess_tes = vio_tess_stage_spirv(desc->tess_eval_data, desc->tess_eval_size, VIO_STAGE_TESS_EVAL,
                                                    &shader->tess_tes_size, &err);
        if (!shader->tess_tes) {
            php_error_docref(NULL, E_WARNING, "D3D11: tessellation GLSL->SPIR-V failed: %s", err ? err : "unknown");
            free(err);
            goto fail;
        }
        shader->hs_input_points = vio_tess_output_vertices(shader->tess_tcs, shader->tess_tcs_size);
    }

    /* Optional stages: geometry (gs_5_0), hull (hs_5_0), domain (ds_5_0). */
    {
        struct { const void *data; size_t size; int stage; const char *profile;
                 const char *label; int fixup; const char *hlsl; } extra[3] = {
            { desc->geometry_data,     desc->geometry_size,     VIO_STAGE_GEOMETRY,     "gs_5_0", "GS", 1, desc->geometry_hlsl },
            { desc->tess_control_data, desc->tess_control_size, VIO_STAGE_TESS_CONTROL, "hs_5_0", "HS", 0, desc->tess_control_hlsl },
            { desc->tess_eval_data,    desc->tess_eval_size,    VIO_STAGE_TESS_EVAL,    "ds_5_0", "DS",
              desc->geometry_data ? 0 : 1, desc->tess_eval_hlsl },
        };
        for (int i = 0; i < 3; i++) {
            if (!extra[i].data) continue;
            ID3DBlob *blob = NULL;
            if (tess_generated && extra[i].stage != VIO_STAGE_GEOMETRY && !extra[i].hlsl) {
                vio_tess_hlsl_desc td = { shader->tess_tcs, shader->tess_tcs_size, shader->tess_tes, shader->tess_tes_size,
                                          0, 50, extra[i].fixup };
                char *err = NULL;
                char *hlsl = vio_tess_to_hlsl(extra[i].stage, &td, &err);
                if (!hlsl) {
                    php_error_docref(NULL, E_WARNING, "D3D11: %s from GLSL: %s", extra[i].label, err ? err : "unknown");
                    free(err);
                    goto fail;
                }
                if (FAILED(d3d11_compile_cached(hlsl, extra[i].label, extra[i].profile, compile_flags, &blob))) blob = NULL;
                free(hlsl);
            } else {
                blob = d3d11_compile_stage_blob(extra[i].data, extra[i].size, extra[i].stage,
                                                extra[i].fixup, extra[i].profile, extra[i].label,
                                                compile_flags, desc->format, extra[i].hlsl);
            }
            if (!blob) goto fail;
            const void *bc = ID3D10Blob_GetBufferPointer(blob);
            SIZE_T bl = ID3D10Blob_GetBufferSize(blob);
            switch (extra[i].stage) {
                case VIO_STAGE_GEOMETRY:
                    hr = ID3D11Device_CreateGeometryShader(vio_d3d11.device, bc, bl, NULL, &shader->gs); break;
                case VIO_STAGE_TESS_CONTROL:
                    hr = ID3D11Device_CreateHullShader(vio_d3d11.device, bc, bl, NULL, &shader->hs); break;
                default:
                    hr = ID3D11Device_CreateDomainShader(vio_d3d11.device, bc, bl, NULL, &shader->ds); break;
            }
            ID3D10Blob_Release(blob);
            if (FAILED(hr)) {
                php_error_docref(NULL, E_WARNING, "D3D11: %s object creation failed (0x%08lx)", extra[i].label, hr);
                goto fail;
            }
        }
    }

    if (allocated_vs) free(allocated_vs);
    if (allocated_ps) free(allocated_ps);
    return shader;

fail:
    if (allocated_vs) free(allocated_vs);
    if (allocated_ps) free(allocated_ps);
    if (shader->vs_blob) ID3D10Blob_Release(shader->vs_blob);
    if (shader->ps_blob) ID3D10Blob_Release(shader->ps_blob);
    if (shader->vs) ID3D11VertexShader_Release(shader->vs);
    if (shader->ps) ID3D11PixelShader_Release(shader->ps);
    if (shader->gs) ID3D11GeometryShader_Release(shader->gs);
    if (shader->hs) ID3D11HullShader_Release(shader->hs);
    if (shader->ds) ID3D11DomainShader_Release(shader->ds);
    free(shader->tess_tcs);
    free(shader->tess_tes);
    free(shader);
    return NULL;
}

static void d3d11_destroy_shader(void *shader_ptr)
{
    vio_d3d11_shader *s = (vio_d3d11_shader *)shader_ptr;
    if (!s) return;

    if (s->vs) ID3D11VertexShader_Release(s->vs);
    if (s->ps) ID3D11PixelShader_Release(s->ps);
    if (s->gs) ID3D11GeometryShader_Release(s->gs);
    if (s->hs) ID3D11HullShader_Release(s->hs);
    if (s->ds) ID3D11DomainShader_Release(s->ds);
    if (s->vs_blob) ID3D10Blob_Release(s->vs_blob);
    if (s->ps_blob) ID3D10Blob_Release(s->ps_blob);
    free(s->tess_tcs);
    free(s->tess_tes);
    free(s);
}

/* Bind the constant block of a geometry / hull / domain stage at that stage's
 * b0. The generic draw path has already UpdateSubresource'd the data into
 * backend_buffer (update_buffer) when it was dirty. */
static void d3d11_bind_stage_constants(int stage, void *backend_buffer,
                                       const void *data, size_t size)
{
    (void)data; (void)size;
    vio_d3d11_buffer *cb = (vio_d3d11_buffer *)backend_buffer;
    if (!cb || !cb->buffer || !vio_d3d11.context) return;
    switch (stage) {
        case VIO_STAGE_GEOMETRY:
            ID3D11DeviceContext_GSSetConstantBuffers(vio_d3d11.context, 0, 1, &cb->buffer); break;
        case VIO_STAGE_TESS_CONTROL:
            ID3D11DeviceContext_HSSetConstantBuffers(vio_d3d11.context, 0, 1, &cb->buffer); break;
        case VIO_STAGE_TESS_EVAL:
            ID3D11DeviceContext_DSSetConstantBuffers(vio_d3d11.context, 0, 1, &cb->buffer); break;
        default: break;
    }
}

/* ── Drawing ──────────────────────────────────────────────────────── */

static void d3d11_begin_frame(void)
{
    /* Waitable swapchain: block until a backbuffer is free (bounded wait). */
    if (vio_d3d11.frame_latency_waitable && !vio_d3d11.latency_wait_skip) {
        WaitForSingleObjectEx(vio_d3d11.frame_latency_waitable, 1000, TRUE);
    }
    vio_d3d11.latency_wait_skip = 0;   /* set by a present that skipped Present */
    /* Reset to backbuffer */
    vio_d3d11.current_rtv = vio_d3d11.rtv;
    vio_d3d11.current_rtvs[0] = vio_d3d11.rtv;
    vio_d3d11.current_rtv_count = 1;
    vio_d3d11.current_dsv = vio_d3d11.dsv;
    vio_d3d11.current_rt_width = vio_d3d11.width;
    vio_d3d11.current_rt_height = vio_d3d11.height;

    /* Set render target and viewport */
    ID3D11DeviceContext_OMSetRenderTargets(vio_d3d11.context, 1,
                                           &vio_d3d11.rtv, vio_d3d11.dsv);

    D3D11_VIEWPORT vp = {0};
    vp.Width = (float)vio_d3d11.width;
    vp.Height = (float)vio_d3d11.height;
    vp.MinDepth = 0.0f;
    vp.MaxDepth = 1.0f;
    ID3D11DeviceContext_RSSetViewports(vio_d3d11.context, 1, &vp);

    vio_d3d11.in_frame = 1;

    /* GPU timestamps: harvest the slot we are about to reuse, then open this
     * frame's disjoint range + begin stamp. The slot's frame is three frames
     * old; wait for it like D3D12 / Vulkan wait on the slot's fence, since
     * without present throttling (headless) a heavy frame is often not done
     * yet and dropping it left vio_gpu_frame_time / vio_gpu_timings stale. */
    if (vio_d3d11.ts_available) {
        int slot = vio_d3d11.ts_slot;
        if (vio_d3d11.ts_pending[slot]) {
            D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj = {0};
            UINT64 b = 0, e = 0;
            while (ID3D11DeviceContext_GetData(vio_d3d11.context, (ID3D11Asynchronous *)vio_d3d11.ts_disjoint[slot], &dj, sizeof(dj), 0) == S_FALSE)
                SwitchToThread();
            if (ID3D11DeviceContext_GetData(vio_d3d11.context, (ID3D11Asynchronous *)vio_d3d11.ts_disjoint[slot], &dj, sizeof(dj), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK
                && ID3D11DeviceContext_GetData(vio_d3d11.context, (ID3D11Asynchronous *)vio_d3d11.ts_begin[slot], &b, sizeof(b), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK
                && ID3D11DeviceContext_GetData(vio_d3d11.context, (ID3D11Asynchronous *)vio_d3d11.ts_end[slot], &e, sizeof(e), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK
                && !dj.Disjoint && dj.Frequency && e > b) {
                vio_d3d11.last_gpu_ms = (double)(e - b) * 1000.0 / (double)dj.Frequency;
                uint64_t ticks[VIO_GPU_TS_PER_FRAME];
                int ok = 1;
                ticks[0] = b; ticks[1] = e;
                for (int m = 0; m < vio_d3d11.ts_marks[slot].count && ok; m++) {
                    UINT64 t = 0;
                    ok = ID3D11DeviceContext_GetData(vio_d3d11.context, (ID3D11Asynchronous *)vio_d3d11.ts_mark[slot][m],
                                                     &t, sizeof(t), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK;
                    ticks[2 + m] = t;
                }
                if (ok) {
                    vio_gpu_mark_resolve(&vio_d3d11.ts_result, &vio_d3d11.ts_marks[slot], ticks, 1000.0 / (double)dj.Frequency);
                    vio_d3d11.ts_result_valid = 1;
                }
            }
            vio_d3d11.ts_pending[slot] = 0;
        }
        vio_d3d11.ts_marks[slot].count = 0;
        ID3D11DeviceContext_Begin(vio_d3d11.context, (ID3D11Asynchronous *)vio_d3d11.ts_disjoint[slot]);
        ID3D11DeviceContext_End(vio_d3d11.context, (ID3D11Asynchronous *)vio_d3d11.ts_begin[slot]);
    }

    /* Apply a vio_clear() issued before vio_begin() (colour + depth). */
    if (vio_d3d11.clear_pending) {
        vio_d3d11.clear_pending = 0;
        float color[4] = {vio_d3d11.clear_r, vio_d3d11.clear_g, vio_d3d11.clear_b, vio_d3d11.clear_a};
        if (vio_d3d11.rtv) ID3D11DeviceContext_ClearRenderTargetView(vio_d3d11.context, vio_d3d11.rtv, color);
        if (vio_d3d11.dsv) ID3D11DeviceContext_ClearDepthStencilView(vio_d3d11.context, vio_d3d11.dsv,
                                                                       D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);
    }
}

/* Mirror the current backbuffer into the GPU-LOCAL readback_mirror texture.
 * Must run at end of frame (before Present) so vio_read_pixels can still reach
 * the rendered content after FLIP_DISCARD invalidates the source.
 *
 * The mirror target is D3D11_USAGE_DEFAULT on purpose — see the readback_mirror
 * comment in vio_d3d11.h. Copying into a STAGING texture here (as this did
 * previously) pushes the entire backbuffer across PCIe every single frame, even
 * when nothing ever reads it: 2.29 ms/frame on a 3840x1080 backbuffer, scaling
 * linearly with resolution. The CPU-visible copy now happens only on demand, in
 * vio_d3d11_resolve_readback(). */
static void d3d11_mirror_backbuffer(void)
{
    if (!vio_d3d11.context || !vio_d3d11.current_rtv) return;

    ID3D11Resource *rtv_res = NULL;
    ID3D11RenderTargetView_GetResource(vio_d3d11.current_rtv, &rtv_res);
    if (!rtv_res) return;

    ID3D11Texture2D *bb_tex = NULL;
    ID3D11Resource_QueryInterface(rtv_res, &IID_ID3D11Texture2D, (void **)&bb_tex);
    ID3D11Resource_Release(rtv_res);
    if (!bb_tex) return;

    D3D11_TEXTURE2D_DESC bb_desc;
    ID3D11Texture2D_GetDesc(bb_tex, &bb_desc);

    /* Lazy-create or resize the mirror to match the current backbuffer. Any stale
     * staging texture is dropped at the same time so the two can never disagree
     * on size (resolve_readback recreates staging on demand). */
    if (!vio_d3d11.readback_mirror ||
        vio_d3d11.readback_w != bb_desc.Width ||
        vio_d3d11.readback_h != bb_desc.Height) {
        if (vio_d3d11.readback_mirror) {
            ID3D11Texture2D_Release(vio_d3d11.readback_mirror);
            vio_d3d11.readback_mirror = NULL;
        }
        if (vio_d3d11.readback_staging) {
            ID3D11Texture2D_Release(vio_d3d11.readback_staging);
            vio_d3d11.readback_staging = NULL;
        }

        D3D11_TEXTURE2D_DESC md = bb_desc;
        md.Usage = D3D11_USAGE_DEFAULT;
        /* Copy-only resource. SHADER_RESOURCE (rather than 0) keeps the debug
         * layer happy on every driver and costs nothing. */
        md.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        md.CPUAccessFlags = 0;
        md.MiscFlags = 0;
        if (FAILED(ID3D11Device_CreateTexture2D(vio_d3d11.device, &md, NULL,
                                                 &vio_d3d11.readback_mirror))) {
            ID3D11Texture2D_Release(bb_tex);
            return;
        }
        vio_d3d11.readback_w = bb_desc.Width;
        vio_d3d11.readback_h = bb_desc.Height;
    }

    /* VRAM -> VRAM. Does not touch the CPU and does not stall. */
    ID3D11DeviceContext_CopyResource(vio_d3d11.context,
                                     (ID3D11Resource *)vio_d3d11.readback_mirror,
                                     (ID3D11Resource *)bb_tex);
    ID3D11Texture2D_Release(bb_tex);
}

int vio_d3d11_resolve_readback(void)
{
    /* Mid-frame (the D3D / Metal / GL contract): the frame so far, not the
     * mirror end_frame left from the previous frame. */
    if (vio_d3d11.context && vio_d3d11.in_frame && !vio_d3d11.current_bound_rt) d3d11_mirror_backbuffer();
    if (!vio_d3d11.context || !vio_d3d11.readback_mirror) return 0;

    D3D11_TEXTURE2D_DESC md;
    ID3D11Texture2D_GetDesc(vio_d3d11.readback_mirror, &md);

    if (!vio_d3d11.readback_staging) {
        D3D11_TEXTURE2D_DESC sd = md;
        sd.Usage = D3D11_USAGE_STAGING;
        sd.BindFlags = 0;
        sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        sd.MiscFlags = 0;
        if (FAILED(ID3D11Device_CreateTexture2D(vio_d3d11.device, &sd, NULL,
                                                 &vio_d3d11.readback_staging))) {
            php_error_docref(NULL, E_WARNING,
                "D3D11: failed to create readback staging texture (%ux%u)",
                md.Width, md.Height);
            return 0;
        }
    }

    /* The only PCIe-crossing copy, and only when someone actually reads. */
    ID3D11DeviceContext_CopyResource(vio_d3d11.context,
                                     (ID3D11Resource *)vio_d3d11.readback_staging,
                                     (ID3D11Resource *)vio_d3d11.readback_mirror);
    return 1;
}

static void d3d11_end_frame(void)
{
    if (vio_d3d11.ts_available && vio_d3d11.in_frame) {
        int slot = vio_d3d11.ts_slot;
        ID3D11DeviceContext_End(vio_d3d11.context, (ID3D11Asynchronous *)vio_d3d11.ts_end[slot]);
        ID3D11DeviceContext_End(vio_d3d11.context, (ID3D11Asynchronous *)vio_d3d11.ts_disjoint[slot]);
        vio_d3d11.ts_pending[slot] = 1;
        vio_d3d11.ts_slot = (slot + 1) % 3;
    }
    vio_d3d11.in_frame = 0;
    /* Mirror the just-rendered backbuffer — before the caller's Present() /
     * swap rotates FLIP_DISCARD buffers. GPU-local; no CPU transfer. A frame
     * that is not presented leaves the last frame's mirror. */
    if (vio_d3d11.frame_present != VIO_PRESENT_NO) d3d11_mirror_backbuffer();
}

/* vio_begin(['present' => …]) (VIO_FEATURE_EXPLICIT_PRESENT). */
static void d3d11_set_frame_present(int mode)
{
    vio_d3d11.frame_present = mode;
}

/* Bind mesh vertex buffer to slot 0 and the identity instance buffer to
 * slot 1. The second slot is required by SPIRV-Cross'ed shaders that declare
 * `layout(location=3..6) vec4 a_instance_colN` — without a buffer at slot 1
 * the D3D11 runtime reads undefined memory and draws go invisible. */
static void d3d11_bind_vertex_slots(ID3D11Buffer *mesh_vb, UINT mesh_stride)
{
    ID3D11Buffer *buffers[2] = { mesh_vb, vio_d3d11.identity_instance_buf };
    UINT strides[2] = { mesh_stride, 64 }; /* identity is one 64-byte mat4 */
    UINT offsets[2] = { 0, 0 };
    UINT slot_count = vio_d3d11.identity_instance_buf ? 2 : 1;
    ID3D11DeviceContext_IASetVertexBuffers(vio_d3d11.context, 0, slot_count,
                                           buffers, strides, offsets);
}

/* Fragment storage buffers (A15): output-merger UAVs u4..u7 (render targets
 * take slots 0..3), re-applied before every draw - a render-target bind
 * resets the output merger. */
static vio_d3d11_buffer *d3d11_fs_storage[VIO_MAX_FRAGMENT_STORAGE];
static int d3d11_fs_storage_any;

static int d3d11_bind_fragment_storage(void *backend_buffer, int binding)
{
    if (binding < 0 || binding >= VIO_MAX_FRAGMENT_STORAGE) return -1;
    vio_d3d11_buffer *buf = (vio_d3d11_buffer *)backend_buffer;
    if (buf && !buf->buffer) return -1;
    if (buf && !buf->fs_uav) {
        D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {0};
        ud.Format = DXGI_FORMAT_R32_TYPELESS;
        ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        ud.Buffer.FirstElement = 0;
        ud.Buffer.NumElements = (UINT)(buf->size / 4);
        ud.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
        if (FAILED(ID3D11Device_CreateUnorderedAccessView(vio_d3d11.device, (ID3D11Resource *)buf->buffer, &ud, &buf->fs_uav))) {
            buf->fs_uav = NULL;
            php_error_docref(NULL, E_WARNING, "D3D11: fragment storage UAV failed (the buffer needs a stride of 4 / raw views)");
            return -1;
        }
    }
    d3d11_fs_storage[binding] = buf;
    d3d11_fs_storage_any = 0;
    for (int i = 0; i < VIO_MAX_FRAGMENT_STORAGE; i++) if (d3d11_fs_storage[i]) d3d11_fs_storage_any = 1;
    if (!d3d11_fs_storage_any && vio_d3d11.context) {
        ID3D11UnorderedAccessView *none[VIO_MAX_FRAGMENT_STORAGE] = { NULL };
        ID3D11DeviceContext_OMSetRenderTargetsAndUnorderedAccessViews(vio_d3d11.context, D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL,
                                                                      NULL, NULL, 4, VIO_MAX_FRAGMENT_STORAGE, none, NULL);
    }
    return 0;
}

static void d3d11_apply_fs_storage(void)
{
    if (!d3d11_fs_storage_any || !vio_d3d11.context) return;
    ID3D11UnorderedAccessView *uavs[VIO_MAX_FRAGMENT_STORAGE];
    for (int i = 0; i < VIO_MAX_FRAGMENT_STORAGE; i++) {
        uavs[i] = d3d11_fs_storage[i] ? d3d11_fs_storage[i]->fs_uav : NULL;
        if (d3d11_fs_storage[i]) d3d11_fs_storage[i]->fs_dirty = 1;
    }
    ID3D11DeviceContext_OMSetRenderTargetsAndUnorderedAccessViews(vio_d3d11.context, D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL,
                                                                  NULL, NULL, 4, VIO_MAX_FRAGMENT_STORAGE, uavs, NULL);
}

static void d3d11_draw(vio_draw_cmd *cmd)
{
    d3d11_apply_fs_storage();
    d3d11_apply_vs_storage();
    if (!cmd) return;
    /* Nothing bound yet: no vertex shader on the context. WARP draws nothing,
     * hardware drivers remove the device (test 173). */
    if (!d3d11_current_pipeline) return;

    vio_d3d11_buffer *vb = (vio_d3d11_buffer *)cmd->vertex_buffer;
    if (vb) {
        UINT stride = cmd->vertex_stride > 0 ? (UINT)cmd->vertex_stride
                    : (d3d11_current_pipeline ? d3d11_current_pipeline->vertex_stride : 0);
        d3d11_bind_vertex_slots(vb->buffer, stride);
    }

    UINT instance_count = (cmd->instance_count > 0 ? cmd->instance_count : 1) * d3d11_current_pipeline->views;
    ID3D11DeviceContext_DrawInstanced(vio_d3d11.context,
                                      cmd->vertex_count,
                                      instance_count,
                                      cmd->first_vertex, 0);
}

static void d3d11_draw_indexed(vio_draw_indexed_cmd *cmd)
{
    d3d11_apply_fs_storage();
    d3d11_apply_vs_storage();
    if (!cmd) return;
    if (!d3d11_current_pipeline) return;   /* see d3d11_draw */

    vio_d3d11_buffer *vb = (vio_d3d11_buffer *)cmd->vertex_buffer;
    vio_d3d11_buffer *ib = (vio_d3d11_buffer *)cmd->index_buffer;

    if (vb) {
        UINT stride = cmd->vertex_stride > 0 ? (UINT)cmd->vertex_stride
                    : (d3d11_current_pipeline ? d3d11_current_pipeline->vertex_stride : 0);
        d3d11_bind_vertex_slots(vb->buffer, stride);
    }

    if (ib) {
        ID3D11DeviceContext_IASetIndexBuffer(vio_d3d11.context, ib->buffer,
                                             cmd->index_bytes == 2 ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT, 0);
    }

    UINT instance_count = (cmd->instance_count > 0 ? cmd->instance_count : 1) * d3d11_current_pipeline->views;
    ID3D11DeviceContext_DrawIndexedInstanced(vio_d3d11.context,
                                             cmd->index_count,
                                             instance_count,
                                             cmd->first_index,
                                             cmd->vertex_offset, 0);
}

/* ── Graphics-stage storage buffers (Path B: readback-free instancing) ──── */

/* SRV for the currently bound vertex-stage storage buffer + its register. It
 * stays until the next bind or shutdown, like on the other backends. Immediate
 * context; single binding at a time is enough for the instance-matrix use case. */
static ID3D11ShaderResourceView *s_vs_storage_srv = NULL;
static int s_vs_storage_slot = -1;

/* Before a draw that reads the buffer: D3D11 takes the SRV off the stage by
 * itself when a compute pass writes the same buffer. */
static void d3d11_apply_vs_storage(void)
{
    if (s_vs_storage_srv) {
        ID3D11DeviceContext_VSSetShaderResources(vio_d3d11.context,
            (UINT)s_vs_storage_slot, 1, &s_vs_storage_srv);
    }
}

/* Off the stage, but still bound as far as later draws are concerned. */
static void d3d11_unbind_vs_storage(void)
{
    if (s_vs_storage_srv) {
        ID3D11ShaderResourceView *nullsrv = NULL;
        ID3D11DeviceContext_VSSetShaderResources(vio_d3d11.context,
            (UINT)s_vs_storage_slot, 1, &nullsrv);
    }
}

static void d3d11_release_vs_storage_srv(void)
{
    if (s_vs_storage_srv) {
        /* Unbind first so the runtime drops its reference to the SRV. */
        ID3D11ShaderResourceView *nullsrv = NULL;
        if (s_vs_storage_slot >= 0) {
            ID3D11DeviceContext_VSSetShaderResources(vio_d3d11.context,
                (UINT)s_vs_storage_slot, 1, &nullsrv);
        }
        ID3D11ShaderResourceView_Release(s_vs_storage_srv);
        s_vs_storage_srv = NULL;
        s_vs_storage_slot = -1;
    }
}

/* Bind a storage buffer to the vertex stage as an SRV at register t{binding}.
 * SPIRV-Cross maps a `layout(std430, binding=N) readonly buffer` in the VS to
 * an HLSL ByteAddressBuffer/StructuredBuffer at register(tN) — a RAW view when
 * the buffer stride is <= 4 (the flat-float compute output), otherwise a
 * structured view. VS and PS t-registers are independent, so this never clashes
 * with pixel-stage material textures. */
static void d3d11_bind_storage_buffer(void *backend_buffer, int binding, int access,
                                      int element_count, int stride)
{
    (void)access;
    if (!vio_d3d11.initialized || !backend_buffer) return;
    vio_d3d11_buffer *buf = (vio_d3d11_buffer *)backend_buffer;
    if (!buf->buffer) return;

    d3d11_release_vs_storage_srv();

    D3D11_SHADER_RESOURCE_VIEW_DESC sd = {0};
    int raw = 1; /* storage buffers are raw on D3D11 */
    if (raw) {
        sd.Format = DXGI_FORMAT_R32_TYPELESS;
        sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
        sd.BufferEx.FirstElement = 0;
        sd.BufferEx.NumElements = (UINT)(buf->size / 4);
        sd.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
    } else {
        sd.Format = DXGI_FORMAT_UNKNOWN;
        sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
        sd.Buffer.FirstElement = 0;
        sd.Buffer.NumElements = (UINT)element_count;
    }

    ID3D11ShaderResourceView *srv = NULL;
    HRESULT hr = ID3D11Device_CreateShaderResourceView(vio_d3d11.device,
        (ID3D11Resource *)buf->buffer, &sd, &srv);
    if (FAILED(hr)) {
        php_error_docref(NULL, E_WARNING, "D3D11: vertex storage SRV create failed (0x%08lx)", hr);
        return;
    }

    /* t16 + binding: vio_shader_reflect.c moves vertex storage buffers out of the
     * texture registers (A28). */
    ID3D11DeviceContext_VSSetShaderResources(vio_d3d11.context, (UINT)(16 + binding), 1, &srv);
    s_vs_storage_srv = srv;
    s_vs_storage_slot = 16 + binding;
}

/* Instanced draw whose per-instance data comes from the bound storage buffer
 * (SV_InstanceID -> gl_InstanceIndex). Binds only the mesh vertex buffer; the
 * from-storage VS declares no location 3..6 instance attributes, so slot 1 is
 * unused (the shared identity buffer bound by d3d11_bind_vertex_slots is
 * harmless). Cbuffer flushing is done by the caller (vio_draw_instanced_from_buffer). */
static void d3d11_draw_instanced_from_storage(void *mesh_obj, int instance_count)
{
    d3d11_apply_fs_storage();
    vio_mesh_object *mesh = (vio_mesh_object *)mesh_obj;
    if (!vio_d3d11.initialized || !mesh || instance_count <= 0) return;
    if (!d3d11_current_pipeline) return;   /* see d3d11_draw */

    vio_d3d11_buffer *vb = (vio_d3d11_buffer *)mesh->backend_vb;
    if (!vb) return;
    d3d11_bind_vertex_slots(vb->buffer, (UINT)mesh->stride);
    d3d11_apply_vs_storage();

    if (mesh->index_count > 0 && mesh->backend_ib) {
        vio_d3d11_buffer *ib = (vio_d3d11_buffer *)mesh->backend_ib;
        ID3D11DeviceContext_IASetIndexBuffer(vio_d3d11.context, ib->buffer,
                                             mesh->index_bytes == 2 ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT, 0);
        ID3D11DeviceContext_DrawIndexedInstanced(vio_d3d11.context,
            (UINT)mesh->index_count, (UINT)instance_count * d3d11_current_pipeline->views, 0, 0, 0);
    } else {
        ID3D11DeviceContext_DrawInstanced(vio_d3d11.context,
            (UINT)mesh->vertex_count, (UINT)instance_count * d3d11_current_pipeline->views, 0, 0);
    }
}

/* Indirect draw (GAP-PHASE5 Block 8): one DrawIndexedInstancedIndirect /
 * DrawInstancedIndirect per record (D3D11 has no multi-draw). */
static void d3d11_draw_indirect(void *mesh_obj, void *args_buffer, int max_draws, size_t offset)
{
    d3d11_apply_fs_storage();
    if (!d3d11_current_pipeline) return;   /* see d3d11_draw */
    vio_mesh_object *mesh = (vio_mesh_object *)mesh_obj;
    vio_d3d11_buffer *args = (vio_d3d11_buffer *)args_buffer;
    if (!vio_d3d11.initialized || !mesh || !args || !args->buffer || max_draws <= 0) return;
    vio_d3d11_buffer *vb = (vio_d3d11_buffer *)mesh->backend_vb;
    if (!vb) return;
    d3d11_bind_vertex_slots(vb->buffer, (UINT)mesh->stride);
    d3d11_apply_vs_storage();
    UINT mv = d3d11_current_pipeline->views;
    if (mv > 1) {
        /* Multiview by instancing: every record's instances x views. The records
         * are read back - a stall, but only on this emulated path. */
        int indexed = mesh->index_count > 0 && mesh->backend_ib;
        UINT stride = indexed ? 20 : 16;
        D3D11_BUFFER_DESC sd = {0};
        sd.ByteWidth = stride * (UINT)max_draws;
        sd.Usage = D3D11_USAGE_STAGING;
        sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ID3D11Buffer *staging = NULL;
        if (FAILED(ID3D11Device_CreateBuffer(vio_d3d11.device, &sd, NULL, &staging)) || !staging) return;
        D3D11_BOX box = { (UINT)offset, 0, 0, (UINT)offset + sd.ByteWidth, 1, 1 };
        ID3D11DeviceContext_CopySubresourceRegion(vio_d3d11.context, (ID3D11Resource *)staging, 0, 0, 0, 0,
                                                  (ID3D11Resource *)args->buffer, 0, &box);
        D3D11_MAPPED_SUBRESOURCE m;
        if (SUCCEEDED(ID3D11DeviceContext_Map(vio_d3d11.context, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &m))) {
            const UINT *rec = (const UINT *)m.pData;
            if (indexed) {
                vio_d3d11_buffer *ib = (vio_d3d11_buffer *)mesh->backend_ib;
                ID3D11DeviceContext_IASetIndexBuffer(vio_d3d11.context, ib->buffer,
                                                     mesh->index_bytes == 2 ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT, 0);
            }
            for (int i = 0; i < max_draws; i++, rec += stride / 4) {
                if (indexed) ID3D11DeviceContext_DrawIndexedInstanced(vio_d3d11.context, rec[0], rec[1] * mv, rec[2], (INT)rec[3], rec[4] * mv);
                else         ID3D11DeviceContext_DrawInstanced(vio_d3d11.context, rec[0], rec[1] * mv, rec[2], rec[3] * mv);
            }
            ID3D11DeviceContext_Unmap(vio_d3d11.context, (ID3D11Resource *)staging, 0);
        }
        ID3D11Buffer_Release(staging);
        return;
    }
    if (mesh->index_count > 0 && mesh->backend_ib) {
        vio_d3d11_buffer *ib = (vio_d3d11_buffer *)mesh->backend_ib;
        ID3D11DeviceContext_IASetIndexBuffer(vio_d3d11.context, ib->buffer,
                                             mesh->index_bytes == 2 ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT, 0);
        for (int i = 0; i < max_draws; i++) {
            ID3D11DeviceContext_DrawIndexedInstancedIndirect(vio_d3d11.context, args->buffer, (UINT)(offset + (size_t)i * 20));
        }
    } else {
        for (int i = 0; i < max_draws; i++) {
            ID3D11DeviceContext_DrawInstancedIndirect(vio_d3d11.context, args->buffer, (UINT)(offset + (size_t)i * 16));
        }
    }
}

static void d3d11_present(void)
{
    if (!vio_d3d11.swapchain) return;

    /* Present only when the backbuffer RTV is the bound color target. Any other
     * value of current_rtv means the frame's draws went somewhere other than
     * the swapchain — an offscreen color target (warm-render / render-to-texture)
     * or a depth-only pass (current_rtv == NULL) — and presenting would flip an
     * undrawn backbuffer to the screen (the visible "pre-warm" flash). vio_d3d11.rtv
     * is non-NULL whenever the swapchain exists, and d3d11_begin_frame re-syncs
     * current_rtv = rtv every frame, so normal frames always present.
     * vio_unbind_render_target restores current_rtv = rtv. Mirrors metal_present /
     * d3d12_present offscreen handling. */
    /* 'present' => true / false (VIO_FEATURE_EXPLICIT_PRESENT) overrides that rule. */
    int presents = vio_d3d11.frame_present == VIO_PRESENT_AUTO ? vio_d3d11.current_rtv == vio_d3d11.rtv
                                                               : vio_d3d11.frame_present == VIO_PRESENT_YES;
    if (!presents) {
        vio_d3d11.latency_wait_skip = 1;   /* the frame-latency object is not signalled */
        return;
    }

    UINT sync_interval = vio_d3d11.vsync ? 1 : 0;

    /* DXGI_PRESENT_ALLOW_TEARING is legal ONLY when all of these hold:
     *   - the swapchain was created with DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING,
     *   - SyncInterval == 0 (with a non-zero interval DXGI fails the Present
     *     with DXGI_ERROR_INVALID_CALL — this is an API violation, not a hint),
     *   - the swapchain is windowed (guaranteed here: NO_ALT_ENTER is set and
     *     this backend never calls SetFullscreenState).
     * The flag is what lets VRR engage and hands the frame to scan-out without
     * waiting for a vblank boundary. It does NOT raise throughput — SyncInterval=0
     * already presents uncapped without it (measured). */
    UINT present_flags = 0;
    if (sync_interval == 0 &&
        (vio_d3d11.swapchain_flags & DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING)) {
        present_flags = DXGI_PRESENT_ALLOW_TEARING;
    }

    HRESULT hr = IDXGISwapChain1_Present(vio_d3d11.swapchain, sync_interval, present_flags);

    /* DXGI_STATUS_OCCLUDED is a success code (window hidden/minimised) — not an
     * error, the frame is simply dropped. Only genuine failures are reported,
     * and only once, so a device-removed loop cannot spam the PHP error log. */
    if (FAILED(hr) && !vio_d3d11.present_failed_once) {
        vio_d3d11.present_failed_once = 1;
        HRESULT removed = vio_d3d11.device
            ? ID3D11Device_GetDeviceRemovedReason(vio_d3d11.device)
            : S_OK;
        php_error_docref(NULL, E_WARNING,
            "D3D11: Present failed (0x%08lx) sync=%u flags=0x%08lx device_removed=0x%08lx",
            hr, sync_interval, (unsigned long)present_flags, removed);
    }
}

static void d3d11_clear(float r, float g, float b, float a)
{
    float color[4] = {r, g, b, a};
    if (!vio_d3d11.in_frame) {
        /* Outside a frame: latch for begin_frame (see clear_pending). */
        vio_d3d11.clear_r = r; vio_d3d11.clear_g = g; vio_d3d11.clear_b = b; vio_d3d11.clear_a = a;
        vio_d3d11.clear_pending = 1;
        return;
    }
    if (vio_d3d11.current_rtv) {
        ID3D11DeviceContext_ClearRenderTargetView(vio_d3d11.context, vio_d3d11.current_rtv, color);
        /* MRT: attachments 1..n share the clear colour. */
        for (int i = 1; i < vio_d3d11.current_rtv_count && i < VIO_MAX_COLOR_ATTACHMENTS; i++) {
            if (vio_d3d11.current_rtvs[i]) {
                ID3D11DeviceContext_ClearRenderTargetView(vio_d3d11.context, vio_d3d11.current_rtvs[i], color);
            }
        }
    }
    if (vio_d3d11.current_dsv) {
        ID3D11DeviceContext_ClearDepthStencilView(vio_d3d11.context, vio_d3d11.current_dsv,
                                                   D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL,
                                                   1.0f, 0);
    }
}

/* ── Compute ──────────────────────────────────────────────────────── */

/* Drain the D3D11 debug-layer info queue to stderr (debug builds only). Mirrors
 * d3d12_drain_info_queue: used during compute bring-up to prove ZERO debug-layer
 * ERROR/WARNING. Clears the queue after reading so each drain is incremental. */
static void d3d11_drain_info_queue(const char *where)
{
    if (!vio_d3d11.debug_enabled || !vio_d3d11.device) return;
    ID3D11InfoQueue *iq = NULL;
    if (FAILED(ID3D11Device_QueryInterface(vio_d3d11.device, &IID_ID3D11InfoQueue, (void **)&iq)) || !iq)
        return;
    UINT64 n = ID3D11InfoQueue_GetNumStoredMessages(iq);
    for (UINT64 i = 0; i < n; i++) {
        SIZE_T len = 0;
        if (FAILED(ID3D11InfoQueue_GetMessage(iq, i, NULL, &len)) || len == 0) continue;
        D3D11_MESSAGE *msg = (D3D11_MESSAGE *)malloc(len);
        if (!msg) continue;
        if (SUCCEEDED(ID3D11InfoQueue_GetMessage(iq, i, msg, &len))) {
            fprintf(stderr, "[D3D11 debug-layer @ %s] sev=%d id=%d: %.*s\n",
                    where, (int)msg->Severity, (int)msg->ID,
                    (int)msg->DescriptionByteLength, msg->pDescription);
            fflush(stderr);
        }
        free(msg);
    }
    ID3D11InfoQueue_ClearStoredMessages(iq);
    ID3D11InfoQueue_Release(iq);
}

/* Compile the GLSL compute source (or accept ready SPIR-V), transpile to HLSL
 * SM5.0 and create an ID3D11ComputeShader. Register mapping is DATA-DRIVEN from
 * SPIR-V reflection exactly like the D3D12 path: spirv-cross maps a GLSL
 * `binding = N` straight to the HLSL register NUMBER N within each register file
 * (UBO -> bN, readonly buffer -> tN, writeonly buffer -> uN). For D3D11 there is
 * no root signature — we bind directly by register slot — so SRV/UAV registers
 * equal their GLSL bindings and only the CBV register must be reflected. */
static void *d3d11_create_compute_pipeline(vio_shader_desc *desc)
{
    if (!vio_d3d11.device) return NULL;

    const char *src = (const char *)desc->fragment_data;
    if (!src && desc->vertex_data) src = (const char *)desc->vertex_data;
    if (!src) {
        php_error_docref(NULL, E_WARNING, "D3D11: compute pipeline missing source");
        return NULL;
    }
    size_t src_size = desc->fragment_size ? desc->fragment_size : desc->vertex_size;

    char *err = NULL;
    uint32_t *spirv = NULL;
    size_t spirv_size = 0;
    int free_spirv = 0;

    int is_spirv = (src_size >= 4 && *(const uint32_t *)src == 0x07230203);
    if (is_spirv) {
        spirv = (uint32_t *)src;
        spirv_size = src_size;
    } else {
        spirv = vio_compile_glsl_compute_to_spirv(src, &spirv_size, &err);
        if (!spirv) {
            php_error_docref(NULL, E_WARNING, "D3D11: CS GLSL->SPIR-V failed: %s", err ? err : "unknown");
            if (err) free(err);
            return NULL;
        }
        free_spirv = 1;
    }

    /* Reflect for the Params UBO register (the only one D3D11 can't derive from
     * the bind slot). SRV/UAV registers == their GLSL bindings == the slots the
     * PHP layer passes to compute_bind_buffer, so no table base is needed. */
    int cbv_register = -1;
    {
        vio_reflect_result refl;
        char *rerr = NULL;
        if (vio_spirv_reflect(spirv, spirv_size, &refl, &rerr) == 0) {
            if (refl.ubo_count > 0) {
                cbv_register = (int)refl.ubos[0].binding;
                for (int i = 1; i < refl.ubo_count; i++) {
                    if ((int)refl.ubos[i].binding < cbv_register)
                        cbv_register = (int)refl.ubos[i].binding;
                }
            }
            vio_reflect_free(&refl);
        } else {
            php_error_docref(NULL, E_WARNING, "D3D11: CS reflection failed (%s); CBV at b0",
                             rerr ? rerr : "unknown");
            if (rerr) free(rerr);
        }
    }

    /* 'hlsl' override: the caller's kernel with the GLSL kernel's reflection */
    char *hlsl = desc->compute_hlsl ? strdup(desc->compute_hlsl) : vio_spirv_to_hlsl(spirv, spirv_size, 50, &err);
    if (free_spirv) free(spirv);
    if (!hlsl) {
        php_error_docref(NULL, E_WARNING, "D3D11: CS SPIR-V->HLSL failed: %s", err ? err : "unknown");
        if (err) free(err);
        return NULL;
    }

    if (getenv("VIO_DUMP_CS_HLSL")) {
        fprintf(stderr, "==== D3D11 compute HLSL (CBV b%d) ====\n%s\n==== end ====\n",
                cbv_register, hlsl);
        fflush(stderr);
    }

    /* FXC defaults to OPTIMIZATION_LEVEL1; LEVEL3 is the release codegen the
     * driver-side JIT benefits from (GAP-PLAN 2.8). Debug builds keep the
     * un-optimised, symbol-carrying blob for PIX / RenderDoc. */
    UINT compile_flags = D3DCOMPILE_OPTIMIZATION_LEVEL3;
    if (vio_d3d11.debug_enabled) {
        compile_flags = D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION;
    }

    vio_d3d11_compute_pipeline *cp = calloc(1, sizeof(vio_d3d11_compute_pipeline));
    if (!cp) { free(hlsl); return NULL; }
    cp->cbv_register = cbv_register;

    HRESULT hr = d3d11_compile_cached(hlsl, "cs_main", "cs_5_0", compile_flags, &cp->cs_blob);
    free(hlsl);
    if (FAILED(hr)) {
        free(cp);
        return NULL;
    }

    hr = ID3D11Device_CreateComputeShader(vio_d3d11.device,
            ID3D10Blob_GetBufferPointer(cp->cs_blob),
            ID3D10Blob_GetBufferSize(cp->cs_blob),
            NULL, &cp->cs);
    if (FAILED(hr)) {
        php_error_docref(NULL, E_WARNING, "D3D11: CreateComputeShader failed (0x%08lx)", hr);
        ID3D10Blob_Release(cp->cs_blob);
        free(cp);
        return NULL;
    }

    return cp;
}

static void d3d11_destroy_compute_pipeline(void *pipeline_ptr)
{
    vio_d3d11_compute_pipeline *cp = (vio_d3d11_compute_pipeline *)pipeline_ptr;
    if (!cp) return;
    /* All vio compute dispatches Flush()+wait via the staging Map (read_buffer),
     * but even an in-flight dispatch is safe: D3D11 defers resource destruction
     * until the GPU no longer references it. */
    if (cp->params_buf) ID3D11Buffer_Release(cp->params_buf);
    if (cp->cs) ID3D11ComputeShader_Release(cp->cs);
    if (cp->cs_blob) ID3D10Blob_Release(cp->cs_blob);
    free(cp);
}

static void d3d11_compute_bind_buffer(void *pipeline_ptr, void *backend_buffer,
                                      int slot, int access, int element_count, int stride)
{
    vio_d3d11_compute_pipeline *cp = (vio_d3d11_compute_pipeline *)pipeline_ptr;
    vio_d3d11_buffer *buf = (vio_d3d11_buffer *)backend_buffer;
    if (!cp || !buf) return;

    vio_d3d11_compute_binding b = {0};
    b.buffer = buf;
    b.slot = slot;
    b.access = access;
    b.element_count = element_count;
    b.stride = stride > 0 ? stride : (buf->stride > 0 ? buf->stride : 4);

    /* One buffer per slot: rebinding a slot replaces its binding (see d3d12). */
    for (int i = 0; i < cp->srv_count; i++) {
        if (cp->srvs[i].slot == slot) { cp->srvs[i] = cp->srvs[--cp->srv_count]; break; }
    }
    for (int i = 0; i < cp->uav_count; i++) {
        if (cp->uavs[i].slot == slot) { cp->uavs[i] = cp->uavs[--cp->uav_count]; break; }
    }

    if (access == 1 /* VIO_COMPUTE_WRITE */) {
        if (cp->uav_count < VIO_D3D11_COMPUTE_MAX_BINDINGS) cp->uavs[cp->uav_count++] = b;
    } else {
        if (cp->srv_count < VIO_D3D11_COMPUTE_MAX_BINDINGS) cp->srvs[cp->srv_count++] = b;
    }
}

static void d3d11_compute_set_uniforms(void *pipeline_ptr, const void *data, int size)
{
    vio_d3d11_compute_pipeline *cp = (vio_d3d11_compute_pipeline *)pipeline_ptr;
    if (!cp || !data || size <= 0) return;

    /* Constant buffers must be a multiple of 16 bytes. A USAGE_DEFAULT CB updated
     * via UpdateSubresource (the whole-buffer write is well-defined for DEFAULT
     * buffers and avoids the MAP_WRITE_DISCARD partial-CB pitfall). */
    UINT aligned = ((UINT)size + 15u) & ~15u;

    if (!cp->params_buf || cp->params_capacity < aligned) {
        if (cp->params_buf) { ID3D11Buffer_Release(cp->params_buf); cp->params_buf = NULL; }
        D3D11_BUFFER_DESC bd = {0};
        bd.ByteWidth = aligned;
        bd.Usage = D3D11_USAGE_DEFAULT;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        bd.CPUAccessFlags = 0;
        HRESULT hr = ID3D11Device_CreateBuffer(vio_d3d11.device, &bd, NULL, &cp->params_buf);
        if (FAILED(hr)) {
            php_error_docref(NULL, E_WARNING, "D3D11: compute params CB create failed (0x%08lx)", hr);
            cp->params_buf = NULL;
            return;
        }
        cp->params_capacity = aligned;
    }

    /* If the staged data is smaller than the aligned CB, pad into a temp so
     * UpdateSubresource (which writes the whole resource with no box) is fed a
     * full-width source — avoids reading past the caller's buffer. */
    if ((UINT)size == aligned) {
        ID3D11DeviceContext_UpdateSubresource(vio_d3d11.context,
            (ID3D11Resource *)cp->params_buf, 0, NULL, data, 0, 0);
    } else {
        unsigned char *tmp = calloc(1, aligned);
        if (!tmp) return;
        memcpy(tmp, data, (size_t)size);
        ID3D11DeviceContext_UpdateSubresource(vio_d3d11.context,
            (ID3D11Resource *)cp->params_buf, 0, NULL, tmp, 0, 0);
        free(tmp);
    }
}

/* Build an SRV for a bound storage buffer (raw BUFFEREX when stride<=4, else a
 * structured BUFFER view). Returns NULL on failure (caller skips the bind). */
static ID3D11ShaderResourceView *d3d11_compute_make_srv(vio_d3d11_compute_binding *b)
{
    if (!b->buffer || !b->buffer->buffer) return NULL;
    D3D11_SHADER_RESOURCE_VIEW_DESC sd = {0};
    int raw = 1; /* storage buffers are raw on D3D11 */
    if (raw) {
        sd.Format = DXGI_FORMAT_R32_TYPELESS;
        sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
        sd.BufferEx.FirstElement = 0;
        sd.BufferEx.NumElements = (UINT)(b->buffer->size / 4);
        sd.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
    } else {
        sd.Format = DXGI_FORMAT_UNKNOWN;
        sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
        sd.Buffer.FirstElement = 0;
        sd.Buffer.NumElements = (UINT)b->element_count;
    }
    ID3D11ShaderResourceView *srv = NULL;
    HRESULT hr = ID3D11Device_CreateShaderResourceView(vio_d3d11.device,
        (ID3D11Resource *)b->buffer->buffer, &sd, &srv);
    if (FAILED(hr)) {
        php_error_docref(NULL, E_WARNING, "D3D11: compute SRV create failed (0x%08lx)", hr);
        return NULL;
    }
    return srv;
}

/* Build a UAV for a bound storage buffer (raw when stride<=4, else structured). */
static ID3D11UnorderedAccessView *d3d11_compute_make_uav(vio_d3d11_compute_binding *b)
{
    if (!b->buffer || !b->buffer->buffer) return NULL;
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {0};
    ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    ud.Buffer.FirstElement = 0;
    int raw = 1; /* storage buffers are raw on D3D11 */
    if (raw) {
        ud.Format = DXGI_FORMAT_R32_TYPELESS;
        ud.Buffer.NumElements = (UINT)(b->buffer->size / 4);
        ud.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
    } else {
        ud.Format = DXGI_FORMAT_UNKNOWN;
        ud.Buffer.NumElements = (UINT)b->element_count;
        ud.Buffer.Flags = 0;
    }
    ID3D11UnorderedAccessView *uav = NULL;
    HRESULT hr = ID3D11Device_CreateUnorderedAccessView(vio_d3d11.device,
        (ID3D11Resource *)b->buffer->buffer, &ud, &uav);
    if (FAILED(hr)) {
        php_error_docref(NULL, E_WARNING, "D3D11: compute UAV create failed (0x%08lx)", hr);
        return NULL;
    }
    return uav;
}

static void d3d11_compute_bind_image(void *pipeline_ptr, void *tex_obj, int slot, int access)
{
    vio_d3d11_compute_pipeline *cp = (vio_d3d11_compute_pipeline *)pipeline_ptr;
    vio_texture_object *t = (vio_texture_object *)tex_obj;
    vio_d3d11_texture *dt = t ? (vio_d3d11_texture *)t->backend_texture : NULL;
    if (!cp || !dt || !dt->uav) return;
    for (int i = 0; i < cp->image_count; i++) {
        if (cp->images[i].slot == slot) { cp->images[i].tex = dt; cp->images[i].access = access; return; }
    }
    if (cp->image_count >= VIO_D3D11_COMPUTE_MAX_BINDINGS) return;
    cp->images[cp->image_count].tex    = dt;
    cp->images[cp->image_count].slot   = slot;
    cp->images[cp->image_count].access = access;
    cp->image_count++;
}

/* The immediate context is in-order: dispatches run asynchronously on the GPU,
 * later draws see their writes, and read_buffer's staging Map blocks. No-op. */
static void d3d11_compute_wait(void)
{
}

static void d3d11_dispatch_compute(vio_compute_cmd *cmd)
{
    if (!cmd) return;
    vio_d3d11_compute_pipeline *cp = (vio_d3d11_compute_pipeline *)cmd->pipeline;
    if (!cp || !cp->cs) {
        php_error_docref(NULL, E_WARNING, "D3D11: dispatch_compute with invalid pipeline");
        return;
    }

    ID3D11DeviceContext *ctx = vio_d3d11.context;

    /* Build SRV / UAV views for every recorded binding. Each is created at
     * dispatch time and released immediately after Dispatch so no view outlives
     * the call (the buffers themselves persist on the PHP-owned wrappers). */
    ID3D11ShaderResourceView  *srvs[VIO_D3D11_COMPUTE_MAX_BINDINGS] = {0};
    UINT                       srv_slots[VIO_D3D11_COMPUTE_MAX_BINDINGS] = {0};
    int                        srv_n = 0;
    ID3D11UnorderedAccessView *uavs[VIO_D3D11_COMPUTE_MAX_BINDINGS] = {0};
    UINT                       uav_slots[VIO_D3D11_COMPUTE_MAX_BINDINGS] = {0};
    int                        uav_n = 0;

    d3d11_unbind_vs_storage();   /* a kernel may write the buffer the vertex stage reads */
    ID3D11DeviceContext_CSSetShader(ctx, cp->cs, NULL, 0);

    if (cp->params_buf && cp->cbv_register >= 0) {
        ID3D11Buffer *cbs[1] = { cp->params_buf };
        ID3D11DeviceContext_CSSetConstantBuffers(ctx, (UINT)cp->cbv_register, 1, cbs);
    }

    for (int i = 0; i < cp->srv_count; i++) {
        ID3D11ShaderResourceView *srv = d3d11_compute_make_srv(&cp->srvs[i]);
        if (!srv) continue;
        srvs[srv_n] = srv;
        srv_slots[srv_n] = (UINT)cp->srvs[i].slot;
        ID3D11DeviceContext_CSSetShaderResources(ctx, (UINT)cp->srvs[i].slot, 1, &srv);
        srv_n++;
    }

    for (int i = 0; i < cp->uav_count; i++) {
        ID3D11UnorderedAccessView *uav = d3d11_compute_make_uav(&cp->uavs[i]);
        if (!uav) continue;
        uavs[uav_n] = uav;
        uav_slots[uav_n] = (UINT)cp->uavs[i].slot;
        ID3D11DeviceContext_CSSetUnorderedAccessViews(ctx, (UINT)cp->uavs[i].slot, 1, &uav, NULL);
        uav_n++;
    }

    /* Storage images: spirv-cross emits every GLSL image as RWTexture2D/3D at
     * u{binding}, so read-only and write-only images both go through the UAV
     * slot. The texture's own UAV is borrowed (not released below). */
    UINT image_slots[VIO_D3D11_COMPUTE_MAX_BINDINGS] = {0};
    int  image_n = 0;
    for (int i = 0; i < cp->image_count; i++) {
        vio_d3d11_texture *dt = cp->images[i].tex;
        if (!dt || !dt->uav) continue;
        /* A texture still bound as PS SRV cannot become a UAV — clear the PS slots. */
        ID3D11ShaderResourceView *null_ps[8] = {NULL};
        ID3D11DeviceContext_PSSetShaderResources(ctx, 0, 8, null_ps);
        ID3D11DeviceContext_CSSetUnorderedAccessViews(ctx, (UINT)cp->images[i].slot, 1, &dt->uav, NULL);
        image_slots[image_n++] = (UINT)cp->images[i].slot;
    }

    UINT gx = cmd->group_count_x > 0 ? (UINT)cmd->group_count_x : 1;
    UINT gy = cmd->group_count_y > 0 ? (UINT)cmd->group_count_y : 1;
    UINT gz = cmd->group_count_z > 0 ? (UINT)cmd->group_count_z : 1;
    ID3D11DeviceContext_Dispatch(ctx, gx, gy, gz);

    /* Copy each UAV output into its staging buffer for later readback. The copy
     * is ordered after Dispatch on the immediate context, so no explicit barrier
     * is required (D3D11 inserts the dependency); read_buffer Maps with the
     * implicit flush. */
    for (int i = 0; i < cp->uav_count; i++) {
        vio_d3d11_buffer *buf = cp->uavs[i].buffer;
        if (!buf || !buf->buffer) continue;
        if (!buf->readback_staging || buf->readback_size < buf->size) {
            if (buf->readback_staging) { ID3D11Buffer_Release(buf->readback_staging); buf->readback_staging = NULL; }
            D3D11_BUFFER_DESC sd = {0};
            sd.ByteWidth = (UINT)buf->size;
            sd.Usage = D3D11_USAGE_STAGING;
            sd.BindFlags = 0;
            sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            sd.MiscFlags = 0;
            HRESULT shr = ID3D11Device_CreateBuffer(vio_d3d11.device, &sd, NULL, &buf->readback_staging);
            if (FAILED(shr)) {
                php_error_docref(NULL, E_WARNING, "D3D11: compute staging buffer create failed (0x%08lx)", shr);
                buf->readback_staging = NULL;
                continue;
            }
            buf->readback_size = buf->size;
        }
        ID3D11DeviceContext_CopyResource(ctx,
            (ID3D11Resource *)buf->readback_staging, (ID3D11Resource *)buf->buffer);
    }

    /* UNBIND UAVs and SRVs so they are not left bound to the CS stage — D3D11
     * raises hazard warnings if a resource is later bound elsewhere (or rebound)
     * while still attached as a UAV/SRV. Unbind each slot we touched. */
    ID3D11UnorderedAccessView *null_uav = NULL;
    for (int i = 0; i < uav_n; i++) {
        ID3D11DeviceContext_CSSetUnorderedAccessViews(ctx, uav_slots[i], 1, &null_uav, NULL);
        ID3D11UnorderedAccessView_Release(uavs[i]);
    }
    for (int i = 0; i < image_n; i++) {
        ID3D11DeviceContext_CSSetUnorderedAccessViews(ctx, image_slots[i], 1, &null_uav, NULL);
    }
    ID3D11ShaderResourceView *null_srv = NULL;
    for (int i = 0; i < srv_n; i++) {
        ID3D11DeviceContext_CSSetShaderResources(ctx, srv_slots[i], 1, &null_srv);
        ID3D11ShaderResourceView_Release(srvs[i]);
    }
    ID3D11DeviceContext_CSSetShader(ctx, NULL, NULL, 0);

    d3d11_drain_info_queue("dispatch_compute");
}

/* GPU->CPU readback. The output buffer's bytes were copied into its STAGING
 * buffer by dispatch_compute; Map(READ) flushes+waits, then memcpy out. Returns
 * bytes written. */
static size_t d3d11_read_buffer(void *backend_buffer, void *out, size_t size)
{
    vio_d3d11_buffer *buf = (vio_d3d11_buffer *)backend_buffer;
    if (!buf || !out || size == 0) return 0;
    if (buf->fs_dirty && buf->buffer) {
        /* Written by draws (A15): leave the output merger (the next draw binds
         * it again) and copy into the staging buffer, ordered after the draws. */
        buf->fs_dirty = 0;
        ID3D11UnorderedAccessView *none[VIO_MAX_FRAGMENT_STORAGE] = { NULL };
        ID3D11DeviceContext_OMSetRenderTargetsAndUnorderedAccessViews(vio_d3d11.context, D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL,
                                                                      NULL, NULL, 4, VIO_MAX_FRAGMENT_STORAGE, none, NULL);
        if (!buf->readback_staging || buf->readback_size < buf->size) {
            if (buf->readback_staging) { ID3D11Buffer_Release(buf->readback_staging); buf->readback_staging = NULL; }
            D3D11_BUFFER_DESC sd = {0};
            sd.ByteWidth = (UINT)buf->size;
            sd.Usage = D3D11_USAGE_STAGING;
            sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            if (FAILED(ID3D11Device_CreateBuffer(vio_d3d11.device, &sd, NULL, &buf->readback_staging))) buf->readback_staging = NULL;
            else buf->readback_size = buf->size;
        }
        if (buf->readback_staging)
            ID3D11DeviceContext_CopyResource(vio_d3d11.context, (ID3D11Resource *)buf->readback_staging, (ID3D11Resource *)buf->buffer);
    }
    if (!buf->readback_staging) {
        php_error_docref(NULL, E_WARNING,
            "D3D11: read_buffer before any compute dispatch produced a staging copy");
        return 0;
    }

    D3D11_MAPPED_SUBRESOURCE mapped = {0};
    HRESULT hr = ID3D11DeviceContext_Map(vio_d3d11.context,
        (ID3D11Resource *)buf->readback_staging, 0, D3D11_MAP_READ, 0, &mapped);
    if (FAILED(hr) || !mapped.pData) {
        php_error_docref(NULL, E_WARNING, "D3D11: read_buffer map failed (0x%08lx)", hr);
        return 0;
    }
    size_t n = size < buf->readback_size ? size : buf->readback_size;
    memcpy(out, mapped.pData, n);
    ID3D11DeviceContext_Unmap(vio_d3d11.context, (ID3D11Resource *)buf->readback_staging, 0);
    return n;
}

/* ── Feature Query ────────────────────────────────────────────────── */

static void d3d11_swapchain_info(vio_swapchain_info *out)
{
    if (!out) return;
    out->buffer_count  = vio_d3d11.swapchain ? 2 : 0;
    out->frame_latency = vio_d3d11.frame_latency;
    out->waitable      = vio_d3d11.frame_latency_waitable != NULL;
    out->hdr_output    = vio_d3d11.hdr_output;
    out->format        = vio_d3d11.swapchain_format == DXGI_FORMAT_R10G10B10A2_UNORM ? VIO_FORMAT_RGB10A2 : VIO_FORMAT_RGBA8;
    out->shader_model  = 5;
    out->shader_model_version = 50;
}

static int d3d11_supports_feature(vio_feature feature);

/* vio_adapters (A6): feature level 11_0 on the adapter carries vio's D3D11
 * feature set; a throwaway device answers it and the memory architecture. */
static int d3d11_probe_adapter(IDXGIAdapter1 *adapter, vio_adapter_info *a)
{
    static const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 };
    ID3D11Device *dev = NULL;
    HRESULT hr = D3D11CreateDevice((IDXGIAdapter *)adapter, D3D_DRIVER_TYPE_UNKNOWN, NULL, 0, levels, 2,
                                   D3D11_SDK_VERSION, &dev, NULL, NULL);
    if (hr == E_INVALIDARG)   /* runtimes without 11_1 */
        hr = D3D11CreateDevice((IDXGIAdapter *)adapter, D3D_DRIVER_TYPE_UNKNOWN, NULL, 0, levels + 1, 1,
                               D3D11_SDK_VERSION, &dev, NULL, NULL);
    if (FAILED(hr) || !dev) return -1;
    static const int base[] = { VIO_FEATURE_COMPUTE, VIO_FEATURE_3D_PIPELINE, VIO_FEATURE_GEOMETRY, VIO_FEATURE_TESSELLATION,
                                VIO_FEATURE_MULTI_VIEWPORT, VIO_FEATURE_INDIRECT_DRAW, VIO_FEATURE_TEXTURE_COMPRESSION_BC };
    memset(&a->features, 0, sizeof(a->features));
    for (size_t i = 0; i < sizeof(base) / sizeof(base[0]); i++) vio_featset_add(&a->features, base[i]);
    if (!a->device_type) {
        D3D11_FEATURE_DATA_D3D11_OPTIONS2 o2 = {0};
        if (SUCCEEDED(ID3D11Device_CheckFeatureSupport(dev, D3D11_FEATURE_D3D11_OPTIONS2, &o2, sizeof(o2))))
            a->device_type = o2.UnifiedMemoryArchitecture ? "integrated" : "discrete";
    }
    ID3D11Device_Release(dev);
    return 0;
}

static int d3d11_enumerate_adapters(vio_adapter_info *out, int max)
{
    return vio_dxgi_enumerate_adapters(out, max, d3d11_probe_adapter);
}

/* vio_backend_info (A4): feature level, adapter identity, optional features.
 * FXC compiles Shader Model 5.0 on every feature level vio creates (11_0+). */
static int d3d11_describe(vio_backend_description *out)
{
    static char fl_name[16];
    if (!vio_d3d11.initialized || !vio_d3d11.device || !out) return -1;
    int flv = (int)vio_d3d11.feature_level;
    snprintf(fl_name, sizeof(fl_name), "fl_%d_%d", (flv >> 12) & 0xF, (flv >> 8) & 0xF);
    out->api = "Direct3D 11";
    out->device = vio_d3d11.gpu_name;
    out->shading_language = "HLSL";
    out->shading_language_version = 50;
    out->shading_language_max = 50;
    out->family_count = 0;
    out->families[out->family_count++] = fl_name;
    out->families[out->family_count++] = "dxbc";
    out->cap_count = 0;
    vio_describe_feature_caps(out, d3d11_supports_feature);
    out->vendor_id = vio_d3d11.vendor_id;
    out->driver = vio_d3d11.driver;
    out->vram_bytes = vio_d3d11.vram_bytes;
    if (vio_d3d11.software_adapter) out->device_type = "software";
    else {
        D3D11_FEATURE_DATA_D3D11_OPTIONS2 o2 = {0};
        out->device_type = SUCCEEDED(ID3D11Device_CheckFeatureSupport(vio_d3d11.device, D3D11_FEATURE_D3D11_OPTIONS2, &o2, sizeof(o2)))
            ? (o2.UnifiedMemoryArchitecture ? "integrated" : "discrete") : NULL;
    }
    return 0;
}

static void d3d11_gpu_info(const char **name, uint64_t *vram_bytes)
{
    if (!vio_d3d11.initialized) return;
    *name = vio_d3d11.gpu_name;
    *vram_bytes = vio_d3d11.vram_bytes;
}

UINT vio_d3d11_multiview_instances(void)
{
    return d3d11_current_pipeline ? d3d11_current_pipeline->views : 1;
}

static int d3d11_multiview_via_instancing(void)
{
    return 1;   /* D3D11 has no view instancing */
}

static int d3d11_supports_feature(vio_feature feature);

static const char *d3d11_feature_emulation(vio_feature f)
{
    if (f == VIO_FEATURE_MULTIVIEW && d3d11_supports_feature(VIO_FEATURE_MULTIVIEW))
        return "instancing, one instance per view, SV_RenderTargetArrayIndex from the vertex stage";
    return NULL;
}

static double d3d11_gpu_frame_time(void)
{
    return vio_d3d11.initialized && vio_d3d11.ts_available ? vio_d3d11.last_gpu_ms : -1.0;
}

static int d3d11_gpu_mark(const char *name)
{
    if (!vio_d3d11.initialized || !vio_d3d11.ts_available || !vio_d3d11.in_frame) return 0;
    int slot = vio_d3d11.ts_slot;
    vio_gpu_mark_names *n = &vio_d3d11.ts_marks[slot];
    if (n->count >= VIO_GPU_MARKS_MAX) return 0;
    ID3D11Query **q = &vio_d3d11.ts_mark[slot][n->count];
    if (!*q) {
        D3D11_QUERY_DESC tq = {0}; tq.Query = D3D11_QUERY_TIMESTAMP;
        if (FAILED(ID3D11Device_CreateQuery(vio_d3d11.device, &tq, q))) { *q = NULL; return 0; }
    }
    vio_gpu_mark_push(n, name);
    ID3D11DeviceContext_End(vio_d3d11.context, (ID3D11Asynchronous *)*q);
    return 1;
}

static const vio_gpu_mark_result *d3d11_gpu_marks(void)
{
    return vio_d3d11.initialized && vio_d3d11.ts_available && vio_d3d11.ts_result_valid ? &vio_d3d11.ts_result : NULL;
}

/* Second half of the optional-stage probe: SPIRV-Cross may emit HLSL for a
 * geometry / hull / domain stage that FXC then rejects (an undeclared `gl_in`
 * in the GS body was the first case seen), so the flag is only 1 when the
 * canonical stage also compiles for the profile this backend uses. Cached
 * per stage for the process. */
static int d3d11_stage_supported(int stage, const char *profile)
{
    static int cache[VIO_PROBE_COUNT] = { -1, -1, -1, -1, -1, -1 };
    if (stage < 0 || stage >= VIO_PROBE_COUNT) return 0;
    if (cache[stage] >= 0) return cache[stage];
    int ok = 0;
    if (vio_hlsl_stage_supported(stage)) {
        char *hlsl = vio_hlsl_probe_hlsl(stage, 50);
        if (hlsl) {
            ID3DBlob *blob = NULL, *errs = NULL;
            HRESULT hr = D3DCompile(hlsl, strlen(hlsl), "probe", NULL, NULL, "main", profile,
                                    D3DCOMPILE_OPTIMIZATION_LEVEL0, 0, &blob, &errs);
            ok = SUCCEEDED(hr) ? 1 : 0;
            if (!ok && getenv("VIO_DEBUG_STAGE_PROBE")) {
                fprintf(stderr, "[vio] D3D11 stage probe %d (%s): FXC rejected the SPIRV-Cross HLSL: %s\n",
                        stage, profile, errs ? (const char *)ID3D10Blob_GetBufferPointer(errs) : "unknown");
            }
            if (blob) ID3D10Blob_Release(blob);
            if (errs) ID3D10Blob_Release(errs);
            free(hlsl);
        }
    }
    cache[stage] = ok;
    return ok;
}

static int d3d11_supports_feature(vio_feature feature)
{
    switch (feature) {
        case VIO_FEATURE_COMPUTE:      return 1; /* compute pipeline + dispatch + readback wired */
        /* vio_shader 'geometry' / 'tess_control' + 'tess_eval': SPIR-V -> HLSL
         * gs/hs/ds_5_0 via SPIRV-Cross, bound per pipeline. The device is
         * created at feature level 11_0+, which guarantees both stages on the
         * GPU side; the flag additionally requires a SPIRV-Cross that can emit
         * the stage (older Vulkan-SDK builds cannot - vio_hlsl_stage_supported). */
        case VIO_FEATURE_TESSELLATION:
            return vio_d3d11.feature_level >= D3D_FEATURE_LEVEL_11_0
                && d3d11_stage_supported(VIO_STAGE_TESS_CONTROL, "hs_5_0")
                && d3d11_stage_supported(VIO_STAGE_TESS_EVAL, "ds_5_0");
        case VIO_FEATURE_GEOMETRY:     return d3d11_stage_supported(VIO_STAGE_GEOMETRY, "gs_5_0");
        case VIO_FEATURE_HLSL_STAGE_OVERRIDE: return 1;   /* 'hlsl' => [stage => source] for GS / HS / DS */
        case VIO_FEATURE_GEOMETRY_INSTANCING: return d3d11_stage_supported(VIO_PROBE_GS_INSTANCED, "gs_5_0");   /* [instance(N)] */
        case VIO_FEATURE_RAYTRACING:   return 0; /* No DXR in D3D11 */
        /* Views by instancing, the layer from the vertex stage (OPEN-ITEMS-PLAN A10). */
        case VIO_FEATURE_MULTIVIEW:    return d3d11_supports_feature(VIO_FEATURE_VERTEX_LAYER);
        case VIO_FEATURE_3D_PIPELINE:  return 1;
        case VIO_FEATURE_READ_PIXELS:  return 1;
        case VIO_FEATURE_INSTANCED_DRAW: return 1;
        case VIO_FEATURE_RENDER_TARGET:       return 1;
        case VIO_FEATURE_RENDER_TARGET_HDR:   return 1;
        case VIO_FEATURE_RENDER_TARGET_DEPTH: return 1;
        case VIO_FEATURE_RENDER_TARGET_DEPTH_SAMPLE: return 1; /* R24G8 depth with an SRV on every single-sample target */
        case VIO_FEATURE_RENDER_TARGET_MSAA:  return 1; /* multisampled colour + ResolveSubresource on unbind (GAP-PLAN Phase 3) */
        case VIO_FEATURE_STENCIL:             return 1; /* D24S8 everywhere + depth-stencil state (GAP-PHASE5 Block 1) */
        case VIO_FEATURE_GPU_TIMESTAMP:       return vio_d3d11.ts_available; /* TIMESTAMP + DISJOINT query ring */
        case VIO_FEATURE_FRAME_LATENCY:       return 1; /* FRAME_LATENCY_WAITABLE_OBJECT swapchain */
        case VIO_FEATURE_HDR_OUTPUT:          return 1; /* RGB10A2 + SetColorSpace1(ST 2084) */
        case VIO_FEATURE_INDIRECT_DRAW:       return 1; /* Draw(Indexed)InstancedIndirect, args buffer with DRAWINDIRECT_ARGS */
        case VIO_FEATURE_TEXTURE_ARRAY:       return 1; /* Texture2D ArraySize > 1 + TEXTURE2DARRAY SRV */
        case VIO_FEATURE_TEXTURE_COMPRESSION_BC: return 1; /* BC1-BC7 are mandatory from feature level 10 */
        case VIO_FEATURE_TEXTURE_SRGB:        return 1; /* DXGI *_UNORM_SRGB textures + GenerateMips */
        case VIO_FEATURE_DEPTH_MIPMAPS: return 1;   /* d3d11_generate_depth_mips (A26) */
        case VIO_FEATURE_RENDER_TARGET_CUBE:  return 1; /* 6-slice TEXTURECUBE + per-(face,mip) RTVs (GAP-PLAN Phase 2) */
        case VIO_FEATURE_RENDER_TARGET_LAYERED: return 1; /* Texture2D arrays: RTV / DSV per layer, array / cube SRVs */
        /* An all-slice RTV / DSV is always possible; the flag says a stage can
         * also pick the slice (SV_RenderTargetArrayIndex from the GS). */
        case VIO_FEATURE_LAYERED_RENDER: return d3d11_stage_supported(VIO_STAGE_GEOMETRY, "gs_5_0") ||
                                                d3d11_supports_feature(VIO_FEATURE_VERTEX_LAYER);
        case VIO_FEATURE_MULTI_VIEWPORT: return 1;   /* RSSetViewports(n), every feature level */
        case VIO_FEATURE_VERTEX_LAYER: {
            /* SV_RenderTargetArrayIndex from the vertex shader is a D3D11.3 cap. */
            if (!vio_d3d11.device) return 0;
            D3D11_FEATURE_DATA_D3D11_OPTIONS3 o3 = {0};
            return SUCCEEDED(ID3D11Device_CheckFeatureSupport(vio_d3d11.device, D3D11_FEATURE_D3D11_OPTIONS3, &o3, sizeof(o3)))
                && o3.VPAndRTArrayIndexFromAnyShaderFeedingRasterizer;
        }
        case VIO_FEATURE_MIPMAP_GEN:          return 1; /* ID3D11DeviceContext::GenerateMips */
        case VIO_FEATURE_CUBEMAP:      return 1;
        case VIO_FEATURE_DEPTH_BIAS:   return 1; /* rasterizer state */
        case VIO_FEATURE_SCISSOR:      return 1;
        case VIO_FEATURE_TEXTURE_SWIZZLE: return 0; /* needs CPU expansion */
        case VIO_FEATURE_NATIVE_2D_BATCH: return 1; /* vio_2d_d3d11_* */
        case VIO_FEATURE_TEXTURE_3D:   return 1; /* ID3D11Texture3D */
        case VIO_FEATURE_VERTEX_STORAGE: return 1; /* SM5 reads SRV/StructuredBuffer in the VS */
        case VIO_FEATURE_FRAGMENT_STORAGE: return 1; /* output-merger UAVs u4..u7 (feature level 11) */
        case VIO_FEATURE_SAMPLER_FEEDBACK_GLSL: return 1;
        case VIO_FEATURE_STORAGE_IMAGE:  return 1; /* RWTexture2D/3D UAV on storage textures */
        case VIO_FEATURE_MRT:            return 1; /* OMSetRenderTargets with up to 4 RTVs */
        default:                       return 0;
    }
}

/* ── State binding ────────────────────────────────────────────────── */

static void d3d11_set_uniform(const char *name, const void *data, int count, int type)
{
    /* Size in bytes based on type */
    size_t data_size;
    switch (type) {
        case VIO_UNIFORM_INT:   data_size = sizeof(int) * count; break;
        case VIO_UNIFORM_FLOAT: data_size = sizeof(float) * count; break;
        case VIO_UNIFORM_VEC2:  data_size = sizeof(float) * 2 * count; break;
        case VIO_UNIFORM_VEC3:  data_size = sizeof(float) * 3 * count; break;
        case VIO_UNIFORM_VEC4:  data_size = sizeof(float) * 4 * count; break;
        case VIO_UNIFORM_MAT3:  data_size = sizeof(float) * 9 * count; break;
        case VIO_UNIFORM_MAT4:  data_size = sizeof(float) * 16 * count; break;
        default: return;
    }

    UINT aligned_size = (UINT)((data_size + 15) & ~15); /* 16-byte align */

    /* Use cached dynamic constant buffer at slot 0 to avoid per-call CreateBuffer */
    vio_d3d11_cb_cache_entry *entry = &vio_d3d11.cb_cache[0];

    if (!entry->buffer || entry->capacity < aligned_size) {
        /* Need a bigger buffer — release old one and create new */
        if (entry->buffer) {
            ID3D11Buffer_Release(entry->buffer);
            entry->buffer = NULL;
        }

        D3D11_BUFFER_DESC cb_desc = {0};
        cb_desc.ByteWidth = aligned_size;
        cb_desc.Usage = D3D11_USAGE_DYNAMIC;
        cb_desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        cb_desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

        HRESULT hr = ID3D11Device_CreateBuffer(vio_d3d11.device, &cb_desc, NULL, &entry->buffer);
        if (FAILED(hr)) return;

        entry->capacity = aligned_size;
    }

    /* Update via Map/Unmap (WRITE_DISCARD) */
    D3D11_MAPPED_SUBRESOURCE mapped = {0};
    HRESULT hr = ID3D11DeviceContext_Map(vio_d3d11.context,
                                          (ID3D11Resource *)entry->buffer,
                                          0, D3D11_MAP_WRITE_DISCARD, 0, &mapped);
    if (FAILED(hr)) return;

    memcpy(mapped.pData, data, data_size);
    ID3D11DeviceContext_Unmap(vio_d3d11.context,
                              (ID3D11Resource *)entry->buffer, 0);

    ID3D11DeviceContext_VSSetConstantBuffers(vio_d3d11.context, 0, 1, &entry->buffer);
    ID3D11DeviceContext_PSSetConstantBuffers(vio_d3d11.context, 0, 1, &entry->buffer);
}

static void d3d11_bind_texture(void *texture, int slot)
{
    if (!texture) return;
    vio_d3d11_texture *tex = (vio_d3d11_texture *)texture;

    if (tex->srv) {
        ID3D11DeviceContext_PSSetShaderResources(vio_d3d11.context, (UINT)slot, 1, &tex->srv);
    }
    /* Bind regular sampler by default.
     * Comparison sampler is bound via d3d11_bind_texture_cmp (for sampler2DShadow). */
    if (tex->sampler) {
        ID3D11DeviceContext_PSSetSamplers(vio_d3d11.context, (UINT)slot, 1, &tex->sampler);
    }
    /* Mirror the binding into the optional stages of the bound pipeline so a
     * domain shader can read a displacement map (same register as the
     * fragment-stage map resolves the unit to). */
    vio_d3d11_pipeline *p = d3d11_current_pipeline;
    if (tex->srv) {
        /* Vertex textures (A28): the plan gives every stage the same register. */
        ID3D11DeviceContext_VSSetShaderResources(vio_d3d11.context, (UINT)slot, 1, &tex->srv);
        if (tex->sampler) ID3D11DeviceContext_VSSetSamplers(vio_d3d11.context, (UINT)slot, 1, &tex->sampler);
    }
    if (p && tex->srv) {
        if (p->gs) {
            ID3D11DeviceContext_GSSetShaderResources(vio_d3d11.context, (UINT)slot, 1, &tex->srv);
            if (tex->sampler) ID3D11DeviceContext_GSSetSamplers(vio_d3d11.context, (UINT)slot, 1, &tex->sampler);
        }
        if (p->hs) {
            ID3D11DeviceContext_HSSetShaderResources(vio_d3d11.context, (UINT)slot, 1, &tex->srv);
            if (tex->sampler) ID3D11DeviceContext_HSSetSamplers(vio_d3d11.context, (UINT)slot, 1, &tex->sampler);
        }
        if (p->ds) {
            ID3D11DeviceContext_DSSetShaderResources(vio_d3d11.context, (UINT)slot, 1, &tex->srv);
            if (tex->sampler) ID3D11DeviceContext_DSSetSamplers(vio_d3d11.context, (UINT)slot, 1, &tex->sampler);
        }
    }
}

/* Block until the GPU has finished all submitted work (analogue of glFinish).
 * D3D11 is immediate-mode with an implicit command queue; Flush submits,
 * and an event query pins execution until the GPU drains. */
static void d3d11_gpu_flush(void)
{
    if (!vio_d3d11.context || !vio_d3d11.device) return;

    D3D11_QUERY_DESC qd = {0};
    qd.Query = D3D11_QUERY_EVENT;
    ID3D11Query *query = NULL;
    if (FAILED(ID3D11Device_CreateQuery(vio_d3d11.device, &qd, &query)) || !query) {
        ID3D11DeviceContext_Flush(vio_d3d11.context);
        return;
    }

    ID3D11DeviceContext_End(vio_d3d11.context, (ID3D11Asynchronous *)query);
    ID3D11DeviceContext_Flush(vio_d3d11.context);

    BOOL done = FALSE;
    while (ID3D11DeviceContext_GetData(vio_d3d11.context, (ID3D11Asynchronous *)query,
                                       &done, sizeof(done), 0) != S_OK) {
        /* Typical drain is microseconds, but a long compute dispatch or a
         * readback can take milliseconds — yield the core instead of spinning
         * it at 100 % (GAP-PLAN 4.5). */
        SwitchToThread();
    }
    ID3D11Query_Release(query);
}

static void d3d11_set_viewport(int x, int y, int width, int height)
{
    D3D11_VIEWPORT vp = {0};
    vp.TopLeftX = (float)x;
    vp.TopLeftY = (float)y;
    vp.Width = (float)width;
    vp.Height = (float)height;
    vp.MinDepth = 0.0f;
    vp.MaxDepth = 1.0f;
    ID3D11DeviceContext_RSSetViewports(vio_d3d11.context, 1, &vp);
}

/* RSSetViewports with several entries; SV_ViewportArrayIndex picks one. The
 * 3D rasterizer state does not scissor (only the 2D batch does). */
static int d3d11_set_viewports(const int *rects, int count)
{
    D3D11_VIEWPORT vps[VIO_MAX_VIEWPORTS];
    if (!vio_d3d11.context || count < 1 || count > VIO_MAX_VIEWPORTS) return -1;
    for (int i = 0; i < count; i++) {
        vps[i].TopLeftX = (float)rects[i * 4];
        vps[i].TopLeftY = (float)rects[i * 4 + 1];
        vps[i].Width    = (float)rects[i * 4 + 2];
        vps[i].Height   = (float)rects[i * 4 + 3];
        vps[i].MinDepth = 0.0f;
        vps[i].MaxDepth = 1.0f;
    }
    ID3D11DeviceContext_RSSetViewports(vio_d3d11.context, (UINT)count, vps);
    return 0;
}

/* ── Recorded draw sequences (BUNDLE-PLAN phase 4) ─────────────────── */

/* A bundle is a command list recorded on a deferred context. While one is
 * recorded, vio_d3d11.context IS the deferred context: the common draw path
 * (pipeline binds, the Map(WRITE_DISCARD) of the shader cbuffers, texture
 * flushes, draws) records into it unchanged, and the command list keeps the
 * discarded constant-buffer contents. A command list inherits no state, so the
 * recording starts with the open target, viewports, scissors and pipeline;
 * those belong to its signature. ExecuteCommandList restores the immediate
 * context afterwards, so the state from before the bundle stays bound. */
typedef struct _vio_d3d11_bundle {
    ID3D11CommandList      *list;
    ID3D11RenderTargetView *rtvs[VIO_MAX_COLOR_ATTACHMENTS];   /* signature; the list holds the references */
    UINT                    rtv_count;
    ID3D11DepthStencilView *dsv;
    D3D11_VIEWPORT          vp[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
    UINT                    vp_count;
    D3D11_RECT              sc[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
    UINT                    sc_count;
    struct _vio_d3d11_bundle *prev, *next;   /* live bundles, swept at shutdown */
} vio_d3d11_bundle;

static ID3D11DeviceContext *d3d11_deferred;      /* created on first recording */
static ID3D11DeviceContext *d3d11_rec_immediate; /* the immediate context while recording */
static vio_d3d11_bundle    *d3d11_rec;
static vio_d3d11_bundle    *d3d11_bundles;
static struct { vio_d3d11_pipeline *pipe, *il_owner; ID3D11InputLayout *il; } d3d11_rec_saved;

/* The immediate context's target, viewports and scissors (read before a
 * recording swaps the context). */
static void d3d11_bundle_signature(vio_d3d11_bundle *s)
{
    ID3D11DeviceContext *c = d3d11_rec ? d3d11_rec_immediate : vio_d3d11.context;
    memset(s->rtvs, 0, sizeof(s->rtvs));
    s->rtv_count = vio_d3d11.current_rtv_count < 0 ? 0 : (UINT)vio_d3d11.current_rtv_count;
    if (s->rtv_count > VIO_MAX_COLOR_ATTACHMENTS) s->rtv_count = VIO_MAX_COLOR_ATTACHMENTS;
    for (UINT i = 0; i < s->rtv_count; i++) s->rtvs[i] = vio_d3d11.current_rtvs[i];
    if (s->rtv_count == 0 && vio_d3d11.current_rtv) { s->rtvs[0] = vio_d3d11.current_rtv; s->rtv_count = 1; }
    s->dsv = vio_d3d11.current_dsv;
    s->vp_count = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
    ID3D11DeviceContext_RSGetViewports(c, &s->vp_count, s->vp);
    s->sc_count = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
    ID3D11DeviceContext_RSGetScissorRects(c, &s->sc_count, s->sc);
}

static int d3d11_bundle_matches(const vio_d3d11_bundle *b, const vio_d3d11_bundle *now)
{
    return b->rtv_count == now->rtv_count && b->dsv == now->dsv
        && memcmp(b->rtvs, now->rtvs, sizeof(b->rtvs)) == 0
        && b->vp_count == now->vp_count && memcmp(b->vp, now->vp, sizeof(D3D11_VIEWPORT) * b->vp_count) == 0
        && b->sc_count == now->sc_count && memcmp(b->sc, now->sc, sizeof(D3D11_RECT) * b->sc_count) == 0;
}

static void d3d11_bundle_release(vio_d3d11_bundle *b)
{
    if (b->list) { ID3D11CommandList_Release(b->list); b->list = NULL; }
    if (b->prev) b->prev->next = b->next; else if (d3d11_bundles == b) d3d11_bundles = b->next;
    if (b->next) b->next->prev = b->prev;
    b->prev = b->next = NULL;
}

/* Leave a recording: the immediate context and the caches that describe it
 * come back; the deferred context is reset. */
static void d3d11_bundle_stop(ID3D11CommandList **out)
{
    vio_d3d11.context        = d3d11_rec_immediate;
    d3d11_current_pipeline   = d3d11_rec_saved.pipe;
    d3d11_current_il         = d3d11_rec_saved.il;
    d3d11_current_il_owner   = d3d11_rec_saved.il_owner;
    d3d11_rec = NULL;
    d3d11_rec_immediate = NULL;
    ID3D11CommandList *list = NULL;
    HRESULT hr = ID3D11DeviceContext_FinishCommandList(d3d11_deferred, FALSE, &list);
    if (out && SUCCEEDED(hr)) *out = list;
    else if (list) ID3D11CommandList_Release(list);
}

static void *d3d11_begin_bundle(void)
{
    if (!vio_d3d11.initialized || !vio_d3d11.device || !vio_d3d11.context || !vio_d3d11.in_frame || d3d11_rec) return NULL;
    if (!d3d11_deferred && FAILED(ID3D11Device_CreateDeferredContext(vio_d3d11.device, 0, &d3d11_deferred))) {
        d3d11_deferred = NULL;
        return NULL;
    }
    vio_d3d11_bundle *b = (vio_d3d11_bundle *)calloc(1, sizeof(vio_d3d11_bundle));
    if (!b) return NULL;
    d3d11_bundle_signature(b);
    b->next = d3d11_bundles;
    if (d3d11_bundles) d3d11_bundles->prev = b;
    d3d11_bundles = b;

    ID3D11DeviceContext *dc = d3d11_deferred;
    ID3D11DeviceContext_OMSetRenderTargets(dc, b->rtv_count, b->rtv_count ? b->rtvs : NULL, b->dsv);
    if (b->vp_count) ID3D11DeviceContext_RSSetViewports(dc, b->vp_count, b->vp);
    if (b->sc_count) ID3D11DeviceContext_RSSetScissorRects(dc, b->sc_count, b->sc);
    d3d11_rec_saved.pipe     = d3d11_current_pipeline;
    d3d11_rec_saved.il       = d3d11_current_il;
    d3d11_rec_saved.il_owner = d3d11_current_il_owner;
    d3d11_rec_immediate = vio_d3d11.context;
    vio_d3d11.context   = dc;
    d3d11_rec = b;
    /* the pipeline bound now, for records without their own */
    d3d11_current_il = NULL;
    d3d11_current_il_owner = NULL;
    if (d3d11_current_pipeline) d3d11_bind_pipeline(d3d11_current_pipeline);
    return b;
}

static int d3d11_end_bundle(void *bundle)
{
    vio_d3d11_bundle *b = (vio_d3d11_bundle *)bundle;
    if (!b || d3d11_rec != b) return -1;
    d3d11_bundle_stop(&b->list);
    return b->list ? 0 : -1;
}

static int d3d11_draw_bundle(void *bundle)
{
    vio_d3d11_bundle *b = (vio_d3d11_bundle *)bundle;
    if (!b || !b->list || d3d11_rec || !vio_d3d11.in_frame || !vio_d3d11.context) return -1;
    vio_d3d11_bundle now;
    d3d11_bundle_signature(&now);
    if (!d3d11_bundle_matches(b, &now)) return -1;   /* another target: recorded again */
    ID3D11DeviceContext_ExecuteCommandList(vio_d3d11.context, b->list, TRUE);
    return 0;
}

static void d3d11_destroy_bundle(void *bundle)
{
    vio_d3d11_bundle *b = (vio_d3d11_bundle *)bundle;
    if (!b) return;
    if (d3d11_rec == b) d3d11_bundle_stop(NULL);
    d3d11_bundle_release(b);
    free(b);
}

/* Device shutdown: no command list outlives the device (the PHP objects free
 * the structs later). */
static void d3d11_bundles_sweep(void)
{
    if (d3d11_rec) d3d11_bundle_stop(NULL);
    while (d3d11_bundles) d3d11_bundle_release(d3d11_bundles);
    if (d3d11_deferred) { ID3D11DeviceContext_Release(d3d11_deferred); d3d11_deferred = NULL; }
}

static const char *d3d11_bundle_method(void) { return "deferred_context"; }

/* ── GPU video encoding interop (VIDEO-ENCODE-PLAN phase 2) ──────── */

static void *d3d11_encode_device(int *api)
{
    if (!vio_d3d11.initialized || !vio_d3d11.device) return NULL;
    *api = VIO_ENCODE_API_D3D11;
    return vio_d3d11.device;
}

/* The frame vio_read_pixels would return - the GPU-local mirror end_frame
 * keeps (mid-frame: the frame so far) - into the encoder's pool texture. */
static int d3d11_encode_copy_frame(void *dst_texture, int slice, int width, int height)
{
    ID3D11Texture2D *dst = (ID3D11Texture2D *)dst_texture;
    if (!dst || !vio_d3d11.context || d3d11_rec) return -1;
    if (vio_d3d11.in_frame && !vio_d3d11.current_bound_rt) d3d11_mirror_backbuffer();
    if (!vio_d3d11.readback_mirror) return -1;
    D3D11_TEXTURE2D_DESC sd, dd;
    ID3D11Texture2D_GetDesc(vio_d3d11.readback_mirror, &sd);
    ID3D11Texture2D_GetDesc(dst, &dd);
    if (slice < 0 || (UINT)slice >= dd.ArraySize
        || (int)sd.Width < width || (int)sd.Height < height || (int)dd.Width < width || (int)dd.Height < height) return -1;
    if (sd.Format == dd.Format) {
        D3D11_BOX box = { 0, 0, 0, (UINT)width, (UINT)height, 1 };
        ID3D11DeviceContext_CopySubresourceRegion(vio_d3d11.context, (ID3D11Resource *)dst, (UINT)slice * dd.MipLevels, 0, 0, 0,
                                                  (ID3D11Resource *)vio_d3d11.readback_mirror, 0, &box);
        return 0;
    }
    /* Another format (the encoder's BGRA pool): a texel copy into a render
     * target view of the slice - the output merger converts. */
    if (!(dd.BindFlags & D3D11_BIND_RENDER_TARGET) || d3d11_dmip_init() != 0 || !vio_d3d11.dmip_copy_ps) return -1;
    D3D11_RENDER_TARGET_VIEW_DESC rv = {0};
    rv.Format = dd.Format;
    if (dd.ArraySize > 1) {
        rv.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
        rv.Texture2DArray.FirstArraySlice = (UINT)slice;
        rv.Texture2DArray.ArraySize = 1;
    } else {
        rv.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
    }
    ID3D11RenderTargetView *rtv = NULL;
    ID3D11ShaderResourceView *srv = NULL, *null_srv = NULL;
    if (FAILED(ID3D11Device_CreateRenderTargetView(vio_d3d11.device, (ID3D11Resource *)dst, &rv, &rtv))
        || FAILED(ID3D11Device_CreateShaderResourceView(vio_d3d11.device, (ID3D11Resource *)vio_d3d11.readback_mirror, NULL, &srv))) {
        if (rtv) ID3D11RenderTargetView_Release(rtv);
        return -1;
    }
    ID3D11DeviceContext *c = vio_d3d11.context;
    d3d11_saved_state saved;
    d3d11_state_save(&saved);
    D3D11_VIEWPORT vp = { 0.0f, 0.0f, (float)width, (float)height, 0.0f, 1.0f };
    ID3D11DeviceContext_VSSetShader(c, vio_d3d11.dmip_vs, NULL, 0);
    ID3D11DeviceContext_PSSetShader(c, vio_d3d11.dmip_copy_ps, NULL, 0);
    ID3D11DeviceContext_GSSetShader(c, NULL, NULL, 0);
    ID3D11DeviceContext_HSSetShader(c, NULL, NULL, 0);
    ID3D11DeviceContext_DSSetShader(c, NULL, NULL, 0);
    ID3D11DeviceContext_IASetInputLayout(c, NULL);
    ID3D11DeviceContext_IASetPrimitiveTopology(c, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11DeviceContext_OMSetDepthStencilState(c, NULL, 0);
    ID3D11DeviceContext_OMSetBlendState(c, NULL, NULL, 0xFFFFFFFF);
    ID3D11DeviceContext_RSSetState(c, vio_d3d11.dmip_rs);
    ID3D11DeviceContext_OMSetRenderTargets(c, 1, &rtv, NULL);
    ID3D11DeviceContext_PSSetShaderResources(c, 0, 1, &srv);
    ID3D11DeviceContext_RSSetViewports(c, 1, &vp);
    ID3D11DeviceContext_Draw(c, 3, 0);
    ID3D11DeviceContext_PSSetShaderResources(c, 0, 1, &null_srv);
    d3d11_state_restore(&saved);
    ID3D11RenderTargetView_Release(rtv);
    ID3D11ShaderResourceView_Release(srv);
    return 0;
}

/* ── Setup context (called from vio_create after window creation) ── */

int vio_d3d11_setup_context(void *platform_window, vio_config *cfg)
{
    vio_d3d11.platform_window = platform_window;

    /* Create surface (swapchain + render targets) */
    void *surface = d3d11_create_surface(cfg);
    if (!surface) {
        return -1;
    }

    return 0;
}

/* ── Backend registration ─────────────────────────────────────────── */

/* A constant buffer holds 4096 vec4 registers. */
static int d3d11_uniform_block_limit(void)
{
    return D3D11_REQ_CONSTANT_BUFFER_ELEMENT_COUNT * 16;
}

/* SAMPLER-LIMITS-PLAN: D3D11's binding model, 128 SRVs / 16 samplers per stage. */
static void d3d11_texture_limits(int *textures, int *samplers)
{
    *textures = D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT;
    *samplers = D3D11_COMMONSHADER_SAMPLER_SLOT_COUNT;
}

/* A sampler*Shadow at `slot`: the texture's comparison sampler (SAMPLER-LIMITS-PLAN). */
static void d3d11_bind_compare_sampler(void *texture, int slot)
{
    vio_d3d11_texture *t = (vio_d3d11_texture *)texture;
    if (!t || !t->sampler_cmp || slot < 0 || slot >= D3D11_COMMONSHADER_SAMPLER_SLOT_COUNT) return;
    ID3D11DeviceContext_PSSetSamplers(vio_d3d11.context, (UINT)slot, 1, &t->sampler_cmp);
}

/* ── Object destructors (Zend free_object handlers) ───────────────────
 * Without these slots a freed VioTexture / VioBuffer / VioShader leaves its
 * COM objects behind - and with them the device of a destroyed context. */

#include "../../vio_buffer.h"
#include "../../vio_shader.h"

static void d3d11_destroy_texture_obj(void *tex_obj_ptr)
{
    vio_texture_object *tex_obj = (vio_texture_object *)tex_obj_ptr;
    /* A wrapper a render target or cache lends out stays with its owner. */
    if (tex_obj->backend_texture && !tex_obj->borrowed) {
        d3d11_destroy_texture(tex_obj->backend_texture);
    }
    tex_obj->backend_texture = NULL;
}

static void d3d11_destroy_buffer_obj(void *buf_obj)
{
    vio_buffer_object *bo = (vio_buffer_object *)buf_obj;
    if (!bo->backend_buffer) return;
    /* The context that bound it to the fragment stage may be gone already: the
     * backend's slots outlive it and must not keep the pointer. */
    d3d11_fs_storage_any = 0;
    for (int i = 0; i < VIO_MAX_FRAGMENT_STORAGE; i++) {
        if (d3d11_fs_storage[i] == (vio_d3d11_buffer *)bo->backend_buffer) d3d11_fs_storage[i] = NULL;
        if (d3d11_fs_storage[i]) d3d11_fs_storage_any = 1;
    }
    d3d11_destroy_buffer(bo->backend_buffer);
    bo->backend_buffer = NULL;
}

static void d3d11_destroy_shader_obj(void *shader_obj)
{
    vio_shader_object *so = (vio_shader_object *)shader_obj;
    /* The constant buffers vio_shader created for this shader go with it. */
    if (so->cbuffer_backend) d3d11_destroy_buffer(so->cbuffer_backend);
    if (so->frag_cbuffer_backend) d3d11_destroy_buffer(so->frag_cbuffer_backend);
    so->cbuffer_backend = NULL;
    so->frag_cbuffer_backend = NULL;
    for (int i = 0; i < VIO_EXTRA_STAGE_COUNT; i++) {
        if (so->stage_cb[i] && so->stage_cb[i]->backend) {
            d3d11_destroy_buffer(so->stage_cb[i]->backend);
            so->stage_cb[i]->backend = NULL;
        }
    }
    if (so->backend_shader) d3d11_destroy_shader(so->backend_shader);
    so->backend_shader = NULL;
}

static const vio_backend d3d11_backend = {
    .name              = "d3d11",
    .api_version       = VIO_BACKEND_API_VERSION,
    .init              = d3d11_init,
    .shutdown          = d3d11_shutdown,
    .create_surface    = d3d11_create_surface,
    .destroy_surface   = d3d11_destroy_surface,
    .resize            = d3d11_resize,
    .create_pipeline   = d3d11_create_pipeline,
    .destroy_pipeline  = d3d11_destroy_pipeline,
    .bind_pipeline     = d3d11_bind_pipeline,
    .create_buffer     = d3d11_create_buffer,
    .update_buffer     = d3d11_update_buffer,
    .destroy_buffer    = d3d11_destroy_buffer,
    .destroy_buffer_obj  = d3d11_destroy_buffer_obj,
    .create_texture    = d3d11_create_texture,
    .create_texture_3d = d3d11_create_texture_3d,
    .destroy_texture   = d3d11_destroy_texture,
    .destroy_texture_obj = d3d11_destroy_texture_obj,
    .compile_shader    = d3d11_compile_shader,
    .destroy_shader    = d3d11_destroy_shader,
    .destroy_shader_obj  = d3d11_destroy_shader_obj,
    .begin_frame       = d3d11_begin_frame,
    .end_frame         = d3d11_end_frame,
    .draw              = d3d11_draw,
    .draw_indexed      = d3d11_draw_indexed,
    .present           = d3d11_present,
    .clear             = d3d11_clear,
    .set_uniform       = d3d11_set_uniform,
    .bind_texture      = d3d11_bind_texture,
    .set_viewport      = d3d11_set_viewport,
    .set_viewports     = d3d11_set_viewports,
    .gpu_flush         = d3d11_gpu_flush,
    .dispatch_compute  = d3d11_dispatch_compute,
    .create_compute_pipeline  = d3d11_create_compute_pipeline,
    .destroy_compute_pipeline = d3d11_destroy_compute_pipeline,
    .compute_bind_buffer      = d3d11_compute_bind_buffer,
    .compute_bind_image       = d3d11_compute_bind_image,
    .compute_wait             = d3d11_compute_wait,
    .compute_set_uniforms     = d3d11_compute_set_uniforms,
    .read_buffer              = d3d11_read_buffer,
    .bind_storage_buffer          = d3d11_bind_storage_buffer,
    .bind_fragment_storage        = d3d11_bind_fragment_storage,
    .draw_instanced_from_storage  = d3d11_draw_instanced_from_storage,
    .supports_feature  = d3d11_supports_feature,
    .feature_emulation = d3d11_feature_emulation,
    .multiview_via_instancing = d3d11_multiview_via_instancing,
    .apply_mesh_layout = d3d11_apply_mesh_layout,
    .gpu_frame_time    = d3d11_gpu_frame_time,
    .gpu_mark          = d3d11_gpu_mark,
    .gpu_marks         = d3d11_gpu_marks,
    .swapchain_info    = d3d11_swapchain_info,
    .draw_indirect     = d3d11_draw_indirect,
    .destroy_cubemap   = d3d11_destroy_cubemap,
    .destroy_font_atlas = d3d11_destroy_font_atlas,
    .update_font_atlas  = d3d11_update_font_atlas,
    .destroy_render_target = d3d11_destroy_render_target,
    .update_texture    = d3d11_update_texture,
    /* Render-target lifecycle (GAP-PLAN Phase 2 — previously inline in php_vio.c). */
    .create_render_target    = d3d11_create_render_target,
    .bind_render_target      = d3d11_bind_render_target,
    .unbind_render_target    = d3d11_unbind_render_target,
    .bind_render_target_face = d3d11_bind_render_target_face,
    .render_target_cubemap   = d3d11_render_target_cubemap,
    .read_render_target      = d3d11_read_render_target,
    .generate_mipmaps        = d3d11_generate_mipmaps,
    .upload_cubemap          = d3d11_upload_cubemap,
    .bind_stage_constants    = d3d11_bind_stage_constants,
    .gpu_info                = d3d11_gpu_info,
    .describe                = d3d11_describe,
    .enumerate_adapters      = d3d11_enumerate_adapters,
    .begin_bundle            = d3d11_begin_bundle,
    .end_bundle              = d3d11_end_bundle,
    .draw_bundle             = d3d11_draw_bundle,
    .destroy_bundle          = d3d11_destroy_bundle,
    .bundle_method           = d3d11_bundle_method,
    .encode_device           = d3d11_encode_device,
    .encode_copy_frame       = d3d11_encode_copy_frame,
    .rt_origin_top     = 1,
    .clip_z_remap      = 1,
    .bind_compare_sampler = d3d11_bind_compare_sampler,
    .texture_limits    = d3d11_texture_limits,
    .uniform_block_limit = d3d11_uniform_block_limit,
    .set_frame_present = d3d11_set_frame_present,
    .create_swapchain  = d3d11_create_swapchain,
    .set_swapchain     = d3d11_set_swapchain,
    .destroy_swapchain = d3d11_destroy_swapchain,
    .persistent_instance_buffers = 1,
    .release_mesh_buffers = 1,
};

void vio_backend_d3d11_register(void)
{
    vio_register_backend(&d3d11_backend);
}

#endif /* HAVE_D3D11 */
