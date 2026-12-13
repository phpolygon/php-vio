/*
 * php-vio - PHP Video Input Output
 * Backend vtable definition - included by backend extensions
 */

#ifndef VIO_BACKEND_H
#define VIO_BACKEND_H

#include "vio_types.h"
#include "vio_gpu_marks.h"

#define VIO_BACKEND_API_VERSION 1
#define VIO_MAX_BACKENDS 8

/* src/upscale/vio_upscale.h (upscaler_* slots at the end of the vtable). */
struct _vio_upscale_create_desc;
struct _vio_upscale_dispatch_desc;
struct _vio_upscale_query;
struct _vio_upscale_timing;

typedef struct _vio_backend {
    const char *name;   /* "opengl", "vulkan", "metal" */
    int api_version;    /* Must match VIO_BACKEND_API_VERSION */

    /* Lifecycle */
    int   (*init)(vio_config *cfg);
    void  (*shutdown)(void);

    /* Surface & Window */
    void *(*create_surface)(vio_config *cfg);
    void  (*destroy_surface)(void *surface);
    void  (*resize)(int width, int height);

    /* Pipeline */
    void *(*create_pipeline)(vio_pipeline_desc *desc);
    void  (*destroy_pipeline)(void *pipeline);
    void  (*bind_pipeline)(void *pipeline);

    /* Resources */
    void *(*create_buffer)(vio_buffer_desc *desc);
    /* Write `size` bytes at byte `offset` (clamped to the buffer). */
    void  (*update_buffer)(void *buffer, const void *data, size_t size, size_t offset);
    void  (*destroy_buffer)(void *buffer);

    void *(*create_texture)(vio_texture_desc *desc);
    void  (*destroy_texture)(void *texture);

    /* Shader */
    void *(*compile_shader)(vio_shader_desc *desc);
    void  (*destroy_shader)(void *shader);

    /* Object destructors — invoked from Zend free_object handlers. Each takes
     * the full vio_*_object pointer (cast to void *) so the backend can free
     * whichever fields it populated. All four are optional: NULL = no-op,
     * caller must guard. Backends without a meaningful destructor leave the
     * slot NULL rather than registering a stub. */
    void  (*destroy_mesh)(void *mesh);            /* vio_mesh_object * */
    void  (*destroy_render_target)(void *rt);     /* vio_render_target_object * */
    void  (*destroy_cubemap)(void *cm);           /* vio_cubemap_object * */
    void  (*destroy_font_atlas)(void *font);      /* vio_font_object * */

    /* Render-target lifecycle. create_render_target writes its handles into the
     * supplied vio_render_target_object (fbo / d3d11_* / d3d12_* fields) and
     * returns 0 on success, non-zero on failure. bind_render_target switches the
     * active draw target to rt; unbind_render_target restores whatever default
     * the backend considers current — for OpenGL the caller passes the headless
     * FBO and its dimensions (0 / window-size for windowed contexts), other
     * backends consult their own globals and may ignore those parameters. All
     * three are optional NULL slots so a backend without RT support reports
     * VIO_FEATURE_RENDER_TARGET=0 and the caller skips the call. */
    int   (*create_render_target)(void *rt, int width, int height, int hdr, int depth_only);
    void  (*bind_render_target)(void *rt);
    void  (*unbind_render_target)(unsigned int default_fbo, int width, int height);

    /* Cubemap render targets (rt->is_cube, created through create_render_target
     * with rt->is_cube / rt->mip_levels pre-set by the caller). Binds face
     * 0..5 at mip `level` as the colour attachment; a level > 0 target renders
     * without depth (the shared depth texture only matches level 0). Returns 0
     * on success. NULL => VIO_FEATURE_RENDER_TARGET_CUBE is 0. */
    int   (*bind_render_target_face)(void *rt, int face, int level);

    /* Hand out the RT's cube colour texture as a vio_cubemap_object (borrowed:
     * the RT keeps ownership; the backend may take its own reference). */
    int   (*render_target_cubemap)(void *rt, void *cm_obj);

    /* CPU readback of a render target's colour attachment (face 0..5 for cube
     * targets, -1 otherwise) as top-down RGBA8, width*height*4 bytes. HDR
     * targets are clamped to 8 bit; depth-only targets return the depth as a
     * grey ramp (R=G=B=depth*255, A=255). Safe mid-frame (backends flush).
     * attachment selects the colour attachment of an MRT target (0 otherwise).
     * Every colour format is converted to RGBA8 (vio_rt_convert_to_rgba8).
     * Returns 0 on success. NULL => vio_read_render_target unsupported. */
    int   (*read_render_target)(void *rt, int face, int attachment, void *out_rgba);

    /* Sub-region upload into an existing 2D texture (vio_texture_update).
     * pixels is w*h*channels bytes (channels as the texture was created with),
     * tightly packed, top-down. Returns 0 on success. NULL => unsupported. */
    int   (*update_texture)(void *tex_obj, const void *pixels, int x, int y, int w, int h);

    /* Build the full mip chain of a texture-like object. kind: 0 =
     * vio_render_target_object (colour), 1 = vio_texture_object, 2 =
     * vio_cubemap_object. Safe mid-frame (backends close/reopen their pass).
     * Returns 0 on success. NULL => VIO_FEATURE_MIPMAP_GEN is 0. */
    int   (*generate_mipmaps)(void *obj, int kind);

    /* CPU-side framebuffer readback. The output buffer is RGBA8 in
     * top-down row order (regardless of the backend's native orientation)
     * and must hold at least width*height*4 bytes. fbo is consulted only
     * by OpenGL (caller passes ctx->headless_fbo or 0); other backends
     * ignore it and read from whatever staging the backend maintains.
     * Returns 0 on success, non-zero when the backend lacks readback
     * support — guard via VIO_FEATURE_READ_PIXELS. */
    int   (*read_pixels)(unsigned int fbo, int width, int height, void *out_rgba);

    /* Headless render surface lifecycle. On OpenGL this builds an FBO with
     * an RGBA8 color + DEPTH24_STENCIL8 attachments and returns its handle;
     * other backends use the swapchain backbuffer as their offscreen target
     * and may leave both slots NULL (caller skips the call). teardown_headless
     * frees the FBO plus its attached renderbuffers — those are looked up
     * via glGetFramebufferAttachmentParameteriv so the backend doesn't have
     * to track them outside the FBO. Returns 0 from setup on failure.
     * $samples is the surface's multisample count (config 'samples', as a
     * window gets it): above 1 the backend draws into a multisampled buffer
     * and resolves it before a read, so an offscreen frame has the same
     * smooth edges as the one on screen. Counts the driver will not give are
     * halved down to 1, which is always a usable surface. */
    unsigned int (*setup_headless)(int width, int height, int samples);
    void  (*teardown_headless)(unsigned int fbo);

    /* Configure draw-pipeline state for the next draw call. Takes the full
     * vio_pipeline_object * (cast to void *) so the backend can read the
     * topology / cull_mode / depth_test / depth_bias / blend / shader_program
     * fields directly. OpenGL implements this; D3D11/D3D12/Vulkan/Metal pack
     * their state into a backend_pipeline object at pipeline-creation time
     * and rely on bind_pipeline(backend_pipeline) instead, so they leave
     * this NULL. */
    void  (*bind_pipeline_state)(void *pipe);

    /* Per-vertex attribute description used by create_mesh. components is
     * 1-4 (vec1..vec4 of float); offset is bytes into the vertex. */
    /* (typedef lives in vio_types.h — vio_mesh_attrib) */

    /* Upload a mesh's vertex (+ optional index) buffer and configure the
     * vertex layout. Writes into mesh_obj (vio_mesh_object *): OpenGL fills
     * vao / vbo / ebo; D3D11/D3D12/Vulkan fill backend_vb / backend_ib via
     * the existing create_buffer slot, so they leave create_mesh NULL.
     * Returns 0 on success. */
    int   (*create_mesh)(void *mesh_obj,
                         const void *vertex_data, int vertex_data_size,
                         int stride,
                         const struct _vio_mesh_attrib *layout, int layout_count,
                         const void *indices, int index_count, int index_bytes);

    /* Upload a 2D RGBA8 texture into the given vio_texture_object. OpenGL
     * writes tex_obj->texture_id; other backends keep using the existing
     * create_texture(desc) → backend_texture path and leave this NULL.
     * filter / wrap are the vio_filter / vio_wrap enums; mipmaps=1 generates
     * a mipchain. Returns 0 on success. */
    int   (*upload_texture_2d)(void *tex_obj,
                               const void *pixels, int width, int height, int channels,
                               int filter, int wrap, int mipmaps);

    /* Upload a 3D / volume RGBA8 texture (Fieldtracing SDF volume). OpenGL
     * writes tex_obj->texture_id with a GL_TEXTURE_3D target. Backends that do
     * not implement a 3D-texture path leave this NULL; vio_texture_3d then
     * reports failure and VIO_FEATURE_TEXTURE_3D reads 0 (graceful fallback,
     * same convention as the stubbed dispatch_compute slot). data is
     * width*height*depth*4 bytes, Z-slices in ascending order. Returns 0 on
     * success. */
    int   (*upload_texture_3d)(void *tex_obj,
                               const void *pixels, int width, int height, int depth,
                               int channels, int filter, int wrap);

    /* OpenGL-side bind of a 3D texture by raw GL handle (GL_TEXTURE_3D target).
     * NULL on backends without a 3D-texture path. */
    void  (*bind_texture_3d_id)(unsigned int texture_id, int slot);
    /* OpenGL: bind a GL_TEXTURE_2D_ARRAY name (vio_texture(['layers' => N])). */
    void  (*bind_texture_array_id)(unsigned int texture_id, int slot);

    /* Create a 3D / volume texture as an opaque backend handle (D3D11 / D3D12 /
     * Vulkan / Metal). Mirrors create_texture(desc) but builds a 3D resource +
     * a 3D shader-resource view, so the existing bind_texture(handle, slot) path
     * binds it unchanged (the SRV / image-view encodes the dimension, so the
     * shader samples it as a sampler3D). desc.depth must be > 0. OpenGL leaves
     * this NULL and uses upload_texture_3d instead. Returns NULL on failure. */
    void *(*create_texture_3d)(vio_texture_desc *desc);

    /* Draw a mesh with the currently bound pipeline. For OpenGL this binds
     * the mesh's VAO and issues glDrawArrays/glDrawElements; falls back to
     * the default shader when no pipeline is bound. D3D / Vulkan / Metal
     * leave it NULL — they use the cmd-based draw / draw_indexed slots
     * with the vio_draw_cmd struct instead. */
    void  (*draw_mesh)(void *mesh_obj);

    /* Instanced version. matrices is instance_count * 16 floats (column-major
     * mat4). OpenGL spins up a transient instance-VBO, binds it at
     * locations 3..6 with attribute-divisor=1, draws, then tears the
     * divisor binding back down. */
    void  (*draw_mesh_instanced)(void *mesh_obj,
                                 const float *matrices_4x4, int instance_count);

    /* OpenGL-side uniform-buffer lifecycle. Writes / reads buf_obj->buffer_id
     * directly. D3D11 / D3D12 / Vulkan keep using create_buffer(desc) ->
     * backend_buffer and update_buffer(backend_buffer, ...). NULL on non-GL
     * backends. */
    int   (*create_uniform_buffer)(void *buf_obj, int size, const void *initial_data, int binding);
    void  (*update_uniform_buffer)(void *buf_obj, const void *data, int size, int offset);
    void  (*bind_uniform_buffer)(void *buf_obj, int binding);

    /* OpenGL-side texture bind by raw GL handle. D3D / Vulkan / Metal use the
     * existing bind_texture(opaque_handle, slot) slot with a backend wrapper
     * instead. */
    void  (*bind_texture_id)(unsigned int texture_id, int slot);

    /* OpenGL-side cubemap bind (separate from the 2D-texture path because
     * GL has distinct GL_TEXTURE_CUBE_MAP / GL_TEXTURE_2D bind targets).
     * D3D / Vulkan / Metal handle cubemap binds via their bind_cubemap
     * slot below. */
    void  (*bind_cubemap_id)(unsigned int texture_id, int slot);
    /* Bind a vio_cubemap_object at GL texture unit `slot` for backends that keep
     * cubemaps in their own texture wrapper (Vulkan). Called from the draw-time
     * pending-texture flush; NULL => the per-backend paths in php_vio.c apply. */
    void  (*bind_cubemap)(void *cm_obj, int slot);

    /* Upload a font atlas (R8 single-channel bitmap) into font_obj. OpenGL
     * uses GL_RED + texture swizzle so the shader can sample .a; Metal calls
     * its own create_font_atlas helper; D3D11/D3D12 use the
     * upload_font_atlas-via-RGBA-expansion path that stays inline in
     * php_vio.c (NULL slot for them). swizzle_red_to_alpha is a hint —
     * backends without TEXTURE_SWIZZLE expand to RGBA on the CPU. */
    int   (*upload_font_atlas)(void *font_obj, int width, int height,
                               const unsigned char *r8_data, int swizzle_red_to_alpha);

    /* Reset bound draw state (VAO / shader program / etc.) after a 3D pass
     * so subsequent 2D batches or render-target switches start from a known
     * baseline. OpenGL does glBindVertexArray(0) + glUseProgram(0); other
     * backends manage this implicitly per draw and leave the slot NULL. */
    void  (*flush_draw_state)(void);

    /* Cubemap upload — six RGBA8 face buffers of the same dimensions. Writes
     * cm->texture_id (OpenGL) or cm->d3d11_* / cm->d3d12_* (D3D). Returns 0
     * on success. The caller marshals the source data (stbi_load or PHP
     * arrays) into the face_rgba array up front. */
    int   (*upload_cubemap)(void *cm_obj, int width, int height,
                            const void *face_rgba[6]);

    /* Object-based destructors for the three remaining src/vio_*.c free_object
     * handlers (parallel to destroy_mesh / destroy_render_target / etc.). The
     * existing destroy_buffer / destroy_texture / destroy_shader slots above
     * take an opaque backend wrapper handle — these take the full vio_*_object
     * and let the backend free whichever of (texture_id / buffer_id / program)
     * vs (backend_texture / backend_buffer / backend_shader) it actually used. */
    void  (*destroy_buffer_obj)(void *buf_obj);     /* vio_buffer_object * */
    void  (*destroy_texture_obj)(void *tex_obj);    /* vio_texture_object * */
    void  (*destroy_shader_obj)(void *shader_obj);  /* vio_shader_object * */

    /* Drawing */
    void  (*begin_frame)(void);
    void  (*end_frame)(void);
    void  (*draw)(vio_draw_cmd *cmd);
    void  (*draw_indexed)(vio_draw_indexed_cmd *cmd);
    void  (*present)(void);
    void  (*clear)(float r, float g, float b, float a);
    void  (*gpu_flush)(void);  /* Block until all GPU work is complete (like glFinish) */

    /* State binding */
    void  (*set_uniform)(const char *name, const void *data, int count, int type);
    /* 1 = the bound program has a uniform of this name. For callers that write many
     * names per draw (vio_submit_packed) to skip the absent ones. NULL = backends
     * whose uniforms vio resolves from the reflection. */
    int   (*has_uniform)(const char *name);
    void  (*bind_texture)(void *texture, int slot);
    void  (*set_viewport)(int x, int y, int width, int height);
    /* Several viewports at once (vio_viewports, VIO_FEATURE_MULTI_VIEWPORT):
     * rects = count * {x, y, w, h} in the set_viewport convention of the
     * backend, each with a matching scissor rect where the backend scissors.
     * A later set_viewport goes back to one viewport. 0 on success.
     * NULL => single viewport only. */
    int   (*set_viewports)(const int *rects, int count);

    /* Compute (optional) */
    void  (*dispatch_compute)(vio_compute_cmd *cmd);

    /* GPU compute primitive (optional; M1 = D3D12 only). All slots are NULL on
     * backends without a compute path — the PHP vio_compute_* layer gates on
     * supports_feature(VIO_FEATURE_COMPUTE) && the relevant slot != NULL and
     * falls back to CPU silently when either is missing.
     *
     * Bound storage buffers + the params constant block are tracked ON the
     * backend compute-pipeline object (compute_bind_buffer / compute_set_uniforms
     * write into it), so dispatch_compute reads them back via cmd->pipeline and
     * the vio_compute_cmd ABI never changes. */

    /* Compile a GLSL compute shader + build the backend compute pipeline (PSO /
     * program). desc->fragment_data carries the GLSL compute source as a NUL-
     * terminated string (fragment_size its length); format is VIO_SHADER_GLSL.
     * Returns an opaque backend compute-pipeline handle, or NULL on failure. */
    void *(*create_compute_pipeline)(vio_shader_desc *desc);
    void  (*destroy_compute_pipeline)(void *pipeline);

    /* Record a storage-buffer binding on the compute pipeline. backend_buffer is
     * the opaque handle from create_buffer(VIO_BUFFER_STORAGE); slot is the
     * shader register index; access is VIO_COMPUTE_READ (SRV t#) or
     * VIO_COMPUTE_WRITE (UAV u#). element_count / stride describe the structured
     * view (NumElements / StructureByteStride). */
    void  (*compute_bind_buffer)(void *pipeline, void *backend_buffer,
                                 int slot, int access,
                                 int element_count, int stride);

    /* Stage the small params constant block (b0) onto the compute pipeline. */
    void  (*compute_set_uniforms)(void *pipeline, const void *data, int size);

    /* Record a storage-image binding (GLSL `layout(binding = slot, rgba8)
     * uniform image2D/image3D`) on the compute pipeline. tex_obj is the
     * vio_texture_object created with desc.storage = 1; slot is the GLSL
     * binding (== MSL texture index / D3D u# register / GL image unit); access
     * is VIO_COMPUTE_READ or VIO_COMPUTE_WRITE. Optional. */
    void  (*compute_bind_image)(void *pipeline, void *tex_obj, int slot, int access);

    /* Block until every dispatch recorded with cmd->async has executed (no-op
     * when nothing is pending). read_buffer implies it. Optional. */
    void  (*compute_wait)(void);

    /* GPU -> CPU readback of a storage buffer. Blocks on a fence, then writes up
     * to size bytes into out. Returns the number of bytes written, or 0 on
     * failure / unsupported. */
    size_t (*read_buffer)(void *backend_buffer, void *out, size_t size);

    /* Graphics-stage storage buffers (optional; gated on VIO_FEATURE_VERTEX_STORAGE).
     * Bind a compute-written storage buffer to the GRAPHICS pipeline so the
     * VERTEX stage can read it (per-instance model matrices indexed by
     * gl_InstanceIndex), eliminating the GPU->CPU readback. Both slots are NULL
     * on backends without the primitive; the PHP layer gates on
     * supports_feature(VIO_FEATURE_VERTEX_STORAGE) && slot != NULL. */

    /* Bind backend_buffer (from create_buffer(VIO_BUFFER_STORAGE)) to the
     * graphics pipeline at storage-buffer binding `binding`, readable from the
     * vertex stage. access is VIO_COMPUTE_READ (read-only). element_count /
     * stride describe the structured view (NumElements / StructureByteStride)
     * so the D3D backends can build a matching SRV; OpenGL ignores them.
     * Call between bind_pipeline and draw_instanced_from_storage. */
    void  (*bind_storage_buffer)(void *backend_buffer, int binding, int access,
                                 int element_count, int stride);

    /* Instanced draw whose per-instance data comes from a previously bound
     * storage buffer (bind_storage_buffer), NOT a per-instance vertex buffer.
     * Draws instance_count instances of mesh_obj; the vertex shader indexes the
     * bound buffer via gl_InstanceIndex. */
    void  (*draw_instanced_from_storage)(void *mesh_obj, int instance_count);

    /* Query */
    int   (*supports_feature)(vio_feature feature);

    /* GPU time of the most recently COMPLETED frame in milliseconds
     * (begin_frame .. end_frame command stream), negative when nothing has
     * finished yet. NULL slot => the backend has no GPU timestamps
     * (GAP-PHASE5 Block 3). */
    double (*gpu_frame_time)(void);

    /* Fill vio_swapchain_info (buffer count, effective frame latency, HDR
     * output). NULL slot => zeros (GAP-PHASE5 Block 5). */
    void  (*swapchain_info)(vio_swapchain_info *out);

    /* Indirect draw (GAP-PHASE5 Block 8): issue max_draws draws of mesh_obj whose
     * arguments live in args_buffer_obj (backend storage-buffer handle) starting
     * at byte offset. Indexed meshes read 5 uint32 per draw {indexCount,
     * instanceCount, firstIndex, baseVertex, firstInstance} (stride 20), unindexed
     * 4 uint32 {vertexCount, instanceCount, firstVertex, firstInstance} (16) — the
     * VkDrawIndexedIndirectCommand / D3D12 / GL / Metal layout. NULL => unsupported. */
    void  (*draw_indirect)(void *mesh_obj, void *args_buffer, int max_draws, size_t offset);

    /* OpenGL counterpart of create_texture for the descriptor fields upload_texture_2d
     * cannot carry (GAP-PHASE5 Block 9: format / layers / mip_levels): writes the GL
     * name into tex_obj->texture_id. Backends with create_texture leave this NULL. */
    int   (*upload_texture_ex)(void *tex_obj, vio_texture_desc *desc);

    /* Variable rate shading (GAP-PHASE5 Block 12): sticky per-context rate for
     * every following draw (re-armed after each command-list reset). 0 on
     * success, -1 when the device lacks the tier / rate. NULL => unsupported. */
    int   (*set_shading_rate)(int rate);

    /* Per-draw shader constants (GAP-PHASE5 Block 10): the bound shader's vertex and
     * fragment uniform shadows, called by vio_push_shader_cbuffers() before every
     * draw on backends that upload them themselves (Vulkan's frame ring). NULL
     * => the backend uses cbuffer_backend / update_buffer instead. */
    void  (*push_cbuffers)(const void *vs_data, int vs_size, const void *fs_data, int fs_size);
    /* Bind the constant block of an EXTRA shader stage (VIO_STAGE_GEOMETRY /
     * TESS_CONTROL / TESS_EVAL) for the next draw. The generic draw path has
     * already pushed `data` into `backend_buffer` via update_buffer when the
     * block was dirty; D3D11 binds that buffer at the stage's b0, D3D12 copies
     * `data` into a fresh per-frame cbuffer slice and points the stage's root
     * CBV at it (no buffer renaming). Optional: NULL on backends whose
     * uniforms are program-wide (OpenGL) or that have no such stages. */
    void  (*bind_stage_constants)(int stage, void *backend_buffer,
                                  const void *data, size_t size);

    /* Adapter of the device this backend has open, for vio_gpu_info(): name
     * (UTF-8, backend-owned) and dedicated video memory in bytes (0 if unknown,
     * e.g. WARP or unified memory without a working-set figure). Leaves both
     * outputs untouched while the backend has no device. NULL => unknown. */
    void  (*gpu_info)(const char **name, uint64_t *vram_bytes);

    /* vio_backend_info(): negotiated API / shading-language level, device
     * families and capabilities. Returns 0 when filled, -1 without a device.
     * NULL => the function reports false. */
    int   (*describe)(vio_backend_description *out);

    /* Shading-rate image (VIO_FEATURE_SHADING_RATE_IMAGE): tiles_x * tiles_y
     * VIO_SHADING_RATE_* bytes, row by row; rates == NULL clears the image.
     * Sticky across frames like set_shading_rate. 0 on success, -1 otherwise. */
    int   (*set_shading_rate_image)(const unsigned char *rates, int tiles_x, int tiles_y);
    /* Edge of one image tile in pixels; 0 without the feature. */
    int   (*shading_rate_tile_size)(void);
    /* vio_texture_index() (VIO_FEATURE_BINDLESS): write `backend_texture`
     * (create_texture's handle, 2D) into slot 0..VIO_BINDLESS_MAX-1 of the
     * context's texture table that shaders read as Set 1 binding 0. The
     * frontend owns slot allocation and keeps the texture alive. 0 = ok. */
    /* texture: the backend texture for VIO_BINDLESS_KIND_2D / _ARRAY, the
     * vio_cubemap_object for _CUBE; NULL clears the slot (released, retired). */
    int   (*bindless_set)(int slot, void *texture, int kind);
    /* Inline ray tracing (VIO_FEATURE_RAY_QUERY): build the bottom- and
     * top-level structures of `desc` (returns the backend handle or NULL),
     * free them (deferred while a frame may still use them), and bind one for
     * the following draws and dispatches at the GLSL binding of the shader's
     * accelerationStructureEXT (NULL unbinds). */
    void *(*create_acceleration_structure)(const vio_as_desc *desc);
    void  (*destroy_acceleration_structure)(void *as);
    void  (*bind_acceleration_structure)(void *as, int binding);
    /* Mesh pipelines (VIO_FEATURE_MESH_SHADER): launch x * y * z task groups
     * (mesh groups without a task stage) with the bound mesh pipeline, or read
     * {x, y, z} uint32 records from a storage buffer. NULL => no mesh stages. */
    void  (*draw_mesh_tasks)(uint32_t x, uint32_t y, uint32_t z);
    void  (*draw_mesh_tasks_indirect)(void *args_buffer, int max_draws, size_t offset);
    /* Sampler feedback (VIO_FEATURE_SAMPLER_FEEDBACK) on a create_texture
     * handle: bind its MinMip feedback map (created on first use) for the
     * following draws - NULL unbinds -; decode it into one byte per region
     * (*out malloc'd, 0xFF = never sampled); clear it. 0 on success. */
    int   (*sampler_feedback_bind)(void *backend_texture);
    int   (*sampler_feedback_read)(void *backend_texture, unsigned char **out,
                                   int *regions_x, int *regions_y, int *region_px);
    int   (*sampler_feedback_clear)(void *backend_texture);
    /* Cooperative matrices (VIO_FEATURE_COOPERATIVE_MATRIX): the subgroup-scope
     * shapes the device multiplies (GL_KHR_cooperative_matrix coopmat<T,
     * gl_ScopeSubgroup, ...>), up to `max` into `out`. Returns the count, 0
     * without the feature. NULL => none. */
    int   (*cooperative_matrix_shapes)(vio_coopmat_shape *out, int max);
    /* Ray tracing pipeline (VIO_FEATURE_RAYTRACING): build the pipeline and
     * its shader binding table (NULL on failure, the backend warns), free it,
     * and launch w * h * d raygen invocations synchronously against the bound
     * acceleration structure with `count` storage buffers. The buffers are
     * readable through read_buffer afterwards. 0 on success, -1 otherwise. */
    void *(*create_rt_pipeline)(const vio_rt_pipeline_desc *desc);
    void  (*destroy_rt_pipeline)(void *pipeline);
    int   (*trace_rays)(void *pipeline, const vio_rt_buffer_binding *buffers, int count, int w, int h, int d);
    /* Work graphs (VIO_FEATURE_WORK_GRAPHS): build an executable graph from an
     * HLSL lib_6_8 source whose CPU-fed entry node is `entry` and takes records
     * of record_size bytes (NULL + *error on failure, error is emalloc'd);
     * bind a storage buffer at u<slot> (0..7, space 0, raw or structured);
     * dispatch count records (synchronous outside a frame, recorded into the
     * frame inside one; bound buffers are readable with read_buffer after). */
    void *(*create_work_graph)(const char *hlsl, const char *entry, int record_size, char **error);
    void  (*destroy_work_graph)(void *graph);
    void  (*work_graph_bind_buffer)(void *graph, void *buffer, int slot);
    void  (*dispatch_graph)(void *graph, const void *records, int count);

    /* How a supported feature is reached when it is not the API's own stage or
     * call (vio_feature_info): a short static description such as "compute
     * kernels", or NULL when the feature is native or unsupported. NULL slot =>
     * everything the backend reports is native. */
    const char *(*feature_emulation)(vio_feature feature);

    /* Named GPU timestamp in the open frame (vio_gpu_timestamp): 1 = recorded,
     * 0 = no frame open, no timestamps or VIO_GPU_MARKS_MAX reached. gpu_marks
     * returns the marks of the most recently completed frame (NULL = none yet).
     * NULL slots => no named timestamps. */
    int (*gpu_mark)(const char *name);
    const vio_gpu_mark_result *(*gpu_marks)(void);

    /* Called before every mesh draw (vio_draw, vio_draw_instanced,
     * vio_submit_batch, vio_draw_indirect, vio_draw_instanced_from_buffer)
     * with the mesh's layout: the backend reads each vertex input at the mesh's
     * offset (input layout / PSO variant). NULL slot => the backend uses the
     * mesh's own vertex description already (OpenGL VAOs). */
    void (*apply_mesh_layout)(const vio_mesh_layout *layout);

    /* 1 when VIO_FEATURE_MULTIVIEW is reached by instancing that vio_shader
     * sets up in the GLSL (vio_glsl_multiview_instancing): views x instances
     * per draw, per-instance data stepping every `views` instances, the view's
     * layer from the vertex stage. NULL / 0 => native views (or SPIRV-Cross's
     * own emulation on Metal). */
    int (*multiview_via_instancing)(void);

    /* 1 when geometry / tessellation stages cannot read the view themselves
     * (SPIRV-Cross' HLSL backend takes SV_ViewID in VS and PS only): vio_shader
     * then forwards it from the vertex stage (vio_glsl_multiview_forward). */
    int (*multiview_view_from_vertex)(void);

    /* vio_adapters() (A6): the adapters this backend can open, without a context
     * (OpenGL: the live context's only). Fills up to `max` entries, preferred
     * (discrete) first, and returns the count. */
    int (*enumerate_adapters)(vio_adapter_info *out, int max);

    /* Glyph atlas filled on demand (A33): upload an R8 sub-rectangle (w*h bytes,
     * tightly packed, top-down) into font_obj's atlas at (x, y). NULL => the
     * shaping path rasterizes every glyph up front, as before. */
    int (*update_font_atlas)(void *font_obj, const unsigned char *r8, int x, int y, int w, int h);

    /* vio_acceleration_structure_update (A14): new instances over the structure's
     * existing bottom levels (vio_as_instance.geometry indexes them). refit = 1:
     * same instance count and geometries, only transforms change - update the top
     * level in place; 0: rebuild it. Outside a frame; synchronous. 0 = done. */
    int (*update_acceleration_structure)(void *as, const vio_as_instance *instances, int count, int refit);

    /* vio_bind_fragment_storage_buffer (VIO_FEATURE_FRAGMENT_STORAGE, A15): the
     * storage buffer (create_buffer handle, NULL unbinds) for the fragment stage's
     * writable std430 block at `binding` (0..VIO_MAX_FRAGMENT_STORAGE-1), for
     * every following draw until changed. read_buffer of a buffer a draw wrote
     * waits for those draws (mid-frame: the frame so far). 0 = done. */
    int (*bind_fragment_storage)(void *backend_buffer, int binding);

    /* Recorded draw sequences (vio_bundle, BUNDLE-PLAN.md, OPEN-ITEMS A38). A
     * backend that records natively starts a recording for the pass open now
     * (begin_bundle; NULL = no native recording, the records are replayed through
     * the common draw path), during which the draw path records instead of
     * drawing; end_bundle closes it (0 = usable). draw_bundle plays it inside a
     * frame (0 = done, -1 = does not fit the open pass: record again);
     * destroy_bundle frees it. bundle_method names the mechanism. */
    void       *(*begin_bundle)(void);
    int         (*end_bundle)(void *backend_bundle);
    int         (*draw_bundle)(void *backend_bundle);
    void        (*destroy_bundle)(void *backend_bundle);
    const char *(*bundle_method)(void);

    /* 1 when NDC +Y lands in row 0 of a target (D3D, Vulkan in vio, Metal), 0 on
     * OpenGL (row 0 = NDC -Y). vio_upscale turns NDC-space jitter and motion
     * into storage space with it. */
    int         rt_origin_top;
    /* 1 when vio rewrites the GLSL clip z [-w, w] of the last vertex-processing
     * stage to the API's [0, w] (D3D, Vulkan, Metal since 2.40): the depth buffer
     * then holds (ndc_z + 1) / 2 on every backend, as on OpenGL. */
    int         clip_z_remap;
    /* Bind the comparison sampler state at `slot` for the texture just bound
     * there (a sampler*Shadow in the shader). NULL when the backend picks it
     * itself from the shader (Vulkan, Metal, OpenGL). SAMPLER-LIMITS-PLAN. */
    void        (*bind_compare_sampler)(void *texture, int slot);
    /* Textures and sampler states ONE shader stage can bind in the backend's
     * binding model - the driver's / hardware's limits, not vio's
     * (SAMPLER-LIMITS-PLAN). The context's texture units are the smaller of
     * the two (the API couples a texture and its sampler per unit). NULL =
     * 16 / 16. */
    void        (*texture_limits)(int *textures, int *samplers);
    /* Bytes ONE stage's default uniform block may hold in the backend's constant
     * buffers - the API's limit, not vio's (D3D: 4096 x 16, Vulkan:
     * maxUniformBufferRange). A larger block fails vio_shader with a warning. NULL
     * or 0 = no limit vio knows of (OpenGL sets uniforms one by one, Metal binds a
     * buffer). */
    int         (*uniform_block_limit)(void);
    /* vio_begin(['present' => …]) (VIO_FEATURE_EXPLICIT_PRESENT), called right
     * before begin_frame: VIO_PRESENT_YES presents the swapchain at vio_end even
     * when a target was bound before vio_begin or is still bound at the end,
     * VIO_PRESENT_NO neither acquires nor presents nor copies into the headless
     * capture, VIO_PRESENT_AUTO keeps the backend's old rule. NULL: vio_end skips
     * present (and the GL swap) for VIO_PRESENT_NO and does nothing else. */
    void        (*set_frame_present)(int mode);
    /* The render target an immediate-mode backend has bound right now (OpenGL),
     * NULL = the screen. vio_begin unbinds it so begin_frame clears the screen,
     * and binds it again afterwards: a bind before vio_begin acts like one right
     * after it (it used to be dropped for the headless FBO, or cleared). */
    void       *(*bound_render_target)(void);

    /* vio_upscale through the platform's own scaler (UPSCALE-PLAN phase 3,
     * MetalFX): upscale_method names it for a mode (NULL = portable passes);
     * upscale_native scales the backend texture into attachment 0 of a render
     * target inside the frame (0 = done, else the portable passes run). */
    const char *(*upscale_method)(int mode);
    int         (*upscale_native)(void *src_backend_texture, void *dst_render_target, int mode);

    /* GPU video encoding without a CPU copy (VIDEO-ENCODE-PLAN phase 2):
     * encode_device hands out the native device an FFmpeg hardware device can
     * wrap (*api = VIO_ENCODE_API_*); encode_copy_frame copies the last finished
     * frame (the one vio_read_pixels returns) into slice `slice` of a texture of
     * that device, same size and format as the swapchain (0 = done). */
    void       *(*encode_device)(int *api);
    int         (*encode_copy_frame)(void *dst_texture, int slice, int width, int height);

    /* Native temporal upscalers (vio_upscaler_*, TEMPORAL-S3; types and the
     * provider layer in src/upscale/vio_upscale.h). All optional: NULL = the
     * backend has none (vio_upscaler_supported() is false with a reason).
     * upscaler_supported: 1 when provider `provider` (VIO_UPSCALER_*) runs on the
     *   open device, else 0 and `reason` says why (missing library, ...). No warning.
     * upscaler_create: a provider context for the description, NULL + reason.
     * upscaler_dispatch: records the upscale on the frame's command list (only
     *   between begin_frame and end_frame); the bound target stays bound. 0 = done.
     * upscaler_query: version / library (upscaler NULL: of `provider`) or the
     *   upscaler's sizes and GPU memory. 0 = filled.
     * upscaler_destroy: waits for the GPU work that references it, then frees it.
     * upscaler_device_requirements: what device creation enabled for `provider`
     *   (Vulkan: features a provider uses when present), comma separated. */
    int   (*upscaler_supported)(int provider, char *reason, size_t reason_len);
    void *(*upscaler_create)(const struct _vio_upscale_create_desc *desc, char *reason, size_t reason_len);
    int   (*upscaler_dispatch)(void *upscaler, const struct _vio_upscale_dispatch_desc *desc, char *err, size_t err_len);
    int   (*upscaler_query)(void *upscaler, int provider, struct _vio_upscale_query *out);
    void  (*upscaler_destroy)(void *upscaler);
    int   (*upscaler_device_requirements)(int provider, char *out, size_t out_len);
    /* TEMPORAL-S4, optional: the render size `provider` wants for `quality` at
     * the display size on the open device (DLSS: NGX optimal settings, FSR: its
     * fixed ratios). 1 = filled; 0 = provider not usable / mode not offered,
     * reason filled, no warning. upscaler_create with render size 0 uses it. */
    int   (*upscaler_render_size)(int provider, int quality, int display_w, int display_h,
                                  int *render_w, int *render_h, char *reason, size_t reason_len);
    /* upscaler_prepare: starts `provider`'s first-use work on a worker thread and
     * returns at once. 1 = started, running or already usable; 0 = not usable or the
     * provider cannot prepare away from this thread (reason filled, upscaler_state
     * tells which).
     * upscaler_state: VIO_UPSCALE_PREPARE_*, never blocks and never starts anything.
     * upscaler_timings: what host and provider measured, up to `max` entries. */
    int   (*upscaler_prepare)(int provider, char *reason, size_t reason_len);
    int   (*upscaler_state)(int provider, char *reason, size_t reason_len);
    int   (*upscaler_timings)(int provider, struct _vio_upscale_timing *out, int max);

    /* ── Further windows (vio_window, DESKTOP-APP-PLAN Phase 4) ─────────
     * create_swapchain: a swapchain for another platform window on the same
     * device (cfg: its size, headless, vsync); NULL = cannot. set_swapchain:
     * the one the next frame, present and read_pixels use (NULL = the main
     * window's); the frontend switches before vio_begin / read and back after.
     * destroy_swapchain: frees it (never the active one; switch away first). */
    void *(*create_swapchain)(void *platform_window, const vio_config *cfg);
    void  (*set_swapchain)(void *swapchain);
    void  (*destroy_swapchain)(void *swapchain);
    /* OpenGL: the framebuffer a window frame renders into (the frontend binds it
     * like the headless FBO), resized to the window first. 0 = none. */
    unsigned int (*swapchain_fbo)(void *swapchain);

    /* ── Persistent instance buffers (vio_instance_buffer) ───────────────
     * 1 = the backend draws vio_draw_instanced_buffer / batch 'instances' =>
     * VioInstanceBuffer straight from a GPU vertex buffer created through the
     * create_buffer slot (type VIO_BUFFER_VERTEX with data, updated through
     * update_buffer). 0 = the frontend keeps a CPU copy and draws from it like
     * vio_draw_instanced (correct everywhere, no upload saving). */
    int   persistent_instance_buffers;
    /* 1 = the frontend (vio_mesh_free_object) releases a mesh's backend_vb /
     * backend_ib through destroy_buffer when the mesh is freed (backends whose
     * meshes are plain create_buffer buffers and have no destroy_mesh slot).
     * destroy_buffer must cope with a buffer the open frame or a frame in
     * flight still reads, and with one that outlived its context. */
    int   release_mesh_buffers;
    /* 1 = the backend keeps no process-wide device state, so any number of
     * contexts may be alive at once (null). Every other backend holds one
     * device per process: a second context would initialise over the first. */
    int   concurrent_contexts;
} vio_backend;

