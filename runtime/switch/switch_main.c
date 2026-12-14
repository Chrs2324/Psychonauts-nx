/* The game program's entry on Horizon (an NRO started from the homebrew menu).
 *
 * Layout on the SD card (PSYCHONAUTS_SWITCH_ROOT): the game folder's contents (Psychonauts.exe,
 * the packages, WorkResource/...), the NRO, and the run's log, psychonauts.log, which receives
 * stderr: the game's own debug output, stops, guards and timing every 60 presents.
 * The profile-performance and capture-frames files enable optional diagnostics.
 * Save data goes to userdata/ there
 * (runtime/guest/userdata_fixture.h).
 *
 * The program runs on a thread with a 64 MiB stack, as guest threads do
 * (runtime/guest/guest_threads.h): translated code recurses on the host stack, and the main
 * thread's stack belongs to the homebrew loader. When it ends, every guest mapping is released
 * (runtime/guest/guest_memory.h) and the process ends (see the end of main); the release also
 * runs from exit().
 * A CPU exception is logged with pc and lr relative to main (addr2line with the ELF) and ends
 * the process. Holding + and - together at a present ends the run cleanly (a stop with reason
 * 13, runtime/guest/d3d9_frame_fixture.h).
 *
 * exit() and _exit() from any other thread (a start-up failure, a guard, a stop on a guest
 * thread) come back here through __libnx_exit: only the main thread may return to the loader.
 * libnx's own version switches to the main thread's stack and jumps into the loader on
 * whichever thread called it, which leaves the homebrew menu broken (seen on hardware:
 * black screen, then an error on leaving). The calling thread hands its status to main and
 * stays parked; main then returns as usual. The other guest threads are already waiting
 * for their turn (runtime/guest/guest_threads.h), so none touches guest memory again. */
#define _POSIX_C_SOURCE 200809L
#include <pthread.h>
#include <stdalign.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <switch.h>
#include <malloc.h>
#include "../d3d9/d3d9_host.h"
#include "../d3d9/shader_store.h"
#include "version.h"

/* Mesa rebuilt with its shader cache (tools/switch/build_mesa.sh) keeps compiled shaders through
 * these callbacks; the stock devkitPro Mesa has no such function, and then this weak reference is
 * null and every start compiles as before. (The object defining it is linked either way: the GPU
 * driver calls disk_cache_create from it.) */
extern void disk_cache_switch_set_callbacks(void (*put)(const void *, signed long, const void *, signed long),
                                            signed long (*get)(const void *, signed long, void *, signed long))
    __attribute__((weak));

#define PSYCHONAUTS_SWITCH_ROOT "sdmc:/switch/psychonauts-nx"

/* The program is compiled with -mtp=el0 (runtime/guest/host_thread.h): thread-local variables are
 * found from TPIDR_EL0, one instruction, instead of a call per access to __aarch64_read_tp, which
 * libnx answers from its own thread record. That call ran several times in every translated
 * function: a large share of the game's time, and it made the compiler keep thread-local offsets
 * on the stack, where a finished script coroutine returning into another call's frame found
 * other values (hardware v16, 2026-11-20: a fault after pressing A at the title). Every thread
 * that runs the program's code sets TPIDR_EL0 to libnx's thread pointer before anything else. */
void *__aarch64_read_tp(void);
static void thread_pointer_set(void) {
    void *pointer = __aarch64_read_tp();
    __asm__ volatile("msr tpidr_el0, %0" : : "r"(pointer) : "memory");
}
static void *thread_pointer_read(void) {
    void *pointer;
    __asm__ volatile("mrs %0, tpidr_el0" : "=r"(pointer));
    return pointer;
}
/* The game's code runs on core 1 (hardware v19, 2026-11-20: every thread was on the process's
 * default core, so the game shared one core with OpenAL's mixer, SDL's audio thread and the
 * graphics driver while two cores idled). Guest threads only run in turn with the program
 * thread (runtime/guest/guest_threads.h), so they share its core. */
