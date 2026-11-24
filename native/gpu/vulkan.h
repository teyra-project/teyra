// Bounded C ABI for the Veyra Vulkan provider shim.
//
// This header is the only boundary between Veyra and Vulkan. It exposes opaque
// provider objects and plain integers; no Vulkan header, `VkInstance`,
// `VkDevice`, function pointer table or descriptor type escapes this boundary.
// The shim links the platform Vulkan loader (1.4.x on the reference host) and
// never creates a Veyra thread, callback or hidden submit.
//
// Ownership: every `veyra_vk_*` object returned through an out parameter is
// owned by the caller and must be destroyed exactly once with its matching
// destroy function. Handles received as parameters are borrowed. Images owned
// by a swapchain are borrowed texture handles and must not be destroyed.
//
// Errors: every fallible entry point returns `veyra_vk_status` (0 on success).
// A thread-local bounded message is available through `veyra_vk_last_error`.
#ifndef VEYRA_GPU_VULKAN_H
#define VEYRA_GPU_VULKAN_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VEYRA_VK_ABI_VERSION 1u
#define VEYRA_VK_ERROR_BYTES 512u
#define VEYRA_VK_MAX_DEVICES 16u
#define VEYRA_VK_MAX_COLOR_ATTACHMENTS 8u
#define VEYRA_VK_MAX_VERTEX_ATTRIBUTES 32u
#define VEYRA_VK_MAX_DESCRIPTOR_BINDINGS 64u
#define VEYRA_VK_MAX_HOST_NAME 256u

typedef enum veyra_vk_status {
    VEYRA_VK_OK = 0,
    VEYRA_VK_INVALID_ARGUMENT = 1,
    VEYRA_VK_OUT_OF_HOST_MEMORY = 2,
    VEYRA_VK_OUT_OF_DEVICE_MEMORY = 3,
    VEYRA_VK_DEVICE_LOST = 4,
    VEYRA_VK_INITIALIZATION_FAILED = 5,
    VEYRA_VK_UNSUPPORTED_FEATURE = 6,
    VEYRA_VK_LIMIT_EXCEEDED = 7,
    VEYRA_VK_SURFACE_LOST = 8,
    VEYRA_VK_SURFACE_OUT_OF_DATE = 9,
    VEYRA_VK_TIMEOUT = 10,
    VEYRA_VK_SHADER_INVALID = 11,
    VEYRA_VK_PIPELINE_INVALID = 12,
    VEYRA_VK_TOO_MANY_OBJECTS = 13,
    VEYRA_VK_INTERNAL = 14
} veyra_vk_status;

// Feature bits reported by `veyra_vk_device_query`.
enum {
    VEYRA_VK_FEATURE_COMPUTE = 1u << 0,
    VEYRA_VK_FEATURE_STORAGE_BUFFERS = 1u << 1,
    VEYRA_VK_FEATURE_STORAGE_TEXTURES = 1u << 2,
    VEYRA_VK_FEATURE_TIMESTAMP_QUERIES = 1u << 3,
    VEYRA_VK_FEATURE_OCCLUSION_QUERIES = 1u << 4,
    VEYRA_VK_FEATURE_INDIRECT_DRAW = 1u << 5,
    VEYRA_VK_FEATURE_INDIRECT_DISPATCH = 1u << 6,
    VEYRA_VK_FEATURE_TEXTURE_3D = 1u << 7,
    VEYRA_VK_FEATURE_TEXTURE_ARRAYS = 1u << 8,
    VEYRA_VK_FEATURE_CUBE_MAPS = 1u << 9,
    VEYRA_VK_FEATURE_MULTISAMPLE4 = 1u << 10,
    VEYRA_VK_FEATURE_MULTISAMPLE8 = 1u << 11,
    VEYRA_VK_FEATURE_SRGB_OUTPUT = 1u << 12,
    VEYRA_VK_FEATURE_HDR_OUTPUT = 1u << 13,
    VEYRA_VK_FEATURE_MAILBOX_PRESENT = 1u << 14,
    VEYRA_VK_FEATURE_IMMEDIATE_PRESENT = 1u << 15,
    VEYRA_VK_FEATURE_DEBUG_MARKERS = 1u << 16,
    VEYRA_VK_FEATURE_VALIDATION = 1u << 17,
    VEYRA_VK_FEATURE_DYNAMIC_RENDERING = 1u << 18,
    VEYRA_VK_FEATURE_TIMELINE_SEMAPHORES = 1u << 19
};

