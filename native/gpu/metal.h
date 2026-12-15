// Bounded C ABI for the Teyra Metal backend.
//
// This header is deliberately plain C: no Objective-C types, no C++ types and
// no Metal types cross the boundary. Every object is an opaque handle. All
// records contain fixed-width integers or floats and are copied by the shim.
//
// The ABI is intentionally narrow and fail-closed:
//   * strings carry an explicit byte length and are copied into a fixed buffer;
//   * offsets, extents, counts and formats are validated before any Metal call;
//   * handles are never dereferenced unless they were produced by this shim;
//   * every fallible call returns vg_metal_status and leaves a bounded,
//     thread-local diagnostic in vg_metal_last_error();
//   * no C callback, block or function pointer is accepted.
//
// Threading: a device and its resources belong to one owner thread. The shim
// performs no internal locking. Metal may complete GPU work on driver threads,
// but no application callback runs on those threads.
//
// Build (macOS 13+, Objective-C manual retain/release):
//   clang -fno-objc-arc -Wall -Wextra -Werror -mmacosx-version-min=11.0 \
//     -framework Metal -framework CoreVideo -framework QuartzCore -framework Foundation \
//     -dynamiclib -install_name @rpath/libteyra_metal.dylib \
//     native/gpu/metal.m -o build/native/libteyra_metal.dylib
//
// The runtime gate is macOS 13.0 / iOS 16.0. On an older OS every entry point
// fails closed with VG_METAL_ERROR_UNAVAILABLE before touching Metal.

#ifndef TEYRA_GPU_METAL_H
#define TEYRA_GPU_METAL_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VG_METAL_ABI_VERSION 1u

#define VG_METAL_MAX_LABEL_BYTES 256u
#define VG_METAL_MAX_ERROR_BYTES 512u
#define VG_METAL_MAX_COLOR_ATTACHMENTS 8u
#define VG_METAL_MAX_BINDINGS 31u
#define VG_METAL_MAX_VERTEX_ATTRIBUTES 31u
#define VG_METAL_MAX_VERTEX_BUFFERS 31u
#define VG_METAL_MAX_TEXTURE_DIMENSION 16384u
#define VG_METAL_MAX_TEXTURE_DEPTH 2048u
#define VG_METAL_MAX_ARRAY_LAYERS 2048u
#define VG_METAL_MAX_MIP_LEVELS 15u
#define VG_METAL_MAX_SAMPLE_COUNT 8u
#define VG_METAL_MAX_SHADER_SOURCE_BYTES (8u * 1024u * 1024u)
#define VG_METAL_MAX_METALLIB_BYTES (64u * 1024u * 1024u)
#define VG_METAL_MAX_BYTES_PER_ROW (1024u * 1024u)
#define VG_METAL_MAX_BYTES_PER_IMAGE (1024u * 1024u * 1024u)
#define VG_METAL_MAX_BUFFER_BYTES (1ull << 40)
#define VG_METAL_MAX_RETAINED_RESOURCES 4096u
#define VG_METAL_MAX_DEVICE_OBJECTS 4096u
#define VG_METAL_MAX_COMMAND_BUFFERS_PER_QUEUE 256u
#define VG_METAL_MAX_DEBUG_GROUP_DEPTH 64u

typedef int32_t vg_metal_status;

enum {
    VG_METAL_OK = 0,
    VG_METAL_ERROR_INVALID_ARGUMENT = 1,
    VG_METAL_ERROR_INVALID_STATE = 2,
    VG_METAL_ERROR_UNSUPPORTED = 3,
    VG_METAL_ERROR_LIMIT_EXCEEDED = 4,
    VG_METAL_ERROR_OUT_OF_MEMORY = 5,
    VG_METAL_ERROR_DEVICE_LOST = 6,
    VG_METAL_ERROR_SHADER_INVALID = 7,
    VG_METAL_ERROR_PIPELINE_INVALID = 8,
    VG_METAL_ERROR_TIMEOUT = 9,
    VG_METAL_ERROR_INTERNAL = 10,
    VG_METAL_ERROR_UNAVAILABLE = 11,
    VG_METAL_ERROR_SURFACE_LOST = 12
};

