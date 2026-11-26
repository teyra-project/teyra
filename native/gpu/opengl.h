/*
 * Flat C ABI for the Teyra OpenGL/GLES compatibility backend.
 *
 * The shim owns the platform GL context on macOS (CGL, no visible window) and
 * adopts an already-current context on other platforms.  It exposes a
 * single-threaded, explicit command-recording model: create resources, record
 * commands into a bounded replay buffer, submit once, then present.  It never
 * creates a Teyra thread and never calls back into Teyra code.
 *
 * Desktop GL 4.1 and GLES 3.1 are the supported profiles.  Features that a
 * profile does not provide are reported as unavailable by vglContextInfo and
 * are rejected before native creation.  All handles are opaque and owned by
 * the caller; destroy functions are explicit.
 *
 * ABI: C, 64-bit.  Structs contain only fixed-width scalar fields and pointers
 * are never embedded in a returned value struct.
 */
#ifndef TEYRA_GL_H
#define TEYRA_GL_H

#include <stdint.h>
#include <stddef.h>

#if defined(_WIN32)
#define VGL_API __declspec(dllexport)
#define VGL_CALL __stdcall
#else
#define VGL_API __attribute__((visibility("default")))
#define VGL_CALL
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct VglContext VglContext;
typedef struct VglBuffer VglBuffer;
typedef struct VglTexture VglTexture;
typedef struct VglTextureView VglTextureView;
typedef struct VglSampler VglSampler;
typedef struct VglShader VglShader;
typedef struct VglPipeline VglPipeline;
typedef struct VglRenderPass VglRenderPass;
typedef struct VglSurface VglSurface;
typedef struct VglCommandBuffer VglCommandBuffer;
typedef struct VglFence VglFence;
typedef struct VglQuerySet VglQuerySet;

/* Status values shared with the Teyra adapter.  Zero is success. */
enum {
    VGL_OK = 0,
    VGL_INVALID_ARGUMENT = 1,
    VGL_INVALID_STATE = 2,
    VGL_UNSUPPORTED = 3,
    VGL_LIMIT_EXCEEDED = 4,
    VGL_OUT_OF_MEMORY = 5,
    VGL_DEVICE_LOST = 6,
    VGL_SHADER_INVALID = 7,
    VGL_INTERNAL = 8,
    VGL_NOT_READY = 9,
    VGL_TIMEOUT = 10,
    VGL_SURFACE_OUT_OF_DATE = 11
};

/* API profile.  On macOS only desktop GL 4.1 core can be created. */
enum {
    VGL_API_DESKTOP = 1,
    VGL_API_GLES = 2
};

/* Context string selectors for vglContextString. */
enum {
    VGL_STRING_VENDOR = 0,
    VGL_STRING_RENDERER = 1,
    VGL_STRING_VERSION = 2,
    VGL_STRING_GLSL = 3
};

/* Texture formats.  The adapter maps core GpuTextureFormat values here. */
enum {
    VGL_FORMAT_UNKNOWN = 0,
    VGL_FORMAT_R8_UNORM = 1,
    VGL_FORMAT_R8G8_UNORM = 2,
    VGL_FORMAT_R8G8B8A8_UNORM = 3,
    VGL_FORMAT_R8G8B8A8_UNORM_SRGB = 4,
    VGL_FORMAT_B8G8R8A8_UNORM = 5,
    VGL_FORMAT_B8G8R8A8_UNORM_SRGB = 6,
    VGL_FORMAT_R16G16B16A16_UNORM = 7,
    VGL_FORMAT_R16G16B16A16_SFLOAT = 8,
    VGL_FORMAT_R32G32B32A32_SFLOAT = 9,
    VGL_FORMAT_R8_SNORM = 10,
    VGL_FORMAT_R8G8_SNORM = 11,
    VGL_FORMAT_R8G8B8A8_SNORM = 12,
    VGL_FORMAT_R16_SFLOAT = 13,
    VGL_FORMAT_R16G16_SFLOAT = 14,
    VGL_FORMAT_R32_SFLOAT = 15,
    VGL_FORMAT_R32G32_SFLOAT = 16,
    VGL_FORMAT_D16_UNORM = 17,
    VGL_FORMAT_D24_UNORM_S8_UINT = 18,
    VGL_FORMAT_D32_SFLOAT = 19,
    VGL_FORMAT_D32_SFLOAT_S8_UINT = 20,
    VGL_FORMAT_R8_UINT = 21,
    VGL_FORMAT_R32_UINT = 22,
    VGL_FORMAT_R32_SINT = 23
};

