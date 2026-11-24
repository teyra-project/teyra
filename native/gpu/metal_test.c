// C ABI harness for native/gpu/metal.h.
//
// This file is plain C. It includes only the shim header and proves that the
// Metal boundary is usable without Objective-C, C++ or Metal headers.
//
// Run after building the shim:
//   MTL_DEBUG_LAYER=1 ./build/native/metal_test

#include "metal.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

static int g_failures;
static int g_checks;

#define CHECK(condition)                                                        \
    do {                                                                        \
        g_checks += 1;                                                          \
        if (!(condition)) {                                                     \
            g_failures += 1;                                                    \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        }                                                                       \
    } while (0)

#define CHECK_STATUS(expression, expected)                                      \
    do {                                                                        \
        vg_metal_status actual_status = (expression);                           \
        g_checks += 1;                                                          \
        if (actual_status != (expected)) {                                      \
            g_failures += 1;                                                    \
            fprintf(stderr, "FAIL %s:%d: %s -> %s (%d), expected %s; %s\n",      \
                    __FILE__, __LINE__, #expression,                            \
                    vg_metal_status_name(actual_status), (int)actual_status,     \
                    vg_metal_status_name(expected), vg_metal_last_error());      \
        }                                                                       \
    } while (0)

static void check_pixel_rgba8(const uint8_t *pixels, uint32_t x, uint32_t y,
                              uint32_t width, uint8_t red, uint8_t green,
                              uint8_t blue, uint8_t alpha, int tolerance) {
    const uint8_t *pixel = pixels + ((size_t)y * width + x) * 4u;
    int dr = (int)pixel[0] - (int)red;
    int dg = (int)pixel[1] - (int)green;
    int db = (int)pixel[2] - (int)blue;
    int da = (int)pixel[3] - (int)alpha;
    if (dr < 0) dr = -dr;
    if (dg < 0) dg = -dg;
    if (db < 0) db = -db;
    if (da < 0) da = -da;
    g_checks += 1;
    if (dr > tolerance || dg > tolerance || db > tolerance || da > tolerance) {
        g_failures += 1;
        fprintf(stderr,
                "FAIL pixel (%u,%u) = (%u,%u,%u,%u), expected (%u,%u,%u,%u) "
                "tolerance %d\n",
                x, y, pixel[0], pixel[1], pixel[2], pixel[3], red, green, blue,
                alpha, tolerance);
    }
}

static vg_metal_texture_desc color_texture_desc(uint32_t width, uint32_t height) {
    vg_metal_texture_desc desc;
    memset(&desc, 0, sizeof(desc));
    desc.width = width;
    desc.height = height;
    desc.depth = 1;
    desc.mip_levels = 1;
    desc.array_layers = 1;
    desc.sample_count = 1;
    desc.format = VG_METAL_FORMAT_RGBA8_UNORM;
    desc.usage = VG_METAL_TEXTURE_USAGE_SAMPLED |
                 VG_METAL_TEXTURE_USAGE_RENDER_TARGET |
                 VG_METAL_TEXTURE_USAGE_COPY_SOURCE |
                 VG_METAL_TEXTURE_USAGE_COPY_DESTINATION |
                 VG_METAL_TEXTURE_USAGE_PIXEL_FORMAT_VIEW;
    desc.storage_mode = VG_METAL_STORAGE_SHARED;
    return desc;
}

static const char *const kTriangleSource =
    "#include <metal_stdlib>\n"
    "using namespace metal;\n"
    "struct VertexOut { float4 position [[position]]; };\n"
    "vertex VertexOut triangle_vertex(uint vid [[vertex_id]],\n"
    "        constant float2 *positions [[buffer(0)]]) {\n"
    "    VertexOut out;\n"
    "    out.position = float4(positions[vid], 0.0, 1.0);\n"
    "    return out;\n"
    "}\n"
    "fragment float4 triangle_fragment(VertexOut in [[stage_in]]) {\n"
    "    return float4(0.0, 1.0, 0.0, 1.0);\n"
    "}\n";