#define PROGRAM_CORE 1
static void program_core_set(void) {
    const Result rc = svcSetThreadCoreMask(CUR_THREAD_HANDLE, PROGRAM_CORE, 1u << PROGRAM_CORE);
    if (R_FAILED(rc)) fprintf(stderr, "psychonauts: cannot move a thread to core %d (%08X)\n", PROGRAM_CORE, (unsigned)rc);
}
#ifdef PSYNX_PGO_TRAINING
#include <dirent.h>
void __gcov_dump(void);
void __gcov_reset(void);
/* .gcda files under pgo/ (any depth): the training build's own check that its counts reach the card. */
static unsigned pgo_count_in(const char *dir, int depth) {
    unsigned files = 0;
    DIR *d = depth < 16 ? opendir(dir) : NULL;
    if (!d) return 0;
    for (struct dirent *e; (e = readdir(d));) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        const size_t n = strlen(e->d_name);
        if (n > 5 && !strcmp(e->d_name + n - 5, ".gcda")) { files++; continue; }
        char path[768];
        if (snprintf(path, sizeof path, "%s/%s", dir, e->d_name) < (int)sizeof path) files += pgo_count_in(path, depth + 1);
    }
    closedir(d);
    return files;
}
unsigned psychonauts_pgo_files(void) { return pgo_count_in(PSYCHONAUTS_SWITCH_ROOT "/pgo", 0); }
#endif
/* The fourth core (core 3) is the system's unless the launching title's NPDM grants it: a process
 * started from a forwarder whose NPDM allows cores 0-3 sees core mask 0xF, the homebrew menu and a
 * title takeover give 0x7. Host threads that do not run the game's code (sound output, the log
 * writer) go there when it is ours, and to core 2 otherwise. */
int psychonauts_spare_core(void) {
    static int spare = -1;
    if (spare < 0) {
        u64 mask = 0;
        spare = R_SUCCEEDED(svcGetInfo(&mask, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0)) && (mask & 8u) ? 3 : 2;
    }
    return spare;
}
void psychonauts_thread_core(int core) {
    const Result rc = svcSetThreadCoreMask(CUR_THREAD_HANDLE, core, 1u << core);
    if (R_FAILED(rc)) fprintf(stderr, "psychonauts: cannot move a thread to core %d (%08X)\n", core, (unsigned)rc);
}
double psychonauts_thread_cpu_ms(void) {
    /* Ticks this thread ran on all cores: InfoType_ThreadTickCount from firmware 13.0.0, the
       older id before it. */
    u64 ticks = 0;
    if (R_FAILED(svcGetInfo(&ticks, InfoType_ThreadTickCount, CUR_THREAD_HANDLE, UINT64_MAX)) &&
        R_FAILED(svcGetInfo(&ticks, InfoType_ThreadTickCountDeprecated, CUR_THREAD_HANDLE, UINT64_MAX)))
        return -1.0;
    return (double)armTicksToNs(ticks) / 1e6;
}
struct thread_start { void *(*entry)(void *); void *argument; };
static void *thread_start_main(void *packed) {
    const struct thread_start start = *(struct thread_start *)packed;
    free(packed);
    thread_pointer_set();
    program_core_set();
    return start.entry(start.argument);
}

/* The CPU at 1,785 MHz while the game runs, the rate games use in boost mode (the default is
 * 1,020 MHz; the game's code is CPU-bound on the console). The original rate is put back at the
 * end. clkrst from firmware 8.0, pcv before. */
static u32 cpu_rate_before, gpu_rate_before, memory_rate_before;
static int cpu_rate_changed, gpu_rate_changed, memory_rate_changed;
static int clock_rate_set(PcvModuleId id, PcvModule module, u32 hz, u32 *before) {
    int changed = 0;
    if (hosversionAtLeast(8, 0, 0)) {
        ClkrstSession session;
        if (R_FAILED(clkrstInitialize())) return 0;
        if (R_SUCCEEDED(clkrstOpenSession(&session, id, 3))) {
            if (before) clkrstGetClockRate(&session, before);
            changed = R_SUCCEEDED(clkrstSetClockRate(&session, hz));
            clkrstCloseSession(&session);
        }
        clkrstExit();
    } else {
        if (R_FAILED(pcvInitialize())) return 0;
        if (before) pcvGetClockRate(module, before);
        changed = R_SUCCEEDED(pcvSetClockRate(module, hz));
        pcvExit();
    }
    return changed;
}
/* The current rate, 0 when it cannot be read. */
static u32 clock_rate_get(PcvModuleId id, PcvModule module) {
    u32 hz = 0;
    if (hosversionAtLeast(8, 0, 0)) {
        ClkrstSession session;
        if (R_FAILED(clkrstInitialize())) return 0;
        if (R_SUCCEEDED(clkrstOpenSession(&session, id, 3))) {
            if (R_FAILED(clkrstGetClockRate(&session, &hz))) hz = 0;
            clkrstCloseSession(&session);
        }
        clkrstExit();
    } else {
        if (R_FAILED(pcvInitialize())) return 0;
        if (R_FAILED(pcvGetClockRate(module, &hz))) hz = 0;
        pcvExit();
    }
    return hz;
}
/* Raises a rate to hz; a rate already at or above it (a player's overclock, sys-clk) is left as it is. */
static int clock_rate_raise(PcvModuleId id, PcvModule module, u32 hz, u32 *before) {
    const u32 now = clock_rate_get(id, module);
    if (before) *before = now;
    if (now >= hz) return 0;
    return clock_rate_set(id, module, hz, NULL);
}
static void cpu_rate_set(u32 hz, u32 *before) {
    if (clock_rate_set(PcvModuleId_CpuBus, PcvModule_CpuBus, hz, before)) cpu_rate_changed = 1;
}
static void cpu_rate_raise(u32 hz, u32 *before) {
    if (clock_rate_raise(PcvModuleId_CpuBus, PcvModule_CpuBus, hz, before)) cpu_rate_changed = 1;
}
/* The GPU at the highest rate games use: 768 MHz docked, 460.8 MHz handheld (what the homebrew
 * menu leaves may be lower; the swap's share of a gameplay frame, 5-8 ms on v22, may wait for it).
 * Put back at the end like the CPU's. */
