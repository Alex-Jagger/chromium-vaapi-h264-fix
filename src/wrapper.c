// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <va/va_backend.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define INIT_SYMBOL_(major, minor) __vaDriverInit_##major##_##minor
#define INIT_SYMBOL(major, minor) INIT_SYMBOL_(major, minor)
#define STRING_(value) #value
#define STRING(value) STRING_(value)
#define DRIVER_INIT INIT_SYMBOL(VA_MAJOR_VERSION, VA_MINOR_VERSION)

/* Opt-in driver proxy for the Chrome/Mesa H.264 header-order workaround. Never modify the installed
 * driver or its mapped memory. Only reorder the exact observed IDR/SPS/PPS pattern. */
typedef struct Item {
    unsigned id;
    bool h264;
    struct Item *next;
} Item;

typedef struct Buffer {
    unsigned id;
    VAContextID context;
    unsigned maps;
    VACodedBufferSegment *copy;
    struct Buffer *next;
} Buffer;

typedef struct State {
    VADriverContextP ctx;
    struct VADriverVTable real;
    void *handle;
    Item *configs, *contexts;
    Buffer *buffers;
    unsigned long inspected, matched, corrected, skipped;
    struct State *next;
} State;

static State *states;
static pthread_mutex_t guard = PTHREAD_MUTEX_INITIALIZER;

static void log_state(State *s, const char *event) {
    char line[256];
    int n = snprintf(
        line, sizeof(line),
        "AMD-H264-FIX pid=%ld event=%s inspected=%lu matched=%lu corrected=%lu skipped=%lu\n",
        (long)getpid(), event, s->inspected, s->matched, s->corrected, s->skipped);
    if (n <= 0)
        return;
    size_t len = (size_t)n < sizeof(line) ? (size_t)n : sizeof(line) - 1;
    /* Diagnostics are best effort. Never retry a short or failed write. */
    if (write(STDERR_FILENO, line, len) != (ssize_t)len)
        return;
}

/* As with the underlying driver, callers must finish outstanding operations
 * before terminating a display. No Mesa calls are made under guard. */
static State *lookup(VADriverContextP ctx) {
    pthread_mutex_lock(&guard);
    State *s = states;
    while (s && s->ctx != ctx)
        s = s->next;
    pthread_mutex_unlock(&guard);
    return s;
}

static bool item_has(Item *p, unsigned id) {
    for (; p; p = p->next)
        if (p->id == id)
            return p->h264;
    return false;
}

static void item_drop(Item **list, unsigned id) {
    for (Item **p = list; *p; p = &(*p)->next)
        if ((*p)->id == id) {
            Item *old = *p;
            *p = old->next;
            free(old);
            return;
        }
}

static void item_add(Item **list, unsigned id, bool h264) {
    item_drop(list, id);
    Item *p = calloc(1, sizeof(*p));
    if (p) {
        p->id = id;
        p->h264 = h264;
        p->next = *list;
        *list = p;
    }
}

static void items_free(Item *p) {
    while (p) {
        Item *n = p->next;
        free(p);
        p = n;
    }
}

static Buffer *buffer_find(State *s, unsigned id) {
    for (Buffer *p = s->buffers; p; p = p->next)
        if (p->id == id)
            return p;
    return NULL;
}

static void buffer_drop(State *s, unsigned id) {
    for (Buffer **p = &s->buffers; *p; p = &(*p)->next)
        if ((*p)->id == id) {
            Buffer *old = *p;
            *p = old->next;
            free(old->copy);
            free(old);
            return;
        }
}

static bool h264_profile(VAProfile p) {
    /* 5 is the deprecated VAProfileH264Baseline. */
    return (int)p == 5 || p == VAProfileH264Main || p == VAProfileH264High ||
           p == VAProfileH264ConstrainedBaseline;
}

enum { MAX_BYTES = 32 * 1024 * 1024, MAX_PARTS = 16 };

/* Match exactly the observed Annex B layout. This is a bounded delimiter
 * check, not an H.264 decoder. Skip unfamiliar layouts and empty NALs. */
