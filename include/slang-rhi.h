#pragma once

#include <slang-rhi-device.h>
#include <slang-rhi-config.h>

#include <slang-com-ptr.h>
#include <slang.h>

#include <slang-rhi/capabilities.h>

#if SLANG_RHI_SHARED
#ifdef SLANG_RHI_SHARED_EXPORT
#define SLANG_RHI_API SLANG_DLL_EXPORT
#else
#if defined(_MSC_VER)
#define SLANG_RHI_API __declspec(dllimport)
#else
#define SLANG_RHI_API
#endif
#endif
#else // SLANG_RHI_SHARED
#define SLANG_RHI_API
#endif // SLANG_RHI_SHARED

#if defined(SLANG_RHI_SUPPRESS_DEPRECATED_WARNINGS)
#define SLANG_RHI_DEPRECATED(message)
#else
#define SLANG_RHI_DEPRECATED(message) [[deprecated(message)]]
#endif

// Needed for building on cygwin with gcc
#undef Always
#undef None

// clang-format off
/// Implement logical operators on a class enum for making it usable as a flags enum.
#define SLANG_RHI_ENUM_CLASS_OPERATORS(e_) \
    static_assert(sizeof(e_) <= sizeof(uint32_t)); \
    inline e_ operator& (e_ a, e_ b) { return static_cast<e_>(static_cast<uint32_t>(a)& static_cast<uint32_t>(b)); } \
    inline e_ operator| (e_ a, e_ b) { return static_cast<e_>(static_cast<uint32_t>(a)| static_cast<uint32_t>(b)); } \
    inline e_& operator|= (e_& a, e_ b) { a = a | b; return a; }; \
    inline e_& operator&= (e_& a, e_ b) { a = a & b; return a; }; \
    inline e_  operator~ (e_ a) { return static_cast<e_>(~static_cast<uint32_t>(a)); } \
    inline bool is_set(e_ val, e_ flag) { return (val & flag) != static_cast<e_>(0); } \
    inline void flip_bit(e_& val, e_ flag) { val = is_set(val, flag) ? (val & (~flag)) : (val | flag); }
// clang-format on

// GLOBAL TODO: doc comments
// GLOBAL TODO: Rationalize integer types (not a smush of uint/int/Uint/Int/etc)
//    - need typedefs in rhi namespace for Count, Index, Size, Offset (ex. DeviceAddress)
//    - Index and Count are for arrays, and indexing into array - like things(XY coordinates of pixels, etc.)
//         - Count is also for anything where we need to measure how many of something there are. This includes things
//         like extents.
//    - Offset and Size are almost always for bytes and things measured in bytes.
namespace rhi {

using Slang::ComPtr;
using Slang::Guid;

typedef SlangResult Result;

// Had to move here, because Options needs types defined here
typedef size_t Size;
typedef size_t Offset;

constexpr uint64_t kTimeoutInfinite{0xFFFFFFFFFFFFFFFFU};


enum class StructType
{
    ShaderProgramDesc,
    InputLayoutDesc,
    ResourceHeapDesc,
    ResourceMemoryRequirements,
    BufferDesc,
    TextureDesc,
    TextureViewDesc,
    SamplerDesc,
    AccelerationStructureDesc,
    MicromapDesc,
    AccelerationStructureOpacityMicromapDesc,
    FenceDesc,
    RenderPipelineDesc,
    ComputePipelineDesc,
    RayTracingPipelineDesc,
    ShaderTableDesc,
    QueryPoolDesc,
    DeviceDesc,
    HeapDesc,

    CommandEncoderDesc,
    CommandBufferDesc,

    D3D12DeviceExtendedDesc,
    D3D12ExperimentalFeaturesDesc,

    VulkanDeviceExtendedDesc,

    OptixRayTracingPipelineDesc,

    // Optional extension declared in <slang-rhi/synthetic-bindings.h>.
    ShaderProgramSyntheticResourcesDesc,
};

// TODO: Implementation or backend or something else?
enum class DeviceType
{
    Default,
    D3D11,
    D3D12,
    Vulkan,
    Metal,
    CPU,
    CUDA,
    WGPU,
};

// clang-format off
#define SLANG_RHI_FEATURES(x) \
    x(HardwareDevice,                           "hardware-device"                               ) \
    x(SoftwareDevice,                           "software-device"                               ) \
    x(ParameterBlock,                           "parameter-block"                               ) \
    x(Bindless,                                 "bindless"                                      ) \
    x(Surface,                                  "surface"                                       ) \
    x(PipelineCache,                            "pipeline-cache"                                ) \
    x(ResourceHeaps,                            "resource-heaps"                                ) \
    x(ResourceAliasing,                         "resource-aliasing"                             ) \
    /* Rasterization features */                                                                  \
    x(Rasterization,                            "rasterization"                                 ) \
    x(Barycentrics,                             "barycentrics"                                  ) \
    x(MultiView,                                "multi-view"                                    ) \
    x(ViewportArrayIndex,                       "viewport-array-index"                          ) \
    x(RasterizerOrderedViews,                   "rasterizer-ordered-views"                      ) \
    x(ConservativeRasterization,                "conservative-rasterization"                    ) \
    x(CustomBorderColor,                        "custom-border-color"                           ) \
    x(FragmentShadingRate,                      "fragment-shading-rate"                         ) \
    x(SamplerFeedback,                          "sampler-feedback"                              ) \
    x(CombinedTextureSampler,                   "combined-texture-sampler"                      ) \
    /* Ray tracing features */                                                                    \
    x(AccelerationStructure,                    "acceleration-structure"                        ) \
    x(AccelerationStructureSpheres,             "acceleration-structure-spheres"                ) \
    x(AccelerationStructureLinearSweptSpheres,  "acceleration-structure-linear-swept-spheres"   ) \
    x(RayTracing,                               "ray-tracing"                                   ) \
    x(RayQuery,                                 "ray-query"                                     ) \
    x(ShaderExecutionReordering,                "shader-execution-reordering"                   ) \
    x(RayTracingMotionBlur,                     "ray-tracing-motion-blur"                       ) \
    x(RayTracingValidation,                     "ray-tracing-validation"                        ) \
    x(OpacityMicromap,                          "opacity-micromap"                              ) \
    x(ClusterAccelerationStructure,             "cluster-acceleration-structure"                ) \
    /* Other features */                                                                          \
    x(TimestampQuery,                           "timestamp-query"                               ) \
    x(TimestampCalibration,                     "timestamp-calibration"                         ) \
    x(RealtimeClock,                            "realtime-clock"                                ) \
    x(CooperativeVector,                        "cooperative-vector"                            ) \
    x(CooperativeMatrix,                        "cooperative-matrix"                            ) \
    x(CooperativeMatrix2,                       "cooperative-matrix-2"                          ) \
    x(SM_5_1,                                   "sm_5_1"                                        ) \
    x(SM_6_0,                                   "sm_6_0"                                        ) \
    x(SM_6_1,                                   "sm_6_1"                                        ) \
    x(SM_6_2,                                   "sm_6_2"                                        ) \
    x(SM_6_3,                                   "sm_6_3"                                        ) \
    x(SM_6_4,                                   "sm_6_4"                                        ) \
    x(SM_6_5,                                   "sm_6_5"                                        ) \
    x(SM_6_6,                                   "sm_6_6"                                        ) \
    x(SM_6_7,                                   "sm_6_7"                                        ) \
    x(SM_6_8,                                   "sm_6_8"                                        ) \
    x(SM_6_9,                                   "sm_6_9"                                        ) \
    x(SM_6_10,                                  "sm_6_10"                                       ) \
    x(Half,                                     "half"                                          ) \
    x(Double,                                   "double"                                        ) \
    x(Int16,                                    "int16"                                         ) \
    x(Int64,                                    "int64"                                         ) \
    x(AtomicFloat,                              "atomic-float"                                  ) \
    x(AtomicHalf,                               "atomic-half"                                   ) \
    x(AtomicInt64,                              "atomic-int64"                                  ) \
    x(WaveOps,                                  "wave-ops"                                      ) \
    x(MeshShader,                               "mesh-shader"                                   ) \
    x(Pointer,                                  "has-ptr"                                       ) \
    x(Float8,                                   "fp8"                                           ) \
    x(Bfloat16,                                 "bfloat16"                                      ) \
    /* D3D12 specific features */                                                                 \
    x(ConservativeRasterization1,               "conservative-rasterization-1"                  ) \
    x(ConservativeRasterization2,               "conservative-rasterization-2"                  ) \
    x(ConservativeRasterization3,               "conservative-rasterization-3"                  ) \
    x(ProgrammableSamplePositions1,             "programmable-sample-positions-1"               ) \
    x(ProgrammableSamplePositions2,             "programmable-sample-positions-2"               ) \
    x(LinearAlgebra1,                           "linear-algebra-1"                              ) \
    /* Vulkan specific features */                                                                \
    x(ShaderResourceMinLod,                     "shader-resource-min-lod"                       ) \
    x(ShaderAbort,                              "shader-abort"                                  ) \
    x(SubgroupPartitionedEXT,                   "subgroup-partitioned-ext"                      ) \
    /* VK_NV_cooperative_matrix2 subfeatures (reported independently) */                         \
    x(CooperativeMatrixReductions,              "cooperative-matrix-reductions"                 ) \
    x(CooperativeMatrixConversions,             "cooperative-matrix-conversions"                ) \
    x(CooperativeMatrixPerElementOperations,    "cooperative-matrix-per-element-operations"     ) \
    x(CooperativeMatrixTensorAddressing,        "cooperative-matrix-tensor-addressing"          ) \
    x(CooperativeMatrixBlockLoads,              "cooperative-matrix-block-loads"                ) \
    /* Metal specific features */                                                                 \
    x(ArgumentBufferTier2,                      "argument-buffer-tier-2"                        ) \
    x(ResidencySet,                             "residency-set"                                 ) \
    /* CUDA specific features */                                                                  \
    x(AtomicBfloat16,                           "atomic-bfloat16"                               )
// clang-format on

#define SLANG_RHI_FEATURE_X(e, _) e,
enum class Feature
{
    SLANG_RHI_FEATURES(SLANG_RHI_FEATURE_X) _Count,
};
#undef SLANG_RHI_FEATURE_X


// TODO: Is this actually a flag when there are no bit fields?
enum class AccessFlag
{
    None,
    Read,
    Write,
};

class IPersistentCache;

struct CompilationReport
{
    /// Time point in nanoseconds.
    typedef uint64_t TimePoint;

    struct CacheKeyDigest
    {
        /// Digest type, or None if a cache key is unavailable.
        enum class Type : uint8_t
        {
            None,
            SHA1,
        };

        Type type;
        /// SHA-1 digest bytes, or zeroes when type is None.
        uint8_t bytes[20];
    };

    struct EntryPointReport
    {
        char name[128];
        TimePoint startTime;
        TimePoint endTime;
        double createTime;
        double compileTime;
        double compileSlangTime;
        double compileDownstreamTime;
        bool isCached;
        size_t cacheSize;
        /// Stable digest of the opaque persistent shader-cache key.
        CacheKeyDigest cacheKey;
    };

    enum class PipelineType
    {
        Render,
        Compute,
        RayTracing
    };

    struct PipelineReport
    {
        PipelineType type;
        TimePoint startTime;
        TimePoint endTime;
        double createTime;
        bool isCached;
        size_t cacheSize;
        /// Stable digest of the opaque persistent pipeline-cache key.
        CacheKeyDigest cacheKey;
    };

    /// Shader program label.
    char label[128];
    /// Shader program is currently alive.
    bool alive;
    /// Total time spent creating the shader program (seconds).
    double createTime;
    /// Total time spent compiling entry points (seconds).
    double compileTime;
    /// Total time spent in the slang compiler backend (seconds).
    double compileSlangTime;
    /// Total time spent in the downstream compiler (seconds).
    double compileDownstreamTime;
    /// Total time spent creating pipelines (seconds).
    double createPipelineTime;

    /// Entry points compilation reports.
    const EntryPointReport* entryPointReports;
    /// Number of entry point compilation reports.
    uint32_t entryPointReportCount;

    /// Pipelines creation reports.
    const PipelineReport* pipelineReports;
    /// Number of pipeline creation reports.
    uint32_t pipelineReportCount;
};

struct CompilationReportList
{
    const CompilationReport* reports;
    uint32_t reportCount;
};

/// Defines how linking should be performed for a shader program.
enum class LinkingStyle
{
    // Compose all entry-points in a single program, then compile all entry-points together with the same
    // set of root shader arguments.
    SingleProgram,

    // Link and compile each entry-point individually, potentially with different specializations.
    SeparateEntryPointCompilation
};

struct ShaderProgramDesc
{
    static constexpr StructType kStructType = StructType::ShaderProgramDesc;
    StructType type = kStructType;
    const void* next = nullptr;

    // TODO: Tess doesn't like this but doesn't know what to do about it
    // The linking style of this program.
    LinkingStyle linkingStyle = LinkingStyle::SingleProgram;

    // The global scope or a Slang composite component that represents the entire program.
    slang::IComponentType* slangGlobalScope = nullptr;

    // An array of Slang entry points. The size of the array must be `slangEntryPointCount`.
    // Each element must define only 1 Slang EntryPoint.
    // The global scope and all entry points must come from the same Slang session.
    slang::IComponentType** slangEntryPoints = nullptr;

    // Number of separate entry point components in the `slangEntryPoints` array to link in.
    // If set to 0, then `slangGlobalScope` must contain Slang EntryPoint components.
    // If not 0, then `slangGlobalScope` must not contain any EntryPoint components.
    uint32_t slangEntryPointCount = 0;

    const char* label = nullptr;

    // Select an explicit Slang entry-point uniform layout group for a Vulkan pipeline.
    // Requires SingleProgram linking. UINT32_MAX preserves legacy program behavior.
    uint32_t entryPointUniformLayoutGroupIndex = UINT32_MAX;

    // Optional subset of the selected group, using the final Slang program's entry-point
    // indices. An empty list selects the entire group. Root shader objects retain the
    // full program's entry-point indices and descriptor layout, including unselected stages.
    const uint32_t* selectedEntryPointIndices = nullptr;
    uint32_t selectedEntryPointCount = 0;

    /// Bind ray-tracing entry-point ordinary uniforms from each shader table record.
    /// Supported on Vulkan and D3D12 with SingleProgram linking. Entry-point uniforms
    /// must contain ordinary data only; bind resources globally or use DescriptorHandle.
    /// Supply immutable per-record values through ShaderTableDesc's ShaderRecordData arrays.
    /// Hit-group stages may have independent uniforms; query getShaderRecordLayout to pack them.
    /// D3D12 currently caps combined local uniform data at 512 bytes due to a driver blocker.
    bool useRayTracingShaderRecordParameters = false;
};

class IShaderProgram : public ISlangUnknown
{
    SLANG_COM_INTERFACE(0x19cabd0d, 0xf3e3, 0x4b3d, {0x93, 0x43, 0xea, 0xcc, 0x00, 0x1e, 0xc5, 0xf2});

public:
    virtual SLANG_NO_THROW const ShaderProgramDesc& SLANG_MCALL getDesc() = 0;
    virtual SLANG_NO_THROW Result SLANG_MCALL getCompilationReport(ISlangBlob** outReportBlob) = 0;

    /// Returns the linked Slang component used for program reflection.
    /// With SeparateEntryPointCompilation this returns the original global scope, which may be null.
    ///
    /// The returned pointer is borrowed and remains valid while this shader program is alive.
    /// It can be passed as the owner to `IDevice::createShaderObjectFromType()` or
    /// `IDevice::createShaderObjectFromTypeLayout()`.
    virtual SLANG_NO_THROW slang::IComponentType* SLANG_MCALL getSlangComponentType() = 0;

    virtual SLANG_NO_THROW slang::TypeReflection* SLANG_MCALL findTypeByName(const char* name) = 0;
};

// clang-format on

// TODO: This should be generated from above
// TODO: enum class should be explicitly uint32_t or whatever's appropriate
/// Different formats of things like pixels or elements of vertices
enum class Format
{
    // D3D formats omitted: 19-22, 44-47, 65-66, 68-70, 73, 76, 79, 82, 88-89, 92-94, 97, 100-114
    // These formats are omitted due to lack of a corresponding Vulkan format. D24_UNORM_S8_UINT (DXGI_FORMAT 45)
    // has a matching Vulkan format but is also omitted as it is only supported by Nvidia.
    Undefined,

    R8Uint,
    R8Sint,
    R8Unorm,
    R8Snorm,

    RG8Uint,
    RG8Sint,
    RG8Unorm,
    RG8Snorm,

    RGBA8Uint,
    RGBA8Sint,
    RGBA8Unorm,
    RGBA8UnormSrgb,
    RGBA8Snorm,

    BGRA8Unorm,
    BGRA8UnormSrgb,
    BGRX8Unorm,
    BGRX8UnormSrgb,

    R16Uint,
    R16Sint,
    R16Unorm,
    R16Snorm,
    R16Float,

    RG16Uint,
    RG16Sint,
    RG16Unorm,
    RG16Snorm,
    RG16Float,

    RGBA16Uint,
    RGBA16Sint,
    RGBA16Unorm,
    RGBA16Snorm,
    RGBA16Float,

    R32Uint,
    R32Sint,
    R32Float,

    RG32Uint,
    RG32Sint,
    RG32Float,

    RGB32Uint,
    RGB32Sint,
    RGB32Float,

    RGBA32Uint,
    RGBA32Sint,
    RGBA32Float,

    R64Uint,
    R64Sint,

    BGRA4Unorm,
    B5G6R5Unorm,
    BGR5A1Unorm,

    RGB9E5Ufloat,
    RGB10A2Uint,
    RGB10A2Unorm,
    R11G11B10Float,

    // Depth/stencil formats
    D32Float,
    D16Unorm,
    D32FloatS8Uint,

    // Compressed formats
    BC1Unorm,
    BC1UnormSrgb,
    BC2Unorm,
    BC2UnormSrgb,
    BC3Unorm,
    BC3UnormSrgb,
    BC4Unorm,
    BC4Snorm,
    BC5Unorm,
    BC5Snorm,
    BC6HUfloat,
    BC6HSfloat,
    BC7Unorm,
    BC7UnormSrgb,

    // ASTC compressed formats
    ASTC4x4Unorm,
    ASTC4x4UnormSrgb,
    ASTC6x6Unorm,
    ASTC6x6UnormSrgb,
    ASTC8x8Unorm,
    ASTC8x8UnormSrgb,

    _Count,
};

enum class FormatKind
{
    Integer,
    Normalized,
    Float,
    DepthStencil,
};

enum class IndexFormat
{
    Uint16,
    Uint32,
};

// TODO: Aspect = Color, Depth, Stencil, etc.
// TODO: Channel = R, G, B, A, D, S, etc.
// TODO: Pick : pixel or texel
// TODO: Block is a good term for what it is
// TODO: Width/Height/Depth/whatever should not be used. We should use extentX, extentY, etc.
struct FormatInfo
{
    /// Format type.
    Format format;
    /// Format name.
    const char* name;
    /// Slang format name (used in [format("xxx")] attribute).
    /// nullptr if the format doesn't have a slang name.
    const char* slangName;
    /// The kind of format.
    FormatKind kind;
    /// The amount of channels in the format. Only set if the channelType is set.
    uint8_t channelCount;
    /// One of SlangScalarType None if type isn't made up of elements of type. TODO: Change to uint32_t?
    uint8_t channelType;
    /// The size of a block in bytes.
    uint8_t blockSizeInBytes;
    /// The number of pixels contained in a block.
    uint8_t pixelsPerBlock;
    /// The width of a block in pixels.
    uint8_t blockWidth;
    /// The height of a block in pixels.
    uint8_t blockHeight;

    bool hasRed : 1;
    bool hasGreen : 1;
    bool hasBlue : 1;
    bool hasAlpha : 1;
    bool hasDepth : 1;
    bool hasStencil : 1;
    bool isSigned : 1;
    bool isSrgb : 1;
    bool isCompressed : 1;
    bool supportsNonPowerOf2 : 1;
};

enum class FormatSupport
{
    None = 0x0,

    CopySource = 0x1,
    CopyDestination = 0x2,

    Texture = 0x4,
    DepthStencil = 0x8,
    RenderTarget = 0x10,
    Blendable = 0x20,
    Multisampling = 0x40,
    Resolvable = 0x80,

    ShaderLoad = 0x100,
    ShaderSample = 0x200,
    ShaderUavLoad = 0x400,
    ShaderUavStore = 0x800,
    ShaderAtomic = 0x1000,

    Buffer = 0x2000,
    IndexBuffer = 0x4000,
    VertexBuffer = 0x8000,
};
SLANG_RHI_ENUM_CLASS_OPERATORS(FormatSupport);

enum class InputSlotClass
{
    PerVertex,
    PerInstance
};

enum class PrimitiveTopology
{
    PointList,
    LineList,
    LineStrip,
    TriangleList,
    TriangleStrip,
    PatchList,
};

enum class ResourceState
{
    Undefined,
    General,
    VertexBuffer,
    IndexBuffer,
    ConstantBuffer,
    StreamOutput,
    ShaderResource,
    UnorderedAccess,
    RenderTarget,
    DepthRead,
    DepthWrite,
    Present,
    IndirectArgument,
    CopySource,
    CopyDestination,
    ResolveSource,
    ResolveDestination,
    AccelerationStructureRead,
    AccelerationStructureWrite,
    AccelerationStructureBuildInput,
    AccelerationStructureBuildScratch,
    MicromapBuildInput,
    MicromapRead,
    MicromapWrite,
};

/// Describes how memory for the resource should be allocated for CPU access.
enum class MemoryType
{
    DeviceLocal,
    Upload,
    ReadBack,
};

enum class NativeHandleType
{
    Undefined = 0x00000000,

    Win32 = 0x00000001,
    FileDescriptor = 0x00000002,