static void early(const char *format, ...);
static void gpu_rate_boost(void) {
    const u32 hz = appletGetOperationMode() == AppletOperationMode_Console ? 768000000u : 460800000u;
    if (clock_rate_raise(PcvModuleId_GPU, PcvModule_GPU, hz, &gpu_rate_before)) gpu_rate_changed = 1;
    early("gpu clock %s (was %u Hz)\n", gpu_rate_changed ? (hz == 768000000u ? "set to 768 MHz" : "set to 460.8 MHz") : "unchanged",
          gpu_rate_before);
    /* Memory at 1,600 MHz, the docked rate (handheld games mostly use 1,331): the translated game
     * code is mostly memory accesses. */
    if (clock_rate_raise(PcvModuleId_EMC, PcvModule_EMC, 1600000000u, &memory_rate_before)) memory_rate_changed = 1;
    early("memory clock %s (was %u Hz)\n", memory_rate_changed ? "set to 1600 MHz" : "unchanged", memory_rate_before);
}
/* Docking, undocking, sleep and the Home menu make the system apply its own clock rates, which
 * would leave the game at the default rates (or the GPU at the docked rate in handheld). The
 * rates set at the start are applied again for the current mode on each such event. All are
 * rates Nintendo's own games use: nothing beyond them. Called from appletMainLoop (SDL's event
 * pump). */
static AppletHookCookie clock_hook;
static volatile int clock_hook_on;
static void clocks_apply_again(void) {
    /* Raised only: a higher rate (an overclock the player set) stays. */
    if (clock_rate_raise(PcvModuleId_CpuBus, PcvModule_CpuBus, 1785000000u, NULL)) cpu_rate_changed = 1;
    /* The GPU rate this program set follows the mode exactly (the docked rate is not for handheld). */
    const u32 gpu_hz = appletGetOperationMode() == AppletOperationMode_Console ? 768000000u : 460800000u;
    if (gpu_rate_changed) clock_rate_set(PcvModuleId_GPU, PcvModule_GPU, gpu_hz, NULL);
    else if (clock_rate_raise(PcvModuleId_GPU, PcvModule_GPU, gpu_hz, NULL)) gpu_rate_changed = 1;
    if (clock_rate_raise(PcvModuleId_EMC, PcvModule_EMC, 1600000000u, NULL)) memory_rate_changed = 1;
}
static void clock_hook_event(AppletHookType type, void *unused) {
    (void)unused;
    if (!clock_hook_on) return;
    if (type == AppletHookType_OnOperationMode || type == AppletHookType_OnPerformanceMode ||
        (type == AppletHookType_OnFocusState && appletGetFocusState() == AppletFocusState_InFocus) ||
        type == AppletHookType_OnResume)
        clocks_apply_again();
}
int psychonauts_thread_create(pthread_t *thread, const pthread_attr_t *attribute, void *(*entry)(void *), void *argument) {
    struct thread_start *start = malloc(sizeof *start);
    if (!start) return 12; /* ENOMEM */
    start->entry = entry;
    start->argument = argument;
    const int result = pthread_create(thread, attribute, thread_start_main, start);
    if (result) free(start);
    return result;
}

int main(int argc, char **argv);
int psychonauts_program_main(void);
uint32_t psychonauts_program_release(void);
void psychonauts_profile_start(void);
void psychonauts_profile_end(void);

/* Crash-proof evidence (roadmap step B2). stage.txt gets one line per start-up stage, each
 * written, flushed and synced before the program goes on, so a run that dies at once still
 * shows how far it got. A background thread syncs the two logs every 250 ms, so a crash loses
 * at most that much of them. */
#define PSYCHONAUTS_STAGE_FILE PSYCHONAUTS_SWITCH_ROOT "/stage.txt"
static unsigned stage_number;
static u64 stage_started;

