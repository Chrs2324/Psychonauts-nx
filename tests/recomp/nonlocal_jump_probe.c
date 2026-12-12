/* Exercises runtime/guest/nonlocal_jump.h over a small fake guest memory. */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <setjmp.h>
#define RECOMP_TLS __thread
RECOMP_TLS uint32_t g_eax, g_ecx, g_edx, g_ebx, g_esp, g_ebp, g_esi, g_edi, g_fs_base, g_seh_ebp;
static uint8_t memory[0x10000];
#define MEM32(a) (*(uint32_t *)(memory + (a)))
/* The main guest stack of this probe; 0xc000 and up stands for a coroutine's own stack. */
#define NONLOCAL_ON_MAIN_STACK(a) ((a) >= 0x6000u && (a) < 0xa000u)
static jmp_buf capacity_stop;
static int expect_capacity_stop;
#define NONLOCAL_CAPACITY_STOP() do { if (expect_capacity_stop) longjmp(capacity_stop, 1); abort(); } while (0)
#define NONLOCAL_PUBLISHED_BUFFER 0x3100u
#include "../../runtime/guest/nonlocal_jump.h"

enum { BUFFER = 0x2000, COPY = 0x2800, TIB = 0x100, RETURN = 0x401234 };
static uint32_t jump_buffer = BUFFER; /* the buffer deeper() jumps through */
static uint32_t coroutine_stack;      /* nonzero: deeper() moves ESP there first, as the game's script threads do */
static uint32_t resumed_at;
static void record(uint32_t resume) { resumed_at = resume; }
static int failures;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); failures++; } } while (0)

/* What the host's _setjmp3 does inside the call (esp points at the return address). */
static void host_setjmp3(uint32_t buffer) {
    const uint32_t words[10] = {g_ebp, g_ebx, g_edi, g_esi, g_esp, MEM32(g_esp), MEM32(g_fs_base), 0xffffffffu, 0x56433230u, 0};
    memcpy(memory + buffer, words, sizeof words);
    nonlocal_filled(buffer, words);
}

/* Out of line, as the game reaches longjmp: through the import path in another unit. */
static __attribute__((noinline)) void deeper(int levels, uint32_t value) {
    /* A real native frame on every level, so the jump has frames to unwind. */
    volatile char frame[64];
    frame[0] = (char)levels;
    (void)frame[0];
    g_esp -= 0x40;
    if (levels) deeper(levels - 1, value);
    else {
        if (coroutine_stack) g_esp = coroutine_stack;
        g_ebx = g_esi = g_edi = g_ebp = 0xdeadbeef;
        guest_longjmp(jump_buffer, value, record);
        printf("FAIL: guest_longjmp returned\n");
        failures++;
    }
}

static void round_trip(uint32_t value, uint32_t expected) {
    g_fs_base = TIB; MEM32(TIB) = 0x5000;
    g_esp = 0x8000; MEM32(g_esp) = BUFFER; /* the argument */
    g_ebp = 0x7000; g_ebx = 11; g_edi = 22; g_esi = 33;
    { int v = setjmp(*recomp_setjmp_slot(MEM32(g_esp)));
      if (v) {
          g_ebp = g_seh_ebp; /* what the generated wrapper does */
          CHECK((uint32_t)v == expected && g_eax == expected);
          CHECK(g_ebp == 0x7000 && g_ebx == 11 && g_edi == 22 && g_esi == 33);
          CHECK(g_esp == 0x8000); /* back where the call returns, argument still on the stack */
          CHECK(resumed_at == RETURN);
          recomp_setjmp_leave();
          return;
      }
      g_esp -= 4; MEM32(g_esp) = RETURN; /* the call */
      host_setjmp3(BUFFER);
      memcpy(memory + COPY, memory + BUFFER, 64); /* the game copies jmp_bufs whole */
      g_esp += 4; /* first return */
      g_eax = 0;
      deeper(5, value);
    }
}

/* A scheduler and a script coroutine, shaped like the game's (0x5CE7C0 and 0x5CD980). */
enum { OBJECT = 0x3000, GLOBAL = NONLOCAL_PUBLISHED_BUFFER, SCHEDULER_COPY = 0x7800, SCRIPT_STACK = 0xd000, YIELD_RETURN = 0x405678 };
static int script_state; /* 1 new, 4 suspended, 0 finished */
static unsigned yields, resumes, frames_intact = 1, finished, scheduler_calls;