// `veyra_vk_device_query` limits array indices. Missing entries are zero.
enum {
    VEYRA_VK_LIMIT_MAX_BUFFER_BYTES = 0,
    VEYRA_VK_LIMIT_MAX_TEXTURE_2D = 1,
    VEYRA_VK_LIMIT_MAX_TEXTURE_3D = 2,
    VEYRA_VK_LIMIT_MAX_ARRAY_LAYERS = 3,
    VEYRA_VK_LIMIT_MAX_MIP_LEVELS = 4,
    VEYRA_VK_LIMIT_MAX_BINDINGS = 5,
    VEYRA_VK_LIMIT_MAX_CONSTANTS_BYTES = 6,
    VEYRA_VK_LIMIT_MAX_VERTEX_BUFFERS = 7,
    VEYRA_VK_LIMIT_MAX_VERTEX_ATTRIBUTES = 8,
    VEYRA_VK_LIMIT_MAX_COLOR_ATTACHMENTS = 9,
    VEYRA_VK_LIMIT_MAX_SAMPLE_COUNT = 10,
    VEYRA_VK_LIMIT_MAX_FRAMES_IN_FLIGHT = 11,
    VEYRA_VK_LIMIT_MAX_TIMESTAMP_QUERIES = 12,
    VEYRA_VK_LIMIT_MIN_UNIFORM_ALIGNMENT = 13,
    VEYRA_VK_LIMIT_MIN_STORAGE_ALIGNMENT = 14,
    VEYRA_VK_LIMIT_MIN_ROW_PITCH_ALIGNMENT = 15,
    VEYRA_VK_LIMIT_MAX_COMPUTE_WORKGROUP_X = 16,
    VEYRA_VK_LIMIT_MAX_COMPUTE_WORKGROUP_Y = 17,
    VEYRA_VK_LIMIT_MAX_COMPUTE_WORKGROUP_Z = 18,
    VEYRA_VK_LIMIT_MEMORY_HEAP_BYTES = 19,
    VEYRA_VK_LIMIT_MEMORY_BUDGET_BYTES = 20,
    VEYRA_VK_LIMIT_COUNT = 24
};

// `veyra_vk_device_query` properties array indices.
enum {
    VEYRA_VK_PROP_VENDOR_ID = 0,
    VEYRA_VK_PROP_DEVICE_ID = 1,
    VEYRA_VK_PROP_DEVICE_TYPE = 2,
    VEYRA_VK_PROP_DRIVER_VERSION = 3,
    VEYRA_VK_PROP_API_VERSION = 4,
    VEYRA_VK_PROP_DRIVER_ID = 5,
    VEYRA_VK_PROP_TIMESTAMP_VALID_BITS = 6,
    VEYRA_VK_PROP_QUEUE_FAMILY = 7,
    VEYRA_VK_PROP_COUNT = 8
};

// Descriptor binding types used by `veyra_vk_descriptor_layout_create`.
enum {
    VEYRA_VK_BINDING_UNIFORM_BUFFER = 0,
    VEYRA_VK_BINDING_STORAGE_BUFFER = 1,
    VEYRA_VK_BINDING_SAMPLED_TEXTURE = 2,
    VEYRA_VK_BINDING_STORAGE_TEXTURE = 3,
    VEYRA_VK_BINDING_SAMPLER = 4
};

// Pipeline binding point for descriptor-set binds.
enum { VEYRA_VK_BIND_GRAPHICS = 0, VEYRA_VK_BIND_COMPUTE = 1 };

// Load/ store operations for render passes.
enum { VEYRA_VK_LOAD = 0, VEYRA_VK_CLEAR = 1, VEYRA_VK_DONT_CARE = 2 };
enum { VEYRA_VK_STORE = 0, VEYRA_VK_STORE_DONT_CARE = 1 };

// Sampler filters and address modes.
enum { VEYRA_VK_FILTER_NEAREST = 0, VEYRA_VK_FILTER_LINEAR = 1 };
enum { VEYRA_VK_ADDRESS_REPEAT = 0, VEYRA_VK_ADDRESS_MIRRORED = 1,
       VEYRA_VK_ADDRESS_CLAMP_EDGE = 2, VEYRA_VK_ADDRESS_CLAMP_BORDER = 3,
       VEYRA_VK_ADDRESS_MIRROR_CLAMP_EDGE = 4 };
