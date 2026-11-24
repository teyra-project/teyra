/*
 * Native OpenGL shim harness.
 *
 * Runs headless on macOS through a CGL 4.1 core context.  No window is created.
 * Build:
 *   clang -std=c11 -DGL_SILENCE_DEPRECATION native/gpu/opengl.c \
 *       native/gpu/opengl_test.c -framework OpenGL -o /tmp/opengl-test
 */
#include "opengl.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures = 0;
static int checks = 0;

#define CHECK(condition) do { \
        checks += 1; \
        if (!(condition)) { \
            failures += 1; \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        } \
    } while (0)

#define CHECK_STATUS(expression, expected) do { \
        int32_t check_status = (expression); \
        checks += 1; \
        if (check_status != (expected)) { \
            failures += 1; \
            fprintf(stderr, "FAIL %s:%d: %s = %d (%s), expected %d\n", \
                __FILE__, __LINE__, #expression, check_status, \
                vglStatusName(check_status), (expected)); \
        } \
    } while (0)

static const char* vertex_source =
    "#version 410 core\n"
    "layout(location = 0) in vec2 position;\n"
    "void main() { gl_Position = vec4(position, 0.0, 1.0); }\n";

static const char* fragment_source =
    "#version 410 core\n"
    "layout(location = 0) out vec4 color;\n"
    "void main() { color = vec4(0.0, 1.0, 0.0, 1.0); }\n";

static void read_center(VglTexture* texture, unsigned char out[4]) {
    memset(out, 0, 4);
    int32_t width = 0, height = 0;
    CHECK_STATUS(vglTextureSize(texture, &width, &height, NULL, NULL, NULL), VGL_OK);
    CHECK_STATUS(vglTextureRead(texture, 0, 0, width / 2, height / 2, 0, 1, 1, 1,
        0, 0, out, 4), VGL_OK);
}

static VglCommandBuffer* begin_commands(VglContext* context) {
    VglCommandBuffer* commands = vglCommandBufferCreate(context, 256);
    CHECK(commands != NULL);
    if (!commands) return NULL;
    CHECK_STATUS(vglCommandBufferBegin(commands), VGL_OK);
    return commands;
}

static int test_context(VglContext* context) {
    VglInfo info;
    CHECK_STATUS(vglContextInfo(context, &info), VGL_OK);
    CHECK(info.api == VGL_API_DESKTOP);
    CHECK(info.major == 4 && info.minor == 1);
    CHECK(info.max_texture_2d >= 1024);
    CHECK(info.max_samples >= 1);
    CHECK(info.max_color_attachments >= 1);
    CHECK(info.compute == 0);
    CHECK(info.storage_buffers == 0);
    CHECK(info.storage_textures == 0);
    CHECK(info.indirect_dispatch == 0);
    CHECK(info.max_frames_in_flight == 3);
    CHECK(strstr(vglContextString(context, VGL_STRING_VERSION), "4.1") != NULL);
    CHECK(strlen(vglContextString(context, VGL_STRING_RENDERER)) > 0);
    CHECK(vglVersion() == 1);
    VglContext* adopted = vglContextAdopt(VGL_API_DESKTOP);
    CHECK(adopted != NULL);
    if (adopted) {
        VglInfo adopted_info;
        CHECK_STATUS(vglContextInfo(adopted, &adopted_info), VGL_OK);
        CHECK(adopted_info.major == 4 && adopted_info.minor == 1);
        CHECK_STATUS(vglContextMakeCurrent(adopted), VGL_OK);
        vglContextDestroy(adopted);
    }
    return 0;
}

