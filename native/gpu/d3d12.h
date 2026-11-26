/*
 * Teyra Direct3D 12 provider: flat C ABI for the C++/COM shim.
 *
 * The shim is the only place that includes d3d12.h, dxgi1_6.h or COM headers.
 * Teyra sees opaque uint64_t handles, fixed-width POD records and typed
 * results. Handles are process-local and are never dereferenced by Teyra.
 *
 * Design rules:
 *  - no hidden thread, no background submission and no implicit wait in a
 *    recording call; every wait is an explicit call with a bounded timeout;
 *  - command lists are single-threaded; the device, queues and fences are
 *    free-threaded COM objects, but a command list/allocator pair must be
 *    recorded and reset by one thread at a time;
 *  - no call inserts a resource barrier. The caller records every transition
 *    and UAV barrier through vd3d12_cmd_barriers or its convenience wrappers;
 *  - descriptors are written explicitly. The shim never allocates a
 *    descriptor ring or compacts a heap;
 *  - resources and COM objects are destroyed by explicit typed destroy calls.
 *    The caller must wait for GPU completion before destroying anything that
 *    may still be referenced by an in-flight command list.
 *
 * ABI: Windows x86_64 and arm64, C calling convention, natural alignment,
 * fixed-width types only. VD3D12_ABI_VERSION must match the Teyra adapter.
 *
 * Resource states use the D3D12_RESOURCE_STATES numeric values directly
 * (COMMON = 0, VERTEX_AND_CONSTANT_BUFFER = 1, INDEX_BUFFER = 2,
 * RENDER_TARGET = 4, UNORDERED_ACCESS = 8, DEPTH_WRITE = 16,
 * DEPTH_READ = 32, NON_PIXEL_SHADER_RESOURCE = 64,
 * PIXEL_SHADER_RESOURCE = 128, INDIRECT_ARGUMENT = 512,
 * COPY_DEST = 1024, COPY_SOURCE = 2048, GENERIC_READ = 0xAC3).
 * The shim validates bit combinations only where D3D12 requires it and does
 * not substitute a different state.
 */
#ifndef TEYRA_GPU_D3D12_H
#define TEYRA_GPU_D3D12_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef VD3D12_API
#define VD3D12_API
#endif

#define VD3D12_ABI_VERSION 1u
#define VD3D12_MAX_COLOR_ATTACHMENTS 8u
#define VD3D12_MAX_VERTEX_BUFFERS 16u
#define VD3D12_MAX_INPUT_ELEMENTS 32u
#define VD3D12_MAX_BARRIERS 64u
#define VD3D12_ERROR_MESSAGE_BYTES 512u
#define VD3D12_ADAPTER_NAME_BYTES 256u
#define VD3D12_DRIVER_VERSION_BYTES 64u
#define VD3D12_MAX_FRAMES_IN_FLIGHT 3u
#define VD3D12_MAX_SWAPCHAIN_BUFFERS 4u

typedef uint64_t Vd3d12Handle;

typedef enum Vd3d12Result {
    VD3D12_OK = 0,
    VD3D12_INVALID_ARGUMENT = 1,
    VD3D12_INVALID_STATE = 2,
    VD3D12_UNSUPPORTED_FEATURE = 3,
    VD3D12_LIMIT_EXCEEDED = 4,
    VD3D12_OUT_OF_MEMORY = 5,
    VD3D12_DEVICE_LOST = 6,
    VD3D12_SURFACE_LOST = 7,
    VD3D12_SURFACE_OUT_OF_DATE = 8,
    VD3D12_TIMEOUT = 9,
    VD3D12_SHADER_INVALID = 10,
    VD3D12_PIPELINE_INVALID = 11,
    VD3D12_RESOURCE_CLOSED = 12,
    VD3D12_NOT_READY = 13,
    VD3D12_VALIDATION_FAILED = 14,
    VD3D12_BACKEND_MISMATCH = 15,
    VD3D12_BACKEND_UNAVAILABLE = 16,
    VD3D12_INTERNAL = 17
} Vd3d12Result;

/* Fixed-size diagnostic copy. `message` is always NUL-terminated when
 * messageBytes is in 0..VD3D12_ERROR_MESSAGE_BYTES-1. */
typedef struct Vd3d12Error {
    int32_t kind;
    int32_t hresult;
    uint32_t messageBytes;
    uint32_t reserved;
    char message[VD3D12_ERROR_MESSAGE_BYTES];
} Vd3d12Error;

#define VD3D12_DEVICE_DEBUG 0x1u
#define VD3D12_DEVICE_GPU_VALIDATION 0x2u
#define VD3D12_DEVICE_ALLOW_SOFTWARE 0x4u
#define VD3D12_DEVICE_HIGH_PERFORMANCE 0x8u
#define VD3D12_DEVICE_COMPUTE_QUEUE 0x10u
#define VD3D12_DEVICE_COPY_QUEUE 0x20u

#define VD3D12_FEATURE_LEVEL_11_0 0xB000u
#define VD3D12_FEATURE_LEVEL_11_1 0xB100u
#define VD3D12_FEATURE_LEVEL_12_0 0xC000u
#define VD3D12_FEATURE_LEVEL_12_1 0xC100u
#define VD3D12_FEATURE_LEVEL_12_2 0xC200u

#define VD3D12_ADAPTER_FLAG_SOFTWARE 0x1u
#define VD3D12_ADAPTER_FLAG_UMA 0x2u
#define VD3D12_ADAPTER_FLAG_CACHE_COHERENT_UMA 0x4u
#define VD3D12_ADAPTER_FLAG_TILE_BASED 0x8u

#define VD3D12_DEVICE_CAP_DEBUG 0x1u
#define VD3D12_DEVICE_CAP_COMPUTE_QUEUE 0x2u
#define VD3D12_DEVICE_CAP_COPY_QUEUE 0x4u
#define VD3D12_DEVICE_CAP_TEARING 0x8u
#define VD3D12_DEVICE_CAP_UMA 0x10u
#define VD3D12_DEVICE_CAP_ENHANCED_BARRIERS 0x20u

