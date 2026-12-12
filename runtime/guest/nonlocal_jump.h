/* setjmp and longjmp for the game's imported _setjmp3/longjmp (msvcr90.dll).
 *
 * The game is native C now, one host function per original function, so a guest longjmp
 * has to unwind host frames too. At every call site of the imported _setjmp3 the
 * translators wrap the call in a native setjmp on the buffer recomp_setjmp_slot() returns
 * (tools/pipeline/regenerate_game.py and tools/contracts/cpp_startup_contract.py):
 *
 *     { int v = setjmp(*recomp_setjmp_slot(MEM32(esp)));
 *       if (v) { ebp = g_seh_ebp; eax = v; } else { <the original call> } }
 *
 * The host's _setjmp3 then fills the guest buffer exactly as VC90 does (ebp, ebx, edi,
 * esi, esp, return address, SEH registration, try level, "VC20", unwind function 0) and
 * tells nonlocal_filled() what it saved. guest_longjmp() restores those registers and jumps
 * back to the native buffer, so the code after the call sees eax = value, as after a second
 * return from setjmp.
 *
 * Contexts, not buffers. Each arming is one context, found again by the ten words it saved:
 * the game copies jmp_bufs whole and longjmps through the copies, and re-arms a buffer while a
 * copy of its earlier context is still to be used (longjmp reads only the contents). A newer
 * context with the same words supersedes an older one. The translated function retires its
 * active contexts when it returns. Suspended contexts survive unrelated calls until their
 * stack resumes or the game retires that stack. The engine also publishes a scheduler buffer
 * that survives its issuing call. A later call at the same site and depth supplies the live
 * native target for that copy, while the guest still restores the original saved words.
 *
 * Script coroutines. The game runs Lua script threads on stacks of their own: a scheduler
 * arms a context, moves ESP into a block of the script object and calls the script; a yield
 * re-arms the object's buffer with its own context and longjmps through a copy of the
 * scheduler's; a later scheduler call longjmps back into the yield. Natively the jump out
 * unwinds the script's host frames. So when a jump unwinds host frames that armed contexts,
 * that stretch of the host stack is saved with them; jumping to such a context later puts
 * the stretch back at the same addresses (from below it) and jumps. That needs the resumer to
 * sit at the same host depth as the frame the stretch was saved under, which the engine
 * itself relies on (its scheduler reads its own stack frame after a script returns); a
 * different depth is refused.
 *
 * Fail-closed cases, reported to the caller instead of guessed:
 *   - no live or suspended context with the buffer's contents;
 *   - the guest frame that called setjmp has already returned (judged by the guest stack
 *     pointer, or by the host frame while the guest runs on a stack of its own), another
 *     host thread armed it, or a saved stretch cannot be put back at the resumer's depth;
 *   - the buffer is not a VC90 buffer, or names an unwind function;
 *   - the SEH registration differs from the current one, which would mean running
 *     exception handlers (C++ destructors, __finally) on the way out.
 */
#ifndef NONLOCAL_JUMP_H
#define NONLOCAL_JUMP_H

#include <pthread.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* Whether a guest address lies on the main guest stack. The includer defines it; without it
 * every address counts as the main stack, and only the guest stack pointer decides liveness. */
#ifndef NONLOCAL_ON_MAIN_STACK
#define NONLOCAL_ON_MAIN_STACK(address) ((void)(address), 1)
#endif
#ifndef NONLOCAL_CAPACITY_STOP
#define NONLOCAL_CAPACITY_STOP() exit(91)
#endif

enum {
    NONLOCAL_SLOTS = 1024,
    NONLOCAL_COOKIE = 0x56433230u, /* "VC20" */
    NONLOCAL_STRETCH_LIMIT = 4u << 20 /* bytes of host stack one saved stretch may hold */
};

typedef enum {
    NONLOCAL_JUMPED = 0, /* not returned: guest_longjmp does not return on success */
    NONLOCAL_NOT_ARMED = 1,
    NONLOCAL_FRAME_GONE = 2,
    NONLOCAL_BAD_BUFFER = 3,
    NONLOCAL_NEEDS_UNWIND = 4,
} nonlocal_status;

