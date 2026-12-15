// Objective-C implementation of the bounded Metal shim declared in metal.h.
//
// Build with -fno-objc-arc: every Metal object stored in a handle is retained
// explicitly and released by the matching destroy function. The shim never
// hands an Objective-C type or a Metal type across the C ABI.

#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <CoreVideo/CoreVideo.h>
#import <QuartzCore/CAMetalLayer.h>
#include <TargetConditionals.h>
#include <dispatch/dispatch.h>

#include "metal.h"

#include <float.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VG_METAL_MAGIC 0x56474D54u /* "VGMT" */
#define VG_METAL_KIND_DEVICE 0u
#define VG_METAL_KIND_QUEUE 1u
#define VG_METAL_KIND_BUFFER 2u
#define VG_METAL_KIND_TEXTURE 3u
#define VG_METAL_KIND_SAMPLER 4u
#define VG_METAL_KIND_LIBRARY 5u
#define VG_METAL_KIND_PIPELINE 6u
#define VG_METAL_KIND_RENDER_PASS 7u
#define VG_METAL_KIND_COMMAND_BUFFER 8u
#define VG_METAL_KIND_FENCE 9u
#define VG_METAL_KIND_HEAP 10u
#define VG_METAL_KIND_SURFACE 11u
#define VG_METAL_KIND_DRAWABLE 12u
#define VG_METAL_KIND_COMPUTE_PIPELINE 13u

typedef struct vg_metal_device vg_metal_device_impl;
typedef struct vg_metal_object vg_metal_object;

struct vg_metal_object {
    uint32_t magic;
    uint32_t kind;
    uint32_t alive;
    uint32_t borrowed;
    vg_metal_device_impl *device;
    vg_metal_object *previous;
    vg_metal_object *next;
};

struct vg_metal_device {
    vg_metal_object base;
    id<MTLDevice> device;
    CVMetalTextureCacheRef video_cache;
    char name[VG_METAL_MAX_LABEL_BYTES];
    uint32_t name_length;
    uint32_t object_count;
    vg_metal_object *children;
    NSUInteger max_buffer_length;
    NSUInteger max_threads_per_threadgroup;
    BOOL unified_memory;
    uint64_t registry_id;
};

typedef struct vg_metal_queue {
    vg_metal_object base;
    id<MTLCommandQueue> queue;
    id<MTLCommandBuffer> last_command_buffer;
    uint32_t active_command_buffers;
} vg_metal_queue_impl;

typedef struct vg_metal_buffer {
    vg_metal_object base;
    id<MTLBuffer> buffer;
    id<MTLHeap> heap_reference;
    uint64_t size;
    uint32_t storage_mode;
} vg_metal_buffer_impl;

// Retaining just the MTLTexture does not prevent a decoder from recycling
// its backing surface. Keep both CoreVideo references for every command
// that references the imported texture, even after its public handle closes.
@interface TeyraMetalVideoLease : NSObject {
@public
    CVPixelBufferRef image;
    CVMetalTextureRef view;
}
@end

@implementation TeyraMetalVideoLease
- (void)dealloc {
    if (view != NULL) CFRelease(view);
    if (image != NULL) CVPixelBufferRelease(image);
    [super dealloc];
}
@end

typedef struct vg_metal_texture {
    vg_metal_object base;
    id<MTLTexture> texture;
    TeyraMetalVideoLease *video;
    id<MTLHeap> heap_reference;
    uint32_t width;
    uint32_t height;
    uint32_t depth;
    uint32_t mip_levels;
    uint32_t array_layers;
    uint32_t sample_count;
    uint32_t format;
    uint32_t usage;
    uint32_t storage_mode;
    uint32_t valid;
} vg_metal_texture_impl;

typedef struct vg_metal_sampler {
    vg_metal_object base;
    id<MTLSamplerState> sampler;
} vg_metal_sampler_impl;

typedef struct vg_metal_library {
    vg_metal_object base;
    id<MTLLibrary> library;
} vg_metal_library_impl;

typedef struct vg_metal_pipeline {
    vg_metal_object base;
    id<MTLRenderPipelineState> pipeline;
    id<MTLDepthStencilState> depth_stencil;
    uint32_t color_count;
    uint32_t color_formats[VG_METAL_MAX_COLOR_ATTACHMENTS];
    uint32_t depth_format;
    uint32_t sample_count;
    uint32_t has_depth_bias;
    float depth_bias_constant;
    float depth_bias_slope;
    float depth_bias_clamp;
} vg_metal_pipeline_impl;

typedef struct vg_metal_compute_pipeline {
    vg_metal_object base;
    id<MTLComputePipelineState> pipeline;
    uint32_t thread_execution_width;
    uint32_t max_total_threads;
} vg_metal_compute_pipeline_impl;

typedef struct vg_metal_color_attachment {
    vg_metal_texture_impl *texture;
    uint32_t set;
    uint32_t load_action;
    uint32_t store_action;
    float clear_color[4];
} vg_metal_color_attachment;

typedef struct vg_metal_render_pass {
    vg_metal_object base;
    vg_metal_color_attachment colors[VG_METAL_MAX_COLOR_ATTACHMENTS];
    uint32_t color_count;
    vg_metal_texture_impl *depth;
    uint32_t depth_set;
    uint32_t depth_load_action;
    uint32_t depth_store_action;
    float depth_clear;
    vg_metal_texture_impl *stencil;
    uint32_t stencil_set;
    uint32_t stencil_load_action;
    uint32_t stencil_store_action;
    uint32_t stencil_clear;
} vg_metal_render_pass_impl;

typedef struct vg_metal_command_buffer {
    vg_metal_object base;
    id<MTLCommandBuffer> command_buffer;
    id<MTLRenderCommandEncoder> encoder;
    id<MTLComputeCommandEncoder> compute_encoder;
    vg_metal_compute_pipeline_impl *compute_pipeline;
    uint32_t in_compute;
    vg_metal_queue_impl *queue;
    vg_metal_render_pass_impl *render_pass;
    vg_metal_pipeline_impl *pipeline;
    uint32_t in_pass;
    uint32_t pass_color_count;
    uint32_t pass_color_formats[VG_METAL_MAX_COLOR_ATTACHMENTS];
    uint32_t pass_sample_count;
    uint32_t pass_depth_format;
    uint32_t committed;
    uint32_t waited;
    uint32_t debug_depth;
    id retained[VG_METAL_MAX_RETAINED_RESOURCES];
    uint32_t retained_count;
    uint32_t retain_overflow;
    char error_text[VG_METAL_MAX_ERROR_BYTES];
} vg_metal_command_buffer_impl;

typedef struct vg_metal_fence {
    vg_metal_object base;
    id<MTLFence> fence;
} vg_metal_fence_impl;

typedef struct vg_metal_heap {
    vg_metal_object base;
    id<MTLHeap> heap;
    uint64_t size;
    uint32_t storage_mode;
} vg_metal_heap_impl;

typedef struct vg_metal_surface {
    vg_metal_object base;
    CAMetalLayer *layer;
    uint32_t width;
    uint32_t height;
    uint32_t format;
} vg_metal_surface_impl;

typedef struct vg_metal_drawable {
    vg_metal_object base;
    id<CAMetalDrawable> drawable;
    vg_metal_texture_impl *texture;
    uint32_t presented;
} vg_metal_drawable_impl;

static _Thread_local char vg_error_buffer[VG_METAL_MAX_ERROR_BYTES];
static _Thread_local uint32_t vg_error_length;

static void vg_clear_error(void) {
    vg_error_buffer[0] = '\0';
    vg_error_length = 0;
}

static vg_metal_status vg_fail(vg_metal_status status, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    int written = vsnprintf(vg_error_buffer, sizeof(vg_error_buffer), format, arguments);
    va_end(arguments);
    if (written < 0) {
        vg_error_buffer[0] = '\0';
        vg_error_length = 0;
    } else if ((size_t)written >= sizeof(vg_error_buffer)) {
        vg_error_length = (uint32_t)(sizeof(vg_error_buffer) - 1);
    } else {
        vg_error_length = (uint32_t)written;
    }
    return status;
}

static vg_metal_status vg_succeed(void) {
    vg_clear_error();
    return VG_METAL_OK;
}

static BOOL vg_os_supported(void) {
#if TARGET_OS_OSX
    if (@available(macOS 13.0, *)) {
        return YES;
    }
    return NO;
#elif TARGET_OS_IOS
    if (@available(iOS 16.0, *)) {
        return YES;
    }
    return NO;
#else
    return NO;
#endif
}

static BOOL vg_object_alive(const vg_metal_object *object, uint32_t kind) {
    return object != NULL && object->magic == VG_METAL_MAGIC &&
           object->alive != 0 && object->kind == kind;
}

#define VG_ALIVE(pointer, kind) \
    ((pointer) != NULL && vg_object_alive(&(pointer)->base, (kind)))

static BOOL vg_device_alive(const vg_metal_device_impl *device) {
    return device != NULL && device->base.magic == VG_METAL_MAGIC &&
           device->base.alive != 0 && device->base.kind == VG_METAL_KIND_DEVICE;
}

static void vg_copy_utf8(const char *text, uint32_t length, char *target, size_t capacity) {
    if (capacity == 0) {
        return;
    }
    if (text == NULL || length == 0) {
        target[0] = '\0';
        return;
    }
    size_t copied = length;
    if (copied >= capacity) {
        copied = capacity - 1;
        /* Never split a UTF-8 sequence in a truncated diagnostic. */
        while (copied > 0 && ((unsigned char)text[copied] & 0xC0u) == 0x80u) {
            copied -= 1;
        }
    }
    memcpy(target, text, copied);
    target[copied] = '\0';
}

static BOOL vg_copy_label(const char *label, uint32_t length, char *target,
                          size_t capacity, const char *field) {
    if (length == 0) {
        target[0] = '\0';
        return YES;
    }
    if (label == NULL) {
        vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "%s pointer is null", field);
        return NO;
    }
    if (length >= capacity) {
        vg_fail(VG_METAL_ERROR_LIMIT_EXCEEDED, "%s exceeds %u bytes",
                field, (unsigned)(capacity - 1));
        return NO;
    }
    memcpy(target, label, length);
    target[length] = '\0';
    return YES;
}

static BOOL vg_copy_name(const char *name, uint32_t length, char *target,
                         size_t capacity, const char *field) {
    if (name == NULL) {
        vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "%s pointer is null", field);
        return NO;
    }
    if (length == 0) {
        vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "%s is empty", field);
        return NO;
    }
    if (length >= capacity) {
        vg_fail(VG_METAL_ERROR_LIMIT_EXCEEDED, "%s exceeds %u bytes",
                field, (unsigned)(capacity - 1));
        return NO;
    }
    memcpy(target, name, length);
    target[length] = '\0';
    return YES;
}

static void vg_set_object_label(id object, const char *label, uint32_t length) {
    if (object == nil || length == 0 ||
        ![object respondsToSelector:@selector(setLabel:)]) {
        return;
    }
    NSString *string = [[NSString alloc] initWithBytes:label length:length
                                              encoding:NSUTF8StringEncoding];
    if (string != nil) {
        [object setLabel:string];
        [string release];
    }
}

static void vg_device_link(vg_metal_device_impl *device, vg_metal_object *object) {
    object->device = device;
    object->previous = NULL;
    object->next = device->children;
    if (device->children != NULL) {
        device->children->previous = object;
    }
    device->children = object;
    device->object_count += 1;
}

static void vg_device_unlink(vg_metal_object *object) {
    vg_metal_device_impl *device = object->device;
    if (device == NULL) {
        return;
    }
    if (object->previous != NULL) {
        object->previous->next = object->next;
    } else {
        device->children = object->next;
    }
    if (object->next != NULL) {
        object->next->previous = object->previous;
    }
    object->previous = NULL;
    object->next = NULL;
    object->device = NULL;
    if (device->object_count > 0) {
        device->object_count -= 1;
    }
}

static void vg_object_prepare(vg_metal_object *object, uint32_t kind,
                              vg_metal_device_impl *device) {
    object->magic = VG_METAL_MAGIC;
    object->kind = kind;
    object->alive = 1;
    object->borrowed = 0;
    object->device = NULL;
    object->previous = NULL;
    object->next = NULL;
    if (device != NULL) {
        vg_device_link(device, object);
    }
}

static uint32_t vg_pixel_format_bytes(uint32_t format) {
    switch (format) {
        case VG_METAL_FORMAT_R8_UNORM:
            return 1;
        case VG_METAL_FORMAT_RGBA8_UNORM:
        case VG_METAL_FORMAT_RGBA8_UNORM_SRGB:
        case VG_METAL_FORMAT_BGRA8_UNORM:
        case VG_METAL_FORMAT_BGRA8_UNORM_SRGB:
        case VG_METAL_FORMAT_RGB10A2_UNORM:
        case VG_METAL_FORMAT_R32_FLOAT:
        case VG_METAL_FORMAT_R32_UINT:
        case VG_METAL_FORMAT_D32_FLOAT:
        case VG_METAL_FORMAT_D24_UNORM_S8_UINT:
            return 4;
        case VG_METAL_FORMAT_RGBA16_FLOAT:
            return 8;
        default:
            return 0;
    }
}

static BOOL vg_is_depth_format(uint32_t format) {
    return format == VG_METAL_FORMAT_D32_FLOAT ||
           format == VG_METAL_FORMAT_D24_UNORM_S8_UINT;
}

static BOOL vg_is_stencil_format(uint32_t format) {
    return format == VG_METAL_FORMAT_D24_UNORM_S8_UINT;
}

static MTLPixelFormat vg_pixel_format(uint32_t format) {
    switch (format) {
        case VG_METAL_FORMAT_R8_UNORM:
            return MTLPixelFormatR8Unorm;
        case VG_METAL_FORMAT_RGBA8_UNORM:
            return MTLPixelFormatRGBA8Unorm;
        case VG_METAL_FORMAT_RGBA8_UNORM_SRGB:
            return MTLPixelFormatRGBA8Unorm_sRGB;
        case VG_METAL_FORMAT_BGRA8_UNORM:
            return MTLPixelFormatBGRA8Unorm;
        case VG_METAL_FORMAT_BGRA8_UNORM_SRGB:
            return MTLPixelFormatBGRA8Unorm_sRGB;
        case VG_METAL_FORMAT_RGBA16_FLOAT:
            return MTLPixelFormatRGBA16Float;
        case VG_METAL_FORMAT_RGB10A2_UNORM:
            return MTLPixelFormatRGB10A2Unorm;
        case VG_METAL_FORMAT_R32_FLOAT:
            return MTLPixelFormatR32Float;
        case VG_METAL_FORMAT_R32_UINT:
            return MTLPixelFormatR32Uint;
        case VG_METAL_FORMAT_D32_FLOAT:
            return MTLPixelFormatDepth32Float;
        case VG_METAL_FORMAT_D24_UNORM_S8_UINT:
            return MTLPixelFormatDepth24Unorm_Stencil8;
        default:
            return MTLPixelFormatInvalid;
    }
}

static MTLStorageMode vg_storage_mode(uint32_t mode) {
    switch (mode) {
        case VG_METAL_STORAGE_SHARED:
            return MTLStorageModeShared;
        case VG_METAL_STORAGE_MANAGED:
            return MTLStorageModeManaged;
        case VG_METAL_STORAGE_PRIVATE:
            return MTLStorageModePrivate;
        default:
            return (MTLStorageMode)0;
    }
}

static BOOL vg_valid_storage_mode(uint32_t mode) {
    return mode == VG_METAL_STORAGE_SHARED ||
           mode == VG_METAL_STORAGE_MANAGED ||
           mode == VG_METAL_STORAGE_PRIVATE;
}

static MTLResourceOptions vg_resource_options(uint32_t storage_mode) {
    switch (storage_mode) {
        case VG_METAL_STORAGE_SHARED:
            return MTLResourceStorageModeShared;
        case VG_METAL_STORAGE_MANAGED:
            return MTLResourceStorageModeManaged;
        case VG_METAL_STORAGE_PRIVATE:
        default:
            return MTLResourceStorageModePrivate;
    }
}

static MTLTextureUsage vg_texture_usage(uint32_t usage) {
    MTLTextureUsage result = MTLTextureUsageUnknown;
    if ((usage & VG_METAL_TEXTURE_USAGE_SAMPLED) != 0) {
        result |= MTLTextureUsageShaderRead;
    }
    if ((usage & VG_METAL_TEXTURE_USAGE_STORAGE) != 0) {
        result |= MTLTextureUsageShaderWrite;
    }
    if ((usage & (VG_METAL_TEXTURE_USAGE_RENDER_TARGET |
                  VG_METAL_TEXTURE_USAGE_DEPTH_STENCIL)) != 0) {
        result |= MTLTextureUsageRenderTarget;
    }
    if ((usage & VG_METAL_TEXTURE_USAGE_PIXEL_FORMAT_VIEW) != 0) {
        result |= MTLTextureUsagePixelFormatView;
    }
    return result;
}

static BOOL vg_valid_texture_usage(uint32_t usage) {
    const uint32_t known = VG_METAL_TEXTURE_USAGE_SAMPLED |
                           VG_METAL_TEXTURE_USAGE_STORAGE |
                           VG_METAL_TEXTURE_USAGE_RENDER_TARGET |
                           VG_METAL_TEXTURE_USAGE_DEPTH_STENCIL |
                           VG_METAL_TEXTURE_USAGE_COPY_SOURCE |
                           VG_METAL_TEXTURE_USAGE_COPY_DESTINATION |
                           VG_METAL_TEXTURE_USAGE_PIXEL_FORMAT_VIEW;
    return usage != 0 && (usage & ~known) == 0;
}

static BOOL vg_valid_sample_count(uint32_t sample_count) {
    return sample_count == 1 || sample_count == 2 ||
           sample_count == 4 || sample_count == 8;
}

static BOOL vg_valid_load_action(uint32_t action) {
    return action == VG_METAL_LOAD_ACTION_LOAD ||
           action == VG_METAL_LOAD_ACTION_CLEAR ||
           action == VG_METAL_LOAD_ACTION_DONT_CARE;
}

static BOOL vg_valid_store_action(uint32_t action) {
    return action == VG_METAL_STORE_ACTION_STORE ||
           action == VG_METAL_STORE_ACTION_DONT_CARE;
}

static MTLVertexFormat vg_vertex_format(uint32_t format) {
    switch (format) {
        case VG_METAL_VERTEX_FORMAT_FLOAT2:
            return MTLVertexFormatFloat2;
        case VG_METAL_VERTEX_FORMAT_FLOAT3:
            return MTLVertexFormatFloat3;
        case VG_METAL_VERTEX_FORMAT_FLOAT4:
            return MTLVertexFormatFloat4;
        case VG_METAL_VERTEX_FORMAT_UCHAR4:
            return MTLVertexFormatUChar4;
        case VG_METAL_VERTEX_FORMAT_UCHAR4_NORMALIZED:
            return MTLVertexFormatUChar4Normalized;
        case VG_METAL_VERTEX_FORMAT_UBYTE4:
            return MTLVertexFormatUChar4;
        case VG_METAL_VERTEX_FORMAT_UBYTE4_NORMALIZED:
            return MTLVertexFormatUChar4Normalized;
        case VG_METAL_VERTEX_FORMAT_HALF2:
            return MTLVertexFormatHalf2;
        case VG_METAL_VERTEX_FORMAT_HALF4:
            return MTLVertexFormatHalf4;
        default:
            return MTLVertexFormatInvalid;
    }
}

static BOOL vg_valid_vertex_format(uint32_t format) {
    return format >= VG_METAL_VERTEX_FORMAT_FLOAT2 &&
           format <= VG_METAL_VERTEX_FORMAT_HALF4;
}

static MTLBlendFactor vg_blend_factor(uint32_t factor) {
    switch (factor) {
        case VG_METAL_BLEND_ZERO:
            return MTLBlendFactorZero;
        case VG_METAL_BLEND_ONE:
            return MTLBlendFactorOne;
        case VG_METAL_BLEND_SOURCE_COLOR:
            return MTLBlendFactorSourceColor;
        case VG_METAL_BLEND_ONE_MINUS_SOURCE_COLOR:
            return MTLBlendFactorOneMinusSourceColor;
        case VG_METAL_BLEND_SOURCE_ALPHA:
            return MTLBlendFactorSourceAlpha;
        case VG_METAL_BLEND_ONE_MINUS_SOURCE_ALPHA:
            return MTLBlendFactorOneMinusSourceAlpha;
        case VG_METAL_BLEND_DESTINATION_COLOR:
            return MTLBlendFactorDestinationColor;
        case VG_METAL_BLEND_ONE_MINUS_DESTINATION_COLOR:
            return MTLBlendFactorOneMinusDestinationColor;
        case VG_METAL_BLEND_DESTINATION_ALPHA:
            return MTLBlendFactorDestinationAlpha;
        case VG_METAL_BLEND_ONE_MINUS_DESTINATION_ALPHA:
            return MTLBlendFactorOneMinusDestinationAlpha;
        default:
            return (MTLBlendFactor)0;
    }
}

static BOOL vg_valid_blend_factor(uint32_t factor) {
    return factor <= VG_METAL_BLEND_ONE_MINUS_DESTINATION_ALPHA;
}

static MTLBlendOperation vg_blend_operation(uint32_t operation) {
    switch (operation) {
        case VG_METAL_BLEND_OP_ADD:
            return MTLBlendOperationAdd;
        case VG_METAL_BLEND_OP_SUBTRACT:
            return MTLBlendOperationSubtract;
        case VG_METAL_BLEND_OP_REVERSE_SUBTRACT:
            return MTLBlendOperationReverseSubtract;
        case VG_METAL_BLEND_OP_MIN:
            return MTLBlendOperationMin;
        case VG_METAL_BLEND_OP_MAX:
            return MTLBlendOperationMax;
        default:
            return (MTLBlendOperation)0;
    }
}

static BOOL vg_valid_blend_operation(uint32_t operation) {
    return operation <= VG_METAL_BLEND_OP_MAX;
}

static MTLCompareFunction vg_compare_function(uint32_t compare) {
    switch (compare) {
        case VG_METAL_DEPTH_COMPARE_NEVER:
            return MTLCompareFunctionNever;
        case VG_METAL_DEPTH_COMPARE_LESS:
            return MTLCompareFunctionLess;
        case VG_METAL_DEPTH_COMPARE_LESS_EQUAL:
            return MTLCompareFunctionLessEqual;
        case VG_METAL_DEPTH_COMPARE_GREATER:
            return MTLCompareFunctionGreater;
        case VG_METAL_DEPTH_COMPARE_GREATER_EQUAL:
            return MTLCompareFunctionGreaterEqual;
        case VG_METAL_DEPTH_COMPARE_EQUAL:
            return MTLCompareFunctionEqual;
        case VG_METAL_DEPTH_COMPARE_NOT_EQUAL:
            return MTLCompareFunctionNotEqual;
        case VG_METAL_DEPTH_COMPARE_ALWAYS:
            return MTLCompareFunctionAlways;
        default:
            return (MTLCompareFunction)0;
    }
}

static BOOL vg_valid_compare(uint32_t compare) {
    return compare <= VG_METAL_DEPTH_COMPARE_ALWAYS;
}

static MTLColorWriteMask vg_color_write_mask(uint32_t mask) {
    MTLColorWriteMask result = MTLColorWriteMaskNone;
    if ((mask & VG_METAL_COLOR_WRITE_RED) != 0) {
        result |= MTLColorWriteMaskRed;
    }
    if ((mask & VG_METAL_COLOR_WRITE_GREEN) != 0) {
        result |= MTLColorWriteMaskGreen;
    }
    if ((mask & VG_METAL_COLOR_WRITE_BLUE) != 0) {
        result |= MTLColorWriteMaskBlue;
    }
    if ((mask & VG_METAL_COLOR_WRITE_ALPHA) != 0) {
        result |= MTLColorWriteMaskAlpha;
    }
    return result;
}

static MTLSamplerMinMagFilter vg_sampler_filter(uint32_t filter) {
    return filter == VG_METAL_SAMPLER_FILTER_LINEAR
               ? MTLSamplerMinMagFilterLinear
               : MTLSamplerMinMagFilterNearest;
}

static MTLSamplerAddressMode vg_sampler_address(uint32_t address) {
    switch (address) {
        case VG_METAL_SAMPLER_ADDRESS_CLAMP_TO_EDGE:
            return MTLSamplerAddressModeClampToEdge;
        case VG_METAL_SAMPLER_ADDRESS_REPEAT:
            return MTLSamplerAddressModeRepeat;
        case VG_METAL_SAMPLER_ADDRESS_MIRRORED_REPEAT:
            return MTLSamplerAddressModeMirrorRepeat;
        case VG_METAL_SAMPLER_ADDRESS_CLAMP_TO_ZERO:
            return MTLSamplerAddressModeClampToZero;
        default:
            return (MTLSamplerAddressMode)0;
    }
}

static MTLCompareFunction vg_sampler_compare(uint32_t compare) {
    switch (compare) {
        case VG_METAL_SAMPLER_COMPARE_LESS:
            return MTLCompareFunctionLess;
        case VG_METAL_SAMPLER_COMPARE_LESS_EQUAL:
            return MTLCompareFunctionLessEqual;
        case VG_METAL_SAMPLER_COMPARE_GREATER:
            return MTLCompareFunctionGreater;
        case VG_METAL_SAMPLER_COMPARE_GREATER_EQUAL:
            return MTLCompareFunctionGreaterEqual;
        case VG_METAL_SAMPLER_COMPARE_EQUAL:
            return MTLCompareFunctionEqual;
        case VG_METAL_SAMPLER_COMPARE_NOT_EQUAL:
            return MTLCompareFunctionNotEqual;
        case VG_METAL_SAMPLER_COMPARE_ALWAYS:
            return MTLCompareFunctionAlways;
        default:
            return MTLCompareFunctionNever;
    }
}

static void vg_copy_ns_error(NSError *error, char *target, size_t capacity) {
    target[0] = '\0';
    if (error == nil) {
        return;
    }
    NSString *description = [error localizedDescription];
    if (description == nil) {
        description = [error description];
    }
    const char *utf8 = [description UTF8String];
    if (utf8 == NULL) {
        return;
    }
    size_t length = strlen(utf8);
    if (length >= capacity) {
        length = capacity - 1;
    }
    memcpy(target, utf8, length);
    target[length] = '\0';
}

static BOOL vg_size_multiply(uint64_t a, uint64_t b, uint64_t *result) {
    if (a != 0 && b > UINT64_MAX / a) {
        return NO;
    }
    *result = a * b;
    return YES;
}

static BOOL vg_size_add(uint64_t a, uint64_t b, uint64_t *result) {
    if (b > UINT64_MAX - a) {
        return NO;
    }
    *result = a + b;
    return YES;
}

static uint32_t vg_mip_dimension(uint32_t dimension, uint32_t level) {
    if (level >= 32) {
        return 1;
    }
    uint32_t shifted = dimension >> level;
    return shifted == 0 ? 1 : shifted;
}