#define VD3D12_HEAP_DEFAULT 0u
#define VD3D12_HEAP_UPLOAD 1u
#define VD3D12_HEAP_READBACK 2u
#define VD3D12_HEAP_CUSTOM 3u

#define VD3D12_BUFFER_VERTEX 0x1u
#define VD3D12_BUFFER_INDEX 0x2u
#define VD3D12_BUFFER_UNIFORM 0x4u
#define VD3D12_BUFFER_STORAGE 0x8u
#define VD3D12_BUFFER_INDIRECT 0x10u
#define VD3D12_BUFFER_COPY_SOURCE 0x20u
#define VD3D12_BUFFER_COPY_DESTINATION 0x40u
#define VD3D12_BUFFER_MAP_READ 0x80u
#define VD3D12_BUFFER_MAP_WRITE 0x100u

#define VD3D12_TEXTURE_SAMPLED 0x1u
#define VD3D12_TEXTURE_STORAGE 0x2u
#define VD3D12_TEXTURE_COLOR_ATTACHMENT 0x4u
#define VD3D12_TEXTURE_DEPTH_STENCIL_ATTACHMENT 0x8u
#define VD3D12_TEXTURE_COPY_SOURCE 0x10u
#define VD3D12_TEXTURE_COPY_DESTINATION 0x20u

#define VD3D12_TEXTURE_CUBE 0x1u
#define VD3D12_TEXTURE_CUBE_ARRAY 0x2u

#define VD3D12_DIMENSION_1D 0u
#define VD3D12_DIMENSION_2D 1u
#define VD3D12_DIMENSION_3D 2u

#define VD3D12_DESCRIPTOR_CBV_SRV_UAV 0u
#define VD3D12_DESCRIPTOR_SAMPLER 1u
#define VD3D12_DESCRIPTOR_RTV 2u
#define VD3D12_DESCRIPTOR_DSV 3u

#define VD3D12_DESCRIPTOR_HEAP_SHADER_VISIBLE 0x1u

#define VD3D12_ROOT_SIGNATURE_ALLOW_IA 0x1u
#define VD3D12_ROOT_SIGNATURE_DENY_VERTEX 0x2u
#define VD3D12_ROOT_SIGNATURE_DENY_HULL 0x4u
#define VD3D12_ROOT_SIGNATURE_DENY_DOMAIN 0x8u
#define VD3D12_ROOT_SIGNATURE_DENY_GEOMETRY 0x10u
#define VD3D12_ROOT_SIGNATURE_DENY_PIXEL 0x20u
#define VD3D12_ROOT_SIGNATURE_DENY_AMPLIFICATION 0x40u
#define VD3D12_ROOT_SIGNATURE_DENY_MESH 0x80u

#define VD3D12_PARAMETER_CONSTANTS 0
#define VD3D12_PARAMETER_SRV_TABLE 1
#define VD3D12_PARAMETER_UAV_TABLE 2
#define VD3D12_PARAMETER_CBV_TABLE 3
#define VD3D12_PARAMETER_SAMPLER_TABLE 4

#define VD3D12_SHADER_DXIL 0u
#define VD3D12_SHADER_HLSL 1u
#define VD3D12_SHADER_DEBUG 0x1u
#define VD3D12_SHADER_AVOID_FLOW_CONTROL 0x2u
#define VD3D12_SHADER_PREFER_FLOW_CONTROL 0x4u

#define VD3D12_COMMAND_LIST_DIRECT 0u
#define VD3D12_COMMAND_LIST_BUNDLE 1u
#define VD3D12_COMMAND_LIST_COMPUTE 2u
#define VD3D12_COMMAND_LIST_COPY 3u

#define VD3D12_QUEUE_DIRECT 0u
#define VD3D12_QUEUE_COMPUTE 1u
#define VD3D12_QUEUE_COPY 2u

#define VD3D12_LOAD_LOAD 0u
#define VD3D12_LOAD_CLEAR 1u
#define VD3D12_LOAD_DONT_CARE 2u
#define VD3D12_STORE_STORE 0u
#define VD3D12_STORE_DONT_CARE 1u

#define VD3D12_BARRIER_TRANSITION 0u
#define VD3D12_BARRIER_UAV 1u
#define VD3D12_BARRIER_ALIASING 2u
#define VD3D12_BARRIER_FLAG_NONE 0u
#define VD3D12_BARRIER_FLAG_BEGIN_ONLY 0x1u
#define VD3D12_BARRIER_FLAG_END_ONLY 0x2u

#define VD3D12_INDIRECT_DRAW 0u
#define VD3D12_INDIRECT_DRAW_INDEXED 1u
#define VD3D12_INDIRECT_DISPATCH 2u

#define VD3D12_QUERY_HEAP_OCCLUSION 0u
#define VD3D12_QUERY_HEAP_TIMESTAMP 1u
#define VD3D12_QUERY_HEAP_PIPELINE_STATISTICS 2u
/* Binary occlusion is a query type in an occlusion heap, not a native heap
 * type. The provider accepts 3 here and creates an occlusion heap. */
#define VD3D12_QUERY_HEAP_BINARY_OCCLUSION 3u

#define VD3D12_QUERY_OCCLUSION 0u
#define VD3D12_QUERY_BINARY_OCCLUSION 1u
#define VD3D12_QUERY_TIMESTAMP 2u
#define VD3D12_QUERY_PIPELINE_STATISTICS 3u

#define VD3D12_PRESENT_FIFO 0u
#define VD3D12_PRESENT_MAILBOX 1u
#define VD3D12_PRESENT_IMMEDIATE 2u
#define VD3D12_PRESENT_FIFO_RELAXED 3u

#define VD3D12_COLOR_SPACE_SRGB 0u
#define VD3D12_COLOR_SPACE_DISPLAY_P3 1u
#define VD3D12_COLOR_SPACE_HDR10_ST2084 2u
#define VD3D12_COLOR_SPACE_LINEAR_SCRGB 3u

