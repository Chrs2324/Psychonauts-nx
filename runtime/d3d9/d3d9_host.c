/* The in-process graphics host. See d3d9_host.h.
 *
 * One window, one device. The device owns the OpenGL context, the 640x480-style
 * back buffer (colour texture plus depth/stencil renderbuffer on a framebuffer
 * object), the resource core (d3d9_resources.c), occlusion queries and shader
 * stages, and the draws, state, clear and present the game issues.
 */
#define _POSIX_C_SOURCE 200809L /* clock_gettime */
#include "d3d9_host.h"
#include "d3d9_platform.h"
#include "d3d9_resources.h"
#include "d3d9_ffp.h"
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "../guest/host_thread.h"
#include "shader_store.h"
#ifndef PSYCH_D3D9_NO_GPU
#include "d3d9_shader_glsl.h"
#endif

#define GL_TEXTURE_2D 0x0DE1u
#define GL_RGBA8 0x8058u
#define GL_BGRA 0x80E1u
#define GL_UNSIGNED_BYTE 0x1401u
#define GL_RENDERBUFFER 0x8D41u
#define GL_DEPTH24_STENCIL8 0x88F0u
#define GL_FRAMEBUFFER 0x8D40u
#define GL_COLOR_ATTACHMENT0 0x8CE0u
#define GL_DEPTH_STENCIL_ATTACHMENT 0x821Au
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5u
#define GL_SAMPLES_PASSED 0x8914u
#define GL_QUERY_COUNTER_BITS 0x8864u
#define GL_QUERY_RESULT 0x8866u
#define GL_QUERY_RESULT_AVAILABLE 0x8867u
#define GL_FRAGMENT_SHADER 0x8B30u
#define GL_VERTEX_SHADER 0x8B31u
#define GL_COMPILE_STATUS 0x8B81u

#define GL_SCISSOR_TEST 0x0C11u
#define GL_COLOR_BUFFER_BIT 0x4000u
#define GL_DEPTH_BUFFER_BIT 0x0100u
#define GL_STENCIL_BUFFER_BIT 0x0400u

#define GL_READ_FRAMEBUFFER 0x8CA8u
#define GL_DRAW_FRAMEBUFFER 0x8CA9u
#define GL_LINEAR 0x2601u
#define GL_RGB 0x1907u
#define GL_PACK_ALIGNMENT 0x0D05u

#define QUERY_LIMIT 4096u
#define STAGE_LIMIT 4096u
#define GLSL_BYTES (1024u * 1024u)

typedef struct {
    uint32_t (*glGetError)(void);
    void (*glGenTextures)(int32_t, uint32_t *);
    void (*glDeleteTextures)(int32_t, const uint32_t *);
    void (*glBindTexture)(uint32_t, uint32_t);
    void (*glTexImage2D)(uint32_t, int32_t, int32_t, int32_t, int32_t, int32_t, uint32_t, uint32_t, const void *);
    void (*glGenRenderbuffers)(int32_t, uint32_t *);
    void (*glDeleteRenderbuffers)(int32_t, const uint32_t *);
    void (*glBindRenderbuffer)(uint32_t, uint32_t);
    void (*glRenderbufferStorage)(uint32_t, uint32_t, int32_t, int32_t);
    void (*glGenFramebuffers)(int32_t, uint32_t *);
    void (*glDeleteFramebuffers)(int32_t, const uint32_t *);
    void (*glBindFramebuffer)(uint32_t, uint32_t);
    void (*glFramebufferTexture2D)(uint32_t, uint32_t, uint32_t, uint32_t, int32_t);
    void (*glFramebufferRenderbuffer)(uint32_t, uint32_t, uint32_t, uint32_t);
    uint32_t (*glCheckFramebufferStatus)(uint32_t);
    void (*glGetQueryiv)(uint32_t, uint32_t, int32_t *);
    void (*glGenQueries)(int32_t, uint32_t *);
    void (*glDeleteQueries)(int32_t, const uint32_t *);
    void (*glBeginQuery)(uint32_t, uint32_t);
    void (*glEndQuery)(uint32_t);
    void (*glGetQueryObjectuiv)(uint32_t, uint32_t, uint32_t *);
    void (*glFlush)(void);
    uint32_t (*glCreateShader)(uint32_t);
    void (*glShaderSource)(uint32_t, int32_t, const char *const *, const int32_t *);
    void (*glCompileShader)(uint32_t);
    void (*glGetShaderiv)(uint32_t, uint32_t, int32_t *);
    void (*glGetShaderInfoLog)(uint32_t, int32_t, int32_t *, char *);
    void (*glDeleteShader)(uint32_t);
    void (*glEnable)(uint32_t);
    void (*glDisable)(uint32_t);
    void (*glScissor)(int32_t, int32_t, int32_t, int32_t);
    void (*glColorMask)(uint8_t, uint8_t, uint8_t, uint8_t);
    void (*glDepthMask)(uint8_t);
    void (*glStencilMask)(uint32_t);
    void (*glStencilFunc)(uint32_t, int32_t, uint32_t);
    void (*glStencilOp)(uint32_t, uint32_t, uint32_t);
    void (*glClearColor)(float, float, float, float);
    void (*glClearDepthf)(float);
    void (*glClearStencil)(int32_t);
    void (*glClear)(uint32_t);
    void (*glBlitFramebuffer)(int32_t, int32_t, int32_t, int32_t, int32_t, int32_t, int32_t, int32_t, uint32_t, uint32_t);
    void (*glReadPixels)(int32_t, int32_t, int32_t, int32_t, uint32_t, uint32_t, void *);
    void (*glPixelStorei)(uint32_t, int32_t);
    /* drawing */
    void (*glGetIntegerv)(uint32_t, int32_t *);
    const unsigned char *(*glGetStringi)(uint32_t, uint32_t);
    uint32_t (*glCreateProgram)(void);
    void (*glAttachShader)(uint32_t, uint32_t);
    void (*glLinkProgram)(uint32_t);
    void (*glGetProgramiv)(uint32_t, uint32_t, int32_t *);
    void (*glGetProgramInfoLog)(uint32_t, int32_t, int32_t *, char *);
    void (*glUseProgram)(uint32_t);
    void (*glDeleteProgram)(uint32_t);
    void (*glGenVertexArrays)(int32_t, uint32_t *);
    void (*glBindVertexArray)(uint32_t);
    void (*glDeleteVertexArrays)(int32_t, const uint32_t *);
    void (*glBindBuffer)(uint32_t, uint32_t);
    void (*glGenBuffers)(int32_t, uint32_t *);
    void (*glDeleteBuffers)(int32_t, const uint32_t *);
    void (*glBufferData)(uint32_t, intptr_t, const void *, uint32_t);
    void (*glBindBufferBase)(uint32_t, uint32_t, uint32_t);
    void (*glBindBufferRange)(uint32_t, uint32_t, uint32_t, intptr_t, intptr_t);
    void *(*glMapBufferRange)(uint32_t, intptr_t, intptr_t, uint32_t);
    uint8_t (*glUnmapBuffer)(uint32_t);
    void (*glVertexAttribPointer)(uint32_t, int32_t, uint32_t, uint8_t, int32_t, const void *);
    void (*glEnableVertexAttribArray)(uint32_t);
    void (*glDisableVertexAttribArray)(uint32_t);
    void (*glActiveTexture)(uint32_t);
    void (*glGenSamplers)(int32_t, uint32_t *);
    void (*glDeleteSamplers)(int32_t, const uint32_t *);
    void (*glBindSampler)(uint32_t, uint32_t);
    void (*glSamplerParameteri)(uint32_t, uint32_t, int32_t);
    void (*glSamplerParameterf)(uint32_t, uint32_t, float);
    void (*glViewport)(int32_t, int32_t, int32_t, int32_t);
    void (*glDepthRangef)(float, float);
    void (*glDepthFunc)(uint32_t);
    void (*glCullFace)(uint32_t);
    void (*glFrontFace)(uint32_t);
    void (*glBlendFunc)(uint32_t, uint32_t);
    void (*glBlendEquation)(uint32_t);
    void (*glDrawArrays)(uint32_t, int32_t, int32_t);
    void (*glDrawElementsBaseVertex)(uint32_t, int32_t, uint32_t, const void *, int32_t);
    void (*glPolygonOffset)(float, float);
    void (*glClipControl)(uint32_t, uint32_t); /* OpenGL 4.5 or ARB_clip_control; checked before use */
    /* Sync objects (OpenGL 3.2) for the uniform ring; optional: without them the ring is
     * re-specified at each wrap, as before 0.5.9-fix1. */
    void *(*glFenceSync)(uint32_t, uint32_t);
    uint32_t (*glClientWaitSync)(void *, uint32_t, uint64_t);
    void (*glDeleteSync)(void *);
} HostGl;

typedef struct {
    uint32_t handle; /* 0 when the row is free */
    uint32_t name;   /* OpenGL query name; 0 without a GPU */
    enum { QUERY_FRESH, QUERY_EMPTY, QUERY_SUBMITTED } state;
} HostQuery;
static HostQuery *active_query;

typedef struct {
    uint32_t handle; /* 0 when the row is free */
    uint32_t name;   /* OpenGL shader name; 0 without a GPU */
    int pixel;
    int ffp; /* a fixed-function stage (d3d9_ffp.c): its constants come from the draw's state */
    /* Read from the bytecode by read_stage; inputs_known is 0 when it could not be read. */
    int inputs_known;
    uint32_t inputs;   /* vertex shaders: bit per input register v0..v15 */
    uint32_t samplers; /* pixel shaders: bit per sampler read */
    uint8_t usage[16], usage_index[16];
    int ps11;                /* ps_1_1: sampler types come from the bound textures */
    uint32_t declared_cubes; /* ps_2_x: samplers declared as cube maps */
#ifndef PSYCH_D3D9_NO_GPU
    uint64_t bytecode_hash;
    ShaderInfo *info; /* constants and flow-control values the stage defines itself */
    char *source;     /* GLSL not compiled yet (stage_shader); NULL once compiled */
    unsigned char *bytecode; /* ps_1_1: kept to compile cube variants */
    size_t size;
    struct {
        uint32_t mask, name; /* cube mask and OpenGL shader of a ps_1_1 variant; name 0 for a free entry */
    } variant[8];
    unsigned variant_next;   /* the entry replaced next when all eight are in use */
#endif
} HostStage;

/* One linked vertex and pixel stage pair. */
typedef struct {
    uint32_t vertex, pixel; /* stage handles; 0 when the row is free */
    uint32_t cubes;         /* the pixel stage's cube mask (ps_1_1 variants) */
    uint32_t name;          /* OpenGL program; 0 without a GPU */
} HostProgram;

static pthread_mutex_t host_lock = PTHREAD_MUTEX_INITIALIZER;
static const char *host_error = "";
static char host_error_text[1200];
static uint32_t host_window;
static int host_device;

/* Time spent creating shader stages and linking programs, reported with PSYNX_PRESENT_LOG
 * (roadmap M4 step 2: is compiling the game's shaders at start-up too slow on the console?). */
static double shader_milliseconds, link_milliseconds;
static uint32_t shaders_created, shaders_compiled, programs_linked;

static double host_milliseconds(void) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (double)now.tv_sec * 1000.0 + (double)now.tv_nsec / 1e6;
}

/* PSYNX_DRAW_PROFILE=1: where the host's time goes (milliseconds since the start, printed
 * with PSYNX_PRESENT_LOG): draw sections, resource uploads and the present's swap. */
enum { PROFILE_UNIFORMS, PROFILE_INPUTS, PROFILE_TEXTURES, PROFILE_STATE, PROFILE_DRAW, PROFILE_UPLOAD,
       PROFILE_SWAP, PROFILE_COUNT };
static double profile_ms[PROFILE_COUNT];
static uint32_t profile_draws;
static uint64_t profile_uniform_writes, profile_uniform_reuses;
static int profile_on = -1;
/* Always on with PSYNX_PRESENT_LOG (the Switch log): where each frame's time went, in
 * microseconds since the last log line. Waits are the game's thread blocked on the render
 * thread (queue full, the previous present not finished, or a call that needs a reply);
 * the render thread is busy whenever it is not idle waiting for commands; swap is the part
 * of that in the window's swap. */
static uint64_t split_wait_us, split_render_idle_us, split_swap_us;
/* The game thread's CPU time (microseconds since its start) at its latest present, stored by
 * psych_d9_host_present on that thread; the log line runs on the render thread when it is on.
 * UINT64_MAX: the kernel cannot say. */
static uint64_t split_game_cpu_us = UINT64_MAX;
/* The same waits since the game thread's last present, for the stutter line (present_stutter). */
static uint64_t frame_wait_us;
static void split_add(uint64_t *counter, double milliseconds) {
    if (milliseconds > 0.0) __atomic_fetch_add(counter, (uint64_t)(milliseconds * 1000.0), __ATOMIC_RELAXED);
}
static double split_take(uint64_t *counter) {
    return (double)__atomic_exchange_n(counter, 0, __ATOMIC_RELAXED) / 1000.0;
}
/* Host calls since the start, by kind (also printed with PSYNX_DRAW_PROFILE): requests by op,
 * transfers, occlusion data reads, clears and stretches. */
static uint32_t calls_request[64], calls_transfer, calls_query_data, calls_clear, calls_stretch;

static double profile_mark(unsigned section, double since) {
    if (profile_on < 0) profile_on = getenv("PSYNX_DRAW_PROFILE") && *getenv("PSYNX_DRAW_PROFILE") == '1';
    if (!profile_on) return 0.0;
    const double now = host_milliseconds();
    if (section < PROFILE_COUNT) profile_ms[section] += now - since;
    return now;
}

/* The render queue reports asynchronous GL errors at the next checked
 * command. Diagnosing a single failing draw can opt into immediate checks. */
static int check_gl_each_draw(void) {
    static int enabled = -1;
    if (enabled < 0) {
        const char *value = getenv("PSYNX_GL_CHECK_DRAWS");
        enabled = value && *value == '1';
    }
    return enabled;
}

static int render_on(void);
static HostGl gl;
static uint32_t target_texture;
static uint32_t target_depth;
static uint32_t target_framebuffer;
static uint32_t back_width, back_height;
static uint32_t presented_frames;
/* Presents the game has made, counted on its own thread: scripted input, the autopilot and the
 * recorder go by it. Without the render thread it equals presented_frames. */
static uint32_t issued_frames;
/* Render-to-texture framebuffers, one per pair of targets drawn to: binding one is cheap, while
 * re-attaching textures to a single framebuffer made the driver check it again at every target
 * change (about 74 a frame in the camp). Texture storage is fixed when a resource is created, so a
 * pair stays complete until either target is released; its row goes then. */
#define TARGET_FRAMEBUFFERS 32u
static struct {
    uint32_t color, depth, name;
} target_framebuffers[TARGET_FRAMEBUFFERS];
static unsigned target_framebuffer_next;
static uint32_t current_color;      /* render-target texture handle, 0 = back buffer */
static uint32_t current_depth = PSYCH_D9_DEVICE_DEPTH; /* depth-stencil handle, 0 = none */
static PsychD9Resources *resources;
static HostQuery queries[QUERY_LIMIT];
static uint32_t next_query = 1;
static HostStage stages[STAGE_LIMIT];
static uint32_t next_stage = 1;
#ifndef PROGRAM_LIMIT /* tests build with a small table to reach the eviction path */
#define PROGRAM_LIMIT 1024u
#endif
static HostProgram programs[PROGRAM_LIMIT];
static uint32_t draw_vertex_array;   /* OpenGL objects drawing uses; made at the first draw */
static uint32_t draw_program, draw_input_mask, draw_index_buffer;
static int draw_fixed_state_valid;
static struct {
    uint32_t handle, offset, stride, type;
} draw_inputs[16];
typedef struct {
    uint32_t wrap_s, wrap_t, wrap_r, min, mag, mip_bias;
} DrawSamplerState;
/* Uniform blocks at bindings 0..5 of the translated shaders come from one ring buffer: each
 * draw writes its blocks into unused ranges without waiting for the GPU and binds them with
 * glBindBufferRange. Re-specifying a buffer per block (four per draw) made the driver
 * synchronise on every draw: about 10 presents per second after the logo movie on the desktop.
 *
 * The ring's storage is made once and kept. It is split into segments: leaving a segment puts
 * a fence after the last draw that read it, and entering a segment waits for the fence put
 * there the time before, so no range is rewritten while the GPU may still read it. Up to
 * 0.5.9-test3 the whole ring was orphaned (glBufferData) at every wrap: the Switch's driver
 * (libdrm_nouveau nouveau_bo_new) then took a fresh 4 MiB from the C heap with memalign, which
 * the game's own memory also comes from (guest_memory.h), and zeroed it, every time; after
 * minutes of play one allocation failed and "draw: uniform buffer mapping failed" stopped the
 * game (issue #4, rowing across the docks after 9 minutes). Orphaning is now only the fallback
 * when fences are missing or fail. */
#ifndef UNIFORM_SEGMENT_BYTES /* tests build with small segments to wrap often */
#define UNIFORM_SEGMENT_BYTES (2u << 20)
#endif
#define UNIFORM_SEGMENTS 8u
#define UNIFORM_RING_BYTES (UNIFORM_SEGMENTS * UNIFORM_SEGMENT_BYTES)
_Static_assert(UNIFORM_SEGMENT_BYTES % 4096u == 0, "segments start aligned for any uniform offset alignment");
static uint32_t uniform_ring;
static size_t uniform_ring_used, uniform_ring_alignment;
static unsigned uniform_segment;                 /* the segment uniform_ring_used is in */
static void *uniform_fences[UNIFORM_SEGMENTS];   /* after the last draw that read each segment */
static uint32_t uniform_unfenced;                /* segments left without a fence (glFenceSync failed) */
static int uniform_cache_valid;
#ifndef PSYCH_D3D9_NO_GPU
/* For the log: waits for the GPU at a segment, storage re-specified, draws skipped. */
static unsigned uniform_waits, uniform_respecified, uniform_skipped;
#endif
static uint32_t draw_samplers[PSYCH_D9_DRAW_SAMPLERS];
static DrawSamplerState draw_sampler_state[PSYCH_D9_DRAW_SAMPLERS];
static int clip_control_checked, clip_control_supported;
static uint32_t blit_framebuffers[2]; /* read and draw framebuffers of StretchRect */

static uint32_t refuse(const char *why) {
    host_error = why;
    if (getenv("PSYCHONAUTS_D3D9_LOG")) fprintf(stderr, "d3d9 host refused: %s\n", why);
    return 0;
}

const char *psych_d9_host_error(void) {
    return host_error;
}

/* ---- OpenGL entry points ---------------------------------------------------------- */

static void *resolve(void *unused, const char *name) {
    (void)unused;
    return psych_d9_context_proc(name);
}

static int context_is_ours(void *unused) {
    (void)unused;
    return host_device && psych_d9_context_acquire();
}

static int load_gl(void) {
    int complete = 1;
#define LOAD(name)                                             \
    do {                                                       \
        void *address = psych_d9_context_proc(#name);          \
        _Static_assert(sizeof address == sizeof gl.name, "function pointer size"); \
        memcpy(&gl.name, &address, sizeof address);            \
        if (!address) complete = 0;                            \
    } while (0)
    LOAD(glGetError);
    LOAD(glGenTextures);
    LOAD(glDeleteTextures);
    LOAD(glBindTexture);
    LOAD(glTexImage2D);
    LOAD(glGenRenderbuffers);
    LOAD(glDeleteRenderbuffers);
    LOAD(glBindRenderbuffer);
    LOAD(glRenderbufferStorage);
    LOAD(glGenFramebuffers);
    LOAD(glDeleteFramebuffers);
    LOAD(glBindFramebuffer);
    LOAD(glFramebufferTexture2D);
    LOAD(glFramebufferRenderbuffer);
    LOAD(glCheckFramebufferStatus);
    LOAD(glGetQueryiv);
    LOAD(glGenQueries);
    LOAD(glDeleteQueries);
    LOAD(glBeginQuery);
    LOAD(glEndQuery);
    LOAD(glGetQueryObjectuiv);
    LOAD(glFlush);
    LOAD(glCreateShader);
    LOAD(glShaderSource);
    LOAD(glCompileShader);
    LOAD(glGetShaderiv);
    LOAD(glGetShaderInfoLog);
    LOAD(glDeleteShader);
    LOAD(glEnable);
    LOAD(glDisable);
    LOAD(glScissor);
    LOAD(glColorMask);
    LOAD(glDepthMask);
    LOAD(glStencilMask);
    LOAD(glStencilFunc);
    LOAD(glStencilOp);
    LOAD(glClearColor);
    LOAD(glClearDepthf);
    LOAD(glClearStencil);
    LOAD(glClear);
    LOAD(glBlitFramebuffer);
    LOAD(glReadPixels);
    LOAD(glPixelStorei);
    LOAD(glGetIntegerv);
    LOAD(glGetStringi);
    LOAD(glCreateProgram);
    LOAD(glAttachShader);
    LOAD(glLinkProgram);
    LOAD(glGetProgramiv);
    LOAD(glGetProgramInfoLog);
    LOAD(glUseProgram);
    LOAD(glDeleteProgram);
    LOAD(glGenVertexArrays);
    LOAD(glBindVertexArray);
    LOAD(glDeleteVertexArrays);
    LOAD(glBindBuffer);
    LOAD(glGenBuffers);
    LOAD(glDeleteBuffers);
    LOAD(glBufferData);
    LOAD(glBindBufferBase);
    LOAD(glBindBufferRange);
    LOAD(glMapBufferRange);
    LOAD(glUnmapBuffer);
    LOAD(glVertexAttribPointer);
    LOAD(glEnableVertexAttribArray);
    LOAD(glDisableVertexAttribArray);
    LOAD(glActiveTexture);
    LOAD(glGenSamplers);
    LOAD(glDeleteSamplers);
    LOAD(glBindSampler);
    LOAD(glSamplerParameteri);
    LOAD(glSamplerParameterf);
    LOAD(glViewport);
    LOAD(glDepthRangef);
    LOAD(glDepthFunc);
    LOAD(glCullFace);
    LOAD(glFrontFace);
    LOAD(glBlendFunc);
    LOAD(glBlendEquation);
    LOAD(glDrawArrays);
    LOAD(glDrawElementsBaseVertex);
    LOAD(glPolygonOffset);
#undef LOAD
    /* Optional: drawing refuses without it (clip_control_supported). */
    {
        void *address = psych_d9_context_proc("glClipControl");
        memcpy(&gl.glClipControl, &address, sizeof address);
    }
    /* Optional: the uniform ring uses all three or none (uniform_fences_available). */
    {
        void *address = psych_d9_context_proc("glFenceSync");
        memcpy(&gl.glFenceSync, &address, sizeof address);
        address = psych_d9_context_proc("glClientWaitSync");
        memcpy(&gl.glClientWaitSync, &address, sizeof address);
        address = psych_d9_context_proc("glDeleteSync");
        memcpy(&gl.glDeleteSync, &address, sizeof address);
    }
    return complete;
}

#ifdef __SWITCH__
/* runtime/switch/switch_main.c: stage.txt on the SD card. Weak, for Switch programs without it. */
__attribute__((weak)) void psychonauts_stage(const char *text);
#define HOST_STAGE(text) (psychonauts_stage ? psychonauts_stage(text) : (void)0)
#else
#define HOST_STAGE(text) ((void)0)
#endif

/* ---- device -------------------------------------------------------------------------- */

/* The back buffer: RGBA8 colour and 24-bit depth with 8-bit stencil. Left bound. */
static int create_targets(uint32_t width, uint32_t height) {
    gl.glGenTextures(1, &target_texture);
    gl.glBindTexture(GL_TEXTURE_2D, target_texture);
    gl.glTexImage2D(GL_TEXTURE_2D, 0, (int32_t)GL_RGBA8, (int32_t)width, (int32_t)height, 0, GL_BGRA,
                    GL_UNSIGNED_BYTE, NULL);
    gl.glGenRenderbuffers(1, &target_depth);
    gl.glBindRenderbuffer(GL_RENDERBUFFER, target_depth);
    gl.glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, (int32_t)width, (int32_t)height);
    gl.glGenFramebuffers(1, &target_framebuffer);
    gl.glBindFramebuffer(GL_FRAMEBUFFER, target_framebuffer);
    gl.glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target_texture, 0);
    gl.glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, target_depth);
    if (gl.glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) return 0;
    return gl.glGetError() == 0;
}

