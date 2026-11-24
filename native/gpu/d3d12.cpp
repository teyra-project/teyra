/*
 * Veyra Direct3D 12 provider implementation.
 *
 * Windows-only. Build with the Windows SDK (d3d12.h, dxgi1_6.h,
 * d3d12sdklayers.h, d3dcompiler.h). The macOS host has no Windows SDK, so
 * tools/gpu/d3d12_windows_ci.sh fails closed there and the native source is
 * compiled only by a Windows toolchain.
 *
 * This translation unit owns COM reference counts, DXGI objects, descriptor
 * writes and command-list calls. It never starts a thread, never submits from
 * a recording setter and never inserts a barrier that the caller did not ask
 * for. See d3d12.h for the flat C ABI contract.
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <dxgi1_6.h>
#include <d3dcompiler.h>
#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <new>

#define VD3D12_API extern "C" __declspec(dllexport)

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3dcompiler.lib")

#include "d3d12.h"

namespace {

constexpr uint32_t kObjectMagic = 0x56443344u; /* 'VD3D' */

enum ObjectKind : uint32_t {
    kObjectDevice = 1,
    kObjectQueue = 2,
    kObjectSwapchain = 3,
    kObjectOffscreen = 4,
    kObjectHeap = 5,
    kObjectBuffer = 6,
    kObjectTexture = 7,
    kObjectDescriptorHeap = 8,
    kObjectRootSignature = 9,
    kObjectShader = 10,
    kObjectPipeline = 11,
    kObjectCommandSignature = 12,
    kObjectCommandAllocator = 13,
    kObjectCommandList = 14,
    kObjectQueryHeap = 15,
    kObjectFence = 16,
    kObjectFrameRing = 17
};

struct ObjectHeader {
    uint32_t magic;
    uint32_t kind;
};

struct Vd3d12Device;
struct Vd3d12Queue;
struct Vd3d12Swapchain;
struct Vd3d12Offscreen;
struct Vd3d12Heap;
struct Vd3d12Buffer;
struct Vd3d12Texture;
struct Vd3d12DescriptorHeap;
struct Vd3d12RootSignature;
struct Vd3d12Shader;
struct Vd3d12Pipeline;
struct Vd3d12CommandSignature;
struct Vd3d12CommandAllocator;
struct Vd3d12CommandList;
struct Vd3d12QueryHeap;
struct Vd3d12Fence;
struct Vd3d12FrameRing;

struct Vd3d12Queue {
    ObjectHeader header;
    ID3D12CommandQueue* queue;
    Vd3d12Device* device;
    uint32_t type;
};

struct Vd3d12Device {
    ObjectHeader header;
    ID3D12Device* device;
    IDXGIFactory4* factory;
    IDXGIAdapter3* adapter;
    ID3D12InfoQueue* infoQueue;
    Vd3d12Queue* directQueue;
    Vd3d12Queue* computeQueue;
    Vd3d12Queue* copyQueue;
    Vd3d12AdapterInfo adapterInfo;
    Vd3d12DeviceCaps caps;
    bool debug;
    bool gpuValidation;
    bool tearingSupported;
    LUID luid;
};

struct Vd3d12Heap {
    ObjectHeader header;
    ID3D12Heap* heap;
    uint64_t size;
    uint32_t type;
    uint32_t flags;
};

struct Vd3d12Buffer {
    ObjectHeader header;
    ID3D12Resource* resource;
    uint64_t size;
    uint64_t gpuAddress;
    uint32_t heapType;
    uint32_t usage;
    uint32_t initialState;
};

struct Vd3d12Texture {
    ObjectHeader header;
    ID3D12Resource* resource;
    Vd3d12TextureInfo info;
    uint32_t flags;
    bool owned;
};

struct Vd3d12DescriptorHeap {
    ObjectHeader header;
    ID3D12DescriptorHeap* heap;
    Vd3d12Device* device;
    D3D12_DESCRIPTOR_HEAP_TYPE type;
    uint32_t count;
    uint32_t increment;
    bool shaderVisible;
    D3D12_CPU_DESCRIPTOR_HANDLE cpuStart;
    D3D12_GPU_DESCRIPTOR_HANDLE gpuStart;
};

struct Vd3d12RootSignature {
    ObjectHeader header;
    ID3D12RootSignature* rootSignature;
    Vd3d12RootSignatureInfo info;
};

struct Vd3d12Shader {
    ObjectHeader header;
    void* bytes;
    uint64_t size;
    uint32_t kind;
};

struct Vd3d12Pipeline {
    ObjectHeader header;
    ID3D12PipelineState* pipeline;
    ID3D12RootSignature* rootSignature;
    bool compute;
};

struct Vd3d12CommandSignature {
    ObjectHeader header;
    ID3D12CommandSignature* signature;
    uint32_t kind;
    uint32_t stride;
};

struct Vd3d12CommandAllocator {
    ObjectHeader header;
    ID3D12CommandAllocator* allocator;
    uint32_t type;
};

struct Vd3d12CommandList {
    ObjectHeader header;
    ID3D12GraphicsCommandList* list;
    uint32_t type;
    bool open;
    Vd3d12RootSignature* graphicsRoot;
    Vd3d12RootSignature* computeRoot;
};

struct Vd3d12QueryHeap {
    ObjectHeader header;
    ID3D12QueryHeap* heap;
    uint32_t type;
    uint32_t count;
};

struct Vd3d12Fence {
    ObjectHeader header;
    ID3D12Fence* fence;
};

struct Vd3d12Swapchain {
    ObjectHeader header;
    IDXGISwapChain3* swapchain;
    Vd3d12Device* device;
    HWND hwnd;
    uint32_t width;
    uint32_t height;
    uint32_t format;
    uint32_t bufferCount;
    uint32_t presentMode;
    uint32_t colorSpace;
    uint32_t flags;
    HANDLE frameLatencyWaitable;
    Vd3d12Texture* backbuffers[VD3D12_MAX_SWAPCHAIN_BUFFERS];
    uint32_t currentIndex;
};

struct Vd3d12Offscreen {
    ObjectHeader header;
    Vd3d12Device* device;
    Vd3d12Texture* color;
    Vd3d12Texture* depth;
    Vd3d12DescriptorHeap* rtvHeap;
    Vd3d12DescriptorHeap* dsvHeap;
    D3D12_CPU_DESCRIPTOR_HANDLE rtv;
    D3D12_CPU_DESCRIPTOR_HANDLE dsv;
    Vd3d12OffscreenInfo info;
    bool hasDepth;
};

struct Vd3d12FrameRing {
    ObjectHeader header;
    Vd3d12Device* device;
    Vd3d12Queue* queue;
    Vd3d12Fence* fence;
    Vd3d12CommandAllocator* allocators[VD3D12_MAX_FRAMES_IN_FLIGHT];
    Vd3d12CommandList* lists[VD3D12_MAX_FRAMES_IN_FLIGHT];
    uint64_t fenceValues[VD3D12_MAX_FRAMES_IN_FLIGHT];
    uint32_t framesInFlight;
    uint32_t commandListType;
    uint32_t nextSlot;
    uint32_t begunSlot;
    uint32_t frameIndex;
    uint64_t nextFenceValue;
    bool begun;
};

thread_local Vd3d12Error t_error = {};

void clear_error() {
    memset(&t_error, 0, sizeof(t_error));
}

Vd3d12Result set_error(Vd3d12Result kind, HRESULT hr, const char* message) {
    t_error.kind = static_cast<int32_t>(kind);
    t_error.hresult = static_cast<int32_t>(hr);
    const char* text = message != nullptr ? message : "";
    size_t length = strlen(text);
    if (length >= VD3D12_ERROR_MESSAGE_BYTES) {
        length = VD3D12_ERROR_MESSAGE_BYTES - 1;
    }
    memcpy(t_error.message, text, length);
    t_error.message[length] = '\0';
    t_error.messageBytes = static_cast<uint32_t>(length);
    t_error.reserved = 0;
    return kind;
}

Vd3d12Result set_message(Vd3d12Result kind, HRESULT hr, const char* format, ...) {
    char text[VD3D12_ERROR_MESSAGE_BYTES];
    va_list args;
    va_start(args, format);
    vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    return set_error(kind, hr, text);
}

Vd3d12Result map_hresult(HRESULT hr) {
    switch (hr) {
    case S_OK:
    case S_FALSE:
        return VD3D12_OK;
    case E_OUTOFMEMORY:
        return VD3D12_OUT_OF_MEMORY;
    case E_INVALIDARG:
        return VD3D12_INVALID_ARGUMENT;
    case E_NOTIMPL:
        return VD3D12_UNSUPPORTED_FEATURE;
    case E_FAIL:
        return VD3D12_INTERNAL;
    case DXGI_ERROR_DEVICE_REMOVED:
    case DXGI_ERROR_DEVICE_RESET:
    case DXGI_ERROR_DEVICE_HUNG:
    case DXGI_ERROR_DRIVER_INTERNAL_ERROR:
        return VD3D12_DEVICE_LOST;
    case DXGI_ERROR_WAS_STILL_DRAWING:
        return VD3D12_NOT_READY;
    case DXGI_ERROR_WAIT_TIMEOUT:
        return VD3D12_TIMEOUT;
    case DXGI_ERROR_INVALID_CALL:
        return VD3D12_INVALID_STATE;
    case DXGI_ERROR_UNSUPPORTED:
        return VD3D12_UNSUPPORTED_FEATURE;
    case DXGI_ERROR_NOT_CURRENTLY_AVAILABLE:
    case DXGI_ERROR_SDK_COMPONENT_MISSING:
        return VD3D12_BACKEND_UNAVAILABLE;
    case DXGI_ERROR_ACCESS_LOST:
        return VD3D12_SURFACE_LOST;
    case DXGI_ERROR_NOT_FOUND:
        return VD3D12_INVALID_ARGUMENT;
    case D3D12_ERROR_ADAPTER_NOT_FOUND:
    case D3D12_ERROR_DRIVER_VERSION_MISMATCH:
        return VD3D12_BACKEND_UNAVAILABLE;
    default:
        break;
    }
    if (HRESULT_FACILITY(hr) == FACILITY_WIN32) {
        const DWORD code = HRESULT_CODE(hr);
        if (code == ERROR_OUTOFMEMORY) {
            return VD3D12_OUT_OF_MEMORY;
        }
        if (code == ERROR_INVALID_PARAMETER) {
            return VD3D12_INVALID_ARGUMENT;
        }
    }
    return (hr < 0) ? VD3D12_INTERNAL : VD3D12_OK;
}

Vd3d12Result fail_hresult(const char* operation, HRESULT hr, ID3D12Device* device) {
    if (device != nullptr) {
        const HRESULT reason = device->GetDeviceRemovedReason();
        if (FAILED(reason)) {
            return set_message(VD3D12_DEVICE_LOST, reason,
                "%s failed: device removed (HRESULT 0x%08X)", operation,
                static_cast<unsigned>(static_cast<uint32_t>(reason)));
        }
    }
    const Vd3d12Result kind = map_hresult(hr);
    return set_message(kind, hr, "%s failed (HRESULT 0x%08X)", operation,
        static_cast<unsigned>(static_cast<uint32_t>(hr)));
}

Vd3d12Result fail_message(Vd3d12Result kind, const char* message) {
    return set_error(kind, S_OK, message);
}

template <typename T>
T* object_from(Vd3d12Handle handle, uint32_t kind) {
    if (handle == 0) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK, "null handle");
        return nullptr;
    }
    T* value = reinterpret_cast<T*>(static_cast<uintptr_t>(handle));
    if (value->header.magic != kObjectMagic || value->header.kind != kind) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK, "handle has the wrong object type");
        return nullptr;
    }
    return value;
}

Vd3d12Device* device_from(Vd3d12Handle handle) {
    return object_from<Vd3d12Device>(handle, kObjectDevice);
}

Vd3d12Queue* queue_from(Vd3d12Handle handle) {
    return object_from<Vd3d12Queue>(handle, kObjectQueue);
}

Vd3d12Heap* heap_from(Vd3d12Handle handle) {
    return object_from<Vd3d12Heap>(handle, kObjectHeap);
}

Vd3d12Buffer* buffer_from(Vd3d12Handle handle) {
    return object_from<Vd3d12Buffer>(handle, kObjectBuffer);
}

Vd3d12Texture* texture_from(Vd3d12Handle handle) {
    return object_from<Vd3d12Texture>(handle, kObjectTexture);
}

Vd3d12DescriptorHeap* descriptor_heap_from(Vd3d12Handle handle) {
    return object_from<Vd3d12DescriptorHeap>(handle, kObjectDescriptorHeap);
}

Vd3d12RootSignature* root_signature_from(Vd3d12Handle handle) {
    return object_from<Vd3d12RootSignature>(handle, kObjectRootSignature);
}

Vd3d12Shader* shader_from(Vd3d12Handle handle) {
    return object_from<Vd3d12Shader>(handle, kObjectShader);
}

Vd3d12Pipeline* pipeline_from(Vd3d12Handle handle) {
    return object_from<Vd3d12Pipeline>(handle, kObjectPipeline);
}

Vd3d12CommandSignature* command_signature_from(Vd3d12Handle handle) {
    return object_from<Vd3d12CommandSignature>(handle, kObjectCommandSignature);
}

Vd3d12CommandAllocator* command_allocator_from(Vd3d12Handle handle) {
    return object_from<Vd3d12CommandAllocator>(handle, kObjectCommandAllocator);
}

Vd3d12CommandList* command_list_from(Vd3d12Handle handle) {
    return object_from<Vd3d12CommandList>(handle, kObjectCommandList);
}

Vd3d12QueryHeap* query_heap_from(Vd3d12Handle handle) {
    return object_from<Vd3d12QueryHeap>(handle, kObjectQueryHeap);
}

Vd3d12Fence* fence_from(Vd3d12Handle handle) {
    return object_from<Vd3d12Fence>(handle, kObjectFence);
}

Vd3d12FrameRing* frame_ring_from(Vd3d12Handle handle) {
    return object_from<Vd3d12FrameRing>(handle, kObjectFrameRing);
}

Vd3d12Swapchain* swapchain_from(Vd3d12Handle handle) {
    return object_from<Vd3d12Swapchain>(handle, kObjectSwapchain);
}

Vd3d12Offscreen* offscreen_from(Vd3d12Handle handle) {
    return object_from<Vd3d12Offscreen>(handle, kObjectOffscreen);
}

template <typename T>
void release_com(T*& value) {
    if (value != nullptr) {
        value->Release();
        value = nullptr;
    }
}

void copy_wide_utf8(char* destination, size_t capacity, const wchar_t* source) {
    if (destination == nullptr || capacity == 0) {
        return;
    }
    destination[0] = '\0';
    if (source == nullptr) {
        return;
    }
    const int required = WideCharToMultiByte(CP_UTF8, 0, source, -1, nullptr, 0, nullptr, nullptr);
    if (required <= 0) {
        return;
    }
    if (static_cast<size_t>(required) > capacity) {
        WideCharToMultiByte(CP_UTF8, 0, source, -1, destination, static_cast<int>(capacity - 1), nullptr, nullptr);
        destination[capacity - 1] = '\0';
        return;
    }
    WideCharToMultiByte(CP_UTF8, 0, source, -1, destination, required, nullptr, nullptr);
}

bool is_depth_format(DXGI_FORMAT format) {
    switch (format) {
    case DXGI_FORMAT_D16_UNORM:
    case DXGI_FORMAT_D24_UNORM_S8_UINT:
    case DXGI_FORMAT_D32_FLOAT:
    case DXGI_FORMAT_D32_FLOAT_S8X24_UINT:
        return true;
    default:
        return false;
    }
}

bool is_supported_sample_count(uint32_t count) {
    return count == 1 || count == 2 || count == 4 || count == 8;
}

D3D12_RESOURCE_STATES initial_state_for_heap(uint32_t heapType, uint32_t requested) {
    if (heapType == VD3D12_HEAP_UPLOAD) {
        return D3D12_RESOURCE_STATE_GENERIC_READ;
    }
    if (heapType == VD3D12_HEAP_READBACK) {
        return D3D12_RESOURCE_STATE_COPY_DEST;
    }
    return static_cast<D3D12_RESOURCE_STATES>(requested);
}

D3D12_HEAP_TYPE to_heap_type(uint32_t type) {
    switch (type) {
    case VD3D12_HEAP_UPLOAD:
        return D3D12_HEAP_TYPE_UPLOAD;
    case VD3D12_HEAP_READBACK:
        return D3D12_HEAP_TYPE_READBACK;
    case VD3D12_HEAP_CUSTOM:
        return D3D12_HEAP_TYPE_CUSTOM;
    case VD3D12_HEAP_DEFAULT:
    default:
        return D3D12_HEAP_TYPE_DEFAULT;
    }
}

D3D12_RESOURCE_FLAGS texture_resource_flags(uint32_t usage) {
    UINT flags = D3D12_RESOURCE_FLAG_NONE;
    if ((usage & VD3D12_TEXTURE_STORAGE) != 0) {
        flags |= D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    }
    if ((usage & VD3D12_TEXTURE_COLOR_ATTACHMENT) != 0) {
        flags |= D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    }
    if ((usage & VD3D12_TEXTURE_DEPTH_STENCIL_ATTACHMENT) != 0) {
        flags |= D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
    }
    return static_cast<D3D12_RESOURCE_FLAGS>(flags);
}

D3D12_RESOURCE_DESC make_buffer_desc(uint64_t size, uint32_t usage) {
    D3D12_RESOURCE_DESC desc = {};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Alignment = 0;
    desc.Width = size;
    desc.Height = 1;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = DXGI_FORMAT_UNKNOWN;
    desc.SampleDesc.Count = 1;
    desc.SampleDesc.Quality = 0;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    desc.Flags = ((usage & VD3D12_BUFFER_STORAGE) != 0)
        ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS
        : D3D12_RESOURCE_FLAG_NONE;
    return desc;
}

D3D12_RESOURCE_DESC make_texture_desc(uint32_t dimension, uint32_t width, uint32_t height,
    uint32_t depthOrArraySize, uint32_t mipLevels, uint32_t format, uint32_t sampleCount,
    uint32_t sampleQuality, uint32_t usage) {
    D3D12_RESOURCE_DESC desc = {};
    switch (dimension) {
    case VD3D12_DIMENSION_1D:
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE1D;
        break;
    case VD3D12_DIMENSION_3D:
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE3D;
        break;
    case VD3D12_DIMENSION_2D:
    default:
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        break;
    }
    desc.Alignment = 0;
    desc.Width = width;
    desc.Height = height;
    desc.DepthOrArraySize = static_cast<UINT16>(depthOrArraySize);
    desc.MipLevels = static_cast<UINT16>(mipLevels);
    desc.Format = static_cast<DXGI_FORMAT>(format);
    desc.SampleDesc.Count = sampleCount;
    desc.SampleDesc.Quality = sampleQuality;
    desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    desc.Flags = texture_resource_flags(usage);
    return desc;
}

bool valid_dimension(uint32_t dimension) {
    return dimension == VD3D12_DIMENSION_1D || dimension == VD3D12_DIMENSION_2D
        || dimension == VD3D12_DIMENSION_3D;
}

bool valid_heap_type(uint32_t type) {
    return type == VD3D12_HEAP_DEFAULT || type == VD3D12_HEAP_UPLOAD
        || type == VD3D12_HEAP_READBACK || type == VD3D12_HEAP_CUSTOM;
}

D3D12_GPU_VIRTUAL_ADDRESS buffer_address(const Vd3d12Buffer* buffer, uint64_t offset) {
    return static_cast<D3D12_GPU_VIRTUAL_ADDRESS>(buffer->gpuAddress + offset);
}

bool checked_add_u64(uint64_t left, uint64_t right, uint64_t* output) {
    if (left > UINT64_MAX - right) {
        return false;
    }
    *output = left + right;
    return true;
}

static D3D_FEATURE_LEVEL query_max_feature_level(IDXGIAdapter1* adapter) {
    static const D3D_FEATURE_LEVEL levels[] = {
        static_cast<D3D_FEATURE_LEVEL>(0xC200), /* 12_2 */
        static_cast<D3D_FEATURE_LEVEL>(0xC100), /* 12_1 */
        static_cast<D3D_FEATURE_LEVEL>(0xC000), /* 12_0 */
        static_cast<D3D_FEATURE_LEVEL>(0xB100), /* 11_1 */
        static_cast<D3D_FEATURE_LEVEL>(0xB000)  /* 11_0 */
    };
    if (adapter == nullptr) {
        return static_cast<D3D_FEATURE_LEVEL>(0);
    }
    for (size_t index = 0; index < sizeof(levels) / sizeof(levels[0]); index += 1) {
        const HRESULT hr = D3D12CreateDevice(adapter, levels[index], __uuidof(ID3D12Device), nullptr);
        if (SUCCEEDED(hr)) {
            return levels[index];
        }
    }
    return static_cast<D3D_FEATURE_LEVEL>(0);
}

static void format_driver_version(IDXGIAdapter1* adapter, char* output, size_t capacity) {
    if (output == nullptr || capacity == 0) {
        return;
    }
    output[0] = '\0';
    if (adapter == nullptr) {
        return;
    }
    LARGE_INTEGER version = {};
    const HRESULT hr = adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &version);
    if (FAILED(hr)) {
        return;
    }
    snprintf(output, capacity, "%u.%u.%u.%u",
        static_cast<unsigned>(HIWORD(version.HighPart)),
        static_cast<unsigned>(LOWORD(version.HighPart)),
        static_cast<unsigned>(HIWORD(version.LowPart)),
        static_cast<unsigned>(LOWORD(version.LowPart)));
}

static bool fill_adapter_info(IDXGIAdapter1* adapter1, Vd3d12AdapterInfo* output) {
    if (adapter1 == nullptr || output == nullptr) {
        return false;
    }
    memset(output, 0, sizeof(*output));
    DXGI_ADAPTER_DESC1 desc = {};
    if (FAILED(adapter1->GetDesc1(&desc))) {
        return false;
    }
    copy_wide_utf8(output->name, sizeof(output->name), desc.Description);
    format_driver_version(adapter1, output->driverVersion, sizeof(output->driverVersion));
    output->vendorId = desc.VendorId;
    output->deviceId = desc.DeviceId;
    output->subsystemId = desc.SubSysId;
    output->revision = desc.Revision;
    output->dedicatedVideoMemory = static_cast<uint64_t>(desc.DedicatedVideoMemory);
    output->dedicatedSystemMemory = static_cast<uint64_t>(desc.DedicatedSystemMemory);
    output->sharedSystemMemory = static_cast<uint64_t>(desc.SharedSystemMemory);
    output->luid = (static_cast<uint64_t>(desc.AdapterLuid.HighPart) << 32)
        | static_cast<uint64_t>(desc.AdapterLuid.LowPart);
    if ((desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0) {
        output->flags |= VD3D12_ADAPTER_FLAG_SOFTWARE;
    }
    output->featureLevel = static_cast<uint32_t>(query_max_feature_level(adapter1));
    return true;
}

static HRESULT create_factory(bool debug, IDXGIFactory4** output) {
    if (output == nullptr) {
        return E_INVALIDARG;
    }
    *output = nullptr;
    UINT flags = debug ? DXGI_CREATE_FACTORY_DEBUG : 0;
    HRESULT hr = CreateDXGIFactory2(flags, IID_PPV_ARGS(output));
    if (FAILED(hr) && debug) {
        hr = CreateDXGIFactory2(0, IID_PPV_ARGS(output));
    }
    return hr;
}

static Vd3d12Queue* create_queue_wrapper(ID3D12Device* device, D3D12_COMMAND_LIST_TYPE type,
    uint32_t kind) {
    if (device == nullptr) {
        return nullptr;
    }
    D3D12_COMMAND_QUEUE_DESC desc = {};
    desc.Type = type;
    desc.Priority = D3D12_COMMAND_QUEUE_PRIORITY_NORMAL;
    desc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
    desc.NodeMask = 0;
    ID3D12CommandQueue* queue = nullptr;
    const HRESULT hr = device->CreateCommandQueue(&desc, IID_PPV_ARGS(&queue));
    if (FAILED(hr)) {
        return nullptr;
    }
    Vd3d12Queue* wrapper = new (std::nothrow) Vd3d12Queue();
    if (wrapper == nullptr) {
        queue->Release();
        return nullptr;
    }
    memset(wrapper, 0, sizeof(*wrapper));
    wrapper->header.magic = kObjectMagic;
    wrapper->header.kind = kObjectQueue;
    wrapper->queue = queue;
    wrapper->type = kind;
    return wrapper;
}

static void destroy_queue_wrapper(Vd3d12Queue* queue) {
    if (queue == nullptr) {
        return;
    }
    release_com(queue->queue);
    delete queue;
}

static Vd3d12Result fill_device_caps(Vd3d12Device* device) {
    if (device == nullptr || device->device == nullptr) {
        return fail_message(VD3D12_INVALID_ARGUMENT, "null device");
    }
    D3D12_FEATURE_DATA_D3D12_OPTIONS options = {};
    HRESULT hr = device->device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS, &options,
        sizeof(options));
    if (FAILED(hr)) {
        return fail_hresult("CheckFeatureSupport(D3D12_OPTIONS)", hr, device->device);
    }
    D3D12_FEATURE_DATA_ARCHITECTURE architecture = {};
    architecture.NodeIndex = 0;
    hr = device->device->CheckFeatureSupport(D3D12_FEATURE_ARCHITECTURE, &architecture,
        sizeof(architecture));
    if (FAILED(hr)) {
        return fail_hresult("CheckFeatureSupport(ARCHITECTURE)", hr, device->device);
    }
    D3D_FEATURE_LEVEL levels[] = {
        static_cast<D3D_FEATURE_LEVEL>(0xC200),
        static_cast<D3D_FEATURE_LEVEL>(0xC100),
        static_cast<D3D_FEATURE_LEVEL>(0xC000),
        static_cast<D3D_FEATURE_LEVEL>(0xB100),
        static_cast<D3D_FEATURE_LEVEL>(0xB000)
    };
    D3D12_FEATURE_DATA_FEATURE_LEVELS featureLevels = {};
    featureLevels.NumFeatureLevels = static_cast<UINT>(sizeof(levels) / sizeof(levels[0]));
    featureLevels.pFeatureLevelsRequested = levels;
    hr = device->device->CheckFeatureSupport(D3D12_FEATURE_FEATURE_LEVELS, &featureLevels,
        sizeof(featureLevels));
    if (FAILED(hr)) {
        return fail_hresult("CheckFeatureSupport(FEATURE_LEVELS)", hr, device->device);
    }
    uint32_t highestShaderModel = 0;
    for (int model = 0x68; model >= 0x60; model -= 1) {
        D3D12_FEATURE_DATA_SHADER_MODEL shaderModel = {};
        shaderModel.HighestShaderModel = static_cast<D3D_SHADER_MODEL>(model);
        hr = device->device->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &shaderModel,
            sizeof(shaderModel));
        if (SUCCEEDED(hr)) {
            highestShaderModel = static_cast<uint32_t>(shaderModel.HighestShaderModel);
            break;
        }
    }
    device->caps.featureLevel = static_cast<uint32_t>(featureLevels.MaxSupportedFeatureLevel);
    device->caps.highestShaderModel = highestShaderModel;
    device->caps.resourceBindingTier = static_cast<uint32_t>(options.ResourceBindingTier);
    device->caps.descriptorSizes[0] = device->device->GetDescriptorHandleIncrementSize(
        D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    device->caps.descriptorSizes[1] = device->device->GetDescriptorHandleIncrementSize(
        D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
    device->caps.descriptorSizes[2] = device->device->GetDescriptorHandleIncrementSize(
        D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    device->caps.descriptorSizes[3] = device->device->GetDescriptorHandleIncrementSize(
        D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
    device->caps.maxRootSignatureDwords = 64;
    if (architecture.UMA) {
        device->caps.flags |= VD3D12_DEVICE_CAP_UMA;
        device->adapterInfo.flags |= VD3D12_ADAPTER_FLAG_UMA;
    }
    if (architecture.CacheCoherentUMA) {
        device->adapterInfo.flags |= VD3D12_ADAPTER_FLAG_CACHE_COHERENT_UMA;
    }
    if (architecture.TileBasedRenderer) {
        device->adapterInfo.flags |= VD3D12_ADAPTER_FLAG_TILE_BASED;
    }
    if (device->debug) {
        device->caps.flags |= VD3D12_DEVICE_CAP_DEBUG;
    }
    if (device->directQueue != nullptr) {
        uint64_t frequency = 0;
        if (SUCCEEDED(device->directQueue->queue->GetTimestampFrequency(&frequency))) {
            device->caps.timestampFrequency = static_cast<uint32_t>(frequency);
        }
    }
    return VD3D12_OK;
}

static Vd3d12Result configure_debug_layer(bool gpuValidation, bool* enabled) {
    if (enabled != nullptr) {
        *enabled = false;
    }
    ID3D12Debug* debug = nullptr;
    const HRESULT hr = D3D12GetDebugInterface(IID_PPV_ARGS(&debug));
    if (FAILED(hr) || debug == nullptr) {
        return fail_message(VD3D12_BACKEND_UNAVAILABLE,
            "D3D12 debug layer is unavailable; install the Graphics Tools optional feature or disable debug validation");
    }
    debug->EnableDebugLayer();
    if (gpuValidation) {
        ID3D12Debug1* debug1 = nullptr;
        if (SUCCEEDED(debug->QueryInterface(IID_PPV_ARGS(&debug1))) && debug1 != nullptr) {
            debug1->SetEnableGPUBasedValidation(TRUE);
            debug1->Release();
        } else {
            release_com(debug);
            return fail_message(VD3D12_UNSUPPORTED_FEATURE,
                "D3D12 GPU-based validation is unavailable on this debug layer");
        }
    }
    release_com(debug);
    if (enabled != nullptr) {
        *enabled = true;
    }
    return VD3D12_OK;
}

static Vd3d12Result configure_info_queue(Vd3d12Device* device) {
    if (device == nullptr || device->device == nullptr) {
        return VD3D12_OK;
    }
    ID3D12InfoQueue* queue = nullptr;
    if (SUCCEEDED(device->device->QueryInterface(IID_PPV_ARGS(&queue))) && queue != nullptr) {
        queue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_CORRUPTION, FALSE);
        queue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_ERROR, FALSE);
        queue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_WARNING, FALSE);
        queue->SetMuteDebugOutput(FALSE);
        device->infoQueue = queue;
    }
    return VD3D12_OK;
}

} // namespace

VD3D12_API uint32_t vd3d12_abi_version(void) {
    return VD3D12_ABI_VERSION;
}

