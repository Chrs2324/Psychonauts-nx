/* The persistent shader cache (shader_store.h).
 *
 * File layout: a 16-byte header ("PSNXSHD1", version 1, zero), then records, each starting at a
 * multiple of 8 bytes:
 *     uint32 magic "PSC1", uint32 size, uint8 key[20], uint32 zero, uint64 check,
 *     size bytes of the item, zeros up to the next multiple of 8.
 * `check` is FNV-1a (64 bits) over the key, the size and the item. Records are only ever added:
 * a record later in the file replaces an earlier one with the same key, and size 0 marks the
 * key gone. Reading never trusts a record whose check fails; it steps over it 8 bytes at a time
 * to the next good one, so a record cut short (the console switched off while writing) loses
 * that record only, and records added after it are still found. Nothing is deleted or cut. */
#define _POSIX_C_SOURCE 200809L /* clock_gettime, fileno, fsync */
#include "shader_store.h"

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define STORE_KEY 20u
#define STORE_MAGIC 0x31435350u /* "PSC1" */
#define STORE_SYNC_SECONDS 2.0

static const char store_header[16] = {'P', 'S', 'N', 'X', 'S', 'H', 'D', '1', 1, 0, 0, 0, 0, 0, 0, 0};

typedef struct {
    uint32_t magic, size;
    uint8_t key[STORE_KEY];
    uint32_t zero;
    uint64_t check;
} RecordHead;
_Static_assert(sizeof(RecordHead) == 40, "record head layout");

typedef struct {
    uint8_t key[STORE_KEY];
    uint8_t used, owned; /* owned: data was malloc'ed by a put (else it is in the loaded file) */
    uint32_t size;
    const uint8_t *data;
} Entry;

static pthread_mutex_t store_lock = PTHREAD_MUTEX_INITIALIZER;
static FILE *store_file;
static uint64_t store_end;     /* where the next record goes */
static uint8_t *store_loaded;  /* the file as read at open; entries point into it */
static Entry *table;
static size_t table_capacity, table_used;
static PsynxShaderStoreStats stats;
static double last_sync;
static int unsynced;

static double seconds_now(void) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (double)now.tv_sec + (double)now.tv_nsec / 1e9;
}

static uint64_t record_check(const uint8_t *key, uint32_t size, const uint8_t *data) {
    uint64_t hash = UINT64_C(14695981039346656037);
    for (unsigned i = 0; i < STORE_KEY; i++) hash = (hash ^ key[i]) * UINT64_C(1099511628211);
    for (unsigned i = 0; i < 4; i++) hash = (hash ^ (uint8_t)(size >> (8 * i))) * UINT64_C(1099511628211);
    for (uint32_t i = 0; i < size; i++) hash = (hash ^ data[i]) * UINT64_C(1099511628211);
    return hash;
}

static size_t padded(size_t size) {
    return (size + 7u) & ~(size_t)7u;
}

/* Keys are SHA-1 values: their first bytes are already well mixed. */
static size_t key_slot(const uint8_t *key, size_t capacity) {
    uint64_t start;
    memcpy(&start, key, sizeof start);
    return (size_t)start & (capacity - 1u);
}

static Entry *find(const uint8_t *key) {
    if (!table_capacity) return NULL;
    for (size_t i = key_slot(key, table_capacity);; i = (i + 1u) & (table_capacity - 1u)) {
        if (!table[i].used) return NULL;
        if (!memcmp(table[i].key, key, STORE_KEY)) return &table[i];
    }
}

static int grow(void) {
    const size_t capacity = table_capacity ? table_capacity * 2u : 1024u;
    Entry *bigger = calloc(capacity, sizeof *bigger);
    if (!bigger) return 0;
    for (size_t i = 0; i < table_capacity; i++) {
        if (!table[i].used) continue;
        size_t at = key_slot(table[i].key, capacity);
        while (bigger[at].used) at = (at + 1u) & (capacity - 1u);
        bigger[at] = table[i];
    }
    free(table);
    table = bigger;
    table_capacity = capacity;
    return 1;
}

