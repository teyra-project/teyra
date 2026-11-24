// Native Vulkan shim harness.
//
// Runs without a window: offscreen clear + triangle at 64x64, SPIR-V graphics
// pipeline, buffer and texture upload/readback, explicit barriers and a
// compute dispatch. Exits non-zero on the first failed expectation. When the
// Khronos validation layer is installed the instance enables it and the run
// fails if the layer reported a warning/error.
#include "../vulkan.h"
#include "shaders.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ARRAY_COUNT(value) ((uint32_t)(sizeof(value) / sizeof((value)[0])))

static int g_failures = 0;

static void fail_message(const char *operation) {
    char message[VEYRA_VK_ERROR_BYTES];
    const int32_t length = veyra_vk_last_error(message, (uint32_t)sizeof(message));
    if (length < 0) message[0] = '\0';
    fprintf(stderr, "FAIL %s: %s\n", operation, message);
    g_failures += 1;
}

static int expect_ok(int32_t status, const char *operation) {
    if (status != VEYRA_VK_OK) { fail_message(operation); return 0; }
    return 1;
}

static int expect_status(int32_t status, int32_t expected, const char *operation) {
    if (status != expected) {
        fprintf(stderr, "FAIL %s: expected %s, got %s\n", operation,
                veyra_vk_status_name(expected), veyra_vk_status_name(status));
        fail_message(operation);
        return 0;
    }
    return 1;
}

static int expect_true(int condition, const char *what) {
    if (!condition) { fprintf(stderr, "FAIL %s\n", what); g_failures += 1; return 0; }
    return 1;
}

// Vulkan numeric values used by the harness. These are part of the shim ABI.
enum {
    FORMAT_RGBA8_UNORM = 37,
    USAGE_TRANSFER_SRC = 0x0001,
    USAGE_TRANSFER_DST = 0x0002,
    USAGE_SAMPLED = 0x0004,
    USAGE_STORAGE = 0x0008,
    USAGE_COLOR_ATTACHMENT = 0x0010,
    BUFFER_TRANSFER_SRC = 0x0001,
    BUFFER_TRANSFER_DST = 0x0002,
    BUFFER_STORAGE = 0x0020,
    LAYOUT_UNDEFINED = 0,
    LAYOUT_COLOR_ATTACHMENT = 2,
    LAYOUT_SHADER_READ = 5,
    LAYOUT_TRANSFER_SRC = 6,
    LAYOUT_TRANSFER_DST = 7,
    STAGE_TOP = 0x00000001,
    STAGE_COLOR_ATTACHMENT = 0x00000400,
    STAGE_COMPUTE = 0x00000800,
    STAGE_TRANSFER = 0x00001000,
    STAGE_HOST = 0x00004000,
    ACCESS_TRANSFER_READ = 0x00000800,
    ACCESS_TRANSFER_WRITE = 0x00001000,
    ACCESS_COLOR_WRITE = 0x00000100,
    ACCESS_SHADER_READ = 0x00000020,
    ACCESS_SHADER_WRITE = 0x00000040,
    ACCESS_HOST_READ = 0x00002000,
    ACCESS_HOST_WRITE = 0x00004000,
    FORMAT_RG32_SFLOAT = 103,
    FORMAT_RGBA32_SFLOAT = 109
};

typedef struct vertex {
    float position[2];
    float color[4];
} vertex;

static const vertex k_vertices[3] = {
    { { -0.75f, -0.75f }, { 1.0f, 0.0f, 1.0f, 1.0f } },
    { {  0.75f, -0.75f }, { 1.0f, 0.0f, 1.0f, 1.0f } },
    { {  0.0f,   0.75f }, { 1.0f, 0.0f, 1.0f, 1.0f } }
};