/* A stretch of the host stack, [low, high), saved when a jump unwound it. */
typedef struct {
    uintptr_t low, high;
    unsigned char *bytes;
    unsigned users; /* contexts that need it */
    uintptr_t site; /* the call site that armed the context the frames were saved under */
} nonlocal_stretch;

/* Keep the saved words and native context apart from the fields read by the slot scans. */
static struct {
    uint32_t buffer;        /* guest jmp_buf it was armed for; 0 for a free slot */
    int filled;             /* words holds what _setjmp3 saved */
    uint32_t words_hash;    /* of nonlocal_cold[slot].words while filled: compared before the words */
    uint32_t guest_sp;      /* guest stack pointer inside the _setjmp3 call (points at the return address) */
    uintptr_t native_frame; /* host stack pointer of the frame setjmp returns into (CFA of recomp_setjmp_slot) */
    uintptr_t site;         /* host return address of recomp_setjmp_slot: which call site armed it */
    pthread_t thread;       /* the host thread that armed it */
    nonlocal_stretch *stretch; /* its host frames, saved; NULL while they are live on the stack */
    uint64_t used;          /* when last armed or jumped to */
} nonlocal_slots[NONLOCAL_SLOTS];
static struct {
    uint32_t words[10];
    jmp_buf native;
} nonlocal_cold[NONLOCAL_SLOTS];
#ifdef NONLOCAL_PUBLISHED_BUFFER
static struct {
    uint32_t words[10];
    uintptr_t frame, site;
    pthread_t thread;
} nonlocal_published;
#endif
static uint32_t nonlocal_words_hash(const uint32_t words[10]) {
    uint32_t h = 2166136261u;
    for (unsigned i = 0; i < 10; i++) h = (h ^ words[i]) * 16777619u;
    return h;
}
/* One past the highest slot ever armed: slots from here on have never been used (all fields zero),
 * so every scan stops here with the same answer (the scans ran over all 1,024 slots at each
 * setjmp and longjmp, a few percent of the game thread in gameplay, 2026-11-29). */
static unsigned nonlocal_high;
static uint64_t nonlocal_clock;
/* Indexes over the slots:
 *   - armed: a bit per slot with a nonzero buffer, for the first free slot;
 *   - the armed slots in order of `used` (unique: a clock), oldest first; a search for the most
 *     recent slot that matches walks back from the tail;
 *   - the filled slots by the hash of their words, for the slots holding given words. */
enum { NONLOCAL_NONE = 0xffff, NONLOCAL_BUCKETS = 1024 };
static uint64_t nonlocal_armed[NONLOCAL_SLOTS / 64];
static uint16_t nonlocal_prev[NONLOCAL_SLOTS], nonlocal_next[NONLOCAL_SLOTS];
static uint16_t nonlocal_head = NONLOCAL_NONE, nonlocal_tail = NONLOCAL_NONE;
static uint16_t nonlocal_bucket[NONLOCAL_BUCKETS], nonlocal_chain[NONLOCAL_SLOTS];
static int nonlocal_buckets_ready;
/* The slots that are filled and whose host frames are live (no saved stretch): a bit each. The
 * scans for contexts armed inside a stretch of the host stack (at every longjmp) visit only these,
 * in slot order, as the scan over [0, nonlocal_high) did; the rest of that scan's test is unchanged
 * (nonlocal_live_inside). Kept exact by nonlocal_live_note wherever `filled` or `stretch` changes. */
static uint64_t nonlocal_live[NONLOCAL_SLOTS / 64];
static void nonlocal_live_note(unsigned slot);
#define NONLOCAL_FOR_LIVE(i, body) \
    for (unsigned _w = 0; _w * 64u < nonlocal_high; _w++) \
        for (uint64_t _bits = nonlocal_live[_w]; _bits; _bits &= _bits - 1u) { \
            const unsigned i = _w * 64u + (unsigned)__builtin_ctzll(_bits); \
            body \
        }