static void vg_retain_resource(vg_metal_command_buffer_impl *command,
                               id resource) {
    if (resource == nil) {
        return;
    }
    if (command->retained_count >= VG_METAL_MAX_RETAINED_RESOURCES) {
        command->retain_overflow = 1;
        return;
    }
    [resource retain];
    command->retained[command->retained_count] = resource;
    command->retained_count += 1;
}

static void vg_retain_texture(vg_metal_command_buffer_impl *command,
                              vg_metal_texture_impl *texture) {
    if (texture->video != nil) {
        // CVMetalTexture owns the MTLTexture returned by GetTexture.
        vg_retain_resource(command, texture->video);
    } else {
        vg_retain_resource(command, texture->texture);
    }
}

static BOOL vg_validate_texture(const vg_metal_texture_impl *texture,
                                const char *field) {
    if (!vg_object_alive((const vg_metal_object *)texture, VG_METAL_KIND_TEXTURE) ||
        texture->valid == 0 || texture->texture == nil) {
        vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "%s is null, closed or stale", field);
        return NO;
    }
    return YES;
}

static BOOL vg_validate_buffer(const vg_metal_buffer_impl *buffer,
                               const char *field) {
    if (!vg_object_alive((const vg_metal_object *)buffer, VG_METAL_KIND_BUFFER) ||
        buffer->buffer == nil) {
        vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "%s is null or closed", field);
        return NO;
    }
    return YES;
}

static BOOL vg_validate_queue(const vg_metal_queue_impl *queue, const char *field) {
    if (!vg_object_alive((const vg_metal_object *)queue, VG_METAL_KIND_QUEUE) ||
        queue->queue == nil) {
        vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "%s is null or closed", field);
        return NO;
    }
    return YES;
}

static BOOL vg_validate_pipeline(const vg_metal_pipeline_impl *pipeline,
                                 const char *field) {
    if (!vg_object_alive((const vg_metal_object *)pipeline, VG_METAL_KIND_PIPELINE) ||
        pipeline->pipeline == nil) {
        vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "%s is null or closed", field);
        return NO;
    }
    return YES;
}

/* ------------------------------------------------------------------------- */
/* Device                                                                    */
/* ------------------------------------------------------------------------- */

uint32_t vg_metal_abi_version(void) {
    return VG_METAL_ABI_VERSION;
}

vg_metal_status vg_metal_availability(void) {
    vg_clear_error();
    if (!vg_os_supported()) {
        return vg_fail(VG_METAL_ERROR_UNAVAILABLE,
                       "Metal requires macOS 13.0 or newer");
    }
    @autoreleasepool {
        if (MTLCreateSystemDefaultDevice() == nil) {
            return vg_fail(VG_METAL_ERROR_UNAVAILABLE,
                           "no Metal system default device is available");
        }
    }
    return VG_METAL_OK;
}

const char *vg_metal_status_name(vg_metal_status status) {
    switch (status) {
        case VG_METAL_OK:
            return "Ok";
        case VG_METAL_ERROR_INVALID_ARGUMENT:
            return "InvalidArgument";
        case VG_METAL_ERROR_INVALID_STATE:
            return "InvalidState";
        case VG_METAL_ERROR_UNSUPPORTED:
            return "Unsupported";
        case VG_METAL_ERROR_LIMIT_EXCEEDED:
            return "LimitExceeded";
        case VG_METAL_ERROR_OUT_OF_MEMORY:
            return "OutOfMemory";
        case VG_METAL_ERROR_DEVICE_LOST:
            return "DeviceLost";
        case VG_METAL_ERROR_SHADER_INVALID:
            return "ShaderInvalid";
        case VG_METAL_ERROR_PIPELINE_INVALID:
            return "PipelineInvalid";
        case VG_METAL_ERROR_TIMEOUT:
            return "Timeout";
        case VG_METAL_ERROR_INTERNAL:
            return "Internal";
        case VG_METAL_ERROR_UNAVAILABLE:
            return "Unavailable";
        case VG_METAL_ERROR_SURFACE_LOST:
            return "SurfaceLost";
        default:
            return "Unknown";
    }
}

const char *vg_metal_last_error(void) {
    return vg_error_buffer;
}

uint32_t vg_metal_last_error_length(void) {
    return vg_error_length;
}

vg_metal_status vg_metal_device_create(vg_metal_device *out_device) {
    vg_clear_error();
    if (out_device == NULL) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "out_device is null");
    }
    *out_device = NULL;
    if (!vg_os_supported()) {
        return vg_fail(VG_METAL_ERROR_UNAVAILABLE,
                       "Metal requires macOS 13.0 or newer");
    }
    @autoreleasepool {
        id<MTLDevice> metal_device = MTLCreateSystemDefaultDevice();
        if (metal_device == nil) {
            return vg_fail(VG_METAL_ERROR_UNAVAILABLE,
                           "no Metal system default device is available");
        }
        vg_metal_device_impl *device =
            (vg_metal_device_impl *)calloc(1, sizeof(vg_metal_device_impl));
        if (device == NULL) {
            return vg_fail(VG_METAL_ERROR_OUT_OF_MEMORY,
                           "cannot allocate the Metal device handle");
        }
        device->base.magic = VG_METAL_MAGIC;
        device->base.kind = VG_METAL_KIND_DEVICE;
        device->base.alive = 1;
        device->base.device = NULL;
        device->device = [metal_device retain];
        device->max_buffer_length = [metal_device maxBufferLength];
        device->max_threads_per_threadgroup =
            [metal_device maxThreadsPerThreadgroup].width;
        device->unified_memory = [metal_device hasUnifiedMemory];
        device->registry_id = [metal_device registryID];
        NSString *name = [metal_device name];
        if (name != nil) {
            const char *utf8 = [name UTF8String];
            if (utf8 != NULL) {
                vg_copy_utf8(utf8, (uint32_t)strlen(utf8), device->name,
                             sizeof(device->name));
                device->name_length = (uint32_t)strlen(device->name);
            }
        }
        if (device->name_length == 0) {
            const char *fallback = "Metal device";
            vg_copy_utf8(fallback, (uint32_t)strlen(fallback), device->name,
                         sizeof(device->name));
            device->name_length = (uint32_t)strlen(device->name);
        }
        *out_device = (vg_metal_device)device;
        return vg_succeed();
    }
}

const char *vg_metal_device_name(vg_metal_device device) {
    if (!vg_device_alive((vg_metal_device_impl *)device)) {
        return "";
    }
    return ((vg_metal_device_impl *)device)->name;
}

uint32_t vg_metal_device_name_length(vg_metal_device device) {
    if (!vg_device_alive((vg_metal_device_impl *)device)) {
        return 0;
    }
    return ((vg_metal_device_impl *)device)->name_length;
}

uint64_t vg_metal_device_registry_id(vg_metal_device device) {
    if (!vg_device_alive((vg_metal_device_impl *)device)) {
        return 0;
    }
    return ((vg_metal_device_impl *)device)->registry_id;
}

uint64_t vg_metal_device_max_buffer_length(vg_metal_device device) {
    if (!vg_device_alive((vg_metal_device_impl *)device)) {
        return 0;
    }
    return (uint64_t)((vg_metal_device_impl *)device)->max_buffer_length;
}

uint32_t vg_metal_device_max_threads_per_threadgroup(vg_metal_device device) {
    if (!vg_device_alive((vg_metal_device_impl *)device)) {
        return 0;
    }
    return (uint32_t)((vg_metal_device_impl *)device)->max_threads_per_threadgroup;
}

uint32_t vg_metal_device_has_unified_memory(vg_metal_device device) {
    if (!vg_device_alive((vg_metal_device_impl *)device)) {
        return 0;
    }
    return ((vg_metal_device_impl *)device)->unified_memory ? 1u : 0u;
}

uint32_t vg_metal_device_supports_sample_count(vg_metal_device device,
                                               uint32_t sample_count) {
    if (!vg_device_alive((vg_metal_device_impl *)device) ||
        !vg_valid_sample_count(sample_count)) {
        return 0;
    }
    return [((vg_metal_device_impl *)device)->device
               supportsTextureSampleCount:(NSUInteger)sample_count]
               ? 1u
               : 0u;
}

uint32_t vg_metal_device_supports_family(vg_metal_device device,
                                         uint32_t family) {
    vg_metal_device_impl *impl = (vg_metal_device_impl *)device;
    if (!vg_device_alive(impl) ||
        ((family < VG_METAL_FAMILY_APPLE1 || family > VG_METAL_FAMILY_APPLE9) &&
         family != VG_METAL_FAMILY_MAC2 &&
         family != VG_METAL_FAMILY_COMMON1 &&
         family != VG_METAL_FAMILY_COMMON2 &&
         family != VG_METAL_FAMILY_COMMON3)) {
        return 0;
    }
    return [impl->device supportsFamily:(MTLGPUFamily)family] ? 1u : 0u;
}

uint64_t vg_metal_device_recommended_max_working_set_size(vg_metal_device device) {
    vg_metal_device_impl *impl = (vg_metal_device_impl *)device;
    if (!vg_device_alive(impl)) {
        return 0;
    }
    return (uint64_t)[impl->device recommendedMaxWorkingSetSize];
}

uint64_t vg_metal_device_current_allocated_size(vg_metal_device device) {
    vg_metal_device_impl *impl = (vg_metal_device_impl *)device;
    if (!vg_device_alive(impl)) {
        return 0;
    }
    return (uint64_t)[impl->device currentAllocatedSize];
}

uint64_t vg_metal_device_max_threadgroup_memory_length(vg_metal_device device) {
    vg_metal_device_impl *impl = (vg_metal_device_impl *)device;
    if (!vg_device_alive(impl)) {
        return 0;
    }
    return (uint64_t)[impl->device maxThreadgroupMemoryLength];
}

/* ------------------------------------------------------------------------- */
/* Destroy helpers                                                           */
/* ------------------------------------------------------------------------- */

static void vg_metal_queue_destroy_impl(vg_metal_queue_impl *queue);
static void vg_metal_buffer_destroy_impl(vg_metal_buffer_impl *buffer);
static void vg_metal_texture_destroy_impl(vg_metal_texture_impl *texture);
static void vg_metal_sampler_destroy_impl(vg_metal_sampler_impl *sampler);
static void vg_metal_library_destroy_impl(vg_metal_library_impl *library);
static void vg_metal_pipeline_destroy_impl(vg_metal_pipeline_impl *pipeline);
static void vg_metal_compute_pipeline_destroy_impl(vg_metal_compute_pipeline_impl *pipeline);
static void vg_metal_render_pass_destroy_impl(vg_metal_render_pass_impl *pass);
static void vg_metal_command_buffer_destroy_impl(vg_metal_command_buffer_impl *buffer);
static void vg_metal_fence_destroy_impl(vg_metal_fence_impl *fence);
static void vg_metal_heap_destroy_impl(vg_metal_heap_impl *heap);
static void vg_metal_surface_destroy_impl(vg_metal_surface_impl *surface);
static void vg_metal_drawable_destroy_impl(vg_metal_drawable_impl *drawable);

static void vg_object_destroy(vg_metal_object *object) {
    if (object == NULL || object->magic != VG_METAL_MAGIC || object->alive == 0) {
        return;
    }
    switch (object->kind) {
        case VG_METAL_KIND_QUEUE:
            vg_metal_queue_destroy_impl((vg_metal_queue_impl *)object);
            break;
        case VG_METAL_KIND_BUFFER:
            vg_metal_buffer_destroy_impl((vg_metal_buffer_impl *)object);
            break;
        case VG_METAL_KIND_TEXTURE:
            vg_metal_texture_destroy_impl((vg_metal_texture_impl *)object);
            break;
        case VG_METAL_KIND_SAMPLER:
            vg_metal_sampler_destroy_impl((vg_metal_sampler_impl *)object);
            break;
        case VG_METAL_KIND_LIBRARY:
            vg_metal_library_destroy_impl((vg_metal_library_impl *)object);
            break;
        case VG_METAL_KIND_PIPELINE:
            vg_metal_pipeline_destroy_impl((vg_metal_pipeline_impl *)object);
            break;
        case VG_METAL_KIND_COMPUTE_PIPELINE:
            vg_metal_compute_pipeline_destroy_impl((vg_metal_compute_pipeline_impl *)object);
            break;
        case VG_METAL_KIND_RENDER_PASS:
            vg_metal_render_pass_destroy_impl((vg_metal_render_pass_impl *)object);
            break;
        case VG_METAL_KIND_COMMAND_BUFFER:
            vg_metal_command_buffer_destroy_impl((vg_metal_command_buffer_impl *)object);
            break;
        case VG_METAL_KIND_FENCE:
            vg_metal_fence_destroy_impl((vg_metal_fence_impl *)object);
            break;
        case VG_METAL_KIND_HEAP:
            vg_metal_heap_destroy_impl((vg_metal_heap_impl *)object);
            break;
        case VG_METAL_KIND_SURFACE:
            vg_metal_surface_destroy_impl((vg_metal_surface_impl *)object);
            break;
        case VG_METAL_KIND_DRAWABLE:
            vg_metal_drawable_destroy_impl((vg_metal_drawable_impl *)object);
            break;
        default:
            break;
    }
}

static void vg_device_destroy_first_of_kind(vg_metal_device_impl *device,
                                            uint32_t kind) {
    vg_metal_object *object = device->children;
    while (object != NULL) {
        if (object->kind == kind) {
            vg_object_destroy(object);
            return;
        }
        object = object->next;
    }
}

static void vg_device_wait_idle(vg_metal_device_impl *device) {
    vg_metal_object *object = device->children;
    while (object != NULL) {
        if (object->kind == VG_METAL_KIND_QUEUE) {
            vg_metal_queue_impl *queue = (vg_metal_queue_impl *)object;
            if (queue->last_command_buffer != nil) {
                [queue->last_command_buffer waitUntilCompleted];
            }
        }
        object = object->next;
    }
}

void vg_metal_device_destroy(vg_metal_device device_handle) {
    vg_metal_device_impl *device = (vg_metal_device_impl *)device_handle;
    if (!vg_device_alive(device)) {
        return;
    }
    @autoreleasepool {
        vg_device_wait_idle(device);
        /* Deterministic order: work, presentation, state, memory, device. */
        const uint32_t order[] = {
            VG_METAL_KIND_COMMAND_BUFFER, VG_METAL_KIND_QUEUE,
            VG_METAL_KIND_DRAWABLE, VG_METAL_KIND_SURFACE,
            VG_METAL_KIND_FENCE, VG_METAL_KIND_RENDER_PASS,
            VG_METAL_KIND_PIPELINE, VG_METAL_KIND_COMPUTE_PIPELINE,
            VG_METAL_KIND_LIBRARY,
            VG_METAL_KIND_SAMPLER, VG_METAL_KIND_TEXTURE,
            VG_METAL_KIND_BUFFER, VG_METAL_KIND_HEAP
        };
        for (size_t i = 0; i < sizeof(order) / sizeof(order[0]); i += 1) {
            while (device->children != NULL) {
                vg_metal_object *before = device->children;
                vg_device_destroy_first_of_kind(device, order[i]);
                if (device->children == before) {
                    break;
                }
            }
        }
        while (device->children != NULL) {
            vg_object_destroy(device->children);
        }
        device->base.alive = 0;
        device->base.magic = 0;
        if (device->video_cache != NULL) CFRelease(device->video_cache);
        [device->device release];
        device->device = nil;
        free(device);
    }
}

vg_metal_status vg_metal_device_wait_idle(vg_metal_device device_handle) {
    vg_clear_error();
    vg_metal_device_impl *device = (vg_metal_device_impl *)device_handle;
    if (!vg_device_alive(device)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "device handle is null or closed");
    }
    @autoreleasepool {
        vg_device_wait_idle(device);
    }
    return vg_succeed();
}

/* ------------------------------------------------------------------------- */
/* Queue                                                                     */
/* ------------------------------------------------------------------------- */

vg_metal_status vg_metal_queue_create(vg_metal_device device_handle,
                                      const char *label, uint32_t label_length,
                                      vg_metal_queue *out_queue) {
    vg_clear_error();
    vg_metal_device_impl *device = (vg_metal_device_impl *)device_handle;
    if (!vg_device_alive(device)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "device handle is null or closed");
    }
    if (out_queue == NULL) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "out_queue is null");
    }
    *out_queue = NULL;
    char label_buffer[VG_METAL_MAX_LABEL_BYTES];
    if (!vg_copy_label(label, label_length, label_buffer, sizeof(label_buffer), "queue label")) {
        return VG_METAL_ERROR_LIMIT_EXCEEDED;
    }
    if (device->object_count >= VG_METAL_MAX_DEVICE_OBJECTS) {
        return vg_fail(VG_METAL_ERROR_LIMIT_EXCEEDED,
                       "device object limit %u exceeded", VG_METAL_MAX_DEVICE_OBJECTS);
    }
    @autoreleasepool {
        id<MTLCommandQueue> queue = [device->device newCommandQueue];
        if (queue == nil) {
            return vg_fail(VG_METAL_ERROR_OUT_OF_MEMORY, "cannot create a Metal command queue");
        }
        vg_metal_queue_impl *result =
            (vg_metal_queue_impl *)calloc(1, sizeof(vg_metal_queue_impl));
        if (result == NULL) {
            [queue release];
            return vg_fail(VG_METAL_ERROR_OUT_OF_MEMORY,
                           "cannot allocate the Metal queue handle");
        }
        vg_object_prepare(&result->base, VG_METAL_KIND_QUEUE, device);
        result->queue = queue;
        result->last_command_buffer = nil;
        result->active_command_buffers = 0;
        vg_set_object_label(queue, label, label_length);
        *out_queue = (vg_metal_queue)result;
    }
    return vg_succeed();
}

static void vg_metal_queue_destroy_impl(vg_metal_queue_impl *queue) {
    if (queue == NULL) {
        return;
    }
    if (queue->last_command_buffer != nil) {
        [queue->last_command_buffer waitUntilCompleted];
        [queue->last_command_buffer release];
        queue->last_command_buffer = nil;
    }
    if (queue->queue != nil) {
        [queue->queue release];
        queue->queue = nil;
    }
    vg_device_unlink(&queue->base);
    queue->base.alive = 0;
    queue->base.magic = 0;
    free(queue);
}

void vg_metal_queue_destroy(vg_metal_queue queue_handle) {
    vg_metal_queue_impl *queue = (vg_metal_queue_impl *)queue_handle;
    if (!VG_ALIVE(queue, VG_METAL_KIND_QUEUE)) {
        return;
    }
    if (queue->active_command_buffers != 0) {
        vg_fail(VG_METAL_ERROR_INVALID_STATE,
                "queue still owns %u command buffers", queue->active_command_buffers);
        return;
    }
    vg_clear_error();
    vg_metal_queue_destroy_impl(queue);
}

vg_metal_status vg_metal_queue_wait_idle(vg_metal_queue queue_handle) {
    vg_clear_error();
    vg_metal_queue_impl *queue = (vg_metal_queue_impl *)queue_handle;
    if (!vg_validate_queue(queue, "queue")) {
        return VG_METAL_ERROR_INVALID_ARGUMENT;
    }
    @autoreleasepool {
        if (queue->last_command_buffer != nil) {
            [queue->last_command_buffer waitUntilCompleted];
        }
    }
    return vg_succeed();
}

/* ------------------------------------------------------------------------- */
/* Buffer                                                                    */
/* ------------------------------------------------------------------------- */

vg_metal_status vg_metal_buffer_create(vg_metal_device device_handle,
                                       uint64_t size, uint32_t storage_mode,
                                       const char *label, uint32_t label_length,
                                       vg_metal_buffer *out_buffer) {
    vg_clear_error();
    vg_metal_device_impl *device = (vg_metal_device_impl *)device_handle;
    if (!vg_device_alive(device)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "device handle is null or closed");
    }
    if (out_buffer == NULL) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "out_buffer is null");
    }
    *out_buffer = NULL;
    if (size == 0) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "buffer size must be positive");
    }
    if (size > VG_METAL_MAX_BUFFER_BYTES) {
        return vg_fail(VG_METAL_ERROR_LIMIT_EXCEEDED,
                       "buffer size %llu exceeds the shim limit %llu",
                       (unsigned long long)size,
                       (unsigned long long)VG_METAL_MAX_BUFFER_BYTES);
    }
    if (size > (uint64_t)device->max_buffer_length) {
        return vg_fail(VG_METAL_ERROR_LIMIT_EXCEEDED,
                       "buffer size %llu exceeds the device limit %llu",
                       (unsigned long long)size,
                       (unsigned long long)device->max_buffer_length);
    }
    if (!vg_valid_storage_mode(storage_mode)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "invalid buffer storage mode %u",
                       storage_mode);
    }
    if (device->object_count >= VG_METAL_MAX_DEVICE_OBJECTS) {
        return vg_fail(VG_METAL_ERROR_LIMIT_EXCEEDED,
                       "device object limit %u exceeded", VG_METAL_MAX_DEVICE_OBJECTS);
    }
    char label_buffer[VG_METAL_MAX_LABEL_BYTES];
    if (!vg_copy_label(label, label_length, label_buffer, sizeof(label_buffer), "buffer label")) {
        return VG_METAL_ERROR_LIMIT_EXCEEDED;
    }
    @autoreleasepool {
        id<MTLBuffer> buffer = [device->device newBufferWithLength:(NSUInteger)size
                                                           options:vg_resource_options(storage_mode)];
        if (buffer == nil) {
            return vg_fail(VG_METAL_ERROR_OUT_OF_MEMORY,
                           "Metal could not allocate a %llu-byte buffer",
                           (unsigned long long)size);
        }
        vg_metal_buffer_impl *result =
            (vg_metal_buffer_impl *)calloc(1, sizeof(vg_metal_buffer_impl));
        if (result == NULL) {
            [buffer release];
            return vg_fail(VG_METAL_ERROR_OUT_OF_MEMORY,
                           "cannot allocate the Metal buffer handle");
        }
        vg_object_prepare(&result->base, VG_METAL_KIND_BUFFER, device);
        result->buffer = buffer;
        result->heap_reference = nil;
        result->size = size;
        result->storage_mode = storage_mode;
        vg_set_object_label(buffer, label, label_length);
        *out_buffer = (vg_metal_buffer)result;
    }
    return vg_succeed();
}

static void vg_metal_buffer_destroy_impl(vg_metal_buffer_impl *buffer) {
    if (buffer == NULL) {
        return;
    }
    if (buffer->buffer != nil) {
        [buffer->buffer release];
        buffer->buffer = nil;
    }
    if (buffer->heap_reference != nil) {
        [buffer->heap_reference release];
        buffer->heap_reference = nil;
    }
    vg_device_unlink(&buffer->base);
    buffer->base.alive = 0;
    buffer->base.magic = 0;
    free(buffer);
}

void vg_metal_buffer_destroy(vg_metal_buffer buffer_handle) {
    vg_metal_buffer_impl *buffer = (vg_metal_buffer_impl *)buffer_handle;
    if (!VG_ALIVE(buffer, VG_METAL_KIND_BUFFER)) {
        return;
    }
    vg_clear_error();
    vg_metal_buffer_destroy_impl(buffer);
}

void vg_metal_buffer_set_label(vg_metal_buffer buffer_handle, const char *label,
                               uint32_t label_length) {
    vg_metal_buffer_impl *buffer = (vg_metal_buffer_impl *)buffer_handle;
    if (!vg_validate_buffer(buffer, "buffer")) {
        return;
    }
    vg_clear_error();
    char label_buffer[VG_METAL_MAX_LABEL_BYTES];
    if (!vg_copy_label(label, label_length, label_buffer, sizeof(label_buffer), "buffer label")) {
        return;
    }
    vg_set_object_label(buffer->buffer, label, label_length);
}

uint64_t vg_metal_buffer_size(vg_metal_buffer buffer_handle) {
    vg_metal_buffer_impl *buffer = (vg_metal_buffer_impl *)buffer_handle;
    if (!VG_ALIVE(buffer, VG_METAL_KIND_BUFFER)) {
        return 0;
    }
    return buffer->size;
}

uint32_t vg_metal_buffer_storage_mode(vg_metal_buffer buffer_handle) {
    vg_metal_buffer_impl *buffer = (vg_metal_buffer_impl *)buffer_handle;
    if (!VG_ALIVE(buffer, VG_METAL_KIND_BUFFER)) {
        return UINT32_MAX;
    }
    return buffer->storage_mode;
}

uint64_t vg_metal_buffer_cpu_address(vg_metal_buffer buffer_handle) {
    vg_metal_buffer_impl *buffer = (vg_metal_buffer_impl *)buffer_handle;
    if (!VG_ALIVE(buffer, VG_METAL_KIND_BUFFER)) {
        return 0;
    }
    if (buffer->storage_mode == VG_METAL_STORAGE_PRIVATE) {
        return 0;
    }
    void *contents = [buffer->buffer contents];
    return (uint64_t)(uintptr_t)contents;
}

vg_metal_status vg_metal_buffer_write(vg_metal_buffer buffer_handle,
                                      uint64_t offset, const void *bytes,
                                      uint64_t length) {
    vg_clear_error();
    vg_metal_buffer_impl *buffer = (vg_metal_buffer_impl *)buffer_handle;
    if (!vg_validate_buffer(buffer, "buffer")) {
        return VG_METAL_ERROR_INVALID_ARGUMENT;
    }
    if (buffer->storage_mode == VG_METAL_STORAGE_PRIVATE) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "private buffers cannot be written from the CPU");
    }
    if (length == 0) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "write length must be positive");
    }
    if (bytes == NULL) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "write pointer is null");
    }
    if (offset > buffer->size || length > buffer->size - offset) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "write [%llu, %llu) exceeds buffer size %llu",
                       (unsigned long long)offset,
                       (unsigned long long)(offset + length),
                       (unsigned long long)buffer->size);
    }
    @autoreleasepool {
        memcpy((uint8_t *)[buffer->buffer contents] + (size_t)offset, bytes, (size_t)length);
        if (buffer->storage_mode == VG_METAL_STORAGE_MANAGED) {
            [buffer->buffer didModifyRange:NSMakeRange((NSUInteger)offset,
                                                       (NSUInteger)length)];
        }
    }
    return vg_succeed();
}

vg_metal_status vg_metal_buffer_read(vg_metal_buffer buffer_handle,
                                     uint64_t offset, void *out_bytes,
                                     uint64_t length) {
    vg_clear_error();
    vg_metal_buffer_impl *buffer = (vg_metal_buffer_impl *)buffer_handle;
    if (!vg_validate_buffer(buffer, "buffer")) {
        return VG_METAL_ERROR_INVALID_ARGUMENT;
    }
    if (buffer->storage_mode == VG_METAL_STORAGE_PRIVATE) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "private buffers cannot be read from the CPU");
    }
    if (length == 0) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "read length must be positive");
    }
    if (out_bytes == NULL) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "read pointer is null");
    }
    if (offset > buffer->size || length > buffer->size - offset) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "read [%llu, %llu) exceeds buffer size %llu",
                       (unsigned long long)offset,
                       (unsigned long long)(offset + length),
                       (unsigned long long)buffer->size);
    }
    memcpy(out_bytes, (const uint8_t *)[buffer->buffer contents] + (size_t)offset,
           (size_t)length);
    return vg_succeed();
}