/* early.txt (hardware diagnosis, 2026-11-20: v9 faulted inside malloc before its logs opened):
 * one file opened first thing, written with snprintf into a static buffer and write(), synced
 * each time, so it works while the C heap is broken. */
#include <fcntl.h>
#include <unistd.h>
#include <stdarg.h>
extern char *fake_heap_start, *fake_heap_end;
static int early_fd = -1;
static void early(const char *format, ...) {
    char line[512]; /* on the caller's stack: two threads writing at once garbled a shared one (v14) */
    if (early_fd < 0) return;
    va_list arguments;
    va_start(arguments, format);
    const int n = vsnprintf(line, sizeof line, format, arguments);
    va_end(arguments);
    if (n > 0) { (void)!write(early_fd, line, (size_t)(n < (int)sizeof line ? n : (int)sizeof line - 1)); fsync(early_fd); }
}

static Mutex stage_lock; /* the main thread and the program thread both report stages */
void psychonauts_stage(const char *text) {
    mutexLock(&stage_lock);
    early("stage %u: %s\n", stage_number, text);
    FILE *file = fopen(PSYCHONAUTS_STAGE_FILE, stage_number ? "a" : "w");
    if (!file) { mutexUnlock(&stage_lock); return; }
    const u64 ticks = armGetSystemTick() - stage_started;
    fprintf(file, "%u %s at %llu ms\n", stage_number++, text, (unsigned long long)armTicksToNs(ticks) / 1000000ull);
    fflush(file);
    fsync(fileno(file));
    fclose(file);
    mutexUnlock(&stage_lock);
}

/* The progress line (hardware v14, 2026-11-20: a black screen and a log that ended at the
 * device's creation could not tell slow loading from a hang). Every 5 s until the first frame,
 * then every 60 s: time since start, the game files opened (and the last one), the import
 * answered last, and the graphics host's frames and shader work. */
void psych_d9_host_progress(char *out, size_t size);
uint32_t psychonauts_progress_import(void);
static char progress_names[2][260];
static volatile unsigned progress_files, progress_slot;
void psychonauts_progress_file(const char *name) {
    const unsigned slot = (progress_slot + 1) & 1;
    snprintf(progress_names[slot], sizeof progress_names[slot], "%s", name);
    progress_slot = slot;
    progress_files++;
}
static void progress_line(void) {
    char host[384];
    psych_d9_host_progress(host, sizeof host);
    const u64 ms = armTicksToNs(armGetSystemTick() - stage_started) / 1000000ull;
    /* Memory (0.5.9-fix1): the process's use, and the C heap the game's memory and the GPU's
     * buffers both come from, with what is free inside it, to tell exhaustion from fragmentation. */
    u64 total = 0, used = 0;
    svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
    const struct mallinfo heap = mallinfo();
    fprintf(stderr, "progress at %llu.%llu s: %u game file opens (last %s); last import %08X; %s; "
            "memory %llu of %llu MiB used, C heap %u MiB with %u MiB free in it\n",
            (unsigned long long)(ms / 1000), (unsigned long long)(ms % 1000 / 100), progress_files,
            progress_files ? progress_names[progress_slot] : "none", psychonauts_progress_import(), host,
            (unsigned long long)(used >> 20), (unsigned long long)(total >> 20),
            (unsigned)((size_t)heap.arena >> 20), (unsigned)((size_t)heap.fordblks >> 20));
}

/* Horizon does not share a core between threads of one priority by time slices: a thread runs
 * until it waits. The program thread computes for seconds without waiting, so the log thread
 * has a higher priority (a lower number) than the default 0x2C; it only sleeps and writes. */
static volatile int logs_stop;
static Thread log_sync;
static void log_sync_thread(void *unused) {
    (void)unused;
    thread_pointer_set();
    unsigned ticks = 0;
    while (!logs_stop) {
        svcSleepThread(250000000LL);
        ticks++;
        char host[256];
        psych_d9_host_progress(host, sizeof host);
        const int presented = strncmp(host, "0 frames", 8) != 0;
        if (ticks % (presented ? 240u : 20u) == 0) progress_line();
        fflush(stderr);
        fsync(fileno(stderr));
        fflush(stdout);
        fsync(fileno(stdout));
    }
}

static int program_status = 99;
static Handle main_thread, program_thread_handle;
static Mutex program_lock;
static CondVar program_ended;
static int program_done;