typedef struct vg_metal_device *vg_metal_device;
typedef struct vg_metal_queue *vg_metal_queue;
typedef struct vg_metal_buffer *vg_metal_buffer;
typedef struct vg_metal_texture *vg_metal_texture;
typedef struct vg_metal_sampler *vg_metal_sampler;
typedef struct vg_metal_library *vg_metal_library;
typedef struct vg_metal_pipeline *vg_metal_pipeline;
typedef struct vg_metal_compute_pipeline *vg_metal_compute_pipeline;
typedef struct vg_metal_render_pass *vg_metal_render_pass;
typedef struct vg_metal_command_buffer *vg_metal_command_buffer;
typedef struct vg_metal_fence *vg_metal_fence;
typedef struct vg_metal_heap *vg_metal_heap;
typedef struct vg_metal_surface *vg_metal_surface;
typedef struct vg_metal_drawable *vg_metal_drawable;

enum {
    VG_METAL_STORAGE_SHARED = 0,
    VG_METAL_STORAGE_MANAGED = 1,
    VG_METAL_STORAGE_PRIVATE = 2
};

enum {
    VG_METAL_FORMAT_R8_UNORM = 1,
    VG_METAL_FORMAT_RGBA8_UNORM = 2,
    VG_METAL_FORMAT_RGBA8_UNORM_SRGB = 3,
    VG_METAL_FORMAT_BGRA8_UNORM = 4,
    VG_METAL_FORMAT_BGRA8_UNORM_SRGB = 5,
    VG_METAL_FORMAT_RGBA16_FLOAT = 6,
    VG_METAL_FORMAT_RGB10A2_UNORM = 7,
    VG_METAL_FORMAT_R32_FLOAT = 8,
    VG_METAL_FORMAT_R32_UINT = 9,
    VG_METAL_FORMAT_D32_FLOAT = 10,
    VG_METAL_FORMAT_D24_UNORM_S8_UINT = 11
};

enum {
    VG_METAL_TEXTURE_USAGE_SAMPLED = 1u << 0,
    VG_METAL_TEXTURE_USAGE_STORAGE = 1u << 1,
    VG_METAL_TEXTURE_USAGE_RENDER_TARGET = 1u << 2,
    VG_METAL_TEXTURE_USAGE_DEPTH_STENCIL = 1u << 3,
    VG_METAL_TEXTURE_USAGE_COPY_SOURCE = 1u << 4,
    VG_METAL_TEXTURE_USAGE_COPY_DESTINATION = 1u << 5,
    VG_METAL_TEXTURE_USAGE_PIXEL_FORMAT_VIEW = 1u << 6
};

enum {
    VG_METAL_TEXTURE_DIMENSION_2D = 0,
    VG_METAL_TEXTURE_DIMENSION_2D_ARRAY = 1,
    VG_METAL_TEXTURE_DIMENSION_CUBE = 2,
    VG_METAL_TEXTURE_DIMENSION_CUBE_ARRAY = 3,
    VG_METAL_TEXTURE_DIMENSION_3D = 4
};

enum {
    VG_METAL_LOAD_ACTION_LOAD = 0,
    VG_METAL_LOAD_ACTION_CLEAR = 1,
    VG_METAL_LOAD_ACTION_DONT_CARE = 2
};

enum {
    VG_METAL_STORE_ACTION_STORE = 0,
    VG_METAL_STORE_ACTION_DONT_CARE = 1
};

enum {
    VG_METAL_INDEX_TYPE_UINT16 = 0,
    VG_METAL_INDEX_TYPE_UINT32 = 1
};

enum {
    VG_METAL_PRIMITIVE_POINT = 0,
    VG_METAL_PRIMITIVE_LINE = 1,
    VG_METAL_PRIMITIVE_LINE_STRIP = 2,
    VG_METAL_PRIMITIVE_TRIANGLE = 3,
    VG_METAL_PRIMITIVE_TRIANGLE_STRIP = 4
};

enum {
    VG_METAL_VERTEX_FORMAT_FLOAT2 = 1,
    VG_METAL_VERTEX_FORMAT_FLOAT3 = 2,
    VG_METAL_VERTEX_FORMAT_FLOAT4 = 3,
    VG_METAL_VERTEX_FORMAT_UCHAR4 = 4,
    VG_METAL_VERTEX_FORMAT_UCHAR4_NORMALIZED = 5,
    VG_METAL_VERTEX_FORMAT_UBYTE4 = 6,
    VG_METAL_VERTEX_FORMAT_UBYTE4_NORMALIZED = 7,
    VG_METAL_VERTEX_FORMAT_HALF2 = 8,
    VG_METAL_VERTEX_FORMAT_HALF4 = 9
};