/* Keeps `data` (size bytes) under `key`, replacing what was there. 0 when out of memory. */
static int remember(const uint8_t *key, const uint8_t *data, uint32_t size, int owned) {
    Entry *entry = find(key);
    if (!entry) {
        if ((table_used + 1u) * 10u > table_capacity * 7u && !grow()) return 0;
        size_t at = key_slot(key, table_capacity);
        while (table[at].used) at = (at + 1u) & (table_capacity - 1u);
        entry = &table[at];
        memcpy(entry->key, key, STORE_KEY);
        entry->used = 1;
        table_used++;
    } else if (entry->owned) {
        free((void *)entry->data);
    }
    entry->data = data;
    entry->size = size;
    entry->owned = (uint8_t)owned;
    return 1;
}

static void count_items(void) {
    stats.items = 0;
    for (size_t i = 0; i < table_capacity; i++) stats.items += table[i].used && table[i].size;
}

/* Reads every good record of the loaded file into the table. */
static void read_records(const uint8_t *file, uint64_t length) {
    uint64_t at = sizeof store_header;
    while (at + sizeof(RecordHead) <= length) {
        RecordHead head;
        memcpy(&head, file + at, sizeof head);
        const uint64_t room = length - at - sizeof head;
        if (head.magic == STORE_MAGIC && head.zero == 0 && head.size <= room &&
            record_check(head.key, head.size, file + at + sizeof head) == head.check) {
            if (remember(head.key, file + at + sizeof head, head.size, 0)) stats.loaded++;
            at += sizeof head + padded(head.size);
            continue;
        }
        /* Damaged: on to the next place a record can start. */
        stats.skipped_bytes += 8u;
        at += 8u;
    }
    if (at < length) stats.skipped_bytes += length - at;
}

int psynx_shader_store_open(const char *path) {
    pthread_mutex_lock(&store_lock);
    if (stats.open) {
        pthread_mutex_unlock(&store_lock);
        return 1;
    }
    uint64_t length = 0;
    FILE *file = fopen(path, "rb");
    if (file) {
        if (fseek(file, 0, SEEK_END) == 0) {
            const long end = ftell(file);
            length = end > 0 ? (uint64_t)end : 0;
        }
        rewind(file);
        if (length) {
            store_loaded = malloc((size_t)length);
            if (!store_loaded || fread(store_loaded, 1, (size_t)length, file) != length) {
                fprintf(stderr, "shader cache: cannot read %s (%llu bytes): %s; shaders are compiled at each start\n",
                        path, (unsigned long long)length, store_loaded ? "read failed" : "out of memory");
                free(store_loaded);
                store_loaded = NULL;
                fclose(file);
                pthread_mutex_unlock(&store_lock);
                return 0;
            }
        }
        fclose(file);
    }
    if (length && (length < sizeof store_header || memcmp(store_loaded, store_header, sizeof store_header))) {
        /* Not this format: left as it is, and nothing is cached this run. */
        fprintf(stderr, "shader cache: %s is not a shader cache of this version; left untouched, shaders are compiled at each start\n", path);
        free(store_loaded);
        store_loaded = NULL;
        pthread_mutex_unlock(&store_lock);
        return 0;
    }
    store_file = fopen(path, length ? "r+b" : "w+b");
    if (!store_file) {
        fprintf(stderr, "shader cache: cannot open %s for writing (%s); shaders are compiled at each start\n", path, strerror(errno));
        free(store_loaded);
        store_loaded = NULL;
        pthread_mutex_unlock(&store_lock);
        return 0;
    }
    if (!length) {
        if (fwrite(store_header, 1, sizeof store_header, store_file) != sizeof store_header || fflush(store_file)) {
            fprintf(stderr, "shader cache: cannot write %s; shaders are compiled at each start\n", path);
            fclose(store_file);
            store_file = NULL;
            pthread_mutex_unlock(&store_lock);
            return 0;
        }
        length = sizeof store_header;
    } else {
        read_records(store_loaded, length);
    }
    /* A record cut short leaves the end off the 8-byte grid: zeros bring it back, so the
     * records added from here on are found by the next read. */
    store_end = length;
    if (store_end % 8u) {
        static const uint8_t zeros[8];
        const size_t fill = 8u - (size_t)(store_end % 8u);
        if (fseek(store_file, (long)store_end, SEEK_SET) == 0 && fwrite(zeros, 1, fill, store_file) == fill &&
            fflush(store_file) == 0)
            store_end += fill;
    }
    stats.open = 1;
    stats.file_bytes = store_end;
    count_items();
    last_sync = seconds_now();
    fprintf(stderr, "shader cache: %s, %u items (%llu KiB)%s\n", path, stats.items,
            (unsigned long long)(stats.file_bytes >> 10),
            stats.skipped_bytes ? "; damaged bytes passed over" : "");
    if (stats.skipped_bytes)
        fprintf(stderr, "shader cache: %llu damaged bytes passed over (a write cut short); the rest is used\n",
                (unsigned long long)stats.skipped_bytes);
    pthread_mutex_unlock(&store_lock);
    return 1;
}