static void window_teardown(void) {
    if (!psych_d9_host_request(PSYCH_D9_OP_WINDOW_ALIVE, 0, 0, NULL)) {
        fprintf(stderr, "psychonauts: window already closed\n");
    } else if (psych_d9_host_request(PSYCH_D9_OP_WINDOW_DESTROY, 0, 0, NULL)) {
        fprintf(stderr, "psychonauts: window teardown done\n");
    } else {
        fprintf(stderr, "psychonauts: window teardown refused: %s\n", psych_d9_host_error());
    }
}

/* The first ending wins: its status is the program's. */
static void program_finish(int status) {
    mutexLock(&program_lock);
    if (!program_done) {
        program_status = status;
        program_done = 1;
    }
    condvarWakeAll(&program_ended);
    mutexUnlock(&program_lock);
}

static void *program_thread(void *unused) {
    (void)unused;
    thread_pointer_set();
    program_core_set();
    program_thread_handle = threadGetCurHandle();
    psychonauts_stage("program thread running");
    const int status = psychonauts_program_main();
    psychonauts_stage("program main returned");
    /* On this thread, which holds the OpenGL context: release the device, the context and the
     * window (EGL's thread state included) before the loader gets the process back. */
    window_teardown();
    program_finish(status);
    return NULL;
}

void __appExit(void);
void NX_NORETURN __nx_exit(Result rc, LoaderReturnFn retaddr);
extern u32 __nx_applet_exit_mode; /* libnx applet.o (see the end of main) */

/* Replaces libnx's weak __libnx_exit, where newlib's exit() and _exit() end (see the top). */
void NX_NORETURN __libnx_exit(int rc) {
    if (main_thread && threadGetCurHandle() != main_thread) {
        fprintf(stderr, "psychonauts: exit %d on a program thread; returning to the loader through main\n", rc);
        fflush(stderr);
        psychonauts_stage("exit() on a program thread (see psychonauts.log)");
        if (threadGetCurHandle() == program_thread_handle) window_teardown();
        program_finish(rc);
        for (;;) svcSleepThread(1000000000000000000LL);
    }
    /* libnx's own version. */
    __appExit();
    __nx_exit(0, envGetExitFuncPtr());
}

static void release_at_exit(void) {
    psynx_shader_store_sync();
    const uint32_t rc = psychonauts_program_release();
    if (rc) fprintf(stderr, "psychonauts: releasing guest memory failed: %08X\n", rc);
    fflush(stderr);
}

alignas(16) u8 __nx_exception_stack[0x10000];
u64 __nx_exception_stack_size = sizeof(__nx_exception_stack);

