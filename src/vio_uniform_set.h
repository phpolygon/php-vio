/*
 * php-vio - Immutable uniform set (vio_uniform_set, vio_submit_packed)
 *
 * A VioUniformSet is the parsed form of an ['u_name' => value, ...] array:
 * every value is marshalled ONCE into the typed representation vio_set_uniform
 * would build (int, float, or up to 16 floats with a nested flag), so applying
 * the set on the draw path never touches a zval again. Where each name lives in
 * a shader's constant buffers is resolved lazily on first use per shader and
 * cached on the set, keyed by the shader's serial number (never reused, so a
 * freed shader whose address is recycled cannot hit a stale entry).
 */

#ifndef VIO_UNIFORM_SET_H
#define VIO_UNIFORM_SET_H

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "php.h"
#include <stdint.h>

#define VIO_UVALUE_MAX 16

typedef enum {
    VIO_UV_NONE = 0,   /* not a uniform value: written as nothing */
    VIO_UV_INT,        /* PHP int (also a sampler's texture unit) */
    VIO_UV_FLOAT,      /* PHP float -> float32 */
    VIO_UV_ARRAY       /* float array: vecN, matN, flat or nested */
} vio_uvalue_kind;

/* One marshalled value. vals[] already holds float32, the exact bytes the
 * one-by-one vio_set_uniform call would write. */
typedef struct _vio_uvalue {
    int   kind;
    int   ival;                     /* VIO_UV_INT */
    int   count;                    /* VIO_UV_ARRAY: floats in vals[], at most VIO_UVALUE_MAX */
    int   nested;                   /* VIO_UV_ARRAY: given as an array of arrays (matrix rows) */
    float vals[VIO_UVALUE_MAX];     /* VIO_UV_FLOAT: vals[0] */
} vio_uvalue;

/* Where one name lives in one shader (see vio_uresolve in php_vio.c). */
typedef struct _vio_uresolved {
    int found;      /* the name is a uniform of the shader */
    int stage;      /* vio_shader_stage */
    int offset;     /* byte offset into the stage's constant buffer */
    int size;       /* bytes available at that offset */
    int sampler;    /* sampler index with this name, -1 = none (only looked up for ints) */
} vio_uresolved;

#define VIO_USET_CACHE 4

typedef struct _vio_uset_cache_entry {
    uint64_t        serial;         /* shader serial, 0 = empty */
    vio_uresolved  *res;            /* count entries (emalloc) */
} vio_uset_cache_entry;

typedef struct _vio_uniform_set_object {
    zend_string          **names;   /* count entries */
    vio_uvalue            *values;  /* count entries */
    int                    count;
    vio_uset_cache_entry   cache[VIO_USET_CACHE];
    int                    cache_next;
    zend_object            std;
} vio_uniform_set_object;

extern zend_class_entry *vio_uniform_set_ce;

void vio_uniform_set_register(void);

static inline vio_uniform_set_object *vio_uniform_set_from_obj(zend_object *obj) {
    return (vio_uniform_set_object *)((char *)obj - offsetof(vio_uniform_set_object, std));
}

#define Z_VIO_UNIFORM_SET_P(zv) vio_uniform_set_from_obj(Z_OBJ_P(zv))

#endif /* VIO_UNIFORM_SET_H */
