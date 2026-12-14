/* Test program for the in-process graphics host (runtime/d3d9/d3d9_host.c).
 *
 *   probe                 run the request checks; prints "passed gpu=0|1"
 *   probe --glsl FILE     print the OpenGL GLSL for the shader bytecode in FILE (GPU build only)
 */
#define _POSIX_C_SOURCE 200809L
#include "d3d9_host.h"
#include <time.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef PSYCH_D3D9_NO_GPU
#include "d3d9_shader_glsl.h"
#endif

#define CHECK(condition)                                                                   \
    do {                                                                                   \
        if (!(condition)) {                                                                \
            fprintf(stderr, "line %d: %s (host: %s)\n", __LINE__, #condition, psych_d9_host_error()); \
            return 91;                                                                     \
        }                                                                                  \
    } while (0)

static const uint32_t vertex_shader[] = {0xfffe0200, 0x0200001f, 0x80000000, 0x900f0000,
                                         0x02000001, 0xc00f0000, 0x90e40000, 0xffff};
static const uint32_t pixel_shader[] = {0xffff0200, 0x02000001, 0x800f0800, 0xa0e40000, 0xffff};
static const uint32_t not_a_shader[] = {0xffff0300, 0xffff};

/* Drawing: shaders of the form the game's first draw uses, written for this test.
 *   vs_2_0: dcl_position v0, dcl_color v2, dcl_texcoord v3; oPos = v0, oD0 = v2, oT0 = v3
 *   ps_1_1: tex t0; r0 = v0 * t0 */
static const uint32_t draw_vs[] = {0xfffe0200, 0x0200001f, 0x80000000, 0x900f0000, 0x0200001f, 0x8000000a, 0x900f0002,
                                   0x0200001f, 0x80000005, 0x900f0003, 0x02000001, 0xc00f0000, 0x90e40000,
                                   0x02000001, 0xd00f0000, 0x90e40002, 0x02000001, 0xe00f0000, 0x90e40003, 0xffff};
static const uint32_t draw_ps[] = {0xffff0101, 0x00000042, 0xb00f0000, 0x00000005, 0x800f0000, 0x90e40000, 0xb0e40000, 0xffff};

typedef struct {
    float x, y, z;
    uint32_t color;
    float u, v;
} DrawVertex;

/* Device defaults for the states drawing reads. */
static void draw_defaults(PsychD9Draw *d) {
    memset(d, 0, sizeof *d);
    d->render_state[8] = 3;    /* FILLMODE solid */
    d->render_state[9] = 2;    /* SHADEMODE Gouraud */
    d->render_state[23] = 4;   /* ZFUNC less-equal */
    d->render_state[22] = 1;   /* CULLMODE none */
    d->render_state[25] = 8;   /* ALPHAFUNC always */
    d->render_state[19] = 2;   /* SRCBLEND one */
    d->render_state[20] = 1;   /* DESTBLEND zero */
    d->render_state[171] = 1;  /* BLENDOP add */
    d->render_state[168] = 15; /* COLORWRITEENABLE */
    d->viewport[2] = 640;
    d->viewport[3] = 480;
    d->viewport[5] = 0x3f800000u;
    static const uint8_t elements[3][8] = {{0, 0, 0, 0, 2, 0, 0, 0}, {0, 0, 12, 0, 4, 0, 10, 0}, {0, 0, 16, 0, 1, 0, 5, 0}};
    d->elements = 3;
    memcpy(d->element, elements, sizeof elements);
    d->stream[0].stride = sizeof(DrawVertex);
    d->sampler[0].state[1] = d->sampler[0].state[2] = 3; /* clamp */
    d->sampler[0].state[5] = d->sampler[0].state[6] = 1; /* point */
}

/* Leaves frame 1 presented: a 2x2 texture (red, green / blue, white) over the whole target,
 * times a yellow vertex colour, and of two black triangles in the top half only the one that is
 * clockwise on screen (right), because the cull mode is the default counter-clockwise. */
static int late_resource_checks(void) {
    const uint32_t signed_uv = psych_d9_host_request(PSYCH_D9_OP_V8U8_CREATE, 128, 128 | (3u << 16), NULL);
    CHECK(signed_uv);
    unsigned char uv[128 * 128 * 2];
    for (unsigned i = 0; i < sizeof uv; ++i) uv[i] = (unsigned char)(i + 128);
    CHECK(psych_d9_host_transfer(PSYCH_D9_OP_TEXTURE_UPLOAD, signed_uv, 0, uv, sizeof uv) == 1);
    CHECK(psych_d9_host_transfer(PSYCH_D9_OP_TEXTURE_UPLOAD, signed_uv, 2, uv, 32 * 32 * 2) == 1);
    CHECK(!psych_d9_host_transfer(PSYCH_D9_OP_TEXTURE_UPLOAD, signed_uv, 2, uv, 32 * 32 * 2 - 1));
    CHECK(psych_d9_host_request(PSYCH_D9_OP_RESOURCE_RELEASE, signed_uv, 0, NULL) == 1);

    const uint32_t cube = psych_d9_host_request(PSYCH_D9_OP_ARGB_CUBE_CREATE, 64, 64, NULL);
    CHECK(cube);
    unsigned char face[64 * 64 * 4];
    for (unsigned i = 0; i < sizeof face; ++i) face[i] = (unsigned char)(i * 7 + 11);
    for (unsigned side = 0; side < 6; ++side)
        CHECK(psych_d9_host_transfer(PSYCH_D9_OP_CUBE_UPLOAD, cube, side, face, sizeof face) == 1);
    CHECK(!psych_d9_host_transfer(PSYCH_D9_OP_CUBE_UPLOAD, cube, 6, face, sizeof face));
    CHECK(psych_d9_host_request(PSYCH_D9_OP_RESOURCE_RELEASE, cube, 0, NULL) == 1);

    /* The large triangle list reached in Black Velvetopia uses DrawPrimitiveUP. */
    enum { VERTEX_BYTES = 4774 * 3 * 28 };
    unsigned char *vertices = calloc(1, VERTEX_BYTES);
    CHECK(vertices);
    const uint32_t buffer = psych_d9_host_request(PSYCH_D9_OP_BUFFER_CREATE, VERTEX_BYTES, 2, NULL);
    CHECK(buffer && psych_d9_host_transfer(PSYCH_D9_OP_BUFFER_UPLOAD, buffer, 0, vertices, VERTEX_BYTES) == 1);
    free(vertices);
    CHECK(psych_d9_host_request(PSYCH_D9_OP_RESOURCE_RELEASE, buffer, 0, NULL) == 1);
    return 0;
}

static int draw_checks(int gpu) {
    const uint32_t vs = psych_d9_host_transfer(PSYCH_D9_OP_SHADER_CREATE, 0, 0, draw_vs, sizeof draw_vs);
    const uint32_t ps = psych_d9_host_transfer(PSYCH_D9_OP_SHADER_CREATE, 0, 0, draw_ps, sizeof draw_ps);
    CHECK(vs && ps);
    const uint32_t texture = psych_d9_host_request(PSYCH_D9_OP_XRGB_IMAGE_CREATE, 2, 2u | (1u << 16), NULL);
    static const uint8_t texels[16] = {0, 0, 255, 0, 0, 255, 0, 0, 255, 0, 0, 0, 255, 255, 255, 0}; /* B G R X */
    CHECK(texture && psych_d9_host_transfer(PSYCH_D9_OP_TEXTURE_UPLOAD, texture, 0, texels, sizeof texels) == 1);
    const uint32_t yellow = 0xffffff00u, black = 0xff000000u;
    const DrawVertex vertices[10] = {
        {-1, 1, 0, yellow, 0, 0}, {1, 1, 0, yellow, 1, 0}, {-1, -1, 0, yellow, 0, 1}, {1, -1, 0, yellow, 1, 1},
        /* clockwise on screen: top left, top right, bottom left */
        {0.3f, 0.7f, 0, black, 0, 0}, {0.7f, 0.7f, 0, black, 0, 0}, {0.3f, 0.3f, 0, black, 0, 0},
        /* counter-clockwise on screen: top left, bottom left, top right */
        {-0.7f, 0.7f, 0, black, 0, 0}, {-0.7f, 0.3f, 0, black, 0, 0}, {-0.3f, 0.7f, 0, black, 0, 0}};
    const uint32_t buffer = psych_d9_host_request(PSYCH_D9_OP_BUFFER_CREATE, sizeof vertices, 3, NULL);
    CHECK(buffer && psych_d9_host_transfer(PSYCH_D9_OP_BUFFER_UPLOAD, buffer, 0, vertices, sizeof vertices) == 1);
    static PsychD9Draw d;
    draw_defaults(&d);
    d.vertex_shader = vs;
    d.pixel_shader = ps;
    d.stream[0].buffer = buffer;
    d.sampler[0].texture = texture;
    d.primitive = 5;
    d.primitive_count = 2;
    CHECK(psych_d9_host_clear(1, 0xff0000ffu, 1.0f, 0, 0, 0, 640, 480) == 1);
    if (gpu) {
        const uint32_t query = psych_d9_host_request(PSYCH_D9_OP_QUERY_CREATE, 0, 0, NULL);
        const uint32_t other = psych_d9_host_request(PSYCH_D9_OP_QUERY_CREATE, 0, 0, NULL);
        uint32_t samples = 0;
        CHECK(query && other);
        CHECK(psych_d9_host_query_data(query, 0, &samples) == 1 && samples == 0xddddddddu);
        CHECK(psych_d9_host_request(PSYCH_D9_OP_QUERY_ISSUE, query, 1, NULL) == 1);
        CHECK(psych_d9_host_query_data(query, 1, &samples) == 1 && samples == 0);
        CHECK(psych_d9_host_request(PSYCH_D9_OP_QUERY_ISSUE, query, 2, NULL) == 1);
        CHECK(psych_d9_host_query_data(query, 0, &samples) == 0 && samples == 0);
        CHECK(!psych_d9_host_request(PSYCH_D9_OP_QUERY_ISSUE, other, 2, NULL));
        CHECK(psych_d9_host_request(PSYCH_D9_OP_QUERY_ISSUE, query, 2, NULL) == 1);
        d.viewport[2] = d.viewport[3] = 8;
        CHECK(psych_d9_host_draw(&d) == 1);
        CHECK(psych_d9_host_request(PSYCH_D9_OP_QUERY_ISSUE, query, 1, NULL) == 1);
        int ready = 0;
        for (unsigned attempt = 0; ready == 0 && attempt < 500; attempt++) {
            ready = psych_d9_host_query_data(query, 1, &samples);
            if (!ready) nanosleep(&(const struct timespec){.tv_nsec = 1000000}, NULL);
        }
        CHECK(ready == 1 && samples == 64);
        CHECK(psych_d9_host_query_data(query, 0, NULL) == 1);
        CHECK(psych_d9_host_request(PSYCH_D9_OP_QUERY_ISSUE, query, 1, NULL) == 1);
        CHECK(psych_d9_host_query_data(query, 0, &samples) == 1 && samples == 0);
        CHECK(psych_d9_host_request(PSYCH_D9_OP_QUERY_ISSUE, query, 2, NULL) == 1);
        CHECK(psych_d9_host_request(PSYCH_D9_OP_QUERY_RELEASE, query, 0, NULL) == 1);
        CHECK(psych_d9_host_query_data(query, 0, &samples) == -1);
        CHECK(psych_d9_host_request(PSYCH_D9_OP_QUERY_ISSUE, other, 2, NULL) == 1);
        CHECK(psych_d9_host_request(PSYCH_D9_OP_QUERY_RELEASE, other, 0, NULL) == 1);
        d.viewport[2] = 640;
        d.viewport[3] = 480;
    }
    d.sampler[0].state[8] = 0xc0400000u; /* D3DSAMP_MIPMAPLODBIAS: -3.0f */
    CHECK(psych_d9_host_draw(&d) == 1);
    d.sampler[0].state[8] = 0;
    d.render_state[22] = 3; /* CULLMODE counter-clockwise */
    d.primitive = 4;
    d.primitive_count = 1;
    /* The clockwise triangle through 16-bit indices {0, 1, 2} and base vertex 4. */
    static const uint16_t indices[4] = {0, 1, 2, 0};
    const uint32_t index_buffer = psych_d9_host_request(PSYCH_D9_OP_BUFFER_CREATE, sizeof indices, 4, NULL);
    CHECK(index_buffer && psych_d9_host_transfer(PSYCH_D9_OP_BUFFER_UPLOAD, index_buffer, 0, indices, sizeof indices) == 1);
    d.index_buffer = index_buffer;
    d.base_vertex = 4;
    d.max_index = 2;
    CHECK(psych_d9_host_draw(&d) == 1);
    d.start_index = 2; /* indices 2, 3 and a fifth that is not there */
    CHECK(!psych_d9_host_draw(&d));
    d.start_index = 0;
    d.max_index = 6; /* base 4 + 6 is past the tenth vertex */
    CHECK(!psych_d9_host_draw(&d));
    d.index_buffer = buffer; /* a vertex buffer is not an index buffer */
    d.max_index = 2;
    CHECK(!psych_d9_host_draw(&d));
    d.index_buffer = 0;
    d.base_vertex = 0;
    d.start_vertex = 7;
    CHECK(psych_d9_host_draw(&d) == 1);

    /* Refused, with and without a GPU, before anything is drawn. */
    d.start_vertex = 8; /* past the tenth vertex */
    CHECK(!psych_d9_host_draw(&d));
    d.start_vertex = 0;
    d.sampler[0].texture = 0;
    CHECK(!psych_d9_host_draw(&d));
    d.sampler[0].texture = texture;
    d.render_state[28] = 1; /* fog */
    CHECK(!psych_d9_host_draw(&d));
    d.render_state[28] = 0;
    d.stream[0].stride = 0;
    CHECK(!psych_d9_host_draw(&d));
    d.stream[0].stride = sizeof(DrawVertex);
    d.element[1][6] = 3; /* the colour input has no element */
    CHECK(!psych_d9_host_draw(&d));
    d.element[1][6] = 10;
    d.primitive = 1; /* points */
    CHECK(!psych_d9_host_draw(&d));
    d.primitive = 4;
    d.pixel_shader = 0;
    CHECK(!psych_d9_host_draw(&d));
    d.pixel_shader = ps;
    d.vertex_shader = ps;
    CHECK(!psych_d9_host_draw(&d));
    d.vertex_shader = vs;
    d.viewport[2] = 641;
    CHECK(!psych_d9_host_draw(&d));
    d.viewport[2] = 640;
    CHECK(psych_d9_host_present() == 1);
    /* A released stage is gone for drawing; so is its program. */
    CHECK(psych_d9_host_request(PSYCH_D9_OP_SHADER_RELEASE, ps, 0, NULL));
    CHECK(!psych_d9_host_draw(&d));
    CHECK(psych_d9_host_request(PSYCH_D9_OP_SHADER_RELEASE, vs, 0, NULL));
    CHECK(psych_d9_host_request(PSYCH_D9_OP_RESOURCE_RELEASE, texture, 0, NULL) == 1);
    CHECK(psych_d9_host_request(PSYCH_D9_OP_RESOURCE_RELEASE, buffer, 0, NULL) == 1);
    CHECK(psych_d9_host_request(PSYCH_D9_OP_RESOURCE_RELEASE, index_buffer, 0, NULL) == 1);
    return 0;
}

/* Frame 3: the textured quad of frame 1 through the fixed-function stages (d3d9_ffp.c): stage 0
 * MODULATE(TEXTURE, CURRENT), which is the diffuse colour at stage 0; stage 1 reads a texture
 * with none bound, which ends the stages (measured on Windows), so it changes nothing. A
 * bump-map operation is refused. */
static int ffp_checks(void) {
    const uint32_t texture = psych_d9_host_request(PSYCH_D9_OP_XRGB_IMAGE_CREATE, 2, 2u | (1u << 16), NULL);
    static const uint8_t texels[16] = {0, 0, 255, 0, 0, 255, 0, 0, 255, 0, 0, 0, 255, 255, 255, 0};
    CHECK(texture && psych_d9_host_transfer(PSYCH_D9_OP_TEXTURE_UPLOAD, texture, 0, texels, sizeof texels) == 1);
    const uint32_t yellow = 0xffffff00u;
    const DrawVertex vertices[4] = {{-1, 1, 0, yellow, 0, 0}, {1, 1, 0, yellow, 1, 0}, {-1, -1, 0, yellow, 0, 1},
                                    {1, -1, 0, yellow, 1, 1}};
    const uint32_t buffer = psych_d9_host_request(PSYCH_D9_OP_BUFFER_CREATE, sizeof vertices, 3, NULL);
    CHECK(buffer && psych_d9_host_transfer(PSYCH_D9_OP_BUFFER_UPLOAD, buffer, 0, vertices, sizeof vertices) == 1);
    static PsychD9Draw d;
    draw_defaults(&d);
    d.stream[0].buffer = buffer;
    d.sampler[0].texture = texture;
    d.primitive = 5;
    d.primitive_count = 2;
    for (unsigned s = 0; s < 8; s++) {
        d.stage_state[s][1] = d.stage_state[s][4] = 1; /* disabled */
        d.stage_state[s][2] = d.stage_state[s][5] = 2; /* arg1 texture */
        d.stage_state[s][3] = d.stage_state[s][6] = 1; /* arg2 current */
        d.stage_state[s][11] = s;
        d.stage_state[s][28] = 1;                      /* result to current */
    }
    d.stage_state[0][1] = 4; /* MODULATE */
    d.stage_state[0][4] = 2; /* alpha SELECTARG1 */
    d.stage_state[1][1] = 4; /* reads texture 1, none bound */
    d.stage_state[1][4] = 2;
    CHECK(psych_d9_host_clear(1, 0xff0000ffu, 1.0f, 0, 0, 0, 640, 480) == 1);
    CHECK(psych_d9_host_draw(&d) == 1);
    d.stage_state[0][1] = 22; /* BUMPENVMAP */
    CHECK(!psych_d9_host_draw(&d));
    d.stage_state[0][1] = 4;
    CHECK(psych_d9_host_present() == 1);
    CHECK(psych_d9_host_request(PSYCH_D9_OP_RESOURCE_RELEASE, texture, 0, NULL) == 1);
    CHECK(psych_d9_host_request(PSYCH_D9_OP_RESOURCE_RELEASE, buffer, 0, NULL) == 1);
    return 0;
}

/* Frame 2: the ps_1_1 shader with a cube texture bound (a variant samples it with xyz). Each
 * face's top half and bottom half differ. Left half of the target: direction (1, 0.5, 0), the
 * top of +X (bright red); right half: (0, 1, 0.5), the bottom of +Y (dark blue). */
typedef struct {
    float x, y, z;
    uint32_t color;
    float u, v, w;
} CubeVertex;

static int cube_checks(void) {
    const uint32_t vs = psych_d9_host_transfer(PSYCH_D9_OP_SHADER_CREATE, 0, 0, draw_vs, sizeof draw_vs);
    const uint32_t ps = psych_d9_host_transfer(PSYCH_D9_OP_SHADER_CREATE, 0, 0, draw_ps, sizeof draw_ps);
    const uint32_t cube = psych_d9_host_request(PSYCH_D9_OP_CUBE_CREATE, 256, 256, NULL);
    CHECK(vs && ps && cube);
    static const uint8_t top[6][3] = {{255, 0, 0}, {0, 255, 0}, {0, 0, 255}, {255, 255, 0}, {255, 0, 255}, {0, 255, 255}};
    static uint8_t face[256 * 256 * 4];
    for (unsigned f = 0; f < 6; f++) {
        for (unsigned row = 0; row < 256; row++) {
            for (unsigned column = 0; column < 256; column++) {
                uint8_t *texel = face + 4u * (row * 256u + column);
                const unsigned shift = row < 128 ? 0 : 1; /* the bottom half at half brightness */
                texel[0] = (uint8_t)((top[f][2] >> shift) + (shift && top[f][2]));
                texel[1] = (uint8_t)((top[f][1] >> shift) + (shift && top[f][1]));
                texel[2] = (uint8_t)((top[f][0] >> shift) + (shift && top[f][0]));
                texel[3] = 0;
            }
        }
        CHECK(psych_d9_host_transfer(PSYCH_D9_OP_CUBE_UPLOAD, cube, f, face, sizeof face) == 1);
    }
    const uint32_t white = 0xffffffffu, black = 0xff000000u;
    const CubeVertex vertices[12] = {
        {-1, 1, 0, white, 1, 0.5f, 0}, {0, 1, 0, white, 1, 0.5f, 0}, {-1, -1, 0, white, 1, 0.5f, 0}, {0, -1, 0, white, 1, 0.5f, 0},
        {0, 1, 0.5f, white, 0, 1, 0.5f}, {1, 1, 0.5f, white, 0, 1, 0.5f}, {0, -1, 0.5f, white, 0, 1, 0.5f}, {1, -1, 0.5f, white, 0, 1, 0.5f},
        /* the same right half again, black, for the depth bias */
        {0, 1, 0.5f, black, 0, 1, 0.5f}, {1, 1, 0.5f, black, 0, 1, 0.5f}, {0, -1, 0.5f, black, 0, 1, 0.5f}, {1, -1, 0.5f, black, 0, 1, 0.5f}};
    const uint32_t buffer = psych_d9_host_request(PSYCH_D9_OP_BUFFER_CREATE, sizeof vertices, 3, NULL);
    CHECK(buffer && psych_d9_host_transfer(PSYCH_D9_OP_BUFFER_UPLOAD, buffer, 0, vertices, sizeof vertices) == 1);
    static PsychD9Draw d;
    draw_defaults(&d);
    d.element[2][4] = 2; /* texcoord: FLOAT3 */
    d.stream[0].stride = sizeof(CubeVertex);
    d.sampler[0].state[3] = 3; /* address W: clamp */
    d.vertex_shader = vs;
    d.pixel_shader = ps;
    d.stream[0].buffer = buffer;
    d.sampler[0].texture = cube;
    d.primitive = 5;
    d.primitive_count = 2;
    CHECK(psych_d9_host_clear(3, 0xff000000u, 1.0f, 0, 0, 0, 640, 480) == 1);
    d.render_state[7] = 1;  /* ZENABLE */
    d.render_state[14] = 1; /* ZWRITEENABLE */
    d.render_state[23] = 2; /* ZFUNC less */
    CHECK(psych_d9_host_draw(&d) == 1);
    d.start_vertex = 4;
    CHECK(psych_d9_host_draw(&d) == 1);
    /* Coplanar and black: it passes "less" only because of the bias. */
    const float bias = -0.0001f;
    memcpy(&d.render_state[195], &bias, sizeof bias); /* D3DRS_DEPTHBIAS */
    d.start_vertex = 8;
    CHECK(psych_d9_host_draw(&d) == 1);
    const float nan = 0.0f / 0.0f;
    memcpy(&d.render_state[195], &nan, sizeof nan);
    CHECK(!psych_d9_host_draw(&d));
    d.render_state[195] = 0;
    d.sampler[0].state[3] = 5; /* mirror once: not implemented */
    CHECK(!psych_d9_host_draw(&d));
    CHECK(psych_d9_host_present() == 1);
    CHECK(psych_d9_host_request(PSYCH_D9_OP_SHADER_RELEASE, ps, 0, NULL));
    CHECK(psych_d9_host_request(PSYCH_D9_OP_SHADER_RELEASE, vs, 0, NULL));
    CHECK(psych_d9_host_request(PSYCH_D9_OP_RESOURCE_RELEASE, cube, 0, NULL) == 1);
    CHECK(psych_d9_host_request(PSYCH_D9_OP_RESOURCE_RELEASE, buffer, 0, NULL) == 1);
    return 0;
}

#ifndef PSYCH_D3D9_NO_GPU
static int render_queue_checks(void) {
    const uint32_t window = psych_d9_host_request(PSYCH_D9_OP_WINDOW_CREATE, 64, 48, "queue probe");
    CHECK(window && psych_d9_host_request(PSYCH_D9_OP_DEVICE_CREATE, 64, 48, NULL) == window);
    /* Wrap through the ring with asynchronous commands before requesting a
     * synchronous result. The frame records the last queued clear. */
    for (unsigned i = 0; i < 5000; ++i) {
        const uint32_t color = i & 1u ? 0xff2060a0u : 0xff000000u;
        CHECK(psych_d9_host_clear(1, color, 1.0f, 0, 0, 0, 64, 48) == 1);
    }
    CHECK(psych_d9_host_present() == 1);
    CHECK(psych_d9_host_present() == 1);
    CHECK(!psych_d9_host_request(PSYCH_D9_OP_TARGET_CREATE, 0, 48, NULL));
    CHECK(psych_d9_host_request(PSYCH_D9_OP_QUERY_SUPPORT, 0, 0, NULL) == 2);
    CHECK(psych_d9_host_frames() == 2);
    CHECK(psych_d9_host_clear(0, 0, 1.0f, 0, 0, 0, 1, 1) == 1);
    CHECK(!psych_d9_host_request(PSYCH_D9_OP_QUERY_SUPPORT, 0, 0, NULL));
    CHECK(strstr(psych_d9_host_error(), "clear flags"));
    CHECK(psych_d9_host_request(PSYCH_D9_OP_WINDOW_DESTROY, 0, 0, NULL) == 1);
    CHECK(!psych_d9_host_request(PSYCH_D9_OP_WINDOW_ALIVE, 0, 0, NULL));
    CHECK(!psych_d9_host_request(PSYCH_D9_OP_QUERY_SUPPORT, 0, 0, NULL));
    CHECK(strstr(psych_d9_host_error(), "clear flags"));
    puts("passed threaded queue");
    return 0;
}

static int print_glsl(const char *path) {
    static unsigned char bytecode[65536];
    static char glsl[1024 * 1024];
    static ShaderInfo info;
    char why[1024] = "";
    FILE *file = fopen(path, "rb");
    if (!file) return 92;
    const size_t size = fread(bytecode, 1, sizeof bytecode, file);
    fclose(file);
    if (!psych_d9_shader_glsl(bytecode, size, glsl, sizeof glsl, &info, why, sizeof why)) {
        fprintf(stderr, "%s\n", why);
        return 93;
    }
    fputs(glsl, stdout);
    return 0;
}
#endif

#ifndef PSYCH_D3D9_NO_GPU
/* Built with PROGRAM_LIMIT=2 and FFP_LIMIT=2: three shader pairs and three fixed-function
 * setups, then the first of each again, all draw (the full tables reuse rows instead of
 * refusing). Presents 0-3 are the shader pairs, 4-7 the fixed-function setups; the test
 * compares 0 with 3 and 4 with 7 (the first setup, made again after it was evicted). */
static int budget_checks(void) {
    const uint32_t window = psych_d9_host_request(PSYCH_D9_OP_WINDOW_CREATE, 64, 48, "budget probe");
    CHECK(window && psych_d9_host_request(PSYCH_D9_OP_DEVICE_CREATE, 64, 48, NULL) == window);
    const uint32_t texture = psych_d9_host_request(PSYCH_D9_OP_XRGB_IMAGE_CREATE, 2, 2u | (1u << 16), NULL);
    static const uint8_t texels[16] = {0, 0, 255, 0, 0, 255, 0, 0, 255, 0, 0, 0, 255, 255, 255, 0};
    CHECK(texture && psych_d9_host_transfer(PSYCH_D9_OP_TEXTURE_UPLOAD, texture, 0, texels, sizeof texels) == 1);
    const uint32_t yellow = 0xffffff00u;
    const DrawVertex vertices[4] = {{-1, 1, 0, yellow, 0, 0}, {1, 1, 0, yellow, 1, 0}, {-1, -1, 0, yellow, 0, 1},
                                    {1, -1, 0, yellow, 1, 1}};
    const uint32_t buffer = psych_d9_host_request(PSYCH_D9_OP_BUFFER_CREATE, sizeof vertices, 3, NULL);
    CHECK(buffer && psych_d9_host_transfer(PSYCH_D9_OP_BUFFER_UPLOAD, buffer, 0, vertices, sizeof vertices) == 1);
    static PsychD9Draw d;
    draw_defaults(&d);
    d.viewport[2] = 64;
    d.viewport[3] = 48;
    d.stream[0].buffer = buffer;
    d.sampler[0].texture = texture;
    d.primitive = 5;
    d.primitive_count = 2;
    const uint32_t vs = psych_d9_host_transfer(PSYCH_D9_OP_SHADER_CREATE, 0, 0, draw_vs, sizeof draw_vs);
    uint32_t ps[3];
    for (unsigned i = 0; i < 3; i++) {
        ps[i] = psych_d9_host_transfer(PSYCH_D9_OP_SHADER_CREATE, 0, 0, draw_ps, sizeof draw_ps);
        CHECK(vs && ps[i]);
    }
    static const unsigned order[4] = {0, 1, 2, 0};
    for (unsigned i = 0; i < 4; i++) {
        d.vertex_shader = vs;
        d.pixel_shader = ps[order[i]];
        CHECK(psych_d9_host_clear(1, 0xff0000ffu, 1.0f, 0, 0, 0, 64, 48) == 1);
        CHECK(psych_d9_host_draw(&d) == 1);
        CHECK(psych_d9_host_present() == 1);
    }
    d.vertex_shader = d.pixel_shader = 0;
    for (unsigned s = 0; s < 8; s++) {
        d.stage_state[s][1] = d.stage_state[s][4] = 1; /* disabled */
        d.stage_state[s][2] = d.stage_state[s][5] = 2; /* arg1 texture */
        d.stage_state[s][3] = d.stage_state[s][6] = 0; /* arg2 diffuse */
        d.stage_state[s][11] = s;
        d.stage_state[s][28] = 1;
    }
    static const uint32_t ops[4] = {4, 2, 7, 4}; /* MODULATE, SELECTARG1, ADD, MODULATE */
    for (unsigned i = 0; i < 4; i++) {
        d.stage_state[0][1] = ops[i];
        d.stage_state[0][4] = 2;
        CHECK(psych_d9_host_clear(1, 0xff0000ffu, 1.0f, 0, 0, 0, 64, 48) == 1);
        CHECK(psych_d9_host_draw(&d) == 1);
        CHECK(psych_d9_host_present() == 1);
    }
    CHECK(psych_d9_host_request(PSYCH_D9_OP_WINDOW_DESTROY, 0, 0, NULL) == 1);
    puts("passed budgets");
    return 0;
}

/* Built with small uniform segments (UNIFORM_SEGMENT_BYTES): 1,000 passes over a grid of 8x6
 * cells of 8x8 pixels, each cell a draw whose colour comes from vertex constant c0, so the ring
 * wraps many times while earlier draws may still be read. The shader reads c255 (zero) too, so
 * each changed draw writes all 256 constants, 4 KiB: with a 16-byte offset alignment (llvmpipe)
 * the c0 block alone would not lap the ring. Cells 2k and 2k+1 share a colour in each pass, so
 * every other draw reuses its bound blocks. Presents after every 100 passes; the test checks the
 * last (frame 9) against the colours of the last pass, cell_colour(cell, 999). */
static const uint32_t constant_vs[] = {0xfffe0200, 0x0200001f, 0x80000000, 0x900f0000,        /* dcl_position v0 */
                                       0x02000001, 0xc00f0000, 0x90e40000,                    /* mov oPos, v0 */
                                       0x02000001, 0x800f0000, 0xa0e400ff,                    /* mov r0, c255 */
                                       0x03000002, 0xd00f0000, 0xa0e40000, 0x80e40000, 0xffff}; /* add oD0, c0, r0 */
static const uint32_t colour_ps[] = {0xffff0101, 0x00000001, 0x800f0000, 0x90e40000, 0xffff}; /* mov r0, v0 */

static void cell_colour(unsigned cell, unsigned pass, uint32_t out[4]) {
    const unsigned k = cell / 2u;
    const float rgb[3] = {(float)((k * 37u + pass * 11u) & 255u) / 255.0f, (float)((k * 91u + pass * 3u) & 255u) / 255.0f,
                          (float)((k * 53u + pass * 7u + 128u) & 255u) / 255.0f};
    for (unsigned i = 0; i < 3; i++) memcpy(&out[i], &rgb[i], 4);
    const float one = 1.0f;
    memcpy(&out[3], &one, 4);
}

static int uniform_ring_checks(void) {
    const uint32_t window = psych_d9_host_request(PSYCH_D9_OP_WINDOW_CREATE, 64, 48, "uniform ring probe");
    CHECK(window && psych_d9_host_request(PSYCH_D9_OP_DEVICE_CREATE, 64, 48, NULL) == window);
    const DrawVertex vertices[4] = {{-1, 1, 0, 0, 0, 0}, {1, 1, 0, 0, 1, 0}, {-1, -1, 0, 0, 0, 1}, {1, -1, 0, 0, 1, 1}};
    const uint32_t buffer = psych_d9_host_request(PSYCH_D9_OP_BUFFER_CREATE, sizeof vertices, 3, NULL);
    CHECK(buffer && psych_d9_host_transfer(PSYCH_D9_OP_BUFFER_UPLOAD, buffer, 0, vertices, sizeof vertices) == 1);
    const uint32_t vs = psych_d9_host_transfer(PSYCH_D9_OP_SHADER_CREATE, 0, 0, constant_vs, sizeof constant_vs);
    const uint32_t ps = psych_d9_host_transfer(PSYCH_D9_OP_SHADER_CREATE, 0, 0, colour_ps, sizeof colour_ps);
    CHECK(vs && ps);
    static PsychD9Draw d;
    draw_defaults(&d);
    d.vertex_shader = vs;
    d.pixel_shader = ps;
    d.stream[0].buffer = buffer;
    d.primitive = 5;
    d.primitive_count = 2;
    d.viewport[2] = d.viewport[3] = 8;
    CHECK(psych_d9_host_clear(1, 0xff000000u, 1.0f, 0, 0, 0, 64, 48) == 1);
    for (unsigned pass = 0; pass < 1000u; pass++) {
        for (unsigned cell = 0; cell < 48u; cell++) {
            d.viewport[0] = cell % 8u * 8u;
            d.viewport[1] = cell / 8u * 8u;
            cell_colour(cell, pass, d.vs_constants[0]);
            CHECK(psych_d9_host_draw(&d) == 1);
        }
        if (pass % 100u == 99u) CHECK(psych_d9_host_present() == 1);
    }
    CHECK(psych_d9_host_request(PSYCH_D9_OP_WINDOW_DESTROY, 0, 0, NULL) == 1);
    puts("passed uniform ring");
    return 0;
}
#endif

int main(int argc, char **argv) {
#ifndef PSYCH_D3D9_NO_GPU
    const int gpu = 1;
    if (argc == 3 && !strcmp(argv[1], "--glsl")) return print_glsl(argv[2]);
    if (argc == 2 && !strcmp(argv[1], "--render-queue")) return render_queue_checks();
    if (argc == 2 && !strcmp(argv[1], "--budgets")) return budget_checks();
    if (argc == 2 && !strcmp(argv[1], "--uniform-ring")) return uniform_ring_checks();
#else
    const int gpu = 0;
#endif
    if (argc != 1) return 90;
    (void)argv;

    /* Nothing works before the window and the device exist. */
    CHECK(!psych_d9_host_request(PSYCH_D9_OP_DEVICE_CREATE, 640, 480, NULL));
    CHECK(!psych_d9_host_request(PSYCH_D9_OP_QUERY_SUPPORT, 0, 0, NULL));
    CHECK(!psych_d9_host_request(PSYCH_D9_OP_WINDOW_ALIVE, 0, 0, NULL));
    const uint32_t window = psych_d9_host_request(PSYCH_D9_OP_WINDOW_CREATE, 624, 441, "probe");
    CHECK(window);
    CHECK(!psych_d9_host_request(PSYCH_D9_OP_WINDOW_CREATE, 624, 441, "second"));
    CHECK(psych_d9_host_request(PSYCH_D9_OP_WINDOW_ALIVE, 0, 0, NULL) == window);
    CHECK(psych_d9_host_request(PSYCH_D9_OP_INPUT_COUNT, 0, 0, NULL) >= 1);
    CHECK(psych_d9_host_request(PSYCH_D9_OP_INPUT_FOCUS, 0, 0, NULL) >= 1);
    CHECK(!psych_d9_host_request(PSYCH_D9_OP_ARGB_CREATE, 1, 1, NULL));
    CHECK(!psych_d9_host_transfer(PSYCH_D9_OP_SHADER_CREATE, 0, 0, pixel_shader, sizeof pixel_shader));
    CHECK(psych_d9_host_request(PSYCH_D9_OP_DEVICE_CREATE, 640, 480, NULL) == window);
    CHECK(!psych_d9_host_request(PSYCH_D9_OP_DEVICE_CREATE, 640, 480, NULL));

    /* Occlusion queries. */
    CHECK(psych_d9_host_request(PSYCH_D9_OP_QUERY_SUPPORT, 0, 0, NULL) == 2);
    const uint32_t query = psych_d9_host_request(PSYCH_D9_OP_QUERY_CREATE, 0, 0, NULL);
    CHECK(query);
    if (!gpu) CHECK(!psych_d9_host_request(PSYCH_D9_OP_QUERY_ISSUE, query, 2, NULL));
    CHECK(psych_d9_host_request(PSYCH_D9_OP_QUERY_RELEASE, query, 0, NULL) == 1);
    CHECK(!psych_d9_host_request(PSYCH_D9_OP_QUERY_RELEASE, query, 0, NULL));

    /* The 640x480 managed A8R8G8B8 texture the game creates, one level. */
    const uint32_t image = psych_d9_host_request(PSYCH_D9_OP_ARGB_IMAGE_CREATE, 640, 480u | (1u << 16), NULL);
    CHECK(image);
    const size_t image_bytes = 640u * 480u * 4u;
    unsigned char *pixels = malloc(image_bytes);
    CHECK(pixels);
    for (size_t i = 0; i < image_bytes; i++) pixels[i] = (unsigned char)(i * 7u + (i >> 9));
    CHECK(psych_d9_host_transfer(PSYCH_D9_OP_TEXTURE_UPLOAD, image, 0, pixels, image_bytes) == 1);
    CHECK(!psych_d9_host_transfer(PSYCH_D9_OP_TEXTURE_UPLOAD, image, 0, pixels, image_bytes - 4));
    CHECK(!psych_d9_host_transfer(PSYCH_D9_OP_TEXTURE_UPLOAD, image, 1, pixels, 320u * 240u * 4u));
    /* A full chain of a size that is not a power of two: 640x480 has ten levels. */
    const uint32_t chain = psych_d9_host_request(PSYCH_D9_OP_ARGB_IMAGE_CREATE, 640, 480u | (10u << 16), NULL);
    CHECK(chain);
    CHECK(psych_d9_host_transfer(PSYCH_D9_OP_TEXTURE_UPLOAD, chain, 9, pixels, 4) == 1);
    CHECK(psych_d9_host_transfer(PSYCH_D9_OP_TEXTURE_UPLOAD, chain, 3, pixels, 80u * 60u * 4u) == 1);
    CHECK(!psych_d9_host_request(PSYCH_D9_OP_ARGB_IMAGE_CREATE, 640, 480u | (11u << 16), NULL));
    CHECK(!psych_d9_host_request(PSYCH_D9_OP_ARGB_IMAGE_CREATE, 4096, 16u | (1u << 16), NULL));
    CHECK(!psych_d9_host_request(PSYCH_D9_OP_ARGB_IMAGE_CREATE, 0, 16u | (1u << 16), NULL));

    /* Compressed texture, vertex buffer and the earlier 1x1 kinds. */
    const uint32_t dxt1 = psych_d9_host_request(PSYCH_D9_OP_DXT1_CREATE, 256, 256u | (9u << 16), NULL);
    CHECK(dxt1);
    CHECK(psych_d9_host_transfer(PSYCH_D9_OP_TEXTURE_UPLOAD, dxt1, 0, pixels, 32768) == 1);
    CHECK(!psych_d9_host_request(PSYCH_D9_OP_DXT1_CREATE, 640, 480u | (1u << 16), NULL));
    const uint32_t buffer = psych_d9_host_request(PSYCH_D9_OP_BUFFER_CREATE, 4000, 3, NULL);
    CHECK(buffer);
    CHECK(psych_d9_host_transfer(PSYCH_D9_OP_BUFFER_UPLOAD, buffer, 0, pixels, 4000) == 1);
    CHECK(!psych_d9_host_transfer(PSYCH_D9_OP_BUFFER_UPLOAD, buffer, 0, pixels, 3999));
    CHECK(!psych_d9_host_request(PSYCH_D9_OP_BUFFER_CREATE, 4000, 5, NULL));
    const uint32_t texel = psych_d9_host_request(PSYCH_D9_OP_ARGB_CREATE, 1, 1, NULL);
    CHECK(texel);
    CHECK(psych_d9_host_request(PSYCH_D9_OP_ARGB_SET, texel, 0x80402010u, NULL) == 1);
    const uint32_t target = psych_d9_host_request(PSYCH_D9_OP_TARGET_CREATE, 640, 480, NULL);
    CHECK(target);
    /* An X8R8G8B8 image, as the game's movie texture: same upload as A8R8G8B8. */
    const uint32_t movie = psych_d9_host_request(PSYCH_D9_OP_XRGB_IMAGE_CREATE, 640, 480u | (1u << 16), NULL);
    CHECK(movie);
    CHECK(psych_d9_host_transfer(PSYCH_D9_OP_TEXTURE_UPLOAD, movie, 0, pixels, image_bytes) == 1);
    CHECK(!psych_d9_host_transfer(PSYCH_D9_OP_TEXTURE_UPLOAD, movie, 0, pixels, image_bytes - 4));
    /* Depth-stencil surfaces: D24S8 (75), D24X8 (77), D16 (80). */
    const uint32_t depth = psych_d9_host_request(PSYCH_D9_OP_DEPTH_CREATE, 256, 256u | (75u << 16), NULL);
    CHECK(depth);
    CHECK(psych_d9_host_request(PSYCH_D9_OP_DEPTH_CREATE, 640, 480u | (80u << 16), NULL));
    CHECK(!psych_d9_host_request(PSYCH_D9_OP_DEPTH_CREATE, 256, 256u | (21u << 16), NULL));
    CHECK(!psych_d9_host_request(PSYCH_D9_OP_DEPTH_CREATE, 0, 256u | (75u << 16), NULL));
    CHECK(!psych_d9_host_transfer(PSYCH_D9_OP_TEXTURE_UPLOAD, depth, 0, pixels, 4));
    CHECK(psych_d9_host_request(PSYCH_D9_OP_RESOURCE_RELEASE, depth, 0, NULL) == 1);
    /* Render targets of other sizes, as the game creates for its effects, and drawing into one. */
    const uint32_t small = psych_d9_host_request(PSYCH_D9_OP_TARGET_CREATE, 256, 256, NULL);
    const uint32_t small_depth = psych_d9_host_request(PSYCH_D9_OP_DEPTH_CREATE, 256, 256u | (75u << 16), NULL);
    CHECK(small && small_depth);
    CHECK(psych_d9_host_request(PSYCH_D9_OP_TARGETS_SET, small, small_depth, NULL) == 1);
    CHECK(!psych_d9_host_request(PSYCH_D9_OP_RESOURCE_RELEASE, small, 0, NULL));
    CHECK(!psych_d9_host_request(PSYCH_D9_OP_RESOURCE_RELEASE, small_depth, 0, NULL));
    CHECK(!psych_d9_host_request(PSYCH_D9_OP_TARGETS_SET, small_depth, small, NULL));
    CHECK(!psych_d9_host_request(PSYCH_D9_OP_TARGETS_SET, texel, 0, NULL));
    CHECK(psych_d9_host_request(PSYCH_D9_OP_TARGETS_SET, small, 0, NULL) == 1);
    /* Clear: on the small target without depth, then on the back buffer. */
    CHECK(psych_d9_host_clear(1, 0xff204080u, 1.0f, 0, 0, 0, 256, 256) == 1);
    CHECK(!psych_d9_host_clear(2, 0, 1.0f, 0, 0, 0, 256, 256));
    CHECK(!psych_d9_host_clear(1, 0, 1.0f, 0, 200, 0, 100, 10));
    CHECK(!psych_d9_host_clear(0, 0, 1.0f, 0, 0, 0, 1, 1));
    CHECK(psych_d9_host_request(PSYCH_D9_OP_TARGETS_SET, 0, PSYCH_D9_DEVICE_DEPTH, NULL) == 1);
    CHECK(psych_d9_host_clear(7, 0x00000000u, 1.0f, 0, 0, 0, 640, 480) == 1);
    CHECK(psych_d9_host_clear(3, 0xffffffffu, 0.5f, 0, 10, 20, 30, 40) == 1);
    CHECK(!psych_d9_host_clear(2, 0, 1.5f, 0, 0, 0, 640, 480));
    /* Present: black back buffer with a white 30x40 block at (10, 20). */
    CHECK(psych_d9_host_frames() == 0);
    CHECK(psych_d9_host_present() == 1);
    CHECK(psych_d9_host_frames() == 1);
    CHECK(!psych_d9_host_clear(1, 0, 1.0f, 0, 0, 0, 641, 480));
    CHECK(psych_d9_host_request(PSYCH_D9_OP_RESOURCE_RELEASE, small_depth, 0, NULL) == 1);
    CHECK(!psych_d9_host_request(PSYCH_D9_OP_TARGET_CREATE, 0, 256, NULL));
    CHECK(!psych_d9_host_request(PSYCH_D9_OP_TARGET_CREATE, 4096, 256, NULL));
    free(pixels);
    {
        const int failed = draw_checks(gpu);
        if (failed) return failed;
        const int cube_failed = cube_checks();
        if (cube_failed) return cube_failed;
        const int formats_failed = late_resource_checks();
        if (formats_failed) return formats_failed;
        const int ffp_failed = ffp_checks();
        if (ffp_failed) return ffp_failed;
    }

    /* Shader stages. Without a GPU the bytecode is not translated. */
    const uint32_t vs = psych_d9_host_transfer(PSYCH_D9_OP_SHADER_CREATE, 0, 0, vertex_shader, sizeof vertex_shader);
    const uint32_t ps = psych_d9_host_transfer(PSYCH_D9_OP_SHADER_CREATE, 0, 0, pixel_shader, sizeof pixel_shader);
    CHECK(vs && ps && vs != ps);
    if (gpu) CHECK(!psych_d9_host_transfer(PSYCH_D9_OP_SHADER_CREATE, 0, 0, not_a_shader, sizeof not_a_shader));
    CHECK(psych_d9_host_request(PSYCH_D9_OP_SHADER_RELEASE, vs, 0, NULL));
    CHECK(!psych_d9_host_request(PSYCH_D9_OP_SHADER_RELEASE, vs, 0, NULL));

    /* Handing the context over and taking it back on the same thread. */
    psych_d9_host_thread_leave();
    CHECK(psych_d9_host_request(PSYCH_D9_OP_QUERY_SUPPORT, 0, 0, NULL) == 2);

    CHECK(psych_d9_host_request(PSYCH_D9_OP_RESOURCE_RELEASE, image, 0, NULL) == 1);
    CHECK(!psych_d9_host_request(PSYCH_D9_OP_RESOURCE_RELEASE, image, 0, NULL));
    CHECK(!psych_d9_host_request(99, 0, 0, NULL));
    /* Releasing the device frees what is left; the window goes last. */
    CHECK(psych_d9_host_request(PSYCH_D9_OP_DEVICE_RELEASE, 0, 0, NULL) == window);
    CHECK(!psych_d9_host_request(PSYCH_D9_OP_RESOURCE_RELEASE, chain, 0, NULL));
    CHECK(psych_d9_host_request(PSYCH_D9_OP_DEVICE_CREATE, 640, 480, NULL) == window);
    CHECK(psych_d9_host_request(PSYCH_D9_OP_WINDOW_DESTROY, 0, 0, NULL) == 1);
    CHECK(!psych_d9_host_request(PSYCH_D9_OP_WINDOW_ALIVE, 0, 0, NULL));
    printf("passed gpu=%d\n", gpu);
    return 0;
}