/* Deletes the render-to-texture framebuffers that use a resource (0: all of them). */
static void target_framebuffers_forget(uint32_t handle) {
    for (unsigned i = 0; i < TARGET_FRAMEBUFFERS; i++) {
        if (!target_framebuffers[i].name) continue;
        if (handle && target_framebuffers[i].color != handle && target_framebuffers[i].depth != handle) continue;
        gl.glDeleteFramebuffers(1, &target_framebuffers[i].name);
        target_framebuffers[i].name = 0;
    }
}

static void delete_targets(void) {
    target_framebuffers_forget(0);
    if (target_framebuffer) gl.glDeleteFramebuffers(1, &target_framebuffer);
    if (target_depth) gl.glDeleteRenderbuffers(1, &target_depth);
    if (target_texture) gl.glDeleteTextures(1, &target_texture);
    target_framebuffer = 0;
    target_depth = 0;
    target_texture = 0;
}

static void release_program(HostProgram *program) {
    if (program->name) {
        if (draw_program == program->name) draw_program = 0;
        gl.glDeleteProgram(program->name);
    }
    memset(program, 0, sizeof *program);
}

static void release_stage(HostStage *stage) {
    for (unsigned i = 0; i < PROGRAM_LIMIT; i++) {
        if (programs[i].vertex && (programs[i].vertex == stage->handle || programs[i].pixel == stage->handle))
            release_program(&programs[i]);
    }
    if (stage->name) gl.glDeleteShader(stage->name);
#ifndef PSYCH_D3D9_NO_GPU
    for (unsigned i = 0; i < sizeof stage->variant / sizeof *stage->variant; i++)
        if (stage->variant[i].name) gl.glDeleteShader(stage->variant[i].name);
    free(stage->info);
    free(stage->bytecode);
    free(stage->source);
#endif
    memset(stage, 0, sizeof *stage);
}

/* Fixed-function stage pairs, made on first use for each key (d3d9_ffp.c). */
#ifndef FFP_LIMIT /* tests build with a small table to reach the eviction path */
#define FFP_LIMIT 64u
#endif
#define FFP_HANDLE 0xff000000u
static struct {
    int used;
    PsychD9FfpKey key;
    HostStage vertex, pixel;
} ffp_rows[FFP_LIMIT];

static void device_release(void) {
    const int gpu = psych_d9_platform_has_gpu();
    for (unsigned i = 0; i < STAGE_LIMIT; i++) {
        if (stages[i].handle) release_stage(&stages[i]);
    }
    for (unsigned i = 0; i < FFP_LIMIT; i++) {
        if (!ffp_rows[i].used) continue;
        release_stage(&ffp_rows[i].vertex);
        release_stage(&ffp_rows[i].pixel);
        ffp_rows[i].used = 0;
    }
    if (gpu) {
        if (draw_vertex_array) gl.glDeleteVertexArrays(1, &draw_vertex_array);
        for (unsigned i = 0; i < UNIFORM_SEGMENTS; i++) {
            if (uniform_fences[i] && gl.glDeleteSync) gl.glDeleteSync(uniform_fences[i]);
            uniform_fences[i] = NULL;
        }
        uniform_unfenced = 0;
        uniform_segment = 0;
        if (uniform_ring) gl.glDeleteBuffers(1, &uniform_ring);
        uniform_ring = 0;
        uniform_ring_used = uniform_ring_alignment = 0;
        uniform_cache_valid = 0;
        for (unsigned i = 0; i < PSYCH_D9_DRAW_SAMPLERS; i++) {
            if (draw_samplers[i]) gl.glDeleteSamplers(1, &draw_samplers[i]);
        }
    }
    if (gpu && blit_framebuffers[0]) gl.glDeleteFramebuffers(2, blit_framebuffers);
    memset(blit_framebuffers, 0, sizeof blit_framebuffers);
    draw_vertex_array = 0;
    draw_program = 0;
    draw_input_mask = 0;
    draw_index_buffer = 0;
    draw_fixed_state_valid = 0;
    memset(draw_inputs, 0, sizeof draw_inputs);
    memset(draw_samplers, 0, sizeof draw_samplers);
    memset(draw_sampler_state, 0, sizeof draw_sampler_state);
    clip_control_checked = clip_control_supported = 0;
    if (resources) psych_d9_resources_close(resources);
    resources = NULL;
    if (active_query && psych_d9_platform_has_gpu()) gl.glEndQuery(GL_SAMPLES_PASSED);
    active_query = NULL;
    for (unsigned i = 0; i < QUERY_LIMIT; i++) {
        if (queries[i].handle && gpu) gl.glDeleteQueries(1, &queries[i].name);
        memset(&queries[i], 0, sizeof queries[i]);
    }
    if (gpu) delete_targets();
    psych_d9_context_destroy();
    host_device = 0;
    current_color = 0;
    current_depth = PSYCH_D9_DEVICE_DEPTH;
}

/* A 5x7 dot font for the start-up screen's notice: capitals, digits and a little punctuation;
 * each row's bit 4 is the leftmost dot. */
static const unsigned char *startup_glyph(char c) {
    static const unsigned char letters[26][7] = {
        {14, 17, 17, 31, 17, 17, 17}, {30, 17, 17, 30, 17, 17, 30}, {14, 17, 16, 16, 16, 17, 14},
        {30, 17, 17, 17, 17, 17, 30}, {31, 16, 16, 30, 16, 16, 31}, {31, 16, 16, 30, 16, 16, 16},
        {14, 17, 16, 23, 17, 17, 15}, {17, 17, 17, 31, 17, 17, 17}, {14, 4, 4, 4, 4, 4, 14},
        {7, 2, 2, 2, 2, 18, 12},      {17, 18, 20, 24, 20, 18, 17}, {16, 16, 16, 16, 16, 16, 31},
        {17, 27, 21, 21, 17, 17, 17}, {17, 25, 21, 19, 17, 17, 17}, {14, 17, 17, 17, 17, 17, 14},
        {30, 17, 17, 30, 16, 16, 16}, {14, 17, 17, 17, 21, 18, 13}, {30, 17, 17, 30, 20, 18, 17},
        {15, 16, 16, 14, 1, 1, 30},   {31, 4, 4, 4, 4, 4, 4},       {17, 17, 17, 17, 17, 17, 14},
        {17, 17, 17, 17, 17, 10, 4},  {17, 17, 17, 21, 21, 21, 10}, {17, 17, 10, 4, 10, 17, 17},
        {17, 17, 10, 4, 4, 4, 4},     {31, 1, 2, 4, 8, 16, 31},
    };
    static const unsigned char digits[10][7] = {
        {14, 17, 19, 21, 25, 17, 14}, {4, 12, 4, 4, 4, 4, 14},   {14, 17, 1, 2, 4, 8, 31},
        {31, 2, 4, 2, 1, 17, 14},     {2, 6, 10, 18, 31, 2, 2},  {31, 16, 30, 1, 1, 17, 14},
        {6, 8, 16, 30, 17, 17, 14},   {31, 1, 2, 4, 8, 8, 8},    {14, 17, 17, 14, 17, 17, 14},
        {14, 17, 17, 15, 1, 2, 12},
    };
    static const unsigned char dash[7] = {0, 0, 0, 31, 0, 0, 0}, dot[7] = {0, 0, 0, 0, 0, 12, 12},
                               slash[7] = {0, 1, 2, 4, 8, 16, 0}, colon[7] = {0, 12, 12, 0, 12, 12, 0},
                               comma[7] = {0, 0, 0, 0, 12, 4, 8}, blank[7] = {0};
    if (c >= 'A' && c <= 'Z') return letters[c - 'A'];
    if (c >= '0' && c <= '9') return digits[c - '0'];
    return c == '-' ? dash : c == '.' ? dot : c == '/' ? slash : c == ':' ? colon : c == ',' ? comma : blank;
}

/* One line of the notice, centred at height y (from the bottom), dots `scale` pixels. */
static void startup_text(const char *text, uint32_t width, int32_t y, int32_t scale) {
    const int32_t columns = (int32_t)strlen(text) * 6 - 1;
    const int32_t x = ((int32_t)width - columns * scale) / 2;
    for (int32_t i = 0; text[i]; ++i) {
        const unsigned char *rows = startup_glyph(text[i]);
        for (int32_t row = 0; row < 7; ++row)
            for (int32_t column = 0; column < 5; ++column) {
                if (!(rows[row] & (16u >> column))) continue;
                gl.glScissor(x + (i * 6 + column) * scale, y + (6 - row) * scale, scale, scale);
                gl.glClear(GL_COLOR_BUFFER_BIT);
            }
    }
}

/* Who made this program and where it comes from, under LOADING: a copy passed around or sold
 * elsewhere still says where the real one is (owner, 2026-11-24). */
static const char *const startup_notice[] = {
    "PSYCHONAUTS-NX: A FREE FAN PORT BY LIGUX01",
    "GET IT ONLY FROM GITHUB.COM/LIGUX01/PSYCHONAUTS-NX",
    "NOT MADE OR ENDORSED BY DOUBLE FINE",
};

/* Present outside the guest frame stream, before the sound banks and level
 * data are read. Draw the one-word status and the notice on the default framebuffer
 * using the fresh context, then restore initial state for the game. */
static void startup_screen(void) {
    const char *enabled = getenv("PSYNX_STARTUP_SCREEN");
    if (!enabled || *enabled != '1') return;
    uint32_t width, height;
    psych_d9_window_drawable(&width, &height);
    const int32_t scale = (int32_t)(height / 100u);
    if (!scale || width < 43u * (uint32_t)scale) return;
    static const unsigned char loading[][7] = {
        {16, 16, 16, 16, 16, 16, 31}, /* L */
        {14, 17, 17, 17, 17, 17, 14}, /* O */
        {14, 17, 17, 31, 17, 17, 17}, /* A */
        {30, 17, 17, 17, 17, 17, 30}, /* D */
        {31, 4, 4, 4, 4, 4, 31},      /* I */
        {17, 25, 21, 19, 17, 17, 17}, /* N */
        {14, 17, 16, 23, 17, 17, 15}, /* G */
    };
    const int32_t x = ((int32_t)width - 41 * scale) / 2;
    const int32_t y = ((int32_t)height - 7 * scale) / 2;
    gl.glClearColor(0.07f, 0.055f, 0.09f, 1.0f);
    gl.glClear(GL_COLOR_BUFFER_BIT);
    gl.glEnable(GL_SCISSOR_TEST);
    gl.glClearColor(0.96f, 0.91f, 0.85f, 1.0f);
    for (unsigned glyph = 0; glyph < sizeof loading / sizeof *loading; ++glyph) {
        for (int32_t row = 0; row < 7; ++row) {
            for (int32_t column = 0; column < 5; ++column) {
                if (!(loading[glyph][row] & (16u >> column))) continue;
                gl.glScissor(x + ((int32_t)glyph * 6 + column) * scale,
                             y + (6 - row) * scale, scale, scale);
                gl.glClear(GL_COLOR_BUFFER_BIT);
            }
        }
    }
    /* The notice: dots half of LOADING's (3 pixels at 720p), as wide as fits, lines 11 dots apart. */
    size_t longest = 0;
    for (unsigned i = 0; i < sizeof startup_notice / sizeof *startup_notice; ++i)
        if (strlen(startup_notice[i]) > longest) longest = strlen(startup_notice[i]);
    int32_t small = scale / 2 > 0 ? scale / 2 : 1;
    while (small > 1 && (int32_t)(longest * 6) * small > (int32_t)width * 9 / 10) --small;
    if ((int32_t)(longest * 6) * small <= (int32_t)width) {
        gl.glClearColor(0.72f, 0.66f, 0.60f, 1.0f);
        for (unsigned i = 0; i < sizeof startup_notice / sizeof *startup_notice; ++i)
            startup_text(startup_notice[i], width, y - 4 * scale - (int32_t)(i + 1) * 11 * small, small);
        /* An empty shader cache: this start compiles what later starts read back. */
        PsynxShaderStoreStats store;
        psynx_shader_store_stats(&store);
        if (store.open && !store.items) {
            gl.glClearColor(0.96f, 0.91f, 0.85f, 1.0f);
            startup_text("FIRST START: PREPARING SHADERS. THIS IS DONE ONCE.", width, y + 7 * scale + 11 * small, small);
        }
    }
    gl.glDisable(GL_SCISSOR_TEST);
    gl.glScissor(0, 0, (int32_t)width, (int32_t)height);
    gl.glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    const uint32_t error = gl.glGetError();
    if (error) {
        fprintf(stderr, "d3d9 host: startup screen GL error 0x%04X\n", error);
        return;
    }
    const char *dump = getenv("PSYNX_STARTUP_SCREEN_DUMP"); /* a PPM of the screen, for checking it */
    if (dump && *dump) {
        unsigned char *pixels = malloc((size_t)width * height * 3u + 4u);
        FILE *file = pixels ? fopen(dump, "wb") : NULL;
        if (file) {
            gl.glReadPixels(0, 0, (int32_t)width, (int32_t)height, GL_RGB, GL_UNSIGNED_BYTE, pixels);
            fprintf(file, "P6\n%u %u\n255\n", width, height);
            for (uint32_t row = height; row-- > 0;) fwrite(pixels + (size_t)row * width * 3u, 1, (size_t)width * 3u, file);
            fclose(file);
        }
        free(pixels);
    }
    psych_d9_window_swap();
    HOST_STAGE("loading screen presented");
}

static uint32_t device_create(uint32_t width, uint32_t height) {
    if (!host_window || host_device) return refuse("device needs a window and no earlier device");
    if (!width || !height || width > 16384u || height > 16384u) return refuse("back buffer size");
    if (!psych_d9_context_create(host_window)) return refuse("OpenGL 4.3 core context unavailable");
    host_device = 1;
    back_width = width;
    back_height = height;
    if (psych_d9_platform_has_gpu()) {
        if (!load_gl()) {
            device_release();
            return refuse("OpenGL device procedures unavailable");
        }
        startup_screen();
        if (!create_targets(width, height)) {
            device_release();
            return refuse("back buffer allocation failed");
        }
        resources = psych_d9_resources_open(resolve, context_is_ours, NULL);
        HOST_STAGE("Direct3D device created on OpenGL");
    } else {
        resources = psych_d9_resources_open_null();
    }
    if (!resources) {
        device_release();
        return refuse("resource core unavailable");
    }
    return host_window;
}

/* ---- render targets ------------------------------------------------------------------ */

/* Points drawing at a render-target texture (or the back buffer) and a depth-stencil
 * surface. The chosen framebuffer is left bound. */
static uint32_t targets_set(uint32_t color, uint32_t depth) {
    uint32_t kind = 0, width = 0, height = 0, detail = 0, color_name = 0, depth_name = 0;
    if (color) {
        if (psych_d9_resource_describe(resources, color, &kind, &width, &height, &detail, &color_name) || kind != PSYCH_D9_RGBA8_TARGET)
            return refuse("render target is not a render-target texture");
    }
    if (depth && depth != PSYCH_D9_DEVICE_DEPTH) {
        if (psych_d9_resource_describe(resources, depth, &kind, &width, &height, &detail, &depth_name) || kind != PSYCH_D9_DEPTH_STENCIL)
            return refuse("depth-stencil target is not a depth-stencil surface");
    }
    if (psych_d9_platform_has_gpu()) {
        int new_framebuffer = 0;
        if (!color && depth == PSYCH_D9_DEVICE_DEPTH) {
            gl.glBindFramebuffer(GL_FRAMEBUFFER, target_framebuffer);
        } else {
            unsigned row = TARGET_FRAMEBUFFERS;
            for (unsigned i = 0; i < TARGET_FRAMEBUFFERS && row == TARGET_FRAMEBUFFERS; i++)
                if (target_framebuffers[i].name && target_framebuffers[i].color == color && target_framebuffers[i].depth == depth) row = i;
            if (row < TARGET_FRAMEBUFFERS) {
                gl.glBindFramebuffer(GL_FRAMEBUFFER, target_framebuffers[row].name);
            } else {
                row = target_framebuffer_next++ % TARGET_FRAMEBUFFERS;
                if (target_framebuffers[row].name) gl.glDeleteFramebuffers(1, &target_framebuffers[row].name);
                target_framebuffers[row].name = 0;
                uint32_t name = 0;
                gl.glGenFramebuffers(1, &name);
                gl.glBindFramebuffer(GL_FRAMEBUFFER, name);
                gl.glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color ? color_name : target_texture, 0);
                gl.glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER,
                                             depth == PSYCH_D9_DEVICE_DEPTH ? target_depth : depth_name);
                if (gl.glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
                    gl.glDeleteFramebuffers(1, &name);
                    return refuse("incomplete render targets");
                }
                target_framebuffers[row].color = color;
                target_framebuffers[row].depth = depth;
                target_framebuffers[row].name = name;
                new_framebuffer = 1;
            }
        }
        /* Binding a known complete framebuffer is an asynchronous command on
         * the render thread. glGetError would drain Mesa's queue at every target
         * change. Keep the creation check and check queued GL work at Present. */
        if ((new_framebuffer || !render_on() || check_gl_each_draw()) && gl.glGetError())
            return refuse("render target binding");
    }
    current_color = color;
    current_depth = depth;
    return 1;
}

/* A resource that drawing still goes to cannot be released. */
static uint32_t resource_release(uint32_t handle) {
    if (handle && (handle == current_color || handle == current_depth)) return refuse("resource is a current render target");
    if (handle && psych_d9_platform_has_gpu()) target_framebuffers_forget(handle);
    if (psych_d9_resource_release(resources, handle)) return refuse(psych_d9_resources_error(resources));
    return 1;
}

/* Size of the current render target and whether depth and stencil planes are attached. */
static int targets_describe(uint32_t *width, uint32_t *height, int *has_depth, int *has_stencil) {
    uint32_t kind = 0, detail = 0, name = 0;
    *width = back_width;
    *height = back_height;
    if (current_color && psych_d9_resource_describe(resources, current_color, &kind, width, height, &detail, &name)) return 0;
    *has_depth = current_depth != 0;
    *has_stencil = current_depth != 0; /* the device's own surface is D24S8 */
    if (current_depth && current_depth != PSYCH_D9_DEVICE_DEPTH) {
        uint32_t depth_width = 0, depth_height = 0, format = 0;
        if (psych_d9_resource_describe(resources, current_depth, &kind, &depth_width, &depth_height, &format, &name)) return 0;
        *has_stencil = format == 75u; /* D24S8; D24X8 and D16 have no stencil plane */
    }
    return 1;
}

static uint32_t clear_locked(uint32_t flags, uint32_t color, float depth, uint32_t stencil,
                             uint32_t x, uint32_t y, uint32_t width, uint32_t height) {
    uint32_t target_width = 0, target_height = 0;
    int has_depth = 0, has_stencil = 0;
    if (!targets_describe(&target_width, &target_height, &has_depth, &has_stencil)) return refuse("stale render target");
    if (!flags || (flags & ~7u)) return refuse("clear flags");
    if ((flags & 2u) && !has_depth) return refuse("depth clear without a depth-stencil surface");
    if ((flags & 4u) && !has_stencil) return refuse("stencil clear without a stencil plane");
    if (!(depth >= 0.0f && depth <= 1.0f)) return refuse("clear depth outside 0..1");
    if (!width || !height || x > target_width || y > target_height || width > target_width - x || height > target_height - y)
        return refuse("clear rectangle outside the render target");
    if (!psych_d9_platform_has_gpu()) return 1;
    uint32_t bits = 0;
    if (flags & 1u) bits |= GL_COLOR_BUFFER_BIT;
    if (flags & 2u) bits |= GL_DEPTH_BUFFER_BIT;
    if (flags & 4u) bits |= GL_STENCIL_BUFFER_BIT;
    gl.glEnable(GL_SCISSOR_TEST);
    gl.glScissor((int32_t)x, (int32_t)y, (int32_t)width, (int32_t)height);
    gl.glColorMask(1, 1, 1, 1);
    gl.glDepthMask(1);
    gl.glStencilMask(0xffffffffu);
    gl.glClearColor((float)((color >> 16) & 255u) / 255.0f, (float)((color >> 8) & 255u) / 255.0f,
                    (float)(color & 255u) / 255.0f, (float)(color >> 24) / 255.0f);
    gl.glClearDepthf(depth);
    gl.glClearStencil((int32_t)stencil);
    gl.glClear(bits);
    gl.glDisable(GL_SCISSOR_TEST);
    draw_fixed_state_valid = 0;
    if (gl.glGetError()) return refuse("clear");
    return 1;
}

static uint32_t clear_entry(uint32_t flags, uint32_t color, float depth, uint32_t stencil,
                            uint32_t x, uint32_t y, uint32_t width, uint32_t height) {
    uint32_t result;
    pthread_mutex_lock(&host_lock);
    calls_clear++;
    if (!host_device) result = refuse("no device");
    else if (!psych_d9_context_acquire()) result = refuse("context held by another thread");
    else result = clear_locked(flags, color, depth, stencil, x, y, width, height);
    pthread_mutex_unlock(&host_lock);
    return result;
}

/* ---- present --------------------------------------------------------------------------- */