/* ------------------------------------------------------------------------- */
/* Texture                                                                   */
/* ------------------------------------------------------------------------- */

static vg_metal_status vg_texture_desc_validate(vg_metal_device_impl *device,
                                                const vg_metal_texture_desc *desc) {
    if (desc == NULL) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "texture descriptor is null");
    }
    if (desc->width == 0 || desc->height == 0 || desc->depth == 0) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "texture dimensions must be positive");
    }
    if (desc->width > VG_METAL_MAX_TEXTURE_DIMENSION ||
        desc->height > VG_METAL_MAX_TEXTURE_DIMENSION) {
        return vg_fail(VG_METAL_ERROR_LIMIT_EXCEEDED,
                       "texture dimensions %ux%u exceed %u",
                       desc->width, desc->height, VG_METAL_MAX_TEXTURE_DIMENSION);
    }
    if (desc->depth > VG_METAL_MAX_TEXTURE_DEPTH) {
        return vg_fail(VG_METAL_ERROR_LIMIT_EXCEEDED,
                       "texture depth %u exceeds %u",
                       desc->depth, VG_METAL_MAX_TEXTURE_DEPTH);
    }
    if (desc->mip_levels == 0 || desc->mip_levels > VG_METAL_MAX_MIP_LEVELS) {
        return vg_fail(VG_METAL_ERROR_LIMIT_EXCEEDED,
                       "texture mip levels %u are outside 1..%u",
                       desc->mip_levels, VG_METAL_MAX_MIP_LEVELS);
    }
    uint32_t largest = desc->width > desc->height ? desc->width : desc->height;
    if (desc->depth > largest) {
        largest = desc->depth;
    }
    uint32_t allowed_mips = 1;
    uint32_t dimension = largest;
    while (dimension > 1) {
        dimension >>= 1;
        allowed_mips += 1;
    }
    if (desc->mip_levels > allowed_mips) {
        return vg_fail(VG_METAL_ERROR_LIMIT_EXCEEDED,
                       "texture mip levels %u exceed the dimension limit %u",
                       desc->mip_levels, allowed_mips);
    }
    if (desc->array_layers == 0 || desc->array_layers > VG_METAL_MAX_ARRAY_LAYERS) {
        return vg_fail(VG_METAL_ERROR_LIMIT_EXCEEDED,
                       "texture array layers %u are outside 1..%u",
                       desc->array_layers, VG_METAL_MAX_ARRAY_LAYERS);
    }
    if (!vg_valid_sample_count(desc->sample_count) ||
        desc->sample_count > VG_METAL_MAX_SAMPLE_COUNT) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "texture sample count %u is not supported", desc->sample_count);
    }
    if (![device->device supportsTextureSampleCount:(NSUInteger)desc->sample_count]) {
        return vg_fail(VG_METAL_ERROR_UNSUPPORTED,
                       "device does not support %u samples", desc->sample_count);
    }
    if (desc->sample_count > 1 &&
        (desc->mip_levels != 1 || desc->array_layers != 1 || desc->depth != 1)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "multisampled textures require one mip, layer and depth slice");
    }
    if (vg_pixel_format(desc->format) == MTLPixelFormatInvalid) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "unknown texture format %u",
                       desc->format);
    }
    if (!vg_valid_texture_usage(desc->usage)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "invalid texture usage %u",
                       desc->usage);
    }
    if (!vg_valid_storage_mode(desc->storage_mode)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "invalid texture storage mode %u",
                       desc->storage_mode);
    }
    if (vg_is_depth_format(desc->format) &&
        (desc->usage & VG_METAL_TEXTURE_USAGE_DEPTH_STENCIL) == 0) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "depth formats require the depth-stencil usage bit");
    }
    if (!vg_is_depth_format(desc->format) &&
        (desc->usage & VG_METAL_TEXTURE_USAGE_DEPTH_STENCIL) != 0) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "color formats cannot use the depth-stencil usage bit");
    }
    if (desc->depth > 1 && desc->array_layers != 1) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "3D textures must have one array layer");
    }
    return VG_METAL_OK;
}

static MTLTextureType vg_texture_type(const vg_metal_texture_desc *desc) {
    if (desc->depth > 1) {
        return MTLTextureType3D;
    }
    if (desc->array_layers > 1) {
        return MTLTextureType2DArray;
    }
    return MTLTextureType2D;
}

static vg_metal_status vg_texture_finish(vg_metal_device_impl *device,
                                         id<MTLTexture> texture, id<MTLHeap> heap,
                                         const vg_metal_texture_desc *desc,
                                         const char *label, uint32_t label_length,
                                         vg_metal_texture *out_texture) {
    vg_metal_texture_impl *result =
        (vg_metal_texture_impl *)calloc(1, sizeof(vg_metal_texture_impl));
    if (result == NULL) {
        [texture release];
        if (heap != nil) {
            [heap release];
        }
        return vg_fail(VG_METAL_ERROR_OUT_OF_MEMORY,
                       "cannot allocate the Metal texture handle");
    }
    vg_object_prepare(&result->base, VG_METAL_KIND_TEXTURE, device);
    result->texture = texture;
    result->heap_reference = heap;
    result->width = desc->width;
    result->height = desc->height;
    result->depth = desc->depth;
    result->mip_levels = desc->mip_levels;
    result->array_layers = desc->array_layers;
    result->sample_count = desc->sample_count;
    result->format = desc->format;
    result->usage = desc->usage;
    result->storage_mode = desc->storage_mode;
    result->valid = 1;
    vg_set_object_label(texture, label, label_length);
    *out_texture = (vg_metal_texture)result;
    return VG_METAL_OK;
}

vg_metal_status vg_metal_texture_create(vg_metal_device device_handle,
                                        const vg_metal_texture_desc *desc,
                                        const char *label, uint32_t label_length,
                                        vg_metal_texture *out_texture) {
    vg_clear_error();
    vg_metal_device_impl *device = (vg_metal_device_impl *)device_handle;
    if (!vg_device_alive(device)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "device handle is null or closed");
    }
    if (out_texture == NULL) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "out_texture is null");
    }
    *out_texture = NULL;
    vg_metal_status validation = vg_texture_desc_validate(device, desc);
    if (validation != VG_METAL_OK) {
        return validation;
    }
    char label_buffer[VG_METAL_MAX_LABEL_BYTES];
    if (!vg_copy_label(label, label_length, label_buffer, sizeof(label_buffer), "texture label")) {
        return VG_METAL_ERROR_LIMIT_EXCEEDED;
    }
    if (device->object_count >= VG_METAL_MAX_DEVICE_OBJECTS) {
        return vg_fail(VG_METAL_ERROR_LIMIT_EXCEEDED,
                       "device object limit %u exceeded", VG_METAL_MAX_DEVICE_OBJECTS);
    }
    @autoreleasepool {
        MTLTextureDescriptor *descriptor = [[MTLTextureDescriptor alloc] init];
        descriptor.textureType = vg_texture_type(desc);
        descriptor.pixelFormat = vg_pixel_format(desc->format);
        descriptor.width = desc->width;
        descriptor.height = desc->height;
        descriptor.depth = desc->depth;
        descriptor.mipmapLevelCount = desc->mip_levels;
        descriptor.arrayLength = desc->array_layers;
        descriptor.sampleCount = desc->sample_count;
        descriptor.storageMode = vg_storage_mode(desc->storage_mode);
        descriptor.usage = vg_texture_usage(desc->usage);
        id<MTLTexture> texture = [device->device newTextureWithDescriptor:descriptor];
        [descriptor release];
        if (texture == nil) {
            return vg_fail(VG_METAL_ERROR_OUT_OF_MEMORY,
                           "Metal could not allocate a %ux%u texture",
                           desc->width, desc->height);
        }
        vg_metal_status finished = vg_texture_finish(device, texture, nil, desc, label,
                                                     label_length, out_texture);
        return finished;
    }
}

vg_metal_status vg_metal_texture_import_video(vg_metal_device device_handle,
                                              const void *pixel_buffer,
                                              uint32_t width, uint32_t height,
                                              vg_metal_texture *out_texture) {
    vg_clear_error();
    if (out_texture == NULL) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "out_texture is null");
    }
    *out_texture = NULL;
    vg_metal_device_impl *device = (vg_metal_device_impl *)device_handle;
    CVPixelBufferRef buffer = (CVPixelBufferRef)pixel_buffer;
    if (!vg_device_alive(device) || buffer == NULL ||
        CFGetTypeID(buffer) != CVPixelBufferGetTypeID() ||
        CVPixelBufferGetPixelFormatType(buffer) != kCVPixelFormatType_32BGRA ||
        CVPixelBufferGetWidth(buffer) != width || CVPixelBufferGetHeight(buffer) != height) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "invalid BGRA video surface or device");
    }
    if (CVPixelBufferGetIOSurface(buffer) == NULL) {
        return vg_fail(VG_METAL_ERROR_UNSUPPORTED, "video frame has no shareable IOSurface");
    }
    const vg_metal_texture_desc desc = {
        .width = width, .height = height, .depth = 1, .array_layers = 1,
        .mip_levels = 1, .sample_count = 1, .format = VG_METAL_FORMAT_BGRA8_UNORM,
        .usage = VG_METAL_TEXTURE_USAGE_SAMPLED | VG_METAL_TEXTURE_USAGE_COPY_SOURCE,
        .storage_mode = VG_METAL_STORAGE_SHARED
    };
    vg_metal_status validation = vg_texture_desc_validate(device, &desc);
    if (validation != VG_METAL_OK) return validation;
    @autoreleasepool {
        if (device->video_cache == NULL &&
            CVMetalTextureCacheCreate(kCFAllocatorDefault, NULL, device->device,
                                      NULL, &device->video_cache) != kCVReturnSuccess) {
            return vg_fail(VG_METAL_ERROR_UNSUPPORTED, "cannot create CoreVideo texture cache");
        }
        CVMetalTextureRef view = NULL;
        NSDictionary *options = @{(id)kCVMetalTextureUsage: @(MTLTextureUsageShaderRead)};
        CVReturn code = CVMetalTextureCacheCreateTextureFromImage(
            kCFAllocatorDefault, device->video_cache, buffer, (CFDictionaryRef)options,
            MTLPixelFormatBGRA8Unorm, width, height, 0, &view);
        id<MTLTexture> texture = view != NULL ? CVMetalTextureGetTexture(view) : nil;
        if (code != kCVReturnSuccess || texture == nil) {
            if (view != NULL) CFRelease(view);
            return vg_fail(VG_METAL_ERROR_UNSUPPORTED, "cannot import decoder surface (%d)", code);
        }
        TeyraMetalVideoLease *lease = [[TeyraMetalVideoLease alloc] init];
        if (lease == nil) {
            CFRelease(view);
            return vg_fail(VG_METAL_ERROR_OUT_OF_MEMORY, "cannot retain decoder surface");
        }
        lease->view = view;
        lease->image = CVPixelBufferRetain(buffer);
        vg_metal_status status = vg_texture_finish(device, [texture retain], nil, &desc,
                                                    "video", 5, out_texture);
        if (status == VG_METAL_OK) {
            ((vg_metal_texture_impl *)*out_texture)->video = lease;
        } else {
            [lease release];
        }
        return status;
    }
}

static void vg_metal_texture_destroy_impl(vg_metal_texture_impl *texture) {
    if (texture == NULL) {
        return;
    }
    if (texture->texture != nil) {
        [texture->texture release];
        texture->texture = nil;
    }
    [texture->video release];
    if (texture->heap_reference != nil) {
        [texture->heap_reference release];
        texture->heap_reference = nil;
    }
    texture->valid = 0;
    vg_device_unlink(&texture->base);
    texture->base.alive = 0;
    texture->base.magic = 0;
    free(texture);
}

void vg_metal_texture_destroy(vg_metal_texture texture_handle) {
    vg_metal_texture_impl *texture = (vg_metal_texture_impl *)texture_handle;
    if (!VG_ALIVE(texture, VG_METAL_KIND_TEXTURE)) {
        return;
    }
    if (texture->base.borrowed != 0) {
        vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                "drawable textures are owned by their drawable");
        return;
    }
    vg_clear_error();
    vg_metal_texture_destroy_impl(texture);
}

void vg_metal_texture_set_label(vg_metal_texture texture_handle, const char *label,
                                uint32_t label_length) {
    vg_metal_texture_impl *texture = (vg_metal_texture_impl *)texture_handle;
    if (!vg_validate_texture(texture, "texture")) {
        return;
    }
    vg_clear_error();
    char label_buffer[VG_METAL_MAX_LABEL_BYTES];
    if (!vg_copy_label(label, label_length, label_buffer, sizeof(label_buffer), "texture label")) {
        return;
    }
    vg_set_object_label(texture->texture, label, label_length);
}

uint32_t vg_metal_texture_width(vg_metal_texture texture_handle) {
    vg_metal_texture_impl *texture = (vg_metal_texture_impl *)texture_handle;
    return VG_ALIVE(texture, VG_METAL_KIND_TEXTURE) ? texture->width : 0;
}

uint32_t vg_metal_texture_height(vg_metal_texture texture_handle) {
    vg_metal_texture_impl *texture = (vg_metal_texture_impl *)texture_handle;
    return VG_ALIVE(texture, VG_METAL_KIND_TEXTURE) ? texture->height : 0;
}

uint32_t vg_metal_texture_depth(vg_metal_texture texture_handle) {
    vg_metal_texture_impl *texture = (vg_metal_texture_impl *)texture_handle;
    return VG_ALIVE(texture, VG_METAL_KIND_TEXTURE) ? texture->depth : 0;
}

uint32_t vg_metal_texture_mip_levels(vg_metal_texture texture_handle) {
    vg_metal_texture_impl *texture = (vg_metal_texture_impl *)texture_handle;
    return VG_ALIVE(texture, VG_METAL_KIND_TEXTURE) ? texture->mip_levels : 0;
}

uint32_t vg_metal_texture_array_layers(vg_metal_texture texture_handle) {
    vg_metal_texture_impl *texture = (vg_metal_texture_impl *)texture_handle;
    return VG_ALIVE(texture, VG_METAL_KIND_TEXTURE) ? texture->array_layers : 0;
}

uint32_t vg_metal_texture_sample_count(vg_metal_texture texture_handle) {
    vg_metal_texture_impl *texture = (vg_metal_texture_impl *)texture_handle;
    return VG_ALIVE(texture, VG_METAL_KIND_TEXTURE) ? texture->sample_count : 0;
}

uint32_t vg_metal_texture_format(vg_metal_texture texture_handle) {
    vg_metal_texture_impl *texture = (vg_metal_texture_impl *)texture_handle;
    return VG_ALIVE(texture, VG_METAL_KIND_TEXTURE) ? texture->format : 0;
}

uint32_t vg_metal_texture_usage(vg_metal_texture texture_handle) {
    vg_metal_texture_impl *texture = (vg_metal_texture_impl *)texture_handle;
    return VG_ALIVE(texture, VG_METAL_KIND_TEXTURE) ? texture->usage : 0;
}

uint32_t vg_metal_texture_storage_mode(vg_metal_texture texture_handle) {
    vg_metal_texture_impl *texture = (vg_metal_texture_impl *)texture_handle;
    return VG_ALIVE(texture, VG_METAL_KIND_TEXTURE)
               ? texture->storage_mode
               : UINT32_MAX;
}

uint64_t vg_metal_texture_bytes_per_row(vg_metal_texture texture_handle) {
    vg_metal_texture_impl *texture = (vg_metal_texture_impl *)texture_handle;
    if (!VG_ALIVE(texture, VG_METAL_KIND_TEXTURE)) {
        return 0;
    }
    return (uint64_t)texture->width * vg_pixel_format_bytes(texture->format);
}

static vg_metal_status vg_texture_region_validate(vg_metal_texture_impl *texture,
                                                  uint32_t mip_level, uint32_t slice,
                                                  uint32_t x, uint32_t y, uint32_t z,
                                                  uint32_t width, uint32_t height,
                                                  uint32_t depth) {
    if (!vg_validate_texture(texture, "texture")) {
        return VG_METAL_ERROR_INVALID_ARGUMENT;
    }
    if (mip_level >= texture->mip_levels) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "mip level %u is outside 0..%u", mip_level,
                       texture->mip_levels - 1);
    }
    if (slice >= texture->array_layers) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "slice %u is outside 0..%u", slice,
                       texture->array_layers - 1);
    }
    uint32_t mip_width = vg_mip_dimension(texture->width, mip_level);
    uint32_t mip_height = vg_mip_dimension(texture->height, mip_level);
    uint32_t mip_depth = texture->depth > 1
                             ? vg_mip_dimension(texture->depth, mip_level)
                             : 1;
    if (width == 0 || height == 0 || depth == 0) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "texture region extent must be positive");
    }
    if (x > mip_width || width > mip_width - x ||
        y > mip_height || height > mip_height - y ||
        z > mip_depth || depth > mip_depth - z) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "texture region exceeds mip %u dimensions", mip_level);
    }
    if (texture->depth > 1) {
        if (slice != 0) {
            return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                           "3D textures use slice 0 and a z extent");
        }
    } else if (depth != 1 || z != 0) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "2D textures require depth 1 and z 0");
    }
    return VG_METAL_OK;
}

vg_metal_status vg_metal_texture_write(vg_metal_texture texture_handle,
                                       uint32_t mip_level, uint32_t slice,
                                       uint32_t x, uint32_t y, uint32_t z,
                                       uint32_t width, uint32_t height, uint32_t depth,
                                       const void *bytes, uint64_t bytes_per_row,
                                       uint64_t bytes_per_image) {
    vg_clear_error();
    vg_metal_texture_impl *texture = (vg_metal_texture_impl *)texture_handle;
    vg_metal_status validation = vg_texture_region_validate(
        texture, mip_level, slice, x, y, z, width, height, depth);
    if (validation != VG_METAL_OK) {
        return validation;
    }
    if (texture->video != nil) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "decoder surfaces are read-only");
    }
    if (texture->storage_mode == VG_METAL_STORAGE_PRIVATE) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "private textures require a buffer-to-texture copy");
    }
    if (bytes == NULL) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "texture write pointer is null");
    }
    uint32_t bpp = vg_pixel_format_bytes(texture->format);
    uint64_t minimum_row = (uint64_t)width * bpp;
    if (bytes_per_row < minimum_row || bytes_per_row > VG_METAL_MAX_BYTES_PER_ROW ||
        (bpp != 0 && bytes_per_row % bpp != 0)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "bytesPerRow %llu is invalid for width %u",
                       (unsigned long long)bytes_per_row, width);
    }
    uint64_t minimum_image = 0;
    if (!vg_size_multiply(bytes_per_row, height, &minimum_image)) {
        return vg_fail(VG_METAL_ERROR_LIMIT_EXCEEDED, "texture write size overflows");
    }
    if (bytes_per_image == 0) {
        bytes_per_image = minimum_image;
    }
    if (bytes_per_image < minimum_image || bytes_per_image > VG_METAL_MAX_BYTES_PER_IMAGE) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "bytesPerImage %llu is invalid for height %u",
                       (unsigned long long)bytes_per_image, height);
    }
    @autoreleasepool {
        MTLRegion region = MTLRegionMake3D(x, y, z, width, height, depth);
        [texture->texture replaceRegion:region
                            mipmapLevel:mip_level
                                  slice:slice
                              withBytes:bytes
                            bytesPerRow:(NSUInteger)bytes_per_row
                          bytesPerImage:(NSUInteger)bytes_per_image];
    }
    return vg_succeed();
}

vg_metal_status vg_metal_texture_read(vg_metal_texture texture_handle,
                                      uint32_t mip_level, uint32_t slice,
                                      uint32_t x, uint32_t y, uint32_t z,
                                      uint32_t width, uint32_t height, uint32_t depth,
                                      void *out_bytes, uint64_t out_size,
                                      uint64_t bytes_per_row, uint64_t bytes_per_image) {
    vg_clear_error();
    vg_metal_texture_impl *texture = (vg_metal_texture_impl *)texture_handle;
    vg_metal_status validation = vg_texture_region_validate(
        texture, mip_level, slice, x, y, z, width, height, depth);
    if (validation != VG_METAL_OK) {
        return validation;
    }
    if (texture->storage_mode == VG_METAL_STORAGE_PRIVATE) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "private textures require a texture-to-buffer copy");
    }
    if (out_bytes == NULL) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "texture read pointer is null");
    }
    uint32_t bpp = vg_pixel_format_bytes(texture->format);
    uint64_t minimum_row = (uint64_t)width * bpp;
    if (bytes_per_row < minimum_row || bytes_per_row > VG_METAL_MAX_BYTES_PER_ROW ||
        (bpp != 0 && bytes_per_row % bpp != 0)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "bytesPerRow %llu is invalid for width %u",
                       (unsigned long long)bytes_per_row, width);
    }
    uint64_t minimum_image = 0;
    if (!vg_size_multiply(bytes_per_row, height, &minimum_image)) {
        return vg_fail(VG_METAL_ERROR_LIMIT_EXCEEDED, "texture read size overflows");
    }
    if (bytes_per_image == 0) {
        bytes_per_image = minimum_image;
    }
    if (bytes_per_image < minimum_image || bytes_per_image > VG_METAL_MAX_BYTES_PER_IMAGE) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "bytesPerImage %llu is invalid for height %u",
                       (unsigned long long)bytes_per_image, height);
    }
    uint64_t required = 0;
    if (!vg_size_multiply(bytes_per_image, depth, &required) ||
        out_size < required) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "texture read needs %llu bytes but received %llu",
                       (unsigned long long)required, (unsigned long long)out_size);
    }
    @autoreleasepool {
        MTLRegion region = MTLRegionMake3D(x, y, z, width, height, depth);
        [texture->texture getBytes:out_bytes
                       bytesPerRow:(NSUInteger)bytes_per_row
                     bytesPerImage:(NSUInteger)bytes_per_image
                        fromRegion:region
                       mipmapLevel:mip_level
                             slice:slice];
    }
    return vg_succeed();
}

vg_metal_status vg_metal_texture_create_view(vg_metal_texture texture_handle,
                                             uint32_t format, uint32_t base_mip,
                                             uint32_t mip_count, uint32_t base_layer,
                                             uint32_t layer_count, uint32_t dimension,
                                             vg_metal_texture *out_texture) {
    vg_clear_error();
    vg_metal_texture_impl *texture = (vg_metal_texture_impl *)texture_handle;
    if (!vg_validate_texture(texture, "texture")) {
        return VG_METAL_ERROR_INVALID_ARGUMENT;
    }
    if (out_texture == NULL) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "out_texture is null");
    }
    *out_texture = NULL;
    if ((texture->usage & VG_METAL_TEXTURE_USAGE_PIXEL_FORMAT_VIEW) == 0) {
        return vg_fail(VG_METAL_ERROR_UNSUPPORTED,
                       "texture was not created with pixel-format-view usage");
    }
    if (mip_count == 0 || base_mip > texture->mip_levels ||
        mip_count > texture->mip_levels - base_mip) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "texture view mip range is invalid");
    }
    if (layer_count == 0 || base_layer > texture->array_layers ||
        layer_count > texture->array_layers - base_layer) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "texture view layer range is invalid");
    }
    if (vg_pixel_format(format) == MTLPixelFormatInvalid) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "unknown view format %u", format);
    }
    MTLTextureType type = MTLTextureType2D;
    switch (dimension) {
        case VG_METAL_TEXTURE_DIMENSION_2D:
            type = MTLTextureType2D;
            break;
        case VG_METAL_TEXTURE_DIMENSION_2D_ARRAY:
            type = MTLTextureType2DArray;
            break;
        case VG_METAL_TEXTURE_DIMENSION_CUBE:
            type = MTLTextureTypeCube;
            break;
        case VG_METAL_TEXTURE_DIMENSION_CUBE_ARRAY:
            type = MTLTextureTypeCubeArray;
            break;
        case VG_METAL_TEXTURE_DIMENSION_3D:
            type = MTLTextureType3D;
            break;
        default:
            return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "unknown view dimension %u",
                           dimension);
    }
    @autoreleasepool {
        id<MTLTexture> view = [texture->texture newTextureViewWithPixelFormat:vg_pixel_format(format)
                                                                  textureType:type
                                                                       levels:NSMakeRange(base_mip, mip_count)
                                                                       slices:NSMakeRange(base_layer, layer_count)];
        if (view == nil) {
            return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                           "Metal rejected the texture view");
        }
        vg_metal_texture_desc desc;
        memset(&desc, 0, sizeof(desc));
        desc.width = vg_mip_dimension(texture->width, base_mip);
        desc.height = vg_mip_dimension(texture->height, base_mip);
        desc.depth = dimension == VG_METAL_TEXTURE_DIMENSION_3D
                         ? vg_mip_dimension(texture->depth, base_mip)
                         : 1;
        desc.mip_levels = mip_count;
        desc.array_layers = layer_count;
        desc.sample_count = 1;
        desc.format = format;
        desc.usage = texture->usage;
        desc.storage_mode = texture->storage_mode;
        id<MTLHeap> heap_reference = nil;
        if (texture->heap_reference != nil) {
            heap_reference = [texture->heap_reference retain];
        }
        vg_metal_status finished = vg_texture_finish(texture->base.device, view, heap_reference,
                                                     &desc, NULL, 0, out_texture);
        return finished;
    }
}

/* ------------------------------------------------------------------------- */
/* Sampler                                                                   */
/* ------------------------------------------------------------------------- */