/* Buffer usage bits.  They are advisory: the adapter validates the portable
 * contract, the shim only chooses a GL hint and readback policy. */
enum {
    VGL_BUFFER_VERTEX = 1u << 0,
    VGL_BUFFER_INDEX = 1u << 1,
    VGL_BUFFER_UNIFORM = 1u << 2,
    VGL_BUFFER_STORAGE = 1u << 3,
    VGL_BUFFER_INDIRECT = 1u << 4,
    VGL_BUFFER_COPY_SOURCE = 1u << 5,
    VGL_BUFFER_COPY_DESTINATION = 1u << 6,
    VGL_BUFFER_MAP_READ = 1u << 7,
    VGL_BUFFER_MAP_WRITE = 1u << 8
};

/* Texture usage bits. */
enum {
    VGL_TEXTURE_SAMPLED = 1u << 0,
    VGL_TEXTURE_STORAGE = 1u << 1,
    VGL_TEXTURE_COLOR_ATTACHMENT = 1u << 2,
    VGL_TEXTURE_DEPTH_ATTACHMENT = 1u << 3,
    VGL_TEXTURE_COPY_SOURCE = 1u << 4,
    VGL_TEXTURE_COPY_DESTINATION = 1u << 5
};

/* Clear and barrier masks. */
enum {
    VGL_CLEAR_COLOR = 1u << 0,
    VGL_CLEAR_DEPTH = 1u << 1,
    VGL_CLEAR_STENCIL = 1u << 2
};

enum {
    VGL_BARRIER_VERTEX = 1u << 0,
    VGL_BARRIER_INDEX = 1u << 1,
    VGL_BARRIER_UNIFORM = 1u << 2,
    VGL_BARRIER_TEXTURE_FETCH = 1u << 3,
    VGL_BARRIER_STORAGE = 1u << 4,
    VGL_BARRIER_IMAGE = 1u << 5,
    VGL_BARRIER_INDIRECT = 1u << 6,
    VGL_BARRIER_FRAMEBUFFER = 1u << 7,
    VGL_BARRIER_ALL = 0xffffffffu
};

/* Index and primitive types. */
enum {
    VGL_INDEX_U16 = 1,
    VGL_INDEX_U32 = 2
};

enum {
    VGL_TOPOLOGY_POINTS = 1,
    VGL_TOPOLOGY_LINES = 2,
    VGL_TOPOLOGY_LINE_STRIP = 3,
    VGL_TOPOLOGY_TRIANGLES = 4,
    VGL_TOPOLOGY_TRIANGLE_STRIP = 5
};

/* Vertex attribute formats.  A format is tightly typed; stride and offset are
 * separate fields. */
enum {
    VGL_VERTEX_F32 = 1,
    VGL_VERTEX_F32X2 = 2,
    VGL_VERTEX_F32X3 = 3,
    VGL_VERTEX_F32X4 = 4,
    VGL_VERTEX_I32 = 5,
    VGL_VERTEX_I32X2 = 6,
    VGL_VERTEX_I32X3 = 7,
    VGL_VERTEX_I32X4 = 8,
    VGL_VERTEX_U32 = 9,
    VGL_VERTEX_U32X2 = 10,
    VGL_VERTEX_U32X3 = 11,
    VGL_VERTEX_U32X4 = 12,
    VGL_VERTEX_U8X4_NORM = 13,
    VGL_VERTEX_U8X4 = 14,
    VGL_VERTEX_U16X2_NORM = 15,
    VGL_VERTEX_U16X2 = 16
};