VD3D12_API void vd3d12_last_error(Vd3d12Error* outError) {
    if (outError == nullptr) {
        return;
    }
    *outError = t_error;
}

VD3D12_API const char* vd3d12_result_name(int32_t result) {
    switch (result) {
    case VD3D12_OK: return "ok";
    case VD3D12_INVALID_ARGUMENT: return "invalid-argument";
    case VD3D12_INVALID_STATE: return "invalid-state";
    case VD3D12_UNSUPPORTED_FEATURE: return "unsupported-feature";
    case VD3D12_LIMIT_EXCEEDED: return "limit-exceeded";
    case VD3D12_OUT_OF_MEMORY: return "out-of-memory";
    case VD3D12_DEVICE_LOST: return "device-lost";
    case VD3D12_SURFACE_LOST: return "surface-lost";
    case VD3D12_SURFACE_OUT_OF_DATE: return "surface-out-of-date";
    case VD3D12_TIMEOUT: return "timeout";
    case VD3D12_SHADER_INVALID: return "shader-invalid";
    case VD3D12_PIPELINE_INVALID: return "pipeline-invalid";
    case VD3D12_RESOURCE_CLOSED: return "resource-closed";
    case VD3D12_NOT_READY: return "not-ready";
    case VD3D12_VALIDATION_FAILED: return "validation-failed";
    case VD3D12_BACKEND_MISMATCH: return "backend-mismatch";
    case VD3D12_BACKEND_UNAVAILABLE: return "backend-unavailable";
    case VD3D12_INTERNAL: return "internal";
    default: return "unknown";
    }
}

VD3D12_API uint32_t vd3d12_adapter_count(void) {
    clear_error();
    IDXGIFactory4* factory = nullptr;
    HRESULT hr = create_factory(false, &factory);
    if (FAILED(hr) || factory == nullptr) {
        fail_hresult("CreateDXGIFactory2", hr, nullptr);
        return 0;
    }
    uint32_t count = 0;
    while (count < 64) {
        IDXGIAdapter1* adapter = nullptr;
        if (FAILED(factory->EnumAdapters1(count, &adapter))) {
            break;
        }
        release_com(adapter);
        count += 1;
    }
    release_com(factory);
    return count;
}

VD3D12_API Vd3d12Result vd3d12_adapter_info(uint32_t index, Vd3d12AdapterInfo* outInfo) {
    clear_error();
    if (outInfo == nullptr) {
        return fail_message(VD3D12_INVALID_ARGUMENT, "adapter info output is null");
    }
    IDXGIFactory4* factory = nullptr;
    HRESULT hr = create_factory(false, &factory);
    if (FAILED(hr) || factory == nullptr) {
        return fail_hresult("CreateDXGIFactory2", hr, nullptr);
    }
    IDXGIAdapter1* adapter = nullptr;
    hr = factory->EnumAdapters1(index, &adapter);
    if (FAILED(hr) || adapter == nullptr) {
        release_com(factory);
        return fail_message(VD3D12_INVALID_ARGUMENT, "adapter index is out of range");
    }
    const bool filled = fill_adapter_info(adapter, outInfo);
    release_com(adapter);
    release_com(factory);
    if (!filled) {
        return fail_message(VD3D12_INVALID_ARGUMENT, "adapter description is unavailable");
    }
    return VD3D12_OK;
}

VD3D12_API Vd3d12Result vd3d12_adapter_supports_d3d12(uint32_t index, uint32_t featureLevel,
    int32_t* outSupported) {
    clear_error();
    if (outSupported == nullptr) {
        return fail_message(VD3D12_INVALID_ARGUMENT, "adapter support output is null");
    }
    *outSupported = 0;
    IDXGIFactory4* factory = nullptr;
    HRESULT hr = create_factory(false, &factory);
    if (FAILED(hr) || factory == nullptr) {
        return fail_hresult("CreateDXGIFactory2", hr, nullptr);
    }
    IDXGIAdapter1* adapter = nullptr;
    hr = factory->EnumAdapters1(index, &adapter);
    if (FAILED(hr) || adapter == nullptr) {
        release_com(factory);
        return fail_message(VD3D12_INVALID_ARGUMENT, "adapter index is out of range");
    }
    const D3D_FEATURE_LEVEL level = featureLevel == 0
        ? static_cast<D3D_FEATURE_LEVEL>(0xB000)
        : static_cast<D3D_FEATURE_LEVEL>(featureLevel);
    const HRESULT support = D3D12CreateDevice(adapter, level, __uuidof(ID3D12Device), nullptr);
    release_com(adapter);
    release_com(factory);
    *outSupported = SUCCEEDED(support) ? 1 : 0;
    return VD3D12_OK;
}

VD3D12_API Vd3d12Handle vd3d12_create_device(const Vd3d12DeviceDesc* desc) {
    clear_error();
    if (desc == nullptr) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK, "device description is null");
        return 0;
    }
    if (desc->applicationName != nullptr) {
        size_t length = 0;
        while (length < 256 && desc->applicationName[length] != '\0') {
            length += 1;
        }
        if (length >= 256) {
            set_error(VD3D12_INVALID_ARGUMENT, S_OK, "application name exceeds 255 bytes");
            return 0;
        }
    }
    const bool debug = (desc->flags & VD3D12_DEVICE_DEBUG) != 0;
    const bool gpuValidation = (desc->flags & VD3D12_DEVICE_GPU_VALIDATION) != 0;
    const bool allowSoftware = (desc->flags & VD3D12_DEVICE_ALLOW_SOFTWARE) != 0;
    const bool highPerformance = (desc->flags & VD3D12_DEVICE_HIGH_PERFORMANCE) != 0;
    const bool wantComputeQueue = (desc->flags & VD3D12_DEVICE_COMPUTE_QUEUE) != 0;
    const bool wantCopyQueue = (desc->flags & VD3D12_DEVICE_COPY_QUEUE) != 0;
    bool debugEnabled = false;
    if (debug || gpuValidation) {
        const Vd3d12Result debugResult = configure_debug_layer(gpuValidation, &debugEnabled);
        if (debugResult != VD3D12_OK) {
            return 0;
        }
    }
    IDXGIFactory4* factory = nullptr;
    HRESULT hr = create_factory(debug, &factory);
    if (FAILED(hr) || factory == nullptr) {
        set_error(VD3D12_BACKEND_UNAVAILABLE, hr,
            "Direct3D 12 is unavailable: DXGI factory creation failed");
        return 0;
    }
    IDXGIAdapter1* adapter = nullptr;
    if (desc->adapterIndex >= 0) {
        hr = factory->EnumAdapters1(static_cast<UINT>(desc->adapterIndex), &adapter);
    } else if (highPerformance) {
        IDXGIFactory6* factory6 = nullptr;
        if (SUCCEEDED(factory->QueryInterface(IID_PPV_ARGS(&factory6))) && factory6 != nullptr) {
            hr = factory6->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,
                IID_PPV_ARGS(&adapter));
            factory6->Release();
        }
    }
    if (adapter == nullptr) {
        hr = factory->EnumAdapters1(0, &adapter);
    }
    if ((adapter == nullptr) && allowSoftware) {
        hr = factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter));
    }
    if (adapter == nullptr) {
        release_com(factory);
        set_error(VD3D12_BACKEND_UNAVAILABLE, hr,
            "Direct3D 12 is unavailable: no adapter was found");
        return 0;
    }
    const D3D_FEATURE_LEVEL minimum = desc->minimumFeatureLevel == 0
        ? static_cast<D3D_FEATURE_LEVEL>(0xB000)
        : static_cast<D3D_FEATURE_LEVEL>(desc->minimumFeatureLevel);
    ID3D12Device* d3dDevice = nullptr;
    hr = D3D12CreateDevice(adapter, minimum, IID_PPV_ARGS(&d3dDevice));
    if (FAILED(hr) && allowSoftware) {
        release_com(adapter);
        hr = factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter));
        if (SUCCEEDED(hr) && adapter != nullptr) {
            hr = D3D12CreateDevice(adapter, minimum, IID_PPV_ARGS(&d3dDevice));
        }
    }
    if (FAILED(hr) || d3dDevice == nullptr) {
        release_com(adapter);
        release_com(factory);
        return fail_hresult("D3D12CreateDevice", hr, nullptr);
    }
    Vd3d12Device* device = new (std::nothrow) Vd3d12Device();
    if (device == nullptr) {
        release_com(d3dDevice);
        release_com(adapter);
        release_com(factory);
        set_error(VD3D12_OUT_OF_MEMORY, S_OK, "cannot allocate the D3D12 device wrapper");
        return 0;
    }
    memset(device, 0, sizeof(*device));
    device->header.magic = kObjectMagic;
    device->header.kind = kObjectDevice;
    device->device = d3dDevice;
    device->factory = factory;
    device->debug = debugEnabled;
    device->gpuValidation = gpuValidation;
    if (FAILED(adapter->QueryInterface(IID_PPV_ARGS(&device->adapter)))) {
        device->adapter = nullptr;
    }
    fill_adapter_info(adapter, &device->adapterInfo);
    device->adapterInfo.featureLevel = static_cast<uint32_t>(query_max_feature_level(adapter));
    DXGI_ADAPTER_DESC1 adapterDesc = {};
    if (SUCCEEDED(adapter->GetDesc1(&adapterDesc))) {
        device->luid = adapterDesc.AdapterLuid;
    }
    device->directQueue = create_queue_wrapper(d3dDevice, D3D12_COMMAND_LIST_TYPE_DIRECT,
        VD3D12_QUEUE_DIRECT);
    if (device->directQueue != nullptr) {
        device->directQueue->device = device;
    }
    if (device->directQueue == nullptr) {
        release_com(device->adapter);
        release_com(d3dDevice);
        release_com(factory);
        delete device;
        set_error(VD3D12_BACKEND_UNAVAILABLE, S_OK,
            "Direct3D 12 is unavailable: direct command queue creation failed");
        return 0;
    }
    if (wantComputeQueue) {
        device->computeQueue = create_queue_wrapper(d3dDevice, D3D12_COMMAND_LIST_TYPE_COMPUTE,
            VD3D12_QUEUE_COMPUTE);
        if (device->computeQueue != nullptr) {
            device->computeQueue->device = device;
        }
        if (device->computeQueue == nullptr) {
            destroy_queue_wrapper(device->directQueue);
            release_com(device->adapter);
            release_com(d3dDevice);
            release_com(factory);
            delete device;
            set_error(VD3D12_BACKEND_UNAVAILABLE, S_OK,
                "Direct3D 12 compute command queue creation failed");
            return 0;
        }
        device->caps.flags |= VD3D12_DEVICE_CAP_COMPUTE_QUEUE;
    }
    if (wantCopyQueue) {
        device->copyQueue = create_queue_wrapper(d3dDevice, D3D12_COMMAND_LIST_TYPE_COPY,
            VD3D12_QUEUE_COPY);
        if (device->copyQueue != nullptr) {
            device->copyQueue->device = device;
        }
        if (device->copyQueue == nullptr) {
            destroy_queue_wrapper(device->computeQueue);
            destroy_queue_wrapper(device->directQueue);
            release_com(device->adapter);
            release_com(d3dDevice);
            release_com(factory);
            delete device;
            set_error(VD3D12_BACKEND_UNAVAILABLE, S_OK,
                "Direct3D 12 copy command queue creation failed");
            return 0;
        }
        device->caps.flags |= VD3D12_DEVICE_CAP_COPY_QUEUE;
    }
    const Vd3d12Result capsResult = fill_device_caps(device);
    if (capsResult != VD3D12_OK) {
        destroy_queue_wrapper(device->copyQueue);
        destroy_queue_wrapper(device->computeQueue);
        destroy_queue_wrapper(device->directQueue);
        release_com(device->adapter);
        release_com(d3dDevice);
        release_com(factory);
        delete device;
        return 0;
    }
    IDXGIFactory5* factory5 = nullptr;
    if (SUCCEEDED(factory->QueryInterface(IID_PPV_ARGS(&factory5))) && factory5 != nullptr) {
        BOOL allowTearing = FALSE;
        if (SUCCEEDED(factory5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING,
            &allowTearing, sizeof(allowTearing))) && allowTearing) {
            device->tearingSupported = true;
            device->caps.flags |= VD3D12_DEVICE_CAP_TEARING;
        }
        factory5->Release();
    }
    configure_info_queue(device);
    release_com(adapter);
    return reinterpret_cast<Vd3d12Handle>(device);
}

VD3D12_API Vd3d12Handle vd3d12_device_queue(Vd3d12Handle deviceHandle, uint32_t kind) {
    clear_error();
    Vd3d12Device* device = device_from(deviceHandle);
    if (device == nullptr) {
        return 0;
    }
    Vd3d12Queue* queue = nullptr;
    switch (kind) {
    case VD3D12_QUEUE_DIRECT:
        queue = device->directQueue;
        break;
    case VD3D12_QUEUE_COMPUTE:
        queue = device->computeQueue;
        break;
    case VD3D12_QUEUE_COPY:
        queue = device->copyQueue;
        break;
    default:
        set_error(VD3D12_INVALID_ARGUMENT, S_OK, "unknown queue kind");
        return 0;
    }
    if (queue == nullptr) {
        set_error(VD3D12_UNSUPPORTED_FEATURE, S_OK, "the requested queue was not created");
        return 0;
    }
    return reinterpret_cast<Vd3d12Handle>(queue);
}

VD3D12_API Vd3d12Result vd3d12_device_adapter_info(Vd3d12Handle deviceHandle,
    Vd3d12AdapterInfo* outInfo) {
    clear_error();
    Vd3d12Device* device = device_from(deviceHandle);
    if (device == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    if (outInfo == nullptr) {
        return fail_message(VD3D12_INVALID_ARGUMENT, "adapter info output is null");
    }
    *outInfo = device->adapterInfo;
    return VD3D12_OK;
}

VD3D12_API Vd3d12Result vd3d12_device_caps(Vd3d12Handle deviceHandle,
    Vd3d12DeviceCaps* outCaps) {
    clear_error();
    Vd3d12Device* device = device_from(deviceHandle);
    if (device == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    if (outCaps == nullptr) {
        return fail_message(VD3D12_INVALID_ARGUMENT, "device caps output is null");
    }
    *outCaps = device->caps;
    return VD3D12_OK;
}

VD3D12_API Vd3d12Result vd3d12_device_memory_info(Vd3d12Handle deviceHandle,
    uint32_t nonLocal, Vd3d12MemoryInfo* outInfo) {
    clear_error();
    Vd3d12Device* device = device_from(deviceHandle);
    if (device == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    if (outInfo == nullptr) {
        return fail_message(VD3D12_INVALID_ARGUMENT, "memory info output is null");
    }
    if (device->adapter == nullptr) {
        return fail_message(VD3D12_UNSUPPORTED_FEATURE,
            "DXGI adapter memory reporting is unavailable");
    }
    DXGI_QUERY_VIDEO_MEMORY_INFO info = {};
    const HRESULT hr = device->adapter->QueryVideoMemoryInfo(0,
        nonLocal != 0 ? DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL : DXGI_MEMORY_SEGMENT_GROUP_LOCAL,
        &info);
    if (FAILED(hr)) {
        return fail_hresult("QueryVideoMemoryInfo", hr, device->device);
    }
    outInfo->budgetBytes = info.Budget;
    outInfo->currentUsageBytes = info.CurrentUsage;
    outInfo->availableForReservationBytes = info.AvailableForReservation;
    outInfo->currentReservationBytes = info.CurrentReservation;
    return VD3D12_OK;
}

VD3D12_API int32_t vd3d12_device_removed_reason(Vd3d12Handle deviceHandle) {
    clear_error();
    Vd3d12Device* device = device_from(deviceHandle);
    if (device == nullptr || device->device == nullptr) {
        return 0;
    }
    return static_cast<int32_t>(device->device->GetDeviceRemovedReason());
}

VD3D12_API uint32_t vd3d12_device_validation_log(Vd3d12Handle deviceHandle, char* outText,
    uint32_t capacity) {
    clear_error();
    Vd3d12Device* device = device_from(deviceHandle);
    if (device == nullptr || device->infoQueue == nullptr) {
        return 0;
    }
    if (outText == nullptr || capacity == 0) {
        if (outText != nullptr) {
            outText[0] = '\0';
        }
        return 0;
    }
    outText[0] = '\0';
    uint32_t written = 0;
    const UINT64 count = device->infoQueue->GetNumStoredMessages();
    for (UINT64 index = 0; index < count && written + 1 < capacity; index += 1) {
        SIZE_T messageBytes = 0;
        if (FAILED(device->infoQueue->GetMessage(index, nullptr, &messageBytes))
            || messageBytes == 0) {
            continue;
        }
        D3D12_MESSAGE* message = static_cast<D3D12_MESSAGE*>(malloc(messageBytes));
        if (message == nullptr) {
            break;
        }
        if (SUCCEEDED(device->infoQueue->GetMessage(index, message, &messageBytes))
            && message->pDescription != nullptr) {
            const char* description = message->pDescription;
            while (*description != '\0' && written + 1 < capacity) {
                outText[written] = *description;
                written += 1;
                description += 1;
            }
            if (written + 1 < capacity) {
                outText[written] = '\n';
                written += 1;
            }
        }
        free(message);
    }
    outText[written] = '\0';
    device->infoQueue->ClearStoredMessages();
    return written;
}

VD3D12_API void vd3d12_device_destroy(Vd3d12Handle deviceHandle) {
    clear_error();
    Vd3d12Device* device = device_from(deviceHandle);
    if (device == nullptr) {
        return;
    }
    destroy_queue_wrapper(device->copyQueue);
    destroy_queue_wrapper(device->computeQueue);
    destroy_queue_wrapper(device->directQueue);
    release_com(device->infoQueue);
    release_com(device->adapter);
    release_com(device->device);
    release_com(device->factory);
    delete device;
}

static Vd3d12Texture* wrap_texture_resource(ID3D12Resource* resource, bool owned, uint32_t usage,
    uint32_t flags) {
    if (resource == nullptr) {
        return nullptr;
    }
    Vd3d12Texture* texture = new (std::nothrow) Vd3d12Texture();
    if (texture == nullptr) {
        if (owned) {
            resource->Release();
        }
        return nullptr;
    }
    memset(texture, 0, sizeof(*texture));
    texture->header.magic = kObjectMagic;
    texture->header.kind = kObjectTexture;
    texture->resource = resource;
    texture->owned = owned;
    texture->flags = flags;
    const D3D12_RESOURCE_DESC desc = resource->GetDesc();
    switch (desc.Dimension) {
    case D3D12_RESOURCE_DIMENSION_TEXTURE1D:
        texture->info.dimension = VD3D12_DIMENSION_1D;
        break;
    case D3D12_RESOURCE_DIMENSION_TEXTURE3D:
        texture->info.dimension = VD3D12_DIMENSION_3D;
        break;
    case D3D12_RESOURCE_DIMENSION_TEXTURE2D:
    default:
        texture->info.dimension = VD3D12_DIMENSION_2D;
        break;
    }
    texture->info.width = static_cast<uint32_t>(desc.Width);
    texture->info.height = desc.Height;
    texture->info.depthOrArraySize = desc.DepthOrArraySize;
    texture->info.mipLevels = desc.MipLevels;
    texture->info.format = static_cast<uint32_t>(desc.Format);
    texture->info.sampleCount = desc.SampleDesc.Count;
    texture->info.usage = usage;
    return texture;
}

static Vd3d12Texture* create_committed_texture(Vd3d12Device* device, uint32_t dimension,
    uint32_t width, uint32_t height, uint32_t depthOrArraySize, uint32_t mipLevels,
    uint32_t format, uint32_t sampleCount, uint32_t sampleQuality, uint32_t usage,
    uint32_t initialState, uint32_t flags) {
    if (device == nullptr || device->device == nullptr) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK, "null device");
        return nullptr;
    }
    if (!valid_dimension(dimension)) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK, "invalid texture dimension");
        return nullptr;
    }
    if (width == 0 || height == 0 || depthOrArraySize == 0) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK, "texture extent must be nonzero");
        return nullptr;
    }
    if (width > 16384 || height > 16384) {
        set_error(VD3D12_LIMIT_EXCEEDED, S_OK, "texture width/height exceeds 16384");
        return nullptr;
    }
    if (dimension == VD3D12_DIMENSION_1D && height != 1) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK, "1D texture height must be 1");
        return nullptr;
    }
    if (dimension == VD3D12_DIMENSION_3D && depthOrArraySize > 2048) {
        set_error(VD3D12_LIMIT_EXCEEDED, S_OK, "3D texture depth exceeds 2048");
        return nullptr;
    }
    if (dimension != VD3D12_DIMENSION_3D && depthOrArraySize > 2048) {
        set_error(VD3D12_LIMIT_EXCEEDED, S_OK, "texture array size exceeds 2048");
        return nullptr;
    }
    if (mipLevels == 0 || mipLevels > 15) {
        set_error(VD3D12_LIMIT_EXCEEDED, S_OK, "texture mip level count is outside 1..15");
        return nullptr;
    }
    if (!is_supported_sample_count(sampleCount)) {
        set_error(VD3D12_UNSUPPORTED_FEATURE, S_OK, "texture sample count must be 1, 2, 4 or 8");
        return nullptr;
    }
    if (sampleCount > 1 && mipLevels != 1) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK, "multisampled textures must have one mip level");
        return nullptr;
    }
    if (format == 0) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK, "texture format is DXGI_FORMAT_UNKNOWN");
        return nullptr;
    }
    if ((usage & (VD3D12_TEXTURE_SAMPLED | VD3D12_TEXTURE_STORAGE
        | VD3D12_TEXTURE_COLOR_ATTACHMENT | VD3D12_TEXTURE_DEPTH_STENCIL_ATTACHMENT
        | VD3D12_TEXTURE_COPY_SOURCE | VD3D12_TEXTURE_COPY_DESTINATION)) == 0) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK, "texture has no declared usage");
        return nullptr;
    }
    if ((usage & VD3D12_TEXTURE_COLOR_ATTACHMENT) != 0
        && (usage & VD3D12_TEXTURE_DEPTH_STENCIL_ATTACHMENT) != 0) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK,
            "a texture cannot be both a color and a depth/stencil attachment");
        return nullptr;
    }
    if ((usage & VD3D12_TEXTURE_DEPTH_STENCIL_ATTACHMENT) != 0
        && !is_depth_format(static_cast<DXGI_FORMAT>(format))) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK,
            "depth/stencil texture usage requires a depth/stencil format");
        return nullptr;
    }
    if ((flags & (VD3D12_TEXTURE_CUBE | VD3D12_TEXTURE_CUBE_ARRAY)) != 0) {
        if (dimension != VD3D12_DIMENSION_2D || sampleCount != 1
            || (depthOrArraySize % 6) != 0) {
            set_error(VD3D12_INVALID_ARGUMENT, S_OK,
                "cube textures must be 2D, single-sampled and a multiple of six array slices");
            return nullptr;
        }
    }
    D3D12_HEAP_PROPERTIES heapProperties = {};
    heapProperties.Type = D3D12_HEAP_TYPE_DEFAULT;
    heapProperties.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
    heapProperties.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
    heapProperties.CreationNodeMask = 0;
    heapProperties.VisibleNodeMask = 0;
    const D3D12_RESOURCE_DESC desc = make_texture_desc(dimension, width, height,
        depthOrArraySize, mipLevels, format, sampleCount, sampleQuality, usage);
    D3D12_CLEAR_VALUE clearValue = {};
    D3D12_CLEAR_VALUE* clearPointer = nullptr;
    if ((usage & VD3D12_TEXTURE_COLOR_ATTACHMENT) != 0) {
        clearValue.Format = static_cast<DXGI_FORMAT>(format);
        clearValue.Color[0] = 0.0f;
        clearValue.Color[1] = 0.0f;
        clearValue.Color[2] = 0.0f;
        clearValue.Color[3] = 1.0f;
        clearPointer = &clearValue;
    } else if ((usage & VD3D12_TEXTURE_DEPTH_STENCIL_ATTACHMENT) != 0) {
        clearValue.Format = static_cast<DXGI_FORMAT>(format);
        clearValue.DepthStencil.Depth = 1.0f;
        clearValue.DepthStencil.Stencil = 0;
        clearPointer = &clearValue;
    }
    ID3D12Resource* resource = nullptr;
    const HRESULT hr = device->device->CreateCommittedResource(&heapProperties,
        D3D12_HEAP_FLAG_NONE, &desc, static_cast<D3D12_RESOURCE_STATES>(initialState),
        clearPointer, IID_PPV_ARGS(&resource));
    if (FAILED(hr)) {
        fail_hresult("CreateCommittedResource(texture)", hr, device->device);
        return nullptr;
    }
    Vd3d12Texture* texture = wrap_texture_resource(resource, true, usage, flags);
    if (texture == nullptr) {
        set_error(VD3D12_OUT_OF_MEMORY, S_OK, "cannot allocate the texture wrapper");
        return nullptr;
    }
    return texture;
}

VD3D12_API Vd3d12Handle vd3d12_create_swapchain(Vd3d12Handle deviceHandle,
    Vd3d12Handle queueHandle, void* hwndValue, uint32_t width, uint32_t height,
    uint32_t format, uint32_t bufferCount, uint32_t presentMode, uint32_t colorSpace,
    uint32_t flags) {
    clear_error();
    Vd3d12Device* device = device_from(deviceHandle);
    if (device == nullptr) {
        return 0;
    }
    Vd3d12Queue* queue = queue_from(queueHandle);
    if (queue == nullptr) {
        return 0;
    }
    if (queue->type != VD3D12_QUEUE_DIRECT) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK, "DXGI swapchains require the direct queue");
        return 0;
    }
    if (hwndValue == nullptr) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK, "swapchain window handle is null");
        return 0;
    }
    if (width == 0 || height == 0 || width > 16384 || height > 16384) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK, "swapchain extent is outside 1..16384");
        return 0;
    }
    if (bufferCount < 2 || bufferCount > VD3D12_MAX_SWAPCHAIN_BUFFERS) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK, "swapchain buffer count must be 2..4");
        return 0;
    }
    if (presentMode > VD3D12_PRESENT_FIFO_RELAXED || colorSpace > VD3D12_COLOR_SPACE_LINEAR_SCRGB) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK, "unknown swapchain present mode or color space");
        return 0;
    }
    DXGI_SWAP_CHAIN_DESC1 desc = {};
    desc.Width = width;
    desc.Height = height;
    desc.Format = static_cast<DXGI_FORMAT>(format);
    desc.Stereo = FALSE;
    desc.SampleDesc.Count = 1;
    desc.SampleDesc.Quality = 0;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = bufferCount;
    desc.Scaling = DXGI_SCALING_STRETCH;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    desc.Flags = 0;
    const bool wantsTearing = presentMode == VD3D12_PRESENT_IMMEDIATE
        || (flags & VD3D12_SWAPCHAIN_ALLOW_TEARING) != 0;
    if (wantsTearing) {
        if (!device->tearingSupported) {
            set_error(VD3D12_UNSUPPORTED_FEATURE, S_OK,
                "DXGI tearing/present-immediate is unavailable on this adapter");
            return 0;
        }
        desc.Flags |= DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;
    }
    if (presentMode == VD3D12_PRESENT_MAILBOX) {
        desc.Flags |= DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
    }
    IDXGISwapChain1* swapchain1 = nullptr;
    HRESULT hr = device->factory->CreateSwapChainForHwnd(queue->queue,
        static_cast<HWND>(hwndValue), &desc, nullptr, nullptr, &swapchain1);
    if (FAILED(hr) || swapchain1 == nullptr) {
        fail_hresult("CreateSwapChainForHwnd", hr, device->device);
        return 0;
    }
    device->factory->MakeWindowAssociation(static_cast<HWND>(hwndValue), DXGI_MWA_NO_ALT_ENTER);
    IDXGISwapChain3* swapchain3 = nullptr;
    hr = swapchain1->QueryInterface(IID_PPV_ARGS(&swapchain3));
    swapchain1->Release();
    if (FAILED(hr) || swapchain3 == nullptr) {
        fail_hresult("QueryInterface(IDXGISwapChain3)", hr, device->device);
        return 0;
    }
    DXGI_COLOR_SPACE_TYPE nativeColorSpace = DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
    switch (colorSpace) {
    case VD3D12_COLOR_SPACE_DISPLAY_P3:
        /* DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P3 is 27. Use the numeric value
         * so older Windows SDK headers still compile; unsupported runtime
         * color spaces are rejected by CheckColorSpaceSupport below. */
        nativeColorSpace = static_cast<DXGI_COLOR_SPACE_TYPE>(27);
        break;
    case VD3D12_COLOR_SPACE_HDR10_ST2084:
        nativeColorSpace = DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
        break;
    case VD3D12_COLOR_SPACE_LINEAR_SCRGB:
        nativeColorSpace = DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709;
        break;
    case VD3D12_COLOR_SPACE_SRGB:
    default:
        nativeColorSpace = DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
        break;
    }
    UINT colorSupport = 0;
    if (FAILED(swapchain3->CheckColorSpaceSupport(nativeColorSpace, &colorSupport))
        || (colorSupport & DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT) == 0) {
        swapchain3->Release();
        set_error(VD3D12_UNSUPPORTED_FEATURE, S_OK,
            "the requested swapchain color space is unsupported");
        return 0;
    }
    hr = swapchain3->SetColorSpace1(nativeColorSpace);
    if (FAILED(hr)) {
        swapchain3->Release();
        fail_hresult("IDXGISwapChain3::SetColorSpace1", hr, device->device);
        return 0;
    }
    Vd3d12Swapchain* swapchain = new (std::nothrow) Vd3d12Swapchain();
    if (swapchain == nullptr) {
        swapchain3->Release();
        set_error(VD3D12_OUT_OF_MEMORY, S_OK, "cannot allocate the swapchain wrapper");
        return 0;
    }
    memset(swapchain, 0, sizeof(*swapchain));
    swapchain->header.magic = kObjectMagic;
    swapchain->header.kind = kObjectSwapchain;
    swapchain->swapchain = swapchain3;
    swapchain->device = device;
    swapchain->hwnd = static_cast<HWND>(hwndValue);
    swapchain->width = width;
    swapchain->height = height;
    swapchain->format = format;
    swapchain->bufferCount = bufferCount;
    swapchain->presentMode = presentMode;
    swapchain->colorSpace = colorSpace;
    swapchain->flags = flags;
    if (presentMode == VD3D12_PRESENT_MAILBOX) {
        swapchain->frameLatencyWaitable = swapchain3->GetFrameLatencyWaitableObject();
    }
    for (uint32_t index = 0; index < bufferCount; index += 1) {
        ID3D12Resource* resource = nullptr;
        hr = swapchain3->GetBuffer(index, IID_PPV_ARGS(&resource));
        if (FAILED(hr) || resource == nullptr) {
            fail_hresult("IDXGISwapChain::GetBuffer", hr, device->device);
            for (uint32_t release = 0; release < index; release += 1) {
                if (swapchain->backbuffers[release] != nullptr) {
                    release_com(swapchain->backbuffers[release]->resource);
                    delete swapchain->backbuffers[release];
                }
            }
            swapchain3->Release();
            delete swapchain;
            return 0;
        }
        swapchain->backbuffers[index] = wrap_texture_resource(resource, false,
            VD3D12_TEXTURE_COLOR_ATTACHMENT | VD3D12_TEXTURE_COPY_SOURCE, 0);
        if (swapchain->backbuffers[index] == nullptr) {
            resource->Release();
            for (uint32_t release = 0; release < index; release += 1) {
                if (swapchain->backbuffers[release] != nullptr) {
                    release_com(swapchain->backbuffers[release]->resource);
                    delete swapchain->backbuffers[release];
                }
            }
            swapchain3->Release();
            delete swapchain;
            set_error(VD3D12_OUT_OF_MEMORY, S_OK, "cannot allocate a swapchain backbuffer wrapper");
            return 0;
        }
    }
    swapchain->currentIndex = swapchain3->GetCurrentBackBufferIndex();
    return reinterpret_cast<Vd3d12Handle>(swapchain);
}