vg_metal_status vg_metal_sampler_create(vg_metal_device device_handle,
                                        const vg_metal_sampler_desc *desc,
                                        const char *label, uint32_t label_length,
                                        vg_metal_sampler *out_sampler) {
    vg_clear_error();
    vg_metal_device_impl *device = (vg_metal_device_impl *)device_handle;
    if (!vg_device_alive(device)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "device handle is null or closed");
    }
    if (out_sampler == NULL) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "out_sampler is null");
    }
    *out_sampler = NULL;
    if (desc == NULL) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "sampler descriptor is null");
    }
    if (desc->min_filter > VG_METAL_SAMPLER_FILTER_LINEAR ||
        desc->mag_filter > VG_METAL_SAMPLER_FILTER_LINEAR ||
        desc->mip_filter > VG_METAL_SAMPLER_FILTER_LINEAR) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "invalid sampler filter");
    }
    if (desc->address_u > VG_METAL_SAMPLER_ADDRESS_CLAMP_TO_ZERO ||
        desc->address_v > VG_METAL_SAMPLER_ADDRESS_CLAMP_TO_ZERO ||
        desc->address_w > VG_METAL_SAMPLER_ADDRESS_CLAMP_TO_ZERO) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "invalid sampler address mode");
    }
    if (desc->compare > VG_METAL_SAMPLER_COMPARE_ALWAYS) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "invalid sampler compare function");
    }
    if (desc->max_anisotropy > 16) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "maxAnisotropy %u exceeds 16", desc->max_anisotropy);
    }
    if (!isfinite(desc->lod_min) || !isfinite(desc->lod_max) || !isfinite(desc->lod_bias) ||
        desc->lod_min < 0.0f || desc->lod_max < 0.0f ||
        (desc->lod_max != 0.0f && desc->lod_min > desc->lod_max)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "invalid sampler LOD range");
    }
    if (device->object_count >= VG_METAL_MAX_DEVICE_OBJECTS) {
        return vg_fail(VG_METAL_ERROR_LIMIT_EXCEEDED,
                       "device object limit %u exceeded", VG_METAL_MAX_DEVICE_OBJECTS);
    }
    char label_buffer[VG_METAL_MAX_LABEL_BYTES];
    if (!vg_copy_label(label, label_length, label_buffer, sizeof(label_buffer), "sampler label")) {
        return VG_METAL_ERROR_LIMIT_EXCEEDED;
    }
    @autoreleasepool {
        MTLSamplerDescriptor *descriptor = [[MTLSamplerDescriptor alloc] init];
        descriptor.minFilter = vg_sampler_filter(desc->min_filter);
        descriptor.magFilter = vg_sampler_filter(desc->mag_filter);
        descriptor.mipFilter = desc->mip_filter == VG_METAL_SAMPLER_FILTER_LINEAR
                                   ? MTLSamplerMipFilterLinear
                                   : MTLSamplerMipFilterNearest;
        descriptor.sAddressMode = vg_sampler_address(desc->address_u);
        descriptor.tAddressMode = vg_sampler_address(desc->address_v);
        descriptor.rAddressMode = vg_sampler_address(desc->address_w);
        descriptor.maxAnisotropy = desc->max_anisotropy == 0 ? 1 : desc->max_anisotropy;
        descriptor.lodMinClamp = desc->lod_min;
        descriptor.lodMaxClamp = desc->lod_max == 0.0f ? FLT_MAX : desc->lod_max;
        descriptor.lodAverage = NO;
        if (desc->compare != VG_METAL_SAMPLER_COMPARE_NONE) {
            descriptor.compareFunction = vg_sampler_compare(desc->compare);
        }
        id<MTLSamplerState> sampler = [device->device newSamplerStateWithDescriptor:descriptor];
        [descriptor release];
        if (sampler == nil) {
            return vg_fail(VG_METAL_ERROR_OUT_OF_MEMORY,
                           "Metal could not create the sampler state");
        }
        vg_metal_sampler_impl *result =
            (vg_metal_sampler_impl *)calloc(1, sizeof(vg_metal_sampler_impl));
        if (result == NULL) {
            [sampler release];
            return vg_fail(VG_METAL_ERROR_OUT_OF_MEMORY,
                           "cannot allocate the Metal sampler handle");
        }
        vg_object_prepare(&result->base, VG_METAL_KIND_SAMPLER, device);
        result->sampler = sampler;
        vg_set_object_label(sampler, label, label_length);
        *out_sampler = (vg_metal_sampler)result;
    }
    return vg_succeed();
}

static void vg_metal_sampler_destroy_impl(vg_metal_sampler_impl *sampler) {
    if (sampler == NULL) {
        return;
    }
    if (sampler->sampler != nil) {
        [sampler->sampler release];
        sampler->sampler = nil;
    }
    vg_device_unlink(&sampler->base);
    sampler->base.alive = 0;
    sampler->base.magic = 0;
    free(sampler);
}

void vg_metal_sampler_destroy(vg_metal_sampler sampler_handle) {
    vg_metal_sampler_impl *sampler = (vg_metal_sampler_impl *)sampler_handle;
    if (!VG_ALIVE(sampler, VG_METAL_KIND_SAMPLER)) {
        return;
    }
    vg_clear_error();
    vg_metal_sampler_destroy_impl(sampler);
}

/* ------------------------------------------------------------------------- */
/* Library and pipeline                                                      */
/* ------------------------------------------------------------------------- */

static vg_metal_status vg_library_finish(vg_metal_device_impl *device,
                                         id<MTLLibrary> library,
                                         const char *label, uint32_t label_length,
                                         vg_metal_library *out_library) {
    vg_metal_library_impl *result =
        (vg_metal_library_impl *)calloc(1, sizeof(vg_metal_library_impl));
    if (result == NULL) {
        [library release];
        return vg_fail(VG_METAL_ERROR_OUT_OF_MEMORY,
                       "cannot allocate the Metal library handle");
    }
    vg_object_prepare(&result->base, VG_METAL_KIND_LIBRARY, device);
    result->library = library;
    vg_set_object_label(library, label, label_length);
    *out_library = (vg_metal_library)result;
    return vg_succeed();
}

vg_metal_status vg_metal_library_create_from_source(vg_metal_device device_handle,
                                                    const void *source, uint64_t length,
                                                    const char *label, uint32_t label_length,
                                                    vg_metal_library *out_library) {
    vg_clear_error();
    vg_metal_device_impl *device = (vg_metal_device_impl *)device_handle;
    if (!vg_device_alive(device)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "device handle is null or closed");
    }
    if (out_library == NULL) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "out_library is null");
    }
    *out_library = NULL;
    if (source == NULL) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "shader source pointer is null");
    }
    if (length == 0 || length > VG_METAL_MAX_SHADER_SOURCE_BYTES) {
        return vg_fail(VG_METAL_ERROR_LIMIT_EXCEEDED,
                       "shader source must be 1..%u bytes", VG_METAL_MAX_SHADER_SOURCE_BYTES);
    }
    if (device->object_count >= VG_METAL_MAX_DEVICE_OBJECTS) {
        return vg_fail(VG_METAL_ERROR_LIMIT_EXCEEDED,
                       "device object limit %u exceeded", VG_METAL_MAX_DEVICE_OBJECTS);
    }
    char label_buffer[VG_METAL_MAX_LABEL_BYTES];
    if (!vg_copy_label(label, label_length, label_buffer, sizeof(label_buffer), "library label")) {
        return VG_METAL_ERROR_LIMIT_EXCEEDED;
    }
    @autoreleasepool {
        NSString *text = [[NSString alloc] initWithBytes:source
                                                  length:(NSUInteger)length
                                                encoding:NSUTF8StringEncoding];
        if (text == nil) {
            return vg_fail(VG_METAL_ERROR_SHADER_INVALID,
                           "shader source is not valid UTF-8");
        }
        MTLCompileOptions *options = [[MTLCompileOptions alloc] init];
        if (@available(macOS 13.0, iOS 16.0, *)) {
            options.languageVersion = MTLLanguageVersion3_0;
        }
        NSError *error = nil;
        id<MTLLibrary> library = [device->device newLibraryWithSource:text
                                                             options:options
                                                               error:&error];
        [options release];
        [text release];
        if (library == nil) {
            char diagnostic[VG_METAL_MAX_ERROR_BYTES];
            vg_copy_ns_error(error, diagnostic, sizeof(diagnostic));
            return vg_fail(VG_METAL_ERROR_SHADER_INVALID,
                           "Metal shader compilation failed: %s", diagnostic);
        }
        return vg_library_finish(device, library, label, label_length, out_library);
    }
}

vg_metal_status vg_metal_library_create_from_bytes(vg_metal_device device_handle,
                                                   const void *bytes, uint64_t length,
                                                   const char *label, uint32_t label_length,
                                                   vg_metal_library *out_library) {
    vg_clear_error();
    vg_metal_device_impl *device = (vg_metal_device_impl *)device_handle;
    if (!vg_device_alive(device)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "device handle is null or closed");
    }
    if (out_library == NULL) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "out_library is null");
    }
    *out_library = NULL;
    if (bytes == NULL) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "metallib pointer is null");
    }
    if (length == 0 || length > VG_METAL_MAX_METALLIB_BYTES) {
        return vg_fail(VG_METAL_ERROR_LIMIT_EXCEEDED,
                       "metallib must be 1..%u bytes", VG_METAL_MAX_METALLIB_BYTES);
    }
    if (device->object_count >= VG_METAL_MAX_DEVICE_OBJECTS) {
        return vg_fail(VG_METAL_ERROR_LIMIT_EXCEEDED,
                       "device object limit %u exceeded", VG_METAL_MAX_DEVICE_OBJECTS);
    }
    char label_buffer[VG_METAL_MAX_LABEL_BYTES];
    if (!vg_copy_label(label, label_length, label_buffer, sizeof(label_buffer), "library label")) {
        return VG_METAL_ERROR_LIMIT_EXCEEDED;
    }
    @autoreleasepool {
        dispatch_data_t data = dispatch_data_create(bytes, (size_t)length, NULL,
                                                    DISPATCH_DATA_DESTRUCTOR_DEFAULT);
        if (data == NULL) {
            return vg_fail(VG_METAL_ERROR_OUT_OF_MEMORY,
                           "cannot copy the metallib bytes");
        }
        NSError *error = nil;
        id<MTLLibrary> library = [device->device newLibraryWithData:data error:&error];
        dispatch_release(data);
        if (library == nil) {
            char diagnostic[VG_METAL_MAX_ERROR_BYTES];
            vg_copy_ns_error(error, diagnostic, sizeof(diagnostic));
            return vg_fail(VG_METAL_ERROR_SHADER_INVALID,
                           "Metal metallib load failed: %s", diagnostic);
        }
        return vg_library_finish(device, library, label, label_length, out_library);
    }
}

static void vg_metal_library_destroy_impl(vg_metal_library_impl *library) {
    if (library == NULL) {
        return;
    }
    if (library->library != nil) {
        [library->library release];
        library->library = nil;
    }
    vg_device_unlink(&library->base);
    library->base.alive = 0;
    library->base.magic = 0;
    free(library);
}

void vg_metal_library_destroy(vg_metal_library library_handle) {
    vg_metal_library_impl *library = (vg_metal_library_impl *)library_handle;
    if (!VG_ALIVE(library, VG_METAL_KIND_LIBRARY)) {
        return;
    }
    vg_clear_error();
    vg_metal_library_destroy_impl(library);
}

uint32_t vg_metal_library_has_function(vg_metal_library library_handle,
                                       const char *name, uint32_t name_length) {
    vg_clear_error();
    vg_metal_library_impl *library = (vg_metal_library_impl *)library_handle;
    if (!VG_ALIVE(library, VG_METAL_KIND_LIBRARY) ||
        library->library == nil) {
        vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "library handle is null or closed");
        return 0;
    }
    char name_buffer[VG_METAL_MAX_LABEL_BYTES];
    if (!vg_copy_name(name, name_length, name_buffer, sizeof(name_buffer),
                      "shader function name")) {
        return 0;
    }
    @autoreleasepool {
        NSString *function_name = [[NSString alloc] initWithUTF8String:name_buffer];
        id<MTLFunction> function = function_name == nil
                                       ? nil
                                       : [library->library newFunctionWithName:function_name];
        [function_name release];
        if (function == nil) {
            return 0;
        }
        [function release];
        return 1;
    }
}

static vg_metal_status vg_pipeline_validate_options(
    const vg_metal_pipeline_options *options, uint32_t depth_format,
    char *diagnostic, size_t capacity) {
    if (options == NULL) {
        return VG_METAL_OK;
    }
    if (options->blend_enabled > 1 || options->write_mask > 0xFu) {
        snprintf(diagnostic, capacity, "invalid blend enable or write mask");
        return VG_METAL_ERROR_INVALID_ARGUMENT;
    }
    if (!vg_valid_blend_factor(options->source_rgb) ||
        !vg_valid_blend_factor(options->destination_rgb) ||
        !vg_valid_blend_factor(options->source_alpha) ||
        !vg_valid_blend_factor(options->destination_alpha) ||
        !vg_valid_blend_operation(options->operation_rgb) ||
        !vg_valid_blend_operation(options->operation_alpha)) {
        snprintf(diagnostic, capacity, "invalid blend factor or operation");
        return VG_METAL_ERROR_INVALID_ARGUMENT;
    }
    if (options->depth_write_enabled > 1 || !vg_valid_compare(options->depth_compare)) {
        snprintf(diagnostic, capacity, "invalid depth write or compare state");
        return VG_METAL_ERROR_INVALID_ARGUMENT;
    }
    if (depth_format == 0 && options->depth_write_enabled != 0) {
        snprintf(diagnostic, capacity, "depth write requires a depth attachment format");
        return VG_METAL_ERROR_INVALID_ARGUMENT;
    }
    if (!isfinite(options->depth_bias_constant) ||
        !isfinite(options->depth_bias_slope) ||
        !isfinite(options->depth_bias_clamp)) {
        snprintf(diagnostic, capacity, "depth bias is not finite");
        return VG_METAL_ERROR_INVALID_ARGUMENT;
    }
    return VG_METAL_OK;
}

vg_metal_status vg_metal_pipeline_create(
    vg_metal_device device_handle, vg_metal_library library_handle,
    const char *vertex_function, uint32_t vertex_function_length,
    const char *fragment_function, uint32_t fragment_function_length,
    const vg_metal_vertex_attribute *attributes, uint32_t attribute_count,
    const vg_metal_vertex_buffer_layout *buffer_layouts, uint32_t buffer_layout_count,
    const uint32_t *color_formats, uint32_t color_format_count,
    uint32_t depth_format, uint32_t sample_count,
    const vg_metal_pipeline_options *options,
    const char *label, uint32_t label_length,
    vg_metal_pipeline *out_pipeline) {
    vg_clear_error();
    vg_metal_device_impl *device = (vg_metal_device_impl *)device_handle;
    if (!vg_device_alive(device)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "device handle is null or closed");
    }
    vg_metal_library_impl *library = (vg_metal_library_impl *)library_handle;
    if (!VG_ALIVE(library, VG_METAL_KIND_LIBRARY) ||
        library->base.device != device || library->library == nil) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "library is null, closed or belongs to another device");
    }
    if (out_pipeline == NULL) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "out_pipeline is null");
    }
    *out_pipeline = NULL;
    if (color_format_count > VG_METAL_MAX_COLOR_ATTACHMENTS) {
        return vg_fail(VG_METAL_ERROR_LIMIT_EXCEEDED,
                       "color attachment count %u exceeds %u",
                       color_format_count, VG_METAL_MAX_COLOR_ATTACHMENTS);
    }
    if (attribute_count > VG_METAL_MAX_VERTEX_ATTRIBUTES) {
        return vg_fail(VG_METAL_ERROR_LIMIT_EXCEEDED,
                       "vertex attribute count %u exceeds %u",
                       attribute_count, VG_METAL_MAX_VERTEX_ATTRIBUTES);
    }
    if (buffer_layout_count > VG_METAL_MAX_VERTEX_BUFFERS) {
        return vg_fail(VG_METAL_ERROR_LIMIT_EXCEEDED,
                       "vertex buffer count %u exceeds %u",
                       buffer_layout_count, VG_METAL_MAX_VERTEX_BUFFERS);
    }
    if ((attribute_count != 0 && attributes == NULL) ||
        (buffer_layout_count != 0 && buffer_layouts == NULL) ||
        (color_format_count != 0 && color_formats == NULL)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "pipeline array pointer is null");
    }
    if (!vg_valid_sample_count(sample_count)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "invalid sample count %u",
                       sample_count);
    }
    if (![device->device supportsTextureSampleCount:(NSUInteger)sample_count]) {
        return vg_fail(VG_METAL_ERROR_UNSUPPORTED,
                       "device does not support %u samples", sample_count);
    }
    if (depth_format != 0 && !vg_is_depth_format(depth_format)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "invalid depth attachment format %u", depth_format);
    }
    for (uint32_t index = 0; index < color_format_count; index += 1) {
        if (vg_pixel_format(color_formats[index]) == MTLPixelFormatInvalid ||
            vg_is_depth_format(color_formats[index])) {
            return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                           "invalid color attachment format %u", color_formats[index]);
        }
    }
    char diagnostic[VG_METAL_MAX_ERROR_BYTES];
    vg_metal_status option_validation = vg_pipeline_validate_options(
        options, depth_format, diagnostic, sizeof(diagnostic));
    if (option_validation != VG_METAL_OK) {
        return vg_fail(option_validation, "%s", diagnostic);
    }
    char vertex_name[VG_METAL_MAX_LABEL_BYTES];
    char fragment_name[VG_METAL_MAX_LABEL_BYTES];
    if (!vg_copy_name(vertex_function, vertex_function_length, vertex_name,
                      sizeof(vertex_name), "vertex function name") ||
        !vg_copy_name(fragment_function, fragment_function_length, fragment_name,
                      sizeof(fragment_name), "fragment function name")) {
        return VG_METAL_ERROR_INVALID_ARGUMENT;
    }
    char label_buffer[VG_METAL_MAX_LABEL_BYTES];
    if (!vg_copy_label(label, label_length, label_buffer, sizeof(label_buffer),
                       "pipeline label")) {
        return VG_METAL_ERROR_LIMIT_EXCEEDED;
    }
    vg_metal_vertex_attribute copied_attributes[VG_METAL_MAX_VERTEX_ATTRIBUTES];
    vg_metal_vertex_buffer_layout copied_buffers[VG_METAL_MAX_VERTEX_BUFFERS];
    uint32_t copied_colors[VG_METAL_MAX_COLOR_ATTACHMENTS];
    uint32_t used_buffer_mask = 0;
    for (uint32_t index = 0; index < attribute_count; index += 1) {
        copied_attributes[index] = attributes[index];
        if (copied_attributes[index].location >= VG_METAL_MAX_VERTEX_ATTRIBUTES ||
            !vg_valid_vertex_format(copied_attributes[index].format)) {
            return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                           "vertex attribute %u is invalid", index);
        }
        if (copied_attributes[index].buffer_index >= buffer_layout_count) {
            return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                           "vertex attribute %u names buffer %u", index,
                           copied_attributes[index].buffer_index);
        }
        for (uint32_t other = 0; other < index; other += 1) {
            if (copied_attributes[other].location ==
                copied_attributes[index].location) {
                return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                               "duplicate vertex attribute location %u",
                               copied_attributes[index].location);
            }
        }
        uint32_t bit = 1u << copied_attributes[index].buffer_index;
        used_buffer_mask |= bit;
    }
    for (uint32_t index = 0; index < buffer_layout_count; index += 1) {
        copied_buffers[index] = buffer_layouts[index];
        if (copied_buffers[index].index >= VG_METAL_MAX_VERTEX_BUFFERS) {
            return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                           "vertex buffer index %u is invalid", copied_buffers[index].index);
        }
        if (copied_buffers[index].stride > 4096) {
            return vg_fail(VG_METAL_ERROR_LIMIT_EXCEEDED,
                           "vertex buffer stride %u exceeds 4096",
                           copied_buffers[index].stride);
        }
        if (copied_buffers[index].step_function > VG_METAL_VERTEX_STEP_INSTANCE) {
            return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                           "vertex buffer step function %u is invalid",
                           copied_buffers[index].step_function);
        }
        for (uint32_t other = 0; other < index; other += 1) {
            if (copied_buffers[other].index == copied_buffers[index].index) {
                return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                               "duplicate vertex buffer index %u",
                               copied_buffers[index].index);
            }
        }
    }
    for (uint32_t index = 0; index < attribute_count; index += 1) {
        uint32_t buffer_index = copied_attributes[index].buffer_index;
        uint32_t stride = 0;
        for (uint32_t buffer = 0; buffer < buffer_layout_count; buffer += 1) {
            if (copied_buffers[buffer].index == buffer_index) {
                stride = copied_buffers[buffer].stride;
                break;
            }
        }
        if (stride == 0 || copied_attributes[index].offset >= stride) {
            return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                           "vertex attribute %u offset is outside its stride", index);
        }
    }
    for (uint32_t index = 0; index < color_format_count; index += 1) {
        copied_colors[index] = color_formats[index];
    }
    if (device->object_count >= VG_METAL_MAX_DEVICE_OBJECTS) {
        return vg_fail(VG_METAL_ERROR_LIMIT_EXCEEDED,
                       "device object limit %u exceeded", VG_METAL_MAX_DEVICE_OBJECTS);
    }
    @autoreleasepool {
        NSString *vertex_string = [[NSString alloc] initWithUTF8String:vertex_name];
        NSString *fragment_string = [[NSString alloc] initWithUTF8String:fragment_name];
        id<MTLFunction> vertex = vertex_string == nil
                                     ? nil
                                     : [library->library newFunctionWithName:vertex_string];
        id<MTLFunction> fragment = fragment_string == nil
                                       ? nil
                                       : [library->library newFunctionWithName:fragment_string];
        [vertex_string release];
        [fragment_string release];
        if (vertex == nil) {
            [fragment release];
            return vg_fail(VG_METAL_ERROR_PIPELINE_INVALID,
                           "vertex function '%s' was not found", vertex_name);
        }
        if (fragment == nil) {
            [vertex release];
            return vg_fail(VG_METAL_ERROR_PIPELINE_INVALID,
                           "fragment function '%s' was not found", fragment_name);
        }
        if (vertex.functionType != MTLFunctionTypeVertex) {
            [fragment release];
            [vertex release];
            return vg_fail(VG_METAL_ERROR_PIPELINE_INVALID,
                           "function '%s' is not a vertex function", vertex_name);
        }
        if (fragment.functionType != MTLFunctionTypeFragment) {
            [fragment release];
            [vertex release];
            return vg_fail(VG_METAL_ERROR_PIPELINE_INVALID,
                           "function '%s' is not a fragment function", fragment_name);
        }
        MTLRenderPipelineDescriptor *descriptor = [[MTLRenderPipelineDescriptor alloc] init];
        descriptor.vertexFunction = vertex;
        descriptor.fragmentFunction = fragment;
        descriptor.sampleCount = sample_count;
        if (depth_format != 0) {
            descriptor.depthAttachmentPixelFormat = vg_pixel_format(depth_format);
            if (vg_is_stencil_format(depth_format)) {
                descriptor.stencilAttachmentPixelFormat = vg_pixel_format(depth_format);
            }
        }
        if (attribute_count != 0 || buffer_layout_count != 0) {
            MTLVertexDescriptor *vertex_descriptor = [[MTLVertexDescriptor alloc] init];
            for (uint32_t index = 0; index < attribute_count; index += 1) {
                MTLVertexAttributeDescriptor *attribute =
                    vertex_descriptor.attributes[copied_attributes[index].location];
                attribute.format = vg_vertex_format(copied_attributes[index].format);
                attribute.offset = copied_attributes[index].offset;
                attribute.bufferIndex = copied_attributes[index].buffer_index;
            }
            for (uint32_t index = 0; index < buffer_layout_count; index += 1) {
                MTLVertexBufferLayoutDescriptor *layout =
                    vertex_descriptor.layouts[copied_buffers[index].index];
                layout.stride = copied_buffers[index].stride;
                layout.stepFunction = copied_buffers[index].step_function ==
                                              VG_METAL_VERTEX_STEP_INSTANCE
                                          ? MTLVertexStepFunctionPerInstance
                                          : MTLVertexStepFunctionPerVertex;
                layout.stepRate = 1;
            }
            descriptor.vertexDescriptor = vertex_descriptor;
            [vertex_descriptor release];
        }
        for (uint32_t index = 0; index < color_format_count; index += 1) {
            MTLRenderPipelineColorAttachmentDescriptor *attachment =
                descriptor.colorAttachments[index];
            attachment.pixelFormat = vg_pixel_format(copied_colors[index]);
            if (options != NULL && options->blend_enabled != 0) {
                attachment.blendingEnabled = YES;
                attachment.sourceRGBBlendFactor = vg_blend_factor(options->source_rgb);
                attachment.destinationRGBBlendFactor =
                    vg_blend_factor(options->destination_rgb);
                attachment.rgbBlendOperation = vg_blend_operation(options->operation_rgb);
                attachment.sourceAlphaBlendFactor = vg_blend_factor(options->source_alpha);
                attachment.destinationAlphaBlendFactor =
                    vg_blend_factor(options->destination_alpha);
                attachment.alphaBlendOperation = vg_blend_operation(options->operation_alpha);
            } else {
                attachment.blendingEnabled = NO;
            }
            attachment.writeMask = options == NULL
                                       ? MTLColorWriteMaskAll
                                       : vg_color_write_mask(options->write_mask);
        }
        NSError *error = nil;
        id<MTLRenderPipelineState> pipeline =
            [device->device newRenderPipelineStateWithDescriptor:descriptor error:&error];
        [descriptor release];
        [vertex release];
        [fragment release];
        if (pipeline == nil) {
            char metal_error[VG_METAL_MAX_ERROR_BYTES];
            vg_copy_ns_error(error, metal_error, sizeof(metal_error));
            return vg_fail(VG_METAL_ERROR_PIPELINE_INVALID,
                           "Metal pipeline creation failed: %s", metal_error);
        }
        id<MTLDepthStencilState> depth_stencil = nil;
        if (depth_format != 0) {
            MTLDepthStencilDescriptor *depth_descriptor =
                [[MTLDepthStencilDescriptor alloc] init];
            depth_descriptor.depthCompareFunction =
                options == NULL ? MTLCompareFunctionAlways
                                : vg_compare_function(options->depth_compare);
            depth_descriptor.depthWriteEnabled =
                options != NULL && options->depth_write_enabled != 0;
            depth_stencil = [device->device newDepthStencilStateWithDescriptor:depth_descriptor];
            [depth_descriptor release];
            if (depth_stencil == nil) {
                [pipeline release];
                return vg_fail(VG_METAL_ERROR_PIPELINE_INVALID,
                               "Metal depth-stencil state creation failed");
            }
        }
        vg_metal_pipeline_impl *result =
            (vg_metal_pipeline_impl *)calloc(1, sizeof(vg_metal_pipeline_impl));
        if (result == NULL) {
            [depth_stencil release];
            [pipeline release];
            return vg_fail(VG_METAL_ERROR_OUT_OF_MEMORY,
                           "cannot allocate the Metal pipeline handle");
        }
        vg_object_prepare(&result->base, VG_METAL_KIND_PIPELINE, device);
        result->pipeline = pipeline;
        result->depth_stencil = depth_stencil;
        result->color_count = color_format_count;
        for (uint32_t index = 0; index < color_format_count; index += 1) {
            result->color_formats[index] = copied_colors[index];
        }
        result->depth_format = depth_format;
        result->sample_count = sample_count;
        if (options != NULL &&
            (options->depth_bias_constant != 0.0f ||
             options->depth_bias_slope != 0.0f ||
             options->depth_bias_clamp != 0.0f)) {
            result->has_depth_bias = 1;
            result->depth_bias_constant = options->depth_bias_constant;
            result->depth_bias_slope = options->depth_bias_slope;
            result->depth_bias_clamp = options->depth_bias_clamp;
        }
        vg_set_object_label(pipeline, label, label_length);
        *out_pipeline = (vg_metal_pipeline)result;
        (void)used_buffer_mask;
    }
    return vg_succeed();
}