static int test_clear_and_triangle(vg_metal_device device, vg_metal_queue queue) {
    vg_metal_library library = NULL;
    vg_metal_pipeline pipeline = NULL;
    vg_metal_texture texture = NULL;
    vg_metal_render_pass pass = NULL;
    vg_metal_command_buffer command = NULL;
    vg_metal_buffer readback = NULL;
    uint8_t pixels[64 * 64 * 4];
    float positions[6] = {-0.5f, -0.5f, 0.5f, -0.5f, 0.0f, 0.5f};

    CHECK_STATUS(vg_metal_library_create_from_source(
                     device, kTriangleSource, strlen(kTriangleSource),
                     "triangle", 8, &library),
                 VG_METAL_OK);
    CHECK(library != NULL);
    CHECK(vg_metal_library_has_function(library, "triangle_vertex", 15) == 1);
    CHECK(vg_metal_library_has_function(library, "missing_vertex", 14) == 0);

    uint32_t color_format = VG_METAL_FORMAT_RGBA8_UNORM;
    vg_metal_pipeline_options pipeline_options;
    memset(&pipeline_options, 0, sizeof(pipeline_options));
    pipeline_options.write_mask = VG_METAL_COLOR_WRITE_ALL;
    pipeline_options.depth_compare = VG_METAL_DEPTH_COMPARE_ALWAYS;
    CHECK_STATUS(vg_metal_pipeline_create(
                     device, library, "triangle_vertex", 15, "triangle_fragment", 17,
                     NULL, 0, NULL, 0, &color_format, 1, 0, 1, &pipeline_options,
                     "triangle", 8, &pipeline),
                 VG_METAL_OK);
    CHECK(pipeline != NULL);

    vg_metal_texture_desc desc = color_texture_desc(64, 64);
    CHECK_STATUS(vg_metal_texture_create(device, &desc, "target", 6, &texture),
                 VG_METAL_OK);
    CHECK(texture != NULL);
    CHECK(vg_metal_texture_width(texture) == 64);
    CHECK(vg_metal_texture_height(texture) == 64);
    CHECK(vg_metal_texture_bytes_per_row(texture) == 64 * 4);

    CHECK_STATUS(vg_metal_render_pass_create(device, "pass", 4, &pass),
                 VG_METAL_OK);
    CHECK_STATUS(vg_metal_render_pass_set_color(pass, 0, texture,
                                                VG_METAL_LOAD_ACTION_CLEAR,
                                                VG_METAL_STORE_ACTION_STORE,
                                                0.25f, 0.5f, 0.75f, 1.0f),
                 VG_METAL_OK);
    CHECK_STATUS(vg_metal_command_buffer_create(queue, "frame", 5, &command),
                 VG_METAL_OK);
    CHECK_STATUS(vg_metal_command_buffer_begin_render_pass(command, pass),
                 VG_METAL_OK);
    CHECK_STATUS(vg_metal_command_buffer_set_pipeline(command, pipeline),
                 VG_METAL_OK);
    CHECK_STATUS(vg_metal_command_buffer_set_bytes(command, 0, 0, positions,
                                                   sizeof(positions)),
                 VG_METAL_OK);
    CHECK_STATUS(vg_metal_command_buffer_draw(command, 3, 1, 0, 0),
                 VG_METAL_OK);
    CHECK_STATUS(vg_metal_command_buffer_end_render_pass(command), VG_METAL_OK);
    CHECK_STATUS(vg_metal_command_buffer_commit(command), VG_METAL_OK);
    CHECK_STATUS(vg_metal_command_buffer_wait(command), VG_METAL_OK);
    CHECK(vg_metal_command_buffer_status(command) ==
          VG_METAL_COMMAND_STATUS_COMPLETED);

    memset(pixels, 0, sizeof(pixels));
    CHECK_STATUS(vg_metal_texture_read(texture, 0, 0, 0, 0, 0, 64, 64, 1,
                                       pixels, sizeof(pixels), 64 * 4, 0),
                 VG_METAL_OK);
    check_pixel_rgba8(pixels, 0, 0, 64, 64, 128, 191, 255, 2);
    check_pixel_rgba8(pixels, 32, 32, 64, 0, 255, 0, 255, 2);
    check_pixel_rgba8(pixels, 63, 63, 64, 64, 128, 191, 255, 2);

    /* The same target through an explicit blit to a shared buffer. */
    CHECK_STATUS(vg_metal_buffer_create(device, sizeof(pixels),
                                        VG_METAL_STORAGE_SHARED, "readback", 8,
                                        &readback),
                 VG_METAL_OK);
    CHECK_STATUS(vg_metal_command_buffer_create(queue, "readback", 8, &command),
                 VG_METAL_OK);
    CHECK_STATUS(vg_metal_command_buffer_copy_texture_to_buffer(
                     command, texture, 0, 0, 0, 0, 0, 64, 64, 1, readback, 0,
                     64 * 4, 64 * 64 * 4),
                 VG_METAL_OK);
    CHECK_STATUS(vg_metal_command_buffer_commit(command), VG_METAL_OK);
    CHECK_STATUS(vg_metal_command_buffer_wait(command), VG_METAL_OK);
    memset(pixels, 0, sizeof(pixels));
    CHECK_STATUS(vg_metal_buffer_read(readback, 0, pixels, sizeof(pixels)),
                 VG_METAL_OK);
    check_pixel_rgba8(pixels, 0, 0, 64, 64, 128, 191, 255, 2);
    check_pixel_rgba8(pixels, 32, 32, 64, 0, 255, 0, 255, 2);

    vg_metal_command_buffer_destroy(command);
    command = NULL;
    CHECK_STATUS(vg_metal_command_buffer_create(queue, "clear", 5, &command),
                 VG_METAL_OK);
    CHECK_STATUS(vg_metal_command_buffer_begin_render_pass(command, pass),
                 VG_METAL_OK);
    CHECK_STATUS(vg_metal_command_buffer_end_render_pass(command), VG_METAL_OK);
    CHECK_STATUS(vg_metal_command_buffer_commit(command), VG_METAL_OK);
    CHECK_STATUS(vg_metal_command_buffer_wait(command), VG_METAL_OK);
    memset(pixels, 0, sizeof(pixels));
    CHECK_STATUS(vg_metal_texture_read(texture, 0, 0, 0, 0, 0, 64, 64, 1,
                                       pixels, sizeof(pixels), 64 * 4, 0),
                 VG_METAL_OK);
    for (uint32_t y = 0; y < 64; y += 17) {
        for (uint32_t x = 0; x < 64; x += 19) {
            check_pixel_rgba8(pixels, x, y, 64, 64, 128, 191, 255, 2);
        }
    }

    vg_metal_command_buffer_destroy(command);
    vg_metal_buffer_destroy(readback);
    vg_metal_render_pass_destroy(pass);
    vg_metal_texture_destroy(texture);
    vg_metal_pipeline_destroy(pipeline);
    vg_metal_library_destroy(library);
    return 0;
}