enum { VEYRA_VK_MIPMAP_NEAREST = 0, VEYRA_VK_MIPMAP_LINEAR = 1 };

// Query types.
enum { VEYRA_VK_QUERY_TIMESTAMP = 0, VEYRA_VK_QUERY_OCCLUSION = 1 };

// Numeric Vulkan values are part of this ABI. They match Vulkan 1.0..1.4 and
// are intentionally not translated: callers that derive layouts, formats and
// access masks own the mapping. The reference values used by the tests:
//   VK_FORMAT_R8G8B8A8_UNORM = 37, VK_FORMAT_R8G8B8A8_SRGB = 43
//   VK_FORMAT_B8G8R8A8_UNORM = 44, VK_FORMAT_B8G8R8A8_SRGB = 50
//   VK_FORMAT_R32G32B32A32_SFLOAT = 109, VK_FORMAT_R32G32_SFLOAT = 103
//   VK_IMAGE_LAYOUT_UNDEFINED = 0, VK_IMAGE_LAYOUT_GENERAL = 1
//   VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL = 2
//   VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL = 5
//   VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL = 6
//   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL = 7
//   VK_IMAGE_LAYOUT_PRESENT_SRC_KHR = 1000001002
//   VK_ACCESS_* and VK_PIPELINE_STAGE_* are Vulkan's numeric values.

typedef struct veyra_vk_instance veyra_vk_instance;
typedef struct veyra_vk_device veyra_vk_device;
typedef struct veyra_vk_surface veyra_vk_surface;
typedef struct veyra_vk_swapchain veyra_vk_swapchain;
typedef struct veyra_vk_buffer veyra_vk_buffer;
typedef struct veyra_vk_texture veyra_vk_texture;
typedef struct veyra_vk_sampler veyra_vk_sampler;
typedef struct veyra_vk_shader veyra_vk_shader;
typedef struct veyra_vk_descriptor_layout veyra_vk_descriptor_layout;
typedef struct veyra_vk_descriptor_pool veyra_vk_descriptor_pool;
typedef struct veyra_vk_descriptor_set veyra_vk_descriptor_set;
typedef struct veyra_vk_render_pass veyra_vk_render_pass;
typedef struct veyra_vk_framebuffer veyra_vk_framebuffer;
typedef struct veyra_vk_pipeline veyra_vk_pipeline;
typedef struct veyra_vk_command_pool veyra_vk_command_pool;
typedef struct veyra_vk_command_buffer veyra_vk_command_buffer;
typedef struct veyra_vk_fence veyra_vk_fence;
typedef struct veyra_vk_semaphore veyra_vk_semaphore;
typedef struct veyra_vk_query_pool veyra_vk_query_pool;
typedef struct veyra_vk_pipeline_cache veyra_vk_pipeline_cache;

// Provider -----------------------------------------------------------------

uint32_t veyra_vk_abi_version(void);
const char *veyra_vk_status_name(int32_t status);
// Copies a bounded NUL-terminated diagnostic message for the calling thread.
// Returns the number of bytes copied, excluding the NUL, or -1 if args are bad.
int32_t veyra_vk_last_error(char *buffer, uint32_t capacity);
// Reports loader/provider facts before creating an instance.
// out[0] = loader version, out[1] = provider header version,
// out[2] = validation layer present (0/1), out[3] = debug-utils extension (0/1).
int32_t veyra_vk_provider_info(uint32_t *out, uint32_t count);
int32_t veyra_vk_validation_available(void);

// Instance and device ------------------------------------------------------

// `extensions` is an array of NUL-terminated extension names. `validation`
// enables VK_LAYER_KHRONOS_validation when present; `debug_utils` creates a
// messenger and keeps only the newest bounded diagnostic message.
int32_t veyra_vk_instance_create(const char *application_name, uint32_t application_version,
                                 uint32_t api_version, int32_t validation, int32_t debug_utils,
                                 const char *const *extensions, uint32_t extension_count,
                                 veyra_vk_instance **out);
void veyra_vk_instance_destroy(veyra_vk_instance *instance);
int32_t veyra_vk_instance_info(veyra_vk_instance *instance, uint32_t *out, uint32_t count);
uint32_t veyra_vk_device_count(veyra_vk_instance *instance);
int32_t veyra_vk_device_query(veyra_vk_instance *instance, uint32_t index,
                              uint32_t *features, uint64_t *limits, uint64_t *properties);