static void vg_metal_pipeline_destroy_impl(vg_metal_pipeline_impl *pipeline) {
    if (pipeline == NULL) {
        return;
    }
    if (pipeline->depth_stencil != nil) {
        [pipeline->depth_stencil release];
        pipeline->depth_stencil = nil;
    }
    if (pipeline->pipeline != nil) {
        [pipeline->pipeline release];
        pipeline->pipeline = nil;
    }
    vg_device_unlink(&pipeline->base);
    pipeline->base.alive = 0;
    pipeline->base.magic = 0;
    free(pipeline);
}

void vg_metal_pipeline_destroy(vg_metal_pipeline pipeline_handle) {
    vg_metal_pipeline_impl *pipeline = (vg_metal_pipeline_impl *)pipeline_handle;
    if (!VG_ALIVE(pipeline, VG_METAL_KIND_PIPELINE)) {
        return;
    }
    vg_clear_error();
    vg_metal_pipeline_destroy_impl(pipeline);
}

void vg_metal_pipeline_set_label(vg_metal_pipeline pipeline_handle, const char *label,
                                 uint32_t label_length) {
    vg_metal_pipeline_impl *pipeline = (vg_metal_pipeline_impl *)pipeline_handle;
    if (!vg_validate_pipeline(pipeline, "pipeline")) {
        return;
    }
    vg_clear_error();
    char label_buffer[VG_METAL_MAX_LABEL_BYTES];
    if (!vg_copy_label(label, label_length, label_buffer, sizeof(label_buffer),
                       "pipeline label")) {
        return;
    }
    vg_set_object_label(pipeline->pipeline, label, label_length);
}

static vg_metal_status vg_compute_pipeline_finish(
    vg_metal_device_impl *device, id<MTLComputePipelineState> pipeline,
    const char *label, uint32_t label_length, vg_metal_compute_pipeline *out_pipeline) {
    vg_metal_compute_pipeline_impl *result =
        (vg_metal_compute_pipeline_impl *)calloc(1, sizeof(vg_metal_compute_pipeline_impl));
    if (result == NULL) {
        [pipeline release];
        return vg_fail(VG_METAL_ERROR_OUT_OF_MEMORY,
                       "cannot allocate the Metal compute pipeline handle");
    }
    vg_object_prepare(&result->base, VG_METAL_KIND_COMPUTE_PIPELINE, device);
    result->pipeline = pipeline;
    result->thread_execution_width = (uint32_t)pipeline.threadExecutionWidth;
    result->max_total_threads = (uint32_t)pipeline.maxTotalThreadsPerThreadgroup;
    vg_set_object_label(pipeline, label, label_length);
    *out_pipeline = (vg_metal_compute_pipeline)result;
    return vg_succeed();
}

vg_metal_status vg_metal_compute_pipeline_create(
    vg_metal_device device_handle, vg_metal_library library_handle,
    const char *function, uint32_t function_length, const char *label,
    uint32_t label_length, vg_metal_compute_pipeline *out_pipeline) {
    vg_clear_error();
    vg_metal_device_impl *device = (vg_metal_device_impl *)device_handle;
    if (!vg_device_alive(device)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "device handle is null or closed");
    }
    vg_metal_library_impl *library = (vg_metal_library_impl *)library_handle;
    if (!VG_ALIVE(library, VG_METAL_KIND_LIBRARY) ||
        library->base.device != device || library->library == nil) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "library is null, closed or belongs to another device");
    }
    if (out_pipeline == NULL) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "out_pipeline is null");
    }
    *out_pipeline = NULL;
    char function_name[VG_METAL_MAX_LABEL_BYTES];
    if (!vg_copy_name(function, function_length, function_name,
                      sizeof(function_name), "compute function name")) {
        return VG_METAL_ERROR_INVALID_ARGUMENT;
    }
    char label_buffer[VG_METAL_MAX_LABEL_BYTES];
    if (!vg_copy_label(label, label_length, label_buffer, sizeof(label_buffer),
                       "compute pipeline label")) {
        return VG_METAL_ERROR_LIMIT_EXCEEDED;
    }
    if (device->object_count >= VG_METAL_MAX_DEVICE_OBJECTS) {
        return vg_fail(VG_METAL_ERROR_LIMIT_EXCEEDED,
                       "device object limit %u exceeded", VG_METAL_MAX_DEVICE_OBJECTS);
    }
    @autoreleasepool {
        NSString *name = [[NSString alloc] initWithUTF8String:function_name];
        id<MTLFunction> metal_function =
            name == nil ? nil : [library->library newFunctionWithName:name];
        [name release];
        if (metal_function == nil) {
            return vg_fail(VG_METAL_ERROR_PIPELINE_INVALID,
                           "compute function '%s' was not found", function_name);
        }
        if (metal_function.functionType != MTLFunctionTypeKernel) {
            [metal_function release];
            return vg_fail(VG_METAL_ERROR_PIPELINE_INVALID,
                           "function '%s' is not a compute kernel", function_name);
        }
        NSError *error = nil;
        id<MTLComputePipelineState> pipeline =
            [device->device newComputePipelineStateWithFunction:metal_function
                                                          error:&error];
        [metal_function release];
        if (pipeline == nil) {
            char diagnostic[VG_METAL_MAX_ERROR_BYTES];
            vg_copy_ns_error(error, diagnostic, sizeof(diagnostic));
            return vg_fail(VG_METAL_ERROR_PIPELINE_INVALID,
                           "Metal compute pipeline creation failed: %s", diagnostic);
        }
        return vg_compute_pipeline_finish(device, pipeline, label, label_length,
                                          out_pipeline);
    }
}

static void vg_metal_compute_pipeline_destroy_impl(
    vg_metal_compute_pipeline_impl *pipeline) {
    if (pipeline == NULL) {
        return;
    }
    if (pipeline->pipeline != nil) {
        [pipeline->pipeline release];
        pipeline->pipeline = nil;
    }
    vg_device_unlink(&pipeline->base);
    pipeline->base.alive = 0;
    pipeline->base.magic = 0;
    free(pipeline);
}

void vg_metal_compute_pipeline_destroy(vg_metal_compute_pipeline pipeline_handle) {
    vg_metal_compute_pipeline_impl *pipeline = (vg_metal_compute_pipeline_impl *)pipeline_handle;
    if (!VG_ALIVE(pipeline, VG_METAL_KIND_COMPUTE_PIPELINE)) {
        return;
    }
    vg_clear_error();
    vg_metal_compute_pipeline_destroy_impl(pipeline);
}

uint32_t vg_metal_compute_pipeline_thread_execution_width(
    vg_metal_compute_pipeline pipeline_handle) {
    vg_metal_compute_pipeline_impl *pipeline = (vg_metal_compute_pipeline_impl *)pipeline_handle;
    return VG_ALIVE(pipeline, VG_METAL_KIND_COMPUTE_PIPELINE)
               ? pipeline->thread_execution_width
               : 0;
}

uint32_t vg_metal_compute_pipeline_max_threads(
    vg_metal_compute_pipeline pipeline_handle) {
    vg_metal_compute_pipeline_impl *pipeline = (vg_metal_compute_pipeline_impl *)pipeline_handle;
    return VG_ALIVE(pipeline, VG_METAL_KIND_COMPUTE_PIPELINE)
               ? pipeline->max_total_threads
               : 0;
}

/* ------------------------------------------------------------------------- */
/* Render pass                                                               */
/* ------------------------------------------------------------------------- */

vg_metal_status vg_metal_render_pass_create(vg_metal_device device_handle,
                                            const char *label, uint32_t label_length,
                                            vg_metal_render_pass *out_pass) {
    vg_clear_error();
    vg_metal_device_impl *device = (vg_metal_device_impl *)device_handle;
    if (!vg_device_alive(device)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "device handle is null or closed");
    }
    if (out_pass == NULL) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "out_pass is null");
    }
    *out_pass = NULL;
    if (device->object_count >= VG_METAL_MAX_DEVICE_OBJECTS) {
        return vg_fail(VG_METAL_ERROR_LIMIT_EXCEEDED,
                       "device object limit %u exceeded", VG_METAL_MAX_DEVICE_OBJECTS);
    }
    char label_buffer[VG_METAL_MAX_LABEL_BYTES];
    if (!vg_copy_label(label, label_length, label_buffer, sizeof(label_buffer),
                       "render pass label")) {
        return VG_METAL_ERROR_LIMIT_EXCEEDED;
    }
    vg_metal_render_pass_impl *pass =
        (vg_metal_render_pass_impl *)calloc(1, sizeof(vg_metal_render_pass_impl));
    if (pass == NULL) {
        return vg_fail(VG_METAL_ERROR_OUT_OF_MEMORY,
                       "cannot allocate the render pass handle");
    }
    vg_object_prepare(&pass->base, VG_METAL_KIND_RENDER_PASS, device);
    *out_pass = (vg_metal_render_pass)pass;
    return vg_succeed();
}

static void vg_metal_render_pass_destroy_impl(vg_metal_render_pass_impl *pass) {
    if (pass == NULL) {
        return;
    }
    vg_device_unlink(&pass->base);
    pass->base.alive = 0;
    pass->base.magic = 0;
    free(pass);
}

static uint32_t vg_render_pass_sample_count(vg_metal_render_pass_impl *pass) {
    for (uint32_t index = 0; index < pass->color_count; index += 1) {
        if (pass->colors[index].set != 0 && pass->colors[index].texture != NULL) {
            return pass->colors[index].texture->sample_count;
        }
    }
    if (pass->depth_set != 0 && pass->depth != NULL) {
        return pass->depth->sample_count;
    }
    if (pass->stencil_set != 0 && pass->stencil != NULL) {
        return pass->stencil->sample_count;
    }
    return 0;
}

void vg_metal_render_pass_destroy(vg_metal_render_pass pass_handle) {
    vg_metal_render_pass_impl *pass = (vg_metal_render_pass_impl *)pass_handle;
    if (!VG_ALIVE(pass, VG_METAL_KIND_RENDER_PASS)) {
        return;
    }
    vg_clear_error();
    vg_metal_render_pass_destroy_impl(pass);
}

void vg_metal_render_pass_set_label(vg_metal_render_pass pass_handle,
                                    const char *label, uint32_t label_length) {
    vg_metal_render_pass_impl *pass = (vg_metal_render_pass_impl *)pass_handle;
    if (!VG_ALIVE(pass, VG_METAL_KIND_RENDER_PASS)) {
        vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "render pass handle is null or closed");
        return;
    }
    vg_clear_error();
    char label_buffer[VG_METAL_MAX_LABEL_BYTES];
    if (!vg_copy_label(label, label_length, label_buffer, sizeof(label_buffer),
                       "render pass label")) {
        return;
    }
}

vg_metal_status vg_metal_render_pass_set_color(vg_metal_render_pass pass_handle,
                                               uint32_t index, vg_metal_texture texture_handle,
                                               uint32_t load_action, uint32_t store_action,
                                               float red, float green, float blue,
                                               float alpha) {
    vg_clear_error();
    vg_metal_render_pass_impl *pass = (vg_metal_render_pass_impl *)pass_handle;
    if (!VG_ALIVE(pass, VG_METAL_KIND_RENDER_PASS)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "render pass handle is null or closed");
    }
    if (index >= VG_METAL_MAX_COLOR_ATTACHMENTS) {
        return vg_fail(VG_METAL_ERROR_LIMIT_EXCEEDED,
                       "color attachment index %u exceeds %u", index,
                       VG_METAL_MAX_COLOR_ATTACHMENTS - 1);
    }
    vg_metal_texture_impl *texture = (vg_metal_texture_impl *)texture_handle;
    if (!vg_validate_texture(texture, "color attachment")) {
        return VG_METAL_ERROR_INVALID_ARGUMENT;
    }
    if (texture->base.device != pass->base.device) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "color attachment belongs to another device");
    }
    if ((texture->usage & VG_METAL_TEXTURE_USAGE_RENDER_TARGET) == 0 ||
        vg_is_depth_format(texture->format)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "texture is not a color render target");
    }
    if (!vg_valid_load_action(load_action) || !vg_valid_store_action(store_action)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "invalid color load/store action");
    }
    if (!isfinite(red) || !isfinite(green) || !isfinite(blue) || !isfinite(alpha)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "clear color is not finite");
    }
    uint32_t existing_samples = vg_render_pass_sample_count(pass);
    if (existing_samples != 0 && texture->sample_count != existing_samples) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "color attachments have different sample counts");
    }    vg_metal_color_attachment *attachment = &pass->colors[index];
    attachment->texture = texture;
    attachment->set = 1;
    attachment->load_action = load_action;
    attachment->store_action = store_action;
    attachment->clear_color[0] = red;
    attachment->clear_color[1] = green;
    attachment->clear_color[2] = blue;
    attachment->clear_color[3] = alpha;
    if (index + 1 > pass->color_count) {
        pass->color_count = index + 1;
    }
    return vg_succeed();
}

vg_metal_status vg_metal_render_pass_set_depth(vg_metal_render_pass pass_handle,
                                               vg_metal_texture texture_handle,
                                               uint32_t load_action, uint32_t store_action,
                                               float clear_depth) {
    vg_clear_error();
    vg_metal_render_pass_impl *pass = (vg_metal_render_pass_impl *)pass_handle;
    if (!VG_ALIVE(pass, VG_METAL_KIND_RENDER_PASS)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "render pass handle is null or closed");
    }
    vg_metal_texture_impl *texture = (vg_metal_texture_impl *)texture_handle;
    if (!vg_validate_texture(texture, "depth attachment")) {
        return VG_METAL_ERROR_INVALID_ARGUMENT;
    }
    if (texture->base.device != pass->base.device) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "depth attachment belongs to another device");
    }
    if (!vg_is_depth_format(texture->format) ||
        (texture->usage & VG_METAL_TEXTURE_USAGE_DEPTH_STENCIL) == 0) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "texture is not a depth attachment");
    }
    if (!vg_valid_load_action(load_action) || !vg_valid_store_action(store_action)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "invalid depth load/store action");
    }
    if (!isfinite(clear_depth)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "clear depth is not finite");
    }
    uint32_t existing_samples = vg_render_pass_sample_count(pass);
    if (existing_samples != 0 && texture->sample_count != existing_samples) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "depth and color attachments have different sample counts");
    }
    pass->depth = texture;
    pass->depth_set = 1;
    pass->depth_load_action = load_action;
    pass->depth_store_action = store_action;
    pass->depth_clear = clear_depth;
    return vg_succeed();
}

vg_metal_status vg_metal_render_pass_set_stencil(vg_metal_render_pass pass_handle,
                                                 vg_metal_texture texture_handle,
                                                 uint32_t load_action, uint32_t store_action,
                                                 uint32_t clear_stencil) {
    vg_clear_error();
    vg_metal_render_pass_impl *pass = (vg_metal_render_pass_impl *)pass_handle;
    if (!VG_ALIVE(pass, VG_METAL_KIND_RENDER_PASS)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "render pass handle is null or closed");
    }
    vg_metal_texture_impl *texture = (vg_metal_texture_impl *)texture_handle;
    if (!vg_validate_texture(texture, "stencil attachment")) {
        return VG_METAL_ERROR_INVALID_ARGUMENT;
    }
    if (texture->base.device != pass->base.device) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "stencil attachment belongs to another device");
    }
    if (!vg_is_stencil_format(texture->format)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "texture has no stencil component");
    }
    if (!vg_valid_load_action(load_action) || !vg_valid_store_action(store_action)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "invalid stencil load/store action");
    }
    if (clear_stencil > 255) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "clear stencil %u exceeds 255", clear_stencil);
    }
    uint32_t existing_samples = vg_render_pass_sample_count(pass);
    if (existing_samples != 0 && texture->sample_count != existing_samples) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "stencil and color attachments have different sample counts");
    }
    pass->stencil = texture;
    pass->stencil_set = 1;
    pass->stencil_load_action = load_action;
    pass->stencil_store_action = store_action;
    pass->stencil_clear = clear_stencil;
    return vg_succeed();
}

/* ------------------------------------------------------------------------- */
/* Command buffer                                                            */
/* ------------------------------------------------------------------------- */

static vg_metal_status vg_command_require_encoder(vg_metal_command_buffer_impl *command) {
    if (command->encoder == nil) {
        return vg_fail(VG_METAL_ERROR_INVALID_STATE,
                       "no render pass is active on this command buffer");
    }
    return VG_METAL_OK;
}

static MTLRenderPassDescriptor *vg_command_render_pass_descriptor(
    vg_metal_command_buffer_impl *command, vg_metal_render_pass_impl *pass,
    char *diagnostic, size_t capacity) {
    if (pass->color_count == 0 && pass->depth_set == 0 && pass->stencil_set == 0) {
        snprintf(diagnostic, capacity, "render pass has no attachments");
        return nil;
    }
    uint32_t sample_count = 0;
    for (uint32_t index = 0; index < pass->color_count; index += 1) {
        vg_metal_color_attachment *attachment = &pass->colors[index];
        if (attachment->set == 0 || attachment->texture == NULL ||
            !vg_object_alive(&attachment->texture->base, VG_METAL_KIND_TEXTURE) ||
            attachment->texture->valid == 0 ||
            attachment->texture->texture == nil) {
            snprintf(diagnostic, capacity, "color attachment %u is not set or is stale",
                     index);
            return nil;
        }
        if (attachment->texture->sample_count == 0) {
            snprintf(diagnostic, capacity, "color attachment %u has no samples", index);
            return nil;
        }
        if (sample_count == 0) {
            sample_count = attachment->texture->sample_count;
        } else if (sample_count != attachment->texture->sample_count) {
            snprintf(diagnostic, capacity, "color attachments have different sample counts");
            return nil;
        }
    }
    if (pass->depth_set != 0) {
        vg_metal_texture_impl *depth = pass->depth;
        if (depth == NULL ||
            !VG_ALIVE(depth, VG_METAL_KIND_TEXTURE) ||
            depth->valid == 0 || depth->texture == nil) {
            snprintf(diagnostic, capacity, "depth attachment is stale");
            return nil;
        }
        if (sample_count != 0 && depth->sample_count != sample_count) {
            snprintf(diagnostic, capacity, "depth and color attachments have different sample counts");
            return nil;
        }
        sample_count = depth->sample_count;
    }
    if (pass->stencil_set != 0) {
        vg_metal_texture_impl *stencil = pass->stencil;
        if (stencil == NULL ||
            !VG_ALIVE(stencil, VG_METAL_KIND_TEXTURE) ||
            stencil->valid == 0 || stencil->texture == nil) {
            snprintf(diagnostic, capacity, "stencil attachment is stale");
            return nil;
        }
        if (sample_count != 0 && stencil->sample_count != sample_count) {
            snprintf(diagnostic, capacity, "stencil and color attachments have different sample counts");
            return nil;
        }
    }
    MTLRenderPassDescriptor *descriptor = [[MTLRenderPassDescriptor alloc] init];
    for (uint32_t index = 0; index < pass->color_count; index += 1) {
        vg_metal_color_attachment *attachment = &pass->colors[index];
        MTLRenderPassColorAttachmentDescriptor *color =
            descriptor.colorAttachments[index];
        color.texture = attachment->texture->texture;
        color.loadAction = attachment->load_action == VG_METAL_LOAD_ACTION_CLEAR
                               ? MTLLoadActionClear
                               : attachment->load_action == VG_METAL_LOAD_ACTION_LOAD
                                     ? MTLLoadActionLoad
                                     : MTLLoadActionDontCare;
        color.storeAction = attachment->store_action == VG_METAL_STORE_ACTION_STORE
                                ? MTLStoreActionStore
                                : MTLStoreActionDontCare;
        if (attachment->load_action == VG_METAL_LOAD_ACTION_CLEAR) {
            color.clearColor = MTLClearColorMake(
                attachment->clear_color[0], attachment->clear_color[1],
                attachment->clear_color[2], attachment->clear_color[3]);
        }
        vg_retain_resource(command, attachment->texture->texture);
    }
    if (pass->depth_set != 0) {
        descriptor.depthAttachment.texture = pass->depth->texture;
        descriptor.depthAttachment.loadAction =
            pass->depth_load_action == VG_METAL_LOAD_ACTION_CLEAR
                ? MTLLoadActionClear
                : pass->depth_load_action == VG_METAL_LOAD_ACTION_LOAD
                      ? MTLLoadActionLoad
                      : MTLLoadActionDontCare;
        descriptor.depthAttachment.storeAction =
            pass->depth_store_action == VG_METAL_STORE_ACTION_STORE
                ? MTLStoreActionStore
                : MTLStoreActionDontCare;
        descriptor.depthAttachment.clearDepth = pass->depth_clear;
        vg_retain_resource(command, pass->depth->texture);
    }
    if (pass->stencil_set != 0) {
        descriptor.stencilAttachment.texture = pass->stencil->texture;
        descriptor.stencilAttachment.loadAction =
            pass->stencil_load_action == VG_METAL_LOAD_ACTION_CLEAR
                ? MTLLoadActionClear
                : pass->stencil_load_action == VG_METAL_LOAD_ACTION_LOAD
                      ? MTLLoadActionLoad
                      : MTLLoadActionDontCare;
        descriptor.stencilAttachment.storeAction =
            pass->stencil_store_action == VG_METAL_STORE_ACTION_STORE
                ? MTLStoreActionStore
                : MTLStoreActionDontCare;
        descriptor.stencilAttachment.clearStencil = pass->stencil_clear;
        vg_retain_resource(command, pass->stencil->texture);
    }
    return descriptor;
}

vg_metal_status vg_metal_command_buffer_create(vg_metal_queue queue_handle,
                                               const char *label, uint32_t label_length,
                                               vg_metal_command_buffer *out_buffer) {
    vg_clear_error();
    vg_metal_queue_impl *queue = (vg_metal_queue_impl *)queue_handle;
    if (!vg_validate_queue(queue, "queue")) {
        return VG_METAL_ERROR_INVALID_ARGUMENT;
    }
    if (out_buffer == NULL) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "out_buffer is null");
    }
    *out_buffer = NULL;
    if (queue->active_command_buffers >= VG_METAL_MAX_COMMAND_BUFFERS_PER_QUEUE) {
        return vg_fail(VG_METAL_ERROR_LIMIT_EXCEEDED,
                       "queue already owns %u command buffers",
                       queue->active_command_buffers);
    }
    char label_buffer[VG_METAL_MAX_LABEL_BYTES];
    if (!vg_copy_label(label, label_length, label_buffer, sizeof(label_buffer),
                       "command buffer label")) {
        return VG_METAL_ERROR_LIMIT_EXCEEDED;
    }
    @autoreleasepool {
        id<MTLCommandBuffer> command_buffer = [queue->queue commandBuffer];
        if (command_buffer == nil) {
            return vg_fail(VG_METAL_ERROR_OUT_OF_MEMORY,
                           "Metal could not create a command buffer");
        }
        vg_metal_command_buffer_impl *result =
            (vg_metal_command_buffer_impl *)calloc(1, sizeof(vg_metal_command_buffer_impl));
        if (result == NULL) {
            return vg_fail(VG_METAL_ERROR_OUT_OF_MEMORY,
                           "cannot allocate the command buffer handle");
        }
        /* The queue is not retained as an ObjC object: its wrapper must outlive
           the command buffer, and the active count enforces that contract. */
        vg_object_prepare(&result->base, VG_METAL_KIND_COMMAND_BUFFER,
                          queue->base.device);
        result->command_buffer = [command_buffer retain];
        result->queue = queue;
        result->encoder = nil;
        result->compute_encoder = nil;
        result->compute_pipeline = NULL;
        result->in_compute = 0;
        result->render_pass = NULL;
        result->pipeline = NULL;
        result->in_pass = 0;
        result->pass_color_count = 0;
        for (uint32_t index = 0; index < VG_METAL_MAX_COLOR_ATTACHMENTS; index += 1) {
            result->pass_color_formats[index] = 0;
        }
        result->pass_sample_count = 0;
        result->pass_depth_format = 0;
        result->committed = 0;
        result->waited = 0;
        result->debug_depth = 0;
        result->retained_count = 0;
        result->retain_overflow = 0;
        result->error_text[0] = '\0';
        queue->active_command_buffers += 1;
        vg_set_object_label(command_buffer, label, label_length);
        *out_buffer = (vg_metal_command_buffer)result;
    }
    return vg_succeed();
}

static void vg_metal_command_buffer_destroy_impl(vg_metal_command_buffer_impl *command) {
    if (command == NULL) {
        return;
    }
    if (command->encoder != nil) {
        [command->encoder endEncoding];
        [command->encoder release];
        command->encoder = nil;
    }
    if (command->compute_encoder != nil) {
        [command->compute_encoder endEncoding];
        [command->compute_encoder release];
        command->compute_encoder = nil;
    }
    if (command->committed != 0 && command->waited == 0 &&
        command->command_buffer != nil) {
        [command->command_buffer waitUntilCompleted];
        command->waited = 1;
    }
    for (uint32_t index = 0; index < command->retained_count; index += 1) {
        [command->retained[index] release];
        command->retained[index] = nil;
    }
    command->retained_count = 0;
    if (command->command_buffer != nil) {
        [command->command_buffer release];
        command->command_buffer = nil;
    }
    if (command->queue != NULL && command->queue->active_command_buffers > 0) {
        command->queue->active_command_buffers -= 1;
    }
    command->queue = NULL;
    command->render_pass = NULL;
    command->pipeline = NULL;
    command->in_pass = 0;
    vg_device_unlink(&command->base);
    command->base.alive = 0;
    command->base.magic = 0;
    free(command);
}

void vg_metal_command_buffer_destroy(vg_metal_command_buffer buffer_handle) {
    vg_metal_command_buffer_impl *command = (vg_metal_command_buffer_impl *)buffer_handle;
    if (!VG_ALIVE(command, VG_METAL_KIND_COMMAND_BUFFER)) {
        return;
    }
    vg_clear_error();
    vg_metal_command_buffer_destroy_impl(command);
}

void vg_metal_command_buffer_set_label(vg_metal_command_buffer buffer_handle,
                                       const char *label, uint32_t label_length) {
    vg_metal_command_buffer_impl *command = (vg_metal_command_buffer_impl *)buffer_handle;
    if (!VG_ALIVE(command, VG_METAL_KIND_COMMAND_BUFFER)) {
        vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                "command buffer handle is null or closed");
        return;
    }
    vg_clear_error();
    char label_buffer[VG_METAL_MAX_LABEL_BYTES];
    if (!vg_copy_label(label, label_length, label_buffer, sizeof(label_buffer),
                       "command buffer label")) {
        return;
    }
    vg_set_object_label(command->command_buffer, label, label_length);
}