    D3D11DeviceContext = 0x00010001,

    D3D12Device = 0x00020001,
    D3D12CommandQueue = 0x00020002,
    D3D12GraphicsCommandList = 0x00020003,
    D3D12Resource = 0x00020004,
    D3D12PipelineState = 0x00020005,
    D3D12StateObject = 0x00020006,
    D3D12CpuDescriptorHandle = 0x00020007,
    D3D12Fence = 0x00020008,
    D3D12DeviceAddress = 0x00020009,
    D3D12Heap = 0x0002000a,

    VkDevice = 0x00030001,
    VkPhysicalDevice = 0x00030002,
    VkInstance = 0x00030003,
    VkQueue = 0x00030004,
    VkCommandBuffer = 0x00030005,
    VkBuffer = 0x00030006,
    VkImage = 0x00030007,
    VkImageView = 0x00030008,
    VkAccelerationStructureKHR = 0x00030009,
    VkSampler = 0x0003000a,
    VkPipeline = 0x0003000b,
    VkSemaphore = 0x0003000c,
    VkMicromapEXT = 0x0003000d,
    VkDeviceMemory = 0x0003000e,

    MTLDevice = 0x00040001,
    MTLCommandQueue = 0x00040002,
    MTLCommandBuffer = 0x00040003,
    MTLTexture = 0x00040004,
    MTLBuffer = 0x00040005,
    MTLComputePipelineState = 0x00040006,
    MTLRenderPipelineState = 0x00040007,
    MTLSharedEvent = 0x00040008,
    MTLSamplerState = 0x00040009,
    MTLAccelerationStructure = 0x0004000a,
    MTLHeap = 0x0004000b,

    CUdevice = 0x00050001,
    CUdeviceptr = 0x00050002,
    CUstream = 0x00050003,
    CUmodule = 0x00050004,
    CUarray = 0x00050005,
    CUmipmappedArray = 0x00050006,
    CUtexObject = 0x00050007,
    CUsurfaceObject = 0x00050008,
    CUcontext = 0x00050009,

    OptixDeviceContext = 0x00060001,
    OptixTraversableHandle = 0x00060002,
    OptixModule = 0x00060003,
    OptixPipeline = 0x00060004,

    WGPUDevice = 0x00070001,
    WGPUBuffer = 0x00070002,
    WGPUTexture = 0x00070003,
    WGPUSampler = 0x00070004,
    WGPURenderPipeline = 0x00070005,
    WGPUComputePipeline = 0x00070006,
    WGPUQueue = 0x00070007,
    WGPUCommandBuffer = 0x00070008,
    WGPUTextureView = 0x00070009,
    WGPUCommandEncoder = 0x0007000a,
};

struct NativeHandle
{
    NativeHandleType type = NativeHandleType::Undefined;
    uint64_t value = 0;

    explicit operator bool() const { return type != NativeHandleType::Undefined; }
};

enum class DescriptorHandleType
{
    Undefined,
    Buffer,
    RWBuffer,
    Texture,
    RWTexture,
    Sampler,
    CombinedTextureSampler,
    AccelerationStructure,
};

enum class DescriptorHandleAccess
{
    Read,
    ReadWrite,
};

struct DescriptorHandle
{
    DescriptorHandleType type = DescriptorHandleType::Undefined;
    uint64_t value;

    explicit operator bool() const { return type != DescriptorHandleType::Undefined; }
};

struct InputElementDesc
{
    /// The name of the corresponding parameter in shader code.
    const char* semanticName;
    /// The index of the corresponding parameter in shader code. Only needed if multiple parameters share a semantic
    /// name.
    uint32_t semanticIndex;
    /// The format of the data being fetched for this element.
    Format format;
    /// The offset in bytes of this element from the start of the corresponding chunk of vertex stream data.
    uint32_t offset;
    /// The index of the vertex stream to fetch this element's data from.
    uint32_t bufferSlotIndex;
};

struct VertexStreamDesc
{
    /// The stride in bytes for this vertex stream.
    uint32_t stride;
    /// Whether the stream contains per-vertex or per-instance data.
    InputSlotClass slotClass;
    /// How many instances to draw per chunk of data.
    uint32_t instanceDataStepRate;
};

struct InputLayoutDesc
{
    static constexpr StructType kStructType = StructType::InputLayoutDesc;
    StructType structType = kStructType;
    const void* next = nullptr;

    const InputElementDesc* inputElements = nullptr;
    uint32_t inputElementCount = 0;
    const VertexStreamDesc* vertexStreams = nullptr;
    uint32_t vertexStreamCount = 0;
};

// Declare opaque type
class IInputLayout : public ISlangUnknown
{
    SLANG_COM_INTERFACE(0x8957d16c, 0xdbc6, 0x4bb4, {0xb9, 0xa4, 0x8e, 0x22, 0xa1, 0xe8, 0xcc, 0x72});
};

class IResource : public ISlangUnknown
{
    SLANG_COM_INTERFACE(0xa8dd4704, 0xf000, 0x4278, {0x83, 0x4d, 0x29, 0x4c, 0xef, 0xfe, 0x95, 0x93});

public:
    virtual SLANG_NO_THROW Result SLANG_MCALL getNativeHandle(NativeHandle* outHandle) = 0;
};

enum class CpuAccessMode
{
    Read,
    Write,
};

struct BufferRange
{
    /// Offset in bytes.
    uint64_t offset = 0;
    /// Size in bytes.
    uint64_t size = 0;

    bool operator==(const BufferRange& other) const { return offset == other.offset && size == other.size; }
    bool operator!=(const BufferRange& other) const { return !(*this == other); }
};

static const BufferRange kEntireBuffer = BufferRange{0ull, ~0ull};

enum class BufferUsage
{
    None = 0,
    VertexBuffer = (1 << 0),
    IndexBuffer = (1 << 1),
    ConstantBuffer = (1 << 2),
    ShaderResource = (1 << 3),
    UnorderedAccess = (1 << 4),
    IndirectArgument = (1 << 5),
    CopySource = (1 << 6),
    CopyDestination = (1 << 7),
    AccelerationStructure = (1 << 8),
    AccelerationStructureBuildInput = (1 << 9),
    MicromapBuildInput = (1 << 10),
    MicromapStorage = (1 << 11),
    ShaderTable = (1 << 12),
    Shared = (1 << 13),
};
SLANG_RHI_ENUM_CLASS_OPERATORS(BufferUsage);

class IResourceHeap;

struct BufferDesc
{
    static constexpr StructType kStructType = StructType::BufferDesc;
    StructType structType = kStructType;
    const void* next = nullptr;

    /// Total size in bytes.
    uint64_t size = 0;
    /// Get the element stride. If > 0, this is a structured buffer.
    uint32_t elementSize = 0;
    /// Format used for typed views.
    Format format = Format::Undefined;

    MemoryType memoryType = MemoryType::DeviceLocal;

    BufferUsage usage = BufferUsage::None;
    ResourceState defaultState = ResourceState::Undefined;

    /// Optional heap for explicit placement. Null requests a committed allocation.
    /// The resource retains the heap allocation. Initial data writes the heap immediately and
    /// must not overlap an active resource; without initial data, call aliasResources before use.
    /// Creation-only: getDesc() returns null for heap and zero for heapOffset.
    IResourceHeap* heap = nullptr;
    /// Byte offset in heap, aligned to the resource's memory requirements. Ignored if heap is null.
    Offset heapOffset = 0;

    /// The name of the buffer for debugging purposes.
    const char* label = nullptr;
};

class IBuffer : public IResource
{
    SLANG_COM_INTERFACE(0xf3eeb08f, 0xa0cc, 0x4eea, {0x93, 0xfd, 0x2a, 0xfe, 0x95, 0x1c, 0x7f, 0x63});

public:
    virtual SLANG_NO_THROW const BufferDesc& SLANG_MCALL getDesc() = 0;
    virtual SLANG_NO_THROW Result SLANG_MCALL getSharedHandle(NativeHandle* outHandle) = 0;
    virtual SLANG_NO_THROW DeviceAddress SLANG_MCALL getDeviceAddress() = 0;
    virtual SLANG_NO_THROW Result SLANG_MCALL getDescriptorHandle(
        DescriptorHandleAccess access,
        Format format,
        BufferRange range,
        DescriptorHandle* outHandle
    ) = 0;
};

struct DepthStencilClearValue
{
    float depth = 1.0f;
    uint32_t stencil = 0;
};

union ColorClearValue
{
    float floatValues[4];
    uint32_t uintValues[4];
    int32_t intValues[4];
};

struct ClearValue
{
    ColorClearValue color = {{0.0f, 0.0f, 0.0f, 0.0f}};
    DepthStencilClearValue depthStencil;
};

enum class TextureUsage
{
    None = 0,
    ShaderResource = (1 << 0),
    UnorderedAccess = (1 << 1),
    RenderTarget = (1 << 2),
    DepthStencil = (1 << 3),
    Present = (1 << 4),
    CopySource = (1 << 5),
    CopyDestination = (1 << 6),
    ResolveSource = (1 << 7),
    ResolveDestination = (1 << 8),
    Typeless = (1 << 9),
    Shared = (1 << 10),
};
SLANG_RHI_ENUM_CLASS_OPERATORS(TextureUsage);

enum class TextureType
{
    Texture1D,
    Texture1DArray,
    Texture2D,
    Texture2DArray,
    Texture2DMS,
    Texture2DMSArray,
    Texture3D,
    TextureCube,
    TextureCubeArray,
};

enum class TextureDimension
{
    Texture1D,
    Texture2D,
    Texture3D,
    TextureCube,
};

inline TextureDimension getTextureDimension(TextureType type)
{
    switch (type)
    {
    case TextureType::Texture1D:
    case TextureType::Texture1DArray:
        return TextureDimension::Texture1D;
    case TextureType::Texture2D:
    case TextureType::Texture2DArray:
    case TextureType::Texture2DMS:
    case TextureType::Texture2DMSArray:
        return TextureDimension::Texture2D;
    case TextureType::Texture3D:
        return TextureDimension::Texture3D;
    case TextureType::TextureCube:
    case TextureType::TextureCubeArray:
        return TextureDimension::TextureCube;
    default:
        return TextureDimension::Texture2D;
    }
}

enum class TextureAspect : uint32_t
{
    All = 0,
    DepthOnly = 1,
    StencilOnly = 2,
};

struct SubresourceRange
{
    /// First layer to use.
    /// For cube textures this should be a multiple of 6.
    uint32_t layer;
    /// Number of layers to use.
    /// For cube textures this should be a multiple of 6.
    /// Use kAllLayers to use all remaining layers.
    uint32_t layerCount;
    /// First mip level to use.
    uint32_t mip;
    /// Number of mip levels to use
    /// Use kAllMips to use all remaining mip levels.
    uint32_t mipCount;

    bool operator==(const SubresourceRange& other) const
    {
        return layer == other.layer && layerCount == other.layerCount && mip == other.mip && mipCount == other.mipCount;
    }
    bool operator!=(const SubresourceRange& other) const { return !(*this == other); }
};

static const SubresourceRange kEntireTexture = SubresourceRange{0, 0xffffffff, 0, 0xffffffff};

static const size_t kDefaultAlignment = 0xffffffff;

/// Data for a single subresource of a texture.
///
/// Each subresource is a tensor with `1 <= rank <= 3`,
/// where the rank is deterined by the base shape of the
/// texture (Buffer, 1D, 2D, 3D, or Cube). For the common
/// case of a 2D texture, `rank == 2` and each subresource
/// is a 2D image.
///
/// Subresource tensors must be stored in a row-major layout,
/// so that the X axis strides over texels, the Y axis strides
/// over 1D rows of texels, and the Z axis strides over 2D
/// "layers" of texels.
///
/// For a texture with multiple mip levels or array elements,
/// each mip level and array element is stored as a distinct
/// subresource. When indexing into an array of subresources,
/// the index of a subresoruce for mip level `m` and array
/// index `a` is `m + a*mipCount`.
///
struct SubresourceData
{
    /// Pointer to texel data for the subresource tensor.
    const void* data;

    /// Stride in bytes between rows of the subresource tensor.
    ///
    /// This is the number of bytes to add to a pointer to a texel
    /// at (X,Y,Z) to get to a texel at (X,Y+1,Z).
    ///
    /// Devices may not support all possible values for `strideY`.
    /// In particular, they may only support strictly positive strides.
    ///
    Size rowPitch;

    /// Stride in bytes between layers of the subresource tensor.
    ///
    /// This is the number of bytes to add to a pointer to a texel
    /// at (X,Y,Z) to get to a texel at (X,Y,Z+1).
    ///
    /// Devices may not support all possible values for `strideZ`.
    /// In particular, they may only support strictly positive strides.
    ///
    Size slicePitch;
};

static const uint32_t kRemainingTextureSize = 0xffffffff;
struct Offset3D
{
    uint32_t x = 0;
    uint32_t y = 0;
    uint32_t z = 0;
    Offset3D() = default;
    Offset3D(uint32_t _x, uint32_t _y, uint32_t _z)
        : x(_x)
        , y(_y)
        , z(_z)
    {
    }

    bool operator==(const Offset3D& other) const { return x == other.x && y == other.y && z == other.z; }
    bool operator!=(const Offset3D& other) const { return !(*this == other); }

    bool isZero() const { return x == 0 && y == 0 && z == 0; }
};

struct Extent3D
{
    /// Width in pixels.
    uint32_t width = 0;
    /// Height in pixels (if 2d or 3d).
    uint32_t height = 0;
    /// Depth (if 3d).
    uint32_t depth = 0;

    static Extent3D kWholeTexture;

    inline bool operator==(const Extent3D& other) const
    {
        return width == other.width && height == other.height && depth == other.depth;
    }

    inline bool isWholeTexture() const { return *this == kWholeTexture; }
};

/// Layout of a single subresource in a texture. (see also SubresourceData)
struct SubresourceLayout
{
    /// Dimensions of the subresource (in texels).
    Extent3D size;

    /// Stride in bytes between columns (i.e. blocks of pixels) of the subresource tensor.
    Size colPitch;

    /// Stride in bytes between rows of the subresource tensor.
    Size rowPitch;

    /// Stride in bytes between layers of the subresource tensor.
    Size slicePitch;

    /// Overall size required to fit the subresource data (typically size.z*strideZ).
    Size sizeInBytes;

    /// Block width in texels (1 for uncompressed formats).
    Size blockWidth;

    /// Block height in texels (1 for uncompressed formats).
    Size blockHeight;

    /// Number of rows. Will match size.height for uncompressed formats. For compressed
    /// formats, this will be alignUp(size.height, blockHeight)/blockHeight.
    Size rowCount;
};

class ISampler;

static const uint32_t kAllLayers = 0xffffffff;
static const uint32_t kAllMips = 0xffffffff;
static const SubresourceRange kAllSubresources = {0, kAllLayers, 0, kAllMips};

struct TextureDesc
{
    static constexpr StructType kStructType = StructType::TextureDesc;
    StructType structType = kStructType;
    const void* next = nullptr;

    TextureType type = TextureType::Texture2D;

    /// Size of the texture.
    Extent3D size = {1, 1, 1};
    /// Array length.
    uint32_t arrayLength = 1;
    /// Number of mip levels.
    /// Set to kAllMips to create all mip levels.
    uint32_t mipCount = 1;

    /// The resources format.
    Format format = Format::Undefined;

    /// Number of samples per pixel.
    uint32_t sampleCount = 1;
    /// The quality measure for the samples.
    uint32_t sampleQuality = 0;

    MemoryType memoryType = MemoryType::DeviceLocal;

    TextureUsage usage = TextureUsage::None;
    ResourceState defaultState = ResourceState::Undefined;

    const ClearValue* optimalClearValue = nullptr;

    /// Default sampler to use for the texture.
    /// This specifies the sampler for combined texture/sampler descriptor handles
    /// when calling getCombinedTextureSamplerDescriptorHandle().
    /// On CUDA, texture objects are always combined texture/sampler objects,
    /// so this sampler is used for all texture access.
    /// If not specified, tri-linear filtering and wrap addressing mode will be used.
    ISampler* sampler = nullptr;

    /// Optional heap for explicit placement. Null requests a committed allocation.
    /// The resource retains the heap allocation. Initial data writes the heap immediately and
    /// must not overlap an active resource; without initial data, call aliasResources before use.
    /// Creation-only: getDesc() returns null for heap and zero for heapOffset.
    IResourceHeap* heap = nullptr;
    /// Byte offset in heap, aligned to the resource's memory requirements. Ignored if heap is null.
    Offset heapOffset = 0;

    /// The name of the texture for debugging purposes.
    const char* label = nullptr;

    uint32_t getLayerCount() const
    {
        return (type == TextureType::TextureCube || type == TextureType::TextureCubeArray) ? arrayLength * 6
                                                                                           : arrayLength;
    }
    uint32_t getSubresourceCount() const { return mipCount * getLayerCount(); }
};

struct TextureViewDesc
{
    static constexpr StructType kStructType = StructType::TextureViewDesc;
    StructType structType = kStructType;
    const void* next = nullptr;

    Format format = Format::Undefined;
    TextureAspect aspect = TextureAspect::All;
    SubresourceRange subresourceRange = kEntireTexture;

    /// Sampler to use for the texture view.
    /// This specifies the sampler for combined texture/sampler descriptor handles
    /// when calling getCombinedTextureSamplerDescriptorHandle().
    /// On CUDA, texture objects are always combined texture/sampler objects,
    /// so this sampler is used for all texture access.
    /// If not specified, the default sampler from the texture will be used.
    ISampler* sampler = nullptr;

    const char* label = nullptr;
};

class ITextureView;

class ITexture : public IResource
{
    SLANG_COM_INTERFACE(0x423090a2, 0x8be7, 0x4421, {0x98, 0x71, 0x7e, 0xe2, 0x63, 0xf4, 0xea, 0x3d});

public:
    virtual SLANG_NO_THROW const TextureDesc& SLANG_MCALL getDesc() = 0;
    virtual SLANG_NO_THROW Result SLANG_MCALL getSharedHandle(NativeHandle* outHandle) = 0;
    virtual SLANG_NO_THROW Result SLANG_MCALL createView(
        const TextureViewDesc& desc,
        ITextureView** outTextureView
    ) = 0;

    inline ComPtr<ITextureView> createView(const TextureViewDesc& desc)
    {
        ComPtr<ITextureView> view;
        SLANG_RETURN_NULL_ON_FAIL(createView(desc, view.writeRef()));
        return view;
    }

    virtual SLANG_NO_THROW Result SLANG_MCALL getDefaultView(ITextureView** outTextureView) = 0;

    inline ComPtr<ITextureView> getDefaultView()
    {
        ComPtr<ITextureView> view;
        SLANG_RETURN_NULL_ON_FAIL(getDefaultView(view.writeRef()));
        return view;
    }

    /// Get layout of a subresource with given packing. If rowAlignment is kDefaultAlignment, uses the platform's
    /// minimal texture row alignment for buffer upload/download.
    virtual SLANG_NO_THROW Result SLANG_MCALL getSubresourceLayout(
        uint32_t mip,
        size_t rowAlignment,
        SubresourceLayout* outLayout
    ) = 0;

    /// Helper to get layout of a subresource with platform's minimal texture row alignment.
    inline Result getSubresourceLayout(uint32_t mip, SubresourceLayout* outLayout)
    {
        return getSubresourceLayout(mip, kDefaultAlignment, outLayout);
    }
};

class ITextureView : public IResource
{
    SLANG_COM_INTERFACE(0xe6078d78, 0x3bd3, 0x40e8, {0x90, 0x42, 0x3b, 0x5e, 0x0c, 0x45, 0xde, 0x1f});

public:
    virtual SLANG_NO_THROW const TextureViewDesc& SLANG_MCALL getDesc() = 0;
    virtual SLANG_NO_THROW ITexture* SLANG_MCALL getTexture() = 0;
    virtual SLANG_NO_THROW Result SLANG_MCALL getDescriptorHandle(
        DescriptorHandleAccess access,
        DescriptorHandle* outHandle
    ) = 0;
    virtual SLANG_NO_THROW Result SLANG_MCALL getCombinedTextureSamplerDescriptorHandle(
        DescriptorHandle* outHandle
    ) = 0;
};

enum class ComparisonFunc : uint8_t
{
    Never,
    Less,
    Equal,
    LessEqual,
    Greater,
    NotEqual,
    GreaterEqual,
    Always,
};

enum class TextureFilteringMode
{
    Point,
    Linear,
};

enum class TextureAddressingMode
{
    Wrap,
    ClampToEdge,
    ClampToBorder,
    MirrorRepeat,
    MirrorOnce,
};

enum class TextureReductionOp
{
    Average,
    Comparison,
    Minimum,
    Maximum,
};

struct SamplerDesc
{
    static constexpr StructType kStructType = StructType::SamplerDesc;
    StructType structType = kStructType;
    const void* next = nullptr;

    TextureFilteringMode minFilter = TextureFilteringMode::Linear;
    TextureFilteringMode magFilter = TextureFilteringMode::Linear;
    TextureFilteringMode mipFilter = TextureFilteringMode::Linear;
    TextureReductionOp reductionOp = TextureReductionOp::Average;
    TextureAddressingMode addressU = TextureAddressingMode::Wrap;
    TextureAddressingMode addressV = TextureAddressingMode::Wrap;
    TextureAddressingMode addressW = TextureAddressingMode::Wrap;
    float mipLODBias = 0.0f;
    uint32_t maxAnisotropy = 1;
    ComparisonFunc comparisonFunc = ComparisonFunc::Never;
    float borderColor[4] = {0.f, 0.f, 0.f, 0.f};
    float minLOD = 0.0f;
    float maxLOD = 1000.0f;

