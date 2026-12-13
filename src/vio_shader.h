/*
 * php-vio - Shader management
 */

#ifndef VIO_SHADER_H
#define VIO_SHADER_H

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "php.h"
#include "../include/vio_types.h"
#include "vio_shader_reflect.h"

/* Uniform tables and constant shadows are sized by each stage's reflection; the
 * backend's constant-buffer size (vio_backend::uniform_block_limit) is the only
 * limit. The name lookup packs (stage, offset, size) into one zend_long. */
#define VIO_UNIFORM_ENC(stage, offset, size) ((zend_long)1 << 62 | (zend_long)(stage) << 58 \
    | ((zend_long)(offset) & 0x1FFFFFFF) << 29 | ((zend_long)(size) & 0x1FFFFFFF))
#define VIO_UNIFORM_STAGE(e)  ((int)(((e) >> 58) & 0xF))
#define VIO_UNIFORM_OFFSET(e) ((int)(((e) >> 29) & 0x1FFFFFFF))
#define VIO_UNIFORM_SIZE(e)   ((int)((e) & 0x1FFFFFFF))

typedef struct _vio_uniform_entry {
    char    name[64];
    int     offset;    /* byte offset in cbuffer */
    int     size;      /* size in bytes */
    int     stride;    /* array of scalars / vectors / matrices: element stride in
                          bytes, so "name[i]" resolves to one element; 0 otherwise */
    /* Component type for vio_bind_buffer on OpenGL, which sets block members
     * one by one: base_type 1 = float, 2 = int / uint / bool, 0 = other;
     * vecsize x columns as in GLSL (mat4 = 4 x 4). */
    short   base_type;
    short   vecsize;
    short   columns;
} vio_uniform_entry;

struct _vio_backend;

/* Number of optional stages beyond vertex + fragment: geometry, tessellation
 * control, tessellation evaluation. Extra-stage arrays are indexed by
 * VIO_EXTRA_STAGE_INDEX(stage) == stage - VIO_STAGE_GEOMETRY. */
#define VIO_EXTRA_STAGE_COUNT 3
#define VIO_EXTRA_STAGE_INDEX(stage) ((stage) - VIO_STAGE_GEOMETRY)

/* Constant block of one extra stage (typed-register backends: D3D11/D3D12).
 * Same layout/lifecycle as the vertex cbuffer fields below; allocated only
 * when the stage exists so the common VS+FS shader object stays small. */
typedef struct _vio_shader_stage_cb {
    unsigned char    *data;      /* constant shadow, total_size bytes (emalloc) */
    vio_uniform_entry *uniforms;  /* uniform_count entries (emalloc) */
    int               uniform_count;
    int               total_size;
    void             *backend;   /* backend constant buffer (create_buffer) */
    int               dirty;
    int               block_binding;   /* binding of its named uniform block, -1 = none */
} vio_shader_stage_cb;

/* The constant-buffer slice the last draw pushed for a stage (D3D12): GPU address, allocator
 * epoch and whether the stage's block has changed since. */
typedef struct _vio_cb_slice_cache {
    uint64_t gpu;
    uint64_t epoch;
    int      stale;
} vio_cb_slice_cache;