#define VD3D12_SWAPCHAIN_ALLOW_TEARING 0x1u
#define VD3D12_OFFSCREEN_DEPTH 0x1u
#define VD3D12_OFFSCREEN_STORAGE 0x2u
#define VD3D12_OFFSCREEN_COPY_SOURCE 0x4u

/* D3D12_RESOURCE_STATES values accepted by transitions. */
#define VD3D12_STATE_COMMON 0x0u
#define VD3D12_STATE_VERTEX_AND_CONSTANT_BUFFER 0x1u
#define VD3D12_STATE_INDEX_BUFFER 0x2u
#define VD3D12_STATE_RENDER_TARGET 0x4u
#define VD3D12_STATE_UNORDERED_ACCESS 0x8u
#define VD3D12_STATE_DEPTH_WRITE 0x10u
#define VD3D12_STATE_DEPTH_READ 0x20u
#define VD3D12_STATE_NON_PIXEL_SHADER_RESOURCE 0x40u
#define VD3D12_STATE_PIXEL_SHADER_RESOURCE 0x80u
#define VD3D12_STATE_INDIRECT_ARGUMENT 0x200u
#define VD3D12_STATE_COPY_DEST 0x400u
#define VD3D12_STATE_COPY_SOURCE 0x800u
#define VD3D12_STATE_GENERIC_READ 0xAC3u

/* D3D12_SRV_DIMENSION / D3D12_UAV_DIMENSION / D3D12_RTV_DIMENSION values.
 * The shim accepts the D3D12 numeric values so a portable adapter does not
 * need a second translation table. */
#define VD3D12_VIEW_DIMENSION_UNKNOWN 0u
#define VD3D12_VIEW_DIMENSION_BUFFER 1u
#define VD3D12_VIEW_DIMENSION_TEXTURE1D 2u
#define VD3D12_VIEW_DIMENSION_TEXTURE1D_ARRAY 3u
#define VD3D12_VIEW_DIMENSION_TEXTURE2D 4u
#define VD3D12_VIEW_DIMENSION_TEXTURE2D_ARRAY 5u
#define VD3D12_VIEW_DIMENSION_TEXTURE2DMS 6u
#define VD3D12_VIEW_DIMENSION_TEXTURE2DMS_ARRAY 7u
#define VD3D12_VIEW_DIMENSION_TEXTURE3D 8u
#define VD3D12_VIEW_DIMENSION_TEXTURECUBE 9u
#define VD3D12_VIEW_DIMENSION_TEXTURECUBE_ARRAY 10u

/* D3D12_DSV_DIMENSION values. These differ from the SRV/UAV enum values. */
#define VD3D12_DSV_DIMENSION_TEXTURE1D 1u
#define VD3D12_DSV_DIMENSION_TEXTURE1D_ARRAY 2u
#define VD3D12_DSV_DIMENSION_TEXTURE2D 3u
#define VD3D12_DSV_DIMENSION_TEXTURE2D_ARRAY 4u
#define VD3D12_DSV_DIMENSION_TEXTURE2DMS 5u
#define VD3D12_DSV_DIMENSION_TEXTURE2DMS_ARRAY 6u

typedef struct Vd3d12DeviceDesc {
    const char* applicationName;
    uint32_t applicationVersion;
    int32_t adapterIndex; /* -1 selects the policy default */
    uint32_t flags;       /* VD3D12_DEVICE_* */
    uint32_t minimumFeatureLevel; /* 0 = 11_0 */
} Vd3d12DeviceDesc;

typedef struct Vd3d12AdapterInfo {
    char name[VD3D12_ADAPTER_NAME_BYTES];
    char driverVersion[VD3D12_DRIVER_VERSION_BYTES];
    uint32_t vendorId;
    uint32_t deviceId;
    uint32_t subsystemId;
    uint32_t revision;
    uint64_t dedicatedVideoMemory;
    uint64_t dedicatedSystemMemory;
    uint64_t sharedSystemMemory;
    uint64_t luid;
    uint32_t flags;       /* VD3D12_ADAPTER_FLAG_* */
    uint32_t featureLevel;
    uint32_t reserved0;
    uint32_t reserved1;
} Vd3d12AdapterInfo;

typedef struct Vd3d12DeviceCaps {
    uint32_t featureLevel;
    uint32_t highestShaderModel; /* D3D12_SHADER_MODEL numeric value */
    uint32_t resourceBindingTier;
    uint32_t descriptorSizes[4]; /* CBV_SRV_UAV, sampler, RTV, DSV */
    uint32_t timestampFrequency;
    uint32_t maxRootSignatureDwords;
    uint32_t flags; /* VD3D12_DEVICE_CAP_* */
    uint32_t reserved;
} Vd3d12DeviceCaps;

typedef struct Vd3d12MemoryInfo {
    uint64_t budgetBytes;
    uint64_t currentUsageBytes;
    uint64_t availableForReservationBytes;
    uint64_t currentReservationBytes;
} Vd3d12MemoryInfo;

typedef struct Vd3d12SwapchainInfo {
    uint32_t width;
    uint32_t height;
    uint32_t format;
    uint32_t bufferCount;
    uint32_t presentMode;
    uint32_t colorSpace;
    uint32_t flags;
    int32_t currentIndex;
} Vd3d12SwapchainInfo;

typedef struct Vd3d12OffscreenInfo {
    uint32_t width;
    uint32_t height;
    uint32_t format;
    uint32_t sampleCount;
    uint32_t flags;
    uint32_t reserved0;
    uint32_t reserved1;
    uint32_t reserved2;
} Vd3d12OffscreenInfo;

typedef struct Vd3d12BufferInfo {
    uint64_t size;
    uint64_t gpuAddress;
    uint32_t heapType;
    uint32_t usage;
    uint32_t initialState;
    uint32_t reserved;
} Vd3d12BufferInfo;

typedef struct Vd3d12TextureInfo {
    uint32_t dimension;
    uint32_t width;
    uint32_t height;
    uint32_t depthOrArraySize;
    uint32_t mipLevels;
    uint32_t format;
    uint32_t sampleCount;
    uint32_t usage;
} Vd3d12TextureInfo;

