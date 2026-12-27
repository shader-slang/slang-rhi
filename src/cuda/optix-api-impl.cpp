#include "optix-api.h"
#include "cuda-device.h"
#include "cuda-buffer.h"
#include "cuda-acceleration-structure.h"
#include "cuda-query.h"
#include "cuda-shader-program.h"
#include "cuda-shader-object.h"
#include "cuda-shader-object-layout.h"
#include "cuda-shader-table.h"
#include "cuda-pipeline.h"
#include "cuda-utils.h"

#include "core/stable_vector.h"
#include "core/string.h"
#include "core/task-pool.h"
#include "cooperative-vector-utils.h"

#include <algorithm>
#include <atomic>
#include <memory>
#include <span>

// Set to 0 to disable parallel module compilation via the OptiX task API.
#define SLANG_RHI_OPTIX_USE_TASK_API 1

#define OPTIX_DONT_INCLUDE_CUDA
#define OPTIX_ENABLE_SDK_MIXING
#include <optix.h>
#include <optix_stubs.h>
#include <optix_stack_size.h>

#if (OPTIX_VERSION != EXPECTED_OPTIX_VERSION)
#error "Invalid OptiX header version included"
#endif

#include <optix_function_table_definition.h>

namespace rhi::cuda::optix::VERSION_TAG {

void reportOptixError(OptixResult result, const char* call, const SourceLocation location, Device* device = nullptr)
{
    const char* errorString = optixGetErrorString(result);
    const char* errorName = optixGetErrorName(result);
    reportNativeCallError(device, call, result, errorName, location, errorString);
}

#define SLANG_OPTIX_RETURN_ON_FAIL(x)                                                                                  \
    {                                                                                                                  \
        OptixResult _res = x;                                                                                          \
        if (_res != OPTIX_SUCCESS)                                                                                     \
        {                                                                                                              \
            return SLANG_FAIL;                                                                                         \
        }                                                                                                              \
    }

/// Pass nullptr for device to write the diagnostic to stderr.
#define SLANG_OPTIX_RETURN_ON_FAIL_REPORT(x, device)                                                                   \
    {                                                                                                                  \
        OptixResult _res = x;                                                                                          \
        if (_res != OPTIX_SUCCESS)                                                                                     \
        {                                                                                                              \
            ::rhi::cuda::optix::VERSION_TAG::reportOptixError(_res, #x, SLANG_RHI_SOURCE_LOCATION(), device);          \
            return SLANG_FAIL;                                                                                         \
        }                                                                                                              \
    }

#define SLANG_OPTIX_ASSERT_ON_FAIL(x)                                                                                  \
    {                                                                                                                  \
        OptixResult _res = x;                                                                                          \
        if (_res != OPTIX_SUCCESS)                                                                                     \
        {                                                                                                              \
            ::rhi::cuda::optix::VERSION_TAG::reportOptixError(_res, #x, SLANG_RHI_SOURCE_LOCATION());                  \
            SLANG_RHI_ASSERT_FAILURE("OptiX call failed");                                                             \
        }                                                                                                              \
    }

/// Accumulates one program group's stack requirements without crossing OptiX SDK wrappers.
///
/// The SDK's equivalent inline helper has external linkage in OptiX 8.0. When this source is
/// instantiated for multiple SDK versions, a debug linker can coalesce those helpers and make a
/// newer wrapper call the uninitialized 8.0 function table. Keeping this function local to each
/// wrapper ensures that the stack query uses the function table selected for that SDK version.
static OptixResult accumulateProgramGroupStackSizes(
    OptixProgramGroup programGroup,
    OptixPipeline pipeline,
    OptixStackSizes& stackSizes
)
{
    OptixStackSizes programStackSizes = {};
    OptixResult result = optixProgramGroupGetStackSize(programGroup, &programStackSizes, pipeline);
    if (result != OPTIX_SUCCESS)
        return result;

    stackSizes.cssRG = std::max(stackSizes.cssRG, programStackSizes.cssRG);
    stackSizes.cssMS = std::max(stackSizes.cssMS, programStackSizes.cssMS);
    stackSizes.cssCH = std::max(stackSizes.cssCH, programStackSizes.cssCH);
    stackSizes.cssAH = std::max(stackSizes.cssAH, programStackSizes.cssAH);
    stackSizes.cssIS = std::max(stackSizes.cssIS, programStackSizes.cssIS);
    stackSizes.cssCC = std::max(stackSizes.cssCC, programStackSizes.cssCC);
    stackSizes.dssDC = std::max(stackSizes.dssDC, programStackSizes.dssDC);
    return OPTIX_SUCCESS;
}

inline OptixVertexFormat translateVertexFormat(Format format)
{
    switch (format)
    {
    case Format::RGB32Float:
        return OPTIX_VERTEX_FORMAT_FLOAT3;
    case Format::RG32Float:
        return OPTIX_VERTEX_FORMAT_FLOAT2;
    case Format::RG16Float:
        return OPTIX_VERTEX_FORMAT_HALF2;
    default:
        return OPTIX_VERTEX_FORMAT_NONE;
    }
}

#if OPTIX_VERSION >= 90000

inline OptixCoopVecElemType translateCoopVecElemType(CooperativeVectorComponentType type)
{
    switch (type)
    {
    case CooperativeVectorComponentType::Float16:
        return OPTIX_COOP_VEC_ELEM_TYPE_FLOAT16;
    case CooperativeVectorComponentType::Float32:
        return OPTIX_COOP_VEC_ELEM_TYPE_FLOAT32;
    case CooperativeVectorComponentType::Sint8:
        return OPTIX_COOP_VEC_ELEM_TYPE_INT8;
    case CooperativeVectorComponentType::Sint32:
        return OPTIX_COOP_VEC_ELEM_TYPE_INT32;
    case CooperativeVectorComponentType::Uint8:
        return OPTIX_COOP_VEC_ELEM_TYPE_UINT8;
    case CooperativeVectorComponentType::Uint32:
        return OPTIX_COOP_VEC_ELEM_TYPE_UINT32;
    case CooperativeVectorComponentType::FloatE4M3:
        return OPTIX_COOP_VEC_ELEM_TYPE_FLOAT8_E4M3;
    case CooperativeVectorComponentType::FloatE5M2:
        return OPTIX_COOP_VEC_ELEM_TYPE_FLOAT8_E5M2;
    case CooperativeVectorComponentType::Float64:
    case CooperativeVectorComponentType::Sint16:
    case CooperativeVectorComponentType::Sint64:
    case CooperativeVectorComponentType::Uint16:
    case CooperativeVectorComponentType::Uint64:
    case CooperativeVectorComponentType::Sint8Packed:
    case CooperativeVectorComponentType::Uint8Packed:
        return OPTIX_COOP_VEC_ELEM_TYPE_UNKNOWN;
    }
    return OPTIX_COOP_VEC_ELEM_TYPE_UNKNOWN;
}

inline OptixCoopVecMatrixLayout translateCoopVecMatrixLayout(CooperativeVectorMatrixLayout layout)
{
    switch (layout)
    {
    case CooperativeVectorMatrixLayout::RowMajor:
        return OPTIX_COOP_VEC_MATRIX_LAYOUT_ROW_MAJOR;
    case CooperativeVectorMatrixLayout::ColumnMajor:
        return OPTIX_COOP_VEC_MATRIX_LAYOUT_COLUMN_MAJOR;
    case CooperativeVectorMatrixLayout::InferencingOptimal:
        return OPTIX_COOP_VEC_MATRIX_LAYOUT_INFERENCING_OPTIMAL;
    case CooperativeVectorMatrixLayout::TrainingOptimal:
        return OPTIX_COOP_VEC_MATRIX_LAYOUT_TRAINING_OPTIMAL;
    }
    return OPTIX_COOP_VEC_MATRIX_LAYOUT_ROW_MAJOR;
}

inline OptixClusterAccelBuildFlags translateClusterOperationFlags(ClusterOperationFlags flags)
{
    unsigned int result = OPTIX_CLUSTER_ACCEL_BUILD_FLAG_NONE;
    if (is_set(flags, ClusterOperationFlags::FastTrace))
    {
        result |= OPTIX_CLUSTER_ACCEL_BUILD_FLAG_PREFER_FAST_TRACE;
    }
    if (is_set(flags, ClusterOperationFlags::FastBuild))
    {
        result |= OPTIX_CLUSTER_ACCEL_BUILD_FLAG_PREFER_FAST_BUILD;
    }
    if (is_set(flags, ClusterOperationFlags::AllowOMM))
    {
        result |= OPTIX_CLUSTER_ACCEL_BUILD_FLAG_ALLOW_OPACITY_MICROMAPS;
    }
    return OptixClusterAccelBuildFlags(result);
}

inline Result translateClusterOperationParams(
    const ClusterOperationParams& params,
    OptixClusterAccelBuildInput& outBuildInput
)
{
    outBuildInput = {};

    switch (params.type)
    {
    case ClusterOperationType::CLASFromTriangles:
        outBuildInput.type = OPTIX_CLUSTER_ACCEL_BUILD_TYPE_CLUSTERS_FROM_TRIANGLES;
        break;
    case ClusterOperationType::BLASFromCLAS:
        outBuildInput.type = OPTIX_CLUSTER_ACCEL_BUILD_TYPE_GASES_FROM_CLUSTERS;
        break;
    case ClusterOperationType::TemplatesFromTriangles:
        outBuildInput.type = OPTIX_CLUSTER_ACCEL_BUILD_TYPE_TEMPLATES_FROM_TRIANGLES;
        break;
    case ClusterOperationType::CLASFromTemplates:
        outBuildInput.type = OPTIX_CLUSTER_ACCEL_BUILD_TYPE_CLUSTERS_FROM_TEMPLATES;
        break;
    default:
        return SLANG_E_NOT_AVAILABLE;
    }

    switch (outBuildInput.type)
    {
    case OPTIX_CLUSTER_ACCEL_BUILD_TYPE_CLUSTERS_FROM_TRIANGLES:
    case OPTIX_CLUSTER_ACCEL_BUILD_TYPE_TEMPLATES_FROM_TRIANGLES:
    case OPTIX_CLUSTER_ACCEL_BUILD_TYPE_CLUSTERS_FROM_TEMPLATES:
        outBuildInput.triangles.flags = translateClusterOperationFlags(params.flags);
        outBuildInput.triangles.maxArgCount = params.maxArgCount;
        outBuildInput.triangles.vertexFormat = translateVertexFormat(params.clas.vertexFormat);
        outBuildInput.triangles.maxSbtIndexValue = params.clas.maxGeometryIndex;
        outBuildInput.triangles.maxUniqueSbtIndexCountPerArg = params.clas.maxUniqueGeometryCount;
        outBuildInput.triangles.maxTriangleCountPerArg = params.clas.maxTriangleCount;
        outBuildInput.triangles.maxVertexCountPerArg = params.clas.maxVertexCount;
        outBuildInput.triangles.maxTotalTriangleCount = params.clas.maxTotalTriangleCount;
        outBuildInput.triangles.maxTotalVertexCount = params.clas.maxTotalVertexCount;
        outBuildInput.triangles.minPositionTruncateBitCount = params.clas.minPositionTruncateBitCount;
        break;
    case OPTIX_CLUSTER_ACCEL_BUILD_TYPE_GASES_FROM_CLUSTERS:
        outBuildInput.triangles.flags = translateClusterOperationFlags(params.flags);
        outBuildInput.clusters.maxArgCount = params.maxArgCount;
        outBuildInput.clusters.maxTotalClusterCount = params.blas.maxTotalClasCount;
        outBuildInput.clusters.maxClusterCountPerArg = params.blas.maxClasCount;
        break;
    default:
        break;
    }
    return SLANG_OK;
}

inline OptixClusterAccelBuildMode translateClusterOperationMode(ClusterOperationMode mode)
{
    switch (mode)
    {
    case ClusterOperationMode::ImplicitDestinations:
        return OPTIX_CLUSTER_ACCEL_BUILD_MODE_IMPLICIT_DESTINATIONS;
    case ClusterOperationMode::ExplicitDestinations:
        return OPTIX_CLUSTER_ACCEL_BUILD_MODE_EXPLICIT_DESTINATIONS;
    case ClusterOperationMode::GetSizes:
        return OPTIX_CLUSTER_ACCEL_BUILD_MODE_GET_SIZES;
    }
    return OPTIX_CLUSTER_ACCEL_BUILD_MODE_IMPLICIT_DESTINATIONS;
}

#endif

struct AccelerationStructureBuildDescConverter
{
public:
    stable_vector<CUdeviceptr> pointerList;
    stable_vector<unsigned int> flagList;
    std::vector<OptixBuildInput> buildInputs;
    OptixAccelBuildOptions buildOptions;
    std::vector<std::vector<OptixOpacityMicromapUsageCount>> opacityMicromapUsageCounts;

    Result convert(const AccelerationStructureBuildDesc& buildDesc, IDebugCallback* debugCallback);

private:
    unsigned int translateBuildFlags(
        AccelerationStructureBuildFlags flags,
        AccelerationStructureBuildInputType type
    ) const;
    unsigned int translateGeometryFlags(AccelerationStructureGeometryFlags flags) const;
};

Result AccelerationStructureBuildDescConverter::convert(
    const AccelerationStructureBuildDesc& buildDesc,
    IDebugCallback* debugCallback
)
{
    if (buildDesc.inputCount < 1)
    {
        return SLANG_E_INVALID_ARG;
    }

    // Motion blur is not supported in CUDA/OptiX
    if (is_set(buildDesc.flags, AccelerationStructureBuildFlags::CreateMotion))
    {
        return SLANG_E_NOT_AVAILABLE;
    }

    AccelerationStructureBuildInputType type = buildDesc.inputs[0].type;
    for (uint32_t i = 1; i < buildDesc.inputCount; ++i)
    {
        if (buildDesc.inputs[i].type != type)
        {
            return SLANG_E_INVALID_ARG;
        }
    }

    buildOptions.buildFlags = translateBuildFlags(buildDesc.flags, type);
    buildOptions.motionOptions.numKeys = buildDesc.motionOptions.keyCount;
    buildOptions.motionOptions.flags = OPTIX_MOTION_FLAG_NONE;
    buildOptions.motionOptions.timeBegin = buildDesc.motionOptions.timeStart;
    buildOptions.motionOptions.timeEnd = buildDesc.motionOptions.timeEnd;
    switch (buildDesc.mode)
    {
    case AccelerationStructureBuildMode::Build:
        buildOptions.operation = OPTIX_BUILD_OPERATION_BUILD;
        break;
    case AccelerationStructureBuildMode::Update:
        buildOptions.operation = OPTIX_BUILD_OPERATION_UPDATE;
        break;
    default:
        return SLANG_E_INVALID_ARG;
    }

    buildInputs.resize(buildDesc.inputCount);

    switch (type)
    {
    case AccelerationStructureBuildInputType::Instances:
    {
        if (buildDesc.inputCount > 1)
        {
            return SLANG_E_INVALID_ARG;
        }
        const AccelerationStructureBuildInputInstances& instances = buildDesc.inputs[0].instances;
        OptixBuildInput& buildInput = buildInputs[0];
        buildInput = {};
        buildInput.type = OPTIX_BUILD_INPUT_TYPE_INSTANCES;
        buildInput.instanceArray.instances = instances.instanceBuffer.getDeviceAddress();
        buildInput.instanceArray.instanceStride = instances.instanceStride;
        buildInput.instanceArray.numInstances = instances.instanceCount;
        break;
    }
    case AccelerationStructureBuildInputType::Triangles:
    {
        opacityMicromapUsageCounts.resize(buildDesc.inputCount);
        for (uint32_t i = 0; i < buildDesc.inputCount; ++i)
        {
            const AccelerationStructureBuildInputTriangles& triangles = buildDesc.inputs[i].triangles;
            if (triangles.vertexBufferCount != 1)
            {
                return SLANG_E_INVALID_ARG;
            }

            OptixBuildInput& buildInput = buildInputs[i];
            buildInput = {};
            buildInput.type = OPTIX_BUILD_INPUT_TYPE_TRIANGLES;

            pointerList.push_back(triangles.vertexBuffers[0].getDeviceAddress());
            buildInput.triangleArray.vertexBuffers = &pointerList.back();
            buildInput.triangleArray.numVertices = triangles.vertexCount;
            buildInput.triangleArray.vertexFormat = translateVertexFormat(triangles.vertexFormat);
            buildInput.triangleArray.vertexStrideInBytes = triangles.vertexStride;
            if (triangles.indexBuffer)
            {
                buildInput.triangleArray.indexBuffer = triangles.indexBuffer.getDeviceAddress();
                buildInput.triangleArray.numIndexTriplets = triangles.indexCount / 3;
                buildInput.triangleArray.indexFormat = triangles.indexFormat == IndexFormat::Uint32
                                                           ? OPTIX_INDICES_FORMAT_UNSIGNED_INT3
                                                           : OPTIX_INDICES_FORMAT_UNSIGNED_SHORT3;
            }
            else
            {
                buildInput.triangleArray.indexBuffer = 0;
                buildInput.triangleArray.numIndexTriplets = 0;
                buildInput.triangleArray.indexFormat = OPTIX_INDICES_FORMAT_NONE;
            }
            flagList.push_back(translateGeometryFlags(triangles.flags));
            buildInput.triangleArray.flags = &flagList.back();
            buildInput.triangleArray.numSbtRecords = 1;
            buildInput.triangleArray.preTransform =
                triangles.preTransformBuffer ? triangles.preTransformBuffer.getDeviceAddress() : 0;
            buildInput.triangleArray.transformFormat =
                triangles.preTransformBuffer ? OPTIX_TRANSFORM_FORMAT_MATRIX_FLOAT12 : OPTIX_TRANSFORM_FORMAT_NONE;
            if (const auto* ommDesc = findStructInChain<AccelerationStructureOpacityMicromapDesc>(triangles.next))
            {
                if (!ommDesc->link.micromap || (ommDesc->link.usageCount > 0 && !ommDesc->link.usageCounts))
                    return SLANG_E_INVALID_ARG;
                std::vector<OptixOpacityMicromapUsageCount>& usageCounts = opacityMicromapUsageCounts[i];
                usageCounts.resize(ommDesc->link.usageCount);
                for (uint32_t j = 0; j < ommDesc->link.usageCount; ++j)
                {
                    usageCounts[j].count = ommDesc->link.usageCounts[j].count;
                    usageCounts[j].subdivisionLevel = ommDesc->link.usageCounts[j].subdivisionLevel;
                    usageCounts[j].format = (OptixOpacityMicromapFormat)ommDesc->link.usageCounts[j].format;
                }
                OptixBuildInputOpacityMicromap& omm = buildInput.triangleArray.opacityMicromap;
                omm.indexingMode = ommDesc->link.indexingMode == MicromapIndexingMode::Indexed
                                       ? OPTIX_OPACITY_MICROMAP_ARRAY_INDEXING_MODE_INDEXED
                                       : OPTIX_OPACITY_MICROMAP_ARRAY_INDEXING_MODE_LINEAR;
                omm.opacityMicromapArray = ommDesc->link.micromap->getDeviceAddress();
                if (ommDesc->link.indexingMode == MicromapIndexingMode::Indexed)
                {
                    if (!ommDesc->link.indexBuffer)
                        return SLANG_E_INVALID_ARG;
                    omm.indexBuffer = ommDesc->link.indexBuffer.getDeviceAddress();
                    if (ommDesc->link.indexFormat == MicromapIndexFormat::Uint16)
                        omm.indexSizeInBytes = 2;
                    else if (ommDesc->link.indexFormat == MicromapIndexFormat::Uint32)
                        omm.indexSizeInBytes = 4;
                    else
                        return SLANG_E_INVALID_ARG;
                    omm.indexStrideInBytes = ommDesc->link.indexStride;
                }
                omm.indexOffset = ommDesc->link.baseMicromapIndex;
                omm.numMicromapUsageCounts = (uint32_t)usageCounts.size();
                omm.micromapUsageCounts = usageCounts.data();
            }
        }
        break;
    }
    case AccelerationStructureBuildInputType::ProceduralPrimitives:
    {
        for (uint32_t i = 0; i < buildDesc.inputCount; ++i)
        {
            const AccelerationStructureBuildInputProceduralPrimitives& proceduralPrimitives =
                buildDesc.inputs[i].proceduralPrimitives;
            if (proceduralPrimitives.aabbBufferCount != 1)
            {
                return SLANG_E_INVALID_ARG;
            }

            OptixBuildInput& buildInput = buildInputs[i];
            buildInput = {};
            buildInput.type = OPTIX_BUILD_INPUT_TYPE_CUSTOM_PRIMITIVES;

            pointerList.push_back(proceduralPrimitives.aabbBuffers[0].getDeviceAddress());
            buildInput.customPrimitiveArray.aabbBuffers = &pointerList.back();
            buildInput.customPrimitiveArray.numPrimitives = proceduralPrimitives.primitiveCount;
            buildInput.customPrimitiveArray.strideInBytes = proceduralPrimitives.aabbStride;
            flagList.push_back(translateGeometryFlags(proceduralPrimitives.flags));
            buildInput.customPrimitiveArray.flags = &flagList.back();
            buildInput.customPrimitiveArray.numSbtRecords = 1;
        }
        break;
    }
    case AccelerationStructureBuildInputType::Spheres:
    {
        for (uint32_t i = 0; i < buildDesc.inputCount; ++i)
        {
            const AccelerationStructureBuildInputSpheres& spheres = buildDesc.inputs[i].spheres;
            if (spheres.vertexBufferCount != 1)
            {
                return SLANG_E_INVALID_ARG;
            }
            if (spheres.vertexPositionFormat != Format::RGB32Float)
            {
                return SLANG_E_INVALID_ARG;
            }
            if (spheres.vertexRadiusFormat != Format::R32Float)
            {
                return SLANG_E_INVALID_ARG;
            }
            if (spheres.indexBuffer)
            {
                return SLANG_E_INVALID_ARG;
            }

            OptixBuildInput& buildInput = buildInputs[i];
            buildInput = {};
            buildInput.type = OPTIX_BUILD_INPUT_TYPE_SPHERES;

            pointerList.push_back(spheres.vertexPositionBuffers[0].getDeviceAddress());
            buildInput.sphereArray.vertexBuffers = &pointerList.back();
            buildInput.sphereArray.vertexStrideInBytes = spheres.vertexPositionStride;
            buildInput.sphereArray.numVertices = spheres.vertexCount;
            pointerList.push_back(spheres.vertexRadiusBuffers[0].getDeviceAddress());
            buildInput.sphereArray.radiusBuffers = &pointerList.back();
            buildInput.sphereArray.radiusStrideInBytes = spheres.vertexRadiusStride;
            flagList.push_back(translateGeometryFlags(spheres.flags));
            buildInput.sphereArray.flags = &flagList.back();
            buildInput.sphereArray.numSbtRecords = 1;
        }
        break;
    }
    case AccelerationStructureBuildInputType::LinearSweptSpheres:
    {
        for (uint32_t i = 0; i < buildDesc.inputCount; ++i)
        {
            const AccelerationStructureBuildInputLinearSweptSpheres& linearSweptSpheres =
                buildDesc.inputs[i].linearSweptSpheres;
            if (linearSweptSpheres.vertexBufferCount != 1)
            {
                return SLANG_E_INVALID_ARG;
            }
            if (linearSweptSpheres.vertexPositionFormat != Format::RGB32Float)
            {
                return SLANG_E_INVALID_ARG;
            }
            if (linearSweptSpheres.vertexRadiusFormat != Format::R32Float)
            {
                return SLANG_E_INVALID_ARG;
            }
            if (!linearSweptSpheres.indexBuffer)
            {
                return SLANG_E_INVALID_ARG;
            }
            if (linearSweptSpheres.endCapsMode == LinearSweptSpheresEndCapsMode::None)
            {
                return SLANG_E_INVALID_ARG;
            }
            if (linearSweptSpheres.indexingMode != LinearSweptSpheresIndexingMode::Successive)
            {
                return SLANG_E_INVALID_ARG;
            }

            OptixBuildInput& buildInput = buildInputs[i];
            buildInput = {};
            buildInput.type = OPTIX_BUILD_INPUT_TYPE_CURVES;
            buildInput.curveArray.curveType = OPTIX_PRIMITIVE_TYPE_ROUND_LINEAR;
            buildInput.curveArray.numPrimitives = linearSweptSpheres.primitiveCount;

            pointerList.push_back(linearSweptSpheres.vertexPositionBuffers[0].getDeviceAddress());
            buildInput.curveArray.numVertices = linearSweptSpheres.vertexCount;
            buildInput.curveArray.vertexBuffers = &pointerList.back();
            buildInput.curveArray.vertexStrideInBytes = linearSweptSpheres.vertexPositionStride;

            pointerList.push_back(linearSweptSpheres.vertexRadiusBuffers[0].getDeviceAddress());
            buildInput.curveArray.widthBuffers = &pointerList.back();
            buildInput.curveArray.widthStrideInBytes = linearSweptSpheres.vertexRadiusStride;

            buildInput.curveArray.indexBuffer = linearSweptSpheres.indexBuffer.getDeviceAddress();

            buildInput.curveArray.flag = translateGeometryFlags(linearSweptSpheres.flags);
        }
    }
    break;
    default:
        return SLANG_E_INVALID_ARG;
    }

    return SLANG_OK;
}

unsigned int AccelerationStructureBuildDescConverter::translateBuildFlags(
    AccelerationStructureBuildFlags flags,
    AccelerationStructureBuildInputType type
) const
{
    unsigned int result = OPTIX_BUILD_FLAG_NONE;
    if (is_set(flags, AccelerationStructureBuildFlags::AllowCompaction))
    {
        result |= OPTIX_BUILD_FLAG_ALLOW_COMPACTION;
    }
    if (is_set(flags, AccelerationStructureBuildFlags::AllowUpdate))
    {
        result |= OPTIX_BUILD_FLAG_ALLOW_UPDATE;
    }
    if (is_set(flags, AccelerationStructureBuildFlags::MinimizeMemory))
    {
        // result |= OPTIX_BUILD_FLAG_MINIMIZE_MEMORY;
    }
    // The built-in intersection module for LSS is requested without build flags. Rays miss LSS built
    // with PREFER_FAST_BUILD. PREFER_FAST_TRACE was seen to hit, but is also left out so that the
    // structure and the module do not differ in a preference.
    if (type != AccelerationStructureBuildInputType::LinearSweptSpheres)
    {
        if (is_set(flags, AccelerationStructureBuildFlags::PreferFastBuild))
        {
            result |= OPTIX_BUILD_FLAG_PREFER_FAST_BUILD;
        }
        if (is_set(flags, AccelerationStructureBuildFlags::PreferFastTrace))
        {
            result |= OPTIX_BUILD_FLAG_PREFER_FAST_TRACE;
        }
    }
    if (is_set(flags, AccelerationStructureBuildFlags::AllowOpacityMicromapUpdate))
    {
        result |= OPTIX_BUILD_FLAG_ALLOW_OPACITY_MICROMAP_UPDATE;
    }
    if (is_set(flags, AccelerationStructureBuildFlags::AllowDisableOpacityMicromaps))
    {
        result |= OPTIX_BUILD_FLAG_ALLOW_DISABLE_OPACITY_MICROMAPS;
    }
    return result;
}

unsigned int AccelerationStructureBuildDescConverter::translateGeometryFlags(
    AccelerationStructureGeometryFlags flags
) const
{
    unsigned int result = 0;
    if (is_set(flags, AccelerationStructureGeometryFlags::Opaque))
    {
        result |= OPTIX_GEOMETRY_FLAG_DISABLE_ANYHIT;
    }
    if (is_set(flags, AccelerationStructureGeometryFlags::NoDuplicateAnyHitInvocation))
    {
        result |= OPTIX_GEOMETRY_FLAG_REQUIRE_SINGLE_ANYHIT_CALL;
    }
    return result;
}

class PipelineImpl : public Pipeline
{
public:
    RefPtr<RootShaderObjectLayoutImpl> m_rootObjectLayout;
    std::vector<OptixModule> m_modules;
    std::vector<OptixProgramGroup> m_programGroups;
    std::map<std::string, uint32_t> m_programGroupIndexByName;
    std::vector<uint32_t> m_raygenEntryPointIndices;
    OptixPipeline m_pipeline = nullptr;

    virtual ~PipelineImpl() override
    {
        if (m_pipeline)
            SLANG_OPTIX_ASSERT_ON_FAIL(optixPipelineDestroy(m_pipeline));
        for (OptixProgramGroup programGroup : m_programGroups)
            SLANG_OPTIX_ASSERT_ON_FAIL(optixProgramGroupDestroy(programGroup));
        for (OptixModule module : m_modules)
            SLANG_OPTIX_ASSERT_ON_FAIL(optixModuleDestroy(module));
    }

    virtual uint64_t getNativeHandle() const override { return reinterpret_cast<uint64_t>(m_pipeline); }
};

struct alignas(OPTIX_SBT_RECORD_ALIGNMENT) SbtRecord
{
    char header[OPTIX_SBT_RECORD_HEADER_SIZE];
};

class ShaderBindingTableImpl : public ShaderBindingTable
{
public:
    CUdeviceptr m_buffer;
    OptixShaderBindingTable m_sbt;

    struct RaygenInfo
    {
        uint32_t entryPointIndex;
        uint64_t sbtOffset;
        size_t paramsSize;
        size_t paramsSizeAligned;
    };
    short_vector<RaygenInfo> m_raygenInfos;

    ~ShaderBindingTableImpl() { SLANG_CUDA_ASSERT_ON_FAIL(cuMemFree(m_buffer)); }
};

#if SLANG_RHI_OPTIX_USE_TASK_API

/// Execute a list of OptiX tasks in parallel using the global task pool.
/// Each task may spawn additional sub-tasks which are also submitted to the pool.
/// If any task fails, remaining sub-tasks are skipped and SLANG_FAIL is returned.
Result executeOptixTasks(ITaskPool* taskPool, std::span<OptixTask> initialTasks)
{
    static constexpr unsigned int MAX_OPTIX_ADDITIONAL_TASKS = 16;

    ITaskPool::TaskGroupHandle group = taskPool->createTaskGroup();

    // Shared flag so tasks can detect a failure in a sibling and skip further work.
    std::atomic<bool> failed(false);

    struct OptixTaskPayload
    {
        OptixTask task;
        ITaskPool* taskPool;
        ITaskPool::TaskGroupHandle group;
        std::atomic<bool>* failed;
    };

    // Forward declaration - the task function submits newly spawned sub-tasks.
    static void (*executeFunc)(void*) = [](void* payload_)
    {
        auto* payload = static_cast<OptixTaskPayload*>(payload_);

        // Skip execution if a previous task already failed.
        if (payload->failed->load(std::memory_order_relaxed))
            return;

        OptixTask additionalTasks[MAX_OPTIX_ADDITIONAL_TASKS];
        unsigned int numAdditionalTasks = 0;
        OptixResult result =
            optixTaskExecute(payload->task, additionalTasks, MAX_OPTIX_ADDITIONAL_TASKS, &numAdditionalTasks);

        if (result != OPTIX_SUCCESS)
        {
            payload->failed->store(true, std::memory_order_relaxed);
            return;
        }

        // Submit any spawned sub-tasks.
        for (unsigned int i = 0; i < numAdditionalTasks; ++i)
        {
            auto* subPayload =
                new OptixTaskPayload{additionalTasks[i], payload->taskPool, payload->group, payload->failed};
            ITaskPool::TaskHandle handle = payload->taskPool->submitTask(
                executeFunc,
                subPayload,
                [](void* p)
                {
                    delete static_cast<OptixTaskPayload*>(p);
                },
                payload->group
            );
            payload->taskPool->releaseTask(handle);
        }
    };

    // Submit all initial tasks.
    for (OptixTask& task : initialTasks)
    {
        auto* payload = new OptixTaskPayload{task, taskPool, group, &failed};
        ITaskPool::TaskHandle handle = taskPool->submitTask(
            executeFunc,
            payload,
            [](void* p)
            {
                delete static_cast<OptixTaskPayload*>(p);
            },
            group
        );
        taskPool->releaseTask(handle);
    }

    // Wait for all tasks (including recursively spawned sub-tasks) to complete.
    taskPool->waitAndReleaseTaskGroup(group);

    if (failed.load(std::memory_order_relaxed))
        return SLANG_FAIL;

    return SLANG_OK;
}

#endif // SLANG_RHI_OPTIX_USE_TASK_API

class ContextImpl : public Context
{
public:
    DeviceImpl* m_device;
    OptixDeviceContext m_deviceContext;
    bool m_ownsDeviceContext = false;

    virtual uint32_t getOptixVersion() const override { return OPTIX_VERSION; }

    virtual ~ContextImpl() override
    {
        if (m_ownsDeviceContext)
        {
            optixDeviceContextDestroy(m_deviceContext);
        }
    }

    virtual void* getOptixDeviceContext() const override { return m_deviceContext; }

    virtual Result createPipeline(
        const RayTracingPipelineDesc& desc,
        ShaderCompilationReporter* shaderCompilationReporter,
        Pipeline** outPipeline
    ) override
    {
        TimePoint startTime = Timer::now();

        ShaderProgramImpl* program = checked_cast<ShaderProgramImpl*>(desc.program);
        SLANG_RHI_ASSERT(!program->m_modules.empty());

        OptixPipelineCompileOptions optixPipelineCompileOptions = {};
        optixPipelineCompileOptions.usesMotionBlur = 0;
        optixPipelineCompileOptions.traversableGraphFlags = OPTIX_TRAVERSABLE_GRAPH_FLAG_ALLOW_SINGLE_LEVEL_INSTANCING;
        optixPipelineCompileOptions.numPayloadValues =
            (desc.maxRayPayloadSize + sizeof(uint32_t) - 1) / sizeof(uint32_t);
        optixPipelineCompileOptions.numAttributeValues =
            (desc.maxAttributeSizeInBytes + sizeof(uint32_t) - 1) / sizeof(uint32_t);
        optixPipelineCompileOptions.exceptionFlags = OPTIX_EXCEPTION_FLAG_NONE;

        // Check if SLANG_globalParams exists in any module.
        // The Slang compiler only generates this variable when there are uniform parameters.
        // If no uniform parameters exist, we set this to nullptr to avoid OptiX validation warnings.
        bool hasGlobalParams = false;
        for (const auto& module : program->m_modules)
        {
            const char* ptxCode = module.code.c_str();
            if (std::strstr(ptxCode, "SLANG_globalParams"))
            {
                hasGlobalParams = true;
                break;
            }
        }
        optixPipelineCompileOptions.pipelineLaunchParamsVariableName = hasGlobalParams ? "SLANG_globalParams" : nullptr;

        // Zero implicitly enables custom primitives and triangles. Keep both enabled when adding native types.
        optixPipelineCompileOptions.usesPrimitiveTypeFlags =
            OPTIX_PRIMITIVE_TYPE_FLAGS_CUSTOM | OPTIX_PRIMITIVE_TYPE_FLAGS_TRIANGLE;
        if (is_set(desc.flags, RayTracingPipelineFlags::EnableSpheres))
            optixPipelineCompileOptions.usesPrimitiveTypeFlags |= OPTIX_PRIMITIVE_TYPE_FLAGS_SPHERE;
        if (is_set(desc.flags, RayTracingPipelineFlags::EnableLinearSweptSpheres))
            optixPipelineCompileOptions.usesPrimitiveTypeFlags |= OPTIX_PRIMITIVE_TYPE_FLAGS_ROUND_LINEAR;

#if OPTIX_VERSION >= 90000
        optixPipelineCompileOptions.allowClusteredGeometry =
            is_set(desc.flags, RayTracingPipelineFlags::EnableClusters) ? 1 : 0;
#endif

        optixPipelineCompileOptions.allowOpacityMicromaps =
            is_set(desc.flags, RayTracingPipelineFlags::EnableOpacityMicromaps) ? 1 : 0;

        OptixModuleCompileOptions optixModuleCompileOptions = {};
        optixModuleCompileOptions.maxRegisterCount = 0; // no limit
        optixModuleCompileOptions.optLevel = OPTIX_COMPILE_OPTIMIZATION_DEFAULT;
        optixModuleCompileOptions.debugLevel = OPTIX_COMPILE_DEBUG_LEVEL_DEFAULT;
        optixModuleCompileOptions.boundValues = nullptr;
        optixModuleCompileOptions.numBoundValues = 0;
        optixModuleCompileOptions.numPayloadTypes = 0;
        optixModuleCompileOptions.payloadTypes = nullptr;

        // Phase 1: Create all optix modules.
        std::vector<OptixModule> optixModules(program->m_modules.size());
        std::map<std::string, uint32_t> moduleIndexByEntryPointName;

#if SLANG_RHI_OPTIX_USE_TASK_API
        // Per-module log buffers. These must stay alive until compilation is complete,
        // as the task API continues writing to them during optixTaskExecute.
        static constexpr size_t LOG_BUFFER_SIZE = 4096;
        std::vector<std::array<char, LOG_BUFFER_SIZE>> logBuffers(program->m_modules.size());
        std::vector<size_t> logSizes(program->m_modules.size(), LOG_BUFFER_SIZE);

        {
            // Phase 1a: Initiate module creation with tasks.
            std::vector<OptixTask> initialTasks;
            for (size_t i = 0; i < program->m_modules.size(); ++i)
            {
                const auto& module = program->m_modules[i];
                OptixTask task = nullptr;
                logSizes[i] = LOG_BUFFER_SIZE;
                SLANG_OPTIX_RETURN_ON_FAIL_REPORT(
                    optixModuleCreateWithTasks(
                        m_deviceContext,
                        &optixModuleCompileOptions,
                        &optixPipelineCompileOptions,
                        module.code.c_str(),
                        module.code.size(),
                        logBuffers[i].data(),
                        &logSizes[i],
                        &optixModules[i],
                        &task
                    ),
                    m_device
                );
                moduleIndexByEntryPointName[module.entryPointName] = (uint32_t)i;
                initialTasks.push_back(task);
            }

            // Phase 1b: Execute all module compilation tasks in parallel.
            SLANG_RETURN_ON_FAIL(executeOptixTasks(globalTaskPool(), initialTasks));

            // Phase 1c: Check compilation state for all modules.
            for (size_t i = 0; i < optixModules.size(); ++i)
            {
                OptixModuleCompileState state = {};
                SLANG_OPTIX_RETURN_ON_FAIL_REPORT(optixModuleGetCompilationState(optixModules[i], &state), m_device);
                if (state != OPTIX_MODULE_COMPILE_STATE_COMPLETED)
                {
                    // Report compilation log for the failed module.
                    if (logSizes[i] > 1)
                    {
                        m_device
                            ->handleMessage(DebugMessageType::Error, DebugMessageSource::Driver, logBuffers[i].data());
                    }
                    return SLANG_FAIL;
                }
            }
        }
#else  // SLANG_RHI_OPTIX_USE_TASK_API
        for (size_t i = 0; i < program->m_modules.size(); ++i)
        {
            const auto& module = program->m_modules[i];
            SLANG_OPTIX_RETURN_ON_FAIL_REPORT(
                optixModuleCreate(
                    m_deviceContext,
                    &optixModuleCompileOptions,
                    &optixPipelineCompileOptions,
                    module.code.c_str(),
                    module.code.size(),
                    nullptr,
                    0,
                    &optixModules[i]
                ),
                m_device
            );
            moduleIndexByEntryPointName[module.entryPointName] = (uint32_t)i;
        }
#endif // SLANG_RHI_OPTIX_USE_TASK_API

        // Phase 2: Create program groups sequentially (no task API available).
        std::vector<OptixProgramGroup> optixProgramGroups;
        std::map<std::string, uint32_t> programGroupIndexByName;
        std::vector<uint32_t> raygenEntryPointIndices;
        for (size_t i = 0; i < program->m_modules.size(); ++i)
        {
            const auto& module = program->m_modules[i];

            OptixProgramGroupDesc optixProgramGroupDesc = {};
            OptixProgramGroupOptions optixProgramGroupOptions = {};
            OptixPayloadType optixPayloadType = {};
            std::vector<unsigned int> payloadSemantics;
            std::string entryFunctionName;
            switch (module.stage)
            {
            case SLANG_STAGE_RAY_GENERATION:
                optixProgramGroupDesc.kind = OPTIX_PROGRAM_GROUP_KIND_RAYGEN;
                optixProgramGroupDesc.raygen.module = optixModules[i];
                entryFunctionName = "__raygen__" + module.entryPointName;
                optixProgramGroupDesc.raygen.entryFunctionName = entryFunctionName.data();
                // Raygen entrypoint parameters are passed via the shader binding table.
                // Figure out the entry point index and set up the payload type accordingly.
                {
                    int entryPointIndex = program->m_rootObjectLayout->getEntryPointIndex(module.entryPointName);
                    SLANG_RHI_ASSERT(entryPointIndex >= 0);
                    raygenEntryPointIndices.push_back(entryPointIndex);
                    size_t entryPointParamsSize =
                        program->m_rootObjectLayout->getEntryPoint(entryPointIndex).paramsSize;
                    if (entryPointParamsSize > 0)
                    {
                        optixPayloadType.numPayloadValues = entryPointParamsSize / 4;
                        payloadSemantics.resize(
                            optixPayloadType.numPayloadValues,
                            OPTIX_PAYLOAD_SEMANTICS_TRACE_CALLER_READ
                        );
                        optixPayloadType.payloadSemantics = payloadSemantics.data();
                        optixProgramGroupOptions.payloadType = &optixPayloadType;
                    }
                }
                break;
            case SLANG_STAGE_MISS:
                optixProgramGroupDesc.kind = OPTIX_PROGRAM_GROUP_KIND_MISS;
                optixProgramGroupDesc.miss.module = optixModules[i];
                entryFunctionName = "__miss__" + module.entryPointName;
                optixProgramGroupDesc.miss.entryFunctionName = entryFunctionName.data();
                break;
            case SLANG_STAGE_CALLABLE:
                optixProgramGroupDesc.kind = OPTIX_PROGRAM_GROUP_KIND_CALLABLES;
                // TODO: support continuation callables
                optixProgramGroupDesc.callables.moduleDC = optixModules[i];
                // Slang emits callable-stage entry points as OptiX direct callables. Keep this
                // prefix synchronized with CUDASourceEmitter::generateEntryPointNameImpl(); using
                // the non-existent `__callable__` spelling makes program-group creation fail even
                // though the requested source entry point was compiled successfully.
                entryFunctionName = "__direct_callable__" + module.entryPointName;
                optixProgramGroupDesc.callables.entryFunctionNameDC = entryFunctionName.data();
                break;
            default:
                continue;
            }
            SLANG_OPTIX_RETURN_ON_FAIL_REPORT(
                optixProgramGroupCreate(
                    m_deviceContext,
                    &optixProgramGroupDesc,
                    1,
                    &optixProgramGroupOptions,
                    nullptr,
                    0,
                    &optixProgramGroups.emplace_back()
                ),
                m_device
            );
            programGroupIndexByName[module.entryPointName] = optixProgramGroups.size() - 1;
        }

        // If we're using spheres, hit groups may use the builtin sphere intersector.
        OptixModule builtinISModuleSphere = nullptr;
        if (is_set(desc.flags, RayTracingPipelineFlags::EnableSpheres))
        {
            OptixBuiltinISOptions builtinISOptions = {};
            builtinISOptions.builtinISModuleType = OPTIX_PRIMITIVE_TYPE_SPHERE;
            SLANG_OPTIX_RETURN_ON_FAIL_REPORT(
                optixBuiltinISModuleGet(
                    m_deviceContext,
                    &optixModuleCompileOptions,
                    &optixPipelineCompileOptions,
                    &builtinISOptions,
                    &builtinISModuleSphere
                ),
                m_device
            );
        }

        // If we're using linear swept spheres, hit groups may use the builtin linear swept sphere intersector.
        OptixModule builtinISModuleLinearSweptSpheres = nullptr;
        if (is_set(desc.flags, RayTracingPipelineFlags::EnableLinearSweptSpheres))
        {
            OptixBuiltinISOptions builtinISOptions = {};
            builtinISOptions.builtinISModuleType = OPTIX_PRIMITIVE_TYPE_ROUND_LINEAR;
            SLANG_OPTIX_RETURN_ON_FAIL_REPORT(
                optixBuiltinISModuleGet(
                    m_deviceContext,
                    &optixModuleCompileOptions,
                    &optixPipelineCompileOptions,
                    &builtinISOptions,
                    &builtinISModuleLinearSweptSpheres
                ),
                m_device
            );
        }

        // Create program groups for hit groups
        for (uint32_t hitGroupIndex = 0; hitGroupIndex < desc.hitGroupCount; ++hitGroupIndex)
        {
            const HitGroupDesc& hitGroupDesc = desc.hitGroups[hitGroupIndex];

            OptixProgramGroupDesc optixProgramGroupDesc = {};
            optixProgramGroupDesc.kind = OPTIX_PROGRAM_GROUP_KIND_HITGROUP;
            OptixProgramGroupOptions optixProgramGroupOptions = {};
            std::string entryFunctionNameCH;
            std::string entryFunctionNameAH;
            std::string entryFunctionNameIS;
            if (hitGroupDesc.closestHitEntryPoint)
            {
                optixProgramGroupDesc.hitgroup.moduleCH =
                    optixModules[moduleIndexByEntryPointName[hitGroupDesc.closestHitEntryPoint]];
                entryFunctionNameCH = std::string("__closesthit__") + hitGroupDesc.closestHitEntryPoint;
                optixProgramGroupDesc.hitgroup.entryFunctionNameCH = entryFunctionNameCH.data();
            }
            if (hitGroupDesc.anyHitEntryPoint)
            {
                optixProgramGroupDesc.hitgroup.moduleAH =
                    optixModules[moduleIndexByEntryPointName[hitGroupDesc.anyHitEntryPoint]];
                entryFunctionNameAH = std::string("__anyhit__") + hitGroupDesc.anyHitEntryPoint;
                optixProgramGroupDesc.hitgroup.entryFunctionNameAH = entryFunctionNameAH.data();
            }
            if (hitGroupDesc.intersectionEntryPoint)
            {
                if (std::strcmp(hitGroupDesc.intersectionEntryPoint, "__builtin_intersection__sphere") == 0)
                    optixProgramGroupDesc.hitgroup.moduleIS = builtinISModuleSphere;
                else if (std::strcmp(
                             hitGroupDesc.intersectionEntryPoint,
                             "__builtin_intersection__linear_swept_spheres"
                         ) == 0)
                    optixProgramGroupDesc.hitgroup.moduleIS = builtinISModuleLinearSweptSpheres;
                else
                {
                    optixProgramGroupDesc.hitgroup.moduleIS =
                        optixModules[moduleIndexByEntryPointName[hitGroupDesc.intersectionEntryPoint]];
                    entryFunctionNameIS = std::string("__intersection__") + hitGroupDesc.intersectionEntryPoint;
                    optixProgramGroupDesc.hitgroup.entryFunctionNameIS = entryFunctionNameIS.data();
                }
            }

            SLANG_OPTIX_RETURN_ON_FAIL_REPORT(
                optixProgramGroupCreate(
                    m_deviceContext,
                    &optixProgramGroupDesc,
                    1,
                    &optixProgramGroupOptions,
                    nullptr,
                    0,
                    &optixProgramGroups.emplace_back()
                ),
                m_device
            );
            programGroupIndexByName[hitGroupDesc.hitGroupName] = optixProgramGroups.size() - 1;
        }

        OptixPipeline optixPipeline = nullptr;
        OptixPipelineLinkOptions optixPipelineLinkOptions = {};
        optixPipelineLinkOptions.maxTraceDepth = desc.maxRecursion;

        SLANG_OPTIX_RETURN_ON_FAIL_REPORT(
            optixPipelineCreate(
                m_deviceContext,
                &optixPipelineCompileOptions,
                &optixPipelineLinkOptions,
                optixProgramGroups.data(),
                optixProgramGroups.size(),
                nullptr,
                0,
                &optixPipeline
            ),
            m_device
        );

        // Transfer every OptiX object to the pipeline before configuring its stack. If one of the
        // stack queries fails, normal RefPtr destruction releases the pipeline, program groups,
        // and modules instead of leaking the partially configured pipeline.
        RefPtr<PipelineImpl> pipeline = new PipelineImpl();
        pipeline->m_rootObjectLayout = program->m_rootObjectLayout;
        pipeline->m_modules = std::move(optixModules);
        pipeline->m_programGroups = std::move(optixProgramGroups);
        pipeline->m_programGroupIndexByName = std::move(programGroupIndexByName);
        pipeline->m_raygenEntryPointIndices = std::move(raygenEntryPointIndices);
        pipeline->m_pipeline = optixPipeline;

        // OptiX does not derive pipeline stack sizes from a linked call graph. Accumulate the
        // requirements of every program group and combine them with the application-provided
        // direct-call depth bounds. OptixStackSizes exposes one conservative direct-callable
        // requirement, so use that upper bound for each call-site category that is enabled.
        OptixStackSizes stackSizes = {};
        for (OptixProgramGroup programGroup : pipeline->m_programGroups)
        {
            SLANG_OPTIX_RETURN_ON_FAIL_REPORT(
                accumulateProgramGroupStackSizes(programGroup, optixPipeline, stackSizes),
                m_device
            );
        }

        OptixRayTracingPipelineDesc defaultOptixDesc = {};
        const OptixRayTracingPipelineDesc* optixDesc = findStructInChain<OptixRayTracingPipelineDesc>(desc.next);
        if (!optixDesc)
            optixDesc = &defaultOptixDesc;

        const unsigned int dssDCFromTraversal =
            optixDesc->maxDirectCallableDepthFromTraversal > 0 ? stackSizes.dssDC : 0;
        const unsigned int dssDCFromState = optixDesc->maxDirectCallableDepthFromState > 0 ? stackSizes.dssDC : 0;
        unsigned int directCallableStackSizeFromTraversal = 0;
        unsigned int directCallableStackSizeFromState = 0;
        unsigned int continuationStackSize = 0;
        SLANG_OPTIX_RETURN_ON_FAIL_REPORT(
            optixUtilComputeStackSizesDCSplit(
                &stackSizes,
                dssDCFromTraversal,
                dssDCFromState,
                desc.maxRecursion,
                0, // Continuation callable program groups are not currently supported.
                optixDesc->maxDirectCallableDepthFromTraversal,
                optixDesc->maxDirectCallableDepthFromState,
                &directCallableStackSizeFromTraversal,
                &directCallableStackSizeFromState,
                &continuationStackSize
            ),
            m_device
        );

        // The backend currently permits exactly one IAS level above a GAS and does not support
        // motion transforms, so every accepted traversable graph has a maximum depth of two.
        SLANG_OPTIX_RETURN_ON_FAIL_REPORT(
            optixPipelineSetStackSize(
                optixPipeline,
                directCallableStackSizeFromTraversal,
                directCallableStackSizeFromState,
                continuationStackSize,
                2
            ),
            m_device
        );

        // Report the pipeline creation time.
        if (shaderCompilationReporter)
        {
            shaderCompilationReporter->reportCreatePipeline(
                program,
                ShaderCompilationReporter::PipelineType::RayTracing,
                startTime,
                Timer::now(),
                false,
                0,
                nullptr
            );
        }

        returnRefPtr(outPipeline, pipeline);
        return SLANG_OK;
    }

    virtual Result createShaderBindingTable(
        ShaderTableImpl* shaderTable,
        Pipeline* pipeline,
        ShaderBindingTable** outShaderBindingTable
    ) override
    {
        PipelineImpl* pipelineImpl = checked_cast<PipelineImpl*>(pipeline);

        RefPtr<ShaderBindingTableImpl> shaderBindingTable = new ShaderBindingTableImpl();

        // Calculate record sizes (without alignment).
        size_t missRecordSize = max(sizeof(SbtRecord), size_t(shaderTable->m_missRecordOverwriteMaxSize));
        size_t hitGroupRecordSize = max(sizeof(SbtRecord), size_t(shaderTable->m_hitGroupRecordOverwriteMaxSize));
        size_t callableRecordSize = max(sizeof(SbtRecord), size_t(shaderTable->m_callableRecordOverwriteMaxSize));

        // Align all record sizes to OPTIX_SBT_RECORD_ALIGNMENT.
        missRecordSize = math::calcAligned2(missRecordSize, OPTIX_SBT_RECORD_ALIGNMENT);
        hitGroupRecordSize = math::calcAligned2(hitGroupRecordSize, OPTIX_SBT_RECORD_ALIGNMENT);
        callableRecordSize = math::calcAligned2(callableRecordSize, OPTIX_SBT_RECORD_ALIGNMENT);

        // Calculate the size required for the shader binding table.
        // Reserve space for a dummy miss record if there are no miss shaders.
        size_t tableSize = 0;

        // Raygen records
        for (uint32_t i = 0; i < shaderTable->m_rayGenShaderCount; i++)
        {
            uint32_t entryPointIndex = pipelineImpl->m_raygenEntryPointIndices[i];
            size_t paramsSize = pipelineImpl->m_rootObjectLayout->getEntryPoint(entryPointIndex).paramsSize;
            size_t paramsSizeAligned = math::calcAligned2(paramsSize, OPTIX_SBT_RECORD_ALIGNMENT);
            tableSize += sizeof(SbtRecord) + paramsSizeAligned;
        }

        // Miss records
        tableSize += max(shaderTable->m_missShaderCount, 1u) * missRecordSize;

        // Hit group records
        tableSize += shaderTable->m_hitGroupCount * hitGroupRecordSize;

        // Callable records
        tableSize += shaderTable->m_callableShaderCount * callableRecordSize;

        // Setup raygen infos for dispatch time
        uint64_t sbtOffset = 0;
        for (uint32_t i = 0; i < shaderTable->m_rayGenShaderCount; i++)
        {
            uint32_t entryPointIndex = pipelineImpl->m_raygenEntryPointIndices[i];
            size_t paramsSize = pipelineImpl->m_rootObjectLayout->getEntryPoint(entryPointIndex).paramsSize;
            size_t paramsSizeAligned = math::calcAligned2(paramsSize, OPTIX_SBT_RECORD_ALIGNMENT);
            shaderBindingTable->m_raygenInfos.push_back({entryPointIndex, sbtOffset, paramsSize, paramsSizeAligned});
            sbtOffset += sizeof(SbtRecord) + paramsSizeAligned;
        }

        auto hostBuffer = std::make_unique<uint8_t[]>(tableSize);
        std::memset(hostBuffer.get(), 0, tableSize);
        auto hostPtr = hostBuffer.get();

        SLANG_CUDA_RETURN_ON_FAIL_REPORT(cuMemAlloc(&shaderBindingTable->m_buffer, tableSize), m_device);
        CUdeviceptr deviceBuffer = shaderBindingTable->m_buffer;
        CUdeviceptr devicePtr = deviceBuffer;

        OptixShaderBindingTable& sbt = shaderBindingTable->m_sbt;

        auto writeTableEntry = [&](void* dest, const std::string& name, const ShaderRecordOverwrite* overwrite)
        {
            auto it = pipelineImpl->m_programGroupIndexByName.find(name);
            if (it != pipelineImpl->m_programGroupIndexByName.end())
            {
                SLANG_OPTIX_RETURN_ON_FAIL_REPORT(
                    optixSbtRecordPackHeader(pipelineImpl->m_programGroups[it->second], dest),
                    m_device
                );
            }
            if (overwrite && overwrite->size > 0)
            {
                memcpy((uint8_t*)dest + overwrite->offset, overwrite->data, overwrite->size);
            }
            return SLANG_OK;
        };

        // Raygen records
        if (shaderTable->m_rayGenShaderCount > 0)
        {
            sbt.raygenRecord = devicePtr;
            for (uint32_t i = 0; i < shaderTable->m_rayGenShaderCount; i++)
            {
                SLANG_RETURN_ON_FAIL(writeTableEntry(hostPtr, shaderTable->m_rayGenShaderEntryPointNames[i], nullptr));
                hostPtr += sizeof(SbtRecord) + shaderBindingTable->m_raygenInfos[i].paramsSizeAligned;
                devicePtr += sizeof(SbtRecord) + shaderBindingTable->m_raygenInfos[i].paramsSizeAligned;
            }
        }

        // Miss records
        if (shaderTable->m_missShaderCount > 0)
        {
            sbt.missRecordBase = devicePtr;
            sbt.missRecordStrideInBytes = missRecordSize;
            sbt.missRecordCount = shaderTable->m_missShaderCount;
            for (uint32_t i = 0; i < shaderTable->m_missShaderCount; i++)
            {
                SLANG_RETURN_ON_FAIL(writeTableEntry(
                    hostPtr,
                    shaderTable->m_missShaderEntryPointNames[i],
                    (i < shaderTable->m_missRecordOverwrites.size()) ? &shaderTable->m_missRecordOverwrites[i] : nullptr
                ));
                hostPtr += missRecordSize;
                devicePtr += missRecordSize;
            }
        }
        else
        {
            // OptiX validation complains if there are no miss records.
            // To avoid this, we create a dummy miss record.
            sbt.missRecordBase = devicePtr;
            sbt.missRecordStrideInBytes = missRecordSize;
            sbt.missRecordCount = 1;
            hostPtr += missRecordSize;
            devicePtr += missRecordSize;
        }

        // Hit group records
        if (shaderTable->m_hitGroupCount > 0)
        {
            sbt.hitgroupRecordBase = devicePtr;
            sbt.hitgroupRecordStrideInBytes = hitGroupRecordSize;
            sbt.hitgroupRecordCount = shaderTable->m_hitGroupCount;
            for (uint32_t i = 0; i < shaderTable->m_hitGroupCount; i++)
            {
                SLANG_RETURN_ON_FAIL(writeTableEntry(
                    hostPtr,
                    shaderTable->m_hitGroupNames[i],
                    (i < shaderTable->m_hitGroupRecordOverwrites.size()) ? &shaderTable->m_hitGroupRecordOverwrites[i]
                                                                         : nullptr
                ));
                hostPtr += hitGroupRecordSize;
                devicePtr += hitGroupRecordSize;
            }
        }

        // Callable records
        if (shaderTable->m_callableShaderCount > 0)
        {
            sbt.callablesRecordBase = devicePtr;
            sbt.callablesRecordStrideInBytes = callableRecordSize;
            sbt.callablesRecordCount = shaderTable->m_callableShaderCount;
            for (uint32_t i = 0; i < shaderTable->m_callableShaderCount; i++)
            {
                SLANG_RETURN_ON_FAIL(writeTableEntry(
                    hostPtr,
                    shaderTable->m_callableShaderEntryPointNames[i],
                    (i < shaderTable->m_callableRecordOverwrites.size()) ? &shaderTable->m_callableRecordOverwrites[i]
                                                                         : nullptr
                ));
                hostPtr += callableRecordSize;
                devicePtr += callableRecordSize;
            }
        }

        SLANG_CUDA_ASSERT_ON_FAIL(cuMemcpyHtoD(deviceBuffer, hostBuffer.get(), tableSize));

        returnRefPtr(outShaderBindingTable, shaderBindingTable);
        return SLANG_OK;
    }

    virtual Result getAccelerationStructureSizes(
        const AccelerationStructureBuildDesc& desc,
        AccelerationStructureSizes* outSizes
    ) override
    {
        AccelerationStructureBuildDescConverter converter;
        SLANG_RETURN_ON_FAIL(converter.convert(desc, m_device->m_debugCallback));
        OptixAccelBufferSizes sizes;
        SLANG_OPTIX_RETURN_ON_FAIL_REPORT(
            optixAccelComputeMemoryUsage(
                m_deviceContext,
                &converter.buildOptions,
                converter.buildInputs.data(),
                converter.buildInputs.size(),
                &sizes
            ),
            m_device
        );
        outSizes->accelerationStructureSize = sizes.outputSizeInBytes;
        outSizes->scratchSize = sizes.tempSizeInBytes;
        outSizes->updateScratchSize = sizes.tempUpdateSizeInBytes;
        return SLANG_OK;
    }

    virtual Result getMicromapSizes(const MicromapBuildDesc& desc, MicromapSizes* outSizes) override
    {
        if (desc.type != MicromapType::Opacity || !desc.dataBuffer || !desc.descriptorBuffer || !desc.histogram ||
            desc.histogramCount == 0 || is_set(desc.flags, MicromapBuildFlags::AllowCompaction))
            return SLANG_E_INVALID_ARG;
        std::vector<OptixOpacityMicromapHistogramEntry> histogram(desc.histogramCount);
        for (uint32_t i = 0; i < desc.histogramCount; ++i)
        {
            histogram[i].count = desc.histogram[i].count;
            histogram[i].subdivisionLevel = desc.histogram[i].subdivisionLevel;
            histogram[i].format = (OptixOpacityMicromapFormat)desc.histogram[i].format;
        }
        OptixOpacityMicromapArrayBuildInput input = {};
        input.flags = 0;
        if (is_set(desc.flags, MicromapBuildFlags::PreferFastTrace))
            input.flags |= OPTIX_OPACITY_MICROMAP_FLAG_PREFER_FAST_TRACE;
        if (is_set(desc.flags, MicromapBuildFlags::PreferFastBuild))
            input.flags |= OPTIX_OPACITY_MICROMAP_FLAG_PREFER_FAST_BUILD;
        input.inputBuffer = desc.dataBuffer.getDeviceAddress();
        input.perMicromapDescBuffer = desc.descriptorBuffer.getDeviceAddress();
        input.perMicromapDescStrideInBytes = desc.descriptorStride;
        input.numMicromapHistogramEntries = desc.histogramCount;
        input.micromapHistogramEntries = histogram.data();
        OptixMicromapBufferSizes sizes = {};
        SLANG_OPTIX_RETURN_ON_FAIL_REPORT(
            optixOpacityMicromapArrayComputeMemoryUsage(m_deviceContext, &input, &sizes),
            m_device
        );
        outSizes->micromapSize = sizes.outputSizeInBytes;
        outSizes->scratchSize = sizes.tempSizeInBytes;
        return SLANG_OK;
    }

    virtual Result getClusterOperationSizes(
        const ClusterOperationParams& params,
        ClusterOperationSizes* outSizes
    ) override
    {
#if OPTIX_VERSION < 90000
        SLANG_UNUSED(params);
        SLANG_UNUSED(outSizes);
        return SLANG_E_NOT_AVAILABLE;
#else
        if (!outSizes)
            return SLANG_E_INVALID_ARG;

        OptixClusterAccelBuildInput buildInput = {};
        SLANG_RETURN_ON_FAIL(translateClusterOperationParams(params, buildInput));
        OptixClusterAccelBuildMode buildMode = translateClusterOperationMode(params.mode);
        OptixAccelBufferSizes sizes = {};
        SLANG_OPTIX_RETURN_ON_FAIL_REPORT(
            optixClusterAccelComputeMemoryUsage(m_deviceContext, buildMode, &buildInput, &sizes),
            m_device
        );

        outSizes->resultSize = sizes.outputSizeInBytes;
        outSizes->scratchSize = sizes.tempSizeInBytes;
        return SLANG_OK;
#endif
    }

    Result cloneAccelerationStructure(CUstream stream, AccelerationStructureImpl* dst, AccelerationStructureImpl* src)
    {
        if (dst == src)
            return SLANG_OK;

        OptixRelocationInfo info = {};
        SLANG_OPTIX_RETURN_ON_FAIL_REPORT(optixAccelGetRelocationInfo(m_deviceContext, src->m_handle, &info), m_device);

        // Both allocations must fit the AS, but either can contain extra padding.
        const auto size = std::min(src->m_desc.size, dst->m_desc.size);
        SLANG_CUDA_RETURN_ON_FAIL_REPORT(cuMemcpyDtoDAsync(dst->m_buffer, src->m_buffer, size, stream), m_device);
        // Both structures live on the same device. Keep the original child traversables and micromaps.
        SLANG_OPTIX_RETURN_ON_FAIL_REPORT(
            optixAccelRelocate(m_deviceContext, stream, &info, nullptr, 0, dst->m_buffer, size, &dst->m_handle),
            m_device
        );
        return SLANG_OK;
    }

    virtual void buildAccelerationStructure(
        CUstream stream,
        const AccelerationStructureBuildDesc& desc,
        AccelerationStructureImpl* dst,
        AccelerationStructureImpl* src,
        BufferOffsetPair scratchBuffer,
        uint32_t propertyQueryCount,
        const AccelerationStructureQueryDesc* queryDescs
    ) override
    {
        AccelerationStructureBuildDescConverter converter;
        if (converter.convert(desc, m_device->m_debugCallback) != SLANG_OK)
            return;

        if (desc.mode == AccelerationStructureBuildMode::Update && src && src != dst)
        {
            // OptiX updates the structure already in the output buffer.
            if (SLANG_FAILED(cloneAccelerationStructure(stream, dst, src)))
                return;
        }

        short_vector<OptixAccelEmitDesc, 8> emittedProperties;
        for (uint32_t i = 0; i < propertyQueryCount; i++)
        {
            if (queryDescs[i].queryType == QueryType::AccelerationStructureCompactedSize)
            {
                PlainBufferProxyQueryPoolImpl* queryPool =
                    checked_cast<PlainBufferProxyQueryPoolImpl*>(queryDescs[i].queryPool);
                OptixAccelEmitDesc property = {};
                property.type = OPTIX_PROPERTY_TYPE_COMPACTED_SIZE;
                property.result = queryPool->m_buffer + queryDescs[i].firstQueryIndex * sizeof(uint64_t);
                emittedProperties.push_back(property);
            }
        }

        SLANG_OPTIX_ASSERT_ON_FAIL(optixAccelBuild(
            m_deviceContext,
            stream,
            &converter.buildOptions,
            converter.buildInputs.data(),
            converter.buildInputs.size(),
            scratchBuffer.getDeviceAddress(),
            checked_cast<BufferImpl*>(scratchBuffer.buffer)->m_desc.size - scratchBuffer.offset,
            dst->m_buffer,
            dst->m_desc.size,
            &dst->m_handle,
            emittedProperties.empty() ? nullptr : emittedProperties.data(),
            emittedProperties.size()
        ));
    }

    virtual void buildMicromap(
        CUstream stream,
        const MicromapBuildDesc& desc,
        MicromapImpl* dst,
        BufferOffsetPair scratchBuffer
    ) override
    {
        if (desc.type != MicromapType::Opacity || !desc.dataBuffer || !desc.descriptorBuffer || !desc.histogram ||
            desc.histogramCount == 0 || is_set(desc.flags, MicromapBuildFlags::AllowCompaction))
            return;
        std::vector<OptixOpacityMicromapHistogramEntry> histogram(desc.histogramCount);
        for (uint32_t i = 0; i < desc.histogramCount; ++i)
        {
            histogram[i].count = desc.histogram[i].count;
            histogram[i].subdivisionLevel = desc.histogram[i].subdivisionLevel;
            histogram[i].format = (OptixOpacityMicromapFormat)desc.histogram[i].format;
        }
        OptixOpacityMicromapArrayBuildInput input = {};
        input.flags = 0;
        if (is_set(desc.flags, MicromapBuildFlags::PreferFastTrace))
            input.flags |= OPTIX_OPACITY_MICROMAP_FLAG_PREFER_FAST_TRACE;
        if (is_set(desc.flags, MicromapBuildFlags::PreferFastBuild))
            input.flags |= OPTIX_OPACITY_MICROMAP_FLAG_PREFER_FAST_BUILD;
        input.inputBuffer = desc.dataBuffer.getDeviceAddress();
        input.perMicromapDescBuffer = desc.descriptorBuffer.getDeviceAddress();
        input.perMicromapDescStrideInBytes = desc.descriptorStride;
        input.numMicromapHistogramEntries = desc.histogramCount;
        input.micromapHistogramEntries = histogram.data();
        OptixMicromapBuffers buffers = {};
        buffers.output = dst->m_buffer;
        buffers.outputSizeInBytes = dst->m_desc.size;
        buffers.temp = scratchBuffer.getDeviceAddress();
        buffers.tempSizeInBytes = checked_cast<BufferImpl*>(scratchBuffer.buffer)->m_desc.size - scratchBuffer.offset;
        SLANG_OPTIX_ASSERT_ON_FAIL(optixOpacityMicromapArrayBuild(m_deviceContext, stream, &input, &buffers));
    }

    virtual void copyAccelerationStructure(
        CUstream stream,
        AccelerationStructureImpl* dst,
        AccelerationStructureImpl* src,
        AccelerationStructureCopyMode mode
    ) override
    {
        switch (mode)
        {
        case AccelerationStructureCopyMode::Clone:
            cloneAccelerationStructure(stream, dst, src);
            break;
        case AccelerationStructureCopyMode::Compact:
            SLANG_OPTIX_ASSERT_ON_FAIL(optixAccelCompact(
                m_deviceContext,
                stream,
                src->m_handle,
                dst->m_buffer,
                dst->m_desc.size,
                &dst->m_handle
            ));
            break;
        }
    }

    virtual void queryAccelerationStructureProperties(
        CUstream stream,
        uint32_t accelerationStructureCount,
        IAccelerationStructure** accelerationStructures,
        uint32_t queryCount,
        const AccelerationStructureQueryDesc* queryDescs
    ) override
    {
        for (uint32_t i = 0; i < queryCount; ++i)
        {
            if (queryDescs[i].queryType != QueryType::AccelerationStructureCompactedSize)
                continue;
            auto pool = checked_cast<PlainBufferProxyQueryPoolImpl*>(queryDescs[i].queryPool);
            for (uint32_t j = 0; j < accelerationStructureCount; ++j)
            {
                auto as = checked_cast<AccelerationStructureImpl*>(accelerationStructures[j]);
                OptixAccelEmitDesc property = {};
                property.type = OPTIX_PROPERTY_TYPE_COMPACTED_SIZE;
                property.result = pool->m_buffer + (size_t(queryDescs[i].firstQueryIndex) + j) * sizeof(uint64_t);
                SLANG_OPTIX_ASSERT_ON_FAIL(optixAccelEmitProperty(m_deviceContext, stream, as->m_handle, &property));
            }
        }
    }

    virtual void dispatchRays(
        CUstream stream,
        Pipeline* pipeline,
        BindingDataImpl* bindingData,
        ShaderBindingTable* shaderBindingTable,
        uint32_t rayGenShaderIndex,
        uint32_t width,
        uint32_t height,
        uint32_t depth
    ) override
    {
        PipelineImpl* pipelineImpl = checked_cast<PipelineImpl*>(pipeline);
        ShaderBindingTableImpl* shaderBindingTableImpl = checked_cast<ShaderBindingTableImpl*>(shaderBindingTable);
        OptixShaderBindingTable sbt = shaderBindingTableImpl->m_sbt;

        // Copy raygen entrypoint parameters to the shader binding table.
        SLANG_RHI_ASSERT(rayGenShaderIndex < shaderBindingTableImpl->m_raygenInfos.size());
        const ShaderBindingTableImpl::RaygenInfo& info = shaderBindingTableImpl->m_raygenInfos[rayGenShaderIndex];
        sbt.raygenRecord += info.sbtOffset;
        SLANG_RHI_ASSERT(info.entryPointIndex < bindingData->entryPointCount);
        SLANG_RHI_ASSERT(bindingData->entryPoints[info.entryPointIndex].size <= info.paramsSize);
        SLANG_CUDA_ASSERT_ON_FAIL(cuMemcpyHtoDAsync(
            sbt.raygenRecord + sizeof(SbtRecord),
            bindingData->entryPoints[info.entryPointIndex].data,
            bindingData->entryPoints[info.entryPointIndex].size,
            stream
        ));

        const auto& desc = m_device->m_preLaunchCallbackDesc;
        if (desc.callback)
            desc.callback(stream, desc.userData);

        SLANG_OPTIX_ASSERT_ON_FAIL(optixLaunch(
            pipelineImpl->m_pipeline,
            stream,
            bindingData->globalParams,
            bindingData->globalParamsSize,
            &sbt,
            width,
            height,
            depth
        ));
    }

    virtual bool getClusterAccelerationSupport() const override
    {
#if OPTIX_VERSION >= 90000
        unsigned int clusterAccelSupport = 0;
        if (optixDeviceContextGetProperty(
                m_deviceContext,
                OPTIX_DEVICE_PROPERTY_CLUSTER_ACCEL,
                &clusterAccelSupport,
                sizeof(clusterAccelSupport)
            ) == OPTIX_SUCCESS)
        {
            return clusterAccelSupport & OPTIX_DEVICE_PROPERTY_CLUSTER_ACCEL_FLAG_STANDARD;
        }
#endif
        return false;
    }

    virtual void executeClusterOperation(CUstream stream, const ClusterOperationDesc& desc) override
    {
#if OPTIX_VERSION < 90000
        SLANG_UNUSED(stream);
        SLANG_UNUSED(desc);
        return;
#else
        if (desc.params.maxArgCount == 0)
            return;

        OptixClusterAccelBuildInput buildInput = {};
        Result result = translateClusterOperationParams(desc.params, buildInput);
        SLANG_RHI_ASSERT(SLANG_SUCCEEDED(result));
        OptixClusterAccelBuildModeDesc mode = {};

        switch (desc.params.mode)
        {
        case ClusterOperationMode::ImplicitDestinations:
            mode.mode = OPTIX_CLUSTER_ACCEL_BUILD_MODE_IMPLICIT_DESTINATIONS;
            mode.implicitDest.outputBuffer = desc.resultBuffer.getDeviceAddress();
            mode.implicitDest.outputBufferSizeInBytes = desc.resultBuffer.getSize();
            mode.implicitDest.tempBuffer = desc.scratchBuffer.getDeviceAddress();
            mode.implicitDest.tempBufferSizeInBytes = desc.scratchBuffer.getSize();
            mode.implicitDest.outputHandlesBuffer = desc.addressesBuffer.getDeviceAddress();
            mode.implicitDest.outputHandlesStrideInBytes = desc.addressesBufferStride;
            mode.implicitDest.outputSizesBuffer = desc.sizesBuffer ? desc.sizesBuffer.getDeviceAddress() : 0;
            mode.implicitDest.outputSizesStrideInBytes = desc.sizesBufferStride;
            break;
        case ClusterOperationMode::ExplicitDestinations:
            mode.mode = OPTIX_CLUSTER_ACCEL_BUILD_MODE_EXPLICIT_DESTINATIONS;
            mode.explicitDest.tempBuffer = desc.scratchBuffer.getDeviceAddress();
            mode.explicitDest.tempBufferSizeInBytes = desc.scratchBuffer.getSize();
            mode.explicitDest.destAddressesBuffer = desc.addressesBuffer.getDeviceAddress();
            mode.explicitDest.destAddressesStrideInBytes = desc.addressesBufferStride;
            // TODO check this
            mode.explicitDest.outputHandlesBuffer = desc.addressesBuffer.getDeviceAddress();
            mode.explicitDest.outputHandlesStrideInBytes = desc.addressesBufferStride;
            mode.explicitDest.outputSizesBuffer = desc.sizesBuffer ? desc.sizesBuffer.getDeviceAddress() : 0;
            mode.explicitDest.outputSizesStrideInBytes = desc.sizesBufferStride;
            break;
        case ClusterOperationMode::GetSizes:
            mode.mode = OPTIX_CLUSTER_ACCEL_BUILD_MODE_GET_SIZES;
            mode.getSize.outputSizesBuffer = desc.sizesBuffer.getDeviceAddress();
            mode.getSize.outputSizesStrideInBytes = desc.sizesBufferStride;
            mode.getSize.tempBuffer = desc.scratchBuffer.getDeviceAddress();
            mode.getSize.tempBufferSizeInBytes = desc.scratchBuffer.getSize();
            break;
        default:
            SLANG_RHI_ASSERT_FAILURE("Unknown cluster build mode");
            break;
        }

        SLANG_OPTIX_ASSERT_ON_FAIL(optixClusterAccelBuild(
            m_deviceContext,
            stream,
            &mode,
            &buildInput,
            desc.argsBuffer.getDeviceAddress(),
            desc.argCountBuffer ? desc.argCountBuffer.getDeviceAddress() : 0,
            desc.argsBufferStride
        ));
#endif
    }

    virtual bool getCooperativeVectorSupport() const override
    {
#if OPTIX_VERSION >= 90000
        unsigned int coopVecSupport = 0;
        if (optixDeviceContextGetProperty(
                m_deviceContext,
                OPTIX_DEVICE_PROPERTY_COOP_VEC,
                &coopVecSupport,
                sizeof(coopVecSupport)
            ) == OPTIX_SUCCESS)
        {
            return coopVecSupport & OPTIX_DEVICE_PROPERTY_COOP_VEC_FLAG_STANDARD;
        }
#endif
        return false;
    }

    virtual Result getCooperativeVectorMatrixSize(
        uint32_t rowCount,
        uint32_t colCount,
        CooperativeVectorComponentType componentType,
        CooperativeVectorMatrixLayout layout,
        size_t rowColumnStride,
        size_t* outSize
    ) const override
    {
#if OPTIX_VERSION >= 90000
        // For non-optimal layouts (RowMajor/ColumnMajor), compute the size manually
        // to match the behavior of D3D12 and Vulkan backends. The OptiX API rounds
        // up to 64-byte boundaries which is inconsistent with other backends.
        if (layout == CooperativeVectorMatrixLayout::RowMajor || layout == CooperativeVectorMatrixLayout::ColumnMajor)
        {
            *outSize = computeCooperativeVectorMatrixSize(rowCount, colCount, componentType, layout, rowColumnStride);
            return SLANG_OK;
        }

        // For optimal layouts, use the OptiX API since the size is implementation-defined.
        SLANG_OPTIX_RETURN_ON_FAIL_REPORT(
            optixCoopVecMatrixComputeSize(
                m_deviceContext,
                rowCount,
                colCount,
                translateCoopVecElemType(componentType),
                translateCoopVecMatrixLayout(layout),
                rowColumnStride,
                outSize
            ),
            m_device
        );
        return SLANG_OK;
#endif
        return SLANG_E_NOT_AVAILABLE;
    }

    virtual Result convertCooperativeVectorMatrix(
        CUstream stream,
        CUdeviceptr dstBuffer,
        const CooperativeVectorMatrixDesc* dstDescs,
        CUdeviceptr srcBuffer,
        const CooperativeVectorMatrixDesc* srcDescs,
        uint32_t matrixCount
    ) const override
    {
#if OPTIX_VERSION >= 90000
        short_vector<OptixCoopVecMatrixDescription> optixDstLayers;
        short_vector<OptixCoopVecMatrixDescription> optixSrcLayers;
        for (uint32_t i = 0; i < matrixCount; ++i)
        {
            const CooperativeVectorMatrixDesc& dstDesc = dstDescs[i];
            OptixCoopVecMatrixDescription optixDstLayer = {};
            optixDstLayer.N = dstDesc.rowCount;
            optixDstLayer.K = dstDesc.colCount;
            optixDstLayer.offsetInBytes = dstDesc.offset;
            optixDstLayer.elementType = translateCoopVecElemType(dstDesc.componentType);
            optixDstLayer.layout = translateCoopVecMatrixLayout(dstDesc.layout);
            optixDstLayer.rowColumnStrideInBytes = dstDesc.rowColumnStride;
            optixDstLayer.sizeInBytes = dstDesc.size;
            optixDstLayers.push_back(optixDstLayer);

            const CooperativeVectorMatrixDesc& srcDesc = srcDescs[i];
            OptixCoopVecMatrixDescription optixSrcLayer = {};
            optixSrcLayer.N = srcDesc.rowCount;
            optixSrcLayer.K = srcDesc.colCount;
            optixSrcLayer.offsetInBytes = srcDesc.offset;
            optixSrcLayer.elementType = translateCoopVecElemType(srcDesc.componentType);
            optixSrcLayer.layout = translateCoopVecMatrixLayout(srcDesc.layout);
            optixSrcLayer.rowColumnStrideInBytes = srcDesc.rowColumnStride;
            optixSrcLayer.sizeInBytes = srcDesc.size;
            optixSrcLayers.push_back(optixSrcLayer);
        }

        OptixNetworkDescription optixDstNetwork = {};
        optixDstNetwork.layers = optixDstLayers.data();
        optixDstNetwork.numLayers = matrixCount;

        OptixNetworkDescription optixSrcNetwork = {};
        optixSrcNetwork.layers = optixSrcLayers.data();
        optixSrcNetwork.numLayers = matrixCount;

        SLANG_OPTIX_RETURN_ON_FAIL_REPORT(
            optixCoopVecMatrixConvert(
                m_deviceContext,
                stream,
                1,
                &optixSrcNetwork,
                srcBuffer,
                0,
                &optixDstNetwork,
                dstBuffer,
                0
            ),
            m_device
        );

        return SLANG_OK;
#endif
        return SLANG_E_NOT_AVAILABLE;
    }
};

Result createContext(const ContextDesc& desc, Context** outContext)
{
    RefPtr<ContextImpl> context = new ContextImpl();
    context->m_device = desc.device;

    if (desc.existingOptixDeviceContext)
    {
        context->m_deviceContext = static_cast<OptixDeviceContext>(desc.existingOptixDeviceContext);
        context->m_ownsDeviceContext = false;
    }
    else
    {
        static auto logCallback = [](unsigned int level, const char* tag, const char* message, void* userData)
        {
            ContextImpl* context_ = static_cast<ContextImpl*>(userData);
            DebugMessageType type;
            switch (level)
            {
            case 1: // fatal
                type = DebugMessageType::Error;
                break;
            case 2: // error
                type = DebugMessageType::Error;
                break;
            case 3: // warning
                type = DebugMessageType::Warning;
                break;
            case 4: // print
                type = DebugMessageType::Info;
                break;
            default:
                return;
            }

            char msg[4096];
            int msgSize = snprintf(msg, sizeof(msg), "[%s]: %s", tag, message);
            if (msgSize < 0)
                return;
            else if (msgSize >= int(sizeof(msg)))
                msg[sizeof(msg) - 1] = 0;

            context_->m_device->handleMessage(type, DebugMessageSource::Driver, msg);
        };

        OptixDeviceContextOptions options = {};
        options.logCallbackFunction = logCallback;
        options.logCallbackLevel = 4;
        options.logCallbackData = context;
        options.validationMode = desc.enableRayTracingValidation ? OPTIX_DEVICE_CONTEXT_VALIDATION_MODE_ALL
                                                                 : OPTIX_DEVICE_CONTEXT_VALIDATION_MODE_OFF;

        SLANG_OPTIX_RETURN_ON_FAIL_REPORT(
            optixDeviceContextCreate(desc.device->m_ctx.context, &options, &context->m_deviceContext),
            desc.device
        );
        context->m_ownsDeviceContext = true;
    }

    returnRefPtr(outContext, context);
    return SLANG_OK;
}

bool initialize(IDebugCallback* debugCallback)
{
    OptixResult result = optixInit();
    if (result != OPTIX_SUCCESS)
    {
        if (debugCallback)
        {
            std::string msg = string::format(
                "Failed to initialize OptiX %d.%d: %s (%s)",
                OPTIX_VERSION / 10000,
                (OPTIX_VERSION % 10000) / 100,
                optixGetErrorString(result),
                optixGetErrorName(result)
            );
            debugCallback->handleMessage(DebugMessageType::Warning, DebugMessageSource::Layer, msg.data());
        }
    }
    return result == OPTIX_SUCCESS;
}

} // namespace rhi::cuda::optix::VERSION_TAG

// Denoiser API

namespace rhi::optix_denoiser::VERSION_TAG {

// To ensure our enums and structs match OptiX's, we use static_asserts.

/// Check enum value
#define CHECK_ENUM(x) static_assert((int)x == (int)::x)
/// Check struct size (this does not fully check struct field offsets, but is a good proxy)
#define CHECK_STRUCT(x) static_assert(sizeof(x) == sizeof(::x))

// OptixResult
CHECK_ENUM(OPTIX_SUCCESS);
CHECK_ENUM(OPTIX_ERROR_INVALID_VALUE);
CHECK_ENUM(OPTIX_ERROR_HOST_OUT_OF_MEMORY);
CHECK_ENUM(OPTIX_ERROR_INVALID_OPERATION);
CHECK_ENUM(OPTIX_ERROR_FILE_IO_ERROR);
CHECK_ENUM(OPTIX_ERROR_INVALID_FILE_FORMAT);
CHECK_ENUM(OPTIX_ERROR_DISK_CACHE_INVALID_PATH);
CHECK_ENUM(OPTIX_ERROR_DISK_CACHE_PERMISSION_ERROR);
CHECK_ENUM(OPTIX_ERROR_DISK_CACHE_DATABASE_ERROR);
CHECK_ENUM(OPTIX_ERROR_DISK_CACHE_INVALID_DATA);
CHECK_ENUM(OPTIX_ERROR_LAUNCH_FAILURE);
CHECK_ENUM(OPTIX_ERROR_INVALID_DEVICE_CONTEXT);
CHECK_ENUM(OPTIX_ERROR_CUDA_NOT_INITIALIZED);
CHECK_ENUM(OPTIX_ERROR_VALIDATION_FAILURE);
CHECK_ENUM(OPTIX_ERROR_INVALID_INPUT);
CHECK_ENUM(OPTIX_ERROR_INVALID_LAUNCH_PARAMETER);
CHECK_ENUM(OPTIX_ERROR_INVALID_PAYLOAD_ACCESS);
CHECK_ENUM(OPTIX_ERROR_INVALID_ATTRIBUTE_ACCESS);
CHECK_ENUM(OPTIX_ERROR_INVALID_FUNCTION_USE);
CHECK_ENUM(OPTIX_ERROR_INVALID_FUNCTION_ARGUMENTS);
CHECK_ENUM(OPTIX_ERROR_PIPELINE_OUT_OF_CONSTANT_MEMORY);
CHECK_ENUM(OPTIX_ERROR_PIPELINE_LINK_ERROR);
CHECK_ENUM(OPTIX_ERROR_ILLEGAL_DURING_TASK_EXECUTE);
CHECK_ENUM(OPTIX_ERROR_INTERNAL_COMPILER_ERROR);
CHECK_ENUM(OPTIX_ERROR_DENOISER_MODEL_NOT_SET);
CHECK_ENUM(OPTIX_ERROR_DENOISER_NOT_INITIALIZED);
CHECK_ENUM(OPTIX_ERROR_NOT_COMPATIBLE);
CHECK_ENUM(OPTIX_ERROR_PAYLOAD_TYPE_MISMATCH);
CHECK_ENUM(OPTIX_ERROR_PAYLOAD_TYPE_RESOLUTION_FAILED);
CHECK_ENUM(OPTIX_ERROR_PAYLOAD_TYPE_ID_INVALID);
CHECK_ENUM(OPTIX_ERROR_NOT_SUPPORTED);
CHECK_ENUM(OPTIX_ERROR_UNSUPPORTED_ABI_VERSION);
CHECK_ENUM(OPTIX_ERROR_FUNCTION_TABLE_SIZE_MISMATCH);
CHECK_ENUM(OPTIX_ERROR_INVALID_ENTRY_FUNCTION_OPTIONS);
CHECK_ENUM(OPTIX_ERROR_LIBRARY_NOT_FOUND);
CHECK_ENUM(OPTIX_ERROR_ENTRY_SYMBOL_NOT_FOUND);
CHECK_ENUM(OPTIX_ERROR_LIBRARY_UNLOAD_FAILURE);
CHECK_ENUM(OPTIX_ERROR_DEVICE_OUT_OF_MEMORY);
#if OPTIX_VERSION >= 90000
CHECK_ENUM(OPTIX_ERROR_INVALID_POINTER);
#endif
CHECK_ENUM(OPTIX_ERROR_CUDA_ERROR);
CHECK_ENUM(OPTIX_ERROR_INTERNAL_ERROR);
CHECK_ENUM(OPTIX_ERROR_UNKNOWN);

// OptixDeviceContextValidationMode
CHECK_ENUM(OPTIX_DEVICE_CONTEXT_VALIDATION_MODE_OFF);
CHECK_ENUM(OPTIX_DEVICE_CONTEXT_VALIDATION_MODE_ALL);

// OptixPixelFormat
CHECK_ENUM(OPTIX_PIXEL_FORMAT_HALF1);
CHECK_ENUM(OPTIX_PIXEL_FORMAT_HALF2);
CHECK_ENUM(OPTIX_PIXEL_FORMAT_HALF3);
CHECK_ENUM(OPTIX_PIXEL_FORMAT_HALF4);
CHECK_ENUM(OPTIX_PIXEL_FORMAT_FLOAT1);
CHECK_ENUM(OPTIX_PIXEL_FORMAT_FLOAT2);
CHECK_ENUM(OPTIX_PIXEL_FORMAT_FLOAT3);
CHECK_ENUM(OPTIX_PIXEL_FORMAT_FLOAT4);
CHECK_ENUM(OPTIX_PIXEL_FORMAT_UCHAR3);
CHECK_ENUM(OPTIX_PIXEL_FORMAT_UCHAR4);
CHECK_ENUM(OPTIX_PIXEL_FORMAT_INTERNAL_GUIDE_LAYER);

// OptixDenoiserModelKind
CHECK_ENUM(OPTIX_DENOISER_MODEL_KIND_AOV);
CHECK_ENUM(OPTIX_DENOISER_MODEL_KIND_TEMPORAL_AOV);
CHECK_ENUM(OPTIX_DENOISER_MODEL_KIND_UPSCALE2X);
CHECK_ENUM(OPTIX_DENOISER_MODEL_KIND_TEMPORAL_UPSCALE2X);
CHECK_ENUM(OPTIX_DENOISER_MODEL_KIND_LDR);
CHECK_ENUM(OPTIX_DENOISER_MODEL_KIND_HDR);
CHECK_ENUM(OPTIX_DENOISER_MODEL_KIND_TEMPORAL);

// OptixDenoiserAlphaMode
CHECK_ENUM(OPTIX_DENOISER_ALPHA_MODE_COPY);
CHECK_ENUM(OPTIX_DENOISER_ALPHA_MODE_DENOISE);

// OptixDenoiserAOVType
CHECK_ENUM(OPTIX_DENOISER_AOV_TYPE_NONE);
CHECK_ENUM(OPTIX_DENOISER_AOV_TYPE_BEAUTY);
CHECK_ENUM(OPTIX_DENOISER_AOV_TYPE_SPECULAR);
CHECK_ENUM(OPTIX_DENOISER_AOV_TYPE_REFLECTION);
CHECK_ENUM(OPTIX_DENOISER_AOV_TYPE_REFRACTION);
CHECK_ENUM(OPTIX_DENOISER_AOV_TYPE_DIFFUSE);

// Structs
CHECK_STRUCT(OptixDeviceContextOptions);
CHECK_STRUCT(OptixImage2D);
CHECK_STRUCT(OptixDenoiserOptions);
CHECK_STRUCT(OptixDenoiserGuideLayer);
CHECK_STRUCT(OptixDenoiserLayer);
CHECK_STRUCT(OptixDenoiserParams);
CHECK_STRUCT(OptixDenoiserSizes);

struct OptixDenoiserAPIImpl : public IOptixDenoiserAPI, public ComObject
{
    SLANG_COM_OBJECT_IUNKNOWN_ALL

    IOptixDenoiserAPI* getInterface(const Guid& guid)
    {
        if (guid == ISlangUnknown::getTypeGuid() || guid == IOptixDenoiserAPI::getTypeGuid())
            return static_cast<IOptixDenoiserAPI*>(this);
        return nullptr;
    }

    Result init()
    {
        if (!rhiCudaDriverApiInit())
        {
            return SLANG_FAIL;
        }
        return SLANG_OK;
    }

    virtual ~OptixDenoiserAPIImpl() override { rhiCudaDriverApiShutdown(); }

    virtual SLANG_NO_THROW const char* SLANG_MCALL optixGetErrorName(OptixResult result) override
    {
        return ::optixGetErrorName((::OptixResult)result);
    }

    virtual SLANG_NO_THROW const char* SLANG_MCALL optixGetErrorString(OptixResult result) override
    {
        return ::optixGetErrorString((::OptixResult)result);
    }

    virtual SLANG_NO_THROW OptixResult SLANG_MCALL optixDeviceContextCreate(
        CUcontext fromContext,
        const OptixDeviceContextOptions* options,
        OptixDeviceContext* context
    ) override
    {
        return (OptixResult)::optixDeviceContextCreate(
            fromContext,
            (const ::OptixDeviceContextOptions*)options,
            (::OptixDeviceContext*)context
        );
    }

    virtual SLANG_NO_THROW OptixResult SLANG_MCALL optixDeviceContextDestroy(OptixDeviceContext context) override
    {
        return (OptixResult)::optixDeviceContextDestroy((::OptixDeviceContext)context);
    }

    virtual SLANG_NO_THROW OptixResult SLANG_MCALL optixDenoiserCreate(
        OptixDeviceContext context,
        OptixDenoiserModelKind modelKind,
        const OptixDenoiserOptions* options,
        OptixDenoiser* returnHandle
    ) override
    {
        return (OptixResult)::optixDenoiserCreate(
            (::OptixDeviceContext)context,
            (::OptixDenoiserModelKind)modelKind,
            (const ::OptixDenoiserOptions*)options,
            (::OptixDenoiser*)returnHandle
        );
    }

    virtual SLANG_NO_THROW OptixResult SLANG_MCALL optixDenoiserCreateWithUserModel(
        OptixDeviceContext context,
        const void* data,
        size_t dataSizeInBytes,
        OptixDenoiser* returnHandle
    ) override
    {
        return (OptixResult)::optixDenoiserCreateWithUserModel(
            (::OptixDeviceContext)context,
            data,
            dataSizeInBytes,
            (::OptixDenoiser*)returnHandle
        );
    }

    virtual SLANG_NO_THROW OptixResult SLANG_MCALL optixDenoiserDestroy(OptixDenoiser handle) override
    {
        return (OptixResult)::optixDenoiserDestroy((::OptixDenoiser)handle);
    }

    virtual SLANG_NO_THROW OptixResult SLANG_MCALL optixDenoiserComputeMemoryResources(
        const OptixDenoiser handle,
        unsigned int maximumInputWidth,
        unsigned int maximumInputHeight,
        OptixDenoiserSizes* returnSizes
    ) override
    {
        return (OptixResult)::optixDenoiserComputeMemoryResources(
            (::OptixDenoiser)handle,
            maximumInputWidth,
            maximumInputHeight,
            (::OptixDenoiserSizes*)returnSizes
        );
    }

    virtual SLANG_NO_THROW OptixResult SLANG_MCALL optixDenoiserSetup(
        OptixDenoiser denoiser,
        CUstream stream,
        unsigned int inputWidth,
        unsigned int inputHeight,
        CUdeviceptr denoiserState,
        size_t denoiserStateSizeInBytes,
        CUdeviceptr scratch,
        size_t scratchSizeInBytes
    ) override
    {
        return (OptixResult)::optixDenoiserSetup(
            (::OptixDenoiser)denoiser,
            stream,
            inputWidth,
            inputHeight,
            denoiserState,
            denoiserStateSizeInBytes,
            scratch,
            scratchSizeInBytes
        );
    }

    virtual SLANG_NO_THROW OptixResult SLANG_MCALL optixDenoiserInvoke(
        OptixDenoiser handle,
        CUstream stream,
        const OptixDenoiserParams* params,
        CUdeviceptr denoiserData,
        size_t denoiserDataSize,
        const OptixDenoiserGuideLayer* guideLayer,
        const OptixDenoiserLayer* layers,
        unsigned int numLayers,
        unsigned int inputOffsetX,
        unsigned int inputOffsetY,
        CUdeviceptr scratch,
        size_t scratchSizeInBytes
    ) override
    {
        return (OptixResult)::optixDenoiserInvoke(
            (::OptixDenoiser)handle,
            stream,
            (const ::OptixDenoiserParams*)params,
            denoiserData,
            denoiserDataSize,
            (const ::OptixDenoiserGuideLayer*)guideLayer,
            (const ::OptixDenoiserLayer*)layers,
            numLayers,
            inputOffsetX,
            inputOffsetY,
            scratch,
            scratchSizeInBytes
        );
    }

    virtual SLANG_NO_THROW OptixResult SLANG_MCALL optixDenoiserComputeIntensity(
        OptixDenoiser handle,
        CUstream stream,
        const OptixImage2D* inputImage,
        CUdeviceptr outputIntensity,
        CUdeviceptr scratch,
        size_t scratchSizeInBytes
    ) override
    {
        return (OptixResult)::optixDenoiserComputeIntensity(
            (::OptixDenoiser)handle,
            stream,
            (const ::OptixImage2D*)inputImage,
            outputIntensity,
            scratch,
            scratchSizeInBytes
        );
    }

    virtual SLANG_NO_THROW OptixResult SLANG_MCALL optixDenoiserComputeAverageColor(
        OptixDenoiser handle,
        CUstream stream,
        const OptixImage2D* inputImage,
        CUdeviceptr outputAverageColor,
        CUdeviceptr scratch,
        size_t scratchSizeInBytes
    ) override
    {
        return (OptixResult)::optixDenoiserComputeAverageColor(
            (::OptixDenoiser)handle,
            stream,
            (const ::OptixImage2D*)inputImage,
            outputAverageColor,
            scratch,
            scratchSizeInBytes
        );
    }
};

Result createOptixDenoiserAPI(IOptixDenoiserAPI** outAPI)
{
    RefPtr<OptixDenoiserAPIImpl> api = new OptixDenoiserAPIImpl();
    SLANG_RETURN_ON_FAIL(api->init());
    returnComPtr(outAPI, api);
    return SLANG_OK;
}

} // namespace rhi::optix_denoiser::VERSION_TAG
