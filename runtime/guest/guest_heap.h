/* The guest heap: the memory the runtime hands to the game and its DLLs (HeapAlloc, malloc,
 * _aligned_malloc and the runtime's own guest objects), in [PROCESS_HEAP, PROCESS_HEAP +
 * PROCESS_HEAP_SIZE), a power of two.
 *
 * A buddy allocator. A block of class c is 2^c bytes (c >= 5), aligned to its size relative to
 * the heap's start, with a 16-byte header {class, requested size, magic, link}; the caller gets
 * the bytes after the header, the requested ones zeroed. galloc takes the most recently freed
 * block of the smallest class that fits and splits it, each upper half going to its class.
 * gfree keeps the block in a quarantine first (4,096 blocks or 64 MiB, oldest out first) with its
 * contents intact, as Windows' heap does not hand a freed block back at once and the game still
 * reads a block just after freeing it; a block leaving the quarantine joins its buddy for as long
 * as the buddy is free and of the same class. When nothing fits, the quarantine is emptied
 * and the request tried again before the run stops.
 *
 * A free block's header is {class, previous, 0, next} (guest addresses; 0 ends a list), so the
 * free lists live in the heap itself; which blocks are free is kept on the host (heap_free_bit),
 * never read from guest bytes. The start-up oracle models this allocator byte for byte
 * (tools/contracts/cpp_startup_contract.py, raw_alloc and raw_release).
 *
 * Replaces SH2-NX's size-class heap (roadmap R1, 2026-11-20), which never joined blocks of
 * different classes: in the camp its top reached 238 of 256 MiB with about 55 MiB live.
 */
#ifndef GUEST_HEAP_H
#define GUEST_HEAP_H
#include <pthread.h>
#include <stdarg.h>

#define HEAP_LO PROCESS_HEAP
#define HEAP_HI (PROCESS_HEAP + PROCESS_HEAP_SIZE)
#define HEAP_MIN_CLASS 5u
#define BLOCK_MAGIC 0x53483248u
#define QUARANTINE_BYTES (64u << 20)
#define QUARANTINE_SLOTS 4096u
typedef struct { uint32_t cls, req, magic, pad; } BlockHdr;

static uint32_t heap_top_class;            /* log2 of the heap's size */
static uint32_t heap_free_head[33];        /* each class's free list, most recent first */
static uint8_t *heap_free_bits[33];        /* bit i of class c: block i of that class is free */
static uint32_t heap_high;                 /* the highest block end handed out, from HEAP_LO */
static uint32_t heap_quarantine[QUARANTINE_SLOTS], heap_q_head, heap_q_count, heap_q_bytes;
static pthread_mutex_t heap_mutex = PTHREAD_MUTEX_INITIALIZER;

static void heap_trace_report(void);
static void heap_fatal(const char *message, uint32_t value) {
    fprintf(stderr, "guest heap: ");
    fprintf(stderr, message, value);
    fprintf(stderr, " (heap 0x%x-0x%x, high 0x%x)\n", (unsigned)HEAP_LO, (unsigned)HEAP_HI, (unsigned)(HEAP_LO + heap_high));
    heap_trace_report();
    exit(99);
}
static BlockHdr *heap_header(uint32_t block) { return (BlockHdr *)XBOX_PTR(block); }
static uint32_t heap_index(uint32_t block, uint32_t cls) { return (block - HEAP_LO) >> cls; }
static int heap_is_free(uint32_t block, uint32_t cls) {
    const uint32_t i = heap_index(block, cls);
    return heap_free_bits[cls][i >> 3] >> (i & 7) & 1;
}
static void heap_set_free(uint32_t block, uint32_t cls, int free) {
    const uint32_t i = heap_index(block, cls);
    if (free) heap_free_bits[cls][i >> 3] |= (uint8_t)(1u << (i & 7));
    else heap_free_bits[cls][i >> 3] &= (uint8_t)~(1u << (i & 7));
}
/* Free-list operations: push at the front, take from the front, unlink anywhere. */
static void heap_push(uint32_t block, uint32_t cls) {
    const uint32_t next = heap_free_head[cls];
    *heap_header(block) = (BlockHdr){cls, 0, 0, next};
    if (next) heap_header(next)->req = block;
    heap_free_head[cls] = block;
    heap_set_free(block, cls, 1);
}
static void heap_unlink(uint32_t block, uint32_t cls) {
    BlockHdr *h = heap_header(block);
    const uint32_t previous = h->req, next = h->pad;
    if (previous) heap_header(previous)->pad = next; else heap_free_head[cls] = next;
    if (next) heap_header(next)->req = previous;
    heap_set_free(block, cls, 0);
}
static void heap_start(void) {
    if (heap_top_class) return;
    uint32_t c = 0;
    while ((1ull << c) < (uint64_t)PROCESS_HEAP_SIZE) c++;
    if ((1ull << c) != (uint64_t)PROCESS_HEAP_SIZE || c < HEAP_MIN_CLASS || c > 31u) heap_fatal("heap size 0x%x is not a power of two", PROCESS_HEAP_SIZE);
    for (uint32_t k = HEAP_MIN_CLASS; k <= c; k++) {
        const size_t bits = (size_t)1 << (c - k);
        heap_free_bits[k] = calloc((bits + 7u) / 8u, 1);
        if (!heap_free_bits[k]) heap_fatal("no host memory for the heap's map (class %u)", k);
    }
    heap_top_class = c;
    heap_push(HEAP_LO, c);
}
/* A block leaving the quarantine (or too big for it) joins its free buddies, then is listed. */
static void heap_release(uint32_t block) {
    uint32_t cls = heap_header(block)->cls;
    while (cls < heap_top_class) {
        const uint32_t buddy = HEAP_LO + ((block - HEAP_LO) ^ (1u << cls));
        if (!heap_is_free(buddy, cls)) break;
        heap_unlink(buddy, cls);
        if (buddy < block) block = buddy;
        cls++;
    }
    heap_push(block, cls);
}
static uint32_t heap_take(uint32_t cls) {
    uint32_t c = cls;
    while (c <= heap_top_class && !heap_free_head[c]) c++;
    if (c > heap_top_class) return 0;
    const uint32_t block = heap_free_head[c];
    heap_unlink(block, c);
    while (c > cls) { c--; heap_push(block + (1u << c), c); }
    return block;
}