static int test_clear(VglContext* context) {
    VglSurface* surface = vglSurfaceCreate(context, 64, 64,
        VGL_FORMAT_R8G8B8A8_UNORM, 2, VGL_FORMAT_D24_UNORM_S8_UINT, 0);
    CHECK(surface != NULL);
    if (!surface) { fprintf(stderr, "clear surface: %s (%d)\n", vglContextLastError(context), vglContextLastStatus(context)); return 1; }
    uint32_t image = 0;
    VglRenderPass* pass = NULL;
    CHECK_STATUS(vglSurfaceBeginFrame(surface, 1000000000ull, &image, &pass), VGL_OK);
    CHECK(pass != NULL);
    VglCommandBuffer* commands = begin_commands(context);
    if (!commands) return 1;
    CHECK_STATUS(vglCmdBeginRenderPass(commands, pass,
        VGL_CLEAR_COLOR | VGL_CLEAR_DEPTH, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0), VGL_OK);
    CHECK_STATUS(vglCmdEndRenderPass(commands), VGL_OK);
    CHECK_STATUS(vglCommandBufferEnd(commands), VGL_OK);
    CHECK_STATUS(vglCommandBufferSubmit(commands), VGL_OK);
    CHECK_STATUS(vglSurfaceEndFrame(surface), VGL_OK);
    VglTexture* color = vglSurfaceColorTexture(surface, image);
    CHECK(color != NULL);
    unsigned char pixel[4] = {0, 0, 0, 0};
    read_center(color, pixel);
    CHECK(pixel[0] == 255 && pixel[1] == 0 && pixel[2] == 0 && pixel[3] == 255);
    vglCommandBufferDestroy(commands);
    vglSurfaceDestroy(surface);
    return 0;
}

static int test_triangle(VglContext* context) {
    VglSurface* surface = vglSurfaceCreate(context, 64, 64,
        VGL_FORMAT_R8G8B8A8_UNORM, 2, VGL_FORMAT_UNKNOWN, 0);
    CHECK(surface != NULL);
    if (!surface) return 1;
    VglShader* shader = vglShaderCreate(context, vertex_source, fragment_source, NULL);
    CHECK(shader != NULL);
    CHECK(vglShaderProgram(shader) != 0);
    if (!shader || !vglShaderProgram(shader)) {
        fprintf(stderr, "shader log: %s\n", vglShaderLog(shader));
        return 1;
    }
    VglPipelineDesc desc;
    memset(&desc, 0, sizeof(desc));
    desc.topology = VGL_TOPOLOGY_TRIANGLES;
    desc.cull = VGL_CULL_NONE;
    desc.front_face = VGL_FRONT_CCW;
    desc.depth_test = 0;
    desc.depth_write = 0;
    desc.depth_compare = VGL_COMPARE_ALWAYS;
    desc.color_mask = 0xF;
    VglPipeline* pipeline = vglPipelineCreate(context, shader, &desc);
    CHECK(pipeline != NULL);
    if (!pipeline) return 1;
    CHECK_STATUS(vglPipelineAttribute(pipeline, 0, 0, VGL_VERTEX_F32X2, 0, 8, 0), VGL_OK);
    float vertices[] = {
        -1.0f, -1.0f,
         3.0f, -1.0f,
        -1.0f,  3.0f
    };
    VglBuffer* vertex_buffer = vglBufferCreate(context, sizeof(vertices),
        VGL_BUFFER_VERTEX | VGL_BUFFER_MAP_WRITE);
    CHECK(vertex_buffer != NULL);
    CHECK_STATUS(vglBufferWrite(vertex_buffer, 0, vertices, sizeof(vertices)), VGL_OK);
    uint32_t image = 0;
    VglRenderPass* pass = NULL;
    CHECK_STATUS(vglSurfaceBeginFrame(surface, 1000000000ull, &image, &pass), VGL_OK);
    VglCommandBuffer* commands = begin_commands(context);
    if (!commands) return 1;
    CHECK_STATUS(vglCmdBeginRenderPass(commands, pass, VGL_CLEAR_COLOR,
        0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0), VGL_OK);
    CHECK_STATUS(vglCmdBindPipeline(commands, pipeline), VGL_OK);
    CHECK_STATUS(vglCmdBindVertexBuffer(commands, 0, vertex_buffer, 0), VGL_OK);
    CHECK_STATUS(vglCmdDraw(commands, 3, 1, 0, 0), VGL_OK);
    CHECK_STATUS(vglCmdEndRenderPass(commands), VGL_OK);
    CHECK_STATUS(vglCommandBufferEnd(commands), VGL_OK);
    CHECK_STATUS(vglCommandBufferSubmit(commands), VGL_OK);
    CHECK_STATUS(vglSurfaceEndFrame(surface), VGL_OK);
    VglTexture* color = vglSurfaceColorTexture(surface, image);
    unsigned char pixel[4] = {0, 0, 0, 0};
    read_center(color, pixel);
    CHECK(pixel[1] > 240 && pixel[0] < 16 && pixel[2] < 16 && pixel[3] > 240);
    vglCommandBufferDestroy(commands);
    vglBufferDestroy(vertex_buffer);
    vglPipelineDestroy(pipeline);
    vglShaderDestroy(shader);
    vglSurfaceDestroy(surface);
    return 0;
}