/* Comparison functions. */
enum {
    VGL_COMPARE_NEVER = 1,
    VGL_COMPARE_LESS = 2,
    VGL_COMPARE_EQUAL = 3,
    VGL_COMPARE_LEQUAL = 4,
    VGL_COMPARE_GREATER = 5,
    VGL_COMPARE_NOTEQUAL = 6,
    VGL_COMPARE_GEQUAL = 7,
    VGL_COMPARE_ALWAYS = 8
};

/* Blend factors and operations. */
enum {
    VGL_BLEND_ZERO = 1,
    VGL_BLEND_ONE = 2,
    VGL_BLEND_SRC_COLOR = 3,
    VGL_BLEND_ONE_MINUS_SRC_COLOR = 4,
    VGL_BLEND_SRC_ALPHA = 5,
    VGL_BLEND_ONE_MINUS_SRC_ALPHA = 6,
    VGL_BLEND_DST_ALPHA = 7,
    VGL_BLEND_ONE_MINUS_DST_ALPHA = 8,
    VGL_BLEND_DST_COLOR = 9,
    VGL_BLEND_ONE_MINUS_DST_COLOR = 10
};

enum {
    VGL_BLEND_OP_ADD = 1,
    VGL_BLEND_OP_MIN = 2,
    VGL_BLEND_OP_MAX = 3
};

/* Filter modes. */
enum {
    VGL_FILTER_NEAREST = 1,
    VGL_FILTER_LINEAR = 2
};

enum {
    VGL_MIPMAP_NEAREST = 1,
    VGL_MIPMAP_LINEAR = 2
};

/* Address modes. */
enum {
    VGL_ADDRESS_REPEAT = 1,
    VGL_ADDRESS_MIRRORED_REPEAT = 2,
    VGL_ADDRESS_CLAMP_TO_EDGE = 3,
    VGL_ADDRESS_CLAMP_TO_BORDER = 4
};

/* Culling and winding. */
enum {
    VGL_CULL_NONE = 1,
    VGL_CULL_FRONT = 2,
    VGL_CULL_BACK = 3
};

enum {
    VGL_FRONT_CCW = 1,
    VGL_FRONT_CW = 2
};

/* Query kinds. */
enum {
    VGL_QUERY_TIMESTAMP = 1,
    VGL_QUERY_OCCLUSION = 2
};

/* Resource access declaration used by storage bindings. */
enum {
    VGL_ACCESS_READ = 1,
    VGL_ACCESS_WRITE = 2,
    VGL_ACCESS_READ_WRITE = 3
};

typedef struct VglInfo {
    int32_t api;
    int32_t major;
    int32_t minor;
    int32_t core_profile;
    int32_t compute;
    int32_t storage_buffers;
    int32_t storage_textures;
    int32_t indirect_draw;
    int32_t indirect_dispatch;
    int32_t texture3d;
    int32_t texture_arrays;
    int32_t cube_maps;
    int32_t timestamp_queries;
    int32_t occlusion_queries;
    int32_t debug_markers;
    int32_t debug_output;
    int32_t persistent_mapping;
    int32_t max_texture_2d;
    int32_t max_texture_3d;
    int32_t max_array_layers;
    int32_t max_samples;
    int32_t max_color_attachments;
    int32_t max_vertex_attributes;
    int32_t max_uniform_buffer_bytes;
    int32_t max_storage_buffer_bytes;
    int32_t max_uniform_buffer_bindings;
    int32_t max_storage_buffer_bindings;
    int32_t max_texture_units;
    int32_t uniform_buffer_alignment;
    int32_t storage_buffer_alignment;
    int32_t max_frames_in_flight;
    int32_t timestamp_bits;
} VglInfo;

typedef struct VglPipelineDesc {
    int32_t topology;
    int32_t cull;
    int32_t front_face;
    int32_t blend_enable;
    int32_t blend_src_color;
    int32_t blend_dst_color;
    int32_t blend_op_color;
    int32_t blend_src_alpha;
    int32_t blend_dst_alpha;
    int32_t blend_op_alpha;
    int32_t depth_test;
    int32_t depth_write;
    int32_t depth_compare;
    int32_t sample_count;
    int32_t alpha_to_coverage;
    uint32_t color_mask;
} VglPipelineDesc;

