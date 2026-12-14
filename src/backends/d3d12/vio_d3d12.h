/*
 * php-vio - Direct3D 12 Backend
 */

#ifndef VIO_D3D12_H
#define VIO_D3D12_H

#include "../../../include/vio_backend.h"

#ifdef HAVE_D3D12

#include <d3d12.h>
#include <dxgi1_4.h>
/* dxgi1_5.h: IDXGIFactory5 + DXGI_FEATURE_PRESENT_ALLOW_TEARING, needed to query
 * variable-refresh / uncapped-present support. Ships in every Windows 10 SDK that
 * also has d3d12.h, which config.w32 already requires. Mirrors the D3D11 backend. */
#include <dxgi1_5.h>
#include <d3dcompiler.h>

/* Present flag is a #define in dxgi.h; guard for very old SDKs. The swapchain flag
 * (DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING = 2048) is an enum member from the same
 * header generation as dxgi1_5.h, so it needs no fallback. */
#ifndef DXGI_PRESENT_ALLOW_TEARING
#define DXGI_PRESENT_ALLOW_TEARING 0x00000200UL
#endif

/* Backbuffers == in-flight frame slots: how many frames the CPU may run ahead of
 * the GPU. begin_frame() waits on frames[frame_index].fence_value before it may
 * Reset that slot's allocator, so this number IS the pipeline depth.
 *
 * At 2 the CPU blocks on the submit->present->fence round trip of the frame two
 * back; with a cheap scene that latency — not the GPU work — becomes the
 * frame-time floor. A third slot absorbs it.
 *
 * It is NOT hardcoded to 3, because the count also divides the per-frame SRV,
 * constant-buffer and instance-heap slices: going 2 -> 3 shrinks every slice from
 * 1/2 to 1/3 of its heap. A scene already close to a heap limit would start
 * overflowing. So the default stays at the long-standing 2 (no silent regression
 * for existing games) and a game opts in:
 *
 *     vio_create('d3d12', ['frame_count' => 3, ...]);
 *
 * Runtime value: vio_d3d12.frame_count (clamped to [MIN, MAX]). Everything
 * downstream — swapchain BufferCount, ResizeBuffers, frames[], and the heap
 * slices — reads that field, never a macro. The macro below only sizes the
 * fixed-length frames[] array. */
#define VIO_D3D12_MIN_FRAME_COUNT     2
#define VIO_D3D12_MAX_FRAME_COUNT     3
#define VIO_D3D12_FRAME_COUNT_DEFAULT 2
/* Shader-visible CBV/SRV/UAV heap: static views from the top, the per-frame table
 * rings below them (one slice per frame in flight). Every draw that binds a new
 * texture set takes VIO_D3D12_SRV_TABLE_SIZE descriptors from its frame's slice, so a
 * frame with a mirrored second scene pass needs well over 30k. 262144 x 32 bytes
 * per heap (staging + shader-visible) = 16 MB; resource binding tier 1 allows 1M. */
#define VIO_D3D12_MAX_SRV_DESCRIPTORS 262144

/* Size of the SMALL per-draw table (SAMPLER-LIMITS-PLAN): a draw whose shader
 * reads at most this many texture registers gets a block of exactly this size,
 * deduplicated and cached like before; a larger shader gets a block of its own
 * register count (up to vio_d3d12.units, the backend's real limit), uncached.
 * Former meaning: */
/* Size of the per-draw SRV descriptor table (root param [2], registers t0..tN-1).
 * Must cover the highest texture register any shader binds. The mesh shader uses
 * t0 (albedo) plus four sampler2DShadow at t4..t7 (SPIRV-Cross assigns depth
 * samplers starting at register 4 — see vio_shader_reflect.c). Sized to 16 to
 * leave headroom for shaders that combine several regular textures with the
 * shadow registers, so no shadow SRV is ever dropped at bind time. */
#define VIO_D3D12_SRV_TABLE_SIZE 16

/* Per-draw SAMPLER descriptor table (root param [4], registers s0..): one
 * sampler per texture register, regular or comparing - a comparison sampler
 * (sampler*Shadow) gets VIO_D3D12_SAMPLER_COMBO_COMPARE at its register
 * (SAMPLER-LIMITS-PLAN; until then s12..s15 were static comparison samplers).
 *
 * Before the GAP-PLAN (Phase 1) s0..s7 were static LINEAR/WRAP samplers, so a
 * texture's filter / wrap / anisotropy were silently ignored on D3D12 (NEAREST
 * pixel-art blurred, CLAMP sprites bled). Now every texture carries the index of
 * a pre-built sampler combination (filter x wrap x anisotropy) in a CPU-only
 * "combo" heap and the per-draw flush copies the eight bound combos into a
 * shader-visible per-frame ring, exactly like the SRV table. */
#define VIO_D3D12_SAMPLER_TABLE_SIZE  VIO_D3D12_SRV_TABLE_SIZE
#define VIO_D3D12_SAMPLER_ANISO_LEVELS 5     /* 1, 2, 4, 8, 16 */
/* filter x wrap x anisotropy, then one comparison sampler (LESS_EQUAL, linear,
 * border white - the former static shadow sampler). */
#define VIO_D3D12_SAMPLER_COMBO_COMPARE (2 * 3 * VIO_D3D12_SAMPLER_ANISO_LEVELS)
#define VIO_D3D12_SAMPLER_COMBOS      (VIO_D3D12_SAMPLER_COMBO_COMPARE + 1)
/* Shader-visible sampler heaps are capped at 2048 descriptors by D3D12. */
#define VIO_D3D12_SAMPLER_HEAP_CAPACITY 2048
/* Distinct sampler sets remembered per frame (each set = one 8-descriptor
 * block); the ring is only advanced for a set not seen this frame. */
#define VIO_D3D12_SAMPLER_SET_CACHE    64
/* Distinct LARGE sampler sets (a shader reading more than VIO_D3D12_SAMPLER_TABLE_SIZE
 * registers) remembered per frame. A large block is as long as the shader's highest
 * register (e.g. 18), so one frame's ring slice holds only a few dozen of them: without
 * this cache every draw of such a shader took a fresh block, the ring ran dry after
 * ~40 draws and every later draw - whatever its shader - kept the last block built. */
#define VIO_D3D12_SAMPLER_BIG_CACHE    16

/* Upload queue (GAP-PLAN 4.1): allocators in flight before a submit has to
 * wait for its own previous upload. */
#define VIO_D3D12_UPLOAD_ALLOCATORS    3

/* Buffer upload batch (vio_update_buffer and buffer seed data): a persistently
 * mapped UPLOAD ring the copies are staged in, and the allocators the batch
 * list cycles through. The ring starts at URING_INITIAL bytes and doubles up to
 * URING_MAX while every byte is still in flight; a single copy above
 * URING_MAX_COPY takes its own staging buffer as before. */
