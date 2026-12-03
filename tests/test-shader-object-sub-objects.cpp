#include "testing.h"
#include "core/smart-pointer.h"

using namespace rhi;
using namespace rhi::testing;

// Sub-objects of structured buffer fields are only needed when an application builds the
// buffer contents through `getObject()`. They are created on demand instead of with the root
// object, which is created on every `bindPipeline`.

// `buffers[3][2]` and `result` in test-shader-object-sub-objects.slang are structured buffers,
// `params` is a constant buffer.
// WGSL does not support arrays of resources.
GPU_TEST_CASE("shader-object-structured-buffer-sub-objects", ALL & ~WGPU)
{
    ComPtr<IShaderProgram> program;
    REQUIRE_CALL(loadAndLinkProgram(device, "test-shader-object-sub-objects", "computeMain", program.writeRef()));

    ComPtr<IShaderObject> rootObject;
    REQUIRE_CALL(device->createRootShaderObject(program, rootObject.writeRef()));

    ShaderCursor root(rootObject);
    std::vector<ShaderCursor> slots = {root["result"]};
    for (uint32_t i = 0; i < 3; ++i)
        for (uint32_t j = 0; j < 2; ++j)
            slots.push_back(root["buffers"][i][j]);

    // The D3D12 layout has no sub-object range for structured buffers, so getObject() returns null.
    if (device->getDeviceType() == DeviceType::D3D12)
    {
        for (const ShaderCursor& slot : slots)
        {
            ComPtr<IShaderObject> object;
            REQUIRE_CALL(rootObject->getObject(slot.m_offset, object.writeRef()));
            CHECK(object == nullptr);
        }
        return;
    }

#if SLANG_RHI_DEBUG
    // The first getObject() on a slot can create objects even when the sub-object already exists,
    // e.g. the debug layer's wrapper. Measure that on the constant buffer, whose sub-object is
    // always created with the root object. The object counter is only available in debug builds.
    uint64_t wrapperObjectCount = 0;
    {
        const uint64_t objectsBefore = RefObject::getObjectCount();
        ComPtr<IShaderObject> params;
        REQUIRE_CALL(rootObject->getObject(root["params"].m_offset, params.writeRef()));
        REQUIRE(params != nullptr);
        wrapperObjectCount = RefObject::getObjectCount() - objectsBefore;
    }
#endif

    std::vector<ComPtr<IShaderObject>> objects;
    for (const ShaderCursor& slot : slots)
    {
#if SLANG_RHI_DEBUG
        // The first getObject() must create the sub-object itself, which shows it was not
        // created with the root object.
        const uint64_t objectsBefore = RefObject::getObjectCount();
#endif
        ComPtr<IShaderObject> first;
        REQUIRE_CALL(rootObject->getObject(slot.m_offset, first.writeRef()));
#if SLANG_RHI_DEBUG
        const uint64_t objectsAfterFirst = RefObject::getObjectCount();
        CHECK(objectsAfterFirst - objectsBefore > wrapperObjectCount);
#endif

        // Later calls return the same sub-object without creating another one.
        ComPtr<IShaderObject> second;
        REQUIRE_CALL(rootObject->getObject(slot.m_offset, second.writeRef()));
#if SLANG_RHI_DEBUG
        CHECK(RefObject::getObjectCount() == objectsAfterFirst);
#endif

        REQUIRE(first != nullptr);
        CHECK(first == second);
        objects.push_back(first);
    }

    // Each structured buffer, including each array element, has its own sub-object.
    for (size_t i = 0; i < objects.size(); ++i)
        for (size_t j = i + 1; j < objects.size(); ++j)
            CHECK(objects[i] != objects[j]);
}