enum {
    VG_METAL_VERTEX_STEP_VERTEX = 0,
    VG_METAL_VERTEX_STEP_INSTANCE = 1
};

enum {
    VG_METAL_COLOR_WRITE_RED = 1u << 0,
    VG_METAL_COLOR_WRITE_GREEN = 1u << 1,
    VG_METAL_COLOR_WRITE_BLUE = 1u << 2,
    VG_METAL_COLOR_WRITE_ALPHA = 1u << 3,
    VG_METAL_COLOR_WRITE_ALL = 0xFu
};

enum {
    VG_METAL_BLEND_ZERO = 0,
    VG_METAL_BLEND_ONE = 1,
    VG_METAL_BLEND_SOURCE_COLOR = 2,
    VG_METAL_BLEND_ONE_MINUS_SOURCE_COLOR = 3,
    VG_METAL_BLEND_SOURCE_ALPHA = 4,
    VG_METAL_BLEND_ONE_MINUS_SOURCE_ALPHA = 5,
    VG_METAL_BLEND_DESTINATION_COLOR = 6,
    VG_METAL_BLEND_ONE_MINUS_DESTINATION_COLOR = 7,
    VG_METAL_BLEND_DESTINATION_ALPHA = 8,
    VG_METAL_BLEND_ONE_MINUS_DESTINATION_ALPHA = 9
};

enum {
    VG_METAL_BLEND_OP_ADD = 0,
    VG_METAL_BLEND_OP_SUBTRACT = 1,
    VG_METAL_BLEND_OP_REVERSE_SUBTRACT = 2,
    VG_METAL_BLEND_OP_MIN = 3,
    VG_METAL_BLEND_OP_MAX = 4
};

enum {
    VG_METAL_DEPTH_COMPARE_NEVER = 0,
    VG_METAL_DEPTH_COMPARE_LESS = 1,
    VG_METAL_DEPTH_COMPARE_LESS_EQUAL = 2,
    VG_METAL_DEPTH_COMPARE_GREATER = 3,
    VG_METAL_DEPTH_COMPARE_GREATER_EQUAL = 4,
    VG_METAL_DEPTH_COMPARE_EQUAL = 5,
    VG_METAL_DEPTH_COMPARE_NOT_EQUAL = 6,
    VG_METAL_DEPTH_COMPARE_ALWAYS = 7
};

enum {
    VG_METAL_SAMPLER_FILTER_NEAREST = 0,
    VG_METAL_SAMPLER_FILTER_LINEAR = 1
};

enum {
    VG_METAL_SAMPLER_ADDRESS_CLAMP_TO_EDGE = 0,
    VG_METAL_SAMPLER_ADDRESS_REPEAT = 1,
    VG_METAL_SAMPLER_ADDRESS_MIRRORED_REPEAT = 2,
    VG_METAL_SAMPLER_ADDRESS_CLAMP_TO_ZERO = 3
};

enum {
    VG_METAL_SAMPLER_COMPARE_NONE = 0,
    VG_METAL_SAMPLER_COMPARE_LESS = 1,
    VG_METAL_SAMPLER_COMPARE_LESS_EQUAL = 2,
    VG_METAL_SAMPLER_COMPARE_GREATER = 3,
    VG_METAL_SAMPLER_COMPARE_GREATER_EQUAL = 4,
    VG_METAL_SAMPLER_COMPARE_EQUAL = 5,
    VG_METAL_SAMPLER_COMPARE_NOT_EQUAL = 6,
    VG_METAL_SAMPLER_COMPARE_ALWAYS = 7
};

enum {
    VG_METAL_COMMAND_STATUS_NOT_ENQUEUED = 0,
    VG_METAL_COMMAND_STATUS_ENQUEUED = 1,
    VG_METAL_COMMAND_STATUS_COMMITTED = 2,
    VG_METAL_COMMAND_STATUS_SCHEDULED = 3,
    VG_METAL_COMMAND_STATUS_COMPLETED = 4,
    VG_METAL_COMMAND_STATUS_ERROR = 5
};