vg_metal_status vg_metal_command_buffer_begin_render_pass(
    vg_metal_command_buffer buffer_handle, vg_metal_render_pass pass_handle) {
    vg_clear_error();
    vg_metal_command_buffer_impl *command = (vg_metal_command_buffer_impl *)buffer_handle;
    if (!VG_ALIVE(command, VG_METAL_KIND_COMMAND_BUFFER) ||
        command->command_buffer == nil) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "command buffer handle is null or closed");
    }
    if (command->committed != 0) {
        return vg_fail(VG_METAL_ERROR_INVALID_STATE, "command buffer is already committed");
    }
    if (command->compute_encoder != nil || command->in_compute != 0) {
        return vg_fail(VG_METAL_ERROR_INVALID_STATE, "a compute pass is already active");
    }
    if (command->encoder != nil || command->in_pass != 0) {
        return vg_fail(VG_METAL_ERROR_INVALID_STATE, "a render pass is already active");
    }
    vg_metal_render_pass_impl *pass = (vg_metal_render_pass_impl *)pass_handle;
    if (!VG_ALIVE(pass, VG_METAL_KIND_RENDER_PASS) ||
        pass->base.device != command->base.device) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "render pass is null, closed or belongs to another device");
    }
    char diagnostic[VG_METAL_MAX_ERROR_BYTES];
    diagnostic[0] = '\0';
    @autoreleasepool {
        MTLRenderPassDescriptor *descriptor = vg_command_render_pass_descriptor(
            command, pass, diagnostic, sizeof(diagnostic));
        if (descriptor == nil) {
            return vg_fail(VG_METAL_ERROR_INVALID_STATE, "%s",
                           diagnostic[0] == '\0' ? "render pass is incomplete" : diagnostic);
        }
        id<MTLRenderCommandEncoder> encoder =
            [command->command_buffer renderCommandEncoderWithDescriptor:descriptor];
        [descriptor release];
        if (encoder == nil) {
            return vg_fail(VG_METAL_ERROR_INTERNAL,
                           "Metal could not create the render command encoder");
        }
        command->encoder = [encoder retain];
        command->render_pass = pass;
        command->pipeline = NULL;
        command->in_pass = 1;
        command->pass_color_count = pass->color_count;
        for (uint32_t index = 0; index < pass->color_count; index += 1) {
            command->pass_color_formats[index] = pass->colors[index].texture->format;
        }
        command->pass_sample_count = vg_render_pass_sample_count(pass);
        command->pass_depth_format = pass->depth_set != 0 ? pass->depth->format : 0;
        /* Render pass wrappers are not ObjC objects. The pass must outlive the
           command buffer by contract; attachment textures are retained above. */
    }
    return vg_succeed();
}

vg_metal_status vg_metal_command_buffer_end_render_pass(
    vg_metal_command_buffer buffer_handle) {
    vg_clear_error();
    vg_metal_command_buffer_impl *command = (vg_metal_command_buffer_impl *)buffer_handle;
    if (!VG_ALIVE(command, VG_METAL_KIND_COMMAND_BUFFER)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "command buffer handle is null or closed");
    }
    if (command->encoder == nil || command->in_pass == 0) {
        return vg_fail(VG_METAL_ERROR_INVALID_STATE, "no render pass is active");
    }
    @autoreleasepool {
        [command->encoder endEncoding];
        [command->encoder release];
        command->encoder = nil;
    }
    command->render_pass = NULL;
    command->pipeline = NULL;
    command->in_pass = 0;
    command->pass_color_count = 0;
    for (uint32_t index = 0; index < VG_METAL_MAX_COLOR_ATTACHMENTS; index += 1) {
        command->pass_color_formats[index] = 0;
    }
    command->pass_sample_count = 0;
    command->pass_depth_format = 0;
    return vg_succeed();
}

vg_metal_status vg_metal_command_buffer_begin_compute_pass(
    vg_metal_command_buffer buffer_handle) {
    vg_clear_error();
    vg_metal_command_buffer_impl *command = (vg_metal_command_buffer_impl *)buffer_handle;
    if (!VG_ALIVE(command, VG_METAL_KIND_COMMAND_BUFFER) ||
        command->command_buffer == nil) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "command buffer handle is null or closed");
    }
    if (command->committed != 0) {
        return vg_fail(VG_METAL_ERROR_INVALID_STATE, "command buffer is already committed");
    }
    if (command->encoder != nil || command->in_pass != 0) {
        return vg_fail(VG_METAL_ERROR_INVALID_STATE, "a render pass is already active");
    }
    if (command->compute_encoder != nil || command->in_compute != 0) {
        return vg_fail(VG_METAL_ERROR_INVALID_STATE, "a compute pass is already active");
    }
    @autoreleasepool {
        id<MTLComputeCommandEncoder> encoder =
            [command->command_buffer computeCommandEncoder];
        if (encoder == nil) {
            return vg_fail(VG_METAL_ERROR_INTERNAL,
                           "Metal could not create the compute command encoder");
        }
        command->compute_encoder = [encoder retain];
        command->compute_pipeline = NULL;
        command->in_compute = 1;
    }
    return vg_succeed();
}

vg_metal_status vg_metal_command_buffer_end_compute_pass(
    vg_metal_command_buffer buffer_handle) {
    vg_clear_error();
    vg_metal_command_buffer_impl *command = (vg_metal_command_buffer_impl *)buffer_handle;
    if (!VG_ALIVE(command, VG_METAL_KIND_COMMAND_BUFFER)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "command buffer handle is null or closed");
    }
    if (command->compute_encoder == nil || command->in_compute == 0) {
        return vg_fail(VG_METAL_ERROR_INVALID_STATE, "no compute pass is active");
    }
    @autoreleasepool {
        [command->compute_encoder endEncoding];
        [command->compute_encoder release];
        command->compute_encoder = nil;
    }
    command->compute_pipeline = NULL;
    command->in_compute = 0;
    return vg_succeed();
}

static vg_metal_status vg_command_require_compute_encoder(
    vg_metal_command_buffer_impl *command) {
    if (command->compute_encoder == nil || command->in_compute == 0) {
        return vg_fail(VG_METAL_ERROR_INVALID_STATE,
                       "no compute pass is active on this command buffer");
    }
    return VG_METAL_OK;
}

vg_metal_status vg_metal_command_buffer_set_compute_pipeline(
    vg_metal_command_buffer buffer_handle,
    vg_metal_compute_pipeline pipeline_handle) {
    vg_clear_error();
    vg_metal_command_buffer_impl *command = (vg_metal_command_buffer_impl *)buffer_handle;
    if (!VG_ALIVE(command, VG_METAL_KIND_COMMAND_BUFFER)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "command buffer handle is null or closed");
    }
    vg_metal_status state = vg_command_require_compute_encoder(command);
    if (state != VG_METAL_OK) {
        return state;
    }
    vg_metal_compute_pipeline_impl *pipeline =
        (vg_metal_compute_pipeline_impl *)pipeline_handle;
    if (!VG_ALIVE(pipeline, VG_METAL_KIND_COMPUTE_PIPELINE) ||
        pipeline->pipeline == nil) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "compute pipeline handle is null or closed");
    }
    if (pipeline->base.device != command->base.device) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "compute pipeline belongs to another device");
    }
    @autoreleasepool {
        [command->compute_encoder setComputePipelineState:pipeline->pipeline];
        vg_retain_resource(command, pipeline->pipeline);
    }
    command->compute_pipeline = pipeline;
    return vg_succeed();
}

vg_metal_status vg_metal_command_buffer_set_compute_buffer(
    vg_metal_command_buffer buffer_handle, uint32_t index,
    vg_metal_buffer resource_handle, uint64_t offset) {
    vg_clear_error();
    vg_metal_command_buffer_impl *command = (vg_metal_command_buffer_impl *)buffer_handle;
    if (!VG_ALIVE(command, VG_METAL_KIND_COMMAND_BUFFER)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "command buffer handle is null or closed");
    }
    vg_metal_status state = vg_command_require_compute_encoder(command);
    if (state != VG_METAL_OK) {
        return state;
    }
    if (index >= VG_METAL_MAX_BINDINGS) {
        return vg_fail(VG_METAL_ERROR_LIMIT_EXCEEDED,
                       "binding index %u exceeds %u", index, VG_METAL_MAX_BINDINGS - 1);
    }
    vg_metal_buffer_impl *buffer = (vg_metal_buffer_impl *)resource_handle;
    if (!vg_validate_buffer(buffer, "buffer")) {
        return VG_METAL_ERROR_INVALID_ARGUMENT;
    }
    if (buffer->base.device != command->base.device) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "buffer belongs to another device");
    }
    if (offset >= buffer->size) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "buffer offset %llu must be less than size %llu",
                       (unsigned long long)offset,
                       (unsigned long long)buffer->size);
    }
    if ((offset & 3u) != 0) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "buffer offset %llu is not 4-byte aligned",
                       (unsigned long long)offset);
    }
    @autoreleasepool {
        [command->compute_encoder setBuffer:buffer->buffer
                                    offset:(NSUInteger)offset
                                   atIndex:index];
        vg_retain_resource(command, buffer->buffer);
    }
    return vg_succeed();
}

vg_metal_status vg_metal_command_buffer_set_compute_bytes(
    vg_metal_command_buffer buffer_handle, uint32_t index, const void *bytes,
    uint32_t length) {
    vg_clear_error();
    vg_metal_command_buffer_impl *command = (vg_metal_command_buffer_impl *)buffer_handle;
    if (!VG_ALIVE(command, VG_METAL_KIND_COMMAND_BUFFER)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "command buffer handle is null or closed");
    }
    vg_metal_status state = vg_command_require_compute_encoder(command);
    if (state != VG_METAL_OK) {
        return state;
    }
    if (index >= VG_METAL_MAX_BINDINGS) {
        return vg_fail(VG_METAL_ERROR_LIMIT_EXCEEDED,
                       "binding index %u exceeds %u", index, VG_METAL_MAX_BINDINGS - 1);
    }
    if (bytes == NULL) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "constant bytes pointer is null");
    }
    if (length == 0 || length > 4096) {
        return vg_fail(VG_METAL_ERROR_LIMIT_EXCEEDED,
                       "constant bytes length %u is outside 1..4096", length);
    }
    @autoreleasepool {
        [command->compute_encoder setBytes:bytes length:length atIndex:index];
    }
    return vg_succeed();
}

vg_metal_status vg_metal_command_buffer_set_compute_texture(
    vg_metal_command_buffer buffer_handle, uint32_t index,
    vg_metal_texture texture_handle) {
    vg_clear_error();
    vg_metal_command_buffer_impl *command = (vg_metal_command_buffer_impl *)buffer_handle;
    if (!VG_ALIVE(command, VG_METAL_KIND_COMMAND_BUFFER)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "command buffer handle is null or closed");
    }
    vg_metal_status state = vg_command_require_compute_encoder(command);
    if (state != VG_METAL_OK) {
        return state;
    }
    if (index >= VG_METAL_MAX_BINDINGS) {
        return vg_fail(VG_METAL_ERROR_LIMIT_EXCEEDED,
                       "binding index %u exceeds %u", index, VG_METAL_MAX_BINDINGS - 1);
    }
    vg_metal_texture_impl *texture = (vg_metal_texture_impl *)texture_handle;
    if (!vg_validate_texture(texture, "texture")) {
        return VG_METAL_ERROR_INVALID_ARGUMENT;
    }
    if (texture->base.device != command->base.device) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "texture belongs to another device");
    }
    if ((texture->usage & (VG_METAL_TEXTURE_USAGE_SAMPLED |
                           VG_METAL_TEXTURE_USAGE_STORAGE)) == 0) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "texture has no shader-read or shader-write usage");
    }
    @autoreleasepool {
        [command->compute_encoder setTexture:texture->texture atIndex:index];
        vg_retain_texture(command, texture);
    }
    return vg_succeed();
}

vg_metal_status vg_metal_command_buffer_set_compute_sampler(
    vg_metal_command_buffer buffer_handle, uint32_t index,
    vg_metal_sampler sampler_handle) {
    vg_clear_error();
    vg_metal_command_buffer_impl *command = (vg_metal_command_buffer_impl *)buffer_handle;
    if (!VG_ALIVE(command, VG_METAL_KIND_COMMAND_BUFFER)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "command buffer handle is null or closed");
    }
    vg_metal_status state = vg_command_require_compute_encoder(command);
    if (state != VG_METAL_OK) {
        return state;
    }
    if (index >= VG_METAL_MAX_BINDINGS) {
        return vg_fail(VG_METAL_ERROR_LIMIT_EXCEEDED,
                       "binding index %u exceeds %u", index, VG_METAL_MAX_BINDINGS - 1);
    }
    vg_metal_sampler_impl *sampler = (vg_metal_sampler_impl *)sampler_handle;
    if (!VG_ALIVE(sampler, VG_METAL_KIND_SAMPLER) || sampler->sampler == nil) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "sampler handle is null or closed");
    }
    if (sampler->base.device != command->base.device) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "sampler belongs to another device");
    }
    @autoreleasepool {
        [command->compute_encoder setSamplerState:sampler->sampler atIndex:index];
        vg_retain_resource(command, sampler->sampler);
    }
    return vg_succeed();
}

vg_metal_status vg_metal_command_buffer_dispatch(
    vg_metal_command_buffer buffer_handle, uint32_t groups_x, uint32_t groups_y,
    uint32_t groups_z) {
    vg_clear_error();
    vg_metal_command_buffer_impl *command = (vg_metal_command_buffer_impl *)buffer_handle;
    if (!VG_ALIVE(command, VG_METAL_KIND_COMMAND_BUFFER)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "command buffer handle is null or closed");
    }
    vg_metal_status state = vg_command_require_compute_encoder(command);
    if (state != VG_METAL_OK) {
        return state;
    }
    if (command->compute_pipeline == NULL) {
        return vg_fail(VG_METAL_ERROR_INVALID_STATE, "dispatch requires a compute pipeline");
    }
    if (groups_x == 0 || groups_y == 0 || groups_z == 0) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "dispatch group counts must be positive");
    }
    uint32_t width = command->compute_pipeline->thread_execution_width;
    if (width == 0) {
        width = 1;
    }
    @autoreleasepool {
        [command->compute_encoder dispatchThreadgroups:MTLSizeMake(groups_x, groups_y,
                                                                    groups_z)
                               threadsPerThreadgroup:MTLSizeMake(width, 1, 1)];
    }
    return vg_succeed();
}

vg_metal_status vg_metal_command_buffer_dispatch_threads(
    vg_metal_command_buffer buffer_handle, uint32_t threads_x, uint32_t threads_y,
    uint32_t threads_z) {
    vg_clear_error();
    vg_metal_command_buffer_impl *command = (vg_metal_command_buffer_impl *)buffer_handle;
    if (!VG_ALIVE(command, VG_METAL_KIND_COMMAND_BUFFER)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "command buffer handle is null or closed");
    }
    vg_metal_status state = vg_command_require_compute_encoder(command);
    if (state != VG_METAL_OK) {
        return state;
    }
    if (command->compute_pipeline == NULL) {
        return vg_fail(VG_METAL_ERROR_INVALID_STATE, "dispatch requires a compute pipeline");
    }
    if (threads_x == 0 || threads_y == 0 || threads_z == 0) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "dispatch thread counts must be positive");
    }
    uint32_t width = command->compute_pipeline->thread_execution_width;
    if (width == 0) {
        width = 1;
    }
    uint64_t groups_x = ((uint64_t)threads_x + width - 1) / width;
    if (groups_x > UINT32_MAX) {
        return vg_fail(VG_METAL_ERROR_LIMIT_EXCEEDED,
                       "dispatch thread count exceeds 32-bit groups");
    }
    @autoreleasepool {
        [command->compute_encoder dispatchThreadgroups:MTLSizeMake((NSUInteger)groups_x,
                                                                    threads_y, threads_z)
                               threadsPerThreadgroup:MTLSizeMake(width, 1, 1)];
    }
    return vg_succeed();
}

vg_metal_status vg_metal_command_buffer_set_pipeline(
    vg_metal_command_buffer buffer_handle, vg_metal_pipeline pipeline_handle) {
    vg_clear_error();
    vg_metal_command_buffer_impl *command = (vg_metal_command_buffer_impl *)buffer_handle;
    if (!VG_ALIVE(command, VG_METAL_KIND_COMMAND_BUFFER)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "command buffer handle is null or closed");
    }
    vg_metal_status state = vg_command_require_encoder(command);
    if (state != VG_METAL_OK) {
        return state;
    }
    vg_metal_pipeline_impl *pipeline = (vg_metal_pipeline_impl *)pipeline_handle;
    if (!vg_validate_pipeline(pipeline, "pipeline")) {
        return VG_METAL_ERROR_INVALID_ARGUMENT;
    }
    if (pipeline->base.device != command->base.device) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "pipeline belongs to another device");
    }
    if (pipeline->color_count != command->pass_color_count) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "pipeline has %u color formats but the pass has %u attachments",
                       pipeline->color_count, command->pass_color_count);
    }
    if (pipeline->sample_count != command->pass_sample_count) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "pipeline sample count %u does not match the pass sample count %u",
                       pipeline->sample_count, command->pass_sample_count);
    }
    if (pipeline->depth_format != command->pass_depth_format) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "pipeline depth format %u does not match the pass format %u",
                       pipeline->depth_format, command->pass_depth_format);
    }
    for (uint32_t index = 0; index < pipeline->color_count; index += 1) {
        if (pipeline->color_formats[index] != command->pass_color_formats[index]) {
            return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                           "pipeline color format %u at %u does not match the pass format %u",
                           pipeline->color_formats[index], index,
                           command->pass_color_formats[index]);
        }
    }
    @autoreleasepool {
        [command->encoder setRenderPipelineState:pipeline->pipeline];
        if (pipeline->depth_stencil != nil) {
            [command->encoder setDepthStencilState:pipeline->depth_stencil];
        }
        if (pipeline->has_depth_bias != 0) {
            [command->encoder setDepthBias:pipeline->depth_bias_constant
                                slopeScale:pipeline->depth_bias_slope
                                     clamp:pipeline->depth_bias_clamp];
        }
        vg_retain_resource(command, pipeline->pipeline);
        if (pipeline->depth_stencil != nil) {
            vg_retain_resource(command, pipeline->depth_stencil);
        }
    }
    command->pipeline = pipeline;
    return vg_succeed();
}

static BOOL vg_valid_stage(uint32_t stage) {
    return stage == 0 || stage == 1;
}

static MTLPrimitiveType vg_primitive_type(uint32_t primitive_type) {
    switch (primitive_type) {
        case VG_METAL_PRIMITIVE_POINT:
            return MTLPrimitiveTypePoint;
        case VG_METAL_PRIMITIVE_LINE:
            return MTLPrimitiveTypeLine;
        case VG_METAL_PRIMITIVE_LINE_STRIP:
            return MTLPrimitiveTypeLineStrip;
        case VG_METAL_PRIMITIVE_TRIANGLE:
            return MTLPrimitiveTypeTriangle;
        case VG_METAL_PRIMITIVE_TRIANGLE_STRIP:
            return MTLPrimitiveTypeTriangleStrip;
        default:
            return (MTLPrimitiveType)0;
    }
}

static BOOL vg_valid_primitive_type(uint32_t primitive_type) {
    return primitive_type <= VG_METAL_PRIMITIVE_TRIANGLE_STRIP;
}

vg_metal_status vg_metal_command_buffer_set_buffer(
    vg_metal_command_buffer buffer_handle, uint32_t stage, uint32_t index,
    vg_metal_buffer resource_handle, uint64_t offset) {
    vg_clear_error();
    vg_metal_command_buffer_impl *command = (vg_metal_command_buffer_impl *)buffer_handle;
    if (!VG_ALIVE(command, VG_METAL_KIND_COMMAND_BUFFER)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "command buffer handle is null or closed");
    }
    vg_metal_status state = vg_command_require_encoder(command);
    if (state != VG_METAL_OK) {
        return state;
    }
    if (!vg_valid_stage(stage)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "invalid shader stage %u", stage);
    }
    if (index >= VG_METAL_MAX_BINDINGS) {
        return vg_fail(VG_METAL_ERROR_LIMIT_EXCEEDED,
                       "binding index %u exceeds %u", index, VG_METAL_MAX_BINDINGS - 1);
    }
    vg_metal_buffer_impl *buffer = (vg_metal_buffer_impl *)resource_handle;
    if (!vg_validate_buffer(buffer, "buffer")) {
        return VG_METAL_ERROR_INVALID_ARGUMENT;
    }
    if (buffer->base.device != command->base.device) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "buffer belongs to another device");
    }
    if (offset >= buffer->size) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "buffer offset %llu must be less than size %llu",
                       (unsigned long long)offset,
                       (unsigned long long)buffer->size);
    }
    if ((offset & 3u) != 0) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "buffer offset %llu is not 4-byte aligned",
                       (unsigned long long)offset);
    }
    @autoreleasepool {
        if (stage == 0) {
            [command->encoder setVertexBuffer:buffer->buffer
                                      offset:(NSUInteger)offset
                                     atIndex:index];
        } else {
            [command->encoder setFragmentBuffer:buffer->buffer
                                        offset:(NSUInteger)offset
                                       atIndex:index];
        }
        vg_retain_resource(command, buffer->buffer);
    }
    return vg_succeed();
}

vg_metal_status vg_metal_command_buffer_set_bytes(
    vg_metal_command_buffer buffer_handle, uint32_t stage, uint32_t index,
    const void *bytes, uint32_t length) {
    vg_clear_error();
    vg_metal_command_buffer_impl *command = (vg_metal_command_buffer_impl *)buffer_handle;
    if (!VG_ALIVE(command, VG_METAL_KIND_COMMAND_BUFFER)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "command buffer handle is null or closed");
    }
    vg_metal_status state = vg_command_require_encoder(command);
    if (state != VG_METAL_OK) {
        return state;
    }
    if (!vg_valid_stage(stage)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "invalid shader stage %u", stage);
    }
    if (index >= VG_METAL_MAX_BINDINGS) {
        return vg_fail(VG_METAL_ERROR_LIMIT_EXCEEDED,
                       "binding index %u exceeds %u", index, VG_METAL_MAX_BINDINGS - 1);
    }
    if (bytes == NULL) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "constant bytes pointer is null");
    }
    if (length == 0 || length > 4096) {
        return vg_fail(VG_METAL_ERROR_LIMIT_EXCEEDED,
                       "constant bytes length %u is outside 1..4096", length);
    }
    @autoreleasepool {
        if (stage == 0) {
            [command->encoder setVertexBytes:bytes length:length atIndex:index];
        } else {
            [command->encoder setFragmentBytes:bytes length:length atIndex:index];
        }
    }
    return vg_succeed();
}

vg_metal_status vg_metal_command_buffer_set_texture(
    vg_metal_command_buffer buffer_handle, uint32_t stage, uint32_t index,
    vg_metal_texture texture_handle) {
    vg_clear_error();
    vg_metal_command_buffer_impl *command = (vg_metal_command_buffer_impl *)buffer_handle;
    if (!VG_ALIVE(command, VG_METAL_KIND_COMMAND_BUFFER)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "command buffer handle is null or closed");
    }
    vg_metal_status state = vg_command_require_encoder(command);
    if (state != VG_METAL_OK) {
        return state;
    }
    if (!vg_valid_stage(stage)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "invalid shader stage %u", stage);
    }
    if (index >= VG_METAL_MAX_BINDINGS) {
        return vg_fail(VG_METAL_ERROR_LIMIT_EXCEEDED,
                       "binding index %u exceeds %u", index, VG_METAL_MAX_BINDINGS - 1);
    }
    vg_metal_texture_impl *texture = (vg_metal_texture_impl *)texture_handle;
    if (!vg_validate_texture(texture, "texture")) {
        return VG_METAL_ERROR_INVALID_ARGUMENT;
    }
    if (texture->base.device != command->base.device) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "texture belongs to another device");
    }
    if ((texture->usage & VG_METAL_TEXTURE_USAGE_SAMPLED) == 0) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "texture was not created for sampling");
    }
    @autoreleasepool {
        if (stage == 0) {
            [command->encoder setVertexTexture:texture->texture atIndex:index];
        } else {
            [command->encoder setFragmentTexture:texture->texture atIndex:index];
        }
        vg_retain_texture(command, texture);
    }
    return vg_succeed();
}

vg_metal_status vg_metal_command_buffer_set_sampler(
    vg_metal_command_buffer buffer_handle, uint32_t stage, uint32_t index,
    vg_metal_sampler sampler_handle) {
    vg_clear_error();
    vg_metal_command_buffer_impl *command = (vg_metal_command_buffer_impl *)buffer_handle;
    if (!VG_ALIVE(command, VG_METAL_KIND_COMMAND_BUFFER)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "command buffer handle is null or closed");
    }
    vg_metal_status state = vg_command_require_encoder(command);
    if (state != VG_METAL_OK) {
        return state;
    }
    if (!vg_valid_stage(stage)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "invalid shader stage %u", stage);
    }
    if (index >= VG_METAL_MAX_BINDINGS) {
        return vg_fail(VG_METAL_ERROR_LIMIT_EXCEEDED,
                       "binding index %u exceeds %u", index, VG_METAL_MAX_BINDINGS - 1);
    }
    vg_metal_sampler_impl *sampler = (vg_metal_sampler_impl *)sampler_handle;
    if (!VG_ALIVE(sampler, VG_METAL_KIND_SAMPLER) ||
        sampler->sampler == nil) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "sampler handle is null or closed");
    }
    if (sampler->base.device != command->base.device) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "sampler belongs to another device");
    }
    @autoreleasepool {
        if (stage == 0) {
            [command->encoder setVertexSamplerState:sampler->sampler atIndex:index];
        } else {
            [command->encoder setFragmentSamplerState:sampler->sampler atIndex:index];
        }
        vg_retain_resource(command, sampler->sampler);
    }
    return vg_succeed();
}

vg_metal_status vg_metal_command_buffer_set_viewport(
    vg_metal_command_buffer buffer_handle, float x, float y, float width,
    float height, double near_depth, double far_depth) {
    vg_clear_error();
    vg_metal_command_buffer_impl *command = (vg_metal_command_buffer_impl *)buffer_handle;
    if (!VG_ALIVE(command, VG_METAL_KIND_COMMAND_BUFFER)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "command buffer handle is null or closed");
    }
    vg_metal_status state = vg_command_require_encoder(command);
    if (state != VG_METAL_OK) {
        return state;
    }
    if (!isfinite(x) || !isfinite(y) || !isfinite(width) || !isfinite(height) ||
        width <= 0.0f || height <= 0.0f) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "viewport is invalid");
    }
    if (!isfinite(near_depth) || !isfinite(far_depth) ||
        near_depth < 0.0 || far_depth > 1.0 || near_depth > far_depth) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "viewport depth range is invalid");
    }
    @autoreleasepool {
        MTLViewport viewport;
        viewport.originX = x;
        viewport.originY = y;
        viewport.width = width;
        viewport.height = height;
        viewport.znear = near_depth;
        viewport.zfar = far_depth;
        [command->encoder setViewport:viewport];
    }
    return vg_succeed();
}

