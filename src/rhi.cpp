#include <slang-rhi.h>
#include <slang-rhi/optix-launch.h>

#include "rhi.h"
#include "aftermath.h"
#include "backend.h"
#include "debug-layer/debug-device.h"
#include "rhi-shared.h"
#include "shader-object.h"

#include "core/common.h"
#include "core/task-pool.h"

#if SLANG_RHI_ENABLE_D3D11 || SLANG_RHI_ENABLE_D3D12
#include "d3d/d3d-utils.h"
#endif

#if SLANG_RHI_ENABLE_CUDA
#include <slang-rhi/cuda-driver-api.h>
#endif

#include <cstring>
#include <vector>

namespace rhi {

Result reportD3DLiveObjects();

#if SLANG_RHI_ENABLE_CUDA
namespace cuda {
Result installOptixPreLaunchCallback(IDevice* device, const OptixPreLaunchCallbackDesc& desc);
}
#endif

/* !!!!!!!!!!!!!!!!!!!!!!!!!!!!!! Global Functions !!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!! */

static const FormatInfo s_formatInfos[] = {
    // clang-format off
    // format                   name                slangName           kind                        cc  ct                          bs  ppb bw  bh  red    green  blue   alpha  depth  stenci signed srgb   comp   nonpo2
    { Format::Undefined,        "Undefined",        nullptr,            FormatKind::Integer,        0,  SLANG_SCALAR_TYPE_NONE,     0,  0,  0,  0,  false, false, false, false, false, false, false, false, false, true  },
    { Format::R8Uint,           "R8Uint",           "r8ui",             FormatKind::Integer,        1,  SLANG_SCALAR_TYPE_UINT8,    1,  1,  1,  1,  true,  false, false, false, false, false, false, false, false, true  },
    { Format::R8Sint,           "R8Sint",           "r8i",              FormatKind::Integer,        1,  SLANG_SCALAR_TYPE_INT8,     1,  1,  1,  1,  true,  false, false, false, false, false, true,  false, false, true  },
    { Format::R8Unorm,          "R8Unorm",          "r8",               FormatKind::Normalized,     1,  SLANG_SCALAR_TYPE_FLOAT32,  1,  1,  1,  1,  true,  false, false, false, false, false, false, false, false, true  },
    { Format::R8Snorm,          "R8Snorm",          "r8snorm",          FormatKind::Normalized,     1,  SLANG_SCALAR_TYPE_FLOAT32,  1,  1,  1,  1,  true,  false, false, false, false, false, true,  false, false, true  },

    { Format::RG8Uint,          "RG8Uint",          "rg8ui",            FormatKind::Integer,        2,  SLANG_SCALAR_TYPE_UINT8,    2,  1,  1,  1,  true,  true,  false, false, false, false, false, false, false, true  },
    { Format::RG8Sint,          "RG8Sint",          "rg8i",             FormatKind::Integer,        2,  SLANG_SCALAR_TYPE_INT8,     2,  1,  1,  1,  true,  true,  false, false, false, false, true,  false, false, true  },
    { Format::RG8Unorm,         "RG8Unorm",         "rg8",              FormatKind::Normalized,     2,  SLANG_SCALAR_TYPE_FLOAT32,  2,  1,  1,  1,  true,  true,  false, false, false, false, false, false, false, true  },
    { Format::RG8Snorm,         "RG8Snorm",         "rg8snorm",         FormatKind::Normalized,     2,  SLANG_SCALAR_TYPE_FLOAT32,  2,  1,  1,  1,  true,  true,  false, false, false, false, true,  false, false, true  },

    { Format::RGBA8Uint,        "RGBA8Uint",        "rgba8ui",          FormatKind::Integer,        4,  SLANG_SCALAR_TYPE_UINT8,    4,  1,  1,  1,  true,  true,  true,  true,  false, false, false, false, false, true  },
    { Format::RGBA8Sint,        "RGBA8Sint",        "rgba8i",           FormatKind::Integer,        4,  SLANG_SCALAR_TYPE_INT8,     4,  1,  1,  1,  true,  true,  true,  true,  false, false, true,  false, false, true  },
    { Format::RGBA8Unorm,       "RGBA8Unorm",       "rgba8",            FormatKind::Normalized,     4,  SLANG_SCALAR_TYPE_FLOAT32,  4,  1,  1,  1,  true,  true,  true,  true,  false, false, false, false, false, true  },
    { Format::RGBA8UnormSrgb,   "RGBA8UnormSrgb",   nullptr,            FormatKind::Normalized,     4,  SLANG_SCALAR_TYPE_FLOAT32,  4,  1,  1,  1,  true,  true,  true,  true,  false, false, false, true,  false, true  },
    { Format::RGBA8Snorm,       "RGBA8Snorm",       "rgba8snorm",       FormatKind::Normalized,     4,  SLANG_SCALAR_TYPE_FLOAT32,  4,  1,  1,  1,  true,  true,  true,  true,  false, false, true,  false, false, true  },

    { Format::BGRA8Unorm,       "BGRA8Unorm",       nullptr,            FormatKind::Normalized,     4,  SLANG_SCALAR_TYPE_FLOAT32,  4,  1,  1,  1,  true,  true,  true,  true,  false, false, false, false, false, true  },
    { Format::BGRA8UnormSrgb,   "BGRA8UnormSrgb",   nullptr,            FormatKind::Normalized,     4,  SLANG_SCALAR_TYPE_FLOAT32,  4,  1,  1,  1,  true,  true,  true,  true,  false, false, false, true,  false, true  },
    { Format::BGRX8Unorm,       "BGRX8Unorm",       nullptr,            FormatKind::Normalized,     4,  SLANG_SCALAR_TYPE_FLOAT32,  4,  1,  1,  1,  true,  true,  true,  false, false, false, false, false, false, true  },
    { Format::BGRX8UnormSrgb,   "BGRX8UnormSrgb",   nullptr,            FormatKind::Normalized,     4,  SLANG_SCALAR_TYPE_FLOAT32,  4,  1,  1,  1,  true,  true,  true,  false, false, false, false, true,  false, true  },

    { Format::R16Uint,          "R16Uint",          "r16ui",            FormatKind::Integer,        1,  SLANG_SCALAR_TYPE_UINT16,   2,  1,  1,  1,  true,  false, false, false, false, false, false, false, false, true  },
    { Format::R16Sint,          "R16Sint",          "r16i",             FormatKind::Integer,        1,  SLANG_SCALAR_TYPE_INT16,    2,  1,  1,  1,  true,  false, false, false, false, false, true,  false, false, true  },
    { Format::R16Unorm,         "R16Unorm",         "r16",              FormatKind::Normalized,     1,  SLANG_SCALAR_TYPE_FLOAT32,  2,  1,  1,  1,  true,  false, false, false, false, false, false, false, false, true  },
    { Format::R16Snorm,         "R16Snorm",         "r16snorm",         FormatKind::Normalized,     1,  SLANG_SCALAR_TYPE_FLOAT32,  2,  1,  1,  1,  true,  false, false, false, false, false, true,  false, false, true  },
    { Format::R16Float,         "R16Float",         "r16f",             FormatKind::Float,          1,  SLANG_SCALAR_TYPE_FLOAT16,  2,  1,  1,  1,  true,  false, false, false, false, false, true,  false, false, true  },

    { Format::RG16Uint,         "RG16Uint",         "rg16ui",           FormatKind::Integer,        2,  SLANG_SCALAR_TYPE_UINT16,   4,  1,  1,  1,  true,  true,  false, false, false, false, false, false, false, true  },
    { Format::RG16Sint,         "RG16Sint",         "rg16i",            FormatKind::Integer,        2,  SLANG_SCALAR_TYPE_INT16,    4,  1,  1,  1,  true,  true,  false, false, false, false, true,  false, false, true  },
    { Format::RG16Unorm,        "RG16Unorm",        "rg16",             FormatKind::Normalized,     2,  SLANG_SCALAR_TYPE_FLOAT32,  4,  1,  1,  1,  true,  true,  false, false, false, false, false, false, false, true  },
    { Format::RG16Snorm,        "RG16Snorm",        "rg16snorm",        FormatKind::Normalized,     2,  SLANG_SCALAR_TYPE_FLOAT32,  4,  1,  1,  1,  true,  true,  false, false, false, false, true,  false, false, true  },
    { Format::RG16Float,        "RG16Float",        "rg16f",            FormatKind::Float,          2,  SLANG_SCALAR_TYPE_FLOAT16,  4,  1,  1,  1,  true,  true,  false, false, false, false, true,  false, false, true  },

    { Format::RGBA16Uint,       "RGBA16Uint",       "rgba16ui",         FormatKind::Integer,        4,  SLANG_SCALAR_TYPE_UINT16,   8,  1,  1,  1,  true,  true,  true,  true,  false, false, false, false, false, true  },
    { Format::RGBA16Sint,       "RGBA16Sint",       "rgba16i",          FormatKind::Integer,        4,  SLANG_SCALAR_TYPE_INT16,    8,  1,  1,  1,  true,  true,  true,  true,  false, false, true,  false, false, true  },
    { Format::RGBA16Unorm,      "RGBA16Unorm",      "rgba16",           FormatKind::Normalized,     4,  SLANG_SCALAR_TYPE_FLOAT32,  8,  1,  1,  1,  true,  true,  true,  true,  false, false, false, false, false, true  },
    { Format::RGBA16Snorm,      "RGBA16Snorm",      "rgba16snorm",      FormatKind::Normalized,     4,  SLANG_SCALAR_TYPE_FLOAT32,  8,  1,  1,  1,  true,  true,  true,  true,  false, false, true,  false, false, true  },
    { Format::RGBA16Float,      "RGBA16Float",      "rgba16f",          FormatKind::Float,          4,  SLANG_SCALAR_TYPE_FLOAT16,  8,  1,  1,  1,  true,  true,  true,  true,  false, false, true,  false, false, true  },

    { Format::R32Uint,          "R32Uint",          "r32ui",            FormatKind::Integer,        1,  SLANG_SCALAR_TYPE_UINT32,   4,  1,  1,  1,  true,  false, false, false, false, false, false, false, false, true  },
    { Format::R32Sint,          "R32Sint",          "r32i",             FormatKind::Integer,        1,  SLANG_SCALAR_TYPE_INT32,    4,  1,  1,  1,  true,  false, false, false, false, false, true,  false, false, true  },
    { Format::R32Float,         "R32Float",         "r32f",             FormatKind::Float,          1,  SLANG_SCALAR_TYPE_FLOAT32,  4,  1,  1,  1,  true,  false, false, false, false, false, true,  false, false, true  },

    { Format::RG32Uint,         "RG32Uint",         "rg32ui",           FormatKind::Integer,        2,  SLANG_SCALAR_TYPE_UINT32,   8,  1,  1,  1,  true,  true,  false, false, false, false, false, false, false, true  },
    { Format::RG32Sint,         "RG32Sint",         "rg32i",            FormatKind::Integer,        2,  SLANG_SCALAR_TYPE_INT32,    8,  1,  1,  1,  true,  true,  false, false, false, false, true,  false, false, true  },
    { Format::RG32Float,        "RG32Float",        "rg32f",            FormatKind::Float,          2,  SLANG_SCALAR_TYPE_FLOAT32,  8,  1,  1,  1,  true,  true,  false, false, false, false, true,  false, false, true  },

    { Format::RGB32Uint,        "RGB32Uint",        nullptr,            FormatKind::Integer,        3,  SLANG_SCALAR_TYPE_UINT32,   12, 1,  1,  1,  true,  true,  true,  false, false, false, false, false, false, true  },
    { Format::RGB32Sint,        "RGB32Sint",        nullptr,            FormatKind::Integer,        3,  SLANG_SCALAR_TYPE_INT32,    12, 1,  1,  1,  true,  true,  true,  false, false, false, true,  false, false, true  },
    { Format::RGB32Float,       "RGB32Float",       nullptr,            FormatKind::Float,          3,  SLANG_SCALAR_TYPE_FLOAT32,  12, 1,  1,  1,  true,  true,  true,  false, false, false, true,  false, false, true  },

    { Format::RGBA32Uint,       "RGBA32Uint",       "rgba32ui",         FormatKind::Integer,        4,  SLANG_SCALAR_TYPE_UINT32,   16, 1,  1,  1,  true,  true,  true,  true,  false, false, false, false, false, true  },
    { Format::RGBA32Sint,       "RGBA32Sint",       "rgba32i",          FormatKind::Integer,        4,  SLANG_SCALAR_TYPE_INT32,    16, 1,  1,  1,  true,  true,  true,  true,  false, false, true,  false, false, true  },
    { Format::RGBA32Float,      "RGBA32Float",      "rgba32f",          FormatKind::Float,          4,  SLANG_SCALAR_TYPE_FLOAT32,  16, 1,  1,  1,  true,  true,  true,  true,  false, false, true,  false, false, true  },

    { Format::R64Uint,          "R64Uint",          "r64ui",            FormatKind::Integer,        1,  SLANG_SCALAR_TYPE_UINT64,   8,  1,  1,  1,  true,  false, false, false, false, false, false, false, false, true  },
    { Format::R64Sint,          "R64Sint",          "r64i",             FormatKind::Integer,        1,  SLANG_SCALAR_TYPE_INT64,    8,  1,  1,  1,  true,  false, false, false, false, false, true,  false, false, true  },

    { Format::BGRA4Unorm,       "BGRA4Unorm",       nullptr,            FormatKind::Normalized,     4,  SLANG_SCALAR_TYPE_FLOAT32,  2,  1,  1,  1,  true,  true,  true,  true,  false, false, false, false, false, true  },
    { Format::B5G6R5Unorm,      "B5G6R5Unorm",      nullptr,            FormatKind::Normalized,     3,  SLANG_SCALAR_TYPE_FLOAT32,  2,  1,  1,  1,  true,  true,  true,  true,  false, false, false, false, false, true  },
    { Format::BGR5A1Unorm,      "BGR5A1Unorm",      nullptr,            FormatKind::Normalized,     4,  SLANG_SCALAR_TYPE_FLOAT32,  2,  1,  1,  1,  true,  true,  true,  true,  false, false, false, false, false, true  },

    { Format::RGB9E5Ufloat,     "RGB9E5Ufloat",     nullptr,            FormatKind::Float,          3,  SLANG_SCALAR_TYPE_FLOAT32,  4,  1,  1,  1,  true,  true,  true,  false, false, false, false, false, false, true  },
    { Format::RGB10A2Uint,      "RGB10A2Uint",      "rgb10_a2ui",       FormatKind::Integer,        4,  SLANG_SCALAR_TYPE_UINT32,   4,  1,  1,  1,  true,  true,  true,  true,  false, false, false, false, false, true  },
    { Format::RGB10A2Unorm,     "RGB10A2Unorm",     "rgb10_a2",         FormatKind::Normalized,     4,  SLANG_SCALAR_TYPE_FLOAT32,  4,  1,  1,  1,  true,  true,  true,  true,  false, false, false, false, false, true  },
    { Format::R11G11B10Float,   "R11G11B10Float",   "r11f_g11f_b10f",   FormatKind::Float,          3,  SLANG_SCALAR_TYPE_FLOAT32,  4,  1,  1,  1,  true,  true,  true,  false, false, false, true,  false, false, true  },

    { Format::D32Float,         "D32Float",         nullptr,            FormatKind::DepthStencil,   1,  SLANG_SCALAR_TYPE_FLOAT32,  4,  1,  1,  1,  false, false, false, false, true,  false, true,  false, false, false },
    { Format::D16Unorm,         "D16Unorm",         nullptr,            FormatKind::DepthStencil,   1,  SLANG_SCALAR_TYPE_FLOAT32,  2,  1,  1,  1,  false, false, false, false, true,  false, false, false, false, false },
    { Format::D32FloatS8Uint,   "D32FloatS8Uint",   nullptr,            FormatKind::DepthStencil,   2,  SLANG_SCALAR_TYPE_FLOAT32,  8,  1,  1,  1,  false, false, false, false, true,  true,  false, false, false, false },

    { Format::BC1Unorm,         "BC1Unorm",         nullptr,            FormatKind::Normalized,     4,  SLANG_SCALAR_TYPE_FLOAT32,  8,  16, 4,  4,  true,  true,  true,  true,  false, false, false, false, true,  true  },
    { Format::BC1UnormSrgb,     "BC1UnormSrgb",     nullptr,            FormatKind::Normalized,     4,  SLANG_SCALAR_TYPE_FLOAT32,  8,  16, 4,  4,  true,  true,  true,  true,  false, false, false, true,  true,  true  },
    { Format::BC2Unorm,         "BC2Unorm",         nullptr,            FormatKind::Normalized,     4,  SLANG_SCALAR_TYPE_FLOAT32,  16, 16, 4,  4,  true,  true,  true,  true,  false, false, false, false, true,  true  },
    { Format::BC2UnormSrgb,     "BC2UnormSrgb",     nullptr,            FormatKind::Normalized,     4,  SLANG_SCALAR_TYPE_FLOAT32,  16, 16, 4,  4,  true,  true,  true,  true,  false, false, false, true,  true,  true  },
    { Format::BC3Unorm,         "BC3Unorm",         nullptr,            FormatKind::Normalized,     4,  SLANG_SCALAR_TYPE_FLOAT32,  16, 16, 4,  4,  true,  true,  true,  true,  false, false, false, false, true,  true  },
    { Format::BC3UnormSrgb,     "BC3UnormSrgb",     nullptr,            FormatKind::Normalized,     4,  SLANG_SCALAR_TYPE_FLOAT32,  16, 16, 4,  4,  true,  true,  true,  true,  false, false, false, true,  true,  true  },
    { Format::BC4Unorm,         "BC4Unorm",         nullptr,            FormatKind::Normalized,     1,  SLANG_SCALAR_TYPE_FLOAT32,  8,  16, 4,  4,  true,  false, false, false, false, false, false, false, true,  true  },
    { Format::BC4Snorm,         "BC4Snorm",         nullptr,            FormatKind::Normalized,     1,  SLANG_SCALAR_TYPE_FLOAT32,  8,  16, 4,  4,  true,  false, false, false, false, false, true,  false, true,  true  },
    { Format::BC5Unorm,         "BC5Unorm",         nullptr,            FormatKind::Normalized,     2,  SLANG_SCALAR_TYPE_FLOAT32,  16, 16, 4,  4,  true,  true,  false, false, false, false, false, false, true,  true  },
    { Format::BC5Snorm,         "BC5Snorm",         nullptr,            FormatKind::Normalized,     2,  SLANG_SCALAR_TYPE_FLOAT32,  16, 16, 4,  4,  true,  true,  false, false, false, false, false, true,  true,  true  },
    { Format::BC6HUfloat,       "BC6HUfloat",       nullptr,            FormatKind::Float,          3,  SLANG_SCALAR_TYPE_FLOAT32,  16, 16, 4,  4,  true,  true,  true,  false, false, false, false, false, true,  true  },
    { Format::BC6HSfloat,       "BC6HSfloat",       nullptr,            FormatKind::Float,          3,  SLANG_SCALAR_TYPE_FLOAT32,  16, 16, 4,  4,  true,  true,  true,  false, false, false, false, true,  true,  true  },
    { Format::BC7Unorm,         "BC7Unorm",         nullptr,            FormatKind::Normalized,     4,  SLANG_SCALAR_TYPE_FLOAT32,  16, 16, 4,  4,  true,  true,  true,  true,  false, false, false, false, true,  true  },
    { Format::BC7UnormSrgb,     "BC7UnormSrgb",     nullptr,            FormatKind::Normalized,     4,  SLANG_SCALAR_TYPE_FLOAT32,  16, 16, 4,  4,  true,  true,  true,  true,  false, false, false, true,  true,  true  },

    { Format::ASTC4x4Unorm,     "ASTC4x4Unorm",     nullptr,            FormatKind::Normalized,     4,  SLANG_SCALAR_TYPE_FLOAT32,  16, 16, 4,  4,  true,  true,  true,  true,  false, false, false, false, true,  true  },
    { Format::ASTC4x4UnormSrgb, "ASTC4x4UnormSrgb", nullptr,            FormatKind::Normalized,     4,  SLANG_SCALAR_TYPE_FLOAT32,  16, 16, 4,  4,  true,  true,  true,  true,  false, false, false, true,  true,  true  },
    { Format::ASTC6x6Unorm,     "ASTC6x6Unorm",     nullptr,            FormatKind::Normalized,     4,  SLANG_SCALAR_TYPE_FLOAT32,  16, 36, 6,  6,  true,  true,  true,  true,  false, false, false, false, true,  true  },
    { Format::ASTC6x6UnormSrgb, "ASTC6x6UnormSrgb", nullptr,            FormatKind::Normalized,     4,  SLANG_SCALAR_TYPE_FLOAT32,  16, 36, 6,  6,  true,  true,  true,  true,  false, false, false, true,  true,  true  },
    { Format::ASTC8x8Unorm,     "ASTC8x8Unorm",     nullptr,            FormatKind::Normalized,     4,  SLANG_SCALAR_TYPE_FLOAT32,  16, 64, 8,  8,  true,  true,  true,  true,  false, false, false, false, true,  true  },
    { Format::ASTC8x8UnormSrgb, "ASTC8x8UnormSrgb", nullptr,            FormatKind::Normalized,     4,  SLANG_SCALAR_TYPE_FLOAT32,  16, 64, 8,  8,  true,  true,  true,  true,  false, false, false, true,  true,  true  },
    // clang-format on
};

static_assert(SLANG_COUNT_OF(s_formatInfos) == size_t(Format::_Count), "Format table count mismatch");

inline const FormatInfo& _getFormatInfo(Format format)
{
    SLANG_RHI_ASSERT(size_t(format) < size_t(Format::_Count));
    SLANG_RHI_ASSERT(s_formatInfos[size_t(format)].format == format);
    return s_formatInfos[size_t(format)];
}

Result RHI::destroy()
{
    // RHI can only be destroyed if there are no live devices.
    SLANG_RHI_ASSERT(m_liveDeviceCount == 0);
    if (m_liveDeviceCount != 0)
    {
        return SLANG_FAIL;
    }

    // Release all backends.
    for (auto& backend : m_backends)
    {
        backend.setNull();
    }

    // Release the global task pool.
    setGlobalTaskPool(nullptr);

    // Release the Aftermath crash dumper.
#if SLANG_RHI_ENABLE_AFTERMATH
    AftermathCrashDumper::clear();
#endif

    // Release block allocator pages.
    ShaderObject::getAllocator().releasePages();
    RootShaderObject::getAllocator().releasePages();

    // Release DXGI factory and module.
#if SLANG_RHI_ENABLE_D3D11 || SLANG_RHI_ENABLE_D3D12
    clearDXGIFactory();
    clearDXGIModule();
#endif

    // Release CUDA driver API.
#if SLANG_RHI_ENABLE_CUDA
    rhiCudaDriverApiShutdown();
#endif

    return SLANG_OK;
}

void RHI::incrementLiveDeviceCount()
{
    m_liveDeviceCount++;
}

void RHI::decrementLiveDeviceCount()
{
    m_liveDeviceCount--;
}

void RHI::enableDebugLayers()
{
    m_debugLayerOptions.coreValidation = true;
}

Result RHI::setDebugLayerOptions(DebugLayerOptions options)
{
    if (m_liveDeviceCount != 0)
        return SLANG_FAIL;
    m_debugLayerOptions = options;
    return SLANG_OK;
}

DebugLayerOptions RHI::getDebugLayerOptions()
{
    return m_debugLayerOptions;
}


const FormatInfo& RHI::getFormatInfo(Format format)
{
    return _getFormatInfo(format);
}


const char* RHI::getDeviceTypeName(DeviceType type)
{
    switch (type)
    {
    case DeviceType::Default:
        return "Default";
    case DeviceType::D3D11:
        return "D3D11";
    case DeviceType::D3D12:
        return "D3D12";
    case DeviceType::Vulkan:
        return "Vulkan";
    case DeviceType::Metal:
        return "Metal";
    case DeviceType::CPU:
        return "CPU";
    case DeviceType::CUDA:
        return "CUDA";
    case DeviceType::WGPU:
        return "WGPU";
    }
    return "invalid";
}

bool RHI::isDeviceTypeSupported(DeviceType type)
{
    switch (type)
    {
    case DeviceType::D3D11:
        return SLANG_RHI_ENABLE_D3D11;
    case DeviceType::D3D12:
        return SLANG_RHI_ENABLE_D3D12;
    case DeviceType::Vulkan:
        return SLANG_RHI_ENABLE_VULKAN;
    case DeviceType::Metal:
        return SLANG_RHI_ENABLE_METAL;
    case DeviceType::CPU:
        return SLANG_RHI_ENABLE_CPU;
    case DeviceType::CUDA:
        return SLANG_RHI_ENABLE_CUDA;
    case DeviceType::WGPU:
        return SLANG_RHI_ENABLE_WGPU;
    default:
        return false;
    }
}

const char* RHI::getFeatureName(Feature feature)
{
#define SLANG_RHI_FEATURES_X(id, name) name,
    static const std::array<const char*, size_t(Feature::_Count)> kFeatureNames = {
        SLANG_RHI_FEATURES(SLANG_RHI_FEATURES_X)
    };
#undef SLANG_RHI_FEATURES_X
    return size_t(feature) < kFeatureNames.size() ? kFeatureNames[size_t(feature)] : nullptr;
}

const char* RHI::getCapabilityName(Capability capability)
{
#define SLANG_RHI_CAPABILITIES_X(x) #x,
    static const std::array<const char*, size_t(Capability::_Count)> kCapabilityNames = {
        SLANG_RHI_CAPABILITIES(SLANG_RHI_CAPABILITIES_X)
    };
#undef SLANG_RHI_CAPABILITIES_X
    return size_t(capability) < kCapabilityNames.size() ? kCapabilityNames[size_t(capability)] : nullptr;
}

IAdapter* RHI::getAdapter(DeviceType type, uint32_t index)
{
    Backend* backend = getBackend(type);
    return backend ? backend->getAdapter(index) : nullptr;
}

Result RHI::getAdapters(DeviceType type, ISlangBlob** outAdaptersBlob)
{
    std::vector<AdapterInfo> adapterInfos;

    for (uint32_t i = 0;; ++i)
    {
        IAdapter* adapter = getAdapter(type, i);
        if (!adapter)
        {
            break;
        }
        adapterInfos.push_back(adapter->getInfo());
    }

    auto adaptersBlob = OwnedBlob::create(adapterInfos.data(), adapterInfos.size() * sizeof(AdapterInfo));
    returnComPtr(outAdaptersBlob, adaptersBlob);
    return SLANG_OK;
}

namespace {

/// Forwards to another global session provider and caches its result, so the provider is called at most once
/// (and still only when a device first needs the session) when DeviceType::Default tries several backends.
class CachingSlangGlobalSessionProvider : public ISlangGlobalSessionProvider
{
public:
    explicit CachingSlangGlobalSessionProvider(ISlangGlobalSessionProvider* provider)
        : m_provider(provider)
    {
    }

