/* SPDX-License-Identifier: GPL-3.0-only */
#include "Bridge.h"
#include "LxrHostState.h"

struct LxrMacInstance {
    void *slots[LXR_HOST_SLOT_COUNT];
};

LXR_HOST_TLS void **lxr_host_slots;
static _Thread_local LxrMacInstance *current;

#define DECLARE(key) void *lxr_host_create_##key(void); void lxr_host_destroy_##key(void *);
LXR_HOST_PARTS(DECLARE)
#undef DECLARE

#define CREATE(key) lxr_host_create_##key,
static void *(*const factories[])(void) = {LXR_HOST_PARTS(CREATE)};
#undef CREATE
#define DESTROY(key) lxr_host_destroy_##key,
static void (*const destructors[])(void *) = {LXR_HOST_PARTS(DESTROY)};
#undef DESTROY

LxrMacInstance *lxr_mac_instance_bind(LxrMacInstance *instance)
{
    LxrMacInstance *previous = current;
    current = instance;
    lxr_host_slots = instance ? instance->slots : NULL;
    return previous;
}

LxrMacInstance *lxr_mac_instance_create(void)
{
    LxrMacInstance *instance = calloc(1, sizeof(*instance));
    if (!instance) return NULL;
    for (unsigned index = 0; index < LXR_HOST_SLOT_COUNT; ++index) {
        instance->slots[index] = factories[index]();
        if (!instance->slots[index]) {
            lxr_mac_instance_destroy(instance);
            return NULL;
        }
    }
    LxrMacInstance *previous = lxr_mac_instance_bind(instance);
    lxr_mac_init();
    lxr_mac_instance_bind(previous);
    return instance;
}

void lxr_mac_instance_destroy(LxrMacInstance *instance)
{
    if (!instance) return;
    if (current == instance) lxr_mac_instance_bind(NULL);
#ifdef FREAKIT_SAFE
    extern void av_sample_release_host(void *);
    if (instance->slots[LXR_HOST_SLOT_AvSample])
        av_sample_release_host(instance->slots[LXR_HOST_SLOT_AvSample]);
#endif
    for (unsigned index = 0; index < LXR_HOST_SLOT_COUNT; ++index)
        destructors[index](instance->slots[index]);
    free(instance);
}