static int graphics_clear_and_triangle(veyra_vk_device *device, veyra_vk_command_buffer *command,
                                       veyra_vk_fence *fence) {
    veyra_vk_texture *color = NULL;
    veyra_vk_texture *depth = NULL;
    veyra_vk_buffer *vertices = NULL;
    veyra_vk_buffer *readback = NULL;
    veyra_vk_render_pass *pass = NULL;
    veyra_vk_framebuffer *framebuffer = NULL;
    veyra_vk_shader *vertex_shader = NULL;
    veyra_vk_shader *fragment_shader = NULL;
    veyra_vk_pipeline *pipeline = NULL;
    int result = 0;
    if (!expect_ok(veyra_vk_texture_create(device, 64, 64, 1, 1, 1, 1, FORMAT_RGBA8_UNORM,
                                           USAGE_COLOR_ATTACHMENT | USAGE_TRANSFER_SRC,
                                           &color), "color texture")) goto done;
    const uint32_t formats[1] = { FORMAT_RGBA8_UNORM };
    if (!expect_ok(veyra_vk_render_pass_create(device, formats, 1, 1, VEYRA_VK_CLEAR, VEYRA_VK_STORE,
                                               LAYOUT_COLOR_ATTACHMENT, LAYOUT_TRANSFER_SRC,
                                               0, 0, 0, 0, 0, 0, &pass), "render pass")) goto done;
    void *attachments[1] = { color };
    if (!expect_ok(veyra_vk_framebuffer_create(device, pass, attachments, 1, 64, 64, &framebuffer),
                   "framebuffer")) goto done;
    if (!expect_ok(veyra_vk_buffer_create(device, sizeof(k_vertices), BUFFER_TRANSFER_DST, 1, &vertices),
                   "vertex buffer")) goto done;
    if (!expect_ok(veyra_vk_buffer_write(vertices, 0, k_vertices, sizeof(k_vertices)), "vertex write")) goto done;
    if (!expect_ok(veyra_vk_buffer_create(device, 64 * 64 * 4, BUFFER_TRANSFER_DST, 1, &readback),
                   "readback buffer")) goto done;
    if (!expect_ok(veyra_vk_shader_create(device, veyra_test_triangle_vert_spv, veyra_test_triangle_vert_spv_len, &vertex_shader),
                   "vertex shader")) goto done;
    if (!expect_ok(veyra_vk_shader_create(device, veyra_test_triangle_frag_spv, veyra_test_triangle_frag_spv_len, &fragment_shader),
                   "fragment shader")) goto done;
    const uint32_t attributes[6] = { 0, FORMAT_RG32_SFLOAT, 0, 1, FORMAT_RGBA32_SFLOAT, 8 };
    if (!expect_ok(veyra_vk_graphics_pipeline_create(device, pass, vertex_shader, fragment_shader,
                                                     "main", "main", attributes, 2, sizeof(vertex),
                                                     NULL, 0, 1, 0, 0, &pipeline),
                   "graphics pipeline")) goto done;
    if (!expect_ok(veyra_vk_command_reset(command), "command reset")) goto done;
    if (!expect_ok(veyra_vk_command_begin(command, 1), "command begin")) goto done;
    if (!expect_ok(veyra_vk_cmd_barrier_texture(command, color, STAGE_TOP, STAGE_COLOR_ATTACHMENT,
                                                0, ACCESS_COLOR_WRITE, LAYOUT_UNDEFINED,
                                                LAYOUT_COLOR_ATTACHMENT, 0, 1, 0, 1),
                   "barrier to color attachment")) goto done;
    const float clear[4] = { 0.25f, 0.5f, 0.75f, 1.0f };
    if (!expect_ok(veyra_vk_cmd_begin_render_pass(command, pass, framebuffer, clear, 1, 1.0f, 0, 0),
                   "begin render pass")) goto done;
    if (!expect_ok(veyra_vk_cmd_bind_graphics_pipeline(command, pipeline), "bind graphics pipeline")) goto done;
    if (!expect_ok(veyra_vk_cmd_set_viewport(command, 0.0f, 0.0f, 64.0f, 64.0f, 0.0f, 1.0f), "viewport")) goto done;
    if (!expect_ok(veyra_vk_cmd_set_scissor(command, 0, 0, 64, 64), "scissor")) goto done;
    if (!expect_ok(veyra_vk_cmd_bind_vertex_buffer(command, 0, vertices, 0), "bind vertex buffer")) goto done;
    if (!expect_ok(veyra_vk_cmd_draw(command, 3, 1, 0, 0), "draw")) goto done;
    if (!expect_ok(veyra_vk_cmd_end_render_pass(command), "end render pass")) goto done;
    if (!expect_ok(veyra_vk_cmd_barrier_texture(command, color, STAGE_COLOR_ATTACHMENT, STAGE_TRANSFER,
                                                ACCESS_COLOR_WRITE, ACCESS_TRANSFER_READ,
                                                LAYOUT_TRANSFER_SRC, LAYOUT_TRANSFER_SRC, 0, 1, 0, 1),
                   "barrier to transfer source")) goto done;
    if (!expect_ok(veyra_vk_cmd_copy_texture_to_buffer(command, color, 0, 0, 0, 0, 0, 64, 64, 1,
                                                       readback, 0, 64 * 4, 64),
                   "copy color to buffer")) goto done;
    if (!expect_ok(veyra_vk_cmd_barrier_global(command, STAGE_TRANSFER, STAGE_HOST,
                                               ACCESS_TRANSFER_WRITE, ACCESS_HOST_READ),
                   "barrier to host")) goto done;
    if (!expect_ok(veyra_vk_command_end(command), "command end")) goto done;
    if (!expect_ok(veyra_vk_fence_reset(fence), "fence reset")) goto done;
    if (!expect_ok(veyra_vk_queue_submit(device, command, NULL, 0, NULL, fence), "submit triangle")) goto done;
    if (!expect_ok(veyra_vk_fence_wait(fence, 5000000000ull), "wait triangle")) goto done;
    uint8_t pixels[64 * 64 * 4];
    if (!expect_ok(veyra_vk_buffer_read(readback, 0, pixels, sizeof(pixels)), "read color pixels")) goto done;
    const uint8_t corner[4] = { pixels[0], pixels[1], pixels[2], pixels[3] };
    const uint8_t center[4] = { pixels[(32 * 64 + 32) * 4 + 0], pixels[(32 * 64 + 32) * 4 + 1],
                                pixels[(32 * 64 + 32) * 4 + 2], pixels[(32 * 64 + 32) * 4 + 3] };
    if (!expect_true(corner[0] >= 62 && corner[0] <= 66 && corner[1] >= 126 && corner[1] <= 130 &&
                     corner[2] >= 189 && corner[2] <= 193 && corner[3] == 255, "clear corner pixel")) goto done;
    if (!expect_true(center[0] >= 250 && center[1] <= 5 && center[2] >= 250 && center[3] == 255,
                     "triangle center pixel")) goto done;
    result = 1;
done:
    veyra_vk_pipeline_destroy(pipeline);
    veyra_vk_shader_destroy(fragment_shader);
    veyra_vk_shader_destroy(vertex_shader);
    veyra_vk_buffer_destroy(readback);
    veyra_vk_buffer_destroy(vertices);
    veyra_vk_framebuffer_destroy(framebuffer);
    veyra_vk_render_pass_destroy(pass);
    veyra_vk_texture_destroy(depth);
    veyra_vk_texture_destroy(color);
    return result;
}