void __libnx_exception_handler(ThreadExceptionDump *ctx) {
    early("CPU exception %u: pc main+%llX lr main+%llX far %016llX (heap %p-%p, far %s the heap) sp %016llX\n",
          ctx->error_desc, (unsigned long long)(ctx->pc.x - (u64)(uintptr_t)main),
          (unsigned long long)(ctx->lr.x - (u64)(uintptr_t)main), (unsigned long long)ctx->far.x,
          (void *)fake_heap_start, (void *)fake_heap_end,
          ctx->far.x >= (u64)(uintptr_t)fake_heap_start && ctx->far.x < (u64)(uintptr_t)fake_heap_end ? "inside" : "outside",
          (unsigned long long)ctx->sp.x);
    for (unsigned i = 0; i < 29; i++) early("  x%u %016llX\n", i, (unsigned long long)ctx->cpu_gprs[i].x);
    early("  fp %016llX lr main+%llX; tpidr_el0 %p, libnx thread pointer %p\n", (unsigned long long)ctx->fp.x,
          (unsigned long long)(ctx->lr.x - (u64)(uintptr_t)main), thread_pointer_read(), __aarch64_read_tp());
    /* The callers, by the frame-pointer chain; each frame record is checked readable first. */
    u64 frame = ctx->fp.x;
    for (unsigned depth = 0; depth < 24 && frame && !(frame & 15); depth++) {
        MemoryInfo info;
        u32 page;
        if (R_FAILED(svcQueryMemory(&info, &page, frame)) || !(info.perm & Perm_R) || frame + 16 > info.addr + info.size) break;
        const u64 next = ((const u64 *)(uintptr_t)frame)[0], ret = ((const u64 *)(uintptr_t)frame)[1];
        early("  caller %u: main+%llX\n", depth, (unsigned long long)(ret - (u64)(uintptr_t)main));
        if (next <= frame) break;
        frame = next;
    }
    /* No stdio here: the fault may be inside malloc (v9, v10), and a second fault in this handler
     * repeated without end. early.txt (written with write()) already has the details. */
    early("stage %u: CPU exception; exiting the process\n", stage_number);
    /* The guest's mappings go with the process. */
    svcExitProcess();
}

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;
    thread_pointer_set();
    main_thread = threadGetCurHandle();
    early_fd = open(PSYCHONAUTS_SWITCH_ROOT "/early.txt", O_WRONLY | O_CREAT | O_TRUNC, 0666);
    {
        u64 total = 0, used = 0, heap_base = 0, heap_size = 0;
        svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
        svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
        svcGetInfo(&heap_base, InfoType_HeapRegionAddress, CUR_PROCESS_HANDLE, 0);
        svcGetInfo(&heap_size, InfoType_HeapRegionSize, CUR_PROCESS_HANDLE, 0);
        early("early.txt: applet type %d; memory total %llu MiB, used %llu MiB\n", (int)appletGetAppletType(),
              (unsigned long long)(total >> 20), (unsigned long long)(used >> 20));
        early("newlib heap %p-%p (%llu MiB); heap region %llX + %llu MiB; main at %p\n", (void *)fake_heap_start, (void *)fake_heap_end,
              (unsigned long long)((fake_heap_end - fake_heap_start) >> 20), (unsigned long long)heap_base,
              (unsigned long long)(heap_size >> 20), (void *)main);
        struct mallinfo info = mallinfo();
        early("mallinfo: arena %d, in use %d, free %d\n", info.arena, info.uordblks, info.fordblks);
        void *probe = malloc(4096);
        early("malloc(4096) = %p\n", probe);
        free(probe);
    }
    stage_started = armGetSystemTick();
    psychonauts_stage("main entered");
    cpu_rate_raise(1785000000u, &cpu_rate_before);
    early("cpu clock %s (was %u Hz)\n", cpu_rate_changed ? "set to 1785 MHz" : "unchanged", cpu_rate_before);
    gpu_rate_boost();
    appletHook(&clock_hook, clock_hook_event, NULL);
    clock_hook_on = 1;
    mutexInit(&program_lock);
    condvarInit(&program_ended);
    early("freopen stderr\n");
    if (!freopen(PSYCHONAUTS_SWITCH_ROOT "/psychonauts.log", "w", stderr)) return 90;
    early("setvbuf stderr\n");
    setvbuf(stderr, NULL, _IOLBF, 0);
    early("freopen stdout\n");
    if (!freopen(PSYCHONAUTS_SWITCH_ROOT "/psychonauts-stdout.log", "w", stdout)) return 90;
    early("stdout open\n");
    psychonauts_stage("logs open");
    if (R_SUCCEEDED(threadCreate(&log_sync, log_sync_thread, NULL, NULL, 0x10000, 0x2B,
                                 psychonauts_spare_core() == 3 ? 3 : -2))) threadStart(&log_sync);
    else fprintf(stderr, "psychonauts: no log thread; the log is written at the end only\n");
    fprintf(stderr, "Psychonauts-NX %s game program (Horizon); game folder %s\n", PSYNX_VERSION, PSYCHONAUTS_SWITCH_ROOT);
    {
        /* The NRO header sits at the start of the loaded text, after NroStart (libnx nro.h);
           elf2nro fills its build_id from the ELF note, the same id as the build's build.json. */
        extern char __code_start[];
        const NroHeader *nro = (const NroHeader *)(__code_start + sizeof(NroStart));
        if (nro->magic == 0x304F524Eu) { /* "NRO0" */
            fprintf(stderr, "build id ");
            for (int i = 0; i < 20; i++) fprintf(stderr, "%02x", nro->build_id[i]);
            fprintf(stderr, "\n");
        } else fprintf(stderr, "build id unknown (no NRO header at the code start)\n");
    }
    u64 total = 0;
    if (R_SUCCEEDED(svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0)))
        fprintf(stderr, "process memory %llu MiB%s\n", (unsigned long long)(total >> 20),
                appletGetAppletType() == AppletType_Application ? "" : " (applet mode: start from a title for full memory)");
#ifdef PSYNX_ABI_CHECK_STACK_ONLY
    fprintf(stderr, "build: fast (per-call check of the stack pointer only)\n");
#else
    fprintf(stderr, "build: checked (full per-call ABI check)\n");