/* Writes the back buffer as a binary PPM. Its rows are stored top first already. */
static void save_frame(const char *folder, uint32_t number) {
    char path[1024];
    if (snprintf(path, sizeof path, "%s/frame-%06u.ppm", folder, number) >= (int)sizeof path) return;
    unsigned char *pixels = malloc((size_t)back_width * back_height * 3u);
    FILE *file = pixels ? fopen(path, "wb") : NULL;
    if (file) {
        gl.glPixelStorei(GL_PACK_ALIGNMENT, 1);
        gl.glReadPixels(0, 0, (int32_t)back_width, (int32_t)back_height, GL_RGB, GL_UNSIGNED_BYTE, pixels);
        fprintf(file, "P6\n%u %u\n255\n", back_width, back_height);
        fwrite(pixels, 3, (size_t)back_width * back_height, file);
        fclose(file);
    }
    free(pixels);
}

static uint32_t present_locked(void) {
    if (psych_d9_platform_has_gpu()) {
        uint32_t width = 0, height = 0;
        psych_d9_window_drawable(&width, &height);
        gl.glBindFramebuffer(GL_READ_FRAMEBUFFER, target_framebuffer);
        const char *folder = getenv("PSYNX_FRAME_DIR");
        const char *limit = getenv("PSYNX_FRAME_LIMIT");
        /* PSYNX_FRAME_EVERY=N: also every Nth present after the first PSYNX_FRAME_LIMIT. */
        const char *every = getenv("PSYNX_FRAME_EVERY");
        const uint32_t step = every ? (uint32_t)strtoul(every, NULL, 10) : 0u;
        if (folder && *folder &&
            (presented_frames < (limit ? (uint32_t)strtoul(limit, NULL, 10) : 16u) || (step && presented_frames % step == 0)))
            save_frame(folder, presented_frames);
        gl.glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
        draw_fixed_state_valid = 0;
        gl.glDisable(GL_SCISSOR_TEST);
        gl.glColorMask(1, 1, 1, 1);
        /* The back buffer's first row is the top of the picture; the window's is the bottom. */
        if (width && height)
            gl.glBlitFramebuffer(0, 0, (int32_t)back_width, (int32_t)back_height, 0, (int32_t)height, (int32_t)width, 0,
                                 GL_COLOR_BUFFER_BIT, GL_LINEAR);
        const int failed = gl.glGetError() != 0;
        const double swap_began = profile_mark(PROFILE_COUNT, 0.0), swap_at = host_milliseconds();
        psych_d9_window_swap();
        split_add(&split_swap_us, host_milliseconds() - swap_at);
        profile_mark(PROFILE_SWAP, swap_began);
        if (failed) return refuse("present: an OpenGL error since the last present (PSYNX_GL_CHECK_DRAWS=1 finds the draw)");
        /* Drawing continues on the targets that were current. */
        if (!targets_set(current_color, current_depth)) return 0;
    }
    presented_frames++;
    if (presented_frames == 1) HOST_STAGE("first frame presented");
    if (presented_frames == 600) HOST_STAGE("600 frames presented");
    /* PSYNX_PRESENT_LOG=N: every Nth present (and the first) to stderr with the monotonic time,
     * for frame rate and start-up timing (the Switch entry turns it on). */
    const char *every = getenv("PSYNX_PRESENT_LOG");
    const uint32_t interval = every ? (uint32_t)strtoul(every, NULL, 10) : 0;
    /* Smoothness: the time between presents, worst and over 33, 50 and 100 ms, per log line. */
    static double hitch_last, hitch_worst;
    static uint32_t hitch_over[3];
    if (interval) {
        struct timespec at;
        clock_gettime(CLOCK_MONOTONIC, &at);
        const double seconds = (double)at.tv_sec + (double)at.tv_nsec * 1e-9;
        if (hitch_last > 0.0) {
            const double ms = (seconds - hitch_last) * 1000.0;
            if (ms > hitch_worst) hitch_worst = ms;
            hitch_over[0] += ms > 33.4;
            hitch_over[1] += ms > 50.0;
            hitch_over[2] += ms > 100.0;
        }
        hitch_last = seconds;
    }
    if (interval && (presented_frames == 1 || presented_frames % interval == 0)) {
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        fprintf(stderr, "frame times: worst %.0f ms; over 33 ms %u, over 50 ms %u, over 100 ms %u\n", hitch_worst,
                hitch_over[0], hitch_over[1], hitch_over[2]);
        hitch_worst = 0.0;
        hitch_over[0] = hitch_over[1] = hitch_over[2] = 0;
        fprintf(stderr, "present %u at %lld.%03ld s; shaders %u (%u compiled) in %.0f ms, programs %u linked in %.0f ms\n",
                presented_frames, (long long)now.tv_sec, now.tv_nsec / 1000000, shaders_created, shaders_compiled, shader_milliseconds,
                programs_linked, link_milliseconds);
        /* The game thread's own CPU time tells the game's code from waiting on the render thread
         * or on the GPU; the render thread's busy time tells driver work from GPU or display waits. */
        static double split_cpu_before = -1.0, split_own_before = -1.0, split_wall_before;
        static uint32_t split_frames_before;
        const uint64_t game_us = __atomic_load_n(&split_game_cpu_us, __ATOMIC_RELAXED);
        const double cpu = game_us == UINT64_MAX ? -1.0 : (double)game_us / 1000.0;
        const double own = host_thread_cpu_ms(), wall = host_milliseconds();
        const double wait = split_take(&split_wait_us), idle = split_take(&split_render_idle_us), swap = split_take(&split_swap_us);
        const uint32_t frames = presented_frames - split_frames_before;
        if (split_frames_before && frames && cpu >= 0.0 && split_cpu_before >= 0.0) {
            const double elapsed = wall - split_wall_before;
            if (render_on() && own >= 0.0 && split_own_before >= 0.0)
                fprintf(stderr, "frame split: %.1f ms a frame; game thread %.1f ms CPU, %.1f ms waiting for drawing; "
                        "render thread %.1f ms busy (%.1f ms CPU), %.1f ms of it in swap\n", elapsed / frames,
                        (cpu - split_cpu_before) / frames, wait / frames, (elapsed > idle ? elapsed - idle : 0.0) / frames,
                        (own - split_own_before) / frames, swap / frames);
            else
                fprintf(stderr, "frame split: %.1f ms a frame; game thread %.1f ms CPU, %.1f ms of the frame in swap\n",
                        elapsed / frames, (cpu - split_cpu_before) / frames, swap / frames);
        }
        split_cpu_before = cpu;
        split_own_before = own;
        split_wall_before = wall;
        split_frames_before = presented_frames;
        if (profile_on > 0)
            fprintf(stderr, "  host ms: draws %u uniforms %.0f inputs %.0f textures %.0f state %.0f draw %.0f upload %.0f swap %.0f\n",
                    profile_draws, profile_ms[PROFILE_UNIFORMS], profile_ms[PROFILE_INPUTS], profile_ms[PROFILE_TEXTURES],
                    profile_ms[PROFILE_STATE], profile_ms[PROFILE_DRAW], profile_ms[PROFILE_UPLOAD], profile_ms[PROFILE_SWAP]);
        if (profile_on > 0) {
            fprintf(stderr, "  uniform blocks: %llu uploaded, %llu reused\n",
                    (unsigned long long)profile_uniform_writes, (unsigned long long)profile_uniform_reuses);
            fprintf(stderr, "  host calls: transfers %u query reads %u clears %u stretches %u requests", calls_transfer,
                    calls_query_data, calls_clear, calls_stretch);
            for (unsigned op = 0; op < 64u; op++)
                if (calls_request[op]) fprintf(stderr, " %u:%u", op, calls_request[op]);
            fputc('\n', stderr);
        }

    }
    return 1;
}

#ifdef __SWITCH__
/* For the Switch entry's progress line (runtime/switch/switch_main.c), read from its log thread:
 * plain counters, so a line may mix two moments; it is a diagnosis, never a decision. */
void psych_d9_host_progress(char *out, size_t size) {
    PsynxShaderStoreStats store;
    psynx_shader_store_stats(&store);
    snprintf(out, size, "%u frames presented; %u shaders made (%u compiled) in %.0f ms, %u programs linked in %.0f ms; "
             "uniform ring: %u waits, %u re-specified, %u draws skipped; shader cache: %s%u items, %u of %u looked up found, %u added",
             presented_frames, shaders_created, shaders_compiled, shader_milliseconds, programs_linked, link_milliseconds,
             uniform_waits, uniform_respecified, uniform_skipped, store.open ? "" : "off, ", store.items, store.found,
             store.lookups, store.added);
}
#endif

#ifndef PSYCH_D3D9_NO_GPU
static void warmup_finish(void);
#endif

static uint32_t present_entry(void) {
    uint32_t result;
#ifndef PSYCH_D3D9_NO_GPU
    if (!presented_frames && psych_d9_platform_has_gpu()) warmup_finish();
#endif
    pthread_mutex_lock(&host_lock);
    if (!host_device) result = refuse("no device");
    else if (!psych_d9_context_acquire()) result = refuse("context held by another thread");
    else result = present_locked();
    pthread_mutex_unlock(&host_lock);
    return result;
}

void psych_d9_host_keyboard(uint8_t state[256]) {
    const char *script = getenv("PSYNX_INPUT_SCRIPT");
    if (!script || !*script) {
        /* Read once per frame (issued presents): PeekMessageA reads the keyboard at every call
         * with an empty queue and DirectInput at every GetDeviceState, and SDL changes its state
         * only at the event pump at each present (hardware 2026-11-22: PeekMessageA about 2% of
         * the game thread). */
        static uint32_t polled_frame = UINT32_MAX;
        static uint8_t polled[256];
        if (polled_frame != issued_frames) {
            pthread_mutex_lock(&host_lock);
            psych_d9_platform_keyboard(polled);
            pthread_mutex_unlock(&host_lock);
            polled_frame = issued_frames;
        }
        memcpy(state, polled, 256);
        return;
    }
    memset(state, 0, 256);
    for (const char *p = script; *p;) {
        char *end;
        const unsigned long first = strtoul(p, &end, 0);
        unsigned long key = 0, count = 3;
        if (*end == ':') key = strtoul(end + 1, &end, 0);
        if (*end == ':') count = strtoul(end + 1, &end, 0);
        if (key && key < 256 && issued_frames >= first && issued_frames < first + count) state[key] = 0x80;
        p = *end == ',' ? end + 1 : end + strlen(end);
    }
}

static struct {
    int parsed, count, next;
    uint32_t start;
    float waypoint[32][3]; /* x, z, radius */
    float x, y, z;
    int known;
    float last_x, last_z;      /* position at the last decision */
    double heading;            /* the player's last measured direction of motion */
    int heading_known;
    uint32_t stuck_until, decided, escapes, still, blocked, pull;
    float still_x, still_z;
    int jump;
    int16_t lx, ly, rx;
    uint16_t buttons;
} autopilot;

static void autopilot_parse(void) {
    if (autopilot.parsed) return;
    autopilot.parsed = 1;
    const char *text = getenv("PSYNX_AUTOPILOT");
    if (!text || !*text) return;
    char *end;
    autopilot.start = (uint32_t)strtoul(text, &end, 10);
    while (*end == ':' || *end == ';') {
        if (end[1] == '@') { /* "@N": rest until present N */
            const float until = (float)strtoul(end + 2, &end, 10);
            if (autopilot.count < 32) {
                autopilot.waypoint[autopilot.count][0] = until; autopilot.waypoint[autopilot.count][1] = 0;
                autopilot.waypoint[autopilot.count][2] = -1.0f; autopilot.count++;
            }
            continue;
        }
        float x = strtof(end + 1, &end);
        if (*end != ',') break;
        float z = strtof(end + 1, &end), radius = 150.0f;
        if (*end == ',') radius = strtof(end + 1, &end);
        if (autopilot.count < 32) {
            autopilot.waypoint[autopilot.count][0] = x; autopilot.waypoint[autopilot.count][1] = z;
            autopilot.waypoint[autopilot.count][2] = radius; autopilot.count++;
        }
    }
}

int psych_d9_host_autopilot_active(void) {
    autopilot_parse();
    return autopilot.count > 0;
}

void psych_d9_host_player_position(float x, float y, float z) {
    autopilot_parse();
    if (!autopilot.count || issued_frames < autopilot.start) return;
    autopilot.x = x; autopilot.y = y; autopilot.z = z;
    if (!autopilot.known) { autopilot.known = 1; autopilot.last_x = x; autopilot.last_z = z; autopilot.decided = issued_frames; }
    autopilot.buttons = 0;
    if (autopilot.next >= autopilot.count && !autopilot.pull) {
        /* Route done: the sticks rest, but a message box still gets its B. */
        autopilot.lx = autopilot.ly = autopilot.rx = 0;
        if (hypot(x - autopilot.still_x, z - autopilot.still_z) < 8.0) autopilot.still++; /* idle sway is a few units */
        else { autopilot.still = 0; autopilot.still_x = x; autopilot.still_z = z; }
        if (autopilot.still >= 30u && (autopilot.still - 30u) % 3000u < 4u) autopilot.buttons = 0x2000; /* B */
        return;
    }
    if (autopilot.pull) {
        /* At an item (a waypoint of radius 60 or less): stand and press Y, which pulls it up. */
        autopilot.pull--;
        autopilot.still = 0; /* the message box that follows gets its own B */
        autopilot.lx = autopilot.ly = autopilot.rx = 0;
        if (autopilot.pull % 45u >= 41u) autopilot.buttons = 0x8000; /* Y */
        return;
    }
    if (autopilot.waypoint[autopilot.next][2] < 0.0f) {
        /* A rest: sticks still until the present; a message box still gets its B. */
        autopilot.lx = autopilot.ly = autopilot.rx = 0;
        if (hypot(x - autopilot.still_x, z - autopilot.still_z) < 8.0) autopilot.still++; /* idle sway is a few units */
        else { autopilot.still = 0; autopilot.still_x = x; autopilot.still_z = z; }
        if (autopilot.still >= 30u && (autopilot.still - 30u) % 3000u < 4u) autopilot.buttons = 0x2000; /* B */
        if (issued_frames >= (uint32_t)autopilot.waypoint[autopilot.next][0]) {
            autopilot.next++; autopilot.known = 0; autopilot.heading_known = 0;
            fprintf(stderr, "autopilot %u: rest over\n", issued_frames);
        }
        return;
    }
    const float tx = autopilot.waypoint[autopilot.next][0], tz = autopilot.waypoint[autopilot.next][1];
    const double distance = hypot(tx - x, tz - z);
    if (distance < autopilot.waypoint[autopilot.next][2]) {
        if (autopilot.waypoint[autopilot.next][2] <= 60.0f) autopilot.pull = 90;
        autopilot.next++;
        fprintf(stderr, "autopilot %u: reached waypoint %d at %.0f %.0f %.0f\n", issued_frames, autopilot.next, x, y, z);
        return;
    }
    const double to_target = atan2(tx - x, tz - z); /* world angle: 0 = +Z, positive towards +X */
    if (issued_frames - autopilot.decided >= 10u) {
        const double dx = x - autopilot.last_x, dz = z - autopilot.last_z;
        if (hypot(dx, dz) > 60.0) {
            autopilot.heading = atan2(dx, dz); autopilot.heading_known = 1; autopilot.blocked = 0;
        } else if (++autopilot.blocked >= 3u && issued_frames >= autopilot.stuck_until) {
            autopilot.stuck_until = issued_frames + 40u; autopilot.escapes++; autopilot.jump = 4; autopilot.blocked = 0;
        }
        autopilot.last_x = x; autopilot.last_z = z; autopilot.decided = issued_frames;
    }
    /* Forward on the left stick; steer by turning the camera (right stick X: positive turns the
     * heading towards -X, about 3 degrees a present at 20,000). Blocked: jump and strafe. */
    double error = autopilot.heading_known ? to_target - autopilot.heading : 0.0;
    error = atan2(sin(error), cos(error));
    double turn = -error * 57.29578 * 600.0;
    autopilot.rx = (int16_t)(turn > 24000.0 ? 24000.0 : turn < -24000.0 ? -24000.0 : turn);
    /* Slower near the waypoint, so a small radius (an item to pick up) is not overshot. */
    autopilot.ly = (int16_t)(distance > 600.0 ? 30000.0 : 9000.0 + distance * 35.0);
    autopilot.lx = 0;
    if (issued_frames < autopilot.stuck_until) { autopilot.lx = (autopilot.escapes & 1) ? 30000 : -30000; autopilot.ly = 10000; }
    if (autopilot.jump) { autopilot.jump--; autopilot.buttons = 0x1000; /* A */ }
    /* A message box (a tutorial card, a found item) holds the player exactly still: close it with B. */
    if (hypot(x - autopilot.still_x, z - autopilot.still_z) < 8.0) autopilot.still++; /* idle sway is a few units */
    else { autopilot.still = 0; autopilot.still_x = x; autopilot.still_z = z; }
    /* After 30 still presents, then every 3,000: B also talks to whoever is near, and pressed more
     * often it restarted the janitor's conversation at the Main Lodge bridge without end. */
    if (autopilot.still >= 30u && (autopilot.still - 30u) % 3000u < 4u) autopilot.buttons = 0x2000; /* B */
    if (issued_frames % 100u == 0)
        fprintf(stderr, "autopilot %u: %.0f %.0f %.0f -> waypoint %d (%.0f %.0f), heading %.0f, target %.0f deg\n", issued_frames, x, y, z,
                autopilot.next + 1, tx, tz, autopilot.heading * 57.29578, to_target * 57.29578);
}

int psych_d9_host_pad(unsigned index, uint8_t state[16]) {
    static uint32_t packets[4];
    static PsychD9Pad last[4];
    PsychD9Pad pad;
    memset(&pad, 0, sizeof pad);
    const char *script = getenv("PSYNX_PAD_SCRIPT");
    autopilot_parse();
    if (autopilot.count && issued_frames >= autopilot.start) {
        if (index != 0) return 0;
        pad.thumb_lx = autopilot.lx;
        pad.thumb_ly = autopilot.ly;
        pad.thumb_rx = autopilot.rx;
        pad.buttons = autopilot.buttons;
    } else if (autopilot.count) {
        if (index != 0) return 0; /* connected, idle, until the autopilot starts */
    } else if (script && *script) {
        if (index != 0) return 0;
        for (const char *p = script; *p && *p != '-';) {
            char *end;
            const unsigned long first = strtoul(p, &end, 0);
            unsigned long buttons = 0, count = 3;
            long lx = 0, ly = 0, rx = 0, ry = 0;
            if (*end == ':') buttons = strtoul(end + 1, &end, 0);
            if (*end == ':') count = strtoul(end + 1, &end, 0);
            if (*end == ':') lx = strtol(end + 1, &end, 10);
            if (*end == ':') ly = strtol(end + 1, &end, 10);
            if (*end == ':') rx = strtol(end + 1, &end, 10);
            if (*end == ':') ry = strtol(end + 1, &end, 10);
            if (issued_frames >= first && issued_frames < first + count) {
                pad.buttons |= (uint16_t)buttons;
                if (lx || ly) {
                    pad.thumb_lx = (int16_t)(lx < -32768 ? -32768 : lx > 32767 ? 32767 : lx);
                    pad.thumb_ly = (int16_t)(ly < -32768 ? -32768 : ly > 32767 ? 32767 : ly);
                }
                if (rx || ry) {
                    pad.thumb_rx = (int16_t)(rx < -32768 ? -32768 : rx > 32767 ? 32767 : rx);
                    pad.thumb_ry = (int16_t)(ry < -32768 ? -32768 : ry > 32767 ? 32767 : ry);
                }
            }
            p = *end == ',' ? end + 1 : end + strlen(end);
        }
    } else {
        /* The host's controllers are read once per pad per frame (issued presents): the game asks
         * for each pad's state several times a frame and XInputSetState asks again whether it is
         * connected, and every read updated all of SDL's controllers (hardware 2026-11-22: about
         * 4% of the game thread). The state cannot change between two reads of one frame anyway
         * on the Switch, where SDL updates the pads at its next event pump. */
        static uint32_t polled_frame[4] = {UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX};
        static int polled_connected[4];
        static PsychD9Pad polled[4];
        if (index >= 4u) return 0;
        if (polled_frame[index] != issued_frames) {
            pthread_mutex_lock(&host_lock);
            polled_connected[index] = psych_d9_platform_pad(index, &polled[index]);
            pthread_mutex_unlock(&host_lock);
            polled_frame[index] = issued_frames;
        }
        if (!polled_connected[index]) return 0;
        pad = polled[index];
    }
    if (memcmp(&pad, &last[index], sizeof pad)) packets[index]++;
    last[index] = pad;
    memcpy(state, &packets[index], 4);
    memcpy(state + 4, &pad.buttons, 2);
    state[6] = pad.left_trigger;
    state[7] = pad.right_trigger;
    memcpy(state + 8, &pad.thumb_lx, 2);
    memcpy(state + 10, &pad.thumb_ly, 2);
    memcpy(state + 12, &pad.thumb_rx, 2);
    memcpy(state + 14, &pad.thumb_ry, 2);
    return 1;
}

uint32_t psych_d9_host_mouse(uint32_t events[][2], uint32_t capacity) {
    static uint32_t queue[256][2], head, count, held;
    int32_t dx = 0, dy = 0;
    uint32_t buttons = 0;
    const char *script = getenv("PSYNX_MOUSE_SCRIPT");
    if (script && *script) {
        for (const char *p = script; *p;) {
            char *end;
            const unsigned long first = strtoul(p, &end, 0);
            long x = 0, y = 0;
            unsigned long b = 0, n = 1;
            if (*end == ':') x = strtol(end + 1, &end, 10);
            if (*end == ':') y = strtol(end + 1, &end, 10);
            if (*end == ':') b = strtoul(end + 1, &end, 0);
            if (*end == ':') n = strtoul(end + 1, &end, 0);
            if (issued_frames >= first && issued_frames < first + n) {
                dx += (int32_t)x;
                dy += (int32_t)y;
                buttons |= (uint32_t)b;
            }
            p = *end == ',' ? end + 1 : end + strlen(end);
        }
    } else {
        /* Read once per frame (issued presents), as the keyboard: SDL's motion and buttons change
         * only at the event pump at each present, so a second read in a frame gave no motion and
         * the same buttons anyway, and every read waited for the host lock, which the render
         * thread holds while it draws (desktop sample 2026-11-29: the game thread's commonest wait). */
        static uint32_t polled_frame = UINT32_MAX, polled_buttons;
        if (polled_frame != issued_frames) {
            pthread_mutex_lock(&host_lock);
            psych_d9_platform_mouse(&dx, &dy, &polled_buttons);
            pthread_mutex_unlock(&host_lock);
            polled_frame = issued_frames;
        }
        buttons = polled_buttons;
    }
    /* New events, dropped (as DirectInput's buffer overflows) when the queue is full. */
    uint32_t fresh[2 + 5][2], n = 0;
    if (dx) fresh[n][0] = 0, fresh[n++][1] = (uint32_t)dx;
    if (dy) fresh[n][0] = 4, fresh[n++][1] = (uint32_t)dy;
    for (unsigned i = 0; i < 5; i++) {
        if (((buttons ^ held) >> i) & 1u) fresh[n][0] = 12u + i, fresh[n++][1] = (buttons >> i & 1u) ? 0x80u : 0u;
    }
    held = buttons;
    for (uint32_t i = 0; i < n && count < 256u; i++, count++) {
        queue[(head + count) % 256u][0] = fresh[i][0];
        queue[(head + count) % 256u][1] = fresh[i][1];
    }
    uint32_t given = 0;
    while (given < capacity && count) {
        events[given][0] = queue[head][0];
        events[given][1] = queue[head][1];
        head = (head + 1u) % 256u;
        count--;
        given++;
    }
    return given;
}