int32_t veyra_vk_device_name(veyra_vk_instance *instance, uint32_t index,
                             char *buffer, uint32_t capacity);
int32_t veyra_vk_device_driver_info(veyra_vk_instance *instance, uint32_t index,
                                    char *buffer, uint32_t capacity);
// `features` requests VEYRA_VK_FEATURE_* bits. A requested bit that the device
// does not report fails with VEYRA_VK_UNSUPPORTED_FEATURE before device
// creation. `queue_family` selects a queue; pass 0xffffffff for automatic.
int32_t veyra_vk_device_create(veyra_vk_instance *instance, uint32_t index,
                               uint32_t required_features, uint32_t queue_family,
                               int32_t validation, veyra_vk_device **out);
void veyra_vk_device_destroy(veyra_vk_device *device);
int32_t veyra_vk_device_wait_idle(veyra_vk_device *device);
// Returns the shim's internal queue family selection.
uint32_t veyra_vk_device_queue_family(veyra_vk_device *device);
// The native handles are exposed only for the public extension's unsafe view.
// They are never part of the portable core contract.
uint64_t veyra_vk_device_native_handle(veyra_vk_device *device);
uint64_t veyra_vk_device_queue_handle(veyra_vk_device *device);
uint64_t veyra_vk_instance_native_handle(veyra_vk_instance *instance);
// Shim-internal tokens (the opaque wrapper addresses) are the handles that
// every other entry point accepts. They are not Vulkan handles.
uint64_t veyra_vk_device_token(veyra_vk_device *device);
uint64_t veyra_vk_instance_token(veyra_vk_instance *instance);

// Pipeline cache -----------------------------------------------------------

int32_t veyra_vk_pipeline_cache_create(veyra_vk_device *device, const void *data,
                                       size_t bytes, veyra_vk_pipeline_cache **out);
int32_t veyra_vk_pipeline_cache_size(veyra_vk_pipeline_cache *cache, size_t *out_bytes);
int32_t veyra_vk_pipeline_cache_data(veyra_vk_pipeline_cache *cache, void *destination,
                                     size_t capacity, size_t *out_bytes);
void veyra_vk_pipeline_cache_destroy(veyra_vk_pipeline_cache *cache);

// Buffers ------------------------------------------------------------------

// `usage` is a Vulkan VkBufferUsageFlags value. `host_visible` selects a
// host-visible memory type and keeps the allocation persistently mapped.
int32_t veyra_vk_buffer_create(veyra_vk_device *device, uint64_t size, uint32_t usage,
                               int32_t host_visible, veyra_vk_buffer **out);
void veyra_vk_buffer_destroy(veyra_vk_buffer *buffer);
uint64_t veyra_vk_buffer_size(veyra_vk_buffer *buffer);
int32_t veyra_vk_buffer_write(veyra_vk_buffer *buffer, uint64_t offset,
                              const void *source, uint64_t bytes);
int32_t veyra_vk_buffer_read(veyra_vk_buffer *buffer, uint64_t offset,
                             void *destination, uint64_t bytes);
int32_t veyra_vk_buffer_flush(veyra_vk_buffer *buffer, uint64_t offset, uint64_t bytes);
int32_t veyra_vk_buffer_invalidate(veyra_vk_buffer *buffer, uint64_t offset, uint64_t bytes);

// Textures and samplers ----------------------------------------------------

// `usage` is a Vulkan VkImageUsageFlags value. `format` is a VkFormat value.
// The created texture has one default full-range view and starts in
// VK_IMAGE_LAYOUT_UNDEFINED. Format support is checked against the device's
// image format properties.
int32_t veyra_vk_texture_create(veyra_vk_device *device, uint32_t width, uint32_t height,
                                uint32_t depth, uint32_t mip_levels, uint32_t array_layers,
                                uint32_t sample_count, uint32_t format, uint32_t usage,
                                veyra_vk_texture **out);