enum {
    VG_METAL_FAMILY_APPLE1 = 1001,
    VG_METAL_FAMILY_APPLE2 = 1002,
    VG_METAL_FAMILY_APPLE3 = 1003,
    VG_METAL_FAMILY_APPLE4 = 1004,
    VG_METAL_FAMILY_APPLE5 = 1005,
    VG_METAL_FAMILY_APPLE6 = 1006,
    VG_METAL_FAMILY_APPLE7 = 1007,
    VG_METAL_FAMILY_APPLE8 = 1008,
    VG_METAL_FAMILY_APPLE9 = 1009,
    VG_METAL_FAMILY_MAC2 = 2002,
    VG_METAL_FAMILY_COMMON1 = 3001,
    VG_METAL_FAMILY_COMMON2 = 3002,
    VG_METAL_FAMILY_COMMON3 = 3003
};

typedef struct vg_metal_texture_desc {
    uint32_t width;
    uint32_t height;
    uint32_t depth;
    uint32_t mip_levels;
    uint32_t array_layers;
    uint32_t sample_count;
    uint32_t format;
    uint32_t usage;
    uint32_t storage_mode;
} vg_metal_texture_desc;

typedef struct vg_metal_sampler_desc {
    uint32_t min_filter;
    uint32_t mag_filter;
    uint32_t mip_filter;
    uint32_t address_u;
    uint32_t address_v;
    uint32_t address_w;
    uint32_t compare;
    uint32_t max_anisotropy;
    float lod_min;
    float lod_max;
    float lod_bias;
} vg_metal_sampler_desc;

typedef struct vg_metal_vertex_attribute {
    uint32_t location;
    uint32_t format;
    uint32_t offset;
    uint32_t buffer_index;
} vg_metal_vertex_attribute;

typedef struct vg_metal_vertex_buffer_layout {
    uint32_t index;
    uint32_t stride;
    uint32_t step_function;
} vg_metal_vertex_buffer_layout;

typedef struct vg_metal_pipeline_options {
    uint32_t blend_enabled;
    uint32_t source_rgb;
    uint32_t destination_rgb;
    uint32_t operation_rgb;
    uint32_t source_alpha;
    uint32_t destination_alpha;
    uint32_t operation_alpha;
    uint32_t write_mask;
    uint32_t depth_write_enabled;
    uint32_t depth_compare;
    float depth_bias_constant;
    float depth_bias_slope;
    float depth_bias_clamp;
} vg_metal_pipeline_options;

/* Process-wide facts. */
uint32_t vg_metal_abi_version(void);
vg_metal_status vg_metal_availability(void);
const char *vg_metal_status_name(vg_metal_status status);
const char *vg_metal_last_error(void);
uint32_t vg_metal_last_error_length(void);

/* Device and queue. */
vg_metal_status vg_metal_device_create(vg_metal_device *out_device);
void vg_metal_device_destroy(vg_metal_device device);
const char *vg_metal_device_name(vg_metal_device device);
uint32_t vg_metal_device_name_length(vg_metal_device device);
uint64_t vg_metal_device_registry_id(vg_metal_device device);
uint64_t vg_metal_device_max_buffer_length(vg_metal_device device);
uint32_t vg_metal_device_max_threads_per_threadgroup(vg_metal_device device);
uint32_t vg_metal_device_has_unified_memory(vg_metal_device device);
uint32_t vg_metal_device_supports_sample_count(vg_metal_device device, uint32_t sample_count);
uint32_t vg_metal_device_supports_family(vg_metal_device device, uint32_t family);
uint64_t vg_metal_device_recommended_max_working_set_size(vg_metal_device device);
uint64_t vg_metal_device_current_allocated_size(vg_metal_device device);
uint64_t vg_metal_device_max_threadgroup_memory_length(vg_metal_device device);
vg_metal_status vg_metal_device_wait_idle(vg_metal_device device);

vg_metal_status vg_metal_queue_create(vg_metal_device device, const char *label,
                                      uint32_t label_length, vg_metal_queue *out_queue);
void vg_metal_queue_destroy(vg_metal_queue queue);
vg_metal_status vg_metal_queue_wait_idle(vg_metal_queue queue);

/* Buffers. CPU access is valid only for shared/managed storage. */
vg_metal_status vg_metal_buffer_create(vg_metal_device device, uint64_t size,
                                       uint32_t storage_mode, const char *label,
                                       uint32_t label_length, vg_metal_buffer *out_buffer);