static void nonlocal_unlink(unsigned slot) {
    if (!(nonlocal_armed[slot / 64] >> (slot % 64) & 1u)) return;
    nonlocal_armed[slot / 64] &= ~(1ull << (slot % 64));
    const uint16_t p = nonlocal_prev[slot], n = nonlocal_next[slot];
    if (p != NONLOCAL_NONE) nonlocal_next[p] = n; else nonlocal_head = n;
    if (n != NONLOCAL_NONE) nonlocal_prev[n] = p; else nonlocal_tail = p;
}
/* A slot armed (nonzero buffer) whose `used` was just set to the newest clock value goes last. */
static void nonlocal_append(unsigned slot) {
    nonlocal_unlink(slot);
    if (!nonlocal_slots[slot].buffer) return;
    nonlocal_armed[slot / 64] |= 1ull << (slot % 64);
    nonlocal_prev[slot] = nonlocal_tail;
    nonlocal_next[slot] = NONLOCAL_NONE;
    if (nonlocal_tail != NONLOCAL_NONE) nonlocal_next[nonlocal_tail] = (uint16_t)slot; else nonlocal_head = (uint16_t)slot;
    nonlocal_tail = (uint16_t)slot;
}
static void nonlocal_index_put(unsigned slot) {
    if (!nonlocal_buckets_ready) { memset(nonlocal_bucket, 0xff, sizeof nonlocal_bucket); nonlocal_buckets_ready = 1; }
    const unsigned b = nonlocal_slots[slot].words_hash % NONLOCAL_BUCKETS;
    nonlocal_chain[slot] = nonlocal_bucket[b];
    nonlocal_bucket[b] = (uint16_t)slot;
}
static void nonlocal_index_drop(unsigned slot) {
    if (!nonlocal_buckets_ready) return;
    uint16_t *link = &nonlocal_bucket[nonlocal_slots[slot].words_hash % NONLOCAL_BUCKETS];
    while (*link != NONLOCAL_NONE && *link != slot) link = &nonlocal_chain[*link];
    if (*link == slot) *link = nonlocal_chain[slot];
}
/* Host stack positions of frames that had a saved stretch put back below them: frames of a
 * later call of the same function at the same depth, whose own record of a call they made is
 * not the one a returning coroutine frame belongs to (see nonlocal_frame_resumed). */
static uintptr_t nonlocal_resumed_tops[8];
static unsigned nonlocal_resumed_next;

static void nonlocal_release(unsigned slot) {
    nonlocal_stretch *stretch = nonlocal_slots[slot].stretch;
    if (stretch && !--stretch->users) {
        free(stretch->bytes);
        free(stretch);
    }
    nonlocal_slots[slot].stretch = NULL;
    if (nonlocal_slots[slot].filled) nonlocal_index_drop(slot);
    nonlocal_slots[slot].buffer = 0;
    nonlocal_slots[slot].filled = 0;
    nonlocal_live_note(slot);
    nonlocal_unlink(slot);
}
static void nonlocal_live_note(unsigned slot) {
    if (nonlocal_slots[slot].filled && !nonlocal_slots[slot].stretch) nonlocal_live[slot / 64] |= 1ull << (slot % 64);
    else nonlocal_live[slot / 64] &= ~(1ull << (slot % 64));
}

#ifdef NONLOCAL_PUBLISHED_BUFFER
/* The game copies a scheduler's buffer here before switching to the script stack. Keep the
 * exact guest record after the scheduler returns. Its old native jmp_buf has expired. */
static void nonlocal_remember_published(unsigned slot) {
    const uint32_t *words = nonlocal_cold[slot].words;
    if (words[4] != MEM32(NONLOCAL_PUBLISHED_BUFFER + 16) ||
        words[5] != MEM32(NONLOCAL_PUBLISHED_BUFFER + 20)) return;
    for (unsigned i = 0; i < 10; i++)
        if (words[i] != MEM32(NONLOCAL_PUBLISHED_BUFFER + 4u * i)) return;
    memcpy(nonlocal_published.words, words, sizeof nonlocal_published.words);
    nonlocal_published.frame = nonlocal_slots[slot].native_frame;
    nonlocal_published.site = nonlocal_slots[slot].site;
    nonlocal_published.thread = nonlocal_slots[slot].thread;
}