/* ------------------------------------------------------------------------- */
/* Context                                                                   */
/* ------------------------------------------------------------------------- */

VGL_API int32_t VGL_CALL vglVersion(void);
VGL_API const char* VGL_CALL vglStatusName(int32_t status);

/* Creates a CGL 4.1 core context on macOS.  On other platforms returns NULL
 * and sets status to VGL_UNSUPPORTED; use vglContextAdopt there. */
VGL_API VglContext* VGL_CALL vglContextCreate(int32_t api, int32_t debug_output);
/* Wraps the already-current GL context.  The shim does not own it. */
VGL_API VglContext* VGL_CALL vglContextAdopt(int32_t api);
VGL_API void VGL_CALL vglContextDestroy(VglContext* context);
VGL_API int32_t VGL_CALL vglContextMakeCurrent(VglContext* context);
VGL_API int32_t VGL_CALL vglContextCheck(VglContext* context);
VGL_API int32_t VGL_CALL vglContextInfo(VglContext* context, VglInfo* out_info);
VGL_API const char* VGL_CALL vglContextString(VglContext* context, int32_t which);
VGL_API const char* VGL_CALL vglContextLastError(VglContext* context);
VGL_API int32_t VGL_CALL vglContextLastStatus(VglContext* context);
VGL_API int32_t VGL_CALL vglContextWaitIdle(VglContext* context);

/* ------------------------------------------------------------------------- */
/* Buffers                                                                   */
/* ------------------------------------------------------------------------- */

VGL_API VglBuffer* VGL_CALL vglBufferCreate(VglContext* context, uint64_t size, uint32_t usage);
VGL_API void VGL_CALL vglBufferDestroy(VglBuffer* buffer);
VGL_API int32_t VGL_CALL vglBufferWrite(VglBuffer* buffer, uint64_t offset, const void* data, uint64_t size);
VGL_API int32_t VGL_CALL vglBufferRead(VglBuffer* buffer, uint64_t offset, void* data, uint64_t size);
VGL_API uint64_t VGL_CALL vglBufferSize(const VglBuffer* buffer);
VGL_API uint32_t VGL_CALL vglBufferHandle(const VglBuffer* buffer);

/* ------------------------------------------------------------------------- */
/* Textures, views and samplers                                              */
/* ------------------------------------------------------------------------- */

VGL_API VglTexture* VGL_CALL vglTextureCreate(VglContext* context, int32_t format,
    int32_t width, int32_t height, int32_t depth, int32_t mip_levels,
    int32_t array_layers, int32_t sample_count, uint32_t usage);
VGL_API void VGL_CALL vglTextureDestroy(VglTexture* texture);
VGL_API int32_t VGL_CALL vglTextureUpload(VglTexture* texture, int32_t mip_level,
    int32_t layer, int32_t x, int32_t y, int32_t z, int32_t width, int32_t height,
    int32_t depth, uint32_t row_pixels, uint32_t image_rows, const void* data, uint64_t size);
VGL_API int32_t VGL_CALL vglTextureRead(VglTexture* texture, int32_t mip_level,
    int32_t layer, int32_t x, int32_t y, int32_t z, int32_t width, int32_t height,
    int32_t depth, uint32_t row_pixels, uint32_t image_rows, void* data, uint64_t size);
VGL_API int32_t VGL_CALL vglTextureSize(const VglTexture* texture, int32_t* width,
    int32_t* height, int32_t* depth, int32_t* mip_levels, int32_t* array_layers);
VGL_API uint32_t VGL_CALL vglTextureHandle(const VglTexture* texture);

VGL_API VglTextureView* VGL_CALL vglTextureViewCreate(VglTexture* texture,
    int32_t base_mip, int32_t mip_count, int32_t base_layer, int32_t layer_count);
VGL_API void VGL_CALL vglTextureViewDestroy(VglTextureView* view);
VGL_API VglTexture* VGL_CALL vglTextureViewTexture(const VglTextureView* view);