static int test_buffer_upload(vg_metal_device device) {
    uint8_t pattern[256];
    uint8_t readback[256];
    vg_metal_buffer buffer = NULL;
    vg_metal_buffer private_buffer = NULL;
    for (uint32_t index = 0; index < 256; index += 1) {
        pattern[index] = (uint8_t)index;
    }
    CHECK_STATUS(vg_metal_buffer_create(device, 256, VG_METAL_STORAGE_SHARED,
                                        "upload", 6, &buffer),
                 VG_METAL_OK);
    CHECK(vg_metal_buffer_size(buffer) == 256);
    CHECK(vg_metal_buffer_storage_mode(buffer) == VG_METAL_STORAGE_SHARED);
    CHECK(vg_metal_buffer_cpu_address(buffer) != 0);
    CHECK_STATUS(vg_metal_buffer_write(buffer, 0, pattern, sizeof(pattern)),
                 VG_METAL_OK);
    CHECK_STATUS(vg_metal_buffer_write(buffer, 128, pattern + 128, 128),
                 VG_METAL_OK);
    memset(readback, 0, sizeof(readback));
    CHECK_STATUS(vg_metal_buffer_read(buffer, 0, readback, sizeof(readback)),
                 VG_METAL_OK);
    CHECK(memcmp(pattern, readback, sizeof(pattern)) == 0);
    CHECK(((const uint8_t *)(uintptr_t)vg_metal_buffer_cpu_address(buffer))[0] == 0);
    CHECK(((const uint8_t *)(uintptr_t)vg_metal_buffer_cpu_address(buffer))[255] == 255);

    CHECK_STATUS(vg_metal_buffer_write(buffer, 250, pattern, 16),
                 VG_METAL_ERROR_INVALID_ARGUMENT);
    CHECK_STATUS(vg_metal_buffer_read(buffer, 250, readback, 16),
                 VG_METAL_ERROR_INVALID_ARGUMENT);
    CHECK_STATUS(vg_metal_buffer_write(buffer, 0, NULL, 1),
                 VG_METAL_ERROR_INVALID_ARGUMENT);
    CHECK_STATUS(vg_metal_buffer_read(buffer, 0, NULL, 1),
                 VG_METAL_ERROR_INVALID_ARGUMENT);
    CHECK_STATUS(vg_metal_buffer_write(buffer, 0, pattern, 0),
                 VG_METAL_ERROR_INVALID_ARGUMENT);
    CHECK_STATUS(vg_metal_buffer_create(device, 0, VG_METAL_STORAGE_SHARED,
                                        NULL, 0, &private_buffer),
                 VG_METAL_ERROR_INVALID_ARGUMENT);
    CHECK(private_buffer == NULL);
    CHECK_STATUS(vg_metal_buffer_create(device, 256, 7, NULL, 0, &private_buffer),
                 VG_METAL_ERROR_INVALID_ARGUMENT);
    CHECK_STATUS(vg_metal_buffer_create(device, 256, VG_METAL_STORAGE_PRIVATE,
                                        "private", 7, &private_buffer),
                 VG_METAL_OK);
    CHECK(vg_metal_buffer_cpu_address(private_buffer) == 0);
    CHECK_STATUS(vg_metal_buffer_write(private_buffer, 0, pattern, 16),
                 VG_METAL_ERROR_INVALID_ARGUMENT);
    CHECK_STATUS(vg_metal_buffer_read(private_buffer, 0, readback, 16),
                 VG_METAL_ERROR_INVALID_ARGUMENT);
    vg_metal_buffer_destroy(private_buffer);
    vg_metal_buffer_destroy(buffer);
    return 0;
}

static int test_pipeline_failure(vg_metal_device device) {
    vg_metal_library library = NULL;
    vg_metal_library bad_library = NULL;
    vg_metal_pipeline pipeline = NULL;
    vg_metal_vertex_attribute attributes[1];
    uint32_t color_format = VG_METAL_FORMAT_RGBA8_UNORM;

    CHECK_STATUS(vg_metal_library_create_from_source(
                     device, kTriangleSource, strlen(kTriangleSource),
                     NULL, 0, &library),
                 VG_METAL_OK);
    CHECK_STATUS(vg_metal_library_create_from_source(device, "not metal", 9,
                                                     NULL, 0, &bad_library),
                 VG_METAL_ERROR_SHADER_INVALID);
    CHECK(bad_library == NULL);
    CHECK(vg_metal_last_error_length() != 0);

    CHECK_STATUS(vg_metal_pipeline_create(
                     device, library, "triangle_vertex", 15, "missing_fragment", 16,
                     NULL, 0, NULL, 0, &color_format, 1, 0, 1, NULL, NULL, 0,
                     &pipeline),
                 VG_METAL_ERROR_PIPELINE_INVALID);
    CHECK(pipeline == NULL);
    CHECK(vg_metal_last_error_length() != 0);

    CHECK_STATUS(vg_metal_pipeline_create(
                     device, library, "triangle_vertex", 15, "triangle_vertex", 15,
                     NULL, 0, NULL, 0, &color_format, 1, 0, 1, NULL, NULL, 0,
                     &pipeline),
                 VG_METAL_ERROR_PIPELINE_INVALID);
    CHECK(pipeline == NULL);

    attributes[0].location = 0;
    attributes[0].format = VG_METAL_VERTEX_FORMAT_FLOAT2;
    attributes[0].offset = 0;
    attributes[0].buffer_index = 0;
    CHECK_STATUS(vg_metal_pipeline_create(
                     device, library, "triangle_vertex", 15, "triangle_fragment", 17,
                     attributes, 1, NULL, 0, &color_format, 1, 0, 1, NULL, NULL, 0,
                     &pipeline),
                 VG_METAL_ERROR_INVALID_ARGUMENT);
    CHECK(pipeline == NULL);

    CHECK_STATUS(vg_metal_pipeline_create(
                     device, library, "triangle_vertex", 15, "triangle_fragment", 17,
                     NULL, 0, NULL, 0, &color_format, 9, 0, 1, NULL, NULL, 0,
                     &pipeline),
                 VG_METAL_ERROR_LIMIT_EXCEEDED);
    CHECK_STATUS(vg_metal_library_create_from_source(device, NULL, 1, NULL, 0,
                                                     &bad_library),
                 VG_METAL_ERROR_INVALID_ARGUMENT);
    CHECK_STATUS(vg_metal_library_create_from_source(device, "x", 0, NULL, 0,
                                                     &bad_library),
                 VG_METAL_ERROR_LIMIT_EXCEEDED);
    vg_metal_library_destroy(library);
    return 0;
}