static bool header_offsets(const unsigned char *b, size_t n, size_t *sps, size_t *pps) {
    const unsigned types[] = {5, 7, 8};
    size_t offsets[3], count = 0, payload = 0;
    if (!b || n < 15 || n > MAX_BYTES)
        return false;
    for (size_t i = 0; i + 3 <= n;) {
        size_t k = 0;
        if (b[i] == 0 && b[i + 1] == 0) {
            if (b[i + 2] == 1)
                k = 3;
            else if (i + 4 <= n && b[i + 2] == 0 && b[i + 3] == 1)
                k = 4;
        }
        if (!k) {
            if (!count)
                return false;
            i++;
            continue;
        }
        if (count == 3 || i + k >= n || (count && i <= payload))
            return false;
        unsigned char header = b[i + k];
        if ((header & 0x80) || (header & 31) != types[count])
            return false;
        offsets[count++] = i;
        payload = i + k + 1;
        i = payload;
    }
    if (count != 3 || payload >= n)
        return false;
    *sps = offsets[1];
    *pps = offsets[2];
    return true;
}

/* guard held. The copied descriptor/payload lives until the final unmap. */
static void fix_map(State *s, Buffer *b, void **out) {
    b->maps++;
    if (b->copy) {
        *out = b->copy;
        return;
    }
    s->inspected++;
    VACodedBufferSegment *seg = *out, *parts[MAX_PARTS];
    size_t count = 0, total = 0, sps = 0, pps = 0;
    bool valid = seg != NULL;
    for (VACodedBufferSegment *p = seg; valid && p; p = p->next) {
        if (count == MAX_PARTS || !p->buf || !p->size || p->bit_offset ||
            p->size > MAX_BYTES - total ||
            (p->status &
             (VA_CODED_BUF_STATUS_BAD_BITSTREAM | VA_CODED_BUF_STATUS_SLICE_OVERFLOW_MASK |
              VA_CODED_BUF_STATUS_FRAME_SIZE_OVERFLOW))) {
            valid = false;
            break;
        }
        for (size_t i = 0; i < count; i++)
            if (parts[i] == p)
                valid = false;
        if (!valid)
            break;
        parts[count++] = p;
        total += p->size;
    }
    if (!valid) {
        if (++s->skipped <= 5)
            log_state(s, "unsupported-layout");
        return;
    }
    unsigned char *flat = NULL, *src = seg->buf;
    if (count > 1) {
        flat = malloc(total);
        if (!flat) {
            s->skipped++;
            return;
        }
        size_t offset = 0;
        for (size_t i = 0; i < count; i++) {
            memcpy(flat + offset, parts[i]->buf, parts[i]->size);
            offset += parts[i]->size;
        }
        src = flat;
    }
    if (!header_offsets(src, total, &sps, &pps)) {
        free(flat);
        return;
    }
    s->matched++;
    VACodedBufferSegment *copy = malloc(count * sizeof(*copy) + total);
    if (!copy) {
        free(flat);
        s->skipped++;
        log_state(s, "allocation-failed");
        return;
    }
    unsigned char *dst = (unsigned char *)(copy + count);
    size_t offset = 0;
    for (size_t i = 0; i < count; i++) {
        copy[i] = *parts[i];
        copy[i].buf = dst + offset;
        copy[i].next = i + 1 < count ? &copy[i + 1] : NULL;
        /* Boundaries need not match NALs after rotation; keep other metadata. */
        copy[i].status &= ~VA_CODED_BUF_STATUS_SINGLE_NALU;
        offset += parts[i]->size;
    }
    /* SPS+PPS already adjacent; rotate the IDR to the end. */
    memcpy(dst, src + sps, total - sps);
    memcpy(dst + total - sps, src, sps);
    free(flat);
    b->copy = copy;
    *out = copy;
    s->corrected++;
    if (s->corrected <= 5 || s->corrected % 100 == 0)
        log_state(s, "headers-reordered");
}

static VAStatus wrap_create_config(VADriverContextP ctx, VAProfile profile, VAEntrypoint entrypoint,
                                   VAConfigAttrib *attribs, int count, VAConfigID *id) {
    State *s = lookup(ctx);
    if (!s)
        return VA_STATUS_ERROR_OPERATION_FAILED;
    VAStatus r = s->real.vaCreateConfig(ctx, profile, entrypoint, attribs, count, id);
    if (r == VA_STATUS_SUCCESS) {
        pthread_mutex_lock(&guard);
        item_add(&s->configs, *id,
                 h264_profile(profile) &&
                     (entrypoint == VAEntrypointEncSlice || entrypoint == VAEntrypointEncSliceLP));
        pthread_mutex_unlock(&guard);
    }
    return r;
}