int psych_d9_host_quit_requested(void) {
    return psych_d9_platform_quit_requested();
}

uint32_t psych_d9_host_frames(void) {
    return issued_frames;
}

/* ---- occlusion queries ------------------------------------------------------------- */

/* PSYNX_HEADLESS_QUERIES=N (no-GPU platform only, opt-in): an occlusion query between BEGIN and END
 * reports N samples, so headless runs for stop hunting go on past the game's first query (the
 * camp's, roadmap M7). Without it the no-GPU platform refuses Issue, as before. Rendered runs and
 * their checks always measure. */
static int headless_queries(uint32_t *samples) {
    static int parsed; static uint32_t value; static int enabled;
    if (!parsed) {
        parsed = 1;
        const char *text = getenv("PSYNX_HEADLESS_QUERIES");
        if (text && *text) { char *end; value = (uint32_t)strtoul(text, &end, 10); enabled = !*end; }
    }
    if (samples) *samples = value;
    return enabled && !psych_d9_platform_has_gpu();
}

static uint32_t query_support(void) {
    int32_t bits = 1;
    if (psych_d9_platform_has_gpu()) {
        bits = 0;
        gl.glGetQueryiv(GL_SAMPLES_PASSED, GL_QUERY_COUNTER_BITS, &bits);
        if (gl.glGetError()) return refuse("query counter bits");
    }
    return bits > 0 ? 2 : 1;
}

static uint32_t query_create(void) {
    if (query_support() != 2) return refuse("occlusion counter unavailable");
    HostQuery *row = NULL;
    for (unsigned i = 0; i < QUERY_LIMIT && !row; i++) {
        if (!queries[i].handle) row = &queries[i];
    }
    if (!row || !next_query) return refuse("query budget");
    if (psych_d9_platform_has_gpu()) {
        gl.glGenQueries(1, &row->name);
        if (!row->name || gl.glGetError()) return refuse("query allocation failed");
    }
    row->handle = next_query++;
    return row->handle;
}

static HostQuery *query_lookup(uint32_t handle) {
    for (unsigned i = 0; handle && i < QUERY_LIMIT; i++) {
        if (queries[i].handle == handle) return &queries[i];
    }
    return NULL;
}

static uint32_t query_end_active(void) {
    if (headless_queries(NULL)) { active_query = NULL; return 1; }
    gl.glEndQuery(GL_SAMPLES_PASSED);
    if (gl.glGetError()) return refuse("occlusion query end");
    active_query = NULL;
    return 1;
}

static uint32_t query_release(uint32_t handle) {
    HostQuery *row = query_lookup(handle);
    if (!row) return refuse("unknown or stale query");
    if (active_query == row && !query_end_active()) return 0;
    if (psych_d9_platform_has_gpu()) gl.glDeleteQueries(1, &row->name);
    memset(row, 0, sizeof *row);
    return 1;
}

static uint32_t query_issue(uint32_t handle, uint32_t flags) {
    HostQuery *row = query_lookup(handle);
    if (!row || (flags != 1 && flags != 2)) return refuse("invalid occlusion query issue");
    if (!row->name && !headless_queries(NULL)) return refuse("occlusion query issue requires a GPU");
    const int was_active = active_query == row;
    if (flags == 2 && active_query && !was_active) return refuse("overlapping occlusion queries");
    if (was_active && !query_end_active()) return 0;
    if (flags == 2) {
        /* A second BEGIN discards the previous measurement. */
        if (!headless_queries(NULL)) {
            gl.glBeginQuery(GL_SAMPLES_PASSED, row->name);
            if (gl.glGetError()) return refuse("occlusion query begin");
        }
        active_query = row;
    } else {
        /* Windows returns a ready, zero-sample result for END without a matching BEGIN. */
        row->state = was_active ? QUERY_SUBMITTED : QUERY_EMPTY;
    }
    return 1;
}

static int query_data(uint32_t handle, uint32_t flush, uint32_t *samples) {
    HostQuery *row = query_lookup(handle);
    if (!row || flush > 1) {
        refuse("invalid occlusion query data request");
        return -1;
    }
    if (active_query == row) return 0;
    uint32_t count = 0;
    if (row->state == QUERY_SUBMITTED && headless_queries(&count)) {
        /* the opt-in headless answer (above) */
    } else if (row->state == QUERY_SUBMITTED) {
        uint32_t available = 0;
        if (flush) gl.glFlush();
        gl.glGetQueryObjectuiv(row->name, GL_QUERY_RESULT_AVAILABLE, &available);
        if (samples && available) gl.glGetQueryObjectuiv(row->name, GL_QUERY_RESULT, &count);
        if (gl.glGetError()) {
            refuse("occlusion query result");
            return -1;
        }
        if (!available) return 0;
    } else if (row->state == QUERY_FRESH) {
        count = 0xddddddddu; /* Measured Windows result before the first Issue. */
    }
    if (samples) *samples = count;
    return 1;
}

static int query_data_entry(uint32_t handle, uint32_t flush, uint32_t *samples) {
    pthread_mutex_lock(&host_lock);
    calls_query_data++;
    int result = -1;
    if (!host_device) refuse("no device");
    else if (!psych_d9_context_acquire()) refuse("context held by another thread");
    else result = query_data(handle, flush, samples);
    pthread_mutex_unlock(&host_lock);
    return result;
}

/* ---- resources ----------------------------------------------------------------------- */

static uint32_t resource_result(int failed, uint32_t value) {
    if (failed) return refuse(psych_d9_resources_error(resources));
    return value;
}

static uint32_t resource_create(uint32_t kind, uint32_t width, uint32_t height) {
    uint32_t handle = 0;
    const int failed = psych_d9_resource_create(resources, kind, width, height, &handle);
    return resource_result(failed, handle);
}

static uint32_t buffer_create(uint32_t bytes, uint32_t kind) {
    uint32_t handle = 0;
    int failed;
    switch (kind) {
    case 0: failed = psych_d9_resource_create_buffer(resources, bytes, &handle); break;
    case 1: failed = psych_d9_resource_create_index_buffer(resources, bytes, &handle); break;
    case 2: failed = psych_d9_resource_create_dynamic_buffer(resources, bytes, &handle); break;
    case 3: failed = psych_d9_resource_create_managed_buffer(resources, bytes, &handle); break;
    case 4: failed = psych_d9_resource_create_managed_index_buffer(resources, bytes, &handle); break;
    default: return refuse("unsupported buffer kind");
    }
    return resource_result(failed, handle);
}

/* One 1x1 texel written directly: an L8 byte or an ARGB word. */
static uint32_t texel_set(uint32_t handle, uint32_t value, int luminance) {
    if (luminance) {
        if (value > 255u) return refuse("invalid managed upload value");
        const unsigned char byte = (unsigned char)value;
        return resource_result(psych_d9_resource_upload(resources, handle, &byte, 1, 1), 1);
    }
    return resource_result(psych_d9_resource_upload(resources, handle, &value, 4, 1), 1);
}

/* ---- shader stages ------------------------------------------------------------------ */

/* Operands after a ps_1_1 instruction token, as reviewed in runtime/guest/d3d9_shader_fixture.h;
 * UINT32_MAX for anything else. */
static uint32_t ps11_operands(uint32_t token) {
    if ((token >> 16) & ~0x4000u) return UINT32_MAX;
    switch (token & 0xffffu) {
    case 0x42u: return 1;
    case 0x43u: case 0x47u: case 0x48u: case 0x49u: case 0x4du: case 0x01u: return 2;
    case 0x02u: case 0x03u: case 0x05u: case 0x08u: return 3;
    case 0x04u: case 0x12u: case 0x50u: return 4;
    case 0x51u: return 5;
    default: return UINT32_MAX;
    }
}

/* What drawing needs from the bytecode, read the same way with and without a GPU:
 *   vertex shaders of version 2 or later: the input registers their dcl instructions declare;
 *   pixel shaders 1.1 and 2.x: the samplers they read (tex, texbem, texm3x2tex, texm3x3vspec
 *   in 1.1; dcl of a sampler register in 2.x).
 * Anything else leaves `known` at 0, and drawing with the stage refuses. */
static void read_stage(HostStage *stage, const void *bytecode, size_t size) {
    const unsigned char *bytes = bytecode;
    const size_t count = size / 4u;
    uint32_t version, token[2];
    stage->inputs_known = 0;
    stage->inputs = 0;
    stage->samplers = 0;
    stage->declared_cubes = 0;
    if (count < 2) return;
    memcpy(&version, bytes, 4);
    stage->pixel = (version >> 16) == 0xffffu;
    const int ps11 = version == 0xffff0101u;
    stage->ps11 = ps11;
    if (!ps11 && ((version >> 16) != 0xfffeu && (version >> 16) != 0xffffu)) return;
    if (!ps11 && ((version >> 8) & 0xffu) < 2u) return;
    size_t at = 1;
    while (at < count) {
        uint32_t instruction;
        memcpy(&instruction, bytes + 4u * at, 4);
        if (instruction == 0x0000ffffu) {
            stage->inputs_known = 1;
            return;
        }
        const uint32_t opcode = instruction & 0xffffu;
        size_t length;
        if (opcode == 0xfffeu) length = (instruction >> 16) & 0x7fffu;
        else if (ps11) length = ps11_operands(instruction);
        else length = (instruction >> 24) & 15u;
        if (length >= count - at) return;
        if (ps11 && (opcode == 0x42u || opcode == 0x43u || opcode == 0x48u || opcode == 0x4du)) {
            memcpy(token, bytes + 4u * (at + 1), 4);
            const uint32_t type = ((token[0] >> 28) & 7u) | ((token[0] >> 8) & 0x18u), reg = token[0] & 0x7ffu;
            if (type != 3u || reg >= 4u) return; /* destination must be t0..t3 */
            stage->samplers |= 1u << reg;
        } else if (!ps11 && opcode == 0x1fu) {
            if (length != 2) return;
            memcpy(token, bytes + 4u * (at + 1), 8);
            const uint32_t type = ((token[1] >> 28) & 7u) | ((token[1] >> 8) & 0x18u), reg = token[1] & 0x7ffu;
            if (type == 1u && !stage->pixel) {
                if (reg >= 16u || (stage->inputs >> reg) & 1u) return;
                stage->inputs |= 1u << reg;
                stage->usage[reg] = (uint8_t)(token[0] & 31u);
                stage->usage_index[reg] = (uint8_t)((token[0] >> 16) & 15u);
            } else if (type == 10u && stage->pixel) {
                const uint32_t kind = (token[0] >> 27) & 15u; /* 2 2D, 3 cube, 4 volume */
                if (reg >= 16u || (kind != 2u && kind != 3u)) return;
                stage->samplers |= 1u << reg;
                if (kind == 3u) stage->declared_cubes |= 1u << reg;
            }
        }
        at += 1 + length;
    }
}

static uint32_t shader_create_timed(const void *bytecode, size_t size);

#ifndef PSYCH_D3D9_NO_GPU
static HostStage *stage_find(uint32_t handle);
static uint32_t stage_shader(HostStage *stage);
static uint32_t pixel_shader_for(HostStage *pixel, uint32_t cubes);
/* PSYNX_SHADER_CHECK=1: compile each shader when it is made (and every cube variant of a ps_1_1
 * pixel shader), instead of at its first draw. The game makes all of its shaders at start-up, so
 * one run to the title shows whether every one compiles, including those of levels not yet
 * visited. Failures are listed; the run goes on. */
static void shader_check(uint32_t handle) {
    static unsigned checked, variants, failed;
    HostStage *stage = stage_find(handle);
    if (!stage) return;
    const char *saved = host_error;
    int bad = !stage_shader(stage);
    if (bad) fprintf(stderr, "shader check: shader %u failed: %s\n", handle, host_error ? host_error : "");
    if (stage->ps11 && stage->bytecode)
        for (uint32_t mask = 1; mask < 16; mask++) {
            if (mask & ~stage->samplers) continue;
            variants++;
            if (!pixel_shader_for(stage, mask)) {
                bad = 1;
                fprintf(stderr, "shader check: shader %u cube variant %X failed: %s\n", handle, mask, host_error ? host_error : "");
            }
        }
    host_error = saved;
    failed += bad;
    if (++checked % 64 == 0 || bad)
        fprintf(stderr, "shader check: %u shaders compiled (%u cube variants), %u failed\n", checked, variants, failed);
}
#endif
static uint32_t shader_create(const void *bytecode, size_t size) {
    const double began = host_milliseconds();
    const uint32_t result = shader_create_timed(bytecode, size);
    shader_milliseconds += host_milliseconds() - began;
    shaders_created += result != 0;
#ifndef PSYCH_D3D9_NO_GPU
    static int check = -1;
    if (check < 0) check = getenv("PSYNX_SHADER_CHECK") != NULL;
    if (check && result && psych_d9_platform_has_gpu()) shader_check(result);
#endif
    return result;
}

static uint32_t shader_create_timed(const void *bytecode, size_t size) {
    HostStage *row = NULL;
    for (unsigned i = 0; i < STAGE_LIMIT && !row; i++) {
        if (!stages[i].handle) row = &stages[i];
    }
    if (!row || !next_stage) return refuse("shader budget");
#ifndef PSYCH_D3D9_NO_GPU
    /* Translate before any OpenGL object exists. */
    char *source = malloc(GLSL_BYTES);
    ShaderInfo *info = calloc(1, sizeof *info);
    char why[1024] = "";
    if (!source || !info || !psych_d9_shader_glsl(bytecode, size, source, GLSL_BYTES, info, why, sizeof why)) {
        free(source);
        free(info);
        snprintf(host_error_text, sizeof host_error_text, "shader translation: %s", why);
        return refuse(host_error_text);
    }
    /* Compiled on first use (stage_shader): the game creates about 500 shaders at start-up and
     * the title draws with about 30. Compiling them all took 27.7 s of the Switch's 54 s to the
     * first frame (hardware v15, 2026-11-20). A compile failure still refuses, at that draw. */
    char *kept = realloc(source, strlen(source) + 1);
    row->source = kept ? kept : source;
    row->info = info;
    uint64_t hash = UINT64_C(14695981039346656037);
    for (size_t i = 0; i < size; ++i)
        hash = (hash ^ ((const uint8_t *)bytecode)[i]) * UINT64_C(1099511628211);
    row->bytecode_hash = hash;
#endif
    read_stage(row, bytecode, size);
#ifndef PSYCH_D3D9_NO_GPU
    if (row->ps11) {
        row->bytecode = malloc(size);
        if (!row->bytecode) exit(91);
        memcpy(row->bytecode, bytecode, size);
        row->size = size;
    }
#endif
    row->handle = next_stage++;
    return row->handle;
}

static uint32_t shader_release(uint32_t handle) {
    for (unsigned i = 0; i < STAGE_LIMIT; i++) {
        if (handle && stages[i].handle == handle) {
            release_stage(&stages[i]);
            if (psych_d9_platform_has_gpu() && gl.glGetError()) return refuse("shader release");
            return host_window;
        }
    }
    return refuse("unknown or stale shader");
}

/* ---- drawing ------------------------------------------------------------------------- */
/*
 * IDirect3DDevice9::DrawPrimitive and DrawIndexedPrimitive (16-bit indices, base vertex 0 or
 * more) with a vertex and a pixel shader. The subset implemented is
 * the one the game has reached; everything outside it is refused before any OpenGL call, in the
 * same way with and without a GPU:
 *   - triangle lists, strips and fans; a vertex stride above 0;
 *   - declaration types FLOAT1 to FLOAT4 and D3DCOLOR, method DEFAULT; every input register
 *     the vertex shader declares must match exactly one element by usage and index;
 *   - 2D textures (not the current render target) with wrap, mirror or clamp addressing, point
 *     or linear filters, no LOD bias, no maximum mip level, no sRGB;
 *   - solid fill, Gouraud shading, depth test and write, culling, blending with factors 1 to 11,
 *     alpha test, scissor and colour masks.
 *     Depth bias maps to glPolygonOffset in units of the depth buffer's resolution. Fog,
 *     stencil, texture wrapping, clip planes, sRGB writes and separate alpha blending are refused
 *     when enabled.
 * Orientation: the targets store the top row first, as Direct3D does. glClipControl
 * (GL_UPPER_LEFT, GL_ZERO_TO_ONE) maps clip space the way Direct3D does, so the translated
 * shaders run unchanged; it needs OpenGL 4.5 or ARB_clip_control and drawing refuses without it.
 * With that origin the window y of a vertex equals its Direct3D screen y, and OpenGL inverts its
 * facing test (ARB_clip_control), so with glFrontFace(GL_CCW) a triangle that is clockwise on
 * screen is a back face: D3DCULL_CW culls GL_BACK, D3DCULL_CCW culls GL_FRONT
 * (tests/test_d3d9_native_host.py checks this on screen).
 */
#define GL_ARRAY_BUFFER 0x8892u
#define GL_UNIFORM_BUFFER 0x8A11u
#define GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT 0x8A34u
#define GL_MAP_WRITE_BIT 0x0002u
#define GL_MAP_INVALIDATE_RANGE_BIT 0x0004u
#define GL_MAP_UNSYNCHRONIZED_BIT 0x0020u
#define GL_STREAM_DRAW 0x88E0u
#define GL_SYNC_GPU_COMMANDS_COMPLETE 0x9117u
#define GL_SYNC_FLUSH_COMMANDS_BIT 0x0001u
#define GL_ALREADY_SIGNALED 0x911Au
#define GL_CONDITION_SATISFIED 0x911Cu
#define GL_WAIT_FAILED 0x911Du
#define GL_FLOAT 0x1406u
#define GL_TEXTURE0 0x84C0u
#define GL_TEXTURE_MAG_FILTER 0x2800u
#define GL_TEXTURE_MIN_FILTER 0x2801u
#define GL_TEXTURE_WRAP_S 0x2802u
#define GL_TEXTURE_WRAP_T 0x2803u
#define GL_NEAREST 0x2600u
#define GL_REPEAT 0x2901u
#define GL_CLAMP_TO_EDGE 0x812Fu
#define GL_MIRRORED_REPEAT 0x8370u
#define GL_DEPTH_TEST 0x0B71u
#define GL_CULL_FACE 0x0B44u
#define GL_BLEND 0x0BE2u
#define GL_FRONT 0x0404u
#define GL_BACK 0x0405u
#define GL_CCW 0x0901u
#define GL_NEVER 0x0200u
#define GL_LINK_STATUS 0x8B82u
#define GL_UPPER_LEFT 0x8CA2u
#define GL_ZERO_TO_ONE 0x935Fu
#define GL_MAJOR_VERSION 0x821Bu
#define GL_MINOR_VERSION 0x821Cu
#define GL_NUM_EXTENSIONS 0x821Du
#define GL_EXTENSIONS 0x1F03u

/* Render state numbers (D3DRENDERSTATETYPE). */
enum {
    RS_ZENABLE = 7, RS_FILLMODE = 8, RS_SHADEMODE = 9, RS_ZWRITEENABLE = 14, RS_ALPHATESTENABLE = 15,
    RS_SRCBLEND = 19, RS_DESTBLEND = 20, RS_CULLMODE = 22, RS_ZFUNC = 23, RS_ALPHAREF = 24, RS_ALPHAFUNC = 25,
    RS_ALPHABLENDENABLE = 27, RS_FOGENABLE = 28, RS_STENCILENABLE = 52, RS_WRAP0 = 128, RS_CLIPPLANEENABLE = 152,
    RS_COLORWRITEENABLE = 168, RS_BLENDOP = 171, RS_SCISSORTESTENABLE = 174, RS_SLOPESCALEDEPTHBIAS = 175,
    RS_SRGBWRITEENABLE = 194, RS_DEPTHBIAS = 195, RS_WRAP8 = 198, RS_SEPARATEALPHABLENDENABLE = 206,
    RS_STENCILFAIL = 53, RS_STENCILZFAIL = 54, RS_STENCILPASS = 55, RS_STENCILFUNC = 56, RS_STENCILREF = 57,
    RS_STENCILMASK = 58, RS_STENCILWRITEMASK = 59, RS_TWOSIDEDSTENCILMODE = 185
};
/* Sampler state numbers (D3DSAMPLERSTATETYPE). */
enum { SS_ADDRESSU = 1, SS_ADDRESSV = 2, SS_ADDRESSW = 3, SS_MAGFILTER = 5, SS_MINFILTER = 6, SS_MIPFILTER = 7, SS_MIPMAPLODBIAS = 8,
       SS_MAXMIPLEVEL = 9, SS_SRGBTEXTURE = 11 };

typedef struct {
    uint32_t buffer;      /* OpenGL buffer name */
    uint32_t handle;      /* resource ID, independent of OpenGL name reuse */
    uint32_t offset, stride, type;
} DrawInput;

typedef struct {
    HostStage *vertex, *pixel;
    uint32_t vertices;
    uint32_t target_width, target_height;
    int has_depth;
    DrawInput input[16];
    uint32_t texture[PSYCH_D9_DRAW_SAMPLERS]; /* OpenGL texture names of the samplers read */
    uint32_t indices;  /* OpenGL name of the index buffer; 0 for DrawPrimitive */
    uint32_t cubes;    /* samplers read with a cube texture bound */
    int stencil;       /* the stencil test is on (one-sided) */
} DrawPlan;

static HostStage *stage_find(uint32_t handle) {
    /* The initial shader set is allocated in handle order. A released row can be reused,
     * so confirm the handle before taking the direct route. */
    if (handle && handle <= STAGE_LIMIT && stages[handle - 1u].handle == handle)
        return &stages[handle - 1u];
    for (unsigned i = 0; handle && i < STAGE_LIMIT; i++) {
        if (stages[i].handle == handle) return &stages[i];
    }
    return NULL;
}