static int texture_upload_readback(veyra_vk_device *device, veyra_vk_command_buffer *command,
                                   veyra_vk_fence *fence) {
    veyra_vk_texture *texture = NULL;
    veyra_vk_buffer *staging = NULL;
    veyra_vk_buffer *readback = NULL;
    veyra_vk_sampler *sampler = NULL;
    int result = 0;
    if (!expect_ok(veyra_vk_texture_create(device, 4, 4, 1, 1, 1, 1, FORMAT_RGBA8_UNORM,
                                           USAGE_SAMPLED | USAGE_TRANSFER_SRC | USAGE_TRANSFER_DST,
                                           &texture), "upload texture")) goto done;
    if (!expect_ok(veyra_vk_sampler_create(device, VEYRA_VK_FILTER_NEAREST, VEYRA_VK_FILTER_NEAREST,
                                           VEYRA_VK_MIPMAP_NEAREST, VEYRA_VK_ADDRESS_CLAMP_EDGE,
                                           VEYRA_VK_ADDRESS_CLAMP_EDGE, VEYRA_VK_ADDRESS_CLAMP_EDGE,
                                           0.0f, 0.0f, 1.0f, &sampler), "sampler")) goto done;
    uint8_t source[4 * 4 * 4];
    uint32_t index = 0;
    while (index < 16) {
        source[index * 4 + 0] = (uint8_t)(index * 16);
        source[index * 4 + 1] = (uint8_t)(255 - index * 16);
        source[index * 4 + 2] = (uint8_t)(index * 3);
        source[index * 4 + 3] = 255;
        index += 1;
    }
    if (!expect_ok(veyra_vk_buffer_create(device, sizeof(source), BUFFER_TRANSFER_SRC, 1, &staging),
                   "staging buffer")) goto done;
    if (!expect_ok(veyra_vk_buffer_write(staging, 0, source, sizeof(source)), "staging write")) goto done;
    if (!expect_ok(veyra_vk_buffer_create(device, sizeof(source), BUFFER_TRANSFER_DST, 1, &readback),
                   "texture readback buffer")) goto done;
    if (!expect_ok(veyra_vk_command_reset(command), "command reset")) goto done;
    if (!expect_ok(veyra_vk_command_begin(command, 1), "command begin")) goto done;
    if (!expect_ok(veyra_vk_cmd_barrier_texture(command, texture, STAGE_TOP, STAGE_TRANSFER,
                                                0, ACCESS_TRANSFER_WRITE, LAYOUT_UNDEFINED,
                                                LAYOUT_TRANSFER_DST, 0, 1, 0, 1),
                   "barrier to transfer destination")) goto done;
    if (!expect_ok(veyra_vk_cmd_copy_buffer_to_texture(command, staging, 0, 16, 4, texture, 0, 0, 0, 0, 0, 4, 4, 1),
                   "copy staging to texture")) goto done;
    if (!expect_ok(veyra_vk_cmd_barrier_texture(command, texture, STAGE_TRANSFER, STAGE_TRANSFER,
                                                ACCESS_TRANSFER_WRITE, ACCESS_TRANSFER_READ,
                                                LAYOUT_TRANSFER_DST, LAYOUT_TRANSFER_SRC, 0, 1, 0, 1),
                   "barrier destination to source")) goto done;
    if (!expect_ok(veyra_vk_cmd_copy_texture_to_buffer(command, texture, 0, 0, 0, 0, 0, 4, 4, 1,
                                                       readback, 0, 16, 4),
                   "copy texture to readback")) goto done;
    if (!expect_ok(veyra_vk_cmd_barrier_global(command, STAGE_TRANSFER, STAGE_HOST,
                                               ACCESS_TRANSFER_WRITE, ACCESS_HOST_READ),
                   "barrier readback to host")) goto done;
    if (!expect_ok(veyra_vk_command_end(command), "command end")) goto done;
    if (!expect_ok(veyra_vk_fence_reset(fence), "fence reset")) goto done;
    if (!expect_ok(veyra_vk_queue_submit(device, command, NULL, 0, NULL, fence), "submit texture")) goto done;
    if (!expect_ok(veyra_vk_fence_wait(fence, 5000000000ull), "wait texture")) goto done;
    uint8_t destination[4 * 4 * 4];
    if (!expect_ok(veyra_vk_buffer_read(readback, 0, destination, sizeof(destination)), "read texture pixels")) goto done;
    if (!expect_true(memcmp(source, destination, sizeof(source)) == 0, "texture round-trip bytes")) goto done;
    result = 1;
done:
    veyra_vk_sampler_destroy(sampler);
    veyra_vk_buffer_destroy(readback);
    veyra_vk_buffer_destroy(staging);
    veyra_vk_texture_destroy(texture);
    return result;
}