VGL_API VglSampler* VGL_CALL vglSamplerCreate(VglContext* context,
    int32_t min_filter, int32_t mag_filter, int32_t mip_filter,
    int32_t address_u, int32_t address_v, int32_t address_w,
    int32_t compare, int32_t max_anisotropy, float lod_min, float lod_max);
VGL_API void VGL_CALL vglSamplerDestroy(VglSampler* sampler);

/* ------------------------------------------------------------------------- */
/* Shaders and pipelines                                                     */
/* ------------------------------------------------------------------------- */

VGL_API VglShader* VGL_CALL vglShaderCreate(VglContext* context,
    const char* vertex_source, const char* fragment_source, const char* compute_source);
VGL_API void VGL_CALL vglShaderDestroy(VglShader* shader);
VGL_API const char* VGL_CALL vglShaderLog(const VglShader* shader);
VGL_API uint32_t VGL_CALL vglShaderProgram(const VglShader* shader);

VGL_API VglPipeline* VGL_CALL vglPipelineCreate(VglContext* context,
    VglShader* shader, const VglPipelineDesc* desc);
VGL_API void VGL_CALL vglPipelineDestroy(VglPipeline* pipeline);
VGL_API int32_t VGL_CALL vglPipelineAttribute(VglPipeline* pipeline,
    int32_t location, int32_t buffer_slot, int32_t format,
    int32_t offset, int32_t stride, int32_t divisor);
VGL_API int32_t VGL_CALL vglPipelineSampler(VglPipeline* pipeline,
    int32_t unit, const char* uniform_name);
VGL_API int32_t VGL_CALL vglPipelineUniformBlock(VglPipeline* pipeline,
    int32_t binding, const char* block_name);
VGL_API int32_t VGL_CALL vglPipelineStorageBlock(VglPipeline* pipeline,
    int32_t binding, const char* block_name);

/* ------------------------------------------------------------------------- */
/* Render passes and surfaces                                                */
/* ------------------------------------------------------------------------- */

VGL_API VglRenderPass* VGL_CALL vglRenderPassCreate(VglContext* context,
    int32_t width, int32_t height);
VGL_API int32_t VGL_CALL vglRenderPassColor(VglRenderPass* pass, int32_t slot,
    VglTextureView* view);
VGL_API int32_t VGL_CALL vglRenderPassDepth(VglRenderPass* pass, VglTextureView* view);
VGL_API int32_t VGL_CALL vglRenderPassFinalize(VglRenderPass* pass);
VGL_API void VGL_CALL vglRenderPassDestroy(VglRenderPass* pass);
VGL_API int32_t VGL_CALL vglRenderPassSize(const VglRenderPass* pass,
    int32_t* width, int32_t* height);
VGL_API uint32_t VGL_CALL vglRenderPassFramebuffer(const VglRenderPass* pass);

/* Offscreen CGL surface.  Present is a flush; no window is created.  Pass
 * default_framebuffer=1 only for an adopted context with a real drawable. */
VGL_API VglSurface* VGL_CALL vglSurfaceCreate(VglContext* context,
    int32_t width, int32_t height, int32_t format, int32_t image_count,
    int32_t depth_format, int32_t default_framebuffer);
VGL_API int32_t VGL_CALL vglSurfaceResize(VglSurface* surface, int32_t width, int32_t height);
VGL_API int32_t VGL_CALL vglSurfaceBeginFrame(VglSurface* surface, uint64_t timeout_ns,
    uint32_t* out_image_index, VglRenderPass** out_pass);
VGL_API int32_t VGL_CALL vglSurfaceEndFrame(VglSurface* surface);
VGL_API VglTexture* VGL_CALL vglSurfaceColorTexture(VglSurface* surface, uint32_t image_index);
VGL_API VglRenderPass* VGL_CALL vglSurfaceRenderPass(VglSurface* surface, uint32_t image_index);
VGL_API int32_t VGL_CALL vglSurfaceSize(const VglSurface* surface,
    int32_t* width, int32_t* height);
VGL_API void VGL_CALL vglSurfaceDestroy(VglSurface* surface);