#ifndef PSYCH_D3D9_NO_GPU
/* Compiles one generated GLSL stage; 0 when refused (the reason in host_error_text). */
static uint32_t ffp_compile(int pixel, const char *source) {
    const uint32_t name = gl.glCreateShader(pixel ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER);
    int32_t compiled = 0;
    if (name) {
        gl.glShaderSource(name, 1, &source, NULL);
        gl.glCompileShader(name);
        gl.glGetShaderiv(name, GL_COMPILE_STATUS, &compiled);
    }
    if (!name || !compiled || gl.glGetError()) {
        char log[1024] = "";
        if (name) gl.glGetShaderInfoLog(name, (int32_t)sizeof log, NULL, log);
        if (name) gl.glDeleteShader(name);
        snprintf(host_error_text, sizeof host_error_text, "draw: fixed-function %s stage: %s", pixel ? "pixel" : "vertex", log);
        return 0;
    }
    return name;
}
#endif

/* The fixed-function stage pair for a draw without shaders, found by key or made; with
 * pixel_only (a vertex shader and no pixel shader) only its pixel stage is used. */
static int ffp_stages(const PsychD9Draw *d, DrawPlan *plan, int pixel_only) {
    PsychD9FfpKey key;
    const char *why = "";
    if (!psych_d9_ffp_key(d, &key, pixel_only, &why)) return refuse(why), 0;
    unsigned free_row = FFP_LIMIT;
    for (unsigned i = 0; i < FFP_LIMIT; i++) {
        if (ffp_rows[i].used && !memcmp(&ffp_rows[i].key, &key, sizeof key)) {
            plan->vertex = &ffp_rows[i].vertex;
            plan->pixel = &ffp_rows[i].pixel;
            return 1;
        }
        if (!ffp_rows[i].used && free_row == FFP_LIMIT) free_row = i;
    }
    if (free_row == FFP_LIMIT) {
        /* Full: drop the oldest-made row (round robin) and remake it later on demand. Only the
         * current draw holds a row pointer, and it has none yet; release_stage drops the
         * programs linked from the row's stages. */
        static unsigned evict_next, evicted;
        free_row = evict_next++ % FFP_LIMIT;
        release_stage(&ffp_rows[free_row].vertex);
        release_stage(&ffp_rows[free_row].pixel);
        ffp_rows[free_row].used = 0;
        if (!evicted++) fprintf(stderr, "graphics: fixed-function variants over %u; reusing rows\n", FFP_LIMIT);
    }
    HostStage vertex = {0}, pixel = {0};
    vertex.handle = FFP_HANDLE + 2u * free_row;
    pixel.handle = vertex.handle + 1u;
    vertex.ffp = pixel.ffp = 1;
    pixel.pixel = 1;
    vertex.inputs_known = pixel.inputs_known = 1;
    vertex.inputs = psych_d9_ffp_inputs(&key, vertex.usage, vertex.usage_index);
    pixel.samplers = psych_d9_ffp_samplers(&key);
    if (psych_d9_platform_has_gpu()) {
#ifndef PSYCH_D3D9_NO_GPU
        host_error_text[0] = 0;
        char *source = malloc(GLSL_BYTES);
        vertex.info = calloc(1, sizeof *vertex.info);
        pixel.info = calloc(1, sizeof *pixel.info);
        if (!source || !vertex.info || !pixel.info) {
            free(source);
            free(vertex.info);
            free(pixel.info);
            return refuse("draw: out of memory"), 0;
        }
        vertex.info->constants = pixel.info->constants = 1;
        pixel.info->pixel = 1;
        if (psych_d9_ffp_vertex_glsl(&key, source, GLSL_BYTES)) vertex.name = ffp_compile(0, source);
        if (vertex.name && psych_d9_ffp_pixel_glsl(&key, source, GLSL_BYTES)) pixel.name = ffp_compile(1, source);
        free(source);
        if (!vertex.name || !pixel.name) {
            release_stage(&vertex);
            release_stage(&pixel);
            return refuse(host_error_text[0] ? host_error_text : "draw: fixed-function GLSL too long"), 0;
        }
#endif
    }
    ffp_rows[free_row].used = 1;
    ffp_rows[free_row].key = key;
    ffp_rows[free_row].vertex = vertex;
    ffp_rows[free_row].pixel = pixel;
    plan->vertex = &ffp_rows[free_row].vertex;
    plan->pixel = &ffp_rows[free_row].pixel;
    return 1;
}

/* Direct3D 9 vertex element types as OpenGL attribute formats: components, type, normalized,
 * bytes. Missing components read as 0, 0, 1 in both APIs; OpenGL 4.2+ maps signed normalized
 * values as Direct3D does (c / 32767, at least -1). D3DCOLOR (4) is GL_BGRA unsigned bytes.
 * UDEC3 and DEC3N (13, 14) have no row: they are refused. */
static const struct {
    uint8_t components, normalized, bytes;
    uint16_t gl_type;
} decl_type[17] = {
    {1, 0, 4, 0x1406}, {2, 0, 8, 0x1406}, {3, 0, 12, 0x1406}, {4, 0, 16, 0x1406}, /* FLOAT1-4 */
    {4, 1, 4, 0x1401},                                                         /* D3DCOLOR */
    {4, 0, 4, 0x1401}, {2, 0, 4, 0x1402}, {4, 0, 8, 0x1402},                     /* UBYTE4, SHORT2, SHORT4 */
    {4, 1, 4, 0x1401}, {2, 1, 4, 0x1402}, {4, 1, 8, 0x1402},                     /* UBYTE4N, SHORT2N, SHORT4N */
    {2, 1, 4, 0x1403}, {4, 1, 8, 0x1403},                                        /* USHORT2N, USHORT4N */
    {0, 0, 0, 0}, {0, 0, 0, 0},                                                  /* UDEC3, DEC3N */
    {2, 0, 4, 0x140B}, {4, 0, 8, 0x140B},                                        /* FLOAT16_2, FLOAT16_4 */
};

/* Factors 1 to 11. Every target holds alpha: render-target textures are A8R8G8B8 and so is the
 * device's back buffer (the format the game creates it with), so DESTALPHA reads stored alpha. */
static int blend_factor_supported(uint32_t factor) {
    return factor >= 1u && factor <= 11u;
}

static uint32_t draw_check(const PsychD9Draw *d, DrawPlan *plan) {
    memset(plan, 0, sizeof *plan);
    const uint32_t *rs = d->render_state;
    int has_stencil = 0;
    if (!targets_describe(&plan->target_width, &plan->target_height, &plan->has_depth, &has_stencil))
        return refuse("stale render target");
    /* Primitive and vertex count. */
    if (d->primitive < 4u || d->primitive > 6u) return refuse("draw: primitive type not implemented");
    if (!d->primitive_count || d->primitive_count > 0x3fffffffu) return refuse("draw: primitive count");
    plan->vertices = d->primitive == 4u ? 3u * d->primitive_count : d->primitive_count + 2u;
    /* The last vertex the draw can read. */
    uint64_t last_vertex = (uint64_t)d->start_vertex + plan->vertices - 1u;
    if (d->index_buffer) {
        uint32_t kind = 0, size = 0, height = 0, detail = 0, name = 0;
        if (psych_d9_resource_describe(resources, d->index_buffer, &kind, &size, &height, &detail, &name) ||
            kind != PSYCH_D9_INDEX_BUFFER)
            return refuse("draw: no index buffer");
        if ((uint64_t)d->start_index + plan->vertices > size / 2u) return refuse("draw: indices beyond the end of the index buffer");
        if (d->base_vertex < 0 || d->max_index > 0xffffu) return refuse("draw: negative base vertex not implemented");
        plan->indices = name;
        last_vertex = (uint64_t)(uint32_t)d->base_vertex + d->max_index;
    } else if (d->start_vertex > 0x7fffffffu - plan->vertices) {
        return refuse("draw: vertex range");
    }
    /* Stages. */
    if (!d->vertex_shader && !d->pixel_shader) {
        if (!ffp_stages(d, plan, 0)) return 0;
    } else if (d->vertex_shader && !d->pixel_shader) {
        if (!ffp_stages(d, plan, 1)) return 0;
        plan->vertex = stage_find(d->vertex_shader);
        if (!plan->vertex) return refuse("draw: no vertex shader");
    } else {
        plan->vertex = stage_find(d->vertex_shader);
        plan->pixel = stage_find(d->pixel_shader);
        if (!plan->vertex || !plan->pixel) return refuse("draw: a shader on one stage and fixed function on the other not implemented");
    }
    if (plan->vertex->pixel || !plan->pixel->pixel || !plan->vertex->inputs_known || !plan->pixel->inputs_known)
        return refuse("draw: shader stages not readable");
    /* Vertex inputs. */
    if (d->elements > 16u) return refuse("draw: declaration");
    for (uint32_t reg = 0; reg < 16u; reg++) {
        if (!((plan->vertex->inputs >> reg) & 1u)) continue;
        int found = -1;
        for (uint32_t e = 0; e < d->elements; e++) {
            if (d->element[e][6] == plan->vertex->usage[reg] && d->element[e][7] == plan->vertex->usage_index[reg]) {
                if (found >= 0) return refuse("draw: two declaration elements for one input");
                found = (int)e;
            }
        }
        if (found < 0) return refuse("draw: vertex shader input missing from the declaration");
        const uint8_t *element = d->element[found];
        const uint32_t stream = element[0] | (uint32_t)element[1] << 8, offset = element[2] | (uint32_t)element[3] << 8;
        const uint32_t type = element[4];
        if (stream >= PSYCH_D9_DRAW_STREAMS || type > 16u || !decl_type[type].bytes || element[5])
            return refuse("draw: declaration type or method not implemented");
        const uint32_t buffer = d->stream[stream].buffer, stride = d->stream[stream].stride;
        uint32_t kind = 0, size = 0, height = 0, detail = 0, name = 0;
        if (!buffer || psych_d9_resource_describe(resources, buffer, &kind, &size, &height, &detail, &name) ||
            kind != PSYCH_D9_VERTEX_BUFFER)
            return refuse("draw: stream has no vertex buffer");
        if (!stride) return refuse("draw: stream stride 0 not implemented");
        const uint64_t last = (uint64_t)d->stream[stream].offset + offset + last_vertex * stride + decl_type[type].bytes;
        if (last > size) return refuse("draw: vertices beyond the end of the vertex buffer");
        plan->input[reg] = (DrawInput){name, buffer, d->stream[stream].offset + offset, stride, type};
    }
    /* Textures the pixel shader reads. */
    for (uint32_t s = 0; s < PSYCH_D9_DRAW_SAMPLERS; s++) {
        if (!((plan->pixel->samplers >> s) & 1u)) continue;
        const uint32_t *ss = d->sampler[s].state;
        uint32_t kind = 0, width = 0, height = 0, detail = 0, name = 0;
        if (!d->sampler[s].texture || psych_d9_resource_describe(resources, d->sampler[s].texture, &kind, &width, &height, &detail, &name))
            return refuse("draw: sampler read without a texture");
        if (kind == PSYCH_D9_VERTEX_BUFFER || kind == PSYCH_D9_INDEX_BUFFER || kind == PSYCH_D9_DEPTH_STENCIL)
            return refuse("draw: sampler texture is not a texture");
        const int cube = kind == PSYCH_D9_XRGB_CUBE || kind == PSYCH_D9_ARGB_CUBE ||
                         (kind >= PSYCH_D9_DXT1_CUBE && kind <= PSYCH_D9_DXT5_CUBE);
        /* ps_1_1 samples whatever is bound; a ps_2_x sampler declares its type. */
        if (plan->pixel->ps11) plan->cubes |= (uint32_t)cube << s;
        else if (cube != (int)((plan->pixel->declared_cubes >> s) & 1u)) return refuse("draw: texture type differs from the sampler's");
        if (d->sampler[s].texture == current_color) return refuse("draw: texture is the current render target");
        for (unsigned axis = SS_ADDRESSU; axis <= (cube ? SS_ADDRESSW : SS_ADDRESSV); axis++) {
            if (ss[axis] < 1u || ss[axis] > 3u) return refuse("draw: texture address mode not implemented");
        }
        if (ss[SS_MAGFILTER] < 1u || ss[SS_MAGFILTER] > 2u || ss[SS_MINFILTER] < 1u || ss[SS_MINFILTER] > 2u ||
            ss[SS_MIPFILTER] > 2u)
            return refuse("draw: texture filter not implemented");
        const uint32_t lod_bias = ss[SS_MIPMAPLODBIAS];
        if ((lod_bias & 0x7f800000u) == 0x7f800000u || ss[SS_MAXMIPLEVEL] || ss[SS_SRGBTEXTURE]) {
            snprintf(host_error_text, sizeof host_error_text,
                     "draw: unsupported sampler %u bias=%08X maxMip=%u sRGB=%u", s, lod_bias,
                     ss[SS_MAXMIPLEVEL], ss[SS_SRGBTEXTURE]);
            return refuse(host_error_text);
        }
        plan->texture[s] = name;
    }
    /* Render states. */
    if (rs[RS_FILLMODE] != 3u || rs[RS_SHADEMODE] != 2u) return refuse("draw: fill or shade mode not implemented");
    if (rs[RS_ZENABLE] > 1u || rs[RS_ZFUNC] < 1u || rs[RS_ZFUNC] > 8u) return refuse("draw: depth mode not implemented");
    if (rs[RS_CULLMODE] < 1u || rs[RS_CULLMODE] > 3u) return refuse("draw: cull mode");
    if (rs[RS_ALPHATESTENABLE] && (rs[RS_ALPHAFUNC] < 1u || rs[RS_ALPHAFUNC] > 8u)) return refuse("draw: alpha function");
    if (rs[RS_ALPHABLENDENABLE]) {
        if (!blend_factor_supported(rs[RS_SRCBLEND]) || !blend_factor_supported(rs[RS_DESTBLEND]) ||
            rs[RS_BLENDOP] < 1u || rs[RS_BLENDOP] > 5u)
            return refuse("draw: blend mode not implemented");
    }
    if (rs[RS_STENCILENABLE]) {
        /* One-sided stencil with Direct3D's comparison functions and operations, which OpenGL has
         * one for one; two-sided stencil and a target without a stencil plane are refused. */
        if (!has_stencil) return refuse("draw: stencil test without a stencil plane");
        if (rs[RS_TWOSIDEDSTENCILMODE]) return refuse("draw: two-sided stencil not implemented");
        if (rs[RS_STENCILFUNC] < 1u || rs[RS_STENCILFUNC] > 8u) return refuse("draw: stencil function");
        for (unsigned i = RS_STENCILFAIL; i <= RS_STENCILPASS; i++) {
            if (rs[i] < 1u || rs[i] > 8u) return refuse("draw: stencil operation");
        }
        plan->stencil = 1;
    }
    if (rs[RS_FOGENABLE] || rs[RS_CLIPPLANEENABLE] || rs[RS_SRGBWRITEENABLE] ||
        rs[RS_SEPARATEALPHABLENDENABLE])
        return refuse("draw: render state not implemented");
    for (unsigned i = 0; i < 2; i++) {
        float bias;
        memcpy(&bias, &rs[i ? RS_SLOPESCALEDEPTHBIAS : RS_DEPTHBIAS], sizeof bias);
        if (!(bias > -1.0f && bias < 1.0f) && !(i && bias >= -64.0f && bias <= 64.0f)) return refuse("draw: depth bias");
    }
    for (unsigned i = 0; i < 8u; i++) {
        if (rs[RS_WRAP0 + i] || rs[RS_WRAP8 + i]) return refuse("draw: texture wrapping not implemented");
    }
    /* Viewport and scissor inside the target. */
    float near_z, far_z;
    memcpy(&near_z, &d->viewport[4], sizeof near_z);
    memcpy(&far_z, &d->viewport[5], sizeof far_z);
    if (!d->viewport[2] || !d->viewport[3] || (uint64_t)d->viewport[0] + d->viewport[2] > plan->target_width ||
        (uint64_t)d->viewport[1] + d->viewport[3] > plan->target_height || !(near_z >= 0.0f && near_z <= 1.0f) ||
        !(far_z >= 0.0f && far_z <= 1.0f))
        return refuse("draw: viewport outside the render target");
    if (rs[RS_SCISSORTESTENABLE] && ((int32_t)d->scissor[0] < 0 || (int32_t)d->scissor[1] < 0 ||
                                     (int32_t)d->scissor[2] < (int32_t)d->scissor[0] ||
                                     (int32_t)d->scissor[3] < (int32_t)d->scissor[1]))
        return refuse("draw: scissor rectangle");
    return 1;
}

#ifndef PSYCH_D3D9_NO_GPU
static int clip_control_available(void) {
    if (clip_control_checked) return clip_control_supported;
    clip_control_checked = 1;
    int32_t major = 0, minor = 0, extensions = 0;
    gl.glGetIntegerv(GL_MAJOR_VERSION, &major);
    gl.glGetIntegerv(GL_MINOR_VERSION, &minor);
    int found = major > 4 || (major == 4 && minor >= 5);
    gl.glGetIntegerv(GL_NUM_EXTENSIONS, &extensions);
    for (int32_t i = 0; !found && i < extensions; i++) {
        const unsigned char *name = gl.glGetStringi(GL_EXTENSIONS, (uint32_t)i);
        found = name && !strcmp((const char *)name, "GL_ARB_clip_control");
    }
    clip_control_supported = found && gl.glClipControl && !gl.glGetError();
    return clip_control_supported;
}

/* The stage's OpenGL shader, compiled from its kept GLSL on first use. 0 when refused. */
static uint32_t stage_shader(HostStage *stage) {
    if (stage->name || !stage->source || !stage->info) return stage->name;
    const double began = host_milliseconds();
    const uint32_t name = gl.glCreateShader(stage->info->pixel ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER);
    int32_t compiled = 0;
    if (name) {
        const char *text = stage->source;
        gl.glShaderSource(name, 1, &text, NULL);
        gl.glCompileShader(name);
        gl.glGetShaderiv(name, GL_COMPILE_STATUS, &compiled);
    }
    shader_milliseconds += host_milliseconds() - began;
    if (!name || !compiled || gl.glGetError()) {
        char log[1024] = "";
        if (name) gl.glGetShaderInfoLog(name, (int32_t)sizeof log, NULL, log);
        if (name) gl.glDeleteShader(name);
        snprintf(host_error_text, sizeof host_error_text, "draw: shader compile: %s", log);
        return refuse(host_error_text);
    }
    free(stage->source);
    stage->source = NULL;
    stage->name = name;
    shaders_compiled++;
    return name;
}

/* The OpenGL shader of a pixel stage for a cube mask: the stage's own for 0, otherwise a ps_1_1
 * variant compiled on first use. 0 when refused. */
static uint32_t pixel_shader_for(HostStage *pixel, uint32_t cubes) {
    if (!cubes) return stage_shader(pixel);
    unsigned free_entry = sizeof pixel->variant / sizeof *pixel->variant;
    for (unsigned i = 0; i < sizeof pixel->variant / sizeof *pixel->variant; i++) {
        if (pixel->variant[i].name && pixel->variant[i].mask == cubes) return pixel->variant[i].name;
        if (!pixel->variant[i].name && free_entry == sizeof pixel->variant / sizeof *pixel->variant) free_entry = i;
    }
    if (!pixel->ps11 || !pixel->bytecode) return refuse("draw: cube textures on a shader that declares 2D samplers");
    if (free_entry == sizeof pixel->variant / sizeof *pixel->variant) {
        /* Full: replace one variant (round robin). Programs already linked from it keep
         * their code; OpenGL frees the shader object when the last of them goes. */
        free_entry = pixel->variant_next++ % (sizeof pixel->variant / sizeof *pixel->variant);
        gl.glDeleteShader(pixel->variant[free_entry].name);
        pixel->variant[free_entry].name = 0;
    }
    char *source = malloc(GLSL_BYTES);
    ShaderInfo *info = calloc(1, sizeof *info);
    char why[1024] = "";
    if (!source || !info || !psych_d9_shader_glsl_variant(pixel->bytecode, pixel->size, cubes, source, GLSL_BYTES, info, why, sizeof why)) {
        free(source);
        free(info);
        snprintf(host_error_text, sizeof host_error_text, "draw: shader variant translation: %s", why);
        return refuse(host_error_text);
    }
    free(info); /* the variant defines the same constants as the stage */
    const uint32_t name = gl.glCreateShader(GL_FRAGMENT_SHADER);
    int32_t compiled = 0;
    if (name) {
        const char *text = source;
        gl.glShaderSource(name, 1, &text, NULL);
        gl.glCompileShader(name);
        gl.glGetShaderiv(name, GL_COMPILE_STATUS, &compiled);
    }
    free(source);
    if (!name || !compiled || gl.glGetError()) {
        if (name) gl.glDeleteShader(name);
        return refuse("draw: shader variant compile");
    }
    pixel->variant[free_entry].mask = cubes;
    pixel->variant[free_entry].name = name;
    return name;
}

static void warm_learn(const HostStage *vertex, const HostStage *pixel, uint32_t cubes);

/* The linked program for a stage pair and cube mask, made on first use. */
static uint32_t program_for(const HostStage *vertex, HostStage *pixel, uint32_t cubes) {
    static uint16_t recent[256];
    const unsigned key = (vertex->handle * 31u ^ pixel->handle * 71u ^ cubes) & 255u;
    const HostProgram *cached = &programs[recent[key]];
    /* Releasing either shader clears its program row, so checking the entire key also
     * rejects an entry whose row has since been freed or assigned to another pair. */
    if (cached->vertex == vertex->handle && cached->pixel == pixel->handle && cached->cubes == cubes)
        return cached->name;
    HostProgram *free_row = NULL;
    for (unsigned i = 0; i < PROGRAM_LIMIT; i++) {
        if (programs[i].vertex == vertex->handle && programs[i].pixel == pixel->handle && programs[i].cubes == cubes) {
            recent[key] = (uint16_t)i;
            return programs[i].name;
        }
        if (!programs[i].vertex && !free_row) free_row = &programs[i];
    }
    if (!free_row) {
        /* Full (shaders are never freed, so programs only accumulate over a long session):
         * relink later instead of stopping. release_program unbinds the victim; `recent`
         * entries are checked against the whole key, so a reused row cannot be mistaken. */
        static unsigned evict_next, evicted;
        free_row = &programs[evict_next++ % PROGRAM_LIMIT];
        release_program(free_row);
        if (!evicted++) fprintf(stderr, "graphics: programs over %u; relinking on demand\n", PROGRAM_LIMIT);
    }
    const uint32_t vertex_name = stage_shader((HostStage *)vertex);
    if (!vertex_name) return 0;
    const uint32_t fragment = pixel_shader_for(pixel, cubes);
    if (!fragment) return 0;
    const double began = host_milliseconds();
    const uint32_t name = gl.glCreateProgram();
    int32_t linked = 0;
    if (name) {
        gl.glAttachShader(name, vertex_name);
        gl.glAttachShader(name, fragment);
        gl.glLinkProgram(name);
        gl.glGetProgramiv(name, GL_LINK_STATUS, &linked);
    }
    link_milliseconds += host_milliseconds() - began;
    programs_linked += linked != 0;
    if (!name || !linked || gl.glGetError()) {
        char log[1024] = "";
        if (name) gl.glGetProgramInfoLog(name, (int32_t)sizeof log, NULL, log);
        if (name) gl.glDeleteProgram(name);
        snprintf(host_error_text, sizeof host_error_text, "draw: program link: %s", log);
        return refuse(host_error_text);
    }
    *free_row = (HostProgram){vertex->handle, pixel->handle, cubes, name};
    recent[key] = (uint16_t)(free_row - programs);
    if (!vertex->ffp && !pixel->ffp) warm_learn(vertex, pixel, cubes);
    /* PSYNX_PROGRAM_TRACE=1: every program made, in the form d3d9_warmup.h is generated from
     * (tools/graphics/warmup_pairs.py). */
    static int trace = -1;
    if (trace < 0) trace = getenv("PSYNX_PROGRAM_TRACE") != NULL;
    if (trace)
        fprintf(stderr, "warm pair %u %016llx %u %016llx %u at %u\n", (unsigned)vertex->handle,
                (unsigned long long)vertex->bytecode_hash, (unsigned)pixel->handle,
                (unsigned long long)pixel->bytecode_hash, (unsigned)cubes, presented_frames);
    return name;
}