vg_metal_status vg_metal_buffer_create_in_heap(vg_metal_heap heap, uint64_t size,
                                               const char *label, uint32_t label_length,
                                               vg_metal_buffer *out_buffer);
void vg_metal_buffer_destroy(vg_metal_buffer buffer);
void vg_metal_buffer_set_label(vg_metal_buffer buffer, const char *label, uint32_t label_length);
uint64_t vg_metal_buffer_size(vg_metal_buffer buffer);
uint32_t vg_metal_buffer_storage_mode(vg_metal_buffer buffer);
uint64_t vg_metal_buffer_cpu_address(vg_metal_buffer buffer);
vg_metal_status vg_metal_buffer_write(vg_metal_buffer buffer, uint64_t offset,
                                      const void *bytes, uint64_t length);
vg_metal_status vg_metal_buffer_read(vg_metal_buffer buffer, uint64_t offset,
                                     void *out_bytes, uint64_t length);

/* Textures. */
/* Optional extension. pixel_buffer is a borrowed, live CVPixelBufferRef from
 * the native decoder. On success the texture keeps it alive independently.
 * It may be sampled or copied from, never written to. */
vg_metal_status vg_metal_texture_import_video(vg_metal_device device,
                                              const void *pixel_buffer,
                                              uint32_t width, uint32_t height,
                                              vg_metal_texture *out_texture);
vg_metal_status vg_metal_texture_create(vg_metal_device device,
                                        const vg_metal_texture_desc *desc,
                                        const char *label, uint32_t label_length,
                                        vg_metal_texture *out_texture);
vg_metal_status vg_metal_texture_create_in_heap(vg_metal_heap heap,
                                                const vg_metal_texture_desc *desc,
                                                const char *label, uint32_t label_length,
                                                vg_metal_texture *out_texture);
vg_metal_status vg_metal_texture_create_view(vg_metal_texture texture, uint32_t format,
                                             uint32_t base_mip, uint32_t mip_count,
                                             uint32_t base_layer, uint32_t layer_count,
                                             uint32_t dimension, vg_metal_texture *out_texture);
void vg_metal_texture_destroy(vg_metal_texture texture);
void vg_metal_texture_set_label(vg_metal_texture texture, const char *label, uint32_t label_length);
uint32_t vg_metal_texture_width(vg_metal_texture texture);
uint32_t vg_metal_texture_height(vg_metal_texture texture);
uint32_t vg_metal_texture_depth(vg_metal_texture texture);
uint32_t vg_metal_texture_mip_levels(vg_metal_texture texture);
uint32_t vg_metal_texture_array_layers(vg_metal_texture texture);
uint32_t vg_metal_texture_sample_count(vg_metal_texture texture);
uint32_t vg_metal_texture_format(vg_metal_texture texture);
uint32_t vg_metal_texture_usage(vg_metal_texture texture);
uint32_t vg_metal_texture_storage_mode(vg_metal_texture texture);
uint64_t vg_metal_texture_bytes_per_row(vg_metal_texture texture);
vg_metal_status vg_metal_texture_write(vg_metal_texture texture, uint32_t mip_level,
                                       uint32_t slice, uint32_t x, uint32_t y, uint32_t z,
                                       uint32_t width, uint32_t height, uint32_t depth,
                                       const void *bytes, uint64_t bytes_per_row,
                                       uint64_t bytes_per_image);
vg_metal_status vg_metal_texture_read(vg_metal_texture texture, uint32_t mip_level,
                                      uint32_t slice, uint32_t x, uint32_t y, uint32_t z,
                                      uint32_t width, uint32_t height, uint32_t depth,
                                      void *out_bytes, uint64_t out_size,
                                      uint64_t bytes_per_row, uint64_t bytes_per_image);

/* Samplers. */
vg_metal_status vg_metal_sampler_create(vg_metal_device device,
                                        const vg_metal_sampler_desc *desc,
                                        const char *label, uint32_t label_length,
                                        vg_metal_sampler *out_sampler);
void vg_metal_sampler_destroy(vg_metal_sampler sampler);

/* Shader libraries from MSL source or a metallib blob. */
vg_metal_status vg_metal_library_create_from_source(vg_metal_device device,
                                                    const void *source, uint64_t length,
                                                    const char *label, uint32_t label_length,
                                                    vg_metal_library *out_library);
vg_metal_status vg_metal_library_create_from_bytes(vg_metal_device device,
                                                   const void *bytes, uint64_t length,
                                                   const char *label, uint32_t label_length,
                                                   vg_metal_library *out_library);
