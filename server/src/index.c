/* The server's hash index (see internal.h). MIT License (see LICENSE at the repository root). */
#include "internal.h"

#include <stdlib.h>

static uint32_t mix(uint64_t k) {
    k ^= k >> 33;
    k *= 0xFF51AFD7ED558CCDull;
    k ^= k >> 33;
    k *= 0xC4CEB9FE1A85EC53ull;
    k ^= k >> 33;
    return (uint32_t)k;
}

int idx_init(idx *m, uint32_t entries) {
    uint32_t cap = 16;
    while (cap < entries * 2u + 2u) cap *= 2;
    m->slot = (idx_slot *)calloc(cap, sizeof *m->slot);
    m->mask = cap - 1;
    m->n = 0;
    return m->slot ? 0 : -1;
}

void idx_free(idx *m) {
    free(m->slot);
    m->slot = NULL;
    m->mask = 0;
    m->n = 0;
}

int idx_put(idx *m, uint64_t key, void *val) {
    if (!m->slot || !val || m->n >= m->mask) return -1;
    uint32_t i = mix(key) & m->mask;
    while (m->slot[i].val) i = (i + 1) & m->mask;
    m->slot[i].key = key;
    m->slot[i].val = val;
    m->n++;
    return 0;
}

void *idx_get(const idx *m, uint64_t key) {
    if (!m->slot) return NULL;
    for (uint32_t i = mix(key) & m->mask; m->slot[i].val; i = (i + 1) & m->mask)
        if (m->slot[i].key == key) return m->slot[i].val;
    return NULL;
}

void *idx_next(const idx *m, uint64_t key, uint32_t *it) {
    if (!m->slot) return NULL;
    /* *it: 0 to start, else 1 + the slot after the last one returned. */
    uint32_t i = *it ? (*it - 1) : (mix(key) & m->mask);
    for (uint32_t steps = 0; m->slot[i].val && steps <= m->mask; i = (i + 1) & m->mask, steps++)
        if (m->slot[i].key == key) {
            *it = ((i + 1) & m->mask) + 1;
            return m->slot[i].val;
        }
    *it = 0;
    return NULL;
}

void idx_del(idx *m, uint64_t key, const void *val) {
    if (!m->slot) return;
    uint32_t i = mix(key) & m->mask;
    while (m->slot[i].val && !(m->slot[i].key == key && m->slot[i].val == val)) i = (i + 1) & m->mask;
    if (!m->slot[i].val) return;
    /* Backward shift: pull later entries of the run into the hole when their home allows it. */
    uint32_t j = i;
    for (;;) {
        j = (j + 1) & m->mask;
        if (!m->slot[j].val) break;
        const uint32_t home = mix(m->slot[j].key) & m->mask;
        if (((i - home) & m->mask) < ((j - home) & m->mask)) {
            m->slot[i] = m->slot[j];
            i = j;
        }
    }
    m->slot[i].val = NULL;
    m->slot[i].key = 0;
    m->n--;
}