static int compute_storage(veyra_vk_device *device, veyra_vk_command_buffer *command,
                           veyra_vk_fence *fence) {
    veyra_vk_buffer *storage = NULL;
    veyra_vk_shader *shader = NULL;
    veyra_vk_descriptor_layout *layout = NULL;
    veyra_vk_descriptor_pool *pool = NULL;
    veyra_vk_descriptor_set *set = NULL;
    veyra_vk_pipeline *pipeline = NULL;
    int result = 0;
    const uint32_t element_count = 256;
    if (!expect_ok(veyra_vk_buffer_create(device, element_count * 4u, BUFFER_STORAGE, 1, &storage),
                   "storage buffer")) goto done;
    uint32_t zeroes[256];
    memset(zeroes, 0, sizeof(zeroes));
    if (!expect_ok(veyra_vk_buffer_write(storage, 0, zeroes, sizeof(zeroes)), "clear storage")) goto done;
    if (!expect_ok(veyra_vk_shader_create(device, veyra_test_increment_comp_spv, veyra_test_increment_comp_spv_len, &shader),
                   "compute shader")) goto done;
    const uint32_t bindings[4] = { 0, VEYRA_VK_BINDING_STORAGE_BUFFER, 0x20, 1 };
    if (!expect_ok(veyra_vk_descriptor_layout_create(device, bindings, 1, &layout), "descriptor layout")) goto done;
    if (!expect_ok(veyra_vk_descriptor_pool_create(device, 1, 0, 1, 0, 0, 0, &pool), "descriptor pool")) goto done;
    if (!expect_ok(veyra_vk_descriptor_set_alloc(pool, layout, &set), "descriptor set")) goto done;
    if (!expect_ok(veyra_vk_descriptor_set_write_storage(set, 0, storage, 0, 0), "write storage binding")) goto done;
    if (!expect_ok(veyra_vk_compute_pipeline_create(device, shader, "main", layout, 0, &pipeline), "compute pipeline")) goto done;
    if (!expect_ok(veyra_vk_command_reset(command), "command reset")) goto done;
    if (!expect_ok(veyra_vk_command_begin(command, 1), "command begin")) goto done;
    if (!expect_ok(veyra_vk_cmd_barrier_global(command, STAGE_HOST, STAGE_COMPUTE,
                                               ACCESS_HOST_WRITE, ACCESS_SHADER_READ | ACCESS_SHADER_WRITE),
                   "barrier host to compute")) goto done;
    if (!expect_ok(veyra_vk_cmd_bind_compute_pipeline(command, pipeline), "bind compute pipeline")) goto done;
    if (!expect_ok(veyra_vk_cmd_bind_descriptor_set(command, set, VEYRA_VK_BIND_COMPUTE), "bind compute descriptors")) goto done;
    if (!expect_ok(veyra_vk_cmd_dispatch(command, 4, 1, 1), "dispatch")) goto done;
    if (!expect_ok(veyra_vk_cmd_barrier_global(command, STAGE_COMPUTE, STAGE_HOST,
                                               ACCESS_SHADER_WRITE, ACCESS_HOST_READ),
                   "barrier compute to host")) goto done;
    if (!expect_ok(veyra_vk_command_end(command), "command end")) goto done;
    if (!expect_ok(veyra_vk_fence_reset(fence), "fence reset")) goto done;
    if (!expect_ok(veyra_vk_queue_submit(device, command, NULL, 0, NULL, fence), "submit compute")) goto done;
    if (!expect_ok(veyra_vk_fence_wait(fence, 5000000000ull), "wait compute")) goto done;
    uint32_t values[256];
    if (!expect_ok(veyra_vk_buffer_read(storage, 0, values, sizeof(values)), "read compute")) goto done;
    uint32_t index = 0;
    while (index < element_count) {
        if (values[index] != 1) {
            fprintf(stderr, "FAIL compute value[%u] = %u, expected 1\n", index, values[index]);
            g_failures += 1;
            goto done;
        }
        index += 1;
    }
    result = 1;
done:
    veyra_vk_pipeline_destroy(pipeline);
    veyra_vk_descriptor_pool_destroy(pool);
    veyra_vk_descriptor_layout_destroy(layout);
    veyra_vk_shader_destroy(shader);
    veyra_vk_buffer_destroy(storage);
    return result;
}