static int test_command_bounds(vg_metal_device device, vg_metal_queue queue) {
    vg_metal_texture texture = NULL;
    vg_metal_texture depth = NULL;
    vg_metal_render_pass pass = NULL;
    vg_metal_render_pass empty_pass = NULL;
    vg_metal_command_buffer command = NULL;
    vg_metal_buffer buffer = NULL;
    vg_metal_library library = NULL;
    vg_metal_pipeline pipeline = NULL;
    vg_metal_pipeline pipeline_without_depth = NULL;
    vg_metal_texture_desc desc = color_texture_desc(64, 64);
    vg_metal_texture_desc depth_desc = desc;
    uint32_t color_format = VG_METAL_FORMAT_RGBA8_UNORM;
    uint8_t pixels[64 * 64 * 4];

    CHECK_STATUS(vg_metal_texture_create(device, &desc, NULL, 0, &texture),
                 VG_METAL_OK);
    depth_desc.format = VG_METAL_FORMAT_D32_FLOAT;
    depth_desc.usage = VG_METAL_TEXTURE_USAGE_DEPTH_STENCIL;
    CHECK_STATUS(vg_metal_texture_create(device, &depth_desc, NULL, 0, &depth),
                 VG_METAL_OK);
    CHECK_STATUS(vg_metal_render_pass_create(device, NULL, 0, &pass), VG_METAL_OK);
    CHECK_STATUS(vg_metal_render_pass_create(device, NULL, 0, &empty_pass),
                 VG_METAL_OK);
    CHECK_STATUS(vg_metal_render_pass_set_color(pass, 0, texture,
                                                VG_METAL_LOAD_ACTION_CLEAR,
                                                VG_METAL_STORE_ACTION_STORE,
                                                0.0f, 0.0f, 0.0f, 1.0f),
                 VG_METAL_OK);
    CHECK_STATUS(vg_metal_render_pass_set_depth(pass, depth,
                                                VG_METAL_LOAD_ACTION_CLEAR,
                                                VG_METAL_STORE_ACTION_DONT_CARE,
                                                1.0f),
                 VG_METAL_OK);
    CHECK_STATUS(vg_metal_render_pass_set_color(pass, 8, texture,
                                                VG_METAL_LOAD_ACTION_CLEAR,
                                                VG_METAL_STORE_ACTION_STORE,
                                                0.0f, 0.0f, 0.0f, 1.0f),
                 VG_METAL_ERROR_LIMIT_EXCEEDED);
    CHECK_STATUS(vg_metal_render_pass_set_color(pass, 1, depth,
                                                VG_METAL_LOAD_ACTION_CLEAR,
                                                VG_METAL_STORE_ACTION_STORE,
                                                0.0f, 0.0f, 0.0f, 1.0f),
                 VG_METAL_ERROR_INVALID_ARGUMENT);

    CHECK_STATUS(vg_metal_command_buffer_create(queue, NULL, 0, &command),
                 VG_METAL_OK);
    CHECK_STATUS(vg_metal_command_buffer_draw(command, 3, 1, 0, 0),
                 VG_METAL_ERROR_INVALID_STATE);
    CHECK_STATUS(vg_metal_command_buffer_end_render_pass(command),
                 VG_METAL_ERROR_INVALID_STATE);
    CHECK_STATUS(vg_metal_command_buffer_begin_render_pass(command, empty_pass),
                 VG_METAL_ERROR_INVALID_STATE);
    CHECK_STATUS(vg_metal_command_buffer_begin_render_pass(command, pass),
                 VG_METAL_OK);
    CHECK_STATUS(vg_metal_command_buffer_begin_render_pass(command, pass),
                 VG_METAL_ERROR_INVALID_STATE);
    CHECK_STATUS(vg_metal_command_buffer_set_buffer(command, 0, 31, NULL, 0),
                 VG_METAL_ERROR_LIMIT_EXCEEDED);
    CHECK_STATUS(vg_metal_command_buffer_set_buffer(command, 2, 0, NULL, 0),
                 VG_METAL_ERROR_INVALID_ARGUMENT);
    CHECK_STATUS(vg_metal_command_buffer_set_bytes(command, 0, 0, NULL, 0),
                 VG_METAL_ERROR_INVALID_ARGUMENT);
    CHECK_STATUS(vg_metal_command_buffer_commit(command),
                 VG_METAL_ERROR_INVALID_STATE);

    CHECK_STATUS(vg_metal_buffer_create(device, 64, VG_METAL_STORAGE_SHARED,
                                        NULL, 0, &buffer),
                 VG_METAL_OK);
    CHECK_STATUS(vg_metal_command_buffer_set_buffer(command, 0, 0, buffer, 65),
                 VG_METAL_ERROR_INVALID_ARGUMENT);
    CHECK_STATUS(vg_metal_command_buffer_set_buffer(command, 0, 0, buffer, 2),
                 VG_METAL_ERROR_INVALID_ARGUMENT);
    CHECK_STATUS(vg_metal_command_buffer_set_buffer(command, 0, 0, buffer, 64),
                 VG_METAL_ERROR_INVALID_ARGUMENT);
    CHECK_STATUS(vg_metal_command_buffer_set_buffer(command, 0, 0, buffer, 60),
                 VG_METAL_OK);

    CHECK_STATUS(vg_metal_library_create_from_source(
                     device, kTriangleSource, strlen(kTriangleSource), NULL, 0,
                     &library),
                 VG_METAL_OK);
    CHECK_STATUS(vg_metal_pipeline_create(
                     device, library, "triangle_vertex", 15, "triangle_fragment", 17,
                     NULL, 0, NULL, 0, &color_format, 1,
                     VG_METAL_FORMAT_D32_FLOAT, 1, NULL, NULL, 0,
                     &pipeline),
                 VG_METAL_OK);
    CHECK_STATUS(vg_metal_pipeline_create(
                     device, library, "triangle_vertex", 15, "triangle_fragment", 17,
                     NULL, 0, NULL, 0, &color_format, 1, 0, 1, NULL, NULL, 0,
                     &pipeline_without_depth),
                 VG_METAL_OK);
    CHECK_STATUS(vg_metal_command_buffer_draw(command, 3, 1, 0, 0),
                 VG_METAL_ERROR_INVALID_STATE);
    CHECK_STATUS(vg_metal_command_buffer_set_pipeline(command, pipeline_without_depth),
                 VG_METAL_ERROR_INVALID_ARGUMENT);
    CHECK_STATUS(vg_metal_command_buffer_set_pipeline(command, pipeline),
                 VG_METAL_OK);
    CHECK_STATUS(vg_metal_command_buffer_draw(command, 0, 1, 0, 0),
                 VG_METAL_ERROR_INVALID_ARGUMENT);
    CHECK_STATUS(vg_metal_command_buffer_draw_indexed(
                     command, 3, 1, 0, 0, 0, buffer, 62, VG_METAL_INDEX_TYPE_UINT16),
                 VG_METAL_ERROR_INVALID_ARGUMENT);
    CHECK_STATUS(vg_metal_command_buffer_draw_indexed(
                     command, 3, 1, 0, 0, 0, buffer, 0, 7),
                 VG_METAL_ERROR_INVALID_ARGUMENT);
    CHECK_STATUS(vg_metal_command_buffer_end_render_pass(command), VG_METAL_OK);

    CHECK_STATUS(vg_metal_texture_read(texture, 0, 0, 0, 0, 0, 64, 64, 1,
                                       pixels, sizeof(pixels), 64, 0),
                 VG_METAL_ERROR_INVALID_ARGUMENT);
    CHECK_STATUS(vg_metal_texture_read(texture, 0, 0, 0, 0, 0, 64, 64, 1,
                                       pixels, 16, 64 * 4, 0),
                 VG_METAL_ERROR_INVALID_ARGUMENT);
    CHECK_STATUS(vg_metal_texture_read(texture, 1, 0, 0, 0, 0, 64, 64, 1,
                                       pixels, sizeof(pixels), 64 * 4, 0),
                 VG_METAL_ERROR_INVALID_ARGUMENT);
    CHECK_STATUS(vg_metal_texture_read(texture, 0, 0, 32, 0, 0, 64, 64, 1,
                                       pixels, sizeof(pixels), 64 * 4, 0),
                 VG_METAL_ERROR_INVALID_ARGUMENT);
    CHECK_STATUS(vg_metal_texture_read(texture, 0, 0, 0, 0, 0, 64, 64, 1,
                                       pixels, sizeof(pixels), 64 * 4, 0),
                 VG_METAL_OK);

    CHECK_STATUS(vg_metal_command_buffer_commit(command), VG_METAL_OK);
    CHECK_STATUS(vg_metal_command_buffer_commit(command),
                 VG_METAL_ERROR_INVALID_STATE);
    CHECK_STATUS(vg_metal_command_buffer_wait(command), VG_METAL_OK);

    vg_metal_command_buffer_destroy(command);
    vg_metal_pipeline_destroy(pipeline_without_depth);
    vg_metal_pipeline_destroy(pipeline);
    vg_metal_library_destroy(library);
    vg_metal_buffer_destroy(buffer);
    vg_metal_render_pass_destroy(empty_pass);
    vg_metal_render_pass_destroy(pass);
    vg_metal_texture_destroy(depth);
    vg_metal_texture_destroy(texture);
    return 0;
}