/* ------------------------------------------------------------------------- */
/* Command recording                                                         */
/* ------------------------------------------------------------------------- */

VGL_API VglCommandBuffer* VGL_CALL vglCommandBufferCreate(VglContext* context,
    uint32_t capacity);
VGL_API void VGL_CALL vglCommandBufferDestroy(VglCommandBuffer* commands);
VGL_API int32_t VGL_CALL vglCommandBufferReset(VglCommandBuffer* commands);
VGL_API int32_t VGL_CALL vglCommandBufferBegin(VglCommandBuffer* commands);
VGL_API int32_t VGL_CALL vglCommandBufferEnd(VglCommandBuffer* commands);
VGL_API uint32_t VGL_CALL vglCommandBufferCount(const VglCommandBuffer* commands);
VGL_API int32_t VGL_CALL vglCommandBufferSubmit(VglCommandBuffer* commands);

VGL_API int32_t VGL_CALL vglCmdBeginRenderPass(VglCommandBuffer* commands,
    VglRenderPass* pass, uint32_t clear_mask, float red, float green, float blue,
    float alpha, float depth, uint32_t stencil);
VGL_API int32_t VGL_CALL vglCmdEndRenderPass(VglCommandBuffer* commands);
VGL_API int32_t VGL_CALL vglCmdBindPipeline(VglCommandBuffer* commands, VglPipeline* pipeline);
VGL_API int32_t VGL_CALL vglCmdSetViewport(VglCommandBuffer* commands,
    int32_t x, int32_t y, int32_t width, int32_t height);
VGL_API int32_t VGL_CALL vglCmdSetScissor(VglCommandBuffer* commands,
    int32_t x, int32_t y, int32_t width, int32_t height);
VGL_API int32_t VGL_CALL vglCmdBindVertexBuffer(VglCommandBuffer* commands,
    int32_t slot, VglBuffer* buffer, uint64_t offset);
VGL_API int32_t VGL_CALL vglCmdBindIndexBuffer(VglCommandBuffer* commands,
    VglBuffer* buffer, uint64_t offset, int32_t index_type);
VGL_API int32_t VGL_CALL vglCmdSetUniform(VglCommandBuffer* commands,
    int32_t binding, VglBuffer* buffer, uint64_t offset, uint64_t size);
VGL_API int32_t VGL_CALL vglCmdSetStorage(VglCommandBuffer* commands,
    int32_t binding, VglBuffer* buffer, uint64_t offset, uint64_t size, int32_t access);
VGL_API int32_t VGL_CALL vglCmdSetTexture(VglCommandBuffer* commands,
    int32_t unit, VglTextureView* view, VglSampler* sampler);
VGL_API int32_t VGL_CALL vglCmdSetStorageTexture(VglCommandBuffer* commands,
    int32_t unit, VglTextureView* view, int32_t access);
VGL_API int32_t VGL_CALL vglCmdDraw(VglCommandBuffer* commands, uint32_t vertex_count,
    uint32_t instance_count, uint32_t first_vertex, uint32_t first_instance);
VGL_API int32_t VGL_CALL vglCmdDrawIndexed(VglCommandBuffer* commands,
    uint32_t index_count, uint32_t instance_count, uint32_t first_index,
    int32_t base_vertex, uint32_t first_instance);
VGL_API int32_t VGL_CALL vglCmdDrawIndirect(VglCommandBuffer* commands,
    VglBuffer* arguments, uint64_t offset, uint32_t draw_count, uint32_t stride);
VGL_API int32_t VGL_CALL vglCmdDrawIndexedIndirect(VglCommandBuffer* commands,
    VglBuffer* arguments, uint64_t offset, uint32_t draw_count, uint32_t stride);
VGL_API int32_t VGL_CALL vglCmdDispatch(VglCommandBuffer* commands,
    uint32_t x, uint32_t y, uint32_t z);
VGL_API int32_t VGL_CALL vglCmdDispatchIndirect(VglCommandBuffer* commands,
    VglBuffer* arguments, uint64_t offset);