#define VIO_D3D12_UBATCH_ALLOCATORS    8
#define VIO_D3D12_URING_INITIAL        (1u << 20)
#define VIO_D3D12_URING_MAX            (64u << 20)
#define VIO_D3D12_URING_MAX_COPY       (8u << 20)

/* Graphics root-signature parameter indices (d3d12_create_root_signature).
 * [0..4] is the long-standing layout; [5..13] mirror the per-stage cbuffer,
 * SRV table and sampler table for the optional geometry / hull / domain
 * stages (D3D12 needs a separate root parameter per shader visibility). */
#define VIO_D3D12_RP_VS_CBV       0
#define VIO_D3D12_RP_PS_CBV       1
#define VIO_D3D12_RP_PS_SRV       2
#define VIO_D3D12_RP_VS_STORAGE   3   /* root SRV t0, vertex storage (Path B) */
#define VIO_D3D12_RP_PS_SAMPLER   4
#define VIO_D3D12_RP_GS_CBV       5
#define VIO_D3D12_RP_HS_CBV       6
#define VIO_D3D12_RP_DS_CBV       7
#define VIO_D3D12_RP_GS_SRV       8
#define VIO_D3D12_RP_HS_SRV       9
#define VIO_D3D12_RP_DS_SRV       10
#define VIO_D3D12_RP_GS_SAMPLER   11
#define VIO_D3D12_RP_HS_SAMPLER   12
#define VIO_D3D12_RP_DS_SAMPLER   13
#define VIO_D3D12_RP_ACCEL        14  /* root SRV t0, space9: ray-query acceleration structure (all stages) */
#define VIO_D3D12_RP_DRAW_PARAMS  15  /* 2 root constants b13 (VERTEX): gl_BaseVertex / gl_BaseInstance below SM 6.8 */
#define VIO_D3D12_RP_PS_UAV       16  /* [16..19] root UAVs u4..u7 (PIXEL): fragment storage buffers 0..3 (A15) */
#define VIO_D3D12_RP_VS_SRV       20  /* SRV table t0.. (VERTEX): vertex textures (A28) */
#define VIO_D3D12_RP_VS_SAMPLER   21  /* sampler table s0.. (VERTEX) */
#define VIO_D3D12_RP_STORAGE_MORE 22  /* [22..24] root SRVs t1..t3 space2: graphics storage buffers 1..3 (vertex / mesh + task) */
#define VIO_D3D12_RP_BINDLESS     25  /* SRV table t0.. space1 (unbounded): vio_texture_index (Tier 2+) */
#define VIO_D3D12_RP_FEEDBACK     26  /* UAV table u0 space2 (PIXEL): sampler feedback map (only with the feature) */
#define VIO_D3D12_RP_COUNT        27
/* Static samplers of the bindless table: s1..s4, s7 and s8 in space 1 (vio_sampler .. vio_sampler_aniso_clamp). */
#define VIO_D3D12_BINDLESS_SAMPLERS 6
/* Storage buffers a vertex / mesh / task stage reads: binding 0 at [3], 1..3 at [22..24]. */
#define VIO_D3D12_GRAPHICS_STORAGE 4

/* Compiled shader set: vertex + pixel, plus optional geometry / hull / domain
 * bytecode (NULL when the vio_shader has no such stage). */
typedef struct _vio_d3d12_shader {
    ID3DBlob *vs_blob;
    ID3DBlob *ps_blob;
    ID3DBlob *gs_blob;
    ID3DBlob *hs_blob;
    ID3DBlob *ds_blob;
    /* GLSL tessellation translated by vio (vio_tess_hlsl.c): both stages'
     * SPIR-V, kept for hull shader variants per patch size, and the input
     * patch size hs_blob was built for. NULL / 0 for HLSL overrides. */
    uint32_t *tess_tcs, *tess_tes;
    size_t    tess_tcs_size, tess_tes_size;
    uint32_t  hs_input_points;
    UINT      compile_flags;
    int       writes_shading_rate;   /* the vertex stage writes SV_ShadingRate (gl_PrimitiveShadingRateEXT) */
    /* Mesh pipeline (VIO_FEATURE_MESH_SHADER): vs_blob holds the MESH shader
     * (ms_6_x), as_blob the optional amplification (task) shader. */
    int       is_mesh;
    ID3DBlob *as_blob;
    int       uses_bindless;         /* reads the bindless table (register space 1, BINDLESS-PLAN.md) */
    int       uses_draw_params;      /* reads gl_BaseVertex / gl_BaseInstance from the b13 root constants */
    int       uses_feedback;         /* the pixel stage writes a FeedbackTexture2D (u0, space2) */
    int       tex_regs;              /* texture registers the shader reads (highest + 1, sampler plan) */
} vio_d3d12_shader;

/* Pipeline = PSO + root signature reference */
typedef struct _vio_d3d12_pipeline {
    ID3D12PipelineState    *pso;              /* single-sample variant */
    D3D12_PRIMITIVE_TOPOLOGY topology;
    UINT                     vertex_stride;
    /* MSAA variants (GAP-PHASE5 Block 1): a PSO bakes its SampleDesc, so drawing
     * into a target with 2 / 4 / 8 samples needs its own variant. Built lazily
     * from pso_desc (SampleDesc.Count = 1 template) the first time the pipeline
     * is bound while such a target is bound; index = log2(samples). */
    /* ... and per mesh layout (vio_mesh_layout.key, 0 = dense; OPEN-ITEMS-PLAN A31). */
    struct { DXGI_FORMAT fmt; UINT samples; uint32_t layout; int depth32; ID3D12PipelineState *pso; } pso_variants[16];
    int                      pso_variant_count;
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pso_desc;
    D3D12_INPUT_ELEMENT_DESC *input_elements;  /* owned; referenced by pso_desc */
    int                     *input_locations;  /* owned; vertex location of each element */
    int                      input_count;
    char                   (*sem_names)[24];   /* owned; semantic names of matrix columns */
    UINT                     stencil_ref;      /* OMSetStencilRef */
    int                      has_gs, has_hs, has_ds;  /* replicate SRV / sampler tables */
    ID3DBlob                *hs_variant;       /* owned; hull shader for this pipeline's patch size */
    int                      view_count;       /* multiview: view instancing views (2..4), 0 = off */
    int                      writes_shading_rate; /* the shader's vertex stage writes SV_ShadingRate */
    /* Mesh pipeline: pso_desc.VS carries the mesh shader, as_blob (borrowed from
     * the shader) the amplification stage; built through the pipeline-state
     * stream with vio_d3d12.mesh_root_signature. */
    int                      is_mesh;
    ID3DBlob                *as_blob;
    int                      uses_bindless;    /* the shader reads the bindless table */
    int                      uses_draw_params; /* the vertex stage reads the draw-parameter root constants */
    int                      uses_feedback;    /* the pixel stage writes sampler feedback */
    int                      tex_regs;         /* from the shader: per-draw table length */
} vio_d3d12_pipeline;