static int test_buffer_copies(vg_metal_device device, vg_metal_queue queue) {
    vg_metal_buffer source = NULL;
    vg_metal_buffer destination = NULL;
    vg_metal_texture texture = NULL;
    vg_metal_command_buffer command = NULL;
    uint8_t pattern[256];
    uint8_t readback[256];
    uint8_t pixels[4 * 4 * 4];
    for (uint32_t index = 0; index < 256; index += 1) {
        pattern[index] = (uint8_t)(255u - index);
    }
    CHECK_STATUS(vg_metal_buffer_create(device, sizeof(pattern),
                                        VG_METAL_STORAGE_SHARED, NULL, 0, &source),
                 VG_METAL_OK);
    CHECK_STATUS(vg_metal_buffer_create(device, sizeof(pattern),
                                        VG_METAL_STORAGE_SHARED, NULL, 0, &destination),
                 VG_METAL_OK);
    CHECK_STATUS(vg_metal_buffer_write(source, 0, pattern, sizeof(pattern)),
                 VG_METAL_OK);
    CHECK_STATUS(vg_metal_command_buffer_create(queue, NULL, 0, &command),
                 VG_METAL_OK);
    CHECK_STATUS(vg_metal_command_buffer_copy_buffer_to_buffer(
                     command, source, 0, destination, 0, sizeof(pattern)),
                 VG_METAL_OK);
    CHECK_STATUS(vg_metal_command_buffer_copy_buffer_to_buffer(
                     command, source, 0, destination, 0, sizeof(pattern) + 1),
                 VG_METAL_ERROR_INVALID_ARGUMENT);
    CHECK_STATUS(vg_metal_command_buffer_commit(command), VG_METAL_OK);
    CHECK_STATUS(vg_metal_command_buffer_wait(command), VG_METAL_OK);
    memset(readback, 0, sizeof(readback));
    CHECK_STATUS(vg_metal_buffer_read(destination, 0, readback, sizeof(readback)),
                 VG_METAL_OK);
    CHECK(memcmp(pattern, readback, sizeof(pattern)) == 0);

    vg_metal_texture_desc desc = color_texture_desc(4, 4);
    desc.usage = VG_METAL_TEXTURE_USAGE_SAMPLED |
                 VG_METAL_TEXTURE_USAGE_COPY_DESTINATION;
    CHECK_STATUS(vg_metal_texture_create(device, &desc, NULL, 0, &texture),
                 VG_METAL_OK);
    for (uint32_t index = 0; index < sizeof(pixels); index += 1) {
        pixels[index] = (uint8_t)(index * 9u);
    }
    CHECK_STATUS(vg_metal_buffer_write(source, 0, pixels, sizeof(pixels)),
                 VG_METAL_OK);
    vg_metal_command_buffer_destroy(command);
    CHECK_STATUS(vg_metal_command_buffer_create(queue, NULL, 0, &command),
                 VG_METAL_OK);
    CHECK_STATUS(vg_metal_command_buffer_copy_buffer_to_texture(
                     command, source, 0, 4 * 4, 4 * 4 * 4, texture, 0, 0,
                     0, 0, 0, 4, 4, 1),
                 VG_METAL_OK);
    CHECK_STATUS(vg_metal_command_buffer_commit(command), VG_METAL_OK);
    CHECK_STATUS(vg_metal_command_buffer_wait(command), VG_METAL_OK);
    memset(readback, 0, sizeof(readback));
    CHECK_STATUS(vg_metal_texture_read(texture, 0, 0, 0, 0, 0, 4, 4, 1,
                                       readback, sizeof(pixels), 4 * 4, 0),
                 VG_METAL_OK);
    CHECK(memcmp(pixels, readback, sizeof(pixels)) == 0);

    vg_metal_command_buffer_destroy(command);
    vg_metal_texture_destroy(texture);
    vg_metal_buffer_destroy(destination);
    vg_metal_buffer_destroy(source);
    return 0;
}

static const char *const kComputeSource =
    "#include <metal_stdlib>\n"
    "using namespace metal;\n"
    "kernel void add_one(device uint *values [[buffer(0)]],\n"
    "        uint gid [[thread_position_in_grid]]) {\n"
    "    if (gid < 16) { values[gid] += 1; }\n"
    "}\n"
    "vertex float4 compute_vertex(uint vid [[vertex_id]]) {\n"
    "    return float4(0.0, 0.0, 0.0, 1.0);\n"
    "}\n";

