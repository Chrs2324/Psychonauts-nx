/* The persistent shader cache: compiled shaders kept on the SD card between runs.
 *
 * Mesa's shader cache (rebuilt for the Switch with tools/switch/build_mesa.sh) hands every item it
 * wants kept to two callbacks instead of writing files itself; these are they. Everything lives in
 * one append-only file, read whole at start: a shader compiled once is read back at every later
 * start instead of being compiled again, and nothing is ever deleted from the file.
 *
 * Plain C with no Switch calls, so the desktop tests build it too. */
#ifndef PSYNX_SHADER_STORE_H
#define PSYNX_SHADER_STORE_H

#include <stddef.h>
#include <stdint.h>

/* Opens (creating if needed) the store file at `path` and reads it whole. 1 when the store is
 * usable; 0 when the file cannot be read or written (then every get misses and every put is
 * dropped: shaders are compiled as before). The reason and the counts go to stderr. */
int psynx_shader_store_open(const char *path);

/* Mesa's callbacks (disk_cache_put_cb, disk_cache_get_cb). put keeps `value` under `key`; a
 * later put of the same key replaces it, and a put of size 0 marks it gone. get returns the
 * size kept under `key` (0 when none) and copies it into `value` only if `value_size` holds it. */
void psynx_shader_store_put(const void *key, signed long key_size, const void *value, signed long value_size);
signed long psynx_shader_store_get(const void *key, signed long key_size, void *value, signed long value_size);

/* Counts since the store was opened, for the log. */
typedef struct {
    int open;
    uint32_t items;          /* items held now */
    uint32_t loaded;         /* records read from the file at open */
    uint64_t file_bytes;     /* the file's size */
    uint64_t skipped_bytes;  /* bytes of damaged records passed over at open */
    uint32_t lookups, found; /* get calls with a key, and those that found an item */
    uint32_t added;          /* items written this run */
    uint32_t write_failures; /* puts that could not be written to the file */
} PsynxShaderStoreStats;
void psynx_shader_store_stats(PsynxShaderStoreStats *out);

/* Writes what is buffered and makes it durable (also done every few seconds while adding). */
void psynx_shader_store_sync(void);

#endif