/* Buffer wrapper */
typedef struct _vio_d3d12_buffer {
    ID3D12Resource  *resource;
    ID3D12Resource  *upload_resource;  /* staging buffer for default heap resources */
    vio_buffer_type  type;
    size_t           size;
    int              binding;
    int              stride;           /* structured element stride (bytes); 0 => raw/4 */
    D3D12_GPU_VIRTUAL_ADDRESS gpu_address;
    /* 1 => DEFAULT-heap (GPU-local) resource: static vertex / index buffers
     * created with initial data (GAP-PLAN 4.2). Not CPU-mappable — updates go
     * through a staging copy on the upload queue. */
    int              default_heap;
    /* Compute readback: a READBACK-heap staging buffer the output (UAV) buffer's
     * contents are copied into by dispatch_compute, so vio_storage_buffer_read
     * can Map+memcpy without re-running the GPU. Lazily created on first read. */
    ID3D12Resource  *readback_resource;
    size_t           readback_size;    /* valid bytes currently in readback_resource */
    /* Frame serial in which an in-frame async dispatch last used this buffer
     * as a UAV: the resource is then in UNORDERED_ACCESS on the frame list and an
     * indirect draw must transition it (GAP-PHASE5 Block 8). Otherwise it rests in
     * COMMON / GENERIC_READ, which promote implicitly. */
    UINT64           uav_live_serial;
    int              fs_dirty;          /* written by a draw since the last readback (A15) */
} vio_d3d12_buffer;

/* Max storage-buffer bindings per compute pipeline (SRV t# + UAV u#). */
#define VIO_D3D12_COMPUTE_MAX_BINDINGS 8
/* Dispatch descriptor blocks the compute heap starts with (one block per
 * dispatch; the heap doubles while every block is still in use by the GPU). */
#define VIO_D3D12_COMPUTE_HEAP_BLOCKS 64
/* Upper bound for the growth (x 2*MAX_BINDINGS descriptors, far below the
 * 1,000,000 of resource binding tier 1). At the bound the frame list is
 * flushed instead. */
#define VIO_D3D12_COMPUTE_HEAP_MAX_BLOCKS 16384

/* One recorded storage-buffer binding on a compute pipeline. */
typedef struct _vio_d3d12_compute_binding {
    struct _vio_d3d12_buffer *buffer;  /* the bound storage buffer */
    int slot;                          /* shader register index (t# or u#) */
    int access;                        /* 0 = READ (SRV), 1 = WRITE (UAV) */
    int element_count;                 /* NumElements for the structured view */
    int stride;                        /* StructureByteStride */
} vio_d3d12_compute_binding;

/* Compute pipeline = compute PSO + cs blob + recorded bindings + params buffer.
 *
 * The root signature is PER-PIPELINE and DATA-DRIVEN from SPIR-V reflection: the
 * CBV register (b#), the SRV table base register (t#) and the UAV table base
 * register (u#) are read from the actual transpiled shader, NOT hardcoded. This
 * is required because the canonical SDF shader uses DISTINCT GLSL bindings
 * (boxes=0, dist=1, Params=2) which spirv-cross maps to t0 / u1 / b2 — a shared
 * t0/u0/b0 root signature would mismatch the shader (debug-layer error 882). */
typedef struct _vio_d3d12_compute_pipeline {
    ID3D12PipelineState *pso;
    ID3D12RootSignature *root_signature;  /* per-pipeline, built from reflection */
    ID3DBlob            *cs_blob;
    vio_d3d12_compute_binding srvs[VIO_D3D12_COMPUTE_MAX_BINDINGS];
    int                 srv_count;
    vio_d3d12_compute_binding uavs[VIO_D3D12_COMPUTE_MAX_BINDINGS];
    int                 uav_count;
    /* Storage images (RWTexture2D/3D): a texture UAV descriptor is written into
     * the UAV table region at (slot - uav_base_reg) at dispatch time. */
    struct { struct _vio_d3d12_texture *tex; int slot; int access; } images[VIO_D3D12_COMPUTE_MAX_BINDINGS];
    int                 image_count;
    /* Reflected register layout (filled at pipeline creation):
     *   cbv_register   — the Params UBO's HLSL register (b#); -1 if no UBO.
     *   srv_base_reg   — lowest readonly  storage-buffer register (t#); table base.
     *   uav_base_reg   — lowest writeonly storage-buffer register (u#); table base.
     * The SRV/UAV descriptor ranges use these as BaseShaderRegister so a buffer
     * bound at GLSL binding=slot lands on register t{slot}/u{slot}. */
    int                 cbv_register;
    int                 srv_base_reg;
    int                 uav_base_reg;
    int                 uses_accel;   /* the kernel queries an acceleration structure: root SRV [3] t0, space9 */
    int                 uses_bindless; /* reads the bindless table (spaces 1 / 3 / 4): root table [4] */
    int                 raw_buffers;   /* GLSL kernel: SPIRV-Cross emits (RW)ByteAddressBuffer, so every storage view is raw */
    /* Params constant block. An UPLOAD-heap buffer, persistently re-mapped by
     * compute_set_uniforms (256-byte aligned per the CB requirement). Bound to
     * the reflected cbv_register. */
    ID3D12Resource     *params_buf;
    size_t              params_capacity;  /* allocated bytes (256-aligned) */
    size_t              params_size;      /* bytes actually staged */
    /* CPU copy of the staged params (params_capacity bytes). An async dispatch
     * recorded into the frame copies it into the frame's cbuffer slice, because
     * params_buf is only read when the GPU runs the list - after the CPU may
     * have staged the values of a later dispatch or of the next frame. */
    unsigned char      *params_cpu;
} vio_d3d12_compute_pipeline;

/* Texture wrapper */
typedef struct _vio_d3d12_texture {
    ID3D12Resource          *resource;
    ID3D12Resource          *upload_resource;
    D3D12_CPU_DESCRIPTOR_HANDLE srv_cpu;
    D3D12_GPU_DESCRIPTOR_HANDLE srv_gpu;
    UINT srv_gen;   /* SRV heap generation srv_cpu was taken from */
    int width;
    int height;
    int depth;   /* > 0 for 3D / volume textures */
    /* Index into the sampler combo heap (vio_d3d12_sampler_combo()). 0 ==
     * LINEAR / REPEAT / no anisotropy, i.e. what the old static samplers did —
     * so a calloc'd wrapper (render-target textures) keeps the legacy look. */
    int sampler_index;
    int mip_levels;    /* 1, or the full chain for 'mipmaps' => true */
    int channels;      /* 1 (R8) or 4 (RGBA8) — for update_texture / mip gen */
    int layers;        /* > 1 for texture arrays (GAP-PHASE5 Block 9) */
    int compressed;    /* BC format: no update_texture, no mip generation */
    /* Sampler feedback (VIO_FEATURE_SAMPLER_FEEDBACK), created on first use:
     * the MinMip feedback map (rests in UNORDERED_ACCESS), its UAV in the
     * staging heap (ClearUnorderedAccessViewUint's CPU handle) and at the same
     * index in the shader-visible heap, the R8_UINT decode target (rests in
     * RESOLVE_DEST), and the region size / count of the map. */
    ID3D12Resource             *fb_map;
    ID3D12Resource             *fb_decoded;
    D3D12_CPU_DESCRIPTOR_HANDLE fb_uav_cpu;
    D3D12_GPU_DESCRIPTOR_HANDLE fb_uav_gpu;
    int                         fb_region, fb_rx, fb_ry;
    /* Colour attachment wrappers (vio_render_target_texture): the owning
     * vio_render_target_object and the attachment, so a 'storage' target binds
     * as a compute storage image in its own format and resource state. */
    void                       *rt_owner;
    int                         rt_attachment;
} vio_d3d12_texture;