static int test_compute(vg_metal_device device, vg_metal_queue queue) {
    vg_metal_library library = NULL;
    vg_metal_compute_pipeline pipeline = NULL;
    vg_metal_compute_pipeline missing = NULL;
    vg_metal_buffer buffer = NULL;
    vg_metal_command_buffer command = NULL;
    uint32_t values[16];
    CHECK_STATUS(vg_metal_library_create_from_source(
                     device, kComputeSource, strlen(kComputeSource), NULL, 0,
                     &library),
                 VG_METAL_OK);
    CHECK_STATUS(vg_metal_compute_pipeline_create(
                     device, library, "add_one", 7, NULL, 0, &pipeline),
                 VG_METAL_OK);
    CHECK(vg_metal_compute_pipeline_thread_execution_width(pipeline) > 0);
    CHECK(vg_metal_compute_pipeline_max_threads(pipeline) >=
          vg_metal_compute_pipeline_thread_execution_width(pipeline));
    CHECK_STATUS(vg_metal_compute_pipeline_create(
                     device, library, "missing_kernel", 14, NULL, 0, &missing),
                 VG_METAL_ERROR_PIPELINE_INVALID);
    CHECK(missing == NULL);
    CHECK_STATUS(vg_metal_compute_pipeline_create(
                     device, library, "compute_vertex", 14, NULL, 0, &missing),
                 VG_METAL_ERROR_PIPELINE_INVALID);
    CHECK(missing == NULL);

    CHECK_STATUS(vg_metal_buffer_create(device, sizeof(values),
                                        VG_METAL_STORAGE_SHARED, NULL, 0, &buffer),
                 VG_METAL_OK);
    memset(values, 0, sizeof(values));
    CHECK_STATUS(vg_metal_buffer_write(buffer, 0, values, sizeof(values)),
                 VG_METAL_OK);
    CHECK_STATUS(vg_metal_command_buffer_create(queue, NULL, 0, &command),
                 VG_METAL_OK);
    CHECK_STATUS(vg_metal_command_buffer_dispatch(command, 1, 1, 1),
                 VG_METAL_ERROR_INVALID_STATE);
    CHECK_STATUS(vg_metal_command_buffer_begin_compute_pass(command), VG_METAL_OK);
    CHECK_STATUS(vg_metal_command_buffer_set_compute_pipeline(command, pipeline),
                 VG_METAL_OK);
    CHECK_STATUS(vg_metal_command_buffer_set_compute_buffer(command, 0, buffer, 0),
                 VG_METAL_OK);
    CHECK_STATUS(vg_metal_command_buffer_set_compute_buffer(command, 31, buffer, 0),
                 VG_METAL_ERROR_LIMIT_EXCEEDED);
    CHECK_STATUS(vg_metal_command_buffer_dispatch_threads(command, 16, 1, 1),
                 VG_METAL_OK);
    CHECK_STATUS(vg_metal_command_buffer_end_compute_pass(command), VG_METAL_OK);
    CHECK_STATUS(vg_metal_command_buffer_commit(command), VG_METAL_OK);
    CHECK_STATUS(vg_metal_command_buffer_wait(command), VG_METAL_OK);
    memset(values, 0, sizeof(values));
    CHECK_STATUS(vg_metal_buffer_read(buffer, 0, values, sizeof(values)),
                 VG_METAL_OK);
    for (uint32_t index = 0; index < 16; index += 1) {
        CHECK(values[index] == 1);
    }

    vg_metal_command_buffer_destroy(command);
    vg_metal_buffer_destroy(buffer);
    vg_metal_compute_pipeline_destroy(pipeline);
    vg_metal_library_destroy(library);
    return 0;
}

static int test_sampler_and_texture_view(vg_metal_device device) {
    vg_metal_sampler sampler = NULL;
    vg_metal_texture texture = NULL;
    vg_metal_texture view = NULL;
    vg_metal_texture_desc desc = color_texture_desc(32, 32);
    vg_metal_sampler_desc sampler_desc;
    memset(&sampler_desc, 0, sizeof(sampler_desc));
    sampler_desc.min_filter = VG_METAL_SAMPLER_FILTER_LINEAR;
    sampler_desc.mag_filter = VG_METAL_SAMPLER_FILTER_LINEAR;
    sampler_desc.mip_filter = VG_METAL_SAMPLER_FILTER_NEAREST;
    sampler_desc.address_u = VG_METAL_SAMPLER_ADDRESS_CLAMP_TO_EDGE;
    sampler_desc.address_v = VG_METAL_SAMPLER_ADDRESS_CLAMP_TO_EDGE;
    sampler_desc.address_w = VG_METAL_SAMPLER_ADDRESS_CLAMP_TO_EDGE;
    sampler_desc.max_anisotropy = 1;
    sampler_desc.lod_max = 8.0f;
    CHECK_STATUS(vg_metal_sampler_create(device, &sampler_desc, NULL, 0, &sampler),
                 VG_METAL_OK);
    CHECK(sampler != NULL);
    sampler_desc.max_anisotropy = 17;
    vg_metal_sampler bad = NULL;
    CHECK_STATUS(vg_metal_sampler_create(device, &sampler_desc, NULL, 0, &bad),
                 VG_METAL_ERROR_INVALID_ARGUMENT);
    CHECK(bad == NULL);
    CHECK_STATUS(vg_metal_texture_create(device, &desc, NULL, 0, &texture),
                 VG_METAL_OK);
    CHECK_STATUS(vg_metal_texture_create_view(texture, VG_METAL_FORMAT_RGBA8_UNORM,
                                              0, 1, 0, 1,
                                              VG_METAL_TEXTURE_DIMENSION_2D, &view),
                 VG_METAL_OK);
    CHECK(view != NULL);
    CHECK(vg_metal_texture_width(view) == 32);
    CHECK_STATUS(vg_metal_texture_create_view(texture, VG_METAL_FORMAT_RGBA8_UNORM,
                                              0, 2, 0, 1,
                                              VG_METAL_TEXTURE_DIMENSION_2D, &view),
                 VG_METAL_ERROR_INVALID_ARGUMENT);
    vg_metal_texture_destroy(view);
    vg_metal_texture_destroy(texture);
    vg_metal_sampler_destroy(sampler);
    return 0;
}