vg_metal_status vg_metal_command_buffer_set_scissor(
    vg_metal_command_buffer buffer_handle, uint32_t x, uint32_t y,
    uint32_t width, uint32_t height) {
    vg_clear_error();
    vg_metal_command_buffer_impl *command = (vg_metal_command_buffer_impl *)buffer_handle;
    if (!VG_ALIVE(command, VG_METAL_KIND_COMMAND_BUFFER)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "command buffer handle is null or closed");
    }
    vg_metal_status state = vg_command_require_encoder(command);
    if (state != VG_METAL_OK) {
        return state;
    }
    if (width == 0 || height == 0) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "scissor extent must be positive");
    }
    uint64_t right = (uint64_t)x + width;
    uint64_t bottom = (uint64_t)y + height;
    if (right > VG_METAL_MAX_TEXTURE_DIMENSION ||
        bottom > VG_METAL_MAX_TEXTURE_DIMENSION) {
        return vg_fail(VG_METAL_ERROR_LIMIT_EXCEEDED,
                       "scissor exceeds %u", VG_METAL_MAX_TEXTURE_DIMENSION);
    }
    @autoreleasepool {
        MTLScissorRect scissor;
        scissor.x = x;
        scissor.y = y;
        scissor.width = width;
        scissor.height = height;
        [command->encoder setScissorRect:scissor];
    }
    return vg_succeed();
}

vg_metal_status vg_metal_command_buffer_draw_primitives(
    vg_metal_command_buffer buffer_handle, uint32_t primitive_type,
    uint32_t vertex_count, uint32_t instance_count, uint32_t first_vertex,
    uint32_t first_instance) {
    vg_clear_error();
    vg_metal_command_buffer_impl *command = (vg_metal_command_buffer_impl *)buffer_handle;
    if (!VG_ALIVE(command, VG_METAL_KIND_COMMAND_BUFFER)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "command buffer handle is null or closed");
    }
    vg_metal_status state = vg_command_require_encoder(command);
    if (state != VG_METAL_OK) {
        return state;
    }
    if (command->pipeline == NULL) {
        return vg_fail(VG_METAL_ERROR_INVALID_STATE, "draw requires a pipeline");
    }
    if (!vg_valid_primitive_type(primitive_type)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "invalid primitive type %u", primitive_type);
    }
    if (vertex_count == 0 || instance_count == 0) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "draw vertex and instance counts must be positive");
    }
    @autoreleasepool {
        [command->encoder drawPrimitives:vg_primitive_type(primitive_type)
                             vertexStart:first_vertex
                             vertexCount:vertex_count
                           instanceCount:instance_count
                            baseInstance:first_instance];
    }
    return vg_succeed();
}

vg_metal_status vg_metal_command_buffer_draw(vg_metal_command_buffer buffer_handle,
                                             uint32_t vertex_count,
                                             uint32_t instance_count,
                                             uint32_t first_vertex,
                                             uint32_t first_instance) {
    return vg_metal_command_buffer_draw_primitives(
        buffer_handle, VG_METAL_PRIMITIVE_TRIANGLE, vertex_count, instance_count,
        first_vertex, first_instance);
}

vg_metal_status vg_metal_command_buffer_draw_indexed_primitives(
    vg_metal_command_buffer buffer_handle, uint32_t primitive_type,
    uint32_t index_count, uint32_t instance_count, int32_t base_vertex,
    uint32_t first_instance, vg_metal_buffer index_buffer_handle,
    uint64_t index_offset, uint32_t index_type) {
    vg_clear_error();
    vg_metal_command_buffer_impl *command = (vg_metal_command_buffer_impl *)buffer_handle;
    if (!VG_ALIVE(command, VG_METAL_KIND_COMMAND_BUFFER)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "command buffer handle is null or closed");
    }
    vg_metal_status state = vg_command_require_encoder(command);
    if (state != VG_METAL_OK) {
        return state;
    }
    if (command->pipeline == NULL) {
        return vg_fail(VG_METAL_ERROR_INVALID_STATE, "draw requires a pipeline");
    }
    if (!vg_valid_primitive_type(primitive_type)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "invalid primitive type %u", primitive_type);
    }
    if (index_count == 0 || instance_count == 0) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "index and instance counts must be positive");
    }
    vg_metal_buffer_impl *index_buffer = (vg_metal_buffer_impl *)index_buffer_handle;
    if (!vg_validate_buffer(index_buffer, "index buffer")) {
        return VG_METAL_ERROR_INVALID_ARGUMENT;
    }
    if (index_buffer->base.device != command->base.device) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "index buffer belongs to another device");
    }
    uint32_t index_size = 0;
    MTLIndexType metal_index_type = MTLIndexTypeUInt16;
    if (index_type == VG_METAL_INDEX_TYPE_UINT16) {
        index_size = 2;
        metal_index_type = MTLIndexTypeUInt16;
    } else if (index_type == VG_METAL_INDEX_TYPE_UINT32) {
        index_size = 4;
        metal_index_type = MTLIndexTypeUInt32;
    } else {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "invalid index type %u", index_type);
    }
    if ((index_offset & (uint64_t)(index_size - 1)) != 0) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "index offset %llu is not %u-byte aligned",
                       (unsigned long long)index_offset, index_size);
    }
    uint64_t required = 0;
    if (!vg_size_multiply((uint64_t)index_count, index_size, &required) ||
        !vg_size_add(index_offset, required, &required) ||
        required > index_buffer->size) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "indexed draw exceeds index buffer size %llu",
                       (unsigned long long)index_buffer->size);
    }
    @autoreleasepool {
        [command->encoder drawIndexedPrimitives:vg_primitive_type(primitive_type)
                                     indexCount:index_count
                                      indexType:metal_index_type
                                    indexBuffer:index_buffer->buffer
                              indexBufferOffset:(NSUInteger)index_offset
                                  instanceCount:instance_count
                                     baseVertex:base_vertex
                                   baseInstance:first_instance];
        vg_retain_resource(command, index_buffer->buffer);
    }
    return vg_succeed();
}

vg_metal_status vg_metal_command_buffer_draw_indexed(
    vg_metal_command_buffer buffer_handle, uint32_t index_count,
    uint32_t instance_count, uint32_t first_index, int32_t base_vertex,
    uint32_t first_instance, vg_metal_buffer index_buffer_handle,
    uint64_t index_offset, uint32_t index_type) {
    uint32_t index_size = 0;
    if (index_type == VG_METAL_INDEX_TYPE_UINT16) {
        index_size = 2;
    } else if (index_type == VG_METAL_INDEX_TYPE_UINT32) {
        index_size = 4;
    } else {
        vg_clear_error();
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "invalid index type %u", index_type);
    }
    uint64_t skipped = 0;
    uint64_t effective_offset = index_offset;
    if (!vg_size_multiply((uint64_t)first_index, index_size, &skipped) ||
        !vg_size_add(index_offset, skipped, &effective_offset)) {
        vg_clear_error();
        return vg_fail(VG_METAL_ERROR_LIMIT_EXCEEDED,
                       "indexed draw offset overflows");
    }
    return vg_metal_command_buffer_draw_indexed_primitives(
        buffer_handle, VG_METAL_PRIMITIVE_TRIANGLE, index_count, instance_count,
        base_vertex, first_instance, index_buffer_handle, effective_offset, index_type);
}

static vg_metal_status vg_command_begin_blit(vg_metal_command_buffer_impl *command,
                                             id<MTLBlitCommandEncoder> *out_encoder) {
    if (command->encoder != nil || command->in_pass != 0) {
        return vg_fail(VG_METAL_ERROR_INVALID_STATE,
                       "copies require no active render pass");
    }
    if (command->compute_encoder != nil || command->in_compute != 0) {
        return vg_fail(VG_METAL_ERROR_INVALID_STATE,
                       "copies require no active compute pass");
    }
    if (command->committed != 0) {
        return vg_fail(VG_METAL_ERROR_INVALID_STATE, "command buffer is already committed");
    }
    id<MTLBlitCommandEncoder> encoder = [command->command_buffer blitCommandEncoder];
    if (encoder == nil) {
        return vg_fail(VG_METAL_ERROR_INTERNAL,
                       "Metal could not create a blit encoder");
    }
    *out_encoder = encoder;
    return VG_METAL_OK;
}

vg_metal_status vg_metal_command_buffer_copy_buffer_to_buffer(
    vg_metal_command_buffer buffer_handle, vg_metal_buffer source_handle,
    uint64_t source_offset, vg_metal_buffer destination_handle,
    uint64_t destination_offset, uint64_t size) {
    vg_clear_error();
    vg_metal_command_buffer_impl *command = (vg_metal_command_buffer_impl *)buffer_handle;
    if (!VG_ALIVE(command, VG_METAL_KIND_COMMAND_BUFFER)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "command buffer handle is null or closed");
    }
    vg_metal_buffer_impl *source = (vg_metal_buffer_impl *)source_handle;
    vg_metal_buffer_impl *destination = (vg_metal_buffer_impl *)destination_handle;
    if (!vg_validate_buffer(source, "source buffer") ||
        !vg_validate_buffer(destination, "destination buffer")) {
        return VG_METAL_ERROR_INVALID_ARGUMENT;
    }
    if (source->base.device != command->base.device ||
        destination->base.device != command->base.device) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "copy buffers belong to another device");
    }
    if (size == 0) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "copy size must be positive");
    }
    if (source_offset > source->size || size > source->size - source_offset ||
        destination_offset > destination->size ||
        size > destination->size - destination_offset) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "buffer copy is outside the source or destination bounds");
    }
    @autoreleasepool {
        id<MTLBlitCommandEncoder> encoder = nil;
        vg_metal_status state = vg_command_begin_blit(command, &encoder);
        if (state != VG_METAL_OK) {
            return state;
        }
        [encoder copyFromBuffer:source->buffer
                   sourceOffset:(NSUInteger)source_offset
                       toBuffer:destination->buffer
              destinationOffset:(NSUInteger)destination_offset
                           size:(NSUInteger)size];
        [encoder endEncoding];
        vg_retain_resource(command, source->buffer);
        vg_retain_resource(command, destination->buffer);
    }
    return vg_succeed();
}

static vg_metal_status vg_copy_texture_region_validate(
    vg_metal_texture_impl *texture, uint32_t mip_level, uint32_t slice,
    uint32_t x, uint32_t y, uint32_t z, uint32_t width, uint32_t height,
    uint32_t depth) {
    return vg_texture_region_validate(texture, mip_level, slice, x, y, z,
                                      width, height, depth);
}

vg_metal_status vg_metal_command_buffer_copy_texture_to_texture(
    vg_metal_command_buffer buffer_handle, vg_metal_texture source_handle,
    uint32_t source_mip, uint32_t source_slice, uint32_t source_x, uint32_t source_y,
    uint32_t source_z, vg_metal_texture destination_handle, uint32_t destination_mip,
    uint32_t destination_slice, uint32_t destination_x, uint32_t destination_y,
    uint32_t destination_z, uint32_t width, uint32_t height, uint32_t depth) {
    vg_clear_error();
    vg_metal_command_buffer_impl *command = (vg_metal_command_buffer_impl *)buffer_handle;
    if (!VG_ALIVE(command, VG_METAL_KIND_COMMAND_BUFFER)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "command buffer handle is null or closed");
    }
    vg_metal_texture_impl *source = (vg_metal_texture_impl *)source_handle;
    vg_metal_texture_impl *destination = (vg_metal_texture_impl *)destination_handle;
    vg_metal_status validation = vg_copy_texture_region_validate(
        source, source_mip, source_slice, source_x, source_y, source_z,
        width, height, depth);
    if (validation != VG_METAL_OK) {
        return validation;
    }
    validation = vg_copy_texture_region_validate(
        destination, destination_mip, destination_slice, destination_x,
        destination_y, destination_z, width, height, depth);
    if (validation != VG_METAL_OK) {
        return validation;
    }
    if (destination->video != nil) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "decoder surfaces are read-only");
    }
    if (source->base.device != command->base.device ||
        destination->base.device != command->base.device) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "copy textures belong to another device");
    }
    if (source->format != destination->format ||
        source->sample_count != destination->sample_count) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "texture copies require matching formats and sample counts");
    }
    @autoreleasepool {
        id<MTLBlitCommandEncoder> encoder = nil;
        vg_metal_status state = vg_command_begin_blit(command, &encoder);
        if (state != VG_METAL_OK) {
            return state;
        }
        [encoder copyFromTexture:source->texture
                     sourceSlice:source_slice
                     sourceLevel:source_mip
                    sourceOrigin:MTLOriginMake(source_x, source_y, source_z)
                      sourceSize:MTLSizeMake(width, height, depth)
                       toTexture:destination->texture
                destinationSlice:destination_slice
                destinationLevel:destination_mip
               destinationOrigin:MTLOriginMake(destination_x, destination_y,
                                               destination_z)];
        [encoder endEncoding];
        vg_retain_texture(command, source);
        vg_retain_resource(command, destination->texture);
    }
    return vg_succeed();
}

vg_metal_status vg_metal_command_buffer_copy_texture_to_buffer(
    vg_metal_command_buffer buffer_handle, vg_metal_texture source_handle,
    uint32_t mip_level, uint32_t slice, uint32_t x, uint32_t y, uint32_t z,
    uint32_t width, uint32_t height, uint32_t depth,
    vg_metal_buffer destination_handle, uint64_t destination_offset,
    uint64_t bytes_per_row, uint64_t bytes_per_image) {
    vg_clear_error();
    vg_metal_command_buffer_impl *command = (vg_metal_command_buffer_impl *)buffer_handle;
    if (!VG_ALIVE(command, VG_METAL_KIND_COMMAND_BUFFER)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "command buffer handle is null or closed");
    }
    vg_metal_texture_impl *source = (vg_metal_texture_impl *)source_handle;
    vg_metal_status validation = vg_copy_texture_region_validate(
        source, mip_level, slice, x, y, z, width, height, depth);
    if (validation != VG_METAL_OK) {
        return validation;
    }
    vg_metal_buffer_impl *destination = (vg_metal_buffer_impl *)destination_handle;
    if (!vg_validate_buffer(destination, "destination buffer")) {
        return VG_METAL_ERROR_INVALID_ARGUMENT;
    }
    if (source->base.device != command->base.device ||
        destination->base.device != command->base.device) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "copy resources belong to another device");
    }
    uint32_t bpp = vg_pixel_format_bytes(source->format);
    uint64_t minimum_row = (uint64_t)width * bpp;
    if (bytes_per_row < minimum_row || bytes_per_row > VG_METAL_MAX_BYTES_PER_ROW ||
        (bpp != 0 && bytes_per_row % bpp != 0)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "bytesPerRow %llu is invalid for width %u",
                       (unsigned long long)bytes_per_row, width);
    }
    uint64_t minimum_image = 0;
    if (!vg_size_multiply(bytes_per_row, height, &minimum_image)) {
        return vg_fail(VG_METAL_ERROR_LIMIT_EXCEEDED, "texture copy size overflows");
    }
    if (bytes_per_image == 0) {
        bytes_per_image = minimum_image;
    }
    if (bytes_per_image < minimum_image || bytes_per_image > VG_METAL_MAX_BYTES_PER_IMAGE) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "bytesPerImage %llu is invalid for height %u",
                       (unsigned long long)bytes_per_image, height);
    }
    uint64_t required = 0;
    if (!vg_size_multiply(bytes_per_image, depth, &required) ||
        !vg_size_add(destination_offset, required, &required) ||
        required > destination->size) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "texture copy exceeds destination buffer size %llu",
                       (unsigned long long)destination->size);
    }
    @autoreleasepool {
        id<MTLBlitCommandEncoder> encoder = nil;
        vg_metal_status state = vg_command_begin_blit(command, &encoder);
        if (state != VG_METAL_OK) {
            return state;
        }
        MTLRegion region = MTLRegionMake3D(x, y, z, width, height, depth);
        [encoder copyFromTexture:source->texture
                     sourceSlice:slice
                     sourceLevel:mip_level
                    sourceOrigin:region.origin
                      sourceSize:region.size
                        toBuffer:destination->buffer
               destinationOffset:(NSUInteger)destination_offset
            destinationBytesPerRow:(NSUInteger)bytes_per_row
          destinationBytesPerImage:(NSUInteger)bytes_per_image];
        [encoder endEncoding];
        vg_retain_texture(command, source);
        vg_retain_resource(command, destination->buffer);
    }
    return vg_succeed();
}

vg_metal_status vg_metal_command_buffer_copy_buffer_to_texture(
    vg_metal_command_buffer buffer_handle, vg_metal_buffer source_handle,
    uint64_t source_offset, uint64_t bytes_per_row, uint64_t bytes_per_image,
    vg_metal_texture destination_handle, uint32_t mip_level, uint32_t slice,
    uint32_t x, uint32_t y, uint32_t z, uint32_t width, uint32_t height,
    uint32_t depth) {
    vg_clear_error();
    vg_metal_command_buffer_impl *command = (vg_metal_command_buffer_impl *)buffer_handle;
    if (!VG_ALIVE(command, VG_METAL_KIND_COMMAND_BUFFER)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "command buffer handle is null or closed");
    }
    vg_metal_texture_impl *destination = (vg_metal_texture_impl *)destination_handle;
    vg_metal_status validation = vg_copy_texture_region_validate(
        destination, mip_level, slice, x, y, z, width, height, depth);
    if (validation != VG_METAL_OK) {
        return validation;
    }
    if (destination->video != nil) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "decoder surfaces are read-only");
    }
    vg_metal_buffer_impl *source = (vg_metal_buffer_impl *)source_handle;
    if (!vg_validate_buffer(source, "source buffer")) {
        return VG_METAL_ERROR_INVALID_ARGUMENT;
    }
    if (source->base.device != command->base.device ||
        destination->base.device != command->base.device) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "copy resources belong to another device");
    }
    uint32_t bpp = vg_pixel_format_bytes(destination->format);
    uint64_t minimum_row = (uint64_t)width * bpp;
    if (bytes_per_row < minimum_row || bytes_per_row > VG_METAL_MAX_BYTES_PER_ROW ||
        (bpp != 0 && bytes_per_row % bpp != 0)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "bytesPerRow %llu is invalid for width %u",
                       (unsigned long long)bytes_per_row, width);
    }
    uint64_t minimum_image = 0;
    if (!vg_size_multiply(bytes_per_row, height, &minimum_image)) {
        return vg_fail(VG_METAL_ERROR_LIMIT_EXCEEDED, "texture copy size overflows");
    }
    if (bytes_per_image == 0) {
        bytes_per_image = minimum_image;
    }
    if (bytes_per_image < minimum_image || bytes_per_image > VG_METAL_MAX_BYTES_PER_IMAGE) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "bytesPerImage %llu is invalid for height %u",
                       (unsigned long long)bytes_per_image, height);
    }
    uint64_t required = 0;
    if (!vg_size_multiply(bytes_per_image, depth, &required) ||
        !vg_size_add(source_offset, required, &required) ||
        required > source->size) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "texture copy exceeds source buffer size %llu",
                       (unsigned long long)source->size);
    }
    @autoreleasepool {
        id<MTLBlitCommandEncoder> encoder = nil;
        vg_metal_status state = vg_command_begin_blit(command, &encoder);
        if (state != VG_METAL_OK) {
            return state;
        }
        MTLRegion region = MTLRegionMake3D(x, y, z, width, height, depth);
        [encoder copyFromBuffer:source->buffer
                   sourceOffset:(NSUInteger)source_offset
              sourceBytesPerRow:(NSUInteger)bytes_per_row
            sourceBytesPerImage:(NSUInteger)bytes_per_image
                     sourceSize:region.size
                      toTexture:destination->texture
               destinationSlice:slice
               destinationLevel:mip_level
              destinationOrigin:region.origin];
        [encoder endEncoding];
        vg_retain_resource(command, source->buffer);
        vg_retain_resource(command, destination->texture);
    }
    return vg_succeed();
}

vg_metal_status vg_metal_command_buffer_push_debug_group(
    vg_metal_command_buffer buffer_handle, const char *label, uint32_t label_length) {
    vg_clear_error();
    vg_metal_command_buffer_impl *command = (vg_metal_command_buffer_impl *)buffer_handle;
    if (!VG_ALIVE(command, VG_METAL_KIND_COMMAND_BUFFER)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "command buffer handle is null or closed");
    }
    if (command->debug_depth >= VG_METAL_MAX_DEBUG_GROUP_DEPTH) {
        return vg_fail(VG_METAL_ERROR_LIMIT_EXCEEDED,
                       "debug group depth %u exceeds %u", command->debug_depth,
                       VG_METAL_MAX_DEBUG_GROUP_DEPTH);
    }
    char label_buffer[VG_METAL_MAX_LABEL_BYTES];
    if (!vg_copy_label(label, label_length, label_buffer, sizeof(label_buffer),
                       "debug group label")) {
        return VG_METAL_ERROR_LIMIT_EXCEEDED;
    }
    if (label_length == 0) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "debug group label is empty");
    }
    @autoreleasepool {
        NSString *string = [[NSString alloc] initWithBytes:label length:label_length
                                                  encoding:NSUTF8StringEncoding];
        if (string == nil) {
            return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                           "debug group label is not valid UTF-8");
        }
        [command->command_buffer pushDebugGroup:string];
        [string release];
    }
    command->debug_depth += 1;
    return vg_succeed();
}

vg_metal_status vg_metal_command_buffer_pop_debug_group(
    vg_metal_command_buffer buffer_handle) {
    vg_clear_error();
    vg_metal_command_buffer_impl *command = (vg_metal_command_buffer_impl *)buffer_handle;
    if (!VG_ALIVE(command, VG_METAL_KIND_COMMAND_BUFFER)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "command buffer handle is null or closed");
    }
    if (command->debug_depth == 0) {
        return vg_fail(VG_METAL_ERROR_INVALID_STATE, "no debug group is open");
    }
    [command->command_buffer popDebugGroup];
    command->debug_depth -= 1;
    return vg_succeed();
}

vg_metal_status vg_metal_command_buffer_commit(vg_metal_command_buffer buffer_handle) {
    vg_clear_error();
    vg_metal_command_buffer_impl *command = (vg_metal_command_buffer_impl *)buffer_handle;
    if (!VG_ALIVE(command, VG_METAL_KIND_COMMAND_BUFFER)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "command buffer handle is null or closed");
    }
    if (command->encoder != nil || command->in_pass != 0) {
        return vg_fail(VG_METAL_ERROR_INVALID_STATE,
                       "cannot commit with an active render pass");
    }
    if (command->compute_encoder != nil || command->in_compute != 0) {
        return vg_fail(VG_METAL_ERROR_INVALID_STATE,
                       "cannot commit with an active compute pass");
    }
    if (command->committed != 0) {
        return vg_fail(VG_METAL_ERROR_INVALID_STATE, "command buffer is already committed");
    }
    if (command->debug_depth != 0) {
        return vg_fail(VG_METAL_ERROR_INVALID_STATE,
                       "cannot commit with %u open debug groups", command->debug_depth);
    }
    if (command->retain_overflow != 0) {
        return vg_fail(VG_METAL_ERROR_LIMIT_EXCEEDED,
                       "command buffer exceeded %u retained resources",
                       VG_METAL_MAX_RETAINED_RESOURCES);
    }
    if (command->queue == NULL || command->queue->queue == nil) {
        return vg_fail(VG_METAL_ERROR_INVALID_STATE, "command buffer queue is closed");
    }
    @autoreleasepool {
        [command->command_buffer commit];
    }
    command->committed = 1;
    if (command->queue->last_command_buffer != nil) {
        [command->queue->last_command_buffer release];
    }
    command->queue->last_command_buffer = [command->command_buffer retain];
    return vg_succeed();
}

vg_metal_status vg_metal_command_buffer_wait(vg_metal_command_buffer buffer_handle) {
    vg_clear_error();
    vg_metal_command_buffer_impl *command = (vg_metal_command_buffer_impl *)buffer_handle;
    if (!VG_ALIVE(command, VG_METAL_KIND_COMMAND_BUFFER) ||
        command->command_buffer == nil) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "command buffer handle is null or closed");
    }
    if (command->committed == 0) {
        return vg_fail(VG_METAL_ERROR_INVALID_STATE,
                       "command buffer must be committed before waiting");
    }
    @autoreleasepool {
        [command->command_buffer waitUntilCompleted];
    }
    command->waited = 1;
    NSError *error = [command->command_buffer error];
    if (error != nil) {
        vg_copy_ns_error(error, command->error_text, sizeof(command->error_text));
        NSUInteger code = [error code];
        /* 11 is MTLCommandBufferErrorDeviceRemoved. The SDK deprecates the
           constant on Apple Silicon but older systems can still report it. */
        if (code == 11) {
            return vg_fail(VG_METAL_ERROR_DEVICE_LOST,
                           "Metal device was removed: %s", command->error_text);
        }
        if (code == MTLCommandBufferErrorOutOfMemory) {
            return vg_fail(VG_METAL_ERROR_OUT_OF_MEMORY,
                           "Metal command buffer ran out of memory: %s",
                           command->error_text);
        }
        return vg_fail(VG_METAL_ERROR_INTERNAL,
                       "Metal command buffer failed: %s", command->error_text);
    }
    if ([command->command_buffer status] == MTLCommandBufferStatusError) {
        return vg_fail(VG_METAL_ERROR_INTERNAL,
                       "Metal command buffer reported an error");
    }
    return vg_succeed();
}

uint32_t vg_metal_command_buffer_status(vg_metal_command_buffer buffer_handle) {
    vg_metal_command_buffer_impl *command = (vg_metal_command_buffer_impl *)buffer_handle;
    if (!VG_ALIVE(command, VG_METAL_KIND_COMMAND_BUFFER) ||
        command->command_buffer == nil) {
        return VG_METAL_COMMAND_STATUS_ERROR;
    }
    switch ([command->command_buffer status]) {
        case MTLCommandBufferStatusNotEnqueued:
            return VG_METAL_COMMAND_STATUS_NOT_ENQUEUED;
        case MTLCommandBufferStatusEnqueued:
            return VG_METAL_COMMAND_STATUS_ENQUEUED;
        case MTLCommandBufferStatusCommitted:
            return VG_METAL_COMMAND_STATUS_COMMITTED;
        case MTLCommandBufferStatusScheduled:
            return VG_METAL_COMMAND_STATUS_SCHEDULED;
        case MTLCommandBufferStatusCompleted:
            return VG_METAL_COMMAND_STATUS_COMPLETED;
        case MTLCommandBufferStatusError:
        default:
            return VG_METAL_COMMAND_STATUS_ERROR;
    }
}

const char *vg_metal_command_buffer_error_text(vg_metal_command_buffer buffer_handle) {
    vg_metal_command_buffer_impl *command = (vg_metal_command_buffer_impl *)buffer_handle;
    if (!VG_ALIVE(command, VG_METAL_KIND_COMMAND_BUFFER)) {
        return "";
    }
    return command->error_text;
}