VD3D12_API Vd3d12Result vd3d12_swapchain_acquire(Vd3d12Handle swapchainHandle,
    uint32_t timeoutMillis, uint32_t* outIndex) {
    clear_error();
    Vd3d12Swapchain* swapchain = swapchain_from(swapchainHandle);
    if (swapchain == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    if (outIndex == nullptr) {
        return fail_message(VD3D12_INVALID_ARGUMENT, "swapchain image index output is null");
    }
    if (swapchain->frameLatencyWaitable != nullptr) {
        const DWORD timeout = timeoutMillis == UINT32_MAX ? INFINITE : timeoutMillis;
        const DWORD waited = WaitForSingleObjectEx(swapchain->frameLatencyWaitable, timeout, FALSE);
        if (waited == WAIT_TIMEOUT) {
            return fail_message(VD3D12_TIMEOUT, "swapchain frame-latency wait timed out");
        }
        if (waited != WAIT_OBJECT_0) {
            return fail_message(VD3D12_INTERNAL, "swapchain frame-latency wait failed");
        }
    }
    const UINT index = swapchain->swapchain->GetCurrentBackBufferIndex();
    if (index >= swapchain->bufferCount) {
        return fail_message(VD3D12_SURFACE_LOST, "swapchain returned an invalid backbuffer index");
    }
    swapchain->currentIndex = index;
    *outIndex = index;
    return VD3D12_OK;
}

VD3D12_API Vd3d12Result vd3d12_swapchain_present(Vd3d12Handle swapchainHandle,
    int32_t* outPresented) {
    clear_error();
    Vd3d12Swapchain* swapchain = swapchain_from(swapchainHandle);
    if (swapchain == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    if (outPresented != nullptr) {
        *outPresented = 0;
    }
    const UINT syncInterval = (swapchain->presentMode == VD3D12_PRESENT_FIFO
        || swapchain->presentMode == VD3D12_PRESENT_FIFO_RELAXED) ? 1u : 0u;
    UINT presentFlags = 0;
    if ((swapchain->flags & VD3D12_SWAPCHAIN_ALLOW_TEARING) != 0
        || swapchain->presentMode == VD3D12_PRESENT_IMMEDIATE) {
        if (swapchain->device->tearingSupported) {
            presentFlags |= DXGI_PRESENT_ALLOW_TEARING;
        }
    }
    const HRESULT hr = swapchain->swapchain->Present(syncInterval, presentFlags);
    if (hr == DXGI_STATUS_OCCLUDED) {
        if (outPresented != nullptr) {
            *outPresented = 0;
        }
        return VD3D12_OK;
    }
    if (hr == DXGI_STATUS_MODE_CHANGED) {
        return fail_message(VD3D12_SURFACE_OUT_OF_DATE,
            "swapchain is out of date; resize or reconfigure it");
    }
    if (FAILED(hr)) {
        return fail_hresult("IDXGISwapChain::Present", hr, swapchain->device->device);
    }
    if (outPresented != nullptr) {
        *outPresented = 1;
    }
    return VD3D12_OK;
}

VD3D12_API Vd3d12Result vd3d12_swapchain_resize(Vd3d12Handle swapchainHandle,
    uint32_t width, uint32_t height) {
    clear_error();
    Vd3d12Swapchain* swapchain = swapchain_from(swapchainHandle);
    if (swapchain == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    if (width == 0 || height == 0 || width > 16384 || height > 16384) {
        return fail_message(VD3D12_INVALID_ARGUMENT, "swapchain extent is outside 1..16384");
    }
    for (uint32_t index = 0; index < swapchain->bufferCount; index += 1) {
        Vd3d12Texture* texture = swapchain->backbuffers[index];
        if (texture != nullptr) {
            release_com(texture->resource);
            delete texture;
            swapchain->backbuffers[index] = nullptr;
        }
    }
    UINT nativeFlags = 0;
    if ((swapchain->flags & VD3D12_SWAPCHAIN_ALLOW_TEARING) != 0
        || swapchain->presentMode == VD3D12_PRESENT_IMMEDIATE) {
        if (swapchain->device->tearingSupported) {
            nativeFlags |= DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;
        }
    }
    if (swapchain->presentMode == VD3D12_PRESENT_MAILBOX) {
        nativeFlags |= DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
    }
    const HRESULT hr = swapchain->swapchain->ResizeBuffers(swapchain->bufferCount, width, height,
        static_cast<DXGI_FORMAT>(swapchain->format), nativeFlags);
    if (FAILED(hr)) {
        return fail_hresult("IDXGISwapChain::ResizeBuffers", hr, swapchain->device->device);
    }
    swapchain->width = width;
    swapchain->height = height;
    for (uint32_t index = 0; index < swapchain->bufferCount; index += 1) {
        ID3D12Resource* resource = nullptr;
        const HRESULT bufferResult = swapchain->swapchain->GetBuffer(index, IID_PPV_ARGS(&resource));
        if (FAILED(bufferResult) || resource == nullptr) {
            return fail_hresult("IDXGISwapChain::GetBuffer", bufferResult, swapchain->device->device);
        }
        swapchain->backbuffers[index] = wrap_texture_resource(resource, false,
            VD3D12_TEXTURE_COLOR_ATTACHMENT | VD3D12_TEXTURE_COPY_SOURCE, 0);
        if (swapchain->backbuffers[index] == nullptr) {
            resource->Release();
            return fail_message(VD3D12_OUT_OF_MEMORY, "cannot allocate a swapchain backbuffer wrapper");
        }
    }
    swapchain->currentIndex = swapchain->swapchain->GetCurrentBackBufferIndex();
    return VD3D12_OK;
}

VD3D12_API Vd3d12Handle vd3d12_swapchain_backbuffer(Vd3d12Handle swapchainHandle,
    uint32_t index) {
    clear_error();
    Vd3d12Swapchain* swapchain = swapchain_from(swapchainHandle);
    if (swapchain == nullptr) {
        return 0;
    }
    if (index >= swapchain->bufferCount || swapchain->backbuffers[index] == nullptr) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK, "swapchain backbuffer index is out of range");
        return 0;
    }
    return reinterpret_cast<Vd3d12Handle>(swapchain->backbuffers[index]);
}

VD3D12_API uint32_t vd3d12_swapchain_buffer_count(Vd3d12Handle swapchainHandle) {
    clear_error();
    Vd3d12Swapchain* swapchain = swapchain_from(swapchainHandle);
    return swapchain != nullptr ? swapchain->bufferCount : 0;
}

VD3D12_API Vd3d12Result vd3d12_swapchain_info(Vd3d12Handle swapchainHandle,
    Vd3d12SwapchainInfo* outInfo) {
    clear_error();
    Vd3d12Swapchain* swapchain = swapchain_from(swapchainHandle);
    if (swapchain == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    if (outInfo == nullptr) {
        return fail_message(VD3D12_INVALID_ARGUMENT, "swapchain info output is null");
    }
    outInfo->width = swapchain->width;
    outInfo->height = swapchain->height;
    outInfo->format = swapchain->format;
    outInfo->bufferCount = swapchain->bufferCount;
    outInfo->presentMode = swapchain->presentMode;
    outInfo->colorSpace = swapchain->colorSpace;
    outInfo->flags = swapchain->flags;
    outInfo->currentIndex = static_cast<int32_t>(swapchain->currentIndex);
    return VD3D12_OK;
}

VD3D12_API void vd3d12_swapchain_destroy(Vd3d12Handle swapchainHandle) {
    clear_error();
    Vd3d12Swapchain* swapchain = swapchain_from(swapchainHandle);
    if (swapchain == nullptr) {
        return;
    }
    for (uint32_t index = 0; index < swapchain->bufferCount; index += 1) {
        Vd3d12Texture* texture = swapchain->backbuffers[index];
        if (texture != nullptr) {
            release_com(texture->resource);
            delete texture;
        }
    }
    release_com(swapchain->swapchain);
    delete swapchain;
}

VD3D12_API void vd3d12_offscreen_destroy(Vd3d12Handle offscreenHandle);

VD3D12_API Vd3d12Handle vd3d12_create_offscreen(Vd3d12Handle deviceHandle, uint32_t width,
    uint32_t height, uint32_t format, uint32_t sampleCount, uint32_t flags) {
    clear_error();
    Vd3d12Device* device = device_from(deviceHandle);
    if (device == nullptr) {
        return 0;
    }
    if (width == 0 || height == 0 || width > 16384 || height > 16384) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK, "offscreen extent is outside 1..16384");
        return 0;
    }
    if (!is_supported_sample_count(sampleCount)) {
        set_error(VD3D12_UNSUPPORTED_FEATURE, S_OK, "offscreen sample count must be 1, 2, 4 or 8");
        return 0;
    }
    uint32_t colorUsage = VD3D12_TEXTURE_COLOR_ATTACHMENT | VD3D12_TEXTURE_COPY_SOURCE;
    if ((flags & VD3D12_OFFSCREEN_STORAGE) != 0) {
        colorUsage |= VD3D12_TEXTURE_STORAGE;
    }
    if ((flags & VD3D12_OFFSCREEN_COPY_SOURCE) == 0) {
        colorUsage &= ~VD3D12_TEXTURE_COPY_SOURCE;
    }
    Vd3d12Texture* color = create_committed_texture(device, VD3D12_DIMENSION_2D, width, height,
        1, 1, format, sampleCount, 0, colorUsage, VD3D12_STATE_COMMON, 0);
    if (color == nullptr) {
        return 0;
    }
    color->owned = false;
    Vd3d12Offscreen* offscreen = new (std::nothrow) Vd3d12Offscreen();
    if (offscreen == nullptr) {
        release_com(color->resource);
        delete color;
        set_error(VD3D12_OUT_OF_MEMORY, S_OK, "cannot allocate the offscreen wrapper");
        return 0;
    }
    memset(offscreen, 0, sizeof(*offscreen));
    offscreen->header.magic = kObjectMagic;
    offscreen->header.kind = kObjectOffscreen;
    offscreen->device = device;
    offscreen->color = color;
    offscreen->info.width = width;
    offscreen->info.height = height;
    offscreen->info.format = format;
    offscreen->info.sampleCount = sampleCount;
    offscreen->info.flags = flags;
    DXGI_FORMAT depthFormat = DXGI_FORMAT_D32_FLOAT;
    if ((flags & VD3D12_OFFSCREEN_DEPTH) != 0) {
        offscreen->depth = create_committed_texture(device, VD3D12_DIMENSION_2D, width, height,
            1, 1, static_cast<uint32_t>(depthFormat), sampleCount, 0,
            VD3D12_TEXTURE_DEPTH_STENCIL_ATTACHMENT | VD3D12_TEXTURE_COPY_SOURCE,
            VD3D12_STATE_COMMON, 0);
        if (offscreen->depth == nullptr) {
            release_com(offscreen->color->resource);
            delete offscreen->color;
            delete offscreen;
            return 0;
        }
        offscreen->depth->owned = false;
        offscreen->hasDepth = true;
    }
    {
        D3D12_DESCRIPTOR_HEAP_DESC rtvDesc = {};
        rtvDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        rtvDesc.NumDescriptors = 1;
        rtvDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
        rtvDesc.NodeMask = 0;
        ID3D12DescriptorHeap* nativeHeap = nullptr;
        HRESULT hr = device->device->CreateDescriptorHeap(&rtvDesc, IID_PPV_ARGS(&nativeHeap));
        if (FAILED(hr) || nativeHeap == nullptr) {
            fail_hresult("CreateDescriptorHeap(RTV)", hr, device->device);
            vd3d12_offscreen_destroy(reinterpret_cast<Vd3d12Handle>(offscreen));
            return 0;
        }
        offscreen->rtvHeap = new (std::nothrow) Vd3d12DescriptorHeap();
        if (offscreen->rtvHeap == nullptr) {
            nativeHeap->Release();
            vd3d12_offscreen_destroy(reinterpret_cast<Vd3d12Handle>(offscreen));
            set_error(VD3D12_OUT_OF_MEMORY, S_OK, "cannot allocate the RTV heap wrapper");
            return 0;
        }
        memset(offscreen->rtvHeap, 0, sizeof(*offscreen->rtvHeap));
        offscreen->rtvHeap->header.magic = kObjectMagic;
        offscreen->rtvHeap->header.kind = kObjectDescriptorHeap;
        offscreen->rtvHeap->heap = nativeHeap;
        offscreen->rtvHeap->device = device;
        offscreen->rtvHeap->type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        offscreen->rtvHeap->count = 1;
        offscreen->rtvHeap->increment = device->caps.descriptorSizes[2];
        offscreen->rtvHeap->cpuStart = nativeHeap->GetCPUDescriptorHandleForHeapStart();
        offscreen->rtv = offscreen->rtvHeap->cpuStart;
        D3D12_RENDER_TARGET_VIEW_DESC rtv = {};
        rtv.Format = static_cast<DXGI_FORMAT>(format);
        if (sampleCount > 1) {
            rtv.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DMS;
            rtv.Texture2DMS.UnusedField_NothingToDefine = 0;
        } else {
            rtv.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
            rtv.Texture2D.MipSlice = 0;
            rtv.Texture2D.PlaneSlice = 0;
        }
        device->device->CreateRenderTargetView(offscreen->color->resource, &rtv, offscreen->rtv);
    }
    if (offscreen->hasDepth) {
        D3D12_DESCRIPTOR_HEAP_DESC dsvDesc = {};
        dsvDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
        dsvDesc.NumDescriptors = 1;
        dsvDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
        dsvDesc.NodeMask = 0;
        ID3D12DescriptorHeap* nativeHeap = nullptr;
        const HRESULT hr = device->device->CreateDescriptorHeap(&dsvDesc, IID_PPV_ARGS(&nativeHeap));
        if (FAILED(hr) || nativeHeap == nullptr) {
            fail_hresult("CreateDescriptorHeap(DSV)", hr, device->device);
            vd3d12_offscreen_destroy(reinterpret_cast<Vd3d12Handle>(offscreen));
            return 0;
        }
        offscreen->dsvHeap = new (std::nothrow) Vd3d12DescriptorHeap();
        if (offscreen->dsvHeap == nullptr) {
            nativeHeap->Release();
            vd3d12_offscreen_destroy(reinterpret_cast<Vd3d12Handle>(offscreen));
            set_error(VD3D12_OUT_OF_MEMORY, S_OK, "cannot allocate the DSV heap wrapper");
            return 0;
        }
        memset(offscreen->dsvHeap, 0, sizeof(*offscreen->dsvHeap));
        offscreen->dsvHeap->header.magic = kObjectMagic;
        offscreen->dsvHeap->header.kind = kObjectDescriptorHeap;
        offscreen->dsvHeap->heap = nativeHeap;
        offscreen->dsvHeap->device = device;
        offscreen->dsvHeap->type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
        offscreen->dsvHeap->count = 1;
        offscreen->dsvHeap->increment = device->caps.descriptorSizes[3];
        offscreen->dsvHeap->cpuStart = nativeHeap->GetCPUDescriptorHandleForHeapStart();
        offscreen->dsv = offscreen->dsvHeap->cpuStart;
        D3D12_DEPTH_STENCIL_VIEW_DESC dsv = {};
        dsv.Format = depthFormat;
        if (sampleCount > 1) {
            dsv.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2DMS;
            dsv.Texture2DMS.UnusedField_NothingToDefine = 0;
        } else {
            dsv.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
            dsv.Texture2D.MipSlice = 0;
        }
        device->device->CreateDepthStencilView(offscreen->depth->resource, &dsv, offscreen->dsv);
    }
    return reinterpret_cast<Vd3d12Handle>(offscreen);
}

VD3D12_API Vd3d12Handle vd3d12_offscreen_color(Vd3d12Handle offscreenHandle) {
    clear_error();
    Vd3d12Offscreen* offscreen = offscreen_from(offscreenHandle);
    if (offscreen == nullptr || offscreen->color == nullptr) {
        return 0;
    }
    return reinterpret_cast<Vd3d12Handle>(offscreen->color);
}

VD3D12_API Vd3d12Handle vd3d12_offscreen_depth(Vd3d12Handle offscreenHandle) {
    clear_error();
    Vd3d12Offscreen* offscreen = offscreen_from(offscreenHandle);
    if (offscreen == nullptr || offscreen->depth == nullptr) {
        return 0;
    }
    return reinterpret_cast<Vd3d12Handle>(offscreen->depth);
}

VD3D12_API uint64_t vd3d12_offscreen_rtv(Vd3d12Handle offscreenHandle) {
    clear_error();
    Vd3d12Offscreen* offscreen = offscreen_from(offscreenHandle);
    if (offscreen == nullptr) {
        return 0;
    }
    return static_cast<uint64_t>(offscreen->rtv.ptr);
}

VD3D12_API uint64_t vd3d12_offscreen_dsv(Vd3d12Handle offscreenHandle) {
    clear_error();
    Vd3d12Offscreen* offscreen = offscreen_from(offscreenHandle);
    if (offscreen == nullptr || !offscreen->hasDepth) {
        return 0;
    }
    return static_cast<uint64_t>(offscreen->dsv.ptr);
}

VD3D12_API Vd3d12Result vd3d12_offscreen_info(Vd3d12Handle offscreenHandle,
    Vd3d12OffscreenInfo* outInfo) {
    clear_error();
    Vd3d12Offscreen* offscreen = offscreen_from(offscreenHandle);
    if (offscreen == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    if (outInfo == nullptr) {
        return fail_message(VD3D12_INVALID_ARGUMENT, "offscreen info output is null");
    }
    *outInfo = offscreen->info;
    return VD3D12_OK;
}

VD3D12_API void vd3d12_offscreen_destroy(Vd3d12Handle offscreenHandle) {
    clear_error();
    Vd3d12Offscreen* offscreen = offscreen_from(offscreenHandle);
    if (offscreen == nullptr) {
        return;
    }
    if (offscreen->color != nullptr) {
        release_com(offscreen->color->resource);
        delete offscreen->color;
    }
    if (offscreen->depth != nullptr) {
        release_com(offscreen->depth->resource);
        delete offscreen->depth;
    }
    if (offscreen->rtvHeap != nullptr) {
        release_com(offscreen->rtvHeap->heap);
        delete offscreen->rtvHeap;
    }
    if (offscreen->dsvHeap != nullptr) {
        release_com(offscreen->dsvHeap->heap);
        delete offscreen->dsvHeap;
    }
    delete offscreen;
}

VD3D12_API Vd3d12Handle vd3d12_create_heap(Vd3d12Handle deviceHandle, uint64_t size,
    uint64_t alignment, uint32_t heapType, uint32_t flags) {
    clear_error();
    Vd3d12Device* device = device_from(deviceHandle);
    if (device == nullptr) {
        return 0;
    }
    if (size == 0 || (size % 65536) != 0) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK, "heap size must be a nonzero multiple of 64 KiB");
        return 0;
    }
    if (heapType == VD3D12_HEAP_CUSTOM) {
        set_error(VD3D12_UNSUPPORTED_FEATURE, S_OK,
            "custom heap properties are not exposed by the portable D3D12 provider");
        return 0;
    }
    if (!valid_heap_type(heapType)) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK, "unknown heap type");
        return 0;
    }
    if (alignment != 0) {
        if (alignment < 65536 || (alignment & (alignment - 1)) != 0) {
            set_error(VD3D12_INVALID_ARGUMENT, S_OK,
                "heap alignment must be zero or a power of two at least 64 KiB");
            return 0;
        }
    }
    D3D12_HEAP_DESC desc = {};
    desc.SizeInBytes = size;
    desc.Alignment = alignment;
    desc.Properties.Type = to_heap_type(heapType);
    desc.Properties.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
    desc.Properties.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
    desc.Properties.CreationNodeMask = 0;
    desc.Properties.VisibleNodeMask = 0;
    desc.Flags = static_cast<D3D12_HEAP_FLAGS>(flags);
    ID3D12Heap* nativeHeap = nullptr;
    const HRESULT hr = device->device->CreateHeap(&desc, IID_PPV_ARGS(&nativeHeap));
    if (FAILED(hr) || nativeHeap == nullptr) {
        fail_hresult("ID3D12Device::CreateHeap", hr, device->device);
        return 0;
    }
    Vd3d12Heap* heap = new (std::nothrow) Vd3d12Heap();
    if (heap == nullptr) {
        nativeHeap->Release();
        set_error(VD3D12_OUT_OF_MEMORY, S_OK, "cannot allocate the heap wrapper");
        return 0;
    }
    memset(heap, 0, sizeof(*heap));
    heap->header.magic = kObjectMagic;
    heap->header.kind = kObjectHeap;
    heap->heap = nativeHeap;
    heap->size = size;
    heap->type = heapType;
    heap->flags = flags;
    return reinterpret_cast<Vd3d12Handle>(heap);
}

VD3D12_API void vd3d12_heap_destroy(Vd3d12Handle heapHandle) {
    clear_error();
    Vd3d12Heap* heap = heap_from(heapHandle);
    if (heap == nullptr) {
        return;
    }
    release_com(heap->heap);
    delete heap;
}

static Vd3d12Buffer* create_buffer_internal(Vd3d12Device* device, Vd3d12Heap* heap,
    uint64_t offset, uint64_t size, uint32_t heapType, uint32_t usage, uint32_t initialState,
    bool placed) {
    if (device == nullptr || device->device == nullptr) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK, "null device");
        return nullptr;
    }
    if (size == 0 || size > (static_cast<uint64_t>(1) << 40)) {
        set_error(VD3D12_LIMIT_EXCEEDED, S_OK, "buffer size is outside 1..1 TiB");
        return nullptr;
    }
    if (!valid_heap_type(heapType)) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK, "unknown buffer heap type");
        return nullptr;
    }
    if ((usage & (VD3D12_BUFFER_VERTEX | VD3D12_BUFFER_INDEX | VD3D12_BUFFER_UNIFORM
        | VD3D12_BUFFER_STORAGE | VD3D12_BUFFER_INDIRECT | VD3D12_BUFFER_COPY_SOURCE
        | VD3D12_BUFFER_COPY_DESTINATION | VD3D12_BUFFER_MAP_READ
        | VD3D12_BUFFER_MAP_WRITE)) == 0) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK, "buffer has no declared usage");
        return nullptr;
    }
    const D3D12_RESOURCE_DESC desc = make_buffer_desc(size, usage);
    const D3D12_RESOURCE_STATES initial = initial_state_for_heap(heapType, initialState);
    ID3D12Resource* resource = nullptr;
    if (placed) {
        if (heap == nullptr || heap->heap == nullptr) {
            set_error(VD3D12_INVALID_ARGUMENT, S_OK, "placed buffer requires a valid heap");
            return nullptr;
        }
        D3D12_RESOURCE_ALLOCATION_INFO allocation = device->device->GetResourceAllocationInfo(
            0, 1, &desc);
        if (allocation.SizeInBytes == UINT64_MAX || allocation.Alignment == 0) {
            set_error(VD3D12_INVALID_ARGUMENT, S_OK, "D3D12 rejected the buffer description");
            return nullptr;
        }
        if ((offset % allocation.Alignment) != 0) {
            set_error(VD3D12_INVALID_ARGUMENT, S_OK, "placed buffer offset is misaligned");
            return nullptr;
        }
        uint64_t end = 0;
        if (!checked_add_u64(offset, allocation.SizeInBytes, &end) || end > heap->size) {
            set_error(VD3D12_LIMIT_EXCEEDED, S_OK, "placed buffer exceeds its heap");
            return nullptr;
        }
        const HRESULT hr = device->device->CreatePlacedResource(heap->heap, offset, &desc,
            initial, nullptr, IID_PPV_ARGS(&resource));
        if (FAILED(hr) || resource == nullptr) {
            fail_hresult("CreatePlacedResource(buffer)", hr, device->device);
            return nullptr;
        }
    } else {
        D3D12_HEAP_PROPERTIES properties = {};
        properties.Type = to_heap_type(heapType);
        properties.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
        properties.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
        properties.CreationNodeMask = 0;
        properties.VisibleNodeMask = 0;
        const HRESULT hr = device->device->CreateCommittedResource(&properties,
            D3D12_HEAP_FLAG_NONE, &desc, initial, nullptr, IID_PPV_ARGS(&resource));
        if (FAILED(hr) || resource == nullptr) {
            fail_hresult("CreateCommittedResource(buffer)", hr, device->device);
            return nullptr;
        }
    }
    Vd3d12Buffer* buffer = new (std::nothrow) Vd3d12Buffer();
    if (buffer == nullptr) {
        resource->Release();
        set_error(VD3D12_OUT_OF_MEMORY, S_OK, "cannot allocate the buffer wrapper");
        return nullptr;
    }
    memset(buffer, 0, sizeof(*buffer));
    buffer->header.magic = kObjectMagic;
    buffer->header.kind = kObjectBuffer;
    buffer->resource = resource;
    buffer->size = size;
    buffer->gpuAddress = static_cast<uint64_t>(resource->GetGPUVirtualAddress());
    buffer->heapType = heapType;
    buffer->usage = usage;
    buffer->initialState = static_cast<uint32_t>(initial);
    return buffer;
}

VD3D12_API Vd3d12Handle vd3d12_create_buffer(Vd3d12Handle deviceHandle, uint64_t size,
    uint32_t heapType, uint32_t usage, uint32_t initialState) {
    clear_error();
    Vd3d12Device* device = device_from(deviceHandle);
    if (device == nullptr) {
        return 0;
    }
    Vd3d12Buffer* buffer = create_buffer_internal(device, nullptr, 0, size, heapType, usage,
        initialState, false);
    return reinterpret_cast<Vd3d12Handle>(buffer);
}

VD3D12_API Vd3d12Handle vd3d12_create_placed_buffer(Vd3d12Handle deviceHandle,
    Vd3d12Handle heapHandle, uint64_t offset, uint64_t size, uint32_t usage,
    uint32_t initialState) {
    clear_error();
    Vd3d12Device* device = device_from(deviceHandle);
    if (device == nullptr) {
        return 0;
    }
    Vd3d12Heap* heap = heap_from(heapHandle);
    if (heap == nullptr) {
        return 0;
    }
    Vd3d12Buffer* buffer = create_buffer_internal(device, heap, offset, size, heap->type, usage,
        initialState, true);
    return reinterpret_cast<Vd3d12Handle>(buffer);
}

