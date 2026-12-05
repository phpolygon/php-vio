/*
 * php-vio - Compute pipeline object (GPU compute primitive)
 */

#ifndef VIO_COMPUTE_PIPELINE_H
#define VIO_COMPUTE_PIPELINE_H

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "php.h"
#include "../include/vio_types.h"

typedef struct _vio_compute_pipeline_object {
    void        *backend_pipeline;  /* backend compute pipeline (PSO / program) */
    const void  *backend;           /* vio_backend pointer for destroy / dispatch */
    int          valid;
    /* The VioBuffer / VioTexture of each recorded binding. The backend keeps
     * their raw pointers until the slot is rebound, so each is referenced for
     * that long. Keyed by VIO_COMPUTE_HELD_KEY. */
    HashTable    held;
    zend_object  std;
} vio_compute_pipeline_object;

/* One buffer and one storage image per slot. */
#define VIO_COMPUTE_HELD_KEY(slot, is_image) ((zend_ulong)(slot) * 2 + ((is_image) ? 1 : 0))

extern zend_class_entry *vio_compute_pipeline_ce;

void vio_compute_pipeline_register(void);

/* Keep a bound object alive; lets go of what the same key held before. Call it
 * after the backend has replaced its pointer. */
void vio_compute_pipeline_hold(vio_compute_pipeline_object *p, zend_ulong key, zval *object);

static inline vio_compute_pipeline_object *vio_compute_pipeline_from_obj(zend_object *obj) {
    return (vio_compute_pipeline_object *)((char *)obj - offsetof(vio_compute_pipeline_object, std));
}

#define Z_VIO_COMPUTE_PIPELINE_P(zv) vio_compute_pipeline_from_obj(Z_OBJ_P(zv))

#endif /* VIO_COMPUTE_PIPELINE_H */
