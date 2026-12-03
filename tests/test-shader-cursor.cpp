#include "testing.h"

using namespace rhi;
using namespace rhi::testing;

// ShaderCursor caches type information so that repeatedly indexing the same cursor does not
// query Slang reflection every time. These checks compare a reused cursor against cursors
// that are created fresh for each access, and against offsets implied by the layout.

// WGSL does not support arrays of resources.
GPU_TEST_CASE("shader-cursor-element-access", ALL & ~WGPU)
{
    ComPtr<IShaderProgram> program;
    REQUIRE_CALL(loadAndLinkProgram(device, "test-shader-cursor", "computeMain", program.writeRef()));
    ComPtr<IShaderObject> rootObject;
    REQUIRE_CALL(device->createRootShaderObject(program, rootObject.writeRef()));
    ShaderCursor root(rootObject);

    SUBCASE("array of uniforms")
    {
        ShaderCursor values = root["values"];
        REQUIRE(values.isValid());
        ShaderOffset first = values[0].m_offset;
        for (uint32_t i = 0; i < 4; ++i)
        {
            ShaderCursor reused = values[i];
            ShaderCursor fresh = root["values"][i];
            CHECK(reused.m_offset == fresh.m_offset);
            CHECK(reused.m_typeLayout == fresh.m_typeLayout);
            CHECK(reused.m_offset.uniformOffset == first.uniformOffset + 16 * i);
            // Vector components of the element.
            CHECK(reused[2].m_offset.uniformOffset == reused.m_offset.uniformOffset + 8);
        }
    }

    SUBCASE("2D resource array")
    {
        ShaderCursor buffers = root["buffers"];
        REQUIRE(buffers.isValid());
        for (uint32_t i = 0; i < 3; ++i)
        {
            ShaderCursor row = buffers[i];
            for (uint32_t j = 0; j < 2; ++j)
            {
                ShaderCursor reused = row[j];
                ShaderCursor fresh = root["buffers"][i][j];
                CHECK(reused.m_offset == fresh.m_offset);
                CHECK(reused.m_offset.bindingRangeIndex == buffers.m_offset.bindingRangeIndex);
                CHECK(reused.m_offset.bindingArrayIndex == i * 2 + j);
            }
        }
    }

    SUBCASE("array of structs")
    {
        ShaderCursor structs = root["structs"];
        REQUIRE(structs.isValid());
        for (uint32_t i = 0; i < 3; ++i)
        {
            ShaderCursor element = structs[i];
            CHECK(element["t"].m_offset == root["structs"][i]["t"].m_offset);
            CHECK(element["v"].m_offset == root["structs"][i]["v"].m_offset);
            CHECK(element["t"].m_offset.bindingArrayIndex == i);
        }
    }

    SUBCASE("matrix rows")
    {
        ShaderCursor m = root["m"];
        REQUIRE(m.isValid());
        for (uint32_t i = 0; i < 4; ++i)
            CHECK(m[i].m_offset == root["m"][i].m_offset);
        // Note: matrix rows currently all get the same uniform offset, because Slang reports a
        // uniform element stride of 0 for matrix types. That is a separate, pre-existing issue.
    }

    SUBCASE("cache follows type layout changes")
    {
        // Fill the cache for `values`, then point the same cursor at `buffers`.
        ShaderCursor cursor = root["values"];
        CHECK(cursor[1].isValid());
        ShaderCursor buffers = root["buffers"];
        cursor.m_typeLayout = buffers.m_typeLayout;
        cursor.m_offset = buffers.m_offset;
        CHECK(cursor[2][1].m_offset == root["buffers"][2][1].m_offset);
        CHECK(cursor[2][1].m_offset.bindingArrayIndex == 5);

        // Copies carry the cache, and assigning a different cursor replaces it.
        ShaderCursor copy = cursor;
        CHECK(copy[1][0].m_offset == root["buffers"][1][0].m_offset);
        copy = root["structs"];
        CHECK(copy[2]["v"].m_offset == root["structs"][2]["v"].m_offset);
    }
}