    const char* label = nullptr;
};

class ISampler : public IResource
{
    SLANG_COM_INTERFACE(0x0ce3b435, 0x5fdb, 0x4335, {0xaf, 0x43, 0xe0, 0x2d, 0x8b, 0x80, 0x13, 0xbc});

public:
    virtual SLANG_NO_THROW const SamplerDesc& SLANG_MCALL getDesc() = 0;
    virtual SLANG_NO_THROW Result SLANG_MCALL getDescriptorHandle(DescriptorHandle* outHandle) = 0;
};

struct BufferOffsetPair
{
    IBuffer* buffer = nullptr;
    Offset offset = 0;

    BufferOffsetPair() = default;
    BufferOffsetPair(IBuffer* buffer, Offset offset = 0)
        : buffer(buffer)
        , offset(offset)
    {
    }
    BufferOffsetPair(ComPtr<IBuffer> buffer, Offset offset = 0)
        : buffer(buffer.get())
        , offset(offset)
    {
    }

    explicit operator bool() const { return buffer != nullptr; }
    bool operator==(const BufferOffsetPair& rhs) const { return buffer == rhs.buffer && offset == rhs.offset; }
    bool operator!=(const BufferOffsetPair& rhs) const { return !(*this == rhs); }

    DeviceAddress getDeviceAddress() const { return buffer->getDeviceAddress() + offset; }
    size_t getSize() const { return buffer->getDesc().size - offset; }
};

/// Opaque unique handle to an acceleration structure.
struct AccelerationStructureHandle
{
    uint64_t value = {};
};

enum class AccelerationStructureGeometryFlags
{
    None = 0,
    Opaque = (1 << 0),
    NoDuplicateAnyHitInvocation = (1 << 1)
};
SLANG_RHI_ENUM_CLASS_OPERATORS(AccelerationStructureGeometryFlags);

// The enum values are kept consistent with D3D12_RAYTRACING_INSTANCE_FLAGS
// and VkGeometryInstanceFlagBitsKHR.
enum class AccelerationStructureInstanceFlags : uint32_t
{
    None = 0,
    TriangleFacingCullDisable = (1 << 0),
    TriangleFrontCounterClockwise = (1 << 1),
    ForceOpaque = (1 << 2),
    NoOpaque = (1 << 3),
    ForceOpacityMicromap2State = (1 << 4),
    DisableOpacityMicromaps = (1 << 5),
};
SLANG_RHI_ENUM_CLASS_OPERATORS(AccelerationStructureInstanceFlags);

enum class AccelerationStructureInstanceDescType
{
    Generic,
    D3D12,
    Vulkan,
    Optix,
    Metal
};

/// Generic instance descriptor.
/// The layout of this struct is intentionally consistent with D3D12_RAYTRACING_INSTANCE_DESC
/// and VkAccelerationStructureInstanceKHR for fast conversion.
struct AccelerationStructureInstanceDescGeneric
{
    float transform[3][4];
    uint32_t instanceID : 24;
    uint32_t instanceMask : 8;
    uint32_t instanceContributionToHitGroupIndex : 24;
    AccelerationStructureInstanceFlags flags : 8;
    AccelerationStructureHandle accelerationStructure;
};

struct AccelerationStructureAABB
{
    float minX;
    float minY;
    float minZ;
    float maxX;
    float maxY;
    float maxZ;
};

enum class AccelerationStructureBuildInputType
{
    Instances,
    Triangles,
    ProceduralPrimitives,
    Spheres,
    LinearSweptSpheres,
};

struct AccelerationStructureBuildInputInstances
{
    BufferOffsetPair instanceBuffer;
    uint32_t instanceStride;
    uint32_t instanceCount;
};

inline constexpr uint32_t kMaxAccelerationStructureMotionKeyCount = 2;

struct AccelerationStructureBuildInputTriangles
{
    /// List of vertex buffers, one for each motion step.
    BufferOffsetPair vertexBuffers[kMaxAccelerationStructureMotionKeyCount];
    uint32_t vertexBufferCount = 0;
    Format vertexFormat = Format::Undefined;
    uint32_t vertexCount = 0;
    uint32_t vertexStride = 0;

    BufferOffsetPair indexBuffer;
    IndexFormat indexFormat = IndexFormat::Uint32;
    uint32_t indexCount = 0;

    /// Optional buffer containing 3x4 transform matrix applied to each vertex.
    BufferOffsetPair preTransformBuffer;

    AccelerationStructureGeometryFlags flags;

    /// Optional chain of typed geometry extensions.
    const void* next = nullptr;
};

struct AccelerationStructureBuildInputProceduralPrimitives
{
    /// List of AABB buffers, one for each motion step.
    BufferOffsetPair aabbBuffers[kMaxAccelerationStructureMotionKeyCount];
    uint32_t aabbBufferCount = 0;
    uint32_t aabbStride = 0;
    uint32_t primitiveCount = 0;

    AccelerationStructureGeometryFlags flags;
};

struct AccelerationStructureBuildInputSpheres
{
    uint32_t vertexBufferCount = 0;
    uint32_t vertexCount = 0;

    BufferOffsetPair vertexPositionBuffers[kMaxAccelerationStructureMotionKeyCount];
    Format vertexPositionFormat = Format::Undefined;
    uint32_t vertexPositionStride = 0;

    BufferOffsetPair vertexRadiusBuffers[kMaxAccelerationStructureMotionKeyCount];
    Format vertexRadiusFormat = Format::Undefined;
    uint32_t vertexRadiusStride = 0;

    BufferOffsetPair indexBuffer;
    IndexFormat indexFormat = IndexFormat::Uint32;
    uint32_t indexCount = 0;

    AccelerationStructureGeometryFlags flags;
};

enum class LinearSweptSpheresIndexingMode
{
    List,
    Successive,
};

enum class LinearSweptSpheresEndCapsMode
{
    None,
    Chained,
};

struct AccelerationStructureBuildInputLinearSweptSpheres
{
    uint32_t vertexBufferCount = 0;
    uint32_t vertexCount = 0;
    uint32_t primitiveCount = 0;

    BufferOffsetPair vertexPositionBuffers[kMaxAccelerationStructureMotionKeyCount];
    Format vertexPositionFormat = Format::Undefined;
    uint32_t vertexPositionStride = 0;

    BufferOffsetPair vertexRadiusBuffers[kMaxAccelerationStructureMotionKeyCount];
    Format vertexRadiusFormat = Format::Undefined;
    uint32_t vertexRadiusStride = 0;

    BufferOffsetPair indexBuffer;
    IndexFormat indexFormat = IndexFormat::Uint32;
    uint32_t indexCount = 0;

    LinearSweptSpheresIndexingMode indexingMode = LinearSweptSpheresIndexingMode::List;
    LinearSweptSpheresEndCapsMode endCapsMode = LinearSweptSpheresEndCapsMode::None;

    AccelerationStructureGeometryFlags flags;
};

struct AccelerationStructureBuildInput
{
    AccelerationStructureBuildInputType type;
    union
    {
        AccelerationStructureBuildInputInstances instances;
        AccelerationStructureBuildInputTriangles triangles;
        AccelerationStructureBuildInputProceduralPrimitives proceduralPrimitives;
        AccelerationStructureBuildInputSpheres spheres;
        AccelerationStructureBuildInputLinearSweptSpheres linearSweptSpheres;
    };
};

enum class AccelerationStructureBuildMode
{
    Build,
    Update
};

enum class AccelerationStructureBuildFlags
{
    None = 0,
    AllowUpdate = (1 << 0),
    AllowCompaction = (1 << 1),
    PreferFastTrace = (1 << 2),
    PreferFastBuild = (1 << 3),
    MinimizeMemory = (1 << 4),
    CreateMotion = (1 << 5),
    AllowOpacityMicromapUpdate = (1 << 6),
    AllowDisableOpacityMicromaps = (1 << 7),
};
SLANG_RHI_ENUM_CLASS_OPERATORS(AccelerationStructureBuildFlags);

struct AccelerationStructureBuildInputMotionOptions
{
    uint32_t keyCount = 1;
    float timeStart = 0.f;
    float timeEnd = 1.f;
};

struct AccelerationStructureBuildDesc
{
    /// List of build inputs. All inputs must be of the same type.
    const AccelerationStructureBuildInput* inputs = nullptr;
    uint32_t inputCount = 0;

    AccelerationStructureBuildInputMotionOptions motionOptions;

    AccelerationStructureBuildMode mode = AccelerationStructureBuildMode::Build;
    AccelerationStructureBuildFlags flags = AccelerationStructureBuildFlags::None;
};

struct AccelerationStructureSizes
{
    uint64_t accelerationStructureSize = 0;
    uint64_t scratchSize = 0;
    uint64_t updateScratchSize = 0;
};

// NOTE: These options are required during creation (not building!) of motion-enabled acceleration
// structures.
struct AccelerationStructureMotionCreateInfo
{
    bool enabled = false;
    uint32_t maxInstances = 0;
};

enum class AccelerationStructureKind
{
    Unknown,
    BottomLevel,
    TopLevel,
};

struct AccelerationStructureDesc
{
    static constexpr StructType kStructType = StructType::AccelerationStructureDesc;
    StructType structType = kStructType;
    const void* next = nullptr;

    AccelerationStructureKind kind = AccelerationStructureKind::Unknown;
    uint64_t size;
    AccelerationStructureBuildFlags flags = AccelerationStructureBuildFlags::None;

    AccelerationStructureMotionCreateInfo motionInfo;

    const char* label = nullptr;
};

class IAccelerationStructure : public IResource
{
    SLANG_COM_INTERFACE(0x38b056d5, 0x63de, 0x49ca, {0xa0, 0xed, 0x62, 0xa1, 0xbe, 0xc3, 0xd4, 0x65});

public:
    virtual SLANG_NO_THROW const AccelerationStructureDesc& SLANG_MCALL getDesc() = 0;
    virtual SLANG_NO_THROW AccelerationStructureHandle SLANG_MCALL getHandle() = 0;
    virtual SLANG_NO_THROW DeviceAddress SLANG_MCALL getDeviceAddress() = 0;
    virtual SLANG_NO_THROW Result SLANG_MCALL getDescriptorHandle(DescriptorHandle* outHandle) = 0;
};

// Micromaps

enum class MicromapType
{
    Opacity,
};

enum class OpacityMicromapFormat : uint32_t
{
    TwoState = 1,
    FourState = 2,
};

enum class OpacityMicromapSpecialIndex : int32_t
{
    FullyTransparent = -1,
    FullyOpaque = -2,
    FullyUnknownTransparent = -3,
    FullyUnknownOpaque = -4,
};

/// Host-side count for one subdivision-level/format combination.
struct MicromapUsageCount
{
    uint32_t count;
    uint32_t subdivisionLevel;
    uint32_t format;
};

enum class MicromapIndexingMode
{
    Linear,
    Indexed,
};

enum class MicromapIndexFormat
{
    None,
    Uint16,
    Uint32,
};

struct AccelerationStructureMicromapLink
{
    /// The referenced micromap must remain alive while an acceleration structure built
    /// with this link may be used.
    class IMicromap* micromap = nullptr;
    MicromapIndexingMode indexingMode = MicromapIndexingMode::Linear;
    BufferOffsetPair indexBuffer;
    MicromapIndexFormat indexFormat = MicromapIndexFormat::None;
    uint32_t indexStride = 0;
    uint32_t baseMicromapIndex = 0;

    const MicromapUsageCount* usageCounts = nullptr;
    uint32_t usageCount = 0;
};

struct AccelerationStructureOpacityMicromapDesc
{
    static constexpr StructType kStructType = StructType::AccelerationStructureOpacityMicromapDesc;
    StructType structType = kStructType;
    const void* next = nullptr;
    AccelerationStructureMicromapLink link;
};

enum class MicromapBuildFlags : uint32_t
{
    None = 0,
    PreferFastTrace = (1 << 0),
    PreferFastBuild = (1 << 1),
    AllowCompaction = (1 << 2),
};
SLANG_RHI_ENUM_CLASS_OPERATORS(MicromapBuildFlags);

struct MicromapBuildDesc
{
    MicromapType type = MicromapType::Opacity;
    MicromapBuildFlags flags = MicromapBuildFlags::None;
    BufferOffsetPair dataBuffer;
    BufferOffsetPair descriptorBuffer;
    uint32_t descriptorStride = sizeof(MicromapTriangleDesc);
    const MicromapUsageCount* histogram = nullptr;
    uint32_t histogramCount = 0;
};

struct MicromapSizes
{
    uint64_t micromapSize = 0;
    uint64_t scratchSize = 0;
};

struct MicromapDesc
{
    static constexpr StructType kStructType = StructType::MicromapDesc;
    StructType structType = kStructType;
    const void* next = nullptr;
    MicromapType type = MicromapType::Opacity;
    uint64_t size = 0;
    MicromapBuildFlags flags = MicromapBuildFlags::None;
    const char* label = nullptr;
};

class IMicromap : public IResource
{
    SLANG_COM_INTERFACE(0xbda4e8ec, 0xf62c, 0x4ef6, {0xb0, 0x9f, 0x9e, 0x84, 0x5b, 0x1b, 0xf7, 0xe4});

public:
    virtual SLANG_NO_THROW const MicromapDesc& SLANG_MCALL getDesc() = 0;
    virtual SLANG_NO_THROW DeviceAddress SLANG_MCALL getDeviceAddress() = 0;
};

// Cluster Acceleration Structure API

enum class ClusterOperationType : uint32_t
{
    MoveObjects,
    CLASFromTriangles,
    BLASFromCLAS,
    TemplatesFromTriangles,
    CLASFromTemplates,
};

enum class ClusterOperationMode : uint32_t
{
    ImplicitDestinations,
    ExplicitDestinations,
    GetSizes,
};

enum class ClusterOperationFlags : uint32_t
{
    None = 0,
    FastTrace = (1 << 0),
    FastBuild = (1 << 1),
    NoOverlap = (1 << 2),
    AllowOMM = (1 << 3),
};
SLANG_RHI_ENUM_CLASS_OPERATORS(ClusterOperationFlags);

enum class ClusterOperationMoveType : uint32_t
{
    BottomLevel,
    ClusterLevel,
    Template,
};

struct ClusterOperationMoveParams
{
    ClusterOperationMoveType type;
    uint32_t maxSize = 0;
};

struct ClusterOperationClasBuildParams
{
    /// Vertex format used for position data.
    Format vertexFormat = Format::RGB32Float;

    /// Index of the last geometry in a single CLAS.
    /// For OptiX, this is used to determine the maximum SBT record index.
    uint32_t maxGeometryIndex = 0;

    /// Maximum number of unique geometries in a single CLAS.
    /// For OptiX, this is used to determine the unique number of SBT record indices.
    uint32_t maxUniqueGeometryCount = 1;

    /// Maximum number of triangles in a single CLAS.
    uint32_t maxTriangleCount = 0;

    /// Maximum number of vertices in a single CLAS.
    uint32_t maxVertexCount = 0;

    /// Maximum number of triangles summed over all CLAS (in the current cluster operation).
    uint32_t maxTotalTriangleCount = 0;

    /// Maximum number of vertices summed over all CLAS (in the current cluster operation).
    uint32_t maxTotalVertexCount = 0;

    /// Minimum number of bits to be truncated in vertex positions across all CLAS (in the current cluster operation).
    uint32_t minPositionTruncateBitCount = 0;
};

struct ClusterOperationBlasBuildParams
{
    /// Maximum number of CLAS references in a single BLAS.
    uint32_t maxClasCount = 0;

    /// Maximum number of CLAS references summed over all BLAS (in the current cluster operation).
    uint32_t maxTotalClasCount = 0;
};

// Params that can be used to getClusterOperationSizes on this shared struct before passing to
// executeClusterOperation.
struct ClusterOperationParams
{
    /// Maximum number of arguments (acceleration structures or templates) to build/instantiate/move.
    uint32_t maxArgCount = 0;

    /// Type of cluster operation to perform.
    ClusterOperationType type = ClusterOperationType::CLASFromTriangles;
    /// Mode of the cluster operation.
    ClusterOperationMode mode = ClusterOperationMode::ImplicitDestinations;
    /// Flags modifying the behavior of the cluster operation.
    ClusterOperationFlags flags = ClusterOperationFlags::None;

    /// Move operation parameters. Used when type is ClusterOperationType::MoveObjects.
    ClusterOperationMoveParams move;
    /// Build parameters for CLAS operations. Used when type is ClusterOperationType::CLASFromTriangles,
    /// ClusterOperationType::TemplatesFromTriangles or ClusterOperationType::CLASFromTemplates.
    ClusterOperationClasBuildParams clas;
    /// Build parameters for BLAS operations. Used when type is ClusterOperationType::BLASFromCLAS.
    ClusterOperationBlasBuildParams blas;
};

struct ClusterOperationDesc
{
    ClusterOperationParams params;

    // Input buffers

    /// Optional: Argument count buffer. If not set, argument count is taken from params.maxArgCount.
    BufferOffsetPair argCountBuffer;
    /// Required: Arguments buffer.
    BufferOffsetPair argsBuffer;
    /// Stride in bytes between entries in the arguments buffer.
    uint64_t argsBufferStride = 0;

    // Input/output buffers

    /// Required: Scratch buffer for the operation.
    BufferOffsetPair scratchBuffer;
    /// Required: Addresses buffer for the output acceleration structures/templates.
    BufferOffsetPair addressesBuffer;
    /// Stride in bytes between entries in the addresses buffer.
    size_t addressesBufferStride = 8;

    // Output buffers

    /// Result buffer for implicit builds.
    /// This is required when mode is ClusterOperationMode::ImplicitDestinations.
    BufferOffsetPair resultBuffer;
    /// Sizes buffer for getting sizes of acceleration structures/templates.
    /// This is required when mode is ClusterOperationMode::GetSizes.
    BufferOffsetPair sizesBuffer;
    /// Stride in bytes between entries in the sizes buffer.
    size_t sizesBufferStride = 4;
};

struct ClusterOperationSizes
{
    uint64_t resultSize = 0;
    uint64_t scratchSize = 0;
};

struct FenceDesc
{
    static constexpr StructType kStructType = StructType::FenceDesc;
    StructType structType = kStructType;
    const void* next = nullptr;

    uint64_t initialValue = 0;
    bool isShared = false;

    const char* label = nullptr;
};

class IFence : public ISlangUnknown
{
    SLANG_COM_INTERFACE(0x9daf743c, 0xbc69, 0x4887, {0x80, 0x8b, 0xe6, 0xcf, 0x1f, 0x9e, 0x48, 0xa0});

public:
    /// Returns the currently signaled value on the device.
    virtual SLANG_NO_THROW Result SLANG_MCALL getCurrentValue(uint64_t* outValue) = 0;

    /// Signals the fence from the host with the specified value.
    virtual SLANG_NO_THROW Result SLANG_MCALL setCurrentValue(uint64_t value) = 0;

    virtual SLANG_NO_THROW Result SLANG_MCALL getNativeHandle(NativeHandle* outHandle) = 0;
    virtual SLANG_NO_THROW Result SLANG_MCALL getSharedHandle(NativeHandle* outHandle) = 0;
};

struct ShaderOffset
{
    uint32_t uniformOffset = 0;
    uint32_t bindingRangeIndex = 0;
    uint32_t bindingArrayIndex = 0;
    bool operator==(const ShaderOffset& other) const
    {
        return uniformOffset == other.uniformOffset && bindingRangeIndex == other.bindingRangeIndex &&
               bindingArrayIndex == other.bindingArrayIndex;
    }
    bool operator!=(const ShaderOffset& other) const { return !this->operator==(other); }
    bool operator<(const ShaderOffset& other) const
    {
        if (bindingRangeIndex < other.bindingRangeIndex)
            return true;
        if (bindingRangeIndex > other.bindingRangeIndex)
            return false;
        if (bindingArrayIndex < other.bindingArrayIndex)
            return true;
        if (bindingArrayIndex > other.bindingArrayIndex)
            return false;
        return uniformOffset < other.uniformOffset;
    }
    bool operator<=(const ShaderOffset& other) const { return (*this == other) || (*this) < other; }
    bool operator>(const ShaderOffset& other) const { return other < *this; }
    bool operator>=(const ShaderOffset& other) const { return other <= *this; }
};

enum class ShaderObjectContainerType
{
    None,
    Array,
    StructuredBuffer,
    ParameterBlock
};

enum class BindingType
{
    Undefined,
    Buffer,
    BufferWithCounter,
    Texture,
    Sampler,
    CombinedTextureSampler,
    AccelerationStructure,
};

struct Binding
{
    BindingType type = BindingType::Undefined;
    ComPtr<IResource> resource;
    ComPtr<IResource> resource2;
    union
    {
        BufferRange bufferRange;
    };

    // clang-format off
    Binding() : type(BindingType::Undefined) {}

    Binding(IBuffer* buffer, const BufferRange& range = kEntireBuffer) : type(BindingType::Buffer), resource(buffer), bufferRange(range) {}
    Binding(const ComPtr<IBuffer>& buffer, const BufferRange& range = kEntireBuffer) : type(BindingType::Buffer), resource(buffer), bufferRange(range) {}

    Binding(IBuffer* buffer, IBuffer* counter, const BufferRange& range = kEntireBuffer) : type(BindingType::BufferWithCounter), resource(buffer), resource2(counter), bufferRange(range) {}
    Binding(const ComPtr<IBuffer>& buffer, const ComPtr<IBuffer>& counter, const BufferRange& range = kEntireBuffer) : type(BindingType::BufferWithCounter), resource(buffer), resource2(counter), bufferRange(range) {}

    Binding(ITexture* texture) : type(BindingType::Texture), resource(texture ? texture->getDefaultView() : nullptr) {}
    Binding(const ComPtr<ITexture>& texture) : type(BindingType::Texture), resource(texture ? texture->getDefaultView() : nullptr) {}

    Binding(ITextureView* textureView) : type(BindingType::Texture), resource(textureView) {}
    Binding(const ComPtr<ITextureView>& textureView) : type(BindingType::Texture), resource(textureView) {}

