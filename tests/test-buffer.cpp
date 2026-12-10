#include "testing.h"

#include "rhi-shared.h"

#include <cstring>
#include <vector>

using namespace rhi;
using namespace rhi::testing;

GPU_TEST_CASE("buffer-init-data-staging-lifetime", Vulkan)
{
    auto queue = device->getQueue(QueueType::Graphics);
    REQUIRE_CALL(queue->waitOnHost());

    StagingHeap& heap = getUnderlyingDevice(device)->m_uploadHeap;
    CHECK_EQ(heap.getUsed(), 0);

    std::vector<uint32_t> data(1024);
    for (size_t i = 0; i < data.size(); ++i)
        data[i] = uint32_t(i * 1664525u + 1013904223u);

    BufferDesc desc = {};
    desc.size = data.size() * sizeof(uint32_t);
    desc.memoryType = MemoryType::DeviceLocal;
    desc.usage = BufferUsage::CopySource;

    ComPtr<IBuffer> buffer;
    REQUIRE_CALL(device->createBuffer(desc, data.data(), buffer.writeRef()));

    // Waiting on the queue also submits and retires deferred initialization work,
    // which must release the shared staging allocation.
    REQUIRE_CALL(queue->waitOnHost());
    CHECK_EQ(heap.getUsed(), 0);

    ComPtr<ISlangBlob> blob;
    REQUIRE_CALL(device->readBuffer(buffer, 0, desc.size, blob.writeRef()));
    CHECK_EQ(memcmp(blob->getBufferPointer(), data.data(), desc.size), 0);

    // Releasing the destination immediately must not destroy its native buffer
    // while the internal initialization copy is still in flight.
    buffer.setNull();
    REQUIRE_CALL(device->createBuffer(desc, data.data(), buffer.writeRef()));
    buffer.setNull();
    REQUIRE_CALL(queue->waitOnHost());
    CHECK_EQ(heap.getUsed(), 0);
}

// Resource init data is recorded as deferred work on the graphics queue. It must be submitted
// before anything that can observe it, without the application submitting explicitly.
GPU_TEST_CASE("resource-init-data-visible-without-submit", D3D12 | Vulkan)
{
    auto queue = device->getQueue(QueueType::Graphics);

    std::vector<uint32_t> data(256);
    for (size_t i = 0; i < data.size(); ++i)
        data[i] = uint32_t(i * 2654435761u + 7u);
    const Size dataSize = data.size() * sizeof(uint32_t);

    BufferDesc bufferDesc = {};
    bufferDesc.size = dataSize;
    bufferDesc.memoryType = MemoryType::DeviceLocal;
    bufferDesc.usage = BufferUsage::CopySource | BufferUsage::CopyDestination;

    // readBuffer (both overloads) right after creation.
    {
        ComPtr<IBuffer> buffer;
        REQUIRE_CALL(device->createBuffer(bufferDesc, data.data(), buffer.writeRef()));
        std::vector<uint32_t> result(data.size());
        REQUIRE_CALL(device->readBuffer(buffer, 0, dataSize, result.data()));
        CHECK_EQ(memcmp(result.data(), data.data(), dataSize), 0);

        ComPtr<IBuffer> buffer2;
        REQUIRE_CALL(device->createBuffer(bufferDesc, data.data(), buffer2.writeRef()));
        ComPtr<ISlangBlob> blob;
        REQUIRE_CALL(device->readBuffer(buffer2, 16, dataSize - 16, blob.writeRef()));
        CHECK_EQ(memcmp(blob->getBufferPointer(), (const uint8_t*)data.data() + 16, dataSize - 16), 0);
    }

    // An application submission that reads the buffer executes after the deferred upload.
    {
        ComPtr<IBuffer> src;
        REQUIRE_CALL(device->createBuffer(bufferDesc, data.data(), src.writeRef()));
        ComPtr<IBuffer> dst;
        REQUIRE_CALL(device->createBuffer(bufferDesc, nullptr, dst.writeRef()));
        auto encoder = queue->createCommandEncoder();
        encoder->copyBuffer(dst, 0, src, 0, dataSize);
        REQUIRE_CALL(queue->submit(encoder->finish()));
        ComPtr<ISlangBlob> blob;
        REQUIRE_CALL(device->readBuffer(dst, 0, dataSize, blob.writeRef()));
        CHECK_EQ(memcmp(blob->getBufferPointer(), data.data(), dataSize), 0);
    }

    // readTexture right after creation.
    {
        TextureDesc textureDesc = {};
        textureDesc.type = TextureType::Texture2D;
        textureDesc.format = Format::RGBA8Uint;
        textureDesc.size = {16, 16, 1};
        textureDesc.mipCount = 1;
        textureDesc.usage = TextureUsage::ShaderResource | TextureUsage::CopySource;

        SubresourceData initData = {};
        initData.data = data.data();
        initData.rowPitch = 16 * 4;
        initData.slicePitch = dataSize;

        ComPtr<ITexture> texture;
        REQUIRE_CALL(device->createTexture(textureDesc, &initData, texture.writeRef()));
        ComPtr<ISlangBlob> blob;
        SubresourceLayout layout;
        REQUIRE_CALL(device->readTexture(texture, 0, 0, blob.writeRef(), &layout));
        bool equal = true;
        for (uint32_t y = 0; y < 16; ++y)
        {
            const uint8_t* row = static_cast<const uint8_t*>(blob->getBufferPointer()) + y * layout.rowPitch;
            equal &= memcmp(row, (const uint8_t*)data.data() + y * initData.rowPitch, initData.rowPitch) == 0;
        }
        CHECK(equal);
    }
}

GPU_TEST_CASE("buffer-release-while-mapped", D3D12 | Vulkan)
{
    BufferDesc desc = {};
    desc.size = 256;
    desc.memoryType = MemoryType::Upload;
    desc.usage = BufferUsage::CopySource;

    // Releasing a buffer that is still mapped implicitly unmaps it.
    for (int mapCount = 1; mapCount <= 2; ++mapCount)
    {
        ComPtr<IBuffer> buffer;
        REQUIRE_CALL(device->createBuffer(desc, nullptr, buffer.writeRef()));
        for (int i = 0; i < mapCount; ++i)
        {
            void* data = nullptr;
            REQUIRE_CALL(device->mapBuffer(buffer, CpuAccessMode::Write, &data));
            REQUIRE(data != nullptr);
            memset(data, 0xab, desc.size);
        }
        buffer.setNull();
        REQUIRE_CALL(device->getQueue(QueueType::Graphics)->waitOnHost());
    }
}

GPU_TEST_CASE("shared-handle-requires-shared-usage", Vulkan)
{
    // Resources created without the Shared usage do not own exportable memory.
    BufferDesc bufferDesc = {};
    bufferDesc.size = 256;
    bufferDesc.usage = BufferUsage::CopySource;
    ComPtr<IBuffer> buffer;
    REQUIRE_CALL(device->createBuffer(bufferDesc, nullptr, buffer.writeRef()));
    NativeHandle handle = {};
    CHECK_EQ(buffer->getSharedHandle(&handle), SLANG_E_INVALID_ARG);

    TextureDesc textureDesc = {};
    textureDesc.type = TextureType::Texture2D;
    textureDesc.format = Format::RGBA8Unorm;
    textureDesc.size = {16, 16, 1};
    textureDesc.usage = TextureUsage::CopySource;
    ComPtr<ITexture> texture;
    REQUIRE_CALL(device->createTexture(textureDesc, nullptr, texture.writeRef()));
    CHECK_EQ(texture->getSharedHandle(&handle), SLANG_E_INVALID_ARG);
}