typedef struct Vd3d12RootSignatureInfo {
    uint32_t rootConstantsDwords;
    uint32_t srvCount;
    uint32_t uavCount;
    uint32_t cbvCount;
    uint32_t samplerCount;
    int32_t parameterIndex[5]; /* constants, SRV, UAV, CBV, sampler */
    uint32_t reserved[2];
} Vd3d12RootSignatureInfo;

typedef struct Vd3d12VertexBufferView {
    uint64_t buffer;
    uint64_t offset;
    uint32_t size;
    uint32_t stride;
} Vd3d12VertexBufferView;

typedef struct Vd3d12ColorAttachment {
    uint64_t rtv; /* D3D12_CPU_DESCRIPTOR_HANDLE value */
    uint32_t loadOp;
    uint32_t storeOp;
    float clearColor[4];
} Vd3d12ColorAttachment;

typedef struct Vd3d12Barrier {
    uint64_t resource;
    uint64_t resourceBefore; /* aliasing only */
    uint64_t resourceAfter;  /* aliasing only */
    uint32_t type;           /* VD3D12_BARRIER_* */
    uint32_t subresource;    /* 0xFFFFFFFF means all; aliasing flags */
    uint32_t before;         /* D3D12_RESOURCE_STATES; unused for aliasing */
    uint32_t after;          /* D3D12_RESOURCE_STATES; unused for aliasing */
} Vd3d12Barrier;

typedef struct Vd3d12InputElement {
    const char* semanticName;
    uint32_t semanticIndex;
    uint32_t format; /* DXGI_FORMAT */
    uint32_t inputSlot;
    uint32_t alignedByteOffset;
    uint32_t inputSlotClass; /* 0 per vertex, 1 per instance */
    uint32_t instanceDataStepRate;
} Vd3d12InputElement;

typedef struct Vd3d12RasterizerState {
    int32_t fillMode;          /* D3D12_FILL_MODE */
    int32_t cullMode;          /* D3D12_CULL_MODE */
    int32_t frontCounterClockwise;
    int32_t depthClipEnable;
    int32_t multisampleEnable;
    int32_t antialiasedLineEnable;
    int32_t conservativeRaster; /* D3D12_CONSERVATIVE_RASTERIZATION_MODE */
    uint32_t forcedSampleCount;
    float depthBias;
    float depthBiasClamp;
    float slopeScaledDepthBias;
} Vd3d12RasterizerState;

typedef struct Vd3d12DepthStencilState {
    uint32_t depthEnable;
    uint32_t depthWriteMask; /* D3D12_DEPTH_WRITE_MASK */
    uint32_t depthFunc;      /* D3D12_COMPARISON_FUNC */
    uint32_t stencilEnable;
    uint32_t stencilReadMask;
    uint32_t stencilWriteMask;
    uint32_t frontFaceStencilFailOp;
    uint32_t frontFaceStencilDepthFailOp;
    uint32_t frontFaceStencilPassOp;
    uint32_t frontFaceStencilFunc;
    uint32_t backFaceStencilFailOp;
    uint32_t backFaceStencilDepthFailOp;
    uint32_t backFaceStencilPassOp;
    uint32_t backFaceStencilFunc;
    uint32_t reserved0;
    uint32_t reserved1;
} Vd3d12DepthStencilState;

typedef struct Vd3d12BlendState {
    uint32_t blendEnable;
    uint32_t srcBlend;
    uint32_t destBlend;
    uint32_t blendOp;
    uint32_t srcBlendAlpha;
    uint32_t destBlendAlpha;
    uint32_t blendOpAlpha;
    uint32_t renderTargetWriteMask;
} Vd3d12BlendState;

typedef struct Vd3d12Frame {
    uint64_t commandList;
    uint64_t fenceValue;
    uint32_t slot;
    uint32_t frameIndex;
} Vd3d12Frame;

typedef struct Vd3d12FrameResult {
    int32_t presented;
    int32_t suboptimal;
    uint32_t width;
    uint32_t height;
} Vd3d12FrameResult;

typedef struct Vd3d12FrameRingInfo {
    uint32_t framesInFlight;
    uint32_t currentSlot;
    uint32_t frameIndex;
    uint32_t commandListType;
    uint64_t nextFenceValue;
    uint64_t completedFenceValue;
    uint32_t reserved0;
    uint32_t reserved1;
} Vd3d12FrameRingInfo;

/* Library and error surface. */
VD3D12_API uint32_t vd3d12_abi_version(void);
VD3D12_API void vd3d12_last_error(Vd3d12Error* outError);
VD3D12_API const char* vd3d12_result_name(int32_t result);

/* Adapter discovery. Adapter indices are stable only for one enumeration. */
VD3D12_API uint32_t vd3d12_adapter_count(void);
VD3D12_API Vd3d12Result vd3d12_adapter_info(uint32_t index, Vd3d12AdapterInfo* outInfo);
VD3D12_API Vd3d12Result vd3d12_adapter_supports_d3d12(uint32_t index, uint32_t featureLevel, int32_t* outSupported);

/* Device and queues. Returns 0 on failure; see vd3d12_last_error. */
VD3D12_API Vd3d12Handle vd3d12_create_device(const Vd3d12DeviceDesc* desc);
VD3D12_API Vd3d12Handle vd3d12_device_queue(Vd3d12Handle device, uint32_t kind);
VD3D12_API Vd3d12Result vd3d12_device_adapter_info(Vd3d12Handle device, Vd3d12AdapterInfo* outInfo);
VD3D12_API Vd3d12Result vd3d12_device_caps(Vd3d12Handle device, Vd3d12DeviceCaps* outCaps);
VD3D12_API Vd3d12Result vd3d12_device_memory_info(Vd3d12Handle device, uint32_t nonLocal, Vd3d12MemoryInfo* outInfo);
VD3D12_API int32_t vd3d12_device_removed_reason(Vd3d12Handle device);
VD3D12_API uint32_t vd3d12_device_validation_log(Vd3d12Handle device, char* outText, uint32_t capacity);
VD3D12_API void vd3d12_device_destroy(Vd3d12Handle device);

