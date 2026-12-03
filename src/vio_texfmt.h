/*
 * php-vio - Texture data formats (GAP-PHASE5 Block 9)
 *
 * Shared size arithmetic for texture uploads: RGBA8 / R8 and the block-
 * compressed BC1 / BC3 / BC4 / BC5 / BC7 formats (4x4 blocks of 8 or 16
 * bytes). Data handed to vio_texture(['format', 'layers', 'mip_levels']) is
 * level-major with the layers consecutive inside a level, every image tightly
 * packed - the KTX2 level layout, so a KTX2 payload maps 1:1.
 */

#ifndef VIO_TEXFMT_H
#define VIO_TEXFMT_H

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include "../include/vio_types.h"

static inline int vio_texfmt_is_astc(int f)
{
    return f >= VIO_FORMAT_ASTC_4x4 && f <= VIO_FORMAT_ASTC_8x8;
}

static inline int vio_texfmt_is_compressed(int f)
{
    return (f >= VIO_FORMAT_BC1 && f <= VIO_FORMAT_BC7) || vio_texfmt_is_astc(f);
}

/* Bytes per block, 0 for uncompressed formats. */
static inline int vio_texfmt_block_bytes(int f)
{
    switch (f) {
        case VIO_FORMAT_BC1: case VIO_FORMAT_BC4: return 8;
        case VIO_FORMAT_BC3: case VIO_FORMAT_BC5: case VIO_FORMAT_BC7: return 16;
        case VIO_FORMAT_ASTC_4x4: case VIO_FORMAT_ASTC_5x5: case VIO_FORMAT_ASTC_6x6: case VIO_FORMAT_ASTC_8x8: return 16;
        default: return 0;
    }
}

/* Block edge in texels: 4 for BC, N for ASTC NxN, 1 uncompressed. */
static inline int vio_texfmt_block_dim(int f)
{
    switch (f) {
        case VIO_FORMAT_ASTC_5x5: return 5;
        case VIO_FORMAT_ASTC_6x6: return 6;
        case VIO_FORMAT_ASTC_8x8: return 8;
        default: return vio_texfmt_block_bytes(f) ? 4 : 1;
    }
}

/* Formats with an sRGB twin ('srgb' => true). R8, BC4 and BC5 have none. */
static inline int vio_texfmt_has_srgb(int f)
{
    return f == VIO_FORMAT_RGBA8 || f == VIO_FORMAT_BC1 || f == VIO_FORMAT_BC3 || f == VIO_FORMAT_BC7
        || vio_texfmt_is_astc(f);
}

/* Average of four sRGB-encoded 8-bit values, taken in linear space and encoded
 * again (rounded in sRGB space, as the GPU does). For the CPU mip filters;
 * alpha is linear and must not go through here. Render thread only. */
static inline uint8_t vio_srgb_average4(uint8_t a, uint8_t b, uint8_t c, uint8_t d)
{
    static float to_linear[256];
    static float edge[255];   /* linear value halfway (in sRGB space) between code i and i + 1 */
    static int ready = 0;
    if (!ready) {
        for (int i = 0; i < 511; i++) {
            double s = (double)i / 510.0;
            float lin = (float)(s <= 0.04045 ? s / 12.92 : pow((s + 0.055) / 1.055, 2.4));
            if (i & 1) edge[i / 2] = lin;
            else       to_linear[i / 2] = lin;
        }
        ready = 1;
    }
    float v = (to_linear[a] + to_linear[b] + to_linear[c] + to_linear[d]) * 0.25f;
    int lo = 0, hi = 255;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (v > edge[mid]) lo = mid + 1;
        else               hi = mid;
    }
    return (uint8_t)lo;
}

/* Colour channels the format carries (what a shader reads back as non-zero). */
static inline int vio_texfmt_channels(int f)
{
    switch (f) {
        case VIO_FORMAT_R8: case VIO_FORMAT_BC4: return 1;
        case VIO_FORMAT_BC5: return 2;
        default: return 4;
    }
}

/* Bytes per row of texels (uncompressed) or per row of blocks (compressed). */
static inline size_t vio_texfmt_row_pitch(int f, int w)
{
    int bb = vio_texfmt_block_bytes(f), bd = vio_texfmt_block_dim(f);
    if (bb) return (size_t)((w + bd - 1) / bd) * (size_t)bb;
    return (size_t)w * (f == VIO_FORMAT_R8 ? 1u : 4u);
}

/* Rows in one image: texel rows, or block rows for compressed formats. */
static inline size_t vio_texfmt_rows(int f, int h)
{
    int bd = vio_texfmt_block_dim(f);
    return vio_texfmt_block_bytes(f) ? (size_t)((h + bd - 1) / bd) : (size_t)h;
}

static inline size_t vio_texfmt_image_size(int f, int w, int h)
{
    return vio_texfmt_row_pitch(f, w) * vio_texfmt_rows(f, h);
}

/* Total bytes of a level-major payload: every level holds `layers` images. */
static inline size_t vio_texfmt_data_size(int f, int w, int h, int layers, int levels)
{
    size_t total = 0;
    if (layers < 1) layers = 1;
    if (levels < 1) levels = 1;
    for (int l = 0; l < levels; l++) {
        total += vio_texfmt_image_size(f, w, h) * (size_t)layers;
        w = w > 1 ? w / 2 : 1;
        h = h > 1 ? h / 2 : 1;
    }
    return total;
}

/* Full mip chain length for a w x h image. */
static inline int vio_texfmt_full_mip_count(int w, int h)
{
    int n = 1, m = w > h ? w : h;
    while (m > 1) { m /= 2; n++; }
    return n;
}

#endif /* VIO_TEXFMT_H */
