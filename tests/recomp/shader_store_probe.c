/* Probe for runtime/d3d9/shader_store.c (tests/test_shader_store.py). Each run is one process, as
 * each start of the game is: `probe FILE STEP` opens the store at FILE and does STEP's puts and
 * checks. Exit 0 when every check holds; otherwise the failing check's line number. */
#include "../../runtime/d3d9/shader_store.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(condition)                                                                    \
    do {                                                                                    \
        if (!(condition)) {                                                                 \
            fprintf(stderr, "check failed at line %d: %s\n", __LINE__, #condition);       \
            exit(__LINE__ % 200 + 10);                                                      \
        }                                                                                   \
    } while (0)

/* Keys like Mesa's SHA-1 keys: 16 well-mixed bytes, then n itself, so no two items share one. */
static void key_of(unsigned n, unsigned char key[20]) {
    uint64_t x = n * UINT64_C(0x9E3779B97F4A7C15) + 1u;
    for (unsigned i = 0; i < 16; i++) {
        x ^= x >> 29;
        x *= UINT64_C(0xBF58476D1CE4E5B9);
        key[i] = (unsigned char)(x >> 56);
    }
    for (unsigned i = 0; i < 4; i++) key[16 + i] = (unsigned char)(n >> (8 * i));
}

/* Item n: n % 997 + 1 bytes (some over 64 KiB for n % 50 == 7), each derived from n and its place. */
static size_t item_size(unsigned n) {
    return n % 50u == 7u ? 70000u + n : n % 997u + 1u;
}

static void item_of(unsigned n, unsigned version, unsigned char *out) {
    for (size_t i = 0; i < item_size(n); i++) out[i] = (unsigned char)(n * 17u + i * 3u + version * 101u);
}

static void put_item(unsigned n, unsigned version) {
    unsigned char key[20];
    unsigned char *value = malloc(item_size(n));
    key_of(n, key);
    item_of(n, version, value);
    psynx_shader_store_put(key, 20, value, (signed long)item_size(n));
    free(value);
}

/* 1 when item n holds `version`, 0 when it is missing; stops on wrong contents. */
static int has_item(unsigned n, unsigned version) {
    unsigned char key[20];
    key_of(n, key);
    const signed long size = psynx_shader_store_get(key, 20, NULL, 0);
    if (!size) return 0;
    CHECK(size == (signed long)item_size(n));
    unsigned char *got = malloc((size_t)size), *want = malloc((size_t)size);
    memset(got, 0xAB, (size_t)size);
    CHECK(psynx_shader_store_get(key, 20, got, size - 1) == size); /* too small: size only, nothing copied */
    CHECK(got[0] == 0xAB);
    CHECK(psynx_shader_store_get(key, 20, got, size) == size);
    item_of(n, version, want);
    CHECK(!memcmp(got, want, (size_t)size));
    free(got);
    free(want);
    return 1;
}

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    const char *step = argv[2];
    const int opened = psynx_shader_store_open(argv[1]);
    PsynxShaderStoreStats stats;
    if (!strcmp(step, "foreign")) {
        CHECK(!opened); /* not a store: refused, and gets miss */
        unsigned char key[20] = {0};
        CHECK(psynx_shader_store_get(key, 20, NULL, 0) == 0);
        psynx_shader_store_put(key, 20, "x", 1);
        return 0;
    }
    CHECK(opened);
    if (!strcmp(step, "first")) {
        psynx_shader_store_stats(&stats);
        CHECK(stats.items == 0 && stats.loaded == 0);
        for (unsigned n = 0; n < 300; n++) put_item(n, 1);
        for (unsigned n = 0; n < 300; n++) CHECK(has_item(n, 1));
        put_item(5, 1); /* the same again: nothing new */
        psynx_shader_store_stats(&stats);
        CHECK(stats.added == 300 && stats.items == 300);
        /* Mesa's key marks: 4 bytes. Wrong key sizes are ignored. */
        psynx_shader_store_put("abcdefghijklmnopqrstuvwxyz", 26, "x", 1);
        CHECK(psynx_shader_store_get("abcdefghijklmnopqrstuvwxyz", 26, NULL, 0) == 0);
    } else if (!strcmp(step, "second")) {
        /* A new start: everything read back; replace one, remove one, add some. */
        psynx_shader_store_stats(&stats);
        CHECK(stats.items == 300 && stats.loaded == 300 && stats.skipped_bytes == 0);
        for (unsigned n = 0; n < 300; n++) CHECK(has_item(n, 1));
        put_item(10, 2);
        unsigned char key[20];
        key_of(11, key);
        psynx_shader_store_put(key, 20, NULL, 0);
        CHECK(!has_item(11, 1));
        for (unsigned n = 300; n < 320; n++) put_item(n, 1);
    } else if (!strcmp(step, "third")) {
        psynx_shader_store_stats(&stats);
        CHECK(stats.skipped_bytes == 0);
        CHECK(has_item(10, 2));
        CHECK(!has_item(11, 1));
        for (unsigned n = 0; n < 320; n++)
            if (n != 10 && n != 11) CHECK(has_item(n, 1));
        CHECK(stats.items == 319);
    } else if (!strcmp(step, "after-cut")) {
        /* The file ends in the middle of the last record (cut by the test): that one is lost,
         * every earlier one is read, and new ones are added after the damage. */
        psynx_shader_store_stats(&stats);
        CHECK(stats.skipped_bytes > 0);
        CHECK(has_item(10, 2));
        for (unsigned n = 0; n < 319; n++)
            if (n != 10 && n != 11) CHECK(has_item(n, 1));
        CHECK(!has_item(319, 1));
        for (unsigned n = 400; n < 410; n++) put_item(n, 1);
        put_item(319, 1);
    } else if (!strcmp(step, "after-more")) {
        for (unsigned n = 400; n < 410; n++) CHECK(has_item(n, 1));
        CHECK(has_item(319, 1));
        CHECK(has_item(10, 2));
    } else if (!strcmp(step, "after-flip")) {
        /* One byte changed inside one record (the test names it by argv's file): only that
         * record is lost. Item 200's record was damaged by the test. */
        psynx_shader_store_stats(&stats);
        CHECK(stats.skipped_bytes > 0);
        CHECK(!has_item(200, 1));
        for (unsigned n = 0; n < 320; n++)
            if (n != 10 && n != 11 && n != 200) CHECK(has_item(n, 1));
        for (unsigned n = 400; n < 410; n++) CHECK(has_item(n, 1));
    } else {
        return 3;
    }
    psynx_shader_store_sync();
    return 0;
}