/* Per-frame resources */
typedef struct _vio_d3d12_frame {
    ID3D12CommandAllocator  *cmd_allocator;
    ID3D12Resource          *render_target;
    D3D12_CPU_DESCRIPTOR_HANDLE rtv_handle;
    UINT64                   fence_value;
} vio_d3d12_frame;

/* Simple linear descriptor allocator for CBV/SRV/UAV heap */
typedef struct _vio_d3d12_descriptor_heap {
    ID3D12DescriptorHeap *heap;
    UINT                  descriptor_size;
    UINT                  capacity;
    UINT                  count;
} vio_d3d12_descriptor_heap;

/* Shader-visible CBV/SRV/UAV heap carved into equal blocks, one block per GPU
 * job recorded with its own descriptors (compute dispatch, ray trace, mip
 * generation). A block recorded into the open frame list belongs to that frame
 * slot (owner = slot + 1) until begin_frame has waited for the slot's fence; a
 * job that executes and waits on its own list keeps none. With no free block
 * the heap doubles (the old heap is parked until the GPU is done with it), so
 * descriptors still in flight are never overwritten and no job waits; only at
 * the growth bound is the GPU flushed once. Descriptors behind the blocks
 * (`extra`) belong to the owner (the compute heap keeps the bindless table
 * there). */
typedef struct _vio_d3d12_block_heap {
    ID3D12DescriptorHeap *heap;
    UINT                  block_descs;  /* descriptors per block */
    UINT                  blocks;       /* blocks in the current heap */
    UINT                  max_blocks;   /* growth bound */
    UINT                  next;         /* next block to try */
    unsigned char        *owner;        /* [blocks]: 0 free, else slot + 1 */
    UINT                  held[VIO_D3D12_MAX_FRAME_COUNT];
} vio_d3d12_block_heap;

