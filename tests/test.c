// SPDX-License-Identifier: GPL-3.0-or-later
#include "wrapper.c"
#undef NDEBUG
#include <assert.h>

static unsigned char broken[] = {0, 0,    0,    1, 0x65, 0xaa, 0xbb, 0,    0,
                                 1, 0x67, 0xcc, 0, 0,    0,    1,    0x68, 0xdd};
static unsigned char correct[] = {0,    0,    1, 0x67, 0xcc, 0, 0,    0,    1,
                                  0x68, 0xdd, 0, 0,    0,    1, 0x65, 0xaa, 0xbb};
static VACodedBufferSegment fixture;
static int map_calls, unmap_calls, destroy_calls;

static VAStatus fake_map(VADriverContextP ctx, VABufferID id, void **out) {
    (void)ctx;
    (void)id;
    map_calls++;
    *out = &fixture;
    return VA_STATUS_SUCCESS;
}
#ifdef VA_MAPBUFFER_FLAG_READ
static VAStatus fake_map2(VADriverContextP ctx, VABufferID id, void **out, uint32_t flags) {
    (void)ctx;
    (void)id;
    (void)flags;
    *out = &fixture;
    return VA_STATUS_SUCCESS;
}
#endif
static VAStatus fake_unmap(VADriverContextP ctx, VABufferID id) {
    (void)ctx;
    (void)id;
    unmap_calls++;
    return VA_STATUS_SUCCESS;
}

static VAStatus fake_destroy(VADriverContextP ctx, VABufferID id) {
    (void)ctx;
    (void)id;
    destroy_calls++;
    return VA_STATUS_SUCCESS;
}