#endif
    fprintf(stderr, "cpu clock %s (was %u Hz); the game's code runs on core %d\n",
            cpu_rate_changed ? "1785 MHz" : "unchanged", cpu_rate_before, PROGRAM_CORE);
    {
        u64 mask = 0;
        svcGetInfo(&mask, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0);
        fprintf(stderr, "cores: mask 0x%llX; sound output and the log writer on core %d%s\n", (unsigned long long)mask,
                psychonauts_spare_core(), psychonauts_spare_core() == 3 ? " (four cores)" : "");
    }
    /* The loader (game_loader.h) and the game's file calls read the same folder. */
    setenv("PSYCHONAUTS_GAME_DIR", PSYCHONAUTS_SWITCH_ROOT, 0);
    setenv("PSYCHONAUTS_GAME_ROOT", PSYCHONAUTS_SWITCH_ROOT, 0);
    /* A build with the game's sound engine (tools/switch/build_game.py --sound) relocates the game
     * folder's own isactwin.dll and AudioDrv.dll at start (sound_dll_fixture.h): the program
     * carries no copy of them, so a released NRO needs nothing but the player's game folder. */
    /* Both a GPU readback and an SD write are synchronous. Keep captures out of regular play
     * and let the console profile run separately so it can time a session without readbacks. */
    const int capture_frames = access(PSYCHONAUTS_SWITCH_ROOT "/capture-frames", F_OK) == 0;
    const int profile_performance = access(PSYCHONAUTS_SWITCH_ROOT "/profile-performance", F_OK) == 0;
    if (capture_frames) {
        mkdir(PSYCHONAUTS_SWITCH_ROOT "/frames", 0777);
        setenv("PSYNX_FRAME_DIR", PSYCHONAUTS_SWITCH_ROOT "/frames", 0);
        setenv("PSYNX_FRAME_LIMIT", "4", 0);
        setenv("PSYNX_FRAME_EVERY", "1800", 0);
    }
    setenv("PSYNX_PRESENT_LOG", "60", 0);
    if (profile_performance) setenv("PSYNX_DRAW_PROFILE", "1", 0);
    fprintf(stderr, "diagnostics: performance profile %s, frame capture %s\n",
            profile_performance ? "on" : "off", capture_frames ? "on" : "off");
#ifdef PSYNX_PGO_TRAINING
    /* tools/switch/build_game.py --pgo-train: the counts go to pgo/ next to the NRO, one file per
     * object under the build machine's folder names (libgcov makes the folders). Written once here,
     * before the game starts, so the log says at once whether the SD card takes them. */
    {
        mkdir(PSYCHONAUTS_SWITCH_ROOT "/pgo", 0777);
        fprintf(stderr, "training build: slower on purpose; counts go to " PSYCHONAUTS_SWITCH_ROOT "/pgo\n");
        struct timespec began, ended;
        clock_gettime(CLOCK_MONOTONIC, &began);
        __gcov_dump();
        __gcov_reset();
        clock_gettime(CLOCK_MONOTONIC, &ended);
        const unsigned files = psychonauts_pgo_files();
        fprintf(stderr, "pgo: test write made %u count files in %.1f s%s\n", files,
                (double)(ended.tv_sec - began.tv_sec) + (double)(ended.tv_nsec - began.tv_nsec) / 1e9,
                files ? "" : " -- THE COUNTS CANNOT BE WRITTEN; this session will not help");
    }
#endif
#ifdef PSYNX_PROFILE_MARKERS
    const int profile_functions = profile_performance;
    fprintf(stderr, "profile build: function markers built in\n");
#else
    /* The release build stores no function markers (they cost instructions after every call), so
     * the sampler would have nothing to count: profile.txt needs tools/switch/build_game.py
     * --profile-markers. The draw breakdown (PSYNX_DRAW_PROFILE) still works. */
    const int profile_functions = 0;
    if (profile_performance) fprintf(stderr, "performance profile: draw breakdown only; profile.txt needs a profile build\n");