static int test_shader_failure(VglContext* context) {
    VglShader* shader = vglShaderCreate(context,
        "this is not glsl", fragment_source, NULL);
    CHECK(shader != NULL);
    if (!shader) return 1;
    CHECK(vglShaderProgram(shader) == 0);
    CHECK(strlen(vglShaderLog(shader)) > 0);
    CHECK(vglContextLastStatus(context) == VGL_SHADER_INVALID);
    vglShaderDestroy(shader);

    VglShader* compute = vglShaderCreate(context, vertex_source, fragment_source,
        "#version 410 core\nlayout(local_size_x = 1) in;\nvoid main() {}\n");
    CHECK(compute != NULL);
    CHECK(vglShaderProgram(compute) == 0);
    CHECK(vglContextLastStatus(context) == VGL_UNSUPPORTED);
    vglShaderDestroy(compute);
    return 0;
}

static int test_texture_roundtrip(VglContext* context) {
    VglTexture* texture = vglTextureCreate(context, VGL_FORMAT_R8G8B8A8_UNORM,
        2, 2, 1, 1, 1, 1, VGL_TEXTURE_SAMPLED | VGL_TEXTURE_COPY_SOURCE);
    CHECK(texture != NULL);
    if (!texture) return 1;
    unsigned char pixels[16] = {
        255, 0, 0, 255,    0, 255, 0, 255,
        0, 0, 255, 255,    255, 255, 0, 255
    };
    CHECK_STATUS(vglTextureUpload(texture, 0, 0, 0, 0, 0, 2, 2, 1, 0, 0,
        pixels, sizeof(pixels)), VGL_OK);
    unsigned char readback[16];
    memset(readback, 0, sizeof(readback));
    CHECK_STATUS(vglTextureRead(texture, 0, 0, 0, 0, 0, 2, 2, 1, 0, 0,
        readback, sizeof(readback)), VGL_OK);
    CHECK(memcmp(pixels, readback, sizeof(pixels)) == 0);
    vglTextureDestroy(texture);
    return 0;
}

static int test_fbo(VglContext* context) {
    VglTexture* texture = vglTextureCreate(context, VGL_FORMAT_R8G8B8A8_UNORM,
        16, 16, 1, 1, 1, 1, VGL_TEXTURE_COLOR_ATTACHMENT | VGL_TEXTURE_SAMPLED);
    CHECK(texture != NULL);
    if (!texture) return 1;
    VglTextureView* view = vglTextureViewCreate(texture, 0, 1, 0, 1);
    CHECK(view != NULL);
    VglRenderPass* pass = vglRenderPassCreate(context, 16, 16);
    CHECK(pass != NULL);
    CHECK_STATUS(vglRenderPassColor(pass, 0, view), VGL_OK);
    CHECK_STATUS(vglRenderPassFinalize(pass), VGL_OK);
    VglCommandBuffer* commands = begin_commands(context);
    if (!commands) return 1;
    CHECK_STATUS(vglCmdBeginRenderPass(commands, pass, VGL_CLEAR_COLOR,
        0.0f, 0.0f, 1.0f, 1.0f, 1.0f, 0), VGL_OK);
    CHECK_STATUS(vglCmdEndRenderPass(commands), VGL_OK);
    CHECK_STATUS(vglCommandBufferEnd(commands), VGL_OK);
    CHECK_STATUS(vglCommandBufferSubmit(commands), VGL_OK);
    unsigned char pixel[4] = {0, 0, 0, 0};
    read_center(texture, pixel);
    CHECK(pixel[2] == 255 && pixel[0] == 0 && pixel[1] == 0 && pixel[3] == 255);
    vglCommandBufferDestroy(commands);
    vglRenderPassDestroy(pass);
    vglTextureViewDestroy(view);
    vglTextureDestroy(texture);
    return 0;
}