void veyra_vk_texture_destroy(veyra_vk_texture *texture);
uint32_t veyra_vk_texture_format(veyra_vk_texture *texture);
uint32_t veyra_vk_texture_width(veyra_vk_texture *texture);
uint32_t veyra_vk_texture_height(veyra_vk_texture *texture);
uint32_t veyra_vk_texture_depth(veyra_vk_texture *texture);
uint32_t veyra_vk_texture_mip_levels(veyra_vk_texture *texture);
uint32_t veyra_vk_texture_array_layers(veyra_vk_texture *texture);
uint32_t veyra_vk_texture_sample_count(veyra_vk_texture *texture);
uint32_t veyra_vk_texture_layout(veyra_vk_texture *texture);
int32_t veyra_vk_texture_create_view(veyra_vk_texture *texture, uint32_t base_mip,
                                     uint32_t mip_count, uint32_t base_layer,
                                     uint32_t layer_count, uint32_t dimension,
                                     uint32_t format, veyra_vk_texture **out);
int32_t veyra_vk_sampler_create(veyra_vk_device *device, uint32_t mag_filter,
                                uint32_t min_filter, uint32_t mipmap_mode,
                                uint32_t address_u, uint32_t address_v, uint32_t address_w,
                                float min_lod, float max_lod, float max_anisotropy,
                                veyra_vk_sampler **out);
void veyra_vk_sampler_destroy(veyra_vk_sampler *sampler);

// Shaders and pipelines ----------------------------------------------------

int32_t veyra_vk_shader_create(veyra_vk_device *device, const void *spirv, size_t bytes,
                               veyra_vk_shader **out);
void veyra_vk_shader_destroy(veyra_vk_shader *shader);
int32_t veyra_vk_descriptor_layout_create(veyra_vk_device *device,
                                          const uint32_t *bindings, uint32_t binding_count,
                                          veyra_vk_descriptor_layout **out);
void veyra_vk_descriptor_layout_destroy(veyra_vk_descriptor_layout *layout);
// `attributes` is a packed array of 3-word records:
//   [location, VkFormat, byte_offset]
// `vertex_stride` is the single vertex binding stride. `push_constant_bytes`
// is 0 or a range available to vertex+fragment (graphics) / compute stages.
int32_t veyra_vk_graphics_pipeline_create(veyra_vk_device *device,
                                          veyra_vk_render_pass *render_pass,
                                          veyra_vk_shader *vertex_shader,
                                          veyra_vk_shader *fragment_shader,
                                          const char *vertex_entry, const char *fragment_entry,
                                          const uint32_t *attributes, uint32_t attribute_count,
                                          uint32_t vertex_stride,
                                          veyra_vk_descriptor_layout *layout,
                                          uint32_t push_constant_bytes, uint32_t color_count,
                                          int32_t blend, int32_t depth_test,
                                          veyra_vk_pipeline **out);
int32_t veyra_vk_compute_pipeline_create(veyra_vk_device *device, veyra_vk_shader *shader,
                                         const char *entry, veyra_vk_descriptor_layout *layout,
                                         uint32_t push_constant_bytes, veyra_vk_pipeline **out);
void veyra_vk_pipeline_destroy(veyra_vk_pipeline *pipeline);

// Render passes and framebuffers -------------------------------------------

int32_t veyra_vk_render_pass_create(veyra_vk_device *device, const uint32_t *formats,
                                    uint32_t color_count, uint32_t sample_count,
                                    int32_t load_op, int32_t store_op,
                                    uint32_t initial_layout, uint32_t final_layout,
                                    int32_t has_depth, uint32_t depth_format,
                                    int32_t depth_load_op, int32_t depth_store_op,
                                    uint32_t depth_initial_layout, uint32_t depth_final_layout,
                                    veyra_vk_render_pass **out);
void veyra_vk_render_pass_destroy(veyra_vk_render_pass *render_pass);
// `attachments` are borrowed textures: first the color textures, then the
// optional depth texture. A framebuffer does not own them.
int32_t veyra_vk_framebuffer_create(veyra_vk_device *device, veyra_vk_render_pass *render_pass,
                                    void *const *attachments, uint32_t attachment_count,
                                    uint32_t width, uint32_t height,
                                    veyra_vk_framebuffer **out);
void veyra_vk_framebuffer_destroy(veyra_vk_framebuffer *framebuffer);

// Descriptor pools and sets ------------------------------------------------

int32_t veyra_vk_descriptor_pool_create(veyra_vk_device *device, uint32_t max_sets,
                                        uint32_t uniform_buffers, uint32_t storage_buffers,
                                        uint32_t sampled_textures, uint32_t storage_textures,
                                        uint32_t samplers,
                                        veyra_vk_descriptor_pool **out);