static unsigned nonlocal_published_target(const uint32_t words[10], uintptr_t cfa, pthread_t self) {
    if (nonlocal_published.frame < cfa || !pthread_equal(nonlocal_published.thread, self) ||
        memcmp(words, nonlocal_published.words, sizeof nonlocal_published.words)) return NONLOCAL_SLOTS;
    for (uint16_t i = nonlocal_tail; i != NONLOCAL_NONE; i = nonlocal_prev[i]) {
        if (nonlocal_slots[i].filled && !nonlocal_slots[i].stretch &&
            nonlocal_slots[i].native_frame == nonlocal_published.frame &&
            nonlocal_slots[i].site == nonlocal_published.site &&
            pthread_equal(nonlocal_slots[i].thread, self) && nonlocal_slots[i].guest_sp == words[4] &&
            nonlocal_cold[i].words[0] == words[0] && nonlocal_cold[i].words[5] == words[5]) return i;
    }
    return NONLOCAL_SLOTS;
}
#endif

static int nonlocal_live_inside(unsigned i, uintptr_t low, uintptr_t high, pthread_t self);

/* Called at a return from a translated function that contains a wrapped _setjmp3. The CFA is
 * its native stack position, as at the arming call. A suspended script may use those same
 * native addresses, so retire only the active contexts on this thread. */
__attribute__((noinline)) void recomp_setjmp_leave(void) {
    const uintptr_t frame = (uintptr_t)__builtin_dwarf_cfa();
    const pthread_t self = pthread_self();
    for (uint16_t i = nonlocal_head, next; i != NONLOCAL_NONE; i = next) {
        next = nonlocal_next[i];
        if (!nonlocal_live_inside(i, frame, frame + 1u, self)) continue;
#ifdef NONLOCAL_PUBLISHED_BUFFER
        nonlocal_remember_published(i);
#endif
        nonlocal_release(i);
    }
}

/* A retired guest stack cannot be resumed. Use the saved stack pointer rather than the original
 * buffer address, since the guest can copy that buffer out of its original allocation. */
static unsigned nonlocal_release_stack(uint32_t address, uint32_t size, int suspended_only) {
    unsigned released = 0;
    for (uint16_t i = nonlocal_head, next; i != NONLOCAL_NONE; i = next) {
        next = nonlocal_next[i];
        if (nonlocal_slots[i].guest_sp - address < size && (!suspended_only || nonlocal_slots[i].stretch)) {
            nonlocal_release(i);
            released++;
        }
    }
    return released;
}

/* The game's script pool may recycle a stack without freeing the allocation. The original reset
 * abandons suspended frames. Frames still executing retire at their own return or unwind. */
static uint64_t nonlocal_pool_released;
void recomp_script_stack_retired(uint32_t address, uint32_t size) {
    nonlocal_pool_released += nonlocal_release_stack(address, size, 1);
}

/* Called by generated code at a _setjmp3 call site, with the guest buffer address. The
 * guest stack pointer then points at the first argument; inside the call it will be four
 * bytes lower, at the return address, which is what _setjmp3 saves. */
__attribute__((noinline)) jmp_buf *recomp_setjmp_slot(uint32_t buffer) {
    const uint32_t inside = g_esp - 4u;
    /* The caller's stack pointer at this call: the frame setjmp returns into. Kept out of line
     * so this is always the caller's, never an inlined frame's. */
    const uintptr_t frame = (uintptr_t)__builtin_dwarf_cfa();
    unsigned slot = NONLOCAL_SLOTS;
    for (unsigned w = 0; w < NONLOCAL_SLOTS / 64; w++) {
        const uint64_t free_bits = ~nonlocal_armed[w];
        if (free_bits) {
            slot = w * 64u + (unsigned)__builtin_ctzll(free_bits);
            break;
        }
    }
    if (slot == NONLOCAL_SLOTS) NONLOCAL_CAPACITY_STOP();
    if (slot >= nonlocal_high) nonlocal_high = slot + 1u;
    nonlocal_release(slot);
    nonlocal_slots[slot].buffer = buffer;
    nonlocal_slots[slot].guest_sp = inside;
    nonlocal_slots[slot].native_frame = frame;
    nonlocal_slots[slot].site = (uintptr_t)__builtin_return_address(0);
    nonlocal_slots[slot].thread = pthread_self();
    nonlocal_slots[slot].used = ++nonlocal_clock;
    nonlocal_append(slot);
    return &nonlocal_cold[slot].native;
}

/* The host's _setjmp3 has saved `words` into `buffer`: they name the context armed last for
 * that buffer on this thread. An older context with the same words is superseded. */