/* The one live context of a backend: claim it for `owner`, release what `owner`
 * holds (safe to repeat), and ask whether it is taken. */
int  vio_backend_busy(const vio_backend *backend);
void vio_backend_claim(const vio_backend *backend, const void *owner);
void vio_backend_release(const void *owner);

#define VIO_MAX_FRAGMENT_STORAGE 4
/*
 * Backend extensions call this in their MINIT to register themselves.
 * Returns 0 on success, -1 on failure (e.g., registry full, version mismatch).
 */
int vio_register_backend(const vio_backend *backend);

/*
 * Find a registered backend by name. Returns NULL if not found.
 */
const vio_backend *vio_find_backend(const char *name);

/*
 * Get the best available backend (Vulkan > Metal > OpenGL).
 * Returns NULL if no backends are registered.
 */
const vio_backend *vio_get_auto_backend(void);
/* Auto selection that ignores the listed backends (vio_create retries after a failed device open). */
const vio_backend *vio_get_auto_backend_skip(const vio_backend **skip, int skip_count);

/*
 * Get the number of registered backends.
 */
int vio_backend_count(void);

/*
 * Get the name of a registered backend by index. Returns NULL if out of range.
 */
const char *vio_get_backend_name(int index);

#endif /* VIO_BACKEND_H */