    Binding(ISampler* sampler) : type(BindingType::Sampler) , resource(sampler) {}
    Binding(const ComPtr<ISampler>& sampler) : type(BindingType::Sampler) , resource(sampler) {}

    Binding(ITexture* texture, ISampler* sampler) : type(BindingType::CombinedTextureSampler), resource(texture ? texture->getDefaultView() : nullptr), resource2(sampler) {}
    Binding(const ComPtr<ITexture>& texture, const ComPtr<ISampler>& sampler) : type(BindingType::CombinedTextureSampler), resource(texture ? texture->getDefaultView() : nullptr), resource2(sampler) {}

    Binding(ITextureView* textureView, ISampler* sampler) : type(BindingType::CombinedTextureSampler) , resource(textureView), resource2(sampler) {}
    Binding(const ComPtr<ITextureView>& textureView, const ComPtr<ISampler>& sampler) : type(BindingType::CombinedTextureSampler) , resource(textureView), resource2(sampler) {}

    Binding(IAccelerationStructure* as) : type(BindingType::AccelerationStructure), resource(as) {}
    Binding(const ComPtr<IAccelerationStructure>& as) : type(BindingType::AccelerationStructure), resource(as) {}
    // clang-format on
};

class IShaderObject : public ISlangUnknown
{
    SLANG_COM_INTERFACE(0xb1af6fe7, 0x5e6c, 0x4a11, {0xa9, 0x29, 0x06, 0x8f, 0x0c, 0x0f, 0xbe, 0x4f});

public:
    virtual SLANG_NO_THROW slang::TypeLayoutReflection* SLANG_MCALL getElementTypeLayout() = 0;

    /// Returns the component owning the reflection exposed by getElementTypeLayout().
    /// The pointer is borrowed for the lifetime of this shader object (or the current pipeline
    /// binding for a transient root). Returns null for objects created without a component.
    virtual SLANG_NO_THROW slang::IComponentType* SLANG_MCALL getSlangComponentType() = 0;

    virtual SLANG_NO_THROW ShaderObjectContainerType SLANG_MCALL getContainerType() = 0;
    virtual SLANG_NO_THROW uint32_t SLANG_MCALL getEntryPointCount() = 0;
    virtual SLANG_NO_THROW Result SLANG_MCALL getEntryPoint(uint32_t index, IShaderObject** outEntryPoint) = 0;
    virtual SLANG_NO_THROW Result SLANG_MCALL setData(const ShaderOffset& offset, const void* data, Size size) = 0;
    virtual SLANG_NO_THROW Result SLANG_MCALL getObject(const ShaderOffset& offset, IShaderObject** outObject) = 0;
    /// A bound child must use the same Slang session as its parent.
    virtual SLANG_NO_THROW Result SLANG_MCALL setObject(const ShaderOffset& offset, IShaderObject* object) = 0;
    virtual SLANG_NO_THROW Result SLANG_MCALL setBinding(const ShaderOffset& offset, const Binding& binding) = 0;
    virtual SLANG_NO_THROW Result SLANG_MCALL setDescriptorHandle(
        const ShaderOffset& offset,
        const DescriptorHandle& handle
    ) = 0;

    /// Reserves a block of memory within the shader object's internal data buffer at the specified offset.
    /// WARNING: This function bypasses the immutability of a ShaderObject. To use safely, ensure that the address
    /// returned is immediately populated, not retained. Prefer using setData unless absolutely necessary.
    virtual SLANG_NO_THROW Result SLANG_MCALL reserveData(const ShaderOffset& offset, Size size, void** outData) = 0;

    /// Manually overrides the specialization argument for the sub-object binding at `offset`.
    /// Specialization arguments are passed to the shader compiler to specialize the type
    /// of interface-typed shader parameters. Type arguments must belong to the same Slang
    /// session as this shader object's layout. The caller must keep the argument types
    /// alive until all uses of these specialization arguments have completed.
    virtual SLANG_NO_THROW Result SLANG_MCALL setSpecializationArgs(
        const ShaderOffset& offset,
        const slang::SpecializationArg* args,
        uint32_t count
    ) = 0;

    virtual SLANG_NO_THROW const void* SLANG_MCALL getRawData() = 0;

    virtual SLANG_NO_THROW Size SLANG_MCALL getSize() = 0;

    /// Use the provided constant buffer instead of the internally created one.
    virtual SLANG_NO_THROW Result SLANG_MCALL setConstantBufferOverride(IBuffer* constantBuffer) = 0;

    /// Finalizes the shader object. No further modifications are allowed after this.
    /// Optimizes shader objects for use in multiple passes.
    virtual SLANG_NO_THROW Result SLANG_MCALL finalize() = 0;

    /// Returns true if the shader object has been finalized.
    virtual SLANG_NO_THROW bool SLANG_MCALL isFinalized() = 0;

    inline ComPtr<IShaderObject> getObject(const ShaderOffset& offset)
    {
        ComPtr<IShaderObject> object = nullptr;
        SLANG_RETURN_NULL_ON_FAIL(getObject(offset, object.writeRef()));
        return object;
    }

    inline ComPtr<IShaderObject> getEntryPoint(uint32_t index)
    {
        ComPtr<IShaderObject> entryPoint = nullptr;
        SLANG_RETURN_NULL_ON_FAIL(getEntryPoint(index, entryPoint.writeRef()));
        return entryPoint;
    }
};

enum class StencilOp : uint8_t
{
    Keep,
    Zero,
    Replace,
    IncrementSaturate,
    DecrementSaturate,
    Invert,
    IncrementWrap,
    DecrementWrap,
};

enum class FillMode : uint8_t
{
    Solid,
    Wireframe,
};

enum class CullMode : uint8_t
{
    None,
    Front,
    Back,
};

enum class FrontFaceMode : uint8_t
{
    CounterClockwise,
    Clockwise,
};

struct DepthStencilOpDesc
{
    StencilOp stencilFailOp = StencilOp::Keep;
    StencilOp stencilDepthFailOp = StencilOp::Keep;
    StencilOp stencilPassOp = StencilOp::Keep;
    ComparisonFunc stencilFunc = ComparisonFunc::Always;
};

struct DepthStencilDesc
{
    Format format = Format::Undefined;

    bool depthTestEnable = false;
    bool depthWriteEnable = true;
    ComparisonFunc depthFunc = ComparisonFunc::Less;

    bool stencilEnable = false;
    uint32_t stencilReadMask = 0xFFFFFFFF;
    uint32_t stencilWriteMask = 0xFFFFFFFF;
    DepthStencilOpDesc frontFace;
    DepthStencilOpDesc backFace;

    uint32_t stencilRef = 0; // TODO: this should be removed
};

struct RasterizerDesc
{
    FillMode fillMode = FillMode::Solid;
    CullMode cullMode = CullMode::None;
    FrontFaceMode frontFace = FrontFaceMode::CounterClockwise;
    int32_t depthBias = 0;
    float depthBiasClamp = 0.0f;
    float slopeScaledDepthBias = 0.0f;
    bool depthClipEnable = true;
    bool scissorEnable = false;
    bool multisampleEnable = false;
    bool antialiasedLineEnable = false;
    bool enableConservativeRasterization = false;
    uint32_t forcedSampleCount = 0;
};

enum class LogicOp
{
    NoOp,
};

enum class BlendOp
{
    Add,
    Subtract,
    ReverseSubtract,
    Min,
    Max,
};

enum class BlendFactor
{
    Zero,
    One,
    SrcColor,
    InvSrcColor,
    SrcAlpha,
    InvSrcAlpha,
    DestAlpha,
    InvDestAlpha,
    DestColor,
    InvDestColor,
    SrcAlphaSaturate,
    BlendColor,
    InvBlendColor,
    SecondarySrcColor,
    InvSecondarySrcColor,
    SecondarySrcAlpha,
    InvSecondarySrcAlpha,
};

enum class RenderTargetWriteMask : uint8_t
{
    None = 0,
    Red = 0x01,
    Green = 0x02,
    Blue = 0x04,
    Alpha = 0x08,
    All = 0x0F,
};
SLANG_RHI_ENUM_CLASS_OPERATORS(RenderTargetWriteMask);

struct AspectBlendDesc
{
    BlendFactor srcFactor = BlendFactor::One;
    BlendFactor dstFactor = BlendFactor::Zero;
    BlendOp op = BlendOp::Add;
};

struct ColorTargetDesc
{
    Format format = Format::Undefined;
    AspectBlendDesc color;
    AspectBlendDesc alpha;
    bool enableBlend = false;
    LogicOp logicOp = LogicOp::NoOp;
    RenderTargetWriteMask writeMask = RenderTargetWriteMask::All;
};

struct MultisampleDesc
{
    uint32_t sampleCount = 1;
    uint32_t sampleMask = 0xFFFFFFFF;
    bool alphaToCoverageEnable = false;
    bool alphaToOneEnable = false;
};

enum class PipelineCompilationPolicy
{
    /// Inherit the device's pipeline compilation behavior. Pipelines are compiled immediately on devices using
    /// serial pipeline compilation and deferred on devices using parallel pipeline compilation.
    Default,

    /// Compile target code and create the backend pipeline during pipeline creation. Programs that require
    /// specialization are always deferred.
    Immediate,

    /// Defer target code compilation and backend pipeline creation until the pipeline is used by a command encoder.
    Deferred,
};

struct RenderPipelineDesc
{
    static constexpr StructType kStructType = StructType::RenderPipelineDesc;
    StructType structType = kStructType;
    const void* next = nullptr;

    IShaderProgram* program = nullptr;
    IInputLayout* inputLayout = nullptr;
    PrimitiveTopology primitiveTopology = PrimitiveTopology::TriangleList;
    const ColorTargetDesc* targets = nullptr;
    uint32_t targetCount = 0;
    DepthStencilDesc depthStencil;
    RasterizerDesc rasterizer;
    MultisampleDesc multisample;

    /// Controls when target code and the backend pipeline are compiled.
    PipelineCompilationPolicy compilationPolicy = PipelineCompilationPolicy::Default;

    const char* label = nullptr;
};

struct ComputePipelineDesc
{
    static constexpr StructType kStructType = StructType::ComputePipelineDesc;
    StructType structType = kStructType;
    const void* next = nullptr;

    IShaderProgram* program = nullptr;
    void* d3d12RootSignatureOverride = nullptr;

    /// Controls when target code and the backend pipeline are compiled.
    PipelineCompilationPolicy compilationPolicy = PipelineCompilationPolicy::Default;

    const char* label = nullptr;
};

enum class RayTracingPipelineFlags
{
    None = 0,
    SkipTriangles = (1 << 0),
    SkipProcedurals = (1 << 1),
    EnableSpheres = (1 << 2),
    EnableLinearSweptSpheres = (1 << 3),
    EnableClusters = (1 << 4),
    EnableMotion = (1 << 5),
    EnableOpacityMicromaps = (1 << 6),
};
SLANG_RHI_ENUM_CLASS_OPERATORS(RayTracingPipelineFlags);

struct HitGroupDesc
{
    const char* hitGroupName = nullptr;
    const char* closestHitEntryPoint = nullptr;
    const char* anyHitEntryPoint = nullptr;
    const char* intersectionEntryPoint = nullptr;
};

struct RayTracingPipelineDesc
{
    static constexpr StructType kStructType = StructType::RayTracingPipelineDesc;
    StructType structType = kStructType;
    const void* next = nullptr;

    IShaderProgram* program = nullptr;
    uint32_t hitGroupCount = 0;
    const HitGroupDesc* hitGroups = nullptr;
    uint32_t maxRecursion = 0;
    uint32_t maxRayPayloadSize = 0;
    uint32_t maxAttributeSizeInBytes = 8;
    RayTracingPipelineFlags flags = RayTracingPipelineFlags::None;

    /// Controls when target code and the backend pipeline are compiled.
    PipelineCompilationPolicy compilationPolicy = PipelineCompilationPolicy::Default;

    const char* label = nullptr;
};

/// OptiX-specific stack limits for a ray-tracing pipeline.
///
/// Chain this structure through `RayTracingPipelineDesc::next` when an OptiX pipeline needs limits
/// other than the defaults below. OptiX requires the maximum callable depth before it can allocate
/// the pipeline stack. Slang reflection does not expose a finite bound for dynamic `CallShader`
/// indices, so the application supplies that bound explicitly. Other backends ignore this
/// descriptor.
struct OptixRayTracingPipelineDesc
{
    static constexpr StructType kStructType = StructType::OptixRayTracingPipelineDesc;
    StructType structType = kStructType;
    const void* next = nullptr;

    /// Maximum number of simultaneously active direct-callable frames for a call tree originating
    /// in a ray-generation, miss, or closest-hit shader. For example, ray generation -> callable A
    /// -> callable B requires a depth of 2. A value of 0 means that no state shader invokes a
    /// direct callable. The default permits an existing pipeline to invoke one leaf callable.
    uint32_t maxDirectCallableDepthFromState = 1;

    /// Maximum number of simultaneously active direct-callable frames for a call tree originating
    /// in an intersection or any-hit shader. A value of 0 means that traversal shaders do not
    /// invoke direct callables.
    uint32_t maxDirectCallableDepthFromTraversal = 0;
};

// Specifies the bytes to overwrite into a record in the shader table.
struct ShaderRecordOverwrite
{
    /// Offset within the shader record.
    uint8_t offset;
    /// Number of bytes to overwrite.
    uint8_t size;
    /// Content to overwrite.
    uint8_t data[8];
};

/// Application data to copy into one shader table record after its native shader identifier.
/// The data is copied by createShaderTable; the caller may release or modify it afterwards.
/// Record storage is sized from the reflected layout and offset + size, subject to backend
/// alignment and stride limits. D3D12 temporarily caps application data at 512 bytes due to a
/// driver blocker; Vulkan uses its full device-dependent limit.
/// Changing the data or its extent does not require a different pipeline.
struct ShaderRecordData
{
    const void* data = nullptr;
    uint32_t size = 0;
    uint32_t offset = 0;
};

struct ShaderTableDesc
{
    static constexpr StructType kStructType = StructType::ShaderTableDesc;
    StructType structType = kStructType;
    const void* next = nullptr;

    uint32_t rayGenShaderCount = 0;
    const char* const* rayGenShaderEntryPointNames = nullptr;
    const ShaderRecordOverwrite* rayGenShaderRecordOverwrites = nullptr;

    uint32_t missShaderCount = 0;
    const char* const* missShaderEntryPointNames = nullptr;
    const ShaderRecordOverwrite* missShaderRecordOverwrites = nullptr;

    uint32_t hitGroupCount = 0;
    const char* const* hitGroupNames = nullptr;
    const ShaderRecordOverwrite* hitGroupRecordOverwrites = nullptr;

    uint32_t callableShaderCount = 0;
    const char* const* callableShaderEntryPointNames = nullptr;
    const ShaderRecordOverwrite* callableShaderRecordOverwrites = nullptr;

    IShaderProgram* program = nullptr;

    /// Optional arrays, each with the corresponding shader count. Zero-filled padding
    /// precedes data whose offset is nonzero. Legacy record overwrites are applied last.
    const ShaderRecordData* rayGenShaderRecordData = nullptr;
    const ShaderRecordData* missShaderRecordData = nullptr;
    const ShaderRecordData* hitGroupRecordData = nullptr;
    const ShaderRecordData* callableShaderRecordData = nullptr;
};

class IShaderTable : public ISlangUnknown
{
    SLANG_COM_INTERFACE(0x348abe3f, 0x5075, 0x4b3d, {0x88, 0xcf, 0x54, 0x83, 0xdc, 0x62, 0xb3, 0xb9});
};

class IPipeline : public ISlangUnknown
{
    SLANG_COM_INTERFACE(0x2ad83bfc, 0x581d, 0x4b88, {0x81, 0x3c, 0x0c, 0x0e, 0xaf, 0x04, 0x0a, 0x00});

public:
    virtual SLANG_NO_THROW IShaderProgram* SLANG_MCALL getProgram() = 0;
    virtual SLANG_NO_THROW Result SLANG_MCALL getNativeHandle(NativeHandle* outHandle) = 0;
};

class IRenderPipeline : public IPipeline
{
    SLANG_COM_INTERFACE(0xf2eb0472, 0xfa25, 0x44f9, {0xb1, 0x90, 0xdc, 0x3e, 0x29, 0xaa, 0x56, 0x6a});

public:
    virtual SLANG_NO_THROW const RenderPipelineDesc& SLANG_MCALL getDesc() = 0;
};

class IComputePipeline : public IPipeline
{
    SLANG_COM_INTERFACE(0x16eded28, 0xdc04, 0x434d, {0x85, 0xb7, 0xd6, 0xfa, 0xa0, 0x00, 0x5d, 0xf3});

public:
    virtual SLANG_NO_THROW const ComputePipelineDesc& SLANG_MCALL getDesc() = 0;
};

/// Reflection of application data following the native shader identifier in one SBT record.
/// Entry-point indices refer to the linked program. A hit group has at most three stages.
struct RayTracingShaderRecordLayout
{
    struct EntryPoint
    {
        uint32_t entryPointIndex = UINT32_MAX;
        uint32_t offset = 0;
        uint32_t size = 0;
    };
    uint32_t size = 0;
    uint32_t entryPointCount = 0;
    EntryPoint entryPoints[3] = {};
};

class IRayTracingPipeline : public IPipeline
{
    SLANG_COM_INTERFACE(0x5047f5d7, 0xc6f6, 0x4482, {0xab, 0x49, 0x08, 0x57, 0x1b, 0xcf, 0xe8, 0xda});

public:
    virtual SLANG_NO_THROW const RayTracingPipelineDesc& SLANG_MCALL getDesc() = 0;

    /// Query the packing layout of an entry point or hit-group export. Requires a concrete
    /// pipeline with useRayTracingShaderRecordParameters enabled.
    virtual SLANG_NO_THROW Result SLANG_MCALL getShaderRecordLayout(
        const char* exportName,
        RayTracingShaderRecordLayout* outLayout
    ) = 0;
};

struct ScissorRect
{
    uint32_t minX = 0;
    uint32_t minY = 0;
    uint32_t maxX = 0;
    uint32_t maxY = 0;

    static ScissorRect fromSize(uint32_t width, uint32_t height)
    {
        ScissorRect scissorRect;
        scissorRect.maxX = width;
        scissorRect.maxY = height;
        return scissorRect;
    }
};

struct Viewport
{
    float originX = 0.0f;
    float originY = 0.0f;
    float extentX = 0.0f;
    float extentY = 0.0f;
    float minZ = 0.0f;
    float maxZ = 1.0f;

    static Viewport fromSize(float width, float height)
    {
        Viewport viewport;
        viewport.extentX = width;
        viewport.extentY = height;
        return viewport;
    }
};

enum class WindowHandleType
{
    Undefined,
#if !SLANG_WASM
    HWND,
    NSWindow,
    XlibWindow,
    WaylandSurface,
    AndroidWindow,
#else
    WGPUCanvas,
#endif
};

struct WindowHandle
{
    WindowHandleType type = WindowHandleType::Undefined;
#if !SLANG_WASM
    uint64_t handleValues[2];
#else
    char canvasSelector[128];
#endif

#if !SLANG_WASM
    static WindowHandle fromHwnd(void* hwnd)
    {
        WindowHandle handle = {};
        handle.type = WindowHandleType::HWND;
        handle.handleValues[0] = (uint64_t)(hwnd);
        return handle;
    }
    static WindowHandle fromNSWindow(void* nswindow)
    {
        WindowHandle handle = {};
        handle.type = WindowHandleType::NSWindow;
        handle.handleValues[0] = (uint64_t)(nswindow);
        return handle;
    }
    static WindowHandle fromXlibWindow(void* xdisplay, uint32_t xwindow)
    {
        WindowHandle handle = {};
        handle.type = WindowHandleType::XlibWindow;
        handle.handleValues[0] = (uint64_t)(xdisplay);
        handle.handleValues[1] = xwindow;
        return handle;
    }
    static WindowHandle fromWaylandSurface(void* wlDisplay, void* wlSurface)
    {
        WindowHandle handle = {};
        handle.type = WindowHandleType::WaylandSurface;
        handle.handleValues[0] = (uint64_t)(wlDisplay);
        handle.handleValues[1] = (uint64_t)(wlSurface);
        return handle;
    }
    static WindowHandle fromAndroidWindow(void* window)
    {
        WindowHandle handle = {};
        handle.type = WindowHandleType::AndroidWindow;
        handle.handleValues[0] = (uint64_t)(window);
        return handle;
    }
#else
    static WindowHandle fromWGPUCanvas(const char* canvasSelector)
    {
        WindowHandle handle = {};
        handle.type = WindowHandleType::WGPUCanvas;
        if (canvasSelector)
        {
            size_t i = 0;
            for (; i < sizeof(handle.canvasSelector) - 1 && canvasSelector[i]; ++i)
                handle.canvasSelector[i] = canvasSelector[i];
            handle.canvasSelector[i] = 0;
        }
        return handle;
    }
#endif
};

enum class LoadOp
{
    Load,
    Clear,
    DontCare
};

enum class StoreOp
{
    Store,
    DontCare
};

struct RenderPassColorAttachment
{
    ITextureView* view = nullptr;
    ITextureView* resolveTarget = nullptr;
    LoadOp loadOp = LoadOp::Clear;
    StoreOp storeOp = StoreOp::Store;
    float clearValue[4] = {0.0f, 0.0f, 0.0f, 0.0f};
};

struct RenderPassDepthStencilAttachment
{
    ITextureView* view = nullptr;
    LoadOp depthLoadOp = LoadOp::Clear;
    StoreOp depthStoreOp = StoreOp::Store;
    float depthClearValue = 1.f;
    bool depthReadOnly = false;
    LoadOp stencilLoadOp = LoadOp::Clear;
    StoreOp stencilStoreOp = StoreOp::Store;
    uint8_t stencilClearValue = 0;
    bool stencilReadOnly = false;
};

struct RenderPassDesc
{
    const RenderPassColorAttachment* colorAttachments = nullptr;
    uint32_t colorAttachmentCount = 0;
    const RenderPassDepthStencilAttachment* depthStencilAttachment = nullptr;
};

enum class QueryType
{
    Timestamp,
    AccelerationStructureCompactedSize,
    AccelerationStructureCurrentSize,
};

enum class QueryResultState
{
    Reset,
    Pending,
    Resolved,
};

struct QueryPoolDesc
{
    static constexpr StructType kStructType = StructType::QueryPoolDesc;
    StructType structType = kStructType;
    const void* next = nullptr;