VGL_API int32_t VGL_CALL vglCmdCopyBuffer(VglCommandBuffer* commands,
    VglBuffer* source, uint64_t source_offset, VglBuffer* destination,
    uint64_t destination_offset, uint64_t size);
VGL_API int32_t VGL_CALL vglCmdCopyBufferToTexture(VglCommandBuffer* commands,
    VglBuffer* source, uint64_t source_offset, uint32_t row_pixels, uint32_t image_rows,
    VglTexture* destination, int32_t mip_level, int32_t layer,
    int32_t x, int32_t y, int32_t z, int32_t width, int32_t height, int32_t depth);
VGL_API int32_t VGL_CALL vglCmdCopyTextureToBuffer(VglCommandBuffer* commands,
    VglTexture* source, int32_t mip_level, int32_t layer,
    int32_t x, int32_t y, int32_t z, int32_t width, int32_t height, int32_t depth,
    VglBuffer* destination, uint64_t destination_offset, uint32_t row_pixels,
    uint32_t image_rows);
VGL_API int32_t VGL_CALL vglCmdCopyTexture(VglCommandBuffer* commands,
    VglTexture* source, int32_t source_mip, int32_t source_layer,
    int32_t source_x, int32_t source_y, int32_t source_z, int32_t width,
    int32_t height, int32_t depth, VglTexture* destination, int32_t destination_mip,
    int32_t destination_layer, int32_t destination_x, int32_t destination_y,
    int32_t destination_z);
VGL_API int32_t VGL_CALL vglCmdBlitTexture(VglCommandBuffer* commands,
    VglTexture* source, int32_t source_mip, int32_t source_layer,
    int32_t source_x, int32_t source_y, int32_t source_width, int32_t source_height,
    VglTexture* destination, int32_t destination_mip, int32_t destination_layer,
    int32_t destination_x, int32_t destination_y, int32_t destination_width,
    int32_t destination_height, int32_t filter);
VGL_API int32_t VGL_CALL vglCmdBarrier(VglCommandBuffer* commands, uint32_t bits);
VGL_API int32_t VGL_CALL vglCmdDebugLabel(VglCommandBuffer* commands, const char* label);
VGL_API int32_t VGL_CALL vglCmdWriteTimestamp(VglCommandBuffer* commands,
    VglQuerySet* queries, uint32_t index);
VGL_API int32_t VGL_CALL vglCmdBeginQuery(VglCommandBuffer* commands,
    VglQuerySet* queries, uint32_t index);
VGL_API int32_t VGL_CALL vglCmdEndQuery(VglCommandBuffer* commands,
    VglQuerySet* queries, uint32_t index);

/* ------------------------------------------------------------------------- */
/* Fences and queries                                                        */
/* ------------------------------------------------------------------------- */

VGL_API VglFence* VGL_CALL vglFenceCreate(VglContext* context);
VGL_API int32_t VGL_CALL vglFenceSignal(VglFence* fence);
VGL_API int32_t VGL_CALL vglFenceWait(VglFence* fence, uint64_t timeout_ns);
VGL_API int32_t VGL_CALL vglFencePoll(VglFence* fence, int32_t* out_ready);
VGL_API void VGL_CALL vglFenceDestroy(VglFence* fence);

VGL_API VglQuerySet* VGL_CALL vglQuerySetCreate(VglContext* context,
    int32_t kind, uint32_t count);
VGL_API void VGL_CALL vglQuerySetDestroy(VglQuerySet* queries);
VGL_API int32_t VGL_CALL vglQueryRead(VglQuerySet* queries, uint32_t index, uint64_t* out_value);
VGL_API int32_t VGL_CALL vglQueryWait(VglQuerySet* queries, uint32_t index,
    uint64_t timeout_ns, uint64_t* out_value);

/* ------------------------------------------------------------------------- */
/* Validation diagnostics                                                    */
/* ------------------------------------------------------------------------- */

VGL_API int32_t VGL_CALL vglDebugMessageCount(VglContext* context);
VGL_API int32_t VGL_CALL vglDebugMessage(VglContext* context, int32_t index,
    char* buffer, uint32_t capacity);

#ifdef __cplusplus
}
#endif

#endif