/* Each indexed binding keeps the previous draw's bytes until a change or ring wrap.
 * Two staging buffers let us compare them without copying the whole draw a second time. */
#define UNIFORM_BLOCKS 6u
typedef struct {
    unsigned char bytes[64u << 10];
    size_t used;
    unsigned count;
    struct { unsigned binding; size_t at, size; } block[UNIFORM_BLOCKS];
} UniformStage;
_Static_assert(UNIFORM_SEGMENT_BYTES >= sizeof ((UniformStage *)0)->bytes, "a whole draw fits in one segment");

static UniformStage uniform_stages[2];
static unsigned uniform_stage_index;

static size_t align_uniform(size_t offset) {
    return (offset + uniform_ring_alignment - 1) / uniform_ring_alignment * uniform_ring_alignment;
}

static void *stage_block(unsigned binding, size_t size) {
    UniformStage *stage = &uniform_stages[uniform_stage_index];
    const size_t at = align_uniform(stage->used);
    stage->block[stage->count].binding = binding;
    stage->block[stage->count].at = at;
    stage->block[stage->count].size = size;
    stage->count++;
    stage->used = at + size;
    return stage->bytes + at;
}

static int uniform_fences_available(void) {
    return gl.glFenceSync && gl.glClientWaitSync && gl.glDeleteSync;
}

/* Clears the errors a failed uniform write left, so that the check at the next present does not
 * stop the game for a draw that was recovered or skipped. Logged: they are the evidence. */
static void uniform_clear_errors(const char *where) {
    for (unsigned i = 0; i < 8u; i++) {
        const uint32_t error = gl.glGetError();
        if (!error) break;
        fprintf(stderr, "graphics: uniform ring, %s: OpenGL error %04X\n", where, (unsigned)error);
    }
}

/* Fresh storage for the whole ring, allocated by the driver; every fence is moot. Only a
 * fallback: this is the allocation that failed after minutes of play when it ran every wrap. */
static void uniform_respecify(void) {
    gl.glBufferData(GL_UNIFORM_BUFFER, UNIFORM_RING_BYTES, NULL, GL_STREAM_DRAW);
    for (unsigned i = 0; i < UNIFORM_SEGMENTS; i++) {
        if (uniform_fences[i]) gl.glDeleteSync(uniform_fences[i]);
        uniform_fences[i] = NULL;
    }
    uniform_unfenced = 0;
    uniform_respecified++;
}

/* Waits until the GPU has passed a fence: 1, or 0 when the wait failed or took over 5 s. */
static int uniform_wait(void *fence) {
    uint32_t result = gl.glClientWaitSync(fence, GL_SYNC_FLUSH_COMMANDS_BIT, 0);
    if (result == GL_ALREADY_SIGNALED || result == GL_CONDITION_SATISFIED) return 1;
    if (result == GL_WAIT_FAILED) return 0;
    uniform_waits++;
    for (unsigned i = 0; i < 50u; i++) {
        result = gl.glClientWaitSync(fence, GL_SYNC_FLUSH_COMMANDS_BIT, 100000000u);
        if (result == GL_ALREADY_SIGNALED || result == GL_CONDITION_SATISFIED) return 1;
        if (result == GL_WAIT_FAILED) return 0;
    }
    return 0;
}

/* Moves the ring to the start of the next segment, once the GPU has read what was there. */
static void uniform_next_segment(void) {
    const unsigned next = (uniform_segment + 1u) % UNIFORM_SEGMENTS;
    if (uniform_fences_available()) {
        /* After every draw so far: all that read the segment being left. */
        void *done = gl.glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
        if (uniform_fences[uniform_segment]) gl.glDeleteSync(uniform_fences[uniform_segment]);
        uniform_fences[uniform_segment] = done;
        if (!done) uniform_unfenced |= 1u << uniform_segment;
        void *fence = uniform_fences[next];
        uniform_fences[next] = NULL;
        /* Never written, or written and fenced: free once the fence has passed. */
        int ready = !(uniform_unfenced & (1u << next));
        if (fence) {
            ready = uniform_wait(fence);
            gl.glDeleteSync(fence);
        }
        if (!ready) {
            uniform_clear_errors("fence");
            uniform_respecify();
        }
    } else if (!next) {
        uniform_respecify(); /* no fences: the behaviour before 0.5.9-fix1, once a lap */
    }
    uniform_segment = next;
    uniform_ring_used = (size_t)next * UNIFORM_SEGMENT_BYTES;
}

/* Writes the changed blocks at `offset` and binds them. 0 when the driver gave no mapping or lost
 * the data; nothing is bound then. */
static int uniform_write(const UniformStage *stage, unsigned changed, size_t offset, size_t bytes,
                         const size_t *changed_at) {
    unsigned char *target = gl.glMapBufferRange(GL_UNIFORM_BUFFER, (intptr_t)offset, (intptr_t)bytes,
        GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_RANGE_BIT | GL_MAP_UNSYNCHRONIZED_BIT);
    if (!target) return 0;
    for (unsigned i = 0; i < stage->count; i++) {
        if (!(changed & (1u << i))) continue;
        memcpy(target + changed_at[i], stage->bytes + stage->block[i].at, stage->block[i].size);
    }
    if (!gl.glUnmapBuffer(GL_UNIFORM_BUFFER)) return 0;
    for (unsigned i = 0; i < stage->count; i++) {
        if (!(changed & (1u << i))) continue;
        gl.glBindBufferRange(GL_UNIFORM_BUFFER, stage->block[i].binding, uniform_ring,
                             (intptr_t)(offset + changed_at[i]), (intptr_t)stage->block[i].size);
    }
    return 1;
}

/* Binds the draw's uniform blocks: 1, or 0 when the draw must be skipped because the driver took
 * its constants neither in the ring nor in fresh storage (logged). A skipped draw leaves one
 * object out of one frame; refusing it stopped the game. */
static int upload_staged(void) {
    const UniformStage *stage = &uniform_stages[uniform_stage_index];
    const UniformStage *previous = &uniform_stages[uniform_stage_index ^ 1u];
    const unsigned all = (1u << stage->count) - 1u;
    size_t changed_at[UNIFORM_BLOCKS];
    unsigned changed = 0;
    size_t bytes = 0;
    for (unsigned i = 0; i < stage->count; i++) {
        const size_t size = stage->block[i].size;
        if (uniform_cache_valid && stage->block[i].binding == previous->block[i].binding &&
            size == previous->block[i].size &&
            !memcmp(stage->bytes + stage->block[i].at, previous->bytes + previous->block[i].at, size))
            continue;
        changed_at[i] = align_uniform(bytes);
        bytes = changed_at[i] + size;
        changed |= 1u << i;
    }
    unsigned writes = 0;
    if (changed) {
        gl.glBindBuffer(GL_UNIFORM_BUFFER, uniform_ring);
        size_t offset = align_uniform(uniform_ring_used);
        if (offset + bytes > (size_t)(uniform_segment + 1u) * UNIFORM_SEGMENT_BYTES) {
            /* Every bound range lies in the current segment, which may be rewritten once it is
             * left: bind all blocks anew in the next one. */
            uniform_next_segment();
            changed = all;
            offset = uniform_ring_used;
            bytes = stage->used;
            for (unsigned i = 0; i < stage->count; i++) changed_at[i] = stage->block[i].at;
        }
        if (!uniform_write(stage, changed, offset, bytes, changed_at)) {
            uniform_clear_errors("write");
            uniform_respecify();
            changed = all;
            offset = (size_t)uniform_segment * UNIFORM_SEGMENT_BYTES;
            bytes = stage->used;
            for (unsigned i = 0; i < stage->count; i++) changed_at[i] = stage->block[i].at;
            if (!uniform_write(stage, changed, offset, bytes, changed_at)) {
                uniform_clear_errors("write to fresh storage");
                if (!(uniform_skipped++ & 1023u))
                    fprintf(stderr, "graphics: the driver took no uniform data; %u draws skipped so far\n", uniform_skipped);
                uniform_cache_valid = 0; /* the next draw writes and binds every block */
                return 0;
            }
        }
        writes = (unsigned)__builtin_popcount(changed);
        uniform_ring_used = offset + bytes;
    }
    if (profile_on > 0) {
        profile_uniform_writes += writes;
        profile_uniform_reuses += stage->count - writes;
    }
    uniform_cache_valid = 1;
    uniform_stage_index ^= 1u;
    return 1;
}

/* Constants of one stage: the API values, overlaid with the stage's own def values. */
static void upload_constants(unsigned binding, const ShaderInfo *info, const uint32_t (*api)[4], uint32_t bank) {
    const uint32_t count = info->constants ? info->constants : 1u;
    float (*values)[4] = stage_block(binding, 16u * count);
    for (uint32_t i = 0; i < count; i++) {
        if (i >= bank) memset(values[i], 0, 16);
        else if (info->defined[i]) memcpy(values[i], &info->defs[4u * i], 16);
        else memcpy(values[i], api[i], 16);
    }
}

/* Integer and boolean flow constants: zero, as the device starts, with the stage's own defi and defb. */
static void upload_flow(unsigned binding, const ShaderInfo *info) {
    int32_t (*block)[4] = stage_block(binding, 20u * 16u);
    memset(block, 0, 20u * 16u);
    for (unsigned i = 0; i < 16u; i++) {
        if (info->idefined[i]) memcpy(block[i], &info->idefs[4u * i], 16);
        if (info->bdefined[i]) block[16u + i / 4u][i % 4u] = (int32_t)info->bdefs[i];
    }
}

static uint32_t gl_blend_factor(uint32_t factor) {
    static const uint32_t map[12] = {0, 0, 1, 0x300, 0x301, 0x302, 0x303, 0x304, 0x305, 0x306, 0x307, 0x308};
    return map[factor];
}

/* Clear, Present and StretchRect alter scissor or write masks. They invalidate
 * the state retained here before the next draw. */
static void draw_fixed_state(const PsychD9Draw *d, const DrawPlan *plan) {
    const uint32_t *rs = d->render_state;
    const int depth = rs[RS_ZENABLE] && plan->has_depth;
    const int bias = ((rs[RS_DEPTHBIAS] | rs[RS_SLOPESCALEDEPTHBIAS]) & 0x7fffffffu) != 0;
    const int blend = rs[RS_ALPHABLENDENABLE] != 0;
    const int scissor = rs[RS_SCISSORTESTENABLE] != 0;
    const uint32_t state[] = {
        d->viewport[0], d->viewport[1], d->viewport[2], d->viewport[3], d->viewport[4], d->viewport[5],
        depth ? rs[RS_ZFUNC] : 0, depth ? rs[RS_ZWRITEENABLE] : 0,
        bias ? current_depth : 0, rs[RS_DEPTHBIAS], rs[RS_SLOPESCALEDEPTHBIAS], rs[RS_CULLMODE],
        blend ? rs[RS_BLENDOP] : 0, blend ? rs[RS_SRCBLEND] : 0, blend ? rs[RS_DESTBLEND] : 0,
        plan->stencil ? rs[RS_STENCILFUNC] : 0, plan->stencil ? rs[RS_STENCILREF] : 0,
        plan->stencil ? rs[RS_STENCILMASK] : 0, plan->stencil ? rs[RS_STENCILWRITEMASK] : 0,
        plan->stencil ? rs[RS_STENCILFAIL] : 0, plan->stencil ? rs[RS_STENCILZFAIL] : 0,
        plan->stencil ? rs[RS_STENCILPASS] : 0, rs[RS_COLORWRITEENABLE], (uint32_t)scissor,
        scissor ? d->scissor[0] : 0, scissor ? d->scissor[1] : 0,
        scissor ? d->scissor[2] : 0, scissor ? d->scissor[3] : 0,
    };
    static uint32_t applied[sizeof state / sizeof *state];
    if (draw_fixed_state_valid && !memcmp(applied, state, sizeof state)) return;
    memcpy(applied, state, sizeof state);
    draw_fixed_state_valid = 1;

    gl.glViewport((int32_t)d->viewport[0], (int32_t)d->viewport[1], (int32_t)d->viewport[2], (int32_t)d->viewport[3]);
    float near_z, far_z;
    memcpy(&near_z, &d->viewport[4], sizeof near_z);
    memcpy(&far_z, &d->viewport[5], sizeof far_z);
    gl.glDepthRangef(near_z, far_z);
    if (depth) {
        gl.glEnable(GL_DEPTH_TEST);
        gl.glDepthFunc(GL_NEVER + rs[RS_ZFUNC] - 1u);
        gl.glDepthMask(rs[RS_ZWRITEENABLE] ? 1 : 0);
    } else {
        gl.glDisable(GL_DEPTH_TEST);
    }
    /* D3DRS_DEPTHBIAS is an offset in the depth range; OpenGL's units are the depth buffer's
     * resolution: 2^-24 for the D24 surfaces, 2^-16 for D16. The slope factor means the same. */
    float depth_bias, slope_bias;
    memcpy(&depth_bias, &rs[RS_DEPTHBIAS], sizeof depth_bias);
    memcpy(&slope_bias, &rs[RS_SLOPESCALEDEPTHBIAS], sizeof slope_bias);
    if (depth_bias != 0.0f || slope_bias != 0.0f) {
        uint32_t kind = 0, width = 0, height = 0, format = 75, name = 0;
        if (current_depth && current_depth != PSYCH_D9_DEVICE_DEPTH)
            (void)psych_d9_resource_describe(resources, current_depth, &kind, &width, &height, &format, &name);
        gl.glEnable(0x8037u /* GL_POLYGON_OFFSET_FILL */);
        gl.glPolygonOffset(slope_bias, depth_bias * (format == 80u ? 65536.0f : 16777216.0f));
    } else {
        gl.glDisable(0x8037u);
    }
    if (rs[RS_CULLMODE] == 1u) {
        gl.glDisable(GL_CULL_FACE);
    } else {
        gl.glEnable(GL_CULL_FACE);
        gl.glFrontFace(GL_CCW);
        gl.glCullFace(rs[RS_CULLMODE] == 2u ? GL_BACK : GL_FRONT);
    }
    if (blend) {
        static const uint32_t equation[6] = {0, 0x8006u, 0x800Au, 0x800Bu, 0x8007u, 0x8008u};
        gl.glEnable(GL_BLEND);
        gl.glBlendFunc(gl_blend_factor(rs[RS_SRCBLEND]), gl_blend_factor(rs[RS_DESTBLEND]));
        gl.glBlendEquation(equation[rs[RS_BLENDOP]]);
    } else {
        gl.glDisable(GL_BLEND);
    }
    if (plan->stencil) {
        /* D3DSTENCILOP 1..8: KEEP, ZERO, REPLACE, INCRSAT, DECRSAT, INVERT, INCR, DECR. */
        static const uint32_t operation[9] = {0, 0x1E00u, 0, 0x1E01u, 0x1E02u, 0x1E03u, 0x150Au, 0x8507u, 0x8508u};
        gl.glEnable(0x0B90u /* GL_STENCIL_TEST */);
        gl.glStencilFunc(0x0200u /* GL_NEVER */ + rs[RS_STENCILFUNC] - 1u, (int32_t)rs[RS_STENCILREF], rs[RS_STENCILMASK]);
        gl.glStencilOp(operation[rs[RS_STENCILFAIL]], operation[rs[RS_STENCILZFAIL]], operation[rs[RS_STENCILPASS]]);
        gl.glStencilMask(rs[RS_STENCILWRITEMASK]);
    } else {
        gl.glDisable(0x0B90u);
    }
    const uint32_t mask = rs[RS_COLORWRITEENABLE];
    gl.glColorMask(mask & 1u, (mask >> 1) & 1u, (mask >> 2) & 1u, (mask >> 3) & 1u);
    if (scissor) {
        gl.glEnable(GL_SCISSOR_TEST);
        gl.glScissor((int32_t)d->scissor[0], (int32_t)d->scissor[1], (int32_t)(d->scissor[2] - d->scissor[0]),
                     (int32_t)(d->scissor[3] - d->scissor[1]));
    } else {
        gl.glDisable(GL_SCISSOR_TEST);
    }
}

static uint32_t draw_gl(const PsychD9Draw *d, const DrawPlan *plan) {
    const uint32_t *rs = d->render_state;
    if (!clip_control_available()) return refuse("draw: OpenGL clip control unavailable");
    const uint32_t program = program_for(plan->vertex, plan->pixel, plan->cubes);
    if (!program) return 0;
    if (!draw_vertex_array) {
        gl.glGenVertexArrays(1, &draw_vertex_array);
        int32_t alignment = 0;
        gl.glGetIntegerv(GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT, &alignment);
        uniform_ring_alignment = alignment > 0 && alignment <= 4096 ? (size_t)alignment : 256u;
        gl.glGenBuffers(1, &uniform_ring);
        gl.glBindBuffer(GL_UNIFORM_BUFFER, uniform_ring);
        gl.glBufferData(GL_UNIFORM_BUFFER, UNIFORM_RING_BYTES, NULL, GL_STREAM_DRAW);
        uniform_ring_used = 0;
        uniform_segment = 0;
        gl.glGenSamplers((int32_t)PSYCH_D9_DRAW_SAMPLERS, draw_samplers);
        gl.glBindVertexArray(draw_vertex_array);
        gl.glClipControl(GL_UPPER_LEFT, GL_ZERO_TO_ONE);
        if (gl.glGetError()) return refuse("draw: object allocation");
    }
    double mark = profile_mark(PROFILE_COUNT, 0.0);
    profile_draws++;
    if (program != draw_program) {
        gl.glUseProgram(program);
        draw_program = program;
    }
    /* Uniform blocks: VSC, VSP, PSC, PSP, VSFlow, PSFlow. */
    uniform_stages[uniform_stage_index].used = 0;
    uniform_stages[uniform_stage_index].count = 0;
    uint32_t ffp_vertex[1][4], ffp_pixel[1][4];
    if (plan->vertex->ffp || plan->pixel->ffp) psych_d9_ffp_constants(d, ffp_vertex, ffp_pixel);
    if (plan->vertex->ffp) upload_constants(0, plan->vertex->info, (const uint32_t(*)[4])ffp_vertex, 1);
    else upload_constants(0, plan->vertex->info, d->vs_constants, PSYCH_D9_DRAW_VS_CONSTANTS);
    struct {
        float halfpix[4];
        float ascale[16][4];
        int32_t bgra[4];
    } vertex_block;
    memset(&vertex_block, 0, sizeof vertex_block);
    /* Direct3D samples pixel centres at whole coordinates, OpenGL half a pixel further on:
     * geometry moves half a pixel right and down, 63/64 of it as Wine does. */
    vertex_block.halfpix[0] = (63.0f / 64.0f) / (float)d->viewport[2];
    vertex_block.halfpix[1] = -(63.0f / 64.0f) / (float)d->viewport[3];
    for (unsigned i = 0; i < 16u; i++) {
        for (unsigned k = 0; k < 4u; k++) vertex_block.ascale[i][k] = 1.0f;
    }
    memcpy(stage_block(1, sizeof vertex_block), &vertex_block, sizeof vertex_block);
    if (plan->pixel->ffp) upload_constants(2, plan->pixel->info, (const uint32_t(*)[4])ffp_pixel, 1);
    else upload_constants(2, plan->pixel->info, d->ps_constants, PSYCH_D9_DRAW_PS_CONSTANTS);
    struct {
        float alpha_ref;
        int32_t alpha_func, fog_mode, pad0;
        float fog_color[4];
        float fog_start, fog_end, fog_density, pad1;
    } pixel_block;
    memset(&pixel_block, 0, sizeof pixel_block);
    pixel_block.alpha_func = rs[RS_ALPHATESTENABLE] ? (int32_t)rs[RS_ALPHAFUNC] : 8;
    pixel_block.alpha_ref = (float)(rs[RS_ALPHAREF] & 0xffu) / 255.0f;
    memcpy(stage_block(3, sizeof pixel_block), &pixel_block, sizeof pixel_block);
    upload_flow(4, plan->vertex->info);
    upload_flow(5, plan->pixel->info);
    if (!upload_staged()) return 1; /* skipped, and logged: the driver took no uniform data */
    mark = profile_mark(PROFILE_UNIFORMS, mark);
    /* The draw VAO is private. Keep its pointers while the same guest
     * buffer and layout are live, even when a shader disables a register. */
    const uint32_t input_mask = plan->vertex->inputs;
    for (uint32_t removed = draw_input_mask & ~input_mask; removed; removed &= removed - 1u)
        gl.glDisableVertexAttribArray((uint32_t)__builtin_ctz(removed));
    uint32_t array_buffer = 0;
    for (uint32_t inputs = input_mask; inputs; inputs &= inputs - 1u) {
        const uint32_t reg = (uint32_t)__builtin_ctz(inputs);
        const DrawInput *in = &plan->input[reg];
        if (draw_inputs[reg].handle != in->handle || draw_inputs[reg].offset != in->offset ||
            draw_inputs[reg].stride != in->stride || draw_inputs[reg].type != in->type) {
            if (in->buffer != array_buffer) {
                gl.glBindBuffer(GL_ARRAY_BUFFER, in->buffer);
                array_buffer = in->buffer;
            }
            if (in->type == 4u)
                gl.glVertexAttribPointer(reg, (int32_t)GL_BGRA, GL_UNSIGNED_BYTE, 1,
                                         (int32_t)in->stride, (const void *)(uintptr_t)in->offset);
            else
                gl.glVertexAttribPointer(reg, decl_type[in->type].components, decl_type[in->type].gl_type,
                                         decl_type[in->type].normalized, (int32_t)in->stride, (const void *)(uintptr_t)in->offset);
            draw_inputs[reg].handle = in->handle;
            draw_inputs[reg].offset = in->offset;
            draw_inputs[reg].stride = in->stride;
            draw_inputs[reg].type = in->type;
        }
        if (!(draw_input_mask & (1u << reg))) gl.glEnableVertexAttribArray(reg);
    }
    draw_input_mask = input_mask;
    if (array_buffer) gl.glBindBuffer(GL_ARRAY_BUFFER, 0);
    mark = profile_mark(PROFILE_INPUTS, mark);
    /* Sampler objects belong to the draw path. Texture binds still run for
     * each draw, since uploads can reset the bound texture on unit zero. */
    uint32_t active_unit = 0;
    for (uint32_t samplers = plan->pixel->samplers; samplers; samplers &= samplers - 1u) {
        const uint32_t s = (uint32_t)__builtin_ctz(samplers);
        const uint32_t *ss = d->sampler[s].state;
        static const uint32_t address[4] = {0, GL_REPEAT, GL_MIRRORED_REPEAT, GL_CLAMP_TO_EDGE};
        const uint32_t linear_min = ss[SS_MINFILTER] == 2u;
        const uint32_t min = ss[SS_MIPFILTER] == 0u ? GL_NEAREST + linear_min
                                                    : 0x2700u + linear_min + (ss[SS_MIPFILTER] == 2u ? 2u : 0u);
        const int cube = (plan->pixel->ps11 ? plan->cubes : plan->pixel->declared_cubes) >> s & 1u;
        DrawSamplerState *state = &draw_sampler_state[s];
        const uint32_t sampler = draw_samplers[s];
        const DrawSamplerState wanted = {
            address[ss[SS_ADDRESSU]], address[ss[SS_ADDRESSV]],
            cube ? address[ss[SS_ADDRESSW]] : state->wrap_r,
            min, GL_NEAREST + (ss[SS_MAGFILTER] == 2u),
            (ss[SS_MIPMAPLODBIAS] & 0x7fffffffu) ? ss[SS_MIPMAPLODBIAS] : 0u
        };
        if (!state->wrap_s) gl.glBindSampler(s, sampler);
        if (state->wrap_s != wanted.wrap_s) gl.glSamplerParameteri(sampler, GL_TEXTURE_WRAP_S, (int32_t)wanted.wrap_s);
        if (state->wrap_t != wanted.wrap_t) gl.glSamplerParameteri(sampler, GL_TEXTURE_WRAP_T, (int32_t)wanted.wrap_t);
        if (state->wrap_r != wanted.wrap_r) gl.glSamplerParameteri(sampler, 0x8072u /* GL_TEXTURE_WRAP_R */, (int32_t)wanted.wrap_r);
        if (state->mag != wanted.mag) gl.glSamplerParameteri(sampler, GL_TEXTURE_MAG_FILTER, (int32_t)wanted.mag);
        if (state->min != wanted.min) gl.glSamplerParameteri(sampler, GL_TEXTURE_MIN_FILTER, (int32_t)wanted.min);
        if (state->mip_bias != wanted.mip_bias) {
            float bias;
            memcpy(&bias, &wanted.mip_bias, sizeof bias);
            gl.glSamplerParameterf(sampler, 0x8501u /* GL_TEXTURE_LOD_BIAS */, bias);
        }
        *state = wanted;
        if (active_unit != s) {
            gl.glActiveTexture(GL_TEXTURE0 + s);
            active_unit = s;
        }
        gl.glBindTexture(cube ? 0x8513u /* GL_TEXTURE_CUBE_MAP */ : GL_TEXTURE_2D, plan->texture[s]);
    }
    if (active_unit) gl.glActiveTexture(GL_TEXTURE0);
    mark = profile_mark(PROFILE_TEXTURES, mark);
    draw_fixed_state(d, plan);
    mark = profile_mark(PROFILE_STATE, mark);
    if (plan->indices) {
        /* The buffer object is part of the private draw VAO. The host handle
         * changes even when OpenGL reuses a released buffer name. */
        if (draw_index_buffer != d->index_buffer) {
            gl.glBindBuffer(0x8893u /* GL_ELEMENT_ARRAY_BUFFER */, plan->indices);
            draw_index_buffer = d->index_buffer;
        }
        gl.glDrawElementsBaseVertex(d->primitive, (int32_t)plan->vertices, 0x1403u /* GL_UNSIGNED_SHORT */,
                                    (const void *)(uintptr_t)(2u * d->start_index), d->base_vertex);
    } else {
        gl.glDrawArrays(d->primitive, (int32_t)d->start_vertex, (int32_t)plan->vertices);
    }
    profile_mark(PROFILE_DRAW, mark);
    /* glGetError makes a threaded driver finish its queue: by default errors are checked once
     * per present (present_locked), which still stops the run at that frame. PSYNX_GL_CHECK_DRAWS=1
     * checks after every draw, to find the draw that failed. */
    if (check_gl_each_draw() && gl.glGetError()) return refuse("draw");
    return 1;
}
#endif