/* Swapchain. hwnd may be 0 for an offscreen-only swapchain object; the normal
 * offscreen path is vd3d12_create_offscreen. */
VD3D12_API Vd3d12Handle vd3d12_create_swapchain(Vd3d12Handle device, Vd3d12Handle queue,
    void* hwnd, uint32_t width, uint32_t height, uint32_t format, uint32_t bufferCount,
    uint32_t presentMode, uint32_t colorSpace, uint32_t flags);
VD3D12_API Vd3d12Result vd3d12_swapchain_acquire(Vd3d12Handle swapchain, uint32_t timeoutMillis,
    uint32_t* outIndex);
VD3D12_API Vd3d12Result vd3d12_swapchain_present(Vd3d12Handle swapchain, int32_t* outPresented);
VD3D12_API Vd3d12Result vd3d12_swapchain_resize(Vd3d12Handle swapchain, uint32_t width, uint32_t height);
VD3D12_API Vd3d12Handle vd3d12_swapchain_backbuffer(Vd3d12Handle swapchain, uint32_t index);
VD3D12_API uint32_t vd3d12_swapchain_buffer_count(Vd3d12Handle swapchain);
VD3D12_API Vd3d12Result vd3d12_swapchain_info(Vd3d12Handle swapchain, Vd3d12SwapchainInfo* outInfo);
VD3D12_API void vd3d12_swapchain_destroy(Vd3d12Handle swapchain);

/* Offscreen color (and optional depth) target. The returned color/depth
 * handles are owned by the offscreen object and must not be destroyed
 * separately. RTV/DSV are CPU descriptor handles in the internal heaps. */
VD3D12_API Vd3d12Handle vd3d12_create_offscreen(Vd3d12Handle device, uint32_t width, uint32_t height,
    uint32_t format, uint32_t sampleCount, uint32_t flags);
VD3D12_API Vd3d12Handle vd3d12_offscreen_color(Vd3d12Handle offscreen);
VD3D12_API Vd3d12Handle vd3d12_offscreen_depth(Vd3d12Handle offscreen);
VD3D12_API uint64_t vd3d12_offscreen_rtv(Vd3d12Handle offscreen);
VD3D12_API uint64_t vd3d12_offscreen_dsv(Vd3d12Handle offscreen);
VD3D12_API Vd3d12Result vd3d12_offscreen_info(Vd3d12Handle offscreen, Vd3d12OffscreenInfo* outInfo);
VD3D12_API void vd3d12_offscreen_destroy(Vd3d12Handle offscreen);

/* Heaps and committed/placed resources. */
VD3D12_API Vd3d12Handle vd3d12_create_heap(Vd3d12Handle device, uint64_t size, uint64_t alignment,
    uint32_t heapType, uint32_t flags);
VD3D12_API void vd3d12_heap_destroy(Vd3d12Handle heap);

VD3D12_API Vd3d12Handle vd3d12_create_buffer(Vd3d12Handle device, uint64_t size, uint32_t heapType,
    uint32_t usage, uint32_t initialState);
VD3D12_API Vd3d12Handle vd3d12_create_placed_buffer(Vd3d12Handle device, Vd3d12Handle heap,
    uint64_t offset, uint64_t size, uint32_t usage, uint32_t initialState);
VD3D12_API Vd3d12Result vd3d12_buffer_info(Vd3d12Handle buffer, Vd3d12BufferInfo* outInfo);
VD3D12_API Vd3d12Result vd3d12_buffer_map(Vd3d12Handle buffer, uint64_t offset, uint64_t size,
    void** outPointer);
VD3D12_API Vd3d12Result vd3d12_buffer_unmap(Vd3d12Handle buffer, uint64_t offset, uint64_t size);
VD3D12_API Vd3d12Result vd3d12_buffer_write(Vd3d12Handle buffer, uint64_t offset,
    const void* data, uint64_t size);
VD3D12_API Vd3d12Result vd3d12_buffer_read(Vd3d12Handle buffer, uint64_t offset,
    void* data, uint64_t size);
VD3D12_API void vd3d12_buffer_destroy(Vd3d12Handle buffer);

VD3D12_API Vd3d12Handle vd3d12_create_texture(Vd3d12Handle device, uint32_t dimension,
    uint32_t width, uint32_t height, uint32_t depthOrArraySize, uint32_t mipLevels,
    uint32_t format, uint32_t sampleCount, uint32_t sampleQuality, uint32_t usage,
    uint32_t initialState, uint32_t flags);
VD3D12_API Vd3d12Handle vd3d12_create_placed_texture(Vd3d12Handle device, Vd3d12Handle heap,
    uint64_t offset, uint32_t dimension, uint32_t width, uint32_t height,
    uint32_t depthOrArraySize, uint32_t mipLevels, uint32_t format, uint32_t sampleCount,
    uint32_t sampleQuality, uint32_t usage, uint32_t initialState, uint32_t flags);
VD3D12_API Vd3d12Result vd3d12_texture_info(Vd3d12Handle texture, Vd3d12TextureInfo* outInfo);
VD3D12_API uint32_t vd3d12_texture_subresource_index(Vd3d12Handle texture, uint32_t mip,
    uint32_t layer, uint32_t plane, uint32_t* outIndex);
VD3D12_API void vd3d12_texture_destroy(Vd3d12Handle texture);

/* Descriptor heaps and writes. */
VD3D12_API Vd3d12Handle vd3d12_create_descriptor_heap(Vd3d12Handle device, uint32_t type,
    uint32_t count, uint32_t flags);
VD3D12_API uint32_t vd3d12_descriptor_heap_count(Vd3d12Handle heap);
VD3D12_API uint64_t vd3d12_descriptor_heap_cpu_handle(Vd3d12Handle heap, uint32_t index);
VD3D12_API uint64_t vd3d12_descriptor_heap_gpu_handle(Vd3d12Handle heap, uint32_t index);
VD3D12_API uint32_t vd3d12_descriptor_size(Vd3d12Handle device, uint32_t type);
VD3D12_API Vd3d12Result vd3d12_copy_descriptors(Vd3d12Handle destination, uint32_t destinationIndex,
    Vd3d12Handle source, uint32_t sourceIndex, uint32_t count);