static void negative_checks(veyra_vk_instance *instance, veyra_vk_device *device) {
    expect_true(veyra_vk_abi_version() == VEYRA_VK_ABI_VERSION, "ABI version");
    uint32_t features = 0;
    expect_ok(veyra_vk_device_query(instance, 0, &features, NULL, NULL), "device query");
    expect_true((features & (VEYRA_VK_FEATURE_COMPUTE | VEYRA_VK_FEATURE_STORAGE_BUFFERS)) != 0,
                "compute and storage features");
    veyra_vk_device *rejected = NULL;
    const int32_t gate = veyra_vk_device_create(instance, 0, 1u << 31, 0xffffffffu, 0, &rejected);
    expect_status(gate, VEYRA_VK_UNSUPPORTED_FEATURE, "feature gate");
    expect_true(rejected == NULL, "feature gate leaves no device");
    veyra_vk_texture *texture = NULL;
    const int32_t samples = veyra_vk_texture_create(device, 4, 4, 1, 1, 1, 3, FORMAT_RGBA8_UNORM,
                                                    USAGE_TRANSFER_SRC, &texture);
    expect_status(samples, VEYRA_VK_INVALID_ARGUMENT, "invalid sample count");
    uint8_t bad_spirv[20] = { 0 };
    veyra_vk_shader *shader = NULL;
    const int32_t invalid_shader = veyra_vk_shader_create(device, bad_spirv, sizeof(bad_spirv), &shader);
    expect_status(invalid_shader, VEYRA_VK_SHADER_INVALID, "invalid SPIR-V magic");
}