static void sync_locked(void) {
    if (!store_file || !unsynced) return;
    fflush(store_file);
    fsync(fileno(store_file));
    unsynced = 0;
    last_sync = seconds_now();
}

void psynx_shader_store_sync(void) {
    pthread_mutex_lock(&store_lock);
    sync_locked();
    pthread_mutex_unlock(&store_lock);
}

void psynx_shader_store_put(const void *key, signed long key_size, const void *value, signed long value_size) {
    if (key_size != (signed long)STORE_KEY || value_size < 0 || value_size > 0x7fffffffL || (value_size && !value)) return;
    pthread_mutex_lock(&store_lock);
    if (!stats.open) {
        pthread_mutex_unlock(&store_lock);
        return;
    }
    const uint32_t size = (uint32_t)value_size;
    const Entry *entry = find(key);
    if (entry ? entry->size == size && (!size || !memcmp(entry->data, value, size)) : !size) {
        pthread_mutex_unlock(&store_lock); /* already kept (or nothing to mark gone) */
        return;
    }
    uint8_t *copy = NULL;
    if (size) {
        copy = malloc(size);
        if (!copy) {
            pthread_mutex_unlock(&store_lock);
            return;
        }
        memcpy(copy, value, size);
    }
    RecordHead head = {STORE_MAGIC, size, {0}, 0, 0};
    memcpy(head.key, key, STORE_KEY);
    head.check = record_check(head.key, size, copy);
    static const uint8_t zeros[8];
    const size_t fill = padded(size) - size;
    const int written = fseek(store_file, (long)store_end, SEEK_SET) == 0 &&
                        fwrite(&head, 1, sizeof head, store_file) == sizeof head &&
                        (!size || fwrite(copy, 1, size, store_file) == size) &&
                        (!fill || fwrite(zeros, 1, fill, store_file) == fill) && fflush(store_file) == 0;
    if (written) {
        store_end += sizeof head + padded(size);
        stats.file_bytes = store_end;
        unsynced = 1;
        if (seconds_now() - last_sync >= STORE_SYNC_SECONDS) sync_locked();
    } else {
        /* Kept for this run; whatever part reached the file fails its check when read. The end
         * moves past it, back onto the 8-byte grid, so later records stay readable. */
        if (stats.write_failures++ == 0)
            fprintf(stderr, "shader cache: writing failed (%s); new shaders are kept for this run only\n", strerror(errno));
        clearerr(store_file);
        if (fseek(store_file, 0, SEEK_END) == 0) {
            const long end = ftell(store_file);
            if (end > 0) store_end = padded((uint64_t)end);
        }
    }
    if (remember(head.key, copy, size, 1)) stats.added++;
    else free(copy);
    pthread_mutex_unlock(&store_lock);
}

signed long psynx_shader_store_get(const void *key, signed long key_size, void *value, signed long value_size) {
    if (key_size != (signed long)STORE_KEY) return 0;
    pthread_mutex_lock(&store_lock);
    signed long result = 0;
    if (stats.open) {
        const Entry *entry = find(key);
        if (!value) stats.lookups++;
        if (entry && entry->size) {
            if (!value) stats.found++;
            result = (signed long)entry->size;
            if (value && value_size >= result) memcpy(value, entry->data, entry->size);
        }
    }
    pthread_mutex_unlock(&store_lock);
    return result;
}

void psynx_shader_store_stats(PsynxShaderStoreStats *out) {
    pthread_mutex_lock(&store_lock);
    if (stats.open) count_items();
    *out = stats;
    pthread_mutex_unlock(&store_lock);
}