typedef struct _vio_shader_object {
    unsigned int      program;       /* GL program ID (0 if not OpenGL) */
    vio_shader_format format;
    uint32_t         *vert_spirv;    /* SPIR-V binary for vertex shader */
    size_t            vert_spirv_size;
    uint32_t         *frag_spirv;    /* SPIR-V binary for fragment shader */
    size_t            frag_spirv_size;
    /* Optional geometry / tess-control / tess-eval stages (NULL = absent). */
    /* Shader-wide sampler registers by name (vio_sampler_plan, A30). */
    vio_sampler_plan  sampler_plan;
    uint32_t         *stage_spirv[VIO_EXTRA_STAGE_COUNT];
    size_t            stage_spirv_size[VIO_EXTRA_STAGE_COUNT];
    vio_shader_stage_cb *stage_cb[VIO_EXTRA_STAGE_COUNT];
    int               has_geometry;  /* 1 => geometry stage present */
    int               has_tessellation; /* 1 => tess control + eval present */
    int               clip_distances, clip_known;  /* gl_ClipDistance entries of the last geometry stage (OpenGL, lazy) */
    int               view_count;    /* multiview views (2..4), 0 = off */
    /* Multiview by instancing (OPEN-ITEMS-PLAN A10, backends without views of
     * their own): the rewritten vertex / fragment GLSL that was compiled. */
    int               view_emulated;
    char             *mv_src[2];
    /* View forwarded from the vertex stage (backends whose geometry /
     * tessellation stages cannot read the view, A27): rewritten GLSL of the
     * geometry, tess-control and tess-eval stages. */
    char             *mv_stage_src[VIO_EXTRA_STAGE_COUNT];
    /* Mesh pipeline (VIO_FEATURE_MESH_SHADER): vert_spirv holds the MESH stage
     * (it takes the vertex stage's role for uniforms / reflection), task_spirv
     * the optional task stage. */
    int               is_mesh;
    uint32_t         *task_spirv;
    size_t            task_spirv_size;
    void             *backend_shader; /* Backend-specific compiled shader (D3D11/D3D12/Vulkan) */
    /* Uniform buffer for D3D constant buffer mapping — vertex stage */
    unsigned char    *cbuffer_data;   /* cbuffer_total_size bytes (emalloc) */
    vio_uniform_entry *uniforms;      /* uniform_count entries (emalloc) */
    int               uniform_count;
    int               cbuffer_total_size;
    void             *cbuffer_backend;  /* Backend constant buffer (vertex) */
    int               cbuffer_dirty;    /* 1 if data changed since last upload */
    /* Fragment stage constant buffer */
    unsigned char    *frag_cbuffer_data;   /* frag_cbuffer_total_size bytes (emalloc) */
    /* D3D12: the constant-buffer slice the last draw pushed for each stage. A draw whose
     * block did not change points the root CBV at that slice again instead of copying a new
     * one. Every writer of cbuffer_data / frag_cbuffer_data that changes bytes must set
     * `stale` (vio_apply_uvalue_cb, vio_apply_ubo_stage). */
    vio_cb_slice_cache cb_slice[2];
    vio_uniform_entry *frag_uniforms;      /* frag_uniform_count entries (emalloc) */
    int               frag_uniform_count;
    int               frag_cbuffer_total_size;
    void             *frag_cbuffer_backend;
    int               frag_cbuffer_dirty;
    /* Binding of the named uniform block behind each stage's constants, -1
     * when the stage only has loose uniforms: vio_bind_buffer feeds a block
     * from the buffer bound at that binding (OPEN-ITEMS-PLAN A32). */
    int               block_binding;
    int               frag_block_binding;
    /* Sampler binding map: sampler_names[i] -> hlsl register i. Sized by the
     * shader's reflection (vio_shader_sampler_reserve), no fixed limit: the
     * context's texture units bound it (SAMPLER-LIMITS-PLAN). */
    char            (*sampler_names)[64];
    int              *sampler_is_depth;   /* 1 if sampler2DShadow */
    int              *sampler_hlsl_reg;   /* actual HLSL t-register assigned by the cross-compiler
                                           * — mirrors vio_shader_reflect.c emit logic */
    int               sampler_count;
    int               sampler_cap;
    /* Runtime GL-unit to sampler remap: gl_to_hlsl[unit] = sampler index (-1 =
     * unmapped). unit_count is the context's texture units (the limit); the
     * table grows to the highest unit set (gl_to_hlsl_cap), so a backend with a
     * million units costs nothing until they are used. */
    int              *gl_to_hlsl_sampler;
    int               gl_to_hlsl_cap;
    int               unit_count;
    /* GL texture unit each sampler reads, as on OpenGL: the layout(binding)
     * (0 without one) until vio_set_uniform(name, unit) sets it. The typed-
     * register backends bind every sampler from its unit at draw time. */
    int              *sampler_unit;
    /* Lazily-built name -> (stage,offset,size) map for O(1) uniform lookup on the
     * hot draw path (replaces a linear strcmp scan run for every uniform set).
     * NULL until first use; freed in vio_shader_free_object. */
    HashTable        *uniform_lookup;
    /* Process-unique, never reused: a cache keyed on a shader (VioUniformSet) must not
     * hit a freed shader whose address the allocator handed to a new one. */
    uint64_t          serial;
    int               valid;
    const struct _vio_backend *backend;
    unsigned int gl_generation;   /* OpenGL: context generation that owns the GL names (vio_opengl.c) */
    zend_object       std;
} vio_shader_object;

extern zend_class_entry *vio_shader_ce;
/* Grow the sampler tables to hold at least n samplers (SAMPLER-LIMITS-PLAN). */
void vio_shader_sampler_reserve(vio_shader_object *shader, int n);
/* Set the texture-unit limit of the GL-unit remap (the table grows on use). */
void vio_shader_units_init(vio_shader_object *shader, int units);
/* Grow the GL-unit remap to hold unit `n - 1` (new entries unmapped). */
void vio_shader_unit_reserve(vio_shader_object *shader, int n);
/* Sampler index a GL unit is remapped to, -1 when none or out of range. */
static inline int vio_shader_unit_map(const vio_shader_object *shader, long unit)
{
    return (shader->gl_to_hlsl_sampler && unit >= 0 && unit < shader->gl_to_hlsl_cap)
        ? shader->gl_to_hlsl_sampler[unit] : -1;
}

void vio_shader_register(void);

/* GLSL for multiview by instancing: the vertex stage runs views x instances,
 * takes gl_ViewIndex = gl_InstanceIndex % views and gl_InstanceIndex / views,
 * writes gl_Layer and hands the view to the fragment stage at location 31.
 * malloc'd, NULL on failure. */
char *vio_glsl_multiview_instancing(const char *src, int fragment, int views);

/* GLSL that hands gl_ViewIndex from the vertex stage to geometry / tessellation
 * stages through an int varying at location 30 (stage: VIO_STAGE_*). The vertex
 * stage writes it, tess-control forwards it per control point, geometry and
 * tess-eval read it in place of gl_ViewIndex. malloc'd, NULL on failure. */
char *vio_glsl_multiview_forward(const char *src, int stage);

static inline vio_shader_object *vio_shader_from_obj(zend_object *obj) {
    return (vio_shader_object *)((char *)obj - offsetof(vio_shader_object, std));
}

#define Z_VIO_SHADER_P(zv) vio_shader_from_obj(Z_OBJ_P(zv))

#endif /* VIO_SHADER_H */