/* Global D3D12 state */
typedef struct _vio_d3d12_state {
    /* Device & queues */
    ID3D12Device              *device;
    ID3D12CommandQueue        *cmd_queue;
    ID3D12GraphicsCommandList *cmd_list;

    /* DXGI */
    IDXGISwapChain3           *swapchain;
    IDXGIFactory4             *factory;
    UINT                       frame_index;   /* frame slot: allocator, fence, heap slices, rings */
    /* Back buffer of the loaded swapchain (frames[back_index].render_target / rtv_handle).
     * Separate from the frame slot since a second window (vio_window) presents
     * its own swapchain through the same slots. */
    UINT                       back_index;

    /* Tearing support (DXGI flag contract + VRR). Same as the D3D11 backend.
     *
     * NOT a throughput fix. Measured on a 144Hz display: without these flags a
     * windowed FLIP_DISCARD swapchain at SyncInterval=0 already presents at
     * thousands of fps. DWM does not block Present(0,0) — it drops frames it never
     * shows. Do not re-add a comment claiming otherwise.
     *
     * What the flags buy: VRR (G-Sync / FreeSync) does not engage on a flip-model
     * swapchain without DXGI_PRESENT_ALLOW_TEARING, and a tear-allowed present
     * reaches scan-out without waiting for a vblank boundary.
     *
     * Both halves are required and must agree:
     *   - DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING at creation AND on every ResizeBuffers
     *     (ResizeBuffers REPLACES the flag set — it does not keep it like it keeps
     *     BufferCount/Format), and
     *   - DXGI_PRESENT_ALLOW_TEARING in the Present() flags argument, only ever
     *     with SyncInterval == 0.
     *
     * tearing_supported is the IDXGIFactory5 CheckFeatureSupport result, cached once
     * at init. swapchain_flags is the exact flag set the swapchain was created with —
     * ResizeBuffers MUST be given this same value. */
    int                        tearing_supported;  /* DXGI_FEATURE_PRESENT_ALLOW_TEARING */
    UINT                       swapchain_flags;    /* DXGI_SWAP_CHAIN_FLAG_* used at creation */
    /* Waitable swapchain (GAP-PHASE5 Block 5): the frame-latency waitable object
     * begin_frame blocks on, and the latency it was set to (0 = not waitable). */
    HANDLE                     frame_latency_waitable;
    int                        frame_latency;
    /* HDR10 output (GAP-PHASE5 Block 6): backbuffer format (RGBA8 or RGB10A2),
     * whether the ST 2084 colour space is active, paper-white nits. */
    DXGI_FORMAT                swapchain_format;
    int                        hdr_output;
    float                      hdr_paper_white;
    /* HDR composite (vio_create 'hdr_composite', needs hdr_output): every draw to
     * the screen lands in hdr_layer (swapchain format, display-referred values
     * blended like an SDR backbuffer); end_frame PQ-encodes it into the
     * swapchain buffer in one fullscreen pass. The layer stays in
     * RENDER_TARGET state outside that pass. */
    int                        hdr_composite;
    ID3D12Resource            *hdr_layer;
    ID3D12DescriptorHeap      *hdr_layer_rtv_heap;
    D3D12_CPU_DESCRIPTOR_HANDLE hdr_layer_rtv;
    ID3D12DescriptorHeap      *hdr_encode_heap;   /* shader-visible, one SRV: the layer */
    ID3D12RootSignature       *hdr_encode_rs;
    ID3D12PipelineState       *hdr_encode_pso;
    /* Shader model in use (GAP-PHASE5 Block 7): 6 => DXC / DXIL, else FXC 5.1.
     * shader_model_version is the profile as major * 10 + minor (60..69, 610 for 6.10, with
     * DXC: the highest the device and DXC / dxil.dll accept; 51 with FXC) and
     * the SPIRV-Cross HLSL target. wave_ops: OPTIONS1.WaveOps (subgroups). */
    int                        shader_model;
    int                        shader_model_version;
    int                        wave_ops;
    int                        barycentrics;   /* OPTIONS3.BarycentricsSupported (SM 6.1) */
    int                        int64_ops;      /* OPTIONS1.Int64ShaderOps (64-bit integers in shaders) */
    int                        native16;       /* OPTIONS4.Native16BitShaderOpsSupported under SM 6.2+ */
    /* Bindless table (vio_texture_index): ResourceBindingTier >= 2; the
     * VIO_BINDLESS_MAX descriptors from bindless_base up in the shader-visible
     * SRV heap are reserved for it (root parameter [14]). */
    int                        bindless;
    UINT                       bindless_base;
    /* CPU-only mirror of the bindless table: the source every copy into a
     * shader-visible heap reads (graphics block and the compute heap's block). */
    ID3D12DescriptorHeap      *bindless_cpu_heap;
    int                        view_instancing; /* OPTIONS3.ViewInstancingTier (multiview, SV_ViewID needs SM 6.1) */
    int                        raytracing_tier; /* OPTIONS5.RaytracingTier (ray query needs 1.1 + SM 6.5) */
    /* Sampler feedback: OPTIONS7.SamplerFeedbackTier >= 0.9, SM 6.5, ID3D12Device8 and
     * the bindless root layout (root parameter [16] follows [15]). fb_bound is the
     * texture whose map vio_sampler_feedback_bind() selected; fb_null_gpu the
     * feedback UAV of a private 8x8 texture / map pair (fb_null_tex / fb_null_map)
     * for feedback shaders drawn without one - D3D12 has no null feedback UAV
     * (created on demand). */
    int                        sampler_feedback;
    struct _vio_d3d12_texture *fb_bound;
    D3D12_GPU_DESCRIPTOR_HANDLE fb_null_gpu;
    ID3D12Resource            *fb_null_tex;
    ID3D12Resource            *fb_null_map;
    /* Variable rate shading (GAP-PHASE5 Block 12): D3D12_VARIABLE_SHADING_RATE_TIER
     * (0 = none), the additional-rates cap (2x4 / 4x2 / 4x4), the sticky rate
     * (vio_shading_rate) and the ID3D12GraphicsCommandList5 view of the frame list. */
    int                        vrs_tier;
    int                        vrs_additional_rates;
    int                        shading_rate;
    /* Shading-rate image (VIO_FEATURE_SHADING_RATE_IMAGE, Tier 2): an R8_UINT
     * texture of D3D12_SHADING_RATE values, one texel per tile. */
    int                        vrs_tile_size;      /* OPTIONS6.ShadingRateImageTileSize */
    ID3D12Resource            *vrs_image;
    int                        vrs_image_w, vrs_image_h;
    int                        vrs_image_active;
    int                        vrs_image_in_source; /* resource is in SHADING_RATE_SOURCE (after the first upload) */
    ID3D12GraphicsCommandList5 *cmd_list5;
    ID3D12GraphicsCommandList1 *cmd_list1;   /* SetViewInstanceMask (multiview) */
    /* Mesh shaders (VIO_FEATURE_MESH_SHADER): OPTIONS7.MeshShaderTier, the
     * root signature variant whose VS parameters are MESH-visible (+ the task
     * stage's CBV), DispatchMesh's command list interface and the
     * DISPATCH_MESH command signature (all created on first use). */
    int                        mesh_tier;
    ID3D12RootSignature       *mesh_root_signature;
    ID3D12GraphicsCommandList6 *cmd_list6;
    ID3D12CommandSignature    *cmdsig_mesh;
    /* Work graphs (VIO_FEATURE_WORK_GRAPHS): OPTIONS21.WorkGraphsTier under
     * SM 6.8+ (10 = D3D12_WORK_GRAPHS_TIER_1_0). */
    int                        work_graphs_tier;
    /* Agility SDK (vio_create(['agility_sdk' => dir])): the SDK version the
     * device runs on (0 = OS runtime) and the ID3D12SDKConfiguration1 /
     * ID3D12DeviceFactory that made it (released after the device). */
    int                        agility_sdk;
    /* Agility 1.620 capabilities; 0 on runtimes that do not know the queries. */
    int                        async_commands;       /* D3D12_ASYNC_COMMANDS_IMPL */
    int                        fence_barriers_tier;
    int                        dump_file_tier;
    int                        dump_file_os;
    /* Agility 1.621 capabilities, queried at runtime. */
    int                        uav_of_depth;
    int                        groupshared_limit_cs;   /* bytes, 0 = query unknown */
    IUnknown                  *agility_config;
    IUnknown                  *agility_factory;
    /* Indirect draws (GAP-PHASE5 Block 8): command signatures for DrawIndexed
     * (stride 20) and Draw (stride 16) arguments, created on first use. */
    ID3D12CommandSignature    *cmdsig_indexed;
    ID3D12CommandSignature    *cmdsig_plain;
    /* ... and with the draw-parameter root constants in front (strides 28 / 24),
     * over records copied into a per-frame ring (OPEN-ITEMS-PLAN A11). */
    ID3D12CommandSignature    *cmdsig_indexed_dp;
    ID3D12CommandSignature    *cmdsig_plain_dp;
    ID3D12Resource            *dp_buf[VIO_D3D12_MAX_FRAME_COUNT];
    UINT64                     dp_cap[VIO_D3D12_MAX_FRAME_COUNT];
    UINT64                     dp_used[VIO_D3D12_MAX_FRAME_COUNT];
    /* Counts begin_frame() calls (never 0 inside a frame): buffers remember the
     * serial of the frame whose list holds them in UNORDERED_ACCESS. */
    UINT64                     frame_serial;
    /* GPU mip generation (GAP-PHASE5 Block 11): one compute dispatch per level
     * (bilinear SampleLevel at the destination texel centre == 2x2 box filter),
     * SRV/UAV pair per level in a small dedicated shader-visible heap. */
    ID3D12RootSignature       *mipgen_rs;
    ID3D12PipelineState       *mipgen_pso;
    /* One block (2 * VIO_D3D12_MIPGEN_MAX_LEVELS descriptors) per generate /
     * depth-mip / depth-resolve call, fenced like the compute heap. */
    vio_d3d12_block_heap       mipgen_heap;
    int                        mipgen_failed;
    ID3D12RootSignature       *dmip_rs;        /* depth mip reduction (A26) */
    ID3D12PipelineState       *dmip_pso;
    ID3D12PipelineState       *dmip_resolve_pso; /* depth_only MSAA resolve (A24) */

    /* Debug-layer InfoQueue, resolved ONCE at init and owned for the device's
     * lifetime (released in shutdown). NULL whenever the debug layer is inactive,
     * i.e. in every release run.
     *
     * d3d12_drain_info_queue() runs on every begin_frame. It used to
     * QueryInterface the device each call — a COM QI that, in a release build,
     * failed every single frame to re-discover a fact already known at startup.
     * Caching turns the per-frame cost into one pointer test. */
    ID3D12InfoQueue           *info_queue;

    /* Selected-adapter info, captured once at init from DXGI_ADAPTER_DESC1 of
     * the adapter we actually created the device on. Read back by vio_gpu_info().
     * gpu_name is UTF-8 (converted from the WCHAR Description); empty if unknown.
     * vram_bytes = DedicatedVideoMemory; 0 if unknown (e.g. WARP/headless). */
    char                       gpu_name[256];
    uint64_t                   vram_bytes;
    uint32_t                   vendor_id;        /* vio_backend_info (A4) */
    char                       driver[32];
    int                        software_adapter; /* WARP */

    /* Index of the most recently presented backbuffer. frame_index is
     * updated to the NEXT buffer right after Present(), so code paths
     * that want to read the just-rendered frame (vio_read_pixels) must
     * use this instead. Initialised to 0 before any Present happens. */
    UINT                       last_presented_frame_idx;

    /* Descriptor heaps */
    ID3D12DescriptorHeap      *rtv_heap;
    UINT                       rtv_descriptor_size;
    UINT                       dsv_descriptor_size;   /* layered render targets: one DSV per layer */
    ID3D12DescriptorHeap      *dsv_heap;
    vio_d3d12_descriptor_heap  srv_heap;          /* GPU-visible CBV/SRV/UAV */
    ID3D12DescriptorHeap      *srv_staging_heap;  /* CPU-only staging mirror for srv_heap. D3D12
                                                   * forbids CopyDescriptorsSimple from reading a
                                                   * shader-visible heap (CPU write-only); static
                                                   * texture SRVs live here so they can be the
                                                   * source operand when flush_srv_table mirrors
                                                   * them into the per-frame shader-visible region. */

    /* Depth buffer */
    ID3D12Resource            *depth_buffer;

    /* Synchronization */
    ID3D12Fence               *fence;
    HANDLE                     fence_event;
    UINT64                     fence_value;

    /* Per-frame resources */
    /* Sized to the maximum; only the first frame_count slots are ever used. */
    vio_d3d12_frame            frames[VIO_D3D12_MAX_FRAME_COUNT];

    /* In-flight frame slots actually in use. Set once from vio_config::frame_count
     * (clamped to [MIN, MAX]) and read by every downstream consumer — swapchain
     * BufferCount, ResizeBuffers, the frames[] loops, and the per-frame heap
     * slices. Never read the macro for these. */
    UINT                       frame_count;

    /* Root signature (shared across all pipelines) */
    ID3D12RootSignature       *root_signature;

    /* Compute root signature: [0] root CBV b0, [1] SRV table (t0..), [2] UAV
     * table (u0..), ALL visibility, no input-assembler flag. Created lazily on
     * first compute dispatch (so non-compute runs pay nothing), released at
     * shutdown. Paired with a dedicated shader-visible CBV/SRV/UAV heap used
     * solely by compute dispatches, kept fully separate from the graphics
     * srv_heap and its per-frame partitioning. */
    ID3D12RootSignature       *compute_root_signature;
    /* Shader-visible, compute-only: one block (MAX SRVs + MAX UAVs) per
     * dispatch / ray trace, then the bindless table. */
    vio_d3d12_block_heap       compute_heap;
    UINT                       compute_srv_descriptor_size;
    int                        compute_async_pending;/* async dispatches recorded, not yet waited */

    /* Currently bound render target (NULL = backbuffer). current_rtv is
     * attachment 0; MRT targets fill current_rtvs[1..count-1] as well so
     * d3d12_clear can clear every attachment. */
    D3D12_CPU_DESCRIPTOR_HANDLE current_rtv;
    D3D12_CPU_DESCRIPTOR_HANDLE current_rtvs[VIO_MAX_COLOR_ATTACHMENTS];
    int                         current_rtv_count;
    D3D12_CPU_DESCRIPTOR_HANDLE current_dsv;
    int current_rt_width;
    int current_rt_height;
    int current_has_rtv;  /* 0 = depth-only when offscreen */
    int current_rt_samples; /* sample count of the bound target (1 = swapchain / single-sample) */
    DXGI_FORMAT current_rt_format; /* colour format of the bound target (UNKNOWN = depth-only) */
    int current_rt_depth32; /* bound target has a D32 float depth buffer ('storage' depth_only), else D24S8 */
    void *current_bound_rt; /* vio_render_target_object* for barrier tracking */
    void *pending_bound_rt; /* vio_render_target_object* requested via vio_bind_render_target
                             * while the command list was closed (before vio_begin); applied
                             * by vio_begin once the frame's command list is open. */
    int frame_present;      /* vio_begin 'present' of the open frame: VIO_PRESENT_* */
    int latency_wait_skip;  /* the last frame was not presented: no frame-latency wait */

    /* Pending texture bindings (flushed before each draw into a contiguous SRV block) */
    /* Texture registers one draw can use (SAMPLER-LIMITS-PLAN): Resource
     * Binding Tier 1 = 16 (its sampler limit), Tier 2/3 = what one frame's slice
     * of the 2048-entry shader-visible sampler heap holds. The pending tables
     * have this many entries. */
    int                          units;
    int                          texture_limit; /* SRVs one stage can bind (vio_backend_info) */
    int                          warp;          /* the device runs on WARP (software rasterizer) */
    int                          pending_high;  /* highest bound register + 1 */
    D3D12_CPU_DESCRIPTOR_HANDLE *pending_srvs;      /* CPU handles of bound textures */
    int                         *pending_srv_valid; /* 1 if slot has a texture */
    /* Sampler combo index bound at register s0..s7 (parallel to pending_srvs
     * for t0..t7). Written by d3d12_bind_texture / vio_d3d12_bind_srv_slot. */
    int                         *pending_samplers;

    /* Sampler heaps (GAP-PLAN Phase 1). sampler_combo_heap is CPU-only and
     * holds every filter x wrap x anisotropy combination once; sampler_heap is
     * the shader-visible per-frame ring the flush copies 8-descriptor blocks
     * into. sampler_set_cache remembers the blocks built THIS frame so a
     * sampler set that repeats (the common case — a whole frame usually uses
     * one or two) re-points root param 4 instead of consuming ring space. */
    ID3D12DescriptorHeap      *sampler_combo_heap;
    ID3D12DescriptorHeap      *sampler_heap;
    UINT                       sampler_descriptor_size;
    UINT                       sampler_frame_base;
    UINT                       sampler_frame_offset;
    UINT                       sampler_frame_capacity;
    struct {
        int                         combos[VIO_D3D12_SAMPLER_TABLE_SIZE];
        D3D12_GPU_DESCRIPTOR_HANDLE gpu;
    }                          sampler_set_cache[VIO_D3D12_SAMPLER_SET_CACHE];
    int                        sampler_set_count;
    /* Large sets of this frame: slot k of sampler_big_pool (units ints each, slot
     * VIO_D3D12_SAMPLER_BIG_CACHE is the scratch for the set being looked up). */
    int                       *sampler_big_pool;
    struct {
        int                         len;
        UINT64                      stamp;      /* last use, for eviction */
        D3D12_GPU_DESCRIPTOR_HANDLE gpu;
    }                          sampler_big_cache[VIO_D3D12_SAMPLER_BIG_CACHE];
    int                        sampler_big_count;
    int                        sampler_big_last;   /* slot hit by the previous large draw, -1 none */
    UINT64                     sampler_big_clock;
    int                        sampler_exhausted_warned;
    D3D12_GPU_DESCRIPTOR_HANDLE sampler_table_gpu;      /* block bound at root param 4 */
    int                         sampler_table_bound;    /* 1 => sampler_table_gpu is current */

    /* Upload queue (GAP-PLAN 4.1): allocator ring + shared list, the fence
     * value each allocator's last submission signalled, and the staging
     * buffers waiting for their fence before they can be released. */
    ID3D12CommandAllocator    *upload_allocs[VIO_D3D12_UPLOAD_ALLOCATORS];
    UINT64                     upload_alloc_fence[VIO_D3D12_UPLOAD_ALLOCATORS];
    int                        upload_alloc_idx;
    ID3D12GraphicsCommandList *upload_list;
    UINT64                     upload_last_fence;
    /* Any COM object (staging buffers, PSOs freed after vio_end) released once
     * the fence passes. */
    struct { IUnknown *res; UINT64 fence; } *upload_retire;
    int                        upload_retire_count;
    int                        upload_retire_cap;

    /* Buffer upload batch. vio_update_buffer on a DEFAULT-heap buffer used to
     * create a committed UPLOAD resource, record one copy on the upload list and
     * submit it - per call (~0.5 ms on an RTX 2080). Now the bytes go into a
     * persistently mapped UPLOAD ring (uring) and the copy is recorded into an
     * open batch list (ubatch_list); the batch is submitted once, right before
     * the next ExecuteCommandLists of any kind (d3d12_execute_lists) or GPU
     * wait. So it still executes before the frame list of the frame it was
     * written in - and before a sync dispatch / readback that follows - exactly
     * like the old per-call submission, without a resource or a submit per call.
     * Ring bytes are counted monotonically (offset = counter % uring_cap); each
     * submitted batch leaves a span {fence, end} and the tail advances past it
     * once the fence has passed. ubatch_ranges: the copies of the open batch,
     * to order overlapping writes into the same buffer. */
    ID3D12Resource            *uring;
    unsigned char             *uring_mapped;
    UINT64                     uring_cap;
    UINT64                     uring_head;
    UINT64                     uring_tail;
    struct { UINT64 fence; UINT64 end; } *uring_spans;
    int                        uring_span_count;
    int                        uring_span_cap;
    ID3D12GraphicsCommandList *ubatch_list;
    ID3D12CommandAllocator    *ubatch_allocs[VIO_D3D12_UBATCH_ALLOCATORS];
    UINT64                     ubatch_alloc_fence[VIO_D3D12_UBATCH_ALLOCATORS];
    int                        ubatch_alloc_idx;
    int                        ubatch_open;
    struct { ID3D12Resource *res; UINT64 begin, end; } *ubatch_ranges;
    int                        ubatch_range_count;
    int                        ubatch_range_cap;

    /* Pre-built block of VIO_D3D12_SRV_TABLE_SIZE null SRVs in the staging heap
     * (GAP-PLAN 4.3): flush_srv_table copies it with one CopyDescriptorsSimple
     * instead of issuing 16 CreateShaderResourceView(NULL) calls per rebuild. */
    D3D12_CPU_DESCRIPTOR_HANDLE null_srv_block;
    int                         null_srv_block_valid;

    /* Per-frame linear SRV descriptor allocator (contiguous blocks for descriptor tables).
     *
     * The descriptor heap is split each begin_frame: indices [0, srv_heap.count)
     * are static SRVs (one per texture/render-target/cubemap, monotonically
     * appended via d3d12_alloc_srv_descriptor); the remainder is partitioned
     * into vio_d3d12.frame_count equal regions, one per in-flight frame slot.
     * Per-frame writes never touch indices below srv_heap.count, so they can
     * never overwrite a static SRV — even when the game loads enough textures
     * (fonts × sizes, sprites, language flags, etc.) to push the static count
     * past any compile-time reservation. */
    UINT                       srv_frame_offset;        /* current allocation offset in srv_heap */
    UINT                       srv_frame_base;          /* base of THIS frame's region (recomputed each begin_frame) */
    UINT                       srv_frame_capacity;      /* descriptors per frame slot (recomputed each begin_frame) */

    /* SRV-table flush dedup (Lever #1 amplifier).
     *
     * flush_srv_table builds a fresh 16-descriptor block + SetGraphicsRootDescriptorTable
     * before EVERY draw. When the bound texture set is unchanged between draws (the common
     * case in a material-sorted opaque batch) the previously-built block is still valid for
     * the rest of THIS frame, so we re-point root param 2 at the cached GPU handle and skip
     * the 16 CreateShaderResourceView (null) + up-to-16 CopyDescriptorsSimple rebuild.
     *
     * The dedup is CONTENT-based (compares pending_srvs against the last-flushed snapshot)
     * so it is correct for every caller, including the 2D batch renderer which writes
     * pending_srvs directly (bypassing d3d12_bind_texture). srv_table_bound is forced to 0
     * at begin_frame (the per-frame ring rebases, so last frame's GPU handle is stale) and on
     * d3d12_bind_pipeline (SetGraphicsRootSignature/SetDescriptorHeaps may reset root param 2).
     */
    D3D12_CPU_DESCRIPTOR_HANDLE srv_flushed[VIO_D3D12_SRV_TABLE_SIZE];   /* texture set baked into the cached block */
    int                         srv_flushed_valid[VIO_D3D12_SRV_TABLE_SIZE];
    D3D12_GPU_DESCRIPTOR_HANDLE srv_table_gpu;          /* GPU handle of the cached block (valid this frame) */
    int                         srv_table_bound;         /* 1 => srv_table_gpu holds a valid block bound this frame */

    /* Per-frame linear cbuffer allocator (avoids overwriting between draw calls).
     * The heap is split into vio_d3d12.frame_count equal slices (like the SRV
     * frame regions): frame N allocates ONLY inside its own slice, so the CPU
     * never overwrites memory another in-flight frame still reads via root CBV. */
    ID3D12Resource            *cbuffer_heap;          /* large UPLOAD heap */
    D3D12_GPU_VIRTUAL_ADDRESS  cbuffer_heap_gpu;
    unsigned char             *cbuffer_heap_mapped;    /* persistently mapped */
    UINT                       cbuffer_heap_offset;    /* current allocation offset */
    UINT                       cbuffer_heap_capacity;  /* total size */
    UINT                       cbuffer_frame_base;     /* base of THIS frame's slice */
    UINT                       cbuffer_frame_end;      /* end of THIS frame's slice */

    /* Dummy identity instance buffer (bound to slot 1 for non-instanced draws) */
    ID3D12Resource            *identity_instance_buf;
    D3D12_GPU_VIRTUAL_ADDRESS  identity_instance_gpu;

    /* Per-frame linear instance-data allocator (vio_draw_instanced slot-1 VBV).
     * Identical lifetime/sync semantics to the cbuffer heap above: a single
     * shared static buffer let every instanced draw in a frame alias the SAME
     * GPU VA, so at ExecuteCommandLists only the LAST-uploaded matrices survived
     * (earlier district/terminal/particle batches rendered with the wrong
     * instances -> invisible/displaced), and a mid-frame overflow Released the
     * buffer out from under already-recorded draws -> GPU use-after-free ->
     * intermittent DEVICE_REMOVED. Each draw now gets its own stable slice in
     * THIS frame's region; the other in-flight frame reads its own region. */
    ID3D12Resource            *instance_heap;          /* large UPLOAD heap */
    D3D12_GPU_VIRTUAL_ADDRESS  instance_heap_gpu;
    unsigned char             *instance_heap_mapped;    /* persistently mapped */
    UINT                       instance_heap_offset;    /* current allocation offset */
    UINT                       instance_heap_capacity;  /* total size */
    UINT                       instance_frame_base;     /* base of THIS frame's slice */
    UINT                       instance_frame_end;      /* end of THIS frame's slice */

    /* State */
    int   initialized;
    int   in_frame;     /* 1 between begin_frame() and end_frame(); cmd_list is
                         * only safe to record into while this is set. Higher-
                         * level code (VioRenderer2D, etc.) issues some calls
                         * before begin_frame() to satisfy D3D11 semantics —
                         * those become no-ops for D3D12 instead of recording
                         * onto a closed command list. */
    float clear_r, clear_g, clear_b, clear_a;
    int   clear_pending;   /* vio_clear() before vio_begin(): applied (colour + depth) by begin_frame */
    int   width, height;
    int   vsync;

    /* Debug */
    int   debug_enabled;
    int   dred_enabled;   /* 1 if DRED auto-breadcrumbs/page-fault were FORCED_ON at init */
    int   device_lost;    /* set once on first detected device-removed; gates all further
                           * Present/record so we log the cause ONCE instead of spamming
                           * "Present failed" every frame until the 64KB log fills up */

    /* GPU timestamps (GAP-PHASE5 Block 3): two TIMESTAMP queries per frame slot,
     * resolved into a READBACK buffer at end_frame and read in begin_frame once
     * the slot's fence has passed. */
    ID3D12QueryHeap *ts_heap;
    ID3D12Resource  *ts_readback;
    UINT64           ts_frequency;
    int              ts_pending[VIO_D3D12_MAX_FRAME_COUNT];
    double           last_gpu_ms;
    /* Layout of the mesh being drawn (apply_mesh_layout); PSOs pick their
     * input-layout variant from it. */
    vio_mesh_layout  mesh_layout;
    uint32_t         applied_layout_key;
    /* The last vio_d3d12_set_pso(): which list got which state. pso_on_list is
     * NULL after vio_d3d12_forget_pso(). */
    ID3D12GraphicsCommandList *pso_list;
    ID3D12PipelineState       *pso_on_list;
    /* Named marks (vio_gpu_timestamp) after the pair: VIO_GPU_TS_PER_FRAME
     * queries per slot. */
    vio_gpu_mark_names  ts_marks[VIO_D3D12_MAX_FRAME_COUNT];
    vio_gpu_mark_result ts_result;
    int                 ts_result_valid;

    /* Window reference */
    void *platform_window;
} vio_d3d12_state;