static uint32_t guest_heap_alloc(uint32_t size) {
    uint32_t cls = HEAP_MIN_CLASS;
    while ((1ull << cls) < (uint64_t)size + sizeof(BlockHdr)) cls++;
    pthread_mutex_lock(&heap_mutex);
    heap_start();
    if (cls > heap_top_class) heap_fatal("guest heap: a block of %u bytes is bigger than the heap", size);
    uint32_t block = heap_take(cls);
    if (!block) {
        /* Nothing fits: the quarantine goes back first. */
        while (heap_q_count) {
            const uint32_t old = heap_quarantine[heap_q_head];
            heap_q_head = (heap_q_head + 1u) % QUARANTINE_SLOTS; heap_q_count--;
            heap_q_bytes -= 1u << heap_header(old)->cls;
            heap_release(old);
        }
        block = heap_take(cls);
        if (!block) heap_fatal("guest heap exhausted (%u bytes)", size);
    }
    if (block - HEAP_LO + (1u << cls) > heap_high) heap_high = block - HEAP_LO + (1u << cls);
    pthread_mutex_unlock(&heap_mutex);
    *heap_header(block) = (BlockHdr){cls, size, BLOCK_MAGIC, 0};
    memset((void *)XBOX_PTR(block + sizeof(BlockHdr)), 0, size);
    return block + sizeof(BlockHdr);
}
static BlockHdr *hdr(uint32_t va) {
    if (va < HEAP_LO + sizeof(BlockHdr) || va >= HEAP_HI || heap_header(va - sizeof(BlockHdr))->magic != BLOCK_MAGIC)
        heap_fatal("bad guest heap pointer %08X", va);
    return heap_header(va - sizeof(BlockHdr));
}
static void guest_heap_free(uint32_t va) {
    if (!va) return;
    BlockHdr *h = hdr(va);
    pthread_mutex_lock(&heap_mutex);
#ifdef GUEST_HEAP_ON_FREE
    GUEST_HEAP_ON_FREE(va, h->req);
#endif
    h->magic = 0;
    const uint32_t size = 1u << h->cls;
    while (heap_q_count && (heap_q_count == QUARANTINE_SLOTS || heap_q_bytes + size > QUARANTINE_BYTES)) {
        const uint32_t old = heap_quarantine[heap_q_head];
        heap_q_head = (heap_q_head + 1u) % QUARANTINE_SLOTS; heap_q_count--;
        heap_q_bytes -= 1u << heap_header(old)->cls;
        heap_release(old);
    }
    if (heap_q_bytes + size > QUARANTINE_BYTES) heap_release(va - sizeof(BlockHdr)); /* bigger than the quarantine */
    else {
        heap_quarantine[(heap_q_head + heap_q_count++) % QUARANTINE_SLOTS] = va - sizeof(BlockHdr);
        heap_q_bytes += size;
    }
    pthread_mutex_unlock(&heap_mutex);
}
uint32_t gsize(uint32_t va) { return hdr(va)->req; }
uint32_t rt_heap_used(void) { return heap_high; }