    QueryType type = QueryType::Timestamp;
    uint32_t count = 0;

    const char* label = nullptr;
};

class IQueryPool : public ISlangUnknown
{
    SLANG_COM_INTERFACE(0xe4b585e4, 0x9da9, 0x479b, {0x89, 0x5c, 0x48, 0x78, 0x8e, 0xf2, 0x33, 0x65});

public:
    virtual SLANG_NO_THROW const QueryPoolDesc& SLANG_MCALL getDesc() = 0;

    /// Non-blocking host-state check for query results.
    ///
    /// Sets outState to Reset when any query in the range has no valid submitted result,
    /// including newly-created, reset, or never-submitted queries. Sets outState to Pending
    /// when every query in the range has valid submitted work, but at least one result is not
    /// host-readable yet. Sets outState to Resolved when every result in the range is
    /// host-readable. A valid zero-count state check succeeds and returns Resolved.
    ///
    /// This call may poll or otherwise progress backend readiness, but it does not wait for
    /// GPU work. Returns SLANG_E_INVALID_ARG for invalid ranges or a null outState pointer.
    virtual SLANG_NO_THROW Result SLANG_MCALL getResultState(
        uint32_t queryIndex,
        uint32_t count,
        QueryResultState* outState
    ) = 0;

    /// Read query results on the host.
    ///
    /// Blocks until the latest submitted work required by the requested range is complete.
    /// Returns SLANG_FAIL if any query in the range has no valid submitted result, and
    /// SLANG_E_INVALID_ARG for invalid ranges or a null outData pointer.
    /// Reusing a query slot without reset is allowed; host reads return the most recent
    /// submitted result tracked for that slot.
    virtual SLANG_NO_THROW Result SLANG_MCALL getResult(uint32_t queryIndex, uint32_t count, uint64_t* outData) = 0;

    /// Reset all queries, invalidating any host-readable results.
    virtual SLANG_NO_THROW Result SLANG_MCALL reset() = 0;

    /// Reset a range of queries, invalidating any host-readable results for that range.
    ///
    /// A valid zero-count reset succeeds and has no effect.
    virtual SLANG_NO_THROW Result SLANG_MCALL reset(uint32_t queryIndex, uint32_t count) = 0;
};

struct DrawArguments
{
    uint32_t vertexCount = 0;
    uint32_t instanceCount = 1;
    uint32_t startVertexLocation = 0;
    uint32_t startInstanceLocation = 0;
    uint32_t startIndexLocation = 0;
};

struct SamplePosition
{
    int8_t x;
    int8_t y;
};

struct RenderState
{
    uint32_t stencilRef = 0;
    /// Constant blend color (RGBA), used by BlendFactor::BlendColor and BlendFactor::InvBlendColor.
    float blendConstant[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    Viewport viewports[16];
    uint32_t viewportCount = 0;
    /// One per viewport: scissorRectCount must equal viewportCount.
    ScissorRect scissorRects[16];
    uint32_t scissorRectCount = 0;
    BufferOffsetPair vertexBuffers[16];
    uint32_t vertexBufferCount = 0;
    BufferOffsetPair indexBuffer;
    IndexFormat indexFormat = IndexFormat::Uint32;
};

enum class AccelerationStructureCopyMode
{
    Clone,
    Compact
};

struct AccelerationStructureQueryDesc
{
    QueryType queryType;

    IQueryPool* queryPool;

    uint32_t firstQueryIndex;
};

union DeviceOrHostAddress
{
    DeviceAddress deviceAddress;
    void* hostAddress;
};

union DeviceOrHostAddressConst
{
    DeviceAddress deviceAddress;
    const void* hostAddress;
};

enum class CooperativeMatrixComponentType
{
    Float16 = 0,
    Float32 = 1,
    Bfloat16 = 2,
    FloatE4M3 = 3,
    FloatE5M2 = 4,
    Int8 = 5,
    Uint8 = 6,
    Int16 = 7,
    Uint16 = 8,
    Int32 = 9,
    Uint32 = 10,
};

enum class CooperativeMatrixScope
{
    Subgroup = 0,
    Workgroup = 1,
};

struct CooperativeMatrixDesc
{
    uint32_t m = 0;
    uint32_t n = 0;
    uint32_t k = 0;
    CooperativeMatrixComponentType aType = CooperativeMatrixComponentType::Float16;
    CooperativeMatrixComponentType bType = CooperativeMatrixComponentType::Float16;
    CooperativeMatrixComponentType cType = CooperativeMatrixComponentType::Float16;
    CooperativeMatrixComponentType resultType = CooperativeMatrixComponentType::Float16;
    CooperativeMatrixScope scope = CooperativeMatrixScope::Subgroup;
};

enum class CooperativeVectorComponentType
{
    Float16 = 0,
    Float32 = 1,
    Float64 = 2,
    Sint8 = 3,
    Sint16 = 4,
    Sint32 = 5,
    Sint64 = 6,
    Uint8 = 7,
    Uint16 = 8,
    Uint32 = 9,
    Uint64 = 10,
    Sint8Packed = 11,
    Uint8Packed = 12,
    FloatE4M3 = 13,
    FloatE5M2 = 14,
};

enum class CooperativeVectorMatrixLayout
{
    RowMajor = 0,
    ColumnMajor = 1,
    InferencingOptimal = 2,
    TrainingOptimal = 3,
};

struct CooperativeVectorMatrixDesc
{
    /// Number of rows.
    uint32_t rowCount;
    /// Number of columns.
    uint32_t colCount;
    /// Component type of the matrix elements.
    CooperativeVectorComponentType componentType;
    /// Layout of the matrix.
    CooperativeVectorMatrixLayout layout;
    /// Size of the matrix (in bytes).
    size_t size;
    /// Offset from the start of the buffer (in bytes).
    size_t offset;
    /// Stride between rows or columns (in bytes).
    size_t rowColumnStride;
};

struct CooperativeVectorProperties
{
    CooperativeVectorComponentType inputType;
    CooperativeVectorComponentType inputInterpretation;
    CooperativeVectorComponentType matrixInterpretation;
    CooperativeVectorComponentType biasInterpretation;
    CooperativeVectorComponentType resultType;
    bool transpose;
};

struct MarkerColor
{
    float r;
    float g;
    float b;
};

struct CommandBufferDesc
{
    static constexpr StructType kStructType = StructType::CommandBufferDesc;
    StructType structType = kStructType;
    const void* next = nullptr;

    /// The name of the command buffer for debugging purposes.
    const char* label = nullptr;
};

class ICommandBuffer : public ISlangUnknown
{
    SLANG_COM_INTERFACE(0x58e5d83f, 0xad31, 0x44ea, {0xa4, 0xd1, 0x5e, 0x65, 0x9c, 0xd9, 0xa7, 0x57});

public:
    virtual SLANG_NO_THROW const CommandBufferDesc& SLANG_MCALL getDesc() = 0;

    virtual SLANG_NO_THROW Result SLANG_MCALL getNativeHandle(NativeHandle* outHandle) = 0;
};

class IPassEncoder : public ISlangUnknown
{
    SLANG_COM_INTERFACE(0x159cd708, 0x4762, 0x4f30, {0xb5, 0x3f, 0xbe, 0x2a, 0xb5, 0x7d, 0x7c, 0x46});

public:
    virtual SLANG_NO_THROW void SLANG_MCALL pushDebugGroup(const char* name, const MarkerColor& color) = 0;
    virtual SLANG_NO_THROW void SLANG_MCALL popDebugGroup() = 0;
    virtual SLANG_NO_THROW void SLANG_MCALL insertDebugMarker(const char* name, const MarkerColor& color) = 0;

    virtual SLANG_NO_THROW void SLANG_MCALL writeTimestamp(IQueryPool* queryPool, uint32_t queryIndex) = 0;

    virtual SLANG_NO_THROW void SLANG_MCALL end() = 0;
};

class IRenderPassEncoder : public IPassEncoder
{
    SLANG_COM_INTERFACE(0x4f904e1a, 0xa5ed, 0x4496, {0xaa, 0xc6, 0xde, 0xcf, 0x68, 0x1e, 0x6c, 0x74});

public:
    virtual SLANG_NO_THROW IShaderObject* SLANG_MCALL bindPipeline(IRenderPipeline* pipeline) = 0;
    virtual SLANG_NO_THROW void SLANG_MCALL bindPipeline(IRenderPipeline* pipeline, IShaderObject* rootObject) = 0;

    virtual SLANG_NO_THROW void SLANG_MCALL setRenderState(const RenderState& state) = 0;
    virtual SLANG_NO_THROW void SLANG_MCALL draw(const DrawArguments& args) = 0;
    virtual SLANG_NO_THROW void SLANG_MCALL drawIndexed(const DrawArguments& args) = 0;
    virtual SLANG_NO_THROW void SLANG_MCALL drawIndirect(
        uint32_t maxDrawCount,
        BufferOffsetPair argBuffer,
        BufferOffsetPair countBuffer = {}
    ) = 0;
    virtual SLANG_NO_THROW void SLANG_MCALL drawIndexedIndirect(
        uint32_t maxDrawCount,
        BufferOffsetPair argBuffer,
        BufferOffsetPair countBuffer = {}
    ) = 0;
    virtual SLANG_NO_THROW void SLANG_MCALL drawMeshTasks(uint32_t x, uint32_t y, uint32_t z) = 0;
};

class IComputePassEncoder : public IPassEncoder
{
    SLANG_COM_INTERFACE(0x8479334f, 0xfb45, 0x471c, {0xb7, 0x75, 0x94, 0xa5, 0x76, 0x72, 0x32, 0xc8});

public:
    virtual SLANG_NO_THROW IShaderObject* SLANG_MCALL bindPipeline(IComputePipeline* pipeline) = 0;
    virtual SLANG_NO_THROW void SLANG_MCALL bindPipeline(IComputePipeline* pipeline, IShaderObject* rootObject) = 0;

    virtual SLANG_NO_THROW void SLANG_MCALL dispatchCompute(uint32_t x, uint32_t y, uint32_t z) = 0;
    virtual SLANG_NO_THROW void SLANG_MCALL dispatchComputeIndirect(BufferOffsetPair argBuffer) = 0;
};

class IRayTracingPassEncoder : public IPassEncoder
{
    SLANG_COM_INTERFACE(0x4fe41081, 0x819c, 0x4fdc, {0x80, 0x78, 0x40, 0x31, 0x9c, 0x01, 0xff, 0xad});

public:
    virtual SLANG_NO_THROW IShaderObject* SLANG_MCALL bindPipeline(
        IRayTracingPipeline* pipeline,
        IShaderTable* shaderTable
    ) = 0;
    virtual SLANG_NO_THROW void SLANG_MCALL bindPipeline(
        IRayTracingPipeline* pipeline,
        IShaderTable* shaderTable,
        IShaderObject* rootObject
    ) = 0;

    virtual SLANG_NO_THROW void SLANG_MCALL dispatchRays(
        uint32_t rayGenShaderIndex,
        uint32_t width,
        uint32_t height,
        uint32_t depth
    ) = 0;
};

struct CommandEncoderDesc
{
    static constexpr StructType kStructType = StructType::CommandEncoderDesc;
    StructType structType = kStructType;
    const void* next = nullptr;

    /// The name of the command encoder for debugging purposes.
    const char* label = nullptr;
};

struct ExecuteCallbackContext
{
    /// Native handle for the active backend command context.
    /// D3D11 supplies D3D11DeviceContext, D3D12 supplies D3D12GraphicsCommandList,
    /// Vulkan supplies VkCommandBuffer, Metal supplies MTLCommandBuffer, CUDA
    /// supplies CUstream, and WGPU supplies WGPUCommandEncoder. Backends without
    /// an active native command context pass Undefined.
    NativeHandle nativeHandle;
};

typedef void(SLANG_MCALL* ExecuteCallbackFunc)(
    const ExecuteCallbackContext* context,
    void* userObject,
    const void* userData,
    Size userDataSize
);
typedef void(SLANG_MCALL* ExecuteCallbackObjectFunc)(void* userObject);

struct ExecuteCallbackDesc
{
    /// Function to call when the callback command is recorded/executed.
    ExecuteCallbackFunc callback = nullptr;

    /// Optional object retained until the command buffer is reset or destroyed.
    void* userObject = nullptr;
    ExecuteCallbackObjectFunc retainUserObject = nullptr;
    ExecuteCallbackObjectFunc releaseUserObject = nullptr;

    /// Optional small user-data block copied into the command buffer.
    const void* userData = nullptr;
    Size userDataSize = 0;
};

class ICommandEncoder : public ISlangUnknown
{
    SLANG_COM_INTERFACE(0x8ee39d55, 0x2b07, 0x4e61, {0x8f, 0x13, 0x1d, 0x6c, 0x01, 0xa9, 0x15, 0x43});

public:
    virtual SLANG_NO_THROW const CommandEncoderDesc& SLANG_MCALL getDesc() = 0;

    virtual SLANG_NO_THROW IRenderPassEncoder* SLANG_MCALL beginRenderPass(const RenderPassDesc& desc) = 0;
    virtual SLANG_NO_THROW IComputePassEncoder* SLANG_MCALL beginComputePass() = 0;
    virtual SLANG_NO_THROW IRayTracingPassEncoder* SLANG_MCALL beginRayTracingPass() = 0;

    virtual SLANG_NO_THROW void SLANG_MCALL copyBuffer(
        IBuffer* dst,
        Offset dstOffset,
        IBuffer* src,
        Offset srcOffset,
        Size size
    ) = 0;

    /// Copies texture from src to dst. If dstSubresource and srcSubresource has mipCount = 0
    /// and layerCount = 0, the entire resource is being copied and dstOffset, srcOffset and extent
    /// arguments are ignored.
    virtual SLANG_NO_THROW void SLANG_MCALL copyTexture(
        ITexture* dst,
        SubresourceRange dstSubresource,
        Offset3D dstOffset,
        ITexture* src,
        SubresourceRange srcSubresource,
        Offset3D srcOffset,
        Extent3D extent
    ) = 0;

    /// Copies texture to a buffer. Each row is aligned to dstRowPitch.
    virtual SLANG_NO_THROW void SLANG_MCALL copyTextureToBuffer(
        IBuffer* dst,
        Offset dstOffset,
        Size dstSize,
        Size dstRowPitch,
        ITexture* src,
        uint32_t srcLayer,
        uint32_t srcMip,
        Offset3D srcOffset,
        Extent3D extent
    ) = 0;


    /// Copies buffer to a texture.
    virtual SLANG_NO_THROW void SLANG_MCALL copyBufferToTexture(
        ITexture* dst,
        uint32_t dstLayer,
        uint32_t dstMip,
        Offset3D dstOffset,
        IBuffer* src,
        Offset srcOffset,
        Size srcSize,
        Size srcRowPitch,
        Extent3D extent
    ) = 0;

    virtual SLANG_NO_THROW Result SLANG_MCALL uploadTextureData(
        ITexture* dst,
        SubresourceRange subresourceRange,
        Offset3D offset,
        Extent3D extent,
        const SubresourceData* subresourceData,
        uint32_t subresourceDataCount
    ) = 0;

    virtual SLANG_NO_THROW Result SLANG_MCALL uploadBufferData(
        IBuffer* dst,
        Offset offset,
        Size size,
        const void* data
    ) = 0;

    /// Clear a buffer range to zero. The offset and size must be multiples of 4 bytes.
    /// On D3D11, structured buffers additionally require the resolved offset and size
    /// to be multiples of BufferDesc::elementSize.
    virtual SLANG_NO_THROW void SLANG_MCALL clearBuffer(IBuffer* buffer, BufferRange range = kEntireBuffer) = 0;

    inline void clearBuffer(IBuffer* buffer, uint64_t offset, uint64_t size) { clearBuffer(buffer, {offset, size}); }

    virtual SLANG_NO_THROW void SLANG_MCALL clearTextureFloat(
        ITexture* texture,
        SubresourceRange subresourceRange,
        float clearValue[4]
    ) = 0;

    virtual SLANG_NO_THROW void SLANG_MCALL clearTextureUint(
        ITexture* texture,
        SubresourceRange subresourceRange,
        uint32_t clearValue[4]
    ) = 0;

    virtual SLANG_NO_THROW void SLANG_MCALL clearTextureSint(
        ITexture* texture,
        SubresourceRange subresourceRange,
        int32_t clearValue[4]
    ) = 0;

    virtual SLANG_NO_THROW void SLANG_MCALL clearTextureDepthStencil(
        ITexture* texture,
        SubresourceRange subresourceRange,
        bool clearDepth,
        float depthValue,
        bool clearStencil,
        uint8_t stencilValue
    ) = 0;

    virtual SLANG_NO_THROW void SLANG_MCALL resolveQuery(
        IQueryPool* queryPool,
        uint32_t index,
        uint32_t count,
        IBuffer* buffer,
        uint64_t offset
    ) = 0;

    virtual SLANG_NO_THROW void SLANG_MCALL buildAccelerationStructure(
        const AccelerationStructureBuildDesc& desc,
        IAccelerationStructure* dst,
        IAccelerationStructure* src,
        BufferOffsetPair scratchBuffer,
        uint32_t propertyQueryCount,
        const AccelerationStructureQueryDesc* queryDescs
    ) = 0;

    virtual SLANG_NO_THROW void SLANG_MCALL buildMicromap(
        const MicromapBuildDesc& desc,
        IMicromap* dst,
        BufferOffsetPair scratchBuffer
    ) = 0;

    virtual SLANG_NO_THROW void SLANG_MCALL copyAccelerationStructure(
        IAccelerationStructure* dst,
        IAccelerationStructure* src,
        AccelerationStructureCopyMode mode
    ) = 0;

    virtual SLANG_NO_THROW void SLANG_MCALL queryAccelerationStructureProperties(
        uint32_t accelerationStructureCount,
        IAccelerationStructure** accelerationStructures,
        uint32_t queryCount,
        const AccelerationStructureQueryDesc* queryDescs
    ) = 0;

    virtual SLANG_NO_THROW void SLANG_MCALL executeClusterOperation(const ClusterOperationDesc& desc) = 0;

    virtual SLANG_NO_THROW void SLANG_MCALL convertCooperativeVectorMatrix(
        IBuffer* dstBuffer,
        const CooperativeVectorMatrixDesc* dstDescs,
        IBuffer* srcBuffer,
        const CooperativeVectorMatrixDesc* srcDescs,
        uint32_t matrixCount
    ) = 0;

    virtual SLANG_NO_THROW void SLANG_MCALL setBufferState(IBuffer* buffer, ResourceState state) = 0;

    virtual SLANG_NO_THROW void SLANG_MCALL setTextureState(
        ITexture* texture,
        SubresourceRange subresourceRange,
        ResourceState state
    ) = 0;

    virtual SLANG_NO_THROW void SLANG_MCALL globalBarrier() = 0;

    /// Activate all destinations in `after` as one batch.
    /// On this queue, prior accesses to overlapping aliases happen before later accesses to the destinations.
    /// All other resources overlapping any destination become inactive and lose their tracked state before
    /// any destination is activated. Destination contents are undefined after activation.
    /// Cross-queue synchronization is the caller's responsibility.
    ///
    /// `before` is an optional predecessor list for validation; it may be empty for first activation.
    /// Each predecessor must overlap at least one destination in the same heap. The list does not limit
    /// which overlapping aliases are deactivated.
    /// `after` must be non-empty, and its resources must not overlap each other.
    /// Both lists contain placed buffers or textures on the encoder's device. They describe sets, not
    /// corresponding pairs, and may span multiple heaps.
    /// Both arrays are consumed during this call; the command buffer retains all referenced resources.
    virtual SLANG_NO_THROW void SLANG_MCALL aliasResources(
        uint32_t beforeCount,
        IResource* const* before,
        uint32_t afterCount,
        IResource* const* after
    ) = 0;

    inline void aliasResources(IResource* before, IResource* after)
    {
        aliasResources(before ? 1 : 0, before ? &before : nullptr, 1, &after);
    }

    inline void setTextureState(ITexture* texture, ResourceState state)
    {
        setTextureState(texture, kEntireTexture, state);
    }

    virtual SLANG_NO_THROW void SLANG_MCALL pushDebugGroup(const char* name, const MarkerColor& color) = 0;
    virtual SLANG_NO_THROW void SLANG_MCALL popDebugGroup() = 0;
    virtual SLANG_NO_THROW void SLANG_MCALL insertDebugMarker(const char* name, const MarkerColor& color) = 0;

    virtual SLANG_NO_THROW void SLANG_MCALL writeTimestamp(IQueryPool* queryPool, uint32_t queryIndex) = 0;

    virtual SLANG_NO_THROW void SLANG_MCALL executeCallback(const ExecuteCallbackDesc& desc) = 0;

    virtual SLANG_NO_THROW Result SLANG_MCALL finish(
        const CommandBufferDesc& desc,
        ICommandBuffer** outCommandBuffer
    ) = 0;

    inline Result finish(ICommandBuffer** outCommandBuffer) { return finish(CommandBufferDesc{}, outCommandBuffer); }

