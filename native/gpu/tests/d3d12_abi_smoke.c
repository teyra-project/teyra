/*
 * Host-independent ABI layout gate for native/gpu/d3d12.h.
 *
 * The header contains no Windows types, so this probe compiles on the macOS
 * host even though the provider implementation cannot. A Windows CI job runs
 * the same probe with MSVC before compiling the COM shim.
 */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "../d3d12.h"

#define CHECK_SIZE(type, expected) \
    _Static_assert(sizeof(type) == (expected), #type " has an unexpected size")
#define CHECK_OFFSET(type, member, expected) \
    _Static_assert(offsetof(type, member) == (expected), #type "." #member " has an unexpected offset")

CHECK_SIZE(Vd3d12Error, 528);
CHECK_OFFSET(Vd3d12Error, kind, 0);
CHECK_OFFSET(Vd3d12Error, hresult, 4);
CHECK_OFFSET(Vd3d12Error, messageBytes, 8);
CHECK_OFFSET(Vd3d12Error, message, 16);

CHECK_SIZE(Vd3d12DeviceDesc, 24);
CHECK_OFFSET(Vd3d12DeviceDesc, applicationName, 0);
CHECK_OFFSET(Vd3d12DeviceDesc, applicationVersion, 8);
CHECK_OFFSET(Vd3d12DeviceDesc, adapterIndex, 12);
CHECK_OFFSET(Vd3d12DeviceDesc, flags, 16);
CHECK_OFFSET(Vd3d12DeviceDesc, minimumFeatureLevel, 20);

CHECK_SIZE(Vd3d12AdapterInfo, 384);
CHECK_OFFSET(Vd3d12AdapterInfo, name, 0);
CHECK_OFFSET(Vd3d12AdapterInfo, driverVersion, 256);
CHECK_OFFSET(Vd3d12AdapterInfo, vendorId, 320);
CHECK_OFFSET(Vd3d12AdapterInfo, dedicatedVideoMemory, 336);
CHECK_OFFSET(Vd3d12AdapterInfo, luid, 360);
CHECK_OFFSET(Vd3d12AdapterInfo, flags, 368);

CHECK_SIZE(Vd3d12DeviceCaps, 44);
CHECK_OFFSET(Vd3d12DeviceCaps, descriptorSizes, 12);
CHECK_OFFSET(Vd3d12DeviceCaps, timestampFrequency, 28);

CHECK_SIZE(Vd3d12MemoryInfo, 32);
CHECK_SIZE(Vd3d12SwapchainInfo, 32);
CHECK_SIZE(Vd3d12OffscreenInfo, 32);
CHECK_SIZE(Vd3d12BufferInfo, 32);
CHECK_OFFSET(Vd3d12BufferInfo, gpuAddress, 8);
CHECK_SIZE(Vd3d12TextureInfo, 32);
CHECK_SIZE(Vd3d12RootSignatureInfo, 48);
CHECK_OFFSET(Vd3d12RootSignatureInfo, parameterIndex, 20);
CHECK_SIZE(Vd3d12VertexBufferView, 24);
CHECK_SIZE(Vd3d12ColorAttachment, 32);
CHECK_OFFSET(Vd3d12ColorAttachment, clearColor, 16);
CHECK_SIZE(Vd3d12Barrier, 40);
CHECK_OFFSET(Vd3d12Barrier, type, 24);
CHECK_SIZE(Vd3d12InputElement, 32);
CHECK_OFFSET(Vd3d12InputElement, semanticIndex, 8);
CHECK_SIZE(Vd3d12RasterizerState, 44);
CHECK_SIZE(Vd3d12DepthStencilState, 64);
CHECK_SIZE(Vd3d12BlendState, 32);
CHECK_SIZE(Vd3d12Frame, 24);
CHECK_OFFSET(Vd3d12Frame, slot, 16);
CHECK_SIZE(Vd3d12FrameResult, 16);
CHECK_SIZE(Vd3d12FrameRingInfo, 40);

int main(void) {
    printf("d3d12 ABI %u: error=%zu adapter=%zu barrier=%zu frame=%zu\n",
        (unsigned)VD3D12_ABI_VERSION, sizeof(Vd3d12Error), sizeof(Vd3d12AdapterInfo),
        sizeof(Vd3d12Barrier), sizeof(Vd3d12Frame));
    return 0;
}
