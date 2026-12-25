/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LXR_HOST_STATE_H
#define LXR_HOST_STATE_H
#ifdef LXR_HOST_INSTANCES

#define LXR_HOST_PARTS(X) \
    X(Bridge) X(Host) X(ReturnMixer) X(DawOutput) X(Playback) X(Snare) X(Cymbal) \
    X(HiHat) X(Drum) X(Midi) X(Rack) X(Techno) X(TechnoCore) X(ModularHat) X(AvSample) \
    X(Mixer) X(Parameter) X(Modulation) X(Fx) X(FxBuffer) X(Duck)

#define LXR_HOST_ENUM(key) LXR_HOST_SLOT_##key,
enum { LXR_HOST_PARTS(LXR_HOST_ENUM) LXR_HOST_SLOT_COUNT };
#undef LXR_HOST_ENUM

#ifdef __cplusplus
#define LXR_HOST_LINK extern "C"
#define LXR_HOST_TLS __thread
#define LXR_HOST_NEW(type, ...) new (std::nothrow) type __VA_ARGS__
#define LXR_HOST_DELETE(type, pointer) delete static_cast<type *>(pointer)
#include <new>
#else
#define LXR_HOST_LINK extern
#define LXR_HOST_TLS __thread
#include <stdlib.h>
#include <string.h>
#define LXR_HOST_NEW(type, ...) lxr_host_copy(&(type)__VA_ARGS__, sizeof(type))
#define LXR_HOST_DELETE(type, pointer) free(pointer)
static inline void *lxr_host_copy(const void *source, size_t size)
{
    void *state = malloc(size);
    if (state) memcpy(state, source, size);
    return state;
}
#endif

LXR_HOST_LINK LXR_HOST_TLS void **lxr_host_slots;

#define LXR_HOST_STATE(type, key, ...) \
    static type hostFallback = __VA_ARGS__; \
    LXR_HOST_LINK void *lxr_host_create_##key(void) { return LXR_HOST_NEW(type, __VA_ARGS__); } \
    LXR_HOST_LINK void lxr_host_destroy_##key(void *state) { LXR_HOST_DELETE(type, state); } \
    static inline type *hostState(void) { \
        return lxr_host_slots ? (type *)lxr_host_slots[LXR_HOST_SLOT_##key] : &hostFallback; \
    }

#define LXR_HOST_ACCESSOR(type, name) \
    LXR_HOST_LINK type *lxr_host_##name(void) { return &hostState()->v_##name; }

#endif
#endif