void veyra_vk_descriptor_pool_destroy(veyra_vk_descriptor_pool *pool);
int32_t veyra_vk_descriptor_pool_reset(veyra_vk_descriptor_pool *pool);
int32_t veyra_vk_descriptor_set_alloc(veyra_vk_descriptor_pool *pool,
                                      veyra_vk_descriptor_layout *layout,
                                      veyra_vk_descriptor_set **out);
int32_t veyra_vk_descriptor_set_write_uniform(veyra_vk_descriptor_set *set, uint32_t binding,
                                              veyra_vk_buffer *buffer, uint64_t offset,
                                              uint64_t size);
int32_t veyra_vk_descriptor_set_write_storage(veyra_vk_descriptor_set *set, uint32_t binding,
                                              veyra_vk_buffer *buffer, uint64_t offset,
                                              uint64_t size);
int32_t veyra_vk_descriptor_set_write_texture(veyra_vk_descriptor_set *set, uint32_t binding,
                                              veyra_vk_texture *texture,
                                              veyra_vk_sampler *sampler);
int32_t veyra_vk_descriptor_set_write_storage_texture(veyra_vk_descriptor_set *set,
                                                      uint32_t binding,
                                                      veyra_vk_texture *texture);

// Command pools and buffers ------------------------------------------------

int32_t veyra_vk_command_pool_create(veyra_vk_device *device, veyra_vk_command_pool **out);
void veyra_vk_command_pool_destroy(veyra_vk_command_pool *pool);
int32_t veyra_vk_command_pool_reset(veyra_vk_command_pool *pool);
int32_t veyra_vk_command_buffer_create(veyra_vk_command_pool *pool,
                                       veyra_vk_command_buffer **out);
void veyra_vk_command_buffer_destroy(veyra_vk_command_buffer *command);
int32_t veyra_vk_command_begin(veyra_vk_command_buffer *command, int32_t one_time_submit);
int32_t veyra_vk_command_end(veyra_vk_command_buffer *command);
int32_t veyra_vk_command_reset(veyra_vk_command_buffer *command);

int32_t veyra_vk_cmd_begin_render_pass(veyra_vk_command_buffer *command,
                                       veyra_vk_render_pass *render_pass,
                                       veyra_vk_framebuffer *framebuffer,
                                       const float *clear_colors, uint32_t color_count,
                                       float clear_depth, uint32_t clear_stencil,
                                       int32_t has_depth);
int32_t veyra_vk_cmd_end_render_pass(veyra_vk_command_buffer *command);
int32_t veyra_vk_cmd_bind_graphics_pipeline(veyra_vk_command_buffer *command,
                                            veyra_vk_pipeline *pipeline);
int32_t veyra_vk_cmd_bind_compute_pipeline(veyra_vk_command_buffer *command,
                                           veyra_vk_pipeline *pipeline);
int32_t veyra_vk_cmd_bind_descriptor_set(veyra_vk_command_buffer *command,
                                         veyra_vk_descriptor_set *set, uint32_t bind_point);
int32_t veyra_vk_cmd_push_constants(veyra_vk_command_buffer *command,
                                    veyra_vk_pipeline *pipeline, uint32_t stage_flags,
                                    uint32_t offset, uint32_t size, const void *data);
int32_t veyra_vk_cmd_set_viewport(veyra_vk_command_buffer *command, float x, float y,
                                  float width, float height, float min_depth, float max_depth);
int32_t veyra_vk_cmd_set_scissor(veyra_vk_command_buffer *command, int32_t x, int32_t y,
                                 uint32_t width, uint32_t height);
int32_t veyra_vk_cmd_bind_vertex_buffer(veyra_vk_command_buffer *command, uint32_t binding,
                                        veyra_vk_buffer *buffer, uint64_t offset);
int32_t veyra_vk_cmd_bind_index_buffer(veyra_vk_command_buffer *command,
                                       veyra_vk_buffer *buffer, uint64_t offset,
                                       uint32_t index_type);
int32_t veyra_vk_cmd_draw(veyra_vk_command_buffer *command, uint32_t vertex_count,
                          uint32_t instance_count, uint32_t first_vertex,
                          uint32_t first_instance);
int32_t veyra_vk_cmd_draw_indexed(veyra_vk_command_buffer *command, uint32_t index_count,
                                  uint32_t instance_count, uint32_t first_index,
                                  int32_t vertex_offset, uint32_t first_instance);