static int test_buffer_texture_copy(VglContext* context) {
    VglBuffer* buffer = vglBufferCreate(context, 16 * 16 * 4,
        VGL_BUFFER_COPY_SOURCE | VGL_BUFFER_COPY_DESTINATION | VGL_BUFFER_MAP_READ | VGL_BUFFER_MAP_WRITE);
    CHECK(buffer != NULL);
    if (!buffer) return 1;
    unsigned char source[16 * 16 * 4];
    for (int i = 0; i < (int)sizeof(source); i += 1) source[i] = (unsigned char)(i % 251);
    CHECK_STATUS(vglBufferWrite(buffer, 0, source, sizeof(source)), VGL_OK);
    VglTexture* texture = vglTextureCreate(context, VGL_FORMAT_R8G8B8A8_UNORM,
        16, 16, 1, 1, 1, 1, VGL_TEXTURE_SAMPLED | VGL_TEXTURE_COPY_DESTINATION | VGL_TEXTURE_COPY_SOURCE);
    CHECK(texture != NULL);
    if (!texture) return 1;
    VglCommandBuffer* commands = begin_commands(context);
    CHECK_STATUS(vglCmdCopyBufferToTexture(commands, buffer, 0, 16, 16, texture,
        0, 0, 0, 0, 0, 16, 16, 1), VGL_OK);
    CHECK_STATUS(vglCommandBufferEnd(commands), VGL_OK);
    CHECK_STATUS(vglCommandBufferSubmit(commands), VGL_OK);
    unsigned char uploaded[16 * 16 * 4];
    memset(uploaded, 0, sizeof(uploaded));
    CHECK_STATUS(vglTextureRead(texture, 0, 0, 0, 0, 0, 16, 16, 1, 0, 0,
        uploaded, sizeof(uploaded)), VGL_OK);
    CHECK(memcmp(source, uploaded, sizeof(source)) == 0);

    VglBuffer* readback = vglBufferCreate(context, 16 * 16 * 4,
        VGL_BUFFER_COPY_DESTINATION | VGL_BUFFER_MAP_READ);
    CHECK(readback != NULL);
    VglCommandBuffer* second = begin_commands(context);
    CHECK_STATUS(vglCmdCopyTextureToBuffer(second, texture, 0, 0, 0, 0, 0, 16, 16, 1,
        readback, 0, 16, 16), VGL_OK);
    CHECK_STATUS(vglCommandBufferEnd(second), VGL_OK);
    CHECK_STATUS(vglCommandBufferSubmit(second), VGL_OK);
    unsigned char copied[16 * 16 * 4];
    memset(copied, 0, sizeof(copied));
    CHECK_STATUS(vglBufferRead(readback, 0, copied, sizeof(copied)), VGL_OK);
    CHECK(memcmp(source, copied, sizeof(source)) == 0);
    vglCommandBufferDestroy(second);
    vglBufferDestroy(readback);
    vglCommandBufferDestroy(commands);
    vglTextureDestroy(texture);
    vglBufferDestroy(buffer);
    return 0;
}