static VAStatus wrap_destroy_config(VADriverContextP ctx, VAConfigID id) {
    State *s = lookup(ctx);
    if (!s)
        return VA_STATUS_ERROR_OPERATION_FAILED;
    VAStatus r = s->real.vaDestroyConfig(ctx, id);
    if (r == VA_STATUS_SUCCESS) {
        pthread_mutex_lock(&guard);
        item_drop(&s->configs, id);
        pthread_mutex_unlock(&guard);
    }
    return r;
}

static VAStatus wrap_create_context(VADriverContextP ctx, VAConfigID config, int w, int h, int flag,
                                    VASurfaceID *targets, int count, VAContextID *id) {
    State *s = lookup(ctx);
    if (!s)
        return VA_STATUS_ERROR_OPERATION_FAILED;
    VAStatus r = s->real.vaCreateContext(ctx, config, w, h, flag, targets, count, id);
    if (r == VA_STATUS_SUCCESS) {
        pthread_mutex_lock(&guard);
        item_add(&s->contexts, *id, item_has(s->configs, config));
        pthread_mutex_unlock(&guard);
    }
    return r;
}

static VAStatus wrap_destroy_context(VADriverContextP ctx, VAContextID id) {
    State *s = lookup(ctx);
    if (!s)
        return VA_STATUS_ERROR_OPERATION_FAILED;
    VAStatus r = s->real.vaDestroyContext(ctx, id);
    if (r == VA_STATUS_SUCCESS) {
        pthread_mutex_lock(&guard);
        item_drop(&s->contexts, id);
        Buffer *b = s->buffers;
        while (b) {
            Buffer *next = b->next;
            if (b->context == id)
                buffer_drop(s, b->id);
            b = next;
        }
        log_state(s, "context-destroyed");
        pthread_mutex_unlock(&guard);
    }
    return r;
}

static VAStatus wrap_create_buffer(VADriverContextP ctx, VAContextID context, VABufferType type,
                                   unsigned size, unsigned count, void *data, VABufferID *id) {
    State *s = lookup(ctx);
    if (!s)
        return VA_STATUS_ERROR_OPERATION_FAILED;
    VAStatus r = s->real.vaCreateBuffer(ctx, context, type, size, count, data, id);
    if (r == VA_STATUS_SUCCESS) {
        pthread_mutex_lock(&guard);
        buffer_drop(s, *id);
        if (type == VAEncCodedBufferType && item_has(s->contexts, context)) {
            Buffer *p = calloc(1, sizeof(*p));
            if (p) {
                p->id = *id;
                p->context = context;
                p->next = s->buffers;
                s->buffers = p;
            }
        }
        pthread_mutex_unlock(&guard);
    }
    return r;
}

/* Track every successful map, including writes, so the copied data
 * survives until the matching final unmap. Only inspect readable output. */
static void track_map(State *s, VABufferID id, void **out, bool inspect) {
    pthread_mutex_lock(&guard);
    Buffer *b = buffer_find(s, id);
    if (b) {
        if (inspect && out)
            fix_map(s, b, out);
        else
            b->maps++;
    }
    pthread_mutex_unlock(&guard);
}

static VAStatus wrap_map(VADriverContextP ctx, VABufferID id, void **out) {
    State *s = lookup(ctx);
    if (!s)
        return VA_STATUS_ERROR_OPERATION_FAILED;
    VAStatus r = s->real.vaMapBuffer(ctx, id, out);
    if (r == VA_STATUS_SUCCESS)
        track_map(s, id, out, true);
    return r;
}

#ifdef VA_MAPBUFFER_FLAG_READ
static VAStatus wrap_map2(VADriverContextP ctx, VABufferID id, void **out, uint32_t flags) {
    State *s = lookup(ctx);
    if (!s)
        return VA_STATUS_ERROR_OPERATION_FAILED;
    VAStatus r = s->real.vaMapBuffer2(ctx, id, out, flags);
    if (r == VA_STATUS_SUCCESS)
        track_map(s, id, out,
                  flags == VA_MAPBUFFER_FLAG_DEFAULT || flags == VA_MAPBUFFER_FLAG_READ);
    return r;
}
#endif
static VAStatus wrap_unmap(VADriverContextP ctx, VABufferID id) {
    State *s = lookup(ctx);
    if (!s)
        return VA_STATUS_ERROR_OPERATION_FAILED;
    VAStatus r = s->real.vaUnmapBuffer(ctx, id);
    if (r == VA_STATUS_SUCCESS) {
        pthread_mutex_lock(&guard);
        Buffer *b = buffer_find(s, id);
        if (b && b->maps && --b->maps == 0) {
            free(b->copy);
            b->copy = NULL;
        }
        pthread_mutex_unlock(&guard);
    }
    return r;
}