int32_t veyra_vk_cmd_draw_indirect(veyra_vk_command_buffer *command,
                                   veyra_vk_buffer *buffer, uint64_t offset,
                                   uint32_t draw_count, uint32_t stride);
int32_t veyra_vk_cmd_dispatch(veyra_vk_command_buffer *command, uint32_t x, uint32_t y,
                              uint32_t z);
int32_t veyra_vk_cmd_dispatch_indirect(veyra_vk_command_buffer *command,
                                       veyra_vk_buffer *buffer, uint64_t offset);
int32_t veyra_vk_cmd_copy_buffer(veyra_vk_command_buffer *command,
                                 veyra_vk_buffer *source, uint64_t source_offset,
                                 veyra_vk_buffer *destination, uint64_t destination_offset,
                                 uint64_t bytes);
int32_t veyra_vk_cmd_copy_buffer_to_texture(veyra_vk_command_buffer *command,
                                            veyra_vk_buffer *source, uint64_t source_offset,
                                            uint32_t bytes_per_row, uint32_t rows_per_image,
                                            veyra_vk_texture *destination,
                                            uint32_t destination_mip, uint32_t destination_layer,
                                            uint32_t x, uint32_t y, uint32_t z,
                                            uint32_t width, uint32_t height, uint32_t depth);
int32_t veyra_vk_cmd_copy_texture_to_buffer(veyra_vk_command_buffer *command,
                                            veyra_vk_texture *source,
                                            uint32_t source_mip, uint32_t source_layer,
                                            uint32_t x, uint32_t y, uint32_t z,
                                            uint32_t width, uint32_t height, uint32_t depth,
                                            veyra_vk_buffer *destination,
                                            uint64_t destination_offset,
                                            uint32_t bytes_per_row, uint32_t rows_per_image);
int32_t veyra_vk_cmd_copy_texture(veyra_vk_command_buffer *command,
                                  veyra_vk_texture *source, uint32_t source_mip,
                                  uint32_t source_layer, uint32_t source_x, uint32_t source_y,
                                  uint32_t source_z, uint32_t source_width,
                                  uint32_t source_height, uint32_t source_depth,
                                  veyra_vk_texture *destination, uint32_t destination_mip,
                                  uint32_t destination_layer, uint32_t destination_x,
                                  uint32_t destination_y, uint32_t destination_z);
int32_t veyra_vk_cmd_blit_texture(veyra_vk_command_buffer *command,
                                  veyra_vk_texture *source, uint32_t source_mip,
                                  uint32_t source_layer, uint32_t source_x, uint32_t source_y,
                                  uint32_t source_z, uint32_t source_width,
                                  uint32_t source_height, uint32_t source_depth,
                                  veyra_vk_texture *destination, uint32_t destination_mip,
                                  uint32_t destination_layer, uint32_t destination_x,
                                  uint32_t destination_y, uint32_t destination_z,
                                  uint32_t destination_width, uint32_t destination_height,
                                  uint32_t destination_depth, uint32_t filter);
// Explicit barriers. `source_stage`/`destination_stage` are VkPipelineStageFlags
// values; `source_access`/`destination_access` are VkAccessFlags values. The
// caller derives them from declared usage. The texture barrier also records
// the new layout in the borrowed texture handle.
int32_t veyra_vk_cmd_barrier_buffer(veyra_vk_command_buffer *command,
                                    veyra_vk_buffer *buffer, uint64_t offset, uint64_t size,
                                    uint64_t source_stage, uint64_t destination_stage,
                                    uint32_t source_access, uint32_t destination_access);
int32_t veyra_vk_cmd_barrier_texture(veyra_vk_command_buffer *command,
                                     veyra_vk_texture *texture,
                                     uint64_t source_stage, uint64_t destination_stage,
                                     uint32_t source_access, uint32_t destination_access,
                                     uint32_t old_layout, uint32_t new_layout,
                                     uint32_t base_mip, uint32_t mip_count,
                                     uint32_t base_layer, uint32_t layer_count);
int32_t veyra_vk_cmd_barrier_global(veyra_vk_command_buffer *command,
                                    uint64_t source_stage, uint64_t destination_stage,
                                    uint32_t source_access, uint32_t destination_access);
int32_t veyra_vk_cmd_reset_query_pool(veyra_vk_command_buffer *command,
                                      veyra_vk_query_pool *pool, uint32_t first, uint32_t count);
int32_t veyra_vk_cmd_write_timestamp(veyra_vk_command_buffer *command,
                                     veyra_vk_query_pool *pool, uint32_t index,
                                     uint64_t stage);