extern vio_d3d12_state vio_d3d12;
/* Bumped whenever the constant ring allocator restarts or changes heap (begin_frame, heap
 * regrow, a bundle recording starting / stopping): a root-CBV slice cached under an older
 * value no longer holds what it held (php_vio.c, per-shader cache). */
extern uint64_t vio_d3d12_cbuffer_epoch;

/* Every SetPipelineState goes through here, so a repeated one can be skipped
 * (apply_mesh_layout runs on every draw of a mesh with a layout). Whatever
 * changes a list's pipeline state another way calls vio_d3d12_forget_pso():
 * list reset or creation, ExecuteBundle, SetPipelineState1, SetProgram and
 * foreign code recording on the list. Test 326 holds the call sites to this. */
static inline void vio_d3d12_set_pso(ID3D12GraphicsCommandList *list, ID3D12PipelineState *pso)
{
    ID3D12GraphicsCommandList_SetPipelineState(list, pso);
    vio_d3d12.pso_list = list;
    vio_d3d12.pso_on_list = pso;
}

static inline void vio_d3d12_forget_pso(void)
{
    vio_d3d12.pso_on_list = NULL;
}

/* Registration */
void vio_backend_d3d12_register(void);

/* Called after GLFW window creation to set up D3D12 */
int vio_d3d12_setup_context(void *platform_window, vio_config *cfg);