static void nonlocal_filled(uint32_t buffer, const uint32_t words[10]) {
    unsigned slot = NONLOCAL_SLOTS;
    const pthread_t self = pthread_self();
    if (buffer) { /* a matching slot is armed: the most recent one is the first from the tail */
        for (uint16_t i = nonlocal_tail; i != NONLOCAL_NONE; i = nonlocal_prev[i])
            if (nonlocal_slots[i].buffer == buffer && !nonlocal_slots[i].filled && pthread_equal(nonlocal_slots[i].thread, self)) {
                slot = i;
                break;
            }
    } else {
        for (unsigned i = 0; i < nonlocal_high; i++) {
            if (nonlocal_slots[i].buffer == buffer && !nonlocal_slots[i].filled &&
                pthread_equal(nonlocal_slots[i].thread, self) &&
                (slot == NONLOCAL_SLOTS || nonlocal_slots[i].used > nonlocal_slots[slot].used))
                slot = i;
        }
    }
    if (slot == NONLOCAL_SLOTS) return; /* not a wrapped call site: no context, longjmp refuses */
    const uint32_t hash = nonlocal_words_hash(words);
    if (nonlocal_buckets_ready)
        for (uint16_t i = nonlocal_bucket[hash % NONLOCAL_BUCKETS], next; i != NONLOCAL_NONE; i = next) {
            next = nonlocal_chain[i];
            if (i != slot && nonlocal_slots[i].filled && nonlocal_slots[i].words_hash == hash &&
                !memcmp(nonlocal_cold[i].words, words, sizeof nonlocal_cold[i].words))
                nonlocal_release(i);
        }
    memcpy(nonlocal_cold[slot].words, words, sizeof nonlocal_cold[slot].words);
    nonlocal_slots[slot].words_hash = hash;
    nonlocal_slots[slot].filled = 1;
    nonlocal_live_note(slot);
    nonlocal_index_put(slot);
}

/* The translator's own longjmp lowering is for a statically linked longjmp; the game's is an
 * import, answered by the host, so this entry point is not used by generated code. */
int recomp_guest_longjmp(uint32_t buffer, uint32_t value) {
    (void)buffer;
    (void)value;
    return 0;
}

/* An address on the host stack below every frame of the caller. */
static __attribute__((noinline)) uintptr_t nonlocal_stack_here(void) {
    volatile unsigned char mark = 0;
    return (uintptr_t)&mark;
}

static int nonlocal_live_inside(unsigned i, uintptr_t low, uintptr_t high, pthread_t self) {
    return nonlocal_slots[i].filled && !nonlocal_slots[i].stretch && pthread_equal(nonlocal_slots[i].thread, self) &&
           nonlocal_slots[i].native_frame >= low && nonlocal_slots[i].native_frame < high;
}

/* Saves [low, high) of the host stack for every live context armed inside it. Returns 0 when
 * it is too large to keep. */
static int nonlocal_save(uintptr_t low, uintptr_t high, uintptr_t site) {
    unsigned users = 0;
    const pthread_t self = pthread_self();
    NONLOCAL_FOR_LIVE(i, users += (unsigned)nonlocal_live_inside(i, low, high, self);)
    if (!users) return 1;
    if (high - low > NONLOCAL_STRETCH_LIMIT) return 0;
    nonlocal_stretch *stretch = malloc(sizeof *stretch);
    unsigned char *bytes = malloc(high - low);
    if (!stretch || !bytes) exit(91);
    memcpy(bytes, (const void *)low, high - low);
    *stretch = (nonlocal_stretch){low, high, bytes, users, site};
    NONLOCAL_FOR_LIVE(i, if (nonlocal_live_inside(i, low, high, self)) { nonlocal_slots[i].stretch = stretch; nonlocal_live_note(i); })
    return 1;
}

/* Whether the frame at host stack position `frame` (its stack pointer) had a stretch put back
 * below it. A script coroutine that finishes returns into the scheduler function at that
 * position, but the frame there belongs to the scheduler call that resumed it, not the one that
 * started it: the native copy of the registers it kept for that call is another call's. */
static int nonlocal_frame_resumed(uintptr_t frame) {
    for (unsigned i = 0; i < sizeof nonlocal_resumed_tops / sizeof *nonlocal_resumed_tops; i++)
        if (frame && nonlocal_resumed_tops[i] == frame) return 1;
    return 0;
}