#endif
    /* Interactive play: game time follows the console's clock (guest_timing_fixture.h). */
    setenv("PSYNX_REAL_CLOCK", "1", 0);
    setenv("PSYNX_STARTUP_SCREEN", "1", 0);
    /* OpenGL runs on a thread of its own (d3d9_host.c, PSYNX_RENDER_THREAD), the default since v38
     * (owner, 2026-11-21: a refused draw may stop the run at the next host call that waits). An
     * (empty) file named no-render-thread next to the NRO keeps everything on the game's thread. */
    /* Steady pacing (d3d9_platform_sdl.c) only with an (empty) file named fps-steady next to the NRO:
     * on by default in v66, it felt less responsive to the owner, the menus most (2026-11-29). */
    if (access(PSYCHONAUTS_SWITCH_ROOT "/fps-steady", F_OK) == 0) setenv("PSYNX_PACING", "steady", 0);
    fprintf(stderr, "pacing: %s\n", getenv("PSYNX_PACING") ? "steady (fps-steady file present)" : "free");
    /* The shader cache (runtime/d3d9/shader_store.c): shaders compiled once are kept in
     * shadercache/ next to the NRO and read back at every later start, before the GPU driver
     * starts (it asks for the cache when EGL is set up). Nothing in that folder is ever deleted.
     * An (empty) file named no-shader-cache next to the NRO turns it off. */
    if (access(PSYCHONAUTS_SWITCH_ROOT "/no-shader-cache", F_OK) == 0) {
        fprintf(stderr, "shader cache: off (no-shader-cache file present)\n");
    } else if (!disk_cache_switch_set_callbacks) {
        fprintf(stderr, "shader cache: not in this build's Mesa; shaders are compiled at each start\n");
    } else {
        mkdir(PSYCHONAUTS_SWITCH_ROOT "/shadercache", 0777);
        struct timespec began, ended;
        clock_gettime(CLOCK_MONOTONIC, &began);
        if (psynx_shader_store_open(PSYCHONAUTS_SWITCH_ROOT "/shadercache/mesa-shaders-1.bin")) {
            disk_cache_switch_set_callbacks(psynx_shader_store_put, psynx_shader_store_get);
            setenv("PSYNX_SHADER_CACHE_DIR", PSYCHONAUTS_SWITCH_ROOT "/shadercache", 0);
        }
        clock_gettime(CLOCK_MONOTONIC, &ended);
        fprintf(stderr, "shader cache: read in %.0f ms\n",
                (double)(ended.tv_sec - began.tv_sec) * 1e3 + (double)(ended.tv_nsec - began.tv_nsec) / 1e6);
    }
    const int render_thread = access(PSYCHONAUTS_SWITCH_ROOT "/no-render-thread", F_OK) != 0;
    if (render_thread) setenv("PSYNX_RENDER_THREAD", "1", 0);
    fprintf(stderr, "render thread: %s\n", render_thread ? "on" : "off (no-render-thread file present)");
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    fprintf(stderr, "start at %lld.%03ld s\n", (long long)now.tv_sec, now.tv_nsec / 1000000);
    atexit(release_at_exit);

    if (profile_functions) psychonauts_profile_start(); /* profile_sampler.c: profile.txt next to the NRO */
    pthread_attr_t attribute;
    pthread_t thread;
    pthread_attr_init(&attribute);
    pthread_attr_setstacksize(&attribute, 64u << 20);
    if (pthread_create(&thread, &attribute, program_thread, NULL)) {
        fprintf(stderr, "psychonauts: cannot start the program thread\n");
        return 90;
    }
    pthread_attr_destroy(&attribute);
    psychonauts_stage("program thread started");
    /* Not pthread_join: a program thread that called exit() stays parked (__libnx_exit). */
    mutexLock(&program_lock);
    while (!program_done) condvarWait(&program_ended, &program_lock);
    mutexUnlock(&program_lock);
    pthread_detach(thread);
    fprintf(stderr, "psychonauts: program returned %d\n", program_status);
    if (profile_functions) psychonauts_profile_end();
    /* The whole process ends here instead of returning to the homebrew loader. Threads the run
     * leaves behind (guest threads waiting for their turn, the log thread) keep their stacks
     * mapped from the heap until they are closed (libnx threadCreate: svcMapMemory), and the
     * next program the loader starts in this process reuses that heap: launching again faulted
     * inside malloc (hardware v12b, v13). Ending the process frees everything; the console
     * shows the Home menu, from where the title starts the homebrew menu again. */
    psychonauts_stage(program_status ? "ending the process (error status)" : "ending the process");
    logs_stop = 1;
    release_at_exit();
    clock_hook_on = 0;
    appletUnhook(&clock_hook);
    if (cpu_rate_changed && cpu_rate_before) cpu_rate_set(cpu_rate_before, NULL);
    if (gpu_rate_changed && gpu_rate_before) clock_rate_set(PcvModuleId_GPU, PcvModule_GPU, gpu_rate_before, NULL);
    if (memory_rate_changed && memory_rate_before) clock_rate_set(PcvModuleId_EMC, PcvModule_EMC, memory_rate_before, NULL);
    fflush(stderr);
    fsync(fileno(stderr));
    fflush(stdout);
    fsync(fileno(stdout));
    early("ending the process with status %d\n", program_status);
    /* Tell the system the application is closing itself. A process that just ends reads as a
     * crash: "The software was closed because an error occurred" after Exit to Desktop (owner,
     * hardware v53 and v54). In libnx (applet.o) an NRO does this only with
     * __nx_applet_exit_mode 1, in two steps: appletExit (from __appExit) makes _appletExitProcess
     * the process's exit function (envSetExitFuncPtr), and __nx_exit then jumps to it; it sends
     * ISelfController Exit and waits for the system to end the process. v54 ended the process
     * itself after __appExit, so the second step never ran. This never returns to the homebrew
     * loader (whose relaunch in the same process faulted, v12b/v13). */
    __nx_applet_exit_mode = 1;
    __appExit();
    __nx_exit(0, envGetExitFuncPtr());
}