/* Flush pending texture bindings into a contiguous SRV block (call before draw) */
void vio_d3d12_flush_srv_table(void);

/* Index of the pre-built sampler for (vio_filter, vio_wrap, anisotropy 1..16)
 * in the combo heap; 0 is LINEAR / REPEAT / 1x. */
int  vio_d3d12_sampler_combo(int filter, int wrap, int anisotropy);

/* Stage an SRV (by staging-heap CPU handle) + its sampler combo at texture
 * register `slot` for the next draw. The one entry point for every caller that
 * used to poke pending_srvs[] directly (cubemaps, the 2D batch). */
void vio_d3d12_bind_srv_slot(D3D12_CPU_DESCRIPTOR_HANDLE srv_cpu, int slot, int sampler_index);
/* Clear the pending texture / sampler tables (frame start, the 2D batch). */
void vio_d3d12_pending_reset(void);

/* SetDescriptorHeaps with BOTH graphics heaps (CBV/SRV/UAV + sampler). Every
 * place that (re)binds the graphics root signature must use this — a
 * SetDescriptorHeaps that omits the sampler heap makes the sampler table root
 * argument invalid at the next draw. */
void vio_d3d12_bind_graphics_heaps(ID3D12GraphicsCommandList *list);

/* Waits for GPU to finish all pending work */
void vio_d3d12_wait_for_gpu(void);

/* Record a render-target bind that vio_bind_render_target deferred because the
 * command list was closed (called before vio_begin). No-op unless one is
 * pending and the frame is open. Called from vio_begin() after begin_frame. */
void vio_d3d12_apply_pending_render_target(void);

/* Capture the composited backbuffer at its true (current swapchain) resolution
 * as top-down RGBA8. Works both mid-frame (in_frame==1: flushes the open frame
 * command list, copies the buffer being drawn THIS frame, then re-opens the
 * frame so vio_end can complete normally) and after Present (in_frame==0: reads
 * the last presented buffer). On success returns a malloc'd buffer the caller
 * must free() and writes *out_w/*out_h/*out_size; returns NULL on failure. */
unsigned char *vio_d3d12_capture_frame(int *out_w, int *out_h, size_t *out_size);

#endif /* HAVE_D3D12 */
#endif /* VIO_D3D12_H */
