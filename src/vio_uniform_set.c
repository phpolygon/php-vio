/*
 * php-vio - Immutable uniform set object (vio_uniform_set, vio_submit_packed)
 */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "vio_uniform_set.h"

zend_class_entry *vio_uniform_set_ce = NULL;
static zend_object_handlers vio_uniform_set_handlers;

static zend_object *vio_uniform_set_create_object(zend_class_entry *ce)
{
    vio_uniform_set_object *us = zend_object_alloc(sizeof(vio_uniform_set_object), ce);
    us->names  = NULL;
    us->values = NULL;
    us->count  = 0;
    memset(us->cache, 0, sizeof(us->cache));
    us->cache_next = 0;
    zend_object_std_init(&us->std, ce);
    object_properties_init(&us->std, ce);
    us->std.handlers = &vio_uniform_set_handlers;
    return &us->std;
}

static void vio_uniform_set_free_object(zend_object *obj)
{
    vio_uniform_set_object *us = vio_uniform_set_from_obj(obj);
    for (int i = 0; i < us->count; i++) zend_string_release(us->names[i]);
    if (us->names) efree(us->names);
    if (us->values) efree(us->values);
    for (int i = 0; i < VIO_USET_CACHE; i++) {
        if (us->cache[i].res) efree(us->cache[i].res);
    }
    zend_object_std_dtor(&us->std);
}

void vio_uniform_set_register(void)
{
    zend_class_entry ce;
    INIT_CLASS_ENTRY(ce, "VioUniformSet", NULL);
    vio_uniform_set_ce = zend_register_internal_class(&ce);
    vio_uniform_set_ce->ce_flags |= ZEND_ACC_FINAL | ZEND_ACC_NO_DYNAMIC_PROPERTIES | ZEND_ACC_NOT_SERIALIZABLE;
    vio_uniform_set_ce->create_object = vio_uniform_set_create_object;

    memcpy(&vio_uniform_set_handlers, &std_object_handlers, sizeof(zend_object_handlers));
    vio_uniform_set_handlers.offset    = offsetof(vio_uniform_set_object, std);
    vio_uniform_set_handlers.free_obj  = vio_uniform_set_free_object;
    vio_uniform_set_handlers.clone_obj = NULL;
}