static int test_fence(vg_metal_device device, vg_metal_queue queue) {
    vg_metal_fence fence = NULL;
    vg_metal_command_buffer command = NULL;
    CHECK_STATUS(vg_metal_fence_create(device, &fence), VG_METAL_OK);
    CHECK_STATUS(vg_metal_command_buffer_create(queue, NULL, 0, &command),
                 VG_METAL_OK);
    CHECK_STATUS(vg_metal_command_buffer_update_fence(command, fence),
                 VG_METAL_OK);
    CHECK_STATUS(vg_metal_command_buffer_commit(command), VG_METAL_OK);
    CHECK_STATUS(vg_metal_command_buffer_wait(command), VG_METAL_OK);
    vg_metal_command_buffer_destroy(command);
    CHECK_STATUS(vg_metal_command_buffer_create(queue, NULL, 0, &command),
                 VG_METAL_OK);
    CHECK_STATUS(vg_metal_command_buffer_wait_fence(command, fence),
                 VG_METAL_OK);
    CHECK_STATUS(vg_metal_command_buffer_commit(command), VG_METAL_OK);
    CHECK_STATUS(vg_metal_command_buffer_wait(command), VG_METAL_OK);
    vg_metal_command_buffer_destroy(command);
    vg_metal_fence_destroy(fence);
    return 0;
}

static int test_heap(vg_metal_device device) {
    vg_metal_heap heap = NULL;
    vg_metal_buffer buffer = NULL;
    uint8_t pattern[64];
    uint8_t readback[64];
    for (uint32_t index = 0; index < 64; index += 1) {
        pattern[index] = (uint8_t)(index * 3u);
    }
    CHECK_STATUS(vg_metal_heap_create(device, 1024 * 1024, VG_METAL_STORAGE_SHARED,
                                      "heap", 4, &heap),
                 VG_METAL_OK);
    CHECK(vg_metal_heap_size(heap) >= 1024 * 1024);
    CHECK(vg_metal_heap_storage_mode(heap) == VG_METAL_STORAGE_SHARED);
    CHECK_STATUS(vg_metal_buffer_create_in_heap(heap, 64, NULL, 0, &buffer),
                 VG_METAL_OK);
    CHECK(vg_metal_heap_used_bytes(heap) >= 64);
    CHECK_STATUS(vg_metal_buffer_write(buffer, 0, pattern, sizeof(pattern)),
                 VG_METAL_OK);
    memset(readback, 0, sizeof(readback));
    CHECK_STATUS(vg_metal_buffer_read(buffer, 0, readback, sizeof(readback)),
                 VG_METAL_OK);
    CHECK(memcmp(pattern, readback, sizeof(pattern)) == 0);
    vg_metal_buffer_destroy(buffer);
    CHECK_STATUS(vg_metal_heap_set_purgeable(heap, 2, NULL), VG_METAL_OK);
    vg_metal_heap_destroy(heap);
    return 0;
}

static int test_surface(vg_metal_device device, vg_metal_queue queue) {
    vg_metal_surface surface = NULL;
    CHECK_STATUS(vg_metal_surface_create(device, 64, 64,
                                         VG_METAL_FORMAT_BGRA8_UNORM, &surface),
                 VG_METAL_OK);
    CHECK(vg_metal_surface_width(surface) == 64);
    CHECK(vg_metal_surface_height(surface) == 64);
    CHECK_STATUS(vg_metal_surface_resize(surface, 32, 48), VG_METAL_OK);
    CHECK(vg_metal_surface_width(surface) == 32);
    CHECK(vg_metal_surface_height(surface) == 48);
    CHECK_STATUS(vg_metal_surface_resize(surface, 0, 48),
                 VG_METAL_ERROR_INVALID_ARGUMENT);
    vg_metal_drawable drawable = NULL;
    vg_metal_status status = vg_metal_surface_next_drawable(surface, &drawable);
    if (status == VG_METAL_OK) {
        vg_metal_texture texture = NULL;
        vg_metal_render_pass pass = NULL;
        vg_metal_command_buffer command = NULL;
        CHECK_STATUS(vg_metal_drawable_texture(drawable, &texture), VG_METAL_OK);
        CHECK(texture != NULL);
        CHECK(vg_metal_texture_storage_mode(texture) == VG_METAL_STORAGE_PRIVATE);
        CHECK_STATUS(vg_metal_render_pass_create(device, NULL, 0, &pass),
                     VG_METAL_OK);
        CHECK_STATUS(vg_metal_render_pass_set_color(
                         pass, 0, texture, VG_METAL_LOAD_ACTION_CLEAR,
                         VG_METAL_STORE_ACTION_STORE, 1.0f, 0.0f, 0.0f, 1.0f),
                     VG_METAL_OK);
        CHECK_STATUS(vg_metal_command_buffer_create(queue, NULL, 0, &command),
                     VG_METAL_OK);
        CHECK_STATUS(vg_metal_command_buffer_begin_render_pass(command, pass),
                     VG_METAL_OK);
        CHECK_STATUS(vg_metal_command_buffer_end_render_pass(command),
                     VG_METAL_OK);
        CHECK_STATUS(vg_metal_command_buffer_commit(command), VG_METAL_OK);
        CHECK_STATUS(vg_metal_command_buffer_present(command, drawable),
                     VG_METAL_OK);
        CHECK_STATUS(vg_metal_command_buffer_wait(command), VG_METAL_OK);
        CHECK_STATUS(vg_metal_drawable_present(drawable),
                     VG_METAL_ERROR_INVALID_STATE);
        vg_metal_command_buffer_destroy(command);
        vg_metal_render_pass_destroy(pass);
        vg_metal_drawable_destroy(drawable);
    } else {
        printf("surface drawable skipped (headless): %s\n",
               vg_metal_status_name(status));
    }
    vg_metal_surface_destroy(surface);
    return 0;
}