static uint32_t draw_entry(const PsychD9Draw *draw) {
    uint32_t result;
    DrawPlan plan;
    pthread_mutex_lock(&host_lock);
    if (!host_device) result = refuse("no device");
    else if (!draw) result = refuse("draw: no description");
    else if (!psych_d9_context_acquire()) result = refuse("context held by another thread");
    else if (!draw_check(draw, &plan)) result = 0;
#ifndef PSYCH_D3D9_NO_GPU
    else if (psych_d9_platform_has_gpu()) result = draw_gl(draw, &plan);
#endif
    else result = 1;
    pthread_mutex_unlock(&host_lock);
    return result;
}

/* ---- StretchRect ------------------------------------------------------------------------ */

/* Size and OpenGL texture of a colour target: 0 is the back buffer. Returns 0 when it is not one. */
static int color_target(uint32_t handle, uint32_t *width, uint32_t *height, uint32_t *name) {
    if (!handle) {
        *width = back_width;
        *height = back_height;
        *name = target_texture;
        return 1;
    }
    uint32_t kind = 0, detail = 0;
    return !psych_d9_resource_describe(resources, handle, &kind, width, height, &detail, name) && kind == PSYCH_D9_RGBA8_TARGET;
}

static int rect_inside(const uint32_t rect[4], uint32_t width, uint32_t height) {
    return rect[0] < rect[2] && rect[1] < rect[3] && rect[2] <= width && rect[3] <= height;
}

static uint32_t stretch_locked(uint32_t source, const uint32_t *source_rect, uint32_t dest, const uint32_t *dest_rect,
                               uint32_t filter) {
    uint32_t source_width, source_height, source_name, dest_width, dest_height, dest_name;
    if (!color_target(source, &source_width, &source_height, &source_name) || !color_target(dest, &dest_width, &dest_height, &dest_name))
        return refuse("stretch: not a colour target");
    if (source == dest) return refuse("stretch: source and destination are the same surface");
    if (!source_rect || !dest_rect || !rect_inside(source_rect, source_width, source_height) ||
        !rect_inside(dest_rect, dest_width, dest_height))
        return refuse("stretch: rectangle outside its surface");
    if (filter > 2u) return refuse("stretch: filter not implemented");
    if (!psych_d9_platform_has_gpu()) return 1;
    if (!blit_framebuffers[0]) gl.glGenFramebuffers(2, blit_framebuffers);
    gl.glBindFramebuffer(GL_READ_FRAMEBUFFER, blit_framebuffers[0]);
    gl.glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, source_name, 0);
    gl.glBindFramebuffer(GL_DRAW_FRAMEBUFFER, blit_framebuffers[1]);
    gl.glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, dest_name, 0);
    int failed = gl.glCheckFramebufferStatus(GL_READ_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE ||
                 gl.glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE;
    if (!failed) {
        draw_fixed_state_valid = 0;
        gl.glDisable(GL_SCISSOR_TEST);
        gl.glColorMask(1, 1, 1, 1);
        gl.glBlitFramebuffer((int32_t)source_rect[0], (int32_t)source_rect[1], (int32_t)source_rect[2], (int32_t)source_rect[3],
                             (int32_t)dest_rect[0], (int32_t)dest_rect[1], (int32_t)dest_rect[2], (int32_t)dest_rect[3],
                             GL_COLOR_BUFFER_BIT, filter == 2u ? GL_LINEAR : 0x2600u /* GL_NEAREST */);
        failed = gl.glGetError() != 0;
    }
    /* Drawing continues on the targets that were current. */
    if (!targets_set(current_color, current_depth)) return 0;
    if (failed) return refuse("stretch");
    return 1;
}

static uint32_t stretch_entry(uint32_t source, const uint32_t source_rect[4], uint32_t dest, const uint32_t dest_rect[4],
                              uint32_t filter) {
    uint32_t result;
    pthread_mutex_lock(&host_lock);
    calls_stretch++;
    if (!host_device) result = refuse("no device");
    else if (!psych_d9_context_acquire()) result = refuse("context held by another thread");
    else result = stretch_locked(source, source_rect, dest, dest_rect, filter);
    pthread_mutex_unlock(&host_lock);
    return result;
}

/* ---- requests -------------------------------------------------------------------------- */

static uint32_t window_request(unsigned op, uint32_t a, uint32_t b, const char *title) {
    int32_t value;
    switch (op) {
    case PSYCH_D9_OP_WINDOW_CREATE:
        if (host_window) return refuse("window already exists");
        host_window = psych_d9_window_create(title, a, b);
        if (!host_window) return refuse(psych_d9_platform_error());
        return host_window;
    case PSYCH_D9_OP_WINDOW_ALIVE:
        return psych_d9_window_alive(host_window);
    case PSYCH_D9_OP_WINDOW_DESTROY:
        if (host_device) {
            if (!psych_d9_context_acquire()) return refuse("context held by another thread");
            device_release();
        }
        if (!psych_d9_window_destroy(host_window)) return refuse("no window to destroy");
        host_window = 0;
        return 1;
    case PSYCH_D9_OP_INPUT_COUNT:
        value = psych_d9_input_count();
        return value < 0 ? refuse("controller subsystem") : (uint32_t)value + 1;
    default:
        value = psych_d9_window_input_focus(host_window);
        return value < 0 ? refuse("no window") : (uint32_t)value + 1;
    }
}

static uint32_t device_request(unsigned op, uint32_t a, uint32_t b) {
    switch (op) {
    case PSYCH_D9_OP_DEVICE_RELEASE:
        device_release();
        return host_window;
    case PSYCH_D9_OP_QUERY_CREATE: return query_create();
    case PSYCH_D9_OP_QUERY_RELEASE: return query_release(a);
    case PSYCH_D9_OP_QUERY_SUPPORT: return query_support();
    case PSYCH_D9_OP_QUERY_ISSUE: return query_issue(a, b);
    case PSYCH_D9_OP_TARGET_CREATE: return resource_create(PSYCH_D9_RGBA8_TARGET, a, b);
    case PSYCH_D9_OP_RESOURCE_RELEASE: return resource_release(a);
    case PSYCH_D9_OP_L8_CREATE: return resource_create(PSYCH_D9_L8_MANAGED, a, b);
    case PSYCH_D9_OP_L8_SET: return texel_set(a, b, 1);
    case PSYCH_D9_OP_ARGB_CREATE: return resource_create(PSYCH_D9_ARGB_MANAGED, a, b);
    case PSYCH_D9_OP_ARGB_SET: return texel_set(a, b, 0);
    case PSYCH_D9_OP_L8_MIP_CREATE: return resource_create(PSYCH_D9_L8_MIP, a, b);
    case PSYCH_D9_OP_CUBE_CREATE: return resource_create(PSYCH_D9_XRGB_CUBE, a, b);
    case PSYCH_D9_OP_BUFFER_CREATE: return buffer_create(a, b);
    case PSYCH_D9_OP_DXT1_CREATE: return resource_create(PSYCH_D9_DXT1_MANAGED, a, b);
    case PSYCH_D9_OP_DXT5_CREATE: return resource_create(PSYCH_D9_DXT5_MANAGED, a, b);
    case PSYCH_D9_OP_ARGB_IMAGE_CREATE: return resource_create(PSYCH_D9_ARGB_IMAGE, a, b);
    case PSYCH_D9_OP_DXT3_CREATE: return resource_create(PSYCH_D9_DXT3_MANAGED, a, b);
    case PSYCH_D9_OP_DXT1_CUBE_CREATE: return resource_create(PSYCH_D9_DXT1_CUBE, a, b);
    case PSYCH_D9_OP_DXT3_CUBE_CREATE: return resource_create(PSYCH_D9_DXT3_CUBE, a, b);
    case PSYCH_D9_OP_DXT5_CUBE_CREATE: return resource_create(PSYCH_D9_DXT5_CUBE, a, b);
    case PSYCH_D9_OP_SHADER_RELEASE: return shader_release(a);
    case PSYCH_D9_OP_DEPTH_CREATE: return resource_create(PSYCH_D9_DEPTH_STENCIL, a, b);
    case PSYCH_D9_OP_TARGETS_SET: return targets_set(a, b);
    case PSYCH_D9_OP_XRGB_IMAGE_CREATE: return resource_create(PSYCH_D9_XRGB_IMAGE, a, b);
    case PSYCH_D9_OP_ARGB_CUBE_CREATE: return resource_create(PSYCH_D9_ARGB_CUBE, a, b);
    case PSYCH_D9_OP_V8U8_CREATE: return resource_create(PSYCH_D9_V8U8, a, b);
    default: return refuse("unknown request");
    }
}

static uint32_t request_entry(unsigned op, uint32_t a, uint32_t b, const char *title) {
    uint32_t result;
    pthread_mutex_lock(&host_lock);
    calls_request[op & 63u]++;
    if (op >= PSYCH_D9_OP_WINDOW_CREATE && op <= PSYCH_D9_OP_INPUT_FOCUS) {
        result = window_request(op, a, b, title);
    } else if (op == PSYCH_D9_OP_DEVICE_CREATE) {
        result = device_create(a, b);
    } else if (!host_device) {
        result = refuse("no device");
    } else if (!psych_d9_context_acquire()) {
        result = refuse("context held by another thread");
    } else {
        result = device_request(op, a, b);
    }
    pthread_mutex_unlock(&host_lock);
    return result;
}

static uint32_t transfer_entry(unsigned op, uint32_t handle, uint32_t part, const void *data, size_t size) {
    uint32_t result;
    pthread_mutex_lock(&host_lock);
    calls_transfer++;
    const double began = profile_mark(PROFILE_COUNT, 0.0);
    if (!host_device || !data || !size) {
        result = refuse("transfer needs a device and data");
    } else if (!psych_d9_context_acquire()) {
        result = refuse("context held by another thread");
    } else if (op == PSYCH_D9_OP_SHADER_CREATE && size <= PSYCH_D9_SHADER_BYTES) {
        result = shader_create(data, size);
    } else if (op == PSYCH_D9_OP_TEXTURE_UPLOAD && size <= PSYCH_D9_TEXTURE_BYTES) {
        result = resource_result(psych_d9_resource_upload_level(resources, handle, part, data, size, PSYCH_D9_VERIFY_UPLOAD_KIND), 1);
    } else if (op == PSYCH_D9_OP_CUBE_UPLOAD && size <= PSYCH_D9_CUBE_FACE_BYTES) {
        result = resource_result(psych_d9_resource_upload_cube(resources, handle, part, data, size, PSYCH_D9_VERIFY_UPLOAD_KIND), 1);
    } else if (op == PSYCH_D9_OP_BUFFER_UPLOAD && size <= PSYCH_D9_BUFFER_BYTES) {
        result = resource_result(psych_d9_resource_upload_buffer(resources, handle, part, data, size, PSYCH_D9_VERIFY_UPLOAD_KIND), 1);
    } else {
        result = refuse("unknown transfer or payload too large");
    }
    profile_mark(PROFILE_UPLOAD, began);
    pthread_mutex_unlock(&host_lock);
    return result;
}

void psych_d9_host_thread_leave(void) {
    pthread_mutex_lock(&host_lock);
    if (host_device) psych_d9_context_leave();
    pthread_mutex_unlock(&host_lock);
}

/* ---- render thread (PSYNX_RENDER_THREAD=1) ---------------------------------------------- */

/* With PSYNX_RENDER_THREAD=1 (decided when the device is made; GPU platforms only) one thread of
 * its own holds the OpenGL context and runs every host call that touches it, in the order the game
 * makes them, so the driver's work leaves the game's core. The calls that answer only "done" (draw,
 * clear, stretch, render-target set, resource release, query issue, buffer re-upload, present) run
 * there without the game waiting; every other call waits for its answer. The game runs at most
 * about one frame ahead: a present waits until the previous one has been shown.
 *
 * A call that ran without waiting and failed (a refused draw, a GL error found at a present) makes
 * every later call fail with its reason, and nothing more is run: the run stops at the game's next
 * host call rather than at the failed one. Without the variable everything runs on the calling
 * thread as before. */
#include "../guest/host_thread.h"

#define RENDER_COMMANDS 4096u
#define RENDER_ARENA (24u << 20)
typedef uint32_t (*RenderRun)(const void *args);
typedef struct {
    uint32_t result;
    int done;
    int teardown;
} RenderReply;
static struct {
    RenderRun run;
    const void *args;  /* in the arena (calls that do not wait) or the caller's (calls that wait) */
    size_t bytes;      /* arena bytes the arguments take, padding included */
    RenderReply *reply;
} render_ring[RENDER_COMMANDS];
static unsigned char *render_arena;
static size_t render_arena_head, render_arena_used;
static uint64_t render_issued, render_done, render_last_present;
/* The render thread is in pthread_cond_wait on render_wake (set and cleared under render_lock):
 * only then does a new command need the signal. Before it sleeps, it watches render_issued for a
 * short while (RENDER_SPIN_MS): the game posts its commands a few microseconds apart, and a
 * sleep and wake per command is a system call and a thread switch each on the console. */
static int render_sleeping;
#define RENDER_SPIN_MS 0.05
static unsigned render_space_waiters;
static int render_mode = -1, render_failed;
static char render_error[256];
static pthread_t render_thread;
static pthread_mutex_t render_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t render_wake = PTHREAD_COND_INITIALIZER, render_progress = PTHREAD_COND_INITIALIZER;
/* With render_lock held: 1 when a command arrived while spinning (the lock is held again). */
static int render_spin(void) {
    const uint64_t done = render_done;
    pthread_mutex_unlock(&render_lock);
    const double until = host_milliseconds() + RENDER_SPIN_MS;
    int arrived = 0;
    for (unsigned i = 0; !arrived; i++) {
        arrived = __atomic_load_n(&render_issued, __ATOMIC_ACQUIRE) != done;
        if (!arrived && (i & 63u) == 63u && host_milliseconds() >= until) break;
#if defined(__aarch64__)
        __asm__ volatile("yield");
#elif defined(__x86_64__) || defined(__i386__)
        __builtin_ia32_pause();
#endif
    }
    pthread_mutex_lock(&render_lock);
    return arrived || render_done != render_issued;
}

#ifndef PSYCH_D3D9_NO_GPU
#include "d3d9_warmup.h"
#define STARTUP_PROGRAM_COUNT (sizeof startup_programs / sizeof startup_programs[0])

/* The programs prepared ahead of use: the pairs of d3d9_warmup.h (seen over the game's levels),
 * then every programmable pair this console has made before, which program_for appends to
 * PSYNX_SHADER_CACHE_DIR/programs-1.txt the first time it links one (the Switch entry sets the
 * folder, next to the shader cache). With the shader cache, each is read back instead of
 * compiled, so the whole list is ready before the game's first frame (warmup_finish). At most
 * WARM_LIMIT: room stays in the program table for fixed-function and new pairs. */
typedef struct {
    uint32_t vertex, pixel, cubes;
    uint64_t vertex_hash, pixel_hash;
} WarmPair;
#define WARM_LIMIT (PROGRAM_LIMIT * 3u / 4u)
static WarmPair *warm_pairs;
static size_t warm_count, warm_capacity;
static int warm_ready;
static FILE *warm_file;

static int warm_known(uint64_t vertex_hash, uint64_t pixel_hash, uint32_t cubes) {
    for (size_t i = 0; i < warm_count; i++)
        if (warm_pairs[i].vertex_hash == vertex_hash && warm_pairs[i].pixel_hash == pixel_hash && warm_pairs[i].cubes == cubes)
            return 1;
    return 0;
}

static int warm_add(const WarmPair *pair) {
    if (warm_known(pair->vertex_hash, pair->pixel_hash, pair->cubes)) return 1;
    if (warm_count == warm_capacity) {
        const size_t capacity = warm_capacity ? warm_capacity * 2u : 256u;
        WarmPair *bigger = realloc(warm_pairs, capacity * sizeof *bigger);
        if (!bigger) return 0;
        warm_pairs = bigger;
        warm_capacity = capacity;
    }
    warm_pairs[warm_count++] = *pair;
    return 1;
}

/* Builds the list once (render worker, or the game's thread without it). */
static void warm_prepare(void) {
    if (warm_ready) return;
    warm_ready = 1;
    for (size_t i = 0; i < STARTUP_PROGRAM_COUNT; i++) {
        const WarmPair pair = {startup_programs[i].vertex, startup_programs[i].pixel, startup_programs[i].cubes,
                               startup_programs[i].vertex_hash, startup_programs[i].pixel_hash};
        warm_add(&pair);
    }
    const char *folder = getenv("PSYNX_SHADER_CACHE_DIR");
    if (!folder || !*folder) return;
    char path[1024];
    if (snprintf(path, sizeof path, "%s/programs-1.txt", folder) >= (int)sizeof path) return;
    size_t learned = 0;
    FILE *file = fopen(path, "r");
    if (file) {
        char line[160];
        while (fgets(line, sizeof line, file)) {
            unsigned vertex, pixel, cubes;
            unsigned long long vertex_hash, pixel_hash;
            if (sscanf(line, "pair %u %llx %u %llx %u", &vertex, &vertex_hash, &pixel, &pixel_hash, &cubes) != 5) continue;
            const WarmPair pair = {vertex, pixel, cubes, vertex_hash, pixel_hash};
            const size_t before = warm_count;
            if (!warm_add(&pair)) break;
            learned += warm_count > before;
        }
        fclose(file);
    }
    warm_file = fopen(path, "a");
    fprintf(stderr, "shaders: %u programs to prepare (%u from earlier play on this console)%s\n", (unsigned)warm_count, (unsigned)learned,
            warm_file ? "" : "; new ones cannot be recorded");
}