/* Puts a saved stretch back and jumps into it. Runs below the stretch: the caller made room. */
static __attribute__((noinline, noreturn)) void nonlocal_restore_and_jump(unsigned slot, int value) {
    nonlocal_stretch *stretch = nonlocal_slots[slot].stretch;
    if (!nonlocal_frame_resumed(stretch->high))
        nonlocal_resumed_tops[nonlocal_resumed_next++ % (sizeof nonlocal_resumed_tops / sizeof *nonlocal_resumed_tops)] = stretch->high;
    memcpy((void *)stretch->low, stretch->bytes, stretch->high - stretch->low);
    /* The frames are live again: every context that needed them uses them in place. `users` of
     * them hold it (set to the count in nonlocal_save, less one per release), so the search ends there. */
    for (unsigned i = 0, left = stretch->users; i < nonlocal_high && left; i++)
        if (nonlocal_slots[i].stretch == stretch) { nonlocal_slots[i].stretch = NULL; nonlocal_live_note(i); left--; }
    free(stretch->bytes);
    free(stretch);
    longjmp(nonlocal_cold[slot].native, value);
}

static __attribute__((noinline, noreturn)) void nonlocal_resume(unsigned slot, int value) {
    const uintptr_t low = nonlocal_slots[slot].stretch->low, here = nonlocal_stack_here();
    /* Room below the stretch, so that copying it back cannot overwrite the copying frame. */
    volatile unsigned char *room = here > low - 8192u ? __builtin_alloca(here - low + 8192u) : NULL;
    if (room) room[0] = 0;
    nonlocal_restore_and_jump(slot, value);
}

/* Restores the guest registers saved in `buffer` and jumps. `before_jump` runs after the
 * registers are restored and before the native jump (the recorder writes the crossing
 * there). Returns only on failure. */