    virtual SLANG_NO_THROW Result SLANG_MCALL getSlangGlobalSession(slang::IGlobalSession** outGlobalSession) override
    {
        if (!m_called)
        {
            m_called = true;
            m_result = m_provider->getSlangGlobalSession(m_globalSession.writeRef());
        }
        *outGlobalSession = m_globalSession.get();
        if (m_globalSession)
            m_globalSession->addRef();
        return m_result;
    }

private:
    ISlangGlobalSessionProvider* m_provider;
    ComPtr<slang::IGlobalSession> m_globalSession;
    Result m_result = SLANG_OK;
    bool m_called = false;
};

} // namespace

Result RHI::createDeviceImpl(const DeviceDesc& desc, IDevice** outDevice)
{
    if (desc.deviceType == DeviceType::Default)
    {
        DeviceDesc newDesc = desc;
        CachingSlangGlobalSessionProvider cachingProvider(desc.slang.slangGlobalSessionProvider);
        if (desc.slang.slangGlobalSessionProvider)
            newDesc.slang.slangGlobalSessionProvider = &cachingProvider;
#if SLANG_WINDOWS_FAMILY
        newDesc.deviceType = DeviceType::D3D12;
        if (SLANG_SUCCEEDED(createDeviceImpl(newDesc, outDevice)))
            return SLANG_OK;
        newDesc.deviceType = DeviceType::Vulkan;
        if (SLANG_SUCCEEDED(createDeviceImpl(newDesc, outDevice)))
            return SLANG_OK;
#elif SLANG_LINUX_FAMILY
        newDesc.deviceType = DeviceType::Vulkan;
        if (SLANG_SUCCEEDED(createDeviceImpl(newDesc, outDevice)))
            return SLANG_OK;
#elif SLANG_APPLE_FAMILY
        newDesc.deviceType = DeviceType::Metal;
        if (SLANG_SUCCEEDED(createDeviceImpl(newDesc, outDevice)))
            return SLANG_OK;
#elif SLANG_WASM
        newDesc.deviceType = DeviceType::WGPU;
        if (SLANG_SUCCEEDED(createDeviceImpl(newDesc, outDevice)))
            return SLANG_OK;
#endif
        return SLANG_FAIL;
    }

    Backend* backend = getBackend(desc.deviceType);
    if (!backend)
        return SLANG_FAIL;

    return backend->createDevice(desc, outDevice);
}

Result RHI::createDevice(const DeviceDesc& desc, IDevice** outDevice)
{
    ComPtr<IDevice> innerDevice;
    Result result = createDeviceImpl(desc, innerDevice.writeRef());
    if (SLANG_FAILED(result))
        return result;
    if (!desc.enableValidation)
    {
        returnComPtr(outDevice, innerDevice);
        return result;
    }
    IDebugCallback* debugCallback = checked_cast<Device*>(innerDevice.get())->m_debugCallback;
    RefPtr<debug::DebugDevice> debugDevice = new debug::DebugDevice(innerDevice->getInfo().deviceType, debugCallback);
    debugDevice->baseObject = innerDevice;
    returnComPtr(outDevice, debugDevice);
    return result;
}

Result RHI::createBlob(const void* data, size_t size, ISlangBlob** outBlob)
{
    ComPtr<ISlangBlob> blob;
    if (data)
    {
        blob = OwnedBlob::create(data, size);
    }
    else
    {
        blob = OwnedBlob::create(size);
    }
    if (!blob)
    {
        return SLANG_FAIL;
    }
    returnComPtr(outBlob, blob);
    return SLANG_OK;
}

Result RHI::reportLiveObjects()
{
#if SLANG_RHI_ENABLE_REF_OBJECT_TRACKING
    RefObjectTracker::instance().reportLiveObjects();
#endif
#if SLANG_RHI_ENABLE_D3D11 | SLANG_RHI_ENABLE_D3D12
    SLANG_RETURN_ON_FAIL(reportD3DLiveObjects());
#endif
    return SLANG_OK;
}

Result RHI::setTaskPool(ITaskPool* taskPool)
{
    if (m_liveDeviceCount != 0)
        return SLANG_FAIL;
    return setGlobalTaskPool(taskPool);
}

Result RHI::initTaskPool(int workerCount)
{
    if (m_liveDeviceCount != 0)
        return SLANG_FAIL;
    return initGlobalTaskPool(workerCount);
}

Backend* RHI::getBackend(DeviceType type)
{
    size_t index = size_t(type);
    if (index >= std::size(m_backends))
    {
        return nullptr;
    }

    std::lock_guard<std::mutex> lock(m_backendsMutex);

    if (m_backends[index])
    {
        return m_backends[index];
    }

    RefPtr<Backend> backend;
    Result result = SLANG_FAIL;
    switch (type)
    {
#if SLANG_RHI_ENABLE_D3D11
    case DeviceType::D3D11:
        result = createD3D11Backend(backend.writeRef());
        break;
#endif
#if SLANG_RHI_ENABLE_D3D12
    case DeviceType::D3D12:
        result = createD3D12Backend(backend.writeRef());
        break;
#endif
#if SLANG_RHI_ENABLE_VULKAN
    case DeviceType::Vulkan:
        result = createVKBackend(backend.writeRef());
        break;
#endif
#if SLANG_RHI_ENABLE_METAL
    case DeviceType::Metal:
        result = createMetalBackend(backend.writeRef());
        break;
#endif
#if SLANG_RHI_ENABLE_CUDA
    case DeviceType::CUDA:
        result = createCUDABackend(backend.writeRef());
        break;
#endif
#if SLANG_RHI_ENABLE_CPU
    case DeviceType::CPU:
        result = createCPUBackend(backend.writeRef());
        break;
#endif
#if SLANG_RHI_ENABLE_WGPU
    case DeviceType::WGPU:
        result = createWGPUBackend(backend.writeRef());
        break;
#endif
    default:
        return nullptr;
    }
    if (SLANG_FAILED(result))
    {
        return nullptr;
    }
    m_backends[index] = backend;
    return backend;
}

SLANG_RHI_STATIC_MUTEX_BEGIN
static std::mutex s_instanceMutex;
SLANG_RHI_STATIC_MUTEX_END
static RHI* s_instance = nullptr;

static RHI* getInstance()
{
    std::lock_guard<std::mutex> lock(s_instanceMutex);
    if (!s_instance)
        s_instance = new RHI();
    return s_instance;
}

static Result destroyInstance()
{
    std::lock_guard<std::mutex> lock(s_instanceMutex);
    if (!s_instance)
        return SLANG_OK;
    Result result = s_instance->destroy();
    if (SLANG_FAILED(result))
        return result;
    delete s_instance;
    s_instance = nullptr;
    return SLANG_OK;
}

} // namespace rhi

extern "C" SLANG_RHI_API rhi::IRHI* SLANG_STDCALL rhiGetInstance()
{
    return rhi::getInstance();
}

extern "C" SLANG_RHI_API SlangResult SLANG_STDCALL rhiDestroyInstance()
{
    return rhi::destroyInstance();
}

extern "C" SLANG_RHI_API rhi::Result SLANG_STDCALL
rhiInstallOptixPreLaunchCallback(rhi::IDevice* device, const rhi::OptixPreLaunchCallbackDesc& desc)
{
    if (!device)
        return SLANG_E_INVALID_ARG;
#if SLANG_RHI_ENABLE_CUDA
    if (auto debugDevice = dynamic_cast<rhi::debug::DebugDevice*>(device))
        device = debugDevice->baseObject.get();
    return rhi::cuda::installOptixPreLaunchCallback(device, desc);
#else
    return SLANG_E_NOT_AVAILABLE;
#endif
}