static int test_lifecycle(void) {
    for (int iteration = 0; iteration < 8; iteration += 1) {
        vg_metal_device device = NULL;
        vg_metal_queue queue = NULL;
        vg_metal_texture texture = NULL;
        vg_metal_buffer buffer = NULL;
        vg_metal_texture_desc desc = color_texture_desc(8, 8);
        CHECK_STATUS(vg_metal_device_create(&device), VG_METAL_OK);
        CHECK_STATUS(vg_metal_queue_create(device, NULL, 0, &queue), VG_METAL_OK);
        CHECK_STATUS(vg_metal_texture_create(device, &desc, NULL, 0, &texture),
                     VG_METAL_OK);
        CHECK_STATUS(vg_metal_buffer_create(device, 16, VG_METAL_STORAGE_SHARED,
                                            NULL, 0, &buffer),
                     VG_METAL_OK);
        vg_metal_buffer_destroy(buffer);
        vg_metal_texture_destroy(texture);
        vg_metal_queue_destroy(queue);
        vg_metal_device_destroy(device);
    }
    /* Device shutdown owns remaining children and must leave the process usable. */
    vg_metal_device device = NULL;
    CHECK_STATUS(vg_metal_device_create(&device), VG_METAL_OK);
    vg_metal_queue queue = NULL;
    vg_metal_texture texture = NULL;
    vg_metal_texture_desc desc = color_texture_desc(8, 8);
    CHECK_STATUS(vg_metal_queue_create(device, NULL, 0, &queue), VG_METAL_OK);
    CHECK_STATUS(vg_metal_texture_create(device, &desc, NULL, 0, &texture),
                 VG_METAL_OK);
    vg_metal_device_destroy(device);
    vg_metal_device resurrected = NULL;
    CHECK_STATUS(vg_metal_device_create(&resurrected), VG_METAL_OK);
    vg_metal_device_destroy(resurrected);
    return 0;
}

static int test_null_handles(void) {
    vg_metal_device_destroy(NULL);
    vg_metal_queue_destroy(NULL);
    vg_metal_buffer_destroy(NULL);
    vg_metal_texture_destroy(NULL);
    vg_metal_sampler_destroy(NULL);
    vg_metal_library_destroy(NULL);
    vg_metal_pipeline_destroy(NULL);
    vg_metal_compute_pipeline_destroy(NULL);
    vg_metal_render_pass_destroy(NULL);
    vg_metal_command_buffer_destroy(NULL);
    vg_metal_fence_destroy(NULL);
    vg_metal_heap_destroy(NULL);
    vg_metal_surface_destroy(NULL);
    vg_metal_drawable_destroy(NULL);
    CHECK(vg_metal_buffer_size(NULL) == 0);
    CHECK(vg_metal_buffer_storage_mode(NULL) == UINT32_MAX);
    CHECK(vg_metal_buffer_cpu_address(NULL) == 0);
    CHECK(vg_metal_texture_width(NULL) == 0);
    CHECK(vg_metal_texture_height(NULL) == 0);
    CHECK(vg_metal_texture_storage_mode(NULL) == UINT32_MAX);
    CHECK(vg_metal_surface_width(NULL) == 0);
    CHECK(vg_metal_heap_size(NULL) == 0);
    CHECK(vg_metal_device_max_buffer_length(NULL) == 0);
    CHECK(vg_metal_device_supports_sample_count(NULL, 1) == 0);
    CHECK_STATUS(vg_metal_buffer_write(NULL, 0, NULL, 1),
                 VG_METAL_ERROR_INVALID_ARGUMENT);
    CHECK_STATUS(vg_metal_texture_read(NULL, 0, 0, 0, 0, 0, 1, 1, 1,
                                       NULL, 0, 4, 0),
                 VG_METAL_ERROR_INVALID_ARGUMENT);
    CHECK_STATUS(vg_metal_command_buffer_commit(NULL),
                 VG_METAL_ERROR_INVALID_ARGUMENT);
    CHECK_STATUS(vg_metal_queue_wait_idle(NULL),
                 VG_METAL_ERROR_INVALID_ARGUMENT);
    return 0;
}

static int test_abi_facts(void) {
    CHECK(vg_metal_abi_version() == VG_METAL_ABI_VERSION);
    vg_metal_status availability = vg_metal_availability();
    if (availability != VG_METAL_OK) {
        fprintf(stderr, "Metal unavailable: %s\n", vg_metal_last_error());
        return 0;
    }
    CHECK(vg_metal_status_name(VG_METAL_ERROR_PIPELINE_INVALID) != NULL);
    vg_metal_device device = NULL;
    CHECK_STATUS(vg_metal_device_create(&device), VG_METAL_OK);
    CHECK(vg_metal_device_name(device) != NULL);
    CHECK(vg_metal_device_name_length(device) != 0);
    CHECK(vg_metal_device_max_buffer_length(device) > 0);
    CHECK(vg_metal_device_max_threads_per_threadgroup(device) > 0);
    CHECK(vg_metal_device_supports_sample_count(device, 1) == 1);
    CHECK(vg_metal_device_supports_sample_count(device, 3) == 0);
    CHECK(vg_metal_device_supports_family(device, VG_METAL_FAMILY_COMMON1) == 1);
    CHECK(vg_metal_device_supports_family(device, 9999) == 0);
    CHECK(vg_metal_device_max_threadgroup_memory_length(device) > 0);
    CHECK(vg_metal_device_recommended_max_working_set_size(device) > 0);
    CHECK_STATUS(vg_metal_device_create(NULL), VG_METAL_ERROR_INVALID_ARGUMENT);
    vg_metal_device_destroy(device);
    return 0;
}

int main(void) {
    printf("Metal shim ABI %u\n", vg_metal_abi_version());
    test_abi_facts();
    test_null_handles();
    vg_metal_device device = NULL;
    vg_metal_queue queue = NULL;
    if (vg_metal_device_create(&device) == VG_METAL_OK) {
        CHECK_STATUS(vg_metal_queue_create(device, "queue", 5, &queue),
                     VG_METAL_OK);
        test_clear_and_triangle(device, queue);
        test_buffer_upload(device);
        test_pipeline_failure(device);
        test_command_bounds(device, queue);
        test_sampler_and_texture_view(device);
        test_compute(device, queue);
        test_buffer_copies(device, queue);
        test_fence(device, queue);
        test_heap(device);
        test_surface(device, queue);
        CHECK_STATUS(vg_metal_device_wait_idle(device), VG_METAL_OK);
        vg_metal_queue_destroy(queue);
        vg_metal_device_destroy(device);
    }
    test_lifecycle();
    printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