VD3D12_API Vd3d12Result vd3d12_buffer_info(Vd3d12Handle bufferHandle,
    Vd3d12BufferInfo* outInfo) {
    clear_error();
    Vd3d12Buffer* buffer = buffer_from(bufferHandle);
    if (buffer == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    if (outInfo == nullptr) {
        return fail_message(VD3D12_INVALID_ARGUMENT, "buffer info output is null");
    }
    outInfo->size = buffer->size;
    outInfo->gpuAddress = buffer->gpuAddress;
    outInfo->heapType = buffer->heapType;
    outInfo->usage = buffer->usage;
    outInfo->initialState = buffer->initialState;
    outInfo->reserved = 0;
    return VD3D12_OK;
}

VD3D12_API Vd3d12Result vd3d12_buffer_map(Vd3d12Handle bufferHandle, uint64_t offset,
    uint64_t size, void** outPointer) {
    clear_error();
    Vd3d12Buffer* buffer = buffer_from(bufferHandle);
    if (buffer == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    if (outPointer == nullptr) {
        return fail_message(VD3D12_INVALID_ARGUMENT, "buffer map output is null");
    }
    if (buffer->heapType != VD3D12_HEAP_UPLOAD && buffer->heapType != VD3D12_HEAP_READBACK
        && buffer->heapType != VD3D12_HEAP_CUSTOM) {
        return fail_message(VD3D12_INVALID_STATE,
            "default-heap buffers are not host-visible; use an upload or readback buffer");
    }
    if (buffer->heapType == VD3D12_HEAP_UPLOAD
        && (buffer->usage & VD3D12_BUFFER_MAP_WRITE) == 0) {
        return fail_message(VD3D12_INVALID_STATE,
            "upload buffer was not created with MapWrite usage");
    }
    if (buffer->heapType == VD3D12_HEAP_READBACK
        && (buffer->usage & VD3D12_BUFFER_MAP_READ) == 0) {
        return fail_message(VD3D12_INVALID_STATE,
            "readback buffer was not created with MapRead usage");
    }
    uint64_t end = 0;
    if (!checked_add_u64(offset, size, &end) || end > buffer->size) {
        return fail_message(VD3D12_LIMIT_EXCEEDED, "buffer map range exceeds the buffer");
    }
    D3D12_RANGE range = {};
    range.Begin = static_cast<SIZE_T>(offset);
    range.End = static_cast<SIZE_T>(end);
    void* pointer = nullptr;
    const HRESULT hr = buffer->resource->Map(0, &range, &pointer);
    if (FAILED(hr) || pointer == nullptr) {
        return fail_hresult("ID3D12Resource::Map", hr, nullptr);
    }
    *outPointer = static_cast<void*>(static_cast<uint8_t*>(pointer) + offset);
    return VD3D12_OK;
}

VD3D12_API Vd3d12Result vd3d12_buffer_unmap(Vd3d12Handle bufferHandle, uint64_t offset,
    uint64_t size) {
    clear_error();
    Vd3d12Buffer* buffer = buffer_from(bufferHandle);
    if (buffer == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    uint64_t end = 0;
    if (!checked_add_u64(offset, size, &end) || end > buffer->size) {
        return fail_message(VD3D12_LIMIT_EXCEEDED, "buffer unmap range exceeds the buffer");
    }
    D3D12_RANGE range = {};
    if (buffer->heapType == VD3D12_HEAP_READBACK) {
        range.Begin = 0;
        range.End = 0;
    } else {
        range.Begin = static_cast<SIZE_T>(offset);
        range.End = static_cast<SIZE_T>(end);
    }
    buffer->resource->Unmap(0, &range);
    return VD3D12_OK;
}

VD3D12_API Vd3d12Result vd3d12_buffer_write(Vd3d12Handle bufferHandle, uint64_t offset,
    const void* data, uint64_t size) {
    clear_error();
    Vd3d12Buffer* buffer = buffer_from(bufferHandle);
    if (buffer == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    if (data == nullptr || size == 0) {
        return fail_message(VD3D12_INVALID_ARGUMENT, "buffer write has no source bytes");
    }
    if (buffer->heapType != VD3D12_HEAP_UPLOAD && buffer->heapType != VD3D12_HEAP_CUSTOM) {
        return fail_message(VD3D12_INVALID_STATE,
            "buffer write requires an upload or custom host-visible buffer");
    }
    if ((buffer->usage & VD3D12_BUFFER_MAP_WRITE) == 0) {
        return fail_message(VD3D12_INVALID_STATE,
            "buffer write requires the MapWrite usage flag");
    }
    void* pointer = nullptr;
    const Vd3d12Result mapped = vd3d12_buffer_map(bufferHandle, offset, size, &pointer);
    if (mapped != VD3D12_OK) {
        return mapped;
    }
    memcpy(pointer, data, static_cast<size_t>(size));
    return vd3d12_buffer_unmap(bufferHandle, offset, size);
}

VD3D12_API Vd3d12Result vd3d12_buffer_read(Vd3d12Handle bufferHandle, uint64_t offset,
    void* data, uint64_t size) {
    clear_error();
    Vd3d12Buffer* buffer = buffer_from(bufferHandle);
    if (buffer == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    if (data == nullptr || size == 0) {
        return fail_message(VD3D12_INVALID_ARGUMENT, "buffer read has no destination bytes");
    }
    if (buffer->heapType != VD3D12_HEAP_READBACK && buffer->heapType != VD3D12_HEAP_CUSTOM) {
        return fail_message(VD3D12_INVALID_STATE,
            "buffer read requires a readback or custom host-visible buffer");
    }
    if ((buffer->usage & VD3D12_BUFFER_MAP_READ) == 0) {
        return fail_message(VD3D12_INVALID_STATE,
            "buffer read requires the MapRead usage flag");
    }
    void* pointer = nullptr;
    const Vd3d12Result mapped = vd3d12_buffer_map(bufferHandle, offset, size, &pointer);
    if (mapped != VD3D12_OK) {
        return mapped;
    }
    memcpy(data, pointer, static_cast<size_t>(size));
    return vd3d12_buffer_unmap(bufferHandle, offset, size);
}

VD3D12_API void vd3d12_buffer_destroy(Vd3d12Handle bufferHandle) {
    clear_error();
    Vd3d12Buffer* buffer = buffer_from(bufferHandle);
    if (buffer == nullptr) {
        return;
    }
    release_com(buffer->resource);
    delete buffer;
}

static bool validate_texture_arguments(uint32_t dimension, uint32_t width, uint32_t height,
    uint32_t depthOrArraySize, uint32_t mipLevels, uint32_t format, uint32_t sampleCount,
    uint32_t usage, uint32_t flags) {
    if (!valid_dimension(dimension)) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK, "invalid texture dimension");
        return false;
    }
    if (width == 0 || height == 0 || depthOrArraySize == 0) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK, "texture extent must be nonzero");
        return false;
    }
    if (width > 16384 || height > 16384) {
        set_error(VD3D12_LIMIT_EXCEEDED, S_OK, "texture width/height exceeds 16384");
        return false;
    }
    if (dimension == VD3D12_DIMENSION_1D && height != 1) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK, "1D texture height must be 1");
        return false;
    }
    if (dimension == VD3D12_DIMENSION_3D && depthOrArraySize > 2048) {
        set_error(VD3D12_LIMIT_EXCEEDED, S_OK, "3D texture depth exceeds 2048");
        return false;
    }
    if (dimension != VD3D12_DIMENSION_3D && depthOrArraySize > 2048) {
        set_error(VD3D12_LIMIT_EXCEEDED, S_OK, "texture array size exceeds 2048");
        return false;
    }
    if (mipLevels == 0 || mipLevels > 15) {
        set_error(VD3D12_LIMIT_EXCEEDED, S_OK, "texture mip level count is outside 1..15");
        return false;
    }
    if (!is_supported_sample_count(sampleCount)) {
        set_error(VD3D12_UNSUPPORTED_FEATURE, S_OK, "texture sample count must be 1, 2, 4 or 8");
        return false;
    }
    if (sampleCount > 1 && mipLevels != 1) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK, "multisampled textures must have one mip level");
        return false;
    }
    if (format == 0) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK, "texture format is DXGI_FORMAT_UNKNOWN");
        return false;
    }
    if ((usage & (VD3D12_TEXTURE_SAMPLED | VD3D12_TEXTURE_STORAGE
        | VD3D12_TEXTURE_COLOR_ATTACHMENT | VD3D12_TEXTURE_DEPTH_STENCIL_ATTACHMENT
        | VD3D12_TEXTURE_COPY_SOURCE | VD3D12_TEXTURE_COPY_DESTINATION)) == 0) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK, "texture has no declared usage");
        return false;
    }
    if ((usage & VD3D12_TEXTURE_COLOR_ATTACHMENT) != 0
        && (usage & VD3D12_TEXTURE_DEPTH_STENCIL_ATTACHMENT) != 0) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK,
            "a texture cannot be both a color and a depth/stencil attachment");
        return false;
    }
    if ((usage & VD3D12_TEXTURE_DEPTH_STENCIL_ATTACHMENT) != 0
        && !is_depth_format(static_cast<DXGI_FORMAT>(format))) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK,
            "depth/stencil texture usage requires a depth/stencil format");
        return false;
    }
    if ((flags & (VD3D12_TEXTURE_CUBE | VD3D12_TEXTURE_CUBE_ARRAY)) != 0) {
        if (dimension != VD3D12_DIMENSION_2D || sampleCount != 1
            || (depthOrArraySize % 6) != 0) {
            set_error(VD3D12_INVALID_ARGUMENT, S_OK,
                "cube textures must be 2D, single-sampled and a multiple of six array slices");
            return false;
        }
    }
    return true;
}

VD3D12_API Vd3d12Handle vd3d12_create_texture(Vd3d12Handle deviceHandle, uint32_t dimension,
    uint32_t width, uint32_t height, uint32_t depthOrArraySize, uint32_t mipLevels,
    uint32_t format, uint32_t sampleCount, uint32_t sampleQuality, uint32_t usage,
    uint32_t initialState, uint32_t flags) {
    clear_error();
    Vd3d12Device* device = device_from(deviceHandle);
    if (device == nullptr) {
        return 0;
    }
    if (!validate_texture_arguments(dimension, width, height, depthOrArraySize, mipLevels,
        format, sampleCount, usage, flags)) {
        return 0;
    }
    Vd3d12Texture* texture = create_committed_texture(device, dimension, width, height,
        depthOrArraySize, mipLevels, format, sampleCount, sampleQuality, usage, initialState,
        flags);
    return reinterpret_cast<Vd3d12Handle>(texture);
}

VD3D12_API Vd3d12Handle vd3d12_create_placed_texture(Vd3d12Handle deviceHandle,
    Vd3d12Handle heapHandle, uint64_t offset, uint32_t dimension, uint32_t width,
    uint32_t height, uint32_t depthOrArraySize, uint32_t mipLevels, uint32_t format,
    uint32_t sampleCount, uint32_t sampleQuality, uint32_t usage, uint32_t initialState,
    uint32_t flags) {
    clear_error();
    Vd3d12Device* device = device_from(deviceHandle);
    if (device == nullptr) {
        return 0;
    }
    Vd3d12Heap* heap = heap_from(heapHandle);
    if (heap == nullptr) {
        return 0;
    }
    if (!validate_texture_arguments(dimension, width, height, depthOrArraySize, mipLevels,
        format, sampleCount, usage, flags)) {
        return 0;
    }
    const D3D12_RESOURCE_DESC desc = make_texture_desc(dimension, width, height,
        depthOrArraySize, mipLevels, format, sampleCount, sampleQuality, usage);
    D3D12_RESOURCE_ALLOCATION_INFO allocation = device->device->GetResourceAllocationInfo(
        0, 1, &desc);
    if (allocation.SizeInBytes == UINT64_MAX || allocation.Alignment == 0) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK, "D3D12 rejected the texture description");
        return 0;
    }
    if ((offset % allocation.Alignment) != 0) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK, "placed texture offset is misaligned");
        return 0;
    }
    uint64_t end = 0;
    if (!checked_add_u64(offset, allocation.SizeInBytes, &end) || end > heap->size) {
        set_error(VD3D12_LIMIT_EXCEEDED, S_OK, "placed texture exceeds its heap");
        return 0;
    }
    D3D12_CLEAR_VALUE clearValue = {};
    D3D12_CLEAR_VALUE* clearPointer = nullptr;
    if ((usage & VD3D12_TEXTURE_COLOR_ATTACHMENT) != 0) {
        clearValue.Format = static_cast<DXGI_FORMAT>(format);
        clearValue.Color[3] = 1.0f;
        clearPointer = &clearValue;
    } else if ((usage & VD3D12_TEXTURE_DEPTH_STENCIL_ATTACHMENT) != 0) {
        clearValue.Format = static_cast<DXGI_FORMAT>(format);
        clearValue.DepthStencil.Depth = 1.0f;
        clearPointer = &clearValue;
    }
    ID3D12Resource* resource = nullptr;
    const HRESULT hr = device->device->CreatePlacedResource(heap->heap, offset, &desc,
        static_cast<D3D12_RESOURCE_STATES>(initialState), clearPointer, IID_PPV_ARGS(&resource));
    if (FAILED(hr) || resource == nullptr) {
        fail_hresult("CreatePlacedResource(texture)", hr, device->device);
        return 0;
    }
    Vd3d12Texture* texture = wrap_texture_resource(resource, true, usage, flags);
    if (texture == nullptr) {
        resource->Release();
        set_error(VD3D12_OUT_OF_MEMORY, S_OK, "cannot allocate the texture wrapper");
        return 0;
    }
    return reinterpret_cast<Vd3d12Handle>(texture);
}

VD3D12_API Vd3d12Result vd3d12_texture_info(Vd3d12Handle textureHandle,
    Vd3d12TextureInfo* outInfo) {
    clear_error();
    Vd3d12Texture* texture = texture_from(textureHandle);
    if (texture == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    if (outInfo == nullptr) {
        return fail_message(VD3D12_INVALID_ARGUMENT, "texture info output is null");
    }
    *outInfo = texture->info;
    return VD3D12_OK;
}

VD3D12_API uint32_t vd3d12_texture_subresource_index(Vd3d12Handle textureHandle,
    uint32_t mip, uint32_t layer, uint32_t plane, uint32_t* outIndex) {
    clear_error();
    Vd3d12Texture* texture = texture_from(textureHandle);
    if (texture == nullptr) {
        return static_cast<uint32_t>(VD3D12_INVALID_ARGUMENT);
    }
    if (outIndex == nullptr) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK, "subresource index output is null");
        return static_cast<uint32_t>(VD3D12_INVALID_ARGUMENT);
    }
    const uint32_t arraySize = texture->info.dimension == VD3D12_DIMENSION_3D
        ? 1u : texture->info.depthOrArraySize;
    if (mip >= texture->info.mipLevels || layer >= arraySize || plane > 1) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK, "texture subresource coordinate is out of range");
        return static_cast<uint32_t>(VD3D12_INVALID_ARGUMENT);
    }
    *outIndex = mip + layer * texture->info.mipLevels
        + plane * texture->info.mipLevels * arraySize;
    return static_cast<uint32_t>(VD3D12_OK);
}

VD3D12_API void vd3d12_texture_destroy(Vd3d12Handle textureHandle) {
    clear_error();
    Vd3d12Texture* texture = texture_from(textureHandle);
    if (texture == nullptr) {
        return;
    }
    if (!texture->owned) {
        set_error(VD3D12_RESOURCE_CLOSED, S_OK,
            "texture is borrowed from a swapchain or offscreen target");
        return;
    }
    release_com(texture->resource);
    delete texture;
}

static bool descriptor_slot(Vd3d12DescriptorHeap* heap, D3D12_DESCRIPTOR_HEAP_TYPE type,
    uint32_t index, D3D12_CPU_DESCRIPTOR_HANDLE* output) {
    if (heap == nullptr || output == nullptr) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK, "null descriptor heap");
        return false;
    }
    if (heap->type != type) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK, "descriptor heap type does not match the write");
        return false;
    }
    if (index >= heap->count) {
        set_error(VD3D12_LIMIT_EXCEEDED, S_OK, "descriptor index is out of range");
        return false;
    }
    output->ptr = heap->cpuStart.ptr + static_cast<SIZE_T>(index) * heap->increment;
    return true;
}

static bool valid_view_dimension(uint32_t dimension) {
    return dimension >= VD3D12_VIEW_DIMENSION_BUFFER
        && dimension <= VD3D12_VIEW_DIMENSION_TEXTURECUBE_ARRAY;
}

VD3D12_API Vd3d12Handle vd3d12_create_descriptor_heap(Vd3d12Handle deviceHandle,
    uint32_t type, uint32_t count, uint32_t flags) {
    clear_error();
    Vd3d12Device* device = device_from(deviceHandle);
    if (device == nullptr) {
        return 0;
    }
    if (type > VD3D12_DESCRIPTOR_DSV) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK, "unknown descriptor heap type");
        return 0;
    }
    if (count == 0 || count > 65536) {
        set_error(VD3D12_LIMIT_EXCEEDED, S_OK, "descriptor heap count must be 1..65536");
        return 0;
    }
    const bool shaderVisible = (flags & VD3D12_DESCRIPTOR_HEAP_SHADER_VISIBLE) != 0;
    if (shaderVisible && type != VD3D12_DESCRIPTOR_CBV_SRV_UAV
        && type != VD3D12_DESCRIPTOR_SAMPLER) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK,
            "only CBV/SRV/UAV and sampler heaps can be shader-visible");
        return 0;
    }
    D3D12_DESCRIPTOR_HEAP_DESC desc = {};
    desc.Type = static_cast<D3D12_DESCRIPTOR_HEAP_TYPE>(type);
    desc.NumDescriptors = count;
    desc.Flags = shaderVisible
        ? D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE
        : D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
    desc.NodeMask = 0;
    ID3D12DescriptorHeap* nativeHeap = nullptr;
    const HRESULT hr = device->device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&nativeHeap));
    if (FAILED(hr) || nativeHeap == nullptr) {
        fail_hresult("CreateDescriptorHeap", hr, device->device);
        return 0;
    }
    Vd3d12DescriptorHeap* heap = new (std::nothrow) Vd3d12DescriptorHeap();
    if (heap == nullptr) {
        nativeHeap->Release();
        set_error(VD3D12_OUT_OF_MEMORY, S_OK, "cannot allocate the descriptor heap wrapper");
        return 0;
    }
    memset(heap, 0, sizeof(*heap));
    heap->header.magic = kObjectMagic;
    heap->header.kind = kObjectDescriptorHeap;
    heap->heap = nativeHeap;
    heap->device = device;
    heap->type = static_cast<D3D12_DESCRIPTOR_HEAP_TYPE>(type);
    heap->count = count;
    heap->increment = device->caps.descriptorSizes[type];
    heap->shaderVisible = shaderVisible;
    heap->cpuStart = nativeHeap->GetCPUDescriptorHandleForHeapStart();
    if (shaderVisible) {
        heap->gpuStart = nativeHeap->GetGPUDescriptorHandleForHeapStart();
    }
    return reinterpret_cast<Vd3d12Handle>(heap);
}

VD3D12_API uint32_t vd3d12_descriptor_heap_count(Vd3d12Handle heapHandle) {
    clear_error();
    Vd3d12DescriptorHeap* heap = descriptor_heap_from(heapHandle);
    return heap != nullptr ? heap->count : 0;
}

VD3D12_API uint64_t vd3d12_descriptor_heap_cpu_handle(Vd3d12Handle heapHandle, uint32_t index) {
    clear_error();
    Vd3d12DescriptorHeap* heap = descriptor_heap_from(heapHandle);
    if (heap == nullptr || index >= heap->count) {
        if (heap != nullptr) {
            set_error(VD3D12_LIMIT_EXCEEDED, S_OK, "descriptor index is out of range");
        }
        return 0;
    }
    return static_cast<uint64_t>(heap->cpuStart.ptr) + static_cast<uint64_t>(index) * heap->increment;
}

VD3D12_API uint64_t vd3d12_descriptor_heap_gpu_handle(Vd3d12Handle heapHandle, uint32_t index) {
    clear_error();
    Vd3d12DescriptorHeap* heap = descriptor_heap_from(heapHandle);
    if (heap == nullptr || index >= heap->count) {
        if (heap != nullptr) {
            set_error(VD3D12_LIMIT_EXCEEDED, S_OK, "descriptor index is out of range");
        }
        return 0;
    }
    if (!heap->shaderVisible) {
        set_error(VD3D12_INVALID_STATE, S_OK, "descriptor heap is not shader-visible");
        return 0;
    }
    return static_cast<uint64_t>(heap->gpuStart.ptr) + static_cast<uint64_t>(index) * heap->increment;
}

VD3D12_API uint32_t vd3d12_descriptor_size(Vd3d12Handle deviceHandle, uint32_t type) {
    clear_error();
    Vd3d12Device* device = device_from(deviceHandle);
    if (device == nullptr || type > VD3D12_DESCRIPTOR_DSV) {
        return 0;
    }
    return device->caps.descriptorSizes[type];
}

