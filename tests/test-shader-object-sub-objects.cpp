#include "testing.h"
#include "core/smart-pointer.h"

using namespace rhi;
using namespace rhi::testing;

// Sub-objects of structured buffer fields are only needed when an application builds the
// buffer contents through `getObject()`. They are created on demand instead of with the root
// object, which is created on every `bindPipeline`.

// Uses the parameters of test-shader-cursor.slang: `buffers[3][2]` and `result` are
// structured buffers. WGSL does not support arrays of resources.
GPU_TEST_CASE("shader-object-structured-buffer-sub-objects", ALL & ~WGPU)
{
    ComPtr<IShaderProgram> program;
    REQUIRE_CALL(loadAndLinkProgram(device, "test-shader-cursor", "computeMain", program.writeRef()));

#if SLANG_RHI_DEBUG
    // Creating the root object must not create one object per structured buffer (7 here).
    // The object counter is only available in debug builds.
    const uint64_t objectsBefore = RefObject::getObjectCount();
#endif
    ComPtr<IShaderObject> rootObject;
    REQUIRE_CALL(device->createRootShaderObject(program, rootObject.writeRef()));
#if SLANG_RHI_DEBUG
    const uint64_t createdObjects = RefObject::getObjectCount() - objectsBefore;
    MESSAGE("objects created with the root object: ", createdObjects);
    CHECK(createdObjects < 7);
#endif

    ShaderCursor root(rootObject);

    // getObject() creates the sub-object on first access and returns the same one afterwards.
    ShaderCursor result = root["result"];
    ComPtr<IShaderObject> first;
    ComPtr<IShaderObject> second;
    REQUIRE_CALL(rootObject->getObject(result.m_offset, first.writeRef()));
    REQUIRE_CALL(rootObject->getObject(result.m_offset, second.writeRef()));
    if (!first)
    {
        // Some backends' layouts (D3D12 here) have no sub-object range for global structured
        // buffers; getObject() then returns null instead of crashing.
        MESSAGE("no structured buffer sub-objects for this layout");
        CHECK(second == nullptr);
        return;
    }
    CHECK(first == second);

    // Each element of a structured buffer array gets its own sub-object.
    ComPtr<IShaderObject> element00;
    ComPtr<IShaderObject> element21;
    REQUIRE_CALL(rootObject->getObject(root["buffers"][0][0].m_offset, element00.writeRef()));
    REQUIRE_CALL(rootObject->getObject(root["buffers"][2][1].m_offset, element21.writeRef()));
    CHECK(element00 != nullptr);
    CHECK(element21 != nullptr);
    CHECK(element00 != element21);
    CHECK(element00 != first);
}