void vg_metal_library_destroy(vg_metal_library library);
uint32_t vg_metal_library_has_function(vg_metal_library library, const char *name,
                                       uint32_t name_length);

/* Render pipelines. */
vg_metal_status vg_metal_pipeline_create(
    vg_metal_device device, vg_metal_library library,
    const char *vertex_function, uint32_t vertex_function_length,
    const char *fragment_function, uint32_t fragment_function_length,
    const vg_metal_vertex_attribute *attributes, uint32_t attribute_count,
    const vg_metal_vertex_buffer_layout *buffer_layouts, uint32_t buffer_layout_count,
    const uint32_t *color_formats, uint32_t color_format_count,
    uint32_t depth_format, uint32_t sample_count,
    const vg_metal_pipeline_options *options,
    const char *label, uint32_t label_length,
    vg_metal_pipeline *out_pipeline);
void vg_metal_pipeline_destroy(vg_metal_pipeline pipeline);
void vg_metal_pipeline_set_label(vg_metal_pipeline pipeline, const char *label,
                                 uint32_t label_length);

/* Compute pipelines. */
vg_metal_status vg_metal_compute_pipeline_create(vg_metal_device device,
                                                 vg_metal_library library,
                                                 const char *function,
                                                 uint32_t function_length,
                                                 const char *label,
                                                 uint32_t label_length,
                                                 vg_metal_compute_pipeline *out_pipeline);
void vg_metal_compute_pipeline_destroy(vg_metal_compute_pipeline pipeline);
uint32_t vg_metal_compute_pipeline_thread_execution_width(
    vg_metal_compute_pipeline pipeline);
uint32_t vg_metal_compute_pipeline_max_threads(vg_metal_compute_pipeline pipeline);

/* Render passes are reusable attachment descriptions. */
vg_metal_status vg_metal_render_pass_create(vg_metal_device device,
                                            const char *label, uint32_t label_length,
                                            vg_metal_render_pass *out_pass);
void vg_metal_render_pass_destroy(vg_metal_render_pass pass);
void vg_metal_render_pass_set_label(vg_metal_render_pass pass, const char *label,
                                    uint32_t label_length);
vg_metal_status vg_metal_render_pass_set_color(vg_metal_render_pass pass, uint32_t index,
                                               vg_metal_texture texture, uint32_t load_action,
                                               uint32_t store_action, float red, float green,
                                               float blue, float alpha);
vg_metal_status vg_metal_render_pass_set_depth(vg_metal_render_pass pass,
                                               vg_metal_texture texture, uint32_t load_action,
                                               uint32_t store_action, float clear_depth);
vg_metal_status vg_metal_render_pass_set_stencil(vg_metal_render_pass pass,
                                                 vg_metal_texture texture,
                                                 uint32_t load_action,
                                                 uint32_t store_action,
                                                 uint32_t clear_stencil);

/* Command buffers. */
vg_metal_status vg_metal_command_buffer_create(vg_metal_queue queue, const char *label,
                                               uint32_t label_length,
                                               vg_metal_command_buffer *out_buffer);
void vg_metal_command_buffer_destroy(vg_metal_command_buffer buffer);
void vg_metal_command_buffer_set_label(vg_metal_command_buffer buffer, const char *label,
                                       uint32_t label_length);
vg_metal_status vg_metal_command_buffer_begin_render_pass(vg_metal_command_buffer buffer,
                                                          vg_metal_render_pass pass);
vg_metal_status vg_metal_command_buffer_end_render_pass(vg_metal_command_buffer buffer);
vg_metal_status vg_metal_command_buffer_begin_compute_pass(vg_metal_command_buffer buffer);
vg_metal_status vg_metal_command_buffer_end_compute_pass(vg_metal_command_buffer buffer);
vg_metal_status vg_metal_command_buffer_set_pipeline(vg_metal_command_buffer buffer,
                                                     vg_metal_pipeline pipeline);
vg_metal_status vg_metal_command_buffer_set_compute_pipeline(
    vg_metal_command_buffer buffer, vg_metal_compute_pipeline pipeline);
vg_metal_status vg_metal_command_buffer_set_compute_buffer(
    vg_metal_command_buffer buffer, uint32_t index, vg_metal_buffer resource,
    uint64_t offset);