VD3D12_API void vd3d12_descriptor_heap_destroy(Vd3d12Handle heap);

VD3D12_API Vd3d12Result vd3d12_write_buffer_srv(Vd3d12Handle device, Vd3d12Handle heap,
    uint32_t index, Vd3d12Handle buffer, uint32_t format, uint64_t firstElement,
    uint32_t numElements, uint32_t structureStride, uint32_t flags);
VD3D12_API Vd3d12Result vd3d12_write_buffer_uav(Vd3d12Handle device, Vd3d12Handle heap,
    uint32_t index, Vd3d12Handle buffer, uint32_t format, uint64_t firstElement,
    uint32_t numElements, uint32_t structureStride, uint32_t flags);
VD3D12_API Vd3d12Result vd3d12_write_texture_srv(Vd3d12Handle device, Vd3d12Handle heap,
    uint32_t index, Vd3d12Handle texture, uint32_t format, uint32_t dimension,
    uint32_t mostDetailedMip, uint32_t mipLevels, uint32_t firstArraySlice,
    uint32_t arraySize, uint32_t planeSlice);
VD3D12_API Vd3d12Result vd3d12_write_texture_uav(Vd3d12Handle device, Vd3d12Handle heap,
    uint32_t index, Vd3d12Handle texture, uint32_t format, uint32_t dimension,
    uint32_t mipSlice, uint32_t firstArraySlice, uint32_t arraySize, uint32_t planeSlice);
VD3D12_API Vd3d12Result vd3d12_write_cbv(Vd3d12Handle device, Vd3d12Handle heap,
    uint32_t index, Vd3d12Handle buffer, uint64_t offset, uint64_t size);
VD3D12_API Vd3d12Result vd3d12_write_sampler(Vd3d12Handle device, Vd3d12Handle heap,
    uint32_t index, uint32_t filter, uint32_t addressU, uint32_t addressV, uint32_t addressW,
    float mipLodBias, uint32_t maxAnisotropy, uint32_t comparisonFunction,
    float borderR, float borderG, float borderB, float borderA, float minLod, float maxLod);
VD3D12_API Vd3d12Result vd3d12_write_rtv(Vd3d12Handle device, Vd3d12Handle heap,
    uint32_t index, Vd3d12Handle texture, uint32_t format, uint32_t dimension,
    uint32_t mipSlice, uint32_t planeSlice, uint32_t firstArraySlice, uint32_t arraySize);
VD3D12_API Vd3d12Result vd3d12_write_dsv(Vd3d12Handle device, Vd3d12Handle heap,
    uint32_t index, Vd3d12Handle texture, uint32_t format, uint32_t dimension,
    uint32_t mipSlice, uint32_t firstArraySlice, uint32_t arraySize, uint32_t flags);

/* Root signatures and pipelines. */
VD3D12_API Vd3d12Handle vd3d12_create_root_signature(Vd3d12Handle device, uint32_t flags,
    uint32_t rootConstantsDwords, uint32_t srvCount, uint32_t uavCount,
    uint32_t cbvCount, uint32_t samplerCount);
VD3D12_API Vd3d12Result vd3d12_root_signature_info(Vd3d12Handle rootSignature,
    Vd3d12RootSignatureInfo* outInfo);
VD3D12_API int32_t vd3d12_root_signature_parameter_index(Vd3d12Handle rootSignature, uint32_t kind);
VD3D12_API void vd3d12_root_signature_destroy(Vd3d12Handle rootSignature);

VD3D12_API Vd3d12Handle vd3d12_create_shader(Vd3d12Handle device, uint32_t kind,
    const void* data, uint64_t size, const char* entryPoint, const char* target, uint32_t flags);
VD3D12_API uint64_t vd3d12_shader_bytecode_size(Vd3d12Handle shader);
VD3D12_API Vd3d12Result vd3d12_shader_bytecode_copy(Vd3d12Handle shader, void* outBytes,
    uint64_t capacity, uint64_t* outSize);
VD3D12_API void vd3d12_shader_destroy(Vd3d12Handle shader);

VD3D12_API Vd3d12Handle vd3d12_create_graphics_pipeline(Vd3d12Handle device,
    Vd3d12Handle rootSignature, Vd3d12Handle vertexShader, Vd3d12Handle pixelShader,
    const Vd3d12InputElement* inputElements, uint32_t inputElementCount,
    const uint32_t* renderTargetFormats, uint32_t renderTargetCount, uint32_t depthStencilFormat,
    uint32_t sampleCount, uint32_t sampleQuality, uint32_t primitiveTopologyType, uint32_t flags,
    const Vd3d12RasterizerState* rasterizer, const Vd3d12DepthStencilState* depthStencil,
    const Vd3d12BlendState* blends, uint32_t blendCount);
VD3D12_API Vd3d12Handle vd3d12_create_compute_pipeline(Vd3d12Handle device,
    Vd3d12Handle rootSignature, Vd3d12Handle computeShader);
VD3D12_API void vd3d12_pipeline_destroy(Vd3d12Handle pipeline);

VD3D12_API Vd3d12Handle vd3d12_create_command_signature(Vd3d12Handle device,
    Vd3d12Handle rootSignature, uint32_t kind, uint32_t byteStride);
VD3D12_API void vd3d12_command_signature_destroy(Vd3d12Handle signature);

/* Command allocators and lists. */
VD3D12_API Vd3d12Handle vd3d12_create_command_allocator(Vd3d12Handle device, uint32_t type);
VD3D12_API Vd3d12Handle vd3d12_create_command_list(Vd3d12Handle device, uint32_t type,
    Vd3d12Handle allocator, Vd3d12Handle initialPipeline);
VD3D12_API Vd3d12Result vd3d12_command_list_reset(Vd3d12Handle commandList,
    Vd3d12Handle allocator, Vd3d12Handle pipeline);