    inline ComPtr<ICommandBuffer> finish(const CommandBufferDesc& desc)
    {
        ComPtr<ICommandBuffer> commandBuffer;
        SLANG_RETURN_NULL_ON_FAIL(finish(desc, commandBuffer.writeRef()));
        return commandBuffer;
    }

    inline ComPtr<ICommandBuffer> finish()
    {
        ComPtr<ICommandBuffer> commandBuffer;
        SLANG_RETURN_NULL_ON_FAIL(finish(commandBuffer.writeRef()));
        return commandBuffer;
    }

    virtual SLANG_NO_THROW Result SLANG_MCALL getNativeHandle(NativeHandle* outHandle) = 0;
};

#if 0
class ICommandBufferD3D12 : public ICommandBuffer
{
    SLANG_COM_INTERFACE(0xd0197946, 0xf266, 0x4638, {0x85, 0x16, 0x60, 0xdc, 0x35, 0x70, 0x8c, 0x0f});

public:
    virtual SLANG_NO_THROW void SLANG_MCALL invalidateDescriptorHeapBinding() = 0;
    virtual SLANG_NO_THROW void SLANG_MCALL ensureInternalDescriptorHeapsBound() = 0;
};
#endif

enum class QueueType
{
    Graphics,
};

enum class CpuTimestampDomain
{
    Unknown,
    QueryPerformanceCounter,
    ClockMonotonic,
    ClockMonotonicRaw,
    MachAbsoluteTime,
};

struct TimestampCalibration
{
    /// The domain of the CPU timestamp.
    CpuTimestampDomain cpuDomain = CpuTimestampDomain::Unknown;
    /// The current CPU timestamp.
    uint64_t cpuTimestamp = 0;
    /// The frequency of the CPU timestamp in ticks per second.
    uint64_t cpuFrequency = 0;
    /// The current GPU timestamp.
    uint64_t gpuTimestamp = 0;
    /// The frequency of the GPU timestamp in ticks per second.
    uint64_t gpuFrequency = 0;
    /// The maximum deviation between the CPU and GPU timestamps in nanoseconds.
    uint64_t maxDeviationNs = 0;
};

// The NULL CUDA stream is valid (it refers to the default stream), so we
// use this constant to indicate the absence of one.
void* const kInvalidCUDAStream = reinterpret_cast<void*>(~uintptr_t{0});

struct SubmitDesc
{
    ICommandBuffer** commandBuffers = nullptr;
    uint32_t commandBufferCount = 0;
    IFence** waitFences = nullptr;
    const uint64_t* waitFenceValues = nullptr;
    uint32_t waitFenceCount = 0;
    IFence** signalFences = nullptr;
    const uint64_t* signalFenceValues = nullptr;
    uint32_t signalFenceCount = 0;

    // The CUDA stream to use for the submission. Ignored on non-CUDA backends.
    // If set to `kInvalidCUDAStream`, the CUDA stream associated with the device
    // queue is used, which in the default case the default (NULL) stream.
    void* cudaStream = kInvalidCUDAStream;
};

class ICommandQueue : public ISlangUnknown
{
    SLANG_COM_INTERFACE(0xc530a6bd, 0x6d1b, 0x475f, {0x9a, 0x71, 0xc2, 0x06, 0x67, 0x1f, 0x59, 0xc3});

public:
    virtual SLANG_NO_THROW QueueType SLANG_MCALL getType() = 0;

    virtual SLANG_NO_THROW Result SLANG_MCALL createCommandEncoder(
        const CommandEncoderDesc& desc,
        ICommandEncoder** outEncoder
    ) = 0;

    inline Result createCommandEncoder(ICommandEncoder** outEncoder)
    {
        return createCommandEncoder(CommandEncoderDesc{}, outEncoder);
    }

    inline ComPtr<ICommandEncoder> createCommandEncoder(const CommandEncoderDesc& desc)
    {
        ComPtr<ICommandEncoder> encoder;
        SLANG_RETURN_NULL_ON_FAIL(createCommandEncoder(desc, encoder.writeRef()));
        return encoder;
    }

    inline ComPtr<ICommandEncoder> createCommandEncoder()
    {
        ComPtr<ICommandEncoder> encoder;
        SLANG_RETURN_NULL_ON_FAIL(createCommandEncoder(encoder.writeRef()));
        return encoder;
    }

    virtual SLANG_NO_THROW Result SLANG_MCALL submit(const SubmitDesc& desc) = 0;

    inline Result submit(ICommandBuffer* commandBuffer)
    {
        // TODO: Remove this check once debug layer is correctly wrapping queue.
        // Right now, internally accessed queues aren't guaranteed to be wrapped
        // by debug layer, so a null commandBuffer doesn't get caught.
        if (!commandBuffer)
            return SLANG_E_INVALID_ARG;

        SubmitDesc desc = {};
        desc.commandBuffers = &commandBuffer;
        desc.commandBufferCount = 1;
        return submit(desc);
    }

    virtual SLANG_NO_THROW Result SLANG_MCALL waitOnHost() = 0;

    virtual SLANG_NO_THROW Result SLANG_MCALL getNativeHandle(NativeHandle* outHandle) = 0;

    virtual SLANG_NO_THROW Result SLANG_MCALL getTimestampCalibration(TimestampCalibration* outCalibration) = 0;
};

struct SurfaceInfo
{
    /// The preferred format for the surface.
    Format preferredFormat;
    /// The surface-level upper bound for supported texture usage.
    /// The actual support may be more limited depending on the selected format.
    TextureUsage supportedUsage;
    /// The list of supported formats for the surface.
    const Format* formats;
    /// The number of supported formats for the surface.
    uint32_t formatCount;
};

struct SurfaceConfig
{
    /// Surface format. If left undefined, the preferred format is used.
    Format format = Format::Undefined;
    /// Usage of the surface. If left undefined, the backend selects a safe,
    /// format-compatible subset of the supported usage.
    TextureUsage usage = TextureUsage::None;
    // size_t viewFormatCount;
    // const Format* viewFormats;
    /// Width of the surface in pixels.
    uint32_t width = 0;
    /// Height of the surface in pixels.
    uint32_t height = 0;
    /// Desired number of images in the swap chain.
    uint32_t desiredImageCount = 3;
    /// Enable/disable vertical synchronization.
    bool vsync = true;
};

class ISurface : public ISlangUnknown
{
    SLANG_COM_INTERFACE(0xd6c37a71, 0x7d0d, 0x4714, {0xb7, 0xa3, 0x25, 0xca, 0x81, 0x73, 0x0c, 0x37});

public:
    virtual SLANG_NO_THROW const SurfaceInfo& SLANG_MCALL getInfo() = 0;
    virtual SLANG_NO_THROW const SurfaceConfig* SLANG_MCALL getConfig() = 0;
    /// May return SLANG_E_NOT_AVAILABLE if the window temporarily has no drawable area.
    /// In that case getConfig() returns null; try configuring again after a window change.
    virtual SLANG_NO_THROW Result SLANG_MCALL configure(const SurfaceConfig& config) = 0;
    virtual SLANG_NO_THROW Result SLANG_MCALL unconfigure() = 0;
    /// Wait for the backend's next surface image or frame slot before sampling input.
    /// This may reserve an image internally, but does not expose it or attach surface
    /// synchronization to GPU submissions. Offscreen work can be submitted before acquisition.
    /// Repeated waits before acquisition refer to the same frame. configure/unconfigure may
    /// discard an unexposed reservation; an acquired image must instead be presented first.
    /// This is not an exact display-deadline wait. Browser WebGPU returns SLANG_E_NOT_IMPLEMENTED:
    /// its frame pacing belongs to the browser event loop. SLANG_E_NOT_AVAILABLE indicates a
    /// temporary acquisition failure; if getConfig() is null, reconfigure before retrying.
    virtual SLANG_NO_THROW Result SLANG_MCALL waitForNextImage() = 0;
    /// May return SLANG_E_NOT_AVAILABLE with a null image if a window change invalidates
    /// the swapchain. getConfig() then returns null; reconfigure before acquiring again.
    /// A temporary drawable timeout also returns SLANG_E_NOT_AVAILABLE but retains getConfig();
    /// in that case acquisition can be retried without reconfiguration.
    /// Exposes a previously reserved image, or acquires one directly if no wait was requested.
    virtual SLANG_NO_THROW Result SLANG_MCALL acquireNextImage(ITexture** outTexture) = 0;
    /// Present the acquired image. If a window change invalidates the swapchain, this may
    /// return SLANG_E_NOT_AVAILABLE: the acquired image is consumed, getConfig() returns null,
    /// and the caller must release image references and reconfigure before acquiring again.
    virtual SLANG_NO_THROW Result SLANG_MCALL present() = 0;

    ComPtr<ITexture> acquireNextImage()
    {
        ComPtr<ITexture> texture;
        SLANG_RETURN_NULL_ON_FAIL(acquireNextImage(texture.writeRef()));
        return texture;
    }
};


struct HeapAlloc
{
    Offset offset = 0;
    Size size = 0;
    void* pageId = nullptr;
    uint32_t nodeIndex = 0xffffffff;
    uintptr_t address = 0;

    DeviceAddress getDeviceAddress() const { return DeviceAddress(address); }
    void* getHostPtr() const { return reinterpret_cast<void*>(address); }

    bool isValid() const { return address != 0; }
    operator bool() const { return isValid(); }
};

enum class HeapUsage
{
    None = 0,
    Shared = (1 << 0),
};
SLANG_RHI_ENUM_CLASS_OPERATORS(HeapUsage);

/// Configuration for heap caching allocator.
/// When enabled, freed pages are cached for reuse instead of being returned to the GPU.
/// This reduces allocation overhead and improves performance for repeated allocations.
struct HeapCachingConfig
{
    /// Enable caching allocator (default: true)
    bool enabled = true;
};

struct HeapDesc
{
    static constexpr StructType kStructType = StructType::HeapDesc;
    StructType structType = kStructType;

    /// Type of memory heap should reside in.
    MemoryType memoryType = MemoryType::DeviceLocal;

    /// Usage flags for the heap.
    HeapUsage usage = HeapUsage::None;

    /// The label for the heap.
    const char* label = nullptr;

    /// Caching allocator configuration
    HeapCachingConfig caching;
};

struct HeapAllocDesc
{
    Size size = 0;
    Size alignment = 0;

    /// Stream context for multi-stream tracking (backend-specific handle).
    /// Set to the encoding stream when allocating during command encoding.
    /// Set to kInvalidCUDAStream (default) when allocating outside encoding context.
    /// Note: nullptr is valid (represents default stream in CUDA), use kInvalidCUDAStream for "no context".
    void* stream = kInvalidCUDAStream;
};

struct HeapReport
{
    char label[128] = {};
    uint32_t numPages = 0;
    uint64_t totalAllocated = 0;
    uint64_t totalMemUsage = 0;
    uint64_t numAllocations = 0;
};

class IHeap : public ISlangUnknown
{
    SLANG_COM_INTERFACE(0x1c3b8f2a, 0x4d5e, 0x4b6c, {0x9f, 0x7d, 0x3e, 0x1c, 0x8b, 0x6f, 0x2c, 0x5a});

public:
    virtual SLANG_NO_THROW Result SLANG_MCALL allocate(const HeapAllocDesc& desc, HeapAlloc* outAllocation) = 0;

    virtual SLANG_NO_THROW Result SLANG_MCALL free(HeapAlloc allocation) = 0;

    virtual SLANG_NO_THROW Result SLANG_MCALL report(HeapReport* outReport) = 0;

    HeapReport report()
    {
        HeapReport res;
        report(&res);
        return res;
    }

    virtual SLANG_NO_THROW Result SLANG_MCALL flush() = 0;

    virtual SLANG_NO_THROW Result SLANG_MCALL removeEmptyPages() = 0;
};

/// Resource categories permitted by a heap. Compatibility also depends on `ResourceMemoryRequirements`.
enum class ResourceHeapUsage : uint32_t
{
    None = 0,
    Buffers = (1 << 0),
    NonRtDsTextures = (1 << 1),
    RtDsTextures = (1 << 2),
    All = (1 << 0) | (1 << 1) | (1 << 2),
};
SLANG_RHI_ENUM_CLASS_OPERATORS(ResourceHeapUsage);

enum class ResourceMemoryRequirementFlags : uint32_t
{
    None = 0,
    /// The resource cannot be placed in a resource heap.
    RequiresDedicatedAllocation = (1 << 0),
    /// A dedicated allocation is preferred but not required.
    PrefersDedicatedAllocation = (1 << 1),
};
SLANG_RHI_ENUM_CLASS_OPERATORS(ResourceMemoryRequirementFlags);

/// Memory requirements for placing a resource, valid only with the originating device.
struct ResourceMemoryRequirements
{
    static constexpr StructType kStructType = StructType::ResourceMemoryRequirements;
    StructType structType = kStructType;
    /// Output extension chain for future allocation constraints.
    void* next = nullptr;

    Size size = 0;
    /// Required alignment of the resource offset within the heap.
    Size alignment = 0;
    /// Required alignment of the native heap allocation itself.
    Size heapAlignment = 0;
    MemoryType memoryType = MemoryType::DeviceLocal;
    ResourceHeapUsage usage = ResourceHeapUsage::None;
    ResourceMemoryRequirementFlags flags = ResourceMemoryRequirementFlags::None;
    /// Internal device identity and allocation compatibility constraints (e.g. Vulkan memory types).
    /// Pass the queried requirements unchanged to heap creation/compatibility queries. Applications
    /// must not interpret, modify, or persist this opaque data.
    uint64_t _compatibility[2] = {};
};

/// Describes a heap compatible with every supplied resource requirement.
struct ResourceHeapDesc
{
    static constexpr StructType kStructType = StructType::ResourceHeapDesc;
    StructType structType = kStructType;
    const void* next = nullptr;

    MemoryType memoryType = MemoryType::DeviceLocal;
    /// Allowed resource categories. When None, the value is derived from `requirements`.
    ResourceHeapUsage usage = ResourceHeapUsage::None;
    Size size = 0;
    /// Requested heap alignment. Zero lets the backend derive it from `requirements`.
    Size alignment = 0;
    /// Non-empty array of requirements the heap must support, copied during creation.
    const ResourceMemoryRequirements* requirements = nullptr;
    uint32_t requirementCount = 0;
    const char* label = nullptr;
};

class IResourceHeap : public ISlangUnknown
{
    SLANG_COM_INTERFACE(0xcd98d956, 0x6c48, 0x4e75, {0xb4, 0xeb, 0xe2, 0x72, 0x14, 0x93, 0x6b, 0xa0});

public:
    virtual SLANG_NO_THROW const ResourceHeapDesc& SLANG_MCALL getDesc() = 0;
    virtual SLANG_NO_THROW Result SLANG_MCALL getNativeHandle(NativeHandle* outHandle) = 0;
};

struct AdapterLUID
{
    uint8_t luid[16];

    bool operator==(const AdapterLUID& other) const
    {
        for (size_t i = 0; i < sizeof(AdapterLUID::luid); ++i)
            if (luid[i] != other.luid[i])
                return false;
        return true;
    }
    bool operator!=(const AdapterLUID& other) const { return !this->operator==(other); }
};

enum class AdapterType
{
    Discrete,
    Integrated,
    Software,
    Unknown,
};

struct AdapterInfo
{
    // Device type of the adapter.
    DeviceType deviceType;

    // Type of the adapter (e.g. discrete, integrated, software).
    AdapterType adapterType;

    // Descriptive name of the adapter.
    char name[128];

    // Unique identifier for the vendor (0 if not available).
    uint32_t vendorID;

    // Unique identifier for the physical device among devices from the vendor (0 if not available)
    uint32_t deviceID;

    // Logically unique identifier of the adapter.
    AdapterLUID luid;
};

class IAdapter
{
public:
    virtual SLANG_NO_THROW const AdapterInfo& SLANG_MCALL getInfo() const = 0;
};

struct DeviceLimits
{
    /// Maximum buffer size in bytes.
    uint64_t maxBufferSize;

    /// Maximum dimension for 1D textures.
    uint32_t maxTextureDimension1D;
    /// Maximum dimensions for 2D textures.
    uint32_t maxTextureDimension2D;
    /// Maximum dimensions for 3D textures.
    uint32_t maxTextureDimension3D;
    /// Maximum dimensions for cube textures.
    uint32_t maxTextureDimensionCube;
    /// Maximum number of texture layers.
    uint32_t maxTextureLayers;

    /// Maximum number of vertex input elements in a graphics pipeline.
    uint32_t maxVertexInputElements;
    /// Maximum offset of a vertex input element in the vertex stream.
    uint32_t maxVertexInputElementOffset;
    /// Maximum number of vertex streams in a graphics pipeline.
    uint32_t maxVertexStreams;
    /// Maximum stride of a vertex stream.
    uint32_t maxVertexStreamStride;

    /// Maximum number of threads per thread group.
    uint32_t maxComputeThreadsPerGroup;
    /// Maximum dimensions of a thread group.
    uint32_t maxComputeThreadGroupSize[3];
    /// Maximum number of thread groups per dimension in a single dispatch.
    uint32_t maxComputeDispatchThreadGroups[3];

    /// Minimum number of lanes in a wave/subgroup/warp.
    /// 0 if the size is unknown or not applicable.
    uint32_t minWaveSize;
    /// Maximum number of lanes in a wave/subgroup/warp.
    /// 0 if the size is unknown or not applicable.
    uint32_t maxWaveSize;

    /// Maximum number of viewports per pipeline.
    uint32_t maxViewports;
    /// Maximum viewport dimensions.
    uint32_t maxViewportDimensions[2];
    /// Maximum framebuffer dimensions.
    uint32_t maxFramebufferDimensions[3];

    /// Maximum samplers visible in a shader stage.
    uint32_t maxShaderVisibleSamplers;
};

struct DeviceInfo
{
    DeviceType deviceType;

    DeviceLimits limits;

    /// The name of the graphics API being used by this device.
    const char* apiName = nullptr;

    /// The name of the graphics adapter.
    const char* adapterName = nullptr;

    /// The LUID of the graphics adapter.
    AdapterLUID adapterLUID;

    /// The clock frequency used in timestamp queries.
    /// This is a legacy/static convenience value for converting differences
    /// between QueryType::Timestamp results. New code that needs to correlate
    /// GPU timestamps with a CPU clock should use
    /// ICommandQueue::getTimestampCalibration().
    uint64_t timestampFrequency = 0;

    /// The version of OptiX used by the device (0 if OptiX is not supported).
    /// The format matches the OPTIX_VERSION macro, e.g. 90000 for version 9.0.0.
    uint32_t optixVersion = 0;
};

enum class DebugMessageType
{
    Info,
    Warning,
    Error
};
enum class DebugMessageSource
{
    Layer,
    Driver,
    Slang
};
class IDebugCallback
{
public:
    /// May be called concurrently from multiple threads. Implementations must provide any required synchronization.
    /// `message` is valid only for the duration of the call.
    virtual SLANG_NO_THROW void SLANG_MCALL handleMessage(
        DebugMessageType type,
        DebugMessageSource source,
        const char* message
    ) = 0;
};

/// Provides the slang global session to device initialization (see SlangDesc::slangGlobalSessionProvider).
class ISlangGlobalSessionProvider
{
public:
    /// Called at most once per createDevice call, on the thread creating the device. May block, for example while
    /// another thread creates the global session. Writes a new reference to the global session to outGlobalSession,
    /// which the device takes ownership of. Returning a failure fails device creation.
    virtual SLANG_NO_THROW Result SLANG_MCALL getSlangGlobalSession(slang::IGlobalSession** outGlobalSession) = 0;
};

struct SlangDesc
{
    /// (optional) A slang global session object, if null a new one will be created.
    slang::IGlobalSession* slangGlobalSession = nullptr;

    /// (optional) Provides the slang global session if slangGlobalSession is null. Device initialization asks for it
    /// only when it first needs it, after creating the native device, so the application can create the global
    /// session in parallel to creating the device.
    ISlangGlobalSessionProvider* slangGlobalSessionProvider = nullptr;

    SlangMatrixLayoutMode defaultMatrixLayoutMode = SLANG_MATRIX_LAYOUT_ROW_MAJOR;

    const char* const* searchPaths = nullptr;
    uint32_t searchPathCount = 0;

    const slang::PreprocessorMacroDesc* preprocessorMacros = nullptr;
    uint32_t preprocessorMacroCount = 0;

    const slang::CompilerOptionEntry* compilerOptionEntries = nullptr;
    uint32_t compilerOptionEntryCount = 0;

    /// (optional) Target shader profile. If null this will be set to platform dependent default.
    const char* targetProfile = nullptr;

    SlangFloatingPointMode floatingPointMode = SLANG_FLOATING_POINT_MODE_DEFAULT;
    SlangOptimizationLevel optimizationLevel = SLANG_OPTIMIZATION_LEVEL_DEFAULT;
    SlangTargetFlags targetFlags = kDefaultTargetFlags;
    SlangLineDirectiveMode lineDirectiveMode = SLANG_LINE_DIRECTIVE_MODE_DEFAULT;
};

struct BindlessDesc
{
    // Maximum number of bindless buffers.
    uint32_t bufferCount = 1024;
    // Maximum number of bindless textures.
    uint32_t textureCount = 1024;
    // Maximum number of bindless samplers.
    uint32_t samplerCount = 128;
    // Maximum number of bindless combined texture samplers.
    uint32_t combinedTextureSamplerCount = 1024;
    // Maximum number of bindless acceleration structures.
    uint32_t accelerationStructureCount = 128;
};

struct DeviceNativeHandles
{
    NativeHandle handles[3] = {};
};

enum class AftermathFlags
{
    None = 0,
    Minimum = (1 << 0),
    EnableMarkers = (1 << 1),
    EnableResourceTracking = (1 << 2),
    CallStackCapturing = (1 << 3),
    GenerateShaderDebugInfo = (1 << 4),
    EnableShaderErrorReporting = (1 << 5),