/* The translator disables optimization in frames that contain the wrapped setjmp. */
static __attribute__((noinline, optimize("O0"))) void yield_now(void) {
    g_esp -= 0x80;
    const uint32_t copy = g_esp; /* a guest local: the scheduler's context, before re-arming */
    memcpy(memory + copy, memory + OBJECT, 40);
    script_state = 4;
    g_esp -= 4; MEM32(g_esp) = OBJECT; /* the argument */
    { int v = setjmp(*recomp_setjmp_slot(MEM32(g_esp)));
      if (v) { g_esp += 4 + 0x80; resumes++; recomp_setjmp_leave(); return; }
      g_esp -= 4; MEM32(g_esp) = YIELD_RETURN; host_setjmp3(OBJECT); g_esp += 4;
    }
    yields++;
    guest_longjmp(copy, 1, record);
    printf("FAIL: yield did not jump\n");
    failures++;
}

static __attribute__((noinline)) unsigned script(int depth, unsigned seed) {
    volatile unsigned local[16];
    for (unsigned i = 0; i < 16; i++) local[i] = seed * 31u + i + (unsigned)depth;
    unsigned r = depth ? script(depth - 1, seed * 7u + 1u) : 0u;
    if (!depth) { yield_now(); yield_now(); }
    for (unsigned i = 0; i < 16; i++) if (local[i] != seed * 31u + i + (unsigned)depth) frames_intact = 0;
    return r + local[3];
}

static __attribute__((noinline, optimize("O0"))) void scheduler(void) {
    g_fs_base = TIB; MEM32(TIB) = 0x5000; g_esp = 0x8000; g_ebp = 0x7000;
    g_ebx = ++scheduler_calls; g_edi = 2; g_esi = 3;
    memcpy(memory + SCHEDULER_COPY, memory + OBJECT, 40); /* the script's context, before re-arming */
    g_esp -= 4; MEM32(g_esp) = OBJECT;
    { int v = setjmp(*recomp_setjmp_slot(MEM32(g_esp)));
      if (v) {
          if (!script_state) CHECK(g_ebx == MEM32(GLOBAL + 4));
          g_esp += 4;
          recomp_setjmp_leave();
          return;
      }
      g_esp -= 4; MEM32(g_esp) = RETURN; host_setjmp3(OBJECT); g_esp += 4;
    }
    g_esp += 4;
    if (script_state == 1) {
        memcpy(memory + GLOBAL, memory + OBJECT, 40);
        script_state = 2;
        g_esp = SCRIPT_STACK; /* the script's own guest stack */
        (void)script(6, 5u);
        /* The script returned, possibly long after this call began: only globals from here. */
        script_state = 0;
        finished++;
        guest_longjmp(GLOBAL, 1, record);
        printf("FAIL: finish did not jump\n");
        failures++;
    } else if (script_state == 4) {
        guest_longjmp(SCHEDULER_COPY, 1, record);
        printf("FAIL: resume did not jump\n");
        failures++;
    }
    recomp_setjmp_leave();
}

/* Arms BUFFER with distinct saved words in a frame of its own. */
static __attribute__((noinline)) void arm_and_return(unsigned sequence, int retire) {
    g_fs_base = TIB; MEM32(TIB) = 0x5000; g_esp = 0x8000; MEM32(g_esp) = BUFFER;
    g_ebx = sequence;
    if (!setjmp(*recomp_setjmp_slot(BUFFER))) {
        g_esp -= 4; MEM32(g_esp) = RETURN; host_setjmp3(BUFFER); g_esp += 4;
    }
    if (retire) recomp_setjmp_leave();
}

static __attribute__((noinline)) void unwind_inner(void) {
    g_esp -= 0x80;
    if (!setjmp(*recomp_setjmp_slot(COPY))) {
        g_esp -= 4;
        MEM32(g_esp) = RETURN;
        host_setjmp3(COPY);
        g_esp += 4;
        deeper(1, 1);
    }
    CHECK(0);
}

static __attribute__((noinline)) void unwind_outer(void) {
    g_esp = 0x8000;
    if (!setjmp(*recomp_setjmp_slot(BUFFER))) {
        g_esp -= 4;
        MEM32(g_esp) = RETURN;
        host_setjmp3(BUFFER);
        g_esp += 4;
        unwind_inner();
        CHECK(0);
    }
    CHECK(guest_longjmp(COPY, 1, record) == NONLOCAL_NOT_ARMED);
    recomp_setjmp_leave();
}