VD3D12_API Vd3d12Result vd3d12_command_list_close(Vd3d12Handle commandList);
VD3D12_API void vd3d12_command_allocator_destroy(Vd3d12Handle allocator);
VD3D12_API void vd3d12_command_list_destroy(Vd3d12Handle commandList);

/* Command recording. Every setter is explicit; no setter inserts a barrier. */
VD3D12_API Vd3d12Result vd3d12_cmd_set_pipeline(Vd3d12Handle commandList,
    Vd3d12Handle pipeline);
VD3D12_API Vd3d12Result vd3d12_cmd_set_descriptor_heaps(Vd3d12Handle commandList,
    Vd3d12Handle srvHeap, Vd3d12Handle samplerHeap);
VD3D12_API Vd3d12Result vd3d12_cmd_set_graphics_root_signature(Vd3d12Handle commandList,
    Vd3d12Handle rootSignature);
VD3D12_API Vd3d12Result vd3d12_cmd_set_compute_root_signature(Vd3d12Handle commandList,
    Vd3d12Handle rootSignature);
VD3D12_API Vd3d12Result vd3d12_cmd_set_graphics_root_constants(Vd3d12Handle commandList,
    uint32_t parameterIndex, const void* data, uint32_t dwordCount);
VD3D12_API Vd3d12Result vd3d12_cmd_set_compute_root_constants(Vd3d12Handle commandList,
    uint32_t parameterIndex, const void* data, uint32_t dwordCount);
VD3D12_API Vd3d12Result vd3d12_cmd_set_graphics_root_descriptor_table(Vd3d12Handle commandList,
    uint32_t parameterIndex, uint64_t gpuHandle);
VD3D12_API Vd3d12Result vd3d12_cmd_set_compute_root_descriptor_table(Vd3d12Handle commandList,
    uint32_t parameterIndex, uint64_t gpuHandle);
VD3D12_API Vd3d12Result vd3d12_cmd_set_graphics_root_cbv(Vd3d12Handle commandList,
    uint32_t parameterIndex, uint64_t gpuAddress);
VD3D12_API Vd3d12Result vd3d12_cmd_set_compute_root_cbv(Vd3d12Handle commandList,
    uint32_t parameterIndex, uint64_t gpuAddress);
VD3D12_API Vd3d12Result vd3d12_cmd_set_vertex_buffers(Vd3d12Handle commandList,
    const Vd3d12VertexBufferView* views, uint32_t count, uint32_t firstSlot);
VD3D12_API Vd3d12Result vd3d12_cmd_set_index_buffer(Vd3d12Handle commandList,
    Vd3d12Handle buffer, uint64_t offset, uint32_t size, uint32_t format);
VD3D12_API Vd3d12Result vd3d12_cmd_set_primitive_topology(Vd3d12Handle commandList,
    uint32_t topology);
VD3D12_API Vd3d12Result vd3d12_cmd_set_viewport(Vd3d12Handle commandList, float x, float y,
    float width, float height, float minDepth, float maxDepth);
VD3D12_API Vd3d12Result vd3d12_cmd_set_scissor(Vd3d12Handle commandList, int32_t left,
    int32_t top, int32_t right, int32_t bottom);
VD3D12_API Vd3d12Result vd3d12_cmd_set_stencil_reference(Vd3d12Handle commandList, uint32_t value);

VD3D12_API Vd3d12Result vd3d12_cmd_begin_render_pass(Vd3d12Handle commandList,
    const Vd3d12ColorAttachment* colors, uint32_t colorCount, uint64_t depthStencilView,
    uint32_t depthLoadOp, uint32_t depthStoreOp, uint32_t stencilLoadOp, uint32_t stencilStoreOp,
    float clearDepth, uint32_t clearStencil);
VD3D12_API Vd3d12Result vd3d12_cmd_end_render_pass(Vd3d12Handle commandList);
VD3D12_API Vd3d12Result vd3d12_cmd_barriers(Vd3d12Handle commandList,
    const Vd3d12Barrier* barriers, uint32_t count);
VD3D12_API Vd3d12Result vd3d12_cmd_transition_buffer(Vd3d12Handle commandList,
    Vd3d12Handle buffer, uint32_t before, uint32_t after);
VD3D12_API Vd3d12Result vd3d12_cmd_transition_texture(Vd3d12Handle commandList,
    Vd3d12Handle texture, uint32_t subresource, uint32_t before, uint32_t after);
VD3D12_API Vd3d12Result vd3d12_cmd_clear_rtv(Vd3d12Handle commandList, uint64_t rtv,
    float r, float g, float b, float a);
VD3D12_API Vd3d12Result vd3d12_cmd_clear_dsv(Vd3d12Handle commandList, uint64_t dsv,
    float depth, uint32_t stencil);

VD3D12_API Vd3d12Result vd3d12_cmd_draw(Vd3d12Handle commandList, uint32_t vertexCount,
    uint32_t instanceCount, uint32_t firstVertex, uint32_t firstInstance);
VD3D12_API Vd3d12Result vd3d12_cmd_draw_indexed(Vd3d12Handle commandList, uint32_t indexCount,
    uint32_t instanceCount, uint32_t firstIndex, int32_t baseVertex, uint32_t firstInstance);
VD3D12_API Vd3d12Result vd3d12_cmd_dispatch(Vd3d12Handle commandList, uint32_t x, uint32_t y,
    uint32_t z);
VD3D12_API Vd3d12Result vd3d12_cmd_execute_indirect(Vd3d12Handle commandList,
    Vd3d12Handle signature, uint32_t maxCommandCount, Vd3d12Handle argumentBuffer,
    uint64_t argumentOffset, Vd3d12Handle countBuffer, uint64_t countOffset);

VD3D12_API Vd3d12Result vd3d12_cmd_copy_buffer(Vd3d12Handle commandList, Vd3d12Handle destination,
    uint64_t destinationOffset, Vd3d12Handle source, uint64_t sourceOffset, uint64_t size);
VD3D12_API Vd3d12Result vd3d12_cmd_copy_buffer_to_texture(Vd3d12Handle commandList,
    Vd3d12Handle destinationTexture, uint32_t destinationSubresource, uint32_t destinationX,
    uint32_t destinationY, uint32_t destinationZ, Vd3d12Handle sourceBuffer,
    uint64_t sourceOffset, uint32_t bytesPerRow, uint32_t rowsPerImage,
    uint32_t width, uint32_t height, uint32_t depth);