static nonlocal_status guest_longjmp(uint32_t buffer, uint32_t value, void (*before_jump)(uint32_t resume)) {
    uint32_t words[10];
    for (unsigned i = 0; i < 10; i++) words[i] = MEM32(buffer + 4u * i);
    if (words[8] != NONLOCAL_COOKIE || words[9] != 0u) return NONLOCAL_BAD_BUFFER;
    unsigned slot = NONLOCAL_SLOTS;
    const pthread_t self = pthread_self();
    const uintptr_t cfa = (uintptr_t)__builtin_dwarf_cfa();
    const uint32_t hash = nonlocal_words_hash(words);
    if (nonlocal_buckets_ready) /* every filled slot is in its bucket: the most recent match */
        for (uint16_t i = nonlocal_bucket[hash % NONLOCAL_BUCKETS]; i != NONLOCAL_NONE; i = nonlocal_chain[i])
            if (nonlocal_slots[i].filled && nonlocal_slots[i].words_hash == hash && !memcmp(nonlocal_cold[i].words, words, sizeof words) &&
                (slot == NONLOCAL_SLOTS || nonlocal_slots[i].used > nonlocal_slots[slot].used))
                slot = i;
#ifdef NONLOCAL_PUBLISHED_BUFFER
    if (slot == NONLOCAL_SLOTS && buffer == NONLOCAL_PUBLISHED_BUFFER)
        slot = nonlocal_published_target(words, cfa, self);
#endif
    if (slot == NONLOCAL_SLOTS) return NONLOCAL_NOT_ARMED;
    if (words[4] != nonlocal_slots[slot].guest_sp || !pthread_equal(nonlocal_slots[slot].thread, self))
        return NONLOCAL_FRAME_GONE;
    nonlocal_stretch *stretch = nonlocal_slots[slot].stretch;
    if (stretch) {
        /* Saved frames: the resumer must stand where the frame above them stood, which is
         * where the context it armed last returns to. */
        unsigned resumer = NONLOCAL_SLOTS; /* filled slots are armed: the first match from the tail is the most recent */
        for (uint16_t i = nonlocal_tail; i != NONLOCAL_NONE; i = nonlocal_prev[i])
            if (nonlocal_slots[i].filled && !nonlocal_slots[i].stretch && pthread_equal(nonlocal_slots[i].thread, self) &&
                nonlocal_slots[i].native_frame >= cfa) {
                resumer = i;
                break;
            }
        if (resumer == NONLOCAL_SLOTS || nonlocal_slots[resumer].native_frame != stretch->high) return NONLOCAL_FRAME_GONE;
        {
            static int trace = -1;
            if (trace < 0) { const char *t = getenv("PSYNX_NONLOCAL_TRACE"); trace = t && *t == '1'; }
            if (trace) fprintf(stderr, "nonlocal resume: saved under site %p, resumed from site %p%s\n", (void *)stretch->site,
                               (void *)nonlocal_slots[resumer].site, stretch->site == nonlocal_slots[resumer].site ? "" : " (DIFFERENT)");
        }
    } else if (words[4] < g_esp) {
        /* Live frames: the guest stack grows down, so a live caller frame lies above the
         * current stack pointer. When the guest runs off the main stack (a script coroutine)
         * and the setjmp was made on it, the guest addresses say nothing; then the host frame
         * has to be live: whatever runs inside it has a call-frame address at or below that
         * frame's stack pointer, and anything called after it returned, above. */
        const int other_stack = !NONLOCAL_ON_MAIN_STACK(g_esp) && NONLOCAL_ON_MAIN_STACK(words[4]);
        if (!other_stack || cfa > nonlocal_slots[slot].native_frame) return NONLOCAL_FRAME_GONE;
    }
    if (words[6] != MEM32(g_fs_base)) return NONLOCAL_NEEDS_UNWIND;
    /* An ordinary main-stack unwind discards the frames it leaves. Restoring a suspended stack
     * invalidates the frames in the overwritten range. A switch away from a coroutine saves its
     * frames for a later resume. */
    const uintptr_t here = nonlocal_stack_here();
    if (stretch || (NONLOCAL_ON_MAIN_STACK(g_esp) && NONLOCAL_ON_MAIN_STACK(words[4]))) {
        const uintptr_t high = stretch ? stretch->high : nonlocal_slots[slot].native_frame;
        NONLOCAL_FOR_LIVE(i,
            if (i != slot && nonlocal_live_inside(i, here, high, self)) nonlocal_release(i);)
    } else if (!nonlocal_save(here, nonlocal_slots[slot].native_frame, nonlocal_slots[slot].site)) {
        return NONLOCAL_FRAME_GONE;
    }
    g_ebp = words[0];
    g_seh_ebp = words[0];
    g_ebx = words[1];
    g_edi = words[2];
    g_esi = words[3];
    g_esp = words[4] + 4u; /* after the call returns; cdecl, so the caller pops the arguments */
    g_eax = value ? value : 1u;
    nonlocal_slots[slot].used = ++nonlocal_clock;
    nonlocal_append(slot);
    {   /* PSYNX_NONLOCAL_STATS=1: slots in use, jumps and the stack bytes they copy, every 2,000 jumps. */
        static int stats = -1;
        static uint64_t jumps, saved_bytes, restored_bytes;
        if (stats < 0) { const char *s = getenv("PSYNX_NONLOCAL_STATS"); stats = s && *s == '1'; }
        if (stats) {
            jumps++;
            if (stretch) restored_bytes += stretch->high - stretch->low;
            else saved_bytes += nonlocal_slots[slot].native_frame - here;
            if (jumps % 2000u == 0) {
                unsigned filled = 0, armed = 0;
                for (unsigned i = 0; i < nonlocal_high; i++) { filled += nonlocal_slots[i].filled != 0; armed += nonlocal_slots[i].buffer != 0; }
                fprintf(stderr, "nonlocal: %llu jumps, slots high %u, armed %u, filled %u, setjmps %llu, saved %llu KB, restored %llu KB, retired by pool %llu\n",
                        (unsigned long long)jumps, nonlocal_high, armed, filled, (unsigned long long)nonlocal_clock,
                        (unsigned long long)(saved_bytes >> 10), (unsigned long long)(restored_bytes >> 10),
                        (unsigned long long)nonlocal_pool_released);
            }
        }
    }
    if (before_jump) before_jump(words[5]);
    if (stretch) nonlocal_resume(slot, (int)g_eax);
    longjmp(nonlocal_cold[slot].native, (int)g_eax);
}

#endif