VD3D12_API Vd3d12Result vd3d12_copy_descriptors(Vd3d12Handle destinationHandle,
    uint32_t destinationIndex, Vd3d12Handle sourceHandle, uint32_t sourceIndex, uint32_t count) {
    clear_error();
    Vd3d12DescriptorHeap* destination = descriptor_heap_from(destinationHandle);
    if (destination == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    Vd3d12DescriptorHeap* source = descriptor_heap_from(sourceHandle);
    if (source == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    if (destination->type != source->type) {
        return fail_message(VD3D12_INVALID_ARGUMENT,
            "descriptor copy requires heaps of the same type");
    }
    if (count == 0 || destinationIndex + count > destination->count
        || sourceIndex + count > source->count) {
        return fail_message(VD3D12_LIMIT_EXCEEDED, "descriptor copy range is out of bounds");
    }
    if (destination->shaderVisible != source->shaderVisible) {
        return fail_message(VD3D12_INVALID_ARGUMENT,
            "descriptor copy requires matching shader-visibility flags");
    }
    D3D12_CPU_DESCRIPTOR_HANDLE destinationCpu = {};
    D3D12_CPU_DESCRIPTOR_HANDLE sourceCpu = {};
    if (!descriptor_slot(destination, destination->type, destinationIndex, &destinationCpu)
        || !descriptor_slot(source, source->type, sourceIndex, &sourceCpu)) {
        return VD3D12_INVALID_ARGUMENT;
    }
    if (destination->device == nullptr || destination->device->device == nullptr) {
        return fail_message(VD3D12_INTERNAL, "descriptor heap has no device");
    }
    destination->device->device->CopyDescriptorsSimple(count, destinationCpu, sourceCpu,
        destination->type);
    return VD3D12_OK;
}

VD3D12_API void vd3d12_descriptor_heap_destroy(Vd3d12Handle heapHandle) {
    clear_error();
    Vd3d12DescriptorHeap* heap = descriptor_heap_from(heapHandle);
    if (heap == nullptr) {
        return;
    }
    release_com(heap->heap);
    delete heap;
}

VD3D12_API Vd3d12Result vd3d12_write_buffer_srv(Vd3d12Handle deviceHandle,
    Vd3d12Handle heapHandle, uint32_t index, Vd3d12Handle bufferHandle, uint32_t format,
    uint64_t firstElement, uint32_t numElements, uint32_t structureStride, uint32_t flags) {
    clear_error();
    Vd3d12Device* device = device_from(deviceHandle);
    if (device == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    Vd3d12DescriptorHeap* heap = descriptor_heap_from(heapHandle);
    Vd3d12Buffer* buffer = buffer_from(bufferHandle);
    if (heap == nullptr || buffer == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    D3D12_CPU_DESCRIPTOR_HANDLE destination = {};
    if (!descriptor_slot(heap, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, index, &destination)) {
        return VD3D12_INVALID_ARGUMENT;
    }
    if (numElements == 0) {
        return fail_message(VD3D12_INVALID_ARGUMENT, "buffer SRV has zero elements");
    }
    if (firstElement * (structureStride != 0 ? structureStride : 1) >= buffer->size
        && structureStride != 0) {
        return fail_message(VD3D12_INVALID_ARGUMENT, "buffer SRV range starts past the buffer");
    }
    D3D12_SHADER_RESOURCE_VIEW_DESC desc = {};
    desc.Format = static_cast<DXGI_FORMAT>(format);
    desc.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
    desc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    desc.Buffer.FirstElement = firstElement;
    desc.Buffer.NumElements = numElements;
    desc.Buffer.StructureByteStride = structureStride;
    desc.Buffer.Flags = (flags & 0x1u) != 0
        ? D3D12_BUFFER_SRV_FLAG_RAW
        : D3D12_BUFFER_SRV_FLAG_NONE;
    if (format == 0 && structureStride == 0 && (flags & 0x1u) == 0) {
        return fail_message(VD3D12_INVALID_ARGUMENT,
            "buffer SRV needs a format, a structure stride or the raw flag");
    }
    device->device->CreateShaderResourceView(buffer->resource, &desc, destination);
    return VD3D12_OK;
}

VD3D12_API Vd3d12Result vd3d12_write_buffer_uav(Vd3d12Handle deviceHandle,
    Vd3d12Handle heapHandle, uint32_t index, Vd3d12Handle bufferHandle, uint32_t format,
    uint64_t firstElement, uint32_t numElements, uint32_t structureStride, uint32_t flags) {
    clear_error();
    Vd3d12Device* device = device_from(deviceHandle);
    if (device == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    Vd3d12DescriptorHeap* heap = descriptor_heap_from(heapHandle);
    Vd3d12Buffer* buffer = buffer_from(bufferHandle);
    if (heap == nullptr || buffer == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    D3D12_CPU_DESCRIPTOR_HANDLE destination = {};
    if (!descriptor_slot(heap, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, index, &destination)) {
        return VD3D12_INVALID_ARGUMENT;
    }
    if (numElements == 0) {
        return fail_message(VD3D12_INVALID_ARGUMENT, "buffer UAV has zero elements");
    }
    D3D12_UNORDERED_ACCESS_VIEW_DESC desc = {};
    desc.Format = static_cast<DXGI_FORMAT>(format);
    desc.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
    desc.Buffer.FirstElement = firstElement;
    desc.Buffer.NumElements = numElements;
    desc.Buffer.StructureByteStride = structureStride;
    desc.Buffer.CounterOffsetInBytes = 0;
    desc.Buffer.Flags = (flags & 0x1u) != 0
        ? D3D12_BUFFER_UAV_FLAG_RAW
        : D3D12_BUFFER_UAV_FLAG_NONE;
    if (format == 0 && structureStride == 0 && (flags & 0x1u) == 0) {
        return fail_message(VD3D12_INVALID_ARGUMENT,
            "buffer UAV needs a format, a structure stride or the raw flag");
    }
    device->device->CreateUnorderedAccessView(buffer->resource, nullptr, &desc, destination);
    return VD3D12_OK;
}

VD3D12_API Vd3d12Result vd3d12_write_texture_srv(Vd3d12Handle deviceHandle,
    Vd3d12Handle heapHandle, uint32_t index, Vd3d12Handle textureHandle, uint32_t format,
    uint32_t dimension, uint32_t mostDetailedMip, uint32_t mipLevels, uint32_t firstArraySlice,
    uint32_t arraySize, uint32_t planeSlice) {
    clear_error();
    Vd3d12Device* device = device_from(deviceHandle);
    if (device == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    Vd3d12DescriptorHeap* heap = descriptor_heap_from(heapHandle);
    Vd3d12Texture* texture = texture_from(textureHandle);
    if (heap == nullptr || texture == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    if (!valid_view_dimension(dimension) || dimension == VD3D12_VIEW_DIMENSION_UNKNOWN) {
        return fail_message(VD3D12_INVALID_ARGUMENT, "invalid texture SRV dimension");
    }
    D3D12_CPU_DESCRIPTOR_HANDLE destination = {};
    if (!descriptor_slot(heap, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, index, &destination)) {
        return VD3D12_INVALID_ARGUMENT;
    }
    D3D12_SHADER_RESOURCE_VIEW_DESC desc = {};
    desc.Format = static_cast<DXGI_FORMAT>(format);
    desc.ViewDimension = static_cast<D3D12_SRV_DIMENSION>(dimension);
    desc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    switch (desc.ViewDimension) {
    case D3D12_SRV_DIMENSION_TEXTURE1D:
        desc.Texture1D.MostDetailedMip = mostDetailedMip;
        desc.Texture1D.MipLevels = mipLevels;
        desc.Texture1D.ResourceMinLODClamp = 0.0f;
        break;
    case D3D12_SRV_DIMENSION_TEXTURE1DARRAY:
        desc.Texture1DArray.MostDetailedMip = mostDetailedMip;
        desc.Texture1DArray.MipLevels = mipLevels;
        desc.Texture1DArray.FirstArraySlice = firstArraySlice;
        desc.Texture1DArray.ArraySize = arraySize;
        desc.Texture1DArray.ResourceMinLODClamp = 0.0f;
        break;
    case D3D12_SRV_DIMENSION_TEXTURE2D:
        desc.Texture2D.MostDetailedMip = mostDetailedMip;
        desc.Texture2D.MipLevels = mipLevels;
        desc.Texture2D.PlaneSlice = planeSlice;
        desc.Texture2D.ResourceMinLODClamp = 0.0f;
        break;
    case D3D12_SRV_DIMENSION_TEXTURE2DARRAY:
        desc.Texture2DArray.MostDetailedMip = mostDetailedMip;
        desc.Texture2DArray.MipLevels = mipLevels;
        desc.Texture2DArray.FirstArraySlice = firstArraySlice;
        desc.Texture2DArray.ArraySize = arraySize;
        desc.Texture2DArray.PlaneSlice = planeSlice;
        desc.Texture2DArray.ResourceMinLODClamp = 0.0f;
        break;
    case D3D12_SRV_DIMENSION_TEXTURE2DMS:
        desc.Texture2DMS.UnusedField_NothingToDefine = 0;
        break;
    case D3D12_SRV_DIMENSION_TEXTURE2DMSARRAY:
        desc.Texture2DMSArray.FirstArraySlice = firstArraySlice;
        desc.Texture2DMSArray.ArraySize = arraySize;
        break;
    case D3D12_SRV_DIMENSION_TEXTURE3D:
        desc.Texture3D.MostDetailedMip = mostDetailedMip;
        desc.Texture3D.MipLevels = mipLevels;
        desc.Texture3D.ResourceMinLODClamp = 0.0f;
        break;
    case D3D12_SRV_DIMENSION_TEXTURECUBE:
        desc.TextureCube.MostDetailedMip = mostDetailedMip;
        desc.TextureCube.MipLevels = mipLevels;
        desc.TextureCube.ResourceMinLODClamp = 0.0f;
        break;
    case D3D12_SRV_DIMENSION_TEXTURECUBEARRAY:
        if (arraySize < 6 || (arraySize % 6) != 0) {
            return fail_message(VD3D12_INVALID_ARGUMENT,
                "cube-array SRV size must be a multiple of six");
        }
        desc.TextureCubeArray.MostDetailedMip = mostDetailedMip;
        desc.TextureCubeArray.MipLevels = mipLevels;
        desc.TextureCubeArray.First2DArrayFace = firstArraySlice;
        desc.TextureCubeArray.NumCubes = arraySize / 6;
        desc.TextureCubeArray.ResourceMinLODClamp = 0.0f;
        break;
    default:
        return fail_message(VD3D12_INVALID_ARGUMENT, "unsupported texture SRV dimension");
    }
    device->device->CreateShaderResourceView(texture->resource, &desc, destination);
    return VD3D12_OK;
}

VD3D12_API Vd3d12Result vd3d12_write_texture_uav(Vd3d12Handle deviceHandle,
    Vd3d12Handle heapHandle, uint32_t index, Vd3d12Handle textureHandle, uint32_t format,
    uint32_t dimension, uint32_t mipSlice, uint32_t firstArraySlice, uint32_t arraySize,
    uint32_t planeSlice) {
    clear_error();
    Vd3d12Device* device = device_from(deviceHandle);
    if (device == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    Vd3d12DescriptorHeap* heap = descriptor_heap_from(heapHandle);
    Vd3d12Texture* texture = texture_from(textureHandle);
    if (heap == nullptr || texture == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    if (!valid_view_dimension(dimension) || dimension == VD3D12_VIEW_DIMENSION_UNKNOWN) {
        return fail_message(VD3D12_INVALID_ARGUMENT, "invalid texture UAV dimension");
    }
    D3D12_CPU_DESCRIPTOR_HANDLE destination = {};
    if (!descriptor_slot(heap, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, index, &destination)) {
        return VD3D12_INVALID_ARGUMENT;
    }
    D3D12_UNORDERED_ACCESS_VIEW_DESC desc = {};
    desc.Format = static_cast<DXGI_FORMAT>(format);
    desc.ViewDimension = static_cast<D3D12_UAV_DIMENSION>(dimension);
    switch (desc.ViewDimension) {
    case D3D12_UAV_DIMENSION_TEXTURE1D:
        desc.Texture1D.MipSlice = mipSlice;
        break;
    case D3D12_UAV_DIMENSION_TEXTURE1DARRAY:
        desc.Texture1DArray.MipSlice = mipSlice;
        desc.Texture1DArray.FirstArraySlice = firstArraySlice;
        desc.Texture1DArray.ArraySize = arraySize;
        break;
    case D3D12_UAV_DIMENSION_TEXTURE2D:
        desc.Texture2D.MipSlice = mipSlice;
        desc.Texture2D.PlaneSlice = planeSlice;
        break;
    case D3D12_UAV_DIMENSION_TEXTURE2DARRAY:
        desc.Texture2DArray.MipSlice = mipSlice;
        desc.Texture2DArray.FirstArraySlice = firstArraySlice;
        desc.Texture2DArray.ArraySize = arraySize;
        desc.Texture2DArray.PlaneSlice = planeSlice;
        break;
    case D3D12_UAV_DIMENSION_TEXTURE3D:
        desc.Texture3D.MipSlice = mipSlice;
        desc.Texture3D.FirstWSlice = firstArraySlice;
        desc.Texture3D.WSize = arraySize;
        break;
    default:
        return fail_message(VD3D12_INVALID_ARGUMENT, "unsupported texture UAV dimension");
    }
    device->device->CreateUnorderedAccessView(texture->resource, nullptr, &desc, destination);
    return VD3D12_OK;
}

VD3D12_API Vd3d12Result vd3d12_write_cbv(Vd3d12Handle deviceHandle, Vd3d12Handle heapHandle,
    uint32_t index, Vd3d12Handle bufferHandle, uint64_t offset, uint64_t size) {
    clear_error();
    Vd3d12Device* device = device_from(deviceHandle);
    if (device == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    Vd3d12DescriptorHeap* heap = descriptor_heap_from(heapHandle);
    Vd3d12Buffer* buffer = buffer_from(bufferHandle);
    if (heap == nullptr || buffer == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    D3D12_CPU_DESCRIPTOR_HANDLE destination = {};
    if (!descriptor_slot(heap, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, index, &destination)) {
        return VD3D12_INVALID_ARGUMENT;
    }
    if ((offset % 256) != 0 || offset > buffer->size) {
        return fail_message(VD3D12_INVALID_ARGUMENT, "constant-buffer offset is invalid");
    }
    if (size == 0) {
        size = buffer->size - offset;
    }
    if ((size % 256) != 0 || size > 65536 || size > buffer->size
        || offset > buffer->size - size) {
        return fail_message(VD3D12_LIMIT_EXCEEDED,
            "constant-buffer range must be 256-byte aligned and no larger than 64 KiB");
    }
    D3D12_CONSTANT_BUFFER_VIEW_DESC desc = {};
    desc.BufferLocation = buffer_address(buffer, offset);
    desc.SizeInBytes = static_cast<UINT>(size);
    device->device->CreateConstantBufferView(&desc, destination);
    return VD3D12_OK;
}

VD3D12_API Vd3d12Result vd3d12_write_sampler(Vd3d12Handle deviceHandle,
    Vd3d12Handle heapHandle, uint32_t index, uint32_t filter, uint32_t addressU,
    uint32_t addressV, uint32_t addressW, float mipLodBias, uint32_t maxAnisotropy,
    uint32_t comparisonFunction, float borderR, float borderG, float borderB, float borderA,
    float minLod, float maxLod) {
    clear_error();
    Vd3d12Device* device = device_from(deviceHandle);
    if (device == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    Vd3d12DescriptorHeap* heap = descriptor_heap_from(heapHandle);
    if (heap == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    D3D12_CPU_DESCRIPTOR_HANDLE destination = {};
    if (!descriptor_slot(heap, D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER, index, &destination)) {
        return VD3D12_INVALID_ARGUMENT;
    }
    if (addressU < 1 || addressU > 5 || addressV < 1 || addressV > 5
        || addressW < 1 || addressW > 5) {
        return fail_message(VD3D12_INVALID_ARGUMENT, "sampler address mode is outside 1..5");
    }
    if (maxAnisotropy < 1 || maxAnisotropy > 16) {
        return fail_message(VD3D12_INVALID_ARGUMENT, "sampler anisotropy is outside 1..16");
    }
    D3D12_SAMPLER_DESC desc = {};
    desc.Filter = static_cast<D3D12_FILTER>(filter);
    desc.AddressU = static_cast<D3D12_TEXTURE_ADDRESS_MODE>(addressU);
    desc.AddressV = static_cast<D3D12_TEXTURE_ADDRESS_MODE>(addressV);
    desc.AddressW = static_cast<D3D12_TEXTURE_ADDRESS_MODE>(addressW);
    desc.MipLODBias = mipLodBias;
    desc.MaxAnisotropy = maxAnisotropy;
    desc.ComparisonFunc = static_cast<D3D12_COMPARISON_FUNC>(comparisonFunction);
    desc.BorderColor[0] = borderR;
    desc.BorderColor[1] = borderG;
    desc.BorderColor[2] = borderB;
    desc.BorderColor[3] = borderA;
    desc.MinLOD = minLod;
    desc.MaxLOD = maxLod;
    device->device->CreateSampler(&desc, destination);
    return VD3D12_OK;
}

VD3D12_API Vd3d12Result vd3d12_write_rtv(Vd3d12Handle deviceHandle, Vd3d12Handle heapHandle,
    uint32_t index, Vd3d12Handle textureHandle, uint32_t format, uint32_t dimension,
    uint32_t mipSlice, uint32_t planeSlice, uint32_t firstArraySlice, uint32_t arraySize) {
    clear_error();
    Vd3d12Device* device = device_from(deviceHandle);
    if (device == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    Vd3d12DescriptorHeap* heap = descriptor_heap_from(heapHandle);
    Vd3d12Texture* texture = texture_from(textureHandle);
    if (heap == nullptr || texture == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    if (format == 0) {
        return fail_message(VD3D12_INVALID_ARGUMENT, "RTV format is DXGI_FORMAT_UNKNOWN");
    }
    D3D12_CPU_DESCRIPTOR_HANDLE destination = {};
    if (!descriptor_slot(heap, D3D12_DESCRIPTOR_HEAP_TYPE_RTV, index, &destination)) {
        return VD3D12_INVALID_ARGUMENT;
    }
    D3D12_RENDER_TARGET_VIEW_DESC desc = {};
    desc.Format = static_cast<DXGI_FORMAT>(format);
    desc.ViewDimension = static_cast<D3D12_RTV_DIMENSION>(dimension);
    switch (desc.ViewDimension) {
    case D3D12_RTV_DIMENSION_TEXTURE1D:
        desc.Texture1D.MipSlice = mipSlice;
        break;
    case D3D12_RTV_DIMENSION_TEXTURE1DARRAY:
        desc.Texture1DArray.MipSlice = mipSlice;
        desc.Texture1DArray.FirstArraySlice = firstArraySlice;
        desc.Texture1DArray.ArraySize = arraySize;
        break;
    case D3D12_RTV_DIMENSION_TEXTURE2D:
        desc.Texture2D.MipSlice = mipSlice;
        desc.Texture2D.PlaneSlice = planeSlice;
        break;
    case D3D12_RTV_DIMENSION_TEXTURE2DARRAY:
        desc.Texture2DArray.MipSlice = mipSlice;
        desc.Texture2DArray.FirstArraySlice = firstArraySlice;
        desc.Texture2DArray.ArraySize = arraySize;
        desc.Texture2DArray.PlaneSlice = planeSlice;
        break;
    case D3D12_RTV_DIMENSION_TEXTURE2DMS:
        desc.Texture2DMS.UnusedField_NothingToDefine = 0;
        break;
    case D3D12_RTV_DIMENSION_TEXTURE2DMSARRAY:
        desc.Texture2DMSArray.FirstArraySlice = firstArraySlice;
        desc.Texture2DMSArray.ArraySize = arraySize;
        break;
    case D3D12_RTV_DIMENSION_TEXTURE3D:
        desc.Texture3D.MipSlice = mipSlice;
        desc.Texture3D.FirstWSlice = firstArraySlice;
        desc.Texture3D.WSize = arraySize;
        break;
    default:
        return fail_message(VD3D12_INVALID_ARGUMENT, "unsupported RTV dimension");
    }
    device->device->CreateRenderTargetView(texture->resource, &desc, destination);
    return VD3D12_OK;
}

VD3D12_API Vd3d12Result vd3d12_write_dsv(Vd3d12Handle deviceHandle, Vd3d12Handle heapHandle,
    uint32_t index, Vd3d12Handle textureHandle, uint32_t format, uint32_t dimension,
    uint32_t mipSlice, uint32_t firstArraySlice, uint32_t arraySize, uint32_t flags) {
    clear_error();
    Vd3d12Device* device = device_from(deviceHandle);
    if (device == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    Vd3d12DescriptorHeap* heap = descriptor_heap_from(heapHandle);
    Vd3d12Texture* texture = texture_from(textureHandle);
    if (heap == nullptr || texture == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    if (format == 0) {
        return fail_message(VD3D12_INVALID_ARGUMENT, "DSV format is DXGI_FORMAT_UNKNOWN");
    }
    D3D12_CPU_DESCRIPTOR_HANDLE destination = {};
    if (!descriptor_slot(heap, D3D12_DESCRIPTOR_HEAP_TYPE_DSV, index, &destination)) {
        return VD3D12_INVALID_ARGUMENT;
    }
    D3D12_DEPTH_STENCIL_VIEW_DESC desc = {};
    desc.Format = static_cast<DXGI_FORMAT>(format);
    desc.Flags = static_cast<D3D12_DSV_FLAGS>(flags);
    desc.ViewDimension = static_cast<D3D12_DSV_DIMENSION>(dimension);
    switch (desc.ViewDimension) {
    case D3D12_DSV_DIMENSION_TEXTURE1D:
        desc.Texture1D.MipSlice = mipSlice;
        break;
    case D3D12_DSV_DIMENSION_TEXTURE1DARRAY:
        desc.Texture1DArray.MipSlice = mipSlice;
        desc.Texture1DArray.FirstArraySlice = firstArraySlice;
        desc.Texture1DArray.ArraySize = arraySize;
        break;
    case D3D12_DSV_DIMENSION_TEXTURE2D:
        desc.Texture2D.MipSlice = mipSlice;
        break;
    case D3D12_DSV_DIMENSION_TEXTURE2DARRAY:
        desc.Texture2DArray.MipSlice = mipSlice;
        desc.Texture2DArray.FirstArraySlice = firstArraySlice;
        desc.Texture2DArray.ArraySize = arraySize;
        break;
    case D3D12_DSV_DIMENSION_TEXTURE2DMS:
        desc.Texture2DMS.UnusedField_NothingToDefine = 0;
        break;
    case D3D12_DSV_DIMENSION_TEXTURE2DMSARRAY:
        desc.Texture2DMSArray.FirstArraySlice = firstArraySlice;
        desc.Texture2DMSArray.ArraySize = arraySize;
        break;
    default:
        return fail_message(VD3D12_INVALID_ARGUMENT, "unsupported DSV dimension");
    }
    device->device->CreateDepthStencilView(texture->resource, &desc, destination);
    return VD3D12_OK;
}

static D3D12_ROOT_SIGNATURE_FLAGS root_signature_flags(uint32_t flags) {
    UINT native = D3D12_ROOT_SIGNATURE_FLAG_NONE;
    if ((flags & VD3D12_ROOT_SIGNATURE_ALLOW_IA) != 0) {
        native |= D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
    }
    if ((flags & VD3D12_ROOT_SIGNATURE_DENY_VERTEX) != 0) {
        native |= D3D12_ROOT_SIGNATURE_FLAG_DENY_VERTEX_SHADER_ROOT_ACCESS;
    }
    if ((flags & VD3D12_ROOT_SIGNATURE_DENY_HULL) != 0) {
        native |= D3D12_ROOT_SIGNATURE_FLAG_DENY_HULL_SHADER_ROOT_ACCESS;
    }
    if ((flags & VD3D12_ROOT_SIGNATURE_DENY_DOMAIN) != 0) {
        native |= D3D12_ROOT_SIGNATURE_FLAG_DENY_DOMAIN_SHADER_ROOT_ACCESS;
    }
    if ((flags & VD3D12_ROOT_SIGNATURE_DENY_GEOMETRY) != 0) {
        native |= D3D12_ROOT_SIGNATURE_FLAG_DENY_GEOMETRY_SHADER_ROOT_ACCESS;
    }
    if ((flags & VD3D12_ROOT_SIGNATURE_DENY_PIXEL) != 0) {
        native |= D3D12_ROOT_SIGNATURE_FLAG_DENY_PIXEL_SHADER_ROOT_ACCESS;
    }
    return static_cast<D3D12_ROOT_SIGNATURE_FLAGS>(native);
}

VD3D12_API Vd3d12Handle vd3d12_create_root_signature(Vd3d12Handle deviceHandle,
    uint32_t flags, uint32_t rootConstantsDwords, uint32_t srvCount, uint32_t uavCount,
    uint32_t cbvCount, uint32_t samplerCount) {
    clear_error();
    Vd3d12Device* device = device_from(deviceHandle);
    if (device == nullptr) {
        return 0;
    }
    if (rootConstantsDwords > 64) {
        set_error(VD3D12_LIMIT_EXCEEDED, S_OK, "root constants exceed 64 DWORDs");
        return 0;
    }
    if (srvCount > 65536 || uavCount > 65536 || cbvCount > 65536
        || samplerCount > 2048) {
        set_error(VD3D12_LIMIT_EXCEEDED, S_OK, "root descriptor table range is too large");
        return 0;
    }
    if ((flags & (VD3D12_ROOT_SIGNATURE_DENY_AMPLIFICATION | VD3D12_ROOT_SIGNATURE_DENY_MESH)) != 0) {
        set_error(VD3D12_UNSUPPORTED_FEATURE, S_OK,
            "amplification and mesh root-access flags are not exposed by this provider");
        return 0;
    }
    D3D12_DESCRIPTOR_RANGE ranges[4] = {};
    D3D12_ROOT_PARAMETER parameters[5] = {};
    uint32_t parameterCount = 0;
    uint32_t rangeCount = 0;
    Vd3d12RootSignatureInfo info = {};
    for (uint32_t index = 0; index < 5; index += 1) {
        info.parameterIndex[index] = -1;
    }
    info.rootConstantsDwords = rootConstantsDwords;
    info.srvCount = srvCount;
    info.uavCount = uavCount;
    info.cbvCount = cbvCount;
    info.samplerCount = samplerCount;
    if (rootConstantsDwords > 0) {
        info.parameterIndex[VD3D12_PARAMETER_CONSTANTS] = static_cast<int32_t>(parameterCount);
        parameters[parameterCount].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        parameters[parameterCount].Constants.ShaderRegister = 0;
        parameters[parameterCount].Constants.RegisterSpace = 0;
        parameters[parameterCount].Constants.Num32BitValues = rootConstantsDwords;
        parameters[parameterCount].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        parameterCount += 1;
    }
    if (srvCount > 0) {
        info.parameterIndex[VD3D12_PARAMETER_SRV_TABLE] = static_cast<int32_t>(parameterCount);
        ranges[rangeCount].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        ranges[rangeCount].NumDescriptors = srvCount;
        ranges[rangeCount].BaseShaderRegister = 0;
        ranges[rangeCount].RegisterSpace = 0;
        ranges[rangeCount].OffsetInDescriptorsFromTableStart = 0;
        parameters[parameterCount].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        parameters[parameterCount].DescriptorTable.NumDescriptorRanges = 1;
        parameters[parameterCount].DescriptorTable.pDescriptorRanges = &ranges[rangeCount];
        parameters[parameterCount].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        parameterCount += 1;
        rangeCount += 1;
    }
    if (uavCount > 0) {
        info.parameterIndex[VD3D12_PARAMETER_UAV_TABLE] = static_cast<int32_t>(parameterCount);
        ranges[rangeCount].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
        ranges[rangeCount].NumDescriptors = uavCount;
        ranges[rangeCount].BaseShaderRegister = 0;
        ranges[rangeCount].RegisterSpace = 0;
        ranges[rangeCount].OffsetInDescriptorsFromTableStart = 0;
        parameters[parameterCount].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        parameters[parameterCount].DescriptorTable.NumDescriptorRanges = 1;
        parameters[parameterCount].DescriptorTable.pDescriptorRanges = &ranges[rangeCount];
        parameters[parameterCount].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        parameterCount += 1;
        rangeCount += 1;
    }
    if (cbvCount > 0) {
        info.parameterIndex[VD3D12_PARAMETER_CBV_TABLE] = static_cast<int32_t>(parameterCount);
        ranges[rangeCount].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_CBV;
        ranges[rangeCount].NumDescriptors = cbvCount;
        ranges[rangeCount].BaseShaderRegister = rootConstantsDwords > 0 ? 1u : 0u;
        ranges[rangeCount].RegisterSpace = 0;
        ranges[rangeCount].OffsetInDescriptorsFromTableStart = 0;
        parameters[parameterCount].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        parameters[parameterCount].DescriptorTable.NumDescriptorRanges = 1;
        parameters[parameterCount].DescriptorTable.pDescriptorRanges = &ranges[rangeCount];
        parameters[parameterCount].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        parameterCount += 1;
        rangeCount += 1;
    }
    if (samplerCount > 0) {
        info.parameterIndex[VD3D12_PARAMETER_SAMPLER_TABLE] = static_cast<int32_t>(parameterCount);
        ranges[rangeCount].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER;
        ranges[rangeCount].NumDescriptors = samplerCount;
        ranges[rangeCount].BaseShaderRegister = 0;
        ranges[rangeCount].RegisterSpace = 0;
        ranges[rangeCount].OffsetInDescriptorsFromTableStart = 0;
        parameters[parameterCount].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        parameters[parameterCount].DescriptorTable.NumDescriptorRanges = 1;
        parameters[parameterCount].DescriptorTable.pDescriptorRanges = &ranges[rangeCount];
        parameters[parameterCount].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        parameterCount += 1;
        rangeCount += 1;
    }
    D3D12_ROOT_SIGNATURE_DESC desc = {};
    desc.NumParameters = parameterCount;
    desc.pParameters = parameters;
    desc.NumStaticSamplers = 0;
    desc.pStaticSamplers = nullptr;
    desc.Flags = root_signature_flags(flags);
    ID3DBlob* serialized = nullptr;
    ID3DBlob* errors = nullptr;
    HRESULT hr = D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1,
        &serialized, &errors);
    if (FAILED(hr) || serialized == nullptr) {
        char text[VD3D12_ERROR_MESSAGE_BYTES] = {};
        if (errors != nullptr && errors->GetBufferPointer() != nullptr) {
            snprintf(text, sizeof(text), "root signature serialization failed: %s",
                static_cast<const char*>(errors->GetBufferPointer()));
        } else {
            snprintf(text, sizeof(text), "root signature serialization failed (HRESULT 0x%08X)",
                static_cast<unsigned>(static_cast<uint32_t>(hr)));
        }
        release_com(errors);
        set_error(VD3D12_PIPELINE_INVALID, hr, text);
        return 0;
    }
    release_com(errors);
    ID3D12RootSignature* nativeRoot = nullptr;
    hr = device->device->CreateRootSignature(0, serialized->GetBufferPointer(),
        serialized->GetBufferSize(), IID_PPV_ARGS(&nativeRoot));
    serialized->Release();
    if (FAILED(hr) || nativeRoot == nullptr) {
        fail_hresult("ID3D12Device::CreateRootSignature", hr, device->device);
        return 0;
    }
    Vd3d12RootSignature* root = new (std::nothrow) Vd3d12RootSignature();
    if (root == nullptr) {
        nativeRoot->Release();
        set_error(VD3D12_OUT_OF_MEMORY, S_OK, "cannot allocate the root signature wrapper");
        return 0;
    }
    memset(root, 0, sizeof(*root));
    root->header.magic = kObjectMagic;
    root->header.kind = kObjectRootSignature;
    root->rootSignature = nativeRoot;
    root->info = info;
    return reinterpret_cast<Vd3d12Handle>(root);
}

VD3D12_API Vd3d12Result vd3d12_root_signature_info(Vd3d12Handle rootSignatureHandle,
    Vd3d12RootSignatureInfo* outInfo) {
    clear_error();
    Vd3d12RootSignature* root = root_signature_from(rootSignatureHandle);
    if (root == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    if (outInfo == nullptr) {
        return fail_message(VD3D12_INVALID_ARGUMENT, "root signature info output is null");
    }
    *outInfo = root->info;
    return VD3D12_OK;
}

VD3D12_API int32_t vd3d12_root_signature_parameter_index(Vd3d12Handle rootSignatureHandle,
    uint32_t kind) {
    clear_error();
    Vd3d12RootSignature* root = root_signature_from(rootSignatureHandle);
    if (root == nullptr || kind >= 5) {
        return -1;
    }
    return root->info.parameterIndex[kind];
}

VD3D12_API void vd3d12_root_signature_destroy(Vd3d12Handle rootSignatureHandle) {
    clear_error();
    Vd3d12RootSignature* root = root_signature_from(rootSignatureHandle);
    if (root == nullptr) {
        return;
    }
    release_com(root->rootSignature);
    delete root;
}

static size_t bounded_text_length(const char* text, size_t limit) {
    if (text == nullptr) {
        return 0;
    }
    size_t length = 0;
    while (length < limit && text[length] != '\0') {
        length += 1;
    }
    return length;
}

VD3D12_API Vd3d12Handle vd3d12_create_shader(Vd3d12Handle deviceHandle, uint32_t kind,
    const void* data, uint64_t size, const char* entryPoint, const char* target, uint32_t flags) {
    clear_error();
    Vd3d12Device* device = device_from(deviceHandle);
    if (device == nullptr) {
        return 0;
    }
    if (data == nullptr || size == 0 || size > (static_cast<uint64_t>(64) << 20)) {
        set_error(VD3D12_SHADER_INVALID, S_OK, "shader bytecode is empty or exceeds 64 MiB");
        return 0;
    }
    if (kind != VD3D12_SHADER_DXIL && kind != VD3D12_SHADER_HLSL) {
        set_error(VD3D12_SHADER_INVALID, S_OK, "unknown shader source kind");
        return 0;
    }
    void* copy = malloc(static_cast<size_t>(size));
    if (copy == nullptr) {
        set_error(VD3D12_OUT_OF_MEMORY, S_OK, "cannot allocate shader bytecode storage");
        return 0;
    }
    if (kind == VD3D12_SHADER_DXIL) {
        const uint8_t* bytes = static_cast<const uint8_t*>(data);
        if (size < 4) {
            free(copy);
            set_error(VD3D12_SHADER_INVALID, S_OK, "DXIL container is shorter than its magic");
            return 0;
        }
        const uint32_t magic = static_cast<uint32_t>(bytes[0])
            | (static_cast<uint32_t>(bytes[1]) << 8)
            | (static_cast<uint32_t>(bytes[2]) << 16)
            | (static_cast<uint32_t>(bytes[3]) << 24);
        if (magic != 0x43425844u /* DXBC */ && magic != 0x4C495844u /* DXIL */) {
            free(copy);
            set_error(VD3D12_SHADER_INVALID, S_OK,
                "DXIL input does not start with the DXBC or DXIL container magic");
            return 0;
        }
        memcpy(copy, data, static_cast<size_t>(size));
    } else {
        const size_t entryLength = bounded_text_length(entryPoint, 256);
        const size_t targetLength = bounded_text_length(target, 128);
        if (entryLength == 0 || entryLength >= 256 || targetLength == 0
            || targetLength >= 128) {
            free(copy);
            set_error(VD3D12_SHADER_INVALID, S_OK,
                "HLSL source requires entry point and target names");
            return 0;
        }
        UINT compileFlags = D3DCOMPILE_ENABLE_STRICTNESS;
        if ((flags & VD3D12_SHADER_DEBUG) != 0) {
            compileFlags |= D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION;
        } else {
            compileFlags |= D3DCOMPILE_OPTIMIZATION_LEVEL3;
        }
        if ((flags & VD3D12_SHADER_AVOID_FLOW_CONTROL) != 0) {
            compileFlags |= D3DCOMPILE_AVOID_FLOW_CONTROL;
        }
        if ((flags & VD3D12_SHADER_PREFER_FLOW_CONTROL) != 0) {
            compileFlags |= D3DCOMPILE_PREFER_FLOW_CONTROL;
        }
        ID3DBlob* code = nullptr;
        ID3DBlob* errors = nullptr;
        const HRESULT hr = D3DCompile(data, static_cast<SIZE_T>(size), "veyra-inline.hlsl",
            nullptr, nullptr, entryPoint, target, compileFlags, 0, &code, &errors);
        if (FAILED(hr) || code == nullptr) {
            char text[VD3D12_ERROR_MESSAGE_BYTES] = {};
            if (errors != nullptr && errors->GetBufferPointer() != nullptr) {
                snprintf(text, sizeof(text), "HLSL compilation failed: %s",
                    static_cast<const char*>(errors->GetBufferPointer()));
            } else {
                snprintf(text, sizeof(text), "HLSL compilation failed (HRESULT 0x%08X)",
                    static_cast<unsigned>(static_cast<uint32_t>(hr)));
            }
            release_com(errors);
            free(copy);
            set_error(VD3D12_SHADER_INVALID, hr, text);
            return 0;
        }
        release_com(errors);
        free(copy);
        copy = malloc(static_cast<size_t>(code->GetBufferSize()));
        if (copy == nullptr) {
            code->Release();
            set_error(VD3D12_OUT_OF_MEMORY, S_OK, "cannot allocate compiled shader storage");
            return 0;
        }
        memcpy(copy, code->GetBufferPointer(), code->GetBufferSize());
        size = static_cast<uint64_t>(code->GetBufferSize());
        code->Release();
    }
    Vd3d12Shader* shader = new (std::nothrow) Vd3d12Shader();
    if (shader == nullptr) {
        free(copy);
        set_error(VD3D12_OUT_OF_MEMORY, S_OK, "cannot allocate the shader wrapper");
        return 0;
    }
    memset(shader, 0, sizeof(*shader));
    shader->header.magic = kObjectMagic;
    shader->header.kind = kObjectShader;
    shader->bytes = copy;
    shader->size = size;
    shader->kind = kind;
    return reinterpret_cast<Vd3d12Handle>(shader);
}

VD3D12_API uint64_t vd3d12_shader_bytecode_size(Vd3d12Handle shaderHandle) {
    clear_error();
    Vd3d12Shader* shader = shader_from(shaderHandle);
    return shader != nullptr ? shader->size : 0;
}

VD3D12_API Vd3d12Result vd3d12_shader_bytecode_copy(Vd3d12Handle shaderHandle, void* outBytes,
    uint64_t capacity, uint64_t* outSize) {
    clear_error();
    Vd3d12Shader* shader = shader_from(shaderHandle);
    if (shader == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    if (outSize != nullptr) {
        *outSize = shader->size;
    }
    if (outBytes == nullptr || capacity < shader->size) {
        return fail_message(VD3D12_LIMIT_EXCEEDED, "shader bytecode output buffer is too small");
    }
    memcpy(outBytes, shader->bytes, static_cast<size_t>(shader->size));
    return VD3D12_OK;
}

VD3D12_API void vd3d12_shader_destroy(Vd3d12Handle shaderHandle) {
    clear_error();
    Vd3d12Shader* shader = shader_from(shaderHandle);
    if (shader == nullptr) {
        return;
    }
    free(shader->bytes);
    delete shader;
}

VD3D12_API Vd3d12Handle vd3d12_create_graphics_pipeline(Vd3d12Handle deviceHandle,
    Vd3d12Handle rootSignatureHandle, Vd3d12Handle vertexShaderHandle,
    Vd3d12Handle pixelShaderHandle, const Vd3d12InputElement* inputElements,
    uint32_t inputElementCount, const uint32_t* renderTargetFormats, uint32_t renderTargetCount,
    uint32_t depthStencilFormat, uint32_t sampleCount, uint32_t sampleQuality,
    uint32_t primitiveTopologyType, uint32_t flags, const Vd3d12RasterizerState* rasterizer,
    const Vd3d12DepthStencilState* depthStencil, const Vd3d12BlendState* blends,
    uint32_t blendCount) {
    clear_error();
    Vd3d12Device* device = device_from(deviceHandle);
    if (device == nullptr) {
        return 0;
    }
    Vd3d12RootSignature* root = root_signature_from(rootSignatureHandle);
    if (root == nullptr) {
        return 0;
    }
    Vd3d12Shader* vertexShader = shader_from(vertexShaderHandle);
    if (vertexShader == nullptr) {
        return 0;
    }
    Vd3d12Shader* pixelShader = nullptr;
    if (pixelShaderHandle != 0) {
        pixelShader = shader_from(pixelShaderHandle);
        if (pixelShader == nullptr) {
            return 0;
        }
    }
    if (renderTargetCount > VD3D12_MAX_COLOR_ATTACHMENTS) {
        set_error(VD3D12_LIMIT_EXCEEDED, S_OK, "graphics pipeline has more than 8 render targets");
        return 0;
    }
    if (inputElementCount > VD3D12_MAX_INPUT_ELEMENTS) {
        set_error(VD3D12_LIMIT_EXCEEDED, S_OK, "graphics pipeline has more than 32 input elements");
        return 0;
    }
    if (inputElementCount > 0 && inputElements == nullptr) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK, "input element array is null");
        return 0;
    }
    if (renderTargetCount > 0 && renderTargetFormats == nullptr) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK, "render target format array is null");
        return 0;
    }
    if (renderTargetCount == 0 && depthStencilFormat == 0) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK,
            "graphics pipeline needs at least one render target or a depth/stencil format");
        return 0;
    }
    if (!is_supported_sample_count(sampleCount)) {
        set_error(VD3D12_UNSUPPORTED_FEATURE, S_OK, "pipeline sample count must be 1, 2, 4 or 8");
        return 0;
    }
    if (primitiveTopologyType < 1 || primitiveTopologyType > 4) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK, "invalid primitive topology type");
        return 0;
    }
    if (flags != 0) {
        set_error(VD3D12_UNSUPPORTED_FEATURE, S_OK, "graphics pipeline flags are not exposed");
        return 0;
    }
    D3D12_INPUT_ELEMENT_DESC nativeInputs[VD3D12_MAX_INPUT_ELEMENTS] = {};
    for (uint32_t index = 0; index < inputElementCount; index += 1) {
        const Vd3d12InputElement& source = inputElements[index];
        const size_t semanticLength = bounded_text_length(source.semanticName, 128);
        if (semanticLength == 0 || semanticLength >= 128) {
            set_error(VD3D12_INVALID_ARGUMENT, S_OK, "input semantic name is missing or too long");
            return 0;
        }
        if (source.format == 0 || source.inputSlot >= VD3D12_MAX_VERTEX_BUFFERS) {
            set_error(VD3D12_INVALID_ARGUMENT, S_OK, "input element format or slot is invalid");
            return 0;
        }
        if (source.inputSlotClass > 1) {
            set_error(VD3D12_INVALID_ARGUMENT, S_OK, "input element class is invalid");
            return 0;
        }
        nativeInputs[index].SemanticName = source.semanticName;
        nativeInputs[index].SemanticIndex = source.semanticIndex;
        nativeInputs[index].Format = static_cast<DXGI_FORMAT>(source.format);
        nativeInputs[index].InputSlot = source.inputSlot;
        nativeInputs[index].AlignedByteOffset = source.alignedByteOffset;
        nativeInputs[index].InputSlotClass = static_cast<D3D12_INPUT_CLASSIFICATION>(
            source.inputSlotClass);
        nativeInputs[index].InstanceDataStepRate = source.instanceDataStepRate;
    }
    D3D12_GRAPHICS_PIPELINE_STATE_DESC desc = {};
    desc.pRootSignature = root->rootSignature;
    desc.VS.pShaderBytecode = vertexShader->bytes;
    desc.VS.BytecodeLength = static_cast<SIZE_T>(vertexShader->size);
    if (pixelShader != nullptr) {
        desc.PS.pShaderBytecode = pixelShader->bytes;
        desc.PS.BytecodeLength = static_cast<SIZE_T>(pixelShader->size);
    }
    desc.BlendState.AlphaToCoverageEnable = FALSE;
    desc.BlendState.IndependentBlendEnable = FALSE;
    for (uint32_t index = 0; index < VD3D12_MAX_COLOR_ATTACHMENTS; index += 1) {
        desc.BlendState.RenderTarget[index].BlendEnable = FALSE;
        desc.BlendState.RenderTarget[index].LogicOpEnable = FALSE;
        desc.BlendState.RenderTarget[index].SrcBlend = D3D12_BLEND_ONE;
        desc.BlendState.RenderTarget[index].DestBlend = D3D12_BLEND_ZERO;
        desc.BlendState.RenderTarget[index].BlendOp = D3D12_BLEND_OP_ADD;
        desc.BlendState.RenderTarget[index].SrcBlendAlpha = D3D12_BLEND_ONE;
        desc.BlendState.RenderTarget[index].DestBlendAlpha = D3D12_BLEND_ZERO;
        desc.BlendState.RenderTarget[index].BlendOpAlpha = D3D12_BLEND_OP_ADD;
        desc.BlendState.RenderTarget[index].LogicOp = D3D12_LOGIC_OP_NOOP;
        desc.BlendState.RenderTarget[index].RenderTargetWriteMask =
            static_cast<UINT8>(D3D12_COLOR_WRITE_ENABLE_ALL);
    }
    if (blends != nullptr && blendCount > 0) {
        const uint32_t active = blendCount < renderTargetCount ? blendCount : renderTargetCount;
        for (uint32_t index = 0; index < active; index += 1) {
            D3D12_RENDER_TARGET_BLEND_DESC& target = desc.BlendState.RenderTarget[index];
            target.BlendEnable = blends[index].blendEnable != 0 ? TRUE : FALSE;
            target.SrcBlend = static_cast<D3D12_BLEND>(blends[index].srcBlend);
            target.DestBlend = static_cast<D3D12_BLEND>(blends[index].destBlend);
            target.BlendOp = static_cast<D3D12_BLEND_OP>(blends[index].blendOp);
            target.SrcBlendAlpha = static_cast<D3D12_BLEND>(blends[index].srcBlendAlpha);
            target.DestBlendAlpha = static_cast<D3D12_BLEND>(blends[index].destBlendAlpha);
            target.BlendOpAlpha = static_cast<D3D12_BLEND_OP>(blends[index].blendOpAlpha);
            target.RenderTargetWriteMask = static_cast<UINT8>(blends[index].renderTargetWriteMask);
        }
    }
    desc.SampleMask = UINT_MAX;
    desc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    desc.RasterizerState.CullMode = D3D12_CULL_MODE_BACK;
    desc.RasterizerState.FrontCounterClockwise = FALSE;
    desc.RasterizerState.DepthBias = 0;
    desc.RasterizerState.DepthBiasClamp = 0.0f;
    desc.RasterizerState.SlopeScaledDepthBias = 0.0f;
    desc.RasterizerState.DepthClipEnable = TRUE;
    desc.RasterizerState.MultisampleEnable = FALSE;
    desc.RasterizerState.AntialiasedLineEnable = FALSE;
    desc.RasterizerState.ForcedSampleCount = 0;
    desc.RasterizerState.ConservativeRaster = D3D12_CONSERVATIVE_RASTERIZATION_MODE_OFF;
    if (rasterizer != nullptr) {
        desc.RasterizerState.FillMode = static_cast<D3D12_FILL_MODE>(rasterizer->fillMode);
        desc.RasterizerState.CullMode = static_cast<D3D12_CULL_MODE>(rasterizer->cullMode);
        desc.RasterizerState.FrontCounterClockwise = rasterizer->frontCounterClockwise != 0 ? TRUE : FALSE;
        desc.RasterizerState.DepthBias = static_cast<INT>(rasterizer->depthBias);
        desc.RasterizerState.DepthBiasClamp = rasterizer->depthBiasClamp;
        desc.RasterizerState.SlopeScaledDepthBias = rasterizer->slopeScaledDepthBias;
        desc.RasterizerState.DepthClipEnable = rasterizer->depthClipEnable != 0 ? TRUE : FALSE;
        desc.RasterizerState.MultisampleEnable = rasterizer->multisampleEnable != 0 ? TRUE : FALSE;
        desc.RasterizerState.AntialiasedLineEnable = rasterizer->antialiasedLineEnable != 0 ? TRUE : FALSE;
        desc.RasterizerState.ForcedSampleCount = rasterizer->forcedSampleCount;
        desc.RasterizerState.ConservativeRaster =
            static_cast<D3D12_CONSERVATIVE_RASTERIZATION_MODE>(rasterizer->conservativeRaster);
    }
    desc.DepthStencilState.DepthEnable = TRUE;
    desc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
    desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS;
    desc.DepthStencilState.StencilEnable = FALSE;
    desc.DepthStencilState.StencilReadMask =
        static_cast<UINT8>(D3D12_DEFAULT_STENCIL_READ_MASK);
    desc.DepthStencilState.StencilWriteMask =
        static_cast<UINT8>(D3D12_DEFAULT_STENCIL_WRITE_MASK);
    desc.DepthStencilState.FrontFace.StencilFailOp = D3D12_STENCIL_OP_KEEP;
    desc.DepthStencilState.FrontFace.StencilDepthFailOp = D3D12_STENCIL_OP_KEEP;
    desc.DepthStencilState.FrontFace.StencilPassOp = D3D12_STENCIL_OP_KEEP;
    desc.DepthStencilState.FrontFace.StencilFunc = D3D12_COMPARISON_FUNC_ALWAYS;
    desc.DepthStencilState.BackFace = desc.DepthStencilState.FrontFace;
    if (depthStencil != nullptr) {
        desc.DepthStencilState.DepthEnable = depthStencil->depthEnable != 0 ? TRUE : FALSE;
        desc.DepthStencilState.DepthWriteMask =
            static_cast<D3D12_DEPTH_WRITE_MASK>(depthStencil->depthWriteMask);
        desc.DepthStencilState.DepthFunc =
            static_cast<D3D12_COMPARISON_FUNC>(depthStencil->depthFunc);
        desc.DepthStencilState.StencilEnable = depthStencil->stencilEnable != 0 ? TRUE : FALSE;
        desc.DepthStencilState.StencilReadMask = static_cast<UINT8>(depthStencil->stencilReadMask);
        desc.DepthStencilState.StencilWriteMask = static_cast<UINT8>(depthStencil->stencilWriteMask);
        desc.DepthStencilState.FrontFace.StencilFailOp =
            static_cast<D3D12_STENCIL_OP>(depthStencil->frontFaceStencilFailOp);
        desc.DepthStencilState.FrontFace.StencilDepthFailOp =
            static_cast<D3D12_STENCIL_OP>(depthStencil->frontFaceStencilDepthFailOp);
        desc.DepthStencilState.FrontFace.StencilPassOp =
            static_cast<D3D12_STENCIL_OP>(depthStencil->frontFaceStencilPassOp);
        desc.DepthStencilState.FrontFace.StencilFunc =
            static_cast<D3D12_COMPARISON_FUNC>(depthStencil->frontFaceStencilFunc);
        desc.DepthStencilState.BackFace.StencilFailOp =
            static_cast<D3D12_STENCIL_OP>(depthStencil->backFaceStencilFailOp);
        desc.DepthStencilState.BackFace.StencilDepthFailOp =
            static_cast<D3D12_STENCIL_OP>(depthStencil->backFaceStencilDepthFailOp);
        desc.DepthStencilState.BackFace.StencilPassOp =
            static_cast<D3D12_STENCIL_OP>(depthStencil->backFaceStencilPassOp);
        desc.DepthStencilState.BackFace.StencilFunc =
            static_cast<D3D12_COMPARISON_FUNC>(depthStencil->backFaceStencilFunc);
    }
    desc.InputLayout.pInputElementDescs = inputElementCount > 0 ? nativeInputs : nullptr;
    desc.InputLayout.NumElements = inputElementCount;
    desc.IBStripCutValue = D3D12_INDEX_BUFFER_STRIP_CUT_VALUE_DISABLED;
    desc.PrimitiveTopologyType =
        static_cast<D3D12_PRIMITIVE_TOPOLOGY_TYPE>(primitiveTopologyType);
    desc.NumRenderTargets = renderTargetCount;
    for (uint32_t index = 0; index < renderTargetCount; index += 1) {
        desc.RTVFormats[index] = static_cast<DXGI_FORMAT>(renderTargetFormats[index]);
    }
    desc.DSVFormat = depthStencilFormat == 0
        ? DXGI_FORMAT_UNKNOWN
        : static_cast<DXGI_FORMAT>(depthStencilFormat);
    desc.SampleDesc.Count = sampleCount;
    desc.SampleDesc.Quality = sampleQuality;
    desc.NodeMask = 0;
    desc.CachedPSO.pCachedBlob = nullptr;
    desc.CachedPSO.CachedBlobSizeInBytes = 0;
    desc.Flags = D3D12_PIPELINE_STATE_FLAG_NONE;
    ID3D12PipelineState* pipeline = nullptr;
    const HRESULT hr = device->device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&pipeline));
    if (FAILED(hr) || pipeline == nullptr) {
        set_error(VD3D12_PIPELINE_INVALID, hr,
            "CreateGraphicsPipelineState failed; inspect the D3D12 debug layer");
        return 0;
    }
    Vd3d12Pipeline* wrapper = new (std::nothrow) Vd3d12Pipeline();
    if (wrapper == nullptr) {
        pipeline->Release();
        set_error(VD3D12_OUT_OF_MEMORY, S_OK, "cannot allocate the pipeline wrapper");
        return 0;
    }
    memset(wrapper, 0, sizeof(*wrapper));
    wrapper->header.magic = kObjectMagic;
    wrapper->header.kind = kObjectPipeline;
    wrapper->pipeline = pipeline;
    wrapper->rootSignature = root->rootSignature;
    wrapper->compute = false;
    return reinterpret_cast<Vd3d12Handle>(wrapper);
}

VD3D12_API Vd3d12Handle vd3d12_create_compute_pipeline(Vd3d12Handle deviceHandle,
    Vd3d12Handle rootSignatureHandle, Vd3d12Handle computeShaderHandle) {
    clear_error();
    Vd3d12Device* device = device_from(deviceHandle);
    if (device == nullptr) {
        return 0;
    }
    Vd3d12RootSignature* root = root_signature_from(rootSignatureHandle);
    if (root == nullptr) {
        return 0;
    }
    Vd3d12Shader* shader = shader_from(computeShaderHandle);
    if (shader == nullptr) {
        return 0;
    }
    D3D12_COMPUTE_PIPELINE_STATE_DESC desc = {};
    desc.pRootSignature = root->rootSignature;
    desc.CS.pShaderBytecode = shader->bytes;
    desc.CS.BytecodeLength = static_cast<SIZE_T>(shader->size);
    desc.NodeMask = 0;
    desc.CachedPSO.pCachedBlob = nullptr;
    desc.CachedPSO.CachedBlobSizeInBytes = 0;
    desc.Flags = D3D12_PIPELINE_STATE_FLAG_NONE;
    ID3D12PipelineState* pipeline = nullptr;
    const HRESULT hr = device->device->CreateComputePipelineState(&desc, IID_PPV_ARGS(&pipeline));
    if (FAILED(hr) || pipeline == nullptr) {
        set_error(VD3D12_PIPELINE_INVALID, hr,
            "CreateComputePipelineState failed; inspect the D3D12 debug layer");
        return 0;
    }
    Vd3d12Pipeline* wrapper = new (std::nothrow) Vd3d12Pipeline();
    if (wrapper == nullptr) {
        pipeline->Release();
        set_error(VD3D12_OUT_OF_MEMORY, S_OK, "cannot allocate the pipeline wrapper");
        return 0;
    }
    memset(wrapper, 0, sizeof(*wrapper));
    wrapper->header.magic = kObjectMagic;
    wrapper->header.kind = kObjectPipeline;
    wrapper->pipeline = pipeline;
    wrapper->rootSignature = root->rootSignature;
    wrapper->compute = true;
    return reinterpret_cast<Vd3d12Handle>(wrapper);
}

VD3D12_API void vd3d12_pipeline_destroy(Vd3d12Handle pipelineHandle) {
    clear_error();
    Vd3d12Pipeline* pipeline = pipeline_from(pipelineHandle);
    if (pipeline == nullptr) {
        return;
    }
    release_com(pipeline->pipeline);
    delete pipeline;
}

VD3D12_API Vd3d12Handle vd3d12_create_command_signature(Vd3d12Handle deviceHandle,
    Vd3d12Handle rootSignatureHandle, uint32_t kind, uint32_t byteStride) {
    clear_error();
    Vd3d12Device* device = device_from(deviceHandle);
    if (device == nullptr) {
        return 0;
    }
    Vd3d12RootSignature* root = nullptr;
    if (rootSignatureHandle != 0) {
        root = root_signature_from(rootSignatureHandle);
        if (root == nullptr) {
            return 0;
        }
    }
    if (kind > VD3D12_INDIRECT_DISPATCH) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK, "unknown indirect command kind");
        return 0;
    }
    if (byteStride == 0 || (byteStride % 4) != 0 || byteStride > 4096) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK,
            "indirect command stride must be a nonzero multiple of four up to 4096");
        return 0;
    }
    D3D12_INDIRECT_ARGUMENT_DESC argument = {};
    switch (kind) {
    case VD3D12_INDIRECT_DRAW:
        argument.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DRAW;
        break;
    case VD3D12_INDIRECT_DRAW_INDEXED:
        argument.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED;
        break;
    case VD3D12_INDIRECT_DISPATCH:
    default:
        argument.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH;
        break;
    }
    D3D12_COMMAND_SIGNATURE_DESC desc = {};
    desc.NodeMask = 0;
    desc.NumArgumentDescs = 1;
    desc.pArgumentDescs = &argument;
    desc.ByteStride = byteStride;
    ID3D12CommandSignature* signature = nullptr;
    const HRESULT hr = device->device->CreateCommandSignature(&desc,
        root != nullptr ? root->rootSignature : nullptr, IID_PPV_ARGS(&signature));
    if (FAILED(hr) || signature == nullptr) {
        fail_hresult("CreateCommandSignature", hr, device->device);
        return 0;
    }
    Vd3d12CommandSignature* wrapper = new (std::nothrow) Vd3d12CommandSignature();
    if (wrapper == nullptr) {
        signature->Release();
        set_error(VD3D12_OUT_OF_MEMORY, S_OK, "cannot allocate the command signature wrapper");
        return 0;
    }
    memset(wrapper, 0, sizeof(*wrapper));
    wrapper->header.magic = kObjectMagic;
    wrapper->header.kind = kObjectCommandSignature;
    wrapper->signature = signature;
    wrapper->kind = kind;
    wrapper->stride = byteStride;
    return reinterpret_cast<Vd3d12Handle>(wrapper);
}

VD3D12_API void vd3d12_command_signature_destroy(Vd3d12Handle signatureHandle) {
    clear_error();
    Vd3d12CommandSignature* signature = command_signature_from(signatureHandle);
    if (signature == nullptr) {
        return;
    }
    release_com(signature->signature);
    delete signature;
}

VD3D12_API Vd3d12Handle vd3d12_create_command_allocator(Vd3d12Handle deviceHandle,
    uint32_t type) {
    clear_error();
    Vd3d12Device* device = device_from(deviceHandle);
    if (device == nullptr) {
        return 0;
    }
    if (type > VD3D12_COMMAND_LIST_COPY) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK, "unknown command allocator type");
        return 0;
    }
    ID3D12CommandAllocator* allocator = nullptr;
    const HRESULT hr = device->device->CreateCommandAllocator(
        static_cast<D3D12_COMMAND_LIST_TYPE>(type), IID_PPV_ARGS(&allocator));
    if (FAILED(hr) || allocator == nullptr) {
        fail_hresult("CreateCommandAllocator", hr, device->device);
        return 0;
    }
    Vd3d12CommandAllocator* wrapper = new (std::nothrow) Vd3d12CommandAllocator();
    if (wrapper == nullptr) {
        allocator->Release();
        set_error(VD3D12_OUT_OF_MEMORY, S_OK, "cannot allocate the command allocator wrapper");
        return 0;
    }
    memset(wrapper, 0, sizeof(*wrapper));
    wrapper->header.magic = kObjectMagic;
    wrapper->header.kind = kObjectCommandAllocator;
    wrapper->allocator = allocator;
    wrapper->type = type;
    return reinterpret_cast<Vd3d12Handle>(wrapper);
}

VD3D12_API Vd3d12Handle vd3d12_create_command_list(Vd3d12Handle deviceHandle, uint32_t type,
    Vd3d12Handle allocatorHandle, Vd3d12Handle initialPipelineHandle) {
    clear_error();
    Vd3d12Device* device = device_from(deviceHandle);
    if (device == nullptr) {
        return 0;
    }
    Vd3d12CommandAllocator* allocator = command_allocator_from(allocatorHandle);
    if (allocator == nullptr) {
        return 0;
    }
    if (type > VD3D12_COMMAND_LIST_COPY || allocator->type != type) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK, "command list and allocator types must match");
        return 0;
    }
    ID3D12PipelineState* initialPipeline = nullptr;
    if (initialPipelineHandle != 0) {
        Vd3d12Pipeline* pipeline = pipeline_from(initialPipelineHandle);
        if (pipeline == nullptr) {
            return 0;
        }
        if (type == VD3D12_COMMAND_LIST_COPY) {
            set_error(VD3D12_INVALID_ARGUMENT, S_OK, "copy command lists cannot start with a pipeline");
            return 0;
        }
        if (type == VD3D12_COMMAND_LIST_COMPUTE && !pipeline->compute) {
            set_error(VD3D12_INVALID_ARGUMENT, S_OK,
                "compute command lists require a compute pipeline");
            return 0;
        }
        initialPipeline = pipeline->pipeline;
    }
    ID3D12GraphicsCommandList* list = nullptr;
    const HRESULT hr = device->device->CreateCommandList(0,
        static_cast<D3D12_COMMAND_LIST_TYPE>(type), allocator->allocator, initialPipeline,
        IID_PPV_ARGS(&list));
    if (FAILED(hr) || list == nullptr) {
        fail_hresult("CreateCommandList", hr, device->device);
        return 0;
    }
    Vd3d12CommandList* wrapper = new (std::nothrow) Vd3d12CommandList();
    if (wrapper == nullptr) {
        list->Release();
        set_error(VD3D12_OUT_OF_MEMORY, S_OK, "cannot allocate the command list wrapper");
        return 0;
    }
    memset(wrapper, 0, sizeof(*wrapper));
    wrapper->header.magic = kObjectMagic;
    wrapper->header.kind = kObjectCommandList;
    wrapper->list = list;
    wrapper->type = type;
    wrapper->open = true;
    return reinterpret_cast<Vd3d12Handle>(wrapper);
}

VD3D12_API Vd3d12Result vd3d12_command_list_reset(Vd3d12Handle commandListHandle,
    Vd3d12Handle allocatorHandle, Vd3d12Handle pipelineHandle) {
    clear_error();
    Vd3d12CommandList* list = command_list_from(commandListHandle);
    if (list == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    Vd3d12CommandAllocator* allocator = command_allocator_from(allocatorHandle);
    if (allocator == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    if (allocator->type != list->type) {
        return fail_message(VD3D12_INVALID_ARGUMENT,
            "command list and allocator types must match");
    }
    ID3D12PipelineState* pipeline = nullptr;
    if (pipelineHandle != 0) {
        Vd3d12Pipeline* wrapper = pipeline_from(pipelineHandle);
        if (wrapper == nullptr) {
            return VD3D12_INVALID_ARGUMENT;
        }
        if (list->type == VD3D12_COMMAND_LIST_COPY) {
            return fail_message(VD3D12_INVALID_ARGUMENT,
                "copy command lists cannot reset with a pipeline");
        }
        if (list->type == VD3D12_COMMAND_LIST_COMPUTE && !wrapper->compute) {
            return fail_message(VD3D12_INVALID_ARGUMENT,
                "compute command lists require a compute pipeline");
        }
        pipeline = wrapper->pipeline;
    }
    const HRESULT hr = list->list->Reset(allocator->allocator, pipeline);
    if (FAILED(hr)) {
        return fail_hresult("ID3D12GraphicsCommandList::Reset", hr, nullptr);
    }
    list->open = true;
    list->graphicsRoot = nullptr;
    list->computeRoot = nullptr;
    return VD3D12_OK;
}

VD3D12_API Vd3d12Result vd3d12_command_list_close(Vd3d12Handle commandListHandle) {
    clear_error();
    Vd3d12CommandList* list = command_list_from(commandListHandle);
    if (list == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    if (!list->open) {
        return fail_message(VD3D12_INVALID_STATE, "command list is already closed");
    }
    const HRESULT hr = list->list->Close();
    if (FAILED(hr)) {
        return fail_hresult("ID3D12GraphicsCommandList::Close", hr, nullptr);
    }
    list->open = false;
    return VD3D12_OK;
}

VD3D12_API void vd3d12_command_allocator_destroy(Vd3d12Handle allocatorHandle) {
    clear_error();
    Vd3d12CommandAllocator* allocator = command_allocator_from(allocatorHandle);
    if (allocator == nullptr) {
        return;
    }
    release_com(allocator->allocator);
    delete allocator;
}

VD3D12_API void vd3d12_command_list_destroy(Vd3d12Handle commandListHandle) {
    clear_error();
    Vd3d12CommandList* list = command_list_from(commandListHandle);
    if (list == nullptr) {
        return;
    }
    release_com(list->list);
    delete list;
}

static bool require_open_list(Vd3d12CommandList* list) {
    if (list == nullptr) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK, "null command list");
        return false;
    }
    if (!list->open) {
        set_error(VD3D12_INVALID_STATE, S_OK, "command list is closed");
        return false;
    }
    return true;
}

VD3D12_API Vd3d12Result vd3d12_cmd_set_pipeline(Vd3d12Handle commandListHandle,
    Vd3d12Handle pipelineHandle) {
    clear_error();
    Vd3d12CommandList* list = command_list_from(commandListHandle);
    if (!require_open_list(list)) {
        return VD3D12_INVALID_STATE;
    }
    Vd3d12Pipeline* pipeline = pipeline_from(pipelineHandle);
    if (pipeline == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    if (list->type == VD3D12_COMMAND_LIST_COPY) {
        return fail_message(VD3D12_INVALID_STATE, "copy command lists have no pipeline state");
    }
    if (list->type == VD3D12_COMMAND_LIST_COMPUTE && !pipeline->compute) {
        return fail_message(VD3D12_INVALID_ARGUMENT,
            "compute command lists require a compute pipeline");
    }
    list->list->SetPipelineState(pipeline->pipeline);
    return VD3D12_OK;
}

VD3D12_API Vd3d12Result vd3d12_cmd_set_descriptor_heaps(Vd3d12Handle commandListHandle,
    Vd3d12Handle srvHeapHandle, Vd3d12Handle samplerHeapHandle) {
    clear_error();
    Vd3d12CommandList* list = command_list_from(commandListHandle);
    if (!require_open_list(list)) {
        return VD3D12_INVALID_STATE;
    }
    ID3D12DescriptorHeap* heaps[2] = {};
    UINT count = 0;
    if (srvHeapHandle != 0) {
        Vd3d12DescriptorHeap* heap = descriptor_heap_from(srvHeapHandle);
        if (heap == nullptr) {
            return VD3D12_INVALID_ARGUMENT;
        }
        if (heap->type != D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV || !heap->shaderVisible) {
            return fail_message(VD3D12_INVALID_ARGUMENT,
                "the SRV heap must be a shader-visible CBV/SRV/UAV heap");
        }
        heaps[count] = heap->heap;
        count += 1;
    }
    if (samplerHeapHandle != 0) {
        Vd3d12DescriptorHeap* heap = descriptor_heap_from(samplerHeapHandle);
        if (heap == nullptr) {
            return VD3D12_INVALID_ARGUMENT;
        }
        if (heap->type != D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER || !heap->shaderVisible) {
            return fail_message(VD3D12_INVALID_ARGUMENT,
                "the sampler heap must be a shader-visible sampler heap");
        }
        heaps[count] = heap->heap;
        count += 1;
    }
    if (count > 0) {
        list->list->SetDescriptorHeaps(count, heaps);
    }
    return VD3D12_OK;
}

VD3D12_API Vd3d12Result vd3d12_cmd_set_graphics_root_signature(Vd3d12Handle commandListHandle,
    Vd3d12Handle rootSignatureHandle) {
    clear_error();
    Vd3d12CommandList* list = command_list_from(commandListHandle);
    if (!require_open_list(list)) {
        return VD3D12_INVALID_STATE;
    }
    Vd3d12RootSignature* root = root_signature_from(rootSignatureHandle);
    if (root == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    list->list->SetGraphicsRootSignature(root->rootSignature);
    list->graphicsRoot = root;
    return VD3D12_OK;
}

VD3D12_API Vd3d12Result vd3d12_cmd_set_compute_root_signature(Vd3d12Handle commandListHandle,
    Vd3d12Handle rootSignatureHandle) {
    clear_error();
    Vd3d12CommandList* list = command_list_from(commandListHandle);
    if (!require_open_list(list)) {
        return VD3D12_INVALID_STATE;
    }
    Vd3d12RootSignature* root = root_signature_from(rootSignatureHandle);
    if (root == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    list->list->SetComputeRootSignature(root->rootSignature);
    list->computeRoot = root;
    return VD3D12_OK;
}

static bool root_parameter_matches(Vd3d12RootSignature* root, uint32_t parameterIndex,
    int32_t expectedKind) {
    return root != nullptr && expectedKind >= 0 && expectedKind < 5
        && root->info.parameterIndex[expectedKind] >= 0
        && static_cast<uint32_t>(root->info.parameterIndex[expectedKind]) == parameterIndex;
}

static bool check_root_parameter(Vd3d12RootSignature* root, uint32_t parameterIndex,
    int32_t expectedKind) {
    if (root == nullptr) {
        set_error(VD3D12_INVALID_STATE, S_OK, "no root signature is bound");
        return false;
    }
    if (!root_parameter_matches(root, parameterIndex, expectedKind)) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK, "root parameter index does not match the layout");
        return false;
    }
    return true;
}

VD3D12_API Vd3d12Result vd3d12_cmd_set_graphics_root_constants(
    Vd3d12Handle commandListHandle, uint32_t parameterIndex, const void* data,
    uint32_t dwordCount) {
    clear_error();
    Vd3d12CommandList* list = command_list_from(commandListHandle);
    if (!require_open_list(list)) {
        return VD3D12_INVALID_STATE;
    }
    if (data == nullptr || dwordCount == 0
        || !check_root_parameter(list->graphicsRoot, parameterIndex,
            VD3D12_PARAMETER_CONSTANTS)) {
        return VD3D12_INVALID_ARGUMENT;
    }
    if (dwordCount > list->graphicsRoot->info.rootConstantsDwords) {
        return fail_message(VD3D12_LIMIT_EXCEEDED, "root constants exceed the declared DWORD count");
    }
    list->list->SetGraphicsRoot32BitConstants(parameterIndex, dwordCount, data, 0);
    return VD3D12_OK;
}

VD3D12_API Vd3d12Result vd3d12_cmd_set_compute_root_constants(
    Vd3d12Handle commandListHandle, uint32_t parameterIndex, const void* data,
    uint32_t dwordCount) {
    clear_error();
    Vd3d12CommandList* list = command_list_from(commandListHandle);
    if (!require_open_list(list)) {
        return VD3D12_INVALID_STATE;
    }
    if (data == nullptr || dwordCount == 0
        || !check_root_parameter(list->computeRoot, parameterIndex,
            VD3D12_PARAMETER_CONSTANTS)) {
        return VD3D12_INVALID_ARGUMENT;
    }
    if (dwordCount > list->computeRoot->info.rootConstantsDwords) {
        return fail_message(VD3D12_LIMIT_EXCEEDED, "root constants exceed the declared DWORD count");
    }
    list->list->SetComputeRoot32BitConstants(parameterIndex, dwordCount, data, 0);
    return VD3D12_OK;
}

VD3D12_API Vd3d12Result vd3d12_cmd_set_graphics_root_descriptor_table(
    Vd3d12Handle commandListHandle, uint32_t parameterIndex, uint64_t gpuHandle) {
    clear_error();
    Vd3d12CommandList* list = command_list_from(commandListHandle);
    if (!require_open_list(list)) {
        return VD3D12_INVALID_STATE;
    }
    if (gpuHandle == 0) {
        return fail_message(VD3D12_INVALID_ARGUMENT, "descriptor table GPU handle is null");
    }
    if (!root_parameter_matches(list->graphicsRoot, parameterIndex, VD3D12_PARAMETER_SRV_TABLE)
        && !root_parameter_matches(list->graphicsRoot, parameterIndex, VD3D12_PARAMETER_UAV_TABLE)
        && !root_parameter_matches(list->graphicsRoot, parameterIndex, VD3D12_PARAMETER_CBV_TABLE)
        && !root_parameter_matches(list->graphicsRoot, parameterIndex, VD3D12_PARAMETER_SAMPLER_TABLE)) {
        return fail_message(VD3D12_INVALID_ARGUMENT,
            "root parameter is not a descriptor table in the bound layout");
    }
    D3D12_GPU_DESCRIPTOR_HANDLE handle = {};
    handle.ptr = gpuHandle;
    list->list->SetGraphicsRootDescriptorTable(parameterIndex, handle);
    return VD3D12_OK;
}

VD3D12_API Vd3d12Result vd3d12_cmd_set_compute_root_descriptor_table(
    Vd3d12Handle commandListHandle, uint32_t parameterIndex, uint64_t gpuHandle) {
    clear_error();
    Vd3d12CommandList* list = command_list_from(commandListHandle);
    if (!require_open_list(list)) {
        return VD3D12_INVALID_STATE;
    }
    if (gpuHandle == 0) {
        return fail_message(VD3D12_INVALID_ARGUMENT, "descriptor table GPU handle is null");
    }
    if (!root_parameter_matches(list->computeRoot, parameterIndex, VD3D12_PARAMETER_SRV_TABLE)
        && !root_parameter_matches(list->computeRoot, parameterIndex, VD3D12_PARAMETER_UAV_TABLE)
        && !root_parameter_matches(list->computeRoot, parameterIndex, VD3D12_PARAMETER_CBV_TABLE)
        && !root_parameter_matches(list->computeRoot, parameterIndex, VD3D12_PARAMETER_SAMPLER_TABLE)) {
        return fail_message(VD3D12_INVALID_ARGUMENT,
            "root parameter is not a descriptor table in the bound layout");
    }
    D3D12_GPU_DESCRIPTOR_HANDLE handle = {};
    handle.ptr = gpuHandle;
    list->list->SetComputeRootDescriptorTable(parameterIndex, handle);
    return VD3D12_OK;
}

VD3D12_API Vd3d12Result vd3d12_cmd_set_graphics_root_cbv(Vd3d12Handle commandListHandle,
    uint32_t parameterIndex, uint64_t gpuAddress) {
    clear_error();
    (void)commandListHandle;
    (void)parameterIndex;
    (void)gpuAddress;
    return fail_message(VD3D12_UNSUPPORTED_FEATURE,
        "root CBV parameters are not exposed; bind constant buffers through the CBV descriptor table");
}

VD3D12_API Vd3d12Result vd3d12_cmd_set_compute_root_cbv(Vd3d12Handle commandListHandle,
    uint32_t parameterIndex, uint64_t gpuAddress) {
    clear_error();
    (void)commandListHandle;
    (void)parameterIndex;
    (void)gpuAddress;
    return fail_message(VD3D12_UNSUPPORTED_FEATURE,
        "root CBV parameters are not exposed; bind constant buffers through the CBV descriptor table");
}

VD3D12_API Vd3d12Result vd3d12_cmd_set_vertex_buffers(Vd3d12Handle commandListHandle,
    const Vd3d12VertexBufferView* views, uint32_t count, uint32_t firstSlot) {
    clear_error();
    Vd3d12CommandList* list = command_list_from(commandListHandle);
    if (!require_open_list(list)) {
        return VD3D12_INVALID_STATE;
    }
    if (count == 0 || views == nullptr || firstSlot + count > VD3D12_MAX_VERTEX_BUFFERS) {
        return fail_message(VD3D12_LIMIT_EXCEEDED, "vertex buffer range is invalid");
    }
    D3D12_VERTEX_BUFFER_VIEW nativeViews[VD3D12_MAX_VERTEX_BUFFERS] = {};
    for (uint32_t index = 0; index < count; index += 1) {
        Vd3d12Buffer* buffer = buffer_from(views[index].buffer);
        if (buffer == nullptr) {
            return VD3D12_INVALID_ARGUMENT;
        }
        uint64_t end = 0;
        if (views[index].size == 0 || views[index].stride == 0
            || !checked_add_u64(views[index].offset, views[index].size, &end)
            || end > buffer->size) {
            return fail_message(VD3D12_LIMIT_EXCEEDED, "vertex buffer view is out of bounds");
        }
        nativeViews[index].BufferLocation = buffer_address(buffer, views[index].offset);
        nativeViews[index].SizeInBytes = views[index].size;
        nativeViews[index].StrideInBytes = views[index].stride;
    }
    list->list->IASetVertexBuffers(firstSlot, count, nativeViews);
    return VD3D12_OK;
}

VD3D12_API Vd3d12Result vd3d12_cmd_set_index_buffer(Vd3d12Handle commandListHandle,
    Vd3d12Handle bufferHandle, uint64_t offset, uint32_t size, uint32_t format) {
    clear_error();
    Vd3d12CommandList* list = command_list_from(commandListHandle);
    if (!require_open_list(list)) {
        return VD3D12_INVALID_STATE;
    }
    Vd3d12Buffer* buffer = buffer_from(bufferHandle);
    if (buffer == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    uint64_t end = 0;
    if (size == 0 || format == 0 || !checked_add_u64(offset, size, &end) || end > buffer->size) {
        return fail_message(VD3D12_LIMIT_EXCEEDED, "index buffer view is out of bounds");
    }
    D3D12_INDEX_BUFFER_VIEW view = {};
    view.BufferLocation = buffer_address(buffer, offset);
    view.SizeInBytes = size;
    view.Format = static_cast<DXGI_FORMAT>(format);
    list->list->IASetIndexBuffer(&view);
    return VD3D12_OK;
}

VD3D12_API Vd3d12Result vd3d12_cmd_set_primitive_topology(Vd3d12Handle commandListHandle,
    uint32_t topology) {
    clear_error();
    Vd3d12CommandList* list = command_list_from(commandListHandle);
    if (!require_open_list(list)) {
        return VD3D12_INVALID_STATE;
    }
    if (topology == 0) {
        return fail_message(VD3D12_INVALID_ARGUMENT, "primitive topology is undefined");
    }
    list->list->IASetPrimitiveTopology(static_cast<D3D12_PRIMITIVE_TOPOLOGY>(topology));
    return VD3D12_OK;
}

VD3D12_API Vd3d12Result vd3d12_cmd_set_viewport(Vd3d12Handle commandListHandle, float x,
    float y, float width, float height, float minDepth, float maxDepth) {
    clear_error();
    Vd3d12CommandList* list = command_list_from(commandListHandle);
    if (!require_open_list(list)) {
        return VD3D12_INVALID_STATE;
    }
    if (width <= 0.0f || height <= 0.0f || minDepth < 0.0f || maxDepth > 1.0f
        || minDepth > maxDepth) {
        return fail_message(VD3D12_INVALID_ARGUMENT, "viewport is invalid");
    }
    D3D12_VIEWPORT viewport = {};
    viewport.TopLeftX = x;
    viewport.TopLeftY = y;
    viewport.Width = width;
    viewport.Height = height;
    viewport.MinDepth = minDepth;
    viewport.MaxDepth = maxDepth;
    list->list->RSSetViewports(1, &viewport);
    return VD3D12_OK;
}

VD3D12_API Vd3d12Result vd3d12_cmd_set_scissor(Vd3d12Handle commandListHandle, int32_t left,
    int32_t top, int32_t right, int32_t bottom) {
    clear_error();
    Vd3d12CommandList* list = command_list_from(commandListHandle);
    if (!require_open_list(list)) {
        return VD3D12_INVALID_STATE;
    }
    if (left < 0 || top < 0 || right <= left || bottom <= top) {
        return fail_message(VD3D12_INVALID_ARGUMENT, "scissor rectangle is invalid");
    }
    D3D12_RECT rect = {};
    rect.left = left;
    rect.top = top;
    rect.right = right;
    rect.bottom = bottom;
    list->list->RSSetScissorRects(1, &rect);
    return VD3D12_OK;
}

VD3D12_API Vd3d12Result vd3d12_cmd_set_stencil_reference(Vd3d12Handle commandListHandle,
    uint32_t value) {
    clear_error();
    Vd3d12CommandList* list = command_list_from(commandListHandle);
    if (!require_open_list(list)) {
        return VD3D12_INVALID_STATE;
    }
    list->list->OMSetStencilRef(value);
    return VD3D12_OK;
}

VD3D12_API Vd3d12Result vd3d12_cmd_begin_render_pass(Vd3d12Handle commandListHandle,
    const Vd3d12ColorAttachment* colors, uint32_t colorCount, uint64_t depthStencilView,
    uint32_t depthLoadOp, uint32_t depthStoreOp, uint32_t stencilLoadOp,
    uint32_t stencilStoreOp, float clearDepth, uint32_t clearStencil) {
    clear_error();
    Vd3d12CommandList* list = command_list_from(commandListHandle);
    if (!require_open_list(list)) {
        return VD3D12_INVALID_STATE;
    }
    if (colorCount > VD3D12_MAX_COLOR_ATTACHMENTS) {
        return fail_message(VD3D12_LIMIT_EXCEEDED, "render pass has more than 8 color attachments");
    }
    if (colorCount > 0 && colors == nullptr) {
        return fail_message(VD3D12_INVALID_ARGUMENT, "color attachment array is null");
    }
    if (colorCount == 0 && depthStencilView == 0) {
        return fail_message(VD3D12_INVALID_ARGUMENT, "render pass has no attachments");
    }
    D3D12_CPU_DESCRIPTOR_HANDLE renderTargets[VD3D12_MAX_COLOR_ATTACHMENTS] = {};
    for (uint32_t index = 0; index < colorCount; index += 1) {
        if (colors[index].rtv == 0) {
            return fail_message(VD3D12_INVALID_ARGUMENT, "color attachment RTV is null");
        }
        renderTargets[index].ptr = static_cast<SIZE_T>(colors[index].rtv);
    }
    D3D12_CPU_DESCRIPTOR_HANDLE depthHandle = {};
    D3D12_CPU_DESCRIPTOR_HANDLE* depthPointer = nullptr;
    if (depthStencilView != 0) {
        depthHandle.ptr = static_cast<SIZE_T>(depthStencilView);
        depthPointer = &depthHandle;
    }
    list->list->OMSetRenderTargets(colorCount, renderTargets, FALSE, depthPointer);
    for (uint32_t index = 0; index < colorCount; index += 1) {
        if (colors[index].loadOp == VD3D12_LOAD_CLEAR) {
            const FLOAT color[4] = {
                colors[index].clearColor[0], colors[index].clearColor[1],
                colors[index].clearColor[2], colors[index].clearColor[3]
            };
            list->list->ClearRenderTargetView(renderTargets[index], color, 0, nullptr);
        }
        /* VD3D12_STORE_DONT_CARE has no D3D12 equivalent on the legacy render
         * pass path; the attachment contents remain defined and the explicit
         * barriers still govern reuse. */
    }
    if (depthPointer != nullptr) {
        UINT clearFlags = 0;
        if (depthLoadOp == VD3D12_LOAD_CLEAR) {
            clearFlags |= D3D12_CLEAR_FLAG_DEPTH;
        }
        if (stencilLoadOp == VD3D12_LOAD_CLEAR) {
            clearFlags |= D3D12_CLEAR_FLAG_STENCIL;
        }
        if (clearFlags != 0) {
            list->list->ClearDepthStencilView(depthHandle,
                static_cast<D3D12_CLEAR_FLAGS>(clearFlags), clearDepth,
                static_cast<UINT8>(clearStencil), 0, nullptr);
        }
        /* Store operations are explicit no-ops on this path. */
        (void)depthStoreOp;
        (void)stencilStoreOp;
    }
    return VD3D12_OK;
}

VD3D12_API Vd3d12Result vd3d12_cmd_end_render_pass(Vd3d12Handle commandListHandle) {
    clear_error();
    Vd3d12CommandList* list = command_list_from(commandListHandle);
    if (!require_open_list(list)) {
        return VD3D12_INVALID_STATE;
    }
    list->list->OMSetRenderTargets(0, nullptr, FALSE, nullptr);
    return VD3D12_OK;
}

VD3D12_API Vd3d12Result vd3d12_cmd_barriers(Vd3d12Handle commandListHandle,
    const Vd3d12Barrier* barriers, uint32_t count) {
    clear_error();
    Vd3d12CommandList* list = command_list_from(commandListHandle);
    if (!require_open_list(list)) {
        return VD3D12_INVALID_STATE;
    }
    if (count == 0 || barriers == nullptr) {
        return fail_message(VD3D12_INVALID_ARGUMENT, "barrier batch is empty");
    }
    if (count > VD3D12_MAX_BARRIERS) {
        return fail_message(VD3D12_LIMIT_EXCEEDED, "barrier batch exceeds 64 entries");
    }
    D3D12_RESOURCE_BARRIER native[VD3D12_MAX_BARRIERS] = {};
    for (uint32_t index = 0; index < count; index += 1) {
        const Vd3d12Barrier& source = barriers[index];
        if (source.type > VD3D12_BARRIER_ALIASING) {
            return fail_message(VD3D12_INVALID_ARGUMENT, "unknown barrier type");
        }
        if (source.type == VD3D12_BARRIER_ALIASING) {
            if (source.resourceBefore == 0 || source.resourceAfter == 0) {
                return fail_message(VD3D12_INVALID_ARGUMENT,
                    "aliasing barrier requires both resources");
            }
            Vd3d12Buffer* beforeBuffer = nullptr;
            Vd3d12Texture* beforeTexture = nullptr;
            Vd3d12Buffer* afterBuffer = nullptr;
            Vd3d12Texture* afterTexture = nullptr;
            Vd3d12Handle before = source.resourceBefore;
            Vd3d12Handle after = source.resourceAfter;
            /* Handles are typed; inspect the header directly so a buffer and a
             * texture cannot be confused. */
            ObjectHeader* beforeHeader = reinterpret_cast<ObjectHeader*>(static_cast<uintptr_t>(before));
            ObjectHeader* afterHeader = reinterpret_cast<ObjectHeader*>(static_cast<uintptr_t>(after));
            if (beforeHeader == nullptr || beforeHeader->magic != kObjectMagic
                || afterHeader == nullptr || afterHeader->magic != kObjectMagic) {
                return fail_message(VD3D12_INVALID_ARGUMENT, "aliasing resource handle is invalid");
            }
            if (beforeHeader->kind == kObjectBuffer) {
                beforeBuffer = reinterpret_cast<Vd3d12Buffer*>(beforeHeader);
            } else if (beforeHeader->kind == kObjectTexture) {
                beforeTexture = reinterpret_cast<Vd3d12Texture*>(beforeHeader);
            } else {
                return fail_message(VD3D12_INVALID_ARGUMENT, "aliasing resource is not a buffer or texture");
            }
            if (afterHeader->kind == kObjectBuffer) {
                afterBuffer = reinterpret_cast<Vd3d12Buffer*>(afterHeader);
            } else if (afterHeader->kind == kObjectTexture) {
                afterTexture = reinterpret_cast<Vd3d12Texture*>(afterHeader);
            } else {
                return fail_message(VD3D12_INVALID_ARGUMENT, "aliasing resource is not a buffer or texture");
            }
            native[index].Type = D3D12_RESOURCE_BARRIER_TYPE_ALIASING;
            native[index].Flags = static_cast<D3D12_RESOURCE_BARRIER_FLAGS>(source.subresource);
            native[index].Aliasing.pResourceBefore = beforeBuffer != nullptr
                ? beforeBuffer->resource : beforeTexture->resource;
            native[index].Aliasing.pResourceAfter = afterBuffer != nullptr
                ? afterBuffer->resource : afterTexture->resource;
            continue;
        }
        if (source.resource == 0) {
            if (source.type == VD3D12_BARRIER_UAV) {
                native[index].Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
                native[index].UAV.pResource = nullptr;
                continue;
            }
            return fail_message(VD3D12_INVALID_ARGUMENT, "transition barrier resource is null");
        }
        ObjectHeader* header = reinterpret_cast<ObjectHeader*>(static_cast<uintptr_t>(source.resource));
        if (header == nullptr || header->magic != kObjectMagic) {
            return fail_message(VD3D12_INVALID_ARGUMENT, "barrier resource handle is invalid");
        }
        ID3D12Resource* resource = nullptr;
        if (header->kind == kObjectBuffer) {
            resource = reinterpret_cast<Vd3d12Buffer*>(header)->resource;
        } else if (header->kind == kObjectTexture) {
            resource = reinterpret_cast<Vd3d12Texture*>(header)->resource;
        } else {
            return fail_message(VD3D12_INVALID_ARGUMENT,
                "barrier resource is not a buffer or texture");
        }
        if (source.type == VD3D12_BARRIER_UAV) {
            native[index].Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
            native[index].Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
            native[index].UAV.pResource = resource;
        } else {
            native[index].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            native[index].Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
            native[index].Transition.pResource = resource;
            native[index].Transition.Subresource = source.subresource;
            native[index].Transition.StateBefore = static_cast<D3D12_RESOURCE_STATES>(source.before);
            native[index].Transition.StateAfter = static_cast<D3D12_RESOURCE_STATES>(source.after);
        }
    }
    list->list->ResourceBarrier(count, native);
    return VD3D12_OK;
}

VD3D12_API Vd3d12Result vd3d12_cmd_transition_buffer(Vd3d12Handle commandListHandle,
    Vd3d12Handle bufferHandle, uint32_t before, uint32_t after) {
    Vd3d12Barrier barrier = {};
    barrier.resource = bufferHandle;
    barrier.type = VD3D12_BARRIER_TRANSITION;
    barrier.subresource = 0;
    barrier.before = before;
    barrier.after = after;
    return vd3d12_cmd_barriers(commandListHandle, &barrier, 1);
}

VD3D12_API Vd3d12Result vd3d12_cmd_transition_texture(Vd3d12Handle commandListHandle,
    Vd3d12Handle textureHandle, uint32_t subresource, uint32_t before, uint32_t after) {
    Vd3d12Barrier barrier = {};
    barrier.resource = textureHandle;
    barrier.type = VD3D12_BARRIER_TRANSITION;
    barrier.subresource = subresource;
    barrier.before = before;
    barrier.after = after;
    return vd3d12_cmd_barriers(commandListHandle, &barrier, 1);
}

VD3D12_API Vd3d12Result vd3d12_cmd_clear_rtv(Vd3d12Handle commandListHandle, uint64_t rtv,
    float r, float g, float b, float a) {
    clear_error();
    Vd3d12CommandList* list = command_list_from(commandListHandle);
    if (!require_open_list(list)) {
        return VD3D12_INVALID_STATE;
    }
    if (rtv == 0) {
        return fail_message(VD3D12_INVALID_ARGUMENT, "RTV handle is null");
    }
    D3D12_CPU_DESCRIPTOR_HANDLE handle = {};
    handle.ptr = static_cast<SIZE_T>(rtv);
    const FLOAT color[4] = {r, g, b, a};
    list->list->ClearRenderTargetView(handle, color, 0, nullptr);
    return VD3D12_OK;
}

VD3D12_API Vd3d12Result vd3d12_cmd_clear_dsv(Vd3d12Handle commandListHandle, uint64_t dsv,
    float depth, uint32_t stencil) {
    clear_error();
    Vd3d12CommandList* list = command_list_from(commandListHandle);
    if (!require_open_list(list)) {
        return VD3D12_INVALID_STATE;
    }
    if (dsv == 0) {
        return fail_message(VD3D12_INVALID_ARGUMENT, "DSV handle is null");
    }
    D3D12_CPU_DESCRIPTOR_HANDLE handle = {};
    handle.ptr = static_cast<SIZE_T>(dsv);
    list->list->ClearDepthStencilView(handle, D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL,
        depth, static_cast<UINT8>(stencil), 0, nullptr);
    return VD3D12_OK;
}

VD3D12_API Vd3d12Result vd3d12_cmd_draw(Vd3d12Handle commandListHandle, uint32_t vertexCount,
    uint32_t instanceCount, uint32_t firstVertex, uint32_t firstInstance) {
    clear_error();
    Vd3d12CommandList* list = command_list_from(commandListHandle);
    if (!require_open_list(list)) {
        return VD3D12_INVALID_STATE;
    }
    list->list->DrawInstanced(vertexCount, instanceCount, firstVertex, firstInstance);
    return VD3D12_OK;
}

VD3D12_API Vd3d12Result vd3d12_cmd_draw_indexed(Vd3d12Handle commandListHandle,
    uint32_t indexCount, uint32_t instanceCount, uint32_t firstIndex, int32_t baseVertex,
    uint32_t firstInstance) {
    clear_error();
    Vd3d12CommandList* list = command_list_from(commandListHandle);
    if (!require_open_list(list)) {
        return VD3D12_INVALID_STATE;
    }
    list->list->DrawIndexedInstanced(indexCount, instanceCount, firstIndex, baseVertex,
        firstInstance);
    return VD3D12_OK;
}

VD3D12_API Vd3d12Result vd3d12_cmd_dispatch(Vd3d12Handle commandListHandle, uint32_t x,
    uint32_t y, uint32_t z) {
    clear_error();
    Vd3d12CommandList* list = command_list_from(commandListHandle);
    if (!require_open_list(list)) {
        return VD3D12_INVALID_STATE;
    }
    list->list->Dispatch(x, y, z);
    return VD3D12_OK;
}

VD3D12_API Vd3d12Result vd3d12_cmd_execute_indirect(Vd3d12Handle commandListHandle,
    Vd3d12Handle signatureHandle, uint32_t maxCommandCount, Vd3d12Handle argumentBufferHandle,
    uint64_t argumentOffset, Vd3d12Handle countBufferHandle, uint64_t countOffset) {
    clear_error();
    Vd3d12CommandList* list = command_list_from(commandListHandle);
    if (!require_open_list(list)) {
        return VD3D12_INVALID_STATE;
    }
    Vd3d12CommandSignature* signature = command_signature_from(signatureHandle);
    if (signature == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    Vd3d12Buffer* arguments = buffer_from(argumentBufferHandle);
    if (arguments == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    if ((argumentOffset % 4) != 0 || maxCommandCount == 0) {
        return fail_message(VD3D12_INVALID_ARGUMENT,
            "indirect arguments require a 4-byte aligned offset and nonzero count");
    }
    Vd3d12Buffer* counts = nullptr;
    if (countBufferHandle != 0) {
        counts = buffer_from(countBufferHandle);
        if (counts == nullptr) {
            return VD3D12_INVALID_ARGUMENT;
        }
        if ((countOffset % 4) != 0) {
            return fail_message(VD3D12_INVALID_ARGUMENT,
                "indirect count offset must be 4-byte aligned");
        }
    }
    list->list->ExecuteIndirect(signature->signature, maxCommandCount, arguments->resource,
        argumentOffset, counts != nullptr ? counts->resource : nullptr,
        counts != nullptr ? countOffset : 0);
    return VD3D12_OK;
}

static bool query_matches_heap(uint32_t heapType, uint32_t queryType) {
    if (queryType == VD3D12_QUERY_TIMESTAMP) {
        return heapType == VD3D12_QUERY_HEAP_TIMESTAMP;
    }
    if (queryType == VD3D12_QUERY_PIPELINE_STATISTICS) {
        return heapType == VD3D12_QUERY_HEAP_PIPELINE_STATISTICS;
    }
    if (queryType == VD3D12_QUERY_OCCLUSION || queryType == VD3D12_QUERY_BINARY_OCCLUSION) {
        return heapType == VD3D12_QUERY_HEAP_OCCLUSION
            || heapType == VD3D12_QUERY_HEAP_BINARY_OCCLUSION;
    }
    return false;
}

static bool validate_texture_copy(Vd3d12Texture* texture, uint32_t subresource) {
    if (texture == nullptr) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK, "texture handle is invalid");
        return false;
    }
    const uint32_t arraySize = texture->info.dimension == VD3D12_DIMENSION_3D
        ? 1u : texture->info.depthOrArraySize;
    const uint32_t total = texture->info.mipLevels * arraySize * 2u;
    if (subresource >= total) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK, "texture subresource is out of range");
        return false;
    }
    return true;
}

VD3D12_API Vd3d12Result vd3d12_cmd_copy_buffer(Vd3d12Handle commandListHandle,
    Vd3d12Handle destinationHandle, uint64_t destinationOffset, Vd3d12Handle sourceHandle,
    uint64_t sourceOffset, uint64_t size) {
    clear_error();
    Vd3d12CommandList* list = command_list_from(commandListHandle);
    if (!require_open_list(list)) {
        return VD3D12_INVALID_STATE;
    }
    Vd3d12Buffer* destination = buffer_from(destinationHandle);
    Vd3d12Buffer* source = buffer_from(sourceHandle);
    if (destination == nullptr || source == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    uint64_t destinationEnd = 0;
    uint64_t sourceEnd = 0;
    if (size == 0 || !checked_add_u64(destinationOffset, size, &destinationEnd)
        || !checked_add_u64(sourceOffset, size, &sourceEnd)
        || destinationEnd > destination->size || sourceEnd > source->size) {
        return fail_message(VD3D12_LIMIT_EXCEEDED, "buffer copy range is out of bounds");
    }
    list->list->CopyBufferRegion(destination->resource, destinationOffset, source->resource,
        sourceOffset, size);
    return VD3D12_OK;
}

VD3D12_API Vd3d12Result vd3d12_cmd_copy_buffer_to_texture(Vd3d12Handle commandListHandle,
    Vd3d12Handle destinationTextureHandle, uint32_t destinationSubresource,
    uint32_t destinationX, uint32_t destinationY, uint32_t destinationZ,
    Vd3d12Handle sourceBufferHandle, uint64_t sourceOffset, uint32_t bytesPerRow,
    uint32_t rowsPerImage, uint32_t width, uint32_t height, uint32_t depth) {
    clear_error();
    Vd3d12CommandList* list = command_list_from(commandListHandle);
    if (!require_open_list(list)) {
        return VD3D12_INVALID_STATE;
    }
    Vd3d12Texture* destination = texture_from(destinationTextureHandle);
    Vd3d12Buffer* source = buffer_from(sourceBufferHandle);
    if (destination == nullptr || source == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    if (!validate_texture_copy(destination, destinationSubresource)
        || width == 0 || height == 0 || depth == 0
        || bytesPerRow == 0 || (bytesPerRow % 256) != 0
        || (sourceOffset % 512) != 0 || rowsPerImage < height) {
        return fail_message(VD3D12_INVALID_ARGUMENT,
            "buffer-to-texture copy footprint or subresource is invalid");
    }
    const uint64_t required = static_cast<uint64_t>(bytesPerRow)
        * static_cast<uint64_t>(rowsPerImage) * static_cast<uint64_t>(depth);
    uint64_t end = 0;
    if (!checked_add_u64(sourceOffset, required, &end) || end > source->size) {
        return fail_message(VD3D12_LIMIT_EXCEEDED, "texture copy source buffer is too small");
    }
    D3D12_TEXTURE_COPY_LOCATION destinationLocation = {};
    destinationLocation.pResource = destination->resource;
    destinationLocation.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    destinationLocation.SubresourceIndex = destinationSubresource;
    D3D12_TEXTURE_COPY_LOCATION sourceLocation = {};
    sourceLocation.pResource = source->resource;
    sourceLocation.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    sourceLocation.PlacedFootprint.Offset = sourceOffset;
    sourceLocation.PlacedFootprint.Footprint.Format =
        static_cast<DXGI_FORMAT>(destination->info.format);
    sourceLocation.PlacedFootprint.Footprint.Width = width;
    sourceLocation.PlacedFootprint.Footprint.Height = height;
    sourceLocation.PlacedFootprint.Footprint.Depth = depth;
    sourceLocation.PlacedFootprint.Footprint.RowPitch = bytesPerRow;
    list->list->CopyTextureRegion(&destinationLocation, destinationX, destinationY,
        destinationZ, &sourceLocation, nullptr);
    return VD3D12_OK;
}

VD3D12_API Vd3d12Result vd3d12_cmd_copy_texture_to_buffer(Vd3d12Handle commandListHandle,
    Vd3d12Handle sourceTextureHandle, uint32_t sourceSubresource, uint32_t sourceX,
    uint32_t sourceY, uint32_t sourceZ, Vd3d12Handle destinationBufferHandle,
    uint64_t destinationOffset, uint32_t bytesPerRow, uint32_t rowsPerImage,
    uint32_t width, uint32_t height, uint32_t depth) {
    clear_error();
    Vd3d12CommandList* list = command_list_from(commandListHandle);
    if (!require_open_list(list)) {
        return VD3D12_INVALID_STATE;
    }
    Vd3d12Texture* source = texture_from(sourceTextureHandle);
    Vd3d12Buffer* destination = buffer_from(destinationBufferHandle);
    if (source == nullptr || destination == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    if (!validate_texture_copy(source, sourceSubresource)
        || width == 0 || height == 0 || depth == 0
        || bytesPerRow == 0 || (bytesPerRow % 256) != 0
        || (destinationOffset % 512) != 0 || rowsPerImage < height
        || sourceX > UINT32_MAX - width || sourceY > UINT32_MAX - height
        || sourceZ > UINT32_MAX - depth) {
        return fail_message(VD3D12_INVALID_ARGUMENT,
            "texture-to-buffer copy footprint or subresource is invalid");
    }
    const uint64_t required = static_cast<uint64_t>(bytesPerRow)
        * static_cast<uint64_t>(rowsPerImage) * static_cast<uint64_t>(depth);
    uint64_t end = 0;
    if (!checked_add_u64(destinationOffset, required, &end) || end > destination->size) {
        return fail_message(VD3D12_LIMIT_EXCEEDED, "texture copy destination buffer is too small");
    }
    D3D12_TEXTURE_COPY_LOCATION sourceLocation = {};
    sourceLocation.pResource = source->resource;
    sourceLocation.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    sourceLocation.SubresourceIndex = sourceSubresource;
    D3D12_TEXTURE_COPY_LOCATION destinationLocation = {};
    destinationLocation.pResource = destination->resource;
    destinationLocation.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    destinationLocation.PlacedFootprint.Offset = destinationOffset;
    destinationLocation.PlacedFootprint.Footprint.Format =
        static_cast<DXGI_FORMAT>(source->info.format);
    destinationLocation.PlacedFootprint.Footprint.Width = width;
    destinationLocation.PlacedFootprint.Footprint.Height = height;
    destinationLocation.PlacedFootprint.Footprint.Depth = depth;
    destinationLocation.PlacedFootprint.Footprint.RowPitch = bytesPerRow;
    D3D12_BOX box = {};
    box.left = sourceX;
    box.top = sourceY;
    box.front = sourceZ;
    box.right = sourceX + width;
    box.bottom = sourceY + height;
    box.back = sourceZ + depth;
    list->list->CopyTextureRegion(&destinationLocation, 0, 0, 0, &sourceLocation, &box);
    return VD3D12_OK;
}

VD3D12_API Vd3d12Result vd3d12_cmd_copy_texture(Vd3d12Handle commandListHandle,
    Vd3d12Handle destinationTextureHandle, uint32_t destinationSubresource,
    uint32_t destinationX, uint32_t destinationY, uint32_t destinationZ,
    Vd3d12Handle sourceTextureHandle, uint32_t sourceSubresource, uint32_t sourceX,
    uint32_t sourceY, uint32_t sourceZ, uint32_t width, uint32_t height, uint32_t depth) {
    clear_error();
    Vd3d12CommandList* list = command_list_from(commandListHandle);
    if (!require_open_list(list)) {
        return VD3D12_INVALID_STATE;
    }
    Vd3d12Texture* destination = texture_from(destinationTextureHandle);
    Vd3d12Texture* source = texture_from(sourceTextureHandle);
    if (destination == nullptr || source == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    if (!validate_texture_copy(destination, destinationSubresource)
        || !validate_texture_copy(source, sourceSubresource)
        || width == 0 || height == 0 || depth == 0
        || sourceX > UINT32_MAX - width || sourceY > UINT32_MAX - height
        || sourceZ > UINT32_MAX - depth) {
        return fail_message(VD3D12_INVALID_ARGUMENT, "texture copy region is invalid");
    }
    D3D12_TEXTURE_COPY_LOCATION destinationLocation = {};
    destinationLocation.pResource = destination->resource;
    destinationLocation.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    destinationLocation.SubresourceIndex = destinationSubresource;
    D3D12_TEXTURE_COPY_LOCATION sourceLocation = {};
    sourceLocation.pResource = source->resource;
    sourceLocation.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    sourceLocation.SubresourceIndex = sourceSubresource;
    D3D12_BOX box = {};
    box.left = sourceX;
    box.top = sourceY;
    box.front = sourceZ;
    box.right = sourceX + width;
    box.bottom = sourceY + height;
    box.back = sourceZ + depth;
    list->list->CopyTextureRegion(&destinationLocation, destinationX, destinationY,
        destinationZ, &sourceLocation, &box);
    return VD3D12_OK;
}

VD3D12_API Vd3d12Result vd3d12_cmd_resolve_subresource(Vd3d12Handle commandListHandle,
    Vd3d12Handle destinationTextureHandle, uint32_t destinationSubresource,
    Vd3d12Handle sourceTextureHandle, uint32_t sourceSubresource, uint32_t format) {
    clear_error();
    Vd3d12CommandList* list = command_list_from(commandListHandle);
    if (!require_open_list(list)) {
        return VD3D12_INVALID_STATE;
    }
    Vd3d12Texture* destination = texture_from(destinationTextureHandle);
    Vd3d12Texture* source = texture_from(sourceTextureHandle);
    if (destination == nullptr || source == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    if (format == 0 || !validate_texture_copy(destination, destinationSubresource)
        || !validate_texture_copy(source, sourceSubresource)) {
        return VD3D12_INVALID_ARGUMENT;
    }
    list->list->ResolveSubresource(destination->resource, destinationSubresource,
        source->resource, sourceSubresource, static_cast<DXGI_FORMAT>(format));
    return VD3D12_OK;
}

VD3D12_API Vd3d12Handle vd3d12_create_query_heap(Vd3d12Handle deviceHandle, uint32_t type,
    uint32_t count) {
    clear_error();
    Vd3d12Device* device = device_from(deviceHandle);
    if (device == nullptr) {
        return 0;
    }
    if (type > VD3D12_QUERY_HEAP_BINARY_OCCLUSION) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK, "unknown query heap type");
        return 0;
    }
    if (count == 0 || count > 4096) {
        set_error(VD3D12_LIMIT_EXCEEDED, S_OK, "query heap count must be 1..4096");
        return 0;
    }
    D3D12_QUERY_HEAP_DESC desc = {};
    desc.Type = type == VD3D12_QUERY_HEAP_TIMESTAMP
        ? D3D12_QUERY_HEAP_TYPE_TIMESTAMP
        : (type == VD3D12_QUERY_HEAP_PIPELINE_STATISTICS
            ? D3D12_QUERY_HEAP_TYPE_PIPELINE_STATISTICS
            : D3D12_QUERY_HEAP_TYPE_OCCLUSION);
    desc.Count = count;
    desc.NodeMask = 0;
    ID3D12QueryHeap* nativeHeap = nullptr;
    const HRESULT hr = device->device->CreateQueryHeap(&desc, IID_PPV_ARGS(&nativeHeap));
    if (FAILED(hr) || nativeHeap == nullptr) {
        fail_hresult("CreateQueryHeap", hr, device->device);
        return 0;
    }
    Vd3d12QueryHeap* heap = new (std::nothrow) Vd3d12QueryHeap();
    if (heap == nullptr) {
        nativeHeap->Release();
        set_error(VD3D12_OUT_OF_MEMORY, S_OK, "cannot allocate the query heap wrapper");
        return 0;
    }
    memset(heap, 0, sizeof(*heap));
    heap->header.magic = kObjectMagic;
    heap->header.kind = kObjectQueryHeap;
    heap->heap = nativeHeap;
    heap->type = type;
    heap->count = count;
    return reinterpret_cast<Vd3d12Handle>(heap);
}

VD3D12_API Vd3d12Result vd3d12_cmd_begin_query(Vd3d12Handle commandListHandle,
    Vd3d12Handle queryHeapHandle, uint32_t queryType, uint32_t index) {
    clear_error();
    Vd3d12CommandList* list = command_list_from(commandListHandle);
    if (!require_open_list(list)) {
        return VD3D12_INVALID_STATE;
    }
    Vd3d12QueryHeap* heap = query_heap_from(queryHeapHandle);
    if (heap == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    if (queryType > VD3D12_QUERY_PIPELINE_STATISTICS || index >= heap->count) {
        return fail_message(VD3D12_INVALID_ARGUMENT, "query type or index is invalid");
    }
    if (!query_matches_heap(heap->type, queryType)) {
        return fail_message(VD3D12_INVALID_ARGUMENT, "query type does not match the query heap");
    }
    if (queryType == VD3D12_QUERY_TIMESTAMP) {
        return fail_message(VD3D12_INVALID_ARGUMENT,
            "timestamp queries are written with vd3d12_cmd_write_timestamp");
    }
    list->list->BeginQuery(heap->heap, static_cast<D3D12_QUERY_TYPE>(queryType), index);
    return VD3D12_OK;
}

VD3D12_API Vd3d12Result vd3d12_cmd_end_query(Vd3d12Handle commandListHandle,
    Vd3d12Handle queryHeapHandle, uint32_t queryType, uint32_t index) {
    clear_error();
    Vd3d12CommandList* list = command_list_from(commandListHandle);
    if (!require_open_list(list)) {
        return VD3D12_INVALID_STATE;
    }
    Vd3d12QueryHeap* heap = query_heap_from(queryHeapHandle);
    if (heap == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    if (queryType > VD3D12_QUERY_PIPELINE_STATISTICS || index >= heap->count) {
        return fail_message(VD3D12_INVALID_ARGUMENT, "query type or index is invalid");
    }
    if (!query_matches_heap(heap->type, queryType)) {
        return fail_message(VD3D12_INVALID_ARGUMENT, "query type does not match the query heap");
    }
    if (queryType == VD3D12_QUERY_TIMESTAMP) {
        return fail_message(VD3D12_INVALID_ARGUMENT,
            "timestamp queries are written with vd3d12_cmd_write_timestamp");
    }
    list->list->EndQuery(heap->heap, static_cast<D3D12_QUERY_TYPE>(queryType), index);
    return VD3D12_OK;
}

VD3D12_API Vd3d12Result vd3d12_cmd_write_timestamp(Vd3d12Handle commandListHandle,
    Vd3d12Handle queryHeapHandle, uint32_t index) {
    clear_error();
    Vd3d12CommandList* list = command_list_from(commandListHandle);
    if (!require_open_list(list)) {
        return VD3D12_INVALID_STATE;
    }
    Vd3d12QueryHeap* heap = query_heap_from(queryHeapHandle);
    if (heap == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    if (heap->type != VD3D12_QUERY_HEAP_TIMESTAMP || index >= heap->count) {
        return fail_message(VD3D12_INVALID_ARGUMENT, "timestamp query heap or index is invalid");
    }
    list->list->EndQuery(heap->heap, D3D12_QUERY_TYPE_TIMESTAMP, index);
    return VD3D12_OK;
}

VD3D12_API Vd3d12Result vd3d12_cmd_resolve_query(Vd3d12Handle commandListHandle,
    Vd3d12Handle queryHeapHandle, uint32_t queryType, uint32_t startIndex, uint32_t count,
    Vd3d12Handle destinationBufferHandle, uint64_t destinationOffset) {
    clear_error();
    Vd3d12CommandList* list = command_list_from(commandListHandle);
    if (!require_open_list(list)) {
        return VD3D12_INVALID_STATE;
    }
    Vd3d12QueryHeap* heap = query_heap_from(queryHeapHandle);
    Vd3d12Buffer* destination = buffer_from(destinationBufferHandle);
    if (heap == nullptr || destination == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    if (queryType > VD3D12_QUERY_PIPELINE_STATISTICS || count == 0
        || startIndex + count > heap->count) {
        return fail_message(VD3D12_INVALID_ARGUMENT, "query resolve range is invalid");
    }
    if (!query_matches_heap(heap->type, queryType)) {
        return fail_message(VD3D12_INVALID_ARGUMENT, "query type does not match the query heap");
    }
    if ((destinationOffset % 256) != 0) {
        return fail_message(VD3D12_INVALID_ARGUMENT,
            "query resolve destination offset must be 256-byte aligned");
    }
    const uint64_t stride = queryType == VD3D12_QUERY_PIPELINE_STATISTICS ? 88u : 8u;
    uint64_t end = 0;
    if (!checked_add_u64(destinationOffset, stride * count, &end) || end > destination->size) {
        return fail_message(VD3D12_LIMIT_EXCEEDED, "query resolve destination buffer is too small");
    }
    list->list->ResolveQueryData(heap->heap, static_cast<D3D12_QUERY_TYPE>(queryType),
        startIndex, count, destination->resource, destinationOffset);
    return VD3D12_OK;
}

VD3D12_API Vd3d12Result vd3d12_queue_timestamp_frequency(Vd3d12Handle queueHandle,
    uint64_t* outFrequency) {
    clear_error();
    Vd3d12Queue* queue = queue_from(queueHandle);
    if (queue == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    if (outFrequency == nullptr) {
        return fail_message(VD3D12_INVALID_ARGUMENT, "timestamp frequency output is null");
    }
    const HRESULT hr = queue->queue->GetTimestampFrequency(outFrequency);
    if (FAILED(hr)) {
        return fail_hresult("GetTimestampFrequency", hr, nullptr);
    }
    return VD3D12_OK;
}

VD3D12_API void vd3d12_query_heap_destroy(Vd3d12Handle queryHeapHandle) {
    clear_error();
    Vd3d12QueryHeap* heap = query_heap_from(queryHeapHandle);
    if (heap == nullptr) {
        return;
    }
    release_com(heap->heap);
    delete heap;
}

VD3D12_API Vd3d12Handle vd3d12_create_fence(Vd3d12Handle deviceHandle, uint64_t initialValue) {
    clear_error();
    Vd3d12Device* device = device_from(deviceHandle);
    if (device == nullptr) {
        return 0;
    }
    ID3D12Fence* nativeFence = nullptr;
    const HRESULT hr = device->device->CreateFence(initialValue, D3D12_FENCE_FLAG_NONE,
        IID_PPV_ARGS(&nativeFence));
    if (FAILED(hr) || nativeFence == nullptr) {
        fail_hresult("CreateFence", hr, device->device);
        return 0;
    }
    Vd3d12Fence* fence = new (std::nothrow) Vd3d12Fence();
    if (fence == nullptr) {
        nativeFence->Release();
        set_error(VD3D12_OUT_OF_MEMORY, S_OK, "cannot allocate the fence wrapper");
        return 0;
    }
    memset(fence, 0, sizeof(*fence));
    fence->header.magic = kObjectMagic;
    fence->header.kind = kObjectFence;
    fence->fence = nativeFence;
    return reinterpret_cast<Vd3d12Handle>(fence);
}

VD3D12_API Vd3d12Result vd3d12_queue_execute(Vd3d12Handle queueHandle,
    const Vd3d12Handle* commandListHandles, uint32_t count) {
    clear_error();
    Vd3d12Queue* queue = queue_from(queueHandle);
    if (queue == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    if (count == 0 || commandListHandles == nullptr || count > 64) {
        return fail_message(VD3D12_INVALID_ARGUMENT, "command list batch is empty or too large");
    }
    ID3D12CommandList* lists[64] = {};
    for (uint32_t index = 0; index < count; index += 1) {
        Vd3d12CommandList* list = command_list_from(commandListHandles[index]);
        if (list == nullptr) {
            return VD3D12_INVALID_ARGUMENT;
        }
        if (list->open) {
            return fail_message(VD3D12_INVALID_STATE,
                "command list must be closed before queue execution");
        }
        if (list->type == VD3D12_COMMAND_LIST_BUNDLE) {
            return fail_message(VD3D12_INVALID_ARGUMENT,
                "bundle command lists are executed through a parent list, not a queue");
        }
        const bool compatible = queue->type == VD3D12_QUEUE_DIRECT
            || (queue->type == VD3D12_QUEUE_COMPUTE
                && (list->type == VD3D12_COMMAND_LIST_COMPUTE
                    || list->type == VD3D12_COMMAND_LIST_COPY))
            || (queue->type == VD3D12_QUEUE_COPY && list->type == VD3D12_COMMAND_LIST_COPY);
        if (!compatible) {
            return fail_message(VD3D12_INVALID_ARGUMENT,
                "command list type is incompatible with the queue");
        }
        lists[index] = list->list;
    }
    queue->queue->ExecuteCommandLists(count, lists);
    return VD3D12_OK;
}

VD3D12_API Vd3d12Result vd3d12_queue_signal(Vd3d12Handle queueHandle,
    Vd3d12Handle fenceHandle, uint64_t value) {
    clear_error();
    Vd3d12Queue* queue = queue_from(queueHandle);
    Vd3d12Fence* fence = fence_from(fenceHandle);
    if (queue == nullptr || fence == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    const HRESULT hr = queue->queue->Signal(fence->fence, value);
    if (FAILED(hr)) {
        return fail_hresult("ID3D12CommandQueue::Signal", hr, queue->device != nullptr
            ? queue->device->device : nullptr);
    }
    return VD3D12_OK;
}

VD3D12_API Vd3d12Result vd3d12_queue_wait(Vd3d12Handle queueHandle,
    Vd3d12Handle fenceHandle, uint64_t value) {
    clear_error();
    Vd3d12Queue* queue = queue_from(queueHandle);
    Vd3d12Fence* fence = fence_from(fenceHandle);
    if (queue == nullptr || fence == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    const HRESULT hr = queue->queue->Wait(fence->fence, value);
    if (FAILED(hr)) {
        return fail_hresult("ID3D12CommandQueue::Wait", hr, queue->device != nullptr
            ? queue->device->device : nullptr);
    }
    return VD3D12_OK;
}

VD3D12_API Vd3d12Result vd3d12_queue_wait_idle(Vd3d12Handle queueHandle) {
    clear_error();
    Vd3d12Queue* queue = queue_from(queueHandle);
    if (queue == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    ID3D12Fence* fence = nullptr;
    if (queue->device == nullptr || queue->device->device == nullptr) {
        return fail_message(VD3D12_INTERNAL, "queue has no device");
    }
    HRESULT hr = queue->device->device->CreateFence(0, D3D12_FENCE_FLAG_NONE,
        IID_PPV_ARGS(&fence));
    if (FAILED(hr) || fence == nullptr) {
        return fail_hresult("CreateFence(queue idle)", hr, queue->device->device);
    }
    hr = queue->queue->Signal(fence, 1);
    if (FAILED(hr)) {
        fence->Release();
        return fail_hresult("ID3D12CommandQueue::Signal(queue idle)", hr, queue->device->device);
    }
    HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (event == nullptr) {
        fence->Release();
        return fail_message(VD3D12_INTERNAL, "cannot create the queue idle event");
    }
    hr = fence->SetEventOnCompletion(1, event);
    if (FAILED(hr)) {
        CloseHandle(event);
        fence->Release();
        return fail_hresult("ID3D12Fence::SetEventOnCompletion", hr, queue->device->device);
    }
    const DWORD waited = WaitForSingleObject(event, 60000);
    CloseHandle(event);
    fence->Release();
    if (waited == WAIT_TIMEOUT) {
        return fail_message(VD3D12_TIMEOUT, "queue idle wait exceeded 60 seconds");
    }
    if (waited != WAIT_OBJECT_0) {
        return fail_message(VD3D12_INTERNAL, "queue idle wait failed");
    }
    return VD3D12_OK;
}

VD3D12_API Vd3d12Result vd3d12_fence_wait(Vd3d12Handle fenceHandle, uint64_t value,
    uint32_t timeoutMillis) {
    clear_error();
    Vd3d12Fence* fence = fence_from(fenceHandle);
    if (fence == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    if (fence->fence->GetCompletedValue() >= value) {
        return VD3D12_OK;
    }
    HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (event == nullptr) {
        return fail_message(VD3D12_INTERNAL, "cannot create the fence event");
    }
    HRESULT hr = fence->fence->SetEventOnCompletion(value, event);
    if (FAILED(hr)) {
        CloseHandle(event);
        return fail_hresult("ID3D12Fence::SetEventOnCompletion", hr, nullptr);
    }
    const DWORD timeout = timeoutMillis == UINT32_MAX ? INFINITE : timeoutMillis;
    const DWORD waited = WaitForSingleObject(event, timeout);
    CloseHandle(event);
    if (waited == WAIT_TIMEOUT) {
        return fail_message(VD3D12_TIMEOUT, "fence wait timed out");
    }
    if (waited != WAIT_OBJECT_0) {
        return fail_message(VD3D12_INTERNAL, "fence wait failed");
    }
    return VD3D12_OK;
}

VD3D12_API uint64_t vd3d12_fence_value(Vd3d12Handle fenceHandle) {
    clear_error();
    Vd3d12Fence* fence = fence_from(fenceHandle);
    return fence != nullptr ? fence->fence->GetCompletedValue() : 0;
}

VD3D12_API void vd3d12_fence_destroy(Vd3d12Handle fenceHandle) {
    clear_error();
    Vd3d12Fence* fence = fence_from(fenceHandle);
    if (fence == nullptr) {
        return;
    }
    release_com(fence->fence);
    delete fence;
}

VD3D12_API void vd3d12_frame_ring_destroy(Vd3d12Handle ringHandle);

VD3D12_API Vd3d12Handle vd3d12_create_frame_ring(Vd3d12Handle deviceHandle,
    Vd3d12Handle queueHandle, uint32_t framesInFlight, uint32_t commandListType) {
    clear_error();
    Vd3d12Device* device = device_from(deviceHandle);
    if (device == nullptr) {
        return 0;
    }
    Vd3d12Queue* queue = queue_from(queueHandle);
    if (queue == nullptr) {
        return 0;
    }
    if (framesInFlight < 1 || framesInFlight > VD3D12_MAX_FRAMES_IN_FLIGHT) {
        set_error(VD3D12_LIMIT_EXCEEDED, S_OK, "frames in flight must be 1..3");
        return 0;
    }
    if (commandListType > VD3D12_COMMAND_LIST_COPY || commandListType == VD3D12_COMMAND_LIST_BUNDLE) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK, "frame-ring command list type is invalid");
        return 0;
    }
    const bool compatible = queue->type == VD3D12_QUEUE_DIRECT
        || (queue->type == VD3D12_QUEUE_COMPUTE
            && (commandListType == VD3D12_COMMAND_LIST_COMPUTE
                || commandListType == VD3D12_COMMAND_LIST_COPY))
        || (queue->type == VD3D12_QUEUE_COPY && commandListType == VD3D12_COMMAND_LIST_COPY);
    if (!compatible) {
        set_error(VD3D12_INVALID_ARGUMENT, S_OK,
            "frame-ring command list type is incompatible with the queue");
        return 0;
    }
    Vd3d12FrameRing* ring = new (std::nothrow) Vd3d12FrameRing();
    if (ring == nullptr) {
        set_error(VD3D12_OUT_OF_MEMORY, S_OK, "cannot allocate the frame ring wrapper");
        return 0;
    }
    memset(ring, 0, sizeof(*ring));
    ring->header.magic = kObjectMagic;
    ring->header.kind = kObjectFrameRing;
    ring->device = device;
    ring->queue = queue;
    ring->framesInFlight = framesInFlight;
    ring->commandListType = commandListType;
    ring->nextFenceValue = 1;
    const Vd3d12Handle fenceHandle = vd3d12_create_fence(deviceHandle, 0);
    if (fenceHandle == 0) {
        delete ring;
        return 0;
    }
    ring->fence = fence_from(fenceHandle);
    for (uint32_t slot = 0; slot < framesInFlight; slot += 1) {
        const Vd3d12Handle allocatorHandle = vd3d12_create_command_allocator(deviceHandle,
            commandListType);
        if (allocatorHandle == 0) {
            vd3d12_frame_ring_destroy(reinterpret_cast<Vd3d12Handle>(ring));
            return 0;
        }
        ring->allocators[slot] = command_allocator_from(allocatorHandle);
        const Vd3d12Handle listHandle = vd3d12_create_command_list(deviceHandle,
            commandListType, allocatorHandle, 0);
        if (listHandle == 0) {
            vd3d12_frame_ring_destroy(reinterpret_cast<Vd3d12Handle>(ring));
            return 0;
        }
        ring->lists[slot] = command_list_from(listHandle);
        ring->fenceValues[slot] = 0;
    }
    return reinterpret_cast<Vd3d12Handle>(ring);
}

VD3D12_API Vd3d12Result vd3d12_frame_ring_begin(Vd3d12Handle ringHandle,
    uint32_t timeoutMillis, Vd3d12Frame* outFrame) {
    clear_error();
    Vd3d12FrameRing* ring = frame_ring_from(ringHandle);
    if (ring == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    if (outFrame == nullptr) {
        return fail_message(VD3D12_INVALID_ARGUMENT, "frame output is null");
    }
    const uint32_t slot = ring->nextSlot % ring->framesInFlight;
    if (ring->fenceValues[slot] != 0) {
        const Vd3d12Result waited = vd3d12_fence_wait(
            reinterpret_cast<Vd3d12Handle>(ring->fence), ring->fenceValues[slot], timeoutMillis);
        if (waited != VD3D12_OK) {
            return waited;
        }
    }
    Vd3d12CommandAllocator* allocator = ring->allocators[slot];
    Vd3d12CommandList* list = ring->lists[slot];
    if (allocator == nullptr || list == nullptr) {
        return fail_message(VD3D12_INTERNAL, "frame ring slot is incomplete");
    }
    const HRESULT resetAllocator = allocator->allocator->Reset();
    if (FAILED(resetAllocator)) {
        return fail_hresult("ID3D12CommandAllocator::Reset", resetAllocator,
            ring->device->device);
    }
    const HRESULT resetList = list->list->Reset(allocator->allocator, nullptr);
    if (FAILED(resetList)) {
        return fail_hresult("ID3D12GraphicsCommandList::Reset", resetList,
            ring->device->device);
    }
    list->open = true;
    list->graphicsRoot = nullptr;
    list->computeRoot = nullptr;
    ring->begun = true;
    ring->begunSlot = slot;
    outFrame->commandList = reinterpret_cast<Vd3d12Handle>(list);
    outFrame->fenceValue = 0;
    outFrame->slot = slot;
    outFrame->frameIndex = ring->frameIndex;
    ring->nextSlot = (slot + 1) % ring->framesInFlight;
    return VD3D12_OK;
}

VD3D12_API Vd3d12Result vd3d12_frame_ring_submit(Vd3d12Handle ringHandle, uint32_t slot,
    Vd3d12Handle swapchainHandle, int32_t present, Vd3d12FrameResult* outResult) {
    clear_error();
    Vd3d12FrameRing* ring = frame_ring_from(ringHandle);
    if (ring == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    if (!ring->begun || slot != ring->begunSlot || slot >= ring->framesInFlight) {
        return fail_message(VD3D12_INVALID_STATE, "frame ring submit does not match begin");
    }
    Vd3d12CommandList* list = ring->lists[slot];
    if (list == nullptr) {
        return fail_message(VD3D12_INTERNAL, "frame ring slot has no command list");
    }
    if (list->open) {
        const Vd3d12Result closed = vd3d12_command_list_close(
            reinterpret_cast<Vd3d12Handle>(list));
        if (closed != VD3D12_OK) {
            return closed;
        }
    }
    const Vd3d12Handle listHandle = reinterpret_cast<Vd3d12Handle>(list);
    const Vd3d12Result executed = vd3d12_queue_execute(reinterpret_cast<Vd3d12Handle>(ring->queue),
        &listHandle, 1);
    if (executed != VD3D12_OK) {
        return executed;
    }
    const uint64_t value = ring->nextFenceValue;
    ring->nextFenceValue += 1;
    const Vd3d12Result signaled = vd3d12_queue_signal(
        reinterpret_cast<Vd3d12Handle>(ring->queue), reinterpret_cast<Vd3d12Handle>(ring->fence),
        value);
    if (signaled != VD3D12_OK) {
        return signaled;
    }
    ring->fenceValues[slot] = value;
    ring->begun = false;
    ring->frameIndex += 1;
    if (outResult != nullptr) {
        outResult->presented = 0;
        outResult->suboptimal = 0;
        outResult->width = 0;
        outResult->height = 0;
        if (swapchainHandle != 0) {
            Vd3d12Swapchain* swapchain = swapchain_from(swapchainHandle);
            if (swapchain != nullptr) {
                outResult->width = swapchain->width;
                outResult->height = swapchain->height;
            }
        }
    }
    if (swapchainHandle != 0 && present != 0) {
        int32_t presented = 0;
        const Vd3d12Result presentResult = vd3d12_swapchain_present(swapchainHandle, &presented);
        if (presentResult != VD3D12_OK) {
            return presentResult;
        }
        if (outResult != nullptr) {
            outResult->presented = presented;
        }
    }
    return VD3D12_OK;
}

VD3D12_API Vd3d12Result vd3d12_frame_ring_wait(Vd3d12Handle ringHandle, uint32_t slot,
    uint32_t timeoutMillis) {
    clear_error();
    Vd3d12FrameRing* ring = frame_ring_from(ringHandle);
    if (ring == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    if (slot >= ring->framesInFlight) {
        return fail_message(VD3D12_INVALID_ARGUMENT, "frame ring slot is out of range");
    }
    if (ring->fenceValues[slot] == 0) {
        return VD3D12_OK;
    }
    return vd3d12_fence_wait(reinterpret_cast<Vd3d12Handle>(ring->fence),
        ring->fenceValues[slot], timeoutMillis);
}

VD3D12_API Vd3d12Result vd3d12_frame_ring_wait_idle(Vd3d12Handle ringHandle) {
    clear_error();
    Vd3d12FrameRing* ring = frame_ring_from(ringHandle);
    if (ring == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    if (ring->nextFenceValue <= 1) {
        return VD3D12_OK;
    }
    return vd3d12_fence_wait(reinterpret_cast<Vd3d12Handle>(ring->fence),
        ring->nextFenceValue - 1, 60000);
}

VD3D12_API Vd3d12Result vd3d12_frame_ring_info(Vd3d12Handle ringHandle,
    Vd3d12FrameRingInfo* outInfo) {
    clear_error();
    Vd3d12FrameRing* ring = frame_ring_from(ringHandle);
    if (ring == nullptr) {
        return VD3D12_INVALID_ARGUMENT;
    }
    if (outInfo == nullptr) {
        return fail_message(VD3D12_INVALID_ARGUMENT, "frame ring info output is null");
    }
    outInfo->framesInFlight = ring->framesInFlight;
    outInfo->currentSlot = ring->nextSlot;
    outInfo->frameIndex = ring->frameIndex;
    outInfo->commandListType = ring->commandListType;
    outInfo->nextFenceValue = ring->nextFenceValue;
    outInfo->completedFenceValue = ring->fence != nullptr
        ? ring->fence->fence->GetCompletedValue() : 0;
    outInfo->reserved0 = 0;
    outInfo->reserved1 = 0;
    return VD3D12_OK;
}

VD3D12_API Vd3d12Handle vd3d12_frame_ring_fence(Vd3d12Handle ringHandle) {
    clear_error();
    Vd3d12FrameRing* ring = frame_ring_from(ringHandle);
    if (ring == nullptr || ring->fence == nullptr) {
        return 0;
    }
    return reinterpret_cast<Vd3d12Handle>(ring->fence);
}

VD3D12_API void vd3d12_frame_ring_destroy(Vd3d12Handle ringHandle) {
    clear_error();
    Vd3d12FrameRing* ring = frame_ring_from(ringHandle);
    if (ring == nullptr) {
        return;
    }
    for (uint32_t slot = 0; slot < ring->framesInFlight; slot += 1) {
        if (ring->lists[slot] != nullptr) {
            release_com(ring->lists[slot]->list);
            delete ring->lists[slot];
        }
        if (ring->allocators[slot] != nullptr) {
            release_com(ring->allocators[slot]->allocator);
            delete ring->allocators[slot];
        }
    }
    if (ring->fence != nullptr) {
        release_com(ring->fence->fence);
        delete ring->fence;
    }
    delete ring;
}

VD3D12_API uint64_t vd3d12_struct_size(uint32_t id) {
    clear_error();
    switch (id) {
    case 1: return sizeof(Vd3d12Error);
    case 2: return sizeof(Vd3d12DeviceDesc);
    case 3: return sizeof(Vd3d12AdapterInfo);
    case 4: return sizeof(Vd3d12DeviceCaps);
    case 5: return sizeof(Vd3d12MemoryInfo);
    case 6: return sizeof(Vd3d12SwapchainInfo);
    case 7: return sizeof(Vd3d12OffscreenInfo);
    case 8: return sizeof(Vd3d12BufferInfo);
    case 9: return sizeof(Vd3d12TextureInfo);
    case 10: return sizeof(Vd3d12RootSignatureInfo);
    case 11: return sizeof(Vd3d12VertexBufferView);
    case 12: return sizeof(Vd3d12ColorAttachment);
    case 13: return sizeof(Vd3d12Barrier);
    case 14: return sizeof(Vd3d12InputElement);
    case 15: return sizeof(Vd3d12RasterizerState);
    case 16: return sizeof(Vd3d12DepthStencilState);
    case 17: return sizeof(Vd3d12BlendState);
    case 18: return sizeof(Vd3d12Frame);
    case 19: return sizeof(Vd3d12FrameResult);
    case 20: return sizeof(Vd3d12FrameRingInfo);
    default: return 0;
    }
}
