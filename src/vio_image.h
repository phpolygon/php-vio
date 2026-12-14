/*
 * Image decoding for vio: the only way to stb_image.
 */
#ifndef VIO_IMAGE_H
#define VIO_IMAGE_H

/* Same contract as stbi_load(): malloc'ed pixels, NULL on failure. Safe to call
 * from a worker thread. */
unsigned char *vio_image_load(const char *path, int *width, int *height, int *channels, int desired_channels);
void vio_image_free(void *pixels);
const char *vio_image_failure_reason(void);

#endif