static VAStatus wrap_destroy_buffer(VADriverContextP ctx, VABufferID id) {
    State *s = lookup(ctx);
    if (!s)
        return VA_STATUS_ERROR_OPERATION_FAILED;
    VAStatus r = s->real.vaDestroyBuffer(ctx, id);
    if (r == VA_STATUS_SUCCESS) {
        pthread_mutex_lock(&guard);
        buffer_drop(s, id);
        pthread_mutex_unlock(&guard);
    }
    return r;
}

static VAStatus wrap_terminate(VADriverContextP ctx) {
    State *s = lookup(ctx);
    if (!s)
        return VA_STATUS_ERROR_OPERATION_FAILED;
    VAStatus r = s->real.vaTerminate(ctx);
    pthread_mutex_lock(&guard);
    log_state(s, "terminate");
    State **p = &states;
    while (*p && *p != s)
        p = &(*p)->next;
    if (*p)
        *p = s->next;
    while (s->buffers)
        buffer_drop(s, s->buffers->id);
    items_free(s->configs);
    items_free(s->contexts);
    /* RTLD_NODELETE: backend code may also be used by OpenGL in this process. */
    pthread_mutex_unlock(&guard);
    dlclose(s->handle);
    free(s);
    return r;
}

__attribute__((visibility("default"))) VAStatus DRIVER_INIT(VADriverContextP ctx) {
    /* Reject a backend resolving to this proxy, including recursive
     * chains through copies of the shared object. */
    static _Thread_local bool initializing;
    if (initializing || !ctx || !ctx->vtable || BACKEND_PATH[0] != '/')
        return VA_STATUS_ERROR_OPERATION_FAILED;
    void *handle = dlopen(BACKEND_PATH, RTLD_NOW | RTLD_LOCAL | RTLD_NODELETE);
    if (!handle) {
        fprintf(stderr, "AMD-H264-FIX failed to load Mesa: %s\n", dlerror());
        return VA_STATUS_ERROR_OPERATION_FAILED;
    }
    VADriverInit init = (VADriverInit)dlsym(handle, STRING(DRIVER_INIT));
    if (!init || init == DRIVER_INIT) {
        fprintf(stderr, "AMD-H264-FIX invalid backend or missing %s\n", STRING(DRIVER_INIT));
        dlclose(handle);
        return VA_STATUS_ERROR_OPERATION_FAILED;
    }
    State *s = calloc(1, sizeof(*s));
    if (!s) {
        dlclose(handle);
        return VA_STATUS_ERROR_ALLOCATION_FAILED;
    }
    initializing = true;
    VAStatus r = init(ctx);
    initializing = false;
    if (r != VA_STATUS_SUCCESS) {
        free(s);
        dlclose(handle);
        return r;
    }
    s->ctx = ctx;
    s->handle = handle;
    s->real = *ctx->vtable;
    pthread_mutex_lock(&guard);
    s->next = states;
    states = s;
    pthread_mutex_unlock(&guard);
    ctx->vtable->vaCreateConfig = wrap_create_config;
    ctx->vtable->vaDestroyConfig = wrap_destroy_config;
    ctx->vtable->vaCreateContext = wrap_create_context;
    ctx->vtable->vaDestroyContext = wrap_destroy_context;
    ctx->vtable->vaCreateBuffer = wrap_create_buffer;
    ctx->vtable->vaMapBuffer = wrap_map;
#ifdef VA_MAPBUFFER_FLAG_READ
    if (s->real.vaMapBuffer2)
        ctx->vtable->vaMapBuffer2 = wrap_map2;
#endif
    ctx->vtable->vaUnmapBuffer = wrap_unmap;
    ctx->vtable->vaDestroyBuffer = wrap_destroy_buffer;
    ctx->vtable->vaTerminate = wrap_terminate;
    log_state(s, "loaded");
    return VA_STATUS_SUCCESS;
}