    Default = EnableMarkers | EnableResourceTracking | CallStackCapturing | GenerateShaderDebugInfo |
              EnableShaderErrorReporting,
};
SLANG_RHI_ENUM_CLASS_OPERATORS(AftermathFlags);

enum class PipelineCompilationMode
{
    /// Compile pipelines using the default policy immediately and resolve explicitly deferred pipelines sequentially.
    Serial,

    /// Experimental: defer pipelines using the default policy and resolve deferred pipelines using available task
    /// parallelism.
    Parallel,
};

struct DeviceDesc
{
    static constexpr StructType kStructType = StructType::DeviceDesc;
    StructType structType = kStructType;
    const void* next = nullptr;

    // The underlying API/Platform of the device.
    DeviceType deviceType = DeviceType::Default;
    // The device's handles (if they exist) and their associated API. For D3D12, this contains a single
    // NativeHandle for the ID3D12Device. For Vulkan, the first NativeHandle is the VkInstance, the second is the
    // VkPhysicalDevice, and the third is the VkDevice. The Vulkan backend requires Vulkan 1.3: the VkInstance
    // must be created with apiVersion 1.3 or newer, and the physical device must support Vulkan 1.3.
    // Importing a VkDevice requires VulkanDeviceExtendedDesc::existingDeviceCreateInfo, which describes the extensions
    // and features it was created with. An existing VkDevice must have the Vulkan 1.2 timelineSemaphore and the Vulkan
    // 1.3 synchronization2 and dynamicRendering features enabled.
    // For CUDA, this contains a handle for the device and/or a handle for the context. If context is provided,
    // device is ignored (and retreived from context). If only device is provided, a context is created for it.
    DeviceNativeHandles existingDeviceHandles;
    // Adapter to use.
    IAdapter* adapter = nullptr;
    // Number of required features.
    uint32_t requiredFeatureCount = 0;
    // Array of required features, whose size is `requiredFeatureCount`.
    const Feature* requiredFeatures = nullptr;
    // Configurations for Slang compiler.
    SlangDesc slang = {};

    // Interface to persistent shader cache.
    IPersistentCache* persistentShaderCache = nullptr;
    // Interface to persistent pipeline cache.
    IPersistentCache* persistentPipelineCache = nullptr;

    /// NVAPI shader extension uav slot (-1 disables the extension).
    uint32_t nvapiExtUavSlot = uint32_t(-1);
    /// NVAPI shader extension register space.
    uint32_t nvapiExtRegisterSpace = 0;

    /// OptiX version to use (0 to use latest).
    /// The format matches the OPTIX_VERSION macro, e.g. 90000 for version 9.0.0.
    uint32_t requiredOptixVersion = 0;

    /// Optional root directory containing versioned OptiX device headers, e.g. <root>/8_1/optix.h.
    /// CUDA adds the directory matching the selected OptiX runtime to the default Slang session's
    /// NVRTC include paths. Device creation fails with SLANG_E_INVALID_ARG if that optix.h is missing.
    /// Null leaves include paths under caller control. Ignored by other backends or when OptiX is unavailable.
    /// When set, caller-supplied compiler options must not add competing OptiX header directories.
    /// The string only needs to remain valid until createDevice returns.
    const char* optixDeviceHeaderRoot = nullptr;

    /// Enable validation for the Slang-RHI API.
    /// This does not enable downstream API debug layers (D3D12/Vulkan validation layers).
    bool enableValidation = false;
    /// Enable downstream API raytracing validation (CUDA | D3D12 | Vulkan).
    bool enableRayTracingValidation = false;
    /// Enable NVIDIA Aftermath (D3D11 | D3D12 | Vulkan).
    bool enableAftermath = false;

    /// Requires `this->enableAftermath == true`.
    /// Aftermath configuration.
    AftermathFlags aftermathFlags = AftermathFlags::Default;
    /// Debug callback. If not null, this will be called for each debug message.
    IDebugCallback* debugCallback = nullptr;

    /// Enable reporting of shader compilation timings.
    bool enableCompilationReports = false;

    /// Controls the default pipeline compilation policy and resolution of deferred pipelines encountered while
    /// finishing a command encoder.
    PipelineCompilationMode pipelineCompilationMode = PipelineCompilationMode::Serial;

    /// Enable launching CUDA kernels from inside graphics command buffers
    /// (Vulkan only, via VK_NVX_binary_import). On by default. Set to
    /// false if the application doesn't need vkCmdCuLaunchKernelNVX;
    /// enabling this extension has been observed to interfere with
    /// concurrent cuDNN usage on some driver/GPU pairs.
    bool enableCUDALaunchFromGfx = true;

    /// Enable Vulkan ray tracing extensions (acceleration_structure,
    /// ray_tracing_pipeline, ray_query, ray_tracing_position_fetch, plus
    /// NV variants). On by default. Set to false if the application
    /// doesn't use ray tracing; enabling these extensions has been
    /// observed to interfere with concurrent cuDNN usage on some
    /// driver/GPU pairs.
    bool enableRayTracing = true;

    /// Size of a page in staging heap.
    /// Allocations larger than a page get a dedicated page (rounded up to a multiple of the page size).
    Size stagingHeapPageSize = 16 * 1024 * 1024;

    /// Maximum amount of empty staging memory (in bytes) each staging heap keeps around for reuse.
    /// Empty pages beyond this budget are released, least recently used first.
    /// Retaining pages avoids re-creating staging buffers for repeated large uploads/readbacks.
    Size stagingHeapRetainSize = 256 * 1024 * 1024;

    // Configuration for bindless resources.
    BindlessDesc bindless = {};
};

class IDevice : public ISlangUnknown
{
    SLANG_COM_INTERFACE(0x311ee28b, 0xdb5a, 0x4a3c, {0x89, 0xda, 0xf0, 0x03, 0x0f, 0xd5, 0x70, 0x4b});

public:
    /// Get information about the device.
    virtual SLANG_NO_THROW const DeviceInfo& SLANG_MCALL getInfo() const = 0;

    inline DeviceType getDeviceType() const { return getInfo().deviceType; }

    virtual SLANG_NO_THROW Result SLANG_MCALL getNativeDeviceHandles(DeviceNativeHandles* outHandles) = 0;

    /// Returns a list of features supported by the device.
    virtual SLANG_NO_THROW Result SLANG_MCALL getFeatures(uint32_t* outFeatureCount, Feature* outFeatures) = 0;
    virtual SLANG_NO_THROW bool SLANG_MCALL hasFeature(Feature feature) = 0;
    virtual SLANG_NO_THROW bool SLANG_MCALL hasFeature(const char* feature) = 0;

    /// Returns a list of capabilities supported by the device.
    virtual SLANG_NO_THROW Result SLANG_MCALL getCapabilities(
        uint32_t* outCapabilityCount,
        Capability* outCapabilities
    ) = 0;
    virtual SLANG_NO_THROW bool SLANG_MCALL hasCapability(Capability capability) = 0;
    virtual SLANG_NO_THROW bool SLANG_MCALL hasCapability(const char* capability) = 0;

    virtual SLANG_NO_THROW Result SLANG_MCALL getFormatSupport(Format format, FormatSupport* outFormatSupport) = 0;

    virtual SLANG_NO_THROW Result SLANG_MCALL getSlangSession(slang::ISession** outSlangSession) = 0;

    /// Creates a fresh Slang session compatible with the device's shader target and capabilities.
    virtual SLANG_NO_THROW Result SLANG_MCALL createSlangSession(slang::ISession** outSlangSession) = 0;

    inline ComPtr<slang::ISession> getSlangSession()
    {
        ComPtr<slang::ISession> result;
        SLANG_RETURN_NULL_ON_FAIL(getSlangSession(result.writeRef()));
        return result;
    }

    inline ComPtr<slang::ISession> createSlangSession()
    {
        ComPtr<slang::ISession> result;
        SLANG_RETURN_NULL_ON_FAIL(createSlangSession(result.writeRef()));
        return result;
    }

    /// Create a heap compatible with `desc.requirements`.
    /// Returns `SLANG_E_NOT_AVAILABLE` when the requested resource set is unsupported.
    virtual SLANG_NO_THROW Result SLANG_MCALL createResourceHeap(
        const ResourceHeapDesc& desc,
        IResourceHeap** outHeap
    ) = 0;

    inline ComPtr<IResourceHeap> createResourceHeap(const ResourceHeapDesc& desc)
    {
        ComPtr<IResourceHeap> heap;
        SLANG_RETURN_NULL_ON_FAIL(createResourceHeap(desc, heap.writeRef()));
        return heap;
    }

    /// Query the exact allocation requirements used when placing a buffer with `desc`.
    /// Returns `SLANG_E_NOT_AVAILABLE` when that buffer cannot be placed.
    virtual SLANG_NO_THROW Result SLANG_MCALL getBufferMemoryRequirements(
        const BufferDesc& desc,
        ResourceMemoryRequirements* outRequirements
    ) = 0;

    /// Query the exact allocation requirements used when placing a texture with `desc`.
    /// Returns `SLANG_E_NOT_AVAILABLE` when that texture cannot be placed.
    virtual SLANG_NO_THROW Result SLANG_MCALL getTextureMemoryRequirements(
        const TextureDesc& desc,
        ResourceMemoryRequirements* outRequirements
    ) = 0;

    /// Test whether `heap` can hold a resource with `requirements`, for use by persistent heap pools.
    /// Requirements from another device are incompatible; a heap from another device is invalid.
    virtual SLANG_NO_THROW Result SLANG_MCALL isResourceHeapCompatible(
        IResourceHeap* heap,
        const ResourceMemoryRequirements& requirements,
        bool* outCompatible
    ) = 0;

    /// Create a texture resource.
    ///
    /// If `initData` is non-null, then it must point to an array of
    /// `SubresourceData` with one element for each
    /// subresource of the texture being created.
    ///
    /// The number of subresources in a texture is:
    ///
    ///     effectiveElementCount * mipCount
    ///
    /// where the effective element count is computed as:
    ///
    ///     effectiveElementCount = (isArray ? arrayElementCount : 1) * (isCube ? 6 : 1);
    ///
    virtual SLANG_NO_THROW Result SLANG_MCALL createTexture(
        const TextureDesc& desc,
        const SubresourceData* initData,
        ITexture** outTexture
    ) = 0;

    /// Create a texture resource. initData holds the initialize data to set the contents of the texture when
    /// constructed.
    inline SLANG_NO_THROW ComPtr<ITexture> createTexture(
        const TextureDesc& desc,
        const SubresourceData* initData = nullptr
    )
    {
        ComPtr<ITexture> texture;
        SLANG_RETURN_NULL_ON_FAIL(createTexture(desc, initData, texture.writeRef()));
        return texture;
    }

    virtual SLANG_NO_THROW Result SLANG_MCALL createTextureFromNativeHandle(
        NativeHandle handle,
        const TextureDesc& desc,
        ITexture** outTexture
    ) = 0;

    /// Create a texture from a shared handle exported by another device (see ITexture::getSharedHandle).
    /// The handle must refer to memory that was allocated for this texture alone (on Vulkan, a
    /// dedicated allocation using VkMemoryDedicatedAllocateInfo; on D3D12, a committed resource).
    /// Textures exported by slang-rhi always meet this requirement.
    virtual SLANG_NO_THROW Result SLANG_MCALL createTextureFromSharedHandle(
        NativeHandle handle,
        const TextureDesc& desc,
        const Size size,
        ITexture** outTexture
    ) = 0;

    /// Create a buffer resource
    virtual SLANG_NO_THROW Result SLANG_MCALL createBuffer(
        const BufferDesc& desc,
        const void* initData,
        IBuffer** outBuffer
    ) = 0;

    inline SLANG_NO_THROW ComPtr<IBuffer> createBuffer(const BufferDesc& desc, const void* initData = nullptr)
    {
        ComPtr<IBuffer> buffer;
        SLANG_RETURN_NULL_ON_FAIL(createBuffer(desc, initData, buffer.writeRef()));
        return buffer;
    }

    virtual SLANG_NO_THROW Result SLANG_MCALL createBufferFromNativeHandle(
        NativeHandle handle,
        const BufferDesc& desc,
        IBuffer** outBuffer
    ) = 0;

    /// Create a buffer from a shared handle exported by another device (see IBuffer::getSharedHandle).
    /// The same dedicated memory requirement as for createTextureFromSharedHandle() applies.
    virtual SLANG_NO_THROW Result SLANG_MCALL createBufferFromSharedHandle(
        NativeHandle handle,
        const BufferDesc& desc,
        IBuffer** outBuffer
    ) = 0;

    virtual SLANG_NO_THROW Result SLANG_MCALL mapBuffer(IBuffer* buffer, CpuAccessMode mode, void** outData) = 0;
    virtual SLANG_NO_THROW Result SLANG_MCALL unmapBuffer(IBuffer* buffer) = 0;

    virtual SLANG_NO_THROW Result SLANG_MCALL createSampler(const SamplerDesc& desc, ISampler** outSampler) = 0;

    inline ComPtr<ISampler> createSampler(const SamplerDesc& desc)
    {
        ComPtr<ISampler> sampler;
        SLANG_RETURN_NULL_ON_FAIL(createSampler(desc, sampler.writeRef()));
        return sampler;
    }

    virtual SLANG_NO_THROW Result SLANG_MCALL createTextureView(
        ITexture* texture,
        const TextureViewDesc& desc,
        ITextureView** outView
    ) = 0;

    inline ComPtr<ITextureView> createTextureView(ITexture* texture, const TextureViewDesc& desc)
    {
        ComPtr<ITextureView> view;
        SLANG_RETURN_NULL_ON_FAIL(createTextureView(texture, desc, view.writeRef()));
        return view;
    }

    virtual SLANG_NO_THROW Result SLANG_MCALL createSurface(WindowHandle windowHandle, ISurface** outSurface) = 0;

    inline ComPtr<ISurface> createSurface(WindowHandle windowHandle)
    {
        ComPtr<ISurface> surface;
        SLANG_RETURN_NULL_ON_FAIL(createSurface(windowHandle, surface.writeRef()));
        return surface;
    }

    virtual SLANG_NO_THROW Result SLANG_MCALL createInputLayout(
        const InputLayoutDesc& desc,
        IInputLayout** outLayout
    ) = 0;

    inline ComPtr<IInputLayout> createInputLayout(const InputLayoutDesc& desc)
    {
        ComPtr<IInputLayout> layout;
        SLANG_RETURN_NULL_ON_FAIL(createInputLayout(desc, layout.writeRef()));
        return layout;
    }

    inline Result createInputLayout(
        uint32_t vertexSize,
        const InputElementDesc* inputElements,
        uint32_t inputElementCount,
        IInputLayout** outLayout
    )
    {
        VertexStreamDesc streamDesc = {vertexSize, InputSlotClass::PerVertex, 0};

        InputLayoutDesc inputLayoutDesc = {};
        inputLayoutDesc.inputElementCount = inputElementCount;
        inputLayoutDesc.inputElements = inputElements;
        inputLayoutDesc.vertexStreamCount = 1;
        inputLayoutDesc.vertexStreams = &streamDesc;
        return createInputLayout(inputLayoutDesc, outLayout);
    }

    inline ComPtr<IInputLayout> createInputLayout(
        uint32_t vertexSize,
        const InputElementDesc* inputElements,
        uint32_t inputElementCount
    )
    {
        ComPtr<IInputLayout> layout;
        SLANG_RETURN_NULL_ON_FAIL(createInputLayout(vertexSize, inputElements, inputElementCount, layout.writeRef()));
        return layout;
    }

    virtual SLANG_NO_THROW Result SLANG_MCALL getQueue(QueueType type, ICommandQueue** outQueue) = 0;
    inline ComPtr<ICommandQueue> getQueue(QueueType type)
    {
        ComPtr<ICommandQueue> queue;
        SLANG_RETURN_NULL_ON_FAIL(getQueue(type, queue.writeRef()));
        return queue;
    }

    /// Creates a shader object from a type owned by `slangSession`.
    ///
    /// Pass the session that owns `type`. Passing null is deprecated and selects
    /// the device session for compatibility.
    virtual SLANG_NO_THROW Result SLANG_MCALL createShaderObject(
        slang::ISession* slangSession,
        slang::TypeReflection* type,
        ShaderObjectContainerType container,
        IShaderObject** outObject
    ) = 0;

    /// Deprecated: assumes `type` belongs to the device's internal Slang session.
    /// Passing a program-derived type can invoke Slang with objects from different
    /// sessions and cause undefined behavior. Use `createShaderObjectFromType()` or
    /// pass the exact originating session to `createShaderObject()`.
    SLANG_RHI_DEPRECATED("Use createShaderObjectFromType(owner, ...) or pass the originating ISession explicitly.")
    inline Result createShaderObject(
        slang::TypeReflection* type,
        ShaderObjectContainerType container,
        IShaderObject** outObject
    )
    {
        return createShaderObject(nullptr, type, container, outObject);
    }

    /// Deprecated: assumes `type` belongs to the device's internal Slang session.
    SLANG_RHI_DEPRECATED("Use createShaderObjectFromType(owner, ...) or pass the originating ISession explicitly.")
    inline ComPtr<IShaderObject> createShaderObject(
        slang::TypeReflection* type,
        ShaderObjectContainerType container = ShaderObjectContainerType::None
    )
    {
        ComPtr<IShaderObject> object;
        SLANG_RETURN_NULL_ON_FAIL(createShaderObject(nullptr, type, container, object.writeRef()));
        return object;
    }

    /// Creates a shader object from a program-derived type.
    ///
    /// `slangOwner` must be the component from which `type` was obtained. The
    /// resulting shader object retains the component and uses its session for layout,
    /// specialization, and conformance operations.
    virtual SLANG_NO_THROW Result SLANG_MCALL createShaderObjectFromType(
        slang::IComponentType* slangOwner,
        slang::TypeReflection* type,
        ShaderObjectContainerType container,
        IShaderObject** outObject
    ) = 0;

    /// Creates a shader object from a type reflected from `program->getSlangComponentType()`.
    /// Both the program and its component must be non-null. For a type reflected from
    /// a separately compiled entry point, pass the owning Slang component directly.
    inline Result createShaderObjectFromType(
        IShaderProgram* program,
        slang::TypeReflection* type,
        ShaderObjectContainerType container,
        IShaderObject** outObject
    )
    {
        return createShaderObjectFromType(
            program ? program->getSlangComponentType() : nullptr,
            type,
            container,
            outObject
        );
    }

    /// Deprecated: creates a shader object without retaining the owner of `typeLayout`.
    ///
    /// This overload is only valid for layouts associated with the device's Slang
    /// session, and the caller must keep the layout's owner alive for the lifetime of
    /// the shader object. Passing a program-derived layout can cause use-after-free or
    /// cross-session compiler access. Use the owner-aware overload instead.
    SLANG_RHI_DEPRECATED("Use createShaderObjectFromTypeLayout(owner, ...).")
    virtual SLANG_NO_THROW Result SLANG_MCALL createShaderObjectFromTypeLayout(
        slang::TypeLayoutReflection* typeLayout,
        IShaderObject** outObject
    ) = 0;

    /// Creates a shader object from a program-derived type layout.
    ///
    /// `slangOwner` must be the component from which `typeLayout` was obtained. The
    /// resulting shader object retains the component so the layout remains valid and
    /// uses the component's session for any derived Slang operations.
    virtual SLANG_NO_THROW Result SLANG_MCALL createShaderObjectFromTypeLayout(
        slang::IComponentType* slangOwner,
        slang::TypeLayoutReflection* typeLayout,
        IShaderObject** outObject
    ) = 0;

    virtual SLANG_NO_THROW Result SLANG_MCALL createRootShaderObject(
        IShaderProgram* program,
        IShaderObject** outObject
    ) = 0;

    inline ComPtr<IShaderObject> createRootShaderObject(IShaderProgram* program)
    {
        ComPtr<IShaderObject> object;
        SLANG_RETURN_NULL_ON_FAIL(createRootShaderObject(program, object.writeRef()));
        return object;
    }

    inline ComPtr<IShaderObject> createRootShaderObject(IPipeline* pipeline)
    {
        ComPtr<IShaderObject> object;
        SLANG_RETURN_NULL_ON_FAIL(createRootShaderObject(pipeline->getProgram(), object.writeRef()));
        return object;
    }

    virtual SLANG_NO_THROW Result SLANG_MCALL createShaderTable(
        const ShaderTableDesc& desc,
        IShaderTable** outTable
    ) = 0;

    virtual SLANG_NO_THROW Result SLANG_MCALL createShaderProgram(
        const ShaderProgramDesc& desc,
        IShaderProgram** outProgram,
        ISlangBlob** outDiagnosticBlob = nullptr
    ) = 0;

    inline ComPtr<IShaderProgram> createShaderProgram(
        const ShaderProgramDesc& desc,
        ISlangBlob** outDiagnosticBlob = nullptr
    )
    {
        ComPtr<IShaderProgram> program;
        SLANG_RETURN_NULL_ON_FAIL(createShaderProgram(desc, program.writeRef(), outDiagnosticBlob));
        return program;
    }

    inline ComPtr<IShaderProgram> createShaderProgram(
        slang::IComponentType* linkedProgram,
        ISlangBlob** outDiagnosticBlob = nullptr
    )
    {
        ShaderProgramDesc desc = {};
        desc.slangGlobalScope = linkedProgram;
        return createShaderProgram(desc, outDiagnosticBlob);
    }

    virtual SLANG_NO_THROW Result SLANG_MCALL createRenderPipeline(
        const RenderPipelineDesc& desc,
        IRenderPipeline** outPipeline
    ) = 0;

    inline ComPtr<IRenderPipeline> createRenderPipeline(const RenderPipelineDesc& desc)
    {
        ComPtr<IRenderPipeline> pipeline;
        SLANG_RETURN_NULL_ON_FAIL(createRenderPipeline(desc, pipeline.writeRef()));
        return pipeline;
    }