vg_metal_status vg_metal_command_buffer_set_compute_bytes(
    vg_metal_command_buffer buffer, uint32_t index, const void *bytes,
    uint32_t length);
vg_metal_status vg_metal_command_buffer_set_compute_texture(
    vg_metal_command_buffer buffer, uint32_t index, vg_metal_texture texture);
vg_metal_status vg_metal_command_buffer_set_compute_sampler(
    vg_metal_command_buffer buffer, uint32_t index, vg_metal_sampler sampler);
vg_metal_status vg_metal_command_buffer_dispatch(vg_metal_command_buffer buffer,
                                                 uint32_t groups_x, uint32_t groups_y,
                                                 uint32_t groups_z);
vg_metal_status vg_metal_command_buffer_dispatch_threads(
    vg_metal_command_buffer buffer, uint32_t threads_x, uint32_t threads_y,
    uint32_t threads_z);
vg_metal_status vg_metal_command_buffer_set_buffer(vg_metal_command_buffer buffer,
                                                   uint32_t stage, uint32_t index,
                                                   vg_metal_buffer resource, uint64_t offset);
vg_metal_status vg_metal_command_buffer_set_bytes(vg_metal_command_buffer buffer,
                                                  uint32_t stage, uint32_t index,
                                                  const void *bytes, uint32_t length);
vg_metal_status vg_metal_command_buffer_set_texture(vg_metal_command_buffer buffer,
                                                    uint32_t stage, uint32_t index,
                                                    vg_metal_texture texture);
vg_metal_status vg_metal_command_buffer_set_sampler(vg_metal_command_buffer buffer,
                                                    uint32_t stage, uint32_t index,
                                                    vg_metal_sampler sampler);
vg_metal_status vg_metal_command_buffer_set_viewport(vg_metal_command_buffer buffer,
                                                     float x, float y, float width,
                                                     float height, double near_depth,
                                                     double far_depth);
vg_metal_status vg_metal_command_buffer_set_scissor(vg_metal_command_buffer buffer,
                                                    uint32_t x, uint32_t y,
                                                    uint32_t width, uint32_t height);
vg_metal_status vg_metal_command_buffer_draw(vg_metal_command_buffer buffer,
                                             uint32_t vertex_count, uint32_t instance_count,
                                             uint32_t first_vertex, uint32_t first_instance);
vg_metal_status vg_metal_command_buffer_draw_primitives(
    vg_metal_command_buffer buffer, uint32_t primitive_type, uint32_t vertex_count,
    uint32_t instance_count, uint32_t first_vertex, uint32_t first_instance);
vg_metal_status vg_metal_command_buffer_draw_indexed(vg_metal_command_buffer buffer,
                                                     uint32_t index_count,
                                                     uint32_t instance_count,
                                                     uint32_t first_index,
                                                     int32_t base_vertex,
                                                     uint32_t first_instance,
                                                     vg_metal_buffer index_buffer,
                                                     uint64_t index_offset,
                                                     uint32_t index_type);
vg_metal_status vg_metal_command_buffer_draw_indexed_primitives(
    vg_metal_command_buffer buffer, uint32_t primitive_type, uint32_t index_count,
    uint32_t instance_count, int32_t base_vertex, uint32_t first_instance,
    vg_metal_buffer index_buffer, uint64_t index_offset, uint32_t index_type);
vg_metal_status vg_metal_command_buffer_copy_texture_to_texture(
    vg_metal_command_buffer buffer, vg_metal_texture source, uint32_t source_mip,
    uint32_t source_slice, uint32_t source_x, uint32_t source_y, uint32_t source_z,
    vg_metal_texture destination, uint32_t destination_mip,
    uint32_t destination_slice, uint32_t destination_x, uint32_t destination_y,
    uint32_t destination_z, uint32_t width, uint32_t height, uint32_t depth);
vg_metal_status vg_metal_command_buffer_copy_buffer_to_buffer(vg_metal_command_buffer buffer,
                                                              vg_metal_buffer source,
                                                              uint64_t source_offset,
                                                              vg_metal_buffer destination,
                                                              uint64_t destination_offset,
                                                              uint64_t size);