static void warm_learn(const HostStage *vertex, const HostStage *pixel, uint32_t cubes) {
    warm_prepare();
    if (!warm_file || warm_known(vertex->bytecode_hash, pixel->bytecode_hash, cubes)) return;
    const WarmPair pair = {vertex->handle, pixel->handle, cubes, vertex->bytecode_hash, pixel->bytecode_hash};
    if (!warm_add(&pair)) return;
    fprintf(warm_file, "pair %u %016llx %u %016llx %u\n", (unsigned)vertex->handle, (unsigned long long)vertex->bytecode_hash,
            (unsigned)pixel->handle, (unsigned long long)pixel->bytecode_hash, (unsigned)cubes);
    fflush(warm_file);
}

static size_t warm_total(void) {
    warm_prepare();
    return warm_count < WARM_LIMIT ? warm_count : WARM_LIMIT;
}

/* Only the render worker accesses this cursor. Once the observed 514-stage library
 * has loaded, the game spends several seconds reading sound banks before its first
 * present. Use idle queue time to compile one real pair, then service queued work.
 * The list is longer than that time (pairs of every level seen, hardware 2026-11-29: each first
 * use cost about 80 ms of a frame), so warm-up goes on whenever the game has not presented for
 * WARMUP_GAP_MS (a level load or another pause): a compile then delays nothing on screen. */
static size_t warmup_cursor;
#define WARMUP_GAP_MS 250.0
#endif
/* When the render thread last finished a present (render thread only): warm-up waits for a pause. */
static double render_presented_ms;
#ifndef PSYCH_D3D9_NO_GPU
#define STARTUP_STAGE_COUNT 514u

static int warmup_program(size_t index) {
    int ok = 1;
    pthread_mutex_lock(&host_lock);
    const WarmPair pair = warm_pairs[index];
    HostStage *v = stage_find(pair.vertex);
    HostStage *p = stage_find(pair.pixel);
    if (host_device && v && p && v->bytecode_hash == pair.vertex_hash &&
        p->bytecode_hash == pair.pixel_hash && psych_d9_context_acquire()) {
        if (gl.glGetError()) {
            /* Attribute errors from preceding game work before issuing speculative GL. */
            ok = 0;
        } else if (!program_for(v, p, pair.cubes)) {
            fprintf(stderr, "graphics: shader warmup stopped: %s\n", host_error);
            warmup_cursor = warm_total();
            /* program_for publishes only a successful link. Leave the real draw
             * free to retry, as on the lazy path. */
            /* GL provides a finite set of error flags. A persistently lost context
             * must not leave the worker spinning here. */
            for (unsigned i = 0; i < 8; ++i) {
                if (!gl.glGetError()) break;
                if (i == 7) ok = 0;
            }
        }
    }
    pthread_mutex_unlock(&host_lock);
    return ok;
}
#endif

#ifndef PSYCH_D3D9_NO_GPU
/* Before the game's first frame (present_entry, on the thread that holds OpenGL): every listed
 * program not yet prepared is made now, so none is compiled while the game is being played.
 * From the shader cache this takes a moment; with an empty cache (the first start) it compiles. */
static void warmup_finish(void) {
    if (next_stage != STARTUP_STAGE_COUNT + 1) return; /* not the shader set the list was made for */
    const size_t total = warm_total();
    if (warmup_cursor >= total) return;
    PsynxShaderStoreStats before, after;
    psynx_shader_store_stats(&before);
    const size_t first = warmup_cursor;
    const uint32_t linked_before = programs_linked;
    const double began = host_milliseconds();
    while (warmup_cursor < total) {
        if (!warmup_program(warmup_cursor++)) {
            fprintf(stderr, "shaders: preparing stopped at an OpenGL error\n");
            break;
        }
    }
    psynx_shader_store_stats(&after);
    fprintf(stderr, "shaders: %u programs prepared before the first frame in %.0f ms (%u linked; shader cache: %u found, %u added)\n",
            (unsigned)(total - first), host_milliseconds() - began, programs_linked - linked_before, after.found - before.found,
            after.added - before.added);
    psynx_shader_store_sync();
}
#endif

static void *render_main(void *unused) {
    (void)unused;
#ifdef __SWITCH__
    host_thread_core(0); /* the game runs on core 1, the sound output on core 2 */
#endif
    pthread_mutex_lock(&render_lock);
    for (;;) {
        while (render_done == render_issued) {
#ifndef PSYCH_D3D9_NO_GPU
            const int warmup_left = !render_failed && next_stage == STARTUP_STAGE_COUNT + 1 &&
                warmup_cursor < warm_total();
            const double paused = render_last_present ? host_milliseconds() - render_presented_ms : WARMUP_GAP_MS;
            if (warmup_left && paused >= WARMUP_GAP_MS) {
                pthread_mutex_unlock(&render_lock);
                const int ok = warmup_program(warmup_cursor++);
                pthread_mutex_lock(&render_lock);
                if (!ok) {
                    render_failed = 1;
                    snprintf(render_error, sizeof render_error, "OpenGL error during startup");
                    pthread_cond_broadcast(&render_progress);
                }
                continue;
            }
            const double began = host_milliseconds();
            if (warmup_left) {
                /* Wake when the pause would be long enough, unless work comes first. */
                struct timespec until;
                clock_gettime(CLOCK_REALTIME, &until);
                const double wait_ms = WARMUP_GAP_MS - paused + 1.0;
                const long long ns = (long long)until.tv_nsec + (long long)(wait_ms * 1e6);
                until.tv_sec += (time_t)(ns / 1000000000LL);
                until.tv_nsec = (long)(ns % 1000000000LL);
                render_sleeping = 1;
                pthread_cond_timedwait(&render_wake, &render_lock, &until);
                render_sleeping = 0;
            } else if (!render_spin()) {
                render_sleeping = 1;
                pthread_cond_wait(&render_wake, &render_lock);
                render_sleeping = 0;
            }
            split_add(&split_render_idle_us, host_milliseconds() - began);
        }
#else
            const double began = host_milliseconds();
            if (!render_spin()) {
                render_sleeping = 1;
                pthread_cond_wait(&render_wake, &render_lock);
                render_sleeping = 0;
            }
            split_add(&split_render_idle_us, host_milliseconds() - began);
        }
#endif
        const unsigned slot = (unsigned)(render_done % RENDER_COMMANDS);
        RenderReply *reply = render_ring[slot].reply;
        const int run_command = !render_failed || (reply && reply->teardown);
        pthread_mutex_unlock(&render_lock);
        uint32_t result = 0;
        if (run_command) result = render_ring[slot].run(render_ring[slot].args);
        pthread_mutex_lock(&render_lock);
        const int failed_now = !result && !reply && !render_failed;
        if (failed_now) {
            render_failed = 1;
            snprintf(render_error, sizeof render_error, "%s", host_error ? host_error : "render thread call refused");
        }
        if (reply) {
            reply->result = result;
            reply->done = 1;
        }
        render_arena_used -= render_ring[slot].bytes;
        render_done++;
        /* Most commands are asynchronous draws. A producer waiting for a
         * reply or the previous present has no work until that command ends. */
        if (reply || render_done == render_last_present || render_space_waiters || failed_now)
            pthread_cond_broadcast(&render_progress);
    }
    return NULL;
}

static int render_on(void) {
    return render_mode > 0;
}

/* The caller holds render_lock. A synchronous result lives with its waiting
 * caller, so it survives reuse of the command's ring slot. */
static int render_queue(RenderRun run, const void *args, size_t size,
                        const void *payload, size_t payload_size, RenderReply *reply, int present) {
    const size_t padded = (size + payload_size + 15u) & ~(size_t)15u;
    size_t at, bytes;
    for (;;) {
        /* Stop all game work after a failure. The context owner must still
         * process window teardown after retiring the abandoned work. */
        if (render_failed && !(reply && reply->teardown)) return 0;
        at = render_arena_head;
        bytes = padded;
        /* Leave a gap at the tail when the copied payload must wrap. The
         * gap is retired together with the command that uses the space. */
        if (at + padded > RENDER_ARENA) {
            bytes += RENDER_ARENA - at;
            at = 0;
        }
        const int full = render_arena_used + bytes > RENDER_ARENA ||
                         render_issued - render_done >= RENDER_COMMANDS;
        if (!full && (!present || render_done >= render_last_present)) break;
        if (full) ++render_space_waiters;
        const double began = host_milliseconds();
        pthread_cond_wait(&render_progress, &render_lock);
        split_add(&split_wait_us, host_milliseconds() - began);
        split_add(&frame_wait_us, host_milliseconds() - began);
        if (full) --render_space_waiters;
    }
    if (size) {
        memcpy(render_arena + at, args, size);
        if (payload_size) memcpy(render_arena + at + size, payload, payload_size);
        render_arena_head = at + padded;
        render_arena_used += bytes;
    }
    const int wake = render_sleeping;
    const unsigned slot = (unsigned)(render_issued % RENDER_COMMANDS);
    render_ring[slot].run = run;
    render_ring[slot].args = size ? render_arena + at : args;
    render_ring[slot].bytes = bytes;
    render_ring[slot].reply = reply;
    __atomic_store_n(&render_issued, render_issued + 1, __ATOMIC_RELEASE); /* read without the lock by render_spin */
    if (present) render_last_present = render_issued;
    if (wake) pthread_cond_signal(&render_wake);
    return 1;
}

static uint32_t render_wait(RenderRun run, const void *args, int teardown) {
    RenderReply reply = {.teardown = teardown};
    pthread_mutex_lock(&render_lock);
    if (!render_queue(run, args, 0, NULL, 0, &reply, 0)) {
        pthread_mutex_unlock(&render_lock);
        return refuse(render_error);
    }
    const double began = host_milliseconds();
    while (!reply.done) pthread_cond_wait(&render_progress, &render_lock);
    split_add(&split_wait_us, host_milliseconds() - began);
    split_add(&frame_wait_us, host_milliseconds() - began);
    if (!reply.result && render_failed && !teardown) host_error = render_error;
    pthread_mutex_unlock(&render_lock);
    return reply.result;
}

static uint32_t render_post(RenderRun run, const void *args, size_t size) {
    pthread_mutex_lock(&render_lock);
    const int queued = render_queue(run, args, size, NULL, 0, NULL, 0);
    pthread_mutex_unlock(&render_lock);
    return queued ? 1u : refuse(render_error);
}

/* Decided once, when the device is made (on the calling thread, before any call is queued). */
static void render_decide(void) {
    if (render_mode >= 0) return;
    const char *wanted = getenv("PSYNX_RENDER_THREAD");
    render_mode = 0;
    if (!wanted || *wanted != '1' || !psych_d9_platform_has_gpu()) return;
    render_arena = malloc(RENDER_ARENA);
    if (!render_arena) return;
    /* The driver compiles shaders on this thread: a stack as deep as a main thread's. */
    pthread_attr_t attribute;
    pthread_attr_init(&attribute);
    pthread_attr_setstacksize(&attribute, 8u << 20);
    const int failed = host_thread_create(&render_thread, &attribute, render_main, NULL);
    pthread_attr_destroy(&attribute);
    if (failed) { free(render_arena); render_arena = NULL; return; }
    render_mode = 1;
    fprintf(stderr, "d3d9 host: render thread on\n");
}

typedef struct { uint32_t flags, color; float depth; uint32_t stencil, x, y, width, height; } ClearArgs;
static uint32_t clear_run(const void *p) {
    const ClearArgs *a = p;
    return clear_entry(a->flags, a->color, a->depth, a->stencil, a->x, a->y, a->width, a->height);
}
uint32_t psych_d9_host_clear(uint32_t flags, uint32_t color, float depth, uint32_t stencil,
                             uint32_t x, uint32_t y, uint32_t width, uint32_t height) {
    const ClearArgs a = {flags, color, depth, stencil, x, y, width, height};
    return render_on() ? render_post(clear_run, &a, sizeof a) : clear_run(&a);
}

typedef struct { uint32_t handle, flush, *samples; int result; } QueryArgs;
static uint32_t query_data_run(const void *p) {
    QueryArgs *a = (QueryArgs *)p;
    a->result = query_data_entry(a->handle, a->flush, a->samples);
    return 1;
}
int psych_d9_host_query_data(uint32_t handle, uint32_t flush, uint32_t *samples) {
    QueryArgs a = {handle, flush, samples, -1};
    if (!render_on()) return query_data_entry(handle, flush, samples);
    if (!render_wait(query_data_run, &a, 0)) return -1;
    return a.result;
}

static uint32_t draw_run(const void *p) {
    return draw_entry(p);
}
uint32_t psych_d9_host_draw(const PsychD9Draw *draw) {
    if (!draw || !render_on()) return draw_entry(draw);
    return render_post(draw_run, draw, sizeof *draw);
}

typedef struct { uint32_t source, source_rect[4], dest, dest_rect[4], filter; } StretchArgs;
static uint32_t stretch_run(const void *p) {
    const StretchArgs *a = p;
    return stretch_entry(a->source, a->source_rect, a->dest, a->dest_rect, a->filter);
}
uint32_t psych_d9_host_stretch(uint32_t source, const uint32_t source_rect[4], uint32_t dest, const uint32_t dest_rect[4],
                               uint32_t filter) {
    StretchArgs a = {source, {0}, dest, {0}, filter};
    memcpy(a.source_rect, source_rect, sizeof a.source_rect);
    memcpy(a.dest_rect, dest_rect, sizeof a.dest_rect);
    return render_on() ? render_post(stretch_run, &a, sizeof a) : stretch_run(&a);
}

typedef struct { unsigned op; uint32_t a, b; const char *title; } RequestArgs;
static uint32_t request_run(const void *p) {
    const RequestArgs *a = p;
    return request_entry(a->op, a->a, a->b, a->title);
}
uint32_t psych_d9_host_request(unsigned op, uint32_t a, uint32_t b, const char *title) {
    const RequestArgs args = {op, a, b, title};
    if (op == PSYCH_D9_OP_DEVICE_CREATE) render_decide();
    if (!render_on()) return request_entry(op, a, b, title);
    /* The window's own calls stay on the game's thread (they touch no OpenGL), except the one
     * that also releases the device. */
    if (op >= PSYCH_D9_OP_WINDOW_CREATE && op <= PSYCH_D9_OP_INPUT_FOCUS && op != PSYCH_D9_OP_WINDOW_DESTROY)
        return request_entry(op, a, b, title);
    if (op == PSYCH_D9_OP_TARGETS_SET || op == PSYCH_D9_OP_RESOURCE_RELEASE || op == PSYCH_D9_OP_QUERY_ISSUE)
        return render_post(request_run, &args, sizeof args);
    return render_wait(request_run, &args, op == PSYCH_D9_OP_WINDOW_DESTROY);
}

typedef struct { unsigned op; uint32_t handle, part; const void *data; size_t size; } TransferArgs;
static uint32_t transfer_run(const void *p) {
    const TransferArgs *a = p;
    /* A queued buffer upload stores its bytes directly after these arguments. */
    return transfer_entry(a->op, a->handle, a->part, a->data ? a->data : (const void *)(a + 1), a->size);
}
uint32_t psych_d9_host_transfer(unsigned op, uint32_t handle, uint32_t part, const void *data, size_t size) {
    if (!render_on()) return transfer_entry(op, handle, part, data, size);
    if (op == PSYCH_D9_OP_BUFFER_UPLOAD && data && size && size <= PSYCH_D9_BUFFER_BYTES) {
        const TransferArgs a = {op, handle, part, NULL, size};
        pthread_mutex_lock(&render_lock);
        const int queued = render_queue(transfer_run, &a, sizeof a, data, size, NULL, 0);
        pthread_mutex_unlock(&render_lock);
        return queued ? 1u : refuse(render_error);
    }
    const TransferArgs a = {op, handle, part, data, size};
    return render_wait(transfer_run, &a, 0);
}

#ifndef __SWITCH__
/* Desktop diagnostics on the game's thread, at each present it issues:
 * - PSYNX_PRESENT_DELAY_MS=N waits N ms, so the desktop runs at console-like frame times (with
 *   PSYNX_REAL_CLOCK=1 the game then sees long frames, as on the console);
 * - with PSYNX_PRESENT_LOG=N, every N presents: the game thread's own CPU time per frame;
 * - PSYNX_CPU_PROFILE=FILE: where the game thread spends its CPU time (cpu_sampler.c). */
void psych_cpu_sampler_tick(void); /* cpu_sampler.c: PSYNX_CPU_PROFILE */
static void present_diagnostics(void) {
    psych_cpu_sampler_tick();
    static int delay_ms = -1;
    static uint32_t interval;
    static double cpu_before;
    if (delay_ms < 0) {
        const char *d = getenv("PSYNX_PRESENT_DELAY_MS");
        const char *e = getenv("PSYNX_PRESENT_LOG");
        delay_ms = d ? atoi(d) : 0;
        interval = e ? (uint32_t)strtoul(e, NULL, 10) : 0u;
    }
    if (delay_ms > 0) {
        const struct timespec wait = {delay_ms / 1000, (long)(delay_ms % 1000) * 1000000L};
        nanosleep(&wait, NULL);
    }
    if (interval && issued_frames % interval == 0) {
        struct timespec cpu;
        clock_gettime(CLOCK_THREAD_CPUTIME_ID, &cpu);
        const double now = (double)cpu.tv_sec * 1000.0 + (double)cpu.tv_nsec / 1e6;
        if (cpu_before > 0.0)
            fprintf(stderr, "game thread: %.2f ms CPU per frame over frames %u-%u\n", (now - cpu_before) / interval,
                    issued_frames - interval, issued_frames);
        cpu_before = now;
    }
}
#endif
static uint32_t present_run(const void *unused) {
    (void)unused;
    const uint32_t result = present_entry();
    render_presented_ms = host_milliseconds();
    return result;
}
/* The game's import calls since the last call (runtime/guest/cpp_startup_fixture.h); absent in
 * builds without the guest runtime. */
__attribute__((weak)) void psynx_host_calls_take(char *out, size_t size);

/* One line for every frame of the game's thread over 100 ms (with PSYNX_PRESENT_LOG, so on every
 * Switch run): where the time went. The game thread's own CPU, its waits on the render thread,
 * the shaders and programs the render thread made meanwhile, and the import calls (their total
 * and the slowest, with its file). Hardware 2026-11-29 showed freezes of about a second with no
 * shader work that the minute lines could not explain. */
static void present_stutter(void) {
    static double last_wall = -1.0, last_cpu = -1.0, last_shader_ms, last_link_ms;
    static uint32_t last_compiled, last_linked;
    static int on = -1;
    /* The CPU time is the presenting thread's: a loading screen presented from another of the
     * game's threads (hardware 2026-12-04: -12,168 ms, then +48,468 ms) has no difference to show. */
    static pthread_t last_thread;
    static int last_thread_set;
    if (on < 0) on = getenv("PSYNX_PRESENT_LOG") != NULL;
    const double wall = host_milliseconds(), cpu = host_thread_cpu_ms();
    const pthread_t thread = pthread_self();
    const int same_thread = last_thread_set && pthread_equal(thread, last_thread);
    double shader_ms, link_ms;
    __atomic_load(&shader_milliseconds, &shader_ms, __ATOMIC_RELAXED);
    __atomic_load(&link_milliseconds, &link_ms, __ATOMIC_RELAXED);
    const uint32_t compiled = __atomic_load_n(&shaders_compiled, __ATOMIC_RELAXED);
    const uint32_t linked = __atomic_load_n(&programs_linked, __ATOMIC_RELAXED);
    const double wait = split_take(&frame_wait_us);
    char calls[192] = "";
    if (psynx_host_calls_take) psynx_host_calls_take(calls, sizeof calls);
    if (on && last_wall >= 0.0 && wall - last_wall > 100.0) {
        char game_cpu[48];
        if (same_thread && cpu >= 0.0 && last_cpu >= 0.0) snprintf(game_cpu, sizeof game_cpu, "%.0f ms CPU", cpu - last_cpu);
        else snprintf(game_cpu, sizeof game_cpu, "CPU unknown (another thread presented)");
        fprintf(stderr, "stutter at present %u: %.0f ms; game thread %s, %.0f ms waiting for drawing; "
                "render thread compiled %u shaders (%.0f ms) and linked %u programs (%.0f ms); %s\n",
                issued_frames, wall - last_wall, game_cpu, wait,
                compiled - last_compiled, shader_ms - last_shader_ms, linked - last_linked, link_ms - last_link_ms, calls);
    }
    last_thread = thread;
    last_thread_set = 1;
    last_wall = wall;
    last_cpu = cpu;
    last_shader_ms = shader_ms;
    last_link_ms = link_ms;
    last_compiled = compiled;
    last_linked = linked;
}

#ifdef PSYNX_PGO_TRAINING
/* The profile-guided training build (tools/pipeline/arm64_audit.py pgo_flags): the counts are
 * written every five minutes as well as at exit, on the game's thread between two frames, so a
 * session that ends without a clean exit still leaves most of them (every five minutes: about
 * 3,000 files, a pause each time). libgcov adds each write to
 * the files already there; the reset keeps counts from being written twice. */
void __gcov_dump(void);
void __gcov_reset(void);
__attribute__((weak)) unsigned psychonauts_pgo_files(void); /* runtime/switch/switch_main.c */
static void pgo_write_counts(void) {
    static double last = -1.0, every = -1.0;
    if (every < 0.0) {
        every = 300000.0;
#ifndef __SWITCH__
        /* PSYNX_PGO_EVERY_MS (desktop training runs, which end at a time limit): a shorter period. */
        const char *e = getenv("PSYNX_PGO_EVERY_MS");
        if (e && atof(e) > 0.0) every = atof(e);
#endif
    }
    const double now = host_milliseconds();
    if (last < 0.0) last = now;
    if (now - last < every) return;
    last = now;
    __gcov_dump();
    __gcov_reset();
    fprintf(stderr, "pgo: counts written in %.0f ms (%u files)\n", host_milliseconds() - now,
            psychonauts_pgo_files ? psychonauts_pgo_files() : 0u);
}
#endif

uint32_t psych_d9_host_present(void) {
    uint32_t result;
    if (render_on()) {
        /* At most about one frame ahead: wait until the previous present has been shown. */
        pthread_mutex_lock(&render_lock);
        const int queued = render_queue(present_run, NULL, 0, NULL, 0, NULL, 1);
        pthread_mutex_unlock(&render_lock);
        result = queued ? 1u : refuse(render_error);
    } else {
        result = present_entry();
    }
    if (result) issued_frames++;
    const double game_cpu = host_thread_cpu_ms();
    __atomic_store_n(&split_game_cpu_us, game_cpu >= 0.0 ? (uint64_t)(game_cpu * 1000.0) : UINT64_MAX, __ATOMIC_RELAXED);
    present_stutter();
#ifdef PSYNX_PGO_TRAINING
    pgo_write_counts();
#endif
#ifndef __SWITCH__
    present_diagnostics();
#endif
    psych_d9_window_pump();
    return result;
}
