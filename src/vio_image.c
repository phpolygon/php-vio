/*
 * vio's own stb_image, private to this file.
 *
 * A static runtime links other extensions into the same binary, and php-glfw
 * compiles stb_image with STBI_MALLOC = emalloc under the usual stbi_* names.
 * static-php-cli drops vio's copy there, so vio's calls ended up in that one and
 * vio_texture_load_async() allocated PHP memory on a worker thread (segfault).
 * STB_IMAGE_STATIC keeps every symbol local, so no build can rebind them, and
 * the allocator stays malloc.
 */
#include "vio_image.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic ignored "-Wunused-function"
#endif

#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#include "../vendor/stb/stb_image.h"

unsigned char *vio_image_load(const char *path, int *width, int *height, int *channels, int desired_channels)
{
    return stbi_load(path, width, height, channels, desired_channels);
}

void vio_image_free(void *pixels)
{
    stbi_image_free(pixels);
}

const char *vio_image_failure_reason(void)
{
    return stbi_failure_reason();
}