vg_metal_status vg_metal_command_buffer_copy_texture_to_buffer(
    vg_metal_command_buffer buffer, vg_metal_texture source, uint32_t mip_level,
    uint32_t slice, uint32_t x, uint32_t y, uint32_t z, uint32_t width, uint32_t height,
    uint32_t depth, vg_metal_buffer destination, uint64_t destination_offset,
    uint64_t bytes_per_row, uint64_t bytes_per_image);
vg_metal_status vg_metal_command_buffer_copy_buffer_to_texture(
    vg_metal_command_buffer buffer, vg_metal_buffer source, uint64_t source_offset,
    uint64_t bytes_per_row, uint64_t bytes_per_image, vg_metal_texture destination,
    uint32_t mip_level, uint32_t slice, uint32_t x, uint32_t y, uint32_t z,
    uint32_t width, uint32_t height, uint32_t depth);
vg_metal_status vg_metal_command_buffer_push_debug_group(vg_metal_command_buffer buffer,
                                                         const char *label,
                                                         uint32_t label_length);
vg_metal_status vg_metal_command_buffer_pop_debug_group(vg_metal_command_buffer buffer);
vg_metal_status vg_metal_command_buffer_commit(vg_metal_command_buffer buffer);
vg_metal_status vg_metal_command_buffer_wait(vg_metal_command_buffer buffer);
uint32_t vg_metal_command_buffer_status(vg_metal_command_buffer buffer);
const char *vg_metal_command_buffer_error_text(vg_metal_command_buffer buffer);
vg_metal_status vg_metal_command_buffer_present(vg_metal_command_buffer buffer,
                                                vg_metal_drawable drawable);

/* Fences. */
vg_metal_status vg_metal_fence_create(vg_metal_device device, vg_metal_fence *out_fence);
void vg_metal_fence_destroy(vg_metal_fence fence);
vg_metal_status vg_metal_command_buffer_update_fence(vg_metal_command_buffer buffer,
                                                     vg_metal_fence fence);
vg_metal_status vg_metal_command_buffer_wait_fence(vg_metal_command_buffer buffer,
                                                   vg_metal_fence fence);

/* Heaps are extension-owned allocation domains. */
vg_metal_status vg_metal_heap_create(vg_metal_device device, uint64_t size,
                                     uint32_t storage_mode, const char *label,
                                     uint32_t label_length, vg_metal_heap *out_heap);
void vg_metal_heap_destroy(vg_metal_heap heap);
uint64_t vg_metal_heap_size(vg_metal_heap heap);
uint64_t vg_metal_heap_used_bytes(vg_metal_heap heap);
uint64_t vg_metal_heap_max_available_size(vg_metal_heap heap);
uint32_t vg_metal_heap_storage_mode(vg_metal_heap heap);
vg_metal_status vg_metal_heap_set_purgeable(vg_metal_heap heap, uint32_t state,
                                            uint32_t *out_previous_state);

/* Presentation surfaces backed by a bare CAMetalLayer. No window is created.
   A windowing adapter may attach its own view layer through the extension.
   A texture obtained from vg_metal_drawable_texture is borrowed: it is valid
   until vg_metal_drawable_present or vg_metal_drawable_destroy, whichever
   comes first, and must not be destroyed directly. */
vg_metal_status vg_metal_surface_create(vg_metal_device device, uint32_t width,
                                        uint32_t height, uint32_t format,
                                        vg_metal_surface *out_surface);
void vg_metal_surface_destroy(vg_metal_surface surface);
vg_metal_status vg_metal_surface_resize(vg_metal_surface surface, uint32_t width,
                                        uint32_t height);
uint32_t vg_metal_surface_width(vg_metal_surface surface);
uint32_t vg_metal_surface_height(vg_metal_surface surface);
uint32_t vg_metal_surface_format(vg_metal_surface surface);
/* Uses CAMetalLayer's system-defined timeout; the ABI has no per-call timeout.
   A nil drawable returns VG_METAL_ERROR_TIMEOUT or VG_METAL_ERROR_SURFACE_LOST. */
vg_metal_status vg_metal_surface_next_drawable(vg_metal_surface surface,
                                               vg_metal_drawable *out_drawable);
vg_metal_status vg_metal_drawable_texture(vg_metal_drawable drawable,
                                          vg_metal_texture *out_texture);
vg_metal_status vg_metal_drawable_present(vg_metal_drawable drawable);
void vg_metal_drawable_destroy(vg_metal_drawable drawable);

#ifdef __cplusplus
}
#endif

#endif /* TEYRA_GPU_METAL_H */