int32_t veyra_vk_cmd_begin_query(veyra_vk_command_buffer *command,
                                 veyra_vk_query_pool *pool, uint32_t index);
int32_t veyra_vk_cmd_end_query(veyra_vk_command_buffer *command,
                               veyra_vk_query_pool *pool, uint32_t index);
int32_t veyra_vk_cmd_begin_debug_label(veyra_vk_command_buffer *command, const char *name,
                                       uint32_t red, uint32_t green, uint32_t blue,
                                       uint32_t alpha);
int32_t veyra_vk_cmd_end_debug_label(veyra_vk_command_buffer *command);
int32_t veyra_vk_cmd_insert_debug_label(veyra_vk_command_buffer *command, const char *name,
                                        uint32_t red, uint32_t green, uint32_t blue,
                                        uint32_t alpha);

// Fences, semaphores and submission ----------------------------------------

int32_t veyra_vk_fence_create(veyra_vk_device *device, int32_t signalled,
                              veyra_vk_fence **out);
void veyra_vk_fence_destroy(veyra_vk_fence *fence);
int32_t veyra_vk_fence_wait(veyra_vk_fence *fence, uint64_t timeout_ns);
int32_t veyra_vk_fence_status(veyra_vk_fence *fence);
int32_t veyra_vk_fence_reset(veyra_vk_fence *fence);
int32_t veyra_vk_semaphore_create(veyra_vk_device *device, veyra_vk_semaphore **out);
void veyra_vk_semaphore_destroy(veyra_vk_semaphore *semaphore);
// `command` may be NULL for a pure semaphore/fence submit. Returns
// VEYRA_VK_DEVICE_LOST when vkQueueSubmit reports device loss.
int32_t veyra_vk_queue_submit(veyra_vk_device *device, veyra_vk_command_buffer *command,
                              veyra_vk_semaphore *wait_semaphore, uint64_t wait_stage,
                              veyra_vk_semaphore *signal_semaphore, veyra_vk_fence *fence);
int32_t veyra_vk_queue_wait_idle(veyra_vk_device *device);

// Query pools --------------------------------------------------------------

int32_t veyra_vk_query_pool_create(veyra_vk_device *device, uint32_t type, uint32_t count,
                                   veyra_vk_query_pool **out);
void veyra_vk_query_pool_destroy(veyra_vk_query_pool *pool);
int32_t veyra_vk_query_pool_results(veyra_vk_query_pool *pool, uint32_t first, uint32_t count,
                                    uint64_t *destination);

// Surface and swapchain (optional; MoltenVK on macOS) -----------------------

// `metal_layer` is the native CAMetalLayer pointer. The surface borrows it.
// The extension is resolved through vkGetInstanceProcAddr and fails closed if
// VK_EXT_metal_surface is not present.
int32_t veyra_vk_surface_create_metal(veyra_vk_instance *instance, void *metal_layer,
                                      veyra_vk_surface **out);
void veyra_vk_surface_destroy(veyra_vk_surface *surface);
int32_t veyra_vk_surface_supported(veyra_vk_instance *instance, uint32_t device_index,
                                   veyra_vk_surface *surface, uint32_t *out);
int32_t veyra_vk_swapchain_create(veyra_vk_device *device, veyra_vk_surface *surface,
                                  uint32_t width, uint32_t height, uint32_t format,
                                  uint32_t color_space, uint32_t present_mode,
                                  uint32_t image_count, veyra_vk_swapchain **out);
void veyra_vk_swapchain_destroy(veyra_vk_swapchain *swapchain);
int32_t veyra_vk_swapchain_info(veyra_vk_swapchain *swapchain, uint32_t *out, uint32_t count);
int32_t veyra_vk_swapchain_acquire(veyra_vk_swapchain *swapchain,
                                   veyra_vk_semaphore *semaphore, uint64_t timeout_ns,
                                   uint32_t *image_index, int32_t *out_of_date);
int32_t veyra_vk_swapchain_present(veyra_vk_swapchain *swapchain,
                                   veyra_vk_semaphore *wait_semaphore, uint32_t image_index,
                                   int32_t *out_of_date);
veyra_vk_texture *veyra_vk_swapchain_texture(veyra_vk_swapchain *swapchain,
                                             uint32_t image_index);

#ifdef __cplusplus
}
#endif

#endif