int main(void) {
    round_trip(7, 7);
    round_trip(0, 1); /* longjmp(buf, 0) returns 1 */
    jump_buffer = COPY; /* through a copy of the armed buffer */
    round_trip(9, 9);
    jump_buffer = BUFFER;
    coroutine_stack = 0xc000; /* from a coroutine stack back to the scheduler's setjmp */
    round_trip(5, 5);
    coroutine_stack = 0;

    /* Pause a script while other calls repeatedly arm the same buffer with distinct words.
     * A full table of stale frames used to evict the still-suspended script. */
    script_state = 1;
    for (int k = 0; k < 4; k++) {
        if (k == 1)
            for (unsigned i = 0; i < 4096; i++) arm_and_return(i, 1);
        scheduler();
    }
    CHECK(yields == 2 && resumes == 2 && finished == 1 && script_state == 0);
    CHECK(frames_intact);
    CHECK(nonlocal_head == NONLOCAL_NONE);
    g_esp = SCRIPT_STACK;
    CHECK(guest_longjmp(GLOBAL, 1, record) == NONLOCAL_NOT_ARMED);

    /* Retire a suspended script by pool reset and by deallocation. The copy stays readable. */
    for (int recycle = 0; recycle < 2; recycle++) {
        script_state = 1;
        scheduler();
        CHECK(script_state == 4);
        memcpy(memory + COPY, memory + OBJECT, 64);
        if (recycle) {
            recomp_script_stack_retired(0xc000, 0x2000);
            CHECK(nonlocal_pool_released == 1);
        } else {
            CHECK(nonlocal_release_stack(0xc000, 0x2000, 0) == 1);
        }
        CHECK(guest_longjmp(COPY, 1, record) == NONLOCAL_NOT_ARMED);
        CHECK(nonlocal_head == NONLOCAL_NONE);
    }

    unwind_outer();
    CHECK(nonlocal_head == NONLOCAL_NONE);

    /* Refusals. Arm a buffer first. */
    g_fs_base = TIB; MEM32(TIB) = 0x5000; g_esp = 0x8000; MEM32(g_esp) = BUFFER;
    recomp_setjmp_slot(BUFFER);
    g_esp -= 4; MEM32(g_esp) = RETURN; host_setjmp3(BUFFER); g_esp += 4;
    CHECK(guest_longjmp(0x3800, 1, record) == NONLOCAL_BAD_BUFFER); /* zeros: not a VC90 buffer */
    memcpy(memory + COPY, memory + BUFFER, 64);
    MEM32(COPY + 4) ^= 1; /* contents no context saved */
    CHECK(guest_longjmp(COPY, 1, record) == NONLOCAL_NOT_ARMED);
    g_esp = 0x9000; /* the setjmp frame has returned */
    CHECK(guest_longjmp(BUFFER, 1, record) == NONLOCAL_FRAME_GONE);
    g_esp = 0x7f00;
    MEM32(TIB) = 0x5100; /* a different SEH registration is active */
    CHECK(guest_longjmp(BUFFER, 1, record) == NONLOCAL_NEEDS_UNWIND);
    MEM32(TIB) = 0x5000;
    arm_and_return(0, 0);
    g_esp = 0xc000; /* off the main stack, and the host frame that armed the buffer has returned */
    CHECK(guest_longjmp(BUFFER, 1, record) == NONLOCAL_FRAME_GONE);
    g_esp = 0x7f00;
    MEM32(BUFFER + 32) = 0; /* not a VC90 buffer */
    CHECK(guest_longjmp(BUFFER, 1, record) == NONLOCAL_BAD_BUFFER);

    /* Even when capacity is exhausted, the oldest context stays indexed. */
    while (nonlocal_head != NONLOCAL_NONE) nonlocal_release(nonlocal_head);
    arm_and_return(0, 0);
    memcpy(memory + COPY, memory + BUFFER, 64);
    for (unsigned i = 1; i < NONLOCAL_SLOTS; i++) arm_and_return(i, 0);
    expect_capacity_stop = 1;
    if (!setjmp(capacity_stop)) {
        arm_and_return(NONLOCAL_SLOTS, 0);
        CHECK(0);
    }
    expect_capacity_stop = 0;
    g_esp = 0x9000;
    CHECK(guest_longjmp(COPY, 1, record) == NONLOCAL_FRAME_GONE);
    if (!failures) puts("nonlocal jump passed");
    return failures != 0;
}
