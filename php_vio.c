/*
 * php-vio - PHP Video Input Output
 * Extension entry point
 */

#include "php_vio.h"
#include "zend_exceptions.h"   /* zend_clear_exception: clang rejects the implicit declaration */

#if defined(ZTS) && defined(COMPILE_DL_VIO)
ZEND_TSRMLS_CACHE_DEFINE()
#endif

#include "php_vio_arginfo.h"
#include "src/vio_context.h"
#include "src/vio_backend_registry.h"
#include "src/vio_resource.h"
#include "src/vio_window.h"
#include "src/vio_a11y.h"
#include "src/vio_webview.h"
#include "src/vio_input.h"
#include "src/vio_backend_null.h"
#include "src/vio_mesh.h"
#include "src/vio_opacity_micromap.h"
#include "src/vio_shader.h"
#include "src/vio_pipeline.h"
#include "src/vio_texture.h"
#include "src/vio_buffer.h"
#include "src/vio_compute_pipeline.h"
#include "src/vio_acceleration_structure.h"
#include "src/vio_bundle.h"
#include "src/vio_instance_buffer.h"
#include "src/vio_uniform_set.h"
#include "src/vio_rt_pipeline.h"
#include "src/vio_work_graph.h"
#include "src/vio_font_face.h"
#include "src/vio_2d.h"
#include "src/vio_font.h"
#include "src/vio_text_shape.h"
#include "src/vio_shader_compiler.h"
#include "src/vio_shader_reflect.h"
#include "src/vio_audio.h"
#include "src/vio_audio_codec.h"
#include <opus.h>
#include "src/vio_render_target.h"
#include "src/vio_shader_cache.h"
#include "src/vio_texfmt.h"
#include "src/vio_ktx2.h"
#include "src/vio_cubemap.h"
#include "src/vio_recorder.h"
#include "src/vio_stream.h"
#include "src/vio_thermal.h"
#include "src/upscale/vio_upscaler.h"
#include "include/vio_constants.h"
#include "include/vio_plugin.h"
#include "src/vio_image.h"
#include "vendor/stb/stb_image_write.h"
#ifndef PHP_WIN32
#include <pthread.h>
#else
#include <windows.h>
#include <process.h>
#endif

/* Platform headers for vio_query_total_ram_bytes() (vio_gpu_info). */
#if defined(__APPLE__)
#include <sys/sysctl.h>
#elif defined(__linux__)
#include <unistd.h>
#endif

#include <string.h>
#include <stdlib.h>
#include "ext/json/php_json.h"
#include "zend_smart_str.h"
#ifdef _WIN32
#include <windows.h>
#endif

#ifdef HAVE_OPENGL
/* vio's own GLAD by path: a static build (static-php-cli) puts other
 * extensions' include dirs - ext/glfw ships an older GLAD - ahead of ours. */
#include "vendor/glad/include/glad/glad.h"
#include "src/backends/opengl/vio_opengl.h"
int vio_opengl_setup_context(void);
#endif

#ifdef HAVE_VULKAN
#include "src/backends/vulkan/vio_vulkan.h"
#endif
#ifdef HAVE_METAL
#include "src/backends/metal/vio_metal.h"
#include "src/backends/ios/vio_ios.h"
#endif
#if defined(HAVE_D3D11) || defined(HAVE_D3D12)
#ifndef COBJMACROS
#define COBJMACROS
#endif
#endif
#ifdef HAVE_D3D11
#include "src/backends/d3d11/vio_d3d11.h"
#endif
#ifdef HAVE_D3D12
#include "src/backends/d3d12/vio_d3d12.h"
#endif
#if defined(HAVE_D3D11) || defined(HAVE_D3D12)
#include "src/backends/vio_d3d_common.h"
#endif

ZEND_DECLARE_MODULE_GLOBALS(vio)

/* ── INI entries ──────────────────────────────────────────────────── */

PHP_INI_BEGIN()
    STD_PHP_INI_ENTRY("vio.default_backend", "auto", PHP_INI_ALL, OnUpdateString, default_backend, zend_vio_globals, vio_globals)
    STD_PHP_INI_BOOLEAN("vio.debug", "0", PHP_INI_ALL, OnUpdateBool, debug, zend_vio_globals, vio_globals)
    STD_PHP_INI_BOOLEAN("vio.vsync", "1", PHP_INI_ALL, OnUpdateBool, vsync, zend_vio_globals, vio_globals)
    /* Where amd_fidelityfx_dx12.dll / amd_fidelityfx_vk.dll live (a directory or
     * the file itself); when set, the only place searched (vio_upscaler_*). */
    PHP_INI_ENTRY("vio.ffx_path", "", PHP_INI_ALL, NULL)
    /* desktop file id (Linux launcher progress, notification app name), e.g. "org.example.Editor" */
    PHP_INI_ENTRY("vio.app_id", "", PHP_INI_ALL, NULL)
    /* DLSS (TEMPORAL-S4) is a plugin (include/vio_upscale_plugin.h): where
     * vio_dlss.dll / libvio_dlss.so lives (a directory or the file; when set, the
     * only place searched - read on first use, a loaded plugin stays). The other
     * three are the plugin's, read through the host table: where its runtime
     * lives, and how it identifies the application to the driver (a GUID-like
     * project id - "" = the plugin's own - and an engine version). */
    PHP_INI_ENTRY("vio.dlss_plugin_path", "", PHP_INI_ALL, NULL)
    PHP_INI_ENTRY("vio.dlss_path", "", PHP_INI_ALL, NULL)
    PHP_INI_ENTRY("vio.dlss_project_id", "", PHP_INI_ALL, NULL)
    PHP_INI_ENTRY("vio.dlss_engine_version", PHP_VIO_VERSION, PHP_INI_ALL, NULL)
PHP_INI_END()

/* ── PHP function implementations ─────────────────────────────────── */

/* ── Backend scoring for 'auto' (OPEN-ITEMS-PLAN A7) ────────────────── */

/* 1 = 'prefer' / 'require' / 'benchmark' given (scored 'auto'), 0 = plain 'auto', -1 = bad option (warned). */
static int vio_select_options(HashTable *opts, int *prefer, vio_feature_set *require, int *benchmark)
{
    zval *v;
    int scored = 0;
    *prefer = VIO_PREFER_PERFORMANCE;
    memset(require, 0, sizeof(*require));
    *benchmark = 0;
    if (!opts) return 0;
    /* A8: calibration run among the top candidates (implies the ranking). */
    if ((v = zend_hash_str_find(opts, "benchmark", sizeof("benchmark") - 1)) != NULL && zend_is_true(v)) {
        *benchmark = 1;
        scored = 1;
    }
    if ((v = zend_hash_str_find(opts, "prefer", sizeof("prefer") - 1)) != NULL) {
        scored = 1;
        if (Z_TYPE_P(v) == IS_STRING && strcmp(Z_STRVAL_P(v), "performance") == 0) *prefer = VIO_PREFER_PERFORMANCE;
        else if (Z_TYPE_P(v) == IS_STRING && strcmp(Z_STRVAL_P(v), "quality") == 0) *prefer = VIO_PREFER_QUALITY;
        else if (Z_TYPE_P(v) == IS_STRING && strcmp(Z_STRVAL_P(v), "compat") == 0) *prefer = VIO_PREFER_COMPAT;
        else {
            php_error_docref(NULL, E_WARNING, "'prefer' must be one of performance, quality, compat");
            return -1;
        }
    }
    if ((v = zend_hash_str_find(opts, "require", sizeof("require") - 1)) != NULL) {
        zval *f;
        scored = 1;
        if (Z_TYPE_P(v) != IS_ARRAY) {
            php_error_docref(NULL, E_WARNING, "'require' must be an array of VIO_FEATURE_* constants");
            return -1;
        }
        ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(v), f) {
            zend_long x = zval_get_long(f);
            if (x < 0 || x >= VIO_FEATURE_SET_MAX) {
                php_error_docref(NULL, E_WARNING, "'require' must be an array of VIO_FEATURE_* constants");
                return -1;
            }
            vio_featset_add(require, (int)x);
        } ZEND_HASH_FOREACH_END();
    }
    return scored;
}

/* Test hook: the variable is read at call time (putenv in the same process works). */
static int vio_select_env(const char *name, char *buf, size_t size)
{
#ifdef _WIN32
    DWORD n = GetEnvironmentVariableA(name, buf, (DWORD)size);
    return n > 0 && n < size;
#else
    const char *v = getenv(name);
    if (!v || !*v || strlen(v) >= size) return 0;
    memcpy(buf, v, strlen(v) + 1);
    return 1;
#endif
}

static void vio_select_adapter_from_zval(vio_adapter_info *a, zval *z)
{
    zval *v;
    memset(a, 0, sizeof(*a));
    if (Z_TYPE_P(z) != IS_ARRAY) return;
    if ((v = zend_hash_str_find(Z_ARRVAL_P(z), "name", 4)) && Z_TYPE_P(v) == IS_STRING)
        snprintf(a->name, sizeof(a->name), "%s", Z_STRVAL_P(v));
    if ((v = zend_hash_str_find(Z_ARRVAL_P(z), "vendor_id", 9))) a->vendor_id = (uint32_t)zval_get_long(v);
    if ((v = zend_hash_str_find(Z_ARRVAL_P(z), "vram_bytes", 10))) a->vram_bytes = (uint64_t)zval_get_long(v);
    if ((v = zend_hash_str_find(Z_ARRVAL_P(z), "device_type", 11)) && Z_TYPE_P(v) == IS_STRING) {
        if (strcmp(Z_STRVAL_P(v), "discrete") == 0) a->device_type = "discrete";
        else if (strcmp(Z_STRVAL_P(v), "integrated") == 0) a->device_type = "integrated";
        else if (strcmp(Z_STRVAL_P(v), "software") == 0) a->device_type = "software";
    }
    if ((v = zend_hash_str_find(Z_ARRVAL_P(z), "features", 8)) && Z_TYPE_P(v) == IS_ARRAY) {
        zval *f;
        ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(v), f) {
            zend_long x = zval_get_long(f);
            vio_featset_add(&a->features, (int)x);
        } ZEND_HASH_FOREACH_END();
    }
}

/* One candidate per backend with its preferred adapter: from the backends, or
 * simulated from VIO_TEST_ADAPTERS = {"platform": "windows"|"macos"|"linux",
 * "adapters": {"<backend>": [{name, vendor_id, device_type, vram_bytes,
 * features}], ...}} so the ranking is testable without the GPUs. */
static int vio_select_collect(vio_select_candidate *c, int max, int *platform)
{
    char *env = (char *)emalloc(65536);
    int n = 0;
    *platform = vio_select_host_platform();
    if (vio_select_env("VIO_TEST_ADAPTERS", env, 65536)) {
        zval root;
        if (php_json_decode_ex(&root, env, strlen(env), PHP_JSON_OBJECT_AS_ARRAY, 16) == SUCCESS) {
            if (Z_TYPE(root) == IS_ARRAY) {
                zval *pv = zend_hash_str_find(Z_ARRVAL(root), "platform", 8), *ad, *list;
                zend_string *key;
                if (pv && Z_TYPE_P(pv) == IS_STRING) {
                    if (strcmp(Z_STRVAL_P(pv), "windows") == 0) *platform = VIO_PLATFORM_WINDOWS;
                    else if (strcmp(Z_STRVAL_P(pv), "macos") == 0) *platform = VIO_PLATFORM_MACOS;
                    else if (strcmp(Z_STRVAL_P(pv), "linux") == 0) *platform = VIO_PLATFORM_LINUX;
                }
                ad = zend_hash_str_find(Z_ARRVAL(root), "adapters", 8);
                if (ad && Z_TYPE_P(ad) == IS_ARRAY) {
                    ZEND_HASH_FOREACH_STR_KEY_VAL(Z_ARRVAL_P(ad), key, list) {
                        if (!key || n >= max) continue;
                        vio_select_candidate *k = &c[n++];
                        memset(k, 0, sizeof(*k));
                        snprintf(k->backend, sizeof(k->backend), "%s", ZSTR_VAL(key));
                        k->be = vio_find_backend(k->backend);
                        zval *first = Z_TYPE_P(list) == IS_ARRAY ? zend_hash_index_find(Z_ARRVAL_P(list), 0) : NULL;
                        if (first) {
                            vio_select_adapter_from_zval(&k->adapter, first);
                            k->has_adapter = 1;
                        }
                    } ZEND_HASH_FOREACH_END();
                }
            }
            zval_ptr_dtor(&root);
        }
    } else {
        vio_adapter_info *list = (vio_adapter_info *)ecalloc(VIO_MAX_ADAPTERS, sizeof(vio_adapter_info));
        for (int b = 0; b < vio_backend_count() && n < max; b++) {
            const char *name = vio_get_backend_name(b);
            const vio_backend *be = name ? vio_find_backend(name) : NULL;
            if (!be || strcmp(name, "null") == 0) continue;
            vio_select_candidate *k = &c[n++];
            memset(k, 0, sizeof(*k));
            snprintf(k->backend, sizeof(k->backend), "%s", name);
            k->be = be;
            if (be->enumerate_adapters && be->enumerate_adapters(list, VIO_MAX_ADAPTERS) > 0) {
                k->adapter = list[0];
                k->has_adapter = 1;
            }
        }
        efree(list);
    }
    efree(env);
    return n;
}

static const vio_backend *vio_select_next(const vio_select_candidate *c, int n, const vio_backend **tried, int tried_n)
{
    for (int i = 0; i < n; i++) {
        int seen = 0;
        if (!c[i].eligible || !c[i].be) continue;
        for (int t = 0; t < tried_n; t++) if (tried[t] == c[i].be) seen = 1;
        if (!seen) return c[i].be;
    }
    return NULL;
}

static void vio_select_to_zval(zval *out, const vio_select_candidate *c, int n)
{
    array_init(out);
    for (int i = 0; i < n; i++) {
        zval e;
        array_init(&e);
        add_assoc_string(&e, "backend", (char *)c[i].backend);
        if (c[i].has_adapter) add_assoc_string(&e, "adapter", (char *)c[i].adapter.name);
        else add_assoc_null(&e, "adapter");
        add_assoc_string(&e, "vendor", (char *)vio_vendor_name(c[i].has_adapter ? c[i].adapter.vendor_id : 0));
        add_assoc_string(&e, "device_type", (char *)(c[i].has_adapter && c[i].adapter.device_type ? c[i].adapter.device_type : "unknown"));
        add_assoc_long(&e, "score", c[i].score);
        add_assoc_bool(&e, "eligible", c[i].eligible);
        if (c[i].reason[0]) add_assoc_string(&e, "reason", (char *)c[i].reason);
        else add_assoc_null(&e, "reason");
        if (c[i].bench_state > 0) add_assoc_double(&e, "benchmark_ms", c[i].bench_ms);
        else add_assoc_null(&e, "benchmark_ms");
        add_next_index_zval(out, &e);
    }
}

/* vio_rank_backends(array $options = []): the ranking a scored 'auto' would use. */
ZEND_FUNCTION(vio_rank_backends)
{
    HashTable *opts = NULL;
    int prefer, platform, bench;
    vio_feature_set require;
    vio_select_candidate rank[VIO_MAX_BACKENDS];
    ZEND_PARSE_PARAMETERS_START(0, 1)
        Z_PARAM_OPTIONAL
        Z_PARAM_ARRAY_HT(opts)
    ZEND_PARSE_PARAMETERS_END();
    if (vio_select_options(opts, &prefer, &require, &bench) < 0) RETURN_FALSE;
    int n = vio_select_collect(rank, VIO_MAX_BACKENDS, &platform);
    vio_select_rank(rank, n, platform, prefer, &require);
    vio_select_to_zval(return_value, rank, n);
}

/* ── Calibration run (OPEN-ITEMS-PLAN A8) ────────────────────────────────
 *
 * The same scene on every candidate, through the public API only: 64 draws of a
 * 2k-triangle grid with per-draw uniforms into a render target, a 25-tap
 * post pass to the backbuffer and an async compute dispatch (when the backend
 * has compute). Headless on the GPU (headless_hardware), 256 x 256. */
static const char vio_bench_scene_src[] =
    "function (string $backend, int $frames): array|false {\n"
    "    $size = 256;\n"
    "    $ctx = @vio_create($backend, ['width' => $size, 'height' => $size, 'headless' => true,\n"
    "                                  'headless_hardware' => true, 'vsync' => false]);\n"
    "    if (!$ctx) return false;\n"
    "    if (vio_backend_name($ctx) !== $backend || !vio_supports_feature($ctx, VIO_FEATURE_3D_PIPELINE)) {\n"
    "        vio_destroy($ctx);\n"
    "        return false;\n"
    "    }\n"
    "    $scene = vio_shader($ctx, ['vertex' => '#version 330 core\n"
    "layout(location = 0) in vec3 aPos;\n"
    "uniform vec4 u_xform;\n"
    "out vec2 v_p;\n"
    "void main() { v_p = aPos.xy; gl_Position = vec4(aPos.xy * u_xform.z + u_xform.xy, aPos.z, 1.0); }',\n"
    "        'fragment' => '#version 330 core\n"
    "in vec2 v_p;\n"
    "uniform vec4 u_color;\n"
    "layout(location = 0) out vec4 o;\n"
    "void main() { float s = 0.0; for (int k = 0; k < 16; k++) s += sin(v_p.x * float(k) + v_p.y); o = u_color * (0.5 + 0.03 * s); }']);\n"
    "    $post = vio_shader($ctx, ['vertex' => '#version 330 core\n"
    "layout(location = 0) in vec3 aPos;\n"
    "out vec2 v_uv;\n"
    "void main() { v_uv = aPos.xy * 0.5 + 0.5; gl_Position = vec4(aPos, 1.0); }',\n"
    "        'fragment' => '#version 330 core\n"
    "in vec2 v_uv;\n"
    "uniform sampler2D u_tex;\n"
    "layout(location = 0) out vec4 o;\n"
    "void main() { vec4 c = vec4(0.0); for (int y = -2; y <= 2; y++) for (int x = -2; x <= 2; x++) c += texture(u_tex, v_uv + vec2(x, y) / 256.0); o = c / 25.0; }']);\n"
    "    if (!$scene || !$post) { vio_destroy($ctx); return false; }\n"
    "    $pScene = vio_pipeline($ctx, ['shader' => $scene, 'depth_test' => true]);\n"
    "    $pPost = vio_pipeline($ctx, ['shader' => $post, 'depth_test' => false]);\n"
    "    $v = [];\n"
    "    $idx = [];\n"
    "    $n = 32;\n"
    "    for ($y = 0; $y <= $n; $y++) for ($x = 0; $x <= $n; $x++) { $v[] = $x / $n * 2 - 1; $v[] = $y / $n * 2 - 1; $v[] = 0.5; }\n"
    "    for ($y = 0; $y < $n; $y++) for ($x = 0; $x < $n; $x++) {\n"
    "        $a = $y * ($n + 1) + $x;\n"
    "        array_push($idx, $a, $a + 1, $a + $n + 2, $a, $a + $n + 2, $a + $n + 1);\n"
    "    }\n"
    "    $grid = vio_mesh($ctx, ['vertices' => $v, 'indices' => $idx, 'layout' => [VIO_FLOAT3]]);\n"
    "    $full = vio_mesh($ctx, ['vertices' => [-1, -1, 0, 1, -1, 0, 1, 1, 0, -1, 1, 0], 'indices' => [0, 1, 2, 0, 2, 3], 'layout' => [VIO_FLOAT3]]);\n"
    "    $rt = vio_render_target($ctx, ['width' => $size, 'height' => $size]);\n"
    "    $cp = null;\n"
    "    if (vio_supports_feature($ctx, VIO_FEATURE_COMPUTE)) {\n"
    "        $cp = @vio_compute_pipeline($ctx, ['source' => '#version 450\n"
    "layout(local_size_x = 64) in;\n"
    "layout(std430, binding = 0) buffer Data { float v[]; };\n"
    "void main() { uint i = gl_GlobalInvocationID.x; float x = v[i]; for (int k = 0; k < 32; k++) x = sin(x) * 0.999 + 0.5; v[i] = x; }']);\n"
    "        $buf = $cp ? @vio_storage_buffer($ctx, ['size' => 65536 * 4]) : null;\n"
    "        if ($buf) vio_compute_bind_buffer($ctx, $cp, $buf, 0, VIO_COMPUTE_WRITE);\n"
    "        else $cp = null;\n"
    "    }\n"
    "    if (!$pScene || !$pPost || !$grid || !$full || !$rt) { vio_destroy($ctx); return false; }\n"
    "    $frame = function () use ($ctx, $pScene, $pPost, $grid, $full, $rt, $cp) {\n"
    "        vio_begin($ctx);\n"
    "        if ($cp) vio_compute_dispatch($ctx, $cp, 1024, 1, 1, ['async' => true]);\n"
    "        vio_bind_render_target($ctx, $rt);\n"
    "        vio_clear($ctx, 0.1, 0.1, 0.1, 1.0);\n"
    "        vio_bind_pipeline($ctx, $pScene);\n"
    "        for ($i = 0; $i < 64; $i++) {\n"
    "            vio_set_uniform($ctx, 'u_xform', [($i % 8) / 4.0 - 0.875, intdiv($i, 8) / 4.0 - 0.875, 0.12, 0.0]);\n"
    "            vio_set_uniform($ctx, 'u_color', [($i % 3) / 2.0, ($i % 5) / 4.0, ($i % 7) / 6.0, 1.0]);\n"
    "            vio_draw($ctx, $grid);\n"
    "        }\n"
    "        vio_unbind_render_target($ctx);\n"
    "        vio_bind_pipeline($ctx, $pPost);\n"
    "        vio_set_uniform($ctx, 'u_tex', 0);\n"
    "        vio_bind_texture($ctx, vio_render_target_texture($rt), 0);\n"
    "        vio_draw($ctx, $full);\n"
    "        vio_end($ctx);\n"
    "    };\n"
    "    for ($i = 0; $i < 3; $i++) $frame();\n"
    "    vio_read_pixels($ctx);\n"
    "    $gpu = [];\n"
    "    $t = hrtime(true);\n"
    "    for ($i = 0; $i < $frames; $i++) {\n"
    "        $frame();\n"
    "        $g = vio_gpu_frame_time($ctx);\n"
    "        if ($g >= 0) $gpu[] = $g;\n"
    "    }\n"
    "    vio_read_pixels($ctx);\n"
    "    $ms = (hrtime(true) - $t) / 1e6 / max(1, $frames);\n"
    "    vio_destroy($ctx);\n"
    "    sort($gpu);\n"
    "    return ['ms' => $ms, 'gpu_ms' => $gpu ? (float)$gpu[intdiv(count($gpu), 2)] : -1.0];\n"
    "}\n";

static int vio_bench_run(const char *backend, int frames, double *ms, double *gpu_ms)
{
    zval fn, ret, args[2];
    int ok = 0;
    int saved_er = (int)EG(error_reporting);
    if (zend_eval_stringl(vio_bench_scene_src, sizeof(vio_bench_scene_src) - 1, &fn, "vio calibration scene") != SUCCESS)
        return 0;
    ZVAL_STRING(&args[0], backend);
    ZVAL_LONG(&args[1], frames);
    EG(error_reporting) &= ~(E_WARNING | E_NOTICE);
    if (call_user_function(NULL, NULL, &fn, &ret, 2, args) == SUCCESS) {
        if (!EG(exception) && Z_TYPE(ret) == IS_ARRAY) {
            zval *m = zend_hash_str_find(Z_ARRVAL(ret), "ms", 2);
            zval *g = zend_hash_str_find(Z_ARRVAL(ret), "gpu_ms", 6);
            if (m) {
                *ms = zval_get_double(m);
                *gpu_ms = g ? zval_get_double(g) : -1.0;
                ok = *ms > 0;
            }
        }
        zval_ptr_dtor(&ret);
    }
    /* A candidate that throws simply did not run the scene. */
    if (EG(exception)) zend_clear_exception();
    EG(error_reporting) = saved_er;
    zval_ptr_dtor(&args[0]);
    zval_ptr_dtor(&fn);
    return ok;
}

/* Cache key: a driver update or a new vio version measures again. */
static void vio_bench_key(char *out, size_t size, const vio_select_candidate *c)
{
    snprintf(out, size, "%s|%s|%s|%s", c->backend, c->has_adapter ? c->adapter.name : "",
             c->has_adapter ? c->adapter.driver : "", PHP_VIO_VERSION);
}

static void vio_bench_path(char *out, size_t size, const char *dir)
{
    size_t n = strlen(dir);
    int sep = n && (dir[n - 1] == '/' || dir[n - 1] == '\\');
    snprintf(out, size, "%s%svio-benchmark.json", dir, sep ? "" : "/");
}

/* {"version": 1, "entries": {key: {"ms", "gpu_ms"}}}; UNDEF when absent / unreadable. */
static void vio_bench_load(zval *root, const char *dir)
{
    char path[1100];
    ZVAL_UNDEF(root);
    vio_bench_path(path, sizeof(path), dir);
    FILE *f = fopen(path, "rb");
    if (!f) return;
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (len > 0 && len < (16 << 20)) {
        char *buf = (char *)emalloc((size_t)len + 1);
        size_t got = fread(buf, 1, (size_t)len, f);
        buf[got] = '\0';
        if (php_json_decode_ex(root, buf, got, PHP_JSON_OBJECT_AS_ARRAY, 8) != SUCCESS || Z_TYPE_P(root) != IS_ARRAY) {
            zval_ptr_dtor(root);
            ZVAL_UNDEF(root);
        }
        efree(buf);
    }
    fclose(f);
}

static void vio_bench_save(zval *entries, const char *dir)
{
    char path[1100];
    smart_str out = {0};
    zval root, ver;
    array_init(&root);
    ZVAL_LONG(&ver, 1);
    add_assoc_zval(&root, "version", &ver);
    Z_TRY_ADDREF_P(entries);
    add_assoc_zval(&root, "entries", entries);
    if (php_json_encode(&out, &root, PHP_JSON_PRETTY_PRINT | PHP_JSON_UNESCAPED_SLASHES) == SUCCESS && out.s) {
        vio_bench_path(path, sizeof(path), dir);
        FILE *f = fopen(path, "wb");
        if (f) {
            fwrite(ZSTR_VAL(out.s), 1, ZSTR_LEN(out.s), f);
            fclose(f);
        }
    }
    smart_str_free(&out);
    zval_ptr_dtor(&root);
}

/* Measure (or read from the cache) the first `max` eligible registered
 * candidates of the ranking. */
static void vio_bench_candidates(vio_select_candidate *c, int n, int max, int frames, const char *dir)
{
    zval root, entries;
    int dirty = 0, done = 0;
    char key[600];
    array_init(&entries);
    if (dir && *dir) {
        vio_bench_load(&root, dir);
        if (Z_TYPE(root) == IS_ARRAY) {
            zval *e = zend_hash_str_find(Z_ARRVAL(root), "entries", 7);
            zval *v = zend_hash_str_find(Z_ARRVAL(root), "version", 7);
            if (e && Z_TYPE_P(e) == IS_ARRAY && v && zval_get_long(v) == 1) {
                zval_ptr_dtor(&entries);
                ZVAL_ARR(&entries, zend_array_dup(Z_ARRVAL_P(e)));
            }
            zval_ptr_dtor(&root);
        }
    }
    for (int i = 0; i < n && done < max; i++) {
        vio_select_candidate *k = &c[i];
        double ms = 0, gpu = -1;
        if (!k->eligible || !k->be) continue;
        done++;
        vio_bench_key(key, sizeof(key), k);
        zval *hit = zend_hash_str_find(Z_ARRVAL(entries), key, strlen(key));
        zval *hm = hit && Z_TYPE_P(hit) == IS_ARRAY ? zend_hash_str_find(Z_ARRVAL_P(hit), "ms", 2) : NULL;
        if (hm && zval_get_double(hm) > 0) {
            zval *hg = zend_hash_str_find(Z_ARRVAL_P(hit), "gpu_ms", 6);
            k->bench_state = 2;
            k->bench_ms = zval_get_double(hm);
            k->bench_gpu_ms = hg ? zval_get_double(hg) : -1.0;
            continue;
        }
        if (vio_bench_run(k->backend, frames, &ms, &gpu)) {
            zval e;
            k->bench_state = 1;
            k->bench_ms = ms;
            k->bench_gpu_ms = gpu;
            array_init(&e);
            add_assoc_double(&e, "ms", ms);
            add_assoc_double(&e, "gpu_ms", gpu);
            zend_hash_str_update(Z_ARRVAL(entries), key, strlen(key), &e);
            dirty = 1;
        } else {
            k->bench_state = -1;
            k->bench_ms = -1.0;
            k->bench_gpu_ms = -1.0;
        }
    }
    if (dirty && dir && *dir) vio_bench_save(&entries, dir);
    zval_ptr_dtor(&entries);
}

/* Measured candidates first, fastest first; the rest keep the ranking. */
static void vio_bench_reorder(vio_select_candidate *c, int n)
{
    for (int i = 1; i < n; i++) {
        vio_select_candidate tmp = c[i];
        int j = i - 1;
        int tm = tmp.bench_state > 0;
        while (j >= 0) {
            int cm = c[j].bench_state > 0;
            if (!(tm && (!cm || c[j].bench_ms > tmp.bench_ms))) break;
            c[j + 1] = c[j];
            j--;
        }
        c[j + 1] = tmp;
    }
}

static const char *vio_bench_dir(HashTable *opts, const char *key)
{
    zval *v = opts ? zend_hash_str_find(opts, key, strlen(key)) : NULL;
    if (v && Z_TYPE_P(v) == IS_STRING && Z_STRLEN_P(v)) return Z_STRVAL_P(v);
    v = opts ? zend_hash_str_find(opts, "shader_cache", sizeof("shader_cache") - 1) : NULL;
    if (v && Z_TYPE_P(v) == IS_STRING && Z_STRLEN_P(v)) return Z_STRVAL_P(v);
    return vio_shader_cache_dir();
}

static int vio_bench_frames(HashTable *opts, const char *key)
{
    zval *v = opts ? zend_hash_str_find(opts, key, strlen(key)) : NULL;
    zend_long f = v ? zval_get_long(v) : 120;
    return f < 1 ? 1 : (f > 2000 ? 2000 : (int)f);
}

/* vio_benchmark_backends(array $options = []): the calibration table, no selection. */
ZEND_FUNCTION(vio_benchmark_backends)
{
    HashTable *opts = NULL;
    int prefer, platform, bench;
    vio_feature_set require;
    vio_select_candidate rank[VIO_MAX_BACKENDS];
    ZEND_PARSE_PARAMETERS_START(0, 1)
        Z_PARAM_OPTIONAL
        Z_PARAM_ARRAY_HT(opts)
    ZEND_PARSE_PARAMETERS_END();
    if (vio_select_options(opts, &prefer, &require, &bench) < 0) RETURN_FALSE;
    zval *mv = opts ? zend_hash_str_find(opts, "max", 3) : NULL;
    zend_long max = mv ? zval_get_long(mv) : 3;
    if (max < 1) max = 1;
    if (max > VIO_MAX_BACKENDS) max = VIO_MAX_BACKENDS;
    int n = vio_select_collect(rank, VIO_MAX_BACKENDS, &platform);
    vio_select_rank(rank, n, platform, prefer, &require);
    vio_bench_candidates(rank, n, (int)max, vio_bench_frames(opts, "frames"), vio_bench_dir(opts, "cache"));
    vio_bench_reorder(rank, n);
    array_init(return_value);
    /* Measured first (fastest first), failed runs last. */
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < n; i++) {
            zval e;
            if (rank[i].bench_state == 0 || (pass == 0) != (rank[i].bench_state > 0)) continue;
            array_init(&e);
            add_assoc_string(&e, "backend", rank[i].backend);
            if (rank[i].has_adapter) add_assoc_string(&e, "adapter", rank[i].adapter.name);
            else add_assoc_null(&e, "adapter");
            add_assoc_string(&e, "driver", rank[i].has_adapter ? rank[i].adapter.driver : "");
            add_assoc_double(&e, "ms", rank[i].bench_ms);
            add_assoc_double(&e, "gpu_ms", rank[i].bench_gpu_ms);
            add_assoc_bool(&e, "cached", rank[i].bench_state == 2);
            add_next_index_zval(return_value, &e);
        }
    }
}

/* vio_create('auto') (GAP-PHASE5 Block 10c): a registered backend that cannot open a
 * device on this machine (a Vulkan loader without a driver, ...) hands over to the
 * next candidate instead of failing the whole call. While another candidate remains,
 * the attempt's warnings are suppressed; the last candidate reports normally. */
#define VIO_CREATE_FAIL() do { if (vio_quiet) EG(error_reporting) = vio_saved_er; if (auto_pick && tried_n < 8) { tried[tried_n++] = backend; goto pick_backend; } RETURN_FALSE; } while (0)

static vio_context_object *vio_ctx_target(zval *zv, uint32_t arg);
static void vio_window_leave(vio_context_object *ctx);

ZEND_FUNCTION(vio_create)
{
    char *backend_name = NULL;
    size_t backend_name_len = 0;
    zval *options = NULL;
    HashTable *options_ht = NULL;

    ZEND_PARSE_PARAMETERS_START(0, 2)
        Z_PARAM_OPTIONAL
        Z_PARAM_STRING(backend_name, backend_name_len)
        Z_PARAM_ARRAY_HT(options_ht)
    ZEND_PARSE_PARAMETERS_END();

    int auto_pick = !backend_name || strcmp(backend_name, "auto") == 0;
    const vio_backend *tried[8];
    int tried_n = 0;

    /* 'prefer' / 'require' turn 'auto' into a ranking (A7); plain 'auto' keeps
     * the platform priority list. */
    int select_prefer = VIO_PREFER_PERFORMANCE, rank_n = 0, benchmark = 0;
    vio_feature_set select_require = {{0}};
    vio_select_candidate rank[VIO_MAX_BACKENDS];
    int scored = auto_pick ? vio_select_options(options_ht, &select_prefer, &select_require, &benchmark) : 0;
    if (scored < 0) RETURN_FALSE;
    if (scored) {
        int platform;
        rank_n = vio_select_collect(rank, VIO_MAX_BACKENDS, &platform);
        vio_select_rank(rank, rank_n, platform, select_prefer, &select_require);
        /* A8: the calibration run decides among the top three; cached per adapter + driver. */
        if (benchmark) {
            vio_bench_candidates(rank, rank_n, 3, vio_bench_frames(options_ht, "benchmark_frames"),
                                 vio_bench_dir(options_ht, "benchmark_cache"));
            vio_bench_reorder(rank, rank_n);
            benchmark = rank_n > 0 && rank[0].bench_state > 0;
        }
    }

    /* Find backend */
    const vio_backend *backend;
pick_backend:
    if (auto_pick) {
        backend = scored ? vio_select_next(rank, rank_n, tried, tried_n) : vio_get_auto_backend_skip(tried, tried_n);
    } else {
        backend = vio_find_backend(backend_name);
    }

    if (!backend) {
        if (scored) {
            php_error_docref(NULL, E_WARNING, "'auto': no backend provides the required features or opens a device");
            RETURN_FALSE;
        }
        if (backend_name && strcmp(backend_name, "auto") != 0) {
            php_error_docref(NULL, E_WARNING, "Backend \"%s\" is not available", backend_name);
        } else {
            php_error_docref(NULL, E_WARNING, "No graphics backend available. Load a backend extension (e.g., vio_opengl)");
        }
        RETURN_FALSE;
    }

    /* Checked before anything is touched: 'auto' does not fall back to another
     * backend here, a second context is a mistake of the caller. */
    if (vio_backend_busy(backend)) {
        php_error_docref(NULL, E_WARNING, "A context on backend \"%s\" is still alive: only one per backend. "
            "Call vio_destroy() first, or vio_window() for another window", backend->name);
        RETURN_FALSE;
    }

    int vio_quiet = 0;
    int vio_saved_er = (int)EG(error_reporting);
    if (auto_pick && tried_n < 8) {
        tried[tried_n] = backend;
        if ((scored ? vio_select_next(rank, rank_n, tried, tried_n + 1) : vio_get_auto_backend_skip(tried, tried_n + 1)) != NULL) {
            vio_quiet = 1;
            EG(error_reporting) &= ~(E_WARNING | E_NOTICE);
        }
    }

    /* Create context object */
    zval obj;
    object_init_ex(&obj, vio_context_ce);
    vio_context_object *ctx = Z_VIO_CONTEXT_P(&obj);

    ctx->backend = backend;
    /* Released by vio_destroy() or the free handler, which also covers every failure below. */
    vio_backend_claim(backend, ctx);

    /* Parse options */
    ctx->config.width  = 800;
    ctx->config.height = 600;
    ctx->config.title  = "php-vio";
    ctx->config.vsync  = VIO_G(vsync);
    ctx->config.samples = 0;
    ctx->config.debug  = VIO_G(debug);

    if (options_ht) {
        zval *val;
        if ((val = zend_hash_str_find(options_ht, "width", sizeof("width") - 1)) != NULL) {
            ctx->config.width = (int)zval_get_long(val);
        }
        if ((val = zend_hash_str_find(options_ht, "height", sizeof("height") - 1)) != NULL) {
            ctx->config.height = (int)zval_get_long(val);
        }
        if ((val = zend_hash_str_find(options_ht, "title", sizeof("title") - 1)) != NULL) {
            ctx->config.title = Z_STRVAL_P(val);
        }
        if ((val = zend_hash_str_find(options_ht, "vsync", sizeof("vsync") - 1)) != NULL) {
            ctx->config.vsync = (int)zval_get_long(val);
        }
        if ((val = zend_hash_str_find(options_ht, "samples", sizeof("samples") - 1)) != NULL) {
            ctx->config.samples = (int)zval_get_long(val);
        }
        /* Backbuffers / in-flight frames. Honoured by D3D12 (2 or 3, clamped there);
         * ignored by the other backends. 0 or absent = backend default. */
        if ((val = zend_hash_str_find(options_ht, "frame_count", sizeof("frame_count") - 1)) != NULL) {
            ctx->config.frame_count = (int)zval_get_long(val);
        }
        /* HDR10 output (D3D11 / D3D12): 1 = when the display is in HDR mode, 2 = force. */
        if ((val = zend_hash_str_find(options_ht, "hdr_output", sizeof("hdr_output") - 1)) != NULL) {
            zend_long ho = Z_TYPE_P(val) == IS_TRUE ? 1 : (Z_TYPE_P(val) == IS_FALSE ? 0 : zval_get_long(val));
            ctx->config.hdr_output = ho < 0 ? 0 : (ho > 2 ? 2 : (int)ho);
        }
        if ((val = zend_hash_str_find(options_ht, "hdr_paper_white", sizeof("hdr_paper_white") - 1)) != NULL) {
            ctx->config.hdr_paper_white = (float)zval_get_double(val);
        }
        /* HDR composite (D3D12): blend in an SDR layer, PQ-encode once at vio_end. */
        if ((val = zend_hash_str_find(options_ht, "hdr_composite", sizeof("hdr_composite") - 1)) != NULL) {
            ctx->config.hdr_composite = zend_is_true(val) ? 1 : 0;
        }
        /* D3D12 shader model: 6 => DXC / DXIL (opt-in), 60..69 / 610 pins the profile, default FXC 5.1. */
        if ((val = zend_hash_str_find(options_ht, "shader_model", sizeof("shader_model") - 1)) != NULL) {
            ctx->config.shader_model = (int)zval_get_long(val);
        }
        /* Metal: pin the language ladder (major * 10 + minor, e.g. 21 = MSL 2.1). */
        if ((val = zend_hash_str_find(options_ht, "msl_version", sizeof("msl_version") - 1)) != NULL) {
            zend_long mv = zval_get_long(val);
            ctx->config.msl_version = mv < 0 ? 0 : (mv > 99 ? 99 : (int)mv);
        }
        if ((val = zend_hash_str_find(options_ht, "dxc_dir", sizeof("dxc_dir") - 1)) != NULL && Z_TYPE_P(val) == IS_STRING) {
            size_t n = Z_STRLEN_P(val);
            if (n < sizeof(ctx->config.dxc_dir)) memcpy(ctx->config.dxc_dir, Z_STRVAL_P(val), n + 1);
        }
        /* D3D12 Agility SDK: directory with D3D12Core.dll (+ optional version). */
        if ((val = zend_hash_str_find(options_ht, "agility_sdk", sizeof("agility_sdk") - 1)) != NULL && Z_TYPE_P(val) == IS_STRING) {
            size_t n = Z_STRLEN_P(val);
            if (n < sizeof(ctx->config.agility_sdk)) memcpy(ctx->config.agility_sdk, Z_STRVAL_P(val), n + 1);
        }
        if ((val = zend_hash_str_find(options_ht, "agility_sdk_version", sizeof("agility_sdk_version") - 1)) != NULL) {
            zend_long av = zval_get_long(val);
            ctx->config.agility_sdk_version = av < 0 ? 0 : (int)av;
        }
        /* Waitable swapchain: cap the CPU's run-ahead at n frames (D3D11 / D3D12). */
        if ((val = zend_hash_str_find(options_ht, "frame_latency", sizeof("frame_latency") - 1)) != NULL) {
            zend_long fl = zval_get_long(val);
            ctx->config.frame_latency = fl < 0 ? 0 : (fl > 16 ? 16 : (int)fl);
        }
        if ((val = zend_hash_str_find(options_ht, "debug", sizeof("debug") - 1)) != NULL) {
            ctx->config.debug = (int)zval_get_long(val);
        }
        if ((val = zend_hash_str_find(options_ht, "headless", sizeof("headless") - 1)) != NULL) {
            ctx->config.headless = zend_is_true(val);
        }
        /* D3D11 / D3D12 run headless contexts on WARP; this keeps the GPU
         * (like VIO_D3D_HEADLESS_HARDWARE=1, per context). */
        if ((val = zend_hash_str_find(options_ht, "headless_hardware", sizeof("headless_hardware") - 1)) != NULL) {
            ctx->config.headless_hardware = zend_is_true(val);
        }
        /* Adapter choice: a string is part of the adapter's name, an int its position
         * in vio_adapters()[backend] - resolved to that name through the backend's own
         * listing, so both count the same way. */
        if ((val = zend_hash_str_find(options_ht, "adapter", sizeof("adapter") - 1)) != NULL && Z_TYPE_P(val) != IS_NULL) {
            if (Z_TYPE_P(val) == IS_LONG) {
                vio_adapter_info *list = (vio_adapter_info *)ecalloc(VIO_MAX_ADAPTERS, sizeof(vio_adapter_info));
                int n = ctx->backend->enumerate_adapters ? ctx->backend->enumerate_adapters(list, VIO_MAX_ADAPTERS) : 0;
                zend_long idx = Z_LVAL_P(val);
                if (idx < 0 || idx >= n) {
                    efree(list);
                    php_error_docref(NULL, E_WARNING, "vio_create: adapter %ld not found (%s lists %d)", (long)idx, ctx->backend->name, n);
                    zval_ptr_dtor(&obj);
                    VIO_CREATE_FAIL();
                }
                snprintf(ctx->config.adapter_name, sizeof(ctx->config.adapter_name), "%s", list[idx].name);
                efree(list);
            } else {
                zend_string *s = zval_get_string(val);
                snprintf(ctx->config.adapter_name, sizeof(ctx->config.adapter_name), "%s", ZSTR_VAL(s));
                zend_string_release(s);
            }
        }
        /* On-disk shader / pipeline cache directory (GAP-PHASE5 Block 4): DXBC per
         * HLSL stage on D3D11/D3D12, GL program binaries, the Vulkan pipeline
         * cache. Process-wide; absent or '' keeps everything compiled per run. */
        if ((val = zend_hash_str_find(options_ht, "shader_cache", sizeof("shader_cache") - 1)) != NULL
            && Z_TYPE_P(val) == IS_STRING) {
            vio_shader_cache_set_dir(Z_STRVAL_P(val));
        }
    }

    /* VIO_D3D12_AGILITY_SDK / _VERSION: the same for every context without the
     * option, so a whole test run uses the Agility runtime (SM69-PLAN 0a). */
    if (!ctx->config.agility_sdk[0]) {
        const char *env = getenv("VIO_D3D12_AGILITY_SDK");
        if (env && *env && strlen(env) < sizeof(ctx->config.agility_sdk)) {
            memcpy(ctx->config.agility_sdk, env, strlen(env) + 1);
            const char *ev = getenv("VIO_D3D12_AGILITY_SDK_VERSION");
            if (ev && *ev && ctx->config.agility_sdk_version == 0) ctx->config.agility_sdk_version = atoi(ev);
        }
    }
    /* VIO_DXC_DIR: dxcompiler.dll + dxil.dll for every context without 'dxc_dir'. */
    if (!ctx->config.dxc_dir[0]) {
        const char *env = getenv("VIO_DXC_DIR");
        if (env && *env && strlen(env) < sizeof(ctx->config.dxc_dir)) memcpy(ctx->config.dxc_dir, env, strlen(env) + 1);
    }

    /* Initialize backend */
    if (ctx->backend->init && ctx->backend->init(&ctx->config) != 0) {
        php_error_docref(NULL, E_WARNING, "Failed to initialize backend \"%s\"", ctx->backend->name);
        zval_ptr_dtor(&obj);
        VIO_CREATE_FAIL();
    }

    /* Create the platform window (not for the null backend, not without a
     * window system - the null platform). */
    if (strcmp(ctx->backend->name, "null") != 0 && vio_platform_has_windows()) {
        ctx->window = vio_window_create(&ctx->config, ctx->backend->name);
        if (!ctx->window) {
            if (ctx->backend->shutdown) {
                ctx->backend->shutdown();
            }
            zval_ptr_dtor(&obj);
            VIO_CREATE_FAIL();
        }

        /* Route the window's input events into the context */
        vio_plat()->install_input(ctx->window, &ctx->input);

#ifdef HAVE_OPENGL
        /* OpenGL: load GL functions and compile default shaders */
        if (strcmp(ctx->backend->name, "opengl") == 0) {
            if (vio_opengl_setup_context() != 0) {
                vio_window_destroy(ctx->window);
                ctx->window = NULL;
                if (ctx->backend->shutdown) {
                    ctx->backend->shutdown();
                }
                zval_ptr_dtor(&obj);
                VIO_CREATE_FAIL();
            }

            /* Headless: ask the backend to set up its offscreen target. For
             * OpenGL that means an FBO with RGBA8 + depth/stencil renderbuffers;
             * other backends (D3D/Vulkan/Metal) keep the swapchain backbuffer
             * offscreen by themselves and leave setup_headless NULL. */
            if (ctx->config.headless && ctx->backend->setup_headless) {
                ctx->headless_fbo = ctx->backend->setup_headless(
                    ctx->config.width, ctx->config.height, ctx->config.samples);
                if (!ctx->headless_fbo) {
                    php_error_docref(NULL, E_WARNING, "Headless FBO is not complete");
                    vio_window_destroy(ctx->window);
                    ctx->window = NULL;
                    zval_ptr_dtor(&obj);
                    VIO_CREATE_FAIL();
                }
            }
        }
#endif

#ifdef HAVE_VULKAN
        /* Vulkan: create instance, device, swapchain, etc. */
        if (strcmp(ctx->backend->name, "vulkan") == 0) {
            if (vio_vulkan_setup_context(ctx->window, &ctx->config) != 0) {
                vio_window_destroy(ctx->window);
                ctx->window = NULL;
                if (ctx->backend->shutdown) {
                    ctx->backend->shutdown();
                }
                zval_ptr_dtor(&obj);
                VIO_CREATE_FAIL();
            }
        }
#endif

#ifdef HAVE_METAL
        /* Metal: create device, command queue, CAMetalLayer */
        if (strcmp(ctx->backend->name, "metal") == 0) {
            if (vio_metal_setup_context(ctx->window, &ctx->config) != 0) {
                vio_window_destroy(ctx->window);
                ctx->window = NULL;
                if (ctx->backend->shutdown) {
                    ctx->backend->shutdown();
                }
                zval_ptr_dtor(&obj);
                VIO_CREATE_FAIL();
            }
        }
#endif

#ifdef HAVE_D3D11
        /* D3D11: the window's HWND gets the swapchain */
        if (strcmp(ctx->backend->name, "d3d11") == 0) {
            if (vio_d3d11_setup_context(ctx->window, &ctx->config) != 0) {
                vio_window_destroy(ctx->window);
                ctx->window = NULL;
                if (ctx->backend->shutdown) {
                    ctx->backend->shutdown();
                }
                zval_ptr_dtor(&obj);
                VIO_CREATE_FAIL();
            }
        }
#endif

#ifdef HAVE_D3D12
        /* D3D12: the window's HWND gets the swapchain */
        if (strcmp(ctx->backend->name, "d3d12") == 0) {
            if (vio_d3d12_setup_context(ctx->window, &ctx->config) != 0) {
                vio_window_destroy(ctx->window);
                ctx->window = NULL;
                if (ctx->backend->shutdown) {
                    ctx->backend->shutdown();
                }
                zval_ptr_dtor(&obj);
                VIO_CREATE_FAIL();
            }
        }
#endif
    }

#ifdef HAVE_IOS
    /* iOS path: there is no GLFW window. The iOS backend creates a
     * VioRenderView (UIView with CAMetalLayer) on the hosting Xcode
     * wrapper's UIWindow, then delegates Metal init to the GLFW-agnostic
     * vio_metal_setup_context_native(). UITouch events are routed into
     * ctx->input by the same view. The null/headless backends do not
     * need a render surface. */
    if (strcmp(ctx->backend->name, "null") != 0) {
        if (vio_ios_setup_context(ctx->config.width, ctx->config.height,
                                  &ctx->config, &ctx->input) != 0) {
            if (ctx->backend->shutdown) {
                ctx->backend->shutdown();
            }
            zval_ptr_dtor(&obj);
            VIO_CREATE_FAIL();
        }
    }
#endif

    if (vio_quiet) EG(error_reporting) = vio_saved_er;

    /* Initialize 2D rendering system */
    vio_2d_init(&ctx->state_2d, ctx->config.width, ctx->config.height);

#ifdef HAVE_METAL
    /* Initialize Metal 2D pipeline (shaders, pipeline states) */
    if (strcmp(ctx->backend->name, "metal") == 0) {
        vio_metal_2d_init(ctx->config.width, ctx->config.height);
    }
#endif

    ctx->initialized = 1;
    vio_context_texture_units_init(ctx);
    /* A required feature the ranking could not see before the device opened
     * (OpenGL, shader-toolchain flags): next candidate. */
    for (int f = 0; scored && f < VIO_FEATURE_SET_MAX; f++) {
        if (vio_featset_has(&select_require, f)
            && !(ctx->backend->supports_feature && ctx->backend->supports_feature((vio_feature)f))) {
            zval_ptr_dtor(&obj);
            VIO_CREATE_FAIL();
        }
    }
    ctx->selected_by = !auto_pick ? "explicit" : (benchmark && backend == rank[0].be ? "benchmark" : (scored ? "score" : "priority"));
    if (scored) {
        zval cand;
        vio_select_to_zval(&cand, rank, rank_n);
        ctx->candidates = Z_ARR(cand);
    }
    RETURN_COPY_VALUE(&obj);
}

static void vio_pending_textures_clear(vio_context_object *ctx);

ZEND_FUNCTION(vio_destroy)
{
    zval *ctx_zval;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);

    if (ctx->frame_window) vio_window_leave(ctx);
    vio_context_close_windows(ctx);
    vio_a11y_free(&ctx->input);   /* its adapter is tied to the platform window */
    /* Release the draw-time bind table before the GPU objects behind it go away. */
    vio_pending_textures_clear(ctx);
    vio_context_texture_units_free(ctx);
    vio_context_bindless_clear(ctx);
    vio_context_release_fragment_storage(ctx);
    vio_upscale_release(ctx);

    /* A replay holds process-global virtual gamepads and hides the physical
     * ones; a destroyed context must give them back even while PHP still holds
     * the object. */
    vio_input_replay_stop(&ctx->input);

    if (ctx->initialized && ctx->backend) {
        if (ctx->surface && ctx->backend->destroy_surface) {
            ctx->backend->destroy_surface(ctx->surface);
            ctx->surface = NULL;
        }
        /* Cleanup headless FBO before tearing down the backend context. */
        if (ctx->headless_fbo && ctx->backend->teardown_headless) {
            ctx->backend->teardown_headless(ctx->headless_fbo);
            ctx->headless_fbo = 0;
        }
        /* Tear down the 2D renderer's backend resources BEFORE the backend
         * device is destroyed. The Vulkan 2D state (pipelines, buffer, layouts,
         * shader modules) is created against vio_vk.device; vulkan_shutdown()
         * destroys the device and zeroes vio_vk, so destroying these afterward
         * would dereference a NULL device (crash) and leave child objects alive
         * at vkDestroyDevice (validation error). vio_2d_shutdown is idempotent,
         * so the free handler's later call is a no-op. */
        vio_2d_shutdown(&ctx->state_2d);
        /* Upscaler contexts hold device objects: gone before the device. */
        vio_upscaler_sweep(ctx->backend);
        if (ctx->backend->shutdown) {
            ctx->backend->shutdown();
        }
        if (ctx->window) {
            vio_window_destroy(ctx->window);
            ctx->window = NULL;
        }
#ifdef HAVE_IOS
        /* Tear down the iOS render view; the Metal context is shut down
         * via ctx->backend->shutdown above. */
        vio_ios_shutdown_context();
#endif
        ctx->initialized = 0;
        vio_backend_release(ctx);
    }
}

ZEND_FUNCTION(vio_should_close)
{
    zval *ctx_zval;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT(ctx_zval)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = vio_ctx_target(ctx_zval, 1);
    if (!ctx) RETURN_THROWS();

    if (ctx->should_close) {
        RETURN_TRUE;
    }

    if (ctx->window && vio_window_should_close(ctx->window)) {
        ctx->should_close = 1;
        RETURN_TRUE;
    }

    RETURN_FALSE;
}

ZEND_FUNCTION(vio_close)
{
    zval *ctx_zval;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT(ctx_zval)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = vio_ctx_target(ctx_zval, 1);
    if (!ctx) RETURN_THROWS();
    ctx->should_close = 1;

    if (ctx->window) {
        vio_window_set_should_close(ctx->window, 1);
    }
}

/* Actions from assistive technology, for the main window and every further one. */
static void vio_a11y_dispatch_all(vio_context_object *ctx)
{
    vio_a11y_dispatch(&ctx->input);
    for (int i = 0; i < ctx->window_count; i++) vio_a11y_dispatch(&ctx->windows[i]->view.input);
}

ZEND_FUNCTION(vio_poll_events)
{
    zval *ctx_zval;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);

    /* The record/replay clock ticks once per poll; replayed events are
     * delivered after the OS ones, at the point real ones would arrive. */
    vio_input_poll_begin(&ctx->input);
    vio_window_poll_events();
#ifdef HAVE_IOS
    /* No OS event pump on iOS (UIKit drives that). Drain the soft-keyboard
     * codepoints queued by the UIKeyInput view on the main thread, emitting
     * them on this (render) thread through the normal char path - mirrors the
     * GLFW char callback firing during glfwPollEvents. */
    vio_input_drain_ime(&ctx->input);
#endif
    vio_input_poll_end(&ctx->input);
    vio_a11y_dispatch_all(ctx);
    vio_webview_dispatch();
}

/* Like vio_poll_events, but blocks first until an event, the timeout (seconds,
 * < 0: none) or vio_wake. During a replay it does not block: the replay clock
 * is the number of polls, and a blocked wait would stall it. */
ZEND_FUNCTION(vio_wait_events)
{
    zval *ctx_zval;
    double timeout = -1.0;

    ZEND_PARSE_PARAMETERS_START(1, 2)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_OPTIONAL
        Z_PARAM_DOUBLE(timeout)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);

    vio_input_poll_begin(&ctx->input);
    if (ctx->input.replaying) vio_window_poll_events();
    else vio_window_wait_events(timeout);
#ifdef HAVE_IOS
    vio_input_drain_ime(&ctx->input);
#endif
    vio_input_poll_end(&ctx->input);
    vio_a11y_dispatch_all(ctx);
    vio_webview_dispatch();
}

/* Wake a vio_wait_events, from any thread; sticky until a wait takes it. */
ZEND_FUNCTION(vio_wake)
{
    ZEND_PARSE_PARAMETERS_NONE();
    vio_plat()->wake();
}

static void vio_set_window_callback(INTERNAL_FUNCTION_PARAMETERS, vio_window_cb which)
{
    zval *ctx_zval;
    zval *callback;

    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT(ctx_zval)
        Z_PARAM_ZVAL(callback)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = vio_ctx_target(ctx_zval, 1);
    if (!ctx) RETURN_THROWS();
    if (!zend_is_callable(callback, 0, NULL)) {
        zend_argument_type_error(2, "must be a valid callback");
        RETURN_THROWS();
    }
    vio_input_set_window_cb(&ctx->input, which, callback);
}

ZEND_FUNCTION(vio_on_close)    { vio_set_window_callback(INTERNAL_FUNCTION_PARAM_PASSTHRU, VIO_WINDOW_CB_CLOSE); }
ZEND_FUNCTION(vio_on_focus)    { vio_set_window_callback(INTERNAL_FUNCTION_PARAM_PASSTHRU, VIO_WINDOW_CB_FOCUS); }
ZEND_FUNCTION(vio_on_minimize) { vio_set_window_callback(INTERNAL_FUNCTION_PARAM_PASSTHRU, VIO_WINDOW_CB_MINIMIZE); }
ZEND_FUNCTION(vio_on_scale)    { vio_set_window_callback(INTERNAL_FUNCTION_PARAM_PASSTHRU, VIO_WINDOW_CB_SCALE); }
ZEND_FUNCTION(vio_on_refresh)  { vio_set_window_callback(INTERNAL_FUNCTION_PARAM_PASSTHRU, VIO_WINDOW_CB_REFRESH); }
ZEND_FUNCTION(vio_on_drop)     { vio_set_window_callback(INTERNAL_FUNCTION_PARAM_PASSTHRU, VIO_WINDOW_CB_DROP); }
ZEND_FUNCTION(vio_on_preedit)  { vio_set_window_callback(INTERNAL_FUNCTION_PARAM_PASSTHRU, VIO_WINDOW_CB_PREEDIT); }
ZEND_FUNCTION(vio_on_a11y_action) { vio_set_window_callback(INTERNAL_FUNCTION_PARAM_PASSTHRU, VIO_WINDOW_CB_A11Y); }

/* vio_a11y_update($ctx | $window, ['root' => id, 'focus' => id, 'nodes' => [...]]): the
 * window's accessibility tree (AccessKit); only what changed needs to be sent.
 * false where there is no accessibility (vio_platform_info()['accessibility']). */
ZEND_FUNCTION(vio_a11y_update)
{
    zval *ctx_zval;
    HashTable *update;
    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT(ctx_zval)
        Z_PARAM_ARRAY_HT(update)
    ZEND_PARSE_PARAMETERS_END();
    vio_context_object *ctx = vio_ctx_target(ctx_zval, 1);
    if (!ctx) RETURN_THROWS();
    int r = vio_a11y_update(&ctx->input, ctx->window, update, 2);
    if (r < 0) RETURN_THROWS();
    RETURN_BOOL(r);
}

/* A composition through the same path as the platform's: start/end -1 = after the text. */
ZEND_FUNCTION(vio_inject_preedit)
{
    zval *ctx_zval;
    zend_string *text;
    zend_long start = -1, end = -1;
    ZEND_PARSE_PARAMETERS_START(2, 4)
        Z_PARAM_OBJECT(ctx_zval)
        Z_PARAM_STR(text)
        Z_PARAM_OPTIONAL
        Z_PARAM_LONG(start)
        Z_PARAM_LONG(end)
    ZEND_PARSE_PARAMETERS_END();
    vio_context_object *tctx = vio_ctx_target(ctx_zval, 1);
    if (!tctx) RETURN_THROWS();
    size_t cps = 0;
    for (size_t i = 0; i < ZSTR_LEN(text); i++) if (((unsigned char)ZSTR_VAL(text)[i] & 0xC0) != 0x80) cps++;
    if (memchr(ZSTR_VAL(text), 0, ZSTR_LEN(text))) { zend_argument_value_error(2, "must not hold NUL bytes"); RETURN_THROWS(); }
    if (start < 0) start = (zend_long)cps;
    if (end < 0) end = start;
    if (start > (zend_long)cps || end > (zend_long)cps || end < start) {
        zend_argument_value_error(3, "and argument #4 must lie within the text, start <= end");
        RETURN_THROWS();
    }
    vio_input_preedit_event(&tctx->input, ZSTR_VAL(text), (int)start, (int)end);
}


/* Files dropped through the same funnel as the platform's drop. */
ZEND_FUNCTION(vio_inject_drop)
{
    zval *ctx_zval;
    HashTable *list;
    double x = 0.0, y = 0.0;
    ZEND_PARSE_PARAMETERS_START(2, 4)
        Z_PARAM_OBJECT(ctx_zval)
        Z_PARAM_ARRAY_HT(list)
        Z_PARAM_OPTIONAL
        Z_PARAM_DOUBLE(x)
        Z_PARAM_DOUBLE(y)
    ZEND_PARSE_PARAMETERS_END();
    vio_context_object *tctx = vio_ctx_target(ctx_zval, 1);
    if (!tctx) RETURN_THROWS();
    uint32_t n = zend_hash_num_elements(list);
    if (n == 0 || n > 4096) {
        zend_argument_value_error(2, "must hold 1 to 4096 paths");
        RETURN_THROWS();
    }
    const char **paths = (const char **)safe_emalloc(n, sizeof(char *), 0);
    uint32_t i = 0;
    zval *entry;
    ZEND_HASH_FOREACH_VAL(list, entry) {
        if (Z_TYPE_P(entry) != IS_STRING || !Z_STRLEN_P(entry) || memchr(Z_STRVAL_P(entry), 0, Z_STRLEN_P(entry))) {
            efree(paths);
            zend_argument_value_error(2, "must hold non-empty strings without NUL bytes");
            RETURN_THROWS();
        }
        paths[i++] = Z_STRVAL_P(entry);
    } ZEND_HASH_FOREACH_END();
    vio_input_drop_event(&tctx->input, (int)n, paths, x, y);
    efree(paths);
}





/* ── Window content scale ──────────────────────────────────────────────
 *
 * Every DPI-dependent path here derives from the window's content scale: the
 * 2D design space, vio_window_size, vio_pixel_ratio, cursor coordinates and
 * window resizing. That scale comes from the monitor, so a developer or a CI
 * runner at 100% exercises exactly one value of it — which is how a resize bug
 * that only appears above 100% reached players in the first place.
 *
 * VIO_FORCE_CONTENT_SCALE overrides it so the scaled paths are testable on any
 * machine. Accepts "1.5" for a uniform scale or "1.5x2" for an asymmetric one.
 * Read once per process; unset or unparsable means no override. */
static void vio_window_content_scale(vio_window_handle window, float *sx, float *sy)
{
    static int   checked = 0;
    static float forced_x = 0.0f, forced_y = 0.0f;

    if (!checked) {
        checked = 1;
        const char *env = getenv("VIO_FORCE_CONTENT_SCALE");
        if (env && *env) {
            float fx = 0.0f, fy = 0.0f;
            int n = sscanf(env, "%fx%f", &fx, &fy);
            if (n >= 1 && fx > 0.0f) {
                forced_x = fx;
                forced_y = (n == 2 && fy > 0.0f) ? fy : fx;
            }
        }
    }

    if (forced_x > 0.0f) {
        *sx = forced_x;
        *sy = forced_y;
        return;
    }

    vio_plat()->get_content_scale(window, sx, sy);
}

/* Released bindless slots whose frames have finished: clear the entry, drop the
 * table's reference, and hand the slot out again. Between frames. */
static void vio_bindless_retire(vio_context_object *ctx)
{
    if (!ctx->bindless) return;
    for (int i = 0; i < ctx->bindless_count; i++) {
        if (!ctx->bindless_retire[i] || ctx->bindless_retire[i] > ctx->frame_no) continue;
        if (ctx->backend && ctx->backend->bindless_set) ctx->backend->bindless_set(i, NULL, ctx->bindless_kind[i]);
        if (ctx->bindless[i]) { OBJ_RELEASE(ctx->bindless[i]); ctx->bindless[i] = NULL; }
        ctx->bindless_retire[i] = 0;
        ctx->bindless_free[ctx->bindless_free_count++] = i;
    }
}

/* Features vio provides itself on every backend, then the backend's own. */
static int vio_ctx_supports_feature(vio_context_object *ctx, int feature)
{
    if (!ctx->backend) return 0;
    if (feature == VIO_FEATURE_EXPLICIT_PRESENT) return 1;
    /* vio_submit_packed runs on the common draw cores: wherever the 3D pipeline is. */
    if (feature == VIO_FEATURE_PACKED_SUBMIT)
        return ctx->backend->supports_feature && ctx->backend->supports_feature(VIO_FEATURE_3D_PIPELINE) != 0;
    if (feature == VIO_FEATURE_MULTI_WINDOW) return ctx->backend->create_swapchain && ctx->window && vio_platform_has_windows();
    return ctx->backend->supports_feature && ctx->backend->supports_feature((vio_feature)feature) != 0;
}

/* ── Further windows (DESKTOP-APP-PLAN Phase 4) ─────────────────────── */

/* A VioContext or VioWindow argument: the context record the window, input
 * and size functions work on (for a window its view). NULL + exception when
 * it is neither, or a closed window. */
static vio_context_object *vio_ctx_target(zval *zv, uint32_t arg)
{
    if (Z_OBJCE_P(zv) == vio_context_ce) return Z_VIO_CONTEXT_P(zv);
    if (Z_OBJCE_P(zv) == vio_window_ce) {
        vio_window_object *w = Z_VIO_WINDOW_P(zv);
        if (!w->owner) {
            zend_argument_value_error(arg, "is a closed window");
            return NULL;
        }
        return &w->view;
    }
    zend_argument_type_error(arg, "must be of type VioContext|VioWindow, %s given", zend_zval_value_name(zv));
    return NULL;
}

/* Point the context at a window for a frame or a readback: its platform
 * window, sizes and swapchain; the 2D projection follows in vio_begin. */
static void vio_window_enter(vio_context_object *ctx, vio_window_object *w)
{
    ctx->frame_window = w;
    ctx->frame_saved_window = ctx->window;
    ctx->frame_saved_config = ctx->config;
    ctx->frame_saved_2d_w = ctx->state_2d.width;
    ctx->frame_saved_2d_h = ctx->state_2d.height;
    ctx->frame_saved_fb_w = ctx->state_2d.fb_width;
    ctx->frame_saved_fb_h = ctx->state_2d.fb_height;
    ctx->window = w->view.window;
    ctx->config.width = w->view.config.width;
    ctx->config.height = w->view.config.height;
    ctx->config.headless = w->view.config.headless;
    ctx->config.vsync = w->view.config.vsync;
    ctx->backend->set_swapchain(w->swapchain);
    /* OpenGL: the frame renders into the window's FBO, bound like the headless one */
    ctx->frame_saved_fbo = ctx->headless_fbo;
    if (ctx->backend->swapchain_fbo) ctx->headless_fbo = ctx->backend->swapchain_fbo(w->swapchain);

    /* 2D projection in logical pixels, viewport in framebuffer pixels (headless: 1:1) */
    int fb_w = w->view.config.width, fb_h = w->view.config.height;
    float sx = 1.0f, sy = 1.0f;
    if (!w->view.config.headless && w->view.window) {
        vio_plat()->get_framebuffer_size(w->view.window, &fb_w, &fb_h);
        vio_window_content_scale(w->view.window, &sx, &sy);
        if (sx <= 0.0f) sx = 1.0f;
        if (sy <= 0.0f) sy = 1.0f;
    }
    int lw = (int)((float)fb_w / sx + 0.5f), lh = (int)((float)fb_h / sy + 0.5f);
    if (lw > 0 && lh > 0 && (lw != ctx->state_2d.width || lh != ctx->state_2d.height)) vio_2d_set_size(&ctx->state_2d, lw, lh);
    ctx->state_2d.fb_width = fb_w;
    ctx->state_2d.fb_height = fb_h;
}

static void vio_window_leave(vio_context_object *ctx)
{
    if (!ctx->frame_window) return;
    ctx->backend->set_swapchain(NULL);
    if (ctx->backend->swapchain_fbo) {
        ctx->headless_fbo = ctx->frame_saved_fbo;
        if (ctx->backend->unbind_render_target)   /* the main frame's target again */
            ctx->backend->unbind_render_target(ctx->headless_fbo, 0, 0);
    }
    ctx->window = ctx->frame_saved_window;
    ctx->config = ctx->frame_saved_config;
    if (ctx->frame_saved_2d_w > 0 && ctx->frame_saved_2d_h > 0
        && (ctx->state_2d.width != ctx->frame_saved_2d_w || ctx->state_2d.height != ctx->frame_saved_2d_h)) {
        vio_2d_set_size(&ctx->state_2d, ctx->frame_saved_2d_w, ctx->frame_saved_2d_h);
    }
    ctx->state_2d.fb_width = ctx->frame_saved_fb_w;
    ctx->state_2d.fb_height = ctx->frame_saved_fb_h;
    if (ctx->backend->set_viewport && ctx->frame_saved_fb_w > 0)
        ctx->backend->set_viewport(0, 0, ctx->frame_saved_fb_w, ctx->frame_saved_fb_h);
    ctx->frame_window = NULL;
}

/* vio_window($ctx, ['width', 'height', 'title', 'headless', 'vsync']): a further
 * window on the context's device. false where the backend cannot (feature
 * VIO_FEATURE_MULTI_WINDOW). */
ZEND_FUNCTION(vio_window)
{
    zval *ctx_zval;
    HashTable *opts = NULL;
    ZEND_PARSE_PARAMETERS_START(1, 2)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_OPTIONAL
        Z_PARAM_ARRAY_HT(opts)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    if (!ctx->initialized || !vio_ctx_supports_feature(ctx, VIO_FEATURE_MULTI_WINDOW)) RETURN_FALSE;
    if (ctx->window_count >= VIO_MAX_WINDOWS) {
        php_error_docref(NULL, E_WARNING, "vio_window: at most %d windows per context", VIO_MAX_WINDOWS);
        RETURN_FALSE;
    }

    vio_config cfg = ctx->config;
    cfg.width = 640;
    cfg.height = 480;
    cfg.title = "";
    if (opts) {
        zval *v;
        if ((v = zend_hash_str_find(opts, "width", sizeof("width") - 1))) cfg.width = (int)zval_get_long(v);
        if ((v = zend_hash_str_find(opts, "height", sizeof("height") - 1))) cfg.height = (int)zval_get_long(v);
        if ((v = zend_hash_str_find(opts, "headless", sizeof("headless") - 1))) cfg.headless = zend_is_true(v);
        if ((v = zend_hash_str_find(opts, "vsync", sizeof("vsync") - 1))) cfg.vsync = zend_is_true(v);
        if ((v = zend_hash_str_find(opts, "title", sizeof("title") - 1))) {
            if (Z_TYPE_P(v) != IS_STRING) { zend_argument_type_error(2, "option \"title\" must be a string"); RETURN_THROWS(); }
            cfg.title = Z_STRVAL_P(v);
        }
    }
    if (cfg.width <= 0 || cfg.height <= 0 || cfg.width > 16384 || cfg.height > 16384) {
        zend_argument_value_error(2, "width and height must be between 1 and 16384");
        RETURN_THROWS();
    }

    /* 'parent' => VioContext|VioWindow of this context, 'modal' => bool (needs a parent) */
    vio_window_object *parent = NULL;
    int has_parent = 0, modal = 0;
    if (opts) {
        zval *v = zend_hash_str_find(opts, "parent", sizeof("parent") - 1);
        if (v && Z_TYPE_P(v) != IS_NULL) {
            if (Z_TYPE_P(v) == IS_OBJECT && Z_OBJCE_P(v) == vio_context_ce) {
                if (Z_VIO_CONTEXT_P(v) != ctx) { zend_argument_value_error(2, "option \"parent\" must be this context or one of its open windows"); RETURN_THROWS(); }
            } else if (Z_TYPE_P(v) == IS_OBJECT && Z_OBJCE_P(v) == vio_window_ce) {
                parent = Z_VIO_WINDOW_P(v);
                if (parent->owner != &ctx->std) { zend_argument_value_error(2, "option \"parent\" must be this context or one of its open windows"); RETURN_THROWS(); }
            } else {
                zend_argument_type_error(2, "option \"parent\" must be of type VioContext|VioWindow|null, %s given", zend_zval_value_name(v));
                RETURN_THROWS();
            }
            has_parent = 1;
        }
        if ((v = zend_hash_str_find(opts, "modal", sizeof("modal") - 1))) modal = zend_is_true(v);
        if (modal && !has_parent) { zend_argument_value_error(2, "option \"modal\" needs a \"parent\""); RETURN_THROWS(); }
    }

    /* OpenGL: a visible window gets a context sharing the main one's objects (its
     * frames are blitted into it), a headless one none at all (only an FBO). */
    int gl = ctx->backend->swapchain_fbo != NULL;
    cfg.gl_share = ctx->window;
    void *pw = vio_window_create(&cfg, gl && cfg.headless ? "none" : ctx->backend->name);
    if (gl && vio_plat()->gl_make_current) vio_plat()->gl_make_current(ctx->window);
    if (!pw) RETURN_FALSE;
    void *sc = ctx->backend->create_swapchain(pw, &cfg);
    if (!sc) {
        vio_window_destroy(pw);
        RETURN_FALSE;
    }

    object_init_ex(return_value, vio_window_ce);
    vio_window_object *w = Z_VIO_WINDOW_P(return_value);
    w->view.backend = ctx->backend;
    w->view.config = cfg;
    w->view.config.title = NULL;
    w->view.window = pw;
    w->view.initialized = 1;
    w->swapchain = sc;
    w->owner = &ctx->std;
    GC_ADDREF(&ctx->std);
    vio_plat()->install_input(pw, &w->view.input);
    ctx->windows[ctx->window_count++] = w;
    if (has_parent) {
        w->has_parent = 1;
        w->parent = parent;
        w->modal = modal;
        if (vio_plat()->set_parent) vio_plat()->set_parent(pw, parent ? parent->view.window : ctx->window, modal);
        if (modal) (parent ? &parent->view.input : &ctx->input)->blocked++;
    }
}

/* Close a window now (its swapchain and platform window); a closed VioWindow
 * is refused by every function. */
ZEND_FUNCTION(vio_destroy_window)
{
    zval *wz;
    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT_OF_CLASS(wz, vio_window_ce)
    ZEND_PARSE_PARAMETERS_END();
    vio_window_object *w = Z_VIO_WINDOW_P(wz);
    vio_context_object *ctx = vio_window_owner(w);
    if (ctx && ctx->frame_window == w) {
        php_error_docref(NULL, E_WARNING, "vio_destroy_window: the window's frame is open (call vio_end first)");
        RETURN_FALSE;
    }
    vio_window_object_close(w);
    RETURN_TRUE;
}

ZEND_FUNCTION(vio_begin)
{
    zval *ctx_zval;
    HashTable *opts = NULL;

    ZEND_PARSE_PARAMETERS_START(1, 2)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_OPTIONAL
        Z_PARAM_ARRAY_HT(opts)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);

    if (!ctx->initialized) {
        php_error_docref(NULL, E_WARNING, "Context is not initialized");
        return;
    }

    if (ctx->in_frame) {
        php_error_docref(NULL, E_WARNING, "Already in a frame (vio_begin called twice without vio_end)");
        return;
    }

    /* 'window' (VIO_FEATURE_MULTI_WINDOW): this frame renders into a VioWindow of the context. */
    vio_window_object *frame_win = NULL;
    if (opts) {
        zval *wv = zend_hash_str_find(opts, "window", sizeof("window") - 1);
        if (wv && Z_TYPE_P(wv) != IS_NULL) {
            if (Z_TYPE_P(wv) != IS_OBJECT || Z_OBJCE_P(wv) != vio_window_ce) {
                zend_argument_type_error(2, "option \"window\" must be a VioWindow or null");
                RETURN_THROWS();
            }
            frame_win = Z_VIO_WINDOW_P(wv);
            if (frame_win->owner != &ctx->std) {
                zend_argument_value_error(2, "option \"window\" must be an open window of this context");
                RETURN_THROWS();
            }
        }
    }
    if (frame_win) vio_window_enter(ctx, frame_win);

    /* 'present' (VIO_FEATURE_EXPLICIT_PRESENT): absent = the backend's old rule. */
    int present = VIO_PRESENT_AUTO;
    if (opts) {
        zval *pv = zend_hash_str_find(opts, "present", sizeof("present") - 1);
        if (pv && Z_TYPE_P(pv) != IS_NULL) present = zend_is_true(pv) ? VIO_PRESENT_YES : VIO_PRESENT_NO;
    }
    ctx->frame_present = present;
    if (ctx->backend->set_frame_present) ctx->backend->set_frame_present(present);

    ctx->frame_no++;
    vio_bindless_retire(ctx);

    vio_input_update(frame_win ? &frame_win->view.input : &ctx->input);

    /* Sync 2D projection and viewport to current window size.
     * Projection (state_2d.width/height) is in LOGICAL coords: framebuffer/scale.
     * Viewport (state_2d.fb_width/height) is in PHYSICAL pixels.
     * This decouples layout from monitor DPI: a 1280x720 game renders sharp
     * at native 4K on a 300%-scale monitor without changing layout constants. */
    if (ctx->window && vio_gl.initialized) {
        int fb_w, fb_h;
        float sx = 1.0f, sy = 1.0f;
        if (ctx->config.headless && ctx->headless_fbo) {
            /* The headless FBO is config-sized (1:1); the hidden window's
             * Retina framebuffer must not drive viewport / 2D projection. */
            fb_w = ctx->config.width;
            fb_h = ctx->config.height;
        } else {
            vio_plat()->get_framebuffer_size(ctx->window, &fb_w, &fb_h);
            vio_window_content_scale(ctx->window, &sx, &sy);
        }
        if (sx <= 0.0f) sx = 1.0f;
        if (sy <= 0.0f) sy = 1.0f;
        int logical_w = (int)((float)fb_w / sx + 0.5f);
        int logical_h = (int)((float)fb_h / sy + 0.5f);
        if (logical_w > 0 && logical_h > 0 &&
            (logical_w != ctx->state_2d.width || logical_h != ctx->state_2d.height)) {
            vio_2d_set_size(&ctx->state_2d, logical_w, logical_h);
        }
        if (ctx->backend->set_viewport) {
            ctx->backend->set_viewport(0, 0, fb_w, fb_h);
        }
        ctx->state_2d.fb_width  = fb_w;
        ctx->state_2d.fb_height = fb_h;
    }

#ifdef HAVE_METAL
    if (strcmp(ctx->backend->name, "metal") == 0) {
        int fb_w = 0, fb_h = 0;
        float sx = 1.0f, sy = 1.0f;
        int have_size = 0;
        if (ctx->window) {
            if (ctx->config.headless) {
                /* Headless renders into a 1:1 offscreen texture (sized from the
                 * logical window size, see vio_metal_setup_context). Use that
                 * same logical size here so state_2d.width == fb_width and the
                 * viewport/scissor scale stays 1 — otherwise the Retina
                 * framebuffer (2x) would scale scissors to 2x screen positions
                 * against a 1x target, clipping content at double coordinates. */
                vio_plat()->get_window_size(ctx->window, &fb_w, &fb_h);
                sx = sy = 1.0f;
            } else {
                vio_plat()->get_framebuffer_size(ctx->window, &fb_w, &fb_h);
                vio_window_content_scale(ctx->window, &sx, &sy);
            }
            have_size = 1;
        }
#ifdef HAVE_IOS
        /* iOS: derive the LOGICAL window size (physical framebuffer / content
         * scale), exactly like the GLFW retina path. The game lays out in
         * logical points and queries vio_window_size for letterboxing; the 2D
         * design space (state_2d.width/height) must match that logical size so
         * the game's screen-space scissor/transform line up, while the
         * viewport renders at full physical resolution for sharpness. */
        vio_ios_get_framebuffer_size(&fb_w, &fb_h);
        if (fb_w > 0 && fb_h > 0) {
            sx = sy = vio_ios_get_content_scale();
            have_size = 1;
        }
#endif
        if (have_size) {
            if (sx <= 0.0f) sx = 1.0f;
            if (sy <= 0.0f) sy = 1.0f;
            int logical_w = (int)((float)fb_w / sx + 0.5f);
            int logical_h = (int)((float)fb_h / sy + 0.5f);
            if (logical_w > 0 && logical_h > 0 &&
                (logical_w != ctx->state_2d.width || logical_h != ctx->state_2d.height)) {
                vio_2d_set_size(&ctx->state_2d, logical_w, logical_h);
            }
            ctx->state_2d.fb_width  = fb_w;
            ctx->state_2d.fb_height = fb_h;
        }
    }
#endif

#if defined(HAVE_D3D11) || defined(HAVE_D3D12)
    if (ctx->window && (strcmp(ctx->backend->name, "d3d11") == 0
                     || strcmp(ctx->backend->name, "d3d12") == 0)) {
        int fb_w, fb_h;
        float sx = 1.0f, sy = 1.0f;
        if (ctx->config.headless) {
            /* Headless: the swapchain IS the offscreen target and must stay at
             * the requested 1:1 size. The hidden GLFW window can be larger than
             * asked (Windows enforces a minimum width on decorated windows — a
             * 32x32 request came back as a 348x32 client area), and resizing
             * the swapchain to it made vio_read_pixels return a 348-wide image
             * that callers indexed as 32 wide: every row after the first was
             * garbage. Same rule the OpenGL / Metal branches above apply. */
            fb_w = ctx->config.width  > 0 ? ctx->config.width  : 800;
            fb_h = ctx->config.height > 0 ? ctx->config.height : 600;
        } else {
            vio_plat()->get_framebuffer_size(ctx->window, &fb_w, &fb_h);
            vio_window_content_scale(ctx->window, &sx, &sy);
        }
        if (sx <= 0.0f) sx = 1.0f;
        if (sy <= 0.0f) sy = 1.0f;
        int logical_w = (int)((float)fb_w / sx + 0.5f);
        int logical_h = (int)((float)fb_h / sy + 0.5f);
        /* Resize swapchain buffers when framebuffer size changed.
         * The backend resize functions are idempotent (early-return on same size). */
        if (fb_w > 0 && fb_h > 0 && ctx->backend->resize) {
            ctx->backend->resize(fb_w, fb_h);
        }
        if (logical_w > 0 && logical_h > 0 &&
            (logical_w != ctx->state_2d.width || logical_h != ctx->state_2d.height)) {
            vio_2d_set_size(&ctx->state_2d, logical_w, logical_h);
        }
        ctx->state_2d.fb_width  = fb_w;
        ctx->state_2d.fb_height = fb_h;
    }
#endif

    vio_2d_begin(&ctx->state_2d);

    /* Bind headless FBO before begin_frame so clear/draw go to offscreen
     * target. The unbind_render_target slot does exactly "bind default FBO
     * and set viewport"; reusing it keeps the dispatch consistent. */
    void *pre_rt = ctx->backend->bound_render_target ? ctx->backend->bound_render_target() : NULL;
    if ((ctx->headless_fbo || pre_rt) && ctx->backend->unbind_render_target) {
        /* A frame that is not presented keeps the capture vio_read_pixels reads. */
        ctx->backend->unbind_render_target(present == VIO_PRESENT_NO ? 0 : ctx->headless_fbo,
            ctx->state_2d.fb_width > 0 ? ctx->state_2d.fb_width : ctx->config.width,
            ctx->state_2d.fb_height > 0 ? ctx->state_2d.fb_height : ctx->config.height);
    }

    if (ctx->backend->begin_frame) {
        ctx->backend->begin_frame();
    }
    /* A target bound before vio_begin, as if bound right after it. */
    if (pre_rt && ctx->backend->bind_render_target) ctx->backend->bind_render_target(pre_rt);

#ifdef HAVE_D3D12
    /* Apply a render-target bind requested before vio_begin(): the command
     * list is now open (begin_frame() reset it), so the deferred bind can
     * finally be recorded. Without this, a pre-begin vio_bind_render_target on
     * D3D12 is dropped and draws hit the swapchain instead of the offscreen
     * target (the warm-render "bind then begin" order). */
    if (strcmp(ctx->backend->name, "d3d12") == 0) {
        vio_d3d12_apply_pending_render_target();
    }

#endif

#ifdef HAVE_D3D11
    /* Re-apply a render-target bind requested before vio_begin() (the
     * warm-render "bind then begin" order). D3D11 is immediate-mode, so the
     * bind was NOT recorded into any command list — instead it was deferred
     * because d3d11_begin_frame() (called just above) unconditionally resets
     * current_rtv = rtv and re-binds the backbuffer, which would clobber a
     * pre-begin offscreen bind. Applying it HERE, after begin_frame(), makes
     * the offscreen redirect survive so the frame's draws hit the offscreen
     * target and d3d11_present() skips Present (current_rtv != rtv) — no
     * visible warm-render flash.
     *
     * STRICT NO-OP on a normal frame: pending_bound_rt is NULL unless an
     * out-of-frame vio_bind_render_target set it, so the guard short-circuits
     * and the immediate-context state is identical to pre-fix. The
     * vio_d3d11.initialized + backend-name guard ensures this never touches a
     * non-D3D11 context. */
    if (strcmp(ctx->backend->name, "d3d11") == 0) {
        vio_d3d11_apply_pending_render_target();
    }

#endif

#ifdef HAVE_VULKAN
    /* Apply a render-target bind requested before vio_begin() (the warm-render
     * "bind then begin" order). begin_frame() above opened the swapchain pass on
     * this frame's command buffer, so the deferred switch can now be recorded.
     *
     * STRICT NO-OP on a normal frame: this block does nothing unless
     * pending_bound_rt is non-NULL (set only by an out-of-frame
     * vio_bind_render_target). On a plain shapes/text frame pending_bound_rt is
     * NULL, the guard short-circuits, and the command stream is byte-identical to
     * pre-Phase-3. The vio_vk.initialized + backend-name guard further ensures
     * this never touches a non-Vulkan context. */
    if (vio_vk.initialized && strcmp(ctx->backend->name, "vulkan") == 0
            && vio_vk.pending_bound_rt) {
        vio_render_target_object *prt =
            (vio_render_target_object *)vio_vk.pending_bound_rt;
        vio_vk.pending_bound_rt = NULL;
        /* m1 — if the deferred RT is invalid or not a Vulkan target, the
         * offscreen pass is never begun, yet vulkan_begin_frame already latched
         * frame_is_offscreen=1 (it keys off pending_bound_rt being non-NULL at
         * begin). The result is a silently-dropped frame: it acquires nothing,
         * draws nothing, presents nothing (end_frame's "if (current_bound_rt)"
         * no-ops the pass-end and the zero-semaphore submit is harmless; present
         * skips). That is SAFE but invisible, so warn — a bound-then-invalidated
         * RT eating a frame is almost always a caller bug. */
        if (!(prt->valid && prt->backend_type == VIO_RT_BACKEND_VULKAN)) {
            php_error_docref(NULL, E_WARNING,
                "vio_begin: pending Vulkan render target is invalid or not a Vulkan target; "
                "this frame renders nothing and is not presented");
        }
        if (prt->valid && prt->backend_type == VIO_RT_BACKEND_VULKAN && vio_vk.in_frame) {
            /* Phase 4: vulkan_begin_frame set vio_vk.frame_is_offscreen=1 for this
             * frame (pending_bound_rt was non-NULL at begin), and crucially did
             * NOT begin the swapchain render pass and did NOT acquire a swapchain
             * image. So begin the OFFSCREEN pass DIRECTLY (no preceding
             * vkCmdEndRenderPass) — using the mid-frame switch
             * vulkan_record_bind_render_target() here would call vkCmdEndRenderPass
             * on a frame with no open pass (a validation error).
             *
             * The frame_is_offscreen guard keeps Phase 3's mid-frame switch path
             * (vulkan_record_bind_render_target) for the hypothetical case where a
             * pending bind coexists with an already-open swapchain pass; with the
             * current flow that path is not reached from here (an in-frame bind
             * records immediately in vio_bind_render_target, never via pending). */
            if (vio_vk.frame_is_offscreen) {
                vulkan_begin_offscreen_render_pass(prt);
            } else {
                vulkan_record_bind_render_target(prt);
            }
        }
    }
#endif

    vio_pending_textures_clear(ctx);
    ctx->in_frame = 1;
}

ZEND_FUNCTION(vio_end)
{
    zval *ctx_zval;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);

    if (!ctx->initialized) {
        php_error_docref(NULL, E_WARNING, "Context is not initialized");
        return;
    }

    if (!ctx->in_frame) {
        php_error_docref(NULL, E_WARNING, "Not in a frame (vio_end called without vio_begin)");
        return;
    }

    if (ctx->backend->end_frame) {
        ctx->backend->end_frame();
    }

    /* A backend with set_frame_present decides in present(); without it a frame
     * that is not presented skips present and the swap. */
    int presents = ctx->frame_present != VIO_PRESENT_NO || ctx->backend->set_frame_present;
    if (ctx->backend->present && presents) {
        ctx->backend->present();
    }

    /* Only OpenGL swaps through the platform; the other backends present themselves
     * (so does a further OpenGL window, from present above) */
    if (ctx->window && !ctx->frame_window && ctx->frame_present != VIO_PRESENT_NO && strcmp(ctx->backend->name, "opengl") == 0) {
        vio_window_swap_buffers(ctx->window);
    }

    vio_pending_textures_clear(ctx);
    ctx->in_frame = 0;
    vio_window_leave(ctx);
}

ZEND_FUNCTION(vio_gpu_flush)
{
    zval *ctx_zval;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);

    if (!ctx->initialized) {
        php_error_docref(NULL, E_WARNING, "Context is not initialized");
        return;
    }

    if (ctx->backend->gpu_flush) {
        ctx->backend->gpu_flush();
    }
}

ZEND_FUNCTION(vio_clear)
{
    zval *ctx_zval;
    double r = 0.1, g = 0.1, b = 0.1, a = 1.0;

    ZEND_PARSE_PARAMETERS_START(1, 5)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_OPTIONAL
        Z_PARAM_DOUBLE(r)
        Z_PARAM_DOUBLE(g)
        Z_PARAM_DOUBLE(b)
        Z_PARAM_DOUBLE(a)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);

    if (ctx->backend && ctx->backend->clear) {
        ctx->backend->clear((float)r, (float)g, (float)b, (float)a);
    }
}

ZEND_FUNCTION(vio_key_pressed)
{
    zval *ctx_zval;
    zend_long key;

    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT(ctx_zval)
        Z_PARAM_LONG(key)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = vio_ctx_target(ctx_zval, 1);
    if (!ctx) RETURN_THROWS();
    if (key >= 0 && key <= VIO_KEY_LAST) {
        RETURN_BOOL(ctx->input.keys[key]);
    }
    RETURN_FALSE;
}

ZEND_FUNCTION(vio_key_just_pressed)
{
    zval *ctx_zval;
    zend_long key;

    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT(ctx_zval)
        Z_PARAM_LONG(key)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = vio_ctx_target(ctx_zval, 1);
    if (!ctx) RETURN_THROWS();
    if (key >= 0 && key <= VIO_KEY_LAST) {
        RETURN_BOOL(ctx->input.keys[key] && !ctx->input.keys_prev[key]);
    }
    RETURN_FALSE;
}

ZEND_FUNCTION(vio_key_released)
{
    zval *ctx_zval;
    zend_long key;

    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT(ctx_zval)
        Z_PARAM_LONG(key)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = vio_ctx_target(ctx_zval, 1);
    if (!ctx) RETURN_THROWS();
    if (key >= 0 && key <= VIO_KEY_LAST) {
        RETURN_BOOL(!ctx->input.keys[key] && ctx->input.keys_prev[key]);
    }
    RETURN_FALSE;
}

/* Cursor coordinates have to arrive in the space vio_window_size describes,
 * because a caller lays its UI out against one and hit-tests it with the other.
 *
 * GLFW's cursor contract differs per platform: on Windows it reports physical
 * pixels, on macOS points, on Linux the same units as glfwGetWindowSize. This
 * used to be handled by dividing by the content scale under _WIN32 only, on the
 * reasoning that the other two already matched the window. They match
 * glfwGetWindowSize — but vio_window_size is NOT glfwGetWindowSize: it returns
 * framebuffer/contentScale. On an X11 desktop at 125 % the window is 1600x900
 * physical pixels with a content scale of 1.25, so vio_window_size says
 * 1280x720 while the cursor kept arriving in 1600x900, putting every click 1.25x
 * too far right and down.
 *
 * So derive the factor instead of special-casing the platform: it is whatever
 * turns a screen coordinate into the logical space, screen/(fb/scale). That
 * reduces to the content scale on Windows (screen == fb), to 1.0 on macOS
 * (screen == fb/scale already), and to the content scale on a scaled X11
 * desktop, which is the case that was broken. */
static double vio_input_logical_scale(vio_context_object *ctx, int horizontal)
{
    /* Headless contexts are 1:1 (vio_content_scale == 1) and injected cursor
     * coordinates are already logical — the monitor DPI of the hidden window
     * must not scale them (15.5 came back as 5.17 on a 300 % display). */
    if (ctx && ctx->window && !ctx->config.headless) {
        int scr_w = 0, scr_h = 0, fb_w = 0, fb_h = 0;
        float sx = 1.0f, sy = 1.0f;

        vio_plat()->get_window_size(ctx->window, &scr_w, &scr_h);
        vio_plat()->get_framebuffer_size(ctx->window, &fb_w, &fb_h);
        vio_window_content_scale(ctx->window, &sx, &sy);

        int scr   = horizontal ? scr_w : scr_h;
        int fb    = horizontal ? fb_w  : fb_h;
        float scale = horizontal ? sx : sy;

        if (scr > 0 && fb > 0 && scale > 0.0f) {
            double logical = (double)fb / (double)scale;
            if (logical > 0.0) return (double)scr / logical;
        }
    }
    (void)ctx;
    (void)horizontal;
    return 1.0;
}

static double vio_input_logical_scale_x(vio_context_object *ctx)
{
    return vio_input_logical_scale(ctx, 1);
}

static double vio_input_logical_scale_y(vio_context_object *ctx)
{
    return vio_input_logical_scale(ctx, 0);
}

ZEND_FUNCTION(vio_mouse_position)
{
    zval *ctx_zval;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT(ctx_zval)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = vio_ctx_target(ctx_zval, 1);
    if (!ctx) RETURN_THROWS();
    double sx = vio_input_logical_scale_x(ctx);
    double sy = vio_input_logical_scale_y(ctx);
    array_init(return_value);
    add_next_index_double(return_value, ctx->input.mouse_x / sx);
    add_next_index_double(return_value, ctx->input.mouse_y / sy);
}

ZEND_FUNCTION(vio_mouse_delta)
{
    zval *ctx_zval;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT(ctx_zval)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = vio_ctx_target(ctx_zval, 1);
    if (!ctx) RETURN_THROWS();
    double sx = vio_input_logical_scale_x(ctx);
    double sy = vio_input_logical_scale_y(ctx);
    array_init(return_value);
    add_next_index_double(return_value, (ctx->input.mouse_x - ctx->input.mouse_prev_x) / sx);
    add_next_index_double(return_value, (ctx->input.mouse_y - ctx->input.mouse_prev_y) / sy);
}

ZEND_FUNCTION(vio_mouse_button)
{
    zval *ctx_zval;
    zend_long button;

    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT(ctx_zval)
        Z_PARAM_LONG(button)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = vio_ctx_target(ctx_zval, 1);
    if (!ctx) RETURN_THROWS();
    if (button >= 0 && button <= VIO_MOUSE_LAST) {
        RETURN_BOOL(ctx->input.mouse_buttons[button]);
    }
    RETURN_FALSE;
}

ZEND_FUNCTION(vio_mouse_scroll)
{
    zval *ctx_zval;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT(ctx_zval)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = vio_ctx_target(ctx_zval, 1);
    if (!ctx) RETURN_THROWS();
    array_init(return_value);
    add_next_index_double(return_value, ctx->input.scroll_x);
    add_next_index_double(return_value, ctx->input.scroll_y);
}

ZEND_FUNCTION(vio_touch_count)
{
    zval *ctx_zval;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT(ctx_zval)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = vio_ctx_target(ctx_zval, 1);
    if (!ctx) RETURN_THROWS();
    RETURN_LONG((zend_long)ctx->input.touch_count);
}

/*
 * vio_touch_get(VioContext $ctx, int $idx): ?array
 *
 * Returns the touch at the *active* index $idx, where active touches are
 * compacted to indices 0..touch_count-1 (inactive slots are skipped).
 * Returns null when $idx is out of range.
 *
 * Touch positions are reported in logical (post-DPI) coordinates, matching
 * the existing vio_mouse_position contract.
 *
 * Shape: ['id' => int, 'x' => float, 'y' => float, 'phase' => int,
 *         'delta_x' => float, 'delta_y' => float]
 */
ZEND_FUNCTION(vio_touch_get)
{
    zval *ctx_zval;
    zend_long idx;

    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT(ctx_zval)
        Z_PARAM_LONG(idx)
    ZEND_PARSE_PARAMETERS_END();

    if (idx < 0) RETURN_NULL();

    vio_context_object *ctx = vio_ctx_target(ctx_zval, 1);
    if (!ctx) RETURN_THROWS();

    /* Touch coordinates are stored in logical window points (the iOS view
     * delivers points; GLFW would deliver logical too), the same space as
     * vio_mouse_position. Divide by the logical scale for parity with the
     * mouse API (1.0 on iOS, content-scale on Win V2-DPI). */
    double sx = vio_input_logical_scale_x(ctx);
    double sy = vio_input_logical_scale_y(ctx);

    /* Walk active slots, count up to idx */
    int seen = -1;
    for (int i = 0; i < VIO_MAX_TOUCHES; i++) {
        vio_touch *t = &ctx->input.touches[i];
        if (t->id == 0) continue;
        seen++;
        if (seen == idx) {
            array_init(return_value);
            add_assoc_long(return_value,   "id",      (zend_long)t->id);
            add_assoc_double(return_value, "x",       t->x / sx);
            add_assoc_double(return_value, "y",       t->y / sy);
            add_assoc_long(return_value,   "phase",   (zend_long)t->phase);
            add_assoc_double(return_value, "delta_x", (t->x - t->prev_x) / sx);
            add_assoc_double(return_value, "delta_y", (t->y - t->prev_y) / sy);
            return;
        }
    }

    RETURN_NULL();
}

/*
 * vio_touch_inject(VioContext $ctx, int $id, int $phase, float $x, float $y): bool
 *
 * Synthetic touch injection for testing and headless replays. Backends
 * push touches through C calls; this PHP entry-point lets test runners
 * simulate the same path without a window.
 *
 * Coordinates are in framebuffer pixels (the same space that the GLFW
 * cursor_pos callback uses). Tests in logical points should multiply by
 * the content scale themselves.
 *
 * Returns true on success, false when the phase is invalid or the touch
 * array is full (BEGAN with no free slot).
 */
ZEND_FUNCTION(vio_touch_inject)
{
    zval *ctx_zval;
    zend_long id, phase;
    double x = 0.0, y = 0.0;

    ZEND_PARSE_PARAMETERS_START(3, 5)
        Z_PARAM_OBJECT(ctx_zval)
        Z_PARAM_LONG(id)
        Z_PARAM_LONG(phase)
        Z_PARAM_OPTIONAL
        Z_PARAM_DOUBLE(x)
        Z_PARAM_DOUBLE(y)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = vio_ctx_target(ctx_zval, 1);
    if (!ctx) RETURN_THROWS();
    unsigned long long uid = (unsigned long long)id;

    switch (phase) {
        case VIO_TOUCH_BEGAN:
            RETURN_BOOL(vio_input_touch_began(&ctx->input, uid, x, y) >= 0);
        case VIO_TOUCH_MOVED:
            vio_input_touch_moved(&ctx->input, uid, x, y);
            RETURN_TRUE;
        case VIO_TOUCH_ENDED:
            vio_input_touch_ended(&ctx->input, uid);
            RETURN_TRUE;
        case VIO_TOUCH_CANCELLED:
            vio_input_touch_cancelled(&ctx->input, uid);
            RETURN_TRUE;
        default:
            RETURN_FALSE;
    }
}

ZEND_FUNCTION(vio_set_cursor_mode)
{
    zval *ctx_zval;
    zend_long mode;

    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT(ctx_zval)
        Z_PARAM_LONG(mode)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = vio_ctx_target(ctx_zval, 1);
    if (!ctx) RETURN_THROWS();

    /* VIO_CURSOR_NORMAL (0) / DISABLED (1, raw motion where available) / HIDDEN (2) */
    if (ctx->window) {
        vio_plat()->set_cursor_mode(ctx->window, mode == 1 ? VIO_PLATFORM_CURSOR_DISABLED
                                               : mode == 2 ? VIO_PLATFORM_CURSOR_HIDDEN : VIO_PLATFORM_CURSOR_NORMAL);
    }
}

ZEND_FUNCTION(vio_on_key)
{
    zval *ctx_zval;
    zval *callback;

    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT(ctx_zval)
        Z_PARAM_ZVAL(callback)
    ZEND_PARSE_PARAMETERS_END();

    if (!zend_is_callable(callback, 0, NULL)) {
        php_error_docref(NULL, E_WARNING, "Expected callable for key callback");
        return;
    }

    vio_context_object *ctx = vio_ctx_target(ctx_zval, 1);
    if (!ctx) RETURN_THROWS();

    if (ctx->input.has_key_callback) {
        zval_ptr_dtor(&ctx->input.on_key_callback);
    }
    ZVAL_COPY(&ctx->input.on_key_callback, callback);
    ctx->input.has_key_callback = 1;
}

ZEND_FUNCTION(vio_on_resize)
{
    zval *ctx_zval;
    zval *callback;

    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT(ctx_zval)
        Z_PARAM_ZVAL(callback)
    ZEND_PARSE_PARAMETERS_END();

    if (!zend_is_callable(callback, 0, NULL)) {
        php_error_docref(NULL, E_WARNING, "Expected callable for resize callback");
        return;
    }

    vio_context_object *ctx = vio_ctx_target(ctx_zval, 1);
    if (!ctx) RETURN_THROWS();

    if (ctx->input.has_resize_callback) {
        zval_ptr_dtor(&ctx->input.on_resize_callback);
    }
    ZVAL_COPY(&ctx->input.on_resize_callback, callback);
    ctx->input.has_resize_callback = 1;
}

ZEND_FUNCTION(vio_on_char)
{
    zval *ctx_zval;
    zval *callback;

    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT(ctx_zval)
        Z_PARAM_ZVAL(callback)
    ZEND_PARSE_PARAMETERS_END();

    if (!zend_is_callable(callback, 0, NULL)) {
        php_error_docref(NULL, E_WARNING, "Expected callable for char callback");
        return;
    }

    vio_context_object *ctx = vio_ctx_target(ctx_zval, 1);
    if (!ctx) RETURN_THROWS();

    if (ctx->input.has_char_callback) {
        zval_ptr_dtor(&ctx->input.on_char_callback);
    }
    ZVAL_COPY(&ctx->input.on_char_callback, callback);
    ctx->input.has_char_callback = 1;
}

ZEND_FUNCTION(vio_chars_typed)
{
    zval *ctx_zval;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT(ctx_zval)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = vio_ctx_target(ctx_zval, 1);
    if (!ctx) RETURN_THROWS();

    RETURN_STRINGL(ctx->input.char_buffer, ctx->input.char_buffer_len);
}

/*
 * vio_ime_backspaces(VioContext $ctx): int
 *
 * Number of soft-keyboard backspaces since the last call (read-and-clear).
 * Non-zero only on iOS, where the on-screen keyboard's delete key feeds them
 * in; 0 on desktop (physical Backspace flows through the key API instead).
 */
ZEND_FUNCTION(vio_ime_backspaces)
{
    zval *ctx_zval;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT(ctx_zval)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = vio_ctx_target(ctx_zval, 1);
    if (!ctx) RETURN_THROWS();
    RETURN_LONG((zend_long) vio_input_take_ime_backspaces(&ctx->input));
}

/*
 * vio_clipboard_get(): string
 * vio_clipboard_set(string $text): bool
 *
 * Process-wide UTF-8 clipboard. The active platform's system clipboard when
 * it has one (clipboard_* slots); otherwise - null platform, Wayland, iOS,
 * no display yet - a process-local clipboard, so set/get still round-trip.
 */
static char *vio_clipboard_local = NULL;

static void vio_clipboard_local_store(const char *text)
{
    size_t n = strlen(text);
    char *copy = (char *)malloc(n + 1);
    if (!copy) return;
    memcpy(copy, text, n + 1);
    free(vio_clipboard_local);
    vio_clipboard_local = copy;
}

static void vio_clipboard_shutdown(void)
{
    free(vio_clipboard_local);
    vio_clipboard_local = NULL;
}

ZEND_FUNCTION(vio_clipboard_get)
{
    ZEND_PARSE_PARAMETERS_NONE();

    const vio_platform *plat = vio_plat();
    char *text = NULL;
    if (plat->clipboard_get && plat->clipboard_get(&text)) {
        if (!text) RETURN_EMPTY_STRING();
        RETVAL_STRING(text);
        free(text);
        return;
    }
    if (vio_clipboard_local) RETURN_STRING(vio_clipboard_local);
    RETURN_EMPTY_STRING();
}

ZEND_FUNCTION(vio_clipboard_set)
{
    char *text;
    size_t text_len;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_STRING(text, text_len)
    ZEND_PARSE_PARAMETERS_END();

    (void) text_len;   /* C-string semantics: ends at the first NUL */
    const vio_platform *plat = vio_plat();
    vio_clipboard_local_store(text);
    if (plat->clipboard_set) plat->clipboard_set(text);
    RETURN_TRUE;
}

/*
 * vio_key_name(int $key): ?string
 *
 * The character printable key $key types in the current keyboard layout,
 * lower case, without modifiers (glfwGetKeyName semantics). VIO_KEY_* name
 * physical positions after the US layout; this maps them back to what the
 * keycap says - e.g. VIO_KEY_Y is "z" on a German layout, so Ctrl+Z
 * shortcuts can follow the layout. null for non-printable keys, dead keys
 * and when the platform does not know the layout (null, Wayland, iOS).
 */
ZEND_FUNCTION(vio_key_name)
{
    zend_long key;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_LONG(key)
    ZEND_PARSE_PARAMETERS_END();

    /* printable keys only: SPACE .. WORLD_2 and the keypad digits/operators */
    if (!((key >= VIO_KEY_SPACE && key <= 162) || (key >= VIO_KEY_KP_0 && key <= VIO_KEY_KP_EQUAL))) {
        RETURN_NULL();
    }
    const vio_platform *plat = vio_plat();
    const char *name = plat->key_name ? plat->key_name((int) key) : NULL;
    if (!name || !*name) RETURN_NULL();
    RETURN_STRING(name);
}

/*
 * vio_keyboard_show(VioContext $ctx): void
 * vio_keyboard_hide(VioContext $ctx): void
 *
 * Show / hide the on-screen keyboard. No-op on desktop (physical keyboard);
 * on iOS this toggles the render view's first-responder status. Call when a
 * text field gains / loses focus.
 */
ZEND_FUNCTION(vio_keyboard_show)
{
    zval *ctx_zval;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
    ZEND_PARSE_PARAMETERS_END();

    (void) ctx_zval;
#ifdef HAVE_IOS
    vio_ios_keyboard_show();
#endif
}

ZEND_FUNCTION(vio_keyboard_hide)
{
    zval *ctx_zval;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
    ZEND_PARSE_PARAMETERS_END();

    (void) ctx_zval;
#ifdef HAVE_IOS
    vio_ios_keyboard_hide();
#endif
}

ZEND_FUNCTION(vio_toggle_fullscreen)
{
    zval *ctx_zval;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    if (!ctx->window) return;

    const vio_platform *plat = vio_plat();
    if (plat->window_monitor(ctx->window) >= 0) {
        /* Currently fullscreen -> go windowed */
        plat->set_window_monitor(ctx->window, -1,
            100, 100, ctx->config.width, ctx->config.height, VIO_PLATFORM_DONT_CARE);
    } else {
        /* Currently windowed -> go fullscreen */
        vio_monitor_desc md;
        int primary = plat->primary_monitor();
        if (primary >= 0 && plat->monitor_desc(primary, &md) == 0) {
            plat->set_window_monitor(ctx->window, primary,
                0, 0, md.mode.width, md.mode.height, md.mode.refresh_hz);
        }
    }
}

ZEND_FUNCTION(vio_set_title)
{
    zval *ctx_zval;
    zend_string *title;

    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT(ctx_zval)
        Z_PARAM_STR(title)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = vio_ctx_target(ctx_zval, 1);
    if (!ctx) RETURN_THROWS();
    if (!ctx->window) return;

    vio_plat()->set_title(ctx->window, ZSTR_VAL(title));
}

ZEND_FUNCTION(vio_set_borderless)
{
    zval *ctx_zval;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    if (!ctx->window) return;
    const vio_platform *plat = vio_plat();

    /* Capture the current windowed rect (only when we're actually a normal
     * window, not already fullscreen or maximized) so vio_set_windowed can
     * return to it. */
    if (plat->window_monitor(ctx->window) < 0
        && !plat->get_attrib(ctx->window, VIO_WINDOW_MAXIMIZED)) {
        plat->get_window_pos(ctx->window, &ctx->saved_win_x, &ctx->saved_win_y);
        plat->get_window_size(ctx->window, &ctx->saved_win_w, &ctx->saved_win_h);
        ctx->has_saved_win_geometry = 1;
    }

    plat->set_attrib(ctx->window, VIO_WINDOW_DECORATED, 0);
    plat->maximize(ctx->window);
}

ZEND_FUNCTION(vio_set_windowed)
{
    zval *ctx_zval;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    if (!ctx->window) return;
    const vio_platform *plat = vio_plat();

    int rx = ctx->has_saved_win_geometry ? ctx->saved_win_x : 100;
    int ry = ctx->has_saved_win_geometry ? ctx->saved_win_y : 100;
    int rw = ctx->has_saved_win_geometry ? ctx->saved_win_w
           : (ctx->config.width  > 0 ? ctx->config.width  : 1280);
    int rh = ctx->has_saved_win_geometry ? ctx->saved_win_h
           : (ctx->config.height > 0 ? ctx->config.height : 720);

    if (plat->window_monitor(ctx->window) >= 0) {
        /* Real (monitor) fullscreen — restoring does NOT exit this.
         * Detach the monitor to return to a windowed rect. Without this the
         * window stays fullscreen and a follow-up glfwSetWindowSize merely
         * switches the fullscreen video mode (the "back to windowed doesn't
         * work" bug). */
        plat->set_window_monitor(ctx->window, -1, rx, ry, rw, rh, VIO_PLATFORM_DONT_CARE);
    } else {
        /* Borderless / maximized — un-maximize, then restore the saved rect. */
        plat->restore(ctx->window);
        if (ctx->has_saved_win_geometry) {
            plat->set_window_size(ctx->window, rw, rh);
            plat->set_window_pos(ctx->window, rx, ry);
        }
    }
    plat->set_attrib(ctx->window, VIO_WINDOW_DECORATED, 1);
}

ZEND_FUNCTION(vio_set_fullscreen)
{
    zval *ctx_zval;
    zend_long monitor_index = -1; /* -1 = primary monitor (default) */
    zend_long req_w = 0;          /* 0 = use the monitor's native mode */
    zend_long req_h = 0;
    zend_long req_refresh = 0;    /* 0 = let the video mode decide */

    ZEND_PARSE_PARAMETERS_START(1, 5)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_OPTIONAL
        Z_PARAM_LONG(monitor_index)
        Z_PARAM_LONG(req_w)
        Z_PARAM_LONG(req_h)
        Z_PARAM_LONG(req_refresh)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    if (!ctx->window) return;
    const vio_platform *plat = vio_plat();

    /* Capture the windowed rect before leaving it so the round-trip back to
     * windowed lands at the same pos/size. */
    if (plat->window_monitor(ctx->window) < 0) {
        plat->get_window_pos(ctx->window, &ctx->saved_win_x, &ctx->saved_win_y);
        plat->get_window_size(ctx->window, &ctx->saved_win_w, &ctx->saved_win_h);
        ctx->has_saved_win_geometry = 1;
    }

    /* Pick the requested monitor by index; fall back to primary for -1 or an
     * out-of-range index (e.g. a monitor that was unplugged since selection). */
    int monitor = (monitor_index >= 0 && monitor_index < plat->monitor_count()) ? (int)monitor_index : plat->primary_monitor();
    vio_monitor_desc md;
    const vio_video_mode *mode = (monitor >= 0 && plat->monitor_desc(monitor, &md) == 0) ? &md.mode : NULL;

    /* A caller-supplied resolution (req_w/req_h > 0) switches the display to
     * that exclusive-fullscreen video mode instead of the native one. Callers
     * are expected to pass a mode enumerated by vio_video_modes(); GLFW picks
     * the closest supported mode if it does not match exactly. Otherwise we
     * keep the native mode. Refresh falls back to the chosen mode's rate, then
     * to the platform's choice. */
    int out_w = (mode ? mode->width : 0);
    int out_h = (mode ? mode->height : 0);
    int out_refresh = (mode ? mode->refresh_hz : VIO_PLATFORM_DONT_CARE);
    if (req_w > 0 && req_h > 0) {
        out_w = (int)req_w;
        out_h = (int)req_h;
        out_refresh = (req_refresh > 0) ? (int)req_refresh : VIO_PLATFORM_DONT_CARE;
    } else if (req_refresh > 0) {
        out_refresh = (int)req_refresh;
    }

    if (monitor >= 0 && out_w > 0 && out_h > 0) {
        plat->set_window_monitor(ctx->window, monitor,
            0, 0, out_w, out_h, out_refresh);
    }
}

/* Report whether the window auto-minimizes when a fullscreen window loses focus.
 * vio forces this OFF at window creation so Print Screen / the snipping tool /
 * alt-tab no longer drops fullscreen players to the desktop; exposed so that
 * behaviour is testable without a visible window and a real focus change. */
ZEND_FUNCTION(vio_get_auto_iconify)
{
    zval *ctx_zval;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    if (ctx->window) {
        RETURN_BOOL(vio_plat()->get_attrib(ctx->window, VIO_WINDOW_AUTO_ICONIFY) != 0);
    }
    /* No window (null backend): report the platforms' default of "on". */
    RETURN_TRUE;
}

ZEND_FUNCTION(vio_window_size)
{
    zval *ctx_zval;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT(ctx_zval)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = vio_ctx_target(ctx_zval, 1);
    if (!ctx) RETURN_THROWS();

    array_init(return_value);
    if (ctx->window) {
        /* Return the LOGICAL window size (framebuffer divided by content
         * scale). This gives a DPI-independent layout space across platforms:
         *   - macOS retina: glfwGetWindowSize is already logical, but
         *     fb/scale yields the same value (e.g. 1600/2 = 800).
         *   - Windows V2-DPI-aware: glfwGetWindowSize returns physical
         *     pixels; fb/scale recovers the logical size (e.g. 3840/3 = 1280).
         *   - DPI-unaware/100% scale: fb/scale equals window size.
         * Games can keep using fixed pixel constants for layout regardless
         * of monitor DPI, while rendering happens at native physical resolution. */
        int fb_w = 0, fb_h = 0;
        float sx = 1.0f, sy = 1.0f;
        if (ctx->config.headless) {
            add_next_index_long(return_value, ctx->config.width);
            add_next_index_long(return_value, ctx->config.height);
            return;
        }
        vio_plat()->get_framebuffer_size(ctx->window, &fb_w, &fb_h);
        vio_window_content_scale(ctx->window, &sx, &sy);
        if (sx <= 0.0f) sx = 1.0f;
        if (sy <= 0.0f) sy = 1.0f;
        int logical_w = (int)((float)fb_w / sx + 0.5f);
        int logical_h = (int)((float)fb_h / sy + 0.5f);
        add_next_index_long(return_value, logical_w);
        add_next_index_long(return_value, logical_h);
        return;
    }
#ifdef HAVE_IOS
    {
        int fb_w = 0, fb_h = 0;
        vio_ios_get_framebuffer_size(&fb_w, &fb_h);
        float scale = vio_ios_get_content_scale();
        if (scale <= 0.0f) scale = 1.0f;
        if (fb_w > 0 && fb_h > 0) {
            add_next_index_long(return_value, (int)((float)fb_w / scale + 0.5f));
            add_next_index_long(return_value, (int)((float)fb_h / scale + 0.5f));
            return;
        }
    }
#endif
    add_next_index_long(return_value, ctx->config.width > 0 ? ctx->config.width : 800);
    add_next_index_long(return_value, ctx->config.height > 0 ? ctx->config.height : 600);
}

/*
 * vio_native_window_handle($ctx): int
 *
 * Returns the platform-native window handle as an integer:
 *   - macOS:   NSWindow* cast to uintptr_t (suitable for php-metal's
 *              Metal\CAMetalLayer::createFromWindow($handle, $device)).
 *   - Windows: HWND cast to uintptr_t.
 *   - Linux:   Window XID cast to uintptr_t.
 *
 * Returns 0 if no window exists, glfw isn't available, or the platform
 * isn't supported. Lets PHP code reuse vio's GLFW window with native
 * graphics SDKs (php-metal, php-d3d11, ...) that bypass the vio
 * rendering pipeline.
 */
ZEND_FUNCTION(vio_native_window_handle)
{
    zval *ctx_zval;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT(ctx_zval)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = vio_ctx_target(ctx_zval, 1);
    if (!ctx) RETURN_THROWS();
    if (!ctx->window) {
        RETURN_LONG(0);
    }

#if defined(__APPLE__)
    RETURN_LONG((zend_long)(uintptr_t)vio_plat()->native_handle(ctx->window, VIO_NATIVE_NSWINDOW));
#elif defined(_WIN32)
    RETURN_LONG((zend_long)(uintptr_t)vio_plat()->native_handle(ctx->window, VIO_NATIVE_HWND));
#elif defined(__linux__)
    {
        /* the X window id, or the wl_surface pointer on Wayland */
        void *h = vio_plat()->native_handle(ctx->window, VIO_NATIVE_XLIB_WINDOW);
        if (!h) h = vio_plat()->native_handle(ctx->window, VIO_NATIVE_WAYLAND_SURFACE);
        RETURN_LONG((zend_long)(uintptr_t)h);
    }
#else
    RETURN_LONG(0);
#endif
}

/* The size, in pixels, of the surface the context draws into — what
 * vio_framebuffer_size reports and what a readback reads.
 *
 * Not ctx->config.width/height: that is the size the window was created with,
 * updated only by vio_set_window_size and in LOGICAL units. A maximised,
 * fullscreen or user-resized window, or any desktop scaled away from 100 %,
 * leaves it behind the real framebuffer. Readback sized from it returned a
 * corner of the frame, or — where the pixels came back larger or smaller than
 * the size handed to the PNG writer — a torn image or a read past the end of
 * the buffer. */
static void vio_surface_size(vio_context_object *ctx, int *out_w, int *out_h)
{
    int w = ctx->config.width > 0 ? ctx->config.width : 800;
    int h = ctx->config.height > 0 ? ctx->config.height : 600;

    /* Headless contexts render into a target sized 1:1 with the requested
     * (logical) size on every backend, whatever the hidden window's Retina
     * framebuffer says — report THAT size, so callers' viewports and readback
     * buffers match the pixels they get. */
    if (!ctx->config.headless) {
        if (ctx->window) {
            /* 0x0 while minimised — reported as such; readback refuses it. */
            vio_plat()->get_framebuffer_size(ctx->window, &w, &h);
        }
#ifdef HAVE_IOS
        if (!ctx->window) {
            int fw = 0, fh = 0;
            vio_ios_get_framebuffer_size(&fw, &fh);
            if (fw > 0 && fh > 0) { w = fw; h = fh; }
        }
#endif
    }

    *out_w = w;
    *out_h = h;
}

ZEND_FUNCTION(vio_framebuffer_size)
{
    zval *ctx_zval;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT(ctx_zval)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = vio_ctx_target(ctx_zval, 1);
    if (!ctx) RETURN_THROWS();

    int w = 0, h = 0;
    vio_surface_size(ctx, &w, &h);

    array_init(return_value);
    add_next_index_long(return_value, w);
    add_next_index_long(return_value, h);
}

ZEND_FUNCTION(vio_content_scale)
{
    zval *ctx_zval;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT(ctx_zval)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = vio_ctx_target(ctx_zval, 1);
    if (!ctx) RETURN_THROWS();

    array_init(return_value);
    /* Headless: the offscreen target is 1:1 with the logical size (see
     * vio_framebuffer_size), so the effective content scale is 1. */
    if (ctx->window && !ctx->config.headless) {
        float sx = 1.0f, sy = 1.0f;
        vio_window_content_scale(ctx->window, &sx, &sy);
        add_next_index_double(return_value, (double)sx);
        add_next_index_double(return_value, (double)sy);
        return;
    }
    add_next_index_double(return_value, 1.0);
    add_next_index_double(return_value, 1.0);
}

ZEND_FUNCTION(vio_monitor_info)
{
    zval *ctx_zval;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
    ZEND_PARSE_PARAMETERS_END();

    (void)ctx_zval; /* monitor info is window-independent; ctx just guards init */

    array_init(return_value);
    vio_monitor_desc md;
    int primary = vio_plat()->primary_monitor();
    if (primary >= 0 && vio_plat()->monitor_desc(primary, &md) == 0) {
        add_assoc_long(return_value, "width", md.mode.width);
        add_assoc_long(return_value, "height", md.mode.height);
        add_assoc_long(return_value, "refresh_rate", md.mode.refresh_hz);
        add_assoc_long(return_value, "work_x", md.work_x);
        add_assoc_long(return_value, "work_y", md.work_y);
        add_assoc_long(return_value, "work_width", md.work_width);
        add_assoc_long(return_value, "work_height", md.work_height);
        add_assoc_double(return_value, "scale_x", (double)md.scale_x);
        add_assoc_double(return_value, "scale_y", (double)md.scale_y);
        add_assoc_string(return_value, "name", md.name);
        return;
    }
    add_assoc_long(return_value, "width", 0);
    add_assoc_long(return_value, "height", 0);
    add_assoc_long(return_value, "refresh_rate", 0);
    add_assoc_long(return_value, "work_x", 0);
    add_assoc_long(return_value, "work_y", 0);
    add_assoc_long(return_value, "work_width", 0);
    add_assoc_long(return_value, "work_height", 0);
    add_assoc_double(return_value, "scale_x", 1.0);
    add_assoc_double(return_value, "scale_y", 1.0);
    add_assoc_string(return_value, "name", "");
}

ZEND_FUNCTION(vio_monitors)
{
    zval *ctx_zval;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
    ZEND_PARSE_PARAMETERS_END();

    (void)ctx_zval;

    array_init(return_value);
    int count = vio_plat()->monitor_count();
    for (int i = 0; i < count; i++) {
        vio_monitor_desc md;
        if (vio_plat()->monitor_desc(i, &md) != 0) continue;

        zval entry;
        array_init(&entry);
        add_assoc_long(&entry, "index", i);
        add_assoc_string(&entry, "name", md.name);
        add_assoc_bool(&entry, "primary", md.primary);
        add_assoc_long(&entry, "x", md.x);
        add_assoc_long(&entry, "y", md.y);
        add_assoc_long(&entry, "width", md.mode.width);
        add_assoc_long(&entry, "height", md.mode.height);
        add_assoc_long(&entry, "refresh_rate", md.mode.refresh_hz);
        add_assoc_long(&entry, "work_x", md.work_x);
        add_assoc_long(&entry, "work_y", md.work_y);
        add_assoc_long(&entry, "work_width", md.work_width);
        add_assoc_long(&entry, "work_height", md.work_height);
        add_assoc_double(&entry, "scale_x", (double)md.scale_x);
        add_assoc_double(&entry, "scale_y", (double)md.scale_y);
        add_next_index_zval(return_value, &entry);
    }
}

ZEND_FUNCTION(vio_video_modes)
{
    zval *ctx_zval;
    zend_long monitor_index = -1; /* -1 = primary monitor (default) */

    ZEND_PARSE_PARAMETERS_START(1, 2)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_OPTIONAL
        Z_PARAM_LONG(monitor_index)
    ZEND_PARSE_PARAMETERS_END();

    (void)ctx_zval;

    array_init(return_value);
    /* Resolve the monitor the same way vio_set_fullscreen does. */
    const vio_platform *plat = vio_plat();
    int monitor = (monitor_index >= 0 && monitor_index < plat->monitor_count()) ? (int)monitor_index : plat->primary_monitor();
    if (monitor < 0) return;

    vio_video_mode modes[512];
    int count = plat->video_modes(monitor, modes, (int)(sizeof(modes) / sizeof(modes[0])));

    /* Modes come sorted ascending and may list the same (width,height,
     * refresh) several times for different bit depths. Collapse duplicates so
     * the picker shows each resolution/refresh combination once. */
    for (int i = 0; i < count; i++) {
        const vio_video_mode *m = &modes[i];
        if (i > 0) {
            const vio_video_mode *p = &modes[i - 1];
            if (p->width == m->width && p->height == m->height
                && p->refresh_hz == m->refresh_hz) {
                continue;
            }
        }
        zval entry;
        array_init(&entry);
        add_assoc_long(&entry, "width", m->width);
        add_assoc_long(&entry, "height", m->height);
        add_assoc_long(&entry, "refresh_rate", m->refresh_hz);
        add_next_index_zval(return_value, &entry);
    }
}

ZEND_FUNCTION(vio_pixel_ratio)
{
    zval *ctx_zval;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT(ctx_zval)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = vio_ctx_target(ctx_zval, 1);
    if (!ctx) RETURN_THROWS();

    if (ctx->window && !ctx->config.headless) {   /* headless targets are 1:1, see vio_framebuffer_size */
        int fb_w = 0, win_w = 0, fb_h = 0, win_h = 0;
        vio_plat()->get_framebuffer_size(ctx->window, &fb_w, &fb_h);
        vio_plat()->get_window_size(ctx->window, &win_w, &win_h);
        if (win_w > 0) {
            RETURN_DOUBLE((double)fb_w / (double)win_w);
        }
    }
    RETURN_DOUBLE(1.0);
}

/* vio_mesh(['adjacency' => true]): turn a triangle list (indices or implicit
 * 0..n-1) into a VIO_TRIANGLES_ADJACENCY index list - per triangle
 * a, n(ab), b, n(bc), c, n(ca), where n(xy) is the vertex of the neighbouring
 * triangle opposite the shared edge. Edges are matched by vertex POSITION (the
 * first 3 floats), so meshes that duplicate vertices per face for their
 * normals / UVs still find their neighbours. An open edge repeats the
 * triangle's own opposite vertex. Returns an emalloc'd list of 2 * tri_index_count
 * indices, or NULL. */
typedef struct { float p[3]; unsigned int idx; } vio_adj_vert;
typedef struct { uint64_t key; unsigned int tri; unsigned int opp; } vio_adj_edge;

static int vio_adj_vert_cmp(const void *a, const void *b)
{
    const vio_adj_vert *x = (const vio_adj_vert *)a, *y = (const vio_adj_vert *)b;
    int c = memcmp(x->p, y->p, sizeof(x->p));
    return c ? c : (x->idx < y->idx ? -1 : x->idx > y->idx);
}

static int vio_adj_edge_cmp(const void *a, const void *b)
{
    const vio_adj_edge *x = (const vio_adj_edge *)a, *y = (const vio_adj_edge *)b;
    if (x->key != y->key) return x->key < y->key ? -1 : 1;
    return x->tri < y->tri ? -1 : x->tri > y->tri;
}

static unsigned int *vio_mesh_build_adjacency(const float *data, int floats_per_vertex, int vertex_count,
                                              const unsigned int *indices, int index_count)
{
    int n = indices ? index_count : vertex_count;
    if (n < 3 || n % 3 != 0 || floats_per_vertex < 3) return NULL;
    int tris = n / 3;
    /* Canonical id per vertex: the smallest index with the same position. */
    vio_adj_vert *verts = emalloc(sizeof(vio_adj_vert) * (size_t)vertex_count);
    unsigned int *canon = emalloc(sizeof(unsigned int) * (size_t)vertex_count);
    for (int v = 0; v < vertex_count; v++) {
        memcpy(verts[v].p, data + (size_t)v * floats_per_vertex, sizeof(verts[v].p));
        verts[v].idx = (unsigned int)v;
    }
    qsort(verts, (size_t)vertex_count, sizeof(vio_adj_vert), vio_adj_vert_cmp);
    for (int v = 0; v < vertex_count; v++) {
        int same = v > 0 && memcmp(verts[v].p, verts[v - 1].p, sizeof(verts[v].p)) == 0;
        canon[verts[v].idx] = same ? canon[verts[v - 1].idx] : verts[v].idx;
    }
    efree(verts);

    /* One record per (triangle, edge), keyed by the unordered canonical pair. */
    vio_adj_edge *edges = emalloc(sizeof(vio_adj_edge) * (size_t)n);
    for (int t = 0; t < tris; t++) {
        for (int e = 0; e < 3; e++) {
            unsigned int i0 = indices ? indices[t * 3 + e] : (unsigned int)(t * 3 + e);
            unsigned int i1 = indices ? indices[t * 3 + (e + 1) % 3] : (unsigned int)(t * 3 + (e + 1) % 3);
            unsigned int i2 = indices ? indices[t * 3 + (e + 2) % 3] : (unsigned int)(t * 3 + (e + 2) % 3);
            if (i0 >= (unsigned int)vertex_count || i1 >= (unsigned int)vertex_count || i2 >= (unsigned int)vertex_count) {
                efree(edges); efree(canon);
                return NULL;
            }
            uint64_t a = canon[i0], b = canon[i1];
            edges[t * 3 + e].key = a < b ? (a << 32) | b : (b << 32) | a;
            edges[t * 3 + e].tri = (unsigned int)t;
            edges[t * 3 + e].opp = i2;
        }
    }
    unsigned int *out = emalloc(sizeof(unsigned int) * (size_t)n * 2);
    for (int t = 0; t < tris; t++) {
        for (int e = 0; e < 3; e++) {
            unsigned int i0 = indices ? indices[t * 3 + e] : (unsigned int)(t * 3 + e);
            out[t * 6 + e * 2]     = i0;
            out[t * 6 + e * 2 + 1] = edges[t * 3 + e].opp;   /* open edge: own opposite vertex */
        }
    }
    /* Pair the records of each shared edge: the neighbour's opposite vertex. */
    qsort(edges, (size_t)n, sizeof(vio_adj_edge), vio_adj_edge_cmp);
    for (int i = 0; i + 1 < n; i++) {
        if (edges[i].key != edges[i + 1].key || edges[i].tri == edges[i + 1].tri) continue;
        for (int k = 0; k < 2; k++) {
            const vio_adj_edge *self = &edges[i + k], *other = &edges[i + 1 - k];
            unsigned int t = self->tri;
            for (int e = 0; e < 3; e++) {
                /* The slot whose stored opposite vertex is this record's. */
                if (out[t * 6 + e * 2 + 1] == self->opp &&
                    (indices ? indices[t * 3 + (e + 2) % 3] : (unsigned int)(t * 3 + (e + 2) % 3)) == self->opp) {
                    out[t * 6 + e * 2 + 1] = other->opp;
                    break;
                }
            }
        }
        i++;   /* a manifold edge has two records; skip the partner */
    }
    efree(edges);
    efree(canon);
    return out;
}

ZEND_FUNCTION(vio_mesh)
{
    zval *ctx_zval;
    HashTable *config_ht;

    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_ARRAY_HT(config_ht)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);

    if (!ctx->initialized) {
        php_error_docref(NULL, E_WARNING, "Context is not initialized");
        RETURN_FALSE;
    }

    /* 'vertices' is a PHP float array, or a string of packed little-endian
     * float32 (pack('g*', ...)), interleaved per 'layout'. The string is read
     * in place: no PHP array and no per-element conversion. */
    zval *vertices_zval = zend_hash_str_find(config_ht, "vertices", sizeof("vertices") - 1);
    int raw_vertices = vertices_zval && Z_TYPE_P(vertices_zval) == IS_STRING;
    if (!vertices_zval || (Z_TYPE_P(vertices_zval) != IS_ARRAY && !raw_vertices)) {
        php_error_docref(NULL, E_WARNING, "vio_mesh requires 'vertices' as an array or a packed float32 string");
        RETURN_FALSE;
    }

    HashTable *vertices_ht = raw_vertices ? NULL : Z_ARRVAL_P(vertices_zval);
    if (raw_vertices && Z_STRLEN_P(vertices_zval) % sizeof(float) != 0) {
        php_error_docref(NULL, E_WARNING, "vio_mesh: raw 'vertices' string length %zu is not a multiple of 4 (float32)", Z_STRLEN_P(vertices_zval));
        RETURN_FALSE;
    }
    size_t vertex_floats = raw_vertices ? Z_STRLEN_P(vertices_zval) / sizeof(float)
                                        : (size_t)zend_hash_num_elements(vertices_ht);
    if (vertex_floats > (size_t)INT_MAX / sizeof(float)) {
        php_error_docref(NULL, E_WARNING, "vio_mesh: vertex data too large");
        RETURN_FALSE;
    }
    int vertex_data_count = (int)vertex_floats;

    if (vertex_data_count == 0) {
        php_error_docref(NULL, E_WARNING, "Vertices array is empty");
        RETURN_FALSE;
    }

    /* Get optional layout */
    zval *layout_zval = zend_hash_str_find(config_ht, "layout", sizeof("layout") - 1);
    int has_colors = 0;
    int floats_per_vertex = 3; /* default: position only (vec3) */

    /* Parsed layout: up to 16 vertex attributes (locations 0-15) */
    #define VIO_MAX_VERTEX_ATTRIBS 16
    typedef struct {
        int location;
        int components;
    } vio_vertex_attrib;
    vio_vertex_attrib parsed_layout[VIO_MAX_VERTEX_ATTRIBS];
    int parsed_layout_count = 0;
    int has_explicit_layout = 0; /* 1 if new dict-style layout was provided */

    if (layout_zval && Z_TYPE_P(layout_zval) == IS_ARRAY) {
        HashTable *layout_ht = Z_ARRVAL_P(layout_zval);
        int layout_count = zend_hash_num_elements(layout_ht);

        /* Detect format: check if first element is an array (new dict-style)
         * or a scalar (old flat-style: [VIO_FLOAT3, VIO_FLOAT4]) */
        zval *first_elem = zend_hash_index_find(layout_ht, 0);
        if (first_elem && Z_TYPE_P(first_elem) == IS_ARRAY) {
            /* New dict-style layout: [['location' => 0, 'components' => 3], ...] */
            has_explicit_layout = 1;
            floats_per_vertex = 0;
            zval *elem;
            ZEND_HASH_FOREACH_VAL(layout_ht, elem) {
                if (Z_TYPE_P(elem) != IS_ARRAY || parsed_layout_count >= VIO_MAX_VERTEX_ATTRIBS) {
                    continue;
                }
                HashTable *attr_ht = Z_ARRVAL_P(elem);
                zval *loc_zval = zend_hash_str_find(attr_ht, "location", sizeof("location") - 1);
                zval *comp_zval = zend_hash_str_find(attr_ht, "components", sizeof("components") - 1);

                int location = loc_zval ? (int)zval_get_long(loc_zval) : parsed_layout_count;
                int components = comp_zval ? (int)zval_get_long(comp_zval) : 3;

                /* Fallback: derive components from 'type' if 'components' not given */
                if (!comp_zval) {
                    zval *type_zval = zend_hash_str_find(attr_ht, "type", sizeof("type") - 1);
                    if (type_zval) {
                        int fmt = (int)zval_get_long(type_zval);
                        switch (fmt) {
                            case VIO_FLOAT1: components = 1; break;
                            case VIO_FLOAT2: components = 2; break;
                            case VIO_FLOAT3: components = 3; break;
                            case VIO_FLOAT4: components = 4; break;
                        }
                    }
                }

                if (location < 0 || location >= VIO_MAX_VERTEX_ATTRIBS) {
                    php_error_docref(NULL, E_WARNING, "Vertex attribute location %d out of range (0-%d)", location, VIO_MAX_VERTEX_ATTRIBS - 1);
                    continue;
                }
                if (components < 1 || components > 4) {
                    php_error_docref(NULL, E_WARNING, "Vertex attribute components must be 1-4, got %d", components);
                    continue;
                }

                parsed_layout[parsed_layout_count].location = location;
                parsed_layout[parsed_layout_count].components = components;
                parsed_layout_count++;
                floats_per_vertex += components;
            } ZEND_HASH_FOREACH_END();
        } else {
            /* Old flat-style layout: [VIO_FLOAT3, VIO_FLOAT4, ...] — attributes at
             * sequential locations 0, 1, 2... It is an explicit layout too: the
             * backend must receive EVERY attribute, not just position (OpenGL
             * used to get a position-only layout here, so a [FLOAT3, FLOAT2]
             * mesh sampled with constant UVs; Metal/D3D derive the layout from
             * shader reflection and were unaffected). */
            has_explicit_layout = 1;
            floats_per_vertex = 0;
            zval *elem;
            ZEND_HASH_FOREACH_VAL(layout_ht, elem) {
                int fmt = (int)zval_get_long(elem);
                int components;
                switch (fmt) {
                    case VIO_FLOAT1: components = 1; break;
                    case VIO_FLOAT2: components = 2; break;
                    case VIO_FLOAT3: components = 3; break;
                    case VIO_FLOAT4: components = 4; break;
                    default: components = 3; break;
                }
                floats_per_vertex += components;
                if (parsed_layout_count < VIO_MAX_VERTEX_ATTRIBS) {
                    parsed_layout[parsed_layout_count].location = parsed_layout_count;
                    parsed_layout[parsed_layout_count].components = components;
                    parsed_layout_count++;
                }
            } ZEND_HASH_FOREACH_END();

            /* If layout has 2 entries and second is FLOAT4, assume colors */
            if (layout_count >= 2) {
                has_colors = 1;
            }
        }
    }

    if (floats_per_vertex <= 0) {
        php_error_docref(NULL, E_WARNING, "vio_mesh: 'layout' has no usable vertex attribute");
        RETURN_FALSE;
    }
    if (raw_vertices && vertex_data_count % floats_per_vertex != 0) {
        php_error_docref(NULL, E_WARNING, "vio_mesh: raw 'vertices' hold %d floats, not a multiple of the layout's %d floats per vertex",
                         vertex_data_count, floats_per_vertex);
        RETURN_FALSE;
    }
    int vertex_count = vertex_data_count / floats_per_vertex;

    /* A float array is converted into a temporary; a raw string is used in
     * place (the backends copy it into GPU memory, nothing keeps the pointer). */
    float *data;
    zval *val;
    if (raw_vertices) {
        data = (float *)Z_STRVAL_P(vertices_zval);
    } else {
        data = emalloc(sizeof(float) * vertex_data_count);
        int i = 0;
        ZEND_HASH_FOREACH_VAL(vertices_ht, val) {
            data[i++] = (float)zval_get_double(val);
        } ZEND_HASH_FOREACH_END();
    }

    /* Optional indices: a PHP int array, or a string of packed little-endian
     * uint16 / uint32 ('index_type' => VIO_INDEX_UINT16 | VIO_INDEX_UINT32,
     * default uint32; the bytes are taken as packed). */
    zval *indices_zval = zend_hash_str_find(config_ht, "indices", sizeof("indices") - 1);
    unsigned int *indices = NULL;
    int index_count = 0;
    const char *raw_index_bytes = NULL;   /* string indices, used in place unless a uint32 copy is needed */
    int raw_index_width = 0;

    if (indices_zval && Z_TYPE_P(indices_zval) == IS_STRING) {
        zval *width_zval = zend_hash_str_find(config_ht, "index_type", sizeof("index_type") - 1);
        zend_long width = width_zval ? zval_get_long(width_zval) : 4;
        const char *problem = NULL;
        if (width != 2 && width != 4) {
            problem = "'index_type' of a raw 'indices' string must be VIO_INDEX_UINT16 or VIO_INDEX_UINT32";
        } else if (Z_STRLEN_P(indices_zval) % (size_t)width != 0) {
            problem = "raw 'indices' length is not a multiple of the index width";
        } else if (Z_STRLEN_P(indices_zval) / (size_t)width > (size_t)INT_MAX / 8) {
            problem = "index data too large";
        }
        if (problem) {
            php_error_docref(NULL, E_WARNING, "vio_mesh: %s", problem);
            if (!raw_vertices) efree(data);
            RETURN_FALSE;
        }
        raw_index_width = (int)width;
        index_count = (int)(Z_STRLEN_P(indices_zval) / (size_t)width);
        raw_index_bytes = Z_STRVAL_P(indices_zval);

        /* Checked once here: an out-of-range index reads past the vertex buffer
         * on the GPU. Adjacency and ray tracing work on a uint32 copy; widen
         * only then. */
        zval *adj_probe = zend_hash_str_find(config_ht, "adjacency", sizeof("adjacency") - 1);
        int needs_u32 = (adj_probe && zend_is_true(adj_probe))
            || (floats_per_vertex >= 3 && ctx->backend->supports_feature
                && (ctx->backend->supports_feature(VIO_FEATURE_RAY_QUERY) || ctx->backend->supports_feature(VIO_FEATURE_RAYTRACING)));
        if (needs_u32 && index_count > 0) {
            indices = emalloc(sizeof(unsigned int) * (size_t)index_count);
        }
        for (int k = 0; k < index_count; k++) {
            unsigned int v;
            if (raw_index_width == 2) {
                uint16_t narrow;
                memcpy(&narrow, raw_index_bytes + (size_t)k * 2, 2);
                v = narrow;
            } else {
                memcpy(&v, raw_index_bytes + (size_t)k * 4, 4);
            }
            if (v >= (unsigned int)vertex_count) {
                php_error_docref(NULL, E_WARNING, "vio_mesh: raw index %u at position %d is out of range (%d vertices)", v, k, vertex_count);
                if (indices) efree(indices);
                if (!raw_vertices) efree(data);
                RETURN_FALSE;
            }
            if (indices) indices[k] = v;
        }
        if (indices) raw_index_bytes = NULL;
    } else if (indices_zval && Z_TYPE_P(indices_zval) == IS_ARRAY) {
        HashTable *indices_ht = Z_ARRVAL_P(indices_zval);
        index_count = zend_hash_num_elements(indices_ht);
        indices = emalloc(sizeof(unsigned int) * index_count);
        int j = 0;
        ZEND_HASH_FOREACH_VAL(indices_ht, val) {
            indices[j++] = (unsigned int)zval_get_long(val);
        } ZEND_HASH_FOREACH_END();
    }

    zval *adj_zval = zend_hash_str_find(config_ht, "adjacency", sizeof("adjacency") - 1);
    if (adj_zval && zend_is_true(adj_zval)) {
        unsigned int *adj = vio_mesh_build_adjacency(data, floats_per_vertex, vertex_count, indices, index_count);
        if (!adj) {
            php_error_docref(NULL, E_WARNING, "vio_mesh: 'adjacency' needs a triangle list (3 indices / vertices per triangle, in range)");
            if (!raw_vertices) efree(data);
            if (indices) efree(indices);
            RETURN_FALSE;
        }
        index_count = (indices ? index_count : vertex_count) * 2;
        if (indices) efree(indices);
        indices = adj;
    }

    /* Index width (GAP-PHASE5 Block 2): 16-bit when every index fits, which
     * halves index bandwidth for the typical mesh; 'index_type' =>
     * VIO_INDEX_UINT32 forces the wide form (e.g. a mesh that is patched later). */
    int index_bytes = 0;
    uint16_t *indices16 = NULL;
    const void *index_data = indices;
    if (raw_index_bytes && index_count > 0) {
        index_bytes = raw_index_width;   /* a raw string keeps the width it was packed in */
        index_data = raw_index_bytes;
    } else if (indices && index_count > 0) {
        index_bytes = 4;
        unsigned int max_index = 0;
        for (int k = 0; k < index_count; k++) if (indices[k] > max_index) max_index = indices[k];
        zval *it = zend_hash_str_find(config_ht, "index_type", sizeof("index_type") - 1);
        int forced = it ? (int)zval_get_long(it) : 0;
        if (raw_index_width == 4) forced = 4;   /* ... also when it was widened for adjacency / ray tracing */
        if (forced != 4 && max_index < 65536) {
            indices16 = emalloc(sizeof(uint16_t) * index_count);
            for (int k = 0; k < index_count; k++) indices16[k] = (uint16_t)indices[k];
            index_data = indices16;
            index_bytes = 2;
        }
    }

    /* Create VioMesh object */
    zval mesh_zval;
    object_init_ex(&mesh_zval, vio_mesh_ce);
    vio_mesh_object *mesh = Z_VIO_MESH_P(&mesh_zval);

    mesh->vertex_count = vertex_count;
    mesh->index_count  = index_count;
    mesh->index_bytes  = index_bytes;
    mesh->has_colors   = has_colors;
    mesh->stride       = floats_per_vertex * sizeof(float);
    mesh->backend      = ctx->backend;

    /* Ray tracing: keep the positions (the first three floats of a vertex,
     * location 0) and the indices for vio_acceleration_structure(). */
    if (floats_per_vertex >= 3 && vertex_count > 0 && ctx->backend->supports_feature
        && (ctx->backend->supports_feature(VIO_FEATURE_RAY_QUERY) || ctx->backend->supports_feature(VIO_FEATURE_RAYTRACING))) {
        mesh->rt_positions = emalloc(sizeof(float) * 3 * (size_t)vertex_count);
        for (int v = 0; v < vertex_count; v++) memcpy(&mesh->rt_positions[v * 3], &data[v * floats_per_vertex], sizeof(float) * 3);
        if (indices && index_count > 0) {
            mesh->rt_indices = emalloc(sizeof(uint32_t) * (size_t)index_count);
            for (int k = 0; k < index_count; k++) mesh->rt_indices[k] = (uint32_t)indices[k];
            mesh->rt_index_count = index_count;
        }
    }

    /* Normalize the layout into a backend-agnostic array so create_mesh can
     * do one straight glVertexAttribPointer-loop without re-deriving the
     * legacy "pos-only" / "pos+color" shapes inside the backend. */
    vio_mesh_attrib normalized_layout[VIO_MAX_VERTEX_ATTRIBS];
    int normalized_layout_count = 0;
    for (int l = 0; l < VIO_MESH_MAX_LOCATIONS; l++) mesh->layout.offset[l] = -1;
    mesh->layout.key = 0;
    if (has_explicit_layout && parsed_layout_count > 0) {
        int offset = 0;
        for (int a = 0; a < parsed_layout_count; a++) {
            normalized_layout[a].location   = parsed_layout[a].location;
            normalized_layout[a].components = parsed_layout[a].components;
            normalized_layout[a].offset     = offset * (int)sizeof(float);
            offset += parsed_layout[a].components;
        }
        normalized_layout_count = parsed_layout_count;
        /* FNV-1a over (location, offset); never 0, which means "no layout". */
        uint32_t h = 2166136261u;
        for (int a = 0; a < parsed_layout_count; a++) {
            int loc = normalized_layout[a].location;
            if (loc < 0 || loc >= VIO_MESH_MAX_LOCATIONS) continue;
            mesh->layout.offset[loc] = (int16_t)normalized_layout[a].offset;
            h = (h ^ (uint32_t)loc) * 16777619u;
            h = (h ^ (uint32_t)normalized_layout[a].offset) * 16777619u;
        }
        h = (h ^ (uint32_t)mesh->stride) * 16777619u;
        mesh->layout.key = h ? h : 1u;
    } else if (has_colors && floats_per_vertex >= 7) {
        normalized_layout[0] = (vio_mesh_attrib){0, 3, 0};
        normalized_layout[1] = (vio_mesh_attrib){1, 4, 3 * (int)sizeof(float)};
        normalized_layout_count = 2;
    } else {
        normalized_layout[0] = (vio_mesh_attrib){0, 3, 0};
        normalized_layout_count = 1;
    }

    if (ctx->backend->create_mesh) {
        ctx->backend->create_mesh(mesh,
            data, (int)(sizeof(float) * vertex_data_count), mesh->stride,
            normalized_layout, normalized_layout_count,
            index_data, index_count, index_bytes);
    }

    /* Backend buffer creation (D3D11/D3D12/Vulkan) */
    if (strcmp(ctx->backend->name, "opengl") != 0 && ctx->backend->create_buffer) {
        /* Vertex buffer */
        vio_buffer_desc vb_desc = {0};
        vb_desc.type = VIO_BUFFER_VERTEX;
        vb_desc.data = data;
        vb_desc.size = sizeof(float) * vertex_data_count;
        mesh->backend_vb = ctx->backend->create_buffer(&vb_desc);

        /* Index buffer */
        if (index_data && index_count > 0) {
            vio_buffer_desc ib_desc = {0};
            ib_desc.type = VIO_BUFFER_INDEX;
            ib_desc.data = index_data;
            ib_desc.size = (size_t)index_bytes * (size_t)index_count;
            mesh->backend_ib = ctx->backend->create_buffer(&ib_desc);
        }
    }

    if (!raw_vertices) {
        efree(data);
    }
    if (indices) {
        efree(indices);
    }
    if (indices16) {
        efree(indices16);
    }

    RETURN_COPY_VALUE(&mesh_zval);
}

/* Bytes per index of a mesh's index buffer: 2 (uint16), 4 (uint32) or 0 for an
 * unindexed mesh. Diagnostic for callers / tests; draws pick the format themselves. */
ZEND_FUNCTION(vio_mesh_index_bytes)
{
    zval *mesh_zval;
    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT_OF_CLASS(mesh_zval, vio_mesh_ce)
    ZEND_PARSE_PARAMETERS_END();
    vio_mesh_object *mesh = Z_VIO_MESH_P(mesh_zval);
    RETURN_LONG(mesh->index_count > 0 ? mesh->index_bytes : 0);
}

/* Shared draw core: record ONE mesh draw onto the open frame command list.
 * Extracted from vio_draw so the single-draw entry point AND vio_submit_batch
 * issue byte-identical GPU commands (the same per-draw cbuffer slice + root-CBV
 * bind + draw_indexed path, on every backend). The bound pipeline's shader is
 * read from ctx->bound_shader_object, so the caller MUST have bound a pipeline.
 * Caller guarantees ctx is initialized + in_frame and mesh is non-NULL. */
static void vio_flush_pending_textures(vio_context_object *ctx);
static void vio_pending_textures_clear(vio_context_object *ctx);

/* Push pending vio_set_uniform writes into the bound shader's backend
 * cbuffers and bind them for the next draw. On D3D12 every draw gets its own
 * 256-byte slice of the per-frame cbuffer heap + root CBV — the SAME code must
 * run for vio_draw, vio_draw_instanced and vio_draw_instanced_from_buffer;
 * the latter used to skip the root-CBV bind, so a vertex shader with any
 * uniform read an unset root descriptor (device removed). */
/* ── Submit-path profiling (debug build only: -DVIO_PROFILE_SUBMIT) ──────────
 * QueryPerformanceCounter sections around the pieces of the draw path, summed
 * per category and exposed as vio_profile_submit() (returns and resets them).
 * The timers cost ~25 ns each, so the absolute numbers are inflated against an
 * un-instrumented build; use them for the RELATIVE split. Not compiled by default. */
#ifdef VIO_PROFILE_SUBMIT
enum {
    VIO_PROF_DI_TOTAL, VIO_PROF_DI_TEX, VIO_PROF_DI_LAYOUT, VIO_PROF_DI_RESOLVE, VIO_PROF_DI_COPY,
    VIO_PROF_DI_CB, VIO_PROF_DI_IA, VIO_PROF_DI_SRV, VIO_PROF_DI_DRAW,
    VIO_PROF_D_TOTAL, VIO_PROF_D_TEX, VIO_PROF_D_LAYOUT, VIO_PROF_D_CB, VIO_PROF_D_DRAW,
    VIO_PROF_UNIFORM, VIO_PROF_BIND_PIPE, VIO_PROF_BIND_TEX,
    VIO_PROF_COUNT
};
static const char *const vio_prof_names[VIO_PROF_COUNT] = {
    "draw_instanced.total", "draw_instanced.flush_textures", "draw_instanced.mesh_layout", "draw_instanced.resolve",
    "draw_instanced.instance_copy", "draw_instanced.cbuffer_slices", "draw_instanced.ia_binds",
    "draw_instanced.srv_flush", "draw_instanced.draw_call",
    "draw.total", "draw.flush_textures", "draw.mesh_layout", "draw.cbuffer_push", "draw.backend_draw",
    "set_uniform.apply", "bind_pipeline", "bind_texture",
};
static double vio_prof_ns[VIO_PROF_COUNT];
static uint64_t vio_prof_calls[VIO_PROF_COUNT];
static uint64_t vio_prof_bytes_copied;
static inline int64_t vio_prof_now(void)
{
#ifdef _WIN32
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return (int64_t)c.QuadPart;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
#endif
}
static inline double vio_prof_to_ns(int64_t ticks)
{
#ifdef _WIN32
    static double scale = 0.0;
    if (scale == 0.0) { LARGE_INTEGER f; QueryPerformanceFrequency(&f); scale = 1e9 / (double)f.QuadPart; }
    return (double)ticks * scale;
#else
    return (double)ticks;
#endif
}
#define VIO_PROF_BEGIN(var) int64_t var = vio_prof_now()
#define VIO_PROF_END(var, cat) do { vio_prof_ns[cat] += vio_prof_to_ns(vio_prof_now() - (var)); vio_prof_calls[cat]++; } while (0)
#else
#define VIO_PROF_BEGIN(var) ((void)0)
#define VIO_PROF_END(var, cat) ((void)0)
#endif

#ifdef HAVE_D3D12
/* Point root CBV `stage` (0 = vertex block, 1 = fragment block) at this draw's
 * constant block. A draw needs its own slice only when the block changed: an
 * unchanged one (not stale, same allocator epoch, so the slice still holds it)
 * re-points the root CBV at the old slice - no ring space, no copy into
 * write-combined memory. The writers flag the change, so nothing is compared
 * or copied aside here. The SetGraphicsRoot call itself always runs (a 2D
 * flush or compute pass between draws may have dropped the root arguments). */
static void vio_d3d12_push_stage_cbuffer(vio_shader_object *sh, int stage, const unsigned char *data, int size)
{
    if (size <= 0 || !data || !vio_d3d12.cbuffer_heap_mapped) return;
    vio_cb_slice_cache *cache = &sh->cb_slice[stage];
    if (!cache->stale && cache->epoch == vio_d3d12_cbuffer_epoch) {
        ID3D12GraphicsCommandList_SetGraphicsRootConstantBufferView(vio_d3d12.cmd_list, (UINT)stage, (D3D12_GPU_VIRTUAL_ADDRESS)cache->gpu);
        return;
    }
    UINT aligned = ((UINT)size + 255u) & ~255u;
    UINT offset = vio_d3d12.cbuffer_heap_offset;
    /* Bound against THIS frame's slice, not the heap: spilling past it would
     * overwrite the root CBVs of the other frame in flight. */
    if (offset + aligned > vio_d3d12.cbuffer_frame_end) return;
    memcpy(vio_d3d12.cbuffer_heap_mapped + offset, data, (size_t)size);
    D3D12_GPU_VIRTUAL_ADDRESS gpu = vio_d3d12.cbuffer_heap_gpu + offset;
    ID3D12GraphicsCommandList_SetGraphicsRootConstantBufferView(vio_d3d12.cmd_list, (UINT)stage, gpu);
    vio_d3d12.cbuffer_heap_offset = offset + aligned;
    cache->gpu = (uint64_t)gpu;
    cache->epoch = vio_d3d12_cbuffer_epoch;
    cache->stale = 0;
}
#endif

/* Geometry / tessellation-control / tessellation-evaluation constant blocks:
 * upload the shadow copy when dirty, then let the backend bind it for the next
 * draw (bind_stage_constants slot - NULL on OpenGL, whose uniforms are
 * program-wide, and on backends without those stages). Runs on every draw
 * path next to the vertex / fragment cbuffer push. */
static void vio_push_extra_stage_constants(vio_context_object *ctx, vio_shader_object *sh)
{
    for (int i = 0; i < VIO_EXTRA_STAGE_COUNT; i++) {
        vio_shader_stage_cb *cb = sh->stage_cb[i];
        if (!cb || cb->total_size <= 0) continue;
        if (cb->dirty && cb->backend && ctx->backend->update_buffer) {
            ctx->backend->update_buffer(cb->backend, cb->data, cb->total_size, 0);
            cb->dirty = 0;
        }
        if (ctx->backend->bind_stage_constants) {
            ctx->backend->bind_stage_constants(VIO_STAGE_GEOMETRY + i, cb->backend,
                                               cb->data, (size_t)cb->total_size);
        }
    }
}

static void vio_push_shader_cbuffers(vio_context_object *ctx)
{
    /* Flush uniform cbuffers before drawing */
    if (ctx->bound_shader_object) {
        vio_shader_object *sh = (vio_shader_object *)ctx->bound_shader_object;

        if (ctx->backend->push_cbuffers) {
            ctx->backend->push_cbuffers(sh->cbuffer_data, sh->cbuffer_total_size,
                                        sh->frag_cbuffer_data, sh->frag_cbuffer_total_size);
        }
        /* Upload vertex cbuffer */
        if (sh->cbuffer_dirty && sh->cbuffer_backend && ctx->backend->update_buffer) {
            ctx->backend->update_buffer(sh->cbuffer_backend,
                sh->cbuffer_data, sh->cbuffer_total_size, 0);
            sh->cbuffer_dirty = 0;
        }
        /* Upload fragment cbuffer */
        if (sh->frag_cbuffer_dirty && sh->frag_cbuffer_backend && ctx->backend->update_buffer) {
            ctx->backend->update_buffer(sh->frag_cbuffer_backend,
                sh->frag_cbuffer_data, sh->frag_cbuffer_total_size, 0);
            sh->frag_cbuffer_dirty = 0;
        }
        vio_push_extra_stage_constants(ctx, sh);

#ifdef HAVE_D3D11
        if (strcmp(ctx->backend->name, "d3d11") == 0 && vio_d3d11.initialized) {
            /* Bind vertex cbuffer to VS slot b0 */
            if (sh->cbuffer_backend) {
                vio_d3d11_buffer *cb = (vio_d3d11_buffer *)sh->cbuffer_backend;
                ID3D11DeviceContext_VSSetConstantBuffers(vio_d3d11.context, 0, 1, &cb->buffer);
                /* Also bind to PS b0 if no separate fragment cbuffer */
                if (!sh->frag_cbuffer_backend) {
                    ID3D11DeviceContext_PSSetConstantBuffers(vio_d3d11.context, 0, 1, &cb->buffer);
                }
            }
            /* Bind fragment cbuffer to PS slot b0 */
            if (sh->frag_cbuffer_backend) {
                vio_d3d11_buffer *fcb = (vio_d3d11_buffer *)sh->frag_cbuffer_backend;
                ID3D11DeviceContext_PSSetConstantBuffers(vio_d3d11.context, 0, 1, &fcb->buffer);
            }
        }
#endif
#ifdef HAVE_D3D12
        if (strcmp(ctx->backend->name, "d3d12") == 0 && vio_d3d12.initialized) {
            /* Allocate per-draw cbuffer slices from the linear allocator.
             * Each draw gets its own 256-byte-aligned slice so previous
             * draw data isn't overwritten (D3D12 has no buffer renaming).
             * The bound is THIS frame's slice end, not the heap capacity: running
             * on would overwrite the constants of the frame still in flight. */
            vio_d3d12_push_stage_cbuffer(sh, 0, sh->cbuffer_data, sh->cbuffer_total_size);
            vio_d3d12_push_stage_cbuffer(sh, 1, sh->frag_cbuffer_data, sh->frag_cbuffer_total_size);
        }
#endif
    }
}

/* A mesh pipeline has no vertex stage: its draws are vio_draw_mesh_tasks. */
static int vio_bound_shader_is_mesh(vio_context_object *ctx, const char *fn)
{
    vio_shader_object *sh = (vio_shader_object *)ctx->bound_shader_object;
    if (!sh || !sh->is_mesh) return 0;
    php_error_docref(NULL, E_WARNING, "%s: the bound pipeline is a mesh pipeline - draw it with vio_draw_mesh_tasks", fn);
    return 1;
}

/* OpenGL: set the members of a uniform block from the buffer bytes one by one
 * (the SPIR-V path flattens blocks into plain uniforms). std140 arrays and
 * mat3 columns are padded to 16 bytes; glUniform* wants them tight. */
static void vio_gl_block_from_bytes(vio_context_object *ctx, const vio_uniform_entry *ents, int n,
                                    const unsigned char *src, size_t len)
{
    float f[64];
    for (int k = 0; k < n; k++) {
        const vio_uniform_entry *e = &ents[k];
        if (e->offset < 0 || (size_t)(e->offset + e->size) > len || e->size <= 0) continue;
        int elems = e->stride > 0 ? e->size / e->stride : 1;
        int step = e->stride > 0 ? e->stride : e->size;
        const unsigned char *p = src + e->offset;
        int vec = e->vecsize, cols = e->columns > 0 ? e->columns : 1;
        int per = vec * cols, type;
        if (e->base_type == 1 && cols == 1 && vec >= 1 && vec <= 4)
            type = vec == 1 ? VIO_UNIFORM_FLOAT : vec == 2 ? VIO_UNIFORM_VEC2 : vec == 3 ? VIO_UNIFORM_VEC3 : VIO_UNIFORM_VEC4;
        else if (e->base_type == 1 && cols == 4 && vec == 4) type = VIO_UNIFORM_MAT4;
        else if (e->base_type == 1 && cols == 3 && vec == 3) type = VIO_UNIFORM_MAT3;
        else if (e->base_type == 2 && cols == 1 && vec == 1) type = VIO_UNIFORM_INT;
        else continue;   /* ivecN / other matrices: not reachable through set_uniform */
        if (elems * per > 64) elems = 64 / per;
        for (int a = 0; a < elems; a++)
            for (int c = 0; c < cols; c++)
                memcpy(&f[a * per + c * vec], p + (size_t)a * step + (size_t)c * 16, sizeof(float) * (size_t)vec);
        ctx->backend->set_uniform(e->name, f, elems, type);
    }
}

/* One stage: the block at `binding` reads the buffer bound there. */
static void vio_apply_ubo_stage(vio_context_object *ctx, int binding, const vio_uniform_entry *ents, int n,
                                unsigned char *cb, int cb_size, int *dirty, int *stale)
{
    if (binding < 0 || binding >= VIO_MAX_UBO_BINDINGS || !ctx->bound_ubo[binding]) return;
    vio_buffer_object *buf = vio_buffer_from_obj(ctx->bound_ubo[binding]);
    if (!buf->shadow) return;
    if (cb) {
        size_t len = buf->size < (size_t)cb_size ? buf->size : (size_t)cb_size;
        if (len && memcmp(cb, buf->shadow, len) != 0) {
            memcpy(cb, buf->shadow, len);
            *dirty = 1;
            if (stale) *stale = 1;
        }
    } else if (ctx->backend->set_uniform) {
        vio_gl_block_from_bytes(ctx, ents, n, buf->shadow, buf->size);
    }
}

/* vio_bind_buffer for graphics shaders (OPEN-ITEMS-PLAN A32): every named uniform
 * block of the bound shader takes the contents of the uniform buffer bound at its
 * binding, as of this draw. On the cbuffer backends the block is the stage's
 * constant buffer; OpenGL sets its members. Runs before the cbuffer push. */
static void vio_apply_bound_ubos(vio_context_object *ctx)
{
    vio_shader_object *sh = (vio_shader_object *)ctx->bound_shader_object;
    if (!sh) return;
    int gl = sh->backend_shader == NULL;
    vio_apply_ubo_stage(ctx, sh->block_binding, sh->uniforms, sh->uniform_count,
                        gl ? NULL : sh->cbuffer_data, sh->cbuffer_total_size, &sh->cbuffer_dirty, &sh->cb_slice[0].stale);
    if (!(gl && sh->frag_block_binding == sh->block_binding))   /* GL: one program, same names */
        vio_apply_ubo_stage(ctx, sh->frag_block_binding, sh->frag_uniforms, sh->frag_uniform_count,
                            gl ? NULL : sh->frag_cbuffer_data, sh->frag_cbuffer_total_size, &sh->frag_cbuffer_dirty, &sh->cb_slice[1].stale);
    if (!gl) {
        for (int i = 0; i < VIO_EXTRA_STAGE_COUNT; i++) {
            vio_shader_stage_cb *cb = sh->stage_cb[i];
            if (cb) vio_apply_ubo_stage(ctx, cb->block_binding, cb->uniforms, cb->uniform_count, cb->data, cb->total_size, &cb->dirty, NULL);
        }
    }
}

/* Before every mesh draw: the mesh's vertex layout (A31) and the bound uniform
 * buffers (A32). */
static void vio_apply_mesh_layout(vio_context_object *ctx, vio_mesh_object *mesh)
{
    if (ctx->backend->apply_mesh_layout) ctx->backend->apply_mesh_layout(mesh ? &mesh->layout : NULL);
    vio_apply_bound_ubos(ctx);
}

static void vio_submit_one(vio_context_object *ctx, vio_mesh_object *mesh)
{
    VIO_PROF_BEGIN(prof_total);
    if (vio_bound_shader_is_mesh(ctx, "vio_draw")) return;
    VIO_PROF_BEGIN(prof_a);
    vio_flush_pending_textures(ctx);
    VIO_PROF_END(prof_a, VIO_PROF_D_TEX);
    VIO_PROF_BEGIN(prof_b);
    vio_apply_mesh_layout(ctx, mesh);
    VIO_PROF_END(prof_b, VIO_PROF_D_LAYOUT);
    if (ctx->backend->draw_mesh) {
        ctx->backend->draw_mesh(mesh);
    }

    /* Backend draw (D3D11/D3D12/Vulkan) */
    if (strcmp(ctx->backend->name, "opengl") != 0) {
        VIO_PROF_BEGIN(prof_c);
        vio_push_shader_cbuffers(ctx);
        VIO_PROF_END(prof_c, VIO_PROF_D_CB);
        VIO_PROF_BEGIN(prof_d);
        if (mesh->index_count > 0 && mesh->backend_ib && ctx->backend->draw_indexed) {
            vio_draw_indexed_cmd cmd = {0};
            cmd.vertex_buffer = mesh->backend_vb;
            cmd.index_buffer = mesh->backend_ib;
            cmd.index_count = mesh->index_count;
            cmd.index_bytes = mesh->index_bytes;
            cmd.first_index = 0;
            cmd.vertex_offset = 0;
            cmd.instance_count = 1;
            cmd.vertex_stride = mesh->stride;
            ctx->backend->draw_indexed(&cmd);
        } else if (mesh->backend_vb && ctx->backend->draw) {
            vio_draw_cmd cmd = {0};
            cmd.vertex_buffer = mesh->backend_vb;
            cmd.vertex_count = mesh->vertex_count;
            cmd.first_vertex = 0;
            cmd.instance_count = 1;
            cmd.vertex_stride = mesh->stride;
            ctx->backend->draw(&cmd);
        }
        VIO_PROF_END(prof_d, VIO_PROF_D_DRAW);
    }
    VIO_PROF_END(prof_total, VIO_PROF_D_TOTAL);
}

ZEND_FUNCTION(vio_draw)
{
    zval *ctx_zval;
    zval *mesh_zval;

    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_OBJECT_OF_CLASS(mesh_zval, vio_mesh_ce)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    vio_mesh_object *mesh = Z_VIO_MESH_P(mesh_zval);

    if (!ctx->initialized || !ctx->in_frame) {
        php_error_docref(NULL, E_WARNING, "Must call vio_draw between vio_begin and vio_end");
        return;
    }

    vio_submit_one(ctx, mesh);
}

/* ── Phase 4: Shader / Pipeline / Texture / Buffer functions ──────── */

/* Helper: detect SPIR-V magic number in a PHP string */
static int vio_is_spirv(const char *data, size_t len)
{
    if (len < 4) return 0;
    const uint32_t magic = *(const uint32_t *)data;
    return magic == 0x07230203;
}

/* Optional vio_shader() stages beyond vertex + fragment, indexed by
 * VIO_EXTRA_STAGE_INDEX(stage): geometry, tessellation control, evaluation. */
static const char *vio_extra_stage_keys[VIO_EXTRA_STAGE_COUNT] = { "geometry", "tess_control", "tess_eval" };
static const char *vio_extra_stage_labels[VIO_EXTRA_STAGE_COUNT] = { "Geometry", "Tessellation control", "Tessellation evaluation" };

/* GLSL -> SPIR-V for every optional stage present in extra_zv. Returns 0, or
 * -1 after emitting the warning (the caller drops the half-built object). */
static int vio_shader_compile_extra_stages(vio_shader_object *shader, zval **extra_zv)
{
    for (int i = 0; i < VIO_EXTRA_STAGE_COUNT; i++) {
        if (!extra_zv[i] || shader->stage_spirv[i]) continue;
        char *error_msg = NULL;
        shader->stage_spirv[i] = vio_compile_glsl_stage_to_spirv(
            shader->mv_stage_src[i] ? shader->mv_stage_src[i] : Z_STRVAL_P(extra_zv[i]),
            VIO_STAGE_GEOMETRY + i, &shader->stage_spirv_size[i], &error_msg);
        if (!shader->stage_spirv[i]) {
            php_error_docref(NULL, E_WARNING, "%s shader compilation failed: %s",
                vio_extra_stage_labels[i], error_msg ? error_msg : "unknown error");
            free(error_msg);
            return -1;
        }
    }
    return 0;
}

/* Add the sampled images of one optional stage to the shader's sampler map
 * (names not yet present only). Registers follow the same per-stage replay
 * scheme as the fragment stage (vio_spirv_to_hlsl: one sequence 0..). */
static void vio_shader_merge_stage_samplers(vio_shader_object *shader, const uint32_t *spirv, size_t size)
{
    vio_reflect_result r = {0};
    char *err = NULL;
    if (vio_spirv_reflect(spirv, size, &r, &err) != 0) {
        if (err) free(err);
        return;
    }
    for (int t = 0; t < r.texture_count; t++) {
        int is_depth = r.textures[t].is_depth ? 1 : 0;
        int reg = t;
        int known = 0;
        for (int s = 0; s < shader->sampler_count; s++) {
            if (strcmp(shader->sampler_names[s], r.textures[t].name) == 0) { known = 1; break; }
        }
        if (known || shader->sampler_count >= shader->unit_count) continue;
        vio_shader_sampler_reserve(shader, shader->sampler_count + 1);
        int s = shader->sampler_count++;
        strncpy(shader->sampler_names[s], r.textures[t].name, sizeof(shader->sampler_names[s]) - 1);
        shader->sampler_names[s][sizeof(shader->sampler_names[s]) - 1] = '\0';
        shader->sampler_is_depth[s] = is_depth;
        shader->sampler_hlsl_reg[s] = reg;
        shader->sampler_unit[s] = (int)r.textures[t].binding < shader->unit_count ? (int)r.textures[t].binding : 0;
    }
    vio_reflect_free(&r);
}

/* vio_shader_reflect: one stage's resources as ['inputs','ubos','textures',
 * 'uniforms','storage_buffers'] under `key` (optional stages; the vertex and
 * fragment blocks below predate this helper and emit the same shape). */
static void vio_shader_reflect_stage_add(zval *return_value, const char *key, const char *label,
                                         const uint32_t *spirv, size_t size)
{
    vio_reflect_result result;
    char *error_msg = NULL;
    if (vio_spirv_reflect(spirv, size, &result, &error_msg) != 0) {
        php_error_docref(NULL, E_NOTICE, "%s reflection failed: %s", label,
            error_msg ? error_msg : "unknown error");
        free(error_msg);
        return;
    }
    zval stage_arr, inputs_arr, ubos_arr, tex_arr, uni_arr, ssbo_arr;
    array_init(&stage_arr);
    array_init(&inputs_arr);
    for (int i = 0; i < result.input_count; i++) {
        zval item;
        array_init(&item);
        add_assoc_string(&item, "name", (char *)result.inputs[i].name);
        add_assoc_long(&item, "location", result.inputs[i].location);
        add_assoc_long(&item, "binding", result.inputs[i].binding);
        add_next_index_zval(&inputs_arr, &item);
    }
    add_assoc_zval(&stage_arr, "inputs", &inputs_arr);
    array_init(&ubos_arr);
    for (int i = 0; i < result.ubo_count; i++) {
        zval item;
        array_init(&item);
        add_assoc_string(&item, "name", (char *)result.ubos[i].name);
        add_assoc_long(&item, "set", result.ubos[i].set);
        add_assoc_long(&item, "binding", result.ubos[i].binding);
        add_next_index_zval(&ubos_arr, &item);
    }
    add_assoc_zval(&stage_arr, "ubos", &ubos_arr);
    array_init(&tex_arr);
    for (int i = 0; i < result.texture_count; i++) {
        zval item;
        array_init(&item);
        add_assoc_string(&item, "name", (char *)result.textures[i].name);
        add_assoc_long(&item, "set", result.textures[i].set);
        add_assoc_long(&item, "binding", result.textures[i].binding);
        add_next_index_zval(&tex_arr, &item);
    }
    add_assoc_zval(&stage_arr, "textures", &tex_arr);
    array_init(&uni_arr);
    for (int i = 0; i < result.uniform_count; i++) {
        zval item;
        array_init(&item);
        add_assoc_string(&item, "name", (char *)result.uniforms[i].name);
        add_assoc_long(&item, "binding", result.uniforms[i].binding);
        add_next_index_zval(&uni_arr, &item);
    }
    add_assoc_zval(&stage_arr, "uniforms", &uni_arr);
    array_init(&ssbo_arr);
    for (int i = 0; i < result.storage_buffer_count; i++) {
        zval item;
        array_init(&item);
        add_assoc_string(&item, "name", (char *)result.storage_buffers[i].name);
        add_assoc_long(&item, "set", result.storage_buffers[i].set);
        add_assoc_long(&item, "binding", result.storage_buffers[i].binding);
        add_next_index_zval(&ssbo_arr, &item);
    }
    add_assoc_zval(&stage_arr, "storage_buffers", &ssbo_arr);
    add_assoc_zval(return_value, key, &stage_arr);
    vio_reflect_free(&result);
}

/* Uniform table and constant shadow of one stage, sized by its reflection - no vio
 * limit. False (with a warning) when the block outgrows the backend's constant
 * buffers. data == NULL: table only (OpenGL sets uniforms one by one). */
static int vio_reflect_stage_uniforms(vio_context_object *ctx, const uint32_t *spirv, size_t size, const char *stage,
                                      vio_uniform_entry **entries, int *count, int *total, unsigned char **data)
{
    *count = vio_spirv_get_uniform_offsets(spirv, size, entries, total);
    int limit = ctx->backend->uniform_block_limit ? ctx->backend->uniform_block_limit() : 0;
    if (limit > 0 && *total > limit) {
        php_error_docref(NULL, E_WARNING,
            "vio_shader: the %s stage declares %d bytes of uniforms, the %s backend's constant buffers hold at most %d",
            stage, *total, ctx->backend->name, limit);
        return 0;
    }
    if (data) {
        if (*data) efree(*data);
        *data = ecalloc((size_t)(*total > 0 ? *total : 16), 1);
    }
    return 1;
}

ZEND_FUNCTION(vio_shader)
{
    zval *ctx_zval;
    HashTable *config_ht;

    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_ARRAY_HT(config_ht)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);

    if (!ctx->initialized) {
        php_error_docref(NULL, E_WARNING, "Context is not initialized");
        RETURN_FALSE;
    }

    /* Mesh pipelines (VIO_FEATURE_MESH_SHADER): 'mesh' (+ optional 'task')
     * replaces 'vertex'. The mesh stage takes the vertex slot of the object, so
     * its default uniform block is the "vertex" cbuffer of vio_set_uniform. */
    zval *mesh_zval = zend_hash_str_find(config_ht, "mesh", sizeof("mesh") - 1);
    zval *task_zval = zend_hash_str_find(config_ht, "task", sizeof("task") - 1);
    int want_mesh = mesh_zval != NULL;
    if (task_zval && !want_mesh) {
        php_error_docref(NULL, E_WARNING, "vio_shader: 'task' needs a 'mesh' stage");
        RETURN_FALSE;
    }
    if (want_mesh) {
        if (Z_TYPE_P(mesh_zval) != IS_STRING || Z_STRLEN_P(mesh_zval) == 0 ||
            (task_zval && (Z_TYPE_P(task_zval) != IS_STRING || Z_STRLEN_P(task_zval) == 0))) {
            php_error_docref(NULL, E_WARNING, "vio_shader: 'mesh' and 'task' must be non-empty strings");
            RETURN_FALSE;
        }
        if (zend_hash_str_find(config_ht, "vertex", sizeof("vertex") - 1)) {
            php_error_docref(NULL, E_WARNING, "vio_shader: 'mesh' replaces 'vertex' - give one of them");
            RETURN_FALSE;
        }
        if (!(ctx->backend->supports_feature && ctx->backend->supports_feature(VIO_FEATURE_MESH_SHADER))) {
            php_error_docref(NULL, E_WARNING, "vio_shader: backend '%s' has no mesh stages (VIO_FEATURE_MESH_SHADER = 0)",
                             ctx->backend->name);
            RETURN_FALSE;
        }
    }

    /* Get vertex shader source (the mesh stage for mesh pipelines) */
    zval *vert_zval = want_mesh ? mesh_zval : zend_hash_str_find(config_ht, "vertex", sizeof("vertex") - 1);
    if (!vert_zval || Z_TYPE_P(vert_zval) != IS_STRING) {
        php_error_docref(NULL, E_WARNING, "vio_shader requires 'vertex' string");
        RETURN_FALSE;
    }

    /* Get fragment shader source */
    zval *frag_zval = zend_hash_str_find(config_ht, "fragment", sizeof("fragment") - 1);
    if (!frag_zval || Z_TYPE_P(frag_zval) != IS_STRING) {
        php_error_docref(NULL, E_WARNING, "vio_shader requires 'fragment' string");
        RETURN_FALSE;
    }

    /* Optional stages: 'geometry', 'tess_control' + 'tess_eval' (always a
     * pair). Indexed by VIO_EXTRA_STAGE_INDEX(stage). Refused up front on a
     * backend whose feature flag is 0 (Metal, Vulkan, null, GL < 3.2 / 4.0),
     * so no backend ever sees a stage it cannot compile. */
    zval *extra_zv[VIO_EXTRA_STAGE_COUNT] = { NULL, NULL, NULL };
    for (int i = 0; i < VIO_EXTRA_STAGE_COUNT; i++) {
        zval *z = zend_hash_str_find(config_ht, vio_extra_stage_keys[i], strlen(vio_extra_stage_keys[i]));
        if (!z) continue;
        if (Z_TYPE_P(z) != IS_STRING || Z_STRLEN_P(z) == 0) {
            php_error_docref(NULL, E_WARNING, "vio_shader: '%s' must be a non-empty string", vio_extra_stage_keys[i]);
            RETURN_FALSE;
        }
        extra_zv[i] = z;
    }
    int want_geometry = extra_zv[VIO_EXTRA_STAGE_INDEX(VIO_STAGE_GEOMETRY)] != NULL;
    int want_tess     = extra_zv[VIO_EXTRA_STAGE_INDEX(VIO_STAGE_TESS_CONTROL)] != NULL
                     || extra_zv[VIO_EXTRA_STAGE_INDEX(VIO_STAGE_TESS_EVAL)] != NULL;
    if (want_tess && (!extra_zv[VIO_EXTRA_STAGE_INDEX(VIO_STAGE_TESS_CONTROL)]
                   || !extra_zv[VIO_EXTRA_STAGE_INDEX(VIO_STAGE_TESS_EVAL)])) {
        php_error_docref(NULL, E_WARNING, "vio_shader: 'tess_control' and 'tess_eval' must be given together");
        RETURN_FALSE;
    }
    if (want_mesh && (want_geometry || want_tess || zend_hash_str_find(config_ht, "view_count", sizeof("view_count") - 1))) {
        php_error_docref(NULL, E_WARNING, "vio_shader: 'mesh' does not combine with geometry / tessellation stages or 'view_count'");
        RETURN_FALSE;
    }
    /* 'hlsl' => [stage => source]: per-stage HLSL that backends with
     * VIO_FEATURE_HLSL_STAGE_OVERRIDE compile instead of the transpiled GLSL
     * (D3D tessellation, [instance(N)]). The GLSL stage stays required. */
    zval *hlsl_zv[VIO_EXTRA_STAGE_COUNT] = { NULL, NULL, NULL };
    zval *hlsl_fragment_zv = NULL;   /* 'fragment' => src (D3D12; e.g. WriteSamplerFeedback) */
    zval *hlsl_cfg = zend_hash_str_find(config_ht, "hlsl", sizeof("hlsl") - 1);
    if (hlsl_cfg) {
        if (Z_TYPE_P(hlsl_cfg) != IS_ARRAY) {
            php_error_docref(NULL, E_WARNING, "vio_shader: 'hlsl' must be an array of stage => HLSL source");
            RETURN_FALSE;
        }
        zend_string *hk;
        zval *hv;
        ZEND_HASH_FOREACH_STR_KEY_VAL(Z_ARRVAL_P(hlsl_cfg), hk, hv) {
            int idx = -1;
            for (int i = 0; hk && i < VIO_EXTRA_STAGE_COUNT; i++) {
                if (strcmp(ZSTR_VAL(hk), vio_extra_stage_keys[i]) == 0) idx = i;
            }
            if (hk && strcmp(ZSTR_VAL(hk), "fragment") == 0 && Z_TYPE_P(hv) == IS_STRING && Z_STRLEN_P(hv) > 0) {
                hlsl_fragment_zv = hv;
                continue;
            }
            if (idx < 0 || Z_TYPE_P(hv) != IS_STRING || Z_STRLEN_P(hv) == 0) {
                php_error_docref(NULL, E_WARNING, "vio_shader: 'hlsl' takes 'geometry', 'tess_control', 'tess_eval' and 'fragment' => non-empty HLSL source");
                RETURN_FALSE;
            }
            if (!extra_zv[idx]) {
                php_error_docref(NULL, E_WARNING, "vio_shader: the HLSL override for '%s' needs the GLSL '%s' stage as well",
                                 vio_extra_stage_keys[idx], vio_extra_stage_keys[idx]);
                RETURN_FALSE;
            }
            hlsl_zv[idx] = hv;
        } ZEND_HASH_FOREACH_END();
    }
    int hlsl_override = ctx->backend->supports_feature && ctx->backend->supports_feature(VIO_FEATURE_HLSL_STAGE_OVERRIDE);
    int gs_hlsl   = hlsl_override && hlsl_zv[VIO_EXTRA_STAGE_INDEX(VIO_STAGE_GEOMETRY)];
    int tess_hlsl = hlsl_override && hlsl_zv[VIO_EXTRA_STAGE_INDEX(VIO_STAGE_TESS_CONTROL)]
                                  && hlsl_zv[VIO_EXTRA_STAGE_INDEX(VIO_STAGE_TESS_EVAL)];
    if (want_geometry && !gs_hlsl && !(ctx->backend->supports_feature && ctx->backend->supports_feature(VIO_FEATURE_GEOMETRY))) {
        php_error_docref(NULL, E_WARNING, "vio_shader: backend '%s' has no geometry stage (VIO_FEATURE_GEOMETRY = 0)",
                         ctx->backend->name);
        RETURN_FALSE;
    }
    if (want_tess && !tess_hlsl && !(ctx->backend->supports_feature && ctx->backend->supports_feature(VIO_FEATURE_TESSELLATION))) {
        php_error_docref(NULL, E_WARNING, "vio_shader: backend '%s' has no tessellation stages (VIO_FEATURE_TESSELLATION = 0)%s",
                         ctx->backend->name, hlsl_override ? "; pass 'hlsl' => ['tess_control' => ..., 'tess_eval' => ...]" : "");
        RETURN_FALSE;
    }

    /* Multiview (VIO_FEATURE_MULTIVIEW): views per draw, 2..4 (the D3D12 view
     * instancing limit). Refused, not ignored, without the feature. */
    int view_count = 0;
    {
        zval *vc = zend_hash_str_find(config_ht, "view_count", sizeof("view_count") - 1);
        if (vc) {
            zend_long n = zval_get_long(vc);
            if (n < 2 || n > 4) {
                php_error_docref(NULL, E_WARNING, "vio_shader: 'view_count' must be 2..4, got " ZEND_LONG_FMT, n);
                RETURN_FALSE;
            }
            if (!(ctx->backend->supports_feature && ctx->backend->supports_feature(VIO_FEATURE_MULTIVIEW))) {
                php_error_docref(NULL, E_WARNING, "vio_shader: backend '%s' has no multiview (VIO_FEATURE_MULTIVIEW = 0)",
                                 ctx->backend->name);
                RETURN_FALSE;
            }
            if ((want_geometry && !ctx->backend->supports_feature(VIO_FEATURE_MULTIVIEW_GEOMETRY))
                || (want_tess && !ctx->backend->supports_feature(VIO_FEATURE_MULTIVIEW_TESSELLATION))) {
                php_error_docref(NULL, E_WARNING, "vio_shader: 'view_count' with %s stages needs VIO_FEATURE_MULTIVIEW_%s on backend '%s'",
                                 want_geometry ? "geometry" : "tessellation", want_geometry ? "GEOMETRY" : "TESSELLATION", ctx->backend->name);
                RETURN_FALSE;
            }
            view_count = (int)n;
        }
    }

    /* Get optional format (auto-detect if VIO_SHADER_AUTO) */
    vio_shader_format format = VIO_SHADER_AUTO;
    zval *fmt_zval = zend_hash_str_find(config_ht, "format", sizeof("format") - 1);
    if (fmt_zval) {
        format = (vio_shader_format)zval_get_long(fmt_zval);
    }

    /* Auto-detect: check vertex shader for SPIR-V magic */
    if (format == VIO_SHADER_AUTO) {
        if (vio_is_spirv(Z_STRVAL_P(vert_zval), Z_STRLEN_P(vert_zval))) {
            format = VIO_SHADER_SPIRV;
        } else {
            format = VIO_SHADER_GLSL;
        }
    }

    /* GLSL #version sanity check (Issue #3 part 3): if the user's shader asks
     * for a GLSL version higher than the runtime context provides, the driver
     * would emit a cryptic shader-compile error inside vio_opengl_compile_*.
     * Catch it up front. Only relevant for OpenGL backends with text GLSL. */
#ifdef HAVE_OPENGL
    if (strcmp(ctx->backend->name, "opengl") == 0 && vio_gl.initialized &&
        (format == VIO_SHADER_GLSL || format == VIO_SHADER_GLSL_RAW)) {
        int runtime_glsl = vio_opengl_get_glsl_version();
        const char *sources[VIO_STAGE_COUNT] = { Z_STRVAL_P(vert_zval), Z_STRVAL_P(frag_zval), NULL, NULL, NULL };
        const char *stages[VIO_STAGE_COUNT]  = { "vertex", "fragment", "geometry", "tess_control", "tess_eval" };
        for (int i = 0; i < VIO_EXTRA_STAGE_COUNT; i++) {
            if (extra_zv[i]) sources[VIO_STAGE_GEOMETRY + i] = Z_STRVAL_P(extra_zv[i]);
        }
        for (int s = 0; s < VIO_STAGE_COUNT; s++) {
            if (!sources[s]) continue;
            /* Skip whitespace, look for #version */
            const char *p = sources[s];
            while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
            if (strncmp(p, "#version", 8) == 0) {
                p += 8;
                while (*p == ' ' || *p == '\t') p++;
                int req = 0;
                while (*p >= '0' && *p <= '9') {
                    req = req * 10 + (*p - '0');
                    p++;
                }
                if (req > runtime_glsl) {
                    php_error_docref(NULL, E_WARNING,
                        "vio_shader: %s shader requires GLSL >= %d, but runtime context "
                        "provides %d. Lower the #version directive or run on a newer GPU.",
                        stages[s], req, runtime_glsl);
                    RETURN_FALSE;
                }
            }
        }
    }
#endif

    /* Create VioShader object */
    zval shader_zval;
    object_init_ex(&shader_zval, vio_shader_ce);
    vio_shader_object *shader = Z_VIO_SHADER_P(&shader_zval);
    shader->format  = format;
    shader->backend = ctx->backend;
    vio_shader_units_init(shader, ctx->texture_units > 0 ? ctx->texture_units : 16);
    shader->has_geometry     = want_geometry;
    shader->has_tessellation = want_tess;
    shader->view_count = view_count;
    shader->is_mesh = want_mesh;

    /* Multiview by instancing (OPEN-ITEMS-PLAN A10): the backend has no views of
     * its own, so the GLSL itself splits gl_InstanceIndex into view and instance. */
    if (view_count > 1 && ctx->backend->multiview_via_instancing && ctx->backend->multiview_via_instancing()) {
        if (format != VIO_SHADER_GLSL) {
            php_error_docref(NULL, E_WARNING, "vio_shader: 'view_count' on backend '%s' needs GLSL source (multiview by instancing)", ctx->backend->name);
            zval_ptr_dtor(&shader_zval);
            RETURN_FALSE;
        }
        shader->mv_src[0] = vio_glsl_multiview_instancing(Z_STRVAL_P(vert_zval), 0, view_count);
        shader->mv_src[1] = vio_glsl_multiview_instancing(Z_STRVAL_P(frag_zval), 1, view_count);
        if (!shader->mv_src[0] || !shader->mv_src[1]) {
            zval_ptr_dtor(&shader_zval);
            RETURN_FALSE;
        }
        shader->view_emulated = 1;
    }
    /* gl_ViewIndex in geometry / tessellation stages that the backend can only give
     * the vertex stage (A27): the vertex stage forwards it. */
    if (view_count > 1 && (want_geometry || want_tess) && !shader->view_emulated
        && ctx->backend->multiview_view_from_vertex && ctx->backend->multiview_view_from_vertex()) {
        if (format != VIO_SHADER_GLSL) {
            php_error_docref(NULL, E_WARNING, "vio_shader: 'view_count' with geometry / tessellation stages on backend '%s' needs GLSL source", ctx->backend->name);
            zval_ptr_dtor(&shader_zval);
            RETURN_FALSE;
        }
        shader->mv_src[0] = vio_glsl_multiview_forward(Z_STRVAL_P(vert_zval), VIO_STAGE_VERTEX);
        int ok = shader->mv_src[0] != NULL;
        for (int i = 0; i < VIO_EXTRA_STAGE_COUNT && ok; i++) {
            if (!extra_zv[i]) continue;
            shader->mv_stage_src[i] = vio_glsl_multiview_forward(Z_STRVAL_P(extra_zv[i]), VIO_STAGE_GEOMETRY + i);
            ok = shader->mv_stage_src[i] != NULL;
        }
        if (!ok) {
            php_error_docref(NULL, E_WARNING, "vio_shader: could not forward gl_ViewIndex to the geometry / tessellation stages");
            zval_ptr_dtor(&shader_zval);
            RETURN_FALSE;
        }
    }
    const char *vert_src = shader->mv_src[0] ? shader->mv_src[0] : Z_STRVAL_P(vert_zval);
    const char *frag_src = shader->mv_src[1] ? shader->mv_src[1] : Z_STRVAL_P(frag_zval);

    /* --- SPIR-V input: store directly --- */
    if (format == VIO_SHADER_SPIRV) {
        shader->vert_spirv_size = Z_STRLEN_P(vert_zval);
        shader->vert_spirv = malloc(shader->vert_spirv_size);
        memcpy(shader->vert_spirv, Z_STRVAL_P(vert_zval), shader->vert_spirv_size);

        shader->frag_spirv_size = Z_STRLEN_P(frag_zval);
        shader->frag_spirv = malloc(shader->frag_spirv_size);
        memcpy(shader->frag_spirv, Z_STRVAL_P(frag_zval), shader->frag_spirv_size);

        for (int i = 0; i < VIO_EXTRA_STAGE_COUNT; i++) {
            if (!extra_zv[i]) continue;
            shader->stage_spirv_size[i] = Z_STRLEN_P(extra_zv[i]);
            shader->stage_spirv[i] = malloc(shader->stage_spirv_size[i]);
            memcpy(shader->stage_spirv[i], Z_STRVAL_P(extra_zv[i]), shader->stage_spirv_size[i]);
        }
        if (task_zval) {
            shader->task_spirv_size = Z_STRLEN_P(task_zval);
            shader->task_spirv = malloc(shader->task_spirv_size);
            memcpy(shader->task_spirv, Z_STRVAL_P(task_zval), shader->task_spirv_size);
        }
    }
    /* --- GLSL input: compile to SPIR-V via glslang (skip for raw) --- */
    else if (format == VIO_SHADER_GLSL) {
        char *error_msg = NULL;

        shader->vert_spirv = want_mesh
            ? vio_compile_glsl_stage_to_spirv(Z_STRVAL_P(vert_zval), VIO_STAGE_MESH, &shader->vert_spirv_size, &error_msg)
            : vio_compile_glsl_to_spirv(vert_src, 0, &shader->vert_spirv_size, &error_msg);
        if (!shader->vert_spirv) {
            php_error_docref(NULL, E_WARNING, "%s shader compilation failed: %s", want_mesh ? "Mesh" : "Vertex",
                error_msg ? error_msg : "unknown error");
            free(error_msg);
            zval_ptr_dtor(&shader_zval);
            RETURN_FALSE;
        }
        if (task_zval) {
            shader->task_spirv = vio_compile_glsl_stage_to_spirv(Z_STRVAL_P(task_zval), VIO_STAGE_TASK,
                                                                 &shader->task_spirv_size, &error_msg);
            if (!shader->task_spirv) {
                php_error_docref(NULL, E_WARNING, "Task shader compilation failed: %s", error_msg ? error_msg : "unknown error");
                free(error_msg);
                zval_ptr_dtor(&shader_zval);
                RETURN_FALSE;
            }
        }

        shader->frag_spirv = vio_compile_glsl_to_spirv(
            frag_src, 1, &shader->frag_spirv_size, &error_msg);
        if (!shader->frag_spirv) {
            php_error_docref(NULL, E_WARNING, "Fragment shader compilation failed: %s",
                error_msg ? error_msg : "unknown error");
            free(error_msg);
            zval_ptr_dtor(&shader_zval);
            RETURN_FALSE;
        }

        if (vio_shader_compile_extra_stages(shader, extra_zv) != 0) {
            zval_ptr_dtor(&shader_zval);
            RETURN_FALSE;
        }
    }

    /* --- For OpenGL backend --- */
#ifdef HAVE_OPENGL
    if (strcmp(ctx->backend->name, "opengl") == 0 && vio_gl.initialized) {
        if (format == VIO_SHADER_GLSL_RAW) {
            /* Raw GLSL: compile directly, no SPIR-V round-trip */
            shader->program = vio_opengl_compile_program(
                Z_STRVAL_P(vert_zval), Z_STRVAL_P(frag_zval),
                extra_zv[0] ? Z_STRVAL_P(extra_zv[0]) : NULL,
                extra_zv[1] ? Z_STRVAL_P(extra_zv[1]) : NULL,
                extra_zv[2] ? Z_STRVAL_P(extra_zv[2]) : NULL);
            shader->gl_generation = vio_opengl_context_generation();
            if (!shader->program) {
                php_error_docref(NULL, E_WARNING, "OpenGL shader compilation failed (raw GLSL)");
                zval_ptr_dtor(&shader_zval);
                RETURN_FALSE;
            }
        } else {
            /* Transpile SPIR-V to GLSL matching the runtime context version
             * (e.g. 330 on HD 3000, 410 on macOS, 460 on modern Linux). */
            int glsl_version = vio_opengl_get_glsl_version();
            char *error_msg = NULL;
            char *glsl[VIO_STAGE_COUNT] = { NULL, NULL, NULL, NULL, NULL };
            const uint32_t *spv[VIO_STAGE_COUNT] = {
                shader->vert_spirv, shader->frag_spirv,
                shader->stage_spirv[0], shader->stage_spirv[1], shader->stage_spirv[2] };
            const size_t spv_size[VIO_STAGE_COUNT] = {
                shader->vert_spirv_size, shader->frag_spirv_size,
                shader->stage_spirv_size[0], shader->stage_spirv_size[1], shader->stage_spirv_size[2] };
            static const char *stage_labels[VIO_STAGE_COUNT] = {
                "Vertex", "Fragment", "Geometry", "Tessellation control", "Tessellation evaluation" };

            for (int s = 0; s < VIO_STAGE_COUNT; s++) {
                if (!spv[s]) continue;
                /* GL_OVR_multiview2 needs the view count in the GLSL (num_views);
                 * SPIRV-Cross takes it for the vertex stage only. */
                vio_glsl_set_ovr_view_count(s == VIO_STAGE_VERTEX && !shader->view_emulated ? view_count : 0);
                glsl[s] = vio_spirv_to_glsl(spv[s], spv_size[s], glsl_version, &error_msg);
                vio_glsl_set_ovr_view_count(0);
                if (!glsl[s]) break;
            }

            int failed = -1;
            for (int s = 0; s < VIO_STAGE_COUNT; s++) if (spv[s] && !glsl[s]) { failed = s; break; }
            if (failed >= 0 && format == VIO_SHADER_GLSL && view_count <= 1) {
                /* SPIRV-Cross refuses some GLSL outside Vulkan semantics (subgroup
                 * shuffle, min / max, quad operations). The caller's own GLSL can
                 * still suit the driver (GL_KHR_shader_subgroup): compile the text
                 * as it is (OPEN-ITEMS-PLAN B4/B5). Uniforms keep their names. */
                for (int k = 0; k < VIO_STAGE_COUNT; k++) { free(glsl[k]); glsl[k] = NULL; }
                shader->program = vio_opengl_compile_program(
                    Z_STRVAL_P(vert_zval), Z_STRVAL_P(frag_zval),
                    extra_zv[0] ? Z_STRVAL_P(extra_zv[0]) : NULL,
                    extra_zv[1] ? Z_STRVAL_P(extra_zv[1]) : NULL,
                    extra_zv[2] ? Z_STRVAL_P(extra_zv[2]) : NULL);
                if (shader->program) {
                    shader->gl_generation = vio_opengl_context_generation();
                    free(error_msg);
                    error_msg = NULL;
                    failed = -1;
                }
            }
            if (failed >= 0) {
                php_error_docref(NULL, E_WARNING, "%s SPIR-V to GLSL transpilation failed: %s",
                    stage_labels[failed], error_msg ? error_msg : "unknown error");
                free(error_msg);
                for (int k = 0; k < VIO_STAGE_COUNT; k++) free(glsl[k]);
                zval_ptr_dtor(&shader_zval);
                RETURN_FALSE;
            }

            if (!shader->program) shader->program = vio_opengl_compile_program(glsl[0], glsl[1], glsl[2], glsl[3], glsl[4]);
            if (view_count > 1) vio_opengl_set_program_views(shader->program, view_count);
            shader->gl_generation = vio_opengl_context_generation();
            for (int k = 0; k < VIO_STAGE_COUNT; k++) free(glsl[k]);

            if (!shader->program) {
                zval_ptr_dtor(&shader_zval);
                RETURN_FALSE;
            }
        }
    }
#endif

    /* --- For D3D/Vulkan backends: use backend compile_shader --- */
    if (strcmp(ctx->backend->name, "opengl") != 0 && ctx->backend->compile_shader) {
        /* Ensure SPIR-V is available (compile from GLSL if needed) */
        if (!shader->vert_spirv && (format == VIO_SHADER_GLSL_RAW || format == VIO_SHADER_GLSL)) {
            char *error_msg = NULL;
            shader->vert_spirv = want_mesh
                ? vio_compile_glsl_stage_to_spirv(Z_STRVAL_P(vert_zval), VIO_STAGE_MESH, &shader->vert_spirv_size, &error_msg)
                : vio_compile_glsl_to_spirv(vert_src, 0, &shader->vert_spirv_size, &error_msg);
            if (shader->vert_spirv && task_zval && !shader->task_spirv) {
                shader->task_spirv = vio_compile_glsl_stage_to_spirv(Z_STRVAL_P(task_zval), VIO_STAGE_TASK,
                                                                     &shader->task_spirv_size, &error_msg);
                if (!shader->task_spirv) {
                    free(shader->vert_spirv);
                    shader->vert_spirv = NULL;
                }
            }
            if (!shader->vert_spirv) {
                php_error_docref(NULL, E_WARNING, "VS GLSL->SPIR-V failed: %s", error_msg ? error_msg : "unknown");
                free(error_msg);
                zval_ptr_dtor(&shader_zval);
                RETURN_FALSE;
            }

            shader->frag_spirv = vio_compile_glsl_to_spirv(
                frag_src, 1, &shader->frag_spirv_size, &error_msg);
            if (!shader->frag_spirv) {
                php_error_docref(NULL, E_WARNING, "FS GLSL->SPIR-V failed: %s", error_msg ? error_msg : "unknown");
                free(error_msg);
                zval_ptr_dtor(&shader_zval);
                RETURN_FALSE;
            }

            if (vio_shader_compile_extra_stages(shader, extra_zv) != 0) {
                zval_ptr_dtor(&shader_zval);
                RETURN_FALSE;
            }
        }

        /* Pass SPIR-V data to backend (it will transpile to HLSL/MSL as needed) */
        vio_shader_desc desc = {0};
        desc.format = VIO_SHADER_GLSL; /* Backend expects SPIRV data when format=GLSL */
        desc.vertex_data = shader->vert_spirv;
        desc.vertex_size = shader->vert_spirv_size;
        desc.fragment_data = shader->frag_spirv;
        desc.fragment_size = shader->frag_spirv_size;
        desc.geometry_data     = shader->stage_spirv[VIO_EXTRA_STAGE_INDEX(VIO_STAGE_GEOMETRY)];
        desc.geometry_size     = shader->stage_spirv_size[VIO_EXTRA_STAGE_INDEX(VIO_STAGE_GEOMETRY)];
        desc.tess_control_data = shader->stage_spirv[VIO_EXTRA_STAGE_INDEX(VIO_STAGE_TESS_CONTROL)];
        desc.tess_control_size = shader->stage_spirv_size[VIO_EXTRA_STAGE_INDEX(VIO_STAGE_TESS_CONTROL)];
        desc.tess_eval_data    = shader->stage_spirv[VIO_EXTRA_STAGE_INDEX(VIO_STAGE_TESS_EVAL)];
        desc.tess_eval_size    = shader->stage_spirv_size[VIO_EXTRA_STAGE_INDEX(VIO_STAGE_TESS_EVAL)];
        desc.geometry_hlsl     = hlsl_zv[VIO_EXTRA_STAGE_INDEX(VIO_STAGE_GEOMETRY)] ? Z_STRVAL_P(hlsl_zv[VIO_EXTRA_STAGE_INDEX(VIO_STAGE_GEOMETRY)]) : NULL;
        desc.tess_control_hlsl = hlsl_zv[VIO_EXTRA_STAGE_INDEX(VIO_STAGE_TESS_CONTROL)] ? Z_STRVAL_P(hlsl_zv[VIO_EXTRA_STAGE_INDEX(VIO_STAGE_TESS_CONTROL)]) : NULL;
        desc.tess_eval_hlsl    = hlsl_zv[VIO_EXTRA_STAGE_INDEX(VIO_STAGE_TESS_EVAL)] ? Z_STRVAL_P(hlsl_zv[VIO_EXTRA_STAGE_INDEX(VIO_STAGE_TESS_EVAL)]) : NULL;
        desc.fragment_hlsl     = hlsl_fragment_zv ? Z_STRVAL_P(hlsl_fragment_zv) : NULL;
        desc.view_count        = view_count;
        desc.task_data         = shader->task_spirv;
        desc.task_size         = shader->task_spirv_size;

        /* Sampler registers by name across all stages (OPEN-ITEMS-PLAN A30), in
         * the sampler-map order: fragment, geometry, tess control, tess eval,
         * mesh, task. */
        {
            const uint32_t *ps[6] = {
                shader->frag_spirv,
                shader->stage_spirv[VIO_EXTRA_STAGE_INDEX(VIO_STAGE_GEOMETRY)],
                shader->stage_spirv[VIO_EXTRA_STAGE_INDEX(VIO_STAGE_TESS_CONTROL)],
                shader->stage_spirv[VIO_EXTRA_STAGE_INDEX(VIO_STAGE_TESS_EVAL)],
                shader->vert_spirv,   /* vertex or mesh stage: vertex textures too (A28) */
                shader->is_mesh ? shader->task_spirv : NULL,
            };
            const size_t sz[6] = {
                shader->frag_spirv_size,
                shader->stage_spirv_size[VIO_EXTRA_STAGE_INDEX(VIO_STAGE_GEOMETRY)],
                shader->stage_spirv_size[VIO_EXTRA_STAGE_INDEX(VIO_STAGE_TESS_CONTROL)],
                shader->stage_spirv_size[VIO_EXTRA_STAGE_INDEX(VIO_STAGE_TESS_EVAL)],
                shader->vert_spirv_size,
                shader->is_mesh ? shader->task_spirv_size : 0,
            };
            vio_sampler_plan_build(&shader->sampler_plan, ps, sz, 6);
            shader->sampler_plan.gs_writes_primid = ps[1] && vio_spirv_writes_builtin(ps[1], sz[1], 7);
        }
        /* More texture units than the backend binds per stage: say so instead of
         * silently dropping samplers (SAMPLER-LIMITS-PLAN). */
        {
            int regs = 0;
            for (int i = 0; i < shader->sampler_plan.count; i++)
                if (shader->sampler_plan.reg[i] + 1 > regs) regs = shader->sampler_plan.reg[i] + 1;
            if (ctx->texture_units > 0 && regs > ctx->texture_units) {
                php_error_docref(NULL, E_WARNING,
                    "vio_shader: the shader reads %d texture units, the %s backend binds at most %d per stage "
                    "(vio_backend_info()['samplers']['total'])", regs, ctx->backend->name, ctx->texture_units);
                zval_ptr_dtor(&shader_zval);
                RETURN_FALSE;
            }
        }
        vio_sampler_plan_use(&shader->sampler_plan);
        shader->backend_shader = ctx->backend->compile_shader(&desc);
        vio_sampler_plan_use(NULL);
        if (!shader->backend_shader) {
            php_error_docref(NULL, E_WARNING, "Backend shader compilation failed");
            zval_ptr_dtor(&shader_zval);
            RETURN_FALSE;
        }

        /* Constant blocks of the optional stages (their own b0 on D3D). */
        for (int i = 0; i < VIO_EXTRA_STAGE_COUNT; i++) {
            if (!shader->stage_spirv[i]) continue;
            vio_shader_stage_cb *cb = calloc(1, sizeof(*cb));
            if (!cb) continue;
            shader->stage_cb[i] = cb;
            static const char *const stage_names[VIO_EXTRA_STAGE_COUNT] = { "geometry", "tessellation control", "tessellation evaluation" };
            if (!vio_reflect_stage_uniforms(ctx, shader->stage_spirv[i], shader->stage_spirv_size[i], stage_names[i],
                                            &cb->uniforms, &cb->uniform_count, &cb->total_size, &cb->data)) {
                zval_ptr_dtor(&shader_zval);
                RETURN_FALSE;
            }
            if (cb->total_size > 0 && ctx->backend->create_buffer) {
                vio_buffer_desc cb_desc = {0};
                cb_desc.type = VIO_BUFFER_UNIFORM;
                cb_desc.data = NULL;
                cb_desc.size = cb->total_size;
                cb_desc.binding = 0;
                cb->backend = ctx->backend->create_buffer(&cb_desc);
            }
            shader->stage_cb[i] = cb;
        }

        /* Extract uniform offsets from SPIRV for constant buffer mapping */
        if (shader->vert_spirv) {
            if (!vio_reflect_stage_uniforms(ctx, shader->vert_spirv, shader->vert_spirv_size, shader->is_mesh ? "mesh" : "vertex",
                                            &shader->uniforms, &shader->uniform_count, &shader->cbuffer_total_size, &shader->cbuffer_data)) {
                zval_ptr_dtor(&shader_zval);
                RETURN_FALSE;
            }


            /* Create backend constant buffer for vertex stage */
            if (shader->cbuffer_total_size > 0 && ctx->backend->create_buffer) {
                vio_buffer_desc cb_desc = {0};
                cb_desc.type = VIO_BUFFER_UNIFORM;
                cb_desc.data = NULL;
                cb_desc.size = shader->cbuffer_total_size;
                cb_desc.binding = 0;
                shader->cbuffer_backend = ctx->backend->create_buffer(&cb_desc);
            }
        }

        /* Extract fragment shader uniforms */
        if (shader->frag_spirv) {
            if (!vio_reflect_stage_uniforms(ctx, shader->frag_spirv, shader->frag_spirv_size, "fragment",
                                            &shader->frag_uniforms, &shader->frag_uniform_count, &shader->frag_cbuffer_total_size, &shader->frag_cbuffer_data)) {
                zval_ptr_dtor(&shader_zval);
                RETURN_FALSE;
            }
            /* Create backend constant buffer for fragment stage */
            if (shader->frag_cbuffer_total_size > 0 && ctx->backend->create_buffer) {
                vio_buffer_desc cb_desc = {0};
                cb_desc.type = VIO_BUFFER_UNIFORM;
                cb_desc.data = NULL;
                cb_desc.size = shader->frag_cbuffer_total_size;
                cb_desc.binding = 0;
                shader->frag_cbuffer_backend = ctx->backend->create_buffer(&cb_desc);
            }

            /* Extract sampler names from fragment SPIRV for GL->HLSL slot remapping.
             * HLSL binding = index in sampled_images list (matches vio_spirv_to_hlsl). */
            {
                vio_reflect_result frag_reflect = {0};
                char *err = NULL;
                if (vio_spirv_reflect(shader->frag_spirv, shader->frag_spirv_size, &frag_reflect, &err) == 0) {
                    shader->sampler_count = frag_reflect.texture_count < shader->unit_count
                                          ? frag_reflect.texture_count : shader->unit_count;
                    vio_shader_sampler_reserve(shader, shader->sampler_count);
                    /* Recompute the HLSL t-register the cross-compiler assigned to each
                     * sampler. The reflection list here is the SAME sampled_images list,
                     * in the SAME order, that vio_spirv_to_hlsl walks when it assigns
                     * SpvDecorationBinding (vio_shader_reflect.c): one sequence 0,1,2.. for
                     * regular and comparison samplers. So we can
                     * reproduce the exact register by replaying that counter scheme. This is
                     * correct by construction and replaces the fragile "reflection index + 4" guess. */
                    for (int s = 0; s < shader->sampler_count; s++) {
                        strncpy(shader->sampler_names[s], frag_reflect.textures[s].name,
                                sizeof(shader->sampler_names[s]) - 1);
                        int is_depth = frag_reflect.textures[s].is_depth ? 1 : 0;
                        shader->sampler_is_depth[s] = is_depth;
                        shader->sampler_hlsl_reg[s] = s;
                        shader->sampler_unit[s] = (int)frag_reflect.textures[s].binding < shader->unit_count ? (int)frag_reflect.textures[s].binding : 0;
                    }
                    /* Separate textures (texture(sampler2D(u_tex, u_smp), uv), OPEN-ITEMS-PLAN
                     * A23) follow, in reflection order: HLSL gives them t{sampled count + j},
                     * Vulkan and Metal put them at the same list positions. */
                    int nsep = vio_spirv_separate_images(shader->frag_spirv, shader->frag_spirv_size, NULL, shader->unit_count);
                    char (*sep)[64] = emalloc((size_t)(nsep > 0 ? nsep : 1) * sizeof(*sep));
                    nsep = vio_spirv_separate_images(shader->frag_spirv, shader->frag_spirv_size, sep, nsep);
                    vio_shader_sampler_reserve(shader, shader->sampler_count + nsep);
                    for (int j = 0; j < nsep && shader->sampler_count < shader->unit_count; j++) {
                        int s = shader->sampler_count++;
                        snprintf(shader->sampler_names[s], sizeof(shader->sampler_names[s]), "%s", sep[j]);
                        shader->sampler_is_depth[s] = 0;
                        shader->sampler_hlsl_reg[s] = frag_reflect.texture_count + j;
                        shader->sampler_unit[s] = 0;
                    }
                    efree(sep);
                    vio_reflect_free(&frag_reflect);
                }
                if (err) free(err);
                /* The remap table starts unmapped (vio_shader_units_init). */
            }
        }

        /* Samplers that only a geometry / tessellation stage declares (a
         * displacement map read in the domain shader) join the map so
         * vio_set_uniform('u_height', unit) + vio_bind_texture route them.
         * Registers are replayed per stage; a name already mapped by the
         * fragment stage keeps that register (the backends mirror the PS
         * binding into the extra stages at the same register). */
        for (int i = 0; i < VIO_EXTRA_STAGE_COUNT; i++) {
            if (shader->stage_spirv[i]) {
                vio_shader_merge_stage_samplers(shader, shader->stage_spirv[i], shader->stage_spirv_size[i]);
            }
        }
        /* Mesh pipelines (OPEN-ITEMS-PLAN A30): the mesh stage (in vert_spirv)
         * and the task stage read textures too; their samplers follow, mesh
         * first. Every backend replays this order. */
        if (shader->vert_spirv) vio_shader_merge_stage_samplers(shader, shader->vert_spirv, shader->vert_spirv_size);
        if (shader->is_mesh && shader->task_spirv) vio_shader_merge_stage_samplers(shader, shader->task_spirv, shader->task_spirv_size);
        /* Registers from the shader-wide plan the backend compiled with. */
        for (int s = 0; s < shader->sampler_count; s++) {
            for (int k = 0; k < shader->sampler_plan.count; k++) {
                if (strcmp(shader->sampler_plan.names[k], shader->sampler_names[s]) == 0) {
                    shader->sampler_hlsl_reg[s] = shader->sampler_plan.reg[k];
                    break;
                }
            }
        }
    }

    /* Named uniform blocks per stage, fed by vio_bind_buffer (OPEN-ITEMS-PLAN A32).
     * OpenGL sets their members one by one, so it needs the member table too. */
    shader->block_binding = shader->vert_spirv ? vio_spirv_uniform_block_binding(shader->vert_spirv, shader->vert_spirv_size) : -1;
    shader->frag_block_binding = shader->frag_spirv ? vio_spirv_uniform_block_binding(shader->frag_spirv, shader->frag_spirv_size) : -1;
    for (int i = 0; i < VIO_EXTRA_STAGE_COUNT; i++) {
        if (shader->stage_cb[i] && shader->stage_spirv[i])
            shader->stage_cb[i]->block_binding = vio_spirv_uniform_block_binding(shader->stage_spirv[i], shader->stage_spirv_size[i]);
    }
    if (!shader->backend_shader) {
        if (shader->vert_spirv && shader->block_binding >= 0)
            vio_reflect_stage_uniforms(ctx, shader->vert_spirv, shader->vert_spirv_size, "vertex",
                &shader->uniforms, &shader->uniform_count, &shader->cbuffer_total_size, NULL);
        if (shader->frag_spirv && shader->frag_block_binding >= 0)
            vio_reflect_stage_uniforms(ctx, shader->frag_spirv, shader->frag_spirv_size, "fragment",
                &shader->frag_uniforms, &shader->frag_uniform_count, &shader->frag_cbuffer_total_size, NULL);
    }

    shader->valid = 1;
    RETURN_COPY_VALUE(&shader_zval);
}

ZEND_FUNCTION(vio_shader_reflect)
{
    zval *shader_zval;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT_OF_CLASS(shader_zval, vio_shader_ce)
    ZEND_PARSE_PARAMETERS_END();

    vio_shader_object *shader = Z_VIO_SHADER_P(shader_zval);

    if (!shader->valid) {
        php_error_docref(NULL, E_WARNING, "Shader is not valid");
        RETURN_FALSE;
    }

    if (!shader->vert_spirv && !shader->frag_spirv) {
        php_error_docref(NULL, E_WARNING, "Shader has no SPIR-V data for reflection");
        RETURN_FALSE;
    }

    array_init(return_value);

    /* Reflect vertex shader */
    if (shader->vert_spirv) {
        vio_reflect_result result;
        char *error_msg = NULL;
        if (vio_spirv_reflect(shader->vert_spirv, shader->vert_spirv_size, &result, &error_msg) == 0) {
            zval vert_arr;
            array_init(&vert_arr);

            /* Inputs */
            zval inputs_arr;
            array_init(&inputs_arr);
            for (int i = 0; i < result.input_count; i++) {
                zval item;
                array_init(&item);
                add_assoc_string(&item, "name", (char *)result.inputs[i].name);
                add_assoc_long(&item, "location", result.inputs[i].location);
                add_assoc_long(&item, "binding", result.inputs[i].binding);
                add_next_index_zval(&inputs_arr, &item);
            }
            add_assoc_zval(&vert_arr, "inputs", &inputs_arr);

            /* UBOs */
            zval ubos_arr;
            array_init(&ubos_arr);
            for (int i = 0; i < result.ubo_count; i++) {
                zval item;
                array_init(&item);
                add_assoc_string(&item, "name", (char *)result.ubos[i].name);
                add_assoc_long(&item, "set", result.ubos[i].set);
                add_assoc_long(&item, "binding", result.ubos[i].binding);
                add_next_index_zval(&ubos_arr, &item);
            }
            add_assoc_zval(&vert_arr, "ubos", &ubos_arr);

            /* Textures */
            zval tex_arr;
            array_init(&tex_arr);
            for (int i = 0; i < result.texture_count; i++) {
                zval item;
                array_init(&item);
                add_assoc_string(&item, "name", (char *)result.textures[i].name);
                add_assoc_long(&item, "set", result.textures[i].set);
                add_assoc_long(&item, "binding", result.textures[i].binding);
                add_next_index_zval(&tex_arr, &item);
            }
            add_assoc_zval(&vert_arr, "textures", &tex_arr);

            /* Uniforms (push constants) */
            zval uni_arr;
            array_init(&uni_arr);
            for (int i = 0; i < result.uniform_count; i++) {
                zval item;
                array_init(&item);
                add_assoc_string(&item, "name", (char *)result.uniforms[i].name);
                add_assoc_long(&item, "binding", result.uniforms[i].binding);
                add_next_index_zval(&uni_arr, &item);
            }
            add_assoc_zval(&vert_arr, "uniforms", &uni_arr);

            /* Storage buffers (SSBO / StructuredBuffer). Exposed so the engine
             * can validate a vertex-stage SSBO binding for readback-free
             * instancing (VIO_FEATURE_VERTEX_STORAGE). */
            zval ssbo_arr;
            array_init(&ssbo_arr);
            for (int i = 0; i < result.storage_buffer_count; i++) {
                zval item;
                array_init(&item);
                add_assoc_string(&item, "name", (char *)result.storage_buffers[i].name);
                add_assoc_long(&item, "set", result.storage_buffers[i].set);
                add_assoc_long(&item, "binding", result.storage_buffers[i].binding);
                add_next_index_zval(&ssbo_arr, &item);
            }
            add_assoc_zval(&vert_arr, "storage_buffers", &ssbo_arr);

            add_assoc_zval(return_value, "vertex", &vert_arr);
            vio_reflect_free(&result);
        } else {
            php_error_docref(NULL, E_NOTICE, "Vertex reflection failed: %s",
                error_msg ? error_msg : "unknown error");
            free(error_msg);
        }
    }

    /* Reflect fragment shader */
    if (shader->frag_spirv) {
        vio_reflect_result result;
        char *error_msg = NULL;
        if (vio_spirv_reflect(shader->frag_spirv, shader->frag_spirv_size, &result, &error_msg) == 0) {
            zval frag_arr;
            array_init(&frag_arr);

            /* Inputs */
            zval inputs_arr;
            array_init(&inputs_arr);
            for (int i = 0; i < result.input_count; i++) {
                zval item;
                array_init(&item);
                add_assoc_string(&item, "name", (char *)result.inputs[i].name);
                add_assoc_long(&item, "location", result.inputs[i].location);
                add_assoc_long(&item, "binding", result.inputs[i].binding);
                add_next_index_zval(&inputs_arr, &item);
            }
            add_assoc_zval(&frag_arr, "inputs", &inputs_arr);

            /* UBOs */
            zval ubos_arr;
            array_init(&ubos_arr);
            for (int i = 0; i < result.ubo_count; i++) {
                zval item;
                array_init(&item);
                add_assoc_string(&item, "name", (char *)result.ubos[i].name);
                add_assoc_long(&item, "set", result.ubos[i].set);
                add_assoc_long(&item, "binding", result.ubos[i].binding);
                add_next_index_zval(&ubos_arr, &item);
            }
            add_assoc_zval(&frag_arr, "ubos", &ubos_arr);

            /* Textures */
            zval tex_arr;
            array_init(&tex_arr);
            for (int i = 0; i < result.texture_count; i++) {
                zval item;
                array_init(&item);
                add_assoc_string(&item, "name", (char *)result.textures[i].name);
                add_assoc_long(&item, "set", result.textures[i].set);
                add_assoc_long(&item, "binding", result.textures[i].binding);
                add_next_index_zval(&tex_arr, &item);
            }
            add_assoc_zval(&frag_arr, "textures", &tex_arr);

            /* Uniforms (push constants) */
            zval uni_arr;
            array_init(&uni_arr);
            for (int i = 0; i < result.uniform_count; i++) {
                zval item;
                array_init(&item);
                add_assoc_string(&item, "name", (char *)result.uniforms[i].name);
                add_assoc_long(&item, "binding", result.uniforms[i].binding);
                add_next_index_zval(&uni_arr, &item);
            }
            add_assoc_zval(&frag_arr, "uniforms", &uni_arr);

            /* Storage buffers (SSBO / StructuredBuffer) — same as vertex stage. */
            zval ssbo_arr;
            array_init(&ssbo_arr);
            for (int i = 0; i < result.storage_buffer_count; i++) {
                zval item;
                array_init(&item);
                add_assoc_string(&item, "name", (char *)result.storage_buffers[i].name);
                add_assoc_long(&item, "set", result.storage_buffers[i].set);
                add_assoc_long(&item, "binding", result.storage_buffers[i].binding);
                add_next_index_zval(&ssbo_arr, &item);
            }
            add_assoc_zval(&frag_arr, "storage_buffers", &ssbo_arr);

            add_assoc_zval(return_value, "fragment", &frag_arr);
            vio_reflect_free(&result);
        } else {
            php_error_docref(NULL, E_NOTICE, "Fragment reflection failed: %s",
                error_msg ? error_msg : "unknown error");
            free(error_msg);
        }
    }

    /* Optional stages under their vio_shader() config keys. */
    for (int i = 0; i < VIO_EXTRA_STAGE_COUNT; i++) {
        if (!shader->stage_spirv[i]) continue;
        vio_shader_reflect_stage_add(return_value, vio_extra_stage_keys[i], vio_extra_stage_labels[i],
                                     shader->stage_spirv[i], shader->stage_spirv_size[i]);
    }
}

ZEND_FUNCTION(vio_pipeline)
{
    zval *ctx_zval;
    HashTable *config_ht;

    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_ARRAY_HT(config_ht)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);

    if (!ctx->initialized) {
        php_error_docref(NULL, E_WARNING, "Context is not initialized");
        RETURN_FALSE;
    }

    /* Get shader */
    zval *shader_zval = zend_hash_str_find(config_ht, "shader", sizeof("shader") - 1);
    if (!shader_zval || Z_TYPE_P(shader_zval) != IS_OBJECT ||
        !instanceof_function(Z_OBJCE_P(shader_zval), vio_shader_ce)) {
        php_error_docref(NULL, E_WARNING, "vio_pipeline requires 'shader' (VioShader object)");
        RETURN_FALSE;
    }

    vio_shader_object *shader = Z_VIO_SHADER_P(shader_zval);
    if (!shader->valid) {
        php_error_docref(NULL, E_WARNING, "Shader is not valid");
        RETURN_FALSE;
    }

    /* Create VioPipeline object */
    zval pipe_zval;
    object_init_ex(&pipe_zval, vio_pipeline_ce);
    vio_pipeline_object *pipe = Z_VIO_PIPELINE_P(&pipe_zval);

    pipe->shader_program = shader->program;

    /* Parse optional settings */
    zval *val;
    if ((val = zend_hash_str_find(config_ht, "topology", sizeof("topology") - 1)) != NULL) {
        pipe->topology = (vio_topology)zval_get_long(val);
    }
    /* patch_vertices: control points per patch for VIO_PATCHES (1..32, default
     * 3). A shader with tessellation stages draws patches regardless of
     * 'topology' - the backends force it. */
    if ((val = zend_hash_str_find(config_ht, "patch_vertices", sizeof("patch_vertices") - 1)) != NULL) {
        zend_long pv = zval_get_long(val);
        if (pv < 1 || pv > 32) {
            php_error_docref(NULL, E_WARNING, "vio_pipeline: 'patch_vertices' must be 1..32");
            zval_ptr_dtor(&pipe_zval);
            RETURN_FALSE;
        }
        pipe->patch_vertices = (int)pv;
    }
    if (shader->has_tessellation && pipe->topology != VIO_PATCHES) {
        pipe->topology = VIO_PATCHES;
    }
    /* Patches without a tessellation stage are invalid on every API (GL
     * INVALID_OPERATION, Vulkan / D3D12 reject the pipeline); refuse up front. */
    if (pipe->topology >= VIO_LINES_ADJACENCY && pipe->topology <= VIO_TRIANGLE_STRIP_ADJACENCY && !shader->has_geometry) {
        /* The neighbour vertices only reach a geometry stage. */
        php_error_docref(NULL, E_WARNING, "vio_pipeline: adjacency topologies need a shader with a 'geometry' stage");
        zval_ptr_dtor(&pipe_zval);
        RETURN_FALSE;
    }
    if (pipe->topology == VIO_PATCHES && !shader->has_tessellation) {
        php_error_docref(NULL, E_WARNING, "vio_pipeline: VIO_PATCHES needs a shader with 'tess_control' and 'tess_eval' stages");
        zval_ptr_dtor(&pipe_zval);
        RETURN_FALSE;
    }
    if ((val = zend_hash_str_find(config_ht, "cull_mode", sizeof("cull_mode") - 1)) != NULL) {
        pipe->cull_mode = (vio_cull_mode)zval_get_long(val);
    }
    if ((val = zend_hash_str_find(config_ht, "depth_test", sizeof("depth_test") - 1)) != NULL) {
        pipe->depth_test = zend_is_true(val);
    }
    if ((val = zend_hash_str_find(config_ht, "depth_func", sizeof("depth_func") - 1)) != NULL) {
        pipe->depth_func = (vio_depth_func)zval_get_long(val);
    }
    if ((val = zend_hash_str_find(config_ht, "blend", sizeof("blend") - 1)) != NULL) {
        pipe->blend = (vio_blend_mode)zval_get_long(val);
    }
    /* depth_write: keep testing against depth but don't write it (sky domes,
     * sorted transparency). color_mask: VIO_COLOR_* bits, e.g. VIO_COLOR_RGB
     * leaves the destination alpha untouched. */
    if ((val = zend_hash_str_find(config_ht, "depth_write", sizeof("depth_write") - 1)) != NULL) {
        pipe->depth_write = zend_is_true(val);
    }
    if ((val = zend_hash_str_find(config_ht, "color_mask", sizeof("color_mask") - 1)) != NULL) {
        pipe->color_mask = (int)(zval_get_long(val) & VIO_COLOR_RGBA);
    }
    if ((val = zend_hash_str_find(config_ht, "depth_bias", sizeof("depth_bias") - 1)) != NULL) {
        pipe->depth_bias = (float)zval_get_double(val);
    }
    if ((val = zend_hash_str_find(config_ht, "slope_scaled_depth_bias", sizeof("slope_scaled_depth_bias") - 1)) != NULL) {
        pipe->slope_scaled_depth_bias = (float)zval_get_double(val);
    }
    /* Stencil test: 'stencil' => ['func' => VIO_CMP_*, 'ref' => n, 'read_mask' => m,
     * 'write_mask' => m, 'pass' => VIO_STENCIL_*, 'fail' => VIO_STENCIL_*,
     * 'depth_fail' => VIO_STENCIL_*]. Giving the array enables the test (unless
     * 'enabled' => false); missing keys default to ALWAYS / 0 / 0xFF / KEEP, i.e.
     * a pipeline that writes the reference value everywhere it draws when 'pass'
     * is REPLACE, and a pure read test when only 'func' + 'ref' are set. */
    pipe->stencil_func = VIO_CMP_ALWAYS;
    pipe->stencil_read_mask = 0xFF;
    pipe->stencil_write_mask = 0xFF;
    if ((val = zend_hash_str_find(config_ht, "stencil", sizeof("stencil") - 1)) != NULL && Z_TYPE_P(val) == IS_ARRAY) {
        HashTable *st = Z_ARRVAL_P(val);
        zval *sv;
        pipe->stencil_enable = 1;
        if ((sv = zend_hash_str_find(st, "enabled", sizeof("enabled") - 1)) != NULL) pipe->stencil_enable = zend_is_true(sv) ? 1 : 0;
        if ((sv = zend_hash_str_find(st, "func", sizeof("func") - 1)) != NULL) pipe->stencil_func = (int)(zval_get_long(sv) & 7);
        if ((sv = zend_hash_str_find(st, "ref", sizeof("ref") - 1)) != NULL) pipe->stencil_ref = (int)(zval_get_long(sv) & 0xFF);
        if ((sv = zend_hash_str_find(st, "read_mask", sizeof("read_mask") - 1)) != NULL) pipe->stencil_read_mask = (int)(zval_get_long(sv) & 0xFF);
        if ((sv = zend_hash_str_find(st, "write_mask", sizeof("write_mask") - 1)) != NULL) pipe->stencil_write_mask = (int)(zval_get_long(sv) & 0xFF);
        if ((sv = zend_hash_str_find(st, "pass", sizeof("pass") - 1)) != NULL) pipe->stencil_pass_op = (int)(zval_get_long(sv) & 7);
        if ((sv = zend_hash_str_find(st, "fail", sizeof("fail") - 1)) != NULL) pipe->stencil_fail_op = (int)(zval_get_long(sv) & 7);
        if ((sv = zend_hash_str_find(st, "depth_fail", sizeof("depth_fail") - 1)) != NULL) pipe->stencil_depth_fail_op = (int)(zval_get_long(sv) & 7);
    }
    /* Optional 'hdr' flag: when true the PSO's render-target (RTV) format becomes
     * FP16 (R16G16B16A16_FLOAT) instead of the default R8G8B8A8_UNORM. Needed when
     * the pipeline draws into a vio_render_target created with 'hdr' => true, since
     * D3D12 requires the PSO RTV format to match the bound target's format. Default
     * 0 keeps every existing pipeline byte-for-byte at R8G8B8A8_UNORM. */
    if ((val = zend_hash_str_find(config_ht, "hdr", sizeof("hdr") - 1)) != NULL) {
        pipe->hdr_output = zend_is_true(val) ? 1 : 0;
    }
    /* MRT: 'attachments' => [VIO_FORMAT_*, ...] declares the colour outputs the
     * pipeline writes. Only D3D12 needs it (PSO RTV formats are immutable
     * there); Metal / GL / D3D11 derive the layout from the bound target. */
    if ((val = zend_hash_str_find(config_ht, "attachments", sizeof("attachments") - 1)) != NULL &&
        Z_TYPE_P(val) == IS_ARRAY) {
        zval *fz;
        pipe->color_count = 0;
        ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(val), fz) {
            if (pipe->color_count >= VIO_MAX_COLOR_ATTACHMENTS) break;
            pipe->color_formats[pipe->color_count++] = (int)zval_get_long(fz);
        } ZEND_HASH_FOREACH_END();
    }
    /* Per-attachment blend / write mask (MRT). 'attachment_blend' => [VIO_BLEND_*, ...]
     * and 'attachment_color_mask' => [VIO_COLOR_*, ...] are indexed by colour attachment;
     * entries not given fall back to the scalar 'blend' / 'color_mask'. This is what lets
     * a transparent pass alpha-blend into the colour attachments of a G-buffer target
     * while leaving (or fully overwriting) the data attachment. */
    for (int ai = 0; ai < VIO_MAX_COLOR_ATTACHMENTS; ai++) {
        pipe->attachment_blend[ai] = (int)pipe->blend;
        pipe->attachment_mask[ai]  = pipe->color_mask;
    }
    if ((val = zend_hash_str_find(config_ht, "attachment_blend", sizeof("attachment_blend") - 1)) != NULL &&
        Z_TYPE_P(val) == IS_ARRAY) {
        zval *bz; int ai = 0;
        ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(val), bz) {
            if (ai >= VIO_MAX_COLOR_ATTACHMENTS) break;
            pipe->attachment_blend[ai++] = (int)zval_get_long(bz);
        } ZEND_HASH_FOREACH_END();
        pipe->per_attachment = 1;
    }
    if ((val = zend_hash_str_find(config_ht, "attachment_color_mask", sizeof("attachment_color_mask") - 1)) != NULL &&
        Z_TYPE_P(val) == IS_ARRAY) {
        zval *mz; int ai = 0;
        ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(val), mz) {
            if (ai >= VIO_MAX_COLOR_ATTACHMENTS) break;
            pipe->attachment_mask[ai++] = (int)(zval_get_long(mz) & VIO_COLOR_RGBA);
        } ZEND_HASH_FOREACH_END();
        pipe->per_attachment = 1;
    }

    /* Store backend shader reference for lazy pipeline creation */
    pipe->backend_shader = shader->backend_shader;
    pipe->shader_ref = shader;
    pipe->backend = ctx->backend;

    /* Hold a strong reference to the VioShader zend_object so the pipeline keeps
     * its shader alive. vio_bind_pipeline assigns shader_ref to
     * ctx->bound_shader_object, which vio_set_uniform / vio_draw later
     * dereference; if the only PHP owner of the VioShader was a local that fell
     * out of scope after vio_pipeline() returned, the object would be freed and
     * those dereferences would walk freed memory (observed as a 0xC0000005 in
     * the shadow-debug pass, whose shader was an unstored local). */
    pipe->shader_obj = Z_OBJ_P(shader_zval);
    GC_ADDREF(pipe->shader_obj);

    /* Create backend pipeline (D3D11/D3D12/Vulkan) */
    if (strcmp(ctx->backend->name, "opengl") != 0 &&
        shader->backend_shader && ctx->backend->create_pipeline) {

        /* Build vertex layout from shader SPIR-V reflection */
        vio_vertex_attrib layout[16];
        int attrib_count = 0;

        if (shader->vert_spirv && shader->vert_spirv_size > 0) {
            vio_reflect_result reflect = {0};
            char *err = NULL;
            if (vio_spirv_reflect(shader->vert_spirv, shader->vert_spirv_size, &reflect, &err) == 0) {
                for (int i = 0; i < reflect.input_count && attrib_count < 16; i++) {
                    /* Map SPIRV vecsize to VIO format (enum values match: 1=FLOAT1..4=FLOAT4) */
                    unsigned int vs = reflect.inputs[i].vecsize;
                    if (vs < 1 || vs > 4) vs = 3;
                    /* A matrix input (`in mat4 aModel`, per-instance transforms)
                     * occupies one location per column; SPIRV-Cross emits one
                     * TEXCOORD{location + c} element per column, so the input
                     * layout must list every column or the PSO fails with
                     * E_INVALIDARG (D3D) / a missing attribute (Metal). */
                    unsigned int cols = reflect.inputs[i].columns > 0 ? reflect.inputs[i].columns : 1;
                    for (unsigned int c = 0; c < cols && attrib_count < 16; c++) {
                        layout[attrib_count].location = reflect.inputs[i].location + c;
                        layout[attrib_count].format = (vio_format)vs;
                        /* SPIRV-Cross maps all GLSL inputs to TEXCOORD{location} in HLSL */
                        layout[attrib_count].usage = VIO_TEXCOORD;
                        layout[attrib_count].matrix_columns = cols > 1 ? (int)cols : 0;
                        layout[attrib_count].matrix_column  = (int)c;
                        attrib_count++;
                    }
                }
                vio_reflect_free(&reflect);
            }
            if (err) free(err);
        }

        /* Fallback: at least position attribute */
        if (attrib_count == 0) {
            layout[0].location = 0;
            layout[0].format = VIO_FLOAT3;
            layout[0].usage = VIO_TEXCOORD;
            attrib_count = 1;
        }

        /* Sort attributes by location ascending. The backend assigns each
         * attribute's AlignedByteOffset incrementally in ARRAY order, which only
         * matches the vertex buffer (attributes packed in increasing-location
         * order) if the array is location-sorted. SPIRV-Cross does NOT guarantee
         * reflection order == location order: e.g. postprocess.vert reflects
         * a_uv(loc1) before a_position(loc0), producing offsets [uv@0, pos@8]
         * instead of [pos@0, uv@12] — which fed a_position garbage and collapsed
         * the fullscreen blit quad to a single point (black offscreen present,
         * no FXAA/SSAO). Sorting here makes the offsets match the buffer. */
        for (int a = 0; a < attrib_count - 1; a++) {
            for (int b = 0; b < attrib_count - 1 - a; b++) {
                if (layout[b].location > layout[b + 1].location) {
                    vio_vertex_attrib tmp = layout[b];
                    layout[b] = layout[b + 1];
                    layout[b + 1] = tmp;
                }
            }
        }

        vio_pipeline_desc desc = {0};
        desc.shader = shader->backend_shader;
        desc.vertex_layout = layout;
        desc.vertex_attrib_count = attrib_count;
        desc.topology = pipe->topology;
        desc.cull_mode = pipe->cull_mode;
        desc.depth_test = pipe->depth_test;
        desc.depth_func = pipe->depth_func;
        desc.blend = pipe->blend;
        desc.depth_write = pipe->depth_write;
        desc.color_mask = pipe->color_mask;
        desc.depth_bias = pipe->depth_bias;
        desc.slope_scaled_depth_bias = pipe->slope_scaled_depth_bias;
        desc.hdr_output = pipe->hdr_output;
        desc.color_count = pipe->color_count;
        memcpy(desc.color_formats, pipe->color_formats, sizeof(desc.color_formats));
        desc.per_attachment = pipe->per_attachment;
        memcpy(desc.attachment_blend, pipe->attachment_blend, sizeof(desc.attachment_blend));
        memcpy(desc.attachment_mask, pipe->attachment_mask, sizeof(desc.attachment_mask));
        desc.stencil_enable = pipe->stencil_enable;
        desc.stencil_func = pipe->stencil_func;
        desc.stencil_ref = pipe->stencil_ref;
        desc.stencil_read_mask = pipe->stencil_read_mask;
        desc.stencil_write_mask = pipe->stencil_write_mask;
        desc.stencil_pass_op = pipe->stencil_pass_op;
        desc.stencil_fail_op = pipe->stencil_fail_op;
        desc.stencil_depth_fail_op = pipe->stencil_depth_fail_op;
        desc.patch_vertices = pipe->patch_vertices;
        desc.view_count = shader->view_count;

        vio_sampler_plan_use(&shader->sampler_plan);   /* HS variants translate here */
        pipe->backend_pipeline = ctx->backend->create_pipeline(&desc);
        vio_sampler_plan_use(NULL);
        /* The backend has warned (e.g. a PSO the driver rejects). Returning the
         * object anyway let callers draw with no pipeline state bound, which
         * crashed D3D12 at the end of the frame. Backends without a 3D
         * pipeline (null) return NULL by design and keep the old behaviour. */
        if (!pipe->backend_pipeline && ctx->backend->supports_feature
            && ctx->backend->supports_feature(VIO_FEATURE_3D_PIPELINE)) {
            zval_ptr_dtor(&pipe_zval);
            RETURN_FALSE;
        }
    }

    pipe->valid = 1;
    RETURN_COPY_VALUE(&pipe_zval);
}

/* Bind a pipeline: vio_bind_pipeline and every record of vio_submit_batch go
 * through here, so a batch's pipeline switch does exactly what the single call
 * does (Metal: the shader's cbuffers, found missing by test 169 on the CI). */
static void vio_bind_pipeline_core(vio_context_object *ctx, vio_pipeline_object *pipe)
{
    /* Track bound shader in context for vio_draw() and uniform cbuffer */
    ctx->bound_shader_program = pipe->shader_program;
    ctx->bound_shader_object = pipe->shader_ref;

    /* OpenGL: apply the pipeline's GL state (program, cull/depth/blend etc.) */
    if (ctx->backend->bind_pipeline_state) {
        ctx->backend->bind_pipeline_state(pipe);
    }

    /* D3D11/D3D12/Vulkan: dispatch the backend's own pipeline-bind */
    if (!ctx->backend->bind_pipeline_state &&
        pipe->backend_pipeline && ctx->backend->bind_pipeline) {
        ctx->backend->bind_pipeline(pipe->backend_pipeline);
    }

#ifdef HAVE_METAL
    /* Metal has no buffer renaming, so the backend re-uploads the shader's
     * cbuffer shadow into a fresh ring slice on EVERY draw (like the D3D12
     * per-draw cbuffer heap). Tell it which cbuffers belong to this pipeline. */
    if (strcmp(ctx->backend->name, "metal") == 0 && pipe->shader_ref) {
        vio_shader_object *msh = (vio_shader_object *)pipe->shader_ref;
        vio_metal_set_shader_cbuffers(msh->cbuffer_backend, msh->frag_cbuffer_backend);
    }
#endif
}

ZEND_FUNCTION(vio_bind_pipeline)
{
    zval *ctx_zval;
    zval *pipe_zval;

    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_OBJECT_OF_CLASS(pipe_zval, vio_pipeline_ce)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);

    if (!ctx->initialized || !ctx->in_frame) {
        php_error_docref(NULL, E_WARNING, "Must call vio_bind_pipeline between vio_begin and vio_end");
        return;
    }

    vio_pipeline_object *pipe = Z_VIO_PIPELINE_P(pipe_zval);
    if (!pipe->valid) {
        php_error_docref(NULL, E_WARNING, "Pipeline is not valid");
        return;
    }

    vio_bind_pipeline_core(ctx, pipe);
}

/* 'srgb' => true on a texture of `format`: only colour formats have an sRGB
 * twin, and the backend must wire it (VIO_FEATURE_TEXTURE_SRGB). */
static int vio_texture_check_srgb(vio_context_object *ctx, int format, const char *fn)
{
    if (!vio_texfmt_has_srgb(format)) {
        php_error_docref(NULL, E_WARNING, "%s: 'srgb' needs RGBA8, BC1, BC3, BC7 or ASTC data (format %d has no sRGB variant)", fn, format);
        return -1;
    }
    if (!ctx->backend->supports_feature || !ctx->backend->supports_feature(VIO_FEATURE_TEXTURE_SRGB)) {
        php_error_docref(NULL, E_WARNING, "%s: sRGB textures are not supported on backend '%s' (VIO_FEATURE_TEXTURE_SRGB)", fn, ctx->backend->name);
        return -1;
    }
    return 0;
}

/* GAP-PHASE5 Block 9: texture arrays, block-compressed data and pre-built mip
 * chains take the descriptor path on every backend - OpenGL through
 * upload_texture_ex (writes texture_id), the others through create_texture.
 * The feature flags gate it honestly. tex is filled on success (returns 0). */
static int vio_texture_create_extended(vio_context_object *ctx, vio_texture_object *tex, vio_texture_desc *desc)
{
    int compressed = vio_texfmt_is_compressed(desc->format);
    if (desc->layers > 1 && !ctx->backend->supports_feature(VIO_FEATURE_TEXTURE_ARRAY)) {
        php_error_docref(NULL, E_WARNING, "vio_texture: texture arrays are not supported on backend '%s' (VIO_FEATURE_TEXTURE_ARRAY)", ctx->backend->name);
        return -1;
    }
    if (vio_texfmt_is_astc(desc->format)) {
        if (!ctx->backend->supports_feature(VIO_FEATURE_TEXTURE_COMPRESSION_ASTC)) {
            php_error_docref(NULL, E_WARNING, "vio_texture: ASTC textures are not supported on backend '%s' (VIO_FEATURE_TEXTURE_COMPRESSION_ASTC)", ctx->backend->name);
            return -1;
        }
    } else if (compressed && !ctx->backend->supports_feature(VIO_FEATURE_TEXTURE_COMPRESSION_BC)) {
        php_error_docref(NULL, E_WARNING, "vio_texture: block-compressed textures are not supported on backend '%s' (VIO_FEATURE_TEXTURE_COMPRESSION_BC)", ctx->backend->name);
        return -1;
    }
    tex->width      = desc->width;
    tex->height     = desc->height;
    tex->layers     = desc->layers > 1 ? desc->layers : 1;
    tex->is_array   = desc->layers > 1;
    tex->format     = desc->format;
    tex->channels   = vio_texfmt_channels(desc->format);
    tex->mip_levels = desc->mip_levels > 1 ? desc->mip_levels : 1;
    tex->srgb       = desc->srgb;
    desc->single_channel = desc->format == VIO_FORMAT_R8;
    if (ctx->backend->upload_texture_ex) {
        if (ctx->backend->upload_texture_ex(tex, desc) != 0) {
            php_error_docref(NULL, E_WARNING, "vio_texture: backend upload failed (format %d, %d layer%s, %d level%s)",
                             desc->format, tex->layers, tex->layers == 1 ? "" : "s", tex->mip_levels, tex->mip_levels == 1 ? "" : "s");
            return -1;
        }
    } else if (ctx->backend->create_texture) {
        tex->backend_texture = ctx->backend->create_texture(desc);
        if (!tex->backend_texture) {
            php_error_docref(NULL, E_WARNING, "vio_texture: backend texture creation failed (format %d, %d layer%s, %d level%s)",
                             desc->format, tex->layers, tex->layers == 1 ? "" : "s", tex->mip_levels, tex->mip_levels == 1 ? "" : "s");
            return -1;
        }
    } else {
        php_error_docref(NULL, E_WARNING, "vio_texture: backend '%s' has no texture path", ctx->backend->name);
        return -1;
    }
    tex->valid = 1;
    return 0;
}

/* vio_texture_ktx2(ctx, bytes, options): a KTX2 container (R8 / RGBA8 / BC1 /
 * BC3 / BC4 / BC5 / BC7, 2D or 2D array, no supercompression) becomes a
 * texture with its stored mip chain; six faces a VioCubemap, a depth a 3D
 * texture (uncompressed). 'mip_offset' drops the N largest levels
 * (texture-quality tiers), 'filter' / 'wrap' / 'anisotropy' as vio_texture,
 * 'mipmaps' => true generates a chain for single-level uncompressed files. */
ZEND_FUNCTION(vio_texture_ktx2)
{
    zval *ctx_zval;
    zend_string *bytes;
    HashTable *opts = NULL;
    ZEND_PARSE_PARAMETERS_START(2, 3)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_STR(bytes)
        Z_PARAM_OPTIONAL
        Z_PARAM_ARRAY_HT_OR_NULL(opts)
    ZEND_PARSE_PARAMETERS_END();
    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    if (!ctx->initialized) {
        php_error_docref(NULL, E_WARNING, "Context is not initialized");
        RETURN_FALSE;
    }
    vio_ktx2_info info;
    char err[160];
    if (vio_ktx2_parse((const uint8_t *)ZSTR_VAL(bytes), ZSTR_LEN(bytes), &info, err, sizeof(err)) != 0) {
        php_error_docref(NULL, E_WARNING, "vio_texture_ktx2: %s", err);
        RETURN_FALSE;
    }
    zend_long mip_offset = 0, filter = VIO_FILTER_LINEAR, wrap = VIO_WRAP_REPEAT, anisotropy = 1;
    int want_mipmaps = 0, want_srgb = 0;
    zval *val;
    if (opts) {
        if ((val = zend_hash_str_find(opts, "srgb", sizeof("srgb") - 1)) != NULL) want_srgb = zend_is_true(val);
        if ((val = zend_hash_str_find(opts, "mip_offset", sizeof("mip_offset") - 1)) != NULL) mip_offset = zval_get_long(val);
        if ((val = zend_hash_str_find(opts, "filter", sizeof("filter") - 1)) != NULL) filter = zval_get_long(val);
        if ((val = zend_hash_str_find(opts, "wrap", sizeof("wrap") - 1)) != NULL) wrap = zval_get_long(val);
        if ((val = zend_hash_str_find(opts, "anisotropy", sizeof("anisotropy") - 1)) != NULL) {
            zend_long a = zval_get_long(val);
            anisotropy = a < 1 ? 1 : (a > 16 ? 16 : a);
        }
        if ((val = zend_hash_str_find(opts, "mipmaps", sizeof("mipmaps") - 1)) != NULL) want_mipmaps = zend_is_true(val);
    }
    /* 'srgb' => true honours an _SRGB container; a UNORM container stays linear. */
    if (want_srgb && info.srgb) {
        if (info.faces == 6 || info.depth > 1) {
            php_error_docref(NULL, E_WARNING, "vio_texture_ktx2: 'srgb' is supported for 2D textures and 2D arrays, not for %s", info.faces == 6 ? "cubemaps" : "3D textures");
            RETURN_FALSE;
        }
        if (vio_texture_check_srgb(ctx, info.vio_format, "vio_texture_ktx2") != 0) {
            RETURN_FALSE;
        }
    }
    /* Six faces -> VioCubemap, a depth -> 3D VioTexture (OPEN-ITEMS-PLAN A35), both
     * through the public constructors so every backend path stays the same.
     * Uncompressed only (RGBA8; R8 expands to grey); the base is level
     * 'mip_offset', further cube levels are rebuilt by 'mipmaps'. */
    if (info.faces == 6 || info.depth > 1) {
        int cube = info.faces == 6;
        if (info.vio_format != VIO_FORMAT_RGBA8 && info.vio_format != VIO_FORMAT_R8) {
            php_error_docref(NULL, E_WARNING, "vio_texture_ktx2: %s KTX2 files must be RGBA8 or R8 (block-compressed %s are not supported)",
                             cube ? "cubemap" : "3D", cube ? "cubemaps" : "volumes");
            RETURN_FALSE;
        }
        int lvl = (int)(mip_offset < 0 ? 0 : (mip_offset > info.levels - 1 ? info.levels - 1 : mip_offset));
        int lw = info.width, lh = info.height, ld = info.depth;
        for (int l = 0; l < lvl; l++) { lw = lw > 1 ? lw / 2 : 1; lh = lh > 1 ? lh / 2 : 1; ld = ld > 1 ? ld / 2 : 1; }
        size_t texels = (size_t)lw * (size_t)lh * (size_t)(cube ? 6 : ld);
        const uint8_t *src = (const uint8_t *)ZSTR_VAL(bytes) + info.level_offset[lvl];
        zend_string *rgba = zend_string_alloc(texels * 4, 0);
        uint8_t *dst = (uint8_t *)ZSTR_VAL(rgba);
        if (info.vio_format == VIO_FORMAT_R8) {
            for (size_t i = 0; i < texels; i++) { dst[i * 4] = dst[i * 4 + 1] = dst[i * 4 + 2] = src[i]; dst[i * 4 + 3] = 255; }
        } else {
            memcpy(dst, src, texels * 4);
        }
        ZSTR_VAL(rgba)[texels * 4] = '\0';
        zval cfg, fn, args[2];
        array_init(&cfg);
        if (cube) {
            zval faces;
            size_t face_bytes = (size_t)lw * (size_t)lh * 4;
            array_init(&faces);
            for (int f = 0; f < 6; f++) add_next_index_stringl(&faces, ZSTR_VAL(rgba) + (size_t)f * face_bytes, face_bytes);
            add_assoc_zval(&cfg, "faces", &faces);
            add_assoc_long(&cfg, "width", lw);
            add_assoc_long(&cfg, "height", lh);
            add_assoc_bool(&cfg, "mipmaps", want_mipmaps || info.levels - lvl > 1);
            ZVAL_STRING(&fn, "vio_cubemap");
        } else {
            add_assoc_str(&cfg, "data", zend_string_copy(rgba));
            add_assoc_long(&cfg, "width", lw);
            add_assoc_long(&cfg, "height", lh);
            add_assoc_long(&cfg, "depth", ld);
            add_assoc_long(&cfg, "filter", filter);
            add_assoc_long(&cfg, "wrap", wrap);
            add_assoc_long(&cfg, "anisotropy", anisotropy);
            ZVAL_STRING(&fn, "vio_texture_3d");
        }
        zend_string_release(rgba);
        ZVAL_COPY(&args[0], ctx_zval);
        ZVAL_COPY_VALUE(&args[1], &cfg);
        if (call_user_function(NULL, NULL, &fn, return_value, 2, args) != SUCCESS) RETVAL_FALSE;
        zval_ptr_dtor(&fn);
        zval_ptr_dtor(&args[0]);
        zval_ptr_dtor(&cfg);
        return;
    }
    uint8_t *data = NULL;
    size_t data_len = 0;
    int w = 0, h = 0, levels = 0;
    if (vio_ktx2_repack(&info, (const uint8_t *)ZSTR_VAL(bytes), ZSTR_LEN(bytes), (int)mip_offset, &data, &data_len, &w, &h, &levels) != 0) {
        php_error_docref(NULL, E_WARNING, "vio_texture_ktx2: could not unpack the level data");
        RETURN_FALSE;
    }

    zval tex_zval;
    object_init_ex(&tex_zval, vio_texture_ce);
    vio_texture_object *tex = Z_VIO_TEXTURE_P(&tex_zval);
    tex->backend    = ctx->backend;
    tex->filter     = (vio_filter)filter;
    tex->wrap       = (vio_wrap)wrap;
    tex->anisotropy = (int)anisotropy;

    vio_texture_desc desc = {0};
    desc.data       = data;
    desc.data_size  = data_len;
    desc.width      = w;
    desc.height     = h;
    desc.filter     = tex->filter;
    desc.wrap       = tex->wrap;
    desc.anisotropy = tex->anisotropy;
    desc.format     = info.vio_format;
    desc.layers     = info.layers;
    desc.mip_levels = levels;
    desc.mipmaps    = want_mipmaps && levels == 1 && !vio_texfmt_is_compressed(info.vio_format);
    desc.srgb       = want_srgb && info.srgb;
    int rc = vio_texture_create_extended(ctx, tex, &desc);
    free(data);
    if (rc != 0) {
        zval_ptr_dtor(&tex_zval);
        RETURN_FALSE;
    }
    RETURN_COPY_VALUE(&tex_zval);
}

ZEND_FUNCTION(vio_texture)
{
    zval *ctx_zval;
    HashTable *config_ht;

    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_ARRAY_HT(config_ht)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);

    if (!ctx->initialized) {
        php_error_docref(NULL, E_WARNING, "Context is not initialized");
        RETURN_FALSE;
    }

    /* Create VioTexture object */
    zval tex_zval;
    object_init_ex(&tex_zval, vio_texture_ce);
    vio_texture_object *tex = Z_VIO_TEXTURE_P(&tex_zval);
    tex->backend = ctx->backend;

    /* Parse filter/wrap options */
    zval *val;
    if ((val = zend_hash_str_find(config_ht, "filter", sizeof("filter") - 1)) != NULL) {
        tex->filter = (vio_filter)zval_get_long(val);
    }
    if ((val = zend_hash_str_find(config_ht, "wrap", sizeof("wrap") - 1)) != NULL) {
        tex->wrap = (vio_wrap)zval_get_long(val);
    }
    /* 'anisotropy' => 1..16: anisotropic filtering (needs a LINEAR filter to
     * matter). 0/1/absent = off. Backends clamp to their device limit; Metal
     * ignores it for now. */
    if ((val = zend_hash_str_find(config_ht, "anisotropy", sizeof("anisotropy") - 1)) != NULL) {
        zend_long a = zval_get_long(val);
        tex->anisotropy = a < 1 ? 1 : (a > 16 ? 16 : (int)a);
    }

    /* GAP-PHASE5 Block 9: 'format' (VIO_FORMAT_BC1/3/4/5/7 block-compressed
     * data), 'layers' (2D texture array), 'mip_levels' (levels already present
     * in 'data'). Any of them routes through the descriptor path below. */
    int tex_format = VIO_FORMAT_RGBA8, layers = 1, mip_levels = 1;
    if ((val = zend_hash_str_find(config_ht, "format", sizeof("format") - 1)) != NULL) tex_format = (int)zval_get_long(val);
    if ((val = zend_hash_str_find(config_ht, "layers", sizeof("layers") - 1)) != NULL) layers = (int)zval_get_long(val);
    if ((val = zend_hash_str_find(config_ht, "mip_levels", sizeof("mip_levels") - 1)) != NULL) mip_levels = (int)zval_get_long(val);
    if (layers < 1) layers = 1;
    if (mip_levels < 1) mip_levels = 1;
    if (tex_format != VIO_FORMAT_RGBA8 && !vio_texfmt_is_compressed(tex_format)) {
        php_error_docref(NULL, E_WARNING, "vio_texture: 'format' must be VIO_FORMAT_RGBA8 or one of VIO_FORMAT_BC1/BC3/BC4/BC5/BC7");
        zval_ptr_dtor(&tex_zval);
        RETURN_FALSE;
    }
    if (layers > 2048 || mip_levels > 16) {
        php_error_docref(NULL, E_WARNING, "vio_texture: 'layers' (<= 2048) or 'mip_levels' (<= 16) out of range");
        zval_ptr_dtor(&tex_zval);
        RETURN_FALSE;
    }
    int extended = layers > 1 || mip_levels > 1 || vio_texfmt_is_compressed(tex_format);

    /* 'srgb' => true: the colour channels are sRGB encoded. */
    int srgb = (val = zend_hash_str_find(config_ht, "srgb", sizeof("srgb") - 1)) != NULL && zend_is_true(val);
    if (srgb) {
        zval *st = zend_hash_str_find(config_ht, "storage", sizeof("storage") - 1);
        if (st && zend_is_true(st)) {
            php_error_docref(NULL, E_WARNING, "vio_texture: 'srgb' cannot be combined with 'storage' (sRGB formats are not writable images)");
            zval_ptr_dtor(&tex_zval);
            RETURN_FALSE;
        }
        if (vio_texture_check_srgb(ctx, tex_format, "vio_texture") != 0) {
            zval_ptr_dtor(&tex_zval);
            RETURN_FALSE;
        }
    }

    /* Load from file or raw data */
    zval *file_zval = zend_hash_str_find(config_ht, "file", sizeof("file") - 1);
    zval *data_zval = zend_hash_str_find(config_ht, "data", sizeof("data") - 1);
    zval *width_zval = zend_hash_str_find(config_ht, "width", sizeof("width") - 1);
    zval *height_zval = zend_hash_str_find(config_ht, "height", sizeof("height") - 1);

    unsigned char *pixels = NULL;
    int w = 0, h = 0, channels = 0;
    int from_stbi = 0;
    int zero_filled = 0;

    /* 'storage' => true: the texture doubles as a compute storage image
     * (image2D). Such textures are typically written by a kernel first, so
     * 'data' may be omitted — the backend then starts from zeroed pixels. */
    zval *storage_zval = zend_hash_str_find(config_ht, "storage", sizeof("storage") - 1);
    int storage = (storage_zval && zend_is_true(storage_zval)) ? 1 : 0;
    if (storage && !(file_zval && Z_TYPE_P(file_zval) == IS_STRING) &&
        !(data_zval && Z_TYPE_P(data_zval) == IS_STRING) && width_zval && height_zval) {
        w = (int)zval_get_long(width_zval);
        h = (int)zval_get_long(height_zval);
        if (w <= 0 || h <= 0) {
            php_error_docref(NULL, E_WARNING,
                "vio_texture: width/height must be positive (got %dx%d)", w, h);
            zval_ptr_dtor(&tex_zval);
            RETURN_FALSE;
        }
        pixels = (unsigned char *)ecalloc((size_t)w * (size_t)h, 4);
        channels = 4;
        zero_filled = 1;
    } else if (file_zval && Z_TYPE_P(file_zval) == IS_STRING) {
        /* Load from file using stb_image */
        pixels = vio_image_load(Z_STRVAL_P(file_zval), &w, &h, &channels, 4);
        if (!pixels) {
            php_error_docref(NULL, E_WARNING, "Failed to load texture: %s", vio_image_failure_reason());
            zval_ptr_dtor(&tex_zval);
            RETURN_FALSE;
        }
        channels = 4; /* forced RGBA */
        from_stbi = 1;
    } else if (data_zval && Z_TYPE_P(data_zval) == IS_STRING && width_zval && height_zval) {
        /* Raw pixel data */
        w = (int)zval_get_long(width_zval);
        h = (int)zval_get_long(height_zval);
        channels = 4;

        /* Reject non-positive dimensions outright. Previously these were
         * silently accepted and the resulting "texture" had garbage on the
         * GPU (or read past the data buffer for w*h*4 bytes). */
        if (w <= 0 || h <= 0) {
            php_error_docref(NULL, E_WARNING,
                "vio_texture: width/height must be positive (got %dx%d)", w, h);
            zval_ptr_dtor(&tex_zval);
            RETURN_FALSE;
        }

        /* Verify the data buffer is large enough for w*h RGBA bytes.
         * Without this the backend uploaded uninitialised memory past
         * the end of the PHP string (visible as garbage texture content
         * in production, an out-of-bounds read under valgrind/ASAN). */
        size_t need = vio_texfmt_data_size(tex_format, w, h, layers, mip_levels);
        if (mip_levels > vio_texfmt_full_mip_count(w, h)) {
            php_error_docref(NULL, E_WARNING, "vio_texture: %d mip levels exceed the chain of a %dx%d texture", mip_levels, w, h);
            zval_ptr_dtor(&tex_zval);
            RETURN_FALSE;
        }
        if (Z_STRLEN_P(data_zval) < need) {
            php_error_docref(NULL, E_WARNING,
                "vio_texture: data is %zu bytes but %dx%d (format %d, %d layer%s, %d level%s) needs %zu",
                Z_STRLEN_P(data_zval), w, h, tex_format, layers, layers == 1 ? "" : "s", mip_levels, mip_levels == 1 ? "" : "s", need);
            zval_ptr_dtor(&tex_zval);
            RETURN_FALSE;
        }

        pixels = (unsigned char *)Z_STRVAL_P(data_zval);
    } else {
        php_error_docref(NULL, E_WARNING, "vio_texture requires 'file' or 'data'+'width'+'height'");
        zval_ptr_dtor(&tex_zval);
        RETURN_FALSE;
    }

    if (extended && (from_stbi || zero_filled)) {
        php_error_docref(NULL, E_WARNING, "vio_texture: 'format' / 'layers' / 'mip_levels' need raw 'data' (not 'file' or a zero-filled storage image)");
        if (from_stbi) vio_image_free(pixels); else efree(pixels);
        zval_ptr_dtor(&tex_zval);
        RETURN_FALSE;
    }

    tex->width    = w;
    tex->height   = h;
    tex->channels = channels;
    tex->storage  = storage;
    tex->layers   = 1;
    tex->format   = VIO_FORMAT_RGBA8;

    zval *mipmap_zval = zend_hash_str_find(config_ht, "mipmaps", sizeof("mipmaps") - 1);
    int mipmaps = (mipmap_zval && zend_is_true(mipmap_zval)) ? 1 : 0;

    if (extended) {
        vio_texture_desc desc = {0};
        desc.data       = pixels;
        desc.data_size  = vio_texfmt_data_size(tex_format, w, h, layers, mip_levels);
        desc.width      = w;
        desc.height     = h;
        desc.filter     = tex->filter;
        desc.wrap       = tex->wrap;
        desc.anisotropy = tex->anisotropy;
        desc.mipmaps    = mipmaps && mip_levels == 1 && !vio_texfmt_is_compressed(tex_format);
        desc.format     = tex_format;
        desc.layers     = layers;
        desc.mip_levels = mip_levels;
        desc.srgb       = srgb;
        if (vio_texture_create_extended(ctx, tex, &desc) != 0) {
            zval_ptr_dtor(&tex_zval);
            RETURN_FALSE;
        }
    } else if (ctx->backend->upload_texture_2d) {
        /* OpenGL writes texture_id directly into tex_obj; anisotropy and srgb
         * travel on the object. */
        tex->srgb = srgb;
        ctx->backend->upload_texture_2d(tex, pixels, w, h, channels,
                                        (int)tex->filter, (int)tex->wrap, mipmaps);
    } else if (ctx->backend->create_texture) {
        /* D3D11/D3D12/Vulkan return an opaque backend handle */
        vio_texture_desc desc = {0};
        desc.data = pixels;
        desc.data_size = (size_t)(w * h * channels);
        desc.width = w;
        desc.height = h;
        desc.filter = tex->filter;
        desc.wrap = tex->wrap;
        desc.anisotropy = tex->anisotropy;
        desc.mipmaps = mipmaps;
        desc.storage = storage;
        desc.srgb = srgb;
        tex->srgb = srgb;
        tex->backend_texture = ctx->backend->create_texture(&desc);
        if (srgb && !tex->backend_texture) {
            php_error_docref(NULL, E_WARNING, "vio_texture: backend texture creation failed (sRGB, %dx%d)", w, h);
            if (from_stbi) vio_image_free(pixels);
            zval_ptr_dtor(&tex_zval);
            RETURN_FALSE;
        }
    }

#ifdef HAVE_METAL
    /* Metal: create_texture already registered the MTLTexture in the 2D texture
     * registry — mirror that id so vio_sprite can bind it by texture_id. */
    if (strcmp(ctx->backend->name, "metal") == 0 && tex->backend_texture) {
        tex->texture_id = vio_metal_texture_registry_id(tex->backend_texture);
    }
#endif

    if (from_stbi) {
        vio_image_free(pixels);
    } else if (zero_filled) {
        efree(pixels);
    }

    tex->valid = 1;
    RETURN_COPY_VALUE(&tex_zval);
}

ZEND_FUNCTION(vio_texture_3d)
{
    zval *ctx_zval;
    HashTable *config_ht;

    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_ARRAY_HT(config_ht)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);

    if (!ctx->initialized) {
        php_error_docref(NULL, E_WARNING, "Context is not initialized");
        RETURN_FALSE;
    }

    /* 3D textures are created via one of three backend paths: OpenGL writes a
     * GL_TEXTURE_3D into texture_id (upload_texture_3d); D3D11/D3D12/Vulkan
     * return an opaque handle (create_texture_3d); Metal uses its own id-based
     * helper. A backend with none of these reports VIO_FEATURE_TEXTURE_3D = 0
     * and fails here gracefully — callers fall back to the analytic / 2D-atlas
     * trace path. */
    int has_3d_path = (ctx->backend->upload_texture_3d != NULL)
                   || (ctx->backend->create_texture_3d != NULL);
#ifdef HAVE_METAL
    if (ctx->backend->name && strcmp(ctx->backend->name, "metal") == 0) {
        has_3d_path = 1;
    }
#endif
    if (!has_3d_path) {
        php_error_docref(NULL, E_WARNING,
            "vio_texture_3d: backend '%s' has no 3D-texture path",
            ctx->backend->name ? ctx->backend->name : "?");
        RETURN_FALSE;
    }

    zval *data_zval   = zend_hash_str_find(config_ht, "data", sizeof("data") - 1);
    zval *width_zval  = zend_hash_str_find(config_ht, "width", sizeof("width") - 1);
    zval *height_zval = zend_hash_str_find(config_ht, "height", sizeof("height") - 1);
    zval *depth_zval  = zend_hash_str_find(config_ht, "depth", sizeof("depth") - 1);

    zval *storage3_zval = zend_hash_str_find(config_ht, "storage", sizeof("storage") - 1);
    int storage = (storage3_zval && zend_is_true(storage3_zval)) ? 1 : 0;
    int has_data = data_zval && Z_TYPE_P(data_zval) == IS_STRING;

    if ((!has_data && !storage) || !width_zval || !height_zval || !depth_zval) {
        php_error_docref(NULL, E_WARNING,
            "vio_texture_3d requires 'data'+'width'+'height'+'depth' ('data' optional with 'storage' => true)");
        RETURN_FALSE;
    }

    int w = (int)zval_get_long(width_zval);
    int h = (int)zval_get_long(height_zval);
    int d = (int)zval_get_long(depth_zval);
    if (w <= 0 || h <= 0 || d <= 0) {
        php_error_docref(NULL, E_WARNING,
            "vio_texture_3d: width/height/depth must be positive (got %dx%dx%d)", w, h, d);
        RETURN_FALSE;
    }

    size_t need = (size_t)w * (size_t)h * (size_t)d * 4u;
    if (has_data && Z_STRLEN_P(data_zval) < need) {
        php_error_docref(NULL, E_WARNING,
            "vio_texture_3d: data is %zu bytes but %dx%dx%d RGBA needs %zu",
            Z_STRLEN_P(data_zval), w, h, d, need);
        RETURN_FALSE;
    }

    zval tex_zval;
    object_init_ex(&tex_zval, vio_texture_ce);
    vio_texture_object *tex = Z_VIO_TEXTURE_P(&tex_zval);
    tex->backend = ctx->backend;

    zval *val;
    tex->filter = VIO_FILTER_LINEAR;  /* trilinear by default — SDF wants smooth */
    tex->wrap   = VIO_WRAP_CLAMP;     /* sensible default for a bounded SDF volume */
    if ((val = zend_hash_str_find(config_ht, "filter", sizeof("filter") - 1)) != NULL) {
        tex->filter = (vio_filter)zval_get_long(val);
    }
    if ((val = zend_hash_str_find(config_ht, "wrap", sizeof("wrap") - 1)) != NULL) {
        tex->wrap = (vio_wrap)zval_get_long(val);
    }
    if ((val = zend_hash_str_find(config_ht, "anisotropy", sizeof("anisotropy") - 1)) != NULL) {
        zend_long a = zval_get_long(val);
        tex->anisotropy = a < 1 ? 1 : (a > 16 ? 16 : (int)a);
    }

    tex->width    = w;
    tex->height   = h;
    tex->depth    = d;
    tex->is_3d    = 1;
    tex->channels = 4;
    tex->storage  = storage;

    /* Storage volumes without 'data' start zeroed (a kernel fills them). */
    unsigned char *zero3 = has_data ? NULL : (unsigned char *)ecalloc((size_t)w * (size_t)h * (size_t)d, 4);
    const unsigned char *pixels = has_data ? (const unsigned char *)Z_STRVAL_P(data_zval) : zero3;

    if (ctx->backend->upload_texture_3d) {
        /* OpenGL: writes a GL_TEXTURE_3D into tex->texture_id. */
        int rc = ctx->backend->upload_texture_3d(
            tex, pixels, w, h, d, 4, (int)tex->filter, (int)tex->wrap);
        if (rc != 0) {
            php_error_docref(NULL, E_WARNING, "vio_texture_3d: backend upload failed");
            if (zero3) efree(zero3);
            zval_ptr_dtor(&tex_zval);
            RETURN_FALSE;
        }
    } else if (ctx->backend->create_texture_3d) {
        /* D3D11 / D3D12 / Vulkan: opaque backend handle, bound via bind_texture. */
        vio_texture_desc desc = {0};
        desc.data      = pixels;
        desc.data_size = need;
        desc.width     = w;
        desc.height    = h;
        desc.depth     = d;
        desc.filter    = tex->filter;
        desc.wrap      = tex->wrap;
        desc.anisotropy = tex->anisotropy;
        desc.storage   = storage;
        tex->backend_texture = ctx->backend->create_texture_3d(&desc);
        if (!tex->backend_texture) {
            php_error_docref(NULL, E_WARNING, "vio_texture_3d: backend create failed");
            if (zero3) efree(zero3);
            zval_ptr_dtor(&tex_zval);
            RETURN_FALSE;
        }
    }
    else {
        if (zero3) efree(zero3);
        zval_ptr_dtor(&tex_zval);
        RETURN_FALSE;
    }
    if (zero3) efree(zero3);

    tex->valid = 1;
    RETURN_COPY_VALUE(&tex_zval);
}

/* Shared core: bind ONE texture to a GL slot (remapped to the cross-compiler's
 * HLSL t-register for the typed-register backends). Extracted from
 * vio_bind_texture so vio_submit_batch binds textures through the EXACT same
 * sampler remap + depth-sampler path. Caller guarantees ctx is initialized +
 * in_frame and tex is valid. */
/* GL texture unit -> backend sampler register of the bound shader (index into
 * the fragment stage's sampled-image list, which is what D3D11 and Metal bind
 * by). Falls back to the unit itself when the shader never named that unit. */
static int vio_resolve_sampler_slot(vio_context_object *ctx, zend_long slot, int *sampler_idx_out, int *wants_depth)
{
    int hlsl_slot = (int)slot;
    int sampler_idx = -1;
    *wants_depth = 0;
    if (ctx->bound_shader_object) {
        vio_shader_object *sh = (vio_shader_object *)ctx->bound_shader_object;
        if (vio_shader_unit_map(sh, (long)slot) >= 0) {
            sampler_idx = vio_shader_unit_map(sh, (long)slot);
            hlsl_slot = sampler_idx;
            if (sampler_idx < sh->sampler_count) {
                *wants_depth = sh->sampler_is_depth[sampler_idx];
            }
        }
    }
    if (sampler_idx_out) *sampler_idx_out = sampler_idx;
    return hlsl_slot;
}

static void vio_bind_texture_now(vio_context_object *ctx, vio_texture_object *tex, zend_long slot, int sidx);
static void vio_bind_cubemap_now(vio_context_object *ctx, vio_cubemap_object *cm, zend_long slot, int sidx);

/* The sampler of the bound shader a bind on GL unit `slot` goes to: `sidx`
 * when the caller already resolved it, else the unit's map entry (-1 = none). */
static int vio_unit_sampler(vio_shader_object *sh, zend_long slot, int sidx)
{
    if (sidx >= 0) return sidx;
    return vio_shader_unit_map(sh, (long)slot);
}

/* The typed-register backends (D3D11 / D3D12 / Metal / Vulkan) translate the GL
 * texture unit into a shader register through the BOUND shader's sampler map.
 * Engines bind first and set the sampler uniform afterwards — or bind while a
 * different pipeline is still current — so the translation must happen when the
 * draw is recorded, not when vio_bind_texture is called. Record per GL unit here
 * (OpenGL binds by unit and needs none of this); vio_flush_pending_textures()
 * resolves the table right before every draw. */
/* The zend_object behind a pending entry (kind 1 = VioTexture, 2 = VioCubemap). */
static zend_object *vio_pending_texture_zobj(int kind, void *obj)
{
    if (!obj) return NULL;
    if (kind == 1) return &((vio_texture_object *)obj)->std;
    if (kind == 2) return &((vio_cubemap_object *)obj)->std;
    return NULL;
}

/* Drop every pending entry (frame boundaries, context teardown), releasing the
 * references the table holds. */
static void vio_pending_textures_clear(vio_context_object *ctx)
{
    if (!ctx->pending_tex_obj) return;
    for (int slot = 0; slot < ctx->pending_tex_high; slot++) {
        zend_object *z = vio_pending_texture_zobj(ctx->pending_tex_kind[slot], ctx->pending_tex_obj[slot]);
        ctx->pending_tex_obj[slot] = NULL;
        ctx->pending_tex_kind[slot] = 0;
        if (z) OBJ_RELEASE(z);
    }
    ctx->pending_tex_high = 0;
}

static void vio_pending_texture_set(vio_context_object *ctx, zend_long slot, int kind, void *obj)
{
    if (slot < 0 || slot >= ctx->texture_units) return;
    if (slot >= ctx->pending_tex_cap) {
        int cap = ctx->pending_tex_cap > 0 ? ctx->pending_tex_cap : 16;
        while (cap <= slot) cap *= 2;
        if (cap > ctx->texture_units) cap = ctx->texture_units;
        ctx->pending_tex_obj = erealloc(ctx->pending_tex_obj, (size_t)cap * sizeof(void *));
        ctx->pending_tex_kind = erealloc(ctx->pending_tex_kind, (size_t)cap * sizeof(int));
        for (int i = ctx->pending_tex_cap; i < cap; i++) { ctx->pending_tex_obj[i] = NULL; ctx->pending_tex_kind[i] = 0; }
        ctx->pending_tex_cap = cap;
    }
    /* The table OWNS a reference to what it points at. Engines bind temporaries
     * (`vio_bind_texture($ctx, vio_render_target_texture($rt), 6)`): the PHP
     * object dies as soon as the call returns, and the allocator hands its
     * memory to the next VioTexture created before the draw — a raw pointer
     * would then resolve to that unrelated texture at flush time. ADDREF the
     * new entry BEFORE releasing the old one (same object rebinding). */
    zend_object *nz = vio_pending_texture_zobj(kind, obj);
    zend_object *oz = vio_pending_texture_zobj(ctx->pending_tex_kind[slot], ctx->pending_tex_obj[slot]);
    if (nz) GC_ADDREF(nz);
    ctx->pending_tex_obj[slot] = obj;
    ctx->pending_tex_kind[slot] = kind;
    if (obj && slot >= ctx->pending_tex_high) ctx->pending_tex_high = (int)slot + 1;
    if (oz) OBJ_RELEASE(oz);
}

static void vio_flush_pending_textures(vio_context_object *ctx)
{
    if (strcmp(ctx->backend->name, "opengl") == 0 || !ctx->pending_tex_obj) return;
    vio_shader_object *sh = (vio_shader_object *)ctx->bound_shader_object;
    if (sh && sh->sampler_count > 0) {
        /* GL semantics: every sampler reads the texture on ITS unit (layout
         * binding, else 0, until vio_set_uniform moves it), two samplers may
         * share a unit, and a unit no sampler reads binds nothing. Mapping the
         * units instead sent an unnamed unit to the sampler with that index -
         * a texture on unit 0 landed in the first declared sampler, and a
         * sampler without vio_set_uniform read whatever its slot held. */
        for (int s = 0; s < sh->sampler_count; s++) {
            int unit = sh->sampler_unit[s];
            if (unit < 0 || unit >= ctx->pending_tex_high) continue;
            int kind = ctx->pending_tex_kind[unit];
            if (!kind || !ctx->pending_tex_obj[unit]) continue;
            if (kind == 1) {
                vio_bind_texture_now(ctx, (vio_texture_object *)ctx->pending_tex_obj[unit], unit, s);
            } else if (kind == 2) {
                vio_bind_cubemap_now(ctx, (vio_cubemap_object *)ctx->pending_tex_obj[unit], unit, s);
            }
        }
        return;
    }
    for (int slot = 0; slot < ctx->pending_tex_high; slot++) {
        int kind = ctx->pending_tex_kind[slot];
        if (!kind || !ctx->pending_tex_obj[slot]) continue;
        if (kind == 1) {
            vio_bind_texture_now(ctx, (vio_texture_object *)ctx->pending_tex_obj[slot], slot, -1);
        } else if (kind == 2) {
            vio_bind_cubemap_now(ctx, (vio_cubemap_object *)ctx->pending_tex_obj[slot], slot, -1);
        }
    }
}

/* Record a texture bind; OpenGL applies it immediately (unit-addressed). */
static void vio_bind_texture_internal(vio_context_object *ctx, vio_texture_object *tex, zend_long slot)
{
    if (strcmp(ctx->backend->name, "opengl") != 0) {
        vio_pending_texture_set(ctx, slot, 1, tex);
        return;
    }
    vio_bind_texture_now(ctx, tex, slot, -1);
}

/* Apply one texture bind to the backend right now (resolved against the shader
 * that is bound at this moment). */
static void vio_bind_texture_now(vio_context_object *ctx, vio_texture_object *tex, zend_long slot, int sidx)
{

    if (tex->is_array && tex->texture_id && ctx->backend->bind_texture_array_id) {
        /* OpenGL texture array: GL_TEXTURE_2D_ARRAY target (sampler2DArray). */
        ctx->backend->bind_texture_array_id(tex->texture_id, (int)slot);
        return;
    }

    if (tex->is_3d && tex->texture_id && ctx->backend->bind_texture_3d_id) {
        /* OpenGL volume texture (Fieldtracing SDF): bind via the GL_TEXTURE_3D
         * target. D3D11/D3D12/Vulkan volumes have texture_id == 0 and fall
         * through to the opaque backend_texture path below (their SRV / image
         * view already encodes the 3D dimension, so bind_texture works as-is). */
        ctx->backend->bind_texture_3d_id(tex->texture_id, (int)slot);
        return;
    }

    if (ctx->backend->bind_texture_id) {
        ctx->backend->bind_texture_id(tex->texture_id, (int)slot);
    }

    /* Backend texture binding (D3D11/D3D12/Vulkan) */
    if (strcmp(ctx->backend->name, "opengl") != 0 &&
        tex->backend_texture && ctx->backend->bind_texture) {
        int hlsl_slot = (int)slot;
        int shader_wants_depth = 0;
        int sampler_idx = -1;
        /* Remap GL texture unit to HLSL register using sampler map */
        if (ctx->bound_shader_object) {
            vio_shader_object *sh = (vio_shader_object *)ctx->bound_shader_object;
            if (vio_unit_sampler(sh, slot, sidx) >= 0) {
                sampler_idx = vio_unit_sampler(sh, slot, sidx);
                hlsl_slot = sampler_idx;
                if (sampler_idx >= 0 && sampler_idx < sh->sampler_count) {
                    shader_wants_depth = sh->sampler_is_depth[sampler_idx];
                }
            }
        }
        /* D3D12: use the EXACT t-register the cross-compiler assigned to this
         * sampler (sampler_hlsl_reg). Regular samplers land at 0,1,2..; depth/
         * shadow samplers at 4,5,6.. The previous code used the reflection list
         * index + a flat "+4" for depth samplers, which over-shot to slots >= 8
         * (past the table) whenever regular textures preceded the shadow samplers
         * in the reflection list — silently dropping the CSM cascades on D3D12.
         * Using the recomputed register removes both the guesswork and the +4. */
#ifdef HAVE_D3D12
        if (strcmp(ctx->backend->name, "d3d12") == 0 && sampler_idx >= 0 &&
            ctx->bound_shader_object) {
            vio_shader_object *sh = (vio_shader_object *)ctx->bound_shader_object;
            if (sampler_idx < sh->sampler_count) {
                hlsl_slot = sh->sampler_hlsl_reg[sampler_idx];
            }
        }
#endif

        ctx->backend->bind_texture(tex->backend_texture, hlsl_slot);

        /* A comparison sampler (sampler*Shadow) compares through the sampler
         * state at its register: the backend swaps in its comparison sampler. */
        if (shader_wants_depth && ctx->backend->bind_compare_sampler) {
            ctx->backend->bind_compare_sampler(tex->backend_texture, hlsl_slot);
        }
    }
}

ZEND_FUNCTION(vio_bind_texture)
{
    zval *ctx_zval;
    zval *tex_zval;
    zend_long slot = 0;

    ZEND_PARSE_PARAMETERS_START(2, 3)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_OBJECT_OF_CLASS(tex_zval, vio_texture_ce)
        Z_PARAM_OPTIONAL
        Z_PARAM_LONG(slot)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);

    if (!ctx->initialized || !ctx->in_frame) {
        php_error_docref(NULL, E_WARNING, "Must call vio_bind_texture between vio_begin and vio_end");
        return;
    }

    vio_texture_object *tex = Z_VIO_TEXTURE_P(tex_zval);
    if (!tex->valid) {
        php_error_docref(NULL, E_WARNING, "Texture is not valid");
        return;
    }

    vio_bind_texture_internal(ctx, tex, slot);
}

ZEND_FUNCTION(vio_uniform_buffer)
{
    zval *ctx_zval;
    HashTable *config_ht;

    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_ARRAY_HT(config_ht)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);

    if (!ctx->initialized) {
        php_error_docref(NULL, E_WARNING, "Context is not initialized");
        RETURN_FALSE;
    }

    /* Get size */
    zval *size_zval = zend_hash_str_find(config_ht, "size", sizeof("size") - 1);
    if (!size_zval) {
        php_error_docref(NULL, E_WARNING, "vio_uniform_buffer requires 'size'");
        RETURN_FALSE;
    }
    size_t size = (size_t)zval_get_long(size_zval);

    /* Get optional binding point */
    int binding = 0;
    zval *bind_zval = zend_hash_str_find(config_ht, "binding", sizeof("binding") - 1);
    if (bind_zval) {
        binding = (int)zval_get_long(bind_zval);
    }

    /* Create VioBuffer object */
    zval buf_zval;
    object_init_ex(&buf_zval, vio_buffer_ce);
    vio_buffer_object *buf = Z_VIO_BUFFER_P(&buf_zval);

    buf->type    = VIO_BUFFER_UNIFORM;
    buf->size    = size;
    buf->binding = binding;
    buf->shadow  = size > 0 ? ecalloc(1, size) : NULL;

    /* Get optional initial data */
    zval *data_zval = zend_hash_str_find(config_ht, "data", sizeof("data") - 1);
    const void *init_data = NULL;
    if (data_zval && Z_TYPE_P(data_zval) == IS_STRING) {
        init_data = Z_STRVAL_P(data_zval);
        if (buf->shadow) memcpy(buf->shadow, init_data, Z_STRLEN_P(data_zval) < size ? Z_STRLEN_P(data_zval) : size);
    }

    buf->backend = ctx->backend;
    if (ctx->backend->create_uniform_buffer) {
        ctx->backend->create_uniform_buffer(buf, (int)size, init_data, binding);
    } else if (ctx->backend->create_buffer) {
        vio_buffer_desc desc = {0};
        desc.type = VIO_BUFFER_UNIFORM;
        desc.data = init_data;
        desc.size = size;
        desc.binding = binding;
        buf->backend_buffer = ctx->backend->create_buffer(&desc);
    }

    buf->valid = 1;
    RETURN_COPY_VALUE(&buf_zval);
}

ZEND_FUNCTION(vio_update_buffer)
{
    zval *buf_zval;
    char *data;
    size_t data_len;
    zend_long offset = 0;

    ZEND_PARSE_PARAMETERS_START(2, 3)
        Z_PARAM_OBJECT_OF_CLASS(buf_zval, vio_buffer_ce)
        Z_PARAM_STRING(data, data_len)
        Z_PARAM_OPTIONAL
        Z_PARAM_LONG(offset)
    ZEND_PARSE_PARAMETERS_END();

    vio_buffer_object *buf = Z_VIO_BUFFER_P(buf_zval);
    if (!buf->valid) {
        php_error_docref(NULL, E_WARNING, "Buffer is not valid");
        return;
    }

    if (offset < 0 || (size_t)offset + data_len > buf->size) {
        php_error_docref(NULL, E_WARNING, "Data exceeds buffer size");
        return;
    }

    if (buf->shadow) memcpy(buf->shadow + offset, data, data_len);

    /* OpenGL stores its handle in buf->buffer_id and goes through
     * update_uniform_buffer; D3D / Vulkan use the backend handle path. */
    if (buf->backend) {
        const vio_backend *be = (const vio_backend *)buf->backend;
        if (be->update_uniform_buffer && buf->buffer_id) {
            be->update_uniform_buffer(buf, data, (int)data_len, (int)offset);
        }
    }
    if (buf->backend_buffer && buf->backend) {
        const vio_backend *be = (const vio_backend *)buf->backend;
        if (be->update_buffer) {
            be->update_buffer(buf->backend_buffer, data, data_len, (size_t)offset);
        }
    }
}

ZEND_FUNCTION(vio_bind_buffer)
{
    zval *ctx_zval;
    zval *buf_zval;
    zend_long binding = -1;

    ZEND_PARSE_PARAMETERS_START(2, 3)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_OBJECT_OF_CLASS(buf_zval, vio_buffer_ce)
        Z_PARAM_OPTIONAL
        Z_PARAM_LONG(binding)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);

    if (!ctx->initialized || !ctx->in_frame) {
        php_error_docref(NULL, E_WARNING, "Must call vio_bind_buffer between vio_begin and vio_end");
        return;
    }

    vio_buffer_object *buf = Z_VIO_BUFFER_P(buf_zval);
    if (!buf->valid) {
        php_error_docref(NULL, E_WARNING, "Buffer is not valid");
        return;
    }

    int bind_point = (binding >= 0) ? (int)binding : buf->binding;

    /* Graphics shaders read the buffer at draw time (vio_apply_bound_ubos). */
    if (buf->type == VIO_BUFFER_UNIFORM && bind_point >= 0 && bind_point < VIO_MAX_UBO_BINDINGS) {
        if (ctx->bound_ubo[bind_point] != &buf->std) {
            GC_ADDREF(&buf->std);
            if (ctx->bound_ubo[bind_point]) OBJ_RELEASE(ctx->bound_ubo[bind_point]);
            ctx->bound_ubo[bind_point] = &buf->std;
        }
    }

    if (ctx->backend->bind_uniform_buffer && buf->buffer_id) {
        ctx->backend->bind_uniform_buffer(buf, bind_point);
    }

#ifdef HAVE_D3D11
    if (strcmp(ctx->backend->name, "d3d11") == 0 && vio_d3d11.initialized && buf->backend_buffer) {
        vio_d3d11_buffer *d3d_buf = (vio_d3d11_buffer *)buf->backend_buffer;
        if (d3d_buf->buffer) {
            UINT slot = (UINT)bind_point;
            ID3D11DeviceContext_VSSetConstantBuffers(vio_d3d11.context, slot, 1, &d3d_buf->buffer);
            ID3D11DeviceContext_PSSetConstantBuffers(vio_d3d11.context, slot, 1, &d3d_buf->buffer);
        }
    }
#endif

#ifdef HAVE_D3D12
    if (strcmp(ctx->backend->name, "d3d12") == 0 && vio_d3d12.initialized && buf->backend_buffer) {
        vio_d3d12_buffer *d3d_buf = (vio_d3d12_buffer *)buf->backend_buffer;
        if (d3d_buf->resource && d3d_buf->gpu_address && vio_d3d12.cmd_list) {
            /* Root signature declares b0 per stage at params 0 (VS) and 1 (PS).
             * Other binding points aren't in the root sig — ignore them silently. */
            if (bind_point == 0) {
                ID3D12GraphicsCommandList_SetGraphicsRootConstantBufferView(
                    vio_d3d12.cmd_list, 0, d3d_buf->gpu_address);
                ID3D12GraphicsCommandList_SetGraphicsRootConstantBufferView(
                    vio_d3d12.cmd_list, 1, d3d_buf->gpu_address);
            }
        }
    }
#endif

#ifdef HAVE_METAL
    /* Metal: resolve the GLSL binding through the bound shader's MSL tables. */
    if (strcmp(ctx->backend->name, "metal") == 0 && buf->backend_buffer) {
        vio_metal_bind_uniform_buffer(buf->backend_buffer, bind_point);
    }
#endif
}

/* ── GPU compute primitive (backend-agnostic; M1 = D3D12) ─────────────
 *
 * Every vio_compute_* function feature-gates on
 * ctx->backend->supports_feature(VIO_FEATURE_COMPUTE) plus the specific vtable
 * hook it needs; when unsupported it emits an E_NOTICE and returns false/void
 * so the PHP layer (GpuSdfBaker) silently falls back to the CPU path. */

static int vio_compute_supported(vio_context_object *ctx)
{
    if (!ctx || !ctx->initialized || !ctx->backend) return 0;
    if (!ctx->backend->supports_feature) return 0;
    return ctx->backend->supports_feature(VIO_FEATURE_COMPUTE) ? 1 : 0;
}

ZEND_FUNCTION(vio_compute_pipeline)
{
    zval *ctx_zval;
    HashTable *config_ht;

    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_ARRAY_HT(config_ht)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);

    if (!vio_compute_supported(ctx) || !ctx->backend->create_compute_pipeline) {
        php_error_docref(NULL, E_NOTICE, "vio_compute_pipeline: compute not supported on this backend");
        RETURN_FALSE;
    }

    zval *src_zval = zend_hash_str_find(config_ht, "source", sizeof("source") - 1);
    if (!src_zval || Z_TYPE_P(src_zval) != IS_STRING) {
        php_error_docref(NULL, E_WARNING, "vio_compute_pipeline requires 'source' (GLSL compute string)");
        RETURN_FALSE;
    }

    /* Hand the GLSL compute source to the backend via the shader desc's
     * fragment_data slot (the backend compiles GLSL->SPIR-V->HLSL->cs blob). */
    vio_shader_desc desc = {0};
    desc.fragment_data = Z_STRVAL_P(src_zval);
    desc.fragment_size = Z_STRLEN_P(src_zval);
    desc.format = VIO_SHADER_GLSL;
    /* 'msl' => kernel source: Metal compiles it instead of the translated GLSL */
    zval *msl_zval = zend_hash_str_find(config_ht, "msl", sizeof("msl") - 1);
    if (msl_zval && Z_TYPE_P(msl_zval) != IS_NULL) {
        if (Z_TYPE_P(msl_zval) != IS_STRING || Z_STRLEN_P(msl_zval) == 0) {
            zend_value_error("vio_compute_pipeline(): 'msl' must be a non-empty MSL kernel source");
            RETURN_THROWS();
        }
        desc.compute_msl = Z_STRVAL_P(msl_zval);
    }
    /* 'hlsl' => kernel source: D3D11 / D3D12 compile it instead of the translated GLSL */
    zval *hlsl_zval = zend_hash_str_find(config_ht, "hlsl", sizeof("hlsl") - 1);
    if (hlsl_zval && Z_TYPE_P(hlsl_zval) != IS_NULL) {
        if (Z_TYPE_P(hlsl_zval) != IS_STRING || Z_STRLEN_P(hlsl_zval) == 0) {
            zend_value_error("vio_compute_pipeline(): 'hlsl' must be a non-empty HLSL kernel source");
            RETURN_THROWS();
        }
        desc.compute_hlsl = Z_STRVAL_P(hlsl_zval);
    }

    void *backend_pipeline = ctx->backend->create_compute_pipeline(&desc);
    if (!backend_pipeline) {
        php_error_docref(NULL, E_WARNING, "vio_compute_pipeline: backend compute pipeline creation failed");
        RETURN_FALSE;
    }

    zval p_zval;
    object_init_ex(&p_zval, vio_compute_pipeline_ce);
    vio_compute_pipeline_object *p = Z_VIO_COMPUTE_PIPELINE_P(&p_zval);
    p->backend = ctx->backend;
    p->backend_pipeline = backend_pipeline;
    p->valid = 1;

    RETURN_COPY_VALUE(&p_zval);
}

ZEND_FUNCTION(vio_storage_buffer)
{
    zval *ctx_zval;
    HashTable *config_ht;

    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_ARRAY_HT(config_ht)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);

    if (!vio_compute_supported(ctx) || !ctx->backend->create_buffer) {
        php_error_docref(NULL, E_NOTICE, "vio_storage_buffer: compute not supported on this backend");
        RETURN_FALSE;
    }

    /* 'data' (binary string -> SRV input) OR 'size' (zeroed UAV output). */
    zval *data_zval = zend_hash_str_find(config_ht, "data", sizeof("data") - 1);
    zval *size_zval = zend_hash_str_find(config_ht, "size", sizeof("size") - 1);

    const void *init_data = NULL;
    size_t size = 0;
    if (data_zval && Z_TYPE_P(data_zval) == IS_STRING) {
        init_data = Z_STRVAL_P(data_zval);
        size = Z_STRLEN_P(data_zval);
    } else if (size_zval) {
        size = (size_t)zval_get_long(size_zval);
    } else {
        php_error_docref(NULL, E_WARNING, "vio_storage_buffer requires 'data' or 'size'");
        RETURN_FALSE;
    }
    if (size == 0) {
        php_error_docref(NULL, E_WARNING, "vio_storage_buffer: zero-length buffer");
        RETURN_FALSE;
    }

    int stride = 0;
    zval *stride_zval = zend_hash_str_find(config_ht, "stride", sizeof("stride") - 1);
    if (stride_zval) stride = (int)zval_get_long(stride_zval);

    vio_buffer_desc desc = {0};
    desc.type = VIO_BUFFER_STORAGE;
    desc.data = init_data;
    desc.size = size;
    desc.binding = 0;
    desc.stride = stride;
    /* 'indirect' => true: usable as vio_draw_indirect() argument buffer. */
    zval *indirect_zval = zend_hash_str_find(config_ht, "indirect", sizeof("indirect") - 1);
    desc.indirect = indirect_zval && zend_is_true(indirect_zval) ? 1 : 0;

    void *backend_buffer = ctx->backend->create_buffer(&desc);
    if (!backend_buffer) {
        php_error_docref(NULL, E_WARNING, "vio_storage_buffer: backend buffer creation failed");
        RETURN_FALSE;
    }

    zval buf_zval;
    object_init_ex(&buf_zval, vio_buffer_ce);
    vio_buffer_object *buf = Z_VIO_BUFFER_P(&buf_zval);
    buf->type = VIO_BUFFER_STORAGE;
    buf->size = size;
    buf->binding = 0;
    buf->stride = stride;
    buf->backend = ctx->backend;
    buf->backend_buffer = backend_buffer;
    buf->valid = 1;

    RETURN_COPY_VALUE(&buf_zval);
}

ZEND_FUNCTION(vio_compute_bind_buffer)
{
    zval *ctx_zval;
    zval *pipe_zval;
    zval *buf_zval;
    zend_long slot;
    zend_long access;

    ZEND_PARSE_PARAMETERS_START(5, 5)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_OBJECT_OF_CLASS(pipe_zval, vio_compute_pipeline_ce)
        Z_PARAM_OBJECT_OF_CLASS(buf_zval, vio_buffer_ce)
        Z_PARAM_LONG(slot)
        Z_PARAM_LONG(access)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    if (!vio_compute_supported(ctx) || !ctx->backend->compute_bind_buffer) {
        php_error_docref(NULL, E_NOTICE, "vio_compute_bind_buffer: compute not supported");
        return;
    }

    vio_compute_pipeline_object *p = Z_VIO_COMPUTE_PIPELINE_P(pipe_zval);
    vio_buffer_object *buf = Z_VIO_BUFFER_P(buf_zval);
    if (!p->valid || !p->backend_pipeline || !buf->valid || !buf->backend_buffer) {
        php_error_docref(NULL, E_WARNING, "vio_compute_bind_buffer: invalid pipeline or buffer");
        return;
    }

    /* Structured-view element count = size / stride. A stride of 0 means the
     * buffer holds raw 4-byte (float/uint) elements. The backend receives the
     * same stride so its SRV/UAV StructureByteStride matches NumElements. */
    int elem_stride = buf->stride > 0 ? buf->stride : 4;
    int element_count = (int)(buf->size / (size_t)elem_stride);

    ctx->backend->compute_bind_buffer(p->backend_pipeline, buf->backend_buffer,
                                      (int)slot, (int)access, element_count, elem_stride);
    vio_compute_pipeline_hold(p, VIO_COMPUTE_HELD_KEY(slot, 0), buf_zval);
}

ZEND_FUNCTION(vio_compute_bind_image)
{
    zval *ctx_zval;
    zval *pipe_zval;
    zval *tex_zval;
    zend_long slot;
    zend_long access;

    ZEND_PARSE_PARAMETERS_START(5, 5)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_OBJECT_OF_CLASS(pipe_zval, vio_compute_pipeline_ce)
        Z_PARAM_OBJECT_OF_CLASS(tex_zval, vio_texture_ce)
        Z_PARAM_LONG(slot)
        Z_PARAM_LONG(access)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    if (!vio_compute_supported(ctx) || !ctx->backend->compute_bind_image ||
        !ctx->backend->supports_feature || !ctx->backend->supports_feature(VIO_FEATURE_STORAGE_IMAGE)) {
        php_error_docref(NULL, E_NOTICE, "vio_compute_bind_image: storage images not supported on this backend");
        return;
    }

    vio_compute_pipeline_object *p = Z_VIO_COMPUTE_PIPELINE_P(pipe_zval);
    vio_texture_object *tex = Z_VIO_TEXTURE_P(tex_zval);
    if (!p->valid || !p->backend_pipeline || !tex->valid) {
        php_error_docref(NULL, E_WARNING, "vio_compute_bind_image: invalid pipeline or texture");
        return;
    }
    if (!tex->storage) {
        php_error_docref(NULL, E_WARNING,
            "vio_compute_bind_image: texture was not created with 'storage' => true");
        return;
    }
    if (slot < 0 || slot > 30) {
        php_error_docref(NULL, E_WARNING, "vio_compute_bind_image: slot must be 0..30");
        return;
    }

    ctx->backend->compute_bind_image(p->backend_pipeline, tex, (int)slot, (int)access);
    vio_compute_pipeline_hold(p, VIO_COMPUTE_HELD_KEY(slot, 1), tex_zval);
}

ZEND_FUNCTION(vio_compute_set_uniforms)
{
    zval *ctx_zval;
    zval *pipe_zval;
    char *data;
    size_t data_len;

    ZEND_PARSE_PARAMETERS_START(3, 3)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_OBJECT_OF_CLASS(pipe_zval, vio_compute_pipeline_ce)
        Z_PARAM_STRING(data, data_len)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    if (!vio_compute_supported(ctx) || !ctx->backend->compute_set_uniforms) {
        php_error_docref(NULL, E_NOTICE, "vio_compute_set_uniforms: compute not supported");
        return;
    }

    vio_compute_pipeline_object *p = Z_VIO_COMPUTE_PIPELINE_P(pipe_zval);
    if (!p->valid || !p->backend_pipeline) {
        php_error_docref(NULL, E_WARNING, "vio_compute_set_uniforms: invalid pipeline");
        return;
    }

    ctx->backend->compute_set_uniforms(p->backend_pipeline, data, (int)data_len);
}

ZEND_FUNCTION(vio_compute_dispatch)
{
    zval *ctx_zval;
    zval *pipe_zval;
    zend_long gx, gy, gz;
    HashTable *opts_ht = NULL;

    ZEND_PARSE_PARAMETERS_START(5, 6)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_OBJECT_OF_CLASS(pipe_zval, vio_compute_pipeline_ce)
        Z_PARAM_LONG(gx)
        Z_PARAM_LONG(gy)
        Z_PARAM_LONG(gz)
        Z_PARAM_OPTIONAL
        Z_PARAM_ARRAY_HT_OR_NULL(opts_ht)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    if (!vio_compute_supported(ctx) || !ctx->backend->dispatch_compute) {
        php_error_docref(NULL, E_NOTICE, "vio_compute_dispatch: compute not supported");
        return;
    }

    /* ['async' => true]: record into the open frame instead of a fenced
     * standalone submission. Outside vio_begin/vio_end (or on a backend without
     * an in-frame path) the dispatch simply runs synchronously. */
    int async = 0;
    if (opts_ht) {
        zval *av = zend_hash_str_find(opts_ht, "async", sizeof("async") - 1);
        if (av) async = zend_is_true(av) ? 1 : 0;
    }
    if (async && !ctx->in_frame) async = 0;

    vio_compute_pipeline_object *p = Z_VIO_COMPUTE_PIPELINE_P(pipe_zval);
    if (!p->valid || !p->backend_pipeline) {
        php_error_docref(NULL, E_WARNING, "vio_compute_dispatch: invalid pipeline");
        return;
    }

    vio_compute_cmd cmd = {0};
    cmd.pipeline = p->backend_pipeline;
    cmd.group_count_x = (int)gx;
    cmd.group_count_y = (int)gy;
    cmd.group_count_z = (int)gz;
    cmd.async = async;
    ctx->backend->dispatch_compute(&cmd);
}

ZEND_FUNCTION(vio_compute_wait)
{
    zval *ctx_zval;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    if (!ctx->initialized || !ctx->backend) return;
    /* Backends without async dispatch have nothing pending: no-op. */
    if (ctx->backend->compute_wait) {
        ctx->backend->compute_wait();
    }
}

ZEND_FUNCTION(vio_storage_buffer_read)
{
    zval *ctx_zval;
    zval *buf_zval;

    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_OBJECT_OF_CLASS(buf_zval, vio_buffer_ce)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    if (!vio_compute_supported(ctx) || !ctx->backend->read_buffer) {
        php_error_docref(NULL, E_NOTICE, "vio_storage_buffer_read: compute not supported");
        RETURN_FALSE;
    }

    vio_buffer_object *buf = Z_VIO_BUFFER_P(buf_zval);
    if (!buf->valid || !buf->backend_buffer || buf->size == 0) {
        php_error_docref(NULL, E_WARNING, "vio_storage_buffer_read: invalid buffer");
        RETURN_FALSE;
    }

    zend_string *out = zend_string_alloc(buf->size, 0);
    size_t n = ctx->backend->read_buffer(buf->backend_buffer, ZSTR_VAL(out), buf->size);
    if (n == 0) {
        zend_string_release(out);
        RETURN_FALSE;
    }
    /* read_buffer may return fewer bytes than requested; trim. */
    ZSTR_LEN(out) = n;
    ZSTR_VAL(out)[n] = '\0';
    RETURN_STR(out);
}

/* ── Graphics-stage storage buffers (Path B: readback-free instancing) ────
 *
 * Bind a compute-written storage buffer to the GRAPHICS pipeline so a vertex
 * shader reads per-instance data via gl_InstanceIndex — no GPU->CPU readback.
 * Both functions feature-gate on supports_feature(VIO_FEATURE_VERTEX_STORAGE)
 * plus the specific vtable hook; when unsupported they emit an E_NOTICE and
 * return void so the PHP layer silently falls back to the readback path. */

static int vio_vertex_storage_supported(vio_context_object *ctx)
{
    if (!ctx || !ctx->initialized || !ctx->backend) return 0;
    if (!ctx->backend->supports_feature) return 0;
    return ctx->backend->supports_feature(VIO_FEATURE_VERTEX_STORAGE) ? 1 : 0;
}

/* vio_bind_fragment_storage_buffer($ctx, ?$buffer, $binding) (OPEN-ITEMS-PLAN A15):
 * a writable std430 buffer for the fragment stage at $binding (0..3), for every
 * following draw until changed; null unbinds. The context keeps a reference. */
ZEND_FUNCTION(vio_bind_fragment_storage_buffer)
{
    zval *ctx_zval, *buf_zval = NULL;
    zend_long binding;
    ZEND_PARSE_PARAMETERS_START(3, 3)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_OBJECT_OF_CLASS_OR_NULL(buf_zval, vio_buffer_ce)
        Z_PARAM_LONG(binding)
    ZEND_PARSE_PARAMETERS_END();
    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    if (binding < 0 || binding >= VIO_MAX_FRAGMENT_STORAGE) {
        zend_argument_value_error(3, "must be 0..%d", VIO_MAX_FRAGMENT_STORAGE - 1);
        RETURN_THROWS();
    }
    if (!ctx->initialized || !ctx->backend || !ctx->backend->supports_feature
        || !ctx->backend->supports_feature(VIO_FEATURE_FRAGMENT_STORAGE) || !ctx->backend->bind_fragment_storage) {
        php_error_docref(NULL, E_WARNING, "vio_bind_fragment_storage_buffer: backend '%s' has no fragment-stage storage buffers "
                         "(VIO_FEATURE_FRAGMENT_STORAGE = 0)", ctx->backend ? ctx->backend->name : "none");
        RETURN_FALSE;
    }
    vio_buffer_object *buf = buf_zval ? Z_VIO_BUFFER_P(buf_zval) : NULL;
    if (buf && (!buf->valid || !buf->backend_buffer || buf->type != VIO_BUFFER_STORAGE)) {
        php_error_docref(NULL, E_WARNING, "vio_bind_fragment_storage_buffer: needs a storage buffer (vio_storage_buffer)");
        RETURN_FALSE;
    }
    if (ctx->backend->bind_fragment_storage(buf ? buf->backend_buffer : NULL, (int)binding) != 0) {
        php_error_docref(NULL, E_WARNING, "vio_bind_fragment_storage_buffer: the backend refused the buffer");
        RETURN_FALSE;
    }
    zend_object *old = ctx->frag_storage[binding];
    if (buf) GC_ADDREF(Z_OBJ_P(buf_zval));
    ctx->frag_storage[binding] = buf ? Z_OBJ_P(buf_zval) : NULL;
    if (old) OBJ_RELEASE(old);
    RETURN_TRUE;
}

ZEND_FUNCTION(vio_bind_storage_buffer)
{
    zval *ctx_zval;
    zval *buf_zval;
    zend_long binding;
    zend_long access;

    ZEND_PARSE_PARAMETERS_START(4, 4)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_OBJECT_OF_CLASS(buf_zval, vio_buffer_ce)
        Z_PARAM_LONG(binding)
        Z_PARAM_LONG(access)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    if (!vio_vertex_storage_supported(ctx) || !ctx->backend->bind_storage_buffer) {
        php_error_docref(NULL, E_NOTICE, "vio_bind_storage_buffer: vertex storage not supported on this backend");
        return;
    }

    vio_buffer_object *buf = Z_VIO_BUFFER_P(buf_zval);
    if (!buf->valid || !buf->backend_buffer) {
        php_error_docref(NULL, E_WARNING, "vio_bind_storage_buffer: invalid buffer");
        return;
    }

    /* Structured-view element count = size / stride (stride 0 => raw 4-byte
     * elements). Mirrors vio_compute_bind_buffer so the D3D SRV matches. */
    int elem_stride = buf->stride > 0 ? buf->stride : 4;
    int element_count = (int)(buf->size / (size_t)elem_stride);

    ctx->backend->bind_storage_buffer(buf->backend_buffer, (int)binding, (int)access,
                                      element_count, elem_stride);
}

/* Shared core of vio_draw_instanced_from_buffer, vio_submit_batch and vio_submit_packed:
 * the storage buffer is already bound (vio_bind_storage_buffer), the caller checked
 * vio_vertex_storage_supported() and draw_instanced_from_storage, instance_count > 0. */
static void vio_draw_instanced_storage_core(vio_context_object *ctx, vio_mesh_object *mesh, zend_long instance_count)
{
    vio_flush_pending_textures(ctx);
    vio_apply_mesh_layout(ctx, mesh);

    /* Same cbuffer push + root-CBV bind as vio_draw / vio_draw_instanced. */
    vio_push_shader_cbuffers(ctx);   /* no-op on OpenGL (no cbuffer_backend) */

    ctx->backend->draw_instanced_from_storage(mesh, (int)instance_count);
}

ZEND_FUNCTION(vio_draw_instanced_from_buffer)
{
    zval *ctx_zval;
    zval *mesh_zval;
    zend_long instance_count;

    ZEND_PARSE_PARAMETERS_START(3, 3)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_OBJECT_OF_CLASS(mesh_zval, vio_mesh_ce)
        Z_PARAM_LONG(instance_count)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    vio_mesh_object *mesh = Z_VIO_MESH_P(mesh_zval);

    if (!ctx->initialized || !ctx->in_frame) {
        php_error_docref(NULL, E_WARNING, "Must call vio_draw_instanced_from_buffer between vio_begin and vio_end");
        return;
    }
    if (vio_bound_shader_is_mesh(ctx, "vio_draw_instanced_from_buffer")) return;
    if (instance_count <= 0) {
        return;
    }
    if (!vio_vertex_storage_supported(ctx) || !ctx->backend->draw_instanced_from_storage) {
        php_error_docref(NULL, E_NOTICE, "vio_draw_instanced_from_buffer: vertex storage not supported on this backend");
        return;
    }

    vio_draw_instanced_storage_core(ctx, mesh, instance_count);
}

/* Lazily build a per-shader name -> packed (stage|offset|size) map, then do an
 * O(1) lookup. Replaces the linear strcmp scan over every uniform that previously
 * ran for EACH uniform set on the hot draw path. Encoding (non-zero on a hit):
 *   bit48 present, bit40 is_frag, bits16..31 offset, bits0..15 size. The uniform
 * tables are populated once at shader reflection and never change, so the map is
 * safe to build once and reuse for the shader's lifetime. */
/* Indirect draw (GAP-PHASE5 Block 8): the draw arguments come from a storage
 * buffer (typically written by a compute pass), so GPU culling / LOD selection
 * never round-trips through PHP. Layout per draw: indexed meshes 5 uint32
 * {indexCount, instanceCount, firstIndex, baseVertex, firstInstance} (stride 20),
 * unindexed 4 uint32 {vertexCount, instanceCount, firstVertex, firstInstance}
 * (stride 16). max_draws consecutive records are issued; a record with
 * instanceCount 0 draws nothing. Works with vio_bind_storage_buffer() for the
 * per-instance data. */
ZEND_FUNCTION(vio_draw_indirect)
{
    zval *ctx_zval, *mesh_zval, *buf_zval;
    zend_long max_draws = 1, offset = 0;
    ZEND_PARSE_PARAMETERS_START(3, 5)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_OBJECT_OF_CLASS(mesh_zval, vio_mesh_ce)
        Z_PARAM_OBJECT_OF_CLASS(buf_zval, vio_buffer_ce)
        Z_PARAM_OPTIONAL
        Z_PARAM_LONG(max_draws)
        Z_PARAM_LONG(offset)
    ZEND_PARSE_PARAMETERS_END();
    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    vio_mesh_object *mesh = Z_VIO_MESH_P(mesh_zval);
    vio_buffer_object *buf = Z_VIO_BUFFER_P(buf_zval);
    if (!ctx->initialized || !ctx->in_frame) {
        php_error_docref(NULL, E_WARNING, "Must call vio_draw_indirect between vio_begin and vio_end");
        return;
    }
    if (!ctx->backend->draw_indirect || !ctx->backend->supports_feature(VIO_FEATURE_INDIRECT_DRAW)) {
        php_error_docref(NULL, E_NOTICE, "vio_draw_indirect: indirect draws not supported on this backend");
        return;
    }
    if (buf->type != VIO_BUFFER_STORAGE || !buf->backend_buffer || max_draws <= 0 || offset < 0) {
        return;
    }
    if (vio_bound_shader_is_mesh(ctx, "vio_draw_indirect")) return;
    size_t stride = mesh->index_count > 0 ? 20 : 16;
    if ((size_t)offset + (size_t)max_draws * stride > buf->size) {
        php_error_docref(NULL, E_WARNING, "vio_draw_indirect: %ld draws at offset %ld exceed the argument buffer (%zu bytes)",
                         (long)max_draws, (long)offset, buf->size);
        return;
    }
    vio_flush_pending_textures(ctx);
    vio_apply_mesh_layout(ctx, mesh);
    vio_push_shader_cbuffers(ctx);   /* no-op on OpenGL (no cbuffer_backend) */
    ctx->backend->draw_indirect(mesh, buf->backend_buffer, (int)max_draws, (size_t)offset);
}

/* Mesh pipelines (VIO_FEATURE_MESH_SHADER): x * y * z task groups (mesh groups
 * without a task stage) with the bound mesh pipeline. */
static int vio_mesh_draw_ready(vio_context_object *ctx, const char *fn)
{
    if (!ctx->initialized || !ctx->in_frame) {
        php_error_docref(NULL, E_WARNING, "Must call %s between vio_begin and vio_end", fn);
        return 0;
    }
    if (!ctx->backend->draw_mesh_tasks || !ctx->backend->supports_feature
        || !ctx->backend->supports_feature(VIO_FEATURE_MESH_SHADER)) {
        php_error_docref(NULL, E_WARNING, "%s: backend '%s' has no mesh stages (VIO_FEATURE_MESH_SHADER = 0)", fn, ctx->backend->name);
        return 0;
    }
    vio_shader_object *sh = (vio_shader_object *)ctx->bound_shader_object;
    if (!sh || !sh->is_mesh) {
        php_error_docref(NULL, E_WARNING, "%s: bind a pipeline whose shader has a 'mesh' stage first", fn);
        return 0;
    }
    return 1;
}

ZEND_FUNCTION(vio_draw_mesh_tasks)
{
    zval *ctx_zval;
    zend_long x, y = 1, z = 1;
    ZEND_PARSE_PARAMETERS_START(2, 4)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_LONG(x)
        Z_PARAM_OPTIONAL
        Z_PARAM_LONG(y)
        Z_PARAM_LONG(z)
    ZEND_PARSE_PARAMETERS_END();
    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    if (x < 0 || y < 0 || z < 0 || x > 0xFFFF || y > 0xFFFF || z > 0xFFFF) {
        zend_argument_value_error(2, "group counts must be 0..65535");
        RETURN_THROWS();
    }
    if (!vio_mesh_draw_ready(ctx, "vio_draw_mesh_tasks")) return;
    if (x == 0 || y == 0 || z == 0) return;
    vio_flush_pending_textures(ctx);
    vio_push_shader_cbuffers(ctx);
    ctx->backend->draw_mesh_tasks((uint32_t)x, (uint32_t)y, (uint32_t)z);
}

ZEND_FUNCTION(vio_draw_mesh_tasks_indirect)
{
    zval *ctx_zval, *buf_zval;
    zend_long max_draws = 1, offset = 0;
    ZEND_PARSE_PARAMETERS_START(2, 4)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_OBJECT_OF_CLASS(buf_zval, vio_buffer_ce)
        Z_PARAM_OPTIONAL
        Z_PARAM_LONG(max_draws)
        Z_PARAM_LONG(offset)
    ZEND_PARSE_PARAMETERS_END();
    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    vio_buffer_object *buf = Z_VIO_BUFFER_P(buf_zval);
    if (!vio_mesh_draw_ready(ctx, "vio_draw_mesh_tasks_indirect")) return;
    if (!ctx->backend->draw_mesh_tasks_indirect) {
        php_error_docref(NULL, E_WARNING, "vio_draw_mesh_tasks_indirect: not supported on backend '%s'", ctx->backend->name);
        return;
    }
    if (buf->type != VIO_BUFFER_STORAGE || !buf->backend_buffer || max_draws <= 0 || offset < 0 || (offset & 3)) return;
    if ((size_t)offset + (size_t)max_draws * 12 > buf->size) {
        php_error_docref(NULL, E_WARNING, "vio_draw_mesh_tasks_indirect: %ld records at offset %ld exceed the argument buffer (%zu bytes)",
                         (long)max_draws, (long)offset, buf->size);
        return;
    }
    vio_flush_pending_textures(ctx);
    vio_push_shader_cbuffers(ctx);
    ctx->backend->draw_mesh_tasks_indirect(buf->backend_buffer, (int)max_draws, (size_t)offset);
}

/* Variable rate shading (GAP-PHASE5 Block 12): coarse pixel shading for the
 * draws that follow - the cheapest performance tier because geometry, depth
 * and the output resolution stay untouched. Sticky until changed; reset to
 * VIO_SHADING_RATE_1X1 before UI / post-processing. false when the backend
 * has no VRS tier or the rate is not offered (4X4 needs additional rates). */
ZEND_FUNCTION(vio_set_shading_rate_image)
{
    zval *ctx_zval;
    zend_string *rates = NULL;
    zend_long tiles_x = 0, tiles_y = 0;
    ZEND_PARSE_PARAMETERS_START(2, 4)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_STR_OR_NULL(rates)
        Z_PARAM_OPTIONAL
        Z_PARAM_LONG(tiles_x)
        Z_PARAM_LONG(tiles_y)
    ZEND_PARSE_PARAMETERS_END();
    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    if (!ctx->initialized) {
        php_error_docref(NULL, E_WARNING, "Context is not initialized");
        RETURN_FALSE;
    }
    if (!ctx->backend->set_shading_rate_image || !ctx->backend->supports_feature
        || !ctx->backend->supports_feature(VIO_FEATURE_SHADING_RATE_IMAGE)) {
        RETURN_FALSE;
    }
    if (!rates) RETURN_BOOL(ctx->backend->set_shading_rate_image(NULL, 0, 0) == 0);
    if (tiles_x <= 0 || tiles_y <= 0 || tiles_x > 4096 || tiles_y > 4096
        || (zend_long)ZSTR_LEN(rates) != tiles_x * tiles_y) {
        php_error_docref(NULL, E_WARNING, "vio_set_shading_rate_image: expected tilesX * tilesY (%d x %d) rate bytes, got %zu",
                         (int)tiles_x, (int)tiles_y, ZSTR_LEN(rates));
        RETURN_FALSE;
    }
    const unsigned char *r = (const unsigned char *)ZSTR_VAL(rates);
    for (size_t i = 0; i < ZSTR_LEN(rates); i++) {
        if (r[i] > VIO_SHADING_RATE_4X4) {
            php_error_docref(NULL, E_WARNING, "vio_set_shading_rate_image: byte %zu is %u, not a VIO_SHADING_RATE_* value", i, r[i]);
            RETURN_FALSE;
        }
    }
    RETURN_BOOL(ctx->backend->set_shading_rate_image(r, (int)tiles_x, (int)tiles_y) == 0);
}

ZEND_FUNCTION(vio_shading_rate_tile_size)
{
    zval *ctx_zval;
    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
    ZEND_PARSE_PARAMETERS_END();
    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    if (!ctx->initialized || !ctx->backend->shading_rate_tile_size || !ctx->backend->supports_feature
        || !ctx->backend->supports_feature(VIO_FEATURE_SHADING_RATE_IMAGE)) {
        RETURN_LONG(0);
    }
    RETURN_LONG(ctx->backend->shading_rate_tile_size());
}

/* VIO_FEATURE_COOPERATIVE_MATRIX: the subgroup-scope coopmat shapes the device
 * multiplies, [['m', 'n', 'k', 'a', 'b', 'c', 'result'], ...] with component
 * types as strings ('float16', 'float32', 'sint8', ...). [] without the feature. */
ZEND_FUNCTION(vio_cooperative_matrix_shapes)
{
    static const char *const type_names[] = {
        "float16", "float32", "float64", "sint8", "sint16", "sint32", "sint64",
        "uint8", "uint16", "uint32", "uint64", "bfloat16",
    };
    zval *ctx_zval;
    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
    ZEND_PARSE_PARAMETERS_END();
    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    array_init(return_value);
    if (!ctx->initialized || !ctx->backend->cooperative_matrix_shapes || !ctx->backend->supports_feature
        || !ctx->backend->supports_feature(VIO_FEATURE_COOPERATIVE_MATRIX)) {
        return;
    }
    vio_coopmat_shape shapes[VIO_COOPMAT_MAX_SHAPES];
    int n = ctx->backend->cooperative_matrix_shapes(shapes, VIO_COOPMAT_MAX_SHAPES);
    for (int i = 0; i < n; i++) {
        const vio_coopmat_type t[4] = { shapes[i].a, shapes[i].b, shapes[i].c, shapes[i].result };
        const char *keys[4] = { "a", "b", "c", "result" };
        zval s;
        array_init(&s);
        add_assoc_long(&s, "m", shapes[i].m);
        add_assoc_long(&s, "n", shapes[i].n);
        add_assoc_long(&s, "k", shapes[i].k);
        for (int j = 0; j < 4; j++) {
            add_assoc_string(&s, keys[j], (unsigned)t[j] < sizeof(type_names) / sizeof(type_names[0]) ? type_names[t[j]] : "unknown");
        }
        add_next_index_zval(return_value, &s);
    }
}

ZEND_FUNCTION(vio_set_shading_rate)
{
    zval *ctx_zval;
    zend_long rate;
    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_LONG(rate)
    ZEND_PARSE_PARAMETERS_END();
    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    if (!ctx->initialized) {
        php_error_docref(NULL, E_WARNING, "Context is not initialized");
        RETURN_FALSE;
    }
    if (rate < VIO_SHADING_RATE_1X1 || rate > VIO_SHADING_RATE_4X4) {
        php_error_docref(NULL, E_WARNING, "vio_set_shading_rate: rate must be one of VIO_SHADING_RATE_1X1 / 1X2 / 2X1 / 2X2 / 4X4");
        RETURN_FALSE;
    }
    if (!ctx->backend->set_shading_rate || !ctx->backend->supports_feature(VIO_FEATURE_SHADING_RATE)) {
        RETURN_FALSE;
    }
    RETURN_BOOL(ctx->backend->set_shading_rate((int)rate) == 0);
}

static zend_long vio_uniform_lookup(vio_shader_object *sh, const char *name)
{
    if (!sh->uniform_lookup) {
        ALLOC_HASHTABLE(sh->uniform_lookup);
        zend_hash_init(sh->uniform_lookup,
                       sh->uniform_count + sh->frag_uniform_count + 1, NULL, NULL, 0);
        /* Vertex first so it wins on a name collision (add-if-absent), matching
         * the original vertex-before-fragment scan order; the optional stages
         * follow. VIO_UNIFORM_ENC packs the vio_shader_stage, offset and size. */
        for (int u = 0; u < sh->uniform_count; u++) {
            zend_long enc = VIO_UNIFORM_ENC(VIO_STAGE_VERTEX, sh->uniforms[u].offset, sh->uniforms[u].size);
            zend_hash_str_add_ptr(sh->uniform_lookup, sh->uniforms[u].name,
                                  strlen(sh->uniforms[u].name), (void *)(intptr_t)enc);
        }
        for (int u = 0; u < sh->frag_uniform_count; u++) {
            zend_long enc = VIO_UNIFORM_ENC(VIO_STAGE_FRAGMENT, sh->frag_uniforms[u].offset, sh->frag_uniforms[u].size);
            zend_hash_str_add_ptr(sh->uniform_lookup, sh->frag_uniforms[u].name,
                                  strlen(sh->frag_uniforms[u].name), (void *)(intptr_t)enc);
        }
        for (int i = 0; i < VIO_EXTRA_STAGE_COUNT; i++) {
            vio_shader_stage_cb *cb = sh->stage_cb[i];
            if (!cb) continue;
            for (int u = 0; u < cb->uniform_count; u++) {
                zend_long enc = VIO_UNIFORM_ENC(VIO_STAGE_GEOMETRY + i, cb->uniforms[u].offset, cb->uniforms[u].size);
                zend_hash_str_add_ptr(sh->uniform_lookup, cb->uniforms[u].name,
                                      strlen(cb->uniforms[u].name), (void *)(intptr_t)enc);
            }
        }
    }
    void *p = zend_hash_str_find_ptr(sh->uniform_lookup, name, strlen(name));
    if (p) return (zend_long)(intptr_t)p;

    /* "name[i]" into an array of scalars / vectors / matrices (`uniform mat4
     * u_inv[6]`): reflection keeps one entry for the whole array, so resolve the
     * element from its stride and cache the result under the full name. Arrays
     * of structs are flattened per element by the reflection already. */
    size_t len = strlen(name);
    const char *open = len > 3 && name[len - 1] == ']' ? strrchr(name, '[') : NULL;
    if (!open || open == name) return 0;
    char *end = NULL;
    long index = strtol(open + 1, &end, 10);
    if (index < 0 || end != name + len - 1) return 0;
    size_t base_len = (size_t)(open - name);
    const vio_uniform_entry *e = NULL;
    int stage = VIO_STAGE_VERTEX;
    for (int u = 0; u < sh->uniform_count && !e; u++)
        if (strlen(sh->uniforms[u].name) == base_len && !strncmp(sh->uniforms[u].name, name, base_len)) e = &sh->uniforms[u];
    for (int u = 0; u < sh->frag_uniform_count && !e; u++)
        if (strlen(sh->frag_uniforms[u].name) == base_len && !strncmp(sh->frag_uniforms[u].name, name, base_len)) { e = &sh->frag_uniforms[u]; stage = VIO_STAGE_FRAGMENT; }
    for (int i = 0; i < VIO_EXTRA_STAGE_COUNT && !e; i++) {
        vio_shader_stage_cb *cb = sh->stage_cb[i];
        if (!cb) continue;
        for (int u = 0; u < cb->uniform_count && !e; u++)
            if (strlen(cb->uniforms[u].name) == base_len && !strncmp(cb->uniforms[u].name, name, base_len)) { e = &cb->uniforms[u]; stage = VIO_STAGE_GEOMETRY + i; }
    }
    if (!e || e->stride <= 0 || (index + 1) * (long)e->stride > e->size) return 0;
    zend_long enc = VIO_UNIFORM_ENC(stage, e->offset + index * e->stride, e->stride);
    zend_hash_str_add_ptr(sh->uniform_lookup, name, len, (void *)(intptr_t)enc);
    return enc;
}

/* Shared core for vio_set_uniform / vio_set_uniforms: marshal one (name, value)
 * into the OpenGL set_uniform path and/or the bound shader's cbuffer at the
 * reflected offset. Extracted so the single + batch entry points write
 * byte-identical state. Caller guarantees ctx is initialized + in_frame. */
/* Marshal a PHP value into the typed form every uniform write works from. The
 * values that the cbuffer and the OpenGL paths accept are the same, so this is
 * done once per value (vio_set_uniform) or once per set (vio_uniform_set). */
static zend_always_inline void vio_uvalue_from_zval(vio_uvalue *uv, zval *value_zval)
{
    /* The header only: vals[] is read up to what the kind and count say (this runs
     * once per vio_set_uniform). */
    uv->kind = VIO_UV_NONE;
    uv->ival = 0;
    uv->count = 0;
    uv->nested = 0;
    if (Z_TYPE_P(value_zval) == IS_LONG) {
        uv->kind = VIO_UV_INT;
        uv->ival = (int)Z_LVAL_P(value_zval);
    } else if (Z_TYPE_P(value_zval) == IS_DOUBLE) {
        uv->kind = VIO_UV_FLOAT;
        uv->vals[0] = (float)Z_DVAL_P(value_zval);
    } else if (Z_TYPE_P(value_zval) == IS_ARRAY) {
        HashTable *ht = Z_ARRVAL_P(value_zval);
        int i = 0;
        zval *first = zend_hash_index_find(ht, 0);
        uv->kind = VIO_UV_ARRAY;
        if (first && Z_TYPE_P(first) == IS_ARRAY) {
            /* Nested array -> matrix rows */
            zval *row;
            uv->nested = 1;
            ZEND_HASH_FOREACH_VAL(ht, row) {
                if (Z_TYPE_P(row) == IS_ARRAY) {
                    zval *elem;
                    ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(row), elem) {
                        if (i < VIO_UVALUE_MAX) uv->vals[i++] = (float)zval_get_double(elem);
                    } ZEND_HASH_FOREACH_END();
                }
            } ZEND_HASH_FOREACH_END();
        } else {
            /* Flat array: vec2/3/4 or flat mat3/4 */
            zval *elem;
            ZEND_HASH_FOREACH_VAL(ht, elem) {
                if (i < VIO_UVALUE_MAX) uv->vals[i++] = (float)zval_get_double(elem);
            } ZEND_HASH_FOREACH_END();
        }
        uv->count = i;
    }
}

/* OpenGL write half: uniforms are program-wide state set by name. */
static void vio_apply_uvalue_gl(vio_context_object *ctx, const char *name, const vio_uvalue *uv)
{
    if (!ctx->backend->set_uniform) return;
    switch (uv->kind) {
    case VIO_UV_INT: {
        int v = uv->ival;
        ctx->backend->set_uniform(name, &v, 1, VIO_UNIFORM_INT);
        break;
    }
    case VIO_UV_FLOAT:
        ctx->backend->set_uniform(name, &uv->vals[0], 1, VIO_UNIFORM_FLOAT);
        break;
    case VIO_UV_ARRAY:
        if (uv->nested) {
            if (uv->count == 16) ctx->backend->set_uniform(name, uv->vals, 1, VIO_UNIFORM_MAT4);
            else if (uv->count == 9) ctx->backend->set_uniform(name, uv->vals, 1, VIO_UNIFORM_MAT3);
        } else {
            switch (uv->count) {
                case 2:  ctx->backend->set_uniform(name, uv->vals, 1, VIO_UNIFORM_VEC2); break;
                case 3:  ctx->backend->set_uniform(name, uv->vals, 1, VIO_UNIFORM_VEC3); break;
                case 4:  ctx->backend->set_uniform(name, uv->vals, 1, VIO_UNIFORM_VEC4); break;
                case 9:  ctx->backend->set_uniform(name, uv->vals, 1, VIO_UNIFORM_MAT3); break;
                case 16: ctx->backend->set_uniform(name, uv->vals, 1, VIO_UNIFORM_MAT4); break;
            }
        }
        break;
    default:
        break;
    }
}

/* Where `name` lives in `sh`: the O(1) lookup of vio_uniform_lookup plus, for an int
 * value, the sampler of that name (its int is a texture unit, see below). */
static zend_always_inline void vio_uresolve(vio_shader_object *sh, const char *name, int want_sampler, vio_uresolved *r)
{
    r->found = 0;
    r->stage = VIO_STAGE_VERTEX;
    r->offset = 0;
    r->size = 0;
    r->sampler = -1;
    if (want_sampler) {
        for (int s = 0; s < sh->sampler_count; s++) {
            if (strcmp(sh->sampler_names[s], name) == 0) { r->sampler = s; break; }
        }
    }
    zend_long enc = vio_uniform_lookup(sh, name);
    if (enc) {
        r->found = 1;
        r->stage = VIO_UNIFORM_STAGE(enc);
        r->offset = VIO_UNIFORM_OFFSET(enc);
        r->size = VIO_UNIFORM_SIZE(enc);
    }
}

/* memcmp() != 0 for a length that is a multiple of 8 and known at the call site. Comparing
 * inline instead of through memcmp() saved 3 to 9 ns per mat4 write (D3D11, MSVC 14.44). */
static zend_always_inline int vio_words_differ(const void *a, const void *b, int n)
{
    uint64_t x, y, diff = 0;
    for (int i = 0; i < n; i += 8) {
        memcpy(&x, (const unsigned char *)a + i, 8);
        memcpy(&y, (const unsigned char *)b + i, 8);
        diff |= x ^ y;
    }
    return diff != 0;
}

/* Typed-register write half: the int of a sampler uniform is a GL texture unit
 * (rebuild the unit -> sampler map vio_bind_texture resolves against), then the
 * value's bytes go into the stage's cbuffer shadow at the reflected offset.
 * `force` writes and marks the buffer dirty unconditionally (vio_set_uniform);
 * otherwise the bytes are compared with the shadow first and only a difference
 * is written, which leaves the buffer clean (and the D3D11/Vulkan upload away)
 * for a value that is already there (vio_submit_packed). The bytes are the
 * same either way. */
static zend_always_inline void vio_apply_uvalue_cb(vio_shader_object *sh, const vio_uvalue *uv, const vio_uresolved *r, int force)
{
    /* Check if this is a sampler uniform (int value = GL texture unit).
     * Build GL-slot -> HLSL-binding remap for vio_bind_texture. */
    if (uv->kind == VIO_UV_INT && r->sampler >= 0) {
        int gl_slot = uv->ival;
        int s = r->sampler;
        if (gl_slot >= 0 && gl_slot < sh->unit_count) {
            vio_shader_unit_reserve(sh, gl_slot + 1);
            /* The sampler leaves its old unit (a stale entry routed that
             * unit's texture into this sampler after a move). */
            for (int u = 0; u < sh->gl_to_hlsl_cap; u++) if (sh->gl_to_hlsl_sampler[u] == s) sh->gl_to_hlsl_sampler[u] = -1;
            sh->gl_to_hlsl_sampler[gl_slot] = s;  /* HLSL binding = index */
            sh->sampler_unit[s] = gl_slot;
        }
    }

    if (!r->found) return;
    int stage = r->stage;
    int offset = r->offset;
    int max_size = r->size;
    unsigned char *base = NULL;
    int cap = 0;
    if (stage == VIO_STAGE_VERTEX)        { base = sh->cbuffer_data; cap = sh->cbuffer_total_size; }
    else if (stage == VIO_STAGE_FRAGMENT) { base = sh->frag_cbuffer_data; cap = sh->frag_cbuffer_total_size; }
    else if (stage >= VIO_STAGE_GEOMETRY && VIO_EXTRA_STAGE_INDEX(stage) < VIO_EXTRA_STAGE_COUNT
             && sh->stage_cb[VIO_EXTRA_STAGE_INDEX(stage)]) {
        base = sh->stage_cb[VIO_EXTRA_STAGE_INDEX(stage)]->data;
        cap = sh->stage_cb[VIO_EXTRA_STAGE_INDEX(stage)]->total_size;
    }
    if (!(base && offset >= 0 && offset + max_size <= cap)) return;
    unsigned char *dst = base + offset;

    /* The bytes to write: straight from the marshalled value, no scratch copy. */
    const void *src = NULL;
    float padded[12];
    int n = 0;
    if (uv->kind == VIO_UV_INT) {
        if (max_size >= (int)sizeof(int)) { src = &uv->ival; n = (int)sizeof(int); }
    } else if (uv->kind == VIO_UV_FLOAT) {
        if (max_size >= (int)sizeof(float)) { src = uv->vals; n = (int)sizeof(float); }
    } else if (uv->kind == VIO_UV_ARRAY) {
        /* mat3 special case: HLSL cbuffer pads each row to 16 bytes.
         * 9 floats (36 bytes) must become 12 floats (48 bytes) with
         * 4-byte padding after every 3 floats. */
        if (uv->count == 9 && max_size >= 48) {
            padded[0]  = uv->vals[0]; padded[1]  = uv->vals[1]; padded[2]  = uv->vals[2]; padded[3]  = 0.0f;
            padded[4]  = uv->vals[3]; padded[5]  = uv->vals[4]; padded[6]  = uv->vals[5]; padded[7]  = 0.0f;
            padded[8]  = uv->vals[6]; padded[9]  = uv->vals[7]; padded[10] = uv->vals[8]; padded[11] = 0.0f;
            src = padded;
            n = 48;
        } else {
            src = uv->vals;
            n = uv->count * (int)sizeof(float);
            if (n > max_size) n = max_size;
        }
    }

    /* vec4 and mat4 with a constant length, so the compiler emits them inline. */
    int differs;
    switch (n) {
    case 0:  differs = 0; break;
    case 16: differs = vio_words_differ(dst, src, 16); if (differs) memcpy(dst, src, 16); break;
    case 64: differs = vio_words_differ(dst, src, 64); if (differs) memcpy(dst, src, 64); break;
    default: differs = memcmp(dst, src, (size_t)n) != 0; if (differs) memcpy(dst, src, (size_t)n); break;
    }
    if (!force && !differs) return;

    if (stage == VIO_STAGE_VERTEX) {
        sh->cbuffer_dirty = 1;
        sh->cb_slice[0].stale |= differs;
    } else if (stage == VIO_STAGE_FRAGMENT) {
        sh->frag_cbuffer_dirty = 1;
        sh->cb_slice[1].stale |= differs;
    } else {
        sh->stage_cb[VIO_EXTRA_STAGE_INDEX(stage)]->dirty = 1;
    }
}

static void vio_apply_uniform(vio_context_object *ctx, const char *name, zval *value_zval)
{
    vio_uvalue uv;
    vio_uvalue_from_zval(&uv, value_zval);

    /* OpenGL: dispatch via the backend's set_uniform (glGetUniformLocation +
     * glUniform*). D3D/Vulkan/Metal also implement set_uniform but with
     * different semantics (raw cbuffer slot 0), so their per-uniform cbuffer
     * write below is the actual path. The strcmp keeps the two from stepping
     * on each other until set_uniform is fully unified. */
    if (strcmp(ctx->backend->name, "opengl") == 0) {
        vio_apply_uvalue_gl(ctx, name, &uv);
        return;
    }

    /* Backend uniform setting: write into shader's cbuffer_data at correct offset */
    if (ctx->bound_shader_object) {
        vio_shader_object *sh = (vio_shader_object *)ctx->bound_shader_object;
        vio_uresolved r;
        vio_uresolve(sh, name, uv.kind == VIO_UV_INT, &r);
        vio_apply_uvalue_cb(sh, &uv, &r, 1);
    }
}

ZEND_FUNCTION(vio_set_uniform)
{
    zval *ctx_zval;
    char *name;
    size_t name_len;
    zval *value_zval;

    ZEND_PARSE_PARAMETERS_START(3, 3)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_STRING(name, name_len)
        Z_PARAM_ZVAL(value_zval)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);

    if (!ctx->initialized || !ctx->in_frame) {
        php_error_docref(NULL, E_WARNING, "Must call vio_set_uniform between vio_begin and vio_end");
        return;
    }

    vio_apply_uniform(ctx, name, value_zval);
}

/* Batch form: one PHP->C crossing for an array of ['u_name' => value, ...].
 * Each pair is applied through the exact same core as vio_set_uniform, so the
 * cbuffer ends up byte-identical to issuing the calls individually — it just
 * avoids the per-uniform Zend call + zend_parse_parameters overhead, which is
 * the dominant cost on the hot draw path (material + per-draw uniforms). */
ZEND_FUNCTION(vio_set_uniforms)
{
    zval *ctx_zval;
    HashTable *pairs;

    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_ARRAY_HT(pairs)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);

    if (!ctx->initialized || !ctx->in_frame) {
        php_error_docref(NULL, E_WARNING, "Must call vio_set_uniforms between vio_begin and vio_end");
        return;
    }

    zend_string *key;
    zval *val;
    ZEND_HASH_FOREACH_STR_KEY_VAL(pairs, key, val) {
        if (key != NULL) {
            vio_apply_uniform(ctx, ZSTR_VAL(key), val);
        }
    } ZEND_HASH_FOREACH_END();
}

static int vio_resolve_instance_data(zval *matrices_zval, zend_long instance_count,
                                     const float **out_data, size_t *out_size, float **out_allocated);
static void vio_draw_instanced_core(vio_context_object *ctx, vio_mesh_object *mesh,
                                    const float *mat_data, size_t mat_size, zend_long instance_count);
static void vio_draw_instanced_from_ib(vio_context_object *ctx, vio_mesh_object *mesh,
                                       vio_instance_buffer_object *ibuf, zend_long first, zend_long count, const char *fn);

/* A vio_submit_batch record with 'instance_count': one instanced draw, through the
 * same cores as vio_draw_instanced / vio_draw_instanced_from_buffer.
 *   'instance_count' => int   instances to draw (<= 0 draws nothing, like vio_draw_instanced)
 *   'instances'      => string|array   packed mat4s (16 floats each) as vio_draw_instanced takes
 *                       them; without it the instances come from the storage buffer bound with
 *                       vio_bind_storage_buffer (VIO_FEATURE_VERTEX_STORAGE)
 *   'first_instance' => int   >= 0: instances to skip in 'instances'; must be 0 for a storage buffer
 * (Earlier versions ignored these keys and drew ONE instance.) */
static void vio_submit_record_instanced(vio_context_object *ctx, vio_mesh_object *mesh, HashTable *r, zval *icz)
{
    zend_long count = icz ? zval_get_long(icz) : 0;
    if (icz && count <= 0) return;
    zval *fz = zend_hash_str_find(r, "first_instance", sizeof("first_instance") - 1);
    zend_long first = fz ? zval_get_long(fz) : 0;
    if (first < 0 || count > INT_MAX || first > INT_MAX) {
        zend_value_error("vio_submit_batch(): 'instance_count' / 'first_instance' out of range");
        return;
    }
    if (vio_bound_shader_is_mesh(ctx, "vio_submit_batch")) return;

    zval *iz = zend_hash_str_find(r, "instances", sizeof("instances") - 1);
    if (iz && Z_TYPE_P(iz) == IS_OBJECT && instanceof_function(Z_OBJCE_P(iz), vio_instance_buffer_ce)) {
        vio_instance_buffer_object *ibuf = Z_VIO_INSTANCE_BUFFER_P(iz);
        if (!icz) count = (zend_long)(ibuf->size / VIO_INSTANCE_STRIDE) - first;
        vio_draw_instanced_from_ib(ctx, mesh, ibuf, first, count, "vio_submit_batch");
        return;
    }
    if (iz) {
        const float *mat_data = NULL;
        size_t mat_size = 0;
        float *allocated = NULL;
        if (Z_TYPE_P(iz) == IS_STRING || Z_TYPE_P(iz) == IS_ARRAY) {
            zend_long total = Z_TYPE_P(iz) == IS_STRING ? (zend_long)(Z_STRLEN_P(iz) / 64)
                            : (zend_long)(zend_hash_num_elements(Z_ARRVAL_P(iz)) / 16);
            if (!icz) count = total - first;   /* all instances from 'first_instance' on */
            if (first > total || count > total - first) {
                zend_value_error("vio_submit_batch(): 'instances' holds " ZEND_LONG_FMT " instances, the record needs " ZEND_LONG_FMT " from %s" ZEND_LONG_FMT,
                                 total, count < 0 ? 0 : count, "'first_instance' ", first);
                return;
            }
            if (count <= 0) return;
        }
        if (vio_resolve_instance_data(iz, first + count, &mat_data, &mat_size, &allocated) != 0) return;
        vio_draw_instanced_core(ctx, mesh, mat_data + (size_t)first * 16, (size_t)count * 64, count);
        if (allocated) efree(allocated);
        return;
    }
    if (first != 0) {
        zend_value_error("vio_submit_batch(): 'first_instance' needs 'instances'; a storage buffer starts at instance 0");
        return;
    }
    if (!vio_vertex_storage_supported(ctx) || !ctx->backend->draw_instanced_from_storage) {
        php_error_docref(NULL, E_NOTICE, "vio_submit_batch: vertex storage not supported on this backend");
        return;
    }
    vio_draw_instanced_storage_core(ctx, mesh, count);
}
/* Batched draw submission: ONE PHP->C crossing for an ordered list of draws.
 * Each element of $draws is an associative array describing one draw:
 *
 *   [
 *     'mesh'     => VioMesh,                 // required
 *     'pipeline' => VioPipeline,             // optional; bound only when it
 *                                            //   differs from the previously
 *                                            //   bound pipeline (state-change min)
 *     'textures' => [ slot => VioTexture ],  // optional; GL slot => texture
 *     'uniforms' => [ 'u_name' => value ],   // optional; per-draw + on-change
 *                                            //   material uniform deltas
 *     'instance_count' => int,               // optional; an instanced draw (see
 *     'instances' / 'first_instance'         //   vio_submit_record_instanced)
 *   ]
 *
 * Records are processed STRICTLY in array order, so the bound shader's sticky
 * cbuffer (frame globals + material + per-draw uniforms accumulate into
 * sh->cbuffer_data, and each draw snapshots the current contents into its own
 * 256-byte slice) ends up byte-identical to issuing vio_bind_pipeline /
 * vio_bind_texture / vio_set_uniforms / vio_draw individually per draw. This
 * collapses the 2N..3N FFI crossings of the per-draw path down to ONE and drops
 * the per-call zend_parse_parameters plus the per-draw uniform-array rebuild,
 * which is the dominant CPU cost on a heavy submit (hundreds of opaque meshes).
 *
 * LEVER #2 (future multithreaded recording): the per-record body below is a
 * flat, index-addressable sequence whose only cross-record state is the in-order
 * pipeline/texture/cbuffer accumulation. A threaded version would resolve each
 * record's effective pipeline + texture + uniform state, partition the record
 * index range across worker threads each recording into its OWN command list
 * (own command allocator), then ExecuteCommandLists them in order. The only
 * shared mutable D3D12 state is the per-frame linear cbuffer allocator
 * (vio_d3d12.cbuffer_*) and the pending-SRV table — both would be sub-divided
 * into per-thread sub-ranges (split THIS frame's cbuffer slice into T equal
 * sub-slices). The thread-split point is the per-record loop body marked below. */
ZEND_FUNCTION(vio_submit_batch)
{
    zval *ctx_zval;
    HashTable *draws;

    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_ARRAY_HT(draws)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);

    if (!ctx->initialized || !ctx->in_frame) {
        php_error_docref(NULL, E_WARNING, "Must call vio_submit_batch between vio_begin and vio_end");
        return;
    }

    /* Last pipeline object bound BY this batch, so a sorted batch re-binds the
     * PSO only on a real change. NULL = none bound here yet (the caller may have
     * bound one before the batch — the opaque pass binds once, then its records
     * omit 'pipeline' entirely). Keyed on the VioPipeline, not on
     * backend_pipeline: OpenGL has no backend pipeline (NULL), so comparing
     * that never bound a record's pipeline there. */
    vio_pipeline_object *last_pipeline = NULL;

    zval *rec;
    ZEND_HASH_FOREACH_VAL(draws, rec) {
        if (Z_TYPE_P(rec) != IS_ARRAY) {
            continue;
        }
        HashTable *r = Z_ARRVAL_P(rec);

        /* ---- per-record loop body (Lever #2 thread-split point) ------------ */

        /* (1) Pipeline — bind only on change. Mirrors vio_bind_pipeline: update
         *     the context's bound-shader tracking AND dispatch the backend bind. */
        zval *pz = zend_hash_str_find(r, "pipeline", sizeof("pipeline") - 1);
        if (pz && Z_TYPE_P(pz) == IS_OBJECT &&
            instanceof_function(Z_OBJCE_P(pz), vio_pipeline_ce)) {
            vio_pipeline_object *pipe = Z_VIO_PIPELINE_P(pz);
            if (pipe->valid && pipe != last_pipeline) {
                vio_bind_pipeline_core(ctx, pipe);
                last_pipeline = pipe;
            }
        }

        /* (2) Textures — [ GL-slot => VioTexture ]. Sticky on the backend side
         *     (pending SRVs persist until overwritten), so the caller includes
         *     only the textures this draw changes. Same remap as vio_bind_texture
         *     via the shared core. */
        zval *tz = zend_hash_str_find(r, "textures", sizeof("textures") - 1);
        if (tz && Z_TYPE_P(tz) == IS_ARRAY) {
            zend_ulong slot;
            zval *texv;
            ZEND_HASH_FOREACH_NUM_KEY_VAL(Z_ARRVAL_P(tz), slot, texv) {
                if (Z_TYPE_P(texv) == IS_OBJECT &&
                    instanceof_function(Z_OBJCE_P(texv), vio_texture_ce)) {
                    vio_texture_object *tex = Z_VIO_TEXTURE_P(texv);
                    if (tex->valid) {
                        vio_bind_texture_internal(ctx, tex, (zend_long)slot);
                    }
                }
            } ZEND_HASH_FOREACH_END();
        }

        /* (3) Uniforms — per-draw + on-change material deltas. Applied through
         *     the SAME core as vio_set_uniforms, so the cbuffer bytes are
         *     identical; only the changed offsets are touched (sticky cbuffer). */
        zval *uz = zend_hash_str_find(r, "uniforms", sizeof("uniforms") - 1);
        if (uz && Z_TYPE_P(uz) == IS_ARRAY) {
            zend_string *ukey;
            zval *uval;
            ZEND_HASH_FOREACH_STR_KEY_VAL(Z_ARRVAL_P(uz), ukey, uval) {
                if (ukey != NULL) {
                    vio_apply_uniform(ctx, ZSTR_VAL(ukey), uval);
                }
            } ZEND_HASH_FOREACH_END();
        }

        /* (4) Draw — required 'mesh'. Records the per-draw cbuffer slice +
         *     root-CBV bind + draw_indexed via the shared draw core. */
        zval *mz = zend_hash_str_find(r, "mesh", sizeof("mesh") - 1);
        if (mz && Z_TYPE_P(mz) == IS_OBJECT &&
            instanceof_function(Z_OBJCE_P(mz), vio_mesh_ce)) {
            vio_mesh_object *mesh = Z_VIO_MESH_P(mz);
            zval *icz = zend_hash_str_find(r, "instance_count", sizeof("instance_count") - 1);
            if (icz || zend_hash_str_exists(r, "instances", sizeof("instances") - 1)) {
                vio_submit_record_instanced(ctx, mesh, r, icz);
            } else {
                vio_submit_one(ctx, mesh);
            }
        }
        /* -------------------------------------------------------------------- */
        if (EG(exception)) break;
    } ZEND_HASH_FOREACH_END();
}

/* ── Recorded draw sequences (vio_bundle, OPEN-ITEMS A38, BUNDLE-PLAN.md) ── */

/* Parse one vio_submit_batch record into r; on a malformed record throw a
 * ValueError naming it and return -1. */
static int vio_bundle_parse_record(vio_bundle_record *r, zval *rec, zend_ulong index)
{
    memset(r, 0, sizeof(*r));
    if (Z_TYPE_P(rec) != IS_ARRAY) {
        zend_value_error("vio_bundle(): record %lu is not an array", (unsigned long)index);
        return -1;
    }
    HashTable *h = Z_ARRVAL_P(rec);
    if (zend_hash_str_exists(h, "instance_count", sizeof("instance_count") - 1)
        || zend_hash_str_exists(h, "instances", sizeof("instances") - 1)
        || zend_hash_str_exists(h, "first_instance", sizeof("first_instance") - 1)) {
        zend_value_error("vio_bundle(): record %lu: instanced records are not supported (use vio_submit_batch or vio_submit_packed)", (unsigned long)index);
        return -1;
    }
    zval *mz = zend_hash_str_find(h, "mesh", sizeof("mesh") - 1);
    if (!mz || Z_TYPE_P(mz) != IS_OBJECT || !instanceof_function(Z_OBJCE_P(mz), vio_mesh_ce)) {
        zend_value_error("vio_bundle(): record %lu needs a VioMesh under 'mesh'", (unsigned long)index);
        return -1;
    }
    zval *pz = zend_hash_str_find(h, "pipeline", sizeof("pipeline") - 1);
    if (pz && (Z_TYPE_P(pz) != IS_OBJECT || !instanceof_function(Z_OBJCE_P(pz), vio_pipeline_ce))) {
        zend_value_error("vio_bundle(): record %lu: 'pipeline' must be a VioPipeline", (unsigned long)index);
        return -1;
    }
    zval *tz = zend_hash_str_find(h, "textures", sizeof("textures") - 1);
    if (tz && Z_TYPE_P(tz) != IS_ARRAY) {
        zend_value_error("vio_bundle(): record %lu: 'textures' must be an array of slot => VioTexture", (unsigned long)index);
        return -1;
    }
    zval *uz = zend_hash_str_find(h, "uniforms", sizeof("uniforms") - 1);
    if (uz && Z_TYPE_P(uz) != IS_ARRAY) {
        zend_value_error("vio_bundle(): record %lu: 'uniforms' must be an array of name => value", (unsigned long)index);
        return -1;
    }
    if (tz) {
        zend_ulong slot;
        zend_string *skey;
        zval *tv;
        ZEND_HASH_FOREACH_KEY_VAL(Z_ARRVAL_P(tz), slot, skey, tv) {
            if (skey || Z_TYPE_P(tv) != IS_OBJECT || !instanceof_function(Z_OBJCE_P(tv), vio_texture_ce) || slot > 31) {
                zend_value_error("vio_bundle(): record %lu: 'textures' must map slots 0..31 to VioTexture objects", (unsigned long)index);
                return -1;
            }
        } ZEND_HASH_FOREACH_END();
    }
    if (uz) {
        zend_string *ukey;
        zval *uv;
        ZEND_HASH_FOREACH_STR_KEY_VAL(Z_ARRVAL_P(uz), ukey, uv) {
            if (!ukey || (Z_TYPE_P(uv) != IS_LONG && Z_TYPE_P(uv) != IS_DOUBLE && Z_TYPE_P(uv) != IS_ARRAY)) {
                zend_value_error("vio_bundle(): record %lu: uniforms map names to int, float or array values", (unsigned long)index);
                return -1;
            }
        } ZEND_HASH_FOREACH_END();
    }
    /* valid: take references */
    r->mesh = Z_OBJ_P(mz);
    GC_ADDREF(r->mesh);
    if (pz) { r->pipeline = Z_OBJ_P(pz); GC_ADDREF(r->pipeline); }
    if (tz && zend_hash_num_elements(Z_ARRVAL_P(tz)) > 0) {
        r->textures = ecalloc(zend_hash_num_elements(Z_ARRVAL_P(tz)), sizeof(vio_bundle_texture));
        zend_ulong slot;
        zval *tv;
        ZEND_HASH_FOREACH_NUM_KEY_VAL(Z_ARRVAL_P(tz), slot, tv) {
            r->textures[r->texture_count].slot = (int)slot;
            r->textures[r->texture_count].texture = Z_OBJ_P(tv);
            GC_ADDREF(Z_OBJ_P(tv));
            r->texture_count++;
        } ZEND_HASH_FOREACH_END();
    }
    if (uz && zend_hash_num_elements(Z_ARRVAL_P(uz)) > 0) {
        r->uniforms = ecalloc(zend_hash_num_elements(Z_ARRVAL_P(uz)), sizeof(vio_bundle_uniform));
        zend_string *ukey;
        zval *uv;
        ZEND_HASH_FOREACH_STR_KEY_VAL(Z_ARRVAL_P(uz), ukey, uv) {
            r->uniforms[r->uniform_count].name = zend_string_copy(ukey);
            ZVAL_COPY(&r->uniforms[r->uniform_count].value, uv);
            r->uniform_count++;
        } ZEND_HASH_FOREACH_END();
    }
    return 0;
}

ZEND_FUNCTION(vio_bundle)
{
    zval *ctx_zval;
    HashTable *records;

    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_ARRAY_HT(records)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    if (!ctx->initialized) {
        php_error_docref(NULL, E_WARNING, "vio_bundle: context is not initialized");
        RETURN_FALSE;
    }
    uint32_t n = zend_hash_num_elements(records);
    if (n == 0) {
        zend_argument_value_error(2, "must contain at least one record");
        RETURN_THROWS();
    }
    object_init_ex(return_value, vio_bundle_ce);
    vio_bundle_object *b = Z_VIO_BUNDLE_P(return_value);
    b->records = ecalloc(n, sizeof(vio_bundle_record));
    zend_ulong idx;
    zval *rec;
    ZEND_HASH_FOREACH_NUM_KEY_VAL(records, idx, rec) {
        if (vio_bundle_parse_record(&b->records[b->count], rec, idx) != 0) {
            zval_ptr_dtor(return_value);
            ZVAL_UNDEF(return_value);
            RETURN_THROWS();
        }
        b->count++;
    } ZEND_HASH_FOREACH_END();
}

/* Native bundles (BUNDLE-PLAN phases 2-4) bake the shader cbuffers in while
 * recording and leave the backend's buffers in an undefined state for the
 * draws after them: every shader the bundle touches uploads again. */
static void vio_shader_cbuffers_dirty(vio_shader_object *sh)
{
    if (!sh) return;
    sh->cbuffer_dirty = 1;
    sh->frag_cbuffer_dirty = 1;
    for (int i = 0; i < VIO_EXTRA_STAGE_COUNT; i++) if (sh->stage_cb[i]) sh->stage_cb[i]->dirty = 1;
}

static void vio_bundle_cbuffers_dirty(vio_context_object *ctx, vio_bundle_object *b)
{
    vio_shader_cbuffers_dirty((vio_shader_object *)ctx->bound_shader_object);
    for (int i = 0; i < b->count; i++) {
        if (!b->records[i].pipeline) continue;
        vio_pipeline_object *pipe = vio_pipeline_from_obj(b->records[i].pipeline);
        vio_shader_cbuffers_dirty((vio_shader_object *)pipe->shader_ref);
    }
}

ZEND_FUNCTION(vio_draw_bundle)
{
    zval *ctx_zval, *bundle_zval;

    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_OBJECT_OF_CLASS(bundle_zval, vio_bundle_ce)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    vio_bundle_object *b = Z_VIO_BUNDLE_P(bundle_zval);
    if (!ctx->initialized || !ctx->in_frame) {
        php_error_docref(NULL, E_WARNING, "Must call vio_draw_bundle between vio_begin and vio_end");
        RETURN_FALSE;
    }
    /* A native recording for the pass open now (BUNDLE-PLAN phases 2-4): play
     * it, or record it once - the backend records while the records run
     * through the common draw path below - and play that. */
    const vio_backend *be = ctx->backend;
    if (b->backend_bundle && b->backend == be && be->draw_bundle && be->draw_bundle(b->backend_bundle) == 0) {
        vio_bundle_cbuffers_dirty(ctx, b);
        RETURN_TRUE;
    }
    if (b->backend_bundle && b->backend && ((const vio_backend *)b->backend)->destroy_bundle)
        ((const vio_backend *)b->backend)->destroy_bundle(b->backend_bundle);
    b->backend_bundle = NULL;
    b->backend = NULL;
    void *rec = (be->begin_bundle && be->end_bundle && be->draw_bundle) ? be->begin_bundle() : NULL;
    /* A native recording starts from the shadow values (a recording backend
     * uploads on the first draw of each shader) and leaves the pipeline bound
     * before it in place, like its later plays. */
    unsigned int saved_program = ctx->bound_shader_program;
    void *saved_shader = ctx->bound_shader_object;
    if (rec) vio_bundle_cbuffers_dirty(ctx, b);    for (int pass = rec ? 0 : 1; pass < 2; pass++) {
    /* The records through the vio_submit_batch core (pass 0: recording). */
    vio_pipeline_object *last_pipeline = NULL;
    for (int i = 0; i < b->count; i++) {
        vio_bundle_record *r = &b->records[i];
        if (r->pipeline) {
            vio_pipeline_object *pipe = vio_pipeline_from_obj(r->pipeline);
            if (pipe->valid && pipe != last_pipeline) {
                vio_bind_pipeline_core(ctx, pipe);
                last_pipeline = pipe;
            }
        }
        for (int t = 0; t < r->texture_count; t++) {
            vio_texture_object *tex = vio_texture_from_obj(r->textures[t].texture);
            if (tex->valid) vio_bind_texture_internal(ctx, tex, (zend_long)r->textures[t].slot);
        }
        for (int u = 0; u < r->uniform_count; u++) {
            vio_apply_uniform(ctx, ZSTR_VAL(r->uniforms[u].name), &r->uniforms[u].value);
        }
        vio_submit_one(ctx, vio_mesh_from_obj(r->mesh));
    }
    if (pass == 0) {
        int ok = be->end_bundle(rec) == 0;
        ctx->bound_shader_program = saved_program;
        ctx->bound_shader_object = saved_shader;
        if (ok && be->draw_bundle(rec) == 0) {
            b->backend_bundle = rec;
            b->backend = be;
            vio_bundle_cbuffers_dirty(ctx, b);
            RETURN_TRUE;
        }
        if (be->destroy_bundle) be->destroy_bundle(rec);   /* replay instead */
        vio_bundle_cbuffers_dirty(ctx, b);    }
    }
    RETURN_TRUE;
}

ZEND_FUNCTION(vio_bundle_info)
{
    zval *bundle_zval;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT_OF_CLASS(bundle_zval, vio_bundle_ce)
    ZEND_PARSE_PARAMETERS_END();

    vio_bundle_object *b = Z_VIO_BUNDLE_P(bundle_zval);
    const vio_backend *be = (const vio_backend *)b->backend;
    array_init(return_value);
    add_assoc_long(return_value, "draws", (zend_long)b->count);
    add_assoc_bool(return_value, "native", b->backend_bundle != NULL);
    add_assoc_string(return_value, "method",
                     (b->backend_bundle && be && be->bundle_method) ? (char *)be->bundle_method() : "replay");
}

/* ── Upscaling (UPSCALE-PLAN, OPEN-ITEMS A21) ─────────────────────── */

#include "src/shaders/upscale_shaders.h"

/* Fragment passes over the public draw API: shaders, pipelines and targets are
 * ordinary vio objects, created once per context through the PHP functions
 * (every backend detail stays where vio_shader / vio_render_target put it). */
enum { VIO_UP_SPATIAL, VIO_UP_SHARPEN, VIO_UP_TEMPORAL, VIO_UP_COPY, VIO_UP_PASSES };

typedef struct _vio_upscale_state {
    zval mesh;
    zval pipe[VIO_UP_PASSES];
    zval mid;                    /* spatial -> sharpen, target size, RGBA16F */
    int  mid_w, mid_h;
    zval hist[2];                /* temporal history ping-pong, target size, RGBA16F */
    zval hist_tex[2];
    int  hist_w, hist_h, hist_cur, hist_valid;
    zval none;                   /* 1x1 texture for an absent motion input */
} vio_upscale_state;

static int vio_up_call(const char *fn, zval *ret, uint32_t argc, zval *argv)
{
    zval fname;
    ZVAL_STRING(&fname, fn);
    ZVAL_UNDEF(ret);
    int ok = call_user_function(NULL, NULL, &fname, ret, argc, argv) == SUCCESS && !EG(exception)
             && Z_TYPE_P(ret) != IS_FALSE && Z_TYPE_P(ret) != IS_NULL;
    zval_ptr_dtor(&fname);
    if (!ok) { zval_ptr_dtor(ret); ZVAL_UNDEF(ret); }
    return ok ? 0 : -1;
}

/* A call whose return value does not matter (binds, viewport). */
static int vio_up_do(const char *fn, uint32_t argc, zval *argv)
{
    zval fname, ret;
    ZVAL_STRING(&fname, fn);
    ZVAL_UNDEF(&ret);
    int ok = call_user_function(NULL, NULL, &fname, &ret, argc, argv) == SUCCESS && !EG(exception);
    zval_ptr_dtor(&fname);
    zval_ptr_dtor(&ret);
    return ok ? 0 : -1;
}

void vio_upscale_release(vio_context_object *ctx)
{
    vio_upscale_state *u = (vio_upscale_state *)ctx->upscale;
    if (!u) return;
    ctx->upscale = NULL;
    zval_ptr_dtor(&u->mesh);
    for (int i = 0; i < VIO_UP_PASSES; i++) zval_ptr_dtor(&u->pipe[i]);
    zval_ptr_dtor(&u->mid);
    for (int i = 0; i < 2; i++) { zval_ptr_dtor(&u->hist_tex[i]); zval_ptr_dtor(&u->hist[i]); }
    zval_ptr_dtor(&u->none);
    efree(u);
}

static vio_upscale_state *vio_upscale_state_for(vio_context_object *ctx, zval *ctx_zval)
{
    if (ctx->upscale) return (vio_upscale_state *)ctx->upscale;
    vio_upscale_state *u = ecalloc(1, sizeof(vio_upscale_state));
    ctx->upscale = u;
    zval args[2], opts, arr;

    array_init(&opts);
    array_init(&arr);
    add_next_index_double(&arr, -1.0); add_next_index_double(&arr, -1.0);
    add_next_index_double(&arr,  3.0); add_next_index_double(&arr, -1.0);
    add_next_index_double(&arr, -1.0); add_next_index_double(&arr,  3.0);
    add_assoc_zval(&opts, "vertices", &arr);
    array_init(&arr);
    add_next_index_long(&arr, VIO_FLOAT2);
    add_assoc_zval(&opts, "layout", &arr);
    ZVAL_COPY_VALUE(&args[0], ctx_zval);
    ZVAL_COPY_VALUE(&args[1], &opts);
    int fail = vio_up_call("vio_mesh", &u->mesh, 2, args);
    zval_ptr_dtor(&opts);

    const char *fs[VIO_UP_PASSES] = { vio_upscale_spatial_fs, vio_upscale_sharpen_fs, vio_upscale_temporal_fs, vio_upscale_copy_fs };
    for (int i = 0; i < VIO_UP_PASSES && !fail; i++) {
        zval shader;
        array_init(&opts);
        add_assoc_string(&opts, "vertex", (char *)vio_upscale_vs);
        add_assoc_string(&opts, "fragment", (char *)fs[i]);
        ZVAL_COPY_VALUE(&args[1], &opts);
        fail = vio_up_call("vio_shader", &shader, 2, args);
        zval_ptr_dtor(&opts);
        if (fail) break;
        array_init(&opts);
        add_assoc_zval(&opts, "shader", &shader);   /* the pipeline array takes the reference */
        add_assoc_bool(&opts, "depth_test", 0);
        add_assoc_bool(&opts, "depth_write", 0);
        add_assoc_long(&opts, "cull_mode", VIO_CULL_NONE);
        add_assoc_long(&opts, "blend", VIO_BLEND_NONE);   /* the history alpha is a weight, not coverage */
        ZVAL_COPY_VALUE(&args[1], &opts);
        fail = vio_up_call("vio_pipeline", &u->pipe[i], 2, args);
        zval_ptr_dtor(&opts);
    }
    if (!fail) {
        static const unsigned char black[4] = { 0, 0, 0, 0 };
        array_init(&opts);
        add_assoc_stringl(&opts, "data", (char *)black, 4);
        add_assoc_long(&opts, "width", 1);
        add_assoc_long(&opts, "height", 1);
        ZVAL_COPY_VALUE(&args[1], &opts);
        fail = vio_up_call("vio_texture", &u->none, 2, args);
        zval_ptr_dtor(&opts);
    }
    if (fail) {
        vio_upscale_release(ctx);
        return NULL;
    }
    return u;
}

/* A target-sized RGBA16F render target (and its texture); kept while the size holds. */
static int vio_up_target_rt(zval *ctx_zval, zval *rt, zval *tex, int *cw, int *ch, int w, int h)
{
    if (Z_TYPE_P(rt) == IS_OBJECT && *cw == w && *ch == h) return 0;
    zval_ptr_dtor(rt); ZVAL_UNDEF(rt);
    if (tex) { zval_ptr_dtor(tex); ZVAL_UNDEF(tex); }
    zval args[2], opts;
    array_init(&opts);
    add_assoc_long(&opts, "width", w);
    add_assoc_long(&opts, "height", h);
    add_assoc_bool(&opts, "hdr", 1);
    ZVAL_COPY_VALUE(&args[0], ctx_zval);
    ZVAL_COPY_VALUE(&args[1], &opts);
    int fail = vio_up_call("vio_render_target", rt, 2, args);
    zval_ptr_dtor(&opts);
    if (fail) return -1;
    if (tex && vio_up_call("vio_render_target_texture", tex, 1, rt) != 0) return -1;
    *cw = w; *ch = h;
    return 0;
}

/* Bind `rt` (NULL: the swapchain) and a full viewport. */
static int vio_up_bind(zval *ctx_zval, zval *rt, int w, int h)
{
    zval args[5];
    ZVAL_COPY_VALUE(&args[0], ctx_zval);
    if (rt) {
        ZVAL_COPY_VALUE(&args[1], rt);
        if (vio_up_do("vio_bind_render_target", 2, args) != 0) return -1;
    } else if (vio_up_do("vio_unbind_render_target", 1, args) != 0) {
        return -1;
    }
    ZVAL_LONG(&args[1], 0); ZVAL_LONG(&args[2], 0); ZVAL_LONG(&args[3], w); ZVAL_LONG(&args[4], h);
    return vio_up_do("vio_viewport", 5, args);
}

static void vio_up_vec4(vio_context_object *ctx, const char *name, double a, double b, double c, double d)
{
    zval v;
    array_init(&v);
    add_next_index_double(&v, a); add_next_index_double(&v, b);
    add_next_index_double(&v, c); add_next_index_double(&v, d);
    vio_apply_uniform(ctx, name, &v);
    zval_ptr_dtor(&v);
}

static void vio_up_sampler(vio_context_object *ctx, const char *name, zval *tex, int unit)
{
    zval v;
    vio_bind_texture_internal(ctx, Z_VIO_TEXTURE_P(tex), unit);
    ZVAL_LONG(&v, unit);
    vio_apply_uniform(ctx, name, &v);
}

static void vio_up_pass(vio_context_object *ctx, vio_upscale_state *u, int pass)
{
    vio_bind_pipeline_core(ctx, Z_VIO_PIPELINE_P(&u->pipe[pass]));
}

ZEND_FUNCTION(vio_upscale)
{
    zval *ctx_zval, *src_zval, *dst_zval = NULL;
    HashTable *opts = NULL;

    ZEND_PARSE_PARAMETERS_START(3, 4)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_OBJECT(src_zval)
        Z_PARAM_OBJECT_OF_CLASS_OR_NULL(dst_zval, vio_render_target_ce)
        Z_PARAM_OPTIONAL
        Z_PARAM_ARRAY_HT_OR_NULL(opts)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    int src_is_rt = instanceof_function(Z_OBJCE_P(src_zval), vio_render_target_ce);
    if (!src_is_rt && !instanceof_function(Z_OBJCE_P(src_zval), vio_texture_ce)) {
        zend_argument_type_error(2, "must be of type VioRenderTarget|VioTexture, %s given", zend_zval_value_name(src_zval));
        RETURN_THROWS();
    }
    zend_long mode = VIO_UPSCALE_SPATIAL;
    double sharp = 0.25, jx = 0.0, jy = 0.0;
    zval *motion = NULL;
    int reset = 0, native = 1;
    if (opts) {
        zval *z;
        if ((z = zend_hash_str_find(opts, "mode", sizeof("mode") - 1))) mode = zval_get_long(z);
        if ((z = zend_hash_str_find(opts, "sharpness", sizeof("sharpness") - 1))) sharp = zval_get_double(z);
        if ((z = zend_hash_str_find(opts, "reset", sizeof("reset") - 1))) reset = zend_is_true(z);
        if ((z = zend_hash_str_find(opts, "native", sizeof("native") - 1))) native = zend_is_true(z);
        if ((z = zend_hash_str_find(opts, "jitter", sizeof("jitter") - 1))) {
            zval *x, *y;
            if (Z_TYPE_P(z) != IS_ARRAY || !(x = zend_hash_index_find(Z_ARRVAL_P(z), 0)) || !(y = zend_hash_index_find(Z_ARRVAL_P(z), 1))) {
                zend_argument_value_error(4, "'jitter' must be [x, y] in source pixels");
                RETURN_THROWS();
            }
            jx = zval_get_double(x);
            jy = zval_get_double(y);
        }
        if ((z = zend_hash_str_find(opts, "motion", sizeof("motion") - 1)) && Z_TYPE_P(z) != IS_NULL) {
            if (Z_TYPE_P(z) != IS_OBJECT || (!instanceof_function(Z_OBJCE_P(z), vio_render_target_ce)
                                             && !instanceof_function(Z_OBJCE_P(z), vio_texture_ce))) {
                zend_argument_value_error(4, "'motion' must be a VioRenderTarget or VioTexture");
                RETURN_THROWS();
            }
            motion = z;
        }
    }
    if (mode != VIO_UPSCALE_SPATIAL && mode != VIO_UPSCALE_TEMPORAL) {
        zend_argument_value_error(4, "'mode' must be VIO_UPSCALE_SPATIAL or VIO_UPSCALE_TEMPORAL");
        RETURN_THROWS();
    }
    if (sharp < 0.0 || sharp > 1.0) {
        zend_argument_value_error(4, "'sharpness' must be 0..1");
        RETURN_THROWS();
    }
    if (!ctx->initialized || !ctx->in_frame) {
        php_error_docref(NULL, E_WARNING, "Must call vio_upscale between vio_begin and vio_end");
        RETURN_FALSE;
    }
    if (!ctx->backend->supports_feature || !ctx->backend->supports_feature(VIO_FEATURE_3D_PIPELINE)
        || !ctx->backend->supports_feature(VIO_FEATURE_RENDER_TARGET_HDR)) {
        php_error_docref(NULL, E_WARNING, "vio_upscale: backend '%s' has no 3D pipeline with HDR render targets", ctx->backend->name);
        RETURN_FALSE;
    }

    /* source texture and sizes */
    zval src_tex, motion_tex;
    ZVAL_UNDEF(&src_tex);
    ZVAL_UNDEF(&motion_tex);
    int sw, sh, dw, dh;
    if (src_is_rt) {
        vio_render_target_object *rt = Z_VIO_RENDER_TARGET_P(src_zval);
        sw = rt->width; sh = rt->height;
        if (vio_up_call("vio_render_target_texture", &src_tex, 1, src_zval) != 0) RETURN_FALSE;
    } else {
        vio_texture_object *t = Z_VIO_TEXTURE_P(src_zval);
        sw = t->width; sh = t->height;
        ZVAL_COPY(&src_tex, src_zval);
    }
    if (motion) {
        if (instanceof_function(Z_OBJCE_P(motion), vio_render_target_ce)) {
            if (vio_up_call("vio_render_target_texture", &motion_tex, 1, motion) != 0) { zval_ptr_dtor(&src_tex); RETURN_FALSE; }
        } else {
            ZVAL_COPY(&motion_tex, motion);
        }
    }
    if (dst_zval) {
        vio_render_target_object *rt = Z_VIO_RENDER_TARGET_P(dst_zval);
        dw = rt->width; dh = rt->height;
    } else {
        zval fb;
        dw = ctx->config.width; dh = ctx->config.height;
        if (vio_up_call("vio_framebuffer_size", &fb, 1, ctx_zval) == 0 && Z_TYPE(fb) == IS_ARRAY) {
            zval *w = zend_hash_index_find(Z_ARRVAL(fb), 0), *h = zend_hash_index_find(Z_ARRVAL(fb), 1);
            if (w && h) { dw = (int)zval_get_long(w); dh = (int)zval_get_long(h); }
        }
        zval_ptr_dtor(&fb);
    }
    int ok = 0;
    vio_upscale_state *u = (sw > 0 && sh > 0 && dw > 0 && dh > 0) ? vio_upscale_state_for(ctx, ctx_zval) : NULL;
    if (!u) goto done;
    vio_mesh_object *mesh = Z_VIO_MESH_P(&u->mesh);

    /* The platform's own scaler (MetalFX), into a render target. */
    if (native && dst_zval && ctx->backend->upscale_native && ctx->backend->upscale_method
        && ctx->backend->upscale_method((int)mode)
        && ctx->backend->upscale_native(Z_VIO_TEXTURE_P(&src_tex)->backend_texture, Z_VIO_RENDER_TARGET_P(dst_zval), (int)mode) == 0) {
        ok = vio_up_bind(ctx_zval, dst_zval, dw, dh) == 0;
        goto done;
    }

    if (mode == VIO_UPSCALE_SPATIAL) {
        if (sharp > 0.0) {
            zval mid_tex;
            ZVAL_UNDEF(&mid_tex);
            if (vio_up_target_rt(ctx_zval, &u->mid, NULL, &u->mid_w, &u->mid_h, dw, dh) != 0
                || vio_up_call("vio_render_target_texture", &mid_tex, 1, &u->mid) != 0
                || vio_up_bind(ctx_zval, &u->mid, dw, dh) != 0) { zval_ptr_dtor(&mid_tex); goto done; }
            vio_up_pass(ctx, u, VIO_UP_SPATIAL);
            vio_up_sampler(ctx, "u_src", &src_tex, 0);
            vio_up_vec4(ctx, "u_size", sw, sh, dw, dh);
            vio_up_vec4(ctx, "u_rect", 0, 0, 0, 0);
            vio_submit_one(ctx, mesh);
            if (vio_up_bind(ctx_zval, dst_zval, dw, dh) != 0) { zval_ptr_dtor(&mid_tex); goto done; }
            vio_up_pass(ctx, u, VIO_UP_SHARPEN);
            vio_up_sampler(ctx, "u_src", &mid_tex, 0);
            vio_up_vec4(ctx, "u_size", dw, dh, dw, dh);
            vio_up_vec4(ctx, "u_rect", 0, 0, sharp, 0);
            vio_submit_one(ctx, mesh);
            zval_ptr_dtor(&mid_tex);
        } else {
            if (vio_up_bind(ctx_zval, dst_zval, dw, dh) != 0) goto done;
            vio_up_pass(ctx, u, VIO_UP_SPATIAL);
            vio_up_sampler(ctx, "u_src", &src_tex, 0);
            vio_up_vec4(ctx, "u_size", sw, sh, dw, dh);
            vio_up_vec4(ctx, "u_rect", 0, 0, 0, 0);
            vio_submit_one(ctx, mesh);
        }
    } else {
        int sizes_changed = u->hist_w != dw || u->hist_h != dh;
        for (int i = 0; i < 2; i++) {
            int cw = u->hist_w, ch = u->hist_h;
            if (vio_up_target_rt(ctx_zval, &u->hist[i], &u->hist_tex[i], &cw, &ch, dw, dh) != 0) goto done;
        }
        u->hist_w = dw; u->hist_h = dh;
        if (sizes_changed || reset) u->hist_valid = 0;
        int rd = u->hist_cur, wr = u->hist_cur ^ 1;
        /* NDC-space jitter and motion (y up) -> storage space */
        double flip = ctx->backend->rt_origin_top ? -1.0 : 1.0;
        if (vio_up_bind(ctx_zval, &u->hist[wr], dw, dh) != 0) goto done;
        vio_up_pass(ctx, u, VIO_UP_TEMPORAL);
        vio_up_sampler(ctx, "u_src", &src_tex, 0);
        vio_up_sampler(ctx, "u_hist", &u->hist_tex[rd], 1);
        vio_up_sampler(ctx, "u_motion", motion ? &motion_tex : &u->none, 2);
        vio_up_vec4(ctx, "u_size", sw, sh, dw, dh);
        vio_up_vec4(ctx, "u_ctl", u->hist_valid ? 0.0 : 1.0, motion ? 1.0 : 0.0, -jx, -flip * jy);
        vio_up_vec4(ctx, "u_misc", 1.0, flip, 0, 0);
        vio_submit_one(ctx, mesh);
        if (vio_up_bind(ctx_zval, dst_zval, dw, dh) != 0) goto done;
        vio_up_pass(ctx, u, sharp > 0.0 ? VIO_UP_SHARPEN : VIO_UP_COPY);
        vio_up_sampler(ctx, "u_src", &u->hist_tex[wr], 0);
        vio_up_vec4(ctx, "u_size", dw, dh, dw, dh);
        vio_up_vec4(ctx, "u_rect", 0, 0, sharp, 1);   /* the history alpha is its weight: opaque out */
        vio_submit_one(ctx, mesh);
        u->hist_cur = wr;
        u->hist_valid = 1;
    }
    ok = 1;
done:
    zval_ptr_dtor(&src_tex);
    zval_ptr_dtor(&motion_tex);
    if (EG(exception)) RETURN_THROWS();
    if (!ok) php_error_docref(NULL, E_WARNING, "vio_upscale: a pass could not be set up on backend '%s'", ctx->backend->name);
    RETURN_BOOL(ok);
}

ZEND_FUNCTION(vio_upscale_jitter)
{
    zend_long frame, phases = 8;

    ZEND_PARSE_PARAMETERS_START(1, 2)
        Z_PARAM_LONG(frame)
        Z_PARAM_OPTIONAL
        Z_PARAM_LONG(phases)
    ZEND_PARSE_PARAMETERS_END();

    if (phases < 1 || phases > 1024) {
        zend_argument_value_error(2, "must be 1..1024");
        RETURN_THROWS();
    }
    zend_long n = (frame % phases + phases) % phases + 1;   /* Halton index 1.. */
    double r[2];
    int bases[2] = { 2, 3 };
    for (int k = 0; k < 2; k++) {
        double f = 1.0, v = 0.0;
        for (zend_long i = n; i > 0; i /= bases[k]) { f /= bases[k]; v += f * (double)(i % bases[k]); }
        r[k] = v - 0.5;
    }
    array_init(return_value);
    add_next_index_double(return_value, r[0]);
    add_next_index_double(return_value, r[1]);
}

ZEND_FUNCTION(vio_upscale_info)
{
    zval *ctx_zval;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    const vio_backend *be = ctx->backend;
    const char *sp = (ctx->initialized && be && be->upscale_method) ? be->upscale_method(VIO_UPSCALE_SPATIAL) : NULL;
    const char *tp = (ctx->initialized && be && be->upscale_method) ? be->upscale_method(VIO_UPSCALE_TEMPORAL) : NULL;
    array_init(return_value);
    add_assoc_string(return_value, "spatial", (char *)(sp ? sp : "portable"));
    add_assoc_string(return_value, "temporal", (char *)(tp ? tp : "portable"));
}

/* ── Native upscalers (vio_upscaler_*, TEMPORAL-S3) ─────────────────────
 * FSR 3.1 (later DLSS / XeSS) through the backend's upscaler_* slots and the
 * provider layer in src/upscale/. A missing runtime library is not an error:
 * supported() is false and info() says why. */

static int vio_upscaler_provider_arg(zend_long provider, uint32_t arg)
{
    if (provider < 1 || provider > VIO_UPSCALER_COUNT) {
        zend_argument_value_error(arg, "must be a VIO_UPSCALER_* constant");
        return 0;
    }
    return 1;
}

/* 1 = provider usable on the context's device; 0 with the reason otherwise. */
static int vio_upscaler_check(vio_context_object *ctx, int provider, char *reason, size_t reason_len)
{
    reason[0] = '\0';
    if (!ctx->initialized || !ctx->backend) {
        snprintf(reason, reason_len, "context not initialized");
        return 0;
    }
    if (!ctx->backend->upscaler_supported) {
        snprintf(reason, reason_len, "backend '%s' has no native upscaler (D3D12 and Vulkan only)", ctx->backend->name);
        return 0;
    }
    if (ctx->backend->upscaler_supported(provider, reason, reason_len)) return 1;
    if (!reason[0]) snprintf(reason, reason_len, "not supported on this device");
    return 0;
}

/* vio_upscaler_supported($ctx, $provider = VIO_UPSCALER_FSR3): never warns. */
ZEND_FUNCTION(vio_upscaler_supported)
{
    zval *ctx_zval;
    zend_long provider = VIO_UPSCALER_FSR3;
    ZEND_PARSE_PARAMETERS_START(1, 2)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_OPTIONAL
        Z_PARAM_LONG(provider)
    ZEND_PARSE_PARAMETERS_END();
    if (!vio_upscaler_provider_arg(provider, 2)) RETURN_THROWS();
    char reason[512];
    RETURN_BOOL(vio_upscaler_check(Z_VIO_CONTEXT_P(ctx_zval), (int)provider, reason, sizeof(reason)));
}

/* vio_upscaler_prepare($ctx, $provider): starts the provider's first-use work on a
 * worker thread and returns at once. true = started, running or already usable;
 * false = not usable (info: 'failed') or this provider cannot prepare away from
 * the render thread (info: 'idle' - a plugin built before the prepare slots, or
 * FSR 3.1, which needs no preparation). Never warns. */
ZEND_FUNCTION(vio_upscaler_prepare)
{
    zval *ctx_zval;
    zend_long provider;
    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_LONG(provider)
    ZEND_PARSE_PARAMETERS_END();
    if (!vio_upscaler_provider_arg(provider, 2)) RETURN_THROWS();
    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    if (!ctx->initialized || !ctx->backend || !ctx->backend->upscaler_prepare) RETURN_FALSE;
    char reason[512];
    RETURN_BOOL(ctx->backend->upscaler_prepare((int)provider, reason, sizeof(reason)));
}

/* vio_upscaler_info($ctx, VioUpscaler|int $which = VIO_UPSCALER_FSR3, bool $probe = true):
 * the provider's state on this device; with an upscaler also its sizes. 'preparing'
 * never blocks. $probe = false never starts a provider: only a 'ready' one is asked,
 * an 'idle' one stays 'idle' and unsupported instead of doing its first-use work
 * on this thread. */
ZEND_FUNCTION(vio_upscaler_info)
{
    zval *ctx_zval;
    zend_object *u_obj = NULL;
    zend_long provider = VIO_UPSCALER_FSR3;
    bool probe = 1;
    ZEND_PARSE_PARAMETERS_START(1, 3)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_OPTIONAL
        Z_PARAM_OBJ_OF_CLASS_OR_LONG(u_obj, vio_upscaler_ce, provider)
        Z_PARAM_BOOL(probe)
    ZEND_PARSE_PARAMETERS_END();
    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    vio_upscaler_object *u = u_obj ? vio_upscaler_from_obj(u_obj) : NULL;
    if (u) provider = u->desc.provider;
    else if (!vio_upscaler_provider_arg(provider, 2)) RETURN_THROWS();

    const vio_backend *be = ctx->initialized ? ctx->backend : NULL;
    char reason[512];
    reason[0] = '\0';
    int ok = 0;
    /* Backends without native upscalers answer "unsupported" and stay 'idle'. */
    int state = be && be->upscaler_state ? be->upscaler_state((int)provider, reason, sizeof(reason)) : VIO_UPSCALE_PREPARE_IDLE;
    vio_upscale_query q;
    memset(&q, 0, sizeof(q));
    if (state == VIO_UPSCALE_PREPARE_PREPARING) {
        snprintf(reason, sizeof(reason), "still preparing (vio_upscaler_prepare)");
    } else if (!probe && be && be->upscaler_state && state != VIO_UPSCALE_PREPARE_READY) {
        /* What is known, without asking the provider. */
        if (!reason[0]) snprintf(reason, sizeof(reason), "not probed yet");
    } else {
        ok = vio_upscaler_check(ctx, (int)provider, reason, sizeof(reason));
        /* Also when unsupported: a provider may still name the driver it checked. */
        if (be && be->upscaler_query) be->upscaler_query(NULL, (int)provider, &q);
        if (!ok) q.version[0] = '\0';   /* 'library' stays: found, but refused */
        char unused[512];
        if (be && be->upscaler_state) state = be->upscaler_state((int)provider, unused, sizeof(unused));
    }
    char device[256] = "";
    if (be && be->upscaler_device_requirements) be->upscaler_device_requirements((int)provider, device, sizeof(device));

    array_init(return_value);
    /* A provider's fixed buffers may have cut a path inside a character. */
    vio_upscale_trim_utf8(q.library, sizeof(q.library));
    vio_upscale_trim_utf8(reason, sizeof(reason));
    add_assoc_string(return_value, "provider", (char *)vio_upscale_provider_name((int)provider));
    add_assoc_string(return_value, "backend", (char *)(be ? be->name : ""));
    add_assoc_bool(return_value, "supported", ok);
    add_assoc_string(return_value, "reason", ok ? "" : reason);
    /* idle | preparing | ready | failed */
    add_assoc_string(return_value, "state", (char *)vio_upscale_state_name(state));
    /* Milliseconds per step, what host and provider measured so far. */
    zval timings;
    array_init(&timings);
    if (be && be->upscaler_timings) {
        vio_upscale_timing t[24];
        int n = be->upscaler_timings((int)provider, t, 24);
        for (int i = 0; i < n; i++) add_assoc_double(&timings, t[i].name, t[i].ms);
    }
    add_assoc_zval(return_value, "timings", &timings);
    add_assoc_string(return_value, "version", q.version);
    add_assoc_string(return_value, "driver", q.driver);
    add_assoc_string(return_value, "library", q.library);
    /* The plugin library the provider came from ('' = built in / none). */
    add_assoc_string(return_value, "plugin", (char *)vio_upscale_plugin_path((int)provider));
    add_assoc_string(return_value, "device", device);
    add_assoc_long(return_value, "live", be ? vio_upscaler_live_count(be) : 0);
    add_assoc_long(return_value, "host_bytes", (zend_long)vio_upscale_host_bytes());
    if (u) {
        add_assoc_bool(return_value, "valid", u->valid && u->backend == be);
        add_assoc_long(return_value, "quality", u->desc.quality);
        /* The render size the provider chose (DLSS: NGX optimal settings). */
        add_assoc_long(return_value, "render_width", u->desc.render_width);
        add_assoc_long(return_value, "render_height", u->desc.render_height);
        add_assoc_long(return_value, "display_width", u->desc.display_width);
        add_assoc_long(return_value, "display_height", u->desc.display_height);
        /* The model preset asked for, '' = the provider's default for the quality mode. */
        char preset[2] = { u->desc.preset, '\0' };
        add_assoc_string(return_value, "preset", preset);
        vio_upscale_query uq;
        memset(&uq, 0, sizeof(uq));
        uq.jitter_phases = vio_upscale_jitter_phases(u->desc.render_width, u->desc.display_width);
        if (u->valid && u->backend == be && be->upscaler_query) be->upscaler_query(u->handle, (int)provider, &uq);
        add_assoc_long(return_value, "jitter_phases", uq.jitter_phases);
        add_assoc_long(return_value, "gpu_memory", (zend_long)uq.gpu_memory);
    }
}

static int vio_upscaler_bool_opt(HashTable *ht, const char *key)
{
    zval *v = zend_hash_str_find(ht, key, strlen(key));
    return v && zend_is_true(v);
}

/* vio_upscaler_create($ctx, ['display_width' => W, 'display_height' => H,
 * 'provider' => VIO_UPSCALER_FSR3, 'quality' => VIO_UPSCALE_QUALITY,
 * 'render_width' / 'render_height' (largest render size; default from quality),
 * 'hdr', 'depth_inverted', 'depth_infinite', 'auto_exposure',
 * 'dynamic_resolution', 'jittered_motion', 'debug' => bool, 'preset' => letter]) */
ZEND_FUNCTION(vio_upscaler_create)
{
    zval *ctx_zval;
    HashTable *opts;
    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_ARRAY_HT(opts)
    ZEND_PARSE_PARAMETERS_END();
    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);

    vio_upscale_create_desc d;
    memset(&d, 0, sizeof(d));
    zval *v;
    zend_long provider = VIO_UPSCALER_FSR3, quality = VIO_UPSCALE_QUALITY;
    if ((v = zend_hash_str_find(opts, "provider", sizeof("provider") - 1)) != NULL) provider = zval_get_long(v);
    if (provider < 1 || provider > VIO_UPSCALER_COUNT) {
        zend_argument_value_error(2, "'provider' must be a VIO_UPSCALER_* constant");
        RETURN_THROWS();
    }
    if ((v = zend_hash_str_find(opts, "quality", sizeof("quality") - 1)) != NULL) quality = zval_get_long(v);
    if (quality < VIO_UPSCALE_NATIVE_AA || quality > VIO_UPSCALE_ULTRA_PERFORMANCE) {
        zend_argument_value_error(2, "'quality' must be a VIO_UPSCALE_NATIVE_AA..VIO_UPSCALE_ULTRA_PERFORMANCE constant");
        RETURN_THROWS();
    }
    zval *dw = zend_hash_str_find(opts, "display_width", sizeof("display_width") - 1);
    zval *dh = zend_hash_str_find(opts, "display_height", sizeof("display_height") - 1);
    zend_long dwl = dw ? zval_get_long(dw) : 0, dhl = dh ? zval_get_long(dh) : 0;
    if (dwl < 1 || dhl < 1 || dwl > 16384 || dhl > 16384) {
        zend_argument_value_error(2, "needs 'display_width' and 'display_height' (1..16384)");
        RETURN_THROWS();
    }
    d.provider = (int)provider;
    d.quality = (int)quality;
    d.display_width = (int)dwl;
    d.display_height = (int)dhl;
    /* Render size 0: the provider picks it for the quality mode (DLSS optimal
     * settings, FSR's fixed ratios); read back after create. */
    d.render_width = d.render_height = 0;
    zval *rw = zend_hash_str_find(opts, "render_width", sizeof("render_width") - 1);
    zval *rh = zend_hash_str_find(opts, "render_height", sizeof("render_height") - 1);
    if (rw || rh) {
        int fw, fh;
        vio_upscale_render_size(d.quality, d.display_width, d.display_height, &fw, &fh);
        zend_long rwl = rw ? zval_get_long(rw) : fw, rhl = rh ? zval_get_long(rh) : fh;
        if (rwl < 1 || rhl < 1 || rwl > dwl || rhl > dhl) {
            zend_argument_value_error(2, "'render_width' / 'render_height' must be 1..the display size");
            RETURN_THROWS();
        }
        d.render_width = (int)rwl;
        d.render_height = (int)rhl;
    }
    if (vio_upscaler_bool_opt(opts, "hdr"))                d.flags |= VIO_UPSCALE_FLAG_HDR;
    if (vio_upscaler_bool_opt(opts, "depth_inverted"))     d.flags |= VIO_UPSCALE_FLAG_DEPTH_INVERTED;
    if (vio_upscaler_bool_opt(opts, "depth_infinite"))     d.flags |= VIO_UPSCALE_FLAG_DEPTH_INFINITE;
    if (vio_upscaler_bool_opt(opts, "auto_exposure"))      d.flags |= VIO_UPSCALE_FLAG_AUTO_EXPOSURE;
    if (vio_upscaler_bool_opt(opts, "dynamic_resolution")) d.flags |= VIO_UPSCALE_FLAG_DYNAMIC_RES;
    if (vio_upscaler_bool_opt(opts, "jittered_motion"))    d.flags |= VIO_UPSCALE_FLAG_MV_JITTERED;
    if (vio_upscaler_bool_opt(opts, "debug"))              d.flags |= VIO_UPSCALE_FLAG_DEBUG;
    /* The provider's model preset, one letter (DLSS: e, f, j, k, l, m); which
     * letters exist is the provider's to say. */
    if ((v = zend_hash_str_find(opts, "preset", sizeof("preset") - 1)) != NULL && Z_TYPE_P(v) != IS_NULL) {
        if (Z_TYPE_P(v) != IS_STRING || Z_STRLEN_P(v) != 1
            || !((Z_STRVAL_P(v)[0] >= 'a' && Z_STRVAL_P(v)[0] <= 'z') || (Z_STRVAL_P(v)[0] >= 'A' && Z_STRVAL_P(v)[0] <= 'Z'))) {
            zend_argument_value_error(2, "'preset' must be one letter (the provider's model preset) or null");
            RETURN_THROWS();
        }
        d.preset = (char)(Z_STRVAL_P(v)[0] | 0x20);
    }

    char reason[512];
    if (!vio_upscaler_check(ctx, d.provider, reason, sizeof(reason)) || !ctx->backend->upscaler_create) {
        php_error_docref(NULL, E_WARNING, "vio_upscaler_create: %s", reason[0] ? reason : "not supported");
        RETURN_FALSE;
    }
    reason[0] = '\0';
    void *h = ctx->backend->upscaler_create(&d, reason, sizeof(reason));
    if (!h) {
        php_error_docref(NULL, E_WARNING, "vio_upscaler_create: %s", reason[0] ? reason : "the provider could not create a context");
        RETURN_FALSE;
    }
    if (d.render_width <= 0 || d.render_height <= 0) {
        vio_upscale_query q;
        memset(&q, 0, sizeof(q));
        if (ctx->backend->upscaler_query) ctx->backend->upscaler_query(h, d.provider, &q);
        if (q.render_width > 0 && q.render_height > 0) { d.render_width = q.render_width; d.render_height = q.render_height; }
        else vio_upscale_render_size(d.quality, d.display_width, d.display_height, &d.render_width, &d.render_height);
    }
    object_init_ex(return_value, vio_upscaler_ce);
    vio_upscaler_object *u = Z_VIO_UPSCALER_P(return_value);
    u->handle = h;
    u->backend = ctx->backend;
    u->desc = d;
    u->valid = 1;
    vio_upscaler_track(u);
}

/* vio_upscaler_render_size($ctx, $provider, $quality, $display_width,
 * $display_height): ['width' => , 'height' => ] the provider renders at for the
 * quality mode on this device (DLSS: NGX optimal settings - VIO_UPSCALE_NATIVE_AA
 * is DLAA at the display size; FSR: its fixed ratios), false when the provider
 * is not usable or does not offer the mode. Never warns. */
ZEND_FUNCTION(vio_upscaler_render_size)
{
    zval *ctx_zval;
    zend_long provider, quality, dw, dh;
    ZEND_PARSE_PARAMETERS_START(5, 5)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_LONG(provider)
        Z_PARAM_LONG(quality)
        Z_PARAM_LONG(dw)
        Z_PARAM_LONG(dh)
    ZEND_PARSE_PARAMETERS_END();
    if (!vio_upscaler_provider_arg(provider, 2)) RETURN_THROWS();
    if (quality < VIO_UPSCALE_NATIVE_AA || quality > VIO_UPSCALE_ULTRA_PERFORMANCE) {
        zend_argument_value_error(3, "must be a VIO_UPSCALE_NATIVE_AA..VIO_UPSCALE_ULTRA_PERFORMANCE constant");
        RETURN_THROWS();
    }
    if (dw < 1 || dw > 16384) { zend_argument_value_error(4, "must be 1..16384"); RETURN_THROWS(); }
    if (dh < 1 || dh > 16384) { zend_argument_value_error(5, "must be 1..16384"); RETURN_THROWS(); }
    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    char reason[512];
    if (!vio_upscaler_check(ctx, (int)provider, reason, sizeof(reason)) || !ctx->backend->upscaler_render_size) RETURN_FALSE;
    int rw = 0, rh = 0;
    if (!ctx->backend->upscaler_render_size((int)provider, (int)quality, (int)dw, (int)dh, &rw, &rh, reason, sizeof(reason))
        || rw < 1 || rh < 1) RETURN_FALSE;
    array_init(return_value);
    add_assoc_long(return_value, "width", rw);
    add_assoc_long(return_value, "height", rh);
}

/* One dispatch image: VioRenderTarget (attachment `def`) or [VioRenderTarget, attachment].
 * 1 = set, 0 = not given, -1 = exception thrown. */
static int vio_upscaler_image_arg(HashTable *in, const char *key, int required, int def,
                                  const vio_backend *be, vio_upscale_image *out)
{
    zval *v = zend_hash_str_find(in, key, strlen(key));
    out->rt = NULL;
    out->attachment = def;
    if (!v || Z_TYPE_P(v) == IS_NULL) {
        if (required) {
            zend_argument_value_error(3, "needs '%s' => VioRenderTarget | [VioRenderTarget, attachment]", key);
            return -1;
        }
        return 0;
    }
    zval *rtz = v;
    zend_long att = def;
    if (Z_TYPE_P(v) == IS_ARRAY) {
        rtz = zend_hash_index_find(Z_ARRVAL_P(v), 0);
        zval *az = zend_hash_index_find(Z_ARRVAL_P(v), 1);
        if (az) att = zval_get_long(az);
    }
    if (!rtz || Z_TYPE_P(rtz) != IS_OBJECT || !instanceof_function(Z_OBJCE_P(rtz), vio_render_target_ce)) {
        zend_argument_type_error(3, "'%s' must be VioRenderTarget | [VioRenderTarget, attachment]", key);
        return -1;
    }
    vio_render_target_object *rt = Z_VIO_RENDER_TARGET_P(rtz);
    if (!rt->valid || rt->backend != be) {
        zend_argument_value_error(3, "'%s' is not a live render target of this context", key);
        return -1;
    }
    if (rt->samples > 1 || rt->is_cube || rt->layers > 1 || rt->rate_active) {
        zend_argument_value_error(3, "'%s' must be a single-sample 2D render target", key);
        return -1;
    }
    int count = rt->depth_only ? 0 : (rt->attachment_count > 0 ? rt->attachment_count : 1);
    if (att != VIO_RT_DEPTH && (att < 0 || att >= count)) {
        zend_argument_value_error(3, "'%s': attachment %d does not exist (VIO_RT_DEPTH or 0..%d)", key, (int)att, count - 1);
        return -1;
    }
    out->rt = rt;
    out->attachment = (int)att;
    return 1;
}

static int vio_upscaler_pair_arg(HashTable *in, const char *key, float *x, float *y)
{
    zval *v = zend_hash_str_find(in, key, strlen(key));
    if (!v) return 1;
    zval *a, *b;
    if (Z_TYPE_P(v) != IS_ARRAY || !(a = zend_hash_index_find(Z_ARRVAL_P(v), 0)) || !(b = zend_hash_index_find(Z_ARRVAL_P(v), 1))) {
        zend_argument_value_error(3, "'%s' must be [x, y]", key);
        return 0;
    }
    *x = (float)zval_get_double(a);
    *y = (float)zval_get_double(b);
    return 1;
}

static float vio_upscaler_float_opt(HashTable *in, const char *key, float def)
{
    zval *v = zend_hash_str_find(in, key, strlen(key));
    return v ? (float)zval_get_double(v) : def;
}

/* vio_upscaler_dispatch($ctx, $upscaler, ['color' =>, 'depth' =>, 'motion' =>,
 * 'output' => storage target at display size, 'reactive' / 'transparency' /
 * 'exposure' =>, 'jitter' => [x, y] render px, 'mv_scale' => [x, y], 'reset',
 * 'sharpness' => 0..1, 'frame_time_ms', 'near', 'far', 'fov_y', 'pre_exposure',
 * 'view_to_meters', 'render_width' / 'render_height']) - inside a frame. */
ZEND_FUNCTION(vio_upscaler_dispatch)
{
    zval *ctx_zval, *u_zval;
    HashTable *in;
    ZEND_PARSE_PARAMETERS_START(3, 3)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_OBJECT_OF_CLASS(u_zval, vio_upscaler_ce)
        Z_PARAM_ARRAY_HT(in)
    ZEND_PARSE_PARAMETERS_END();
    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    vio_upscaler_object *u = Z_VIO_UPSCALER_P(u_zval);
    if (!u->valid || !ctx->initialized || u->backend != ctx->backend || !ctx->backend->upscaler_dispatch) {
        php_error_docref(NULL, E_WARNING, "vio_upscaler_dispatch: the upscaler is destroyed or belongs to another context");
        RETURN_FALSE;
    }
    const vio_backend *be = ctx->backend;
    vio_upscale_dispatch_desc d;
    memset(&d, 0, sizeof(d));
    if (vio_upscaler_image_arg(in, "color", 1, 0, be, &d.color) < 0) RETURN_THROWS();
    int has_depth = vio_upscaler_image_arg(in, "depth", 0, VIO_RT_DEPTH, be, &d.depth);
    if (has_depth < 0) RETURN_THROWS();
    if (has_depth == 0) {   /* the colour target's own depth */
        d.depth.rt = d.color.rt;
        d.depth.attachment = VIO_RT_DEPTH;
    }
    if (vio_upscaler_image_arg(in, "motion", 1, 0, be, &d.motion) < 0) RETURN_THROWS();
    if (vio_upscaler_image_arg(in, "output", 1, 0, be, &d.output) < 0) RETURN_THROWS();
    if (vio_upscaler_image_arg(in, "reactive", 0, 0, be, &d.reactive) < 0) RETURN_THROWS();
    if (vio_upscaler_image_arg(in, "transparency", 0, 0, be, &d.transparency) < 0) RETURN_THROWS();
    if (vio_upscaler_image_arg(in, "exposure", 0, 0, be, &d.exposure) < 0) RETURN_THROWS();

    vio_render_target_object *color = (vio_render_target_object *)d.color.rt;
    vio_render_target_object *out = (vio_render_target_object *)d.output.rt;
    if (d.color.attachment == VIO_RT_DEPTH || d.motion.attachment == VIO_RT_DEPTH || d.output.attachment == VIO_RT_DEPTH) {
        zend_argument_value_error(3, "'color', 'motion' and 'output' are colour attachments");
        RETURN_THROWS();
    }
    if (!out->storage) {
        zend_argument_value_error(3, "'output' must be created with 'storage' => true (VIO_FEATURE_RENDER_TARGET_STORAGE)");
        RETURN_THROWS();
    }
    if (out->width != u->desc.display_width || out->height != u->desc.display_height) {
        zend_argument_value_error(3, "'output' must be %dx%d (the display size), is %dx%d",
                                  u->desc.display_width, u->desc.display_height, out->width, out->height);
        RETURN_THROWS();
    }
    zval *v;
    d.params.render_width = color->width < u->desc.render_width ? color->width : u->desc.render_width;
    d.params.render_height = color->height < u->desc.render_height ? color->height : u->desc.render_height;
    if ((v = zend_hash_str_find(in, "render_width", sizeof("render_width") - 1)) != NULL) d.params.render_width = (int)zval_get_long(v);
    if ((v = zend_hash_str_find(in, "render_height", sizeof("render_height") - 1)) != NULL) d.params.render_height = (int)zval_get_long(v);
    if (d.params.render_width < 1 || d.params.render_height < 1 || d.params.render_width > u->desc.render_width || d.params.render_height > u->desc.render_height
        || d.params.render_width > color->width || d.params.render_height > color->height) {
        zend_argument_value_error(3, "the render size %dx%d must fit the colour target and the upscaler's %dx%d",
                                  d.params.render_width, d.params.render_height, u->desc.render_width, u->desc.render_height);
        RETURN_THROWS();
    }
    d.params.mv_scale_x = d.params.mv_scale_y = 1.0f;
    if (!vio_upscaler_pair_arg(in, "jitter", &d.params.jitter_x, &d.params.jitter_y)) RETURN_THROWS();
    if (!vio_upscaler_pair_arg(in, "mv_scale", &d.params.mv_scale_x, &d.params.mv_scale_y)) RETURN_THROWS();
    d.params.reset = vio_upscaler_bool_opt(in, "reset");
    d.params.sharpness = vio_upscaler_float_opt(in, "sharpness", 0.0f);
    if (d.params.sharpness < 0.0f || d.params.sharpness > 1.0f) {
        zend_argument_value_error(3, "'sharpness' must be 0..1");
        RETURN_THROWS();
    }
    d.params.frame_time_ms = vio_upscaler_float_opt(in, "frame_time_ms", 1000.0f / 60.0f);
    d.params.camera_near = vio_upscaler_float_opt(in, "near", 0.1f);
    d.params.camera_far = vio_upscaler_float_opt(in, "far", 1000.0f);
    d.params.fov_y = vio_upscaler_float_opt(in, "fov_y", 1.0471976f);
    d.params.pre_exposure = vio_upscaler_float_opt(in, "pre_exposure", 1.0f);
    d.params.view_to_meters = vio_upscaler_float_opt(in, "view_to_meters", 1.0f);
    if (d.params.pre_exposure <= 0.0f) {
        zend_argument_value_error(3, "'pre_exposure' must be > 0");
        RETURN_THROWS();
    }
    char err[512] = "";
    if (be->upscaler_dispatch(u->handle, &d, err, sizeof(err)) != 0) {
        php_error_docref(NULL, E_WARNING, "vio_upscaler_dispatch: %s", err[0] ? err : "failed");
        RETURN_FALSE;
    }
    RETURN_TRUE;
}

/* vio_upscaler_destroy($upscaler): frees it now (unset() does the same later). */
ZEND_FUNCTION(vio_upscaler_destroy)
{
    zval *u_zval;
    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT_OF_CLASS(u_zval, vio_upscaler_ce)
    ZEND_PARSE_PARAMETERS_END();
    vio_upscaler_release(Z_VIO_UPSCALER_P(u_zval));
}

/* ── Phase 5: 2D API functions ───────────────────────────────────── */
ZEND_FUNCTION(vio_rect)
{
    zval *ctx_zval;
    double x, y, w, h;
    HashTable *opts_ht = NULL;

    ZEND_PARSE_PARAMETERS_START(5, 6)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_DOUBLE(x)
        Z_PARAM_DOUBLE(y)
        Z_PARAM_DOUBLE(w)
        Z_PARAM_DOUBLE(h)
        Z_PARAM_OPTIONAL
        Z_PARAM_ARRAY_HT(opts_ht)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    if (!ctx->initialized || !ctx->in_frame) {
        php_error_docref(NULL, E_WARNING, "Must call vio_rect between vio_begin and vio_end");
        return;
    }

    /* Parse options */
    float cr = 1.0f, cg = 1.0f, cb = 1.0f, ca = 1.0f;
    float z = 0.0f;
    int outline = 0;
    float line_width = 1.0f;

    if (opts_ht) {
        zval *val;
        if ((val = zend_hash_str_find(opts_ht, "fill", sizeof("fill") - 1)) != NULL) {
            vio_argb_unpack((uint32_t)zval_get_long(val), &cr, &cg, &cb, &ca);
        }
        if ((val = zend_hash_str_find(opts_ht, "color", sizeof("color") - 1)) != NULL) {
            vio_argb_unpack((uint32_t)zval_get_long(val), &cr, &cg, &cb, &ca);
        }
        if ((val = zend_hash_str_find(opts_ht, "z", sizeof("z") - 1)) != NULL) {
            z = (float)zval_get_double(val);
        }
        if ((val = zend_hash_str_find(opts_ht, "outline", sizeof("outline") - 1)) != NULL) {
            outline = zend_is_true(val);
        }
        if ((val = zend_hash_str_find(opts_ht, "line_width", sizeof("line_width") - 1)) != NULL) {
            line_width = (float)zval_get_double(val);
        }
    }

    float fx = (float)x, fy = (float)y, fw = (float)w, fh = (float)h;

    /* Compute corner positions and apply transform */
    float p0x = fx, p0y = fy;
    float p1x = fx + fw, p1y = fy;
    float p2x = fx + fw, p2y = fy + fh;
    float p3x = fx, p3y = fy + fh;
    vio_2d_apply_transform(&ctx->state_2d, &p0x, &p0y);
    vio_2d_apply_transform(&ctx->state_2d, &p1x, &p1y);
    vio_2d_apply_transform(&ctx->state_2d, &p2x, &p2y);
    vio_2d_apply_transform(&ctx->state_2d, &p3x, &p3y);

    if (outline) {
        /* Generate 4 thin filled rectangles as outline (GL_LINE_LOOP is 1px max on macOS Core Profile) */
        float lw = line_width;
        /* Top: (x, y) -> (x+w, y+lw) */
        float t0x = fx, t0y = fy, t1x = fx+fw, t1y = fy, t2x = fx+fw, t2y = fy+lw, t3x = fx, t3y = fy+lw;
        /* Bottom: (x, y+h-lw) -> (x+w, y+h) */
        float b0x = fx, b0y = fy+fh-lw, b1x = fx+fw, b1y = fy+fh-lw, b2x = fx+fw, b2y = fy+fh, b3x = fx, b3y = fy+fh;
        /* Left: (x, y+lw) -> (x+lw, y+h-lw) */
        float l0x = fx, l0y = fy+lw, l1x = fx+lw, l1y = fy+lw, l2x = fx+lw, l2y = fy+fh-lw, l3x = fx, l3y = fy+fh-lw;
        /* Right: (x+w-lw, y+lw) -> (x+w, y+h-lw) */
        float r0x = fx+fw-lw, r0y = fy+lw, r1x = fx+fw, r1y = fy+lw, r2x = fx+fw, r2y = fy+fh-lw, r3x = fx+fw-lw, r3y = fy+fh-lw;

        /* Apply transforms */
        vio_2d_apply_transform(&ctx->state_2d, &t0x, &t0y); vio_2d_apply_transform(&ctx->state_2d, &t1x, &t1y);
        vio_2d_apply_transform(&ctx->state_2d, &t2x, &t2y); vio_2d_apply_transform(&ctx->state_2d, &t3x, &t3y);
        vio_2d_apply_transform(&ctx->state_2d, &b0x, &b0y); vio_2d_apply_transform(&ctx->state_2d, &b1x, &b1y);
        vio_2d_apply_transform(&ctx->state_2d, &b2x, &b2y); vio_2d_apply_transform(&ctx->state_2d, &b3x, &b3y);
        vio_2d_apply_transform(&ctx->state_2d, &l0x, &l0y); vio_2d_apply_transform(&ctx->state_2d, &l1x, &l1y);
        vio_2d_apply_transform(&ctx->state_2d, &l2x, &l2y); vio_2d_apply_transform(&ctx->state_2d, &l3x, &l3y);
        vio_2d_apply_transform(&ctx->state_2d, &r0x, &r0y); vio_2d_apply_transform(&ctx->state_2d, &r1x, &r1y);
        vio_2d_apply_transform(&ctx->state_2d, &r2x, &r2y); vio_2d_apply_transform(&ctx->state_2d, &r3x, &r3y);

        vio_2d_vertex verts[24] = {
            /* Top */
            {t0x,t0y, 0,0, cr,cg,cb,ca}, {t1x,t1y, 0,0, cr,cg,cb,ca}, {t2x,t2y, 0,0, cr,cg,cb,ca},
            {t0x,t0y, 0,0, cr,cg,cb,ca}, {t2x,t2y, 0,0, cr,cg,cb,ca}, {t3x,t3y, 0,0, cr,cg,cb,ca},
            /* Bottom */
            {b0x,b0y, 0,0, cr,cg,cb,ca}, {b1x,b1y, 0,0, cr,cg,cb,ca}, {b2x,b2y, 0,0, cr,cg,cb,ca},
            {b0x,b0y, 0,0, cr,cg,cb,ca}, {b2x,b2y, 0,0, cr,cg,cb,ca}, {b3x,b3y, 0,0, cr,cg,cb,ca},
            /* Left */
            {l0x,l0y, 0,0, cr,cg,cb,ca}, {l1x,l1y, 0,0, cr,cg,cb,ca}, {l2x,l2y, 0,0, cr,cg,cb,ca},
            {l0x,l0y, 0,0, cr,cg,cb,ca}, {l2x,l2y, 0,0, cr,cg,cb,ca}, {l3x,l3y, 0,0, cr,cg,cb,ca},
            /* Right */
            {r0x,r0y, 0,0, cr,cg,cb,ca}, {r1x,r1y, 0,0, cr,cg,cb,ca}, {r2x,r2y, 0,0, cr,cg,cb,ca},
            {r0x,r0y, 0,0, cr,cg,cb,ca}, {r2x,r2y, 0,0, cr,cg,cb,ca}, {r3x,r3y, 0,0, cr,cg,cb,ca},
        };
        int start = vio_2d_push_vertices(&ctx->state_2d, verts, 24);
        if (start >= 0) vio_2d_push_item(&ctx->state_2d, VIO_2D_RECT_OUTLINE, z, 0, NULL, start, 24);
    } else {
        /* 6 vertices for 2 triangles */
        vio_2d_vertex verts[6] = {
            {p0x, p0y, 0, 0, cr, cg, cb, ca},
            {p1x, p1y, 0, 0, cr, cg, cb, ca},
            {p2x, p2y, 0, 0, cr, cg, cb, ca},
            {p0x, p0y, 0, 0, cr, cg, cb, ca},
            {p2x, p2y, 0, 0, cr, cg, cb, ca},
            {p3x, p3y, 0, 0, cr, cg, cb, ca},
        };
        int start = vio_2d_push_vertices(&ctx->state_2d, verts, 6);
        if (start >= 0) vio_2d_push_item(&ctx->state_2d, VIO_2D_RECT, z, 0, NULL, start, 6);
    }
}

ZEND_FUNCTION(vio_circle)
{
    zval *ctx_zval;
    double cx_d, cy_d, radius;
    HashTable *opts_ht = NULL;

    ZEND_PARSE_PARAMETERS_START(4, 5)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_DOUBLE(cx_d)
        Z_PARAM_DOUBLE(cy_d)
        Z_PARAM_DOUBLE(radius)
        Z_PARAM_OPTIONAL
        Z_PARAM_ARRAY_HT(opts_ht)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    if (!ctx->initialized || !ctx->in_frame) {
        php_error_docref(NULL, E_WARNING, "Must call vio_circle between vio_begin and vio_end");
        return;
    }

    float cr = 1.0f, cg = 1.0f, cb = 1.0f, ca = 1.0f;
    float z = 0.0f;
    int outline = 0;
    float line_width = 2.0f;
    int segments = VIO_2D_CIRCLE_SEGS;

    if (opts_ht) {
        zval *val;
        if ((val = zend_hash_str_find(opts_ht, "fill", sizeof("fill") - 1)) != NULL) {
            vio_argb_unpack((uint32_t)zval_get_long(val), &cr, &cg, &cb, &ca);
        }
        if ((val = zend_hash_str_find(opts_ht, "color", sizeof("color") - 1)) != NULL) {
            vio_argb_unpack((uint32_t)zval_get_long(val), &cr, &cg, &cb, &ca);
        }
        if ((val = zend_hash_str_find(opts_ht, "z", sizeof("z") - 1)) != NULL) {
            z = (float)zval_get_double(val);
        }
        if ((val = zend_hash_str_find(opts_ht, "outline", sizeof("outline") - 1)) != NULL) {
            outline = zend_is_true(val);
        }
        if ((val = zend_hash_str_find(opts_ht, "line_width", sizeof("line_width") - 1)) != NULL) {
            line_width = (float)zval_get_double(val);
        }
        if ((val = zend_hash_str_find(opts_ht, "segments", sizeof("segments") - 1)) != NULL) {
            segments = (int)zval_get_long(val);
            if (segments < 3) segments = 3;
            if (segments > 128) segments = 128;
        }
    }

    float fcx = (float)cx_d, fcy = (float)cy_d, fr = (float)radius;

    if (outline) {
        /* Generate ring of quads (GL_LINE_LOOP is 1px max on macOS Core Profile) */
        float lw = line_width;
        float r_inner = fr - lw * 0.5f;
        float r_outer = fr + lw * 0.5f;
        if (r_inner < 0) r_inner = 0;
        int vert_count = segments * 6;
        vio_2d_vertex *verts = emalloc(sizeof(vio_2d_vertex) * vert_count);
        int vi = 0;
        for (int i = 0; i < segments; i++) {
            float a1 = (float)i / (float)segments * 2.0f * (float)M_PI;
            float a2 = (float)(i + 1) / (float)segments * 2.0f * (float)M_PI;
            float ix1 = fcx + cosf(a1) * r_inner, iy1 = fcy + sinf(a1) * r_inner;
            float ox1 = fcx + cosf(a1) * r_outer, oy1 = fcy + sinf(a1) * r_outer;
            float ix2 = fcx + cosf(a2) * r_inner, iy2 = fcy + sinf(a2) * r_inner;
            float ox2 = fcx + cosf(a2) * r_outer, oy2 = fcy + sinf(a2) * r_outer;
            vio_2d_apply_transform(&ctx->state_2d, &ix1, &iy1);
            vio_2d_apply_transform(&ctx->state_2d, &ox1, &oy1);
            vio_2d_apply_transform(&ctx->state_2d, &ix2, &iy2);
            vio_2d_apply_transform(&ctx->state_2d, &ox2, &oy2);
            verts[vi++] = (vio_2d_vertex){ox1, oy1, 0, 0, cr, cg, cb, ca};
            verts[vi++] = (vio_2d_vertex){ix1, iy1, 0, 0, cr, cg, cb, ca};
            verts[vi++] = (vio_2d_vertex){ix2, iy2, 0, 0, cr, cg, cb, ca};
            verts[vi++] = (vio_2d_vertex){ox1, oy1, 0, 0, cr, cg, cb, ca};
            verts[vi++] = (vio_2d_vertex){ix2, iy2, 0, 0, cr, cg, cb, ca};
            verts[vi++] = (vio_2d_vertex){ox2, oy2, 0, 0, cr, cg, cb, ca};
        }
        int start = vio_2d_push_vertices(&ctx->state_2d, verts, vi);
        if (start >= 0) vio_2d_push_item(&ctx->state_2d, VIO_2D_CIRCLE_OUTLINE, z, 0, NULL, start, vi);
        efree(verts);
    } else {
        /* Triangle fan as individual triangles */
        int tri_count = segments;
        vio_2d_vertex *verts = emalloc(sizeof(vio_2d_vertex) * tri_count * 3);
        float tcx = fcx, tcy = fcy;
        vio_2d_apply_transform(&ctx->state_2d, &tcx, &tcy);
        for (int i = 0; i < tri_count; i++) {
            float a1 = (float)i / (float)segments * 2.0f * 3.14159265f;
            float a2 = (float)(i + 1) / (float)segments * 2.0f * 3.14159265f;
            float p1x = fcx + cosf(a1) * fr, p1y = fcy + sinf(a1) * fr;
            float p2x = fcx + cosf(a2) * fr, p2y = fcy + sinf(a2) * fr;
            vio_2d_apply_transform(&ctx->state_2d, &p1x, &p1y);
            vio_2d_apply_transform(&ctx->state_2d, &p2x, &p2y);
            verts[i * 3 + 0] = (vio_2d_vertex){tcx, tcy, 0, 0, cr, cg, cb, ca};
            verts[i * 3 + 1] = (vio_2d_vertex){p1x, p1y, 0, 0, cr, cg, cb, ca};
            verts[i * 3 + 2] = (vio_2d_vertex){p2x, p2y, 0, 0, cr, cg, cb, ca};
        }
        int start = vio_2d_push_vertices(&ctx->state_2d, verts, tri_count * 3);
        if (start >= 0) vio_2d_push_item(&ctx->state_2d, VIO_2D_CIRCLE, z, 0, NULL, start, tri_count * 3);
        efree(verts);
    }
}

ZEND_FUNCTION(vio_line)
{
    zval *ctx_zval;
    double x1, y1, x2, y2;
    HashTable *opts_ht = NULL;

    ZEND_PARSE_PARAMETERS_START(5, 6)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_DOUBLE(x1)
        Z_PARAM_DOUBLE(y1)
        Z_PARAM_DOUBLE(x2)
        Z_PARAM_DOUBLE(y2)
        Z_PARAM_OPTIONAL
        Z_PARAM_ARRAY_HT(opts_ht)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    if (!ctx->initialized || !ctx->in_frame) {
        php_error_docref(NULL, E_WARNING, "Must call vio_line between vio_begin and vio_end");
        return;
    }

    float cr = 1.0f, cg = 1.0f, cb = 1.0f, ca = 1.0f;
    float z = 0.0f;
    float line_width = 1.0f;

    if (opts_ht) {
        zval *val;
        if ((val = zend_hash_str_find(opts_ht, "color", sizeof("color") - 1)) != NULL) {
            vio_argb_unpack((uint32_t)zval_get_long(val), &cr, &cg, &cb, &ca);
        }
        if ((val = zend_hash_str_find(opts_ht, "z", sizeof("z") - 1)) != NULL) {
            z = (float)zval_get_double(val);
        }
        if ((val = zend_hash_str_find(opts_ht, "width", sizeof("width") - 1)) != NULL) {
            line_width = (float)zval_get_double(val);
        }
    }

    float lx1 = (float)x1, ly1 = (float)y1, lx2 = (float)x2, ly2 = (float)y2;

    /* Generate a quad with perpendicular width (GL_LINES is 1px max on macOS Core Profile) */
    float dx = lx2 - lx1, dy = ly2 - ly1;
    float len = sqrtf(dx * dx + dy * dy);
    if (len < 0.001f) return;
    float nx = (-dy / len) * line_width * 0.5f;
    float ny = ( dx / len) * line_width * 0.5f;

    float p0x = lx1 + nx, p0y = ly1 + ny;
    float p1x = lx1 - nx, p1y = ly1 - ny;
    float p2x = lx2 - nx, p2y = ly2 - ny;
    float p3x = lx2 + nx, p3y = ly2 + ny;
    vio_2d_apply_transform(&ctx->state_2d, &p0x, &p0y);
    vio_2d_apply_transform(&ctx->state_2d, &p1x, &p1y);
    vio_2d_apply_transform(&ctx->state_2d, &p2x, &p2y);
    vio_2d_apply_transform(&ctx->state_2d, &p3x, &p3y);

    vio_2d_vertex verts[6] = {
        {p0x, p0y, 0, 0, cr, cg, cb, ca},
        {p1x, p1y, 0, 0, cr, cg, cb, ca},
        {p2x, p2y, 0, 0, cr, cg, cb, ca},
        {p0x, p0y, 0, 0, cr, cg, cb, ca},
        {p2x, p2y, 0, 0, cr, cg, cb, ca},
        {p3x, p3y, 0, 0, cr, cg, cb, ca},
    };
    int start = vio_2d_push_vertices(&ctx->state_2d, verts, 6);
    if (start >= 0) vio_2d_push_item(&ctx->state_2d, VIO_2D_LINE, z, 0, NULL, start, 6);
}

ZEND_FUNCTION(vio_sprite)
{
    zval *ctx_zval;
    zval *tex_zval;
    HashTable *opts_ht = NULL;

    ZEND_PARSE_PARAMETERS_START(2, 3)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_OBJECT_OF_CLASS(tex_zval, vio_texture_ce)
        Z_PARAM_OPTIONAL
        Z_PARAM_ARRAY_HT(opts_ht)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    if (!ctx->initialized || !ctx->in_frame) {
        php_error_docref(NULL, E_WARNING, "Must call vio_sprite between vio_begin and vio_end");
        return;
    }

    vio_texture_object *tex = Z_VIO_TEXTURE_P(tex_zval);
    if (!tex->valid) return;

    float x = 0, y = 0, w = (float)tex->width, h = (float)tex->height;
    float sx = 1.0f, sy = 1.0f;
    float cr = 1.0f, cg = 1.0f, cb = 1.0f, ca = 1.0f;
    float z = 0.0f;

    /* Source region (default: full texture) */
    float src_x = 0, src_y = 0;
    float src_w = (float)tex->width, src_h = (float)tex->height;
    int has_src = 0;

    if (opts_ht) {
        zval *val;
        if ((val = zend_hash_str_find(opts_ht, "x", sizeof("x") - 1)) != NULL) x = (float)zval_get_double(val);
        if ((val = zend_hash_str_find(opts_ht, "y", sizeof("y") - 1)) != NULL) y = (float)zval_get_double(val);
        if ((val = zend_hash_str_find(opts_ht, "width", sizeof("width") - 1)) != NULL) w = (float)zval_get_double(val);
        if ((val = zend_hash_str_find(opts_ht, "height", sizeof("height") - 1)) != NULL) h = (float)zval_get_double(val);
        if ((val = zend_hash_str_find(opts_ht, "scale_x", sizeof("scale_x") - 1)) != NULL) sx = (float)zval_get_double(val);
        if ((val = zend_hash_str_find(opts_ht, "scale_y", sizeof("scale_y") - 1)) != NULL) sy = (float)zval_get_double(val);
        if ((val = zend_hash_str_find(opts_ht, "color", sizeof("color") - 1)) != NULL) {
            vio_argb_unpack((uint32_t)zval_get_long(val), &cr, &cg, &cb, &ca);
        }
        if ((val = zend_hash_str_find(opts_ht, "z", sizeof("z") - 1)) != NULL) z = (float)zval_get_double(val);

        /* Source region options */
        if ((val = zend_hash_str_find(opts_ht, "src_x", sizeof("src_x") - 1)) != NULL) {
            src_x = (float)zval_get_double(val); has_src = 1;
        }
        if ((val = zend_hash_str_find(opts_ht, "src_y", sizeof("src_y") - 1)) != NULL) {
            src_y = (float)zval_get_double(val); has_src = 1;
        }
        if ((val = zend_hash_str_find(opts_ht, "src_w", sizeof("src_w") - 1)) != NULL) {
            src_w = (float)zval_get_double(val); has_src = 1;
        }
        if ((val = zend_hash_str_find(opts_ht, "src_h", sizeof("src_h") - 1)) != NULL) {
            src_h = (float)zval_get_double(val); has_src = 1;
        }
    }

    /* Compute UV coordinates from source region */
    float u0 = 0.0f, v0 = 0.0f, u1 = 1.0f, v1 = 1.0f;
    if (has_src && tex->width > 0 && tex->height > 0) {
        float inv_tw = 1.0f / (float)tex->width;
        float inv_th = 1.0f / (float)tex->height;
        u0 = src_x * inv_tw;
        v0 = src_y * inv_th;
        u1 = (src_x + src_w) * inv_tw;
        v1 = (src_y + src_h) * inv_th;
    }

    float dw = w * sx, dh = h * sy;

    /* Apply transform to sprite corners */
    float p0x = x, p0y = y;
    float p1x = x + dw, p1y = y;
    float p2x = x + dw, p2y = y + dh;
    float p3x = x, p3y = y + dh;
    vio_2d_apply_transform(&ctx->state_2d, &p0x, &p0y);
    vio_2d_apply_transform(&ctx->state_2d, &p1x, &p1y);
    vio_2d_apply_transform(&ctx->state_2d, &p2x, &p2y);
    vio_2d_apply_transform(&ctx->state_2d, &p3x, &p3y);

    vio_2d_vertex verts[6] = {
        {p0x, p0y, u0, v0, cr, cg, cb, ca},
        {p1x, p1y, u1, v0, cr, cg, cb, ca},
        {p2x, p2y, u1, v1, cr, cg, cb, ca},
        {p0x, p0y, u0, v0, cr, cg, cb, ca},
        {p2x, p2y, u1, v1, cr, cg, cb, ca},
        {p3x, p3y, u0, v1, cr, cg, cb, ca},
    };
    int start = vio_2d_push_vertices(&ctx->state_2d, verts, 6);
    if (start >= 0) {
        GC_ADDREF(&tex->std);   /* the batch keeps the texture alive until vio_draw_2d / next frame */
        vio_2d_push_item_owned(&ctx->state_2d, VIO_2D_SPRITE, z, tex->texture_id, tex->backend_texture, start, 6, &tex->std);
    }
}

/* Upload a freshly-packed R8 atlas bitmap into the font's GPU resource.
 *
 * MUST run on the render thread — every branch here issues GPU work (texture
 * creation / atlas upload) against the currently-current GL / Metal / D3D /
 * Vulkan context. Shared by the synchronous vio_font() path and the async
 * completion path (vio_font_load_poll), so the backend-specific atlas handling
 * stays in exactly one place.
 *
 * `backend` is passed explicitly (rather than read from a context) so the async
 * path can use the backend captured at submit time. atlas_bitmap is the R8
 * coverage atlas; it is not freed here (caller owns it). */
void vio_font_upload_atlas_to_gpu(vio_font_object *font,
                                  const vio_backend *backend,
                                  unsigned char *atlas_bitmap)
{
    if (backend && backend->upload_font_atlas) {
        if (backend->upload_font_atlas(font, font->atlas_w, font->atlas_h, atlas_bitmap, 1) != 0) {
            /* Without a texture the glyph quads would draw as solid blocks: say why. */
            php_error_docref(NULL, E_WARNING, "vio_font: the glyph atlas (%d x %d) could not be uploaded on backend '%s'",
                             font->atlas_w, font->atlas_h, backend->name);
        }
    }

#ifdef HAVE_D3D11
    if (backend && strcmp(backend->name, "d3d11") == 0 && vio_d3d11.initialized) {
        /* Upload the R8 coverage atlas directly as a single-channel texture —
         * no white-RGB/coverage-alpha RGBA8 expansion. ps_text samples .r as
         * the glyph alpha, so the upload is 1/4 the size and skips the per-texel
         * conversion loop. */
        vio_texture_desc desc = {0};
        desc.width  = font->atlas_w;
        desc.height = font->atlas_h;
        desc.data   = atlas_bitmap;
        desc.filter = VIO_FILTER_LINEAR;
        desc.wrap   = VIO_WRAP_CLAMP;
        desc.mipmaps = 0;
        desc.single_channel = 1;
        font->atlas_backend_texture = backend->create_texture(&desc);
    }
#endif

#ifdef HAVE_D3D12
    if (backend && strcmp(backend->name, "d3d12") == 0 && vio_d3d12.initialized) {
        /* R8 coverage atlas uploaded directly; the SRV swizzles it to
         * (1,1,1,R) so the shared sprite pipeline renders glyphs unchanged. */
        vio_texture_desc desc = {0};
        desc.width  = font->atlas_w;
        desc.height = font->atlas_h;
        desc.data   = atlas_bitmap;
        desc.filter = VIO_FILTER_LINEAR;
        desc.wrap   = VIO_WRAP_CLAMP;
        desc.mipmaps = 0;
        desc.single_channel = 1;
        font->atlas_backend_texture = backend->create_texture(&desc);
    }
#endif

#ifdef HAVE_VULKAN
    if (backend && strcmp(backend->name, "vulkan") == 0 && vio_vk.initialized) {
        /* Upload the R8 coverage atlas directly; the image view swizzles it to
         * (1,1,1,R) (white RGB, coverage in alpha) so the single sprites
         * pipeline serves both PNG sprites and glyphs — no RGBA8 expansion. */
        vio_texture_desc desc = {0};
        desc.width  = font->atlas_w;
        desc.height = font->atlas_h;
        desc.data   = atlas_bitmap;
        desc.filter = VIO_FILTER_LINEAR;
        desc.wrap   = VIO_WRAP_CLAMP;
        desc.mipmaps = 0;
        desc.single_channel = 1;
        font->atlas_backend_texture = backend->create_texture(&desc);
    }
#endif
}

ZEND_FUNCTION(vio_font)
{
    zval *ctx_zval;
    char *path;
    size_t path_len;
    double size = 24.0;
    double scale = 1.0;
    HashTable *opts_ht = NULL;

    ZEND_PARSE_PARAMETERS_START(2, 5)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_STRING(path, path_len)
        Z_PARAM_OPTIONAL
        Z_PARAM_DOUBLE(size)
        Z_PARAM_DOUBLE(scale)
        Z_PARAM_ARRAY_HT_OR_NULL(opts_ht)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    if (!ctx->initialized) {
        php_error_docref(NULL, E_WARNING, "Context is not initialized");
        RETURN_FALSE;
    }

    /* devicePixelRatio: the atlas is rasterized at size*scale physical pixels
     * but every glyph metric is reported back divided by render_scale, so the
     * caller still positions text in logical (size) units while the texture
     * carries enough detail to stay crisp when a transform magnifies it. */
    if (scale < 1.0) scale = 1.0;

    /* Read TTF file */
    php_stream *stream = php_stream_open_wrapper(path, "rb", REPORT_ERRORS, NULL);
    if (!stream) {
        php_error_docref(NULL, E_WARNING, "Failed to open font file: %s", path);
        RETURN_FALSE;
    }

    zend_string *contents = php_stream_copy_to_mem(stream, PHP_STREAM_COPY_ALL, 0);
    php_stream_close(stream);

    if (!contents) {
        php_error_docref(NULL, E_WARNING, "Failed to read font file: %s", path);
        RETURN_FALSE;
    }

    if (!vio_font_data_is_font((const unsigned char *)ZSTR_VAL(contents))) {
        zend_string_release(contents);
        php_error_docref(NULL, E_WARNING, "Not a TrueType/OpenType font file: %s", path);
        RETURN_FALSE;
    }

    /* Create VioFont object */
    zval font_zval;
    object_init_ex(&font_zval, vio_font_ce);
    vio_font_object *font = Z_VIO_FONT_P(&font_zval);

    font->render_scale = (float)scale;
    font->font_size = (float)(size * scale);
    font->backend   = ctx->backend;
    if (opts_ht) {
        /* 'sdf' => true | spread in atlas px: a signed-distance-field atlas (glyph
         * edges stay sharp when a transform magnifies the text). Needs the shaping
         * atlas; without HarfBuzz the font stays a coverage atlas. */
        zval *val = zend_hash_str_find(opts_ht, "sdf", sizeof("sdf") - 1);
        if (val && zend_is_true(val)) {
            int spread = (Z_TYPE_P(val) == IS_LONG || Z_TYPE_P(val) == IS_DOUBLE) ? (int)zval_get_long(val) : 0;
            if (spread <= 0) spread = (int)(font->font_size * 0.125f + 0.5f);
            if (spread < 2) spread = 2;
            if (spread > 32) spread = 32;
            font->sdf_spread = spread;
        }
        /* 'em_size' => true: $size is the em size for the glyphs too, matching
         * the advances HarfBuzz lays out. Default off (pixel-height raster). */
        val = zend_hash_str_find(opts_ht, "em_size", sizeof("em_size") - 1);
        font->em_size = val && zend_is_true(val);
    }
    font->ttf_len = ZSTR_LEN(contents);
    font->ttf_data = emalloc(font->ttf_len);
    memcpy(font->ttf_data, ZSTR_VAL(contents), font->ttf_len);
    zend_string_release(contents);

    int shaping_active = 0;
#ifndef HAVE_HARFBUZZ
    font->sdf_spread = 0;
#endif
#ifdef HAVE_HARFBUZZ
    /* Preferred path: build the glyph-index atlas + HarfBuzz font. This packs
     * every glyph (by index) and uploads once, so the atlas handle is stable
     * for the font's life. On success the legacy codepoint pack is skipped;
     * all text then flows through the shaping pipeline (vio_text_shape.c). */
    shaping_active = vio_text_shape_init_font(font);
#endif

    if (!shaping_active) {
        font->sdf_spread = 0;   /* the legacy pack is coverage only */
        font->em_size = 0;      /* and consistent in itself: advances and glyphs per pixel height */
        /* Legacy path: multi-range atlas packing (Latin, Cyrillic, Greek, CJK,
         * Hangul, ...), dynamically sized to this font's glyph set. */
        unsigned char *atlas_bitmap = NULL;
        int atlas_side = 0;
        vio_font_packed_glyph *glyphs = NULL;
        int glyph_count = 0;
        vio_font_pack_atlas_dynamic(font->ttf_data, font->font_size,
                                    &atlas_bitmap, &atlas_side, &glyphs, &glyph_count);
        if (atlas_bitmap) {
            font->atlas_w = font->atlas_h = atlas_side;
            if (glyphs) {
                vio_font_finalize_glyphs(font, glyphs, glyph_count);
                free(glyphs);
            }
            vio_font_upload_atlas_to_gpu(font, ctx->backend, atlas_bitmap);
            free(atlas_bitmap);
        }
    }

    font->valid = 1;
    RETURN_COPY_VALUE(&font_zval);
}

/**
 * Decode one UTF-8 codepoint from `text` starting at position `*i`.
 * Advances `*i` past the decoded sequence. Returns the codepoint,
 * or 0 on invalid/incomplete sequences.
 */
static inline uint32_t vio_utf8_decode(const char *text, size_t text_len, size_t *i)
{
    unsigned char c = (unsigned char)text[*i];
    uint32_t cp = 0;
    int extra = 0;

    if (c < 0x80) {
        cp = c;
    } else if ((c & 0xE0) == 0xC0) {
        cp = c & 0x1F;
        extra = 1;
    } else if ((c & 0xF0) == 0xE0) {
        cp = c & 0x0F;
        extra = 2;
    } else if ((c & 0xF8) == 0xF0) {
        cp = c & 0x07;
        extra = 3;
    } else {
        /* Invalid lead byte — skip */
        return 0;
    }

    for (int j = 0; j < extra; j++) {
        if (*i + 1 + j >= text_len) return 0;
        unsigned char cont = (unsigned char)text[*i + 1 + j];
        if ((cont & 0xC0) != 0x80) return 0;
        cp = (cp << 6) | (cont & 0x3F);
    }
    *i += extra; /* caller already increments by 1 */
    return cp;
}

ZEND_FUNCTION(vio_text)
{
    zval *ctx_zval;
    zval *font_zval;
    char *text;
    size_t text_len;
    double x, y;
    HashTable *opts_ht = NULL;

    ZEND_PARSE_PARAMETERS_START(5, 6)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_OBJECT_OF_CLASS(font_zval, vio_font_ce)
        Z_PARAM_STRING(text, text_len)
        Z_PARAM_DOUBLE(x)
        Z_PARAM_DOUBLE(y)
        Z_PARAM_OPTIONAL
        Z_PARAM_ARRAY_HT(opts_ht)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    if (!ctx->initialized || !ctx->in_frame) {
        php_error_docref(NULL, E_WARNING, "Must call vio_text between vio_begin and vio_end");
        return;
    }

    vio_font_object *font = Z_VIO_FONT_P(font_zval);
    if (!font->valid) return;

    float cr = 1.0f, cg = 1.0f, cb = 1.0f, ca = 1.0f;
    float z = 0.0f;
    float max_width = 0.0f, line_height = 0.0f;
    int vertical = 0;

    if (opts_ht) {
        zval *val;
        if ((val = zend_hash_str_find(opts_ht, "color", sizeof("color") - 1)) != NULL) {
            vio_argb_unpack((uint32_t)zval_get_long(val), &cr, &cg, &cb, &ca);
        }
        if ((val = zend_hash_str_find(opts_ht, "z", sizeof("z") - 1)) != NULL) {
            z = (float)zval_get_double(val);
        }
        /* Wrapping: max_width (logical px, > 0 enables soft word wrap) and an
         * optional line_height override (logical px). '\n' always hard-breaks. */
        if ((val = zend_hash_str_find(opts_ht, "max_width", sizeof("max_width") - 1)) != NULL) {
            max_width = (float)zval_get_double(val);
        }
        if ((val = zend_hash_str_find(opts_ht, "line_height", sizeof("line_height") - 1)) != NULL) {
            line_height = (float)zval_get_double(val);
        }
        /* Top-to-bottom columns (A34): (x, y) = top-right corner, '\n' starts
         * the next column to the left, line_height = column pitch. */
        if ((val = zend_hash_str_find(opts_ht, "vertical", sizeof("vertical") - 1)) != NULL) {
            vertical = zend_is_true(val);
        }
    }

#ifdef HAVE_HARFBUZZ
    if (vio_text_shape_available(font)) {
        vio_text_shape_draw(ctx, font, text, text_len,
                            (float)x, (float)y, z, cr, cg, cb, ca,
                            max_width, line_height, vertical);
        return;
    }
#endif
    if (vertical) {
        php_error_docref(NULL, E_WARNING, "vio_text: 'vertical' needs text shaping (HarfBuzz, VIO_HAS_SHAPING)");
        return;
    }

    float fx = (float)x, fy = (float)y;
    float inv_w = 1.0f / (float)font->atlas_w;
    float inv_h = 1.0f / (float)font->atlas_h;
    /* devicePixelRatio: glyph metrics live in atlas (physical) pixels; divide
     * them by render_scale so the quad occupies its logical size while sampling
     * the higher-resolution atlas. inv_rs == 1.0 for the default scale=1 path. */
    float inv_rs = (font->render_scale > 0.0f) ? (1.0f / font->render_scale) : 1.0f;

    /* Generate quads for each character (UTF-8 aware, hashmap lookup) */
    for (size_t i = 0; i < text_len; i++) {
        uint32_t cp = vio_utf8_decode(text, text_len, &i);
        zval *entry = zend_hash_index_find(&font->glyph_map, (zend_long)cp);
        if (!entry) continue;
        vio_stbtt_packedchar *b = (vio_stbtt_packedchar *)Z_STRVAL_P(entry);

        float px = fx + b->xoff * inv_rs;
        float py = fy + b->yoff * inv_rs;
        float pw = (float)(b->x1 - b->x0) * inv_rs;
        float ph = (float)(b->y1 - b->y0) * inv_rs;

        float u0 = b->x0 * inv_w;
        float v0 = b->y0 * inv_h;
        float u1 = b->x1 * inv_w;
        float v1 = b->y1 * inv_h;

        /* Apply transform to glyph corners */
        float g0x = px, g0y = py;
        float g1x = px + pw, g1y = py;
        float g2x = px + pw, g2y = py + ph;
        float g3x = px, g3y = py + ph;
        vio_2d_apply_transform(&ctx->state_2d, &g0x, &g0y);
        vio_2d_apply_transform(&ctx->state_2d, &g1x, &g1y);
        vio_2d_apply_transform(&ctx->state_2d, &g2x, &g2y);
        vio_2d_apply_transform(&ctx->state_2d, &g3x, &g3y);

        vio_2d_vertex verts[6] = {
            {g0x, g0y, u0, v0, cr, cg, cb, ca},
            {g1x, g1y, u1, v0, cr, cg, cb, ca},
            {g2x, g2y, u1, v1, cr, cg, cb, ca},
            {g0x, g0y, u0, v0, cr, cg, cb, ca},
            {g2x, g2y, u1, v1, cr, cg, cb, ca},
            {g3x, g3y, u0, v1, cr, cg, cb, ca},
        };
        int start = vio_2d_push_vertices(&ctx->state_2d, verts, 6);
        if (start >= 0) {
            GC_ADDREF(&font->std);   /* the batch keeps the font (atlas) alive until it is drawn */
            vio_2d_push_item_owned(&ctx->state_2d, VIO_2D_TEXT, z, font->atlas_texture, font->atlas_backend_texture, start, 6, &font->std);
        }

        fx += b->xadvance * inv_rs;
    }
}

ZEND_FUNCTION(vio_draw_2d)
{
    zval *ctx_zval;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);

    if (!ctx->initialized || !ctx->in_frame) {
        php_error_docref(NULL, E_WARNING, "Must call vio_draw_2d between vio_begin and vio_end");
        return;
    }

    vio_2d_flush(&ctx->state_2d);
}

/* ── Rounded rect ────────────────────────────────────────────────── */

ZEND_FUNCTION(vio_rounded_rect)
{
    zval *ctx_zval;
    double x, y, w, h, radius;
    HashTable *opts_ht = NULL;

    ZEND_PARSE_PARAMETERS_START(6, 7)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_DOUBLE(x)
        Z_PARAM_DOUBLE(y)
        Z_PARAM_DOUBLE(w)
        Z_PARAM_DOUBLE(h)
        Z_PARAM_DOUBLE(radius)
        Z_PARAM_OPTIONAL
        Z_PARAM_ARRAY_HT(opts_ht)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    if (!ctx->initialized || !ctx->in_frame) {
        php_error_docref(NULL, E_WARNING, "Must call vio_rounded_rect between vio_begin and vio_end");
        return;
    }

    float cr = 1.0f, cg = 1.0f, cb = 1.0f, ca = 1.0f;
    float z = 0.0f;
    int outline = 0;
    float line_width = 2.0f;

    if (opts_ht) {
        zval *val;
        if ((val = zend_hash_str_find(opts_ht, "fill", sizeof("fill") - 1)) != NULL)
            vio_argb_unpack((uint32_t)zval_get_long(val), &cr, &cg, &cb, &ca);
        if ((val = zend_hash_str_find(opts_ht, "color", sizeof("color") - 1)) != NULL)
            vio_argb_unpack((uint32_t)zval_get_long(val), &cr, &cg, &cb, &ca);
        if ((val = zend_hash_str_find(opts_ht, "z", sizeof("z") - 1)) != NULL)
            z = (float)zval_get_double(val);
        if ((val = zend_hash_str_find(opts_ht, "outline", sizeof("outline") - 1)) != NULL)
            outline = zend_is_true(val);
        if ((val = zend_hash_str_find(opts_ht, "line_width", sizeof("line_width") - 1)) != NULL)
            line_width = (float)zval_get_double(val);
    }

    float fx = (float)x, fy = (float)y, fw = (float)w, fh = (float)h;
    float fr = (float)radius;

    /* Clamp radius to half the smaller dimension */
    float max_r = fminf(fw, fh) * 0.5f;
    if (fr > max_r) fr = max_r;
    if (fr < 0) fr = 0;

    int segs = VIO_2D_CORNER_SEGS;

    if (outline) {
        /* Outline: quad ring along the rounded rect path (GL_LINE_LOOP is 1px max on macOS) */
        float lw = line_width;
        float half = lw * 0.5f;
        /* The ring is lw wide, centred on the path. Below a radius of lw/2 the inner
         * corners are square and inset by lw/2 (at most half the shorter side), so
         * the straight edges keep their full width (#167). Radius 0 is a rectangle:
         * square outer corners as well. */
        float corner_in = fmaxf(fr, fminf(half, max_r));
        float r_inner = fmaxf(fr - half, 0.0f);
        float r_outer = fr > 0.0f ? fr + half : 0.0f;
        float miter = fr > 0.0f ? 0.0f : half;

        /* Build inner and outer perimeter points */
        int pts_per_corner = segs + 1;
        int total_pts = pts_per_corner * 4;
        float *inner = emalloc(sizeof(float) * total_pts * 2);
        float *outer = emalloc(sizeof(float) * total_pts * 2);
        int pi = 0;

        /* Per corner: the direction from the corner into the rect and the arc start. */
        float corner_dirs[4][3] = {
            { 1.0f,  1.0f, (float)M_PI},
            {-1.0f,  1.0f, (float)M_PI * 1.5f},
            {-1.0f, -1.0f, 0.0f},
            { 1.0f, -1.0f, (float)M_PI * 0.5f},
        };

        for (int c = 0; c < 4; c++) {
            float dx = corner_dirs[c][0], dy = corner_dirs[c][1], start_a = corner_dirs[c][2];
            float cx = dx > 0 ? fx : fx + fw, cy = dy > 0 ? fy : fy + fh;
            for (int s = 0; s <= segs; s++) {
                float angle = start_a + ((float)s / (float)segs) * ((float)M_PI * 0.5f);
                float cs = cosf(angle), sn = sinf(angle);
                float ipx = cx + dx * corner_in + cs * r_inner, ipy = cy + dy * corner_in + sn * r_inner;
                float opx = cx + dx * (fr - miter) + cs * r_outer, opy = cy + dy * (fr - miter) + sn * r_outer;
                vio_2d_apply_transform(&ctx->state_2d, &ipx, &ipy);
                vio_2d_apply_transform(&ctx->state_2d, &opx, &opy);
                inner[pi * 2] = ipx; inner[pi * 2 + 1] = ipy;
                outer[pi * 2] = opx; outer[pi * 2 + 1] = opy;
                pi++;
            }
        }

        /* Generate quad ring: each segment = 2 triangles = 6 verts */
        int vert_count = pi * 6;
        vio_2d_vertex *verts = emalloc(sizeof(vio_2d_vertex) * vert_count);
        int vi = 0;
        for (int i = 0; i < pi; i++) {
            int next = (i + 1) % pi;
            float ox1 = outer[i*2], oy1 = outer[i*2+1];
            float ix1 = inner[i*2], iy1 = inner[i*2+1];
            float ox2 = outer[next*2], oy2 = outer[next*2+1];
            float ix2 = inner[next*2], iy2 = inner[next*2+1];
            verts[vi++] = (vio_2d_vertex){ox1, oy1, 0, 0, cr, cg, cb, ca};
            verts[vi++] = (vio_2d_vertex){ix1, iy1, 0, 0, cr, cg, cb, ca};
            verts[vi++] = (vio_2d_vertex){ix2, iy2, 0, 0, cr, cg, cb, ca};
            verts[vi++] = (vio_2d_vertex){ox1, oy1, 0, 0, cr, cg, cb, ca};
            verts[vi++] = (vio_2d_vertex){ix2, iy2, 0, 0, cr, cg, cb, ca};
            verts[vi++] = (vio_2d_vertex){ox2, oy2, 0, 0, cr, cg, cb, ca};
        }

        int start = vio_2d_push_vertices(&ctx->state_2d, verts, vi);
        if (start >= 0) vio_2d_push_item(&ctx->state_2d, VIO_2D_ROUNDED_RECT_OUTLINE, z, 0, NULL, start, vi);
        efree(inner); efree(outer); efree(verts);
    } else {
        /* Filled: triangle fan from center */
        int perimeter_verts = (segs + 1) * 4;
        int tri_count = perimeter_verts;
        vio_2d_vertex *verts = emalloc(sizeof(vio_2d_vertex) * tri_count * 3);
        int vi = 0;

        /* Center of the rect */
        float cx_f = fx + fw * 0.5f, cy_f = fy + fh * 0.5f;
        float tcx = cx_f, tcy = cy_f;
        vio_2d_apply_transform(&ctx->state_2d, &tcx, &tcy);

        /* Build perimeter points */
        float *perim = emalloc(sizeof(float) * perimeter_verts * 2);
        int pi = 0;

        float corners[4][3] = {
            {fx + fr,      fy + fr,      (float)M_PI},
            {fx + fw - fr, fy + fr,      (float)M_PI * 1.5f},
            {fx + fw - fr, fy + fh - fr, 0.0f},
            {fx + fr,      fy + fh - fr, (float)M_PI * 0.5f},
        };

        for (int c = 0; c < 4; c++) {
            float ccx = corners[c][0], ccy = corners[c][1], start_a = corners[c][2];
            for (int s = 0; s <= segs; s++) {
                float angle = start_a + ((float)s / (float)segs) * ((float)M_PI * 0.5f);
                float px = ccx + cosf(angle) * fr;
                float py = ccy + sinf(angle) * fr;
                vio_2d_apply_transform(&ctx->state_2d, &px, &py);
                perim[pi * 2] = px;
                perim[pi * 2 + 1] = py;
                pi++;
            }
        }

        /* Generate triangles from center to each edge of the perimeter */
        for (int i = 0; i < pi; i++) {
            int next = (i + 1) % pi;
            verts[vi++] = (vio_2d_vertex){tcx, tcy, 0, 0, cr, cg, cb, ca};
            verts[vi++] = (vio_2d_vertex){perim[i * 2], perim[i * 2 + 1], 0, 0, cr, cg, cb, ca};
            verts[vi++] = (vio_2d_vertex){perim[next * 2], perim[next * 2 + 1], 0, 0, cr, cg, cb, ca};
        }

        int start = vio_2d_push_vertices(&ctx->state_2d, verts, vi);
        if (start >= 0) vio_2d_push_item(&ctx->state_2d, VIO_2D_ROUNDED_RECT, z, 0, NULL, start, vi);

        efree(perim);
        efree(verts);
    }
}

/* ── Text measurement ────────────────────────────────────────────── */

ZEND_FUNCTION(vio_text_measure)
{
    zval *font_zval;
    char *text;
    size_t text_len;
    HashTable *opts_ht = NULL;

    ZEND_PARSE_PARAMETERS_START(2, 3)
        Z_PARAM_OBJECT_OF_CLASS(font_zval, vio_font_ce)
        Z_PARAM_STRING(text, text_len)
        Z_PARAM_OPTIONAL
        Z_PARAM_ARRAY_HT(opts_ht)
    ZEND_PARSE_PARAMETERS_END();

    vio_font_object *font = Z_VIO_FONT_P(font_zval);
    if (!font->valid) {
        php_error_docref(NULL, E_WARNING, "Font is not valid");
        RETURN_FALSE;
    }

    float max_width = 0.0f, line_height = 0.0f;
    int vertical = 0;
    if (opts_ht) {
        zval *val;
        if ((val = zend_hash_str_find(opts_ht, "max_width", sizeof("max_width") - 1)) != NULL) {
            max_width = (float)zval_get_double(val);
        }
        if ((val = zend_hash_str_find(opts_ht, "line_height", sizeof("line_height") - 1)) != NULL) {
            line_height = (float)zval_get_double(val);
        }
        if ((val = zend_hash_str_find(opts_ht, "vertical", sizeof("vertical") - 1)) != NULL) {
            vertical = zend_is_true(val);
        }
    }

#ifdef HAVE_HARFBUZZ
    if (vio_text_shape_available(font)) {
        float w = 0.0f, h = 0.0f;
        int lines = 0;
        vio_text_shape_measure(font, text, text_len, max_width, line_height,
                               &w, &h, &lines, vertical);
        array_init(return_value);
        add_assoc_double(return_value, "width", (double)w);
        add_assoc_double(return_value, "height", (double)h);
        add_assoc_long(return_value, "lines", (zend_long)lines);
        return;
    }
#endif

    float width = 0.0f;
    float min_y = 0.0f, max_y = 0.0f;

    for (size_t i = 0; i < text_len; i++) {
        uint32_t cp = vio_utf8_decode(text, text_len, &i);
        zval *entry = zend_hash_index_find(&font->glyph_map, (zend_long)cp);
        if (!entry) continue;
        vio_stbtt_packedchar *b = (vio_stbtt_packedchar *)Z_STRVAL_P(entry);
        width += b->xadvance;

        float char_top = b->yoff;
        float char_bot = b->yoff + (float)(b->y1 - b->y0);
        if (char_top < min_y) min_y = char_top;
        if (char_bot > max_y) max_y = char_bot;
    }

    float height = max_y - min_y;
    if (height < 0) height = 0;

    /* devicePixelRatio: glyph advances/extents are in atlas (physical) pixels;
     * report logical units so layout code is unaffected by the atlas scale. */
    float inv_rs = (font->render_scale > 0.0f) ? (1.0f / font->render_scale) : 1.0f;
    width  *= inv_rs;
    height *= inv_rs;

    array_init(return_value);
    add_assoc_double(return_value, "width", (double)width);
    add_assoc_double(return_value, "height", (double)height);
}

/* True iff `font` carries a real glyph for the given Unicode codepoint.
 * Reliable coverage detection for fallback-chain routing: unlike advance width
 * (a font's .notdef box can measure non-zero), this reports actual glyph
 * presence, so callers never let a primary font claim an uncovered codepoint. */
/* vio_font_info(VioFont): ['glyphs', 'rasterized', 'atlas_size', 'lazy'] (A33). */
ZEND_FUNCTION(vio_font_info)
{
    zval *font_zval;
    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT_OF_CLASS(font_zval, vio_font_ce)
    ZEND_PARSE_PARAMETERS_END();
    vio_font_object *font = Z_VIO_FONT_P(font_zval);
    if (!font->valid) RETURN_FALSE;
    int glyphs = (int)zend_hash_num_elements(&font->glyph_map), rasterized = glyphs, side = font->atlas_w, lazy = 0;
#ifdef HAVE_HARFBUZZ
    if (vio_text_shape_available(font)) vio_text_shape_stats(font, &glyphs, &rasterized, &side, &lazy);
#endif
    array_init(return_value);
    add_assoc_long(return_value, "glyphs", glyphs);
    add_assoc_long(return_value, "rasterized", rasterized);
    add_assoc_long(return_value, "atlas_size", side);
    add_assoc_bool(return_value, "lazy", lazy);
    add_assoc_long(return_value, "sdf", font->sdf_spread);
    add_assoc_bool(return_value, "em_size", font->em_size);
}

ZEND_FUNCTION(vio_font_has_glyph)
{
    zval *font_zval;
    zend_long codepoint;

    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT_OF_CLASS(font_zval, vio_font_ce)
        Z_PARAM_LONG(codepoint)
    ZEND_PARSE_PARAMETERS_END();

    vio_font_object *font = Z_VIO_FONT_P(font_zval);
    if (!font->valid) {
        RETURN_FALSE;
    }

#ifdef HAVE_HARFBUZZ
    if (vio_text_shape_available(font)) {
        RETURN_BOOL(vio_text_shape_has_glyph(font, (uint32_t)codepoint));
    }
#endif

    /* Legacy stb path: glyph_map holds exactly the codepoints packed into the
     * atlas, so presence there is coverage. */
    RETURN_BOOL(zend_hash_index_find(&font->glyph_map, (zend_long)codepoint) != NULL);
}

/* ── Font faces: shaped text as CPU bitmaps ──────────────────────── */

ZEND_FUNCTION(vio_font_face)
{
    char *path;
    size_t path_len;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_STRING(path, path_len)
    ZEND_PARSE_PARAMETERS_END();

    php_stream *stream = php_stream_open_wrapper(path, "rb", REPORT_ERRORS, NULL);
    if (!stream) {
        php_error_docref(NULL, E_WARNING, "Failed to open font file: %s", path);
        RETURN_FALSE;
    }
    zend_string *contents = php_stream_copy_to_mem(stream, PHP_STREAM_COPY_ALL, 0);
    php_stream_close(stream);
    if (!contents) {
        php_error_docref(NULL, E_WARNING, "Failed to read font file: %s", path);
        RETURN_FALSE;
    }

    object_init_ex(return_value, vio_font_face_ce);
    int ok = vio_font_face_load(Z_VIO_FONT_FACE_P(return_value), ZSTR_VAL(contents), ZSTR_LEN(contents));
    zend_string_release(contents);
    if (!ok) {
        zval_ptr_dtor(return_value);
        php_error_docref(NULL, E_WARNING, "Not a usable TrueType/OpenType font: %s", path);
        RETURN_FALSE;
    }
}

ZEND_FUNCTION(vio_font_face_has_glyph)
{
    zval *face_zval;
    zend_long codepoint;

    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT_OF_CLASS(face_zval, vio_font_face_ce)
        Z_PARAM_LONG(codepoint)
    ZEND_PARSE_PARAMETERS_END();

    if (codepoint < 0 || codepoint > 0x10FFFF) {
        RETURN_FALSE;
    }
    RETURN_BOOL(vio_font_face_has_glyph(Z_VIO_FONT_FACE_P(face_zval), (uint32_t)codepoint));
}

ZEND_FUNCTION(vio_text_bitmap)
{
    zval *faces_zval;
    char *text;
    size_t text_len;
    double size;
    HashTable *opts_ht = NULL;

    ZEND_PARSE_PARAMETERS_START(3, 4)
        Z_PARAM_ZVAL(faces_zval)
        Z_PARAM_STRING(text, text_len)
        Z_PARAM_DOUBLE(size)
        Z_PARAM_OPTIONAL
        Z_PARAM_ARRAY_HT_OR_NULL(opts_ht)
    ZEND_PARSE_PARAMETERS_END();

    vio_font_face_object *stack_faces[16];
    vio_font_face_object **faces = stack_faces;
    int count = 0;

    if (Z_TYPE_P(faces_zval) == IS_OBJECT && instanceof_function(Z_OBJCE_P(faces_zval), vio_font_face_ce)) {
        faces[count++] = Z_VIO_FONT_FACE_P(faces_zval);
    } else if (Z_TYPE_P(faces_zval) == IS_ARRAY) {
        HashTable *ht = Z_ARRVAL_P(faces_zval);
        uint32_t n = zend_hash_num_elements(ht);
        if (n == 0) {
            zend_argument_value_error(1, "must contain at least one VioFontFace");
            RETURN_THROWS();
        }
        if (n > 16) {
            faces = (vio_font_face_object **)emalloc(sizeof(vio_font_face_object *) * n);
        }
        zval *entry;
        ZEND_HASH_FOREACH_VAL(ht, entry) {
            ZVAL_DEREF(entry);
            if (Z_TYPE_P(entry) != IS_OBJECT || !instanceof_function(Z_OBJCE_P(entry), vio_font_face_ce)) {
                if (faces != stack_faces) efree(faces);
                zend_argument_type_error(1, "must contain only VioFontFace objects");
                RETURN_THROWS();
            }
            faces[count++] = Z_VIO_FONT_FACE_P(entry);
        } ZEND_HASH_FOREACH_END();
    } else {
        zend_argument_type_error(1, "must be of type VioFontFace|array, %s given", zend_zval_type_name(faces_zval));
        RETURN_THROWS();
    }

    if (!(size > 0.0)) {
        if (faces != stack_faces) efree(faces);
        zend_argument_value_error(3, "must be greater than 0");
        RETURN_THROWS();
    }

    int want_data = 1;
    if (opts_ht) {
        zval *measure = zend_hash_str_find(opts_ht, "measure", sizeof("measure") - 1);
        if (measure && zend_is_true(measure)) want_data = 0;
    }

    vio_text_bitmap_result res;
    int ok = vio_font_face_render_text(faces, count, text, text_len, (float)size, want_data, &res);
    if (faces != stack_faces) efree(faces);
    if (!ok) {
        if (res.data) efree(res.data);
        RETURN_FALSE;
    }

    array_init(return_value);
    add_assoc_long(return_value, "width", (zend_long)res.width);
    add_assoc_long(return_value, "height", (zend_long)res.height);
    add_assoc_long(return_value, "origin_x", (zend_long)res.origin_x);
    add_assoc_long(return_value, "baseline", (zend_long)res.baseline);
    add_assoc_double(return_value, "advance", (double)res.advance);
    if (want_data) {
        if (res.data) {
            add_assoc_stringl(return_value, "data", (char *)res.data, (size_t)res.width * (size_t)res.height);
            efree(res.data);
        } else {
            add_assoc_stringl(return_value, "data", "", 0);
        }
    }
}

/* ── Transform stack ─────────────────────────────────────────────── */

ZEND_FUNCTION(vio_push_transform)
{
    zval *ctx_zval;
    double a, b, c, d, e, f;

    ZEND_PARSE_PARAMETERS_START(7, 7)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_DOUBLE(a)
        Z_PARAM_DOUBLE(b)
        Z_PARAM_DOUBLE(c)
        Z_PARAM_DOUBLE(d)
        Z_PARAM_DOUBLE(e)
        Z_PARAM_DOUBLE(f)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    if (!ctx->initialized) {
        php_error_docref(NULL, E_WARNING, "Context is not initialized");
        return;
    }

    vio_2d_push_transform(&ctx->state_2d, (float)a, (float)b, (float)c, (float)d, (float)e, (float)f);
}

ZEND_FUNCTION(vio_pop_transform)
{
    zval *ctx_zval;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    if (!ctx->initialized) {
        php_error_docref(NULL, E_WARNING, "Context is not initialized");
        return;
    }

    vio_2d_pop_transform(&ctx->state_2d);
}

/* ── Scissor stack ───────────────────────────────────────────────── */

ZEND_FUNCTION(vio_push_scissor)
{
    zval *ctx_zval;
    double x, y, w, h;

    ZEND_PARSE_PARAMETERS_START(5, 5)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_DOUBLE(x)
        Z_PARAM_DOUBLE(y)
        Z_PARAM_DOUBLE(w)
        Z_PARAM_DOUBLE(h)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    if (!ctx->initialized) {
        php_error_docref(NULL, E_WARNING, "Context is not initialized");
        return;
    }

    vio_2d_push_scissor(&ctx->state_2d, (float)x, (float)y, (float)w, (float)h);
}

ZEND_FUNCTION(vio_pop_scissor)
{
    zval *ctx_zval;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    if (!ctx->initialized) {
        php_error_docref(NULL, E_WARNING, "Context is not initialized");
        return;
    }

    vio_2d_pop_scissor(&ctx->state_2d);
}

/* SAMPLER-LIMITS-PLAN: the context's texture units, cheap (no backend query). */
ZEND_FUNCTION(vio_texture_units)
{
    zval *ctx_zval;
    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
    ZEND_PARSE_PARAMETERS_END();
    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    array_init(return_value);
    add_assoc_long(return_value, "units", ctx->texture_units);
    add_assoc_long(return_value, "textures", ctx->texture_limit);
    add_assoc_long(return_value, "sampler_states", ctx->sampler_limit);
}

ZEND_FUNCTION(vio_backend_name)
{
    zval *ctx_zval;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);

    if (ctx->backend && ctx->backend->name) {
        RETURN_STRING(ctx->backend->name);
    }

    RETURN_EMPTY_STRING();
}

ZEND_FUNCTION(vio_backend_count)
{
    ZEND_PARSE_PARAMETERS_NONE();
    RETURN_LONG(vio_backend_count());
}

/* The window system vio runs on (include/vio_platform.h): "glfw", a native
 * layer ("win32", "cocoa", "x11"), or "null" without one. */
ZEND_FUNCTION(vio_platform)
{
    ZEND_PARSE_PARAMETERS_NONE();
    RETURN_STRING(vio_plat()->name);
}

ZEND_FUNCTION(vio_backends)
{
    ZEND_PARSE_PARAMETERS_NONE();

    array_init(return_value);
    int count = vio_backend_count();
    for (int i = 0; i < count; i++) {
        const char *name = vio_get_backend_name(i);
        if (name) {
            add_next_index_string(return_value, name);
        }
    }
}

ZEND_FUNCTION(vio_thermal_state)
{
    ZEND_PARSE_PARAMETERS_NONE();
    RETURN_STRING(vio_get_thermal_state_str());
}

/* ── Audio functions ──────────────────────────────────────────────── */

static int vio_audio_apply_play_options(vio_sound_object *snd, HashTable *ht);

/* Builds a VioSound that decodes `data` (ownership moves to the sound). */
static void vio_audio_sound_from_bytes(zend_string *data, const char *label, zval *return_value)
{
    vio_audio_source *src = NULL;
    ma_result result = vio_audio_source_open_memory(ZSTR_VAL(data), ZSTR_LEN(data), ma_format_f32, &src);
    if (result != MA_SUCCESS) {
        php_error_docref(NULL, E_WARNING, "Failed to load audio file \"%s\" (error %d)", label, result);
        zend_string_release(data);
        RETURN_FALSE;
    }

    zval snd_zval;
    object_init_ex(&snd_zval, vio_sound_ce);
    vio_sound_object *snd = Z_VIO_SOUND_P(&snd_zval);
    snd->source = src;   /* freed by the object from here on */
    snd->data = data;

    result = ma_sound_init_from_data_source(&vio_audio.engine, vio_audio_source_ds(src), 0, NULL, &snd->sound);
    if (result != MA_SUCCESS) {
        php_error_docref(NULL, E_WARNING, "Failed to load audio file \"%s\" (error %d)", label, result);
        zval_ptr_dtor(&snd_zval);
        RETURN_FALSE;
    }
    snd->loaded = 1;
    RETURN_COPY_VALUE(&snd_zval);
}

ZEND_FUNCTION(vio_audio_load)
{
    char *path;
    size_t path_len;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_STRING(path, path_len)
    ZEND_PARSE_PARAMETERS_END();

    /* Lazy-init audio engine on first use */
    if (!vio_audio.initialized) {
        if (vio_audio_engine_init() != 0) {
            php_error_docref(NULL, E_WARNING, "Failed to initialize audio engine");
            RETURN_FALSE;
        }
    }

    /* Ogg (Vorbis/Opus) and stream-wrapper paths (phar://, ...) are decoded
     * from memory; miniaudio's file path keeps WAV/FLAC/MP3 on disk. */
    {
        zend_string *data = NULL;
        int wrapper = strstr(path, "://") != NULL;
        php_stream *st = php_stream_open_wrapper(path, "rb", 0, NULL);
        if (st) {
            unsigned char head[64];
            ssize_t n = php_stream_read(st, (char *)head, sizeof(head));
            vio_audio_format fmt = vio_audio_sniff(head, n > 0 ? (size_t)n : 0);
            if (wrapper || fmt == VIO_AUDIO_FMT_OPUS || fmt == VIO_AUDIO_FMT_VORBIS) {
                if (php_stream_seek(st, 0, SEEK_SET) == 0) {
                    data = php_stream_copy_to_mem(st, PHP_STREAM_COPY_ALL, 0);
                }
                if (!data) {
                    php_stream_close(st);
                    php_error_docref(NULL, E_WARNING, "Failed to load audio file \"%s\" (cannot read it)", path);
                    RETURN_FALSE;
                }
            }
            php_stream_close(st);
        }
        if (data) {
            vio_audio_sound_from_bytes(data, path, return_value);
            return;
        }
    }

    /* Create VioSound object */
    zval snd_zval;
    object_init_ex(&snd_zval, vio_sound_ce);
    vio_sound_object *snd = Z_VIO_SOUND_P(&snd_zval);

    ma_result result = ma_sound_init_from_file(&vio_audio.engine, path, 0, NULL, NULL, &snd->sound);
    if (result != MA_SUCCESS) {
        php_error_docref(NULL, E_WARNING, "Failed to load audio file \"%s\" (error %d)", path, result);
        zval_ptr_dtor(&snd_zval);
        RETURN_FALSE;
    }

    snd->loaded = 1;
    RETURN_COPY_VALUE(&snd_zval);
}

ZEND_FUNCTION(vio_audio_play)
{
    zval *snd_zval;
    HashTable *options_ht = NULL;

    ZEND_PARSE_PARAMETERS_START(1, 2)
        Z_PARAM_OBJECT_OF_CLASS(snd_zval, vio_sound_ce)
        Z_PARAM_OPTIONAL
        Z_PARAM_ARRAY_HT_OR_NULL(options_ht)
    ZEND_PARSE_PARAMETERS_END();

    vio_sound_object *snd = Z_VIO_SOUND_P(snd_zval);

    if (!snd->loaded) {
        php_error_docref(NULL, E_WARNING, "Sound is not loaded");
        return;
    }

    /* Parse options; the spatial ones are validated first so a rejected
     * call neither changes nor starts the sound. */
    if (options_ht) {
        zval *val;
        if (!vio_audio_apply_play_options(snd, options_ht)) RETURN_THROWS();
        if ((val = zend_hash_str_find(options_ht, "volume", sizeof("volume") - 1)) != NULL) {
            ma_sound_set_volume(&snd->sound, (float)zval_get_double(val));
        }
        if ((val = zend_hash_str_find(options_ht, "loop", sizeof("loop") - 1)) != NULL) {
            ma_sound_set_looping(&snd->sound, zend_is_true(val) ? MA_TRUE : MA_FALSE);
        }
        if ((val = zend_hash_str_find(options_ht, "pan", sizeof("pan") - 1)) != NULL) {
            ma_sound_set_pan(&snd->sound, (float)zval_get_double(val));
        }
        if ((val = zend_hash_str_find(options_ht, "pitch", sizeof("pitch") - 1)) != NULL) {
            ma_sound_set_pitch(&snd->sound, (float)zval_get_double(val));
        }
    }

    /* Rewind if already played */
    ma_sound_seek_to_pcm_frame(&snd->sound, 0);
    ma_sound_start(&snd->sound);
    snd->playing = 1;
}

ZEND_FUNCTION(vio_audio_stop)
{
    zval *snd_zval;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT_OF_CLASS(snd_zval, vio_sound_ce)
    ZEND_PARSE_PARAMETERS_END();

    vio_sound_object *snd = Z_VIO_SOUND_P(snd_zval);
    if (snd->loaded) {
        ma_sound_stop(&snd->sound);
        ma_sound_seek_to_pcm_frame(&snd->sound, 0);
        snd->playing = 0;
    }
}

ZEND_FUNCTION(vio_audio_pause)
{
    zval *snd_zval;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT_OF_CLASS(snd_zval, vio_sound_ce)
    ZEND_PARSE_PARAMETERS_END();

    vio_sound_object *snd = Z_VIO_SOUND_P(snd_zval);
    if (snd->loaded && snd->playing) {
        ma_sound_stop(&snd->sound);
        snd->playing = 0;
    }
}

ZEND_FUNCTION(vio_audio_resume)
{
    zval *snd_zval;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT_OF_CLASS(snd_zval, vio_sound_ce)
    ZEND_PARSE_PARAMETERS_END();

    vio_sound_object *snd = Z_VIO_SOUND_P(snd_zval);
    if (snd->loaded) {
        ma_sound_start(&snd->sound);
        snd->playing = 1;
    }
}

ZEND_FUNCTION(vio_audio_volume)
{
    zval *snd_zval;
    double volume;

    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT_OF_CLASS(snd_zval, vio_sound_ce)
        Z_PARAM_DOUBLE(volume)
    ZEND_PARSE_PARAMETERS_END();

    vio_sound_object *snd = Z_VIO_SOUND_P(snd_zval);
    if (snd->loaded) {
        ma_sound_set_volume(&snd->sound, (float)volume);
    }
}

ZEND_FUNCTION(vio_audio_playing)
{
    zval *snd_zval;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT_OF_CLASS(snd_zval, vio_sound_ce)
    ZEND_PARSE_PARAMETERS_END();

    vio_sound_object *snd = Z_VIO_SOUND_P(snd_zval);
    if (snd->loaded) {
        RETURN_BOOL(ma_sound_is_playing(&snd->sound));
    }
    RETURN_FALSE;
}

ZEND_FUNCTION(vio_audio_position)
{
    zval *snd_zval;
    double x, y, z;

    ZEND_PARSE_PARAMETERS_START(4, 4)
        Z_PARAM_OBJECT_OF_CLASS(snd_zval, vio_sound_ce)
        Z_PARAM_DOUBLE(x)
        Z_PARAM_DOUBLE(y)
        Z_PARAM_DOUBLE(z)
    ZEND_PARSE_PARAMETERS_END();

    vio_sound_object *snd = Z_VIO_SOUND_P(snd_zval);
    if (snd->loaded) {
        ma_sound_set_position(&snd->sound, (float)x, (float)y, (float)z);
    }
}

ZEND_FUNCTION(vio_audio_listener)
{
    double x, y, z, fx, fy, fz, ux = 0, uy = 0, uz = 0;
    bool ux_null = 1, uy_null = 1, uz_null = 1;

    ZEND_PARSE_PARAMETERS_START(6, 9)
        Z_PARAM_DOUBLE(x)
        Z_PARAM_DOUBLE(y)
        Z_PARAM_DOUBLE(z)
        Z_PARAM_DOUBLE(fx)
        Z_PARAM_DOUBLE(fy)
        Z_PARAM_DOUBLE(fz)
        Z_PARAM_OPTIONAL
        Z_PARAM_DOUBLE_OR_NULL(ux, ux_null)
        Z_PARAM_DOUBLE_OR_NULL(uy, uy_null)
        Z_PARAM_DOUBLE_OR_NULL(uz, uz_null)
    ZEND_PARSE_PARAMETERS_END();

    if (ux_null != uy_null || ux_null != uz_null) {
        zend_argument_value_error(7, "the up vector needs all three of $up_x, $up_y, $up_z (or none)");
        RETURN_THROWS();
    }
    if (!ux_null && ux == 0.0 && uy == 0.0 && uz == 0.0) {
        zend_argument_value_error(7, "the up vector must not be zero");
        RETURN_THROWS();
    }

    if (!vio_audio.initialized) {
        php_error_docref(NULL, E_WARNING, "Audio engine not initialized");
        return;
    }

    ma_engine_listener_set_position(&vio_audio.engine, 0, (float)x, (float)y, (float)z);
    ma_engine_listener_set_direction(&vio_audio.engine, 0, (float)fx, (float)fy, (float)fz);
    if (!ux_null) {
        ma_engine_listener_set_world_up(&vio_audio.engine, 0, (float)ux, (float)uy, (float)uz);
    }
}

/* ── Live sound parameters (spatial audio) ───────────────────────── */

#include <float.h>

static const char *const vio_audio_model_names[] = { "none", "inverse", "linear", "exponential" };

static int vio_audio_model_from_name(const char *name, size_t len, ma_attenuation_model *out)
{
    int i;
    for (i = 0; i < 4; i++) {
        if (strlen(vio_audio_model_names[i]) == len
            && zend_binary_strncasecmp(vio_audio_model_names[i], len, name, len, len) == 0) {
            *out = (ma_attenuation_model)i;
            return 1;
        }
    }
    return 0;
}

static const char *vio_audio_model_name(ma_attenuation_model m)
{
    return ((int)m >= 0 && (int)m < 4) ? vio_audio_model_names[(int)m] : "inverse";
}

/* Each check names the PHP argument (or option) it rejects and throws. */
static int vio_audio_check_positive(uint32_t arg, const char *what, double v)
{
    if (!(v > 0.0) || !zend_finite(v)) {
        zend_argument_value_error(arg, "%s%smust be a finite number greater than 0", what ? what : "", what ? " " : "");
        return 0;
    }
    return 1;
}

static int vio_audio_check_nonneg(uint32_t arg, const char *what, double v, int allow_inf)
{
    if (!(v >= 0.0) || (!allow_inf && !zend_finite(v))) {
        zend_argument_value_error(arg, "%s%smust be %s", what ? what : "", what ? " " : "",
                                  allow_inf ? "greater than or equal to 0" : "a finite number greater than or equal to 0");
        return 0;
    }
    return 1;
}

static void vio_audio_vec3_to_array(zval *out, ma_vec3f v)
{
    array_init_size(out, 3);
    add_next_index_double(out, v.x);
    add_next_index_double(out, v.y);
    add_next_index_double(out, v.z);
}

/* [x, y, z] (list or 'x'/'y'/'z' keys) from a play option. */
static int vio_audio_vec3_from_zval(uint32_t arg, const char *what, zval *zv, float out[3])
{
    static const char *const keys[3] = { "x", "y", "z" };
    int i;
    ZVAL_DEREF(zv);
    if (Z_TYPE_P(zv) != IS_ARRAY) {
        zend_argument_type_error(arg, "option \"%s\" must be of type array, %s given", what, zend_zval_value_name(zv));
        return 0;
    }
    for (i = 0; i < 3; i++) {
        zval *c = zend_hash_index_find_deref(Z_ARRVAL_P(zv), i);
        if (!c) c = zend_hash_str_find_deref(Z_ARRVAL_P(zv), keys[i], 1);
        if (!c) {
            zend_argument_value_error(arg, "option \"%s\" must be [x, y, z]", what);
            return 0;
        }
        out[i] = (float)zval_get_double(c);
    }
    return 1;
}

/* min/max distance and gain: NULL keeps the current value; the resulting
 * pairs must stay ordered. Validates before touching the sound. Shared by
 * vio_audio_attenuation and vio_audio_play. */
static int vio_audio_apply_attenuation(vio_sound_object *snd, const uint32_t arg[5], int has_model, ma_attenuation_model model,
                                       const double *min_d, const double *max_d, const double *rolloff,
                                       const double *min_g, const double *max_g)
{
    double nmin_d = min_d ? *min_d : ma_sound_get_min_distance(&snd->sound);
    double nmax_d = max_d ? *max_d : ma_sound_get_max_distance(&snd->sound);
    double nmin_g = min_g ? *min_g : ma_sound_get_min_gain(&snd->sound);
    double nmax_g = max_g ? *max_g : ma_sound_get_max_gain(&snd->sound);

    if (min_d && !vio_audio_check_nonneg(arg[0], arg[0] == arg[1] ? "min_distance" : NULL, *min_d, 0)) return 0;
    if (max_d && !vio_audio_check_nonneg(arg[1], arg[0] == arg[1] ? "max_distance" : NULL, *max_d, 1)) return 0;
    if (rolloff && !vio_audio_check_nonneg(arg[2], arg[0] == arg[1] ? "rolloff" : NULL, *rolloff, 0)) return 0;
    if (min_g && !vio_audio_check_nonneg(arg[3], arg[0] == arg[1] ? "min_gain" : NULL, *min_g, 0)) return 0;
    if (max_g && !vio_audio_check_nonneg(arg[4], arg[0] == arg[1] ? "max_gain" : NULL, *max_g, 1)) return 0;
    if ((min_d || max_d) && nmax_d < nmin_d) {
        zend_argument_value_error(max_d ? arg[1] : arg[0], "max_distance (%g) must not be less than min_distance (%g)", nmax_d, nmin_d);
        return 0;
    }
    if ((min_g || max_g) && nmax_g < nmin_g) {
        zend_argument_value_error(max_g ? arg[4] : arg[3], "max_gain (%g) must not be less than min_gain (%g)", nmax_g, nmin_g);
        return 0;
    }

    if (has_model) ma_sound_set_attenuation_model(&snd->sound, model);
    if (min_d) ma_sound_set_min_distance(&snd->sound, (float)*min_d);
    if (max_d) ma_sound_set_max_distance(&snd->sound, zend_finite(*max_d) ? (float)*max_d : FLT_MAX);
    if (rolloff) ma_sound_set_rolloff(&snd->sound, (float)*rolloff);
    if (min_g) ma_sound_set_min_gain(&snd->sound, (float)*min_g);
    if (max_g) ma_sound_set_max_gain(&snd->sound, zend_finite(*max_g) ? (float)*max_g : FLT_MAX);
    return 1;
}

/* The spatial options of vio_audio_play (argument 2). Validates everything
 * before touching the sound, so a rejected call changes nothing. */
static int vio_audio_apply_play_options(vio_sound_object *snd, HashTable *ht)
{
    zval *v;
    float pos[3], vel[3], dir[3];
    int has_pos = 0, has_vel = 0, has_dir = 0, has_model = 0, has_doppler = 0;
    int spatial = -1, relative = -1, i;
    ma_attenuation_model model = ma_attenuation_model_inverse;
    double doppler = 1.0, d[5] = { 0, 0, 0, 0, 0 };
    const double *dp[5] = { NULL, NULL, NULL, NULL, NULL };
    static const char *const dkeys[5] = { "min_distance", "max_distance", "rolloff", "min_gain", "max_gain" };

    if ((v = zend_hash_str_find_deref(ht, "spatial", sizeof("spatial") - 1)) != NULL) spatial = zend_is_true(v);
    if ((v = zend_hash_str_find_deref(ht, "relative", sizeof("relative") - 1)) != NULL) relative = zend_is_true(v);
    if ((v = zend_hash_str_find(ht, "position", sizeof("position") - 1)) != NULL) {
        if (!vio_audio_vec3_from_zval(2, "position", v, pos)) return 0;
        has_pos = 1;
    }
    if ((v = zend_hash_str_find(ht, "velocity", sizeof("velocity") - 1)) != NULL) {
        if (!vio_audio_vec3_from_zval(2, "velocity", v, vel)) return 0;
        has_vel = 1;
    }
    if ((v = zend_hash_str_find(ht, "direction", sizeof("direction") - 1)) != NULL) {
        if (!vio_audio_vec3_from_zval(2, "direction", v, dir)) return 0;
        has_dir = 1;
    }
    if ((v = zend_hash_str_find_deref(ht, "doppler", sizeof("doppler") - 1)) != NULL) {
        doppler = zval_get_double(v);
        if (!vio_audio_check_nonneg(2, "option \"doppler\"", doppler, 0)) return 0;
        has_doppler = 1;
    }
    if ((v = zend_hash_str_find_deref(ht, "attenuation", sizeof("attenuation") - 1)) != NULL) {
        if (Z_TYPE_P(v) != IS_STRING || !vio_audio_model_from_name(Z_STRVAL_P(v), Z_STRLEN_P(v), &model)) {
            zend_argument_value_error(2, "option \"attenuation\" must be one of \"none\", \"inverse\", \"linear\", \"exponential\"");
            return 0;
        }
        has_model = 1;
    }
    for (i = 0; i < 5; i++) {
        if ((v = zend_hash_str_find_deref(ht, dkeys[i], strlen(dkeys[i]))) != NULL) {
            d[i] = zval_get_double(v);
            dp[i] = &d[i];
        }
    }
    {
        static const uint32_t args[5] = { 2, 2, 2, 2, 2 };
        if (!vio_audio_apply_attenuation(snd, args, has_model, model, dp[0], dp[1], dp[2], dp[3], dp[4])) return 0;
    }

    if (spatial >= 0) ma_sound_set_spatialization_enabled(&snd->sound, spatial ? MA_TRUE : MA_FALSE);
    if (relative >= 0) ma_sound_set_positioning(&snd->sound, relative ? ma_positioning_relative : ma_positioning_absolute);
    if (has_pos) ma_sound_set_position(&snd->sound, pos[0], pos[1], pos[2]);
    if (has_vel) ma_sound_set_velocity(&snd->sound, vel[0], vel[1], vel[2]);
    if (has_dir) ma_sound_set_direction(&snd->sound, dir[0], dir[1], dir[2]);
    if (has_doppler) ma_sound_set_doppler_factor(&snd->sound, (float)doppler);
    return 1;
}

ZEND_FUNCTION(vio_audio_pitch)
{
    zval *snd_zval;
    double pitch;

    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT_OF_CLASS(snd_zval, vio_sound_ce)
        Z_PARAM_DOUBLE(pitch)
    ZEND_PARSE_PARAMETERS_END();

    if (!vio_audio_check_positive(2, NULL, pitch)) RETURN_THROWS();
    vio_sound_object *snd = Z_VIO_SOUND_P(snd_zval);
    if (snd->loaded) ma_sound_set_pitch(&snd->sound, (float)pitch);
}

ZEND_FUNCTION(vio_audio_pan)
{
    zval *snd_zval;
    double pan;

    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT_OF_CLASS(snd_zval, vio_sound_ce)
        Z_PARAM_DOUBLE(pan)
    ZEND_PARSE_PARAMETERS_END();

    if (zend_isnan(pan)) {
        zend_argument_value_error(2, "must not be NAN");
        RETURN_THROWS();
    }
    vio_sound_object *snd = Z_VIO_SOUND_P(snd_zval);
    if (snd->loaded) ma_sound_set_pan(&snd->sound, (float)(pan < -1.0 ? -1.0 : pan > 1.0 ? 1.0 : pan));
}

ZEND_FUNCTION(vio_audio_velocity)
{
    zval *snd_zval;
    double x, y, z;

    ZEND_PARSE_PARAMETERS_START(4, 4)
        Z_PARAM_OBJECT_OF_CLASS(snd_zval, vio_sound_ce)
        Z_PARAM_DOUBLE(x)
        Z_PARAM_DOUBLE(y)
        Z_PARAM_DOUBLE(z)
    ZEND_PARSE_PARAMETERS_END();

    vio_sound_object *snd = Z_VIO_SOUND_P(snd_zval);
    if (snd->loaded) ma_sound_set_velocity(&snd->sound, (float)x, (float)y, (float)z);
}

ZEND_FUNCTION(vio_audio_direction)
{
    zval *snd_zval;
    double x, y, z;

    ZEND_PARSE_PARAMETERS_START(4, 4)
        Z_PARAM_OBJECT_OF_CLASS(snd_zval, vio_sound_ce)
        Z_PARAM_DOUBLE(x)
        Z_PARAM_DOUBLE(y)
        Z_PARAM_DOUBLE(z)
    ZEND_PARSE_PARAMETERS_END();

    vio_sound_object *snd = Z_VIO_SOUND_P(snd_zval);
    if (snd->loaded) ma_sound_set_direction(&snd->sound, (float)x, (float)y, (float)z);
}

ZEND_FUNCTION(vio_audio_doppler)
{
    zval *snd_zval;
    double factor;

    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT_OF_CLASS(snd_zval, vio_sound_ce)
        Z_PARAM_DOUBLE(factor)
    ZEND_PARSE_PARAMETERS_END();

    if (!vio_audio_check_nonneg(2, NULL, factor, 0)) RETURN_THROWS();
    vio_sound_object *snd = Z_VIO_SOUND_P(snd_zval);
    if (snd->loaded) ma_sound_set_doppler_factor(&snd->sound, (float)factor);
}

ZEND_FUNCTION(vio_audio_attenuation)
{
    zval *snd_zval;
    zend_string *model_name;
    double v[5] = { 0, 0, 0, 0, 0 };
    bool is_null[5] = { 1, 1, 1, 1, 1 };
    const double *p[5];
    ma_attenuation_model model;
    int i;

    ZEND_PARSE_PARAMETERS_START(2, 7)
        Z_PARAM_OBJECT_OF_CLASS(snd_zval, vio_sound_ce)
        Z_PARAM_STR(model_name)
        Z_PARAM_OPTIONAL
        Z_PARAM_DOUBLE_OR_NULL(v[0], is_null[0])
        Z_PARAM_DOUBLE_OR_NULL(v[1], is_null[1])
        Z_PARAM_DOUBLE_OR_NULL(v[2], is_null[2])
        Z_PARAM_DOUBLE_OR_NULL(v[3], is_null[3])
        Z_PARAM_DOUBLE_OR_NULL(v[4], is_null[4])
    ZEND_PARSE_PARAMETERS_END();

    if (!vio_audio_model_from_name(ZSTR_VAL(model_name), ZSTR_LEN(model_name), &model)) {
        zend_argument_value_error(2, "must be one of \"none\", \"inverse\", \"linear\", \"exponential\"");
        RETURN_THROWS();
    }
    for (i = 0; i < 5; i++) p[i] = is_null[i] ? NULL : &v[i];

    vio_sound_object *snd = Z_VIO_SOUND_P(snd_zval);
    if (!snd->loaded) return;
    {
        static const uint32_t args[5] = { 3, 4, 5, 6, 7 };
        if (!vio_audio_apply_attenuation(snd, args, 1, model, p[0], p[1], p[2], p[3], p[4])) RETURN_THROWS();
    }
}

ZEND_FUNCTION(vio_audio_spatial)
{
    zval *snd_zval;
    bool enabled, relative = 0, relative_null = 1;

    ZEND_PARSE_PARAMETERS_START(2, 3)
        Z_PARAM_OBJECT_OF_CLASS(snd_zval, vio_sound_ce)
        Z_PARAM_BOOL(enabled)
        Z_PARAM_OPTIONAL
        Z_PARAM_BOOL_OR_NULL(relative, relative_null)
    ZEND_PARSE_PARAMETERS_END();

    vio_sound_object *snd = Z_VIO_SOUND_P(snd_zval);
    if (!snd->loaded) return;
    ma_sound_set_spatialization_enabled(&snd->sound, enabled ? MA_TRUE : MA_FALSE);
    if (!relative_null) {
        ma_sound_set_positioning(&snd->sound, relative ? ma_positioning_relative : ma_positioning_absolute);
    }
}

ZEND_FUNCTION(vio_audio_cone)
{
    zval *snd_zval;
    double inner, outer, outer_gain;

    ZEND_PARSE_PARAMETERS_START(4, 4)
        Z_PARAM_OBJECT_OF_CLASS(snd_zval, vio_sound_ce)
        Z_PARAM_DOUBLE(inner)
        Z_PARAM_DOUBLE(outer)
        Z_PARAM_DOUBLE(outer_gain)
    ZEND_PARSE_PARAMETERS_END();

    if (!(inner >= 0.0 && inner <= 6.2831853072)) {
        zend_argument_value_error(2, "must be between 0 and 2*M_PI (radians)");
        RETURN_THROWS();
    }
    if (!(outer >= inner && outer <= 6.2831853072)) {
        zend_argument_value_error(3, "must be between $inner_angle and 2*M_PI (radians)");
        RETURN_THROWS();
    }
    if (!(outer_gain >= 0.0 && outer_gain <= 1.0)) {
        zend_argument_value_error(4, "must be between 0 and 1");
        RETURN_THROWS();
    }
    vio_sound_object *snd = Z_VIO_SOUND_P(snd_zval);
    if (snd->loaded) ma_sound_set_cone(&snd->sound, (float)inner, (float)outer, (float)outer_gain);
}

ZEND_FUNCTION(vio_audio_state)
{
    zval *snd_zval, vec;
    float inner = 0, outer = 0, outer_gain = 0, t = 0, max_d, max_g;
    ma_sound *s;
    vio_sound_object *snd;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT_OF_CLASS(snd_zval, vio_sound_ce)
    ZEND_PARSE_PARAMETERS_END();

    snd = Z_VIO_SOUND_P(snd_zval);
    array_init(return_value);
    add_assoc_bool(return_value, "loaded", snd->loaded);
    if (!snd->loaded) return;

    s = &snd->sound;
    max_d = ma_sound_get_max_distance(s);
    max_g = ma_sound_get_max_gain(s);
    add_assoc_bool(return_value, "playing", ma_sound_is_playing(s));
    add_assoc_bool(return_value, "looping", ma_sound_is_looping(s));
    add_assoc_double(return_value, "volume", ma_sound_get_volume(s));
    add_assoc_double(return_value, "pitch", ma_sound_get_pitch(s));
    add_assoc_double(return_value, "pan", ma_sound_get_pan(s));
    add_assoc_bool(return_value, "spatial", ma_sound_is_spatialization_enabled(s));
    add_assoc_bool(return_value, "relative", ma_sound_get_positioning(s) == ma_positioning_relative);
    vio_audio_vec3_to_array(&vec, ma_sound_get_position(s));
    add_assoc_zval(return_value, "position", &vec);
    vio_audio_vec3_to_array(&vec, ma_sound_get_velocity(s));
    add_assoc_zval(return_value, "velocity", &vec);
    vio_audio_vec3_to_array(&vec, ma_sound_get_direction(s));
    add_assoc_zval(return_value, "direction", &vec);
    add_assoc_double(return_value, "doppler", ma_sound_get_doppler_factor(s));
    add_assoc_string(return_value, "attenuation", (char *)vio_audio_model_name(ma_sound_get_attenuation_model(s)));
    add_assoc_double(return_value, "min_distance", ma_sound_get_min_distance(s));
    add_assoc_double(return_value, "max_distance", max_d >= FLT_MAX ? ZEND_INFINITY : max_d);
    add_assoc_double(return_value, "rolloff", ma_sound_get_rolloff(s));
    add_assoc_double(return_value, "min_gain", ma_sound_get_min_gain(s));
    add_assoc_double(return_value, "max_gain", max_g >= FLT_MAX ? ZEND_INFINITY : max_g);
    ma_sound_get_cone(s, &inner, &outer, &outer_gain);
    array_init_size(&vec, 3);
    add_assoc_double(&vec, "inner_angle", inner);
    add_assoc_double(&vec, "outer_angle", outer);
    add_assoc_double(&vec, "outer_gain", outer_gain);
    add_assoc_zval(return_value, "cone", &vec);
    if (ma_sound_get_cursor_in_seconds(s, &t) != MA_SUCCESS) t = 0;
    add_assoc_double(return_value, "cursor", t);
    if (ma_sound_get_length_in_seconds(s, &t) != MA_SUCCESS) t = 0;
    add_assoc_double(return_value, "length", t);
}

ZEND_FUNCTION(vio_audio_listener_velocity)
{
    double x, y, z;

    ZEND_PARSE_PARAMETERS_START(3, 3)
        Z_PARAM_DOUBLE(x)
        Z_PARAM_DOUBLE(y)
        Z_PARAM_DOUBLE(z)
    ZEND_PARSE_PARAMETERS_END();

    if (!vio_audio.initialized) {
        php_error_docref(NULL, E_WARNING, "Audio engine not initialized");
        return;
    }
    ma_engine_listener_set_velocity(&vio_audio.engine, 0, (float)x, (float)y, (float)z);
}

ZEND_FUNCTION(vio_audio_speed_of_sound)
{
    double speed;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_DOUBLE(speed)
    ZEND_PARSE_PARAMETERS_END();

    if (!vio_audio_check_positive(1, NULL, speed)) RETURN_THROWS();
    if (!vio_audio.initialized) {
        php_error_docref(NULL, E_WARNING, "Audio engine not initialized");
        return;
    }
    ma_spatializer_listener_set_speed_of_sound(&vio_audio.engine.listeners[0], (float)speed);
}

ZEND_FUNCTION(vio_audio_listener_state)
{
    zval vec;

    ZEND_PARSE_PARAMETERS_NONE();
    if (!vio_audio.initialized) RETURN_FALSE;

    array_init(return_value);
    vio_audio_vec3_to_array(&vec, ma_engine_listener_get_position(&vio_audio.engine, 0));
    add_assoc_zval(return_value, "position", &vec);
    vio_audio_vec3_to_array(&vec, ma_engine_listener_get_direction(&vio_audio.engine, 0));
    add_assoc_zval(return_value, "direction", &vec);
    vio_audio_vec3_to_array(&vec, ma_engine_listener_get_world_up(&vio_audio.engine, 0));
    add_assoc_zval(return_value, "up", &vec);
    vio_audio_vec3_to_array(&vec, ma_engine_listener_get_velocity(&vio_audio.engine, 0));
    add_assoc_zval(return_value, "velocity", &vec);
    add_assoc_double(return_value, "speed_of_sound", ma_spatializer_listener_get_speed_of_sound(&vio_audio.engine.listeners[0]));
    add_assoc_long(return_value, "sample_rate", (zend_long)ma_engine_get_sample_rate(&vio_audio.engine));
    add_assoc_long(return_value, "channels", (zend_long)ma_engine_get_channels(&vio_audio.engine));
}

ZEND_FUNCTION(vio_audio_render)
{
    zend_long frames;
    ma_uint64 got = 0;
    ma_uint32 channels;
    size_t frame_bytes;
    zend_string *out;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_LONG(frames)
    ZEND_PARSE_PARAMETERS_END();

    if (frames < 0 || frames > 2880000) {
        zend_argument_value_error(1, "must be between 0 and 2880000");
        RETURN_THROWS();
    }
    if (!vio_audio.initialized || !vio_audio.offline) {
        php_error_docref(NULL, E_WARNING, "vio_audio_render() needs an offline engine: vio_audio_init(['device' => false]) before the first sound");
        RETURN_FALSE;
    }
    channels = ma_engine_get_channels(&vio_audio.engine);
    frame_bytes = (size_t)channels * sizeof(float);
    out = zend_string_alloc((size_t)frames * frame_bytes, 0);
    if (frames > 0 && ma_engine_read_pcm_frames(&vio_audio.engine, ZSTR_VAL(out), (ma_uint64)frames, &got) != MA_SUCCESS) {
        got = 0;
    }
    if (got < (ma_uint64)frames) {
        memset(ZSTR_VAL(out) + (size_t)got * frame_bytes, 0, (size_t)((ma_uint64)frames - got) * frame_bytes);
    }
    ZSTR_VAL(out)[ZSTR_LEN(out)] = '\0';
    RETURN_NEW_STR(out);
}

ZEND_FUNCTION(vio_audio_init)
{
    HashTable *opts = NULL;
    ma_backend backends[16];
    ma_uint32 count = 0;
    zval *zb;

    ZEND_PARSE_PARAMETERS_START(0, 1)
        Z_PARAM_OPTIONAL
        Z_PARAM_ARRAY_HT(opts)
    ZEND_PARSE_PARAMETERS_END();

    zb = opts ? zend_hash_str_find_deref(opts, "backends", sizeof("backends") - 1) : NULL;
    if (zb) {
        zval *item;
        if (Z_TYPE_P(zb) != IS_ARRAY) {
            zend_argument_type_error(1, "option \"backends\" must be of type array, %s given", zend_zval_value_name(zb));
            RETURN_THROWS();
        }
        ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(zb), item) {
            ZVAL_DEREF(item);
            if (Z_TYPE_P(item) != IS_STRING
                || !vio_audio_backend_from_name(Z_STRVAL_P(item), Z_STRLEN_P(item), &backends[count])) {
                zend_argument_value_error(1, "option \"backends\" contains an unknown audio backend (known: wasapi, dsound, winmm, coreaudio, sndio, audio4, oss, pulseaudio, alsa, jack, aaudio, opensl, webaudio, null)");
                RETURN_THROWS();
            }
            if (++count == 16) break;
        } ZEND_HASH_FOREACH_END();
        if (count == 0) {
            zend_argument_value_error(1, "option \"backends\" must not be empty");
            RETURN_THROWS();
        }
    }

    /* 'device' => false: offline engine, mixed on demand by vio_audio_render() */
    int offline = 0, device_given = 0;
    zend_long sample_rate = 0, channels = 0;
    if (opts) {
        zval *zv;
        if ((zv = zend_hash_str_find_deref(opts, "device", sizeof("device") - 1)) != NULL) {
            offline = !zend_is_true(zv);
            device_given = 1;
        }
        if ((zv = zend_hash_str_find_deref(opts, "sample_rate", sizeof("sample_rate") - 1)) != NULL) {
            sample_rate = zval_get_long(zv);
            if (sample_rate < 8000 || sample_rate > 384000) {
                zend_argument_value_error(1, "option \"sample_rate\" must be between 8000 and 384000");
                RETURN_THROWS();
            }
        }
        if ((zv = zend_hash_str_find_deref(opts, "channels", sizeof("channels") - 1)) != NULL) {
            channels = zval_get_long(zv);
            if (channels < 1 || channels > 8) {
                zend_argument_value_error(1, "option \"channels\" must be between 1 and 8");
                RETURN_THROWS();
            }
        }
        if (offline && count > 0) {
            zend_argument_value_error(1, "options \"backends\" and \"device\" => false exclude each other");
            RETURN_THROWS();
        }
        if (!offline && (sample_rate || channels)) {
            zend_argument_value_error(1, "options \"sample_rate\" and \"channels\" need \"device\" => false");
            RETURN_THROWS();
        }
    }

    if (vio_audio.initialized) {
        if (count > 0 || (device_given && offline != vio_audio.offline)) {
            const char *cur = vio_audio_engine_backend();
            php_error_docref(NULL, E_WARNING, "Audio engine already initialized (backend \"%s\"); vio_audio_init() must come before the first sound",
                             cur ? cur : "?");
            RETURN_FALSE;
        }
        RETURN_TRUE;
    }
    if (offline) {
        if (vio_audio_engine_init_offline((ma_uint32)sample_rate, (ma_uint32)channels) != 0) {
            php_error_docref(NULL, E_WARNING, "Failed to initialize audio engine");
            RETURN_FALSE;
        }
        RETURN_TRUE;
    }
    if (vio_audio_engine_init_ex(backends, count) != 0) {
        php_error_docref(NULL, E_WARNING, "Failed to initialize audio engine");
        RETURN_FALSE;
    }
    RETURN_TRUE;
}

ZEND_FUNCTION(vio_audio_backend)
{
    const char *name;
    ZEND_PARSE_PARAMETERS_NONE();
    name = vio_audio_engine_backend();
    if (!name) RETURN_FALSE;
    RETURN_STRING(name);
}

ZEND_FUNCTION(vio_audio_backends)
{
    ma_backend list[MA_BACKEND_COUNT];
    size_t n = 0, i;
    ZEND_PARSE_PARAMETERS_NONE();
    array_init(return_value);
    if (ma_get_enabled_backends(list, MA_BACKEND_COUNT, &n) != MA_SUCCESS) return;
    for (i = 0; i < n; i++) {
        if (list[i] == ma_backend_custom) continue;
        add_next_index_string(return_value, vio_audio_backend_name(list[i]));
    }
}

ZEND_FUNCTION(vio_audio_load_data)
{
    zend_string *data;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_STR(data)
    ZEND_PARSE_PARAMETERS_END();

    if (ZSTR_LEN(data) == 0) {
        zend_argument_value_error(1, "must not be empty");
        RETURN_THROWS();
    }
    if (!vio_audio.initialized && vio_audio_engine_init() != 0) {
        php_error_docref(NULL, E_WARNING, "Failed to initialize audio engine");
        RETURN_FALSE;
    }
    vio_audio_sound_from_bytes(zend_string_copy(data), "(memory)", return_value);
}

ZEND_FUNCTION(vio_audio_formats)
{
    ZEND_PARSE_PARAMETERS_NONE();

    zval decode, encode, versions;
    array_init(&decode);
    add_next_index_string(&decode, "wav");
    add_next_index_string(&decode, "flac");
    add_next_index_string(&decode, "mp3");
    add_next_index_string(&decode, "vorbis");
    add_next_index_string(&decode, "opus");
    array_init(&encode);
    add_next_index_string(&encode, "opus");
    add_next_index_string(&encode, "vorbis");
    array_init(&versions);
    add_assoc_string(&versions, "opus", (char *)vio_audio_opus_version());
    add_assoc_string(&versions, "vorbis", (char *)vio_audio_vorbis_version());

    array_init(return_value);
    add_assoc_zval(return_value, "decode", &decode);
    add_assoc_zval(return_value, "encode", &encode);
    add_assoc_zval(return_value, "versions", &versions);
}

static zval *vio_opt(HashTable *ht, const char *key)
{
    return ht ? zend_hash_str_find_deref(ht, key, strlen(key)) : NULL;
}

/* Opens a decoder for vio_audio_info/decode: $source is a path or, with
 * ['data' => true], the bytes. Returns the bytes the decoder reads (to be
 * released after closing it) or NULL after a warning. */
static zend_string *vio_audio_open_source(zend_string *source, HashTable *opts, ma_format fmt, vio_audio_source **src)
{
    zval *zd = vio_opt(opts, "data");
    zend_string *data;
    ma_result result;

    if (zd && zend_is_true(zd)) {
        data = zend_string_copy(source);
    } else {
        php_stream *st = php_stream_open_wrapper(ZSTR_VAL(source), "rb", REPORT_ERRORS, NULL);
        if (!st) return NULL;
        data = php_stream_copy_to_mem(st, PHP_STREAM_COPY_ALL, 0);
        php_stream_close(st);
        if (!data) {
            php_error_docref(NULL, E_WARNING, "\"%s\" is empty", ZSTR_VAL(source));
            return NULL;
        }
    }
    result = vio_audio_source_open_memory(ZSTR_VAL(data), ZSTR_LEN(data), fmt, src);
    if (result != MA_SUCCESS) {
        php_error_docref(NULL, E_WARNING, "Cannot decode audio (unsupported or corrupt data, error %d)", result);
        zend_string_release(data);
        return NULL;
    }
    return data;
}

static void vio_audio_info_array(vio_audio_source *src, zval *arr)
{
    vio_audio_source_info info;
    vio_audio_source_get_info(src, &info);
    add_assoc_string(arr, "format", (char *)vio_audio_format_name(info.format));
    add_assoc_long(arr, "channels", (zend_long)info.channels);
    add_assoc_long(arr, "sample_rate", (zend_long)info.sample_rate);
    add_assoc_long(arr, "input_sample_rate", (zend_long)info.input_sample_rate);
    add_assoc_long(arr, "frames", (zend_long)info.frames);
    add_assoc_double(arr, "duration", info.sample_rate ? (double)info.frames / (double)info.sample_rate : 0.0);
}

ZEND_FUNCTION(vio_audio_info)
{
    zend_string *source;
    HashTable *opts = NULL;
    vio_audio_source *src = NULL;
    zend_string *data;

    ZEND_PARSE_PARAMETERS_START(1, 2)
        Z_PARAM_STR(source)
        Z_PARAM_OPTIONAL
        Z_PARAM_ARRAY_HT(opts)
    ZEND_PARSE_PARAMETERS_END();

    data = vio_audio_open_source(source, opts, ma_format_s16, &src);
    if (!data) RETURN_FALSE;
    array_init(return_value);
    vio_audio_info_array(src, return_value);
    vio_audio_source_close(src);
    zend_string_release(data);
}

ZEND_FUNCTION(vio_audio_decode)
{
    zend_string *source;
    HashTable *opts = NULL;
    vio_audio_source *src = NULL;
    zend_string *data, *pcm;
    ma_format fmt = ma_format_s16;
    zval *zf;
    size_t frame_bytes, cap, used = 0;
    vio_audio_source_info info;
    ma_result r = MA_SUCCESS;

    ZEND_PARSE_PARAMETERS_START(1, 2)
        Z_PARAM_STR(source)
        Z_PARAM_OPTIONAL
        Z_PARAM_ARRAY_HT(opts)
    ZEND_PARSE_PARAMETERS_END();

    zf = vio_opt(opts, "format");
    if (zf) {
        if (Z_TYPE_P(zf) == IS_STRING && zend_string_equals_literal(Z_STR_P(zf), "f32")) {
            fmt = ma_format_f32;
        } else if (!(Z_TYPE_P(zf) == IS_STRING && zend_string_equals_literal(Z_STR_P(zf), "s16"))) {
            zend_argument_value_error(2, "option \"format\" must be \"s16\" or \"f32\"");
            RETURN_THROWS();
        }
    }

    data = vio_audio_open_source(source, opts, fmt, &src);
    if (!data) RETURN_FALSE;
    vio_audio_source_get_info(src, &info);
    frame_bytes = (size_t)info.channels * (fmt == ma_format_f32 ? 4 : 2);
    cap = (info.frames ? (size_t)info.frames : (size_t)info.sample_rate) * frame_bytes;
    if (cap < frame_bytes * 4096) cap = frame_bytes * 4096;
    pcm = zend_string_alloc(cap, 0);

    while (r == MA_SUCCESS) {
        ma_uint64 got = 0;
        size_t want;
        if (cap - used < frame_bytes * 4096) {
            cap *= 2;
            pcm = zend_string_extend(pcm, cap, 0);
        }
        want = (cap - used) / frame_bytes;
        r = ma_data_source_read_pcm_frames(vio_audio_source_ds(src), ZSTR_VAL(pcm) + used, want, &got);
        used += (size_t)got * frame_bytes;
        if (got == 0 && r == MA_SUCCESS) break;
    }
    vio_audio_source_close(src);
    zend_string_release(data);
    if (r != MA_SUCCESS && r != MA_AT_END) {
        zend_string_efree(pcm);
        php_error_docref(NULL, E_WARNING, "Decoding failed mid-stream (error %d)", r);
        RETURN_FALSE;
    }
    pcm = zend_string_truncate(pcm, used, 0);
    ZSTR_VAL(pcm)[used] = '\0';

    array_init(return_value);
    info.frames = (ma_uint64)(used / frame_bytes);
    add_assoc_string(return_value, "format", (char *)vio_audio_format_name(info.format));
    add_assoc_long(return_value, "channels", (zend_long)info.channels);
    add_assoc_long(return_value, "sample_rate", (zend_long)info.sample_rate);
    add_assoc_long(return_value, "input_sample_rate", (zend_long)info.input_sample_rate);
    add_assoc_long(return_value, "frames", (zend_long)info.frames);
    add_assoc_double(return_value, "duration", info.sample_rate ? (double)info.frames / (double)info.sample_rate : 0.0);
    add_assoc_str(return_value, "pcm", pcm);
}

static int vio_opt_long(HashTable *opts, const char *key, zend_long def, zend_long *out)
{
    zval *z = vio_opt(opts, key);
    if (!z) { *out = def; return 1; }
    if (Z_TYPE_P(z) != IS_LONG) {
        zend_argument_type_error(5, "option \"%s\" must be of type int, %s given", key, zend_zval_value_name(z));
        return 0;
    }
    *out = Z_LVAL_P(z);
    return 1;
}

ZEND_FUNCTION(vio_audio_encode)
{
    zend_string *pcm;
    zend_long rate, channels;
    zend_string *codec = NULL;
    HashTable *opts = NULL;
    vio_audio_bytes out;
    char err[256] = {0};
    int rc;
    size_t frames;

    ZEND_PARSE_PARAMETERS_START(3, 5)
        Z_PARAM_STR(pcm)
        Z_PARAM_LONG(rate)
        Z_PARAM_LONG(channels)
        Z_PARAM_OPTIONAL
        Z_PARAM_STR(codec)
        Z_PARAM_ARRAY_HT(opts)
    ZEND_PARSE_PARAMETERS_END();

    if (channels < 1 || channels > 2) {
        zend_argument_value_error(3, "must be 1 or 2");
        RETURN_THROWS();
    }
    if (ZSTR_LEN(pcm) % (size_t)(2 * channels) != 0) {
        zend_argument_value_error(1, "length must be a multiple of 2 * $channels bytes (interleaved signed 16-bit)");
        RETURN_THROWS();
    }
    frames = ZSTR_LEN(pcm) / (size_t)(2 * channels);

    if (!codec || zend_string_equals_literal(codec, "opus")) {
        vio_opus_encode_options o;
        zend_long v;
        zval *z;
        memset(&o, 0, sizeof(o));
        o.application = OPUS_APPLICATION_AUDIO;
        o.signal = OPUS_AUTO;
        if (!vio_opt_long(opts, "bitrate", 0, &v)) RETURN_THROWS();
        o.bitrate = (int)v;
        if (!vio_opt_long(opts, "complexity", 10, &v)) RETURN_THROWS();
        o.complexity = (int)v;
        if (!vio_opt_long(opts, "frame_ms", 20, &v)) RETURN_THROWS();
        o.frame_ms = (int)v;
        if (!vio_opt_long(opts, "serial", 0, &v)) RETURN_THROWS();
        o.serial = (uint32_t)v;
        z = vio_opt(opts, "vbr");
        o.vbr = z ? zend_is_true(z) : 1;
        z = vio_opt(opts, "application");
        if (z) {
            if (Z_TYPE_P(z) == IS_STRING && zend_string_equals_literal(Z_STR_P(z), "voip")) o.application = OPUS_APPLICATION_VOIP;
            else if (Z_TYPE_P(z) == IS_STRING && zend_string_equals_literal(Z_STR_P(z), "lowdelay")) o.application = OPUS_APPLICATION_RESTRICTED_LOWDELAY;
            else if (!(Z_TYPE_P(z) == IS_STRING && zend_string_equals_literal(Z_STR_P(z), "audio"))) {
                zend_argument_value_error(5, "option \"application\" must be \"audio\", \"voip\" or \"lowdelay\"");
                RETURN_THROWS();
            }
        }
        z = vio_opt(opts, "signal");
        if (z) {
            if (Z_TYPE_P(z) == IS_STRING && zend_string_equals_literal(Z_STR_P(z), "voice")) o.signal = OPUS_SIGNAL_VOICE;
            else if (Z_TYPE_P(z) == IS_STRING && zend_string_equals_literal(Z_STR_P(z), "music")) o.signal = OPUS_SIGNAL_MUSIC;
            else if (!(Z_TYPE_P(z) == IS_STRING && zend_string_equals_literal(Z_STR_P(z), "auto"))) {
                zend_argument_value_error(5, "option \"signal\" must be \"auto\", \"voice\" or \"music\"");
                RETURN_THROWS();
            }
        }
        rc = vio_audio_encode_opus((const int16_t *)ZSTR_VAL(pcm), frames, (int)rate, (int)channels, &o, &out, err, sizeof(err));
    } else if (zend_string_equals_literal(codec, "vorbis")) {
        vio_vorbis_encode_options o;
        zend_long v;
        zval *z;
        memset(&o, 0, sizeof(o));
        o.quality = 0.5f;
        z = vio_opt(opts, "quality");
        if (z) o.quality = (float)zval_get_double(z);
        if (!vio_opt_long(opts, "bitrate", 0, &v)) RETURN_THROWS();
        o.bitrate = (int)v;
        if (!vio_opt_long(opts, "serial", 0, &v)) RETURN_THROWS();
        o.serial = (uint32_t)v;
        rc = vio_audio_encode_vorbis((const int16_t *)ZSTR_VAL(pcm), frames, (int)rate, (int)channels, &o, &out, err, sizeof(err));
    } else {
        zend_argument_value_error(4, "must be \"opus\" or \"vorbis\"");
        RETURN_THROWS();
    }

    if (rc != 0) {
        php_error_docref(NULL, E_WARNING, "%s", err);
        RETURN_FALSE;
    }
    RETVAL_STRINGL((const char *)out.data, out.len);
    vio_audio_bytes_free(&out);
}

/* ── Input injection functions ────────────────────────────────────────
 *
 * Synthetic input for tests, bots and replays. Every injection goes through
 * the same funnel as the matching GLFW callback (src/vio_input.c), so it
 * writes the same state and fires the same PHP callbacks as a real event
 * delivered by vio_poll_events at this point. */

static int vio_inject_check_action(zend_long action, uint32_t arg_num)
{
    if (action != VIO_RELEASE && action != VIO_PRESS && action != VIO_REPEAT) {
        zend_argument_value_error(arg_num, "must be VIO_RELEASE, VIO_PRESS or VIO_REPEAT");
        return 0;
    }
    return 1;
}

ZEND_FUNCTION(vio_inject_key)
{
    zval *ctx_zval;
    zend_long key, action, mods = 0;

    ZEND_PARSE_PARAMETERS_START(3, 4)
        Z_PARAM_OBJECT(ctx_zval)
        Z_PARAM_LONG(key)
        Z_PARAM_LONG(action)
        Z_PARAM_OPTIONAL
        Z_PARAM_LONG(mods)
    ZEND_PARSE_PARAMETERS_END();

    if (!vio_inject_check_action(action, 3)) {
        RETURN_THROWS();
    }

    vio_context_object *ctx = vio_ctx_target(ctx_zval, 1);
    if (!ctx) RETURN_THROWS();

    /* Unknown keys are dropped: GLFW reports those as VIO_KEY_UNKNOWN (-1),
     * which no key array slot holds and no caller can meaningfully inject. */
    if (key >= 0 && key <= VIO_KEY_LAST) {
        vio_input_key_event(&ctx->input, (int)key, (int)action, (int)mods);
    }
}

ZEND_FUNCTION(vio_inject_mouse_move)
{
    zval *ctx_zval;
    double x, y;

    ZEND_PARSE_PARAMETERS_START(3, 3)
        Z_PARAM_OBJECT(ctx_zval)
        Z_PARAM_DOUBLE(x)
        Z_PARAM_DOUBLE(y)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = vio_ctx_target(ctx_zval, 1);
    if (!ctx) RETURN_THROWS();

    /* Raw cursor coordinates, exactly what the GLFW callback stores, so an
     * injected move goes through the same conversion as a real pointer
     * (test 078 relies on that). Headless the conversion is 1:1. */
    vio_input_cursor_event(&ctx->input, x, y);
}

ZEND_FUNCTION(vio_inject_mouse_button)
{
    zval *ctx_zval;
    zend_long button, action;

    ZEND_PARSE_PARAMETERS_START(3, 3)
        Z_PARAM_OBJECT(ctx_zval)
        Z_PARAM_LONG(button)
        Z_PARAM_LONG(action)
    ZEND_PARSE_PARAMETERS_END();

    if (!vio_inject_check_action(action, 3)) {
        RETURN_THROWS();
    }

    vio_context_object *ctx = vio_ctx_target(ctx_zval, 1);
    if (!ctx) RETURN_THROWS();
    vio_input_button_event(&ctx->input, (int)button, (int)action);
}

ZEND_FUNCTION(vio_inject_scroll)
{
    zval *ctx_zval;
    double dx, dy;

    ZEND_PARSE_PARAMETERS_START(3, 3)
        Z_PARAM_OBJECT(ctx_zval)
        Z_PARAM_DOUBLE(dx)
        Z_PARAM_DOUBLE(dy)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = vio_ctx_target(ctx_zval, 1);
    if (!ctx) RETURN_THROWS();
    vio_input_scroll_event(&ctx->input, dx, dy);
}

/* A window event through the same funnel as the platform's: close (returns
 * whether the window closes), focus / minimize ($a = 0 or 1), scale ($a, $b),
 * refresh. */
ZEND_FUNCTION(vio_inject_window_event)
{
    zval *ctx_zval;
    zend_long event;
    double a = 0.0, b = 0.0;

    ZEND_PARSE_PARAMETERS_START(2, 4)
        Z_PARAM_OBJECT(ctx_zval)
        Z_PARAM_LONG(event)
        Z_PARAM_OPTIONAL
        Z_PARAM_DOUBLE(a)
        Z_PARAM_DOUBLE(b)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = vio_ctx_target(ctx_zval, 1);
    if (!ctx) RETURN_THROWS();
    switch (event) {
        case VIO_WINDOW_EVENT_CLOSE:
            if (!vio_input_close_request(&ctx->input)) RETURN_FALSE;
            ctx->should_close = 1;
            if (ctx->window) vio_window_set_should_close(ctx->window, 1);
            RETURN_TRUE;
        case VIO_WINDOW_EVENT_FOCUS:    vio_input_focus_event(&ctx->input, a != 0.0); break;
        case VIO_WINDOW_EVENT_MINIMIZE: vio_input_minimize_event(&ctx->input, a != 0.0); break;
        case VIO_WINDOW_EVENT_SCALE:
            if (!(a > 0.0) || !(b > 0.0)) {
                zend_argument_value_error(3, "and argument #4 must be greater than 0 for VIO_WINDOW_EVENT_SCALE");
                RETURN_THROWS();
            }
            vio_input_scale_event(&ctx->input, (float)a, (float)b);
            break;
        case VIO_WINDOW_EVENT_REFRESH:  vio_input_refresh_event(&ctx->input); break;
        default:
            zend_argument_value_error(2, "must be one of the VIO_WINDOW_EVENT_* constants");
            RETURN_THROWS();
    }
    RETURN_TRUE;
}

/* Decode one UTF-8 sequence starting at s[*i] (strict: no overlongs, no
 * surrogates, max U+10FFFF). Returns the codepoint and advances *i, or
 * returns -1 on malformed input. */
static int32_t vio_utf8_next(const unsigned char *s, size_t len, size_t *i)
{
    unsigned char c = s[*i];
    int32_t cp;
    size_t n;

    if (c < 0x80)      { cp = c;        n = 1; }
    else if (c < 0xC2) { return -1; }
    else if (c < 0xE0) { cp = c & 0x1F; n = 2; }
    else if (c < 0xF0) { cp = c & 0x0F; n = 3; }
    else if (c < 0xF5) { cp = c & 0x07; n = 4; }
    else               { return -1; }

    if (*i + n > len) return -1;
    for (size_t k = 1; k < n; k++) {
        unsigned char cc = s[*i + k];
        if ((cc & 0xC0) != 0x80) return -1;
        cp = (cp << 6) | (cc & 0x3F);
    }
    if ((n == 3 && cp < 0x800) || (n == 4 && cp < 0x10000) ||
        cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
        return -1;
    }
    *i += n;
    return cp;
}

/* A codepoint the OS text path could deliver: GLFW's char callback never
 * reports C0 controls or DEL (Enter, Backspace, Tab arrive as keys). */
static int vio_inject_char_ok(int64_t cp)
{
    return cp >= 0x20 && cp != 0x7F && cp <= 0x10FFFF && !(cp >= 0xD800 && cp <= 0xDFFF);
}

ZEND_FUNCTION(vio_inject_char)
{
    zval *ctx_zval;
    zend_string *text = NULL;
    zend_long cp = 0;

    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT(ctx_zval)
        Z_PARAM_STR_OR_LONG(text, cp)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = vio_ctx_target(ctx_zval, 1);
    if (!ctx) RETURN_THROWS();

    if (!text) {
        if (!vio_inject_char_ok(cp)) {
            zend_argument_value_error(2, "must be a printable Unicode codepoint (control characters are injected as keys)");
            RETURN_THROWS();
        }
        vio_input_emit_char(&ctx->input, (unsigned int)cp);
        RETURN_LONG(1);
    }

    /* Validate the whole string first, so malformed input emits nothing. */
    const unsigned char *s = (const unsigned char *)ZSTR_VAL(text);
    size_t len = ZSTR_LEN(text);
    for (size_t i = 0; i < len; ) {
        int32_t c = vio_utf8_next(s, len, &i);
        if (c < 0) {
            zend_argument_value_error(2, "must be valid UTF-8");
            RETURN_THROWS();
        }
        if (!vio_inject_char_ok(c)) {
            zend_argument_value_error(2, "must not contain control characters (inject Enter, Tab, Backspace as keys)");
            RETURN_THROWS();
        }
    }

    zend_long count = 0;
    for (size_t i = 0; i < len; ) {
        vio_input_emit_char(&ctx->input, (unsigned int)vio_utf8_next(s, len, &i));
        count++;
    }
    RETURN_LONG(count);
}
/* ── Virtual gamepads ─────────────────────────────────────────────────
 *
 * Process-global like the vio_gamepad_* readers: a virtual pad in slot N
 * replaces the physical joystick N for every reader until it disconnects. */

static int vio_pad_slot_arg(zend_long id, uint32_t arg_num)
{
    if (id < 0 || id >= VIO_GAMEPAD_SLOTS) {
        zend_argument_value_error(arg_num, "must be between 0 and %d", VIO_GAMEPAD_SLOTS - 1);
        return 0;
    }
    return 1;
}

ZEND_FUNCTION(vio_virtual_gamepad_connect)
{
    zend_long id;
    zend_string *name = NULL;

    ZEND_PARSE_PARAMETERS_START(1, 2)
        Z_PARAM_LONG(id)
        Z_PARAM_OPTIONAL
        Z_PARAM_STR(name)
    ZEND_PARSE_PARAMETERS_END();

    if (!vio_pad_slot_arg(id, 1)) {
        RETURN_THROWS();
    }
    vio_virtual_gamepad_connect((int)id, name ? ZSTR_VAL(name) : NULL);
}

ZEND_FUNCTION(vio_virtual_gamepad_disconnect)
{
    zend_long id;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_LONG(id)
    ZEND_PARSE_PARAMETERS_END();

    if (!vio_pad_slot_arg(id, 1)) {
        RETURN_THROWS();
    }
    vio_virtual_gamepad_disconnect((int)id);
}

ZEND_FUNCTION(vio_inject_gamepad_button)
{
    zend_long id, button, action;

    ZEND_PARSE_PARAMETERS_START(3, 3)
        Z_PARAM_LONG(id)
        Z_PARAM_LONG(button)
        Z_PARAM_LONG(action)
    ZEND_PARSE_PARAMETERS_END();

    if (!vio_pad_slot_arg(id, 1)) {
        RETURN_THROWS();
    }
    if (button < 0 || button >= VIO_GAMEPAD_BUTTON_COUNT) {
        zend_argument_value_error(2, "must be a VIO_GAMEPAD_* button constant");
        RETURN_THROWS();
    }
    if (!vio_inject_check_action(action, 3)) {
        RETURN_THROWS();
    }
    if (!vio_virtual_gamepad_set_button((int)id, (int)button, action != VIO_RELEASE)) {
        zend_throw_error(NULL, "No virtual gamepad connected in slot " ZEND_LONG_FMT, id);
        RETURN_THROWS();
    }
}

ZEND_FUNCTION(vio_inject_gamepad_axis)
{
    zend_long id, axis;
    double value;

    ZEND_PARSE_PARAMETERS_START(3, 3)
        Z_PARAM_LONG(id)
        Z_PARAM_LONG(axis)
        Z_PARAM_DOUBLE(value)
    ZEND_PARSE_PARAMETERS_END();

    if (!vio_pad_slot_arg(id, 1)) {
        RETURN_THROWS();
    }
    if (axis < 0 || axis >= VIO_GAMEPAD_AXIS_COUNT) {
        zend_argument_value_error(2, "must be a VIO_GAMEPAD_AXIS_* constant");
        RETURN_THROWS();
    }
    if (!vio_virtual_gamepad_set_axis((int)id, (int)axis, value)) {
        zend_throw_error(NULL, "No virtual gamepad connected in slot " ZEND_LONG_FMT, id);
        RETURN_THROWS();
    }
}

/* ── Input record / replay ────────────────────────────────────────────
 *
 * A recording is a plain PHP array of events, one per entry:
 *   ['tick' => int, 'type' => string, ...fields]
 * so it can be saved with json_encode/serialize, edited, or written by hand
 * as a bot script. The tick counts vio_poll_events calls since the start. */

static const struct {
    int         type;
    const char *name;
} vio_input_event_names[] = {
    { VIO_INPUT_EV_KEY,            "key" },
    { VIO_INPUT_EV_CHAR,           "char" },
    { VIO_INPUT_EV_CURSOR,         "cursor" },
    { VIO_INPUT_EV_BUTTON,         "button" },
    { VIO_INPUT_EV_SCROLL,         "scroll" },
    { VIO_INPUT_EV_TOUCH,          "touch" },
    { VIO_INPUT_EV_PAD_CONNECT,    "gamepad_connect" },
    { VIO_INPUT_EV_PAD_DISCONNECT, "gamepad_disconnect" },
    { VIO_INPUT_EV_PAD_BUTTON,     "gamepad_button" },
    { VIO_INPUT_EV_PAD_AXIS,       "gamepad_axis" },
    { VIO_INPUT_EV_END,            "end" },
};

static void vio_input_event_to_array(const vio_input_event *ev, zval *out)
{
    array_init(out);
    add_assoc_long(out, "tick", (zend_long)ev->tick);
    for (size_t i = 0; i < sizeof(vio_input_event_names) / sizeof(vio_input_event_names[0]); i++) {
        if (vio_input_event_names[i].type == ev->type) {
            add_assoc_string(out, "type", (char *)vio_input_event_names[i].name);
            break;
        }
    }
    switch (ev->type) {
        case VIO_INPUT_EV_KEY:
            add_assoc_long(out, "key", ev->a);
            add_assoc_long(out, "action", ev->b);
            add_assoc_long(out, "mods", ev->c);
            break;
        case VIO_INPUT_EV_CHAR:
            add_assoc_long(out, "codepoint", ev->a);
            break;
        case VIO_INPUT_EV_CURSOR:
            add_assoc_double(out, "x", ev->x);
            add_assoc_double(out, "y", ev->y);
            break;
        case VIO_INPUT_EV_BUTTON:
            add_assoc_long(out, "button", ev->a);
            add_assoc_long(out, "action", ev->b);
            break;
        case VIO_INPUT_EV_SCROLL:
            add_assoc_double(out, "dx", ev->x);
            add_assoc_double(out, "dy", ev->y);
            break;
        case VIO_INPUT_EV_TOUCH:
            add_assoc_long(out, "id", (zend_long)ev->id);
            add_assoc_long(out, "phase", ev->b);
            add_assoc_double(out, "x", ev->x);
            add_assoc_double(out, "y", ev->y);
            break;
        case VIO_INPUT_EV_PAD_CONNECT:
            add_assoc_long(out, "gamepad", ev->a);
            if (ev->name) {
                add_assoc_str(out, "name", zend_string_copy(ev->name));
            }
            break;
        case VIO_INPUT_EV_PAD_DISCONNECT:
            add_assoc_long(out, "gamepad", ev->a);
            break;
        case VIO_INPUT_EV_PAD_BUTTON:
            add_assoc_long(out, "gamepad", ev->a);
            add_assoc_long(out, "button", ev->b);
            add_assoc_bool(out, "pressed", ev->c != 0);
            break;
        case VIO_INPUT_EV_PAD_AXIS:
            add_assoc_long(out, "gamepad", ev->a);
            add_assoc_long(out, "axis", ev->b);
            add_assoc_double(out, "value", ev->x);
            break;
        default:
            break;
    }
}

/* Field readers for replay entries. Integers must be int; positions accept
 * int or float, since a JSON round-trip turns 10.0 into 10. */
static int vio_ev_long(HashTable *ht, const char *key, zend_long *out)
{
    zval *z = zend_hash_str_find(ht, key, strlen(key));
    if (!z || Z_TYPE_P(z) != IS_LONG) return 0;
    *out = Z_LVAL_P(z);
    return 1;
}

static int vio_ev_double(HashTable *ht, const char *key, double *out)
{
    zval *z = zend_hash_str_find(ht, key, strlen(key));
    if (!z) return 0;
    if (Z_TYPE_P(z) == IS_DOUBLE) { *out = Z_DVAL_P(z); return 1; }
    if (Z_TYPE_P(z) == IS_LONG)   { *out = (double)Z_LVAL_P(z); return 1; }
    return 0;
}

/* Parse one replay entry. On failure returns the reason; the caller turns
 * it into a ValueError naming the entry. */
static const char *vio_input_event_from_array(zval *entry, vio_input_event *ev)
{
    memset(ev, 0, sizeof(*ev));
    if (Z_TYPE_P(entry) != IS_ARRAY) return "must be an array";
    HashTable *ht = Z_ARRVAL_P(entry);

    zend_long tick;
    if (!vio_ev_long(ht, "tick", &tick) || tick < 0 || tick > (zend_long)UINT32_MAX) {
        return "needs an int 'tick' >= 0";
    }
    ev->tick = (uint32_t)tick;

    zval *type = zend_hash_str_find(ht, "type", sizeof("type") - 1);
    if (!type || Z_TYPE_P(type) != IS_STRING) return "needs a string 'type'";
    for (size_t i = 0; i < sizeof(vio_input_event_names) / sizeof(vio_input_event_names[0]); i++) {
        if (zend_string_equals_cstr(Z_STR_P(type), vio_input_event_names[i].name,
                                    strlen(vio_input_event_names[i].name))) {
            ev->type = vio_input_event_names[i].type;
            break;
        }
    }

    zend_long a = 0, b = 0, c = 0;
    switch (ev->type) {
        case VIO_INPUT_EV_KEY:
            if (!vio_ev_long(ht, "key", &a) || a < 0 || a > VIO_KEY_LAST) return "needs a valid int 'key'";
            if (!vio_ev_long(ht, "action", &b) || b < VIO_RELEASE || b > VIO_REPEAT) return "needs an 'action' of VIO_RELEASE, VIO_PRESS or VIO_REPEAT";
            vio_ev_long(ht, "mods", &c);
            break;
        case VIO_INPUT_EV_CHAR:
            if (!vio_ev_long(ht, "codepoint", &a) || !vio_inject_char_ok(a)) return "needs a printable 'codepoint'";
            break;
        case VIO_INPUT_EV_CURSOR:
            if (!vio_ev_double(ht, "x", &ev->x) || !vio_ev_double(ht, "y", &ev->y)) return "needs numeric 'x' and 'y'";
            break;
        case VIO_INPUT_EV_BUTTON:
            if (!vio_ev_long(ht, "button", &a) || a < 0 || a > VIO_MOUSE_LAST) return "needs a valid int 'button'";
            if (!vio_ev_long(ht, "action", &b) || b < VIO_RELEASE || b > VIO_REPEAT) return "needs an 'action' of VIO_RELEASE, VIO_PRESS or VIO_REPEAT";
            break;
        case VIO_INPUT_EV_SCROLL:
            if (!vio_ev_double(ht, "dx", &ev->x) || !vio_ev_double(ht, "dy", &ev->y)) return "needs numeric 'dx' and 'dy'";
            break;
        case VIO_INPUT_EV_TOUCH: {
            zend_long tid;
            if (!vio_ev_long(ht, "id", &tid)) return "needs an int 'id'";
            ev->id = (unsigned long long)tid;
            if (!vio_ev_long(ht, "phase", &b) ||
                (b != VIO_TOUCH_BEGAN && b != VIO_TOUCH_MOVED && b != VIO_TOUCH_ENDED && b != VIO_TOUCH_CANCELLED)) {
                return "needs a 'phase' of VIO_TOUCH_BEGAN, _MOVED, _ENDED or _CANCELLED";
            }
            if ((b == VIO_TOUCH_BEGAN || b == VIO_TOUCH_MOVED) &&
                (!vio_ev_double(ht, "x", &ev->x) || !vio_ev_double(ht, "y", &ev->y))) {
                return "needs numeric 'x' and 'y'";
            }
            break;
        }
        case VIO_INPUT_EV_PAD_CONNECT: {
            if (!vio_ev_long(ht, "gamepad", &a) || a < 0 || a >= VIO_GAMEPAD_SLOTS) return "needs a 'gamepad' slot between 0 and 15";
            zval *name = zend_hash_str_find(ht, "name", sizeof("name") - 1);
            if (name) {
                if (Z_TYPE_P(name) != IS_STRING) return "'name' must be a string";
                ev->name = zend_string_copy(Z_STR_P(name));
            }
            break;
        }
        case VIO_INPUT_EV_PAD_DISCONNECT:
            if (!vio_ev_long(ht, "gamepad", &a) || a < 0 || a >= VIO_GAMEPAD_SLOTS) return "needs a 'gamepad' slot between 0 and 15";
            break;
        case VIO_INPUT_EV_PAD_BUTTON: {
            if (!vio_ev_long(ht, "gamepad", &a) || a < 0 || a >= VIO_GAMEPAD_SLOTS) return "needs a 'gamepad' slot between 0 and 15";
            if (!vio_ev_long(ht, "button", &b) || b < 0 || b >= VIO_GAMEPAD_BUTTON_COUNT) return "needs a VIO_GAMEPAD_* 'button'";
            zval *pressed = zend_hash_str_find(ht, "pressed", sizeof("pressed") - 1);
            if (!pressed || (Z_TYPE_P(pressed) != IS_TRUE && Z_TYPE_P(pressed) != IS_FALSE && Z_TYPE_P(pressed) != IS_LONG)) {
                return "needs a bool 'pressed'";
            }
            c = zend_is_true(pressed);
            break;
        }
        case VIO_INPUT_EV_PAD_AXIS:
            if (!vio_ev_long(ht, "gamepad", &a) || a < 0 || a >= VIO_GAMEPAD_SLOTS) return "needs a 'gamepad' slot between 0 and 15";
            if (!vio_ev_long(ht, "axis", &b) || b < 0 || b >= VIO_GAMEPAD_AXIS_COUNT) return "needs a VIO_GAMEPAD_AXIS_* 'axis'";
            if (!vio_ev_double(ht, "value", &ev->x)) return "needs a numeric 'value'";
            break;
        case VIO_INPUT_EV_END:
            break;
        default:
            return "has an unknown 'type'";
    }
    ev->a = (int)a;
    ev->b = (int)b;
    ev->c = (int)c;
    return NULL;
}

ZEND_FUNCTION(vio_input_record_start)
{
    zval *ctx_zval;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
    ZEND_PARSE_PARAMETERS_END();

    vio_input_record_start(&Z_VIO_CONTEXT_P(ctx_zval)->input);
}

ZEND_FUNCTION(vio_input_record_stop)
{
    zval *ctx_zval;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
    ZEND_PARSE_PARAMETERS_END();

    vio_input_event_list list;
    vio_input_record_stop(&Z_VIO_CONTEXT_P(ctx_zval)->input, &list);

    array_init_size(return_value, (uint32_t)list.count);
    for (size_t i = 0; i < list.count; i++) {
        zval entry;
        vio_input_event_to_array(&list.items[i], &entry);
        add_next_index_zval(return_value, &entry);
    }
    vio_input_event_list_free(&list);
}

ZEND_FUNCTION(vio_input_replay)
{
    zval *ctx_zval;
    HashTable *events;

    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_ARRAY_HT(events)
    ZEND_PARSE_PARAMETERS_END();

    /* Parse everything before touching the context: a bad entry must not
     * leave a half-started replay behind. */
    vio_input_event_list list = {0};
    uint32_t idx = 0;
    zval *entry;
    ZEND_HASH_FOREACH_VAL(events, entry) {
        vio_input_event ev;
        const char *err = vio_input_event_from_array(entry, &ev);
        if (err) {
            if (ev.name) zend_string_release(ev.name);
            vio_input_event_list_free(&list);
            zend_argument_value_error(2, "entry %u %s", idx, err);
            RETURN_THROWS();
        }
        vio_input_event_list_push(&list, &ev);
        idx++;
    } ZEND_HASH_FOREACH_END();

    vio_input_replay_start(&Z_VIO_CONTEXT_P(ctx_zval)->input, &list);
    vio_input_event_list_free(&list);
}

ZEND_FUNCTION(vio_input_replay_stop)
{
    zval *ctx_zval;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
    ZEND_PARSE_PARAMETERS_END();

    vio_input_replay_stop(&Z_VIO_CONTEXT_P(ctx_zval)->input);
}

ZEND_FUNCTION(vio_input_replaying)
{
    zval *ctx_zval;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
    ZEND_PARSE_PARAMETERS_END();

    RETURN_BOOL(Z_VIO_CONTEXT_P(ctx_zval)->input.replaying);
}

/* ── Headless / Screenshot functions ──────────────────────────────── */

/* Fill out (w*h*4 bytes, top-down RGBA8) with the current frame on ANY backend —
 * the shared source for vio_recorder_capture / vio_stream_push, which used to
 * work on OpenGL only. Backends whose native readback has its own size (D3D11
 * staging, D3D12 capture) are cropped/padded to (w, h); rows outside the source
 * stay black. Returns 0 on success. */
static int vio_capture_rgba(vio_context_object *ctx, int w, int h, unsigned char *out)
{
    size_t size = (size_t)w * h * 4;
    if (!ctx || !ctx->backend || !out || w <= 0 || h <= 0) return -1;

    if (strcmp(ctx->backend->name, "opengl") == 0) {
        if (!ctx->backend->read_pixels) return -1;
        return ctx->backend->read_pixels(ctx->headless_fbo, w, h, out);
    }

#ifdef HAVE_D3D11
    if (strcmp(ctx->backend->name, "d3d11") == 0 && vio_d3d11.initialized) {
        if (!vio_d3d11_resolve_readback() || !vio_d3d11.readback_staging) return -1;
        D3D11_TEXTURE2D_DESC st_desc;
        ID3D11Texture2D_GetDesc(vio_d3d11.readback_staging, &st_desc);
        D3D11_MAPPED_SUBRESOURCE mapped = {0};
        if (FAILED(ID3D11DeviceContext_Map(vio_d3d11.context, (ID3D11Resource *)vio_d3d11.readback_staging,
                                           0, D3D11_MAP_READ, 0, &mapped))) return -1;
        memset(out, 0, size);
        int cw = (int)st_desc.Width < w ? (int)st_desc.Width : w;
        int ch = (int)st_desc.Height < h ? (int)st_desc.Height : h;
        for (int y = 0; y < ch; y++) {
            memcpy(out + (size_t)y * w * 4, (unsigned char *)mapped.pData + (size_t)y * mapped.RowPitch, (size_t)cw * 4);
        }
        ID3D11DeviceContext_Unmap(vio_d3d11.context, (ID3D11Resource *)vio_d3d11.readback_staging, 0);
        return 0;
    }
#endif
#ifdef HAVE_D3D12
    if (strcmp(ctx->backend->name, "d3d12") == 0 && vio_d3d12.initialized) {
        int cap_w = 0, cap_h = 0;
        size_t cap_size = 0;
        unsigned char *pixels = vio_d3d12_capture_frame(&cap_w, &cap_h, &cap_size);
        if (!pixels) return -1;
        memset(out, 0, size);
        int cw = cap_w < w ? cap_w : w;
        int ch = cap_h < h ? cap_h : h;
        for (int y = 0; y < ch; y++) {
            memcpy(out + (size_t)y * w * 4, pixels + (size_t)y * cap_w * 4, (size_t)cw * 4);
        }
        free(pixels);
        return 0;
    }
#endif
#ifdef HAVE_VULKAN
    if (strcmp(ctx->backend->name, "vulkan") == 0 && vio_vk.initialized) {
        return vulkan_read_pixels(w, h, out);
    }
#endif
#ifdef HAVE_METAL
    if (strcmp(ctx->backend->name, "metal") == 0) {
        return vio_metal_read_pixels(w, h, out);
    }
#endif
    /* Generic vtable slot (future backends). */
    if (ctx->backend->read_pixels) {
        return ctx->backend->read_pixels(ctx->headless_fbo, w, h, out);
    }
    return -1;
}

static void vio_read_pixels_impl(vio_context_object *ctx, zval *return_value);

/* vio_read_pixels($ctx | $window): the last frame of the main window or of a VioWindow. */
ZEND_FUNCTION(vio_read_pixels)
{
    zval *ctx_zval;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT(ctx_zval)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = vio_ctx_target(ctx_zval, 1);
    if (!ctx) RETURN_THROWS();
    if (Z_OBJCE_P(ctx_zval) != vio_window_ce) {
        if (ctx->frame_window) {
            php_error_docref(NULL, E_WARNING, "vio_read_pixels: a window's frame is open, read it through the VioWindow");
            RETURN_FALSE;
        }
        vio_read_pixels_impl(ctx, return_value);
        return;
    }
    vio_window_object *w = Z_VIO_WINDOW_P(ctx_zval);
    vio_context_object *owner = vio_window_owner(w);
    if (owner->frame_window == w) {   /* inside the window's own frame */
        vio_read_pixels_impl(owner, return_value);
        return;
    }
    if (owner->in_frame) {
        php_error_docref(NULL, E_WARNING, "vio_read_pixels: another window's frame is open");
        RETURN_FALSE;
    }
    vio_window_enter(owner, w);
    vio_read_pixels_impl(owner, return_value);
    vio_window_leave(owner);
}

static void vio_read_pixels_impl(vio_context_object *ctx, zval *return_value)
{

    if (!ctx->initialized) {
        php_error_docref(NULL, E_WARNING, "Context not initialized");
        RETURN_FALSE;
    }

    /* The live surface, not the creation size (see vio_surface_size). */
    int w = 0, h = 0;
    vio_surface_size(ctx, &w, &h);
    if (w <= 0 || h <= 0) {
        php_error_docref(NULL, E_WARNING, "vio_read_pixels: the window has no framebuffer (minimised?)");
        RETURN_FALSE;
    }

    if (ctx->backend->read_pixels && strcmp(ctx->backend->name, "opengl") == 0) {
        size_t size = (size_t)w * h * 4;
        zend_string *buf = zend_string_alloc(size, 0);
        memset(ZSTR_VAL(buf), 0, size);
        ctx->backend->read_pixels(ctx->headless_fbo, w, h, ZSTR_VAL(buf));
        ZSTR_VAL(buf)[size] = '\0';
        RETURN_NEW_STR(buf);
    }

#ifdef HAVE_D3D11
    if (strcmp(ctx->backend->name, "d3d11") == 0 && vio_d3d11.initialized) {
        /* d3d11_end_frame mirrors the rendered backbuffer into the GPU-local
         * vio_d3d11.readback_mirror. Reading from that mirror avoids the
         * FLIP_DISCARD race where the live RTV has undefined content after
         * Present().
         *
         * vio_d3d11_resolve_readback() does the (PCIe-crossing) mirror->staging
         * copy HERE, on demand — the per-frame path deliberately does not, so a
         * frame nobody reads costs no CPU transfer.
         *
         * If no end_frame has run yet (pre-first-end call from headless tests
         * that read before any vio_end), there is no mirror; fall back to a
         * one-shot copy from the live RTV — still valid at that point, because
         * nothing has been presented. */
        ID3D11Texture2D *staging = NULL;
        ID3D11Texture2D *one_shot = NULL;

        if (vio_d3d11_resolve_readback()) {
            staging = vio_d3d11.readback_staging;
        }

        if (!staging) {
            ID3D11DeviceContext_Flush(vio_d3d11.context);

            ID3D11Texture2D *back_buf = NULL;
            if (vio_d3d11.current_rtv) {
                ID3D11Resource *rtv_res = NULL;
                ID3D11RenderTargetView_GetResource(vio_d3d11.current_rtv, &rtv_res);
                if (rtv_res) {
                    ID3D11Resource_QueryInterface(rtv_res, &IID_ID3D11Texture2D, (void **)&back_buf);
                    ID3D11Resource_Release(rtv_res);
                }
            }
            if (!back_buf) {
                php_error_docref(NULL, E_WARNING, "vio_read_pixels: Failed to get RTV texture");
                RETURN_FALSE;
            }

            D3D11_TEXTURE2D_DESC bb_desc;
            ID3D11Texture2D_GetDesc(back_buf, &bb_desc);

            D3D11_TEXTURE2D_DESC staging_desc = bb_desc;
            staging_desc.Usage = D3D11_USAGE_STAGING;
            staging_desc.BindFlags = 0;
            staging_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            staging_desc.MiscFlags = 0;

            HRESULT hr = ID3D11Device_CreateTexture2D(vio_d3d11.device, &staging_desc, NULL, &one_shot);
            if (FAILED(hr)) {
                ID3D11Texture2D_Release(back_buf);
                php_error_docref(NULL, E_WARNING, "vio_read_pixels: Failed to create staging texture");
                RETURN_FALSE;
            }

            ID3D11DeviceContext_CopyResource(vio_d3d11.context,
                                              (ID3D11Resource *)one_shot,
                                              (ID3D11Resource *)back_buf);
            ID3D11Texture2D_Release(back_buf);
            staging = one_shot;
        }

        D3D11_TEXTURE2D_DESC st_desc;
        ID3D11Texture2D_GetDesc(staging, &st_desc);

        D3D11_MAPPED_SUBRESOURCE mapped = {0};
        HRESULT hr = ID3D11DeviceContext_Map(vio_d3d11.context, (ID3D11Resource *)staging,
                                              0, D3D11_MAP_READ, 0, &mapped);
        if (FAILED(hr)) {
            if (one_shot) ID3D11Texture2D_Release(one_shot);
            php_error_docref(NULL, E_WARNING, "vio_read_pixels: Failed to map staging texture");
            RETURN_FALSE;
        }

        w = (int)st_desc.Width;
        h = (int)st_desc.Height;
        size_t out_size = (size_t)w * h * 4;
        zend_string *buf = zend_string_alloc(out_size, 0);
        unsigned char *dst = (unsigned char *)ZSTR_VAL(buf);
        unsigned char *src = (unsigned char *)mapped.pData;

        for (int y = 0; y < h; y++) {
            memcpy(dst + y * w * 4, src + y * mapped.RowPitch, w * 4);
            if (vio_d3d11.swapchain_format == DXGI_FORMAT_R10G10B10A2_UNORM) {
                vio_rt_rgb10a2_to_rgba8_inplace((unsigned char *)dst + y * w * 4, (size_t)w);
            }
        }
        ZSTR_VAL(buf)[out_size] = '\0';

        ID3D11DeviceContext_Unmap(vio_d3d11.context, (ID3D11Resource *)staging, 0);
        if (one_shot) ID3D11Texture2D_Release(one_shot);

        RETURN_NEW_STR(buf);
    }
#endif

#ifdef HAVE_D3D12
    if (strcmp(ctx->backend->name, "d3d12") == 0 && vio_d3d12.initialized) {
        /* vio_d3d12_capture_frame handles BOTH the mid-frame case (screenshot
         * taken after vio_draw_3d but before vio_end — it flushes/re-opens the
         * live frame command list and reads the buffer being drawn this frame)
         * and the post-present case (reads the last presented buffer). Size is
         * taken from the live swapchain resource, so it tracks window resize. */
        int cap_w = 0, cap_h = 0;
        size_t cap_size = 0;
        unsigned char *pixels = vio_d3d12_capture_frame(&cap_w, &cap_h, &cap_size);
        if (!pixels) {
            php_error_docref(NULL, E_WARNING, "vio_read_pixels: D3D12 capture failed");
            RETURN_FALSE;
        }

        zend_string *buf = zend_string_alloc(cap_size, 0);
        memcpy(ZSTR_VAL(buf), pixels, cap_size);
        ZSTR_VAL(buf)[cap_size] = '\0';
        free(pixels);

        RETURN_NEW_STR(buf);
    }
#endif

#ifdef HAVE_VULKAN
    if (strcmp(ctx->backend->name, "vulkan") == 0 && vio_vk.initialized) {
        /* vulkan_read_pixels RE-ACQUIRES a swapchain image (NOT
         * swapchain_images[current_image_index] directly — that just-presented
         * image is owned by the presentation engine and reading it would be a
         * WRITE_AFTER_PRESENT sync hazard) and reads that image back as TOP-DOWN
         * RGBA8, swizzling the B8G8R8A8_UNORM swapchain to R,G,B,A so the bytes
         * match the D3D12 R8G8B8A8_UNORM readback for an apples-to-apples golden
         * compare. It honors the buffer row stride and the caller's w/h (writes
         * only the overlapping region, never overruns).
         *
         * m3 — INTENDED USE is stable/screenshot capture (golden tests, the
         * splash screenshot). The re-acquired buffer holds the most-recent
         * render of that swapchain image; with FIFO/vsync and a static scene
         * that is the just-presented content, but for an ANIMATING scene with
         * >=3 swapchain images the acquired buffer may be 1-2 frames stale.
         * Call this after rendering a steady frame, not as a per-frame capture. */
        size_t size = (size_t)w * h * 4;
        zend_string *buf = zend_string_alloc(size, 0);
        /* Only the overlap with the swapchain image is written; a frame caught
         * mid-resize must not hand out uninitialised memory for the rest. */
        memset(ZSTR_VAL(buf), 0, size);
        ZSTR_VAL(buf)[size] = '\0';

        if (vulkan_read_pixels(w, h, (unsigned char *)ZSTR_VAL(buf)) == 0) {
            RETURN_NEW_STR(buf);
        }
        zend_string_release(buf);
        php_error_docref(NULL, E_WARNING, "vio_read_pixels: Vulkan readback failed");
        RETURN_FALSE;
    }
#endif

#ifdef HAVE_METAL
    if (strcmp(ctx->backend->name, "metal") == 0) {
        size_t size = (size_t)w * h * 4;
        zend_string *buf = zend_string_alloc(size, 0);
        memset(ZSTR_VAL(buf), 0, size);
        ZSTR_VAL(buf)[size] = '\0';

        if (vio_metal_read_pixels(w, h, (unsigned char *)ZSTR_VAL(buf)) == 0) {
            RETURN_NEW_STR(buf);
        }
        zend_string_release(buf);
        php_error_docref(NULL, E_WARNING, "vio_read_pixels: Metal readback failed");
        RETURN_FALSE;
    }
#endif

    php_error_docref(NULL, E_WARNING, "vio_read_pixels: unsupported backend");
    RETURN_FALSE;
}

ZEND_FUNCTION(vio_save_screenshot)
{
    zval *ctx_zval;
    char *path;
    size_t path_len;

    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_STRING(path, path_len)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);

    if (!ctx->initialized) {
        php_error_docref(NULL, E_WARNING, "Context not initialized");
        RETURN_FALSE;
    }

    /* The live surface, not the creation size (see vio_surface_size). */
    int w = 0, h = 0;
    vio_surface_size(ctx, &w, &h);
    if (w <= 0 || h <= 0) {
        php_error_docref(NULL, E_WARNING, "vio_save_screenshot: the window has no framebuffer (minimised?)");
        RETURN_FALSE;
    }

    if (ctx->backend->read_pixels && strcmp(ctx->backend->name, "opengl") == 0) {
        size_t size = (size_t)w * h * 4;
        unsigned char *pixels = ecalloc(size, 1);
        ctx->backend->read_pixels(ctx->headless_fbo, w, h, pixels);
        int ok = stbi_write_png(path, w, h, 4, pixels, w * 4);
        efree(pixels);
        RETURN_BOOL(ok);
    }

#ifdef HAVE_METAL
    if (strcmp(ctx->backend->name, "metal") == 0) {
        RETURN_BOOL(vio_metal_save_screenshot(path, w, h) == 0);
    }
#endif

#ifdef HAVE_D3D12
    if (strcmp(ctx->backend->name, "d3d12") == 0 && vio_d3d12.initialized) {
        /* Capture directly so the PNG gets the TRUE captured dimensions.
         * vio_d3d12_capture_frame returns top-down RGBA8 at the live swapchain
         * resolution, which is right even in the frame a resize happens in. */
        int cap_w = 0, cap_h = 0;
        size_t cap_size = 0;
        unsigned char *pixels = vio_d3d12_capture_frame(&cap_w, &cap_h, &cap_size);
        if (!pixels) {
            php_error_docref(NULL, E_WARNING, "vio_save_screenshot: D3D12 capture failed");
            RETURN_FALSE;
        }
        int ok = stbi_write_png(path, cap_w, cap_h, 4, pixels, cap_w * 4);
        free(pixels);
        RETURN_BOOL(ok);
    }
#endif

#if defined(HAVE_D3D11) || defined(HAVE_VULKAN)
    {
        /* Fallback for backends whose readback lives in vio_read_pixels:
         * delegate to it and write PNG, avoiding duplicate readback logic.
         * vio_read_pixels returns TOP-DOWN RGBA8 for all of these (D3D11/D3D12
         * R8G8B8A8_UNORM, Vulkan B8G8R8A8_UNORM swizzled to RGBA), which is
         * exactly what stbi_write_png(..., 4, pixels, w*4) expects. */
        int is_delegated = 0;
#ifdef HAVE_D3D11
        if (strcmp(ctx->backend->name, "d3d11") == 0) is_delegated = 1;
#endif
        /* D3D12 handled above with the live capture dimensions. */
#ifdef HAVE_VULKAN
        if (strcmp(ctx->backend->name, "vulkan") == 0 && vio_vk.initialized) is_delegated = 1;
#endif
        if (is_delegated) {
            zval retval, func_name, args[1];
            ZVAL_UNDEF(&retval);
            ZVAL_STRING(&func_name, "vio_read_pixels");
            ZVAL_COPY(&args[0], ctx_zval);

            int rc = call_user_function(NULL, NULL, &func_name, &retval, 1, args);
            int ok = 0;
            if (rc == SUCCESS && Z_TYPE(retval) == IS_STRING) {
                /* D3D11 reads back at its staging texture's size, which can
                 * trail the surface for a frame while a resize settles. The
                 * PNG writer walks w*h*4 bytes, so a buffer of any other length
                 * is refused rather than read past its end. */
                if (Z_STRLEN(retval) == (size_t)w * h * 4) {
                    const unsigned char *pixels = (const unsigned char *)Z_STRVAL(retval);
                    ok = stbi_write_png(path, w, h, 4, pixels, w * 4);
                } else {
                    php_error_docref(NULL, E_WARNING,
                        "vio_save_screenshot: readback is %zu pixels, the %dx%d surface has %d; try again once the resize settles",
                        Z_STRLEN(retval) / 4, w, h, w * h);
                }
            }

            zval_ptr_dtor(&func_name);
            zval_ptr_dtor(&args[0]);
            zval_ptr_dtor(&retval);
            RETURN_BOOL(ok);
        }
    }
#endif

    php_error_docref(NULL, E_WARNING, "vio_save_screenshot: unsupported backend");
    RETURN_FALSE;
}

/* ── GPU / system memory info ─────────────────────────────────────── */

/* Total physical system RAM in bytes, backend-independent. Returns 0 if the
 * platform query fails. Mirrors the per-OS ifdef structure used in
 * src/vio_thermal.c (__APPLE__ / __linux__ / _WIN32). */
static uint64_t vio_query_total_ram_bytes(void)
{
#if defined(_WIN32)
    MEMORYSTATUSEX statex;
    statex.dwLength = sizeof(statex);
    if (GlobalMemoryStatusEx(&statex)) {
        return (uint64_t)statex.ullTotalPhys;
    }
    return 0;
#elif defined(__APPLE__)
    uint64_t mem = 0;
    size_t len = sizeof(mem);
    if (sysctlbyname("hw.memsize", &mem, &len, NULL, 0) == 0) {
        return mem;
    }
    return 0;
#elif defined(__linux__)
    long pages = sysconf(_SC_PHYS_PAGES);
    long page_size = sysconf(_SC_PAGE_SIZE);
    if (pages > 0 && page_size > 0) {
        return (uint64_t)pages * (uint64_t)page_size;
    }
    return 0;
#else
    return 0;
#endif
}

ZEND_FUNCTION(vio_gpu_info)
{
    ZEND_PARSE_PARAMETERS_NONE();

    const char *gpu_name = "";
    uint64_t    vram_bytes = 0;

    /* The adapter of whichever backend has a device open (backends shut down
     * with their last context, so only live ones answer). */
    for (int i = 0; i < vio_backend_count(); i++) {
        const vio_backend *b = vio_find_backend(vio_get_backend_name(i));
        const char *name = NULL;
        uint64_t vram = 0;
        if (!b || !b->gpu_info) continue;
        b->gpu_info(&name, &vram);
        if (name && name[0]) { gpu_name = name; vram_bytes = vram; break; }
    }

    uint64_t ram_bytes = vio_query_total_ram_bytes();

    array_init(return_value);
    add_assoc_string(return_value, "name", (char *)gpu_name);
    add_assoc_long(return_value, "vram_bytes", (zend_long)vram_bytes);
    add_assoc_long(return_value, "ram_bytes", (zend_long)ram_bytes);
}

/* GPU time of the last completed frame in ms (GAP-PHASE5 Block 3), -1.0 when the
 * backend has no timestamps or no frame has finished yet. The value trails the
 * CPU by one to two frames (the ring is read once the frame's fence passed). */
ZEND_FUNCTION(vio_gpu_frame_time)
{
    zval *ctx_zval;
    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
    ZEND_PARSE_PARAMETERS_END();
    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    if (!ctx->initialized || !ctx->backend || !ctx->backend->gpu_frame_time) {
        RETURN_DOUBLE(-1.0);
    }
    RETURN_DOUBLE(ctx->backend->gpu_frame_time());
}

/* Named GPU timestamps (OPEN-ITEMS-PLAN A19): a mark closes the section that
 * began at the previous mark (or at the frame start). */
static int vio_has_gpu_marks(vio_context_object *ctx)
{
    return ctx->initialized && ctx->backend && ctx->backend->gpu_mark && ctx->backend->gpu_marks
        && ctx->backend->supports_feature && ctx->backend->supports_feature(VIO_FEATURE_GPU_TIMESTAMP);
}

ZEND_FUNCTION(vio_gpu_timestamp)
{
    zval *ctx_zval;
    zend_string *name;
    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_STR(name)
    ZEND_PARSE_PARAMETERS_END();
    if (ZSTR_LEN(name) == 0 || ZSTR_LEN(name) >= VIO_GPU_MARK_NAME_MAX || memchr(ZSTR_VAL(name), 0, ZSTR_LEN(name))) {
        zend_argument_value_error(2, "must be 1 to %d bytes without NUL", VIO_GPU_MARK_NAME_MAX - 1);
        RETURN_THROWS();
    }
    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    if (!vio_has_gpu_marks(ctx)) RETURN_FALSE;
    RETURN_BOOL(ctx->backend->gpu_mark(ZSTR_VAL(name)) != 0);
}

ZEND_FUNCTION(vio_gpu_timings)
{
    zval *ctx_zval;
    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
    ZEND_PARSE_PARAMETERS_END();
    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    if (!vio_has_gpu_marks(ctx)) RETURN_FALSE;
    array_init(return_value);
    const vio_gpu_mark_result *r = ctx->backend->gpu_marks();
    if (!r) return;
    for (int i = 0; i < r->count && i < VIO_GPU_MARKS_MAX; i++) {
        /* A name used twice in a frame adds up. */
        zval *prev = zend_hash_str_find(Z_ARRVAL_P(return_value), r->name[i], strlen(r->name[i]));
        if (prev) ZVAL_DOUBLE(prev, Z_DVAL_P(prev) + r->ms[i]);
        else add_assoc_double(return_value, r->name[i], r->ms[i]);
    }
}

/* Shader-cache counters (GAP-PHASE5 Block 4): ['dir' => string|null, 'hits' => n,
 * 'misses' => n, 'stores' => n], cumulative for the process. */
ZEND_FUNCTION(vio_shader_cache_stats)
{
    ZEND_PARSE_PARAMETERS_NONE();
    long hits = 0, misses = 0, stores = 0;
    vio_shader_cache_stats(&hits, &misses, &stores);
    const char *dir = vio_shader_cache_dir();
    array_init(return_value);
    if (dir) add_assoc_string(return_value, "dir", (char *)dir); else add_assoc_null(return_value, "dir");
    add_assoc_long(return_value, "hits", (zend_long)hits);
    add_assoc_long(return_value, "misses", (zend_long)misses);
    add_assoc_long(return_value, "stores", (zend_long)stores);
    add_assoc_long(return_value, "translations", (zend_long)vio_translations());
}

/* Presentation facts (GAP-PHASE5 Block 5): ['buffer_count', 'frame_latency',
 * 'waitable', 'hdr_output', 'format']. */
ZEND_FUNCTION(vio_swapchain_info)
{
    zval *ctx_zval;
    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
    ZEND_PARSE_PARAMETERS_END();
    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    vio_swapchain_info info = {0};
    if (ctx->initialized && ctx->backend && ctx->backend->swapchain_info) {
        ctx->backend->swapchain_info(&info);
    }
    array_init(return_value);
    add_assoc_long(return_value, "buffer_count", info.buffer_count);
    add_assoc_long(return_value, "frame_latency", info.frame_latency);
    add_assoc_bool(return_value, "waitable", info.waitable ? 1 : 0);
    add_assoc_bool(return_value, "hdr_output", info.hdr_output ? 1 : 0);
    add_assoc_long(return_value, "format", info.format);
    add_assoc_long(return_value, "shader_model", info.shader_model);
    add_assoc_bool(return_value, "hdr_composite", info.hdr_composite ? 1 : 0);
    add_assoc_long(return_value, "shader_model_version", info.shader_model_version);
    add_assoc_long(return_value, "agility_sdk", info.agility_sdk);
}

/* vio_texture_index(): the texture's slot in the context's bindless table
 * (BINDLESS-PLAN.md). The first call takes a slot and a reference; later calls
 * return the same slot. */
/* What a VioTexture / VioCubemap enters the bindless table as: its kind and the
 * handle bindless_set takes. 0 when it cannot enter. */
static int vio_bindless_entry(zend_object *obj, int *kind, void **handle)
{
    if (obj->ce == vio_texture_ce) {
        vio_texture_object *t = vio_texture_from_obj(obj);
        if (!t->valid || !t->backend_texture || t->is_3d || t->borrowed) return 0;
        *kind = t->layers > 1 ? VIO_BINDLESS_KIND_ARRAY : VIO_BINDLESS_KIND_2D;
        *handle = t->backend_texture;
        return 1;
    }
    if (obj->ce == vio_cubemap_ce) {
        vio_cubemap_object *cm = vio_cubemap_from_obj(obj);
        if (!cm->valid || cm->borrowed) return 0;
        *kind = VIO_BINDLESS_KIND_CUBE;
        *handle = cm;
        return 1;
    }
    return 0;
}

ZEND_FUNCTION(vio_texture_index)
{
    zval *ctx_zval;
    zend_object *tex_obj;
    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_OBJ(tex_obj)
    ZEND_PARSE_PARAMETERS_END();
    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    if (tex_obj->ce != vio_texture_ce && tex_obj->ce != vio_cubemap_ce) {
        zend_argument_type_error(2, "must be of type VioTexture|VioCubemap, %s given", ZSTR_VAL(tex_obj->ce->name));
        RETURN_THROWS();
    }
    if (!ctx->initialized || !ctx->backend || !ctx->backend->bindless_set
        || !(ctx->backend->supports_feature && ctx->backend->supports_feature(VIO_FEATURE_BINDLESS))) {
        php_error_docref(NULL, E_WARNING, "vio_texture_index: backend has no bindless textures (VIO_FEATURE_BINDLESS = 0)");
        RETURN_FALSE;
    }
    int kind = 0;
    void *handle = NULL;
    if (!vio_bindless_entry(tex_obj, &kind, &handle)) {
        php_error_docref(NULL, E_WARNING, "vio_texture_index: only 2D textures, texture arrays and cubemaps of their own can enter the table");
        RETURN_FALSE;
    }
    for (int i = 0; i < ctx->bindless_count; i++) {
        if (ctx->bindless[i] == tex_obj && !ctx->bindless_retire[i]) RETURN_LONG(i);
    }
    if (!ctx->bindless_free_count && ctx->bindless_count >= VIO_BINDLESS_MAX) {
        php_error_docref(NULL, E_WARNING, "vio_texture_index: the table is full (%d textures)", VIO_BINDLESS_MAX);
        RETURN_FALSE;
    }
    if (!ctx->bindless) {
        ctx->bindless = ecalloc(VIO_BINDLESS_MAX, sizeof(zend_object *));
        ctx->bindless_retire = ecalloc(VIO_BINDLESS_MAX, sizeof(unsigned int));
        ctx->bindless_free = ecalloc(VIO_BINDLESS_MAX, sizeof(int));
        ctx->bindless_kind = ecalloc(VIO_BINDLESS_MAX, 1);
    }
    /* Retired slots first (vio_bindless_retire); they hold a null entry. */
    int reuse = ctx->bindless_free_count > 0;
    int slot = reuse ? ctx->bindless_free[ctx->bindless_free_count - 1] : ctx->bindless_count;
    if (ctx->backend->bindless_set(slot, handle, kind) != 0) {
        php_error_docref(NULL, E_WARNING, "vio_texture_index: the backend could not add the texture");
        RETURN_FALSE;
    }
    GC_ADDREF(tex_obj);
    ctx->bindless[slot] = tex_obj;
    ctx->bindless_kind[slot] = (unsigned char)kind;
    if (reuse) ctx->bindless_free_count--;
    else ctx->bindless_count++;
    RETURN_LONG(slot);
}

/* Free the slot of a texture (BINDLESS-PLAN 4b). Frames already recorded may still
 * read it, so the entry and the texture stay until VIO_BINDLESS_RETIRE_FRAMES
 * more vio_begin calls (vio_bindless_retire); then the slot is cleared and reused. */
ZEND_FUNCTION(vio_texture_release_index)
{
    zval *ctx_zval;
    zend_object *tex_obj;
    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_OBJ(tex_obj)
    ZEND_PARSE_PARAMETERS_END();
    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    if (tex_obj->ce != vio_texture_ce && tex_obj->ce != vio_cubemap_ce) {
        zend_argument_type_error(2, "must be of type VioTexture|VioCubemap, %s given", ZSTR_VAL(tex_obj->ce->name));
        RETURN_THROWS();
    }
    if (!ctx->initialized || !ctx->bindless) RETURN_FALSE;
    for (int i = 0; i < ctx->bindless_count; i++) {
        if (ctx->bindless[i] == tex_obj && !ctx->bindless_retire[i]) {
            ctx->bindless_retire[i] = ctx->frame_no + VIO_BINDLESS_RETIRE_FRAMES;
            RETURN_TRUE;
        }
    }
    RETURN_FALSE;
}

/* ── Sampler feedback (VIO_FEATURE_SAMPLER_FEEDBACK) ───────────────────── */

/* Two paths (OPEN-ITEMS-PLAN A15): the hardware map (D3D12 FeedbackTexture2D from
 * an HLSL override) and the GLSL map that vio_write_feedback() of
 * VIO_SAMPLER_FEEDBACK_GLSL fills through fragment storage binding 3. The
 * functions drive whichever the backend has; read merges both (min per region).
 * Bit 0 = hardware, bit 1 = GLSL; 0 warns. */
#define VIO_FB_BINDING 3
static const char vio_fb_glsl[] =
    "layout(std430, binding = 3) buffer VioFeedbackMap { uint vio_fb_info[4]; uint vio_fb[]; } vio_fbm;\n"
    "void vio_write_feedback(sampler2D s, vec2 uv) {\n"
    "    uint rx = vio_fbm.vio_fb_info[0], ry = vio_fbm.vio_fb_info[1];\n"
    "    int region = int(vio_fbm.vio_fb_info[2]);\n"
    "    if (rx == 0u || region <= 0) return;\n"
    "    vec2 size = vec2(textureSize(s, 0));\n"
    "    uint mip = uint(max(floor(textureQueryLod(s, uv).x), 0.0));\n"
    "    ivec2 t = clamp(ivec2(fract(uv) * size) / region, ivec2(0), ivec2(int(rx) - 1, int(ry) - 1));\n"
    "    atomicMin(vio_fbm.vio_fb[uint(t.y) * rx + uint(t.x)], mip);\n"
    "}\n";

static int vio_sampler_feedback_ready(vio_context_object *ctx, const char *fn, int has_slot)
{
    int paths = 0;
    if (ctx->initialized && ctx->backend && ctx->backend->supports_feature) {
        if (has_slot && ctx->backend->supports_feature(VIO_FEATURE_SAMPLER_FEEDBACK)) paths |= 1;
        if (ctx->backend->supports_feature(VIO_FEATURE_SAMPLER_FEEDBACK_GLSL) && ctx->backend->bind_fragment_storage
            && ctx->backend->create_buffer && ctx->backend->update_buffer && ctx->backend->read_buffer) paths |= 2;
    }
    if (!paths) php_error_docref(NULL, E_WARNING, "%s: backend has no sampler feedback "
                                 "(VIO_FEATURE_SAMPLER_FEEDBACK = VIO_FEATURE_SAMPLER_FEEDBACK_GLSL = 0)", fn);
    return paths;
}

/* The hardware path's region: the largest power of two <= half the shorter
 * side, 4..128 texels. */
static int vio_fb_region(int w, int h)
{
    int half = (w < h ? w : h) / 2, r = 4;
    while (r * 2 <= half && r < 128) r *= 2;
    return r;
}

/* Reset (creating it on first use) the texture's GLSL map to "never sampled". */
static int vio_fb_emul_reset(vio_context_object *ctx, vio_texture_object *tex)
{
    int region = vio_fb_region(tex->width, tex->height);
    int rx = (tex->width + region - 1) / region, ry = (tex->height + region - 1) / region;
    size_t n = 4 + (size_t)rx * (size_t)ry;
    uint32_t *init = emalloc(n * sizeof(uint32_t));
    init[0] = (uint32_t)rx; init[1] = (uint32_t)ry; init[2] = (uint32_t)region; init[3] = 0;
    for (size_t i = 4; i < n; i++) init[i] = 0xFFFFFFFFu;
    int rc = 0;
    if (!tex->fb_emul) {
        vio_buffer_desc d;
        memset(&d, 0, sizeof(d));
        d.type = VIO_BUFFER_STORAGE;
        d.data = init;
        d.size = n * sizeof(uint32_t);
        d.stride = 4;
        tex->fb_emul = ctx->backend->create_buffer(&d);
        if (!tex->fb_emul) rc = -1;
        tex->fb_rx = rx; tex->fb_ry = ry; tex->fb_region = region;
    } else {
        /* Draws in flight may still write it: a read waits for them first. */
        uint32_t probe[4];
        ctx->backend->read_buffer(tex->fb_emul, probe, sizeof(probe));
        ctx->backend->update_buffer(tex->fb_emul, init, n * sizeof(uint32_t), 0);
    }
    efree(init);
    return rc;
}

static int vio_sampler_feedback_texture_ok(vio_texture_object *tex, const char *fn)
{
    if (!tex->valid || (!tex->backend_texture && !tex->texture_id) || tex->is_3d || tex->layers > 1 || tex->borrowed) {
        php_error_docref(NULL, E_WARNING, "%s: sampler feedback needs a plain 2D texture", fn);
        return 0;
    }
    return 1;
}

/* Bind the texture's MinMip feedback map (u0, space2) for the following draws;
 * null unbinds. The map is created on the first bind. */
ZEND_FUNCTION(vio_sampler_feedback_bind)
{
    zval *ctx_zval, *tex_zval = NULL;
    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_OBJECT_OF_CLASS_OR_NULL(tex_zval, vio_texture_ce)
    ZEND_PARSE_PARAMETERS_END();
    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    int paths = vio_sampler_feedback_ready(ctx, "vio_sampler_feedback_bind", ctx->backend && ctx->backend->sampler_feedback_bind);
    if (!paths) RETURN_FALSE;
    vio_texture_object *tex = NULL;
    if (tex_zval) {
        tex = Z_VIO_TEXTURE_P(tex_zval);
        if (!vio_sampler_feedback_texture_ok(tex, "vio_sampler_feedback_bind")) RETURN_FALSE;
    }
    int ok = 1;
    if (paths & 1) ok = ctx->backend->sampler_feedback_bind(tex ? tex->backend_texture : NULL) == 0;
    if (paths & 2) {
        if (tex && !tex->fb_emul && vio_fb_emul_reset(ctx, tex) != 0) RETURN_FALSE;
        /* Binding 3 carries the map now (a buffer bound there before is dropped). */
        if (ctx->frag_storage[VIO_FB_BINDING]) {
            OBJ_RELEASE(ctx->frag_storage[VIO_FB_BINDING]);
            ctx->frag_storage[VIO_FB_BINDING] = NULL;
        }
        if (ctx->backend->bind_fragment_storage(tex ? tex->fb_emul : NULL, VIO_FB_BINDING) != 0) ok = 0;
        zend_object *old = ctx->fb_texture;
        if (tex) GC_ADDREF(&tex->std);
        ctx->fb_texture = tex ? &tex->std : NULL;
        if (old) OBJ_RELEASE(old);
    }
    RETURN_BOOL(ok);
}

/* Decode the feedback map: ['regions_x', 'regions_y', 'region' (mip-0 texels per
 * region edge), 'min_mip' => list<int|null> row by row, null = never sampled]. */
ZEND_FUNCTION(vio_sampler_feedback_read)
{
    zval *ctx_zval, *tex_zval;
    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_OBJECT_OF_CLASS(tex_zval, vio_texture_ce)
    ZEND_PARSE_PARAMETERS_END();
    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    vio_texture_object *tex = Z_VIO_TEXTURE_P(tex_zval);
    int paths = vio_sampler_feedback_ready(ctx, "vio_sampler_feedback_read", ctx->backend && ctx->backend->sampler_feedback_read);
    if (!paths) RETURN_FALSE;
    if (!vio_sampler_feedback_texture_ok(tex, "vio_sampler_feedback_read")) RETURN_FALSE;
    unsigned char *mips = NULL;
    int rx = 0, ry = 0, region = 0;
    if ((paths & 1) && (ctx->backend->sampler_feedback_read(tex->backend_texture, &mips, &rx, &ry, &region) != 0 || !mips)) {
        free(mips);
        mips = NULL;
    }
    if ((paths & 2) && tex->fb_emul) {
        size_t n = 4 + (size_t)tex->fb_rx * (size_t)tex->fb_ry;
        uint32_t *m = emalloc(n * sizeof(uint32_t));
        if (ctx->backend->read_buffer(tex->fb_emul, m, n * sizeof(uint32_t)) == n * sizeof(uint32_t)) {
            if (!mips) {
                rx = tex->fb_rx; ry = tex->fb_ry; region = tex->fb_region;
                mips = malloc((size_t)rx * (size_t)ry);
                if (mips) memset(mips, 0xFF, (size_t)rx * (size_t)ry);
            }
            if (mips && rx == tex->fb_rx && ry == tex->fb_ry) {
                for (int i = 0; i < rx * ry; i++) if (m[4 + i] < 0xFF && m[4 + i] < mips[i]) mips[i] = (unsigned char)m[4 + i];
            }
        }
        efree(m);
    }
    if (!mips) {
        php_error_docref(NULL, E_WARNING, "vio_sampler_feedback_read: the texture has no feedback map (bind or clear it first)");
        RETURN_FALSE;
    }
    array_init(return_value);
    add_assoc_long(return_value, "regions_x", rx);
    add_assoc_long(return_value, "regions_y", ry);
    add_assoc_long(return_value, "region", region);
    zval list;
    array_init_size(&list, (uint32_t)(rx * ry));
    for (int i = 0; i < rx * ry; i++) {
        if (mips[i] == 0xFF) add_next_index_null(&list);
        else add_next_index_long(&list, mips[i]);
    }
    add_assoc_zval(return_value, "min_mip", &list);
    free(mips);
}

/* Reset the texture's feedback map to "never sampled" (creates it if needed). */
ZEND_FUNCTION(vio_sampler_feedback_clear)
{
    zval *ctx_zval, *tex_zval;
    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_OBJECT_OF_CLASS(tex_zval, vio_texture_ce)
    ZEND_PARSE_PARAMETERS_END();
    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    vio_texture_object *tex = Z_VIO_TEXTURE_P(tex_zval);
    int paths = vio_sampler_feedback_ready(ctx, "vio_sampler_feedback_clear", ctx->backend && ctx->backend->sampler_feedback_clear);
    if (!paths) RETURN_FALSE;
    if (!vio_sampler_feedback_texture_ok(tex, "vio_sampler_feedback_clear")) RETURN_FALSE;
    int ok = 1;
    if (paths & 1) ok = ctx->backend->sampler_feedback_clear(tex->backend_texture) == 0;
    if ((paths & 2) && vio_fb_emul_reset(ctx, tex) != 0) ok = 0;
    RETURN_BOOL(ok);
}

ZEND_FUNCTION(vio_backend_info)
{
    zval *ctx_zval;
    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
    ZEND_PARSE_PARAMETERS_END();
    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    vio_backend_description d;
    memset(&d, 0, sizeof(d));
    if (!ctx->initialized || !ctx->backend || !ctx->backend->describe || ctx->backend->describe(&d) != 0) {
        RETURN_FALSE;
    }
    array_init(return_value);
    add_assoc_string(return_value, "backend", (char *)ctx->backend->name);
    add_assoc_string(return_value, "api", (char *)(d.api ? d.api : ""));
    add_assoc_string(return_value, "device", (char *)(d.device ? d.device : ""));
    add_assoc_string(return_value, "shading_language", (char *)(d.shading_language ? d.shading_language : ""));
    add_assoc_long(return_value, "shading_language_version", d.shading_language_version);
    add_assoc_long(return_value, "shading_language_max", d.shading_language_max);
    zval families;
    array_init(&families);
    for (int i = 0; i < d.family_count && i < VIO_BACKEND_INFO_MAX_FAMILIES; i++) {
        if (d.families[i]) add_next_index_string(&families, (char *)d.families[i]);
    }
    add_assoc_zval(return_value, "families", &families);
    zval caps;
    array_init(&caps);
    for (int i = 0; i < d.cap_count && i < VIO_BACKEND_INFO_MAX_CAPS; i++) {
        if (d.cap_names[i]) add_assoc_bool(&caps, (char *)d.cap_names[i], d.cap_values[i] ? 1 : 0);
    }
    add_assoc_zval(return_value, "caps", &caps);
    add_assoc_long(return_value, "vendor_id", (zend_long)d.vendor_id);
    add_assoc_string(return_value, "vendor", (char *)vio_vendor_name(d.vendor_id));
    add_assoc_string(return_value, "driver", (char *)(d.driver ? d.driver : ""));
    add_assoc_string(return_value, "device_type", (char *)(d.device_type ? d.device_type : "unknown"));
    add_assoc_long(return_value, "vram_bytes", (zend_long)d.vram_bytes);
    /* Conventions the engine must know (one place instead of per-backend checks):
     * row 0 of a target, and whether GLSL clip z is remapped - with it the depth
     * buffer holds (ndc_z + 1) / 2 on every backend. */
    zval conv;
    array_init(&conv);
    add_assoc_bool(&conv, "rt_origin_top", ctx->backend->rt_origin_top ? 1 : 0);
    add_assoc_bool(&conv, "clip_z_remap", ctx->backend->clip_z_remap ? 1 : 0);
    add_assoc_string(&conv, "depth_stored", "(ndc_z + 1) / 2");
    add_assoc_zval(return_value, "conventions", &conv);
    /* Texture units per stage (SAMPLER-LIMITS-PLAN): the backend's own limits,
     * every unit may sample regular or comparing. 'textures' / 'sampler_states'
     * are the raw per-stage limits, 'total' the units (the smaller of the two). */
    zval smp;
    array_init(&smp);
    add_assoc_long(&smp, "total", ctx->texture_units);
    add_assoc_long(&smp, "regular", ctx->texture_units);
    add_assoc_long(&smp, "comparison", ctx->texture_units);
    add_assoc_long(&smp, "comparison_base", 0);
    add_assoc_long(&smp, "textures", ctx->texture_limit);
    add_assoc_long(&smp, "sampler_states", ctx->sampler_limit);
    add_assoc_zval(return_value, "samplers", &smp);
    add_assoc_string(return_value, "selected_by", (char *)(ctx->selected_by ? ctx->selected_by : "explicit"));
    zval cand;
    if (ctx->candidates) ZVAL_ARR(&cand, zend_array_dup(ctx->candidates));
    else array_init(&cand);
    add_assoc_zval(return_value, "candidates", &cand);
}

/* vio_adapters(?string $backend = null): ['<backend>' => [adapter, ...], ...]
 * for every registered backend that can list its adapters (OPEN-ITEMS-PLAN A6). */
ZEND_FUNCTION(vio_adapters)
{
    zend_string *only = NULL;
    ZEND_PARSE_PARAMETERS_START(0, 1)
        Z_PARAM_OPTIONAL
        Z_PARAM_STR_OR_NULL(only)
    ZEND_PARSE_PARAMETERS_END();
    if (only && !vio_find_backend(ZSTR_VAL(only))) {
        zend_argument_value_error(1, "must be a registered backend name");
        RETURN_THROWS();
    }
    vio_adapter_info *list = (vio_adapter_info *)ecalloc(VIO_MAX_ADAPTERS, sizeof(vio_adapter_info));
    array_init(return_value);
    for (int b = 0; b < vio_backend_count(); b++) {
        const char *name = vio_get_backend_name(b);
        const vio_backend *be = name ? vio_find_backend(name) : NULL;
        if (!be || !be->enumerate_adapters) continue;
        if (only && strcmp(ZSTR_VAL(only), name) != 0) continue;
        int n = be->enumerate_adapters(list, VIO_MAX_ADAPTERS);
        zval adapters;
        array_init(&adapters);
        for (int i = 0; i < n && i < VIO_MAX_ADAPTERS; i++) {
            const vio_adapter_info *a = &list[i];
            zval entry, features;
            array_init(&entry);
            add_assoc_long(&entry, "index", i);
            add_assoc_string(&entry, "name", (char *)a->name);
            add_assoc_long(&entry, "vendor_id", (zend_long)a->vendor_id);
            add_assoc_string(&entry, "vendor", (char *)vio_vendor_name(a->vendor_id));
            add_assoc_long(&entry, "device_id", (zend_long)a->device_id);
            add_assoc_string(&entry, "driver", (char *)a->driver);
            add_assoc_string(&entry, "device_type", (char *)(a->device_type ? a->device_type : "unknown"));
            add_assoc_long(&entry, "vram_bytes", (zend_long)a->vram_bytes);
            array_init(&features);
            for (int f = 0; f < VIO_FEATURE_SET_MAX; f++)
                if (vio_featset_has(&a->features, f)) add_next_index_long(&features, f);
            add_assoc_zval(&entry, "features", &features);
            add_next_index_zval(&adapters, &entry);
        }
        add_assoc_zval(return_value, name, &adapters);
    }
    efree(list);
}

/* ── Inline ray tracing (VIO_FEATURE_RAY_QUERY) ──────────────────── */

/* vio_acceleration_structure($ctx, [['mesh' => VioMesh, 'transform' => float[16]], ...]):
 * one bottom-level structure per distinct mesh (its CPU positions / indices),
 * one top-level structure over the instances; transform is column-major 4x4
 * (the last row is ignored), identity when absent. */
static int vio_as_parse(const char *fn, HashTable *list, vio_as_instance **inst_out, vio_as_geometry **geo_out,
                        vio_mesh_object ***mesh_out, int *geo_count_out);
static void vio_as_keep(vio_acceleration_structure_object *as, const vio_as_instance *inst, int n,
                        vio_mesh_object **geo_mesh, int geo_count);
/* The packed opacity micromaps of parsed geometries (emalloc). */
static void vio_as_geo_free(vio_as_geometry *geo, int n)
{
    for (int i = 0; i < n; i++) if (geo[i].omm_data) { efree((void *)geo[i].omm_data); geo[i].omm_data = NULL; }
}

ZEND_FUNCTION(vio_acceleration_structure)
{
    zval *ctx_zval;
    HashTable *list;
    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_ARRAY_HT(list)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    if (!ctx->initialized || !ctx->backend) {
        php_error_docref(NULL, E_WARNING, "vio_acceleration_structure: context not initialized");
        RETURN_FALSE;
    }
    /* Ray queries and the ray tracing pipeline both trace against it. */
    if (!(ctx->backend->supports_feature && (ctx->backend->supports_feature(VIO_FEATURE_RAY_QUERY)
                                             || ctx->backend->supports_feature(VIO_FEATURE_RAYTRACING)))
        || !ctx->backend->create_acceleration_structure) {
        php_error_docref(NULL, E_WARNING, "vio_acceleration_structure: backend '%s' has no ray tracing (VIO_FEATURE_RAY_QUERY = VIO_FEATURE_RAYTRACING = 0)",
                         ctx->backend->name);
        RETURN_FALSE;
    }
    int n = (int)zend_hash_num_elements(list);
    if (n < 1) {
        zend_argument_value_error(2, "must contain at least one instance");
        RETURN_THROWS();
    }
    vio_as_instance *inst;
    vio_as_geometry *geo;
    vio_mesh_object **geo_mesh;
    int geo_count = 0;
    int pr = vio_as_parse("vio_acceleration_structure", list, &inst, &geo, &geo_mesh, &geo_count);
    if (pr == 0) RETURN_THROWS();
    if (pr < 0) RETURN_FALSE;
    for (int g = 0; g < geo_count; g++) {
        if (geo[g].omm_format && !(ctx->backend->supports_feature && ctx->backend->supports_feature(VIO_FEATURE_OPACITY_MICROMAP))) {
            vio_as_geo_free(geo, geo_count); efree(inst); efree(geo); efree(geo_mesh);
            php_error_docref(NULL, E_WARNING, "%s: backend '%s' has no opacity micromaps (VIO_FEATURE_OPACITY_MICROMAP = 0)", "vio_acceleration_structure", ctx->backend->name);
            RETURN_FALSE;
        }
    }

    vio_as_desc desc;
    desc.geometries = geo;
    desc.geometry_count = geo_count;
    desc.instances = inst;
    desc.instance_count = n;
    void *handle = ctx->backend->create_acceleration_structure(&desc);
    if (!handle) {
        vio_as_geo_free(geo, geo_count); efree(inst); efree(geo); efree(geo_mesh);
        php_error_docref(NULL, E_WARNING, "vio_acceleration_structure: the backend could not build it");
        RETURN_FALSE;
    }
    object_init_ex(return_value, vio_acceleration_structure_ce);
    vio_acceleration_structure_object *as = Z_VIO_ACCELERATION_STRUCTURE_P(return_value);
    as->backend_as = handle;
    as->backend = ctx->backend;
    as->valid = 1;
    vio_as_keep(as, inst, n, geo_mesh, geo_count);
    vio_as_geo_free(geo, geo_count); efree(inst); efree(geo); efree(geo_mesh);
}

/* Parse an instance list (vio_acceleration_structure / _update): the
 * instances, the distinct meshes (one geometry each) and their CPU triangles.
 * 1 = parsed (the caller efree()s the three arrays), 0 = an exception was
 * thrown, -1 = a warning was raised (return false). */
static int vio_as_parse(const char *fn, HashTable *list, vio_as_instance **inst_out, vio_as_geometry **geo_out,
                        vio_mesh_object ***mesh_out, int *geo_count_out)
{
    int n = (int)zend_hash_num_elements(list);
    vio_as_instance *inst = ecalloc((size_t)n, sizeof(vio_as_instance));
    vio_as_geometry *geo = ecalloc((size_t)n, sizeof(vio_as_geometry));
    vio_mesh_object **geo_mesh = ecalloc((size_t)n, sizeof(vio_mesh_object *));
    int geo_count = 0, idx = 0;
    zval *entry;
    ZEND_HASH_FOREACH_VAL(list, entry) {
        zval *mz = Z_TYPE_P(entry) == IS_ARRAY ? zend_hash_str_find(Z_ARRVAL_P(entry), "mesh", sizeof("mesh") - 1) : NULL;
        if (!mz || Z_TYPE_P(mz) != IS_OBJECT || !instanceof_function(Z_OBJCE_P(mz), vio_mesh_ce)) {
            vio_as_geo_free(geo, geo_count); efree(inst); efree(geo); efree(geo_mesh);
            zend_argument_value_error(strlen(fn) > 26 ? 3 : 2, "instance %d needs 'mesh' => VioMesh", idx);
            return 0;
        }
        vio_mesh_object *mesh = Z_VIO_MESH_P(mz);
        if (!mesh->rt_positions || mesh->vertex_count < 3) {
            vio_as_geo_free(geo, geo_count); efree(inst); efree(geo); efree(geo_mesh);
            php_error_docref(NULL, E_WARNING, "%s: instance %d: the mesh has no triangle positions "
                             "(create it on this context, location 0 at least float3)", fn, idx);
            return -1;
        }
        int g = -1;
        for (int k = 0; k < geo_count; k++) if (geo_mesh[k] == mesh) { g = k; break; }
        if (g < 0) {
            g = geo_count++;
            geo_mesh[g] = mesh;
            geo[g].positions = mesh->rt_positions;
            geo[g].vertex_count = mesh->vertex_count;
            geo[g].indices = mesh->rt_indices;
            geo[g].index_count = mesh->rt_indices ? mesh->rt_index_count : 0;
        }
        inst[idx].geometry = g;
        inst[idx].mask = 0xFF;
        /* 'opacity_micromap' => ['subdivision' => L, 'format' => 2|4, 'states' => string]:
         * one byte per micro-triangle (0 transparent, 1 opaque, 2 unknown-transparent,
         * 3 unknown-opaque), 4^L per triangle in index order; packed here (OC1). */
        zval *oz = zend_hash_str_find(Z_ARRVAL_P(entry), "opacity_micromap", sizeof("opacity_micromap") - 1);
        if (oz && Z_TYPE_P(oz) != IS_NULL) {
            int argn = strlen(fn) > 26 ? 3 : 2;
            zval *lz = Z_TYPE_P(oz) == IS_ARRAY ? zend_hash_str_find(Z_ARRVAL_P(oz), "subdivision", sizeof("subdivision") - 1) : NULL;
            zval *fz = Z_TYPE_P(oz) == IS_ARRAY ? zend_hash_str_find(Z_ARRVAL_P(oz), "format", sizeof("format") - 1) : NULL;
            zval *sz = Z_TYPE_P(oz) == IS_ARRAY ? zend_hash_str_find(Z_ARRVAL_P(oz), "states", sizeof("states") - 1) : NULL;
            zend_long lv = lz ? zval_get_long(lz) : 0, fv = fz ? zval_get_long(fz) : 2;
            int tris = geo[g].indices ? geo[g].index_count / 3 : geo[g].vertex_count / 3;
            size_t per = (size_t)1 << (2 * (lv >= 0 && lv <= 12 ? lv : 0));
            if (Z_TYPE_P(oz) != IS_ARRAY || !sz || Z_TYPE_P(sz) != IS_STRING || lv < 0 || lv > 12 || (fv != 2 && fv != 4)) {
                vio_as_geo_free(geo, geo_count); efree(inst); efree(geo); efree(geo_mesh);
                zend_argument_value_error(argn, "instance %d: 'opacity_micromap' needs 'subdivision' 0..12, 'format' 2 or 4 and a 'states' string", idx);
                return 0;
            }
            if (Z_STRLEN_P(sz) != per * (size_t)tris) {
                vio_as_geo_free(geo, geo_count); efree(inst); efree(geo); efree(geo_mesh);
                zend_argument_value_error(argn, "instance %d: 'opacity_micromap' 'states' must hold %zu bytes (%d triangles x 4^%d)",
                                          idx, per * (size_t)tris, tris, (int)lv);
                return 0;
            }
            const unsigned char *st = (const unsigned char *)Z_STRVAL_P(sz);
            for (size_t k = 0; k < Z_STRLEN_P(sz); k++) {
                if (st[k] > (fv == 2 ? 1 : 3)) {
                    vio_as_geo_free(geo, geo_count); efree(inst); efree(geo); efree(geo_mesh);
                    zend_argument_value_error(argn, "instance %d: 'opacity_micromap' state %zu is %d - %s", idx, k, (int)st[k],
                                              fv == 2 ? "2-state maps take 0 (transparent) or 1 (opaque)" : "states are 0..3");
                    return 0;
                }
            }
            int bits = fv == 2 ? 1 : 2;
            int bytes = (int)(((per * (size_t)bits + 7) / 8 + 3) & ~(size_t)3);   /* 4-aligned per OMM */
            if (geo[g].omm_format) {
                /* the same mesh again: the same map or none */
                if (geo[g].omm_format != (int)fv || geo[g].omm_subdivision != (int)lv) {
                    vio_as_geo_free(geo, geo_count); efree(inst); efree(geo); efree(geo_mesh);
                    zend_argument_value_error(argn, "instance %d: a mesh carries one opacity micromap (another instance gave a different one)", idx);
                    return 0;
                }
            } else {
                unsigned char *packed = ecalloc((size_t)tris * (size_t)bytes + 4, 1);
                for (int t = 0; t < tris; t++) {
                    for (size_t m = 0; m < per; m++) {
                        size_t bit = m * (size_t)bits;
                        packed[(size_t)t * bytes + bit / 8] |= (unsigned char)(st[(size_t)t * per + m] << (bit % 8));
                    }
                }
                geo[g].omm_format = (int)fv;
                geo[g].omm_subdivision = (int)lv;
                geo[g].omm_data = packed;
                geo[g].omm_count = tris;
                geo[g].omm_bytes = bytes;
            }
        }
        {
            zval *hz = zend_hash_str_find(Z_ARRVAL_P(entry), "hit_group", sizeof("hit_group") - 1);
            zval *kz = zend_hash_str_find(Z_ARRVAL_P(entry), "mask", sizeof("mask") - 1);
            zend_long hg = hz ? zval_get_long(hz) : 0, mk = kz ? zval_get_long(kz) : 0xFF;
            if (hg < 0 || hg >= VIO_RT_MAX_GROUPS || mk < 0 || mk > 255) {
                vio_as_geo_free(geo, geo_count); efree(inst); efree(geo); efree(geo_mesh);
                zend_argument_value_error(strlen(fn) > 26 ? 3 : 2, "instance %d: 'hit_group' must be 0..%d and 'mask' 0..255", idx, VIO_RT_MAX_GROUPS - 1);
                return 0;
            }
            inst[idx].hit_group = (int)hg;
            inst[idx].mask = (int)mk;
        }
        float m[16] = { 1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1 };
        zval *tz = zend_hash_str_find(Z_ARRVAL_P(entry), "transform", sizeof("transform") - 1);
        if (tz) {
            if (Z_TYPE_P(tz) != IS_ARRAY || zend_hash_num_elements(Z_ARRVAL_P(tz)) != 16) {
                vio_as_geo_free(geo, geo_count); efree(inst); efree(geo); efree(geo_mesh);
                zend_argument_value_error(strlen(fn) > 26 ? 3 : 2, "instance %d: 'transform' must be 16 floats (column-major 4x4)", idx);
                return 0;
            }
            int c = 0;
            zval *f;
            ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(tz), f) { m[c++] = (float)zval_get_double(f); } ZEND_HASH_FOREACH_END();
        }
        /* column-major 4x4 -> row-major 3x4 */
        for (int r = 0; r < 3; r++)
            for (int col = 0; col < 4; col++) inst[idx].transform[r * 4 + col] = m[col * 4 + r];
        idx++;
    } ZEND_HASH_FOREACH_END();
    *inst_out = inst;
    *geo_out = geo;
    *mesh_out = geo_mesh;
    *geo_count_out = geo_count;
    return 1;
}

/* Hold the meshes of a structure's bottom levels and its instance geometries. */
static void vio_as_keep(vio_acceleration_structure_object *as, const vio_as_instance *inst, int n,
                        vio_mesh_object **geo_mesh, int geo_count)
{
    zend_object **objs = ecalloc((size_t)(geo_count > 0 ? geo_count : 1), sizeof(zend_object *));
    int *ig = ecalloc((size_t)n, sizeof(int));
    for (int g = 0; g < geo_count; g++) objs[g] = &geo_mesh[g]->std;
    for (int i = 0; i < n; i++) ig[i] = inst[i].geometry;
    vio_acceleration_structure_keep(as, objs, geo_count, ig, n);
    efree(objs);
    efree(ig);
}

/* vio_acceleration_structure_update($ctx, $as, $instances) (OPEN-ITEMS-PLAN A14):
 * the same instance format. Every mesh already in $as and the same mesh per
 * instance -> 'refit' (transforms only, the top level updated in place); every
 * mesh known but a different list -> 'rebuild' (a new top level over the
 * existing bottom levels); a new mesh -> 'full' (everything built again).
 * Outside vio_begin / vio_end; synchronous like the first build. */
static zend_long vio_omm_opt_long(HashTable *o, const char *key, size_t len, zend_long def)
{
    zval *z = zend_hash_str_find(o, key, len);
    return z ? zval_get_long(z) : def;
}

ZEND_FUNCTION(vio_opacity_micromap_bake)
{
    HashTable *o;
    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_ARRAY_HT(o)
    ZEND_PARSE_PARAMETERS_END();

    zval *uz = zend_hash_str_find(o, "uvs", sizeof("uvs") - 1);
    zval *dz = zend_hash_str_find(o, "data", sizeof("data") - 1);
    zval *iz = zend_hash_str_find(o, "indices", sizeof("indices") - 1);
    zval *tz = zend_hash_str_find(o, "threshold", sizeof("threshold") - 1);
    zval *cz = zend_hash_str_find(o, "clamp", sizeof("clamp") - 1);
    zend_long w = vio_omm_opt_long(o, "width", sizeof("width") - 1, 0);
    zend_long h = vio_omm_opt_long(o, "height", sizeof("height") - 1, 0);
    zend_long ch = vio_omm_opt_long(o, "channels", sizeof("channels") - 1, 4);
    zend_long lv = vio_omm_opt_long(o, "subdivision", sizeof("subdivision") - 1, 4);
    zend_long fv = vio_omm_opt_long(o, "format", sizeof("format") - 1, 4);
    double thr = tz ? zval_get_double(tz) : 0.5;

    if (!uz || Z_TYPE_P(uz) != IS_ARRAY || !dz || Z_TYPE_P(dz) != IS_STRING) {
        zend_argument_value_error(1, "needs 'uvs' (array) and 'data' (string)");
        RETURN_THROWS();
    }
    if (w <= 0 || h <= 0 || w > 65536 || h > 65536 || (ch != 1 && ch != 4)) {
        zend_argument_value_error(1, "'width' and 'height' must be 1..65536, 'channels' 1 or 4");
        RETURN_THROWS();
    }
    if (Z_STRLEN_P(dz) != (size_t)w * (size_t)h * (size_t)ch) {
        zend_argument_value_error(1, "'data' must hold %zu bytes", (size_t)w * (size_t)h * (size_t)ch);
        RETURN_THROWS();
    }
    if (lv < 0 || lv > 12 || (fv != 2 && fv != 4) || !(thr >= 0.0 && thr <= 1.0)) {
        zend_argument_value_error(1, "'subdivision' must be 0..12, 'format' 2 or 4, 'threshold' 0..1");
        RETURN_THROWS();
    }
    uint32_t uv_count = zend_hash_num_elements(Z_ARRVAL_P(uz));
    if (uv_count < 6 || (uv_count & 1)) {
        zend_argument_value_error(1, "'uvs' must hold u, v per vertex, at least three vertices");
        RETURN_THROWS();
    }
    uint32_t vertices = uv_count / 2;
    uint32_t index_count = iz ? (Z_TYPE_P(iz) == IS_ARRAY ? zend_hash_num_elements(Z_ARRVAL_P(iz)) : 1) : vertices;
    if ((iz && Z_TYPE_P(iz) != IS_ARRAY) || index_count < 3 || index_count % 3) {
        zend_argument_value_error(1, "%s must hold three entries per triangle", iz ? "'indices'" : "'uvs'");
        RETURN_THROWS();
    }
    size_t per = (size_t)1 << (2 * lv);
    int tris = (int)(index_count / 3);
    if ((size_t)tris > ((size_t)256 << 20) / per) {
        zend_argument_value_error(1, "%d triangles at subdivision %d need more than 256 MiB", tris, (int)lv);
        RETURN_THROWS();
    }

    float *uvs = safe_emalloc(uv_count, sizeof(float), 0);
    uint32_t *indices = safe_emalloc(index_count, sizeof(uint32_t), 0);
    zval *e;
    uint32_t n = 0;
    ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(uz), e) { uvs[n++] = (float)zval_get_double(e); } ZEND_HASH_FOREACH_END();
    n = 0;
    if (iz) {
        ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(iz), e) {
            zend_long v = zval_get_long(e);
            if (v < 0 || v >= (zend_long)vertices) {
                efree(uvs); efree(indices);
                zend_argument_value_error(1, "'indices' entry %u is " ZEND_LONG_FMT ", there are %u vertices", n, v, vertices);
                RETURN_THROWS();
            }
            indices[n++] = (uint32_t)v;
        } ZEND_HASH_FOREACH_END();
    } else {
        for (n = 0; n < index_count; n++) indices[n] = n;
    }

    vio_omm_bake_desc d;
    d.uvs = uvs; d.indices = indices; d.tri_count = tris;
    d.pixels = (const unsigned char *)Z_STRVAL_P(dz);
    d.width = (int)w; d.height = (int)h; d.stride = (int)ch; d.channel = (int)ch - 1;
    d.level = (int)lv; d.format = (int)fv; d.threshold = (float)thr;
    d.clamp = cz ? zend_is_true(cz) : 0;
    zend_string *states = zend_string_alloc(per * (size_t)tris, 0);
    uint64_t counts[4];
    vio_omm_bake(&d, (unsigned char *)ZSTR_VAL(states), counts);
    ZSTR_VAL(states)[ZSTR_LEN(states)] = '\0';
    efree(uvs); efree(indices);

    zval stats;
    array_init(&stats);
    add_assoc_long(&stats, "transparent", (zend_long)counts[VIO_OMM_STATE_TRANSPARENT]);
    add_assoc_long(&stats, "opaque", (zend_long)counts[VIO_OMM_STATE_OPAQUE]);
    add_assoc_long(&stats, "unknown_transparent", (zend_long)counts[VIO_OMM_STATE_UNKNOWN_TRANSPARENT]);
    add_assoc_long(&stats, "unknown_opaque", (zend_long)counts[VIO_OMM_STATE_UNKNOWN_OPAQUE]);
    array_init(return_value);
    add_assoc_long(return_value, "subdivision", lv);
    add_assoc_long(return_value, "format", fv);
    add_assoc_str(return_value, "states", states);
    add_assoc_zval(return_value, "stats", &stats);
}

ZEND_FUNCTION(vio_acceleration_structure_update)
{
    zval *ctx_zval, *as_zval;
    HashTable *list;
    ZEND_PARSE_PARAMETERS_START(3, 3)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_OBJECT_OF_CLASS(as_zval, vio_acceleration_structure_ce)
        Z_PARAM_ARRAY_HT(list)
    ZEND_PARSE_PARAMETERS_END();
    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    vio_acceleration_structure_object *as = Z_VIO_ACCELERATION_STRUCTURE_P(as_zval);
    if (!ctx->initialized || !ctx->backend || !as->valid || as->backend != ctx->backend
        || !ctx->backend->create_acceleration_structure) {
        php_error_docref(NULL, E_WARNING, "vio_acceleration_structure_update: not built on this context's backend");
        RETURN_FALSE;
    }
    if (ctx->in_frame) {
        php_error_docref(NULL, E_WARNING, "vio_acceleration_structure_update: call it outside vio_begin / vio_end");
        RETURN_FALSE;
    }
    int n = (int)zend_hash_num_elements(list);
    if (n < 1) {
        php_error_docref(NULL, E_WARNING, "vio_acceleration_structure_update: at least one instance is needed");
        RETURN_FALSE;
    }
    vio_as_instance *inst;
    vio_as_geometry *geo;
    vio_mesh_object **geo_mesh;
    int geo_count = 0;
    int pr = vio_as_parse("vio_acceleration_structure_update", list, &inst, &geo, &geo_mesh, &geo_count);
    if (pr == 0) RETURN_THROWS();
    if (pr < 0) RETURN_FALSE;
    for (int g = 0; g < geo_count; g++) {
        if (geo[g].omm_format && !(ctx->backend->supports_feature && ctx->backend->supports_feature(VIO_FEATURE_OPACITY_MICROMAP))) {
            vio_as_geo_free(geo, geo_count); efree(inst); efree(geo); efree(geo_mesh);
            php_error_docref(NULL, E_WARNING, "%s: backend '%s' has no opacity micromaps (VIO_FEATURE_OPACITY_MICROMAP = 0)", "vio_acceleration_structure_update", ctx->backend->name);
            RETURN_FALSE;
        }
    }

    /* The parsed geometries onto the structure's bottom levels. */
    int known = 1;
    int *map = ecalloc((size_t)geo_count, sizeof(int));
    for (int g = 0; g < geo_count; g++) {
        map[g] = -1;
        for (int k = 0; k < as->mesh_count; k++) if (as->meshes[k] == &geo_mesh[g]->std) { map[g] = k; break; }
        if (map[g] < 0) known = 0;
    }
    const char *kind = NULL;
    if (known && ctx->backend->update_acceleration_structure) {
        int refit = n == as->instance_count;
        for (int i = 0; i < n; i++) {
            inst[i].geometry = map[inst[i].geometry];
            if (refit && inst[i].geometry != as->inst_geo[i]) refit = 0;
        }
        if (ctx->backend->update_acceleration_structure(as->backend_as, inst, n, refit) == 0) {
            int *ig = ecalloc((size_t)n, sizeof(int));
            for (int i = 0; i < n; i++) ig[i] = inst[i].geometry;
            vio_acceleration_structure_keep(as, as->meshes, as->mesh_count, ig, n);
            efree(ig);
            kind = refit ? "refit" : "rebuild";
        }
    } else {
        vio_as_desc desc;
        desc.geometries = geo;
        desc.geometry_count = geo_count;
        desc.instances = inst;
        desc.instance_count = n;
        void *handle = ctx->backend->create_acceleration_structure(&desc);
        if (handle) {
            const vio_backend *be = (const vio_backend *)as->backend;
            if (as->backend_as && be->destroy_acceleration_structure) be->destroy_acceleration_structure(as->backend_as);
            as->backend_as = handle;
            vio_as_keep(as, inst, n, geo_mesh, geo_count);
            kind = "full";
        }
    }
    efree(map); vio_as_geo_free(geo, geo_count); efree(inst); efree(geo); efree(geo_mesh);
    if (!kind) {
        php_error_docref(NULL, E_WARNING, "vio_acceleration_structure_update: the backend could not update it");
        RETURN_FALSE;
    }
    RETURN_STRING(kind);
}

/* vio_bind_acceleration_structure($ctx, $as, $binding): the following draws and
 * dispatches see $as at the GLSL binding of their accelerationStructureEXT. */
ZEND_FUNCTION(vio_bind_acceleration_structure)
{
    zval *ctx_zval, *as_zval;
    zend_long binding;
    ZEND_PARSE_PARAMETERS_START(3, 3)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_OBJECT_OF_CLASS(as_zval, vio_acceleration_structure_ce)
        Z_PARAM_LONG(binding)
    ZEND_PARSE_PARAMETERS_END();
    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    vio_acceleration_structure_object *as = Z_VIO_ACCELERATION_STRUCTURE_P(as_zval);
    if (binding < 0 || binding > 31) {
        zend_argument_value_error(3, "must be 0..31");
        RETURN_THROWS();
    }
    if (!ctx->initialized || !ctx->backend || !as->valid || as->backend != ctx->backend
        || !ctx->backend->bind_acceleration_structure) {
        php_error_docref(NULL, E_WARNING, "vio_bind_acceleration_structure: not built on this context's backend");
        return;
    }
    ctx->backend->bind_acceleration_structure(as->backend_as, (int)binding);
}

/* ── vio_rt_pipeline groups (OPEN-ITEMS-PLAN A13) ── */

static void vio_rt_free_groups(vio_rt_pipeline_desc *d)
{
    vio_rt_group_src *all[1 + 3 * VIO_RT_MAX_GROUPS];
    int n = 0;
    all[n++] = &d->raygen;
    for (int i = 0; i < d->miss_count; i++) all[n++] = &d->miss[i];
    for (int i = 0; i < d->hit_count; i++) all[n++] = &d->hit[i];
    for (int i = 0; i < d->callable_count; i++) all[n++] = &d->callable[i];
    for (int i = 0; i < n; i++) for (int k = 0; k < 2; k++) { free((void *)all[i]->spirv[k]); all[i]->spirv[k] = NULL; }
}

/* Compile one GLSL stage into g->spirv[slot]. 0 ok, 1 thrown, -1 warned. */
static int vio_rt_compile_into(zval *z, int stage, const char *label, vio_rt_group_src *g, int slot)
{
    if (!z || Z_TYPE_P(z) != IS_STRING) {
        zend_argument_value_error(2, "%s must be a GLSL source string", label);
        return 1;
    }
    char *err = NULL;
    size_t size = 0;
    uint32_t *spv = vio_compile_glsl_rt_stage_to_spirv(Z_STRVAL_P(z), stage, &size, &err);
    if (!spv) {
        php_error_docref(NULL, E_WARNING, "vio_rt_pipeline: %s: %s", label, err ? err : "compile failed");
        free(err);
        return -1;
    }
    free(err);
    g->spirv[slot] = spv;
    g->spirv_size[slot] = size;
    return 0;
}

/* A list (or, where `single` allows, one string) of 1..VIO_RT_MAX_GROUPS entries. */
static int vio_rt_list(zval *z, const char *key, int min, HashTable **out, int *count)
{
    *out = NULL;
    *count = 0;
    if (!z) return 0;
    if (Z_TYPE_P(z) != IS_ARRAY) return 0;
    int n = (int)zend_hash_num_elements(Z_ARRVAL_P(z));
    if (n < min || n > VIO_RT_MAX_GROUPS) {
        zend_argument_value_error(2, "'%s' must hold %d..%d entries", key, min, VIO_RT_MAX_GROUPS);
        return 1;
    }
    *out = Z_ARRVAL_P(z);
    *count = n;
    return 0;
}

/* Shader records: ['raygen' => bytes, 'miss' => [bytes], 'hit_groups' => [bytes], 'callables' => [bytes]]. */
static int vio_rt_records(HashTable *desc_ht, vio_rt_pipeline_desc *d)
{
    zval *rz = zend_hash_str_find(desc_ht, "records", sizeof("records") - 1);
    if (!rz) return 0;
    if (Z_TYPE_P(rz) != IS_ARRAY) { zend_argument_value_error(2, "'records' must be an array"); return 1; }
    static const char *keys[4] = { "raygen", "miss", "hit_groups", "callables" };
    vio_rt_group_src *base[4] = { &d->raygen, d->miss, d->hit, d->callable };
    int counts[4] = { 1, d->miss_count, d->hit_count, d->callable_count };
    int max = 0;
    for (int k = 0; k < 4; k++) {
        zval *z = zend_hash_str_find(Z_ARRVAL_P(rz), keys[k], strlen(keys[k]));
        if (!z) continue;
        zval single, *e;
        HashTable *list;
        if (k == 0) {
            array_init(&single);
            Z_TRY_ADDREF_P(z);
            add_next_index_zval(&single, z);
            list = Z_ARRVAL(single);
        } else if (Z_TYPE_P(z) == IS_ARRAY) {
            list = Z_ARRVAL_P(z);
        } else {
            zend_argument_value_error(2, "'records' => '%s' must be a list of byte strings", keys[k]);
            return 1;
        }
        int i = 0, bad = 0;
        ZEND_HASH_FOREACH_VAL(list, e) {
            if (i >= counts[k] || Z_TYPE_P(e) != IS_STRING || Z_STRLEN_P(e) > VIO_RT_MAX_RECORD) { bad = 1; break; }
            memcpy(base[k][i].record, Z_STRVAL_P(e), Z_STRLEN_P(e));
            if ((int)Z_STRLEN_P(e) > max) max = (int)Z_STRLEN_P(e);
            i++;
        } ZEND_HASH_FOREACH_END();
        if (k == 0) zval_ptr_dtor(&single);
        if (bad) {
            zend_argument_value_error(2, "'records' => '%s': one string of at most %d bytes per group", keys[k], VIO_RT_MAX_RECORD);
            return 1;
        }
    }
    d->record_size = (max + 3) & ~3;
    return 0;
}

/* raygen; miss (string or list); hit groups ('hit_groups' => [['closest_hit', 'any_hit'?]]
 * or the legacy 'closest_hit' / 'any_hit'); callables; records.
 * 0 ok, 1 thrown, -1 warned (stages compiled so far stay in d for vio_rt_free_groups). */
static int vio_rt_parse_groups(HashTable *desc_ht, vio_rt_pipeline_desc *d)
{
    int rc;
    zval *z = zend_hash_str_find(desc_ht, "raygen", sizeof("raygen") - 1);
    if (!z) { zend_argument_value_error(2, "needs 'raygen' (GLSL source)"); return 1; }
    if ((rc = vio_rt_compile_into(z, VIO_RT_STAGE_RAYGEN, "raygen", &d->raygen, 0)) != 0) return rc;

    z = zend_hash_str_find(desc_ht, "miss", sizeof("miss") - 1);
    if (!z) { zend_argument_value_error(2, "needs 'miss' (GLSL source or a list of them)"); return 1; }
    if (Z_TYPE_P(z) == IS_STRING) {
        if ((rc = vio_rt_compile_into(z, VIO_RT_STAGE_MISS, "miss", &d->miss[0], 0)) != 0) return rc;
        d->miss_count = 1;
    } else {
        HashTable *list;
        int n;
        if ((rc = vio_rt_list(z, "miss", 1, &list, &n)) != 0) return rc;
        if (!list) { zend_argument_value_error(2, "'miss' must be a GLSL source or a list of them"); return 1; }
        zval *e;
        ZEND_HASH_FOREACH_VAL(list, e) {
            char label[32];
            snprintf(label, sizeof(label), "miss %d", d->miss_count);
            if ((rc = vio_rt_compile_into(e, VIO_RT_STAGE_MISS, label, &d->miss[d->miss_count], 0)) != 0) return rc;
            d->miss_count++;
        } ZEND_HASH_FOREACH_END();
    }

    z = zend_hash_str_find(desc_ht, "hit_groups", sizeof("hit_groups") - 1);
    if (z) {
        HashTable *list;
        int n;
        if ((rc = vio_rt_list(z, "hit_groups", 1, &list, &n)) != 0) return rc;
        if (!list) { zend_argument_value_error(2, "'hit_groups' must be a list of ['closest_hit' => glsl, 'any_hit' => glsl?]"); return 1; }
        zval *e;
        ZEND_HASH_FOREACH_VAL(list, e) {
            char label[40];
            vio_rt_group_src *g = &d->hit[d->hit_count];
            if (Z_TYPE_P(e) != IS_ARRAY) { zend_argument_value_error(2, "hit group %d must be an array", d->hit_count); return 1; }
            snprintf(label, sizeof(label), "hit group %d closest_hit", d->hit_count);
            if ((rc = vio_rt_compile_into(zend_hash_str_find(Z_ARRVAL_P(e), "closest_hit", sizeof("closest_hit") - 1),
                                          VIO_RT_STAGE_CLOSEST_HIT, label, g, 0)) != 0) return rc;
            d->hit_count++;
            zval *ah = zend_hash_str_find(Z_ARRVAL_P(e), "any_hit", sizeof("any_hit") - 1);
            snprintf(label, sizeof(label), "hit group %d any_hit", d->hit_count - 1);
            if (ah && (rc = vio_rt_compile_into(ah, VIO_RT_STAGE_ANY_HIT, label, g, 1)) != 0) return rc;
        } ZEND_HASH_FOREACH_END();
    } else {
        z = zend_hash_str_find(desc_ht, "closest_hit", sizeof("closest_hit") - 1);
        if (!z) { zend_argument_value_error(2, "needs 'closest_hit' (GLSL source) or 'hit_groups'"); return 1; }
        if ((rc = vio_rt_compile_into(z, VIO_RT_STAGE_CLOSEST_HIT, "closest_hit", &d->hit[0], 0)) != 0) return rc;
        d->hit_count = 1;
        zval *ah = zend_hash_str_find(desc_ht, "any_hit", sizeof("any_hit") - 1);
        if (ah && (rc = vio_rt_compile_into(ah, VIO_RT_STAGE_ANY_HIT, "any_hit", &d->hit[0], 1)) != 0) return rc;
    }

    z = zend_hash_str_find(desc_ht, "callables", sizeof("callables") - 1);
    if (z) {
        HashTable *list;
        int n;
        if ((rc = vio_rt_list(z, "callables", 0, &list, &n)) != 0) return rc;
        if (!list) { zend_argument_value_error(2, "'callables' must be a list of GLSL sources"); return 1; }
        zval *e;
        ZEND_HASH_FOREACH_VAL(list, e) {
            char label[32];
            snprintf(label, sizeof(label), "callable %d", d->callable_count);
            if ((rc = vio_rt_compile_into(e, VIO_RT_STAGE_CALLABLE, label, &d->callable[d->callable_count], 0)) != 0) return rc;
            d->callable_count++;
        } ZEND_HASH_FOREACH_END();
    }
    if ((rc = vio_rt_records(desc_ht, d)) != 0) return rc;

    /* The legacy single-group view. */
    d->spirv[VIO_RT_STAGE_RAYGEN] = d->raygen.spirv[0];       d->spirv_size[VIO_RT_STAGE_RAYGEN] = d->raygen.spirv_size[0];
    d->spirv[VIO_RT_STAGE_MISS] = d->miss[0].spirv[0];        d->spirv_size[VIO_RT_STAGE_MISS] = d->miss[0].spirv_size[0];
    d->spirv[VIO_RT_STAGE_CLOSEST_HIT] = d->hit[0].spirv[0];  d->spirv_size[VIO_RT_STAGE_CLOSEST_HIT] = d->hit[0].spirv_size[0];
    d->spirv[VIO_RT_STAGE_ANY_HIT] = d->hit[0].spirv[1];      d->spirv_size[VIO_RT_STAGE_ANY_HIT] = d->hit[0].spirv_size[1];
    return 0;
}

/* vio_rt_pipeline($ctx, ['raygen' => glsl, 'miss' => glsl, 'closest_hit' => glsl,
 * 'any_hit' => glsl?, 'max_recursion' => 1, 'payload_size' => 32, 'hlsl' => lib?]):
 * the GLSL stages go to SPIR-V here (they are the portable contract); the
 * backend takes the SPIR-V (Vulkan) or the HLSL library (D3D12). */
ZEND_FUNCTION(vio_rt_pipeline)
{
    zval *ctx_zval;
    HashTable *desc_ht;
    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_ARRAY_HT(desc_ht)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    if (!ctx->initialized || !ctx->backend) {
        php_error_docref(NULL, E_WARNING, "vio_rt_pipeline: context not initialized");
        RETURN_FALSE;
    }
    if (!(ctx->backend->supports_feature && ctx->backend->supports_feature(VIO_FEATURE_RAYTRACING))
        || !ctx->backend->create_rt_pipeline || !ctx->backend->trace_rays) {
        php_error_docref(NULL, E_WARNING, "vio_rt_pipeline: backend '%s' has no ray tracing pipeline (VIO_FEATURE_RAYTRACING = 0)",
                         ctx->backend->name);
        RETURN_FALSE;
    }
    vio_rt_pipeline_desc *desc = ecalloc(1, sizeof(vio_rt_pipeline_desc));
    desc->max_recursion = 1;
    desc->payload_size = 32;
    int rc = vio_rt_parse_groups(desc_ht, desc);
    if (rc == 0) {
        zval *z;
        if ((z = zend_hash_str_find(desc_ht, "max_recursion", sizeof("max_recursion") - 1))) desc->max_recursion = (int)zval_get_long(z);
        if ((z = zend_hash_str_find(desc_ht, "payload_size", sizeof("payload_size") - 1))) desc->payload_size = (int)zval_get_long(z);
        if ((z = zend_hash_str_find(desc_ht, "hlsl", sizeof("hlsl") - 1)) && Z_TYPE_P(z) == IS_STRING) desc->hlsl = Z_STRVAL_P(z);
        if (desc->max_recursion < 1 || desc->max_recursion > 31 || desc->payload_size < 4 || desc->payload_size > 4096) {
            zend_argument_value_error(2, "'max_recursion' must be 1..31 and 'payload_size' 4..4096");
            rc = 1;
        }
    }
    void *handle = rc == 0 ? ctx->backend->create_rt_pipeline(desc) : NULL;
    vio_rt_free_groups(desc);
    efree(desc);
    if (rc == 1) RETURN_THROWS();
    if (rc < 0) RETURN_FALSE;
    if (!handle) {
        php_error_docref(NULL, E_WARNING, "vio_rt_pipeline: the backend could not build the pipeline");
        RETURN_FALSE;
    }
    object_init_ex(return_value, vio_rt_pipeline_ce);
    vio_rt_pipeline_object *p = Z_VIO_RT_PIPELINE_P(return_value);
    p->backend_pipeline = handle;
    p->backend = ctx->backend;
    p->valid = 1;
}

/* One resource per binding, replaced on rebind; the pipeline keeps a reference. */
static void vio_rt_bind_resource(vio_rt_pipeline_object *p, zend_object *obj, int binding, int kind, const char *fn)
{
    int slot = -1;
    for (int i = 0; i < p->buffer_count; i++) if (p->bindings[i] == binding) { slot = i; break; }
    if (slot < 0) {
        if (p->buffer_count >= VIO_RT_MAX_BUFFERS) {
            php_error_docref(NULL, E_WARNING, "%s: at most %d resources per pipeline", fn, VIO_RT_MAX_BUFFERS);
            return;
        }
        slot = p->buffer_count++;
    } else {
        OBJ_RELEASE(p->buffers[slot]);
    }
    GC_ADDREF(obj);
    p->buffers[slot] = obj;
    p->bindings[slot] = binding;
    p->kinds[slot] = kind;
}

/* vio_rt_bind_buffer($ctx, $pipeline, $storage_buffer, $binding): one buffer
 * per binding, replaced on rebind; the pipeline keeps a reference. */
ZEND_FUNCTION(vio_rt_bind_buffer)
{
    zval *ctx_zval, *p_zval, *buf_zval;
    zend_long binding;
    ZEND_PARSE_PARAMETERS_START(4, 4)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_OBJECT_OF_CLASS(p_zval, vio_rt_pipeline_ce)
        Z_PARAM_OBJECT_OF_CLASS(buf_zval, vio_buffer_ce)
        Z_PARAM_LONG(binding)
    ZEND_PARSE_PARAMETERS_END();
    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    vio_rt_pipeline_object *p = Z_VIO_RT_PIPELINE_P(p_zval);
    vio_buffer_object *buf = Z_VIO_BUFFER_P(buf_zval);
    if (binding < 0 || binding > 15) {
        zend_argument_value_error(4, "must be 0..15");
        RETURN_THROWS();
    }
    if (!ctx->initialized || !p->valid || p->backend != ctx->backend) {
        php_error_docref(NULL, E_WARNING, "vio_rt_bind_buffer: the pipeline was not built on this context's backend");
        return;
    }
    if (!buf->valid || !buf->backend_buffer || buf->type != VIO_BUFFER_STORAGE) {
        php_error_docref(NULL, E_WARNING, "vio_rt_bind_buffer: needs a storage buffer (vio_storage_buffer)");
        return;
    }
    vio_rt_bind_resource(p, Z_OBJ_P(buf_zval), (int)binding, VIO_RT_BIND_BUFFER, "vio_rt_bind_buffer");
}

/* vio_rt_bind_texture($ctx, $pipeline, $texture, $binding) (A13): a sampled
 * texture for the stages' sampler2D at $binding (D3D12: t / s<binding>). */
ZEND_FUNCTION(vio_rt_bind_texture)
{
    zval *ctx_zval, *p_zval, *tex_zval;
    zend_long binding;
    ZEND_PARSE_PARAMETERS_START(4, 4)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_OBJECT_OF_CLASS(p_zval, vio_rt_pipeline_ce)
        Z_PARAM_OBJECT_OF_CLASS(tex_zval, vio_texture_ce)
        Z_PARAM_LONG(binding)
    ZEND_PARSE_PARAMETERS_END();
    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    vio_rt_pipeline_object *p = Z_VIO_RT_PIPELINE_P(p_zval);
    vio_texture_object *tex = Z_VIO_TEXTURE_P(tex_zval);
    if (binding < 1 || binding > 15) {
        zend_argument_value_error(4, "must be 1..15 (binding 0 is the acceleration structure)");
        RETURN_THROWS();
    }
    if (!ctx->initialized || !p->valid || p->backend != ctx->backend) {
        php_error_docref(NULL, E_WARNING, "vio_rt_bind_texture: the pipeline was not built on this context's backend");
        return;
    }
    if (!tex->backend_texture) {
        php_error_docref(NULL, E_WARNING, "vio_rt_bind_texture: the texture has no backend image on this context");
        return;
    }
    vio_rt_bind_resource(p, Z_OBJ_P(tex_zval), (int)binding, VIO_RT_BIND_TEXTURE, "vio_rt_bind_texture");
}

/* vio_trace_rays($ctx, $pipeline, $w, $h, $d = 1) against the bound acceleration
 * structure: synchronous outside a frame, recorded in order with the frame's
 * draws and dispatches inside one (A13); vio_storage_buffer_read waits. */
ZEND_FUNCTION(vio_trace_rays)
{
    zval *ctx_zval, *p_zval;
    zend_long w, h, d = 1;
    ZEND_PARSE_PARAMETERS_START(4, 5)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_OBJECT_OF_CLASS(p_zval, vio_rt_pipeline_ce)
        Z_PARAM_LONG(w)
        Z_PARAM_LONG(h)
        Z_PARAM_OPTIONAL
        Z_PARAM_LONG(d)
    ZEND_PARSE_PARAMETERS_END();
    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    vio_rt_pipeline_object *p = Z_VIO_RT_PIPELINE_P(p_zval);
    if (w < 1 || h < 1 || d < 1 || w > 65536 || h > 65536 || d > 65536 || w * h * d > (zend_long)1 << 30) {
        zend_argument_value_error(3, "width, height and depth must be >= 1 (at most 2^30 rays)");
        RETURN_THROWS();
    }
    if (!ctx->initialized || !p->valid || p->backend != ctx->backend || !ctx->backend->trace_rays) {
        php_error_docref(NULL, E_WARNING, "vio_trace_rays: the pipeline was not built on this context's backend");
        return;
    }
    vio_rt_buffer_binding b[VIO_RT_MAX_BUFFERS];
    for (int i = 0; i < p->buffer_count; i++) {
        b[i].binding = p->bindings[i];
        b[i].kind = p->kinds[i];
        if (p->kinds[i] == VIO_RT_BIND_TEXTURE) b[i].backend_buffer = vio_texture_from_obj(p->buffers[i])->backend_texture;
        else b[i].backend_buffer = vio_buffer_from_obj(p->buffers[i])->backend_buffer;
    }
    if (ctx->backend->trace_rays(p->backend_pipeline, b, p->buffer_count, (int)w, (int)h, (int)d) != 0) {
        php_error_docref(NULL, E_WARNING, "vio_trace_rays: the backend could not trace");
    }
}

/* ── Work graphs (VIO_FEATURE_WORK_GRAPHS) ──────────────────────────── */

/* vio_work_graph($ctx, ['hlsl' => lib_6_8 source, 'entry' => node name,
 * 'record_size' => bytes]): an executable graph over every node of the
 * library; `entry` is the node vio_dispatch_graph() feeds with CPU records. */
ZEND_FUNCTION(vio_work_graph)
{
    zval *ctx_zval;
    HashTable *desc;
    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_ARRAY_HT(desc)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    if (!ctx->initialized || !ctx->backend) {
        php_error_docref(NULL, E_WARNING, "vio_work_graph: context not initialized");
        RETURN_FALSE;
    }
    if (!(ctx->backend->supports_feature && ctx->backend->supports_feature(VIO_FEATURE_WORK_GRAPHS))
        || !ctx->backend->create_work_graph) {
        php_error_docref(NULL, E_WARNING, "vio_work_graph: backend '%s' has no work graphs (VIO_FEATURE_WORK_GRAPHS = 0)",
                         ctx->backend->name);
        RETURN_FALSE;
    }
    zval *hz = zend_hash_str_find(desc, "hlsl", sizeof("hlsl") - 1);
    if (!hz || Z_TYPE_P(hz) != IS_STRING || Z_STRLEN_P(hz) == 0) {
        zend_argument_value_error(2, "needs 'hlsl' => lib_6_8 source");
        RETURN_THROWS();
    }
    zval *ez = zend_hash_str_find(desc, "entry", sizeof("entry") - 1);
    if (!ez || Z_TYPE_P(ez) != IS_STRING || Z_STRLEN_P(ez) == 0 || Z_STRLEN_P(ez) > 255) {
        zend_argument_value_error(2, "needs 'entry' => the name of the node that takes CPU records");
        RETURN_THROWS();
    }
    zval *rz = zend_hash_str_find(desc, "record_size", sizeof("record_size") - 1);
    zend_long record_size = rz ? zval_get_long(rz) : 0;
    if (record_size < 1 || record_size > 32768) {
        zend_argument_value_error(2, "'record_size' must be 1..32768 bytes");
        RETURN_THROWS();
    }
    char *error = NULL;
    void *graph = ctx->backend->create_work_graph(Z_STRVAL_P(hz), Z_STRVAL_P(ez), (int)record_size, &error);
    if (!graph) {
        php_error_docref(NULL, E_WARNING, "vio_work_graph: %s", error ? error : "the backend could not build it");
        if (error) efree(error);
        RETURN_FALSE;
    }
    object_init_ex(return_value, vio_work_graph_ce);
    vio_work_graph_object *g = Z_VIO_WORK_GRAPH_P(return_value);
    g->backend_graph = graph;
    g->backend = ctx->backend;
    g->record_size = (int)record_size;
    g->valid = 1;
}

/* vio_work_graph_bind_buffer($ctx, $graph, $buffer, $slot): the graph's nodes
 * see $buffer as RW(ByteAddress|Structured)Buffer at register(u<slot>). */
ZEND_FUNCTION(vio_work_graph_bind_buffer)
{
    zval *ctx_zval, *g_zval, *buf_zval;
    zend_long slot;
    ZEND_PARSE_PARAMETERS_START(4, 4)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_OBJECT_OF_CLASS(g_zval, vio_work_graph_ce)
        Z_PARAM_OBJECT_OF_CLASS(buf_zval, vio_buffer_ce)
        Z_PARAM_LONG(slot)
    ZEND_PARSE_PARAMETERS_END();
    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    vio_work_graph_object *g = Z_VIO_WORK_GRAPH_P(g_zval);
    vio_buffer_object *buf = Z_VIO_BUFFER_P(buf_zval);
    if (slot < 0 || slot >= VIO_WORK_GRAPH_MAX_BUFFERS) {
        zend_argument_value_error(4, "must be 0..%d", VIO_WORK_GRAPH_MAX_BUFFERS - 1);
        RETURN_THROWS();
    }
    if (!ctx->initialized || !ctx->backend || !g->valid || g->backend != ctx->backend
        || !ctx->backend->work_graph_bind_buffer || !buf->valid || !buf->backend_buffer) {
        php_error_docref(NULL, E_WARNING, "vio_work_graph_bind_buffer: graph or buffer not from this context's backend");
        return;
    }
    /* The graph keeps the buffer alive while it is bound. */
    if (g->buffers[slot]) OBJ_RELEASE(g->buffers[slot]);
    g->buffers[slot] = Z_OBJ_P(buf_zval);
    GC_ADDREF(g->buffers[slot]);
    ctx->backend->work_graph_bind_buffer(g->backend_graph, buf->backend_buffer, (int)slot);
}

/* vio_dispatch_graph($ctx, $graph, $records, $count): $count records of the
 * graph's record_size bytes each go to the entry node. Outside a frame the
 * call waits for the graph; inside one it runs in order with the frame. */
ZEND_FUNCTION(vio_dispatch_graph)
{
    zval *ctx_zval, *g_zval;
    zend_string *records;
    zend_long count;
    ZEND_PARSE_PARAMETERS_START(4, 4)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_OBJECT_OF_CLASS(g_zval, vio_work_graph_ce)
        Z_PARAM_STR(records)
        Z_PARAM_LONG(count)
    ZEND_PARSE_PARAMETERS_END();
    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    vio_work_graph_object *g = Z_VIO_WORK_GRAPH_P(g_zval);
    if (count < 1 || count > 0xFFFFFF) {
        zend_argument_value_error(4, "must be 1..16777215");
        RETURN_THROWS();
    }
    if (!g->valid || ZSTR_LEN(records) < (size_t)count * (size_t)g->record_size) {
        zend_argument_value_error(3, "must hold %d records of %d bytes", (int)count, g->record_size);
        RETURN_THROWS();
    }
    if (!ctx->initialized || !ctx->backend || g->backend != ctx->backend || !ctx->backend->dispatch_graph) {
        php_error_docref(NULL, E_WARNING, "vio_dispatch_graph: graph not built on this context's backend");
        return;
    }
    ctx->backend->dispatch_graph(g->backend_graph, ZSTR_VAL(records), (int)count);
}

/* ── Image comparison (VRT) ───────────────────────────────────────── */

ZEND_FUNCTION(vio_compare_images)
{
    char *ref_path, *cur_path;
    size_t ref_len, cur_len;
    HashTable *options_ht = NULL;

    ZEND_PARSE_PARAMETERS_START(2, 3)
        Z_PARAM_STRING(ref_path, ref_len)
        Z_PARAM_STRING(cur_path, cur_len)
        Z_PARAM_OPTIONAL
        Z_PARAM_ARRAY_HT_OR_NULL(options_ht)
    ZEND_PARSE_PARAMETERS_END();

    double threshold = 0.01;
    if (options_ht) {
        zval *val;
        if ((val = zend_hash_str_find(options_ht, "threshold", sizeof("threshold") - 1)) != NULL) {
            threshold = zval_get_double(val);
        }
    }

    int rw, rh, rn, cw, ch, cn;
    unsigned char *ref_data = vio_image_load(ref_path, &rw, &rh, &rn, 4);
    if (!ref_data) {
        php_error_docref(NULL, E_WARNING, "Failed to load reference image: %s", ref_path);
        RETURN_FALSE;
    }

    unsigned char *cur_data = vio_image_load(cur_path, &cw, &ch, &cn, 4);
    if (!cur_data) {
        vio_image_free(ref_data);
        php_error_docref(NULL, E_WARNING, "Failed to load current image: %s", cur_path);
        RETURN_FALSE;
    }

    if (rw != cw || rh != ch) {
        vio_image_free(ref_data);
        vio_image_free(cur_data);
        array_init(return_value);
        add_assoc_bool(return_value, "passed", 0);
        add_assoc_double(return_value, "diff_ratio", 1.0);
        add_assoc_long(return_value, "diff_pixels", (zend_long)rw * rh);
        add_assoc_string(return_value, "error", "Image dimensions differ");
        return;
    }

    size_t total_pixels = (size_t)rw * rh;
    size_t diff_count = 0;
    unsigned char *diff_data = emalloc(total_pixels * 4);

    for (size_t i = 0; i < total_pixels; i++) {
        size_t off = i * 4;
        int dr = abs((int)ref_data[off] - (int)cur_data[off]);
        int dg = abs((int)ref_data[off + 1] - (int)cur_data[off + 1]);
        int db = abs((int)ref_data[off + 2] - (int)cur_data[off + 2]);
        int da = abs((int)ref_data[off + 3] - (int)cur_data[off + 3]);

        if (dr > 0 || dg > 0 || db > 0 || da > 0) {
            diff_count++;
            /* Highlight diff in red, intensity = max channel diff */
            int maxd = dr;
            if (dg > maxd) maxd = dg;
            if (db > maxd) maxd = db;
            if (da > maxd) maxd = da;
            diff_data[off]     = (unsigned char)(maxd < 255 ? 128 + maxd / 2 : 255);
            diff_data[off + 1] = 0;
            diff_data[off + 2] = 0;
            diff_data[off + 3] = 255;
        } else {
            /* Same pixel: dim grayscale */
            unsigned char gray = (unsigned char)((ref_data[off] + ref_data[off + 1] + ref_data[off + 2]) / 6);
            diff_data[off]     = gray;
            diff_data[off + 1] = gray;
            diff_data[off + 2] = gray;
            diff_data[off + 3] = 255;
        }
    }

    double diff_ratio = (double)diff_count / (double)total_pixels;
    int passed = diff_ratio <= threshold;

    /* Store diff image data as a string for vio_save_diff_image */
    zend_string *diff_str = zend_string_init((char *)diff_data, total_pixels * 4, 0);
    efree(diff_data);

    vio_image_free(ref_data);
    vio_image_free(cur_data);

    array_init(return_value);
    add_assoc_bool(return_value, "passed", passed);
    add_assoc_double(return_value, "diff_ratio", diff_ratio);
    add_assoc_long(return_value, "diff_pixels", (zend_long)diff_count);
    add_assoc_long(return_value, "width", rw);
    add_assoc_long(return_value, "height", rh);
    add_assoc_str(return_value, "diff_data", diff_str);
}

ZEND_FUNCTION(vio_save_diff_image)
{
    HashTable *diff_ht;
    char *path;
    size_t path_len;

    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_ARRAY_HT(diff_ht)
        Z_PARAM_STRING(path, path_len)
    ZEND_PARSE_PARAMETERS_END();

    zval *w_val = zend_hash_str_find(diff_ht, "width", sizeof("width") - 1);
    zval *h_val = zend_hash_str_find(diff_ht, "height", sizeof("height") - 1);
    zval *data_val = zend_hash_str_find(diff_ht, "diff_data", sizeof("diff_data") - 1);

    if (!w_val || !h_val || !data_val || Z_TYPE_P(data_val) != IS_STRING) {
        php_error_docref(NULL, E_WARNING, "Invalid diff result array (missing width/height/diff_data)");
        RETURN_FALSE;
    }

    int w = (int)zval_get_long(w_val);
    int h = (int)zval_get_long(h_val);
    size_t expected = (size_t)w * h * 4;

    if (Z_STRLEN_P(data_val) != expected) {
        php_error_docref(NULL, E_WARNING, "Diff data size mismatch");
        RETURN_FALSE;
    }

    int ok = stbi_write_png(path, w, h, 4, Z_STRVAL_P(data_val), w * 4);
    RETURN_BOOL(ok);
}

/* ── Video recording functions ────────────────────────────────────── */

#ifdef HAVE_FFMPEG
ZEND_FUNCTION(vio_recorder)
{
    zval *ctx_zval;
    HashTable *config_ht;

    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_ARRAY_HT(config_ht)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);

    if (!ctx->initialized) {
        php_error_docref(NULL, E_WARNING, "Context not initialized");
        RETURN_FALSE;
    }

    /* Parse config */
    zval *val;
    char *path = NULL;
    int fps = 30;
    char *codec = NULL;

    if ((val = zend_hash_str_find(config_ht, "path", sizeof("path") - 1)) != NULL) {
        path = Z_STRVAL_P(val);
    }
    if (!path || !path[0]) {
        php_error_docref(NULL, E_WARNING, "Recording 'path' is required");
        RETURN_FALSE;
    }
    if ((val = zend_hash_str_find(config_ht, "fps", sizeof("fps") - 1)) != NULL) {
        fps = (int)zval_get_long(val);
        if (fps <= 0) fps = 30;
    }
    if ((val = zend_hash_str_find(config_ht, "codec", sizeof("codec") - 1)) != NULL && Z_TYPE_P(val) == IS_STRING) {
        codec = Z_STRVAL_P(val);
    }
    /* 'encoder': auto | hardware | software | an FFmpeg encoder name ('codec' is the old spelling) */
    if ((val = zend_hash_str_find(config_ht, "encoder", sizeof("encoder") - 1)) != NULL && Z_TYPE_P(val) == IS_STRING) {
        codec = Z_STRVAL_P(val);
    }

    /* Create recorder object */
    zval obj;
    object_init_ex(&obj, vio_recorder_ce);
    vio_recorder_object *rec = Z_VIO_RECORDER_P(&obj);

    int ret = vio_recorder_init(rec, path, ctx->config.width, ctx->config.height, fps, codec, ctx->backend);
    if (ret != 0) {
        php_error_docref(NULL, E_WARNING, "Failed to initialize recorder (error %d)", ret);
        zval_ptr_dtor(&obj);
        RETURN_FALSE;
    }

    RETURN_COPY_VALUE(&obj);
}

ZEND_FUNCTION(vio_recorder_capture)
{
    zval *rec_zval, *ctx_zval;

    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT_OF_CLASS(rec_zval, vio_recorder_ce)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
    ZEND_PARSE_PARAMETERS_END();

    vio_recorder_object *rec = Z_VIO_RECORDER_P(rec_zval);
    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);

    if (!rec->recording) {
        php_error_docref(NULL, E_WARNING, "Recorder is not active");
        RETURN_FALSE;
    }

    int w = ctx->config.width;
    int h = ctx->config.height;

    /* Zero copy: the GPU copies the frame into the encoder's texture. */
    if (rec->zero_copy && rec->backend == ctx->backend) {
        int zret = vio_recorder_write_gpu(rec);
        if (zret < 0) {
            php_error_docref(NULL, E_WARNING, "Failed to encode frame (error %d)", zret);
            RETURN_FALSE;
        }
        RETURN_TRUE;
    }
    if (rec->zero_copy) {
        php_error_docref(NULL, E_WARNING, "vio_recorder_capture: this recorder encodes the frames of the context it was made for");
        RETURN_FALSE;
    }

    size_t size = (size_t)w * h * 4;
    unsigned char *pixels = emalloc(size);
    if (vio_capture_rgba(ctx, w, h, pixels) != 0) {
        efree(pixels);
        php_error_docref(NULL, E_WARNING, "Capture not supported for this backend");
        RETURN_FALSE;
    }
    int ret = vio_recorder_write_rgba(rec, pixels);
    efree(pixels);

    if (ret < 0) {
        php_error_docref(NULL, E_WARNING, "Failed to encode frame (error %d)", ret);
        RETURN_FALSE;
    }
    RETURN_TRUE;
}

ZEND_FUNCTION(vio_recorder_stop)
{
    zval *rec_zval;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT_OF_CLASS(rec_zval, vio_recorder_ce)
    ZEND_PARSE_PARAMETERS_END();

    vio_recorder_object *rec = Z_VIO_RECORDER_P(rec_zval);

    if (rec->initialized) {
        vio_recorder_finalize(rec);
    }
}

ZEND_FUNCTION(vio_recorder_info)
{
    zval *rec_zval;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT_OF_CLASS(rec_zval, vio_recorder_ce)
    ZEND_PARSE_PARAMETERS_END();

    vio_recorder_object *rec = Z_VIO_RECORDER_P(rec_zval);
    array_init(return_value);
    add_assoc_string(return_value, "encoder", rec->encoder);
    add_assoc_bool(return_value, "hardware", rec->hardware);
    add_assoc_bool(return_value, "zero_copy", rec->zero_copy);
    add_assoc_long(return_value, "frames", (zend_long)rec->frame_count);
    add_assoc_long(return_value, "width", rec->width);
    add_assoc_long(return_value, "height", rec->height);
    add_assoc_long(return_value, "fps", rec->fps);
    add_assoc_bool(return_value, "recording", rec->recording);
}

ZEND_FUNCTION(vio_video_info)
{
    zend_string *path;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_PATH_STR(path)
    ZEND_PARSE_PARAMETERS_END();

    int w = 0, h = 0, frames = 0;
    double fps = 0.0;
    char codec[64];
    if (vio_video_probe(ZSTR_VAL(path), &w, &h, &frames, &fps, codec, sizeof(codec)) != 0) RETURN_FALSE;
    array_init(return_value);
    add_assoc_long(return_value, "width", w);
    add_assoc_long(return_value, "height", h);
    add_assoc_long(return_value, "frames", frames);
    add_assoc_double(return_value, "fps", fps);
    add_assoc_string(return_value, "codec", codec);
}

ZEND_FUNCTION(vio_video_frame)
{
    zend_string *path;
    zend_long index;

    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_PATH_STR(path)
        Z_PARAM_LONG(index)
    ZEND_PARSE_PARAMETERS_END();

    if (index < 0 || index > INT_MAX) {
        zend_argument_value_error(2, "must be a frame index >= 0");
        RETURN_THROWS();
    }
    int w = 0, h = 0;
    unsigned char *rgba = vio_video_decode(ZSTR_VAL(path), (int)index, &w, &h);
    if (!rgba) RETURN_FALSE;
    array_init(return_value);
    add_assoc_long(return_value, "width", w);
    add_assoc_long(return_value, "height", h);
    add_assoc_stringl(return_value, "data", (char *)rgba, (size_t)w * h * 4);
    efree(rgba);
}

/* ── Network streaming functions ──────────────────────────────────── */

ZEND_FUNCTION(vio_stream)
{
    zval *ctx_zval;
    HashTable *config_ht;

    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_ARRAY_HT(config_ht)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);

    if (!ctx->initialized) {
        php_error_docref(NULL, E_WARNING, "Context not initialized");
        RETURN_FALSE;
    }

    zval *val;
    char *url = NULL;
    int fps = 30;
    int bitrate = 2000000;
    char *codec = NULL;
    char *format = NULL;

    if ((val = zend_hash_str_find(config_ht, "url", sizeof("url") - 1)) != NULL) {
        url = Z_STRVAL_P(val);
    }
    if (!url || !url[0]) {
        php_error_docref(NULL, E_WARNING, "Stream 'url' is required");
        RETURN_FALSE;
    }
    if ((val = zend_hash_str_find(config_ht, "fps", sizeof("fps") - 1)) != NULL) {
        fps = (int)zval_get_long(val);
        if (fps <= 0) fps = 30;
    }
    if ((val = zend_hash_str_find(config_ht, "bitrate", sizeof("bitrate") - 1)) != NULL) {
        bitrate = (int)zval_get_long(val);
        if (bitrate <= 0) bitrate = 2000000;
    }
    if ((val = zend_hash_str_find(config_ht, "codec", sizeof("codec") - 1)) != NULL) {
        codec = Z_STRVAL_P(val);
    }
    if ((val = zend_hash_str_find(config_ht, "format", sizeof("format") - 1)) != NULL) {
        format = Z_STRVAL_P(val);
    }

    zval obj;
    object_init_ex(&obj, vio_stream_ce);
    vio_stream_object *st = Z_VIO_STREAM_P(&obj);

    int ret = vio_stream_init(st, url, ctx->config.width, ctx->config.height, fps, bitrate, codec, format);
    if (ret != 0) {
        php_error_docref(NULL, E_WARNING, "Failed to initialize stream (error %d)", ret);
        zval_ptr_dtor(&obj);
        RETURN_FALSE;
    }

    RETURN_COPY_VALUE(&obj);
}

ZEND_FUNCTION(vio_stream_push)
{
    zval *st_zval, *ctx_zval;

    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT_OF_CLASS(st_zval, vio_stream_ce)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
    ZEND_PARSE_PARAMETERS_END();

    vio_stream_object *st = Z_VIO_STREAM_P(st_zval);
    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);

    if (!st->streaming) {
        php_error_docref(NULL, E_WARNING, "Stream is not active");
        RETURN_FALSE;
    }

    int w = ctx->config.width;
    int h = ctx->config.height;

    size_t size = (size_t)w * h * 4;
    unsigned char *pixels = emalloc(size);
    if (vio_capture_rgba(ctx, w, h, pixels) != 0) {
        efree(pixels);
        php_error_docref(NULL, E_WARNING, "Stream push not supported for this backend");
        RETURN_FALSE;
    }
    int ret = vio_stream_write_rgba(st, pixels);
    efree(pixels);

    if (ret < 0) {
        php_error_docref(NULL, E_WARNING, "Failed to encode/send frame (error %d)", ret);
        RETURN_FALSE;
    }
    RETURN_TRUE;
}

ZEND_FUNCTION(vio_stream_stop)
{
    zval *st_zval;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT_OF_CLASS(st_zval, vio_stream_ce)
    ZEND_PARSE_PARAMETERS_END();

    vio_stream_object *st = Z_VIO_STREAM_P(st_zval);

    if (st->initialized) {
        vio_stream_finalize(st);
    }
}

#else /* !HAVE_FFMPEG */
ZEND_FUNCTION(vio_recorder)
{
    php_error_docref(NULL, E_WARNING, "Video recording requires FFmpeg (compile with --with-ffmpeg)");
    RETURN_FALSE;
}
ZEND_FUNCTION(vio_recorder_capture)
{
    php_error_docref(NULL, E_WARNING, "Video recording requires FFmpeg (compile with --with-ffmpeg)");
    RETURN_FALSE;
}
ZEND_FUNCTION(vio_recorder_stop)
{
    php_error_docref(NULL, E_WARNING, "Video recording requires FFmpeg (compile with --with-ffmpeg)");
}
ZEND_FUNCTION(vio_recorder_info)
{
    php_error_docref(NULL, E_WARNING, "Video recording requires FFmpeg (compile with --with-ffmpeg)");
    RETURN_FALSE;
}
ZEND_FUNCTION(vio_video_info)
{
    php_error_docref(NULL, E_WARNING, "Reading video requires FFmpeg (compile with --with-ffmpeg)");
    RETURN_FALSE;
}
ZEND_FUNCTION(vio_video_frame)
{
    php_error_docref(NULL, E_WARNING, "Reading video requires FFmpeg (compile with --with-ffmpeg)");
    RETURN_FALSE;
}
ZEND_FUNCTION(vio_stream)
{
    php_error_docref(NULL, E_WARNING, "Streaming requires FFmpeg (compile with --with-ffmpeg)");
    RETURN_FALSE;
}
ZEND_FUNCTION(vio_stream_push)
{
    php_error_docref(NULL, E_WARNING, "Streaming requires FFmpeg (compile with --with-ffmpeg)");
    RETURN_FALSE;
}
ZEND_FUNCTION(vio_stream_stop)
{
    php_error_docref(NULL, E_WARNING, "Streaming requires FFmpeg (compile with --with-ffmpeg)");
}
#endif /* HAVE_FFMPEG */

/* ── Gamepad functions ────────────────────────────────────────────── */

ZEND_FUNCTION(vio_gamepads)
{
    ZEND_PARSE_PARAMETERS_NONE();

    array_init(return_value);

    for (int jid = 0; jid < VIO_GAMEPAD_SLOTS; jid++) {
        if (vio_virtual_gamepad_get(jid)) {
            add_next_index_long(return_value, jid);
            continue;
        }
        if (!vio_gamepad_physical_hidden() && vio_plat()->joystick_present(jid)) {
            add_next_index_long(return_value, jid);
        }
    }
}

ZEND_FUNCTION(vio_gamepad_connected)
{
    zend_long id;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_LONG(id)
    ZEND_PARSE_PARAMETERS_END();

    if (id >= 0 && id < VIO_GAMEPAD_SLOTS && vio_virtual_gamepad_get((int)id)) {
        RETURN_TRUE;
    }
    if (id >= 0 && id <= VIO_PLATFORM_JOYSTICK_LAST && !vio_gamepad_physical_hidden()) {
        RETURN_BOOL(vio_plat()->joystick_present((int)id));
    }
    RETURN_FALSE;
}

ZEND_FUNCTION(vio_gamepad_name)
{
    zend_long id;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_LONG(id)
    ZEND_PARSE_PARAMETERS_END();

    const vio_gamepad_snapshot *vpad = (id >= 0 && id < VIO_GAMEPAD_SLOTS) ? vio_virtual_gamepad_get((int)id) : NULL;
    if (vpad) {
        RETURN_STRING(vpad->name);
    }
    if (id >= 0 && id <= VIO_PLATFORM_JOYSTICK_LAST && !vio_gamepad_physical_hidden() && vio_plat()->joystick_present((int)id)) {
        const char *name = vio_plat()->joystick_is_gamepad((int)id)
            ? vio_plat()->gamepad_name((int)id)
            : vio_plat()->joystick_name((int)id);
        if (name) {
            RETURN_STRING(name);
        }
    }
    RETURN_NULL();
}

ZEND_FUNCTION(vio_gamepad_buttons)
{
    zend_long id;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_LONG(id)
    ZEND_PARSE_PARAMETERS_END();

    array_init(return_value);

    const vio_gamepad_snapshot *vpad = (id >= 0 && id < VIO_GAMEPAD_SLOTS) ? vio_virtual_gamepad_get((int)id) : NULL;
    if (vpad) {
        for (int i = 0; i < VIO_GAMEPAD_BUTTON_COUNT; i++) {
            add_index_bool(return_value, i, vpad->buttons[i]);
        }
        return;
    }
    if (id >= 0 && id <= VIO_PLATFORM_JOYSTICK_LAST && !vio_gamepad_physical_hidden()) {
        unsigned char buttons[VIO_GAMEPAD_BUTTON_COUNT];
        float axes[VIO_GAMEPAD_AXIS_COUNT];
        if (vio_plat()->gamepad_state((int)id, buttons, axes)) {
            for (int i = 0; i < VIO_GAMEPAD_BUTTON_COUNT; i++) {
                add_index_bool(return_value, i, buttons[i]);
            }
            return;
        }
        /* Fallback: raw joystick buttons */
        int count = 0;
        const unsigned char *raw = vio_plat()->joystick_buttons((int)id, &count);
        if (raw) {
            for (int i = 0; i < count; i++) {
                add_index_bool(return_value, i, raw[i] != 0);
            }
        }
    }
}

ZEND_FUNCTION(vio_gamepad_axes)
{
    zend_long id;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_LONG(id)
    ZEND_PARSE_PARAMETERS_END();

    array_init(return_value);

    const vio_gamepad_snapshot *vpad = (id >= 0 && id < VIO_GAMEPAD_SLOTS) ? vio_virtual_gamepad_get((int)id) : NULL;
    if (vpad) {
        for (int i = 0; i < VIO_GAMEPAD_AXIS_COUNT; i++) {
            add_index_double(return_value, i, (double)vpad->axes[i]);
        }
        return;
    }
    if (id >= 0 && id <= VIO_PLATFORM_JOYSTICK_LAST && !vio_gamepad_physical_hidden()) {
        unsigned char buttons[VIO_GAMEPAD_BUTTON_COUNT];
        float axes[VIO_GAMEPAD_AXIS_COUNT];
        if (vio_plat()->gamepad_state((int)id, buttons, axes)) {
            for (int i = 0; i < VIO_GAMEPAD_AXIS_COUNT; i++) {
                add_index_double(return_value, i, (double)axes[i]);
            }
            return;
        }
        /* Fallback: raw joystick axes */
        int count = 0;
        const float *raw = vio_plat()->joystick_axes((int)id, &count);
        if (raw) {
            for (int i = 0; i < count; i++) {
                add_index_double(return_value, i, (double)raw[i]);
            }
        }
    }
}

ZEND_FUNCTION(vio_gamepad_triggers)
{
    zend_long id;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_LONG(id)
    ZEND_PARSE_PARAMETERS_END();

    array_init(return_value);

    const vio_gamepad_snapshot *vpad = (id >= 0 && id < VIO_GAMEPAD_SLOTS) ? vio_virtual_gamepad_get((int)id) : NULL;
    if (vpad) {
        add_assoc_double(return_value, "left", (double)vpad->axes[VIO_GAMEPAD_AXIS_LEFT_TRIGGER]);
        add_assoc_double(return_value, "right", (double)vpad->axes[VIO_GAMEPAD_AXIS_RIGHT_TRIGGER]);
        return;
    }
    if (id >= 0 && id <= VIO_PLATFORM_JOYSTICK_LAST && !vio_gamepad_physical_hidden()) {
        unsigned char buttons[VIO_GAMEPAD_BUTTON_COUNT];
        float axes[VIO_GAMEPAD_AXIS_COUNT];
        if (vio_plat()->gamepad_state((int)id, buttons, axes)) {
            add_assoc_double(return_value, "left", (double)axes[VIO_GAMEPAD_AXIS_LEFT_TRIGGER]);
            add_assoc_double(return_value, "right", (double)axes[VIO_GAMEPAD_AXIS_RIGHT_TRIGGER]);
            return;
        }
    }
    add_assoc_double(return_value, "left", 0.0);
    add_assoc_double(return_value, "right", 0.0);
}

/* ── Constant registration helper ─────────────────────────────────── */

static void vio_register_constants(int module_number)
{
    /* Format */
    REGISTER_LONG_CONSTANT("VIO_FLOAT1", VIO_FLOAT1, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FLOAT2", VIO_FLOAT2, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FLOAT3", VIO_FLOAT3, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FLOAT4", VIO_FLOAT4, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_INT1", VIO_INT1, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_INT2", VIO_INT2, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_INT3", VIO_INT3, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_INT4", VIO_INT4, CONST_CS | CONST_PERSISTENT);

    /* Topology */
    REGISTER_LONG_CONSTANT("VIO_TRIANGLES", VIO_TRIANGLES, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_TRIANGLE_STRIP", VIO_TRIANGLE_STRIP, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_TRIANGLE_FAN", VIO_TRIANGLE_FAN, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_LINES", VIO_LINES, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_LINE_STRIP", VIO_LINE_STRIP, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_POINTS", VIO_POINTS, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_PATCHES", VIO_PATCHES, CONST_CS | CONST_PERSISTENT);

    /* Cull mode */
    REGISTER_LONG_CONSTANT("VIO_CULL_NONE", VIO_CULL_NONE, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_CULL_BACK", VIO_CULL_BACK, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_CULL_FRONT", VIO_CULL_FRONT, CONST_CS | CONST_PERSISTENT);

    /* Blend mode */
    REGISTER_LONG_CONSTANT("VIO_BLEND_NONE", VIO_BLEND_NONE, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_BLEND_ALPHA", VIO_BLEND_ALPHA, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_BLEND_ADDITIVE", VIO_BLEND_ADDITIVE, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_BLEND_PREMULTIPLIED", VIO_BLEND_PREMULTIPLIED, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_BLEND_MULTIPLY", VIO_BLEND_MULTIPLY, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_BLEND_SCREEN", VIO_BLEND_SCREEN, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_BLEND_MIN", VIO_BLEND_MIN, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_BLEND_MAX", VIO_BLEND_MAX, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_COLOR_R", VIO_COLOR_R, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_COLOR_G", VIO_COLOR_G, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_COLOR_B", VIO_COLOR_B, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_COLOR_A", VIO_COLOR_A, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_COLOR_RGB", VIO_COLOR_RGB, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_COLOR_RGBA", VIO_COLOR_RGBA, CONST_CS | CONST_PERSISTENT);

    /* Index width (vio_mesh 'index_type'; default = automatic) */
    REGISTER_LONG_CONSTANT("VIO_INDEX_UINT16", 2, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_INDEX_UINT32", 4, CONST_CS | CONST_PERSISTENT);

    /* Depth function */
    REGISTER_LONG_CONSTANT("VIO_DEPTH_LESS", VIO_DEPTH_LESS, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_DEPTH_LEQUAL", VIO_DEPTH_LEQUAL, CONST_CS | CONST_PERSISTENT);

    /* Stencil: comparison functions + operations (vio_pipeline 'stencil') */
    REGISTER_LONG_CONSTANT("VIO_CMP_NEVER", VIO_CMP_NEVER, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_CMP_LESS", VIO_CMP_LESS, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_CMP_EQUAL", VIO_CMP_EQUAL, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_CMP_LEQUAL", VIO_CMP_LEQUAL, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_CMP_GREATER", VIO_CMP_GREATER, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_CMP_NOTEQUAL", VIO_CMP_NOTEQUAL, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_CMP_GEQUAL", VIO_CMP_GEQUAL, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_CMP_ALWAYS", VIO_CMP_ALWAYS, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_STENCIL_KEEP", VIO_STENCIL_KEEP, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_STENCIL_ZERO", VIO_STENCIL_ZERO, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_STENCIL_REPLACE", VIO_STENCIL_REPLACE, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_STENCIL_INCR", VIO_STENCIL_INCR, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_STENCIL_DECR", VIO_STENCIL_DECR, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_STENCIL_INVERT", VIO_STENCIL_INVERT, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_STENCIL_INCR_WRAP", VIO_STENCIL_INCR_WRAP, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_STENCIL_DECR_WRAP", VIO_STENCIL_DECR_WRAP, CONST_CS | CONST_PERSISTENT);

    /* Cursor mode */
    REGISTER_LONG_CONSTANT("VIO_CURSOR_NORMAL", 0, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_CURSOR_DISABLED", 1, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_CURSOR_HIDDEN", 2, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_CURSOR_SHAPE_ARROW", VIO_PLATFORM_SHAPE_ARROW, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_CURSOR_SHAPE_IBEAM", VIO_PLATFORM_SHAPE_IBEAM, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_CURSOR_SHAPE_CROSSHAIR", VIO_PLATFORM_SHAPE_CROSSHAIR, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_CURSOR_SHAPE_HAND", VIO_PLATFORM_SHAPE_HAND, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_CURSOR_SHAPE_RESIZE_EW", VIO_PLATFORM_SHAPE_RESIZE_EW, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_CURSOR_SHAPE_RESIZE_NS", VIO_PLATFORM_SHAPE_RESIZE_NS, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_CURSOR_SHAPE_RESIZE_NWSE", VIO_PLATFORM_SHAPE_RESIZE_NWSE, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_CURSOR_SHAPE_RESIZE_NESW", VIO_PLATFORM_SHAPE_RESIZE_NESW, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_CURSOR_SHAPE_RESIZE_ALL", VIO_PLATFORM_SHAPE_RESIZE_ALL, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_CURSOR_SHAPE_NOT_ALLOWED", VIO_PLATFORM_SHAPE_NOT_ALLOWED, CONST_CS | CONST_PERSISTENT);

    /* Touch phase (vio_touch_get/inject) */
    REGISTER_LONG_CONSTANT("VIO_TOUCH_BEGAN", VIO_TOUCH_BEGAN, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_TOUCH_MOVED", VIO_TOUCH_MOVED, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_TOUCH_STATIONARY", VIO_TOUCH_STATIONARY, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_TOUCH_ENDED", VIO_TOUCH_ENDED, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_TOUCH_CANCELLED", VIO_TOUCH_CANCELLED, CONST_CS | CONST_PERSISTENT);

    /* Shader format */
    REGISTER_LONG_CONSTANT("VIO_SHADER_AUTO", VIO_SHADER_AUTO, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_SHADER_SPIRV", VIO_SHADER_SPIRV, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_SHADER_GLSL", VIO_SHADER_GLSL, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_SHADER_GLSL_RAW", VIO_SHADER_GLSL_RAW, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_SHADER_MSL", VIO_SHADER_MSL, CONST_CS | CONST_PERSISTENT);

    /* Filter */
    REGISTER_LONG_CONSTANT("VIO_FILTER_NEAREST", VIO_FILTER_NEAREST, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FILTER_LINEAR", VIO_FILTER_LINEAR, CONST_CS | CONST_PERSISTENT);

    /* Wrap */
    REGISTER_LONG_CONSTANT("VIO_WRAP_REPEAT", VIO_WRAP_REPEAT, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_WRAP_CLAMP", VIO_WRAP_CLAMP, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_WRAP_MIRROR", VIO_WRAP_MIRROR, CONST_CS | CONST_PERSISTENT);

    /* Usage */
    REGISTER_LONG_CONSTANT("VIO_POSITION", VIO_POSITION, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_COLOR", VIO_COLOR, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_TEXCOORD", VIO_TEXCOORD, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_NORMAL", VIO_NORMAL, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_TANGENT", VIO_TANGENT, CONST_CS | CONST_PERSISTENT);

    /* Buffer type */
    REGISTER_LONG_CONSTANT("VIO_BUFFER_VERTEX", VIO_BUFFER_VERTEX, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_BUFFER_INDEX", VIO_BUFFER_INDEX, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_BUFFER_UNIFORM", VIO_BUFFER_UNIFORM, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_BUFFER_STORAGE", VIO_BUFFER_STORAGE, CONST_CS | CONST_PERSISTENT);

    /* Compute storage-buffer access (vio_compute_bind_buffer) */
    REGISTER_LONG_CONSTANT("VIO_COMPUTE_READ", 0, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_COMPUTE_WRITE", 1, CONST_CS | CONST_PERSISTENT);

    /* Features */
    REGISTER_LONG_CONSTANT("VIO_FEATURE_COMPUTE", VIO_FEATURE_COMPUTE, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_RAYTRACING", VIO_FEATURE_RAYTRACING, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_TESSELLATION", VIO_FEATURE_TESSELLATION, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_GEOMETRY", VIO_FEATURE_GEOMETRY, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_MULTIVIEW", VIO_FEATURE_MULTIVIEW, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_3D_PIPELINE", VIO_FEATURE_3D_PIPELINE, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_READ_PIXELS", VIO_FEATURE_READ_PIXELS, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_INSTANCED_DRAW", VIO_FEATURE_INSTANCED_DRAW, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_RENDER_TARGET", VIO_FEATURE_RENDER_TARGET, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_RENDER_TARGET_HDR", VIO_FEATURE_RENDER_TARGET_HDR, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_RENDER_TARGET_DEPTH", VIO_FEATURE_RENDER_TARGET_DEPTH, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_RENDER_TARGET_MSAA", VIO_FEATURE_RENDER_TARGET_MSAA, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_CUBEMAP", VIO_FEATURE_CUBEMAP, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_DEPTH_BIAS", VIO_FEATURE_DEPTH_BIAS, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_SCISSOR", VIO_FEATURE_SCISSOR, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_TEXTURE_SWIZZLE", VIO_FEATURE_TEXTURE_SWIZZLE, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_NATIVE_2D_BATCH", VIO_FEATURE_NATIVE_2D_BATCH, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_DEBUG_OUTPUT", VIO_FEATURE_DEBUG_OUTPUT, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_DSA", VIO_FEATURE_DSA, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_BUFFER_STORAGE", VIO_FEATURE_BUFFER_STORAGE, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_TEXTURE_STORAGE", VIO_FEATURE_TEXTURE_STORAGE, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_SEPARATE_SHADERS", VIO_FEATURE_SEPARATE_SHADERS, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_TEXTURE_3D", VIO_FEATURE_TEXTURE_3D, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_RENDER_TARGET_CUBE", VIO_FEATURE_RENDER_TARGET_CUBE, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_MIPMAP_GEN", VIO_FEATURE_MIPMAP_GEN, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_MRT", VIO_FEATURE_MRT, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_MAX_COLOR_ATTACHMENTS", VIO_MAX_COLOR_ATTACHMENTS, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FORMAT_RGBA8", VIO_FORMAT_RGBA8, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FORMAT_RGBA16F", VIO_FORMAT_RGBA16F, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FORMAT_RGBA32F", VIO_FORMAT_RGBA32F, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FORMAT_R11G11B10F", VIO_FORMAT_R11G11B10F, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FORMAT_RG16F", VIO_FORMAT_RG16F, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FORMAT_R16F", VIO_FORMAT_R16F, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FORMAT_R32F", VIO_FORMAT_R32F, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FORMAT_R8", VIO_FORMAT_R8, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_STORAGE_IMAGE", VIO_FEATURE_STORAGE_IMAGE, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_FRAGMENT_STORAGE", VIO_FEATURE_FRAGMENT_STORAGE, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_SAMPLER_FEEDBACK_GLSL", VIO_FEATURE_SAMPLER_FEEDBACK_GLSL, CONST_CS | CONST_PERSISTENT);
    REGISTER_STRING_CONSTANT("VIO_SAMPLER_FEEDBACK_GLSL", (char *)vio_fb_glsl, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_VERTEX_STORAGE", VIO_FEATURE_VERTEX_STORAGE, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_STENCIL", VIO_FEATURE_STENCIL, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_GPU_TIMESTAMP", VIO_FEATURE_GPU_TIMESTAMP, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_FRAME_LATENCY", VIO_FEATURE_FRAME_LATENCY, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_HDR_OUTPUT", VIO_FEATURE_HDR_OUTPUT, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_INDIRECT_DRAW", VIO_FEATURE_INDIRECT_DRAW, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_TEXTURE_ARRAY", VIO_FEATURE_TEXTURE_ARRAY, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_TEXTURE_COMPRESSION_BC", VIO_FEATURE_TEXTURE_COMPRESSION_BC, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_SHADING_RATE", VIO_FEATURE_SHADING_RATE, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_RENDER_TARGET_LAYERED", VIO_FEATURE_RENDER_TARGET_LAYERED, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_LAYERED_RENDER", VIO_FEATURE_LAYERED_RENDER, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_VERTEX_LAYER", VIO_FEATURE_VERTEX_LAYER, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_RT_ALL_LAYERS", VIO_RT_ALL_LAYERS, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_RT_DEPTH", VIO_RT_DEPTH, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_RENDER_TARGET_DEPTH_SAMPLE", VIO_FEATURE_RENDER_TARGET_DEPTH_SAMPLE, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_RENDER_TARGET_STORAGE", VIO_FEATURE_RENDER_TARGET_STORAGE, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_UPSCALER_NATIVE", VIO_FEATURE_UPSCALER_NATIVE, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_UPSCALER_PREPARE", VIO_FEATURE_UPSCALER_PREPARE, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_EXPLICIT_PRESENT", VIO_FEATURE_EXPLICIT_PRESENT, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_MULTI_WINDOW", VIO_FEATURE_MULTI_WINDOW, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_DEPTH_STORAGE", VIO_FEATURE_DEPTH_STORAGE, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_TEXTURE_SRGB", VIO_FEATURE_TEXTURE_SRGB, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_PACKED_SUBMIT", VIO_FEATURE_PACKED_SUBMIT, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_UPSCALER_FSR3", VIO_UPSCALER_FSR3, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_UPSCALER_DLSS", VIO_UPSCALER_DLSS, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_UPSCALER_XESS", VIO_UPSCALER_XESS, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_UPSCALE_NATIVE_AA", VIO_UPSCALE_NATIVE_AA, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_UPSCALE_QUALITY", VIO_UPSCALE_QUALITY, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_UPSCALE_BALANCED", VIO_UPSCALE_BALANCED, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_UPSCALE_PERFORMANCE", VIO_UPSCALE_PERFORMANCE, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_UPSCALE_ULTRA_PERFORMANCE", VIO_UPSCALE_ULTRA_PERFORMANCE, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_UPSCALE_SPATIAL", VIO_UPSCALE_SPATIAL, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_UPSCALE_TEMPORAL", VIO_UPSCALE_TEMPORAL, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_MULTI_VIEWPORT", VIO_FEATURE_MULTI_VIEWPORT, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_MAX_VIEWPORTS", VIO_MAX_VIEWPORTS, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_GEOMETRY_INSTANCING", VIO_FEATURE_GEOMETRY_INSTANCING, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_HLSL_STAGE_OVERRIDE", VIO_FEATURE_HLSL_STAGE_OVERRIDE, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_SUBGROUP", VIO_FEATURE_SUBGROUP, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_SUBGROUP_QUAD", VIO_FEATURE_SUBGROUP_QUAD, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_BARYCENTRICS", VIO_FEATURE_BARYCENTRICS, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_ATOMIC64", VIO_FEATURE_ATOMIC64, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_SHADER_FLOAT16", VIO_FEATURE_SHADER_FLOAT16, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_BASE_VERTEX", VIO_FEATURE_BASE_VERTEX, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_COMPUTE_DERIVATIVES", VIO_FEATURE_COMPUTE_DERIVATIVES, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_SHADING_RATE_PRIMITIVE", VIO_FEATURE_SHADING_RATE_PRIMITIVE, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_SHADING_RATE_IMAGE", VIO_FEATURE_SHADING_RATE_IMAGE, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_BINDLESS", VIO_FEATURE_BINDLESS, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_RAY_QUERY", VIO_FEATURE_RAY_QUERY, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_MESH_SHADER", VIO_FEATURE_MESH_SHADER, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_SAMPLER_FEEDBACK", VIO_FEATURE_SAMPLER_FEEDBACK, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_COOPERATIVE_MATRIX", VIO_FEATURE_COOPERATIVE_MATRIX, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_WORK_GRAPHS", VIO_FEATURE_WORK_GRAPHS, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_MULTIVIEW_GEOMETRY", VIO_FEATURE_MULTIVIEW_GEOMETRY, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_MULTIVIEW_TESSELLATION", VIO_FEATURE_MULTIVIEW_TESSELLATION, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_TEXTURE_COMPRESSION_ASTC", VIO_FEATURE_TEXTURE_COMPRESSION_ASTC, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_DEPTH_MIPMAPS", VIO_FEATURE_DEPTH_MIPMAPS, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_RASTER_RATE_MAP", VIO_FEATURE_RASTER_RATE_MAP, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_LONG_VECTOR", VIO_FEATURE_LONG_VECTOR, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_SHADER_EXECUTION_REORDER", VIO_FEATURE_SHADER_EXECUTION_REORDER, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FEATURE_OPACITY_MICROMAP", VIO_FEATURE_OPACITY_MICROMAP, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_DEPTH_REDUCE_MAX", VIO_DEPTH_REDUCE_MAX, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_DEPTH_REDUCE_MIN", VIO_DEPTH_REDUCE_MIN, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_LINES_ADJACENCY", VIO_LINES_ADJACENCY, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_LINE_STRIP_ADJACENCY", VIO_LINE_STRIP_ADJACENCY, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_TRIANGLES_ADJACENCY", VIO_TRIANGLES_ADJACENCY, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_TRIANGLE_STRIP_ADJACENCY", VIO_TRIANGLE_STRIP_ADJACENCY, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_SHADING_RATE_1X1", VIO_SHADING_RATE_1X1, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_SHADING_RATE_1X2", VIO_SHADING_RATE_1X2, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_SHADING_RATE_2X1", VIO_SHADING_RATE_2X1, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_SHADING_RATE_2X2", VIO_SHADING_RATE_2X2, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_SHADING_RATE_4X4", VIO_SHADING_RATE_4X4, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FORMAT_RGB10A2", VIO_FORMAT_RGB10A2, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FORMAT_BC1", VIO_FORMAT_BC1, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FORMAT_BC3", VIO_FORMAT_BC3, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FORMAT_BC4", VIO_FORMAT_BC4, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FORMAT_BC5", VIO_FORMAT_BC5, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FORMAT_BC7", VIO_FORMAT_BC7, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FORMAT_ASTC_4x4", VIO_FORMAT_ASTC_4x4, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FORMAT_ASTC_5x5", VIO_FORMAT_ASTC_5x5, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FORMAT_ASTC_6x6", VIO_FORMAT_ASTC_6x6, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_FORMAT_ASTC_8x8", VIO_FORMAT_ASTC_8x8, CONST_CS | CONST_PERSISTENT);

    /* Actions */
    REGISTER_LONG_CONSTANT("VIO_RELEASE", VIO_RELEASE, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_PRESS", VIO_PRESS, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_REPEAT", VIO_REPEAT, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_WINDOW_EVENT_CLOSE", VIO_WINDOW_EVENT_CLOSE, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_WINDOW_EVENT_FOCUS", VIO_WINDOW_EVENT_FOCUS, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_WINDOW_EVENT_MINIMIZE", VIO_WINDOW_EVENT_MINIMIZE, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_WINDOW_EVENT_SCALE", VIO_WINDOW_EVENT_SCALE, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_WINDOW_EVENT_REFRESH", VIO_WINDOW_EVENT_REFRESH, CONST_CS | CONST_PERSISTENT);

    /* Mouse buttons */
    REGISTER_LONG_CONSTANT("VIO_MOUSE_LEFT", VIO_MOUSE_LEFT, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_MOUSE_RIGHT", VIO_MOUSE_RIGHT, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_MOUSE_MIDDLE", VIO_MOUSE_MIDDLE, CONST_CS | CONST_PERSISTENT);

    /* Keys */
    REGISTER_LONG_CONSTANT("VIO_KEY_UNKNOWN", VIO_KEY_UNKNOWN, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_SPACE", VIO_KEY_SPACE, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_APOSTROPHE", VIO_KEY_APOSTROPHE, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_COMMA", VIO_KEY_COMMA, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_MINUS", VIO_KEY_MINUS, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_PERIOD", VIO_KEY_PERIOD, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_SLASH", VIO_KEY_SLASH, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_0", VIO_KEY_0, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_1", VIO_KEY_1, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_2", VIO_KEY_2, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_3", VIO_KEY_3, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_4", VIO_KEY_4, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_5", VIO_KEY_5, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_6", VIO_KEY_6, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_7", VIO_KEY_7, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_8", VIO_KEY_8, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_9", VIO_KEY_9, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_SEMICOLON", VIO_KEY_SEMICOLON, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_EQUAL", VIO_KEY_EQUAL, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_A", VIO_KEY_A, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_B", VIO_KEY_B, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_C", VIO_KEY_C, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_D", VIO_KEY_D, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_E", VIO_KEY_E, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_F", VIO_KEY_F, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_G", VIO_KEY_G, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_H", VIO_KEY_H, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_I", VIO_KEY_I, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_J", VIO_KEY_J, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_K", VIO_KEY_K, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_L", VIO_KEY_L, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_M", VIO_KEY_M, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_N", VIO_KEY_N, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_O", VIO_KEY_O, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_P", VIO_KEY_P, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_Q", VIO_KEY_Q, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_R", VIO_KEY_R, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_S", VIO_KEY_S, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_T", VIO_KEY_T, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_U", VIO_KEY_U, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_V", VIO_KEY_V, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_W", VIO_KEY_W, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_X", VIO_KEY_X, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_Y", VIO_KEY_Y, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_Z", VIO_KEY_Z, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_LEFT_BRACKET", VIO_KEY_LEFT_BRACKET, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_BACKSLASH", VIO_KEY_BACKSLASH, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_RIGHT_BRACKET", VIO_KEY_RIGHT_BRACKET, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_GRAVE_ACCENT", VIO_KEY_GRAVE_ACCENT, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_ESCAPE", VIO_KEY_ESCAPE, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_ENTER", VIO_KEY_ENTER, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_TAB", VIO_KEY_TAB, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_BACKSPACE", VIO_KEY_BACKSPACE, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_INSERT", VIO_KEY_INSERT, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_DELETE", VIO_KEY_DELETE, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_RIGHT", VIO_KEY_RIGHT, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_LEFT", VIO_KEY_LEFT, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_DOWN", VIO_KEY_DOWN, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_UP", VIO_KEY_UP, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_PAGE_UP", VIO_KEY_PAGE_UP, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_PAGE_DOWN", VIO_KEY_PAGE_DOWN, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_HOME", VIO_KEY_HOME, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_END", VIO_KEY_END, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_CAPS_LOCK", VIO_KEY_CAPS_LOCK, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_SCROLL_LOCK", VIO_KEY_SCROLL_LOCK, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_NUM_LOCK", VIO_KEY_NUM_LOCK, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_PRINT_SCREEN", VIO_KEY_PRINT_SCREEN, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_PAUSE", VIO_KEY_PAUSE, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_F1", VIO_KEY_F1, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_F2", VIO_KEY_F2, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_F3", VIO_KEY_F3, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_F4", VIO_KEY_F4, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_F5", VIO_KEY_F5, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_F6", VIO_KEY_F6, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_F7", VIO_KEY_F7, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_F8", VIO_KEY_F8, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_F9", VIO_KEY_F9, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_F10", VIO_KEY_F10, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_F11", VIO_KEY_F11, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_F12", VIO_KEY_F12, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_LEFT_SHIFT", VIO_KEY_LEFT_SHIFT, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_LEFT_CONTROL", VIO_KEY_LEFT_CONTROL, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_LEFT_ALT", VIO_KEY_LEFT_ALT, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_LEFT_SUPER", VIO_KEY_LEFT_SUPER, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_RIGHT_SHIFT", VIO_KEY_RIGHT_SHIFT, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_RIGHT_CONTROL", VIO_KEY_RIGHT_CONTROL, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_RIGHT_ALT", VIO_KEY_RIGHT_ALT, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_RIGHT_SUPER", VIO_KEY_RIGHT_SUPER, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_MENU", VIO_KEY_MENU, CONST_CS | CONST_PERSISTENT);

    /* Keypad keys: every platform layer maps them and vio_key_name() accepts them */
    REGISTER_LONG_CONSTANT("VIO_KEY_KP_0", VIO_KEY_KP_0, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_KP_1", VIO_KEY_KP_1, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_KP_2", VIO_KEY_KP_2, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_KP_3", VIO_KEY_KP_3, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_KP_4", VIO_KEY_KP_4, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_KP_5", VIO_KEY_KP_5, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_KP_6", VIO_KEY_KP_6, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_KP_7", VIO_KEY_KP_7, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_KP_8", VIO_KEY_KP_8, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_KP_9", VIO_KEY_KP_9, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_KP_DECIMAL", VIO_KEY_KP_DECIMAL, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_KP_DIVIDE", VIO_KEY_KP_DIVIDE, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_KP_MULTIPLY", VIO_KEY_KP_MULTIPLY, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_KP_SUBTRACT", VIO_KEY_KP_SUBTRACT, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_KP_ADD", VIO_KEY_KP_ADD, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_KP_ENTER", VIO_KEY_KP_ENTER, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_KEY_KP_EQUAL", VIO_KEY_KP_EQUAL, CONST_CS | CONST_PERSISTENT);

    /* Modifier keys */
    REGISTER_LONG_CONSTANT("VIO_MOD_SHIFT", VIO_MOD_SHIFT, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_MOD_CONTROL", VIO_MOD_CONTROL, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_MOD_ALT", VIO_MOD_ALT, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_MOD_SUPER", VIO_MOD_SUPER, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_MOD_CAPS_LOCK", VIO_MOD_CAPS_LOCK, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_MOD_NUM_LOCK", VIO_MOD_NUM_LOCK, CONST_CS | CONST_PERSISTENT);

    /* Gamepad buttons */
    REGISTER_LONG_CONSTANT("VIO_GAMEPAD_A", VIO_GAMEPAD_A, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_GAMEPAD_B", VIO_GAMEPAD_B, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_GAMEPAD_X", VIO_GAMEPAD_X, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_GAMEPAD_Y", VIO_GAMEPAD_Y, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_GAMEPAD_LEFT_BUMPER", VIO_GAMEPAD_LEFT_BUMPER, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_GAMEPAD_RIGHT_BUMPER", VIO_GAMEPAD_RIGHT_BUMPER, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_GAMEPAD_BACK", VIO_GAMEPAD_BACK, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_GAMEPAD_START", VIO_GAMEPAD_START, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_GAMEPAD_GUIDE", VIO_GAMEPAD_GUIDE, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_GAMEPAD_LEFT_THUMB", VIO_GAMEPAD_LEFT_THUMB, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_GAMEPAD_RIGHT_THUMB", VIO_GAMEPAD_RIGHT_THUMB, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_GAMEPAD_DPAD_UP", VIO_GAMEPAD_DPAD_UP, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_GAMEPAD_DPAD_RIGHT", VIO_GAMEPAD_DPAD_RIGHT, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_GAMEPAD_DPAD_DOWN", VIO_GAMEPAD_DPAD_DOWN, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_GAMEPAD_DPAD_LEFT", VIO_GAMEPAD_DPAD_LEFT, CONST_CS | CONST_PERSISTENT);

    /* Gamepad axes */
    REGISTER_LONG_CONSTANT("VIO_GAMEPAD_AXIS_LEFT_X", VIO_GAMEPAD_AXIS_LEFT_X, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_GAMEPAD_AXIS_LEFT_Y", VIO_GAMEPAD_AXIS_LEFT_Y, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_GAMEPAD_AXIS_RIGHT_X", VIO_GAMEPAD_AXIS_RIGHT_X, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_GAMEPAD_AXIS_RIGHT_Y", VIO_GAMEPAD_AXIS_RIGHT_Y, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_GAMEPAD_AXIS_LEFT_TRIGGER", VIO_GAMEPAD_AXIS_LEFT_TRIGGER, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_GAMEPAD_AXIS_RIGHT_TRIGGER", VIO_GAMEPAD_AXIS_RIGHT_TRIGGER, CONST_CS | CONST_PERSISTENT);

    /* Plugin types */
    REGISTER_LONG_CONSTANT("VIO_PLUGIN_TYPE_GENERIC", VIO_PLUGIN_TYPE_GENERIC, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_PLUGIN_TYPE_OUTPUT", VIO_PLUGIN_TYPE_OUTPUT, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_PLUGIN_TYPE_INPUT", VIO_PLUGIN_TYPE_INPUT, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_PLUGIN_TYPE_FILTER", VIO_PLUGIN_TYPE_FILTER, CONST_CS | CONST_PERSISTENT);
    REGISTER_LONG_CONSTANT("VIO_PLUGIN_API_VERSION", VIO_PLUGIN_API_VERSION, CONST_CS | CONST_PERSISTENT);

    /* 1 when the extension was built with HarfBuzz — complex-script shaping and
     * BiDi (Arabic, Thai, ligatures, mixed LTR/RTL) are active for all fonts.
     * 0 when built without it: text uses the legacy codepoint-per-glyph path,
     * which cannot render those scripts. */
#ifdef HAVE_HARFBUZZ
    REGISTER_LONG_CONSTANT("VIO_HAS_SHAPING", 1, CONST_CS | CONST_PERSISTENT);
#else
    REGISTER_LONG_CONSTANT("VIO_HAS_SHAPING", 0, CONST_CS | CONST_PERSISTENT);
#endif
    /* 1 when vio_font() honours ['em_size' => true] (glyphs rasterized per em,
     * like the advances). It is part of the shaped path, so 0 without HarfBuzz;
     * undefined on versions that predate the option. */
#ifdef HAVE_HARFBUZZ
    REGISTER_LONG_CONSTANT("VIO_HAS_FONT_EM_SIZE", 1, CONST_CS | CONST_PERSISTENT);
#else
    REGISTER_LONG_CONSTANT("VIO_HAS_FONT_EM_SIZE", 0, CONST_CS | CONST_PERSISTENT);
#endif
}

/* ── Plugin functions ─────────────────────────────────────────────── */

ZEND_FUNCTION(vio_plugins)
{
    ZEND_PARSE_PARAMETERS_NONE();

    array_init(return_value);
    int count = vio_plugin_count();
    for (int i = 0; i < count; i++) {
        const char *name = vio_get_plugin_name(i);
        if (name) {
            add_next_index_string(return_value, name);
        }
    }
}

ZEND_FUNCTION(vio_plugin_info)
{
    char *name;
    size_t name_len;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_STRING(name, name_len)
    ZEND_PARSE_PARAMETERS_END();

    const vio_plugin *plugin = vio_find_plugin(name);
    if (!plugin) {
        RETURN_FALSE;
    }

    array_init(return_value);
    add_assoc_string(return_value, "name", (char *)plugin->name);
    add_assoc_string(return_value, "description", plugin->description ? (char *)plugin->description : "");
    add_assoc_string(return_value, "version", plugin->version ? (char *)plugin->version : "");
    add_assoc_long(return_value, "api_version", plugin->api_version);
    add_assoc_long(return_value, "type", plugin->type);

    /* Type flags as readable array */
    zval types;
    array_init(&types);
    if (plugin->type & VIO_PLUGIN_TYPE_OUTPUT) {
        add_next_index_string(&types, "output");
    }
    if (plugin->type & VIO_PLUGIN_TYPE_INPUT) {
        add_next_index_string(&types, "input");
    }
    if (plugin->type & VIO_PLUGIN_TYPE_FILTER) {
        add_next_index_string(&types, "filter");
    }
    if (plugin->type == VIO_PLUGIN_TYPE_GENERIC) {
        add_next_index_string(&types, "generic");
    }
    add_assoc_zval(return_value, "types", &types);
}

/* ── Async texture loading ───────────────────────────────────────── */

static int le_vio_async_load;

typedef struct _vio_async_texture_load {
    char          *path;
    unsigned char *data;
    int            width;
    int            height;
    int            channels;
    int            done;
    int            failed;
    int            consumed;   /* poll already produced a result */
    int            srgb;       /* 'srgb' option, handed on in the poll result */
} vio_async_texture_load;

#ifdef PHP_WIN32
static unsigned __stdcall vio_texture_load_thread(void *arg)
#else
static void *vio_texture_load_thread(void *arg)
#endif
{
    vio_async_texture_load *load = (vio_async_texture_load *)arg;
    load->data = vio_image_load(load->path, &load->width, &load->height, &load->channels, 4);
    if (!load->data) {
        load->failed = 1;
    }
    load->done = 1;
#ifdef PHP_WIN32
    return 0;
#else
    return NULL;
#endif
}

ZEND_FUNCTION(vio_texture_load_async)
{
    char *path;
    size_t path_len;
    HashTable *options = NULL;

    ZEND_PARSE_PARAMETERS_START(1, 2)
        Z_PARAM_STRING(path, path_len)
        Z_PARAM_OPTIONAL
        Z_PARAM_ARRAY_HT(options)
    ZEND_PARSE_PARAMETERS_END();

    vio_async_texture_load *load = ecalloc(1, sizeof(vio_async_texture_load));
    load->path = estrndup(path, path_len);
    if (options) {
        zval *srgb = zend_hash_str_find(options, "srgb", sizeof("srgb") - 1);
        load->srgb = srgb && zend_is_true(srgb);
    }

#ifdef PHP_WIN32
    HANDLE thread = (HANDLE)_beginthreadex(NULL, 0, vio_texture_load_thread, load, 0, NULL);
    if (!thread) {
        efree(load->path);
        efree(load);
        php_error_docref(NULL, E_WARNING, "Failed to create loading thread");
        RETURN_FALSE;
    }
    CloseHandle(thread);
#else
    pthread_t thread;
    if (pthread_create(&thread, NULL, vio_texture_load_thread, load) != 0) {
        efree(load->path);
        efree(load);
        php_error_docref(NULL, E_WARNING, "Failed to create loading thread");
        RETURN_FALSE;
    }
    pthread_detach(thread);
#endif

    /* Return as opaque resource */
    zend_resource *res = zend_register_resource(load, le_vio_async_load);
    RETURN_RES(res);
}

ZEND_FUNCTION(vio_texture_load_poll)
{
    zval *res_zval;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_RESOURCE(res_zval)
    ZEND_PARSE_PARAMETERS_END();

    vio_async_texture_load *load = (vio_async_texture_load *)zend_fetch_resource(
        Z_RES_P(res_zval), "vio_async_load", le_vio_async_load);
    if (!load) {
        RETURN_FALSE;
    }

    /* A previous poll already consumed the result; report failure without
     * touching the resource. */
    if (load->consumed) {
        RETURN_FALSE;
    }

    if (!load->done) {
        RETURN_NULL(); /* Still loading */
    }

    /* Mark consumed and free worker data eagerly rather than calling
     * zend_list_delete() from inside the poll. Deleting the resource here frees
     * it while the caller may still hold a PHP reference to the handle (e.g. in
     * an array passed by reference); that dangling resource is then double-freed
     * at request shutdown and corrupts the Zend heap. Letting PHP drop the last
     * reference naturally — with the dtor guarded by the freed pointers — is the
     * safe lifecycle. */
    load->consumed = 1;

    if (load->failed) {
        RETURN_FALSE;
    }

    /* Return array with image data info */
    array_init(return_value);
    add_assoc_long(return_value, "width", load->width);
    add_assoc_long(return_value, "height", load->height);
    add_assoc_stringl(return_value, "data", (char *)load->data, load->width * load->height * 4);
    /* Only when asked for: the result can be passed to vio_texture() as is. */
    if (load->srgb) add_assoc_bool(return_value, "srgb", 1);
    vio_image_free(load->data);
    load->data = NULL;
}

static void vio_async_load_dtor(zend_resource *res)
{
    vio_async_texture_load *load = (vio_async_texture_load *)res->ptr;
    if (load) {
        /* If still loading, we can't safely free — wait for it */
        while (!load->done) {
            usleep(1000);
        }
        if (load->data) {
            vio_image_free(load->data);
        }
        if (load->path) {
            efree(load->path);
        }
        efree(load);
    }
}

/* ── Async font loading ──────────────────────────────────────────────
 *
 * Mirrors the async texture lifecycle above. The expensive part of loading a
 * large fallback font (e.g. the ~13 MB CJK NotoSansSC/KR) is rasterizing the
 * 4096x4096 multi-range glyph atlas with stb_truetype — a pure-CPU pack over
 * ~32k codepoints that previously froze the render thread for 20-25 s the
 * first time a CJK glyph hit the fallback chain.
 *
 * The split, identical in spirit to the texture path (decode off-thread, GPU
 * upload on the render thread at poll time):
 *
 *   Worker thread (vio_font_load_thread):
 *     - raw fopen/fread of the TTF (NOT php_stream — php streams are
 *       per-request and not thread-safe)
 *     - vio_font_pack_atlas_raw(): rasterize the atlas bitmap + produce a flat,
 *       malloc-backed glyph array. No Zend allocator, no GPU calls.
 *
 *   Render thread (vio_font_load_poll):
 *     - build the VioFont object, copy the TTF into emalloc memory, populate
 *       the Zend glyph_map via vio_font_finalize_glyphs()
 *     - vio_font_upload_atlas_to_gpu(): upload the atlas against the current
 *       GL / Metal / D3D / Vulkan context (must be the render thread)
 *
 * All worker-touched buffers use libc malloc/free so the worker never touches
 * the Zend heap. The backend pointer is captured at submit time and reused at
 * poll time. Until the poll succeeds the caller renders .notdef (the engine
 * simply skips the not-yet-ready fallback font in its chain). */

/* Cross-thread publication fences for the worker -> render-thread handoff.
 * The worker writes the result fields then sets `done`; the render thread reads
 * `done` then the result fields. A release fence on the producer paired with an
 * acquire fence on the consumer guarantees the reader sees all the producer's
 * writes once it observes done == 1. Falls back to a full compiler+memory
 * barrier where C11 atomics are unavailable (older MSVC). */
#if defined(__GNUC__) || defined(__clang__)
#  define VIO_ATOMIC_THREAD_FENCE_RELEASE() __atomic_thread_fence(__ATOMIC_RELEASE)
#  define VIO_ATOMIC_THREAD_FENCE_ACQUIRE() __atomic_thread_fence(__ATOMIC_ACQUIRE)
#elif defined(PHP_WIN32)
#  include <windows.h>
#  define VIO_ATOMIC_THREAD_FENCE_RELEASE() MemoryBarrier()
#  define VIO_ATOMIC_THREAD_FENCE_ACQUIRE() MemoryBarrier()
#else
#  define VIO_ATOMIC_THREAD_FENCE_RELEASE() do { } while (0)
#  define VIO_ATOMIC_THREAD_FENCE_ACQUIRE() do { } while (0)
#endif

static int le_vio_async_font;

typedef struct _vio_async_font_load {
    char                    *path;          /* malloc */
    float                    font_size;      /* atlas rasterization size (physical px) */
    float                    render_scale;   /* atlas-px -> logical-px divisor */
    const vio_backend       *backend;       /* captured at submit; render-thread use only */
    unsigned char           *ttf_data;      /* malloc — raw TTF bytes */
    size_t                   ttf_len;
    unsigned char           *atlas_bitmap;  /* malloc — R8 coverage atlas */
    int                      atlas_side;     /* dynamic atlas dimension (square) */
    vio_font_packed_glyph   *glyphs;        /* malloc — flat packed glyph array */
    int                      glyph_count;
    volatile int             done;          /* set last by the worker */
    volatile int             failed;
    int                      consumed;      /* poll already produced a result */
} vio_async_font_load;

#ifdef PHP_WIN32
static unsigned __stdcall vio_font_load_thread(void *arg)
#else
static void *vio_font_load_thread(void *arg)
#endif
{
    vio_async_font_load *load = (vio_async_font_load *)arg;

    /* Read the whole TTF with libc stdio — thread-safe, unlike php_stream. */
    FILE *fp = fopen(load->path, "rb");
    if (fp) {
        if (fseek(fp, 0, SEEK_END) == 0) {
            long sz = ftell(fp);
            if (sz > 0 && fseek(fp, 0, SEEK_SET) == 0) {
                unsigned char *buf = (unsigned char *)malloc((size_t)sz);
                if (buf && fread(buf, 1, (size_t)sz, fp) == (size_t)sz) {
                    load->ttf_data = buf;
                    load->ttf_len  = (size_t)sz;
                } else {
                    free(buf);
                }
            }
        }
        fclose(fp);
    }

    if (load->ttf_data) {
        /* Dynamically-sized atlas: the bitmap is malloc'd at the smallest size
         * that fits this font's glyphs (down to ~512² for small Latin sizes vs
         * the old fixed 4096²). A partially-packed atlas still produces a usable
         * font, so only a NULL bitmap / glyph array counts as failure. */
        vio_font_pack_atlas_dynamic(load->ttf_data, load->font_size,
                                    &load->atlas_bitmap, &load->atlas_side,
                                    &load->glyphs, &load->glyph_count);
        if (!load->atlas_bitmap || !load->glyphs) {
            load->failed = 1;
        }
    } else {
        load->failed = 1;
    }

    /* Release barrier: publish all the result writes (ttf_data, atlas_bitmap,
     * glyphs, glyph_count, failed) BEFORE the render thread observes done == 1.
     * Without this the compiler / CPU may make `done` visible while glyphs or
     * atlas_bitmap still hold stale/NULL values, and the poll would then read a
     * half-initialised struct — corrupting the Zend heap when it finalises the
     * glyph map from a garbage pointer. (volatile alone orders the volatile
     * stores but does not order the plain pointer stores against `done`.) */
    VIO_ATOMIC_THREAD_FENCE_RELEASE();
    load->done = 1;
#ifdef PHP_WIN32
    return 0;
#else
    return NULL;
#endif
}

ZEND_FUNCTION(vio_font_load_async)
{
    zval *ctx_zval;
    char *path;
    size_t path_len;
    double size = 24.0;
    double scale = 1.0;

    ZEND_PARSE_PARAMETERS_START(2, 4)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_STRING(path, path_len)
        Z_PARAM_OPTIONAL
        Z_PARAM_DOUBLE(size)
        Z_PARAM_DOUBLE(scale)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    if (!ctx->initialized) {
        php_error_docref(NULL, E_WARNING, "Context is not initialized");
        RETURN_FALSE;
    }

    if (scale < 1.0) scale = 1.0;

    vio_async_font_load *load = ecalloc(1, sizeof(vio_async_font_load));
    /* path uses libc malloc — it is read on the worker thread */
    load->path = (char *)malloc(path_len + 1);
    if (!load->path) {
        efree(load);
        php_error_docref(NULL, E_WARNING, "Out of memory");
        RETURN_FALSE;
    }
    memcpy(load->path, path, path_len);
    load->path[path_len] = '\0';
    load->render_scale = (float)scale;
    load->font_size = (float)(size * scale);
    load->backend   = ctx->backend;

#ifdef PHP_WIN32
    HANDLE thread = (HANDLE)_beginthreadex(NULL, 0, vio_font_load_thread, load, 0, NULL);
    if (!thread) {
        free(load->path);
        efree(load);
        php_error_docref(NULL, E_WARNING, "Failed to create font loading thread");
        RETURN_FALSE;
    }
    CloseHandle(thread);
#else
    pthread_t thread;
    if (pthread_create(&thread, NULL, vio_font_load_thread, load) != 0) {
        free(load->path);
        efree(load);
        php_error_docref(NULL, E_WARNING, "Failed to create font loading thread");
        RETURN_FALSE;
    }
    pthread_detach(thread);
#endif

    zend_resource *res = zend_register_resource(load, le_vio_async_font);
    RETURN_RES(res);
}

ZEND_FUNCTION(vio_font_load_poll)
{
    zval *res_zval;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_RESOURCE(res_zval)
    ZEND_PARSE_PARAMETERS_END();

    vio_async_font_load *load = (vio_async_font_load *)zend_fetch_resource(
        Z_RES_P(res_zval), "vio_async_font", le_vio_async_font);
    if (!load) {
        RETURN_FALSE;
    }

    /* A previous poll already produced a result for this handle. Report failure
     * (the result was returned once and the worker buffers are gone), but do
     * NOT touch the resource — see the buffer-freeing note below. */
    if (load->consumed) {
        RETURN_FALSE;
    }

    if (!load->done) {
        RETURN_NULL(); /* Still loading */
    }

    /* Acquire barrier paired with the worker's release fence: now that we have
     * observed done == 1, this guarantees the result fields below (failed,
     * ttf_data, atlas_bitmap, glyphs, glyph_count) reflect the worker's
     * completed writes rather than stale values. */
    VIO_ATOMIC_THREAD_FENCE_ACQUIRE();

    /* Mark consumed and release the worker buffers eagerly here rather than via
     * zend_list_delete(): deleting the resource from inside the poll frees it
     * while the caller may still hold a PHP reference to the handle (e.g. in an
     * array passed by reference), which leaves a dangling resource that is
     * double-freed at request shutdown and corrupts the Zend heap. Instead we
     * free the (libc-allocated) worker buffers now, flag the load consumed, and
     * let the resource die naturally when PHP drops its last reference — the
     * dtor then sees consumed and frees nothing. */
    load->consumed = 1;

    if (load->failed) {
        if (load->ttf_data)     { free(load->ttf_data);     load->ttf_data = NULL; }
        if (load->atlas_bitmap) { free(load->atlas_bitmap); load->atlas_bitmap = NULL; }
        if (load->glyphs)       { free(load->glyphs);       load->glyphs = NULL; }
        RETURN_FALSE;
    }

    /* Worker finished the CPU-only work. Build the VioFont on the render
     * thread: copy the TTF into Zend memory, populate the glyph map, and
     * upload the atlas to the GPU (current render context required). */
    zval font_zval;
    object_init_ex(&font_zval, vio_font_ce);
    vio_font_object *font = Z_VIO_FONT_P(&font_zval);

    font->font_size    = load->font_size;
    font->render_scale = load->render_scale;
    font->backend   = load->backend;
    font->ttf_len   = load->ttf_len;
    font->ttf_data  = emalloc(load->ttf_len);
    memcpy(font->ttf_data, load->ttf_data, load->ttf_len);

    font->atlas_w = font->atlas_h = load->atlas_side;
    vio_font_finalize_glyphs(font, load->glyphs, load->glyph_count);
    vio_font_upload_atlas_to_gpu(font, load->backend, load->atlas_bitmap);

    font->valid = 1;

    /* Release the worker buffers now — they have been fully consumed. The
     * resource itself stays alive until PHP releases the handle. */
    if (load->ttf_data)     { free(load->ttf_data);     load->ttf_data = NULL; }
    if (load->atlas_bitmap) { free(load->atlas_bitmap); load->atlas_bitmap = NULL; }
    if (load->glyphs)       { free(load->glyphs);       load->glyphs = NULL; }

    RETURN_COPY_VALUE(&font_zval);
}

static void vio_async_font_dtor(zend_resource *res)
{
    vio_async_font_load *load = (vio_async_font_load *)res->ptr;
    if (load) {
        /* If still loading, we can't safely free the worker buffers — wait. */
        while (!load->done) {
            usleep(1000);
        }
        if (load->ttf_data)     free(load->ttf_data);
        if (load->atlas_bitmap) free(load->atlas_bitmap);
        if (load->glyphs)       free(load->glyphs);
        if (load->path)         free(load->path);
        efree(load);
    }
}

ZEND_FUNCTION(vio_texture_size)
{
    zval *tex_zval;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT_OF_CLASS(tex_zval, vio_texture_ce)
    ZEND_PARSE_PARAMETERS_END();

    vio_texture_object *tex = Z_VIO_TEXTURE_P(tex_zval);

    array_init(return_value);
    add_index_long(return_value, 0, tex->width);
    add_index_long(return_value, 1, tex->height);
    /* GAP-PHASE5 Block 9: array size and upload format ([2] / [3]). */
    add_index_long(return_value, 2, tex->layers > 1 ? tex->layers : 1);
    add_index_long(return_value, 3, tex->format);
}

/* ── 3D: Render targets, cubemaps, instancing, viewport ──────────── */

ZEND_FUNCTION(vio_viewport)
{
    zval *ctx_zval;
    zend_long x, y, w, h;

    ZEND_PARSE_PARAMETERS_START(5, 5)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_LONG(x)
        Z_PARAM_LONG(y)
        Z_PARAM_LONG(w)
        Z_PARAM_LONG(h)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);

    if (!ctx->initialized) {
        php_error_docref(NULL, E_WARNING, "Context is not initialized");
        return;
    }

    if (ctx->backend->set_viewport) {
        ctx->backend->set_viewport((int)x, (int)y, (int)w, (int)h);
    }
}

/* Several viewports at once: [[x, y, w, h], ...] (1..VIO_MAX_VIEWPORTS), same
 * coordinate convention as vio_viewport. gl_ViewportIndex picks one per
 * primitive; primitives that do not write it use viewport 0. vio_viewport()
 * returns to a single viewport. */
ZEND_FUNCTION(vio_viewports)
{
    zval *ctx_zval;
    HashTable *list;

    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_ARRAY_HT(list)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    if (!ctx->initialized) {
        php_error_docref(NULL, E_WARNING, "Context is not initialized");
        RETURN_FALSE;
    }
    int rects[VIO_MAX_VIEWPORTS * 4];
    int count = 0;
    zval *entry;
    ZEND_HASH_FOREACH_VAL(list, entry) {
        if (count >= VIO_MAX_VIEWPORTS) {
            php_error_docref(NULL, E_WARNING, "vio_viewports: at most %d viewports", VIO_MAX_VIEWPORTS);
            RETURN_FALSE;
        }
        if (Z_TYPE_P(entry) != IS_ARRAY || zend_hash_num_elements(Z_ARRVAL_P(entry)) != 4) {
            php_error_docref(NULL, E_WARNING, "vio_viewports: viewport %d must be [x, y, width, height]", count);
            RETURN_FALSE;
        }
        int k = 0;
        zval *v;
        ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(entry), v) {
            rects[count * 4 + k++] = (int)zval_get_long(v);
        } ZEND_HASH_FOREACH_END();
        if (rects[count * 4 + 2] <= 0 || rects[count * 4 + 3] <= 0) {
            php_error_docref(NULL, E_WARNING, "vio_viewports: viewport %d has no area", count);
            RETURN_FALSE;
        }
        count++;
    } ZEND_HASH_FOREACH_END();
    if (count == 0) {
        php_error_docref(NULL, E_WARNING, "vio_viewports: at least one viewport is required");
        RETURN_FALSE;
    }
    if (count == 1) {
        if (ctx->backend->set_viewport) ctx->backend->set_viewport(rects[0], rects[1], rects[2], rects[3]);
        RETURN_TRUE;
    }
    if (!ctx->backend->set_viewports || !ctx->backend->supports_feature ||
        !ctx->backend->supports_feature(VIO_FEATURE_MULTI_VIEWPORT)) {
        php_error_docref(NULL, E_WARNING, "vio_viewports: multiple viewports are not supported on backend '%s'",
                         ctx->backend->name);
        RETURN_FALSE;
    }
    RETURN_BOOL(ctx->backend->set_viewports(rects, count) == 0);
}

ZEND_FUNCTION(vio_draw_3d)
{
    zval *ctx_zval;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);

    if (!ctx->initialized || !ctx->in_frame) {
        php_error_docref(NULL, E_WARNING, "Must call vio_draw_3d between vio_begin and vio_end");
        return;
    }

    /* 3D draws are issued inline via vio_draw / vio_draw_instanced. This
     * function serves as a flush/sync point — reset bound VAO/program so
     * the 2D batcher (or a subsequent RT switch) starts from a clean slate. */
    if (ctx->backend->flush_draw_state) {
        ctx->backend->flush_draw_state();
    }
}

/* Helper: convert PHP array|string matrices to float buffer.
 * Returns mat_data (caller frees with efree, or NULL if string was used).
 * Sets *out_data to the float pointer and *out_size to byte count. */
static int vio_resolve_instance_data(zval *matrices_zval, zend_long instance_count,
                                      const float **out_data, size_t *out_size,
                                      float **out_allocated)
{
    size_t total_floats = (size_t)instance_count * 16;
    size_t byte_size = total_floats * sizeof(float);

    *out_allocated = NULL;

    if (Z_TYPE_P(matrices_zval) == IS_STRING) {
        /* Fast path: packed binary float data — zero iteration */
        zend_string *str = Z_STR_P(matrices_zval);
        if (ZSTR_LEN(str) < byte_size) {
            php_error_docref(NULL, E_WARNING,
                "matrices string has %zu bytes, need %zu (%ld instances * 64)",
                ZSTR_LEN(str), byte_size, (long)instance_count);
            return -1;
        }
        *out_data = (const float *)ZSTR_VAL(str);
        *out_size = byte_size;
        return 0;
    }

    if (Z_TYPE_P(matrices_zval) == IS_ARRAY) {
        /* Slow path: PHP array of floats — iterate and convert */
        HashTable *ht = Z_ARRVAL_P(matrices_zval);
        size_t arr_count = zend_hash_num_elements(ht);
        if (arr_count < total_floats) {
            php_error_docref(NULL, E_WARNING,
                "matrices array has %zu elements, need %zu (%ld instances * 16)",
                arr_count, total_floats, (long)instance_count);
            return -1;
        }

        float *mat_data = emalloc(byte_size);
        zval *val;
        size_t i = 0;
        ZEND_HASH_FOREACH_VAL(ht, val) {
            if (i >= total_floats) break;
            mat_data[i++] = (float)zval_get_double(val);
        } ZEND_HASH_FOREACH_END();

        *out_data = mat_data;
        *out_size = byte_size;
        *out_allocated = mat_data;
        return 0;
    }

    php_error_docref(NULL, E_WARNING, "matrices must be array or packed string");
    return -1;
}

/* Shared instanced draw core: ONE draw of `instance_count` instances whose model
 * matrices (16 floats each, mat_size bytes) are at mat_data. Extracted verbatim from
 * vio_draw_instanced so the single call, vio_submit_batch and vio_submit_packed issue
 * the same commands on every backend. Caller guarantees ctx is initialized + in_frame,
 * a non-mesh pipeline, instance_count > 0 and mat_size == instance_count * 64. */
static void vio_draw_instanced_core_ex(vio_context_object *ctx, vio_mesh_object *mesh,
                                       const float *mat_data, size_t mat_size, zend_long instance_count,
                                       vio_instance_buffer_object *inst, size_t ib_offset)
{
    VIO_PROF_BEGIN(prof_total);
    VIO_PROF_BEGIN(prof_a);
    vio_flush_pending_textures(ctx);
    VIO_PROF_END(prof_a, VIO_PROF_DI_TEX);
    VIO_PROF_BEGIN(prof_b);
    vio_apply_mesh_layout(ctx, mesh);
    VIO_PROF_END(prof_b, VIO_PROF_DI_LAYOUT);

    if (ctx->backend->draw_mesh_instanced) {
        if (ctx->backend->push_cbuffers) vio_push_shader_cbuffers(ctx);   /* Vulkan: per-draw uniform upload */
        ctx->backend->draw_mesh_instanced(mesh, mat_data, (int)instance_count);
    }

    /* Backend instanced draw (D3D11/D3D12/Vulkan) */
    /* Without a bound pipeline the typed backends have no shaders on the
     * context; GL alone falls back to its built-in shader (test 173). */
    if (strcmp(ctx->backend->name, "opengl") != 0 && mesh->backend_vb && ctx->bound_shader_object) {

#ifdef HAVE_D3D11
        if (strcmp(ctx->backend->name, "d3d11") == 0 && vio_d3d11.initialized) {
            UINT byte_size = (UINT)mat_size;

            /* A persistent buffer is bound as is: no per-frame ring, no copy. */
            ID3D11Buffer *persistent_vb = inst ? ((vio_d3d11_buffer *)inst->backend_buffer)->buffer : NULL;

            /* Reuse the device's DYNAMIC instance buffer (avoids CreateBuffer per
             * frame). It lives in vio_d3d11 and is released with the device; a
             * function-static outlived the device and a second context drew nothing. */
            if (!persistent_vb && (!vio_d3d11.draw_instance_buf || vio_d3d11.draw_instance_buf_capacity < byte_size)) {
                if (vio_d3d11.draw_instance_buf) {
                    ID3D11Buffer_Release(vio_d3d11.draw_instance_buf);
                    vio_d3d11.draw_instance_buf = NULL;
                }

                D3D11_BUFFER_DESC bd = {0};
                bd.ByteWidth = byte_size;
                bd.Usage = D3D11_USAGE_DYNAMIC;
                bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
                bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

                HRESULT hr = ID3D11Device_CreateBuffer(vio_d3d11.device, &bd, NULL, &vio_d3d11.draw_instance_buf);
                if (FAILED(hr)) {
                    return;
                }
                vio_d3d11.draw_instance_buf_capacity = byte_size;
            }

            /* Upload via Map/Unmap WRITE_DISCARD (not for a persistent buffer) */
            D3D11_MAPPED_SUBRESOURCE mapped = {0};
            HRESULT hr = S_OK;
            if (!persistent_vb) {
                hr = ID3D11DeviceContext_Map(vio_d3d11.context,
                    (ID3D11Resource *)vio_d3d11.draw_instance_buf, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped);
                if (SUCCEEDED(hr)) {
                    memcpy(mapped.pData, mat_data, byte_size);
                    ID3D11DeviceContext_Unmap(vio_d3d11.context, (ID3D11Resource *)vio_d3d11.draw_instance_buf, 0);
                }
            }
            if (SUCCEEDED(hr)) {
                /* Bind mesh VB to slot 0, instance VB to slot 1 */
                vio_d3d11_buffer *vb = (vio_d3d11_buffer *)mesh->backend_vb;
                ID3D11Buffer *buffers[2] = { vb->buffer, persistent_vb ? persistent_vb : vio_d3d11.draw_instance_buf };
                UINT strides[2] = { (UINT)mesh->stride, 64 };  /* 64 = sizeof(mat4) */
                UINT offsets[2] = { 0, persistent_vb ? (UINT)ib_offset : 0 };
                ID3D11DeviceContext_IASetVertexBuffers(vio_d3d11.context, 0, 2, buffers, strides, offsets);

                /* Flush cbuffers */
                if (ctx->bound_shader_object) {
                    vio_shader_object *sh = (vio_shader_object *)ctx->bound_shader_object;
                    if (sh->cbuffer_dirty && sh->cbuffer_backend && ctx->backend->update_buffer) {
                        ctx->backend->update_buffer(sh->cbuffer_backend, sh->cbuffer_data, sh->cbuffer_total_size, 0);
                        sh->cbuffer_dirty = 0;
                    }
                    if (sh->frag_cbuffer_dirty && sh->frag_cbuffer_backend && ctx->backend->update_buffer) {
                        ctx->backend->update_buffer(sh->frag_cbuffer_backend, sh->frag_cbuffer_data, sh->frag_cbuffer_total_size, 0);
                        sh->frag_cbuffer_dirty = 0;
                    }
                    vio_push_extra_stage_constants(ctx, sh);
                    if (sh->cbuffer_backend) {
                        vio_d3d11_buffer *cb = (vio_d3d11_buffer *)sh->cbuffer_backend;
                        ID3D11DeviceContext_VSSetConstantBuffers(vio_d3d11.context, 0, 1, &cb->buffer);
                        if (!sh->frag_cbuffer_backend)
                            ID3D11DeviceContext_PSSetConstantBuffers(vio_d3d11.context, 0, 1, &cb->buffer);
                    }
                    if (sh->frag_cbuffer_backend) {
                        vio_d3d11_buffer *fcb = (vio_d3d11_buffer *)sh->frag_cbuffer_backend;
                        ID3D11DeviceContext_PSSetConstantBuffers(vio_d3d11.context, 0, 1, &fcb->buffer);
                    }
                }

                /* Draw */
                if (mesh->index_count > 0 && mesh->backend_ib) {
                    vio_d3d11_buffer *ib = (vio_d3d11_buffer *)mesh->backend_ib;
                    ID3D11DeviceContext_IASetIndexBuffer(vio_d3d11.context, ib->buffer,
                                                         mesh->index_bytes == 2 ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT, 0);
                    ID3D11DeviceContext_DrawIndexedInstanced(vio_d3d11.context,
                        mesh->index_count, (UINT)instance_count * vio_d3d11_multiview_instances(), 0, 0, 0);
                } else {
                    ID3D11DeviceContext_DrawInstanced(vio_d3d11.context,
                        mesh->vertex_count, (UINT)instance_count * vio_d3d11_multiview_instances(), 0, 0);
                }
            }
        } else
#endif
#ifdef HAVE_D3D12
        if (strcmp(ctx->backend->name, "d3d12") == 0 && vio_d3d12.initialized) {
            UINT byte_size = (UINT)mat_size;

            /* Per-draw instance slice from the persistently-mapped per-frame
             * instance ring (vio_d3d12.instance_heap*). Mirrors the cbuffer
             * heap exactly: each instanced draw in a frame gets its OWN stable
             * 256-byte-aligned slice inside THIS frame's region, so the slot-1
             * VBV GPU VA recorded now still points at THIS draw's matrices when
             * the command list executes at Present. The previous code shared one
             * function-static buffer across all instanced draws -> every draw
             * aliased the same VA -> only the last upload survived (district
             * buildings vanished/displaced) and a mid-frame overflow Released the
             * buffer under already-recorded draws -> GPU use-after-free ->
             * intermittent DEVICE_REMOVED. The ring NEVER frees mid-frame: an
             * overflow just skips this draw (the grow happens at next
             * begin_frame, after a full GPU sync). */
            D3D12_GPU_VIRTUAL_ADDRESS instance_gpu = 0;
            VIO_PROF_BEGIN(prof_copy);
            if (inst) {
                /* Persistent buffer: the matrices are already in GPU memory, the
                 * VBV just points into them. Nothing is copied or allocated. */
                instance_gpu = ((vio_d3d12_buffer *)inst->backend_buffer)->gpu_address + ib_offset;
            } else if (vio_d3d12.instance_heap_mapped && byte_size > 0) {
                UINT aligned = (byte_size + 255u) & ~255u;
                UINT offset = vio_d3d12.instance_heap_offset;
                /* Never spill past this frame's slice — the bytes beyond it
                 * belong to the other in-flight frame's instance data. */
                if (offset + aligned <= vio_d3d12.instance_frame_end) {
                    memcpy(vio_d3d12.instance_heap_mapped + offset, mat_data, byte_size);
                    instance_gpu = vio_d3d12.instance_heap_gpu + offset;
                    vio_d3d12.instance_heap_offset = offset + aligned;
#ifdef VIO_PROFILE_SUBMIT
                    vio_prof_bytes_copied += byte_size;
#endif
                }
            }
            VIO_PROF_END(prof_copy, VIO_PROF_DI_COPY);
            if (instance_gpu == 0) {
                /* Slice exhausted (or heap unavailable): skip rather than draw
                 * with another draw's matrices. Heap grows at next begin_frame. */
                return;
            }

            /* Flush cbuffers */
            VIO_PROF_BEGIN(prof_cb);
            if (ctx->bound_shader_object) {
                vio_shader_object *sh = (vio_shader_object *)ctx->bound_shader_object;
                if (sh->cbuffer_dirty && sh->cbuffer_backend && ctx->backend->update_buffer) {
                    ctx->backend->update_buffer(sh->cbuffer_backend, sh->cbuffer_data, sh->cbuffer_total_size, 0);
                    sh->cbuffer_dirty = 0;
                }
                if (sh->frag_cbuffer_dirty && sh->frag_cbuffer_backend && ctx->backend->update_buffer) {
                    ctx->backend->update_buffer(sh->frag_cbuffer_backend, sh->frag_cbuffer_data, sh->frag_cbuffer_total_size, 0);
                    sh->frag_cbuffer_dirty = 0;
                }
                vio_push_extra_stage_constants(ctx, sh);
                /* Per-draw cbuffer slices from the linear allocator (re-pointed at the
                 * previous slice when the block did not change), bounded by THIS
                 * frame's slice end. */
                vio_d3d12_push_stage_cbuffer(sh, 0, sh->cbuffer_data, sh->cbuffer_total_size);
                vio_d3d12_push_stage_cbuffer(sh, 1, sh->frag_cbuffer_data, sh->frag_cbuffer_total_size);
            }
            VIO_PROF_END(prof_cb, VIO_PROF_DI_CB);

            /* Bind vertex buffers: slot 0 = mesh, slot 1 = instances.
             * instance_gpu is this draw's OWN slice in the per-frame ring,
             * stable until the command list executes at Present. */
            vio_d3d12_buffer *vb = (vio_d3d12_buffer *)mesh->backend_vb;
            D3D12_VERTEX_BUFFER_VIEW vbvs[2];
            vbvs[0].BufferLocation = vb->gpu_address;
            vbvs[0].SizeInBytes = (UINT)vb->size;
            vbvs[0].StrideInBytes = (UINT)mesh->stride;
            vbvs[1].BufferLocation = instance_gpu;
            vbvs[1].SizeInBytes = byte_size;
            vbvs[1].StrideInBytes = 64; /* sizeof(mat4) */
            ID3D12GraphicsCommandList_IASetVertexBuffers(vio_d3d12.cmd_list, 0, 2, vbvs);

            /* Draw */
            if (mesh->index_count > 0 && mesh->backend_ib) {
                vio_d3d12_buffer *ib = (vio_d3d12_buffer *)mesh->backend_ib;
                D3D12_INDEX_BUFFER_VIEW ibv = {0};
                ibv.BufferLocation = ib->gpu_address;
                ibv.SizeInBytes = (UINT)ib->size;
                ibv.Format = mesh->index_bytes == 2 ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT;
                ID3D12GraphicsCommandList_IASetIndexBuffer(vio_d3d12.cmd_list, &ibv);
                vio_d3d12_flush_srv_table();
                ID3D12GraphicsCommandList_DrawIndexedInstanced(vio_d3d12.cmd_list,
                    mesh->index_count, (UINT)instance_count, 0, 0, 0);
            } else {
                vio_d3d12_flush_srv_table();
                ID3D12GraphicsCommandList_DrawInstanced(vio_d3d12.cmd_list,
                    mesh->vertex_count, (UINT)instance_count, 0, 0);
            }
        } else
#endif
#ifdef HAVE_METAL
        if (strcmp(ctx->backend->name, "metal") == 0) {
            /* Flush dirty cbuffer shadows; the backend uploads them per draw. */
            if (ctx->bound_shader_object) {
                vio_shader_object *sh = (vio_shader_object *)ctx->bound_shader_object;
                if (sh->cbuffer_dirty && sh->cbuffer_backend && ctx->backend->update_buffer) {
                    ctx->backend->update_buffer(sh->cbuffer_backend, sh->cbuffer_data, sh->cbuffer_total_size, 0);
                    sh->cbuffer_dirty = 0;
                }
                if (sh->frag_cbuffer_dirty && sh->frag_cbuffer_backend && ctx->backend->update_buffer) {
                    ctx->backend->update_buffer(sh->frag_cbuffer_backend, sh->frag_cbuffer_data, sh->frag_cbuffer_total_size, 0);
                    sh->frag_cbuffer_dirty = 0;
                }
                /* Geometry / tessellation stage uniforms (test 135). */
                vio_push_extra_stage_constants(ctx, sh);
            }
            /* Matrices go into this draw's own per-frame ring slice. */
            vio_metal_draw_instanced(mesh, mat_data, (int)instance_count);
        } else
#endif
        {
            /* Fallback for other backends */
            if (mesh->index_count > 0 && mesh->backend_ib && ctx->backend->draw_indexed) {
                vio_draw_indexed_cmd cmd = {0};
                cmd.vertex_buffer = mesh->backend_vb;
                cmd.index_buffer = mesh->backend_ib;
                cmd.index_count = mesh->index_count;
                cmd.index_bytes = mesh->index_bytes;
                cmd.instance_count = (int)instance_count;
                cmd.vertex_stride = mesh->stride;
                ctx->backend->draw_indexed(&cmd);
            } else if (ctx->backend->draw) {
                vio_draw_cmd cmd = {0};
                cmd.vertex_buffer = mesh->backend_vb;
                cmd.vertex_count = mesh->vertex_count;
                cmd.instance_count = (int)instance_count;
                cmd.vertex_stride = mesh->stride;
                ctx->backend->draw(&cmd);
            }
        }

    }

    VIO_PROF_END(prof_total, VIO_PROF_DI_TOTAL);
}

static void vio_draw_instanced_core(vio_context_object *ctx, vio_mesh_object *mesh,
                                    const float *mat_data, size_t mat_size, zend_long instance_count)
{
    vio_draw_instanced_core_ex(ctx, mesh, mat_data, mat_size, instance_count, NULL, 0);
}

ZEND_FUNCTION(vio_draw_instanced)
{
    zval *ctx_zval;
    zval *mesh_zval;
    zval *matrices_zval;
    zend_long instance_count;

    ZEND_PARSE_PARAMETERS_START(4, 4)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_OBJECT_OF_CLASS(mesh_zval, vio_mesh_ce)
        Z_PARAM_ZVAL(matrices_zval)
        Z_PARAM_LONG(instance_count)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    vio_mesh_object *mesh = Z_VIO_MESH_P(mesh_zval);

    if (!ctx->initialized || !ctx->in_frame) {
        php_error_docref(NULL, E_WARNING, "Must call vio_draw_instanced between vio_begin and vio_end");
        return;
    }
    if (vio_bound_shader_is_mesh(ctx, "vio_draw_instanced")) return;

    if (instance_count <= 0) {
        return;
    }

    /* Resolve matrix data (fast binary or slow array path) */
    const float *mat_data = NULL;
    size_t mat_size = 0;
    float *allocated = NULL;

    if (vio_resolve_instance_data(matrices_zval, instance_count, &mat_data, &mat_size, &allocated) != 0) {
        return;
    }

    vio_draw_instanced_core(ctx, mesh, mat_data, mat_size, instance_count);

    if (allocated) efree(allocated);
}

/* ── Packed draw list (vio_uniform_set, vio_submit_packed) ───────────────────
 *
 * vio_uniform_set($ctx, ['u_name' => value, ...]) marshals the values once into an
 * immutable VioUniformSet. vio_submit_packed($ctx, $list, $tables) then draws a whole
 * list of records, each naming objects of $tables by index, with ONE PHP->C crossing
 * and no per-draw zval work. Every record runs the same cores as the one-by-one calls
 * (vio_bind_pipeline_core, vio_bind_texture_internal, the uniform write half shared
 * with vio_set_uniform, vio_submit_one / vio_draw_instanced_core /
 * vio_draw_instanced_storage_core), so every backend - Metal included - takes the same
 * path. Layout (little endian, see vio.stub.php for the pack() format):
 *
 *   header  16 bytes  u32 magic 'VPK1' (0x314B5056), u16 version = 1, u16 flags = 0,
 *                     u32 count, u32 blob_len (bytes, multiple of 4)
 *   records 56 bytes each, `count` of them
 *   blob    blob_len bytes of float32; every blob offset below counts FLOATS
 *
 *   record  off  0 u8  op          0 mesh draw, 1 instanced (matrices in the blob),
 *                                  2 instanced (storage buffer from $tables['instance_buffers'])
 *               1 u8  flags       1 gbuffer_write, 2 use_instancing, 4 has_prev, 8 has_params,
 *                                 16 invalidate_sticky
 *               2 u16 mesh_idx
 *               4 u16 pipeline_idx   0xFFFF = keep the bound pipeline
 *               6 u16 uniformset_idx 0xFFFF = none
 *               8 u16 texset_idx     0xFFFF = keep the bound textures
 *              10 u16 instbuf_idx    op 2 only
 *              12 u32 xform_off      25 floats (mat4 + mat3 normal matrix), 0xFFFFFFFF = none
 *              16 u32 prev_off       16 floats (previous model matrix), 0xFFFFFFFF = none
 *              20 u32 first_instance op 1: instances skipped at data_off; 0 for op 0 and op 2
 *              24 u32 instance_count op 1, 2: >= 1; 0 for op 0
 *              28 u32 data_off       op 1: (first_instance + instance_count) * 16 floats from here
 *              32 f32 draw_params[3]
 *              44 12 reserved bytes, must be zero
 *
 * Per record, in this order: pipeline (on change), texture set, uniform set, then the
 * managed uniforms (model matrix, normal matrix, previous model, has_prev, gbuffer_write,
 * use_instancing, draw_params), then the draw. All uniform writes are stateless: the new
 * bytes are compared with the shader's cbuffer shadow and written only on a difference
 * (invalidate_sticky writes them regardless and marks the shader's buffers dirty).
 * The whole list is validated before the first draw: a malformed list throws a
 * ValueError and draws nothing. */

#define VPK_MAGIC        0x314B5056u
#define VPK_VERSION      1u
#define VPK_HEADER_SIZE  16u
#define VPK_RECORD_SIZE  56u
#define VPK_NONE16       0xFFFFu
#define VPK_NONE32       0xFFFFFFFFu
#define VPK_MAX_TABLE    0xFFFEu

#define VPK_OP_MESH      0
#define VPK_OP_BLOB      1
#define VPK_OP_BUFFER    2

#define VPK_F_GBUFFER_WRITE     0x01
#define VPK_F_USE_INSTANCING    0x02
#define VPK_F_HAS_PREV          0x04
#define VPK_F_HAS_PARAMS        0x08
#define VPK_F_INVALIDATE_STICKY 0x10
#define VPK_F_ALL               0x1F

enum {
    VPK_N_MODEL = 0, VPK_N_NORMAL, VPK_N_PREV_MODEL, VPK_N_HAS_PREV,
    VPK_N_GBUFFER_WRITE, VPK_N_USE_INSTANCING, VPK_N_DRAW_PARAMS, VPK_N_COUNT
};
/* Keys of $tables['names'] and the uniform each one defaults to. */
static const char *const vpk_name_keys[VPK_N_COUNT] = {
    "model", "normal_matrix", "prev_model", "has_prev", "gbuffer_write", "use_instancing", "draw_params"
};
static const char *const vpk_default_names[VPK_N_COUNT] = {
    "u_model", "u_normal_matrix", "u_prev_model", "u_has_prev", "u_gbuffer_write", "u_use_instancing", "u_draw_params"
};

static inline uint16_t vpk_u16(const unsigned char *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static inline uint32_t vpk_u32(const unsigned char *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static inline float vpk_f32(const unsigned char *p)
{
    uint32_t u = vpk_u32(p);
    float f;
    memcpy(&f, &u, sizeof(f));
    return f;
}

typedef struct _vpk_texset {
    uint32_t              count;
    int                  *slots;
    vio_texture_object  **tex;
} vpk_texset;

typedef struct _vpk_tables {
    vio_mesh_object        **meshes;   uint32_t n_meshes;
    vio_pipeline_object    **pipes;    uint32_t n_pipes;
    vio_uniform_set_object **usets;    uint32_t n_usets;
    vpk_texset              *texsets;  uint32_t n_texsets;
    vio_buffer_object      **ibufs;    uint32_t n_ibufs;
    const char              *names[VPK_N_COUNT];   /* NULL = do not write this managed uniform */
} vpk_tables;

static void vpk_tables_free(vpk_tables *t)
{
    if (t->meshes) efree(t->meshes);
    if (t->pipes) efree(t->pipes);
    if (t->usets) efree(t->usets);
    if (t->texsets) {
        for (uint32_t i = 0; i < t->n_texsets; i++) {
            if (t->texsets[i].slots) efree(t->texsets[i].slots);
            if (t->texsets[i].tex) efree(t->texsets[i].tex);
        }
        efree(t->texsets);
    }
    if (t->ibufs) efree(t->ibufs);
    memset(t, 0, sizeof(*t));
}

/* $tables[$key]: absent -> NULL; present but not a list -> ValueError. */
static int vpk_table_list(HashTable *tables, const char *key, HashTable **out)
{
    zval *z = zend_hash_str_find(tables, key, strlen(key));
    *out = NULL;
    if (!z) return 0;
    if (Z_TYPE_P(z) != IS_ARRAY || !zend_array_is_list(Z_ARRVAL_P(z))) {
        zend_value_error("vio_submit_packed(): tables['%s'] must be a list", key);
        return -1;
    }
    if (zend_hash_num_elements(Z_ARRVAL_P(z)) > VPK_MAX_TABLE) {
        zend_value_error("vio_submit_packed(): tables['%s'] has more than %u entries", key, (unsigned)VPK_MAX_TABLE);
        return -1;
    }
    *out = Z_ARRVAL_P(z);
    return 0;
}

/* Resolve $tables into C arrays. Nothing is retained: the caller's array keeps every
 * object alive for the duration of the call. Returns -1 with a ValueError pending. */
static int vpk_tables_build(vio_context_object *ctx, HashTable *tables, vpk_tables *t)
{
    HashTable *ht;
    zval *z;
    uint32_t n;
    memset(t, 0, sizeof(*t));
    for (int i = 0; i < VPK_N_COUNT; i++) t->names[i] = vpk_default_names[i];

    if ((z = zend_hash_str_find(tables, "names", sizeof("names") - 1)) != NULL) {
        if (Z_TYPE_P(z) != IS_ARRAY) {
            zend_value_error("vio_submit_packed(): tables['names'] must be an array");
            return -1;
        }
        for (int i = 0; i < VPK_N_COUNT; i++) {
            zval *nz = zend_hash_str_find(Z_ARRVAL_P(z), vpk_name_keys[i], strlen(vpk_name_keys[i]));
            if (!nz) continue;
            if (Z_TYPE_P(nz) == IS_NULL || Z_TYPE_P(nz) == IS_FALSE) { t->names[i] = NULL; continue; }
            if (Z_TYPE_P(nz) != IS_STRING || Z_STRLEN_P(nz) == 0 || memchr(Z_STRVAL_P(nz), '\0', Z_STRLEN_P(nz))) {
                zend_value_error("vio_submit_packed(): tables['names']['%s'] must be a non-empty string, null or false", vpk_name_keys[i]);
                return -1;
            }
            t->names[i] = Z_STRVAL_P(nz);
        }
    }

    if (vpk_table_list(tables, "meshes", &ht) != 0) return -1;
    if (ht) {
        n = zend_hash_num_elements(ht);
        t->meshes = n ? safe_emalloc(n, sizeof(*t->meshes), 0) : NULL;
        ZEND_HASH_FOREACH_VAL(ht, z) {
            if (Z_TYPE_P(z) != IS_OBJECT || !instanceof_function(Z_OBJCE_P(z), vio_mesh_ce)) {
                zend_value_error("vio_submit_packed(): tables['meshes'][%u] is not a VioMesh", (unsigned)t->n_meshes);
                return -1;
            }
            t->meshes[t->n_meshes++] = Z_VIO_MESH_P(z);
        } ZEND_HASH_FOREACH_END();
    }

    if (vpk_table_list(tables, "pipelines", &ht) != 0) return -1;
    if (ht) {
        n = zend_hash_num_elements(ht);
        t->pipes = n ? safe_emalloc(n, sizeof(*t->pipes), 0) : NULL;
        ZEND_HASH_FOREACH_VAL(ht, z) {
            if (Z_TYPE_P(z) != IS_OBJECT || !instanceof_function(Z_OBJCE_P(z), vio_pipeline_ce)
                || !Z_VIO_PIPELINE_P(z)->valid) {
                zend_value_error("vio_submit_packed(): tables['pipelines'][%u] is not a valid VioPipeline", (unsigned)t->n_pipes);
                return -1;
            }
            t->pipes[t->n_pipes++] = Z_VIO_PIPELINE_P(z);
        } ZEND_HASH_FOREACH_END();
    }

    if (vpk_table_list(tables, "uniform_sets", &ht) != 0) return -1;
    if (ht) {
        n = zend_hash_num_elements(ht);
        t->usets = n ? safe_emalloc(n, sizeof(*t->usets), 0) : NULL;
        ZEND_HASH_FOREACH_VAL(ht, z) {
            if (Z_TYPE_P(z) != IS_OBJECT || !instanceof_function(Z_OBJCE_P(z), vio_uniform_set_ce)) {
                zend_value_error("vio_submit_packed(): tables['uniform_sets'][%u] is not a VioUniformSet", (unsigned)t->n_usets);
                return -1;
            }
            t->usets[t->n_usets++] = Z_VIO_UNIFORM_SET_P(z);
        } ZEND_HASH_FOREACH_END();
    }

    if (vpk_table_list(tables, "texture_sets", &ht) != 0) return -1;
    if (ht) {
        n = zend_hash_num_elements(ht);
        t->texsets = n ? safe_emalloc(n, sizeof(*t->texsets), 0) : NULL;
        if (n) memset(t->texsets, 0, (size_t)n * sizeof(*t->texsets));
        ZEND_HASH_FOREACH_VAL(ht, z) {
            vpk_texset *ts = &t->texsets[t->n_texsets];
            t->n_texsets++;      /* counted first so vpk_tables_free sees a partially built entry */
            if (Z_TYPE_P(z) != IS_ARRAY) {
                zend_value_error("vio_submit_packed(): tables['texture_sets'][%u] must be an array of slot => VioTexture", (unsigned)(t->n_texsets - 1));
                return -1;
            }
            uint32_t m = zend_hash_num_elements(Z_ARRVAL_P(z));
            if (m) {
                ts->slots = safe_emalloc(m, sizeof(int), 0);
                ts->tex = safe_emalloc(m, sizeof(*ts->tex), 0);
            }
            zend_ulong slot;
            zend_string *skey;
            zval *tz;
            ZEND_HASH_FOREACH_KEY_VAL(Z_ARRVAL_P(z), slot, skey, tz) {
                if (skey || slot >= (zend_ulong)ctx->texture_units || Z_TYPE_P(tz) != IS_OBJECT
                    || !instanceof_function(Z_OBJCE_P(tz), vio_texture_ce) || !Z_VIO_TEXTURE_P(tz)->valid) {
                    zend_value_error("vio_submit_packed(): tables['texture_sets'][%u] must map texture units (0..%d) to valid VioTexture objects",
                                     (unsigned)(t->n_texsets - 1), ctx->texture_units - 1);
                    return -1;
                }
                ts->slots[ts->count] = (int)slot;
                ts->tex[ts->count] = Z_VIO_TEXTURE_P(tz);
                ts->count++;
            } ZEND_HASH_FOREACH_END();
        } ZEND_HASH_FOREACH_END();
    }

    if (vpk_table_list(tables, "instance_buffers", &ht) != 0) return -1;
    if (ht) {
        n = zend_hash_num_elements(ht);
        t->ibufs = n ? safe_emalloc(n, sizeof(*t->ibufs), 0) : NULL;
        ZEND_HASH_FOREACH_VAL(ht, z) {
            if (Z_TYPE_P(z) != IS_OBJECT || !instanceof_function(Z_OBJCE_P(z), vio_buffer_ce)) {
                zend_value_error("vio_submit_packed(): tables['instance_buffers'][%u] is not a VioBuffer", (unsigned)t->n_ibufs);
                return -1;
            }
            vio_buffer_object *b = Z_VIO_BUFFER_P(z);
            if (b->type != VIO_BUFFER_STORAGE || !b->valid || !b->backend_buffer) {
                zend_value_error("vio_submit_packed(): tables['instance_buffers'][%u] must be a storage buffer (vio_storage_buffer)", (unsigned)t->n_ibufs);
                return -1;
            }
            t->ibufs[t->n_ibufs++] = b;
        } ZEND_HASH_FOREACH_END();
    }
    return 0;
}

/* Everything that can be wrong with the list, checked before the first draw. All
 * offset arithmetic is 64-bit. Returns -1 with a ValueError pending. */
static int vpk_validate(vio_context_object *ctx, const unsigned char *list, size_t len, const vpk_tables *t,
                        uint32_t *out_count)
{
    if (len < VPK_HEADER_SIZE) {
        zend_value_error("vio_submit_packed(): list is %zu bytes, shorter than the %u-byte header", len, (unsigned)VPK_HEADER_SIZE);
        return -1;
    }
    if (vpk_u32(list) != VPK_MAGIC) {
        zend_value_error("vio_submit_packed(): bad magic (not a VPK1 list)");
        return -1;
    }
    if (vpk_u16(list + 4) != VPK_VERSION) {
        zend_value_error("vio_submit_packed(): unsupported version %u (this build reads %u)", (unsigned)vpk_u16(list + 4), (unsigned)VPK_VERSION);
        return -1;
    }
    if (vpk_u16(list + 6) != 0) {
        zend_value_error("vio_submit_packed(): header flags must be 0");
        return -1;
    }
    uint64_t count = vpk_u32(list + 8);
    uint64_t blob_len = vpk_u32(list + 12);
    if (blob_len % 4 != 0) {
        zend_value_error("vio_submit_packed(): blob_len %llu is not a multiple of 4", (unsigned long long)blob_len);
        return -1;
    }
    uint64_t expect = VPK_HEADER_SIZE + count * VPK_RECORD_SIZE + blob_len;
    if (expect != (uint64_t)len) {
        zend_value_error("vio_submit_packed(): list is %zu bytes but the header (count %llu, blob %llu) describes %llu",
                         len, (unsigned long long)count, (unsigned long long)blob_len, (unsigned long long)expect);
        return -1;
    }
    uint64_t blob_floats = blob_len / 4;
    int storage_ok = -1;     /* lazily: vertex storage draws available */

    for (uint64_t i = 0; i < count; i++) {
        const unsigned char *r = list + VPK_HEADER_SIZE + i * VPK_RECORD_SIZE;
        unsigned op = r[0], flags = r[1];
        uint32_t mesh_idx = vpk_u16(r + 2), pipe_idx = vpk_u16(r + 4), us_idx = vpk_u16(r + 6);
        uint32_t ts_idx = vpk_u16(r + 8), ib_idx = vpk_u16(r + 10);
        uint64_t xform = vpk_u32(r + 12), prev = vpk_u32(r + 16);
        uint64_t first = vpk_u32(r + 20), inst = vpk_u32(r + 24), data = vpk_u32(r + 28);

        if (op > VPK_OP_BUFFER) {
            zend_value_error("vio_submit_packed(): record %llu: unknown op %u", (unsigned long long)i, op);
            return -1;
        }
        if (flags & ~VPK_F_ALL) {
            zend_value_error("vio_submit_packed(): record %llu: unknown flag bits 0x%02x", (unsigned long long)i, flags & ~VPK_F_ALL);
            return -1;
        }
        for (int k = 44; k < (int)VPK_RECORD_SIZE; k++) {
            if (r[k] != 0) {
                zend_value_error("vio_submit_packed(): record %llu: reserved bytes must be zero", (unsigned long long)i);
                return -1;
            }
        }
        if (mesh_idx >= t->n_meshes) {
            zend_value_error("vio_submit_packed(): record %llu: mesh index %u out of range (%u meshes)", (unsigned long long)i, mesh_idx, (unsigned)t->n_meshes);
            return -1;
        }
        if (pipe_idx != VPK_NONE16 && pipe_idx >= t->n_pipes) {
            zend_value_error("vio_submit_packed(): record %llu: pipeline index %u out of range (%u pipelines)", (unsigned long long)i, pipe_idx, (unsigned)t->n_pipes);
            return -1;
        }
        if (us_idx != VPK_NONE16 && us_idx >= t->n_usets) {
            zend_value_error("vio_submit_packed(): record %llu: uniform set index %u out of range (%u sets)", (unsigned long long)i, us_idx, (unsigned)t->n_usets);
            return -1;
        }
        if (ts_idx != VPK_NONE16 && ts_idx >= t->n_texsets) {
            zend_value_error("vio_submit_packed(): record %llu: texture set index %u out of range (%u sets)", (unsigned long long)i, ts_idx, (unsigned)t->n_texsets);
            return -1;
        }
        if (xform != VPK_NONE32 && xform + 25 > blob_floats) {
            zend_value_error("vio_submit_packed(): record %llu: transform at float %llu overruns the %llu-float blob", (unsigned long long)i, (unsigned long long)xform, (unsigned long long)blob_floats);
            return -1;
        }
        if (prev != VPK_NONE32 && prev + 16 > blob_floats) {
            zend_value_error("vio_submit_packed(): record %llu: previous transform at float %llu overruns the %llu-float blob", (unsigned long long)i, (unsigned long long)prev, (unsigned long long)blob_floats);
            return -1;
        }
        if (((flags & VPK_F_HAS_PREV) != 0) != (prev != VPK_NONE32)) {
            zend_value_error("vio_submit_packed(): record %llu: has_prev and prev_off must go together", (unsigned long long)i);
            return -1;
        }
        if (op == VPK_OP_MESH) {
            if (first != 0 || inst != 0) {
                zend_value_error("vio_submit_packed(): record %llu: a mesh draw (op 0) has no instances", (unsigned long long)i);
                return -1;
            }
        } else {
            if (inst < 1 || inst > (uint64_t)INT_MAX) {
                zend_value_error("vio_submit_packed(): record %llu: instance_count %llu out of range", (unsigned long long)i, (unsigned long long)inst);
                return -1;
            }
            if (op == VPK_OP_BLOB) {
                if (data + (first + inst) * 16 > blob_floats) {
                    zend_value_error("vio_submit_packed(): record %llu: %llu instances from float %llu (first_instance %llu) overrun the %llu-float blob",
                                     (unsigned long long)i, (unsigned long long)inst, (unsigned long long)data, (unsigned long long)first, (unsigned long long)blob_floats);
                    return -1;
                }
            } else {
                if (first != 0) {
                    zend_value_error("vio_submit_packed(): record %llu: first_instance must be 0 for an instance buffer (op 2)", (unsigned long long)i);
                    return -1;
                }
                if (ib_idx >= t->n_ibufs) {
                    zend_value_error("vio_submit_packed(): record %llu: instance buffer index %u out of range (%u buffers)", (unsigned long long)i, ib_idx, (unsigned)t->n_ibufs);
                    return -1;
                }
                if (storage_ok < 0) storage_ok = vio_vertex_storage_supported(ctx) && ctx->backend->draw_instanced_from_storage
                                                 && ctx->backend->bind_storage_buffer;
                if (!storage_ok) {
                    zend_value_error("vio_submit_packed(): record %llu: backend '%s' has no vertex storage buffers (VIO_FEATURE_VERTEX_STORAGE = 0)", (unsigned long long)i, ctx->backend->name);
                    return -1;
                }
            }
        }
    }
    *out_count = (uint32_t)count;
    return 0;
}

/* Apply a VioUniformSet to the bound shader. Stateless on the typed-register
 * backends (see vio_apply_uvalue_cb); OpenGL sets every name (program state has no
 * shadow to compare with). Where each name lives is resolved on first use per shader
 * and cached on the set under the shader's serial. */
static void vio_uniform_set_apply(vio_context_object *ctx, vio_uniform_set_object *us, int is_gl, int force)
{
    if (us->count == 0) return;
    if (is_gl) {
        for (int i = 0; i < us->count; i++) vio_apply_uvalue_gl(ctx, ZSTR_VAL(us->names[i]), &us->values[i]);
        return;
    }
    if (!ctx->bound_shader_object) return;
    vio_shader_object *sh = (vio_shader_object *)ctx->bound_shader_object;
    vio_uset_cache_entry *ce = NULL;
    for (int c = 0; c < VIO_USET_CACHE; c++) {
        if (us->cache[c].serial == sh->serial) { ce = &us->cache[c]; break; }
    }
    if (!ce) {
        ce = &us->cache[us->cache_next];
        us->cache_next = (us->cache_next + 1) % VIO_USET_CACHE;
        if (ce->res) efree(ce->res);
        ce->res = safe_emalloc((size_t)us->count, sizeof(vio_uresolved), 0);
        ce->serial = sh->serial;
        for (int i = 0; i < us->count; i++)
            vio_uresolve(sh, ZSTR_VAL(us->names[i]), us->values[i].kind == VIO_UV_INT, &ce->res[i]);
    }
    for (int i = 0; i < us->count; i++) vio_apply_uvalue_cb(sh, &us->values[i], &ce->res[i], force);
}

/* The managed per-draw uniforms resolve once per bound shader (names are the same for
 * every record), not once per record. */
typedef struct _vpk_slots {
    void          *sh;                       /* the shader the entries below were resolved for */
    vio_uresolved  res[VPK_N_COUNT];
} vpk_slots;

static void vpk_set(vio_context_object *ctx, vio_shader_object *sh, vpk_slots *slots, const vpk_tables *t,
                    int which, const vio_uvalue *uv, int is_gl, int force)
{
    const char *name = t->names[which];
    if (!name) return;
    if (is_gl) {
        /* Ask once per bound shader which managed names its program has: on OpenGL
         * every write costs a driver query, also for a name that is not there. */
        if (sh && ctx->backend->has_uniform) {
            if (slots->sh != (void *)sh) {
                slots->sh = sh;
                for (int i = 0; i < VPK_N_COUNT; i++)
                    slots->res[i].found = t->names[i] && ctx->backend->has_uniform(t->names[i]);
            }
            if (!slots->res[which].found) return;
        }
        vio_apply_uvalue_gl(ctx, name, uv);
        return;
    }
    if (!sh) return;
    if (slots->sh != (void *)sh) {
        slots->sh = sh;
        for (int i = 0; i < VPK_N_COUNT; i++) {
            if (t->names[i]) vio_uresolve(sh, t->names[i], 0, &slots->res[i]);
            else { slots->res[i].found = 0; slots->res[i].sampler = -1; }
        }
    }
    vio_apply_uvalue_cb(sh, uv, &slots->res[which], force);
}

static void vpk_set_floats(vio_context_object *ctx, vio_shader_object *sh, vpk_slots *slots, const vpk_tables *t,
                           int which, const unsigned char *blob, uint64_t float_off, int n, int is_gl, int force)
{
    vio_uvalue uv;
    memset(&uv, 0, sizeof(uv));
    uv.kind = VIO_UV_ARRAY;
    uv.count = n;
    for (int k = 0; k < n; k++) uv.vals[k] = vpk_f32(blob + (float_off + (uint64_t)k) * 4);
    vpk_set(ctx, sh, slots, t, which, &uv, is_gl, force);
}

static void vpk_set_int(vio_context_object *ctx, vio_shader_object *sh, vpk_slots *slots, const vpk_tables *t,
                        int which, int value, int is_gl, int force)
{
    vio_uvalue uv;
    memset(&uv, 0, sizeof(uv));
    uv.kind = VIO_UV_INT;
    uv.ival = value;
    vpk_set(ctx, sh, slots, t, which, &uv, is_gl, force);
}

ZEND_FUNCTION(vio_uniform_set)
{
    zval *ctx_zval;
    HashTable *pairs;

    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_ARRAY_HT(pairs)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    if (!ctx->initialized) {
        php_error_docref(NULL, E_WARNING, "vio_uniform_set: context is not initialized");
        RETURN_FALSE;
    }

    uint32_t n = zend_hash_num_elements(pairs);
    object_init_ex(return_value, vio_uniform_set_ce);
    vio_uniform_set_object *us = Z_VIO_UNIFORM_SET_P(return_value);
    if (n) {
        us->names = safe_emalloc(n, sizeof(*us->names), 0);
        us->values = safe_emalloc(n, sizeof(*us->values), 0);
    }

    zend_string *key;
    zval *val;
    ZEND_HASH_FOREACH_STR_KEY_VAL(pairs, key, val) {
        const char *err = NULL;
        if (!key || ZSTR_LEN(key) == 0) {
            err = "uniform names must be non-empty strings";
        } else if (Z_TYPE_P(val) == IS_ARRAY) {
            HashTable *vh = Z_ARRVAL_P(val);
            zval *first = zend_hash_index_find(vh, 0);
            int nested = first && Z_TYPE_P(first) == IS_ARRAY;
            int total = 0;
            zval *e;
            ZEND_HASH_FOREACH_VAL(vh, e) {
                if (nested) {
                    zval *x;
                    if (Z_TYPE_P(e) != IS_ARRAY) { err = "a nested uniform array must hold arrays only"; break; }
                    ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(e), x) {
                        if (Z_TYPE_P(x) != IS_LONG && Z_TYPE_P(x) != IS_DOUBLE) { err = "uniform arrays hold ints and floats only"; break; }
                        total++;
                    } ZEND_HASH_FOREACH_END();
                    if (err) break;
                } else {
                    if (Z_TYPE_P(e) != IS_LONG && Z_TYPE_P(e) != IS_DOUBLE) { err = "uniform arrays hold ints and floats only"; break; }
                    total++;
                }
            } ZEND_HASH_FOREACH_END();
            if (!err && (total < 1 || total > VIO_UVALUE_MAX)) err = "a uniform array holds 1..16 numbers";
        } else if (Z_TYPE_P(val) != IS_LONG && Z_TYPE_P(val) != IS_DOUBLE) {
            err = "uniform values are int, float or array";
        }
        if (err) {
            if (key) zend_value_error("vio_uniform_set(): %s (uniform '%s')", err, ZSTR_VAL(key));
            else zend_value_error("vio_uniform_set(): %s", err);
            zval_ptr_dtor(return_value);
            ZVAL_UNDEF(return_value);
            RETURN_THROWS();
        }
        us->names[us->count] = zend_string_copy(key);
        vio_uvalue_from_zval(&us->values[us->count], val);
        us->count++;
    } ZEND_HASH_FOREACH_END();
}

ZEND_FUNCTION(vio_submit_packed)
{
    zval *ctx_zval;
    zend_string *list_str;
    HashTable *tables_ht;

    ZEND_PARSE_PARAMETERS_START(3, 3)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_STR(list_str)
        Z_PARAM_ARRAY_HT(tables_ht)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    if (!ctx->initialized || !ctx->in_frame) {
        php_error_docref(NULL, E_WARNING, "Must call vio_submit_packed between vio_begin and vio_end");
        RETURN_LONG(0);
    }

    /* The list string and the tables array are held by the call's arguments for as long
     * as it runs (a user error handler cannot free them), so the raw pointers into them
     * stay valid; no object is retained beyond the call. */
    const unsigned char *list = (const unsigned char *)ZSTR_VAL(list_str);
    vpk_tables t;
    uint32_t count = 0;
    if (vpk_tables_build(ctx, tables_ht, &t) != 0 || vpk_validate(ctx, list, ZSTR_LEN(list_str), &t, &count) != 0) {
        vpk_tables_free(&t);
        RETURN_THROWS();
    }

    const unsigned char *recs = list + VPK_HEADER_SIZE;
    const unsigned char *blob = recs + (size_t)count * VPK_RECORD_SIZE;
    int is_gl = ctx->backend->bind_pipeline_state != NULL;   /* only the OpenGL backend has one */
    vio_pipeline_object *last_pipeline = NULL;
    vpk_slots slots;
    memset(&slots, 0, sizeof(slots));
    uint32_t done = 0;

    for (uint32_t i = 0; i < count; i++) {
        const unsigned char *r = recs + (size_t)i * VPK_RECORD_SIZE;
        unsigned op = r[0], flags = r[1];
        uint32_t pipe_idx = vpk_u16(r + 4), us_idx = vpk_u16(r + 6), ts_idx = vpk_u16(r + 8);
        int force = (flags & VPK_F_INVALIDATE_STICKY) != 0;
        vio_mesh_object *mesh = t.meshes[vpk_u16(r + 2)];

        /* (1) pipeline, bound only on change (as vio_submit_batch) */
        if (pipe_idx != VPK_NONE16) {
            vio_pipeline_object *pipe = t.pipes[pipe_idx];
            if (pipe != last_pipeline) {
                vio_bind_pipeline_core(ctx, pipe);
                last_pipeline = pipe;
            }
        }

        /* (2) texture set */
        if (ts_idx != VPK_NONE16) {
            const vpk_texset *ts = &t.texsets[ts_idx];
            for (uint32_t k = 0; k < ts->count; k++) vio_bind_texture_internal(ctx, ts->tex[k], ts->slots[k]);
        }

        vio_shader_object *sh = (vio_shader_object *)ctx->bound_shader_object;
        if (force && sh) vio_shader_cbuffers_dirty(sh);

        /* (3) uniform set */
        if (us_idx != VPK_NONE16) vio_uniform_set_apply(ctx, t.usets[us_idx], is_gl, force);

        /* (4) managed per-draw uniforms */
        uint64_t xform = vpk_u32(r + 12), prev = vpk_u32(r + 16);
        if (xform != VPK_NONE32) {
            vpk_set_floats(ctx, sh, &slots, &t, VPK_N_MODEL, blob, xform, 16, is_gl, force);
            vpk_set_floats(ctx, sh, &slots, &t, VPK_N_NORMAL, blob, xform + 16, 9, is_gl, force);
        }
        if (prev != VPK_NONE32) vpk_set_floats(ctx, sh, &slots, &t, VPK_N_PREV_MODEL, blob, prev, 16, is_gl, force);
        vpk_set_int(ctx, sh, &slots, &t, VPK_N_HAS_PREV, (flags & VPK_F_HAS_PREV) != 0, is_gl, force);
        vpk_set_int(ctx, sh, &slots, &t, VPK_N_GBUFFER_WRITE, (flags & VPK_F_GBUFFER_WRITE) != 0, is_gl, force);
        vpk_set_int(ctx, sh, &slots, &t, VPK_N_USE_INSTANCING, (flags & VPK_F_USE_INSTANCING) != 0, is_gl, force);
        if (flags & VPK_F_HAS_PARAMS) {
            vio_uvalue uv;
            memset(&uv, 0, sizeof(uv));
            uv.kind = VIO_UV_ARRAY;
            uv.count = 3;
            for (int k = 0; k < 3; k++) uv.vals[k] = vpk_f32(r + 32 + 4 * k);
            vpk_set(ctx, sh, &slots, &t, VPK_N_DRAW_PARAMS, &uv, is_gl, force);
        }

        /* (5) the draw */
        if (op == VPK_OP_MESH) {
            vio_submit_one(ctx, mesh);
        } else if (!vio_bound_shader_is_mesh(ctx, "vio_submit_packed")) {
            zend_long inst = (zend_long)vpk_u32(r + 24);
            if (op == VPK_OP_BLOB) {
                uint64_t first = vpk_u32(r + 20), data = vpk_u32(r + 28);
                const float *mats = (const float *)(blob + (data + first * 16) * 4);
                vio_draw_instanced_core(ctx, mesh, mats, (size_t)inst * 64, inst);
            } else {
                vio_buffer_object *buf = t.ibufs[vpk_u16(r + 10)];
                int elem_stride = buf->stride > 0 ? buf->stride : 4;
                ctx->backend->bind_storage_buffer(buf->backend_buffer, 0, 0 /* VIO_COMPUTE_READ */,
                                                  (int)(buf->size / (size_t)elem_stride), elem_stride);
                vio_draw_instanced_storage_core(ctx, mesh, inst);
            }
        }
        done++;
        if (EG(exception)) break;
    }

    vpk_tables_free(&t);
    RETURN_LONG((zend_long)done);
}

/* Draw from a VioInstanceBuffer: persistent instance data, drawn many times.
 * $firstInstance / $instanceCount address 64-byte instances inside the buffer. */
static void vio_draw_instanced_from_ib(vio_context_object *ctx, vio_mesh_object *mesh,
                                       vio_instance_buffer_object *ibuf, zend_long first, zend_long count, const char *fn)
{
    if (ibuf->context != &ctx->std) {
        php_error_docref(NULL, E_WARNING, "%s: the instance buffer belongs to another context", fn);
        return;
    }
    if (count <= 0) return;
    if (first < 0 || (size_t)first + (size_t)count > ibuf->size / VIO_INSTANCE_STRIDE) {
        zend_value_error("%s(): instances %ld..%ld are outside the buffer (%zu instances)",
                         fn, (long)first, (long)(first + count), ibuf->size / VIO_INSTANCE_STRIDE);
        return;
    }
    size_t byte_off = (size_t)first * VIO_INSTANCE_STRIDE;
    size_t bytes = (size_t)count * VIO_INSTANCE_STRIDE;
    if (ibuf->backend_buffer) {
        vio_draw_instanced_core_ex(ctx, mesh, NULL, bytes, count, ibuf, byte_off);
    } else {
        /* No native path on this backend: draw from the CPU copy. */
        vio_draw_instanced_core(ctx, mesh, (const float *)(ibuf->shadow + byte_off), bytes, count);
    }
}

ZEND_FUNCTION(vio_draw_instanced_buffer)
{
    zval *ctx_zval, *mesh_zval, *buf_zval;
    zend_long count, first = 0;

    ZEND_PARSE_PARAMETERS_START(4, 5)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_OBJECT_OF_CLASS(mesh_zval, vio_mesh_ce)
        Z_PARAM_OBJECT_OF_CLASS(buf_zval, vio_instance_buffer_ce)
        Z_PARAM_LONG(count)
        Z_PARAM_OPTIONAL
        Z_PARAM_LONG(first)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    if (!ctx->initialized || !ctx->in_frame) {
        php_error_docref(NULL, E_WARNING, "Must call vio_draw_instanced_buffer between vio_begin and vio_end");
        return;
    }
    if (vio_bound_shader_is_mesh(ctx, "vio_draw_instanced_buffer")) return;
    vio_draw_instanced_from_ib(ctx, Z_VIO_MESH_P(mesh_zval), Z_VIO_INSTANCE_BUFFER_P(buf_zval), first, count, "vio_draw_instanced_buffer");
}

/* vio_instance_buffer($ctx, $data): persistent instance buffer holding packed
 * mat4 instances (64 bytes each). Created once, drawn with
 * vio_draw_instanced_buffer / a batch record 'instances' => $buffer, updated in
 * place with vio_instance_buffer_update. */
ZEND_FUNCTION(vio_instance_buffer)
{
    zval *ctx_zval;
    zend_string *data;
    zend_long capacity = 0;

    ZEND_PARSE_PARAMETERS_START(2, 3)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_STR(data)
        Z_PARAM_OPTIONAL
        Z_PARAM_LONG(capacity)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    if (!ctx->initialized) {
        php_error_docref(NULL, E_WARNING, "Context is not initialized");
        RETURN_FALSE;
    }
    if (ZSTR_LEN(data) == 0 || ZSTR_LEN(data) % VIO_INSTANCE_STRIDE != 0) {
        zend_argument_value_error(2, "must be a non-empty multiple of %d bytes (packed mat4 instances)", VIO_INSTANCE_STRIDE);
        RETURN_THROWS();
    }
    if (capacity != 0 && (capacity < (zend_long)ZSTR_LEN(data) || capacity % VIO_INSTANCE_STRIDE != 0)) {
        zend_argument_value_error(3, "must be 0 or a multiple of %d that is at least the length of $data", VIO_INSTANCE_STRIDE);
        RETURN_THROWS();
    }
    size_t size = capacity > 0 ? (size_t)capacity : ZSTR_LEN(data);
    if (size > (size_t)INT_MAX) {
        zend_argument_value_error(2, "is too large");
        RETURN_THROWS();
    }

    /* Capacity beyond the data: the rest starts zeroed. */
    unsigned char *padded = NULL;
    const void *init = ZSTR_VAL(data);
    if (size > ZSTR_LEN(data)) {
        padded = ecalloc(1, size);
        memcpy(padded, ZSTR_VAL(data), ZSTR_LEN(data));
        init = padded;
    }

    void *native = NULL;
    unsigned char *shadow = NULL;
    if (ctx->backend->persistent_instance_buffers && ctx->backend->create_buffer) {
        vio_buffer_desc desc = {0};
        desc.type = VIO_BUFFER_VERTEX;
        desc.data = init;
        desc.size = size;
        native = ctx->backend->create_buffer(&desc);
        if (padded) efree(padded);
        if (!native) RETURN_FALSE;
    } else if (padded) {
        shadow = padded;            /* already the zero-padded copy */
    } else {
        shadow = emalloc(size);
        memcpy(shadow, ZSTR_VAL(data), size);
    }
    object_init_ex(return_value, vio_instance_buffer_ce);
    vio_instance_buffer_object *b = Z_VIO_INSTANCE_BUFFER_P(return_value);
    b->size = size;
    b->backend = ctx->backend;
    b->backend_buffer = native;
    b->shadow = shadow;
    GC_ADDREF(&ctx->std);
    b->context = &ctx->std;
}

/* Overwrite instances in place: $data replaces the bytes at $offset (a multiple
 * of 64; both must lie inside the buffer). Draws recorded after the call see
 * the new data, draws recorded before it keep the old (ordered on the GPU). */
ZEND_FUNCTION(vio_instance_buffer_update)
{
    zval *buf_zval;
    zend_string *data;
    zend_long offset = 0;

    ZEND_PARSE_PARAMETERS_START(2, 3)
        Z_PARAM_OBJECT_OF_CLASS(buf_zval, vio_instance_buffer_ce)
        Z_PARAM_STR(data)
        Z_PARAM_OPTIONAL
        Z_PARAM_LONG(offset)
    ZEND_PARSE_PARAMETERS_END();

    vio_instance_buffer_object *b = Z_VIO_INSTANCE_BUFFER_P(buf_zval);
    if (offset < 0 || offset % VIO_INSTANCE_STRIDE != 0) {
        zend_argument_value_error(3, "must be a non-negative multiple of %d", VIO_INSTANCE_STRIDE);
        RETURN_THROWS();
    }
    if (ZSTR_LEN(data) == 0 || ZSTR_LEN(data) % VIO_INSTANCE_STRIDE != 0) {
        zend_argument_value_error(2, "must be a non-empty multiple of %d bytes", VIO_INSTANCE_STRIDE);
        RETURN_THROWS();
    }
    if ((size_t)offset + ZSTR_LEN(data) > b->size) {
        zend_argument_value_error(2, "does not fit: %zu bytes at offset %ld, the buffer holds %zu", ZSTR_LEN(data), (long)offset, b->size);
        RETURN_THROWS();
    }
    if (!b->context || !((vio_context_object *)((char *)b->context - offsetof(vio_context_object, std)))->initialized) {
        php_error_docref(NULL, E_WARNING, "vio_instance_buffer_update: the context of the buffer has been destroyed");
        RETURN_FALSE;
    }
    if (b->backend_buffer) {
        const vio_backend *be = (const vio_backend *)b->backend;
        be->update_buffer(b->backend_buffer, ZSTR_VAL(data), ZSTR_LEN(data), (size_t)offset);
    } else {
        memcpy(b->shadow + offset, ZSTR_VAL(data), ZSTR_LEN(data));
    }
    RETURN_TRUE;
}

/* ['bytes' => int, 'instances' => int, 'native' => bool] */
ZEND_FUNCTION(vio_instance_buffer_info)
{
    zval *buf_zval;
    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT_OF_CLASS(buf_zval, vio_instance_buffer_ce)
    ZEND_PARSE_PARAMETERS_END();
    vio_instance_buffer_object *b = Z_VIO_INSTANCE_BUFFER_P(buf_zval);
    array_init(return_value);
    add_assoc_long(return_value, "bytes", (zend_long)b->size);
    add_assoc_long(return_value, "instances", (zend_long)(b->size / VIO_INSTANCE_STRIDE));
    add_assoc_bool(return_value, "native", b->backend_buffer != NULL);
}

ZEND_FUNCTION(vio_render_target)
{
    zval *ctx_zval;
    HashTable *config_ht;

    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_ARRAY_HT(config_ht)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);

    if (!ctx->initialized) {
        php_error_docref(NULL, E_WARNING, "Context is not initialized");
        RETURN_FALSE;
    }

    /* Parse config */
    zval *val;
    int width = 1024, height = 1024;
    int depth_only = 0;

    if ((val = zend_hash_str_find(config_ht, "width", sizeof("width") - 1)) != NULL) {
        width = (int)zval_get_long(val);
    }
    if ((val = zend_hash_str_find(config_ht, "height", sizeof("height") - 1)) != NULL) {
        height = (int)zval_get_long(val);
    }
    if ((val = zend_hash_str_find(config_ht, "depth_only", sizeof("depth_only") - 1)) != NULL) {
        depth_only = zend_is_true(val);
    }
    int hdr = 0;
    if ((val = zend_hash_str_find(config_ht, "hdr", sizeof("hdr") - 1)) != NULL) {
        hdr = zend_is_true(val);
    }
    /* Colour attachments. 'attachments' => [VIO_FORMAT_*, ...] (1..VIO_MAX_COLOR_ATTACHMENTS)
     * enables MRT — fragment layout(location = i) out writes attachment i. Without
     * it the classic single target is used, RGBA8 or RGBA16F via 'hdr'. */
    int attachment_count = 1;
    int formats[VIO_MAX_COLOR_ATTACHMENTS] = { hdr ? VIO_FORMAT_RGBA16F : VIO_FORMAT_RGBA8 };
    if ((val = zend_hash_str_find(config_ht, "attachments", sizeof("attachments") - 1)) != NULL &&
        Z_TYPE_P(val) == IS_ARRAY) {
        int n = 0;
        zval *fz;
        ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(val), fz) {
            zend_long f = zval_get_long(fz);
            if (n >= VIO_MAX_COLOR_ATTACHMENTS) {
                php_error_docref(NULL, E_WARNING, "vio_render_target: at most %d attachments", VIO_MAX_COLOR_ATTACHMENTS);
                RETURN_FALSE;
            }
            if (f < VIO_FORMAT_RGBA8 || f > VIO_FORMAT_RGB10A2) {
                php_error_docref(NULL, E_WARNING, "vio_render_target: unknown attachment format %ld", (long)f);
                RETURN_FALSE;
            }
            formats[n++] = (int)f;
        } ZEND_HASH_FOREACH_END();
        if (n == 0) {
            php_error_docref(NULL, E_WARNING, "vio_render_target: 'attachments' must not be empty");
            RETURN_FALSE;
        }
        attachment_count = n;
        hdr = (formats[0] == VIO_FORMAT_RGBA16F);
        if (n > 1 && (!ctx->backend->supports_feature || !ctx->backend->supports_feature(VIO_FEATURE_MRT))) {
            php_error_docref(NULL, E_WARNING,
                "vio_render_target: multiple render targets are not supported on backend '%s'", ctx->backend->name);
            RETURN_FALSE;
        }
    }
    /* MSAA sample count. Backends that implement it (Metal) clamp to a
     * supported power of two and write the effective count back into
     * rt->samples; the others ignore it and render single-sampled. */
    int samples = 1;
    if ((val = zend_hash_str_find(config_ht, "samples", sizeof("samples") - 1)) != NULL) {
        zend_long s = zval_get_long(val);
        if (s > 8) s = 8;
        samples = s < 1 ? 1 : (int)s;
    }
    /* Cubemap render target: 'cube' => true, square faces of 'size' (or width)
     * pixels, optional full mip chain ('mipmaps' => true) for textureLod
     * roughness sampling. Bind one face at a time via
     * vio_bind_render_target($ctx, $rt, $face). */
    int is_cube = 0, mip_levels = 1;
    if ((val = zend_hash_str_find(config_ht, "cube", sizeof("cube") - 1)) != NULL) {
        is_cube = zend_is_true(val);
    }
    if (is_cube) {
        if ((val = zend_hash_str_find(config_ht, "size", sizeof("size") - 1)) != NULL) {
            width = (int)zval_get_long(val);
        }
        height = width;
        if (width < 1) {
            php_error_docref(NULL, E_WARNING, "vio_render_target: cube 'size' must be >= 1");
            RETURN_FALSE;
        }
        if (depth_only && (!ctx->backend->supports_feature ||
                           !ctx->backend->supports_feature(VIO_FEATURE_RENDER_TARGET_LAYERED))) {
            php_error_docref(NULL, E_WARNING,
                "vio_render_target: depth_only cube targets are not supported on backend '%s'", ctx->backend->name);
            RETURN_FALSE;
        }
        if (attachment_count > 1) {
            php_error_docref(NULL, E_WARNING, "vio_render_target: cube targets support a single attachment");
            RETURN_FALSE;
        }
        if (!depth_only && (val = zend_hash_str_find(config_ht, "mipmaps", sizeof("mipmaps") - 1)) != NULL && zend_is_true(val)) {
            mip_levels = 1;
            for (int d = width; d > 1; d >>= 1) mip_levels++;
        }
        if (!ctx->backend->supports_feature ||
            !ctx->backend->supports_feature(VIO_FEATURE_RENDER_TARGET_CUBE) ||
            !ctx->backend->bind_render_target_face) {
            php_error_docref(NULL, E_WARNING,
                "vio_render_target: cube render targets are not supported on backend '%s'",
                ctx->backend->name);
            RETURN_FALSE;
        }
    }

    /* Array render target: 'layers' => N (2..64) - colour or depth_only, every
     * layer with its own depth. One layer is bound at a time
     * (vio_bind_render_target($ctx, $rt, $layer)); vio_render_target_texture()
     * hands the whole array out for sampler2DArray sampling. Single attachment,
     * single-sampled, no mip chain. */
    int layers = 0;
    if ((val = zend_hash_str_find(config_ht, "layers", sizeof("layers") - 1)) != NULL) {
        zend_long n = zval_get_long(val);
        if (n < 1 || n > 64) {
            php_error_docref(NULL, E_WARNING, "vio_render_target: 'layers' must be 1..64");
            RETURN_FALSE;
        }
        layers = n > 1 ? (int)n : 0;
    }
    if (layers > 1) {
        if (is_cube) {
            php_error_docref(NULL, E_WARNING, "vio_render_target: 'layers' cannot be combined with 'cube'");
            RETURN_FALSE;
        }
        if (attachment_count > 1) {
            php_error_docref(NULL, E_WARNING, "vio_render_target: array targets support a single attachment");
            RETURN_FALSE;
        }
        if (!ctx->backend->supports_feature ||
            !ctx->backend->supports_feature(VIO_FEATURE_RENDER_TARGET_LAYERED) ||
            !ctx->backend->bind_render_target_face) {
            php_error_docref(NULL, E_WARNING,
                "vio_render_target: array render targets are not supported on backend '%s'", ctx->backend->name);
            RETURN_FALSE;
        }
    }

    /* Depth target with a mip chain (A26): 'mipmaps' => true on a plain 2D
     * depth_only target; vio_generate_mipmaps reduces each level from the one
     * below ('depth_reduction' => VIO_DEPTH_REDUCE_MAX (default) / _MIN). */
    int depth_reduction = VIO_DEPTH_REDUCE_MAX;
    /* Also the resolve of a multisampled depth_only target (A24). */
    if (depth_only && (val = zend_hash_str_find(config_ht, "depth_reduction", sizeof("depth_reduction") - 1)) != NULL) {
        zend_long r = zval_get_long(val);
        if (r != VIO_DEPTH_REDUCE_MAX && r != VIO_DEPTH_REDUCE_MIN) {
            php_error_docref(NULL, E_WARNING, "vio_render_target: 'depth_reduction' must be VIO_DEPTH_REDUCE_MAX or VIO_DEPTH_REDUCE_MIN");
            RETURN_FALSE;
        }
        depth_reduction = (int)r;
    }
    if (depth_only && !is_cube && layers <= 1 &&
        (val = zend_hash_str_find(config_ht, "mipmaps", sizeof("mipmaps") - 1)) != NULL && zend_is_true(val)) {
        if (!ctx->backend->supports_feature || !ctx->backend->supports_feature(VIO_FEATURE_DEPTH_MIPMAPS)) {
            php_error_docref(NULL, E_WARNING,
                "vio_render_target: depth targets with mipmaps are not supported on backend '%s' (VIO_FEATURE_DEPTH_MIPMAPS)", ctx->backend->name);
            RETURN_FALSE;
        }
        mip_levels = 1;
        for (int d = width > height ? width : height; d > 1; d >>= 1) mip_levels++;
        samples = 1;
    }

    /* Rate map (A16): 'rate_map' => ['x' => [q, ...], 'y' => [q, ...]], the
     * sampling quality (0 < q <= 1) of equal zones per axis. Backends with
     * VIO_FEATURE_RASTER_RATE_MAP render the low-quality zones with fewer
     * samples; the others at full rate. Plain 2D colour targets only. */
    float rate_x[VIO_RATE_MAP_MAX], rate_y[VIO_RATE_MAP_MAX];
    int rate_nx = 0, rate_ny = 0;
    if ((val = zend_hash_str_find(config_ht, "rate_map", sizeof("rate_map") - 1)) != NULL && Z_TYPE_P(val) != IS_NULL) {
        for (int axis = 0; axis < 2; axis++) {
            zval *a = Z_TYPE_P(val) == IS_ARRAY ? zend_hash_str_find(Z_ARRVAL_P(val), axis ? "y" : "x", 1) : NULL;
            float *dst = axis ? rate_y : rate_x;
            int *n = axis ? &rate_ny : &rate_nx;
            if (!a || Z_TYPE_P(a) != IS_ARRAY || zend_hash_num_elements(Z_ARRVAL_P(a)) < 1
                || zend_hash_num_elements(Z_ARRVAL_P(a)) > VIO_RATE_MAP_MAX) {
                zend_value_error("vio_render_target(): 'rate_map' needs 'x' and 'y', each 1..%d qualities", VIO_RATE_MAP_MAX);
                RETURN_THROWS();
            }
            zval *q;
            ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(a), q) {
                double d = zval_get_double(q);
                if (!(d > 0.0 && d <= 1.0)) {
                    zend_value_error("vio_render_target(): 'rate_map' qualities must be in (0, 1]");
                    RETURN_THROWS();
                }
                dst[(*n)++] = (float)d;
            } ZEND_HASH_FOREACH_END();
        }
        if (is_cube || layers > 1 || depth_only || samples > 1 || attachment_count > 1) {
            zend_value_error("vio_render_target(): 'rate_map' is for plain 2D colour targets (no cube, layers, depth_only, samples or MRT)");
            RETURN_THROWS();
        }
    }

    /* 'storage' => true: every colour attachment is also a compute storage image
     * (vio_render_target_texture() + vio_compute_bind_image), on a depth_only
     * target the depth buffer itself (D32 float, no stencil). Single-sample 2D
     * targets; VIO_FEATURE_RENDER_TARGET_STORAGE (D3D12, Vulkan) resp.
     * VIO_FEATURE_DEPTH_STORAGE (D3D12, device dependent). */
    int storage = 0;
    if ((val = zend_hash_str_find(config_ht, "storage", sizeof("storage") - 1)) != NULL && zend_is_true(val)) {
        vio_feature need = depth_only ? VIO_FEATURE_DEPTH_STORAGE : VIO_FEATURE_RENDER_TARGET_STORAGE;
        if (!ctx->backend->supports_feature || !ctx->backend->supports_feature(need)) {
            php_error_docref(NULL, E_WARNING, "vio_render_target: 'storage' %s targets are not supported on backend '%s' (%s)",
                depth_only ? "depth_only" : "colour", ctx->backend->name,
                depth_only ? "VIO_FEATURE_DEPTH_STORAGE" : "VIO_FEATURE_RENDER_TARGET_STORAGE");
            RETURN_FALSE;
        }
        if (is_cube || layers > 1 || samples > 1 || rate_nx > 0 || (depth_only && mip_levels > 1)) {
            php_error_docref(NULL, E_WARNING, "vio_render_target: 'storage' needs a single-sample 2D target (no cube, layers, samples, rate_map or depth mipmaps)");
            RETURN_FALSE;
        }
        storage = 1;
    }

    /* Create VioRenderTarget object */
    zval rt_zval;
    object_init_ex(&rt_zval, vio_render_target_ce);
    vio_render_target_object *rt = Z_VIO_RENDER_TARGET_P(&rt_zval);
    rt->rate_nx = rate_nx;
    rt->rate_ny = rate_ny;
    memcpy(rt->rate_x, rate_x, sizeof(float) * (size_t)rate_nx);
    memcpy(rt->rate_y, rate_y, sizeof(float) * (size_t)rate_ny);
    rt->physical_width = width;
    rt->physical_height = height;

    rt->width      = width;
    rt->height     = height;
    rt->depth_only = depth_only;
    rt->samples    = samples;   /* backends clamp (and write back) what they can do */
    rt->is_cube    = is_cube;
    rt->layers     = layers;
    rt->mip_levels = mip_levels;
    rt->depth_reduction = depth_reduction;
    rt->storage    = storage;
    rt->backend    = ctx->backend;
    rt->attachment_count = attachment_count;
    memcpy(rt->formats, formats, sizeof(formats));

    /* Every backend builds its resources through the create_render_target slot
     * and sets rt->backend_type. */
    if (ctx->backend->create_render_target) {

        if (ctx->backend->create_render_target(rt, width, height, hdr, depth_only) != 0) {
            zval_ptr_dtor(&rt_zval);
            RETURN_FALSE;
        }
    }
    rt->valid = 1;
    RETURN_COPY_VALUE(&rt_zval);
}

ZEND_FUNCTION(vio_bind_render_target)
{
    zval *ctx_zval;
    zval *rt_zval;
    zend_long face = -1;
    zend_long level = 0;

    ZEND_PARSE_PARAMETERS_START(2, 4)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_OBJECT_OF_CLASS(rt_zval, vio_render_target_ce)
        Z_PARAM_OPTIONAL
        Z_PARAM_LONG(face)
        Z_PARAM_LONG(level)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);

    if (!ctx->initialized) {
        php_error_docref(NULL, E_WARNING, "Context is not initialized");
        return;
    }

    vio_render_target_object *rt = Z_VIO_RENDER_TARGET_P(rt_zval);
    if (!rt->valid) {
        php_error_docref(NULL, E_WARNING, "Render target is not valid");
        return;
    }

    /* Cube RT face bind (vio_render_target(['cube' => true])): face 0..5 =
     * +X,-X,+Y,-Y,+Z,-Z; level selects the mip level. Array RT ('layers' => N):
     * the argument is the layer, 0..N-1. Same persistent-bind semantics as a
     * plain bind. VIO_RT_ALL_LAYERS binds every layer at level 0; a geometry
     * (or, with VIO_FEATURE_VERTEX_LAYER, vertex) stage picks the layer with
     * gl_Layer, and vio_clear clears all of them. */
    if (face == VIO_RT_ALL_LAYERS) {
        if (!rt->is_cube && rt->layers <= 1) {
            php_error_docref(NULL, E_WARNING, "vio_bind_render_target: VIO_RT_ALL_LAYERS requires a cube or array render target");
            return;
        }
        if (level != 0 || !ctx->backend->supports_feature ||
            !ctx->backend->supports_feature(VIO_FEATURE_LAYERED_RENDER) || !ctx->backend->bind_render_target_face) {
            php_error_docref(NULL, E_WARNING, "vio_bind_render_target: layered binds (level 0) are not supported on backend '%s'",
                             ctx->backend->name);
            return;
        }
        if (ctx->backend->bind_render_target_face(rt, VIO_RT_ALL_LAYERS, 0) != 0) {
            php_error_docref(NULL, E_WARNING, "vio_bind_render_target: layered bind failed on backend '%s'", ctx->backend->name);
        }
        return;
    }
    if (face >= 0) {
        if (!rt->is_cube && rt->layers <= 1) {
            php_error_docref(NULL, E_WARNING, "vio_bind_render_target: 'face' requires a cube or array render target");
            return;
        }
        if (face >= vio_rt_layer_count(rt) || level < 0 || level >= rt->mip_levels) {
            php_error_docref(NULL, E_WARNING, "vio_bind_render_target: %s must be 0..%d and level 0..%d",
                             rt->is_cube ? "face" : "layer", vio_rt_layer_count(rt) - 1, rt->mip_levels - 1);
            return;
        }
        if (!ctx->backend->bind_render_target_face ||
            ctx->backend->bind_render_target_face(rt, (int)face, (int)level) != 0) {
            php_error_docref(NULL, E_WARNING, "vio_bind_render_target: face bind failed on backend '%s'",
                             ctx->backend->name);
        }
        return;
    }

    /* Backends with a bind slot (OpenGL, Metal, D3D11, D3D12) handle the
     * in-frame vs. deferred (pre-vio_begin) cases themselves; Vulkan stays
     * inline below. */

    if (ctx->backend->bind_render_target) {
        ctx->backend->bind_render_target(rt);
    }
#ifdef HAVE_VULKAN
    if (rt->backend_type == VIO_RT_BACKEND_VULKAN && vio_vk.initialized) {
        if (vio_vk.in_frame) {
            /* A swapchain pass is open on this frame's command buffer: switch to
             * the offscreen pass now (end swapchain pass -> begin offscreen pass
             * -> RT-extent viewport/scissor -> current_bound_rt = rt). */
            vulkan_record_bind_render_target(rt);
        } else {
            /* Called before vio_begin() (the warm-render "bind then begin"
             * order): no command buffer is recording and no pass is open, so we
             * cannot record the switch yet. Stash it; vio_begin() applies the
             * pending bind once begin_frame() has opened the swapchain pass.
             * Recording nothing here is the strict no-op the normal path relies
             * on — only a non-NULL pending_bound_rt makes vio_begin act. */
            vio_vk.pending_bound_rt = rt;
        }
    }
#endif
}

ZEND_FUNCTION(vio_unbind_render_target)
{
    zval *ctx_zval;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);

    if (!ctx->initialized) {
        php_error_docref(NULL, E_WARNING, "Context is not initialized");
        return;
    }

    if (ctx->backend->unbind_render_target &&
        strcmp(ctx->backend->name, "opengl") == 0) {
        /* For OpenGL the "default" target is the headless FBO when present;
         * otherwise FBO 0 with the current window's framebuffer dimensions. */
        unsigned int default_fbo = ctx->in_frame && ctx->frame_present == VIO_PRESENT_NO ? 0 : ctx->headless_fbo;
        int w = ctx->config.width;
        int h = ctx->config.height;
        if (!default_fbo && ctx->window) {
            vio_plat()->get_framebuffer_size(ctx->window, &w, &h);
        }
        ctx->backend->unbind_render_target(default_fbo, w, h);
    }

    if (ctx->backend->unbind_render_target &&
        (strcmp(ctx->backend->name, "metal") == 0 || strcmp(ctx->backend->name, "d3d11") == 0 ||
         strcmp(ctx->backend->name, "d3d12") == 0)) {
        /* Metal manages its swapchain via CAMetalLayer internally and D3D11 /
         * D3D12 restore their own backbuffer views; the default_fbo/width/
         * height parameters are ignored on these backends. */


        int w = ctx->config.width;
        int h = ctx->config.height;
        if (ctx->window) {
            vio_plat()->get_framebuffer_size(ctx->window, &w, &h);
        }
        ctx->backend->unbind_render_target(0, w, h);
    }

#ifdef HAVE_VULKAN
    if (strcmp(ctx->backend->name, "vulkan") == 0 && vio_vk.initialized) {
        if (vio_vk.in_frame && vio_vk.current_bound_rt) {
            /* In-frame unbind: end the offscreen pass (its finalLayout leaves the
             * color image SHADER_READ_ONLY, so it's immediately samplable) and
             * re-open the swapchain pass with loadOp=LOAD so prior swapchain
             * draws survive and later draws composite on top. */
            vulkan_record_unbind_render_target();
        } else {
            /* Out-of-frame unbind (warm-render "unbind after end"): the command
             * buffer is already submitted, so there is nothing to record. Just
             * drop the tracked / pending binding. Mirrors the d3d12 closed-list
             * branch. */
            vio_vk.pending_bound_rt = NULL;
            vio_vk.current_bound_rt = NULL;
        }
    }
#endif
}

/* Build the full mip chain of a VioTexture, VioCubemap or a render target's
 * colour attachment. Gated on VIO_FEATURE_MIPMAP_GEN. Textures / cubemaps must
 * have been created with 'mipmaps' => true (otherwise there is no mip storage
 * and the call is a no-op returning true). Safe inside a frame. */
ZEND_FUNCTION(vio_generate_mipmaps)
{
    zval *ctx_zval;
    zval *obj_zval;

    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_OBJECT(obj_zval)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    if (!ctx->initialized) {
        php_error_docref(NULL, E_WARNING, "Context is not initialized");
        RETURN_FALSE;
    }
    if (!ctx->backend->generate_mipmaps || !ctx->backend->supports_feature ||
        !ctx->backend->supports_feature(VIO_FEATURE_MIPMAP_GEN)) {
        php_error_docref(NULL, E_NOTICE, "vio_generate_mipmaps: not supported on backend '%s'", ctx->backend->name);
        RETURN_FALSE;
    }

    void *obj = NULL;
    int kind = -1;
    if (instanceof_function(Z_OBJCE_P(obj_zval), vio_render_target_ce)) {
        vio_render_target_object *rt = Z_VIO_RENDER_TARGET_P(obj_zval);
        /* Array targets have no mip chain; a depth target only with 'mipmaps' (A26). */
        if (!rt->valid || rt->layers > 1 || (rt->depth_only && (rt->mip_levels < 2 || rt->is_cube))) RETURN_FALSE;
        obj = rt; kind = 0;
    } else if (instanceof_function(Z_OBJCE_P(obj_zval), vio_texture_ce)) {
        vio_texture_object *t = Z_VIO_TEXTURE_P(obj_zval);
        if (!t->valid) RETURN_FALSE;
        obj = t; kind = 1;
    } else if (instanceof_function(Z_OBJCE_P(obj_zval), vio_cubemap_ce)) {
        vio_cubemap_object *cm = Z_VIO_CUBEMAP_P(obj_zval);
        if (!cm->valid) RETURN_FALSE;
        obj = cm; kind = 2;
    } else {
        zend_argument_type_error(2, "must be of type VioRenderTarget|VioTexture|VioCubemap, %s given",
                                 ZSTR_VAL(Z_OBJCE_P(obj_zval)->name));
        RETURN_THROWS();
    }

    RETURN_BOOL(ctx->backend->generate_mipmaps(obj, kind) == 0);
}

/* The cube render target's colour texture as a bindable VioCubemap (borrowed:
 * the RT keeps ownership; the cubemap object holds at most its own reference
 * on backends with refcounted textures). Cached on the RT object? No — the
 * wrapper is cheap (no GPU allocation) and the caller typically keeps it. */
ZEND_FUNCTION(vio_render_target_cubemap)
{
    zval *rt_zval;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT_OF_CLASS(rt_zval, vio_render_target_ce)
    ZEND_PARSE_PARAMETERS_END();

    vio_render_target_object *rt = Z_VIO_RENDER_TARGET_P(rt_zval);
    if (!rt->valid || !rt->is_cube) {
        php_error_docref(NULL, E_WARNING, "vio_render_target_cubemap: not a valid cube render target");
        RETURN_FALSE;
    }
    if (!rt->backend || !rt->backend->render_target_cubemap) {
        php_error_docref(NULL, E_WARNING, "vio_render_target_cubemap: not supported on this backend");
        RETURN_FALSE;
    }

    zval cm_zval;
    object_init_ex(&cm_zval, vio_cubemap_ce);
    vio_cubemap_object *cm = Z_VIO_CUBEMAP_P(&cm_zval);
    cm->backend = rt->backend;
    if (rt->backend->render_target_cubemap(rt, cm) != 0) {
        zval_ptr_dtor(&cm_zval);
        RETURN_FALSE;
    }
    cm->valid = 1;
    cm->owner = &rt->std;   /* the wrapper points into the target */
    GC_ADDREF(cm->owner);
    RETURN_COPY_VALUE(&cm_zval);
}

/* Sub-region upload into an existing 2D texture (streaming / video / atlas
 * updates without re-creating the texture). pixels is w*h*channels bytes,
 * top-down, tightly packed; x/y/w/h default to the whole texture. */
ZEND_FUNCTION(vio_texture_update)
{
    zval *ctx_zval, *tex_zval;
    char *data; size_t data_len;
    zend_long x = 0, y = 0, w = 0, h = 0;

    ZEND_PARSE_PARAMETERS_START(3, 7)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_OBJECT_OF_CLASS(tex_zval, vio_texture_ce)
        Z_PARAM_STRING(data, data_len)
        Z_PARAM_OPTIONAL
        Z_PARAM_LONG(x)
        Z_PARAM_LONG(y)
        Z_PARAM_LONG(w)
        Z_PARAM_LONG(h)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    vio_texture_object *tex = Z_VIO_TEXTURE_P(tex_zval);
    if (!ctx->initialized || !tex->valid) {
        php_error_docref(NULL, E_WARNING, "vio_texture_update: context or texture not valid");
        RETURN_FALSE;
    }
    if (tex->borrowed || tex->is_3d || tex->is_array || vio_texfmt_is_compressed(tex->format)) {
        php_error_docref(NULL, E_WARNING, "vio_texture_update: render-target, 3D, array and block-compressed textures cannot be updated");
        RETURN_FALSE;
    }
    if (w <= 0) w = tex->width - x;
    if (h <= 0) h = tex->height - y;
    if (x < 0 || y < 0 || w <= 0 || h <= 0 || x + w > tex->width || y + h > tex->height) {
        php_error_docref(NULL, E_WARNING, "vio_texture_update: region %ld,%ld %ldx%ld exceeds texture %dx%d",
                         (long)x, (long)y, (long)w, (long)h, tex->width, tex->height);
        RETURN_FALSE;
    }
    int bpp = tex->channels == 1 ? 1 : 4;
    if (data_len < (size_t)(w * h * bpp)) {
        php_error_docref(NULL, E_WARNING, "vio_texture_update: data is %zu bytes but the region needs %zu",
                         data_len, (size_t)(w * h * bpp));
        RETURN_FALSE;
    }
    if (!ctx->backend->update_texture) {
        php_error_docref(NULL, E_NOTICE, "vio_texture_update: not supported on backend '%s'", ctx->backend->name);
        RETURN_FALSE;
    }
    RETURN_BOOL(ctx->backend->update_texture(tex, data, (int)x, (int)y, (int)w, (int)h) == 0);
}

/* CPU readback of a render target (colour, or depth as a grey ramp for
 * depth-only targets) — top-down RGBA8, width*height*4 bytes. Works mid-frame.
 * Every backend routes through the read_render_target slot. */

ZEND_FUNCTION(vio_read_render_target)
{
    zval *rt_zval;
    zend_long face = -1;
    zend_long attachment = 0;
    HashTable *options = NULL;

    ZEND_PARSE_PARAMETERS_START(1, 4)
        Z_PARAM_OBJECT_OF_CLASS(rt_zval, vio_render_target_ce)
        Z_PARAM_OPTIONAL
        Z_PARAM_LONG(face)
        Z_PARAM_LONG(attachment)
        Z_PARAM_ARRAY_HT_OR_NULL(options)
    ZEND_PARSE_PARAMETERS_END();

    /* 'raw' => true: the texels in the attachment's own format (RGBA16F halves,
     * R32F floats, packed R11G11B10F / RGB10A2, ...) instead of clamped RGBA8 -
     * motion vectors and history buffers compared bit for bit. */
    int raw = 0;
    if (options) {
        zval *rz = zend_hash_str_find(options, "raw", sizeof("raw") - 1);
        raw = rz && zend_is_true(rz);
    }

    vio_render_target_object *rt = Z_VIO_RENDER_TARGET_P(rt_zval);
    if (!rt->valid || !rt->backend) {
        php_error_docref(NULL, E_WARNING, "vio_read_render_target: render target is not valid");
        RETURN_FALSE;
    }
    if (face >= 0 && ((!rt->is_cube && rt->layers <= 1) || face >= vio_rt_layer_count(rt))) {
        php_error_docref(NULL, E_WARNING, "vio_read_render_target: face / layer must be 0..%d on a cube or array render target",
                         vio_rt_layer_count(rt) - 1);
        RETURN_FALSE;
    }
    int rt_attachments = rt->attachment_count > 0 ? rt->attachment_count : 1;
    if (attachment < 0 || attachment >= rt_attachments) {
        php_error_docref(NULL, E_WARNING, "vio_read_render_target: attachment must be 0..%d", rt_attachments - 1);
        RETURN_FALSE;
    }

    if (raw && rt->depth_only) {
        php_error_docref(NULL, E_WARNING, "vio_read_render_target: 'raw' reads colour attachments (a depth_only target has none)");
        RETURN_FALSE;
    }

    size_t size = (size_t)rt->width * rt->height * (raw ? (size_t)vio_rt_format_bpp(rt->formats[attachment]) : 4);
    zend_string *buf = zend_string_alloc(size, 0);
    ZSTR_VAL(buf)[size] = '\0';

    if (rt->backend->read_render_target) {
        rt->read_raw = raw;
        int rc = rt->backend->read_render_target(rt, (int)face, (int)attachment, ZSTR_VAL(buf));
        rt->read_raw = 0;
        if (rc == 0) {
            RETURN_NEW_STR(buf);
        }
        zend_string_release(buf);
        php_error_docref(NULL, E_WARNING, "vio_read_render_target: readback failed");
        RETURN_FALSE;
    }

    zend_string_release(buf);
    php_error_docref(NULL, E_WARNING, "vio_read_render_target: not supported on backend '%s'", rt->backend->name);
    RETURN_FALSE;
}

ZEND_FUNCTION(vio_render_target_size)
{
    zval *rt_zval;

    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT_OF_CLASS(rt_zval, vio_render_target_ce)
    ZEND_PARSE_PARAMETERS_END();

    vio_render_target_object *rt = Z_VIO_RENDER_TARGET_P(rt_zval);
    array_init(return_value);
    add_assoc_long(return_value, "width", rt->width);
    add_assoc_long(return_value, "height", rt->height);
    add_assoc_long(return_value, "physical_width", rt->rate_active ? rt->physical_width : rt->width);
    add_assoc_long(return_value, "physical_height", rt->rate_active ? rt->physical_height : rt->height);
    add_assoc_bool(return_value, "rate_map", rt->rate_active);
}

ZEND_FUNCTION(vio_render_target_texture)
{
    zval *rt_zval;
    zend_long attachment = 0;

    ZEND_PARSE_PARAMETERS_START(1, 2)
        Z_PARAM_OBJECT_OF_CLASS(rt_zval, vio_render_target_ce)
        Z_PARAM_OPTIONAL
        Z_PARAM_LONG(attachment)
    ZEND_PARSE_PARAMETERS_END();

    vio_render_target_object *rt = Z_VIO_RENDER_TARGET_P(rt_zval);

    if (!rt->valid) {
        php_error_docref(NULL, E_WARNING, "Render target is not valid");
        RETURN_FALSE;
    }
    int rt_attachments = rt->attachment_count > 0 ? rt->attachment_count : 1;
    /* VIO_RT_DEPTH: the depth attachment. On a depth_only target that is what
     * attachment 0 already is; on a colour target it needs
     * VIO_FEATURE_RENDER_TARGET_DEPTH_SAMPLE and a single-sample plain 2D target
     * (a multisampled, layered or rate-mapped depth has no samplable twin). */
    int want_depth = rt->depth_only || attachment == VIO_RT_DEPTH;
    if (attachment != VIO_RT_DEPTH &&
        (attachment < 0 || attachment >= rt_attachments || (rt->depth_only && attachment != 0))) {
        php_error_docref(NULL, E_WARNING, "vio_render_target_texture: attachment must be 0..%d or VIO_RT_DEPTH", rt_attachments - 1);
        RETURN_FALSE;
    }
    if (want_depth && !rt->depth_only) {
        if (!rt->backend || !rt->backend->supports_feature ||
            !rt->backend->supports_feature(VIO_FEATURE_RENDER_TARGET_DEPTH_SAMPLE)) {
            php_error_docref(NULL, E_WARNING, "vio_render_target_texture: sampling the depth of a colour target is not supported on backend '%s' (VIO_FEATURE_RENDER_TARGET_DEPTH_SAMPLE)",
                             rt->backend ? rt->backend->name : "?");
            RETURN_FALSE;
        }
        if (rt->samples > 1 || rt->is_cube || rt->layers > 1 || rt->rate_active) {
            php_error_docref(NULL, E_WARNING, "vio_render_target_texture: VIO_RT_DEPTH needs a single-sample 2D target (no 'samples', 'cube', 'layers' or active 'rate_map')");
            RETURN_FALSE;
        }
    }
    int att = want_depth ? 0 : (int)attachment;   /* MRT colour attachment index (0 == the legacy scalar fields) */
    if (rt->is_cube) {
        php_error_docref(NULL, E_WARNING, "vio_render_target_texture: sample a cube target through vio_render_target_cubemap()");
        RETURN_FALSE;
    }

    /* Create a VioTexture that references the render target's depth or color texture */
    zval tex_zval;
    object_init_ex(&tex_zval, vio_texture_ce);
    vio_texture_object *tex = Z_VIO_TEXTURE_P(&tex_zval);
    tex->backend = rt->backend;

    tex->width    = rt->width;
    tex->height   = rt->height;
    tex->channels = want_depth ? 1 : 4;
    tex->filter   = VIO_FILTER_NEAREST;
    tex->wrap     = VIO_WRAP_CLAMP;
    tex->layers   = rt->layers > 1 ? rt->layers : 1;
    tex->is_array = rt->layers > 1;   /* sampler2DArray; the backend views below are arrays too */

    /* The depth texture for depth-only targets and VIO_RT_DEPTH, colour otherwise */
    tex->texture_id = want_depth ? rt->depth_texture : (att == 0 ? rt->color_texture : rt->color_textures[att]);
    tex->valid    = 1;
    tex->borrowed = 1;  /* GL resource owned by render target, don't double-delete */
    /* The backend wrappers below die with the target, and the pending-bind table
     * can hold this object past the last PHP reference to the target. */
    tex->owner = &rt->std;
    GC_ADDREF(tex->owner);
    /* vio_compute_bind_image accepts it: colour of a 'storage' target, or the
     * depth of a 'storage' depth_only target. */
    tex->storage  = rt->storage && (!want_depth || rt->depth_only);

#ifdef HAVE_D3D11
    /* For D3D11: hand out a cached backend-texture wrapper owned by the
     * render target. Building a fresh wrapper on every call was the
     * original implementation but it leaked one vio_d3d11_texture, one
     * sampler state and one SRV AddRef per frame whenever the offscreen
     * blit path queried the texture — within a few frames the renderer
     * starved D3D11's sampler-state pool (cap: 4096) and the third
     * vio_render_target_texture call started returning garbage SRV
     * handles, which crashed the next sampler bind. */
    if (rt->backend_type == VIO_RT_BACKEND_D3D11 && vio_d3d11.initialized) {
        vio_d3d11_texture **cache_slot = want_depth
            ? (vio_d3d11_texture **)&rt->d3d11_depth_backend_texture
            : (att == 0 ? (vio_d3d11_texture **)&rt->d3d11_color_backend_texture
                        : (vio_d3d11_texture **)&rt->d3d11_color_backend_textures[att]);

        if (*cache_slot == NULL) {
            ID3D11ShaderResourceView *srv = want_depth
                ? (ID3D11ShaderResourceView *)rt->d3d11_depth_srv
                : (att == 0 ? (ID3D11ShaderResourceView *)rt->d3d11_color_srv
                            : (ID3D11ShaderResourceView *)rt->d3d11_color_srvs[att]);
            if (srv) {
                vio_d3d11_texture *d3d_tex = calloc(1, sizeof(vio_d3d11_texture));
                d3d_tex->texture = NULL;  /* owned by render target */
                d3d_tex->srv = srv;       /* borrowed — RT owns the lifetime */
                d3d_tex->width = rt->width;
                d3d_tex->height = rt->height;

                if (want_depth) {
                    /* Regular sampler for sampler2D + texture() (manual shadow comparison) */
                    D3D11_SAMPLER_DESC sampler_desc = {0};
                    sampler_desc.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
                    sampler_desc.AddressU = D3D11_TEXTURE_ADDRESS_BORDER;
                    sampler_desc.AddressV = D3D11_TEXTURE_ADDRESS_BORDER;
                    sampler_desc.AddressW = D3D11_TEXTURE_ADDRESS_BORDER;
                    sampler_desc.MaxAnisotropy = 1;
                    sampler_desc.MaxLOD = D3D11_FLOAT32_MAX;
                    sampler_desc.BorderColor[0] = 1.0f;
                    sampler_desc.BorderColor[1] = 1.0f;
                    sampler_desc.BorderColor[2] = 1.0f;
                    sampler_desc.BorderColor[3] = 1.0f;
                    ID3D11Device_CreateSamplerState(vio_d3d11.device, &sampler_desc, &d3d_tex->sampler);

                    /* Comparison sampler for sampler2DShadow + SampleCmp (hardware PCF) */
                    D3D11_SAMPLER_DESC cmp_desc = sampler_desc;
                    cmp_desc.Filter = D3D11_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;
                    cmp_desc.ComparisonFunc = D3D11_COMPARISON_LESS_EQUAL;
                    ID3D11Device_CreateSamplerState(vio_d3d11.device, &cmp_desc, &d3d_tex->sampler_cmp);
                    d3d_tex->is_depth = 1;
                } else {
                    /* Linear clamp sampler for color texture sampling */
                    D3D11_SAMPLER_DESC sampler_desc = {0};
                    sampler_desc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
                    sampler_desc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
                    sampler_desc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
                    sampler_desc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
                    sampler_desc.MaxAnisotropy = 1;
                    sampler_desc.MaxLOD = D3D11_FLOAT32_MAX;
                    ID3D11Device_CreateSamplerState(vio_d3d11.device, &sampler_desc, &d3d_tex->sampler);
                }

                *cache_slot = d3d_tex;
            }
        }

        if (*cache_slot != NULL) {
            tex->backend_texture = *cache_slot;
            tex->borrowed = 1; /* the cache slot owns the wrapper; don't free in tex dtor */
        }
    }
#endif

#ifdef HAVE_D3D12
    /* For D3D12: use pre-created SRV from render target (allocated once at RT creation) */
    /* Same cache-the-wrapper rationale as the D3D11 branch above: building
     * a fresh vio_d3d12_texture every frame leaks the struct and inflates
     * the descriptor-table churn. The wrapper has no heap-owned resources
     * here (the SRV descriptors are owned by the RT), so the cached
     * wrapper is freed in the RT's free handler alongside its descriptors. */
    if (rt->backend_type == VIO_RT_BACKEND_D3D12 && vio_d3d12.initialized) {
        vio_d3d12_texture **cache_slot = want_depth
            ? (vio_d3d12_texture **)&rt->d3d12_depth_backend_texture
            : (att == 0 ? (vio_d3d12_texture **)&rt->d3d12_color_backend_texture
                        : (vio_d3d12_texture **)&rt->d3d12_color_backend_textures[att]);
        uint64_t color_srv_gpu = att == 0 ? rt->d3d12_color_srv_gpu : rt->d3d12_color_srv_gpus[att];
        uint64_t color_srv_cpu = att == 0 ? rt->d3d12_color_srv_cpu : rt->d3d12_color_srv_cpus[att];

        if (*cache_slot == NULL) {
            if (want_depth && rt->d3d12_depth_srv_gpu) {
                vio_d3d12_texture *d3d_tex = calloc(1, sizeof(vio_d3d12_texture));
                d3d_tex->resource = NULL;
                d3d_tex->width = rt->width;
                d3d_tex->height = rt->height;
                d3d_tex->srv_gpu.ptr = rt->d3d12_depth_srv_gpu;
                d3d_tex->srv_cpu.ptr = rt->d3d12_depth_srv_cpu;
                /* Manual-compare depth reads sample POINT / CLAMP (D3D11 uses
                 * POINT / BORDER-white; hardware PCF goes through the static
                 * comparison samplers s8+ regardless). */
                d3d_tex->sampler_index = vio_d3d12_sampler_combo(VIO_FILTER_NEAREST, VIO_WRAP_CLAMP, 1);
                if (rt->storage && rt->depth_only) {
                    d3d_tex->rt_owner = rt;
                    d3d_tex->rt_attachment = -1;   /* the depth buffer */
                }
                *cache_slot = d3d_tex;
            } else if (!want_depth && color_srv_gpu) {
                vio_d3d12_texture *d3d_tex = calloc(1, sizeof(vio_d3d12_texture));
                d3d_tex->resource = NULL;
                d3d_tex->width = rt->width;
                d3d_tex->height = rt->height;
                d3d_tex->srv_gpu.ptr = color_srv_gpu;
                d3d_tex->srv_cpu.ptr = color_srv_cpu;
                /* Colour attachments sample LINEAR / CLAMP like D3D11 + GL. */
                d3d_tex->sampler_index = vio_d3d12_sampler_combo(VIO_FILTER_LINEAR, VIO_WRAP_CLAMP, 1);
                d3d_tex->rt_owner = rt;            /* storage image binds resolve the resource / state here */
                d3d_tex->rt_attachment = att;
                *cache_slot = d3d_tex;
            }
        }

        if (*cache_slot != NULL) {
            tex->backend_texture = *cache_slot;
            tex->borrowed = 1;
        }
    }
#endif

#ifdef HAVE_METAL
    /* For Metal: register the RT's MTLTexture into the texture registry so the
     * 2D batch can bind it via texture_id, then store that id on the texture
     * wrapper. The slot belongs to this object and is freed with it
     * (metal_destroy_texture_obj); the actual MTLTexture lifetime stays with the
     * RT (CFBridgingRelease in destroy). */
    if (rt->backend_type == VIO_RT_BACKEND_METAL) {
        void *cf_tex = want_depth ? rt->metal_depth_texture
                     : (att == 0 ? rt->metal_color_texture : rt->metal_color_textures[att]);
        if (cf_tex) {
            tex->texture_id = vio_metal_register_external_texture(cf_tex);
            tex->borrowed = 1;

            /* 3D sampling path: cached wrapper owned by the RT, built once
             * (same rationale as the D3D11 cache — a wrapper per call leaked). */
            void **cache_slot = want_depth ? &rt->metal_depth_backend_texture
                              : (att == 0 ? &rt->metal_color_backend_texture
                                          : &rt->metal_color_backend_textures[att]);
            if (*cache_slot == NULL) {
                *cache_slot = vio_metal_wrap_rt_texture(cf_tex, want_depth);
            }
            tex->backend_texture = *cache_slot;
        }
    }
#endif

#ifdef HAVE_VULKAN
    /* For Vulkan: hand out a vio_vulkan_texture wrapper around the RT's color
     * view + sampler, cached on the RT (built once, reused every call) — the
     * same cache-the-wrapper rationale as the D3D11/D3D12 branches (a fresh
     * wrapper per call would leak a struct per frame). The 2D flush textured
     * path reads wrapper->view + wrapper->sampler and allocates a per-frame
     * combined-image-sampler descriptor from the 2D pool ring, so no persistent
     * descriptor set is needed here (the per-frame ring already handles the
     * in-flight hazard correctly).
     *
     * The wrapper BORROWS the RT-owned view+sampler (it must NOT add itself to
     * vio_vk.live_textures and must NOT free those handles), and the RT's free
     * handler (vulkan_destroy_render_target) frees the cached struct. To stop
     * the returned VioTexture's free handler from running vulkan_destroy_texture
     * on the borrowed handles, we leave tex->backend = NULL (the texture free
     * handler short-circuits when backend is NULL) and mark it borrowed. */
    if (rt->backend_type == VIO_RT_BACKEND_VULKAN && vio_vk.initialized) {
        void *wrapper = vulkan_rt_sampling_texture(rt, want_depth ? VIO_RT_DEPTH : att);   /* colour attachment att, or the depth */
        if (wrapper) {
            tex->backend_texture = wrapper;
            tex->backend         = NULL; /* the RT owns the wrapper and its handles */
            tex->borrowed        = 1;
        }
    }
#endif

    /* A colour target's depth the backend could not wrap (no SRV / view for it)
     * is an error, not an unbound texture. */
    if (want_depth && !rt->depth_only && !tex->backend_texture &&
        !(rt->backend_type == VIO_RT_BACKEND_OPENGL && tex->texture_id)) {
        zval_ptr_dtor(&tex_zval);
        php_error_docref(NULL, E_WARNING, "vio_render_target_texture: the depth of this target is not samplable on backend '%s'",
                         rt->backend ? rt->backend->name : "?");
        RETURN_FALSE;
    }
    RETURN_COPY_VALUE(&tex_zval);
}

ZEND_FUNCTION(vio_cubemap)
{
    zval *ctx_zval;
    HashTable *config_ht;

    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_ARRAY_HT(config_ht)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);

    if (!ctx->initialized) {
        php_error_docref(NULL, E_WARNING, "Context is not initialized");
        RETURN_FALSE;
    }

    zval *faces_zval = zend_hash_str_find(config_ht, "faces", sizeof("faces") - 1);
    zval *pixels_zval = zend_hash_str_find(config_ht, "pixels", sizeof("pixels") - 1);

    /* Create VioCubemap object */
    zval cm_zval;
    object_init_ex(&cm_zval, vio_cubemap_ce);
    vio_cubemap_object *cm = Z_VIO_CUBEMAP_P(&cm_zval);
    cm->backend = ctx->backend;
    {
        /* 'mipmaps' => true builds the full chain at upload (trilinear sampler,
         * textureLod usable). Honoured by the vtable path (OpenGL / Metal). */
        zval *mm = zend_hash_str_find(config_ht, "mipmaps", sizeof("mipmaps") - 1);
        cm->mipmaps = (mm && zend_is_true(mm)) ? 1 : 0;
    }

    /* Every backend with an upload_cubemap slot (OpenGL, Metal, D3D11, D3D12). */
    int cm_is_metal = strcmp(ctx->backend->name, "metal") == 0;
    if (ctx->backend->upload_cubemap) {
        /* 'faces' entries are file paths, or raw RGBA8 strings of
         * 'width' x 'height' x 4 bytes when both keys are given. */
        zval *raw_w_zv = zend_hash_str_find(config_ht, "width", sizeof("width") - 1);
        zval *raw_h_zv = zend_hash_str_find(config_ht, "height", sizeof("height") - 1);
        zend_long raw_w = raw_w_zv ? zval_get_long(raw_w_zv) : 0, raw_h = raw_h_zv ? zval_get_long(raw_h_zv) : 0;

        /* Marshal source data: 6 RGBA8 buffers of (face_w, face_h). The
         * vtable assumes uniform face dimensions — file-based loads use
         * the first face's size, pixel-based reads w/h from config. */
        unsigned char *owned[6] = {NULL};
        int  owned_kind[6] = {0};  /* 0=none, 1=stbi, 2=emalloc */
        const void *faces[6] = {NULL};
        int face_w = 0, face_h = 0;
        int ok = 1;

        if (faces_zval && Z_TYPE_P(faces_zval) == IS_ARRAY) {
            HashTable *faces_ht = Z_ARRVAL_P(faces_zval);
            if (zend_hash_num_elements(faces_ht) != 6) {
                php_error_docref(NULL, E_WARNING, "cubemap 'faces' must have exactly 6 entries");
                ok = 0;
            }
            int face_idx = 0;
            zval *face_path;
            if (ok) ZEND_HASH_FOREACH_VAL(faces_ht, face_path) {
                if (Z_TYPE_P(face_path) != IS_STRING) {
                    php_error_docref(NULL, E_WARNING, "cubemap face %d must be a string path", face_idx);
                    ok = 0;
                    break;
                }
                if (raw_w > 0 && raw_h > 0 && Z_STRLEN_P(face_path) == (size_t)raw_w * (size_t)raw_h * 4) {
                    if (face_idx == 0) { face_w = (int)raw_w; face_h = (int)raw_h; cm->resolution = (int)raw_w; }
                    faces[face_idx] = Z_STRVAL_P(face_path);
                    face_idx++;
                    continue;
                }
                int w, h, ch;
                unsigned char *data = vio_image_load(Z_STRVAL_P(face_path), &w, &h, &ch, 4);
                if (!data) {
                    php_error_docref(NULL, E_WARNING, "Failed to load cubemap face %d: %s",
                        face_idx, vio_image_failure_reason());
                    ok = 0;
                    break;
                }
                if (face_idx == 0) { face_w = w; face_h = h; cm->resolution = w; }
                owned[face_idx] = data;
                owned_kind[face_idx] = 1;
                faces[face_idx] = data;
                face_idx++;
            } ZEND_HASH_FOREACH_END();
        } else if (pixels_zval && Z_TYPE_P(pixels_zval) == IS_ARRAY) {
            zval *width_zval = zend_hash_str_find(config_ht, "width", sizeof("width") - 1);
            zval *height_zval = zend_hash_str_find(config_ht, "height", sizeof("height") - 1);
            HashTable *pixels_ht = Z_ARRVAL_P(pixels_zval);

            if (!width_zval || !height_zval) {
                php_error_docref(NULL, E_WARNING, "cubemap with 'pixels' requires 'width' and 'height'");
                ok = 0;
            } else if (zend_hash_num_elements(pixels_ht) != 6) {
                php_error_docref(NULL, E_WARNING, "cubemap 'pixels' must have exactly 6 face arrays");
                ok = 0;
            } else {
                face_w = (int)zval_get_long(width_zval);
                face_h = (int)zval_get_long(height_zval);
                cm->resolution = face_w;
                size_t face_size = (size_t)face_w * (size_t)face_h * 4;
                int face_idx = 0;
                zval *face_arr;
                ZEND_HASH_FOREACH_VAL(pixels_ht, face_arr) {
                    if (Z_TYPE_P(face_arr) != IS_ARRAY) {
                        php_error_docref(NULL, E_WARNING, "cubemap pixel face %d must be an array", face_idx);
                        ok = 0;
                        break;
                    }
                    unsigned char *buf = emalloc(face_size);
                    size_t j = 0;
                    zval *pixel_val;
                    ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(face_arr), pixel_val) {
                        if (j >= face_size) break;
                        buf[j++] = (unsigned char)zval_get_long(pixel_val);
                    } ZEND_HASH_FOREACH_END();
                    while (j < face_size) buf[j++] = 0;  /* zero-fill short faces */

                    owned[face_idx] = buf;
                    owned_kind[face_idx] = 2;
                    faces[face_idx] = buf;
                    face_idx++;
                } ZEND_HASH_FOREACH_END();
            }
        } else {
            php_error_docref(NULL, E_WARNING, "vio_cubemap requires 'faces' or 'pixels' array");
            ok = 0;
        }

        if (ok) {
            if (ctx->backend->upload_cubemap(cm, face_w, face_h, faces) != 0) {
                ok = 0;
            } else if (!cm_is_metal) {
                cm->backend_type = 1;  /* VIO_CM_BACKEND_OPENGL — Metal sets 4 itself; see vio_cubemap.h */
            }
        }

        for (int i = 0; i < 6; i++) {
            if (owned_kind[i] == 1) vio_image_free(owned[i]);
            else if (owned_kind[i] == 2) efree(owned[i]);
        }

        if (!ok) {
            zval_ptr_dtor(&cm_zval);
            RETURN_FALSE;
        }
    }

    cm->valid = 1;
    RETURN_COPY_VALUE(&cm_zval);
}

ZEND_FUNCTION(vio_bind_cubemap)
{
    zval *ctx_zval;
    zval *cm_zval;
    zend_long slot = 0;

    ZEND_PARSE_PARAMETERS_START(2, 3)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_OBJECT_OF_CLASS(cm_zval, vio_cubemap_ce)
        Z_PARAM_OPTIONAL
        Z_PARAM_LONG(slot)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);

    if (!ctx->initialized || !ctx->in_frame) {
        php_error_docref(NULL, E_WARNING, "Must call vio_bind_cubemap between vio_begin and vio_end");
        return;
    }

    vio_cubemap_object *cm = Z_VIO_CUBEMAP_P(cm_zval);
    if (!cm->valid) {
        php_error_docref(NULL, E_WARNING, "Cubemap is not valid");
        return;
    }

    if (strcmp(ctx->backend->name, "opengl") == 0) {
        if (ctx->backend->bind_cubemap_id) {
            ctx->backend->bind_cubemap_id(cm->texture_id, (int)slot);
        }
        return;
    }
    /* Typed-register backends: resolved at draw time, see vio_flush_pending_textures. */
    vio_pending_texture_set(ctx, slot, 2, cm);
}

static void vio_bind_cubemap_now(vio_context_object *ctx, vio_cubemap_object *cm, zend_long slot, int sidx)
{
    (void)ctx; (void)cm; (void)slot;
    if (ctx->backend->bind_cubemap) {   /* Vulkan */
        /* The backend takes the shader's sampler index like bind_texture does
         * (vio_bind_texture_now), not the GL unit: a cube on any unit but the
         * one that happens to equal its sampler index read nothing. */
        int sampler_idx = (int)slot;
        if (ctx->bound_shader_object) {
            vio_shader_object *sh = (vio_shader_object *)ctx->bound_shader_object;
            if (vio_unit_sampler(sh, slot, sidx) >= 0) sampler_idx = vio_unit_sampler(sh, slot, sidx);
        }
        ctx->backend->bind_cubemap(cm, sampler_idx);
        return;
    }
#ifdef HAVE_D3D11
    if (strcmp(ctx->backend->name, "d3d11") == 0 && vio_d3d11.initialized &&
        cm->d3d11_srv && cm->d3d11_sampler) {
        int hlsl_slot = (int)slot;
        if (ctx->bound_shader_object) {
            vio_shader_object *sh = (vio_shader_object *)ctx->bound_shader_object;
            if (vio_unit_sampler(sh, slot, sidx) >= 0) hlsl_slot = vio_unit_sampler(sh, slot, sidx);
        }
        ID3D11ShaderResourceView *srv = (ID3D11ShaderResourceView *)cm->d3d11_srv;
        ID3D11SamplerState *sampler = (ID3D11SamplerState *)cm->d3d11_sampler;
        /* samplerCubeShadow on a depth cube: the comparison sampler, chosen
         * from the shader's sampler type like vio_bind_texture_now does. */
        if (cm->d3d11_sampler_cmp && ctx->bound_shader_object) {
            vio_shader_object *sh = (vio_shader_object *)ctx->bound_shader_object;
            int idx = vio_unit_sampler(sh, slot, sidx);
            if (idx >= 0 && idx < sh->sampler_count && sh->sampler_is_depth[idx]) {
                sampler = (ID3D11SamplerState *)cm->d3d11_sampler_cmp;
            }
        }
        ID3D11DeviceContext_PSSetShaderResources(vio_d3d11.context, (UINT)hlsl_slot, 1, &srv);
        ID3D11DeviceContext_PSSetSamplers(vio_d3d11.context, (UINT)hlsl_slot, 1, &sampler);
    }
#endif

#ifdef HAVE_D3D12
    if (strcmp(ctx->backend->name, "d3d12") == 0 && vio_d3d12.initialized &&
        cm->d3d12_srv_gpu) {
        int hlsl_slot = (int)slot;
        int cube_compare = 0;
        if (ctx->bound_shader_object) {
            /* Same register recomputation as vio_bind_texture_now (one sequence 0..). */
            vio_shader_object *sh = (vio_shader_object *)ctx->bound_shader_object;
            int idx = vio_unit_sampler(sh, slot, sidx);
            if (idx >= 0) hlsl_slot = idx < sh->sampler_count ? sh->sampler_hlsl_reg[idx] : idx;
            if (idx >= 0 && idx < sh->sampler_count && sh->sampler_is_depth[idx]) cube_compare = 1;
        }
        if (hlsl_slot < 0 || hlsl_slot >= vio_d3d12.units) return;
        D3D12_CPU_DESCRIPTOR_HANDLE srv_cpu;
        srv_cpu.ptr = cm->d3d12_srv_cpu;
        /* Cubemaps sample LINEAR / CLAMP (trilinear when mipmapped) like on
         * D3D11 / OpenGL. */
        vio_d3d12_bind_srv_slot(srv_cpu, hlsl_slot, cube_compare ? VIO_D3D12_SAMPLER_COMBO_COMPARE
                                : vio_d3d12_sampler_combo(VIO_FILTER_LINEAR, VIO_WRAP_CLAMP, 1));
    }
#endif

#ifdef HAVE_METAL
    if (strcmp(ctx->backend->name, "metal") == 0 && cm->metal_texture) {
        int msl_slot = (int)slot;
        if (ctx->bound_shader_object) {
            vio_shader_object *sh = (vio_shader_object *)ctx->bound_shader_object;
            if (vio_unit_sampler(sh, slot, sidx) >= 0) msl_slot = vio_unit_sampler(sh, slot, sidx);
        }
        vio_metal_bind_cubemap(cm, msl_slot);
    }
#endif
}

/* Logical pixels (what vio_window_size reports) to the platform's screen
 * coordinates. Headless windows are 1:1.
 *
 *   logical = framebuffer / contentScale          (vio_window_size)
 *   screen  = logical * contentScale * (screen / framebuffer)
 *
 * The trailing ratio is what keeps this right everywhere rather than only
 * where it was written. Windows and X11 hand out screen coordinates in
 * physical pixels, so the ratio is 1 and the factor is the content scale;
 * macOS hands out points against a 2x framebuffer, so the ratio is 0.5, the
 * factor cancels to 1, and the request passes through untouched. Without the
 * conversion a request for 1920x1080 on a 1.5x display read back as 1280x720. */
static void vio_ctx_screen_factor(vio_context_object *ctx, float *fx, float *fy)
{
    *fx = *fy = 1.0f;
    if (!ctx->window || ctx->config.headless) return;
    int fb_w = 0, fb_h = 0, scr_w = 0, scr_h = 0;
    float sx = 1.0f, sy = 1.0f;
    vio_plat()->get_framebuffer_size(ctx->window, &fb_w, &fb_h);
    vio_plat()->get_window_size(ctx->window, &scr_w, &scr_h);
    vio_window_content_scale(ctx->window, &sx, &sy);
    if (sx <= 0.0f) sx = 1.0f;
    if (sy <= 0.0f) sy = 1.0f;
    *fx = sx * ((fb_w > 0 && scr_w > 0) ? (float)scr_w / (float)fb_w : 1.0f);
    *fy = sy * ((fb_h > 0 && scr_h > 0) ? (float)scr_h / (float)fb_h : 1.0f);
}

static int vio_ctx_to_screen(int v, float f)
{
    return v <= 0 ? -1 : (int)((float)v * f + 0.5f);
}

ZEND_FUNCTION(vio_set_window_size)
{
    zval *ctx_zval;
    zend_long width, height;

    ZEND_PARSE_PARAMETERS_START(3, 3)
        Z_PARAM_OBJECT(ctx_zval)
        Z_PARAM_LONG(width)
        Z_PARAM_LONG(height)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = vio_ctx_target(ctx_zval, 1);
    if (!ctx) RETURN_THROWS();

    if (!ctx->initialized) {
        php_error_docref(NULL, E_WARNING, "Context is not initialized");
        return;
    }

    /* vio_set_window_size_limits */
    if (ctx->size_min_w > 0 && width  < ctx->size_min_w) width  = ctx->size_min_w;
    if (ctx->size_min_h > 0 && height < ctx->size_min_h) height = ctx->size_min_h;
    if (ctx->size_max_w > 0 && width  > ctx->size_max_w) width  = ctx->size_max_w;
    if (ctx->size_max_h > 0 && height > ctx->size_max_h) height = ctx->size_max_h;

    if (ctx->window) {
        float fx, fy;
        vio_ctx_screen_factor(ctx, &fx, &fy);
        vio_plat()->set_window_size(ctx->window, (int)((float)width * fx + 0.5f), (int)((float)height * fy + 0.5f));
    }

    /* Store the logical size: vio_window_size falls back to it when there is no
     * window, so it has to stay in the same space. */
    ctx->config.width  = (int)width;
    ctx->config.height = (int)height;
}

/* ── Desktop window details (DESKTOP-APP-PLAN Phase 1) ─────────────── */

/* A slot that depends on the session: set and available right now. */
static int vio_plat_can(const void *slot, int feature)
{
    return slot && (!vio_plat()->available || vio_plat()->available(feature));
}

#define VIO_PLAT_CALL(ctx, slot, ...) \
    ((ctx)->window && vio_plat()->slot ? vio_plat()->slot((ctx)->window, __VA_ARGS__) != 0 : 0)

ZEND_FUNCTION(vio_platform_info)
{
    ZEND_PARSE_PARAMETERS_NONE();
    const vio_platform *p = vio_plat();
    array_init(return_value);
    add_assoc_string(return_value, "name", (char *)p->name);
    add_assoc_bool(return_value, "wait_events", p->wait_events != NULL);
    add_assoc_bool(return_value, "cursor_shapes", p->set_cursor_shape != NULL);
    add_assoc_bool(return_value, "custom_cursor", p->set_cursor_image != NULL);
    add_assoc_bool(return_value, "window_icon", p->set_window_icon != NULL);
    add_assoc_bool(return_value, "size_limits", p->set_size_limits != NULL);
    add_assoc_bool(return_value, "aspect_ratio", p->set_aspect_ratio != NULL);
    add_assoc_bool(return_value, "floating", p->set_floating != NULL);
    add_assoc_bool(return_value, "opacity", p->set_opacity != NULL);
    add_assoc_bool(return_value, "open_url", p->open_url != NULL);
    add_assoc_bool(return_value, "reveal_file", p->reveal_file != NULL);
    add_assoc_bool(return_value, "file_drop", p->accepts_drops != 0);
    add_assoc_bool(return_value, "file_dialog", vio_plat_can((const void *)p->file_dialog, VIO_PLATFORM_FEATURE_FILE_DIALOG));
    /* every platform with a file dialog can label its accept button */
    add_assoc_bool(return_value, "file_dialog_button_label", vio_plat_can((const void *)p->file_dialog, VIO_PLATFORM_FEATURE_FILE_DIALOG));
    add_assoc_bool(return_value, "message_box", p->message_box != NULL);
    add_assoc_bool(return_value, "menu_bar", p->set_menu_bar != NULL);
    add_assoc_bool(return_value, "popup_menu", p->popup_menu != NULL);
    add_assoc_bool(return_value, "notifications", vio_plat_can((const void *)p->notify, VIO_PLATFORM_FEATURE_NOTIFICATIONS));
    add_assoc_bool(return_value, "progress", vio_plat_can((const void *)p->set_progress, VIO_PLATFORM_FEATURE_PROGRESS));
    add_assoc_bool(return_value, "tray", vio_plat_can((const void *)p->set_tray, VIO_PLATFORM_FEATURE_TRAY));
    add_assoc_bool(return_value, "ime_preedit", p->ime_preedit != 0);
    add_assoc_bool(return_value, "window_parent", p->set_parent != NULL);
    add_assoc_bool(return_value, "accessibility", vio_a11y_available() != 0);
    add_assoc_bool(return_value, "webview", vio_webview_available() != 0);
}

ZEND_FUNCTION(vio_set_cursor)
{
    zval *ctx_zval;
    zend_long shape;
    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT(ctx_zval)
        Z_PARAM_LONG(shape)
    ZEND_PARSE_PARAMETERS_END();
    if (shape < 0 || shape >= VIO_PLATFORM_SHAPE_COUNT) {
        zend_argument_value_error(2, "must be one of the VIO_CURSOR_SHAPE_* constants");
        RETURN_THROWS();
    }
    vio_context_object *ctx = vio_ctx_target(ctx_zval, 1);
    if (!ctx) RETURN_THROWS();
    RETURN_BOOL(VIO_PLAT_CALL(ctx, set_cursor_shape, (int)shape));
}

ZEND_FUNCTION(vio_set_cursor_image)
{
    zval *ctx_zval;
    zend_string *rgba;
    zend_long w, h, hx = 0, hy = 0;
    ZEND_PARSE_PARAMETERS_START(4, 6)
        Z_PARAM_OBJECT(ctx_zval)
        Z_PARAM_STR(rgba)
        Z_PARAM_LONG(w)
        Z_PARAM_LONG(h)
        Z_PARAM_OPTIONAL
        Z_PARAM_LONG(hx)
        Z_PARAM_LONG(hy)
    ZEND_PARSE_PARAMETERS_END();
    if (w < 1 || h < 1 || w > 256 || h > 256) {
        zend_argument_value_error(3, "and argument #4 must be between 1 and 256");
        RETURN_THROWS();
    }
    if (ZSTR_LEN(rgba) != (size_t)(w * h * 4)) {
        zend_argument_value_error(2, "must hold width * height * 4 bytes (RGBA)");
        RETURN_THROWS();
    }
    if (hx < 0 || hy < 0 || hx >= w || hy >= h) {
        zend_argument_value_error(5, "and argument #6 must lie inside the image");
        RETURN_THROWS();
    }
    vio_context_object *ctx = vio_ctx_target(ctx_zval, 1);
    if (!ctx) RETURN_THROWS();
    RETURN_BOOL(VIO_PLAT_CALL(ctx, set_cursor_image, (const unsigned char *)ZSTR_VAL(rgba), (int)w, (int)h, (int)hx, (int)hy));
}

/* A list of ['data' => RGBA, 'width', 'height'] images (at most 16). 0 = fine,
 * -1 = a ValueError has been thrown. */
static int vio_parse_images(HashTable *list, vio_platform_image *imgs, int *count, uint32_t argn, const char *what)
{
    uint32_t n = zend_hash_num_elements(list);
    *count = 0;
    if (n > 16) {
        zend_argument_value_error(argn, "%s must hold at most 16 images", what);
        return -1;
    }
    uint32_t i = 0;
    zval *entry;
    ZEND_HASH_FOREACH_VAL(list, entry) {
        zval *d, *wz, *hz;
        if (Z_TYPE_P(entry) != IS_ARRAY
            || !(d = zend_hash_str_find(Z_ARRVAL_P(entry), "data", 4)) || Z_TYPE_P(d) != IS_STRING
            || !(wz = zend_hash_str_find(Z_ARRVAL_P(entry), "width", 5)) || Z_TYPE_P(wz) != IS_LONG
            || !(hz = zend_hash_str_find(Z_ARRVAL_P(entry), "height", 6)) || Z_TYPE_P(hz) != IS_LONG) {
            zend_argument_value_error(argn, "%s entry %u must be ['data' => string, 'width' => int, 'height' => int]", what, i);
            return -1;
        }
        zend_long iw = Z_LVAL_P(wz), ih = Z_LVAL_P(hz);
        if (iw < 1 || ih < 1 || iw > 1024 || ih > 1024 || Z_STRLEN_P(d) != (size_t)(iw * ih * 4)) {
            zend_argument_value_error(argn, "%s entry %u must hold width * height * 4 bytes (RGBA), 1..1024 pixels a side", what, i);
            return -1;
        }
        imgs[i].width = (int)iw;
        imgs[i].height = (int)ih;
        imgs[i].rgba = (const unsigned char *)Z_STRVAL_P(d);
        i++;
    } ZEND_HASH_FOREACH_END();
    *count = (int)n;
    return 0;
}

ZEND_FUNCTION(vio_set_window_icon)
{
    zval *ctx_zval;
    HashTable *list;
    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT(ctx_zval)
        Z_PARAM_ARRAY_HT(list)
    ZEND_PARSE_PARAMETERS_END();

    vio_platform_image imgs[16];
    int n;
    if (vio_parse_images(list, imgs, &n, 2, "the list") < 0) RETURN_THROWS();
    vio_context_object *ctx = vio_ctx_target(ctx_zval, 1);
    if (!ctx) RETURN_THROWS();
    RETURN_BOOL(VIO_PLAT_CALL(ctx, set_window_icon, n, imgs));
}

ZEND_FUNCTION(vio_set_window_size_limits)
{
    zval *ctx_zval;
    zend_long min_w, min_h, max_w = -1, max_h = -1;
    ZEND_PARSE_PARAMETERS_START(3, 5)
        Z_PARAM_OBJECT(ctx_zval)
        Z_PARAM_LONG(min_w)
        Z_PARAM_LONG(min_h)
        Z_PARAM_OPTIONAL
        Z_PARAM_LONG(max_w)
        Z_PARAM_LONG(max_h)
    ZEND_PARSE_PARAMETERS_END();
    if (min_w < 1) min_w = 0;
    if (min_h < 1) min_h = 0;
    if (max_w < 1) max_w = 0;
    if (max_h < 1) max_h = 0;
    if ((max_w && min_w > max_w) || (max_h && min_h > max_h)) {
        zend_argument_value_error(2, "and argument #3 must not exceed the maximum size");
        RETURN_THROWS();
    }
    vio_context_object *ctx = vio_ctx_target(ctx_zval, 1);
    if (!ctx) RETURN_THROWS();
    ctx->size_min_w = (int)min_w; ctx->size_min_h = (int)min_h;
    ctx->size_max_w = (int)max_w; ctx->size_max_h = (int)max_h;
    float fx, fy;
    vio_ctx_screen_factor(ctx, &fx, &fy);
    RETURN_BOOL(VIO_PLAT_CALL(ctx, set_size_limits, vio_ctx_to_screen((int)min_w, fx), vio_ctx_to_screen((int)min_h, fy),
                                                  vio_ctx_to_screen((int)max_w, fx), vio_ctx_to_screen((int)max_h, fy)));
}

ZEND_FUNCTION(vio_set_window_aspect_ratio)
{
    zval *ctx_zval;
    zend_long num, den;
    ZEND_PARSE_PARAMETERS_START(3, 3)
        Z_PARAM_OBJECT(ctx_zval)
        Z_PARAM_LONG(num)
        Z_PARAM_LONG(den)
    ZEND_PARSE_PARAMETERS_END();
    if (num < 0 || den < 0 || (num == 0) != (den == 0) || num > 65535 || den > 65535) {
        zend_argument_value_error(2, "and argument #3 must both be 1..65535, or both 0 for a free ratio");
        RETURN_THROWS();
    }
    vio_context_object *ctx = vio_ctx_target(ctx_zval, 1);
    if (!ctx) RETURN_THROWS();
    RETURN_BOOL(VIO_PLAT_CALL(ctx, set_aspect_ratio, (int)num, (int)den));
}

ZEND_FUNCTION(vio_set_window_floating)
{
    zval *ctx_zval;
    bool on;
    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT(ctx_zval)
        Z_PARAM_BOOL(on)
    ZEND_PARSE_PARAMETERS_END();
    vio_context_object *ctx = vio_ctx_target(ctx_zval, 1);
    if (!ctx) RETURN_THROWS();
    RETURN_BOOL(VIO_PLAT_CALL(ctx, set_floating, on ? 1 : 0));
}

ZEND_FUNCTION(vio_set_window_opacity)
{
    zval *ctx_zval;
    double a;
    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT(ctx_zval)
        Z_PARAM_DOUBLE(a)
    ZEND_PARSE_PARAMETERS_END();
    if (!(a >= 0.0 && a <= 1.0)) {
        zend_argument_value_error(2, "must be between 0.0 and 1.0");
        RETURN_THROWS();
    }
    vio_context_object *ctx = vio_ctx_target(ctx_zval, 1);
    if (!ctx) RETURN_THROWS();
    RETURN_BOOL(VIO_PLAT_CALL(ctx, set_opacity, (float)a));
}

/* An optional string option; NULL when absent or null. ValueError when not a
 * string or holding NUL (returns -1). */
static int vio_opt_string(HashTable *opts, const char *key, uint32_t argn, const char **out)
{
    *out = NULL;
    zval *z = opts ? zend_hash_str_find(opts, key, strlen(key)) : NULL;
    if (!z || Z_TYPE_P(z) == IS_NULL) return 0;
    if (Z_TYPE_P(z) != IS_STRING || memchr(Z_STRVAL_P(z), 0, Z_STRLEN_P(z))) {
        zend_argument_value_error(argn, "option '%s' must be a string without NUL bytes", key);
        return -1;
    }
    *out = Z_STRVAL_P(z);
    return 0;
}

ZEND_FUNCTION(vio_file_dialog)
{
    zval *ctx_zval;
    HashTable *opts = NULL;
    ZEND_PARSE_PARAMETERS_START(1, 2)
        Z_PARAM_OBJECT(ctx_zval)
        Z_PARAM_OPTIONAL
        Z_PARAM_ARRAY_HT(opts)
    ZEND_PARSE_PARAMETERS_END();

    vio_file_dialog_desc d;
    memset(&d, 0, sizeof(d));
    const char *mode = NULL;
    if (vio_opt_string(opts, "mode", 2, &mode) < 0) RETURN_THROWS();
    if (!mode || strcmp(mode, "open") == 0) d.mode = VIO_PLATFORM_DIALOG_OPEN;
    else if (strcmp(mode, "save") == 0) d.mode = VIO_PLATFORM_DIALOG_SAVE;
    else if (strcmp(mode, "folder") == 0) d.mode = VIO_PLATFORM_DIALOG_FOLDER;
    else { zend_argument_value_error(2, "option 'mode' must be 'open', 'save' or 'folder'"); RETURN_THROWS(); }
    zval *z = opts ? zend_hash_str_find(opts, "multiple", 8) : NULL;
    d.multiple = z && zend_is_true(z);
    if (d.multiple && d.mode == VIO_PLATFORM_DIALOG_SAVE) {
        zend_argument_value_error(2, "option 'multiple' does not go with mode 'save'");
        RETURN_THROWS();
    }
    if (vio_opt_string(opts, "title", 2, &d.title) < 0 || vio_opt_string(opts, "default_path", 2, &d.default_path) < 0
        || vio_opt_string(opts, "button_label", 2, &d.button_label) < 0) RETURN_THROWS();
    if (d.button_label && !*d.button_label) d.button_label = NULL;

    /* filters: list of ['name' => string, 'extensions' => list<string>] */
    vio_dialog_filter filters[32];
    const char *exts[256];
    int ext_n = 0;
    zval *fz = opts ? zend_hash_str_find(opts, "filters", 7) : NULL;
    if (fz && Z_TYPE_P(fz) != IS_NULL) {
        if (Z_TYPE_P(fz) != IS_ARRAY || zend_hash_num_elements(Z_ARRVAL_P(fz)) > 32) {
            zend_argument_value_error(2, "option 'filters' must be a list of at most 32 filters");
            RETURN_THROWS();
        }
        zval *f;
        ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(fz), f) {
            zval *nz = Z_TYPE_P(f) == IS_ARRAY ? zend_hash_str_find(Z_ARRVAL_P(f), "name", 4) : NULL;
            zval *ez = Z_TYPE_P(f) == IS_ARRAY ? zend_hash_str_find(Z_ARRVAL_P(f), "extensions", 10) : NULL;
            if (!nz || Z_TYPE_P(nz) != IS_STRING || !ez || Z_TYPE_P(ez) != IS_ARRAY || !zend_hash_num_elements(Z_ARRVAL_P(ez))) {
                zend_argument_value_error(2, "each filter must be ['name' => string, 'extensions' => [string, ...]]");
                RETURN_THROWS();
            }
            vio_dialog_filter *df = &filters[d.filter_count++];
            df->name = Z_STRVAL_P(nz);
            df->extensions = &exts[ext_n];
            df->count = 0;
            zval *e;
            ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(ez), e) {
                if (Z_TYPE_P(e) != IS_STRING || !Z_STRLEN_P(e) || ext_n >= 256
                    || strpbrk(Z_STRVAL_P(e), ";,*?./\\ ") || memchr(Z_STRVAL_P(e), 0, Z_STRLEN_P(e))) {
                    zend_argument_value_error(2, "filter extensions must be bare names like 'png' (at most 256 in all)");
                    RETURN_THROWS();
                }
                exts[ext_n++] = Z_STRVAL_P(e);
                df->count++;
            } ZEND_HASH_FOREACH_END();
        } ZEND_HASH_FOREACH_END();
        d.filters = filters;
    }

    vio_context_object *ctx = vio_ctx_target(ctx_zval, 1);
    if (!ctx) RETURN_THROWS();
    if (!vio_plat_can((const void *)vio_plat()->file_dialog, VIO_PLATFORM_FEATURE_FILE_DIALOG)) RETURN_FALSE;
    char **paths = NULL;
    int n = 0;
    if (!vio_plat()->file_dialog(ctx->window, &d, &paths, &n)) RETURN_FALSE;
    if (n == 0) { free(paths); RETURN_NULL(); }
    array_init_size(return_value, (uint32_t)n);
    for (int i = 0; i < n; i++) { add_next_index_string(return_value, paths[i]); free(paths[i]); }
    free(paths);
}

ZEND_FUNCTION(vio_message_box)
{
    zval *ctx_zval;
    zend_string *title, *message;
    HashTable *opts = NULL;
    ZEND_PARSE_PARAMETERS_START(3, 4)
        Z_PARAM_OBJECT(ctx_zval)
        Z_PARAM_STR(title)
        Z_PARAM_STR(message)
        Z_PARAM_OPTIONAL
        Z_PARAM_ARRAY_HT(opts)
    ZEND_PARSE_PARAMETERS_END();

    vio_message_box_desc d;
    memset(&d, 0, sizeof(d));
    d.title = ZSTR_VAL(title);
    d.message = ZSTR_VAL(message);
    const char *buttons[3] = { "OK", NULL, NULL };
    d.buttons = buttons;
    d.button_count = 1;
    zval *bz = opts ? zend_hash_str_find(opts, "buttons", 7) : NULL;
    if (bz && Z_TYPE_P(bz) != IS_NULL) {
        uint32_t n = Z_TYPE_P(bz) == IS_ARRAY ? zend_hash_num_elements(Z_ARRVAL_P(bz)) : 0;
        if (n < 1 || n > 3) {
            zend_argument_value_error(4, "option 'buttons' must hold 1 to 3 labels");
            RETURN_THROWS();
        }
        d.button_count = 0;
        zval *b;
        ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(bz), b) {
            if (Z_TYPE_P(b) != IS_STRING || !Z_STRLEN_P(b)) {
                zend_argument_value_error(4, "button labels must be non-empty strings");
                RETURN_THROWS();
            }
            buttons[d.button_count++] = Z_STRVAL_P(b);
        } ZEND_HASH_FOREACH_END();
    }
    const char *kind = NULL;
    if (vio_opt_string(opts, "kind", 4, &kind) < 0) RETURN_THROWS();
    if (!kind || strcmp(kind, "info") == 0) d.kind = VIO_PLATFORM_MESSAGE_INFO;
    else if (strcmp(kind, "warning") == 0) d.kind = VIO_PLATFORM_MESSAGE_WARNING;
    else if (strcmp(kind, "error") == 0) d.kind = VIO_PLATFORM_MESSAGE_ERROR;
    else if (strcmp(kind, "question") == 0) d.kind = VIO_PLATFORM_MESSAGE_QUESTION;
    else { zend_argument_value_error(4, "option 'kind' must be 'info', 'warning', 'error' or 'question'"); RETURN_THROWS(); }

    vio_context_object *ctx = vio_ctx_target(ctx_zval, 1);
    if (!ctx) RETURN_THROWS();
    if (!vio_plat()->message_box) RETURN_FALSE;
    int r = vio_plat()->message_box(ctx->window, &d);
    if (r < 0) RETURN_FALSE;
    RETURN_LONG(r < d.button_count ? r : d.button_count - 1);
}

/* ── Menus (DESKTOP-APP-PLAN Phase 2b) ─────────────────────────────── */

/* "Primary+Shift+S", "Ctrl+F5", "Alt+Enter": modifiers then one key.
 * Primary is Cmd on macOS and Ctrl elsewhere. 0 = parsed, -1 = not. */
static int vio_parse_shortcut(const char *s, int *key, int *mods)
{
    *key = 0;
    *mods = 0;
    char buf[64];
    size_t len = strlen(s);
    if (!len || len >= sizeof(buf)) return -1;
    memcpy(buf, s, len + 1);
    char *save = NULL;
    for (char *tok = php_strtok_r(buf, "+", &save); tok; tok = php_strtok_r(NULL, "+", &save)) {
        if (*key) return -1;   /* the key comes last */
        if (!strcasecmp(tok, "Primary")) {
#ifdef __APPLE__
            *mods |= VIO_MOD_SUPER;
#else
            *mods |= VIO_MOD_CONTROL;
#endif
        } else if (!strcasecmp(tok, "Ctrl") || !strcasecmp(tok, "Control")) *mods |= VIO_MOD_CONTROL;
        else if (!strcasecmp(tok, "Shift")) *mods |= VIO_MOD_SHIFT;
        else if (!strcasecmp(tok, "Alt") || !strcasecmp(tok, "Option")) *mods |= VIO_MOD_ALT;
        else if (!strcasecmp(tok, "Cmd") || !strcasecmp(tok, "Command") || !strcasecmp(tok, "Super") || !strcasecmp(tok, "Meta")) *mods |= VIO_MOD_SUPER;
        else if (strlen(tok) == 1 && isalpha((unsigned char)tok[0])) *key = VIO_KEY_A + (toupper((unsigned char)tok[0]) - 'A');
        else if (strlen(tok) == 1 && isdigit((unsigned char)tok[0])) *key = VIO_KEY_0 + (tok[0] - '0');
        else if ((tok[0] == 'F' || tok[0] == 'f') && atoi(tok + 1) >= 1 && atoi(tok + 1) <= 24 && strspn(tok + 1, "0123456789") == strlen(tok + 1))
            *key = VIO_KEY_F1 + atoi(tok + 1) - 1;
        else {
            static const struct { const char *name; int key; } named[] = {
                { "Enter", VIO_KEY_ENTER }, { "Return", VIO_KEY_ENTER }, { "Escape", VIO_KEY_ESCAPE }, { "Esc", VIO_KEY_ESCAPE },
                { "Tab", VIO_KEY_TAB }, { "Space", VIO_KEY_SPACE }, { "Backspace", VIO_KEY_BACKSPACE }, { "Delete", VIO_KEY_DELETE },
                { "Del", VIO_KEY_DELETE }, { "Insert", VIO_KEY_INSERT }, { "Home", VIO_KEY_HOME }, { "End", VIO_KEY_END },
                { "PageUp", VIO_KEY_PAGE_UP }, { "PageDown", VIO_KEY_PAGE_DOWN }, { "Up", VIO_KEY_UP }, { "Down", VIO_KEY_DOWN },
                { "Left", VIO_KEY_LEFT }, { "Right", VIO_KEY_RIGHT }, { "Comma", VIO_KEY_COMMA }, { "Period", VIO_KEY_PERIOD },
                { "Minus", VIO_KEY_MINUS }, { "Slash", VIO_KEY_SLASH }, { "Equal", VIO_KEY_EQUAL },
            };
            for (size_t i = 0; i < sizeof(named) / sizeof(named[0]) && !*key; i++) if (!strcasecmp(tok, named[i].name)) *key = named[i].key;
            if (!*key) return -1;
        }
    }
    return *key ? 0 : -1;
}

typedef struct {
    void   **allocs;
    int      alloc_n, alloc_cap;
    zval     ids;      /* tag -> id */
    HashTable seen;    /* id set */
    int      total;
} vio_menu_build;

static void *vio_menu_alloc(vio_menu_build *b, size_t size)
{
    if (b->alloc_n == b->alloc_cap) {
        b->alloc_cap = b->alloc_cap ? b->alloc_cap * 2 : 16;
        b->allocs = (void **)erealloc(b->allocs, (size_t)b->alloc_cap * sizeof(void *));
    }
    return b->allocs[b->alloc_n++] = ecalloc(1, size);
}

static void vio_menu_build_free(vio_menu_build *b, int keep_ids)
{
    for (int i = 0; i < b->alloc_n; i++) efree(b->allocs[i]);
    if (b->allocs) efree(b->allocs);
    zend_hash_destroy(&b->seen);
    if (!keep_ids) zval_ptr_dtor(&b->ids);
}

static const char *vio_menu_str(HashTable *h, const char *key)
{
    zval *z = zend_hash_str_find(h, key, strlen(key));
    return z && Z_TYPE_P(z) == IS_STRING && Z_STRLEN_P(z) && !memchr(Z_STRVAL_P(z), 0, Z_STRLEN_P(z)) ? Z_STRVAL_P(z) : NULL;
}

/* One level of the tree; top = the menu bar (each entry a labelled submenu).
 * 0 = fine, -1 = a ValueError has been thrown. */
static int vio_menu_parse(vio_menu_build *b, HashTable *list, int top, int depth, vio_menu_item **out, int *count, uint32_t argn)
{
    uint32_t n = zend_hash_num_elements(list);
    *out = NULL;
    *count = 0;
    if (depth > 8 || (b->total += (int)n) > 4096) {
        zend_argument_value_error(argn, "must not nest deeper than 8 levels or hold more than 4096 items");
        return -1;
    }
    if (!n) return 0;
    vio_menu_item *items = (vio_menu_item *)vio_menu_alloc(b, n * sizeof(vio_menu_item));
    int i = 0;
    zval *e;
    ZEND_HASH_FOREACH_VAL(list, e) {
        vio_menu_item *it = &items[i++];
        it->tag = -1;
        it->enabled = 1;
        if (Z_TYPE_P(e) != IS_ARRAY) { zend_argument_value_error(argn, "items must be arrays"); return -1; }
        HashTable *h = Z_ARRVAL_P(e);
        zval *sep = zend_hash_str_find(h, "separator", 9), *ch = zend_hash_str_find(h, "children", 8), *z;
        if (!top && sep && zend_is_true(sep)) { it->separator = 1; continue; }
        it->label = vio_menu_str(h, "label");
        if (!it->label) { zend_argument_value_error(argn, "every item needs a non-empty 'label'"); return -1; }
        if ((z = zend_hash_str_find(h, "enabled", 7))) it->enabled = zend_is_true(z);
        if (ch || top) {
            if (!ch || Z_TYPE_P(ch) != IS_ARRAY || !zend_hash_num_elements(Z_ARRVAL_P(ch))) {
                zend_argument_value_error(argn, "menu '%s' needs non-empty 'children'", it->label);
                return -1;
            }
            vio_menu_item *kids;
            int kn;
            if (vio_menu_parse(b, Z_ARRVAL_P(ch), 0, depth + 1, &kids, &kn, argn) < 0) return -1;
            it->children = kids;
            it->child_count = kn;
            continue;
        }
        const char *id = vio_menu_str(h, "id");
        if (!id) { zend_argument_value_error(argn, "item '%s' needs a non-empty 'id'", it->label); return -1; }
        if (zend_hash_str_exists(&b->seen, id, strlen(id))) { zend_argument_value_error(argn, "id '%s' appears twice", id); return -1; }
        zend_hash_str_add_empty_element(&b->seen, id, strlen(id));
        it->tag = (int)zend_hash_num_elements(Z_ARRVAL(b->ids));
        add_next_index_string(&b->ids, id);
        if ((z = zend_hash_str_find(h, "checked", 7))) it->checked = zend_is_true(z);
        const char *sc = vio_menu_str(h, "shortcut");
        if (sc && vio_parse_shortcut(sc, &it->key, &it->mods) < 0) {
            zend_argument_value_error(argn, "shortcut '%s' must be modifiers (Primary, Ctrl, Shift, Alt, Cmd) and one key", sc);
            return -1;
        }
    } ZEND_HASH_FOREACH_END();
    *out = items;
    *count = (int)n;
    return 0;
}

static void vio_menu_build_init(vio_menu_build *b)
{
    memset(b, 0, sizeof(*b));
    array_init(&b->ids);
    zend_hash_init(&b->seen, 8, NULL, NULL, 0);
}

ZEND_FUNCTION(vio_menu_bar)
{
    zval *ctx_zval, *callback;
    HashTable *menus;
    ZEND_PARSE_PARAMETERS_START(3, 3)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_ARRAY_HT(menus)
        Z_PARAM_ZVAL(callback)
    ZEND_PARSE_PARAMETERS_END();
    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    vio_menu_build b;
    vio_menu_build_init(&b);
    vio_menu_item *items;
    int n;
    if (vio_menu_parse(&b, menus, 1, 0, &items, &n, 2) < 0) { vio_menu_build_free(&b, 0); RETURN_THROWS(); }
    vio_input_set_window_cb(&ctx->input, VIO_WINDOW_CB_MENU, callback);
    zval_ptr_dtor(&ctx->input.menu_ids);
    if (n) ZVAL_COPY(&ctx->input.menu_ids, &b.ids);
    else ZVAL_UNDEF(&ctx->input.menu_ids);
    int ok = ctx->window && vio_plat()->set_menu_bar && vio_plat()->set_menu_bar(ctx->window, items, n);
    vio_menu_build_free(&b, 0);
    RETURN_BOOL(ok);
}

ZEND_FUNCTION(vio_inject_menu)
{
    zval *ctx_zval;
    zend_string *id;
    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_STR(id)
    ZEND_PARSE_PARAMETERS_END();
    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    if (!ctx->window || !vio_plat()->set_menu_bar || Z_TYPE(ctx->input.menu_ids) != IS_ARRAY) RETURN_FALSE;
    zend_ulong tag;
    zval *v;
    ZEND_HASH_FOREACH_NUM_KEY_VAL(Z_ARRVAL(ctx->input.menu_ids), tag, v) {
        if (Z_TYPE_P(v) == IS_STRING && zend_string_equals(Z_STR_P(v), id)) {
            vio_input_menu_event(&ctx->input, (int)tag);
            RETURN_TRUE;
        }
    } ZEND_HASH_FOREACH_END();
    RETURN_FALSE;
}

ZEND_FUNCTION(vio_popup_menu)
{
    zval *ctx_zval;
    HashTable *list;
    double x, y;
    ZEND_PARSE_PARAMETERS_START(4, 4)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_ARRAY_HT(list)
        Z_PARAM_DOUBLE(x)
        Z_PARAM_DOUBLE(y)
    ZEND_PARSE_PARAMETERS_END();
    if (!zend_hash_num_elements(list)) { zend_argument_value_error(2, "must hold at least one item"); RETURN_THROWS(); }
    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    vio_menu_build b;
    vio_menu_build_init(&b);
    vio_menu_item *items;
    int n;
    if (vio_menu_parse(&b, list, 0, 0, &items, &n, 2) < 0) { vio_menu_build_free(&b, 0); RETURN_THROWS(); }
    int tag = vio_plat()->popup_menu ? vio_plat()->popup_menu(ctx->window, items, n, x, y) : -2;
    zval *id = tag >= 0 ? zend_hash_index_find(Z_ARRVAL(b.ids), (zend_ulong)tag) : NULL;
    if (id) RETVAL_STR_COPY(Z_STR_P(id));
    else if (tag == -2) RETVAL_FALSE;
    else RETVAL_NULL();
    vio_menu_build_free(&b, 0);
}

/* ── Notifications, progress (DESKTOP-APP-PLAN Phase 2c) ───────────── */

ZEND_FUNCTION(vio_notify)
{
    zend_string *title, *body = NULL;
    HashTable *opts = NULL;
    ZEND_PARSE_PARAMETERS_START(1, 3)
        Z_PARAM_STR(title)
        Z_PARAM_OPTIONAL
        Z_PARAM_STR(body)
        Z_PARAM_ARRAY_HT(opts)
    ZEND_PARSE_PARAMETERS_END();
    if (!ZSTR_LEN(title) || memchr(ZSTR_VAL(title), 0, ZSTR_LEN(title)) || (body && memchr(ZSTR_VAL(body), 0, ZSTR_LEN(body)))) {
        zend_argument_value_error(1, "must be a non-empty title, title and body without NUL bytes");
        RETURN_THROWS();
    }
    const char *icon = NULL, *key = NULL;
    if (vio_opt_string(opts, "icon", 3, &icon) < 0 || vio_opt_string(opts, "id", 3, &key) < 0) RETURN_THROWS();
    if (key && (!*key || strlen(key) > 63)) { zend_argument_value_error(3, "option 'id' must be 1 to 63 bytes"); RETURN_THROWS(); }
    if (!vio_plat_can((const void *)vio_plat()->notify, VIO_PLATFORM_FEATURE_NOTIFICATIONS)) RETURN_FALSE;
    RETURN_BOOL(vio_plat()->notify(ZSTR_VAL(title), body ? ZSTR_VAL(body) : "", icon, key));
}

ZEND_FUNCTION(vio_set_progress)
{
    zval *ctx_zval;
    double value = 0.0;
    bool is_null = 1;
    zend_string *state = NULL;
    ZEND_PARSE_PARAMETERS_START(2, 3)
        Z_PARAM_OBJECT(ctx_zval)
        Z_PARAM_DOUBLE_OR_NULL(value, is_null)
        Z_PARAM_OPTIONAL
        Z_PARAM_STR(state)
    ZEND_PARSE_PARAMETERS_END();
    int st = VIO_PLATFORM_PROGRESS_NORMAL;
    if (state) {
        if (zend_string_equals_literal(state, "normal")) st = VIO_PLATFORM_PROGRESS_NORMAL;
        else if (zend_string_equals_literal(state, "paused")) st = VIO_PLATFORM_PROGRESS_PAUSED;
        else if (zend_string_equals_literal(state, "error")) st = VIO_PLATFORM_PROGRESS_ERROR;
        else if (zend_string_equals_literal(state, "indeterminate")) st = VIO_PLATFORM_PROGRESS_INDETERMINATE;
        else { zend_argument_value_error(3, "must be 'normal', 'paused', 'error' or 'indeterminate'"); RETURN_THROWS(); }
    }
    if (!is_null && !(value >= 0.0 && value <= 1.0)) { zend_argument_value_error(2, "must be between 0.0 and 1.0, or null to hide"); RETURN_THROWS(); }
    vio_context_object *ctx = vio_ctx_target(ctx_zval, 1);
    if (!ctx) RETURN_THROWS();
    if (!vio_plat_can((const void *)vio_plat()->set_progress, VIO_PLATFORM_FEATURE_PROGRESS)) RETURN_FALSE;
    /* null hides, except that 'indeterminate' needs no value */
    RETURN_BOOL(vio_plat()->set_progress(ctx->window, is_null ? -1.0 : value, is_null && st != VIO_PLATFORM_PROGRESS_INDETERMINATE ? VIO_PLATFORM_PROGRESS_NORMAL : st));
}

/* ── Tray (DESKTOP-APP-PLAN Phase 2c-2) ───────────────────────────────
 * One icon per process; its callbacks and menu ids live here and are
 * released at the end of the request. */
static zval vio_tray_on_select, vio_tray_on_click, vio_tray_ids;
static int vio_tray_shown;

static void vio_tray_reset(void)
{
    zval_ptr_dtor(&vio_tray_on_select); ZVAL_UNDEF(&vio_tray_on_select);
    zval_ptr_dtor(&vio_tray_on_click);  ZVAL_UNDEF(&vio_tray_on_click);
    zval_ptr_dtor(&vio_tray_ids);       ZVAL_UNDEF(&vio_tray_ids);
}

void vio_tray_click_event(void)
{
    if (Z_TYPE(vio_tray_on_click) == IS_UNDEF) return;
    zval retval;
    if (call_user_function(NULL, NULL, &vio_tray_on_click, &retval, 0, NULL) == SUCCESS) zval_ptr_dtor(&retval);
}

void vio_tray_menu_event(int tag)
{
    if (Z_TYPE(vio_tray_on_select) == IS_UNDEF || Z_TYPE(vio_tray_ids) != IS_ARRAY) return;
    zval *id = zend_hash_index_find(Z_ARRVAL(vio_tray_ids), (zend_ulong)tag);
    if (!id) return;
    zval retval, arg;
    ZVAL_COPY(&arg, id);
    if (call_user_function(NULL, NULL, &vio_tray_on_select, &retval, 1, &arg) == SUCCESS) zval_ptr_dtor(&retval);
    zval_ptr_dtor(&arg);
}

ZEND_FUNCTION(vio_tray)
{
    HashTable *opts;
    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_ARRAY_HT(opts)
    ZEND_PARSE_PARAMETERS_END();

    vio_tray_desc d;
    memset(&d, 0, sizeof(d));
    vio_platform_image imgs[16];
    zval *z = zend_hash_str_find(opts, "icon", 4);
    if (z && Z_TYPE_P(z) != IS_NULL) {
        if (Z_TYPE_P(z) != IS_ARRAY) { zend_argument_value_error(1, "option 'icon' must be a list of images"); RETURN_THROWS(); }
        if (vio_parse_images(Z_ARRVAL_P(z), imgs, &d.image_count, 1, "option 'icon'") < 0) RETURN_THROWS();
        d.images = imgs;
    }
    if (vio_opt_string(opts, "tooltip", 1, &d.tooltip) < 0) RETURN_THROWS();
    zval *sel = zend_hash_str_find(opts, "on_select", 9), *clk = zend_hash_str_find(opts, "on_click", 8);
    if ((sel && Z_TYPE_P(sel) != IS_NULL && !zend_is_callable(sel, 0, NULL)) || (clk && Z_TYPE_P(clk) != IS_NULL && !zend_is_callable(clk, 0, NULL))) {
        zend_argument_value_error(1, "options 'on_select' and 'on_click' must be callables");
        RETURN_THROWS();
    }
    vio_menu_build b;
    vio_menu_build_init(&b);
    vio_menu_item *items = NULL;
    zval *mz = zend_hash_str_find(opts, "menu", 4);
    if (mz && Z_TYPE_P(mz) != IS_NULL) {
        if (Z_TYPE_P(mz) != IS_ARRAY) { vio_menu_build_free(&b, 0); zend_argument_value_error(1, "option 'menu' must be a list of items"); RETURN_THROWS(); }
        if (vio_menu_parse(&b, Z_ARRVAL_P(mz), 0, 0, &items, &d.menu_count, 1) < 0) { vio_menu_build_free(&b, 0); RETURN_THROWS(); }
        d.menu = items;
    }
    if (!vio_plat_can((const void *)vio_plat()->set_tray, VIO_PLATFORM_FEATURE_TRAY)) { vio_menu_build_free(&b, 0); RETURN_FALSE; }
    vio_tray_reset();
    if (sel && Z_TYPE_P(sel) != IS_NULL) ZVAL_COPY(&vio_tray_on_select, sel);
    if (clk && Z_TYPE_P(clk) != IS_NULL) ZVAL_COPY(&vio_tray_on_click, clk);
    ZVAL_COPY(&vio_tray_ids, &b.ids);
    int ok = vio_plat()->set_tray(&d);
    vio_menu_build_free(&b, 0);
    vio_tray_shown = ok;
    if (!ok) vio_tray_reset();
    RETURN_BOOL(ok);
}

ZEND_FUNCTION(vio_tray_remove)
{
    ZEND_PARSE_PARAMETERS_NONE();
    int was = vio_tray_shown;
    if (vio_tray_shown && vio_plat()->set_tray) vio_plat()->set_tray(NULL);
    vio_tray_shown = 0;
    vio_tray_reset();
    RETURN_BOOL(was);
}

/* ── IME (DESKTOP-APP-PLAN Phase 3) ──────────────────────────────── */

ZEND_FUNCTION(vio_ime_rect)
{
    zval *ctx_zval;
    zend_long x, y, w, h;
    ZEND_PARSE_PARAMETERS_START(5, 5)
        Z_PARAM_OBJECT(ctx_zval)
        Z_PARAM_LONG(x)
        Z_PARAM_LONG(y)
        Z_PARAM_LONG(w)
        Z_PARAM_LONG(h)
    ZEND_PARSE_PARAMETERS_END();
    if (w < 0 || h < 0) { zend_argument_value_error(4, "and argument #5 must not be negative"); RETURN_THROWS(); }
    vio_context_object *ctx = vio_ctx_target(ctx_zval, 1);
    if (!ctx) RETURN_THROWS();
    float fx, fy;
    vio_ctx_screen_factor(ctx, &fx, &fy);
    RETURN_BOOL(VIO_PLAT_CALL(ctx, set_ime_rect, (int)((float)x * fx + 0.5f), (int)((float)y * fy + 0.5f),
                              (int)((float)w * fx + 0.5f), (int)((float)h * fy + 0.5f)));
}

ZEND_FUNCTION(vio_ime_enable)
{
    zval *ctx_zval;
    bool on;
    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT(ctx_zval)
        Z_PARAM_BOOL(on)
    ZEND_PARSE_PARAMETERS_END();
    vio_context_object *ctx = vio_ctx_target(ctx_zval, 1);
    if (!ctx) RETURN_THROWS();
    RETURN_BOOL(VIO_PLAT_CALL(ctx, set_ime_enabled, on ? 1 : 0));
}

/* 1 when s holds a control character (also NUL inside the string). */
static int vio_has_control_chars(const zend_string *s)
{
    for (size_t i = 0; i < ZSTR_LEN(s); i++) {
        unsigned char c = (unsigned char)ZSTR_VAL(s)[i];
        if (c < 0x20 || c == 0x7F) return 1;
    }
    return 0;
}

ZEND_FUNCTION(vio_open_url)
{
    zend_string *url;
    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_STR(url)
    ZEND_PARSE_PARAMETERS_END();
    /* a scheme (RFC 3986: ALPHA *( ALPHA / DIGIT / "+" / "-" / "." ) ":"), never file: -
     * a file URL hands an executable to the shell; vio_reveal_file shows files */
    const char *u = ZSTR_VAL(url);
    size_t n = 0;
    if (ZSTR_LEN(url) && isalpha((unsigned char)u[0])) {
        n = 1;
        while (n < ZSTR_LEN(url) && (isalnum((unsigned char)u[n]) || u[n] == '+' || u[n] == '-' || u[n] == '.')) n++;
    }
    if (!n || n >= ZSTR_LEN(url) || u[n] != ':' || vio_has_control_chars(url)) {
        zend_argument_value_error(1, "must be a URL with a scheme and no control characters");
        RETURN_THROWS();
    }
    if (n == 4 && zend_binary_strncasecmp(u, 4, "file", 4, 4) == 0) {
        zend_argument_value_error(1, "must not be a file: URL (use vio_reveal_file)");
        RETURN_THROWS();
    }
    RETURN_BOOL(vio_plat()->open_url && vio_plat()->open_url(u));
}

ZEND_FUNCTION(vio_reveal_file)
{
    zend_string *path;
    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_STR(path)
    ZEND_PARSE_PARAMETERS_END();
    if (!ZSTR_LEN(path) || vio_has_control_chars(path)) {
        zend_argument_value_error(1, "must be a path without control characters");
        RETURN_THROWS();
    }
    zend_stat_t st;
    if (VCWD_STAT(ZSTR_VAL(path), &st) != 0) RETURN_FALSE;
    RETURN_BOOL(vio_plat()->reveal_file && vio_plat()->reveal_file(ZSTR_VAL(path)));
}

/* ── Backend capability query ─────────────────────────────────────── */

ZEND_FUNCTION(vio_supports_feature)
{
    zval *ctx_zval;
    zend_long feature;

    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_LONG(feature)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    RETURN_BOOL(vio_ctx_supports_feature(ctx, (int)feature));
}

/* supported / emulated / method of one VIO_FEATURE_* (OPEN-ITEMS-PLAN A9). */
ZEND_FUNCTION(vio_feature_info)
{
    zval *ctx_zval;
    zend_long feature;

    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_LONG(feature)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    int supported = vio_ctx_supports_feature(ctx, (int)feature);
    const char *method = supported && ctx->backend->feature_emulation
        ? ctx->backend->feature_emulation((vio_feature)feature) : NULL;

    array_init(return_value);
    add_assoc_bool(return_value, "supported", supported);
    add_assoc_bool(return_value, "emulated", method != NULL);
    if (method) add_assoc_string(return_value, "method", method);
    else add_assoc_null(return_value, "method");
}

/* ── OpenGL diagnostics (Issue #3 part 3) ─────────────────────────── */

ZEND_FUNCTION(vio_gl_info)
{
    zval *ctx_zval;
    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);
    if (!ctx->initialized || !ctx->backend ||
        strcmp(ctx->backend->name, "opengl") != 0) {
        RETURN_FALSE;
    }

#ifdef HAVE_OPENGL
    if (!vio_gl.initialized) {
        RETURN_FALSE;
    }

    array_init(return_value);

    char version_buf[32];
    snprintf(version_buf, sizeof(version_buf), "%d.%d", vio_gl.gl_major, vio_gl.gl_minor);
    add_assoc_string(return_value, "version", version_buf);
    add_assoc_long(return_value, "glsl", vio_gl.glsl_version);

    add_assoc_string(return_value, "renderer", vio_gl.renderer ? vio_gl.renderer : "");
    add_assoc_string(return_value, "vendor",   vio_gl.vendor   ? vio_gl.vendor   : "");
    add_assoc_string(return_value, "profile",  "core");

    zval extensions;
    array_init(&extensions);
    for (int i = 0; i < vio_gl.extension_count; i++) {
        if (vio_gl.extensions[i]) {
            add_next_index_string(&extensions, vio_gl.extensions[i]);
        }
    }
    add_assoc_zval(return_value, "extensions", &extensions);

    zval features;
    array_init(&features);
    add_assoc_bool(&features, "compute_shader",          vio_gl.caps.has_compute_shader);
    add_assoc_bool(&features, "tessellation",            vio_gl.caps.has_tessellation);
    add_assoc_bool(&features, "separate_shader_objects", vio_gl.caps.has_separate_shaders);
    add_assoc_bool(&features, "debug_output",            vio_gl.caps.has_debug_output);
    add_assoc_bool(&features, "dsa",                     vio_gl.caps.has_dsa);
    add_assoc_bool(&features, "buffer_storage",          vio_gl.caps.has_buffer_storage);
    add_assoc_bool(&features, "texture_storage",         vio_gl.caps.has_texture_storage);
    add_assoc_bool(&features, "texture_swizzle",         vio_gl.caps.has_texture_swizzle);
    add_assoc_bool(&features, "subgroup",                vio_gl.caps.has_subgroup);
    add_assoc_bool(&features, "subgroup_quad",           vio_gl.caps.has_subgroup_quad);
    add_assoc_bool(&features, "barycentrics",            vio_gl.caps.has_barycentrics);
    add_assoc_bool(&features, "atomic64",                vio_gl.caps.has_atomic64);
    add_assoc_bool(&features, "float16",                 vio_gl.caps.has_float16);
    add_assoc_bool(&features, "draw_parameters",         vio_gl.caps.has_draw_parameters);
    add_assoc_bool(&features, "compute_derivatives",     vio_gl.caps.has_compute_derivatives);
    add_assoc_bool(&features, "multiview",               vio_gl.caps.has_multiview);
    add_assoc_zval(return_value, "features", &features);
    /* Raw GL_KHR_shader_subgroup limits (0 without the extension or compute). */
    add_assoc_long(return_value, "subgroup_stages",   vio_gl.caps.subgroup_stages);
    add_assoc_long(return_value, "subgroup_features", vio_gl.caps.subgroup_features);
    add_assoc_long(return_value, "subgroup_size",     vio_gl.caps.subgroup_size);
    return;
#else
    RETURN_FALSE;
#endif
}

/* ── Render-target API surface (Issue #4) ─────────────────────────── */
/* Convenience wrappers around vio_render_target / vio_bind_render_target /
 * vio_unbind_render_target. The dispatcher functions live further up; these
 * just re-marshal arguments and call them. */

ZEND_FUNCTION(vio_create_render_target)
{
    zval *ctx_zval;
    zend_long width, height;
    HashTable *options = NULL;

    ZEND_PARSE_PARAMETERS_START(3, 4)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_LONG(width)
        Z_PARAM_LONG(height)
        Z_PARAM_OPTIONAL
        Z_PARAM_ARRAY_HT(options)
    ZEND_PARSE_PARAMETERS_END();

    /* Marshal the explicit (w, h, options) form into the array-config form
     * that vio_render_target() expects, then call it. */
    zval config_arr;
    array_init(&config_arr);
    add_assoc_long(&config_arr, "width", width);
    add_assoc_long(&config_arr, "height", height);
    if (options) {
        zval *v;
        if ((v = zend_hash_str_find(options, "format", sizeof("format") - 1)) != NULL &&
            Z_TYPE_P(v) == IS_STRING) {
            if (strcmp(Z_STRVAL_P(v), "rgba16f") == 0) {
                add_assoc_bool(&config_arr, "hdr", 1);
            }
        }
        if ((v = zend_hash_str_find(options, "depth", sizeof("depth") - 1)) != NULL) {
            /* depth=true means "include a depth attachment" → not depth_only.
             * depth=false (or missing) leaves depth_only at default. */
            if (!zend_is_true(v)) {
                add_assoc_bool(&config_arr, "depth_only", 1);
            }
        }
        if ((v = zend_hash_str_find(options, "samples", sizeof("samples") - 1)) != NULL) {
            add_assoc_long(&config_arr, "samples", zval_get_long(v));
        }
    }

    zval args[2];
    ZVAL_COPY_VALUE(&args[0], ctx_zval);
    ZVAL_COPY_VALUE(&args[1], &config_arr);

    zval result;
    zend_call_known_function(
        zend_hash_str_find_ptr(EG(function_table), "vio_render_target", sizeof("vio_render_target") - 1),
        NULL, NULL, &result, 2, args, NULL);
    zval_ptr_dtor(&config_arr);

    RETURN_COPY_VALUE(&result);
}

ZEND_FUNCTION(vio_set_render_target)
{
    zval *ctx_zval, *rt_zval;
    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_OBJECT_OF_CLASS_OR_NULL(rt_zval, vio_render_target_ce)
    ZEND_PARSE_PARAMETERS_END();

    zval result;
    if (rt_zval) {
        zval args[2];
        ZVAL_COPY_VALUE(&args[0], ctx_zval);
        ZVAL_COPY_VALUE(&args[1], rt_zval);
        zend_call_known_function(
            zend_hash_str_find_ptr(EG(function_table), "vio_bind_render_target", sizeof("vio_bind_render_target") - 1),
            NULL, NULL, &result, 2, args, NULL);
    } else {
        zval args[1];
        ZVAL_COPY_VALUE(&args[0], ctx_zval);
        zend_call_known_function(
            zend_hash_str_find_ptr(EG(function_table), "vio_unbind_render_target", sizeof("vio_unbind_render_target") - 1),
            NULL, NULL, &result, 1, args, NULL);
    }
    zval_ptr_dtor(&result);
}

ZEND_FUNCTION(vio_destroy_render_target)
{
    zval *rt_zval;
    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT_OF_CLASS(rt_zval, vio_render_target_ce)
    ZEND_PARSE_PARAMETERS_END();

    /* Walk through the same destruction path the GC would take eventually,
     * but right now. The Zend object stays alive (we only release the GPU
     * resources); subsequent binds emit a warning because rt->valid is 0. */
    vio_render_target_object *rt = Z_VIO_RENDER_TARGET_P(rt_zval);
    if (rt->backend && rt->backend->destroy_render_target) {
        rt->backend->destroy_render_target(rt);
    }
    rt->valid = 0;
}

ZEND_FUNCTION(vio_push_render_target)
{
    zval *ctx_zval, *rt_zval;
    ZEND_PARSE_PARAMETERS_START(2, 2)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
        Z_PARAM_OBJECT_OF_CLASS(rt_zval, vio_render_target_ce)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);

    if (ctx->rt_stack_depth >= (int)(sizeof(ctx->rt_stack) / sizeof(ctx->rt_stack[0]))) {
        php_error_docref(NULL, E_WARNING,
            "vio_push_render_target: stack depth exceeded (max %d); replacing top",
            (int)(sizeof(ctx->rt_stack) / sizeof(ctx->rt_stack[0])));
        ctx->rt_stack_depth--;  /* replace top with new push */
    }

    /* Store a refcounted zval copy so the RT survives GC while on the stack. */
    zval *slot = (zval *)emalloc(sizeof(zval));
    ZVAL_COPY(slot, rt_zval);
    ctx->rt_stack[ctx->rt_stack_depth++] = slot;

    /* Bind the new target. */
    zval args[2];
    ZVAL_COPY_VALUE(&args[0], ctx_zval);
    ZVAL_COPY_VALUE(&args[1], rt_zval);
    zval result;
    zend_call_known_function(
        zend_hash_str_find_ptr(EG(function_table), "vio_bind_render_target", sizeof("vio_bind_render_target") - 1),
        NULL, NULL, &result, 2, args, NULL);
    zval_ptr_dtor(&result);
}

ZEND_FUNCTION(vio_pop_render_target)
{
    zval *ctx_zval;
    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_OBJECT_OF_CLASS(ctx_zval, vio_context_ce)
    ZEND_PARSE_PARAMETERS_END();

    vio_context_object *ctx = Z_VIO_CONTEXT_P(ctx_zval);

    if (ctx->rt_stack_depth == 0) {
        php_error_docref(NULL, E_WARNING,
            "vio_pop_render_target: stack is empty; restoring default target");
        zval args[1];
        ZVAL_COPY_VALUE(&args[0], ctx_zval);
        zval result;
        zend_call_known_function(
            zend_hash_str_find_ptr(EG(function_table), "vio_unbind_render_target", sizeof("vio_unbind_render_target") - 1),
            NULL, NULL, &result, 1, args, NULL);
        zval_ptr_dtor(&result);
        return;
    }

    /* Drop the top entry. */
    zval *top = (zval *)ctx->rt_stack[--ctx->rt_stack_depth];
    zval_ptr_dtor(top);
    efree(top);

    /* Re-bind whatever's underneath (or the default target if empty). */
    zval args[2];
    zval result;
    if (ctx->rt_stack_depth > 0) {
        zval *new_top = (zval *)ctx->rt_stack[ctx->rt_stack_depth - 1];
        ZVAL_COPY_VALUE(&args[0], ctx_zval);
        ZVAL_COPY_VALUE(&args[1], new_top);
        zend_call_known_function(
            zend_hash_str_find_ptr(EG(function_table), "vio_bind_render_target", sizeof("vio_bind_render_target") - 1),
            NULL, NULL, &result, 2, args, NULL);
    } else {
        ZVAL_COPY_VALUE(&args[0], ctx_zval);
        zend_call_known_function(
            zend_hash_str_find_ptr(EG(function_table), "vio_unbind_render_target", sizeof("vio_unbind_render_target") - 1),
            NULL, NULL, &result, 1, args, NULL);
    }
    zval_ptr_dtor(&result);
}

#ifdef VIO_PROFILE_SUBMIT
/* vio_profile_submit(): ['section' => ['calls' => int, 'total_ms' => float, 'avg_ns' => float], ...,
 * 'instance_bytes_copied' => int]; resets the counters. Debug builds only. */
ZEND_FUNCTION(vio_profile_submit)
{
    array_init(return_value);
    for (int i = 0; i < VIO_PROF_COUNT; i++) {
        zval s;
        array_init(&s);
        add_assoc_long(&s, "calls", (zend_long)vio_prof_calls[i]);
        add_assoc_double(&s, "total_ms", vio_prof_ns[i] / 1e6);
        add_assoc_double(&s, "avg_ns", vio_prof_calls[i] ? vio_prof_ns[i] / (double)vio_prof_calls[i] : 0.0);
        add_assoc_zval(return_value, vio_prof_names[i], &s);
        vio_prof_ns[i] = 0.0;
        vio_prof_calls[i] = 0;
    }
    add_assoc_long(return_value, "instance_bytes_copied", (zend_long)vio_prof_bytes_copied);
    vio_prof_bytes_copied = 0;
}

ZEND_BEGIN_ARG_WITH_RETURN_TYPE_INFO_EX(arginfo_vio_profile_submit, 0, 0, IS_ARRAY, 0)
ZEND_END_ARG_INFO()

static const zend_function_entry vio_profile_functions[] = {
    ZEND_FE(vio_profile_submit, arginfo_vio_profile_submit)
    ZEND_FE_END
};
#endif

/* ── Module lifecycle ─────────────────────────────────────────────── */

PHP_MINIT_FUNCTION(vio)
{
    REGISTER_INI_ENTRIES();
#ifdef VIO_PROFILE_SUBMIT
    zend_register_functions(NULL, vio_profile_functions, NULL, type);
#endif
    le_vio_async_load = zend_register_list_destructors_ex(vio_async_load_dtor, NULL, "vio_async_load", module_number);
    le_vio_async_font = zend_register_list_destructors_ex(vio_async_font_dtor, NULL, "vio_async_font", module_number);
    vio_plugin_registry_init();
    vio_backend_registry_init();
    vio_backend_null_register();
#ifdef HAVE_OPENGL
    vio_backend_opengl_register();
#endif
#ifdef HAVE_VULKAN
    vio_backend_vulkan_register();
#endif
#ifdef HAVE_METAL
    vio_backend_metal_register();
#endif
#ifdef HAVE_D3D11
    vio_backend_d3d11_register();
#endif
#ifdef HAVE_D3D12
    vio_backend_d3d12_register();
#endif
    vio_resource_init();
    vio_context_register();
    vio_webview_register();
    vio_mesh_register();
    vio_shader_register();
    vio_pipeline_register();
    vio_texture_register();
    vio_buffer_register();
    vio_compute_pipeline_register();
    vio_acceleration_structure_register();
    vio_bundle_register();
    vio_instance_buffer_register();
    vio_uniform_set_register();
    vio_rt_pipeline_register();
    vio_work_graph_register();
    vio_upscaler_register();
    vio_font_register();
    vio_font_face_register();
    vio_sound_register();
    vio_render_target_register();
    vio_cubemap_register();
#ifdef HAVE_FFMPEG
    vio_recorder_register();
    vio_stream_register();
#endif
    vio_register_constants(module_number);
    vio_shader_compiler_init();
    vio_window_init();
    return SUCCESS;
}

PHP_MSHUTDOWN_FUNCTION(vio)
{
    /* A leaked context can leave a preparation running: its code lives in this library. */
    vio_upscale_shutdown();
    UNREGISTER_INI_ENTRIES();
    vio_plugin_registry_shutdown();
    vio_audio_engine_shutdown();
    vio_shader_compiler_shutdown();
    vio_webview_shutdown();
    vio_window_shutdown();
    vio_clipboard_shutdown();
    vio_resource_shutdown();
    vio_backend_registry_shutdown();
    return SUCCESS;
}

PHP_RINIT_FUNCTION(vio)
{
#if defined(ZTS) && defined(COMPILE_DL_VIO)
    ZEND_TSRMLS_CACHE_UPDATE();
#endif
    return SUCCESS;
}

PHP_RSHUTDOWN_FUNCTION(vio)
{
    /* Virtual gamepads are process-global; a request must not leave one
     * behind for the next (FPM, long-running workers). */
    vio_virtual_gamepads_reset();
    /* the tray icon and its callbacks belong to the request */
    if (vio_tray_shown && vio_plat()->set_tray) vio_plat()->set_tray(NULL);
    vio_tray_shown = 0;
    vio_tray_reset();
    return SUCCESS;
}

PHP_MINFO_FUNCTION(vio)
{
    char buf[16];
    snprintf(buf, sizeof(buf), "%d", vio_backend_count());

    php_info_print_table_start();
    php_info_print_table_header(2, "vio support", "enabled");
    php_info_print_table_row(2, "Version", PHP_VIO_VERSION);
    php_info_print_table_row(2, "Backends registered", buf);
#ifdef HAVE_GLFW
    php_info_print_table_row(2, "GLFW", "available");
#else
    php_info_print_table_row(2, "GLFW", "not available");
#endif
    php_info_print_table_row(2, "Platform", vio_plat()->name);
#ifdef HAVE_GLSLANG
    php_info_print_table_row(2, "glslang (GLSL->SPIR-V)", "available");
#else
    php_info_print_table_row(2, "glslang (GLSL->SPIR-V)", "not available");
#endif
#ifdef HAVE_SPIRV_CROSS
    php_info_print_table_row(2, "SPIRV-Cross", "available");
#else
    php_info_print_table_row(2, "SPIRV-Cross", "not available");
#endif
#ifdef HAVE_VULKAN
    php_info_print_table_row(2, "Vulkan", "available");
#else
    php_info_print_table_row(2, "Vulkan", "not available");
#endif
#ifdef HAVE_METAL
    php_info_print_table_row(2, "Metal", "available");
#else
    php_info_print_table_row(2, "Metal", "not available");
#endif
#ifdef HAVE_D3D11
    php_info_print_table_row(2, "Direct3D 11", "available");
#else
    php_info_print_table_row(2, "Direct3D 11", "not available");
#endif
#ifdef HAVE_D3D12
    php_info_print_table_row(2, "Direct3D 12", "available");
#else
    php_info_print_table_row(2, "Direct3D 12", "not available");
#endif
#ifdef HAVE_FFMPEG
    php_info_print_table_row(2, "FFmpeg (video recording)", "available");
#else
    php_info_print_table_row(2, "FFmpeg (video recording)", "not available");
#endif
    php_info_print_table_end();

    DISPLAY_INI_ENTRIES();
}

/* ── Module entry ─────────────────────────────────────────────────── */

zend_module_entry vio_module_entry = {
    STANDARD_MODULE_HEADER,
    PHP_VIO_EXTNAME,
    ext_functions,
    PHP_MINIT(vio),
    PHP_MSHUTDOWN(vio),
    PHP_RINIT(vio),
    PHP_RSHUTDOWN(vio),
    PHP_MINFO(vio),
    PHP_VIO_VERSION,
    PHP_MODULE_GLOBALS(vio),
    NULL,  /* globals ctor */
    NULL,  /* globals dtor */
    NULL,  /* post deactivate */
    STANDARD_MODULE_PROPERTIES_EX
};

#ifdef COMPILE_DL_VIO
ZEND_GET_MODULE(vio)
#endif