static int test_bounds(VglContext* context) {
    VglBuffer* buffer = vglBufferCreate(context, 16, VGL_BUFFER_COPY_DESTINATION);
    CHECK(buffer != NULL);
    if (!buffer) return 1;
    unsigned char data[32] = {0};
    CHECK_STATUS(vglBufferWrite(buffer, 8, data, 16), VGL_INVALID_ARGUMENT);
    CHECK_STATUS(vglBufferRead(buffer, 17, data, 1), VGL_INVALID_ARGUMENT);
    CHECK_STATUS(vglBufferWrite(NULL, 0, data, 1), VGL_INVALID_ARGUMENT);
    VglTexture* texture = vglTextureCreate(context, VGL_FORMAT_R8G8B8A8_UNORM,
        4, 4, 1, 1, 1, 1, VGL_TEXTURE_SAMPLED);
    CHECK(texture != NULL);
    CHECK_STATUS(vglTextureUpload(texture, 0, 0, 3, 0, 0, 2, 1, 1, 0, 0,
        data, sizeof(data)), VGL_INVALID_ARGUMENT);
    CHECK_STATUS(vglTextureRead(texture, 1, 0, 0, 0, 0, 1, 1, 1, 0, 0,
        data, sizeof(data)), VGL_INVALID_ARGUMENT);
    VglCommandBuffer* commands = begin_commands(context);
    CHECK_STATUS(vglCmdDraw(commands, 0, 1, 0, 0), VGL_INVALID_ARGUMENT);
    CHECK_STATUS(vglCmdDispatch(commands, 1, 1, 1), VGL_UNSUPPORTED);
    CHECK_STATUS(vglCmdBindVertexBuffer(commands, 16, buffer, 0), VGL_INVALID_ARGUMENT);
    CHECK_STATUS(vglCommandBufferEnd(commands), VGL_OK);
    vglCommandBufferDestroy(commands);
    vglTextureDestroy(texture);
    vglBufferDestroy(buffer);
    CHECK(vglContextInfo(NULL, NULL) == VGL_INVALID_ARGUMENT);
    CHECK(vglBufferCreate(NULL, 16, 0) == NULL);
    return 0;
}

static int test_fence(VglContext* context) {
    VglFence* fence = vglFenceCreate(context);
    CHECK(fence != NULL);
    if (!fence) return 1;
    CHECK_STATUS(vglFenceSignal(fence), VGL_OK);
    CHECK_STATUS(vglFenceWait(fence, 1000000000ull), VGL_OK);
    int32_t ready = 0;
    CHECK_STATUS(vglFencePoll(fence, &ready), VGL_OK);
    CHECK(ready == 1);
    vglFenceDestroy(fence);
    VglFence* second = vglFenceCreate(context);
    CHECK(second != NULL);
    CHECK_STATUS(vglFenceSignal(second), VGL_OK);
    CHECK_STATUS(vglFenceWait(second, 0), VGL_TIMEOUT);
    vglFenceDestroy(second);
    return 0;
}

static int test_queries(VglContext* context) {
    VglQuerySet* timestamps = vglQuerySetCreate(context, VGL_QUERY_TIMESTAMP, 2);
    CHECK(timestamps != NULL);
    if (timestamps) {
        VglCommandBuffer* commands = begin_commands(context);
        CHECK_STATUS(vglCmdWriteTimestamp(commands, timestamps, 0), VGL_OK);
        CHECK_STATUS(vglCmdWriteTimestamp(commands, timestamps, 1), VGL_OK);
        CHECK_STATUS(vglCommandBufferEnd(commands), VGL_OK);
        CHECK_STATUS(vglCommandBufferSubmit(commands), VGL_OK);
        uint64_t first = 0, second = 0;
        CHECK_STATUS(vglQueryWait(timestamps, 0, 1000000000ull, &first), VGL_OK);
        CHECK_STATUS(vglQueryWait(timestamps, 1, 1000000000ull, &second), VGL_OK);
        CHECK(second >= first);
        CHECK_STATUS(vglQueryRead(timestamps, 2, &first), VGL_INVALID_ARGUMENT);
        vglCommandBufferDestroy(commands);
        vglQuerySetDestroy(timestamps);
    }
    VglQuerySet* occlusion = vglQuerySetCreate(context, VGL_QUERY_OCCLUSION, 1);
    CHECK(occlusion != NULL);
    if (occlusion) vglQuerySetDestroy(occlusion);
    return 0;
}