    virtual SLANG_NO_THROW Result SLANG_MCALL createComputePipeline(
        const ComputePipelineDesc& desc,
        IComputePipeline** outPipeline
    ) = 0;

    inline ComPtr<IComputePipeline> createComputePipeline(const ComputePipelineDesc& desc)
    {
        ComPtr<IComputePipeline> pipeline;
        SLANG_RETURN_NULL_ON_FAIL(createComputePipeline(desc, pipeline.writeRef()));
        return pipeline;
    }

    virtual SLANG_NO_THROW Result SLANG_MCALL createRayTracingPipeline(
        const RayTracingPipelineDesc& desc,
        IRayTracingPipeline** outPipeline
    ) = 0;

    inline ComPtr<IRayTracingPipeline> createRayTracingPipeline(const RayTracingPipelineDesc& desc)
    {
        ComPtr<IRayTracingPipeline> pipeline;
        SLANG_RETURN_NULL_ON_FAIL(createRayTracingPipeline(desc, pipeline.writeRef()));
        return pipeline;
    }

    virtual SLANG_NO_THROW Result SLANG_MCALL getCompilationReportList(ISlangBlob** outReportListBlob) = 0;

    /// Read back texture resource and stores the result in `outData`.
    /// `layout` is the layout to store the data in. It is the caller's responsibility to
    /// ensure that the layout is compatible with the texture format and mip level.
    /// This can be achieved by using `getTextureLayout()` to get the layout for the texture.
    /// The `outData` pointer must be large enough to hold the data (i.e. `layout.sizeInBytes`).
    virtual SLANG_NO_THROW Result SLANG_MCALL readTexture(
        ITexture* texture,
        uint32_t layer,
        uint32_t mip,
        const SubresourceLayout& layout,
        void* outData
    ) = 0;

    /// Read back texture resource and stores the result in `outBlob`.
    virtual SLANG_NO_THROW Result SLANG_MCALL readTexture(
        ITexture* texture,
        uint32_t layer,
        uint32_t mip,
        ISlangBlob** outBlob,
        SubresourceLayout* outLayout
    ) = 0;

    virtual SLANG_NO_THROW Result SLANG_MCALL readBuffer(IBuffer* buffer, Offset offset, Size size, void* outData) = 0;

    virtual SLANG_NO_THROW Result SLANG_MCALL readBuffer(
        IBuffer* buffer,
        Offset offset,
        Size size,
        ISlangBlob** outBlob
    ) = 0;

    virtual SLANG_NO_THROW Result SLANG_MCALL createQueryPool(const QueryPoolDesc& desc, IQueryPool** outPool) = 0;

    virtual SLANG_NO_THROW Result SLANG_MCALL getAccelerationStructureSizes(
        const AccelerationStructureBuildDesc& desc,
        AccelerationStructureSizes* outSizes
    ) = 0;

    virtual SLANG_NO_THROW Result SLANG_MCALL getMicromapSizes(
        const MicromapBuildDesc& desc,
        MicromapSizes* outSizes
    ) = 0;

    virtual SLANG_NO_THROW Result SLANG_MCALL getClusterOperationSizes(
        const ClusterOperationParams& params,
        ClusterOperationSizes* outSizes
    ) = 0;

    virtual SLANG_NO_THROW Result SLANG_MCALL createAccelerationStructure(
        const AccelerationStructureDesc& desc,
        IAccelerationStructure** outAccelerationStructure
    ) = 0;

    virtual SLANG_NO_THROW Result SLANG_MCALL createMicromap(const MicromapDesc& desc, IMicromap** outMicromap) = 0;

    virtual SLANG_NO_THROW Result SLANG_MCALL createFence(const FenceDesc& desc, IFence** outFence) = 0;

    inline ComPtr<IFence> createFence(const FenceDesc& desc)
    {
        ComPtr<IFence> fence;
        SLANG_RETURN_NULL_ON_FAIL(createFence(desc, fence.writeRef()));
        return fence;
    }

    /// Wait on the host for the fences to signals.
    /// `timeout` is in nanoseconds, can be set to `kTimeoutInfinite`.
    virtual SLANG_NO_THROW Result SLANG_MCALL waitForFences(
        uint32_t fenceCount,
        IFence** fences,
        const uint64_t* fenceValues,
        bool waitForAll,
        uint64_t timeout
    ) = 0;

    /// Create a graphics heap
    virtual SLANG_NO_THROW Result SLANG_MCALL createHeap(const HeapDesc& desc, IHeap** outHeap) = 0;

    virtual SLANG_NO_THROW Result SLANG_MCALL getTextureAllocationInfo(
        const TextureDesc& desc,
        Size* outSize,
        Size* outAlignment
    ) = 0;

    /// Get row alignment for a given texture format.
    virtual SLANG_NO_THROW Result SLANG_MCALL getTextureRowAlignment(Format format, Size* outAlignment) = 0;

    // Gets default row alignment if target has one. Returns error otherwise.
    inline SLANG_NO_THROW Result SLANG_MCALL getTextureRowAlignment(size_t* outAlignment)
    {
        return getTextureRowAlignment(Format::Undefined, outAlignment);
    };

    /// Returns true if the cooperative matrix configuration is supported by the device.
    /// Implementations should return SLANG_OK and set *outSupported = false if unsupported.
    virtual SLANG_NO_THROW Result SLANG_MCALL isCooperativeMatrixSupported(
        const CooperativeMatrixDesc& desc,
        bool* outSupported
    ) = 0;

    virtual SLANG_NO_THROW Result SLANG_MCALL getCooperativeVectorProperties(
        CooperativeVectorProperties* properties,
        uint32_t* propertiesCount
    ) = 0;

    /// Compute the size in bytes of a cooperative vector matrix with the given properties.
    /// rowColumnStride of zero assumes tight packing.
    /// rowColumnStride is ignored for optimal layouts.
    /// The returned size is aligned to 64 bytes.
    virtual SLANG_NO_THROW Result SLANG_MCALL getCooperativeVectorMatrixSize(
        uint32_t rowCount,
        uint32_t colCount,
        CooperativeVectorComponentType componentType,
        CooperativeVectorMatrixLayout layout,
        size_t rowColumnStride,
        size_t* outSize
    ) = 0;

    virtual SLANG_NO_THROW Result SLANG_MCALL convertCooperativeVectorMatrix(
        void* dstBuffer,
        size_t dstBufferSize,
        const CooperativeVectorMatrixDesc* dstDescs,
        const void* srcBuffer,
        size_t srcBufferSize,
        const CooperativeVectorMatrixDesc* srcDescs,
        uint32_t matrixCount
    ) = 0;

    /// Report status of internal heaps used by the device.
    /// If heapReports is null, returns the number of heaps in heapCount.
    /// If heapReports is provided, fills up to *heapCount heap reports and returns actual count.
    /// @param heapReports [out] Buffer to write heap reports to (can be null for count query)
    /// @param heapCount [in/out] On input: size of heapReports buffer (ignored if heapReports is null). On output:
    /// number of heaps available or written
    virtual SLANG_NO_THROW Result SLANG_MCALL reportHeaps(HeapReport* heapReports, uint32_t* heapCount) = 0;

    /// Waits for submitted graphics-queue work, collects deferred resource deletions, and
    /// releases unused internal heap pages. Live resources and unsubmitted commands are not
    /// discarded. Intended for memory pressure, not per-frame use; callers must externally
    /// synchronize access to the device while trimming. This is not a device-memory budget query.
    virtual SLANG_NO_THROW Result SLANG_MCALL trimMemory() = 0;

    /// Set the device's CUDA context as current on this thread.
    /// For non-CUDA devices, this is a no-op.
    virtual SLANG_NO_THROW Result SLANG_MCALL setCudaContextCurrent() = 0;

    /// Push the device's CUDA context onto the current thread's context stack.
    /// Must be paired with popCudaContext(). For non-CUDA devices, this is a no-op.
    virtual SLANG_NO_THROW Result SLANG_MCALL pushCudaContext() = 0;

    /// Pop the CUDA context from the current thread's context stack.
    /// For non-CUDA devices, this is a no-op.
    virtual SLANG_NO_THROW Result SLANG_MCALL popCudaContext() = 0;
};

/// RAII helper that pushes a device's CUDA context on construction and pops it on destruction.
/// For non-CUDA devices, this is a no-op.
class DeviceScope
{
public:
    DeviceScope(IDevice* device)
        : m_device(device)
    {
        m_device->pushCudaContext();
    }
    ~DeviceScope() { m_device->popCudaContext(); }

    DeviceScope(const DeviceScope&) = delete;
    DeviceScope& operator=(const DeviceScope&) = delete;

private:
    IDevice* m_device;
};

/// Helper macro for creating a DeviceScope with a unique name. Usage: SLANG_RHI_DEVICE_SCOPE(device);
#define SLANG_RHI_DEVICE_SCOPE(device) ::rhi::DeviceScope SLANG_CONCAT(_deviceScope, __LINE__)(device)

/// \brief Interface for asynchronous task execution.
///
/// Tasks are submitted with `submitTask()`, which returns an opaque `TaskHandle`.
/// Each task executes a user-provided function with an associated payload.
///
/// **Ownership model:**
/// `submitTask()` returns a `TaskHandle` that the caller owns. The caller must eventually
/// release it by calling either `releaseTask()` or `waitAndReleaseTask()`. Releasing a
/// handle does not cancel or otherwise affect task execution.
///
/// **Payload lifetime:**
/// If a `payloadDeleter` is provided, it is called after the task function returns and
/// before the task is considered complete. The payload must remain valid until then.
///
/// **Thread safety:**
/// - Methods may be called concurrently unless documented otherwise.
/// - Task and task-group handles are specific to the pool that created them.
/// - A handle must remain valid while any thread is using it. The caller must synchronize
///   operations that consume the same handle.
/// - The task pool must remain alive until all task and task-group handles it created are released.
/// - Task functions may run on a pool worker, a thread waiting on the pool, or the submitting
///   thread. Task functions and payload deleters must be thread-safe and must not throw exceptions.
///
class ITaskPool : public ISlangUnknown
{
    SLANG_COM_INTERFACE(0xab272cee, 0xa546, 0x4ae6, {0xbd, 0x0d, 0xcd, 0xab, 0xa9, 0x3f, 0x6d, 0xa6});

public:
    typedef void* TaskHandle;
    typedef void* TaskGroupHandle;

    /// \brief Submit a new task for execution.
    ///
    /// Submits a task that will call `func(payload)`. The returned `TaskHandle` must eventually
    /// be released with either `releaseTask()` or `waitAndReleaseTask()`.
    ///
    /// \param func Function to execute. Must not be null.
    /// \param payload Opaque data passed to `func`. May be null.
    /// \param payloadDeleter Optional deleter called with `payload` after `func` returns. May be null if no cleanup is needed.
    /// \param group Optional task group handle. If non-null, the task is associated with the group.
    /// \return A handle to the submitted task.
    virtual SLANG_NO_THROW TaskHandle SLANG_MCALL submitTask(
        void (*func)(void*),
        void* payload,
        void (*payloadDeleter)(void*),
        TaskGroupHandle group = nullptr
    ) = 0;

    /// \brief Release the caller's reference to a task.
    ///
    /// Releases the caller's ownership of the task handle without waiting. The task may still
    /// be pending or executing and will continue to completion.
    ///
    /// \param task Task handle to release. Must not be null. Must not be used after this call.
    virtual SLANG_NO_THROW void SLANG_MCALL releaseTask(TaskHandle task) = 0;

    /// \brief Wait for a task to finish and release its handle.
    ///
    /// When called outside a task callback, the calling thread may execute pending tasks
    /// (work-stealing). Calling this method from a task callback is only safe when the waited-on
    /// task can make progress without the calling thread executing additional work.
    ///
    /// This call consumes `task`; the handle must not be used afterward.
    ///
    /// \param task Task handle to wait on and release. Must not be null.
    virtual SLANG_NO_THROW void SLANG_MCALL waitAndReleaseTask(TaskHandle task) = 0;

    /// \brief Create a new task group for tracking a set of tasks.
    ///
    /// A task group tracks a dynamically growing set of tasks. Tasks are associated with a
    /// group by passing the group handle to `submitTask()`.
    /// The group may only be used with the task pool that created it.
    ///
    /// \return An opaque handle to the task group.
    virtual SLANG_NO_THROW TaskGroupHandle SLANG_MCALL createTaskGroup() = 0;

    /// \brief Wait for all tasks in a group to complete and release the group.
    ///
    /// While waiting, the calling thread may execute pending tasks (work-stealing).
    /// When called outside a task callback, the calling thread may execute any ready task in
    /// the pool. When called from a task callback, it executes only ready tasks from `group`.
    /// Subject to the restrictions below, this makes it safe to call from a task callback.
    /// A task must not wait on a group that contains the task itself. When called
    /// from a task callback, tasks in the group must not depend on work outside
    /// the group that cannot otherwise make progress.
    /// Must not be called while other threads are still submitting tasks to the group
    /// outside of task callbacks.
    /// This call consumes `group`; the handle must not be used afterward. Only one thread may
    /// wait on a group.
    ///
    /// \param group Task group handle to wait on and release. Must not be null.
    virtual SLANG_NO_THROW void SLANG_MCALL waitAndReleaseTaskGroup(TaskGroupHandle group) = 0;

    /// \brief Get the number of worker threads.
    ///
    /// \return The number of threads, other than the caller, that can run submitted tasks
    /// concurrently; 0 if tasks run inline on the submitting thread.
    virtual SLANG_NO_THROW uint32_t SLANG_MCALL getWorkerCount() = 0;
};

class IPersistentCache : public ISlangUnknown
{
    SLANG_COM_INTERFACE(0x68981742, 0x7fd6, 0x4700, {0x8a, 0x71, 0xe8, 0xea, 0x42, 0x91, 0x3b, 0x28});

public:
    /// Writes an entry to the cache.
    /// Implementations must support concurrent calls to writeCache() and queryCache(), including when the cache is
    /// shared by multiple devices or used for both shaders and pipelines.
    virtual SLANG_NO_THROW Result SLANG_MCALL writeCache(ISlangBlob* key, ISlangBlob* data) = 0;

    /// Queries an entry from the cache.
    /// Implementations must support concurrent calls to writeCache() and queryCache(), including when the cache is
    /// shared by multiple devices or used for both shaders and pipelines.
    /// A returned blob must remain valid independently of subsequent cache calls.
    virtual SLANG_NO_THROW Result SLANG_MCALL queryCache(ISlangBlob* key, ISlangBlob** outData) = 0;
};

/// Options for downstream API debug layers.
struct DebugLayerOptions
{
    /// Require debug layers to be enabled.
    /// If true, device creation fails if requested debug layers cannot be enabled.
    /// If false, device creation warns if requested debug layers cannot be enabled, but succeeds anyway.
    bool required = false;

    /// Enable core debug layers (D3D11 | D3D12 | Vulkan).
    bool coreValidation = false;

    /// Enable GPU assisted/based debug layer (D3D12 | Vulkan).
    bool GPUAssistedValidation = false;

    bool operator==(const DebugLayerOptions& other) const
    {
        return coreValidation == other.coreValidation && GPUAssistedValidation == other.GPUAssistedValidation &&
               required == other.required;
    }

    bool operator!=(const DebugLayerOptions& other) const { return !(*this == other); }

    bool isDebugLayersEnabled() const { return coreValidation == true || GPUAssistedValidation == true; }
};

class IRHI
{
public:
    /// Check is downstream debug layer is enabled
    inline bool isDebugLayersEnabled() { return getDebugLayerOptions().isDebugLayersEnabled(); }

    /// Convenience to request core validation (D3D11 | D3D12 | Vulkan | Metal).
    /// Equivalent to getDebugLayerOptions(), setting `coreValidation = true`, and calling setDebugLayerOptions(),
    /// so other options are preserved. Does nothing if core validation is already enabled, which makes it safe to
    /// call before every device creation. If it is not yet enabled and devices are alive, the request is ignored
    /// (use setDebugLayerOptions() to detect this).
    virtual SLANG_NO_THROW void SLANG_MCALL enableDebugLayers() = 0;

    /// Change downstream debug layer options.
    /// Fails if any devices are currently alive.
    virtual SLANG_NO_THROW Result SLANG_MCALL setDebugLayerOptions(DebugLayerOptions options) = 0;

    /// Get current downstream debug layer options.
    virtual SLANG_NO_THROW DebugLayerOptions SLANG_MCALL getDebugLayerOptions() = 0;

    virtual SLANG_NO_THROW const FormatInfo& SLANG_MCALL getFormatInfo(Format format) = 0;

    virtual SLANG_NO_THROW const char* SLANG_MCALL getDeviceTypeName(DeviceType type) = 0;

    virtual SLANG_NO_THROW bool SLANG_MCALL isDeviceTypeSupported(DeviceType type) = 0;

    virtual SLANG_NO_THROW const char* SLANG_MCALL getFeatureName(Feature feature) = 0;
    virtual SLANG_NO_THROW const char* SLANG_MCALL getCapabilityName(Capability capability) = 0;

    virtual SLANG_NO_THROW IAdapter* SLANG_MCALL getAdapter(DeviceType type, uint32_t index) = 0;

    /// Creates a device.
    virtual SLANG_NO_THROW Result SLANG_MCALL createDevice(const DeviceDesc& desc, IDevice** outDevice) = 0;

    ComPtr<IDevice> createDevice(const DeviceDesc& desc)
    {
        ComPtr<IDevice> device;
        SLANG_RETURN_NULL_ON_FAIL(createDevice(desc, device.writeRef()));
        return device;
    }

    /// Create a blob. If `data` is non-null, then it must point to a buffer of size `size`.
    virtual SLANG_NO_THROW Result SLANG_MCALL createBlob(const void* data, size_t size, ISlangBlob** outBlob) = 0;

    ComPtr<ISlangBlob> createBlob(const void* data, size_t size)
    {
        ComPtr<ISlangBlob> blob;
        SLANG_RETURN_NULL_ON_FAIL(createBlob(data, size, blob.writeRef()));
        return blob;
    }

    /// Reports current set of live objects.
    /// Lists all live RHI objects as well as D3D's live objects (using ReportLiveObjects).
    virtual SLANG_NO_THROW Result SLANG_MCALL reportLiveObjects() = 0;

    /// Set the global task pool for the RHI.
    /// Fails if any devices are currently alive.
    virtual SLANG_NO_THROW Result SLANG_MCALL setTaskPool(ITaskPool* taskPool) = 0;

    /// Initialize the global task pool with the specified number of worker threads.
    /// A value of -1 (default) creates a `ThreadedTaskPool` with `std::thread::hardware_concurrency()` worker threads.
    /// A value of 0 creates a `BlockingTaskPool` (tasks execute synchronously in the calling thread).
    /// A positive value creates a `ThreadedTaskPool` with that many worker threads.
    /// If not called before first use, a `ThreadedTaskPool` with `std::thread::hardware_concurrency()` threads is
    /// created by default. Fails if any devices are currently alive.
    virtual SLANG_NO_THROW Result SLANG_MCALL initTaskPool(int workerCount = -1) = 0;
};

// Extended descs.
struct D3D12ExperimentalFeaturesDesc
{
    static constexpr StructType kStructType = StructType::D3D12ExperimentalFeaturesDesc;
    StructType structType = kStructType;
    const void* next = nullptr;

    uint32_t featureCount = 0;
    const void* featureIIDs = nullptr;
    const void* configurationStructs = nullptr;
    const uint32_t* configurationStructSizes = nullptr;
};

struct D3D12DeviceExtendedDesc
{
    static constexpr StructType kStructType = StructType::D3D12DeviceExtendedDesc;
    StructType structType = kStructType;
    const void* next = nullptr;

    const char* rootParameterShaderAttributeName = nullptr;
    bool debugBreakOnD3D12Error = false;
    /// Limits the maximum shader model using D3D_SHADER_MODEL encoding (for example, 0x6a for SM 6.10).
    /// A value of 0 uses automatic detection.
    uint32_t highestShaderModel = 0;
};

struct VulkanDeviceExtendedDesc
{
    static constexpr StructType kStructType = StructType::VulkanDeviceExtendedDesc;
    StructType structType = kStructType;
    const void* next = nullptr;

    bool enableDebugPrintf = false;

    uint32_t instanceExtensionCount = 0;
    const char* const* instanceExtensions = nullptr;
    uint32_t deviceExtensionCount = 0;
    const char* const* deviceExtensions = nullptr;

    /// The `VkDeviceCreateInfo` the imported `VkDevice` was created with (required when importing a `VkDevice`).
    /// Only the extensions and features it enables are used and reported. It must enable `timelineSemaphore`,
    /// `dynamicRendering` and `synchronization2`, and create a queue (with zero flags) on a family that supports
    /// graphics and compute.
    /// Only needs to stay valid during `IRHI::createDevice`.
    const void* existingDeviceCreateInfo = nullptr;
};

} // namespace rhi

/// Get the global interface to the RHI.
extern "C" SLANG_RHI_API rhi::IRHI* SLANG_STDCALL rhiGetInstance();

/// Destroy the global RHI instance and release all owned resources.
/// Fails if any devices are currently alive.
/// After calling this, rhiGetInstance() will create a new instance on next call.
extern "C" SLANG_RHI_API SlangResult SLANG_STDCALL rhiDestroyInstance();

// Global public functions

namespace rhi {

/// Get the global interface to the RHI.
inline IRHI* getRHI()
{
    return ::rhiGetInstance();
}

/// Destroy the global RHI instance and release all owned resources.
/// Fails if any devices are currently alive.
/// After calling this, getRHI() will create a new instance on next call.
inline Result destroyRHI()
{
    return rhiDestroyInstance();
}

inline const FormatInfo& getFormatInfo(Format format)
{
    return getRHI()->getFormatInfo(format);
}

} // namespace rhi