int main(void) {
    printf("veyra vulkan shim %u\n", veyra_vk_abi_version());
    uint32_t provider[4] = { 0, 0, 0, 0 };
    if (!expect_ok(veyra_vk_provider_info(provider, 4), "provider info")) return 1;
    char provider_text[VEYRA_VK_ERROR_BYTES];
    snprintf(provider_text, sizeof(provider_text), "loader %u.%u, header %u, validation %s, debug-utils %s",
             (provider[0] >> 22) & 0x7f, (provider[0] >> 12) & 0x3ff,
             provider[1], provider[2] != 0 ? "present" : "absent", provider[3] != 0 ? "present" : "absent");
    printf("%s\n", provider_text);
    const int validation = provider[2] != 0 ? 1 : 0;
    veyra_vk_instance *instance = NULL;
    if (!expect_ok(veyra_vk_instance_create("Veyra Vulkan Harness", 1, 0, validation, 0, NULL, 0, &instance),
                   "instance create")) return 1;
    const uint32_t device_count = veyra_vk_device_count(instance);
    printf("devices %u\n", device_count);
    if (!expect_true(device_count > 0, "at least one physical device")) {
        veyra_vk_instance_destroy(instance);
        return 1;
    }
    char name[VEYRA_VK_MAX_HOST_NAME];
    char driver[VEYRA_VK_MAX_HOST_NAME];
    expect_ok(veyra_vk_device_name(instance, 0, name, sizeof(name)), "device name");
    expect_ok(veyra_vk_device_driver_info(instance, 0, driver, sizeof(driver)), "driver info");
    uint32_t features = 0;
    uint64_t limits[VEYRA_VK_LIMIT_COUNT];
    uint64_t properties[VEYRA_VK_PROP_COUNT];
    memset(limits, 0, sizeof(limits));
    memset(properties, 0, sizeof(properties));
    if (!expect_ok(veyra_vk_device_query(instance, 0, &features, limits, properties), "device query")) return 1;
    printf("adapter %s | driver %s | queue family %llu | max buffer %llu | samples %llu\n",
           name, driver, (unsigned long long)properties[VEYRA_VK_PROP_QUEUE_FAMILY],
           (unsigned long long)limits[VEYRA_VK_LIMIT_MAX_BUFFER_BYTES],
           (unsigned long long)limits[VEYRA_VK_LIMIT_MAX_SAMPLE_COUNT]);
    veyra_vk_device *device = NULL;
    if (!expect_ok(veyra_vk_device_create(instance, 0, VEYRA_VK_FEATURE_COMPUTE | VEYRA_VK_FEATURE_STORAGE_BUFFERS,
                                          0xffffffffu, validation, &device), "device create")) return 1;
    veyra_vk_command_pool *pool = NULL;
    veyra_vk_command_buffer *command = NULL;
    veyra_vk_fence *fence = NULL;
    if (!expect_ok(veyra_vk_command_pool_create(device, &pool), "command pool")) return 1;
    if (!expect_ok(veyra_vk_command_buffer_create(pool, &command), "command buffer")) return 1;
    if (!expect_ok(veyra_vk_fence_create(device, 0, &fence), "fence")) return 1;
    const int triangle = graphics_clear_and_triangle(device, command, fence);
    const int texture = texture_upload_readback(device, command, fence);
    const int compute = compute_storage(device, command, fence);
    negative_checks(instance, device);
    veyra_vk_pipeline_cache *cache = NULL;
    if (expect_ok(veyra_vk_pipeline_cache_create(device, NULL, 0, &cache), "pipeline cache")) {
        size_t size = 0;
        expect_ok(veyra_vk_pipeline_cache_size(cache, &size), "pipeline cache size");
        expect_true(size > 0, "pipeline cache has data");
        veyra_vk_pipeline_cache_destroy(cache);
    }
    expect_ok(veyra_vk_device_wait_idle(device), "wait idle");
    uint32_t instance_info[6];
    expect_ok(veyra_vk_instance_info(instance, instance_info, 6), "instance info");
    if (validation != 0) {
        printf("validation messages %u\n", instance_info[4]);
        expect_true(instance_info[4] == 0, "validation clean");
    } else {
        printf("validation layer absent: validation-clean run skipped\n");
    }
    veyra_vk_fence_destroy(fence);
    veyra_vk_command_buffer_destroy(command);
    veyra_vk_command_pool_destroy(pool);
    veyra_vk_device_destroy(device);
    veyra_vk_instance_destroy(instance);
    printf("triangle %s, texture %s, compute %s\n",
           triangle ? "ok" : "failed", texture ? "ok" : "failed", compute ? "ok" : "failed");
    if (g_failures == 0) {
        printf("VEYRA_VULKAN_SHIM_OK\n");
        return 0;
    }
    fprintf(stderr, "%d failure(s)\n", g_failures);
    return 1;
}