VD3D12_API Vd3d12Result vd3d12_cmd_copy_texture_to_buffer(Vd3d12Handle commandList,
    Vd3d12Handle sourceTexture, uint32_t sourceSubresource, uint32_t sourceX, uint32_t sourceY,
    uint32_t sourceZ, Vd3d12Handle destinationBuffer, uint64_t destinationOffset,
    uint32_t bytesPerRow, uint32_t rowsPerImage, uint32_t width, uint32_t height,
    uint32_t depth);
VD3D12_API Vd3d12Result vd3d12_cmd_copy_texture(Vd3d12Handle commandList,
    Vd3d12Handle destinationTexture, uint32_t destinationSubresource, uint32_t destinationX,
    uint32_t destinationY, uint32_t destinationZ, Vd3d12Handle sourceTexture,
    uint32_t sourceSubresource, uint32_t sourceX, uint32_t sourceY, uint32_t sourceZ,
    uint32_t width, uint32_t height, uint32_t depth);
VD3D12_API Vd3d12Result vd3d12_cmd_resolve_subresource(Vd3d12Handle commandList,
    Vd3d12Handle destinationTexture, uint32_t destinationSubresource,
    Vd3d12Handle sourceTexture, uint32_t sourceSubresource, uint32_t format);

/* Queries. */
VD3D12_API Vd3d12Handle vd3d12_create_query_heap(Vd3d12Handle device, uint32_t type,
    uint32_t count);
VD3D12_API Vd3d12Result vd3d12_cmd_begin_query(Vd3d12Handle commandList, Vd3d12Handle queryHeap,
    uint32_t queryType, uint32_t index);
VD3D12_API Vd3d12Result vd3d12_cmd_end_query(Vd3d12Handle commandList, Vd3d12Handle queryHeap,
    uint32_t queryType, uint32_t index);
VD3D12_API Vd3d12Result vd3d12_cmd_write_timestamp(Vd3d12Handle commandList,
    Vd3d12Handle queryHeap, uint32_t index);
VD3D12_API Vd3d12Result vd3d12_cmd_resolve_query(Vd3d12Handle commandList,
    Vd3d12Handle queryHeap, uint32_t queryType, uint32_t startIndex, uint32_t count,
    Vd3d12Handle destinationBuffer, uint64_t destinationOffset);
VD3D12_API Vd3d12Result vd3d12_queue_timestamp_frequency(Vd3d12Handle queue,
    uint64_t* outFrequency);
VD3D12_API void vd3d12_query_heap_destroy(Vd3d12Handle queryHeap);

/* Fences and queue submission. */
VD3D12_API Vd3d12Handle vd3d12_create_fence(Vd3d12Handle device, uint64_t initialValue);
VD3D12_API Vd3d12Result vd3d12_queue_execute(Vd3d12Handle queue, const Vd3d12Handle* commandLists,
    uint32_t count);
VD3D12_API Vd3d12Result vd3d12_queue_signal(Vd3d12Handle queue, Vd3d12Handle fence,
    uint64_t value);
VD3D12_API Vd3d12Result vd3d12_queue_wait(Vd3d12Handle queue, Vd3d12Handle fence, uint64_t value);
VD3D12_API Vd3d12Result vd3d12_queue_wait_idle(Vd3d12Handle queue);
VD3D12_API Vd3d12Result vd3d12_fence_wait(Vd3d12Handle fence, uint64_t value,
    uint32_t timeoutMillis);
VD3D12_API uint64_t vd3d12_fence_value(Vd3d12Handle fence);
VD3D12_API void vd3d12_fence_destroy(Vd3d12Handle fence);

/* Frames in flight: explicit command allocator/list slots and one fence.
 * begin waits only for that slot's previous submission; submit closes,
 * executes, signals and optionally presents; no thread is created. */
VD3D12_API Vd3d12Handle vd3d12_create_frame_ring(Vd3d12Handle device, Vd3d12Handle queue,
    uint32_t framesInFlight, uint32_t commandListType);
VD3D12_API Vd3d12Result vd3d12_frame_ring_begin(Vd3d12Handle ring, uint32_t timeoutMillis,
    Vd3d12Frame* outFrame);
VD3D12_API Vd3d12Result vd3d12_frame_ring_submit(Vd3d12Handle ring, uint32_t slot,
    Vd3d12Handle swapchain, int32_t present, Vd3d12FrameResult* outResult);
VD3D12_API Vd3d12Result vd3d12_frame_ring_wait(Vd3d12Handle ring, uint32_t slot,
    uint32_t timeoutMillis);
VD3D12_API Vd3d12Result vd3d12_frame_ring_wait_idle(Vd3d12Handle ring);
VD3D12_API Vd3d12Result vd3d12_frame_ring_info(Vd3d12Handle ring, Vd3d12FrameRingInfo* outInfo);
VD3D12_API Vd3d12Handle vd3d12_frame_ring_fence(Vd3d12Handle ring);
VD3D12_API void vd3d12_frame_ring_destroy(Vd3d12Handle ring);

/* ABI layout introspection for source-level tests. Ids are stable and are
 * documented next to each record above by their declaration order:
 * 1 Error, 2 DeviceDesc, 3 AdapterInfo, 4 DeviceCaps, 5 MemoryInfo,
 * 6 SwapchainInfo, 7 OffscreenInfo, 8 BufferInfo, 9 TextureInfo,
 * 10 RootSignatureInfo, 11 VertexBufferView, 12 ColorAttachment,
 * 13 Barrier, 14 InputElement, 15 RasterizerState, 16 DepthStencilState,
 * 17 BlendState, 18 Frame, 19 FrameResult, 20 FrameRingInfo. */
VD3D12_API uint64_t vd3d12_struct_size(uint32_t id);

#ifdef __cplusplus
}
#endif

#endif /* TEYRA_GPU_D3D12_H */