/* ------------------------------------------------------------------------- */
/* Fence                                                                     */
/* ------------------------------------------------------------------------- */

vg_metal_status vg_metal_fence_create(vg_metal_device device_handle,
                                      vg_metal_fence *out_fence) {
    vg_clear_error();
    vg_metal_device_impl *device = (vg_metal_device_impl *)device_handle;
    if (!vg_device_alive(device)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "device handle is null or closed");
    }
    if (out_fence == NULL) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "out_fence is null");
    }
    *out_fence = NULL;
    if (device->object_count >= VG_METAL_MAX_DEVICE_OBJECTS) {
        return vg_fail(VG_METAL_ERROR_LIMIT_EXCEEDED,
                       "device object limit %u exceeded", VG_METAL_MAX_DEVICE_OBJECTS);
    }
    @autoreleasepool {
        id<MTLFence> fence = [device->device newFence];
        if (fence == nil) {
            return vg_fail(VG_METAL_ERROR_OUT_OF_MEMORY,
                           "Metal could not create a fence");
        }
        vg_metal_fence_impl *result =
            (vg_metal_fence_impl *)calloc(1, sizeof(vg_metal_fence_impl));
        if (result == NULL) {
            [fence release];
            return vg_fail(VG_METAL_ERROR_OUT_OF_MEMORY,
                           "cannot allocate the Metal fence handle");
        }
        vg_object_prepare(&result->base, VG_METAL_KIND_FENCE, device);
        result->fence = fence;
        *out_fence = (vg_metal_fence)result;
    }
    return vg_succeed();
}

static void vg_metal_fence_destroy_impl(vg_metal_fence_impl *fence) {
    if (fence == NULL) {
        return;
    }
    if (fence->fence != nil) {
        [fence->fence release];
        fence->fence = nil;
    }
    vg_device_unlink(&fence->base);
    fence->base.alive = 0;
    fence->base.magic = 0;
    free(fence);
}

void vg_metal_fence_destroy(vg_metal_fence fence_handle) {
    vg_metal_fence_impl *fence = (vg_metal_fence_impl *)fence_handle;
    if (!VG_ALIVE(fence, VG_METAL_KIND_FENCE)) {
        return;
    }
    vg_clear_error();
    vg_metal_fence_destroy_impl(fence);
}

static vg_metal_status vg_fence_encode(vg_metal_command_buffer_impl *command,
                                       vg_metal_fence_impl *fence,
                                       BOOL update) {
    if (!VG_ALIVE(command, VG_METAL_KIND_COMMAND_BUFFER)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "command buffer handle is null or closed");
    }
    if (!VG_ALIVE(fence, VG_METAL_KIND_FENCE) || fence->fence == nil) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "fence handle is null or closed");
    }
    if (fence->base.device != command->base.device) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "fence belongs to another device");
    }
    if (command->committed != 0) {
        return vg_fail(VG_METAL_ERROR_INVALID_STATE,
                       "cannot encode a fence after commit");
    }
    @autoreleasepool {
        if (command->encoder != nil) {
            if (update) {
                [command->encoder updateFence:fence->fence
                                  afterStages:MTLRenderStageFragment];
            } else {
                [command->encoder waitForFence:fence->fence
                                  beforeStages:MTLRenderStageFragment];
            }
        } else if (command->compute_encoder != nil) {
            if (update) {
                [command->compute_encoder updateFence:fence->fence];
            } else {
                [command->compute_encoder waitForFence:fence->fence];
            }
        } else {
            id<MTLBlitCommandEncoder> encoder = [command->command_buffer blitCommandEncoder];
            if (encoder == nil) {
                return vg_fail(VG_METAL_ERROR_INTERNAL,
                               "Metal could not create a blit encoder for the fence");
            }
            if (update) {
                [encoder updateFence:fence->fence];
            } else {
                [encoder waitForFence:fence->fence];
            }
            [encoder endEncoding];
        }
        vg_retain_resource(command, fence->fence);
    }
    return vg_succeed();
}

vg_metal_status vg_metal_command_buffer_update_fence(
    vg_metal_command_buffer buffer_handle, vg_metal_fence fence_handle) {
    vg_clear_error();
    return vg_fence_encode((vg_metal_command_buffer_impl *)buffer_handle,
                           (vg_metal_fence_impl *)fence_handle, YES);
}

vg_metal_status vg_metal_command_buffer_wait_fence(
    vg_metal_command_buffer buffer_handle, vg_metal_fence fence_handle) {
    vg_clear_error();
    return vg_fence_encode((vg_metal_command_buffer_impl *)buffer_handle,
                           (vg_metal_fence_impl *)fence_handle, NO);
}

/* ------------------------------------------------------------------------- */
/* Heap                                                                      */
/* ------------------------------------------------------------------------- */

vg_metal_status vg_metal_heap_create(vg_metal_device device_handle, uint64_t size,
                                     uint32_t storage_mode, const char *label,
                                     uint32_t label_length, vg_metal_heap *out_heap) {
    vg_clear_error();
    vg_metal_device_impl *device = (vg_metal_device_impl *)device_handle;
    if (!vg_device_alive(device)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "device handle is null or closed");
    }
    if (out_heap == NULL) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "out_heap is null");
    }
    *out_heap = NULL;
    if (size == 0 || size > VG_METAL_MAX_BUFFER_BYTES ||
        size > (uint64_t)device->max_buffer_length) {
        return vg_fail(VG_METAL_ERROR_LIMIT_EXCEEDED,
                       "heap size %llu is outside the device limit",
                       (unsigned long long)size);
    }
    if (!vg_valid_storage_mode(storage_mode)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "invalid heap storage mode %u", storage_mode);
    }
    char label_buffer[VG_METAL_MAX_LABEL_BYTES];
    if (!vg_copy_label(label, label_length, label_buffer, sizeof(label_buffer),
                       "heap label")) {
        return VG_METAL_ERROR_LIMIT_EXCEEDED;
    }
    if (device->object_count >= VG_METAL_MAX_DEVICE_OBJECTS) {
        return vg_fail(VG_METAL_ERROR_LIMIT_EXCEEDED,
                       "device object limit %u exceeded", VG_METAL_MAX_DEVICE_OBJECTS);
    }
    @autoreleasepool {
        MTLHeapDescriptor *descriptor = [[MTLHeapDescriptor alloc] init];
        descriptor.size = (NSUInteger)size;
        descriptor.storageMode = vg_storage_mode(storage_mode);
        descriptor.cpuCacheMode = MTLCPUCacheModeDefaultCache;
        id<MTLHeap> heap = [device->device newHeapWithDescriptor:descriptor];
        [descriptor release];
        if (heap == nil) {
            return vg_fail(VG_METAL_ERROR_OUT_OF_MEMORY,
                           "Metal could not allocate a %llu-byte heap",
                           (unsigned long long)size);
        }
        vg_metal_heap_impl *result =
            (vg_metal_heap_impl *)calloc(1, sizeof(vg_metal_heap_impl));
        if (result == NULL) {
            [heap release];
            return vg_fail(VG_METAL_ERROR_OUT_OF_MEMORY,
                           "cannot allocate the Metal heap handle");
        }
        vg_object_prepare(&result->base, VG_METAL_KIND_HEAP, device);
        result->heap = heap;
        result->size = (uint64_t)[heap size];
        result->storage_mode = storage_mode;
        vg_set_object_label(heap, label, label_length);
        *out_heap = (vg_metal_heap)result;
    }
    return vg_succeed();
}

static void vg_metal_heap_destroy_impl(vg_metal_heap_impl *heap) {
    if (heap == NULL) {
        return;
    }
    if (heap->heap != nil) {
        [heap->heap release];
        heap->heap = nil;
    }
    vg_device_unlink(&heap->base);
    heap->base.alive = 0;
    heap->base.magic = 0;
    free(heap);
}

void vg_metal_heap_destroy(vg_metal_heap heap_handle) {
    vg_metal_heap_impl *heap = (vg_metal_heap_impl *)heap_handle;
    if (!VG_ALIVE(heap, VG_METAL_KIND_HEAP)) {
        return;
    }
    vg_clear_error();
    vg_metal_heap_destroy_impl(heap);
}

uint64_t vg_metal_heap_size(vg_metal_heap heap_handle) {
    vg_metal_heap_impl *heap = (vg_metal_heap_impl *)heap_handle;
    return VG_ALIVE(heap, VG_METAL_KIND_HEAP) ? heap->size : 0;
}

uint64_t vg_metal_heap_used_bytes(vg_metal_heap heap_handle) {
    vg_metal_heap_impl *heap = (vg_metal_heap_impl *)heap_handle;
    if (!VG_ALIVE(heap, VG_METAL_KIND_HEAP)) {
        return 0;
    }
    return (uint64_t)[heap->heap usedSize];
}

uint64_t vg_metal_heap_max_available_size(vg_metal_heap heap_handle) {
    vg_metal_heap_impl *heap = (vg_metal_heap_impl *)heap_handle;
    if (!VG_ALIVE(heap, VG_METAL_KIND_HEAP)) {
        return 0;
    }
    return (uint64_t)[heap->heap maxAvailableSizeWithAlignment:16];
}

uint32_t vg_metal_heap_storage_mode(vg_metal_heap heap_handle) {
    vg_metal_heap_impl *heap = (vg_metal_heap_impl *)heap_handle;
    return VG_ALIVE(heap, VG_METAL_KIND_HEAP)
               ? heap->storage_mode
               : UINT32_MAX;
}

vg_metal_status vg_metal_heap_set_purgeable(vg_metal_heap heap_handle,
                                            uint32_t state, uint32_t *out_previous_state) {
    vg_clear_error();
    vg_metal_heap_impl *heap = (vg_metal_heap_impl *)heap_handle;
    if (!VG_ALIVE(heap, VG_METAL_KIND_HEAP)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "heap handle is null or closed");
    }
    if (state < MTLPurgeableStateKeepCurrent || state > MTLPurgeableStateEmpty) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "invalid purgeable state %u", state);
    }
    MTLPurgeableState previous = [heap->heap setPurgeableState:(MTLPurgeableState)state];
    if (out_previous_state != NULL) {
        *out_previous_state = (uint32_t)previous;
    }
    return vg_succeed();
}

vg_metal_status vg_metal_buffer_create_in_heap(vg_metal_heap heap_handle,
                                               uint64_t size, const char *label,
                                               uint32_t label_length,
                                               vg_metal_buffer *out_buffer) {
    vg_clear_error();
    vg_metal_heap_impl *heap = (vg_metal_heap_impl *)heap_handle;
    if (!VG_ALIVE(heap, VG_METAL_KIND_HEAP)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "heap handle is null or closed");
    }
    if (out_buffer == NULL) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "out_buffer is null");
    }
    *out_buffer = NULL;
    if (size == 0 || size > heap->size) {
        return vg_fail(VG_METAL_ERROR_LIMIT_EXCEEDED,
                       "buffer size %llu exceeds heap size %llu",
                       (unsigned long long)size, (unsigned long long)heap->size);
    }
    if (heap->base.device->object_count >= VG_METAL_MAX_DEVICE_OBJECTS) {
        return vg_fail(VG_METAL_ERROR_LIMIT_EXCEEDED,
                       "device object limit %u exceeded", VG_METAL_MAX_DEVICE_OBJECTS);
    }
    char label_buffer[VG_METAL_MAX_LABEL_BYTES];
    if (!vg_copy_label(label, label_length, label_buffer, sizeof(label_buffer),
                       "buffer label")) {
        return VG_METAL_ERROR_LIMIT_EXCEEDED;
    }
    @autoreleasepool {
        id<MTLBuffer> buffer =
            [heap->heap newBufferWithLength:(NSUInteger)size
                                    options:vg_resource_options(heap->storage_mode)];
        if (buffer == nil) {
            return vg_fail(VG_METAL_ERROR_OUT_OF_MEMORY,
                           "Metal could not allocate a %llu-byte buffer in the heap",
                           (unsigned long long)size);
        }
        vg_metal_buffer_impl *result =
            (vg_metal_buffer_impl *)calloc(1, sizeof(vg_metal_buffer_impl));
        if (result == NULL) {
            [buffer release];
            return vg_fail(VG_METAL_ERROR_OUT_OF_MEMORY,
                           "cannot allocate the Metal buffer handle");
        }
        vg_object_prepare(&result->base, VG_METAL_KIND_BUFFER, heap->base.device);
        result->buffer = buffer;
        result->heap_reference = [heap->heap retain];
        result->size = size;
        result->storage_mode = heap->storage_mode;
        vg_set_object_label(buffer, label, label_length);
        *out_buffer = (vg_metal_buffer)result;
    }
    return vg_succeed();
}

vg_metal_status vg_metal_texture_create_in_heap(vg_metal_heap heap_handle,
                                                const vg_metal_texture_desc *desc,
                                                const char *label, uint32_t label_length,
                                                vg_metal_texture *out_texture) {
    vg_clear_error();
    vg_metal_heap_impl *heap = (vg_metal_heap_impl *)heap_handle;
    if (!VG_ALIVE(heap, VG_METAL_KIND_HEAP)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "heap handle is null or closed");
    }
    if (out_texture == NULL) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "out_texture is null");
    }
    *out_texture = NULL;
    if (desc == NULL) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "texture descriptor is null");
    }
    vg_metal_texture_desc effective = *desc;
    effective.storage_mode = heap->storage_mode;
    vg_metal_status validation = vg_texture_desc_validate(heap->base.device, &effective);
    if (validation != VG_METAL_OK) {
        return validation;
    }
    char label_buffer[VG_METAL_MAX_LABEL_BYTES];
    if (!vg_copy_label(label, label_length, label_buffer, sizeof(label_buffer),
                       "texture label")) {
        return VG_METAL_ERROR_LIMIT_EXCEEDED;
    }
    if (heap->base.device->object_count >= VG_METAL_MAX_DEVICE_OBJECTS) {
        return vg_fail(VG_METAL_ERROR_LIMIT_EXCEEDED,
                       "device object limit %u exceeded", VG_METAL_MAX_DEVICE_OBJECTS);
    }
    @autoreleasepool {
        MTLTextureDescriptor *descriptor = [[MTLTextureDescriptor alloc] init];
        descriptor.textureType = vg_texture_type(&effective);
        descriptor.pixelFormat = vg_pixel_format(effective.format);
        descriptor.width = effective.width;
        descriptor.height = effective.height;
        descriptor.depth = effective.depth;
        descriptor.mipmapLevelCount = effective.mip_levels;
        descriptor.arrayLength = effective.array_layers;
        descriptor.sampleCount = effective.sample_count;
        descriptor.storageMode = vg_storage_mode(effective.storage_mode);
        descriptor.usage = vg_texture_usage(effective.usage);
        id<MTLTexture> texture = [heap->heap newTextureWithDescriptor:descriptor];
        [descriptor release];
        if (texture == nil) {
            return vg_fail(VG_METAL_ERROR_OUT_OF_MEMORY,
                           "Metal could not allocate the texture in the heap");
        }
        vg_metal_status finished = vg_texture_finish(
            heap->base.device, texture, [heap->heap retain], &effective,
            label, label_length, out_texture);
        return finished;
    }
}

/* ------------------------------------------------------------------------- */
/* Surface and drawable                                                      */
/* ------------------------------------------------------------------------- */

vg_metal_status vg_metal_surface_create(vg_metal_device device_handle,
                                        uint32_t width, uint32_t height,
                                        uint32_t format,
                                        vg_metal_surface *out_surface) {
    vg_clear_error();
    vg_metal_device_impl *device = (vg_metal_device_impl *)device_handle;
    if (!vg_device_alive(device)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "device handle is null or closed");
    }
    if (out_surface == NULL) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "out_surface is null");
    }
    *out_surface = NULL;
    if (width == 0 || height == 0 ||
        width > VG_METAL_MAX_TEXTURE_DIMENSION ||
        height > VG_METAL_MAX_TEXTURE_DIMENSION) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "surface dimensions %ux%u are invalid", width, height);
    }
    if (format != VG_METAL_FORMAT_BGRA8_UNORM &&
        format != VG_METAL_FORMAT_BGRA8_UNORM_SRGB &&
        format != VG_METAL_FORMAT_RGBA16_FLOAT) {
        return vg_fail(VG_METAL_ERROR_UNSUPPORTED,
                       "surface format %u is not a presentable format", format);
    }
    if (device->object_count >= VG_METAL_MAX_DEVICE_OBJECTS) {
        return vg_fail(VG_METAL_ERROR_LIMIT_EXCEEDED,
                       "device object limit %u exceeded", VG_METAL_MAX_DEVICE_OBJECTS);
    }
    @autoreleasepool {
        CAMetalLayer *layer = [[CAMetalLayer alloc] init];
        layer.device = device->device;
        layer.pixelFormat = vg_pixel_format(format);
        layer.framebufferOnly = NO;
        layer.drawableSize = CGSizeMake(width, height);
        layer.maximumDrawableCount = 3;
        layer.allowsNextDrawableTimeout = YES;
        vg_metal_surface_impl *result =
            (vg_metal_surface_impl *)calloc(1, sizeof(vg_metal_surface_impl));
        if (result == NULL) {
            [layer release];
            return vg_fail(VG_METAL_ERROR_OUT_OF_MEMORY,
                           "cannot allocate the surface handle");
        }
        vg_object_prepare(&result->base, VG_METAL_KIND_SURFACE, device);
        result->layer = layer;
        result->width = width;
        result->height = height;
        result->format = format;
        *out_surface = (vg_metal_surface)result;
    }
    return vg_succeed();
}

static void vg_metal_surface_destroy_impl(vg_metal_surface_impl *surface) {
    if (surface == NULL) {
        return;
    }
    if (surface->layer != nil) {
        [surface->layer release];
        surface->layer = nil;
    }
    vg_device_unlink(&surface->base);
    surface->base.alive = 0;
    surface->base.magic = 0;
    free(surface);
}

void vg_metal_surface_destroy(vg_metal_surface surface_handle) {
    vg_metal_surface_impl *surface = (vg_metal_surface_impl *)surface_handle;
    if (!VG_ALIVE(surface, VG_METAL_KIND_SURFACE)) {
        return;
    }
    vg_clear_error();
    vg_metal_surface_destroy_impl(surface);
}

vg_metal_status vg_metal_surface_resize(vg_metal_surface surface_handle,
                                        uint32_t width, uint32_t height) {
    vg_clear_error();
    vg_metal_surface_impl *surface = (vg_metal_surface_impl *)surface_handle;
    if (!VG_ALIVE(surface, VG_METAL_KIND_SURFACE)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "surface handle is null or closed");
    }
    if (width == 0 || height == 0 ||
        width > VG_METAL_MAX_TEXTURE_DIMENSION ||
        height > VG_METAL_MAX_TEXTURE_DIMENSION) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "surface dimensions %ux%u are invalid", width, height);
    }
    @autoreleasepool {
        surface->layer.drawableSize = CGSizeMake(width, height);
    }
    surface->width = width;
    surface->height = height;
    return vg_succeed();
}

uint32_t vg_metal_surface_width(vg_metal_surface surface_handle) {
    vg_metal_surface_impl *surface = (vg_metal_surface_impl *)surface_handle;
    return VG_ALIVE(surface, VG_METAL_KIND_SURFACE) ? surface->width : 0;
}

uint32_t vg_metal_surface_height(vg_metal_surface surface_handle) {
    vg_metal_surface_impl *surface = (vg_metal_surface_impl *)surface_handle;
    return VG_ALIVE(surface, VG_METAL_KIND_SURFACE) ? surface->height : 0;
}

uint32_t vg_metal_surface_format(vg_metal_surface surface_handle) {
    vg_metal_surface_impl *surface = (vg_metal_surface_impl *)surface_handle;
    return VG_ALIVE(surface, VG_METAL_KIND_SURFACE) ? surface->format : 0;
}

vg_metal_status vg_metal_surface_next_drawable(vg_metal_surface surface_handle,
                                               vg_metal_drawable *out_drawable) {
    vg_clear_error();
    vg_metal_surface_impl *surface = (vg_metal_surface_impl *)surface_handle;
    if (!VG_ALIVE(surface, VG_METAL_KIND_SURFACE)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "surface handle is null or closed");
    }
    if (out_drawable == NULL) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "out_drawable is null");
    }
    *out_drawable = NULL;
    if (surface->base.device->object_count >= VG_METAL_MAX_DEVICE_OBJECTS) {
        return vg_fail(VG_METAL_ERROR_LIMIT_EXCEEDED,
                       "device object limit %u exceeded", VG_METAL_MAX_DEVICE_OBJECTS);
    }
    @autoreleasepool {
        id<CAMetalDrawable> drawable = [surface->layer nextDrawable];
        if (drawable == nil) {
            return vg_fail(VG_METAL_ERROR_TIMEOUT,
                           "CAMetalLayer produced no drawable");
        }
        vg_metal_drawable_impl *result =
            (vg_metal_drawable_impl *)calloc(1, sizeof(vg_metal_drawable_impl));
        if (result == NULL) {
            return vg_fail(VG_METAL_ERROR_OUT_OF_MEMORY,
                           "cannot allocate the drawable handle");
        }
        vg_object_prepare(&result->base, VG_METAL_KIND_DRAWABLE,
                          surface->base.device);
        result->drawable = [drawable retain];
        result->texture = NULL;
        result->presented = 0;
        *out_drawable = (vg_metal_drawable)result;
    }
    return vg_succeed();
}

vg_metal_status vg_metal_drawable_texture(vg_metal_drawable drawable_handle,
                                          vg_metal_texture *out_texture) {
    vg_clear_error();
    vg_metal_drawable_impl *drawable = (vg_metal_drawable_impl *)drawable_handle;
    if (!VG_ALIVE(drawable, VG_METAL_KIND_DRAWABLE) ||
        drawable->drawable == nil) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "drawable handle is null or closed");
    }
    if (out_texture == NULL) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT, "out_texture is null");
    }
    *out_texture = NULL;
    if (drawable->presented != 0) {
        return vg_fail(VG_METAL_ERROR_INVALID_STATE,
                       "drawable texture is invalid after present");
    }
    if (drawable->texture == NULL) {
        id<MTLTexture> texture = [drawable->drawable texture];
        if (texture == nil) {
            return vg_fail(VG_METAL_ERROR_SURFACE_LOST,
                           "drawable has no texture");
        }
        vg_metal_texture_impl *wrapper =
            (vg_metal_texture_impl *)calloc(1, sizeof(vg_metal_texture_impl));
        if (wrapper == NULL) {
            return vg_fail(VG_METAL_ERROR_OUT_OF_MEMORY,
                           "cannot allocate the drawable texture handle");
        }
        vg_object_prepare(&wrapper->base, VG_METAL_KIND_TEXTURE,
                          drawable->base.device);
        wrapper->base.borrowed = 1;
        wrapper->texture = [texture retain];
        wrapper->width = (uint32_t)texture.width;
        wrapper->height = (uint32_t)texture.height;
        wrapper->depth = 1;
        wrapper->mip_levels = 1;
        wrapper->array_layers = 1;
        wrapper->sample_count = 1;
        wrapper->storage_mode = VG_METAL_STORAGE_PRIVATE;
        switch (texture.pixelFormat) {
            case MTLPixelFormatBGRA8Unorm:
                wrapper->format = VG_METAL_FORMAT_BGRA8_UNORM;
                break;
            case MTLPixelFormatBGRA8Unorm_sRGB:
                wrapper->format = VG_METAL_FORMAT_BGRA8_UNORM_SRGB;
                break;
            case MTLPixelFormatRGBA16Float:
                wrapper->format = VG_METAL_FORMAT_RGBA16_FLOAT;
                break;
            default:
                wrapper->format = VG_METAL_FORMAT_BGRA8_UNORM;
                break;
        }
        wrapper->usage = VG_METAL_TEXTURE_USAGE_RENDER_TARGET |
                         VG_METAL_TEXTURE_USAGE_SAMPLED;
        wrapper->valid = 1;
        drawable->texture = wrapper;
    }
    *out_texture = (vg_metal_texture)drawable->texture;
    return vg_succeed();
}

vg_metal_status vg_metal_drawable_present(vg_metal_drawable drawable_handle) {
    vg_clear_error();
    vg_metal_drawable_impl *drawable = (vg_metal_drawable_impl *)drawable_handle;
    if (!VG_ALIVE(drawable, VG_METAL_KIND_DRAWABLE) ||
        drawable->drawable == nil) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "drawable handle is null or closed");
    }
    if (drawable->presented != 0) {
        return vg_fail(VG_METAL_ERROR_INVALID_STATE,
                       "drawable has already been presented");
    }
    @autoreleasepool {
        [drawable->drawable present];
    }
    drawable->presented = 1;
    return vg_succeed();
}

static void vg_metal_drawable_destroy_impl(vg_metal_drawable_impl *drawable) {
    if (drawable == NULL) {
        return;
    }
    if (drawable->texture != NULL) {
        vg_metal_texture_impl *texture = drawable->texture;
        drawable->texture = NULL;
        if (texture->texture != nil) {
            [texture->texture release];
            texture->texture = nil;
        }
        texture->valid = 0;
        texture->base.alive = 0;
        texture->base.magic = 0;
        vg_device_unlink(&texture->base);
        free(texture);
    }
    if (drawable->drawable != nil) {
        [drawable->drawable release];
        drawable->drawable = nil;
    }
    vg_device_unlink(&drawable->base);
    drawable->base.alive = 0;
    drawable->base.magic = 0;
    free(drawable);
}

void vg_metal_drawable_destroy(vg_metal_drawable drawable_handle) {
    vg_metal_drawable_impl *drawable = (vg_metal_drawable_impl *)drawable_handle;
    if (!VG_ALIVE(drawable, VG_METAL_KIND_DRAWABLE)) {
        return;
    }
    vg_clear_error();
    vg_metal_drawable_destroy_impl(drawable);
}

vg_metal_status vg_metal_command_buffer_present(vg_metal_command_buffer buffer_handle,
                                                vg_metal_drawable drawable_handle) {
    vg_clear_error();
    vg_metal_command_buffer_impl *command = (vg_metal_command_buffer_impl *)buffer_handle;
    if (!VG_ALIVE(command, VG_METAL_KIND_COMMAND_BUFFER)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "command buffer handle is null or closed");
    }
    if (command->committed == 0) {
        return vg_fail(VG_METAL_ERROR_INVALID_STATE,
                       "command buffer must be committed before present");
    }
    vg_metal_drawable_impl *drawable = (vg_metal_drawable_impl *)drawable_handle;
    if (!VG_ALIVE(drawable, VG_METAL_KIND_DRAWABLE)) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "drawable handle is null or closed");
    }
    if (drawable->base.device != command->base.device) {
        return vg_fail(VG_METAL_ERROR_INVALID_ARGUMENT,
                       "drawable belongs to another device");
    }
    vg_retain_resource(command, drawable->drawable);
    return vg_metal_drawable_present(drawable_handle);
}