int main(void) {
    size_t a = 0, b = 0;
    assert(header_offsets(broken, sizeof(broken), &a, &b));
    assert(a == 7 && b == 12);
    assert(!header_offsets(correct, sizeof(correct), &a, &b));
    assert(!header_offsets(NULL, 100, &a, &b));
    for (size_t n = 0; n < sizeof(broken); n++)
        assert(!header_offsets(broken, n, &a, &b));
    unsigned char extra[sizeof(broken) + 5];
    memcpy(extra, broken, sizeof(broken));
    memcpy(extra + sizeof(broken), (unsigned char[]){0, 0, 1, 0x06, 0xaa}, 5);
    assert(!header_offsets(extra, sizeof(extra), &a, &b));
    /* A dangling start code or empty intermediate NAL is ambiguous. */
    assert(!header_offsets(extra, sizeof(broken) + 3, &a, &b));
    unsigned char empty[] = {0, 0, 1, 0x65, 0, 0, 1, 0x67, 1, 2, 3, 4, 0, 0, 1, 0x68, 5};
    assert(!header_offsets(empty, sizeof(empty), &a, &b));
    assert(!header_offsets(broken, MAX_BYTES + 1, &a, &b));
    unsigned char forbidden[sizeof(broken)];
    memcpy(forbidden, broken, sizeof(broken));
    forbidden[4] |= 0x80;
    assert(!header_offsets(forbidden, sizeof(forbidden), &a, &b));

    struct VADriverContext context = {0};
    State s = {.ctx = &context};
    states = &s;
    s.real.vaMapBuffer = fake_map;
    s.real.vaUnmapBuffer = fake_unmap;
    s.real.vaDestroyBuffer = fake_destroy;
    Buffer *buf = calloc(1, sizeof(*buf));
    assert(buf);
    buf->id = 7;
    s.buffers = buf;
    fixture = (VACodedBufferSegment){.buf = broken, .size = sizeof(broken), .status = 21};
    void *out = NULL;
    assert(wrap_map(&context, 7, &out) == VA_STATUS_SUCCESS);
    VACodedBufferSegment *first = out;
    assert(first != &fixture && first->size == sizeof(broken) && first->status == 21);
    assert(memcmp(first->buf, correct, sizeof(correct)) == 0 && broken[4] == 0x65);
    assert(s.corrected == 1 && buf->maps == 1);
    assert(wrap_map(&context, 7, &out) == VA_STATUS_SUCCESS && out == first && buf->maps == 2);
    assert(wrap_unmap(&context, 7) == VA_STATUS_SUCCESS && buf->copy == first);
    assert(wrap_unmap(&context, 7) == VA_STATUS_SUCCESS && !buf->copy && !buf->maps);
    assert(wrap_map(&context, 7, &out) == VA_STATUS_SUCCESS && s.corrected == 2);
    assert(wrap_unmap(&context, 7) == VA_STATUS_SUCCESS);
    fixture.next = &fixture;
    assert(wrap_map(&context, 7, &out) == VA_STATUS_SUCCESS && out == &fixture);
    wrap_unmap(&context, 7);
    fixture.next = NULL;
    fixture.bit_offset = 1;
    assert(wrap_map(&context, 7, &out) == VA_STATUS_SUCCESS && out == &fixture);
    wrap_unmap(&context, 7);
    fixture.bit_offset = 0;
    fixture.status = VA_CODED_BUF_STATUS_BAD_BITSTREAM;
    assert(wrap_map(&context, 7, &out) == VA_STATUS_SUCCESS && out == &fixture);
    wrap_unmap(&context, 7);
    fixture.status = 0;
    assert(wrap_map(&context, 8, &out) == VA_STATUS_SUCCESS && out == &fixture);
    wrap_unmap(&context, 8);
    assert(wrap_map(&context, 7, &out) == VA_STATUS_SUCCESS);
    assert(wrap_destroy_buffer(&context, 7) == VA_STATUS_SUCCESS && !s.buffers);
    assert(map_calls == 8 && unmap_calls == 7 && destroy_calls == 1);

#ifdef VA_MAPBUFFER_FLAG_READ
    s.real.vaMapBuffer2 = fake_map2;
    Buffer second = {.id = 7};
    s.buffers = &second;
    assert(wrap_map2(&context, 7, &out, VA_MAPBUFFER_FLAG_READ) == VA_STATUS_SUCCESS);
    assert(out == second.copy && second.copy && second.maps == 1);
    assert(wrap_map2(&context, 7, &out, VA_MAPBUFFER_FLAG_WRITE) == VA_STATUS_SUCCESS);
    assert(out == &fixture && second.maps == 2);
    assert(wrap_unmap(&context, 7) == VA_STATUS_SUCCESS && second.copy);
    assert(wrap_unmap(&context, 7) == VA_STATUS_SUCCESS && !second.copy);
    assert(wrap_map2(&context, 7, &out, VA_MAPBUFFER_FLAG_DEFAULT) == VA_STATUS_SUCCESS);
    assert(second.copy && !memcmp(second.copy->buf, correct, sizeof(correct)));
    assert(wrap_unmap(&context, 7) == VA_STATUS_SUCCESS && !second.copy);
    s.buffers = NULL;
#endif

    /* Actual Mesa output may split the frame across linked segments. Preserve
     * their lengths/metadata and repair only the concatenated Annex-B bytes. */
    VACodedBufferSegment chain[3] = {
        {.size = 7, .buf = broken, .status = 21 | VA_CODED_BUF_STATUS_SINGLE_NALU},
        {.size = 5, .buf = broken + 7, .status = VA_CODED_BUF_STATUS_SINGLE_NALU},
        {.size = 6, .buf = broken + 12, .status = VA_CODED_BUF_STATUS_SINGLE_NALU}};
    chain[0].next = &chain[1];
    chain[1].next = &chain[2];
    Buffer local = {0};
    out = chain;
    fix_map(&s, &local, &out);
    assert(local.copy && out != chain);
    unsigned char gathered[sizeof(broken)];
    size_t offset = 0, i = 0;
    for (VACodedBufferSegment *p = out; p; p = p->next, i++) {
        assert(i < 3 && p->size == chain[i].size);
        assert(p->status == (chain[i].status & ~VA_CODED_BUF_STATUS_SINGLE_NALU));
        memcpy(gathered + offset, p->buf, p->size);
        offset += p->size;
    }
    assert(i == 3 && offset == sizeof(correct) && memcmp(gathered, correct, sizeof(correct)) == 0);
    free(local.copy);
    local.copy = NULL;
    local.maps = 0;
    /* Start codes may cross descriptor boundaries. */
    chain[0].size = 9;
    chain[1].size = 4;
    chain[1].buf = broken + 9;
    chain[2].size = 5;
    chain[2].buf = broken + 13;
    out = chain;
    fix_map(&s, &local, &out);
    assert(local.copy);
    offset = 0;
    for (VACodedBufferSegment *p = out; p; p = p->next) {
        memcpy(gathered + offset, p->buf, p->size);
        offset += p->size;
    }
    assert(memcmp(gathered, correct, sizeof(correct)) == 0);
    free(local.copy);
    item_add(&s.configs, 1, true);
    item_add(&s.configs, 2, false);
    assert(item_has(s.configs, 1) && !item_has(s.configs, 2));
    item_add(&s.configs, 1, false);
    assert(!item_has(s.configs, 1));
    items_free(s.configs);
    s.configs = NULL;
    states = NULL;
    puts("PASS: exact parser, payload preservation, passthrough, repeated maps, unmap, reuse, "
         "destruction, unsupported layouts");
    return 0;
}