/* _aligned_malloc(size, alignment) and _aligned_free(pointer), cdecl: the pointer handed out is
 * aligned up past a word that holds the block's own address. */
uint32_t galloc(uint32_t size);
void gfree(uint32_t va);
static uint32_t c_aligned_malloc(void) {
    const uint32_t alignment = MEM32(g_esp + 8) < 4u ? 4u : MEM32(g_esp + 8);
    const uint32_t raw = galloc(MEM32(g_esp + 4) + alignment + 4u);
    const uint32_t aligned = (raw + 4u + alignment - 1u) & ~(alignment - 1u);
    MEM32(aligned - 4u) = raw;
    return aligned;
}
static uint32_t c_aligned_free(void) {
    if (MEM32(g_esp + 4)) gfree(MEM32(MEM32(g_esp + 4) - 4u));
    return 0;
}

/* PSYNX_HEAP_TRACE=1 (diagnosis): allocations tallied by the import being answered
 * (process_crt_target) and the guest return address, with the bytes still held; =2 tallies by the
 * host caller instead (the low 32 bits of the return address, for addr2line). Printed every
 * 64 MiB allocated and when the heap runs out. */
static struct { uint32_t token, ret; uint64_t bytes, live; uint32_t count; } heap_trace_rows[256];
static int heap_trace_on = -1, heap_trace_host;
static uint64_t heap_trace_total, heap_trace_next = 16u << 20;
static void heap_trace_report(void) {
    if (heap_trace_on != 1) return;
    fprintf(stderr, "heap: galloc is at %08X (for addr2line with PSYNX_HEAP_TRACE=2)\n", (unsigned)(uintptr_t)galloc);
    static unsigned char shown[256];
    memset(shown, 0, sizeof shown);
    for (int pass = 0; pass < 12; pass++) {
        int best = -1;
        for (int i = 0; i < 256; i++)
            if (!shown[i] && heap_trace_rows[i].live && (best < 0 || heap_trace_rows[i].live > heap_trace_rows[best].live)) best = i;
        if (best < 0) break;
        shown[best] = 1;
        fprintf(stderr, "heap: %10llu bytes in %7u blocks, %10llu still held, import %08X, return %08X\n",
                (unsigned long long)heap_trace_rows[best].bytes, heap_trace_rows[best].count,
                (unsigned long long)heap_trace_rows[best].live, heap_trace_rows[best].token, heap_trace_rows[best].ret);
    }
}
uint32_t galloc(uint32_t size) {
    if (heap_trace_on < 0) { const char *t = getenv("PSYNX_HEAP_TRACE"); heap_trace_on = t && (*t == '1' || *t == '2'); heap_trace_host = t && *t == '2'; }
    if (heap_trace_on != 1) return guest_heap_alloc(size);
    const uint32_t token = heap_trace_host ? 0u : process_crt_target,
                   ret = heap_trace_host ? (uint32_t)(uintptr_t)__builtin_return_address(0) : process_access(g_esp, 4, 1) ? MEM32(g_esp) : 0;
    unsigned i = (token * 2654435761u ^ ret) & 255u, n = 0;
    while (n++ < 256 && heap_trace_rows[i].count && (heap_trace_rows[i].token != token || heap_trace_rows[i].ret != ret)) i = (i + 1) & 255u;
    if (n <= 256) { heap_trace_rows[i].token = token; heap_trace_rows[i].ret = ret; heap_trace_rows[i].bytes += size; heap_trace_rows[i].live += size; heap_trace_rows[i].count++; }
    heap_trace_total += size;
    if (heap_trace_total >= heap_trace_next) {
        heap_trace_next += 16u << 20;
        fprintf(stderr, "heap: %llu MB allocated in all, high 0x%x\n", (unsigned long long)(heap_trace_total >> 20), (unsigned)(HEAP_LO + heap_high));
        if (!(heap_trace_total >> 20 & 63)) heap_trace_report();
    }
    const uint32_t block = guest_heap_alloc(size);
    if (n <= 256) heap_header(block - sizeof(BlockHdr))->pad = i + 1u; /* the row, while the block is live */
    return block;
}
void gfree(uint32_t va) {
    if (heap_trace_on == 1 && va) {
        const BlockHdr *h = heap_header(va - sizeof(BlockHdr));
        if (h->magic == BLOCK_MAGIC && h->pad && h->pad <= 256u) heap_trace_rows[h->pad - 1u].live -= h->req;
        heap_header(va - sizeof(BlockHdr))->pad = 0;
    }
    guest_heap_free(va);
}
#endif