static int test_surface_ring(VglContext* context) {
    VglSurface* surface = vglSurfaceCreate(context, 32, 32,
        VGL_FORMAT_R8G8B8A8_UNORM, 3, VGL_FORMAT_UNKNOWN, 0);
    CHECK(surface != NULL);
    if (!surface) return 1;
    for (int frame = 0; frame < 5; frame += 1) {
        uint32_t image = 0;
        VglRenderPass* pass = NULL;
        CHECK_STATUS(vglSurfaceBeginFrame(surface, 1000000000ull, &image, &pass), VGL_OK);
        VglCommandBuffer* commands = begin_commands(context);
        CHECK_STATUS(vglCmdBeginRenderPass(commands, pass, VGL_CLEAR_COLOR,
            frame == 0 ? 1.0f : 0.0f, frame == 0 ? 0.0f : 1.0f, 0.0f, 1.0f, 1.0f, 0), VGL_OK);
        CHECK_STATUS(vglCmdEndRenderPass(commands), VGL_OK);
        CHECK_STATUS(vglCommandBufferEnd(commands), VGL_OK);
        CHECK_STATUS(vglCommandBufferSubmit(commands), VGL_OK);
        CHECK_STATUS(vglSurfaceEndFrame(surface), VGL_OK);
        vglCommandBufferDestroy(commands);
    }
    CHECK_STATUS(vglSurfaceResize(surface, 48, 24), VGL_OK);
    int32_t width = 0, height = 0;
    CHECK_STATUS(vglSurfaceSize(surface, &width, &height), VGL_OK);
    CHECK(width == 48 && height == 24);
    vglSurfaceDestroy(surface);
    return 0;
}

static int test_barrier(VglContext* context) {
    VglSurface* surface = vglSurfaceCreate(context, 8, 8,
        VGL_FORMAT_R8G8B8A8_UNORM, 2, VGL_FORMAT_UNKNOWN, 0);
    CHECK(surface != NULL);
    if (!surface) return 1;
    uint32_t image = 0;
    VglRenderPass* pass = NULL;
    CHECK_STATUS(vglSurfaceBeginFrame(surface, 1000000000ull, &image, &pass), VGL_OK);
    VglCommandBuffer* commands = begin_commands(context);
    CHECK_STATUS(vglCmdBeginRenderPass(commands, pass, VGL_CLEAR_COLOR, 0, 0, 0, 1, 1, 0), VGL_OK);
    CHECK_STATUS(vglCmdBarrier(commands, VGL_BARRIER_ALL), VGL_OK);
    CHECK_STATUS(vglCmdBarrier(commands, VGL_BARRIER_TEXTURE_FETCH | VGL_BARRIER_FRAMEBUFFER), VGL_OK);
    CHECK_STATUS(vglCmdDebugLabel(commands, "harness"), VGL_OK);
    CHECK_STATUS(vglCmdEndRenderPass(commands), VGL_OK);
    CHECK_STATUS(vglCommandBufferEnd(commands), VGL_OK);
    CHECK_STATUS(vglCommandBufferSubmit(commands), VGL_OK);
    CHECK_STATUS(vglSurfaceEndFrame(surface), VGL_OK);
    vglCommandBufferDestroy(commands);
    vglSurfaceDestroy(surface);
    return 0;
}

static int test_missing_context(void) {
    VglContext* gles = vglContextCreate(VGL_API_GLES, 0);
    CHECK(gles == NULL);
    CHECK(vglContextAdopt(VGL_API_GLES) == NULL);
    CHECK(vglContextCheck(NULL) == VGL_INVALID_ARGUMENT);
    CHECK(vglSurfaceCreate(NULL, 1, 1, VGL_FORMAT_R8G8B8A8_UNORM, 2, 0, 0) == NULL);
    CHECK(strcmp(vglStatusName(VGL_OK), "ok") == 0);
    CHECK(strcmp(vglStatusName(VGL_SHADER_INVALID), "shader_invalid") == 0);
    return 0;
}

int main(void) {
    VglContext* context = vglContextCreate(VGL_API_DESKTOP, 1);
    if (!context) {
        fprintf(stderr, "CGL context creation failed\n");
        return 2;
    }
    test_context(context);
    test_clear(context);
    test_triangle(context);
    test_shader_failure(context);
    test_texture_roundtrip(context);
    test_fbo(context);
    test_buffer_texture_copy(context);
    test_bounds(context);
    test_fence(context);
    test_queries(context);
    test_surface_ring(context);
    test_barrier(context);
    test_missing_context();
    int32_t debug_count = vglDebugMessageCount(context);
    printf("opengl harness: %d checks, %d failures, %d debug messages\n",
        checks, failures, debug_count);
    vglContextDestroy(context);
    return failures == 0 ? 0 : 1;
}
