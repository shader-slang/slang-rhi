#include "testing.h"
#include "core/common.h"

using namespace rhi;
using namespace rhi::testing;

struct Vertex
{
    float position[3];
};

struct Instance
{
    float position[3];
    float color[3];
};

static const int kVertexCount = 6;
static const Vertex kVertexData[kVertexCount] = {
    // Triangle 1
    {0, 0, 0.5},
    {1, 0, 0.5},
    {0, 1, 0.5},

    // Triangle 2
    {-1, 0, 0.5},
    {0, 0, 0.5},
    {-1, 1, 0.5},
};

static const int kInstanceCount = 2;
static const Instance kInstanceData[kInstanceCount] = {
    {{0, 0, 0}, {1, 0, 0}},
    {{0, -1, 0}, {0, 0, 1}},
};

static const int kIndexCount = 6;
static const uint32_t kIndexData[kIndexCount] = {
    0,
    2,
    5,
    0,
    1,
    2,
};

const int kWidth = 256;
const int kHeight = 256;
const Format format = Format::RGBA32Float;

static ComPtr<IBuffer> createVertexBuffer(IDevice* device)
{
    BufferDesc vertexBufferDesc;
    vertexBufferDesc.size = kVertexCount * sizeof(Vertex);
    vertexBufferDesc.usage = BufferUsage::VertexBuffer;
    vertexBufferDesc.defaultState = ResourceState::VertexBuffer;
    ComPtr<IBuffer> vertexBuffer = device->createBuffer(vertexBufferDesc, &kVertexData[0]);
    REQUIRE(vertexBuffer != nullptr);
    return vertexBuffer;
}

static ComPtr<IBuffer> createInstanceBuffer(IDevice* device)
{
    BufferDesc instanceBufferDesc;
    instanceBufferDesc.size = kInstanceCount * sizeof(Instance);
    instanceBufferDesc.usage = BufferUsage::VertexBuffer;
    instanceBufferDesc.defaultState = ResourceState::VertexBuffer;
    ComPtr<IBuffer> instanceBuffer = device->createBuffer(instanceBufferDesc, &kInstanceData[0]);
    REQUIRE(instanceBuffer != nullptr);
    return instanceBuffer;
}

static ComPtr<IBuffer> createIndexBuffer(IDevice* device)
{
    BufferDesc indexBufferDesc;
    indexBufferDesc.size = kIndexCount * sizeof(uint32_t);
    indexBufferDesc.usage = BufferUsage::IndexBuffer;
    indexBufferDesc.defaultState = ResourceState::IndexBuffer;
    ComPtr<IBuffer> indexBuffer = device->createBuffer(indexBufferDesc, &kIndexData[0]);
    REQUIRE(indexBuffer != nullptr);
    return indexBuffer;
}

static ComPtr<ITexture> createColorBuffer(IDevice* device)
{
    TextureDesc colorBufferDesc;
    colorBufferDesc.type = TextureType::Texture2D;
    colorBufferDesc.size.width = kWidth;
    colorBufferDesc.size.height = kHeight;
    colorBufferDesc.size.depth = 1;
    colorBufferDesc.mipCount = 1;
    colorBufferDesc.format = format;
    colorBufferDesc.usage = TextureUsage::RenderTarget | TextureUsage::CopySource;
    colorBufferDesc.defaultState = ResourceState::RenderTarget;
    ComPtr<ITexture> colorBuffer = device->createTexture(colorBufferDesc, nullptr);
    REQUIRE(colorBuffer != nullptr);
    return colorBuffer;
}

class BaseDrawTest
{
public:
    ComPtr<IDevice> device;

    ComPtr<IRenderPipeline> pipeline;

    ComPtr<IBuffer> vertexBuffer;
    ComPtr<IBuffer> instanceBuffer;
    ComPtr<ITexture> colorBuffer;
    ComPtr<ITextureView> colorBufferView;

    void init(IDevice* device_) { this->device = device_; }

    void createRequiredResources()
    {
        VertexStreamDesc vertexStreams[] = {
            {sizeof(Vertex), InputSlotClass::PerVertex, 0},
            {sizeof(Instance), InputSlotClass::PerInstance, 1},
        };

        InputElementDesc inputElements[] = {
            // Vertex buffer data
            {"POSITIONA", 0, Format::RGB32Float, offsetof(Vertex, position), 0},

            // Instance buffer data
            {"POSITIONB", 0, Format::RGB32Float, offsetof(Instance, position), 1},
            {"COLOR", 0, Format::RGB32Float, offsetof(Instance, color), 1},
        };
        InputLayoutDesc inputLayoutDesc = {};
        inputLayoutDesc.inputElementCount = SLANG_COUNT_OF(inputElements);
        inputLayoutDesc.inputElements = inputElements;
        inputLayoutDesc.vertexStreamCount = SLANG_COUNT_OF(vertexStreams);
        inputLayoutDesc.vertexStreams = vertexStreams;
        auto inputLayout = device->createInputLayout(inputLayoutDesc);
        REQUIRE(inputLayout != nullptr);

        vertexBuffer = createVertexBuffer(device);
        instanceBuffer = createInstanceBuffer(device);
        colorBuffer = createColorBuffer(device);

        ComPtr<IShaderProgram> shaderProgram;
        REQUIRE_CALL(loadProgram(device, "test-cmd-draw", {"vertexMain", "fragmentMain"}, shaderProgram.writeRef()));

        ColorTargetDesc colorTarget;
        colorTarget.format = format;
        RenderPipelineDesc pipelineDesc = {};
        pipelineDesc.program = shaderProgram.get();
        pipelineDesc.inputLayout = inputLayout;
        pipelineDesc.targets = &colorTarget;
        pipelineDesc.targetCount = 1;
        pipelineDesc.depthStencil.depthTestEnable = false;
        pipelineDesc.depthStencil.depthWriteEnable = false;
        REQUIRE_CALL(device->createRenderPipeline(pipelineDesc, pipeline.writeRef()));

        TextureViewDesc colorBufferViewDesc = {};
        colorBufferViewDesc.format = format;
        REQUIRE_CALL(device->createTextureView(colorBuffer, colorBufferViewDesc, colorBufferView.writeRef()));
    }

    void checkTestResults(
        int pixelCount,
        int channelCount,
        const int* testXCoords,
        const int* testYCoords,
        float* testResults
    )
    {
        // Read texture values back from four specific pixels located within the triangles
        // and compare against expected values (because testing every single pixel will be too long and tedious
        // and requires maintaining reference images).
        ComPtr<ISlangBlob> resultBlob;
        SubresourceLayout layout;
        REQUIRE_CALL(device->readTexture(colorBuffer, 0, 0, resultBlob.writeRef(), &layout));
        auto result = (float*)resultBlob->getBufferPointer();

        int cursor = 0;
        for (int i = 0; i < pixelCount; ++i)
        {
            auto x = testXCoords[i];
            auto y = testYCoords[i];
            auto pixelPtr = result + x * channelCount + y * layout.rowPitch / sizeof(float);
            for (int j = 0; j < channelCount; ++j)
            {
                testResults[cursor] = pixelPtr[j];
                cursor++;
            }
        }

        float expectedResult[] =
            {1.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f};
        compareResultFuzzy(testResults, expectedResult, SLANG_COUNT_OF(expectedResult));
    }
};

struct DrawInstancedTest : BaseDrawTest
{
    void setUpAndDraw()
    {
        createRequiredResources();

        auto queue = device->getQueue(QueueType::Graphics);
        auto commandEncoder = queue->createCommandEncoder();

        RenderPassColorAttachment colorAttachment;
        colorAttachment.view = colorBufferView;
        colorAttachment.loadOp = LoadOp::Clear;
        colorAttachment.storeOp = StoreOp::Store;
        RenderPassDesc renderPass;
        renderPass.colorAttachments = &colorAttachment;
        renderPass.colorAttachmentCount = 1;
        auto passEncoder = commandEncoder->beginRenderPass(renderPass);

        passEncoder->bindPipeline(pipeline);

        RenderState state;
        state.viewports[0] = Viewport::fromSize(kWidth, kHeight);
        state.viewportCount = 1;
        state.scissorRects[0] = ScissorRect::fromSize(kWidth, kHeight);
        state.scissorRectCount = 1;
        state.vertexBuffers[0] = vertexBuffer;
        state.vertexBuffers[1] = instanceBuffer;
        state.vertexBufferCount = 2;
        passEncoder->setRenderState(state);

        DrawArguments args;
        args.vertexCount = kVertexCount;
        args.instanceCount = kInstanceCount;
        passEncoder->draw(args);
        passEncoder->end();

        queue->submit(commandEncoder->finish());
        queue->waitOnHost();
    }

    void run()
    {
        setUpAndDraw();

        const int kPixelCount = 4;
        const int kChannelCount = 4;
        int testXCoords[kPixelCount] = {64, 192, 64, 192};
        int testYCoords[kPixelCount] = {100, 100, 250, 250};
        float testResults[kPixelCount * kChannelCount];

        checkTestResults(kPixelCount, kChannelCount, testXCoords, testYCoords, testResults);
    }
};

struct DrawIndexedInstancedTest : BaseDrawTest
{
    ComPtr<IBuffer> indexBuffer;

    void setUpAndDraw()
    {
        createRequiredResources();

        auto queue = device->getQueue(QueueType::Graphics);
        auto commandEncoder = queue->createCommandEncoder();

        RenderPassColorAttachment colorAttachment;
        colorAttachment.view = colorBufferView;
        colorAttachment.loadOp = LoadOp::Clear;
        colorAttachment.storeOp = StoreOp::Store;
        RenderPassDesc renderPass;
        renderPass.colorAttachments = &colorAttachment;
        renderPass.colorAttachmentCount = 1;
        auto passEncoder = commandEncoder->beginRenderPass(renderPass);

        passEncoder->bindPipeline(pipeline);

        RenderState state;
        state.vertexBuffers[0] = vertexBuffer;
        state.vertexBuffers[1] = instanceBuffer;
        state.vertexBufferCount = 2;
        state.indexBuffer = indexBuffer;
        state.indexFormat = IndexFormat::Uint32;
        state.viewports[0] = Viewport::fromSize(kWidth, kHeight);
        state.viewportCount = 1;
        state.scissorRects[0] = ScissorRect::fromSize(kWidth, kHeight);
        state.scissorRectCount = 1;
        passEncoder->setRenderState(state);

        DrawArguments args;
        args.vertexCount = kVertexCount;
        args.instanceCount = kInstanceCount;
        passEncoder->drawIndexed(args);
        passEncoder->end();

        queue->submit(commandEncoder->finish());
        queue->waitOnHost();
    }

    void run()
    {
        indexBuffer = createIndexBuffer(device);

        setUpAndDraw();

        const int kPixelCount = 4;
        const int kChannelCount = 4;
        int testXCoords[kPixelCount] = {64, 192, 64, 192};
        int testYCoords[kPixelCount] = {32, 100, 150, 250};
        float testResults[kPixelCount * kChannelCount];

        checkTestResults(kPixelCount, kChannelCount, testXCoords, testYCoords, testResults);
    }
};

struct DrawIndirectTest : BaseDrawTest
{
    ComPtr<IBuffer> indirectBuffer;
    // Number of draws to issue. With more than one draw, each draw renders a single instance.
    uint32_t drawCount = 1;

    struct IndirectArgData
    {
        float padding; // Ensure args and count don't start at 0 offset for testing purposes
        IndirectDrawArguments args[2];
    };

    ComPtr<IBuffer> createIndirectBuffer()
    {
        static const IndirectArgData kSingleDrawData = {
            42.0f,          // padding
            {{6, 2, 0, 0}}, // args
        };
        static const IndirectArgData kMultiDrawData = {
            42.0f,                        // padding
            {{6, 1, 0, 0}, {6, 1, 0, 1}}, // args
        };
        const IndirectArgData& kIndirectData = drawCount == 1 ? kSingleDrawData : kMultiDrawData;

        BufferDesc bufferDesc;
        bufferDesc.size = sizeof(IndirectArgData);
        // Preserve the indirect flag when the buffer can also be written by compute.
        bufferDesc.usage = BufferUsage::IndirectArgument | BufferUsage::UnorderedAccess;
        bufferDesc.defaultState = ResourceState::UnorderedAccess;
        ComPtr<IBuffer> buffer = device->createBuffer(bufferDesc, &kIndirectData);
        REQUIRE(buffer != nullptr);
        return buffer;
    }

    void setUpAndDraw()
    {
        createRequiredResources();

        auto queue = device->getQueue(QueueType::Graphics);
        auto commandEncoder = queue->createCommandEncoder();

        RenderPassColorAttachment colorAttachment;
        colorAttachment.view = colorBufferView;
        colorAttachment.loadOp = LoadOp::Clear;
        colorAttachment.storeOp = StoreOp::Store;
        RenderPassDesc renderPass;
        renderPass.colorAttachments = &colorAttachment;
        renderPass.colorAttachmentCount = 1;
        auto passEncoder = commandEncoder->beginRenderPass(renderPass);

        passEncoder->bindPipeline(pipeline);

        RenderState state;
        state.vertexBuffers[0] = vertexBuffer;
        state.vertexBuffers[1] = instanceBuffer;
        state.vertexBufferCount = 2;
        state.viewports[0] = Viewport::fromSize(kWidth, kHeight);
        state.viewportCount = 1;
        state.scissorRects[0] = ScissorRect::fromSize(kWidth, kHeight);
        state.scissorRectCount = 1;
        passEncoder->setRenderState(state);

        BufferOffsetPair argBuffer = {indirectBuffer, offsetof(IndirectArgData, args)};
        passEncoder->drawIndirect(drawCount, argBuffer);
        passEncoder->end();

        queue->submit(commandEncoder->finish());
        queue->waitOnHost();
    }

    void run()
    {
        indirectBuffer = createIndirectBuffer();

        setUpAndDraw();

        const int kPixelCount = 4;
        const int kChannelCount = 4;
        int testXCoords[kPixelCount] = {64, 192, 64, 192};
        int testYCoords[kPixelCount] = {100, 100, 250, 250};
        float testResults[kPixelCount * kChannelCount];

        checkTestResults(kPixelCount, kChannelCount, testXCoords, testYCoords, testResults);
    }
};

struct DrawIndexedIndirectTest : BaseDrawTest
{
    ComPtr<IBuffer> indexBuffer;
    ComPtr<IBuffer> indirectBuffer;
    // Number of draws to issue. With more than one draw, each draw renders a single instance.
    uint32_t drawCount = 1;

    struct IndexedIndirectArgData
    {
        float padding; // Ensure args and count don't start at 0 offset for testing purposes
        IndirectDrawIndexedArguments args[2];
    };

    ComPtr<IBuffer> createIndirectBuffer()
    {
        static const IndexedIndirectArgData kSingleDrawData = {
            42.0f,             // padding
            {{6, 2, 0, 0, 0}}, // args
        };
        static const IndexedIndirectArgData kMultiDrawData = {
            42.0f,                              // padding
            {{6, 1, 0, 0, 0}, {6, 1, 0, 0, 1}}, // args
        };
        const IndexedIndirectArgData& kIndexedIndirectData = drawCount == 1 ? kSingleDrawData : kMultiDrawData;

        BufferDesc bufferDesc;
        bufferDesc.size = sizeof(IndexedIndirectArgData);
        bufferDesc.usage = BufferUsage::IndirectArgument | BufferUsage::UnorderedAccess;
        bufferDesc.defaultState = ResourceState::UnorderedAccess;
        ComPtr<IBuffer> buffer = device->createBuffer(bufferDesc, &kIndexedIndirectData);
        REQUIRE(buffer != nullptr);
        return buffer;
    }

    void setUpAndDraw()
    {
        createRequiredResources();

        auto queue = device->getQueue(QueueType::Graphics);
        auto commandEncoder = queue->createCommandEncoder();

        RenderPassColorAttachment colorAttachment;
        colorAttachment.view = colorBufferView;
        colorAttachment.loadOp = LoadOp::Clear;
        colorAttachment.storeOp = StoreOp::Store;
        RenderPassDesc renderPass;
        renderPass.colorAttachments = &colorAttachment;
        renderPass.colorAttachmentCount = 1;
        auto passEncoder = commandEncoder->beginRenderPass(renderPass);

        passEncoder->bindPipeline(pipeline);

        RenderState state;
        state.vertexBuffers[0] = vertexBuffer;
        state.vertexBuffers[1] = instanceBuffer;
        state.vertexBufferCount = 2;
        state.indexBuffer = indexBuffer;
        state.indexFormat = IndexFormat::Uint32;
        state.viewports[0] = Viewport::fromSize(kWidth, kHeight);
        state.viewportCount = 1;
        state.scissorRects[0] = ScissorRect::fromSize(kWidth, kHeight);
        state.scissorRectCount = 1;
        passEncoder->setRenderState(state);

        BufferOffsetPair argBuffer = {indirectBuffer, offsetof(IndexedIndirectArgData, args)};
        passEncoder->drawIndexedIndirect(drawCount, argBuffer);
        passEncoder->end();

        queue->submit(commandEncoder->finish());
        queue->waitOnHost();
    }

    void run()
    {
        indexBuffer = createIndexBuffer(device);
        indirectBuffer = createIndirectBuffer();

        setUpAndDraw();

        const int kPixelCount = 4;
        const int kChannelCount = 4;
        int testXCoords[kPixelCount] = {64, 192, 64, 192};
        int testYCoords[kPixelCount] = {32, 100, 150, 250};
        float testResults[kPixelCount * kChannelCount];

        checkTestResults(kPixelCount, kChannelCount, testXCoords, testYCoords, testResults);
    }
};

template<typename T>
void testDraw(IDevice* device)
{
    T test;
    test.init(device);
    test.run();
}

GPU_TEST_CASE("cmd-draw-instanced", D3D11 | D3D12 | Vulkan | Metal | WGPU)
{
    testDraw<DrawInstancedTest>(device);
}

GPU_TEST_CASE("cmd-draw-indexed-instanced", D3D11 | D3D12 | Vulkan | Metal | WGPU)
{
    testDraw<DrawIndexedInstancedTest>(device);
}

GPU_TEST_CASE("cmd-draw-indirect", D3D11 | D3D12 | Vulkan | Metal | WGPU)
{
    testDraw<DrawIndirectTest>(device);
}

GPU_TEST_CASE("cmd-draw-indexed-indirect", D3D11 | D3D12 | Vulkan | Metal | WGPU)
{
    testDraw<DrawIndexedIndirectTest>(device);
}

GPU_TEST_CASE("cmd-draw-indirect-multi", D3D12 | Vulkan | Metal)
{
    DrawIndirectTest test;
    test.init(device);
    test.drawCount = 2;
    test.run();
}

GPU_TEST_CASE("cmd-draw-indexed-indirect-multi", D3D12 | Vulkan | Metal)
{
    DrawIndexedIndirectTest test;
    test.init(device);
    test.drawCount = 2;
    test.run();
}

GPU_TEST_CASE("cmd-draw-change-vertex-buffer", D3D11 | D3D12 | Vulkan | Metal | WGPU)
{
    BaseDrawTest test;
    test.init(device);
    test.createRequiredResources();
    Vertex mirrored[kVertexCount];
    std::memcpy(mirrored, kVertexData, sizeof(mirrored));
    for (auto& vertex : mirrored)
        vertex.position[1] = -vertex.position[1];
    auto secondBuffer = device->createBuffer(test.vertexBuffer->getDesc(), mirrored);
    REQUIRE(secondBuffer);
    auto queue = device->getQueue(QueueType::Graphics);
    auto encoder = queue->createCommandEncoder();
    RenderPassColorAttachment color = {};
    color.view = test.colorBufferView;
    RenderPassDesc passDesc = {};
    passDesc.colorAttachments = &color;
    passDesc.colorAttachmentCount = 1;
    auto pass = encoder->beginRenderPass(passDesc);
    pass->bindPipeline(test.pipeline);
    RenderState state = {};
    state.viewports[0] = Viewport::fromSize(kWidth, kHeight);
    state.viewportCount = 1;
    state.scissorRects[0] = ScissorRect::fromSize(kWidth, kHeight);
    state.scissorRectCount = 1;
    state.vertexBuffers[0] = test.vertexBuffer;
    state.vertexBuffers[1] = test.instanceBuffer;
    state.vertexBufferCount = 2;
    pass->setRenderState(state);
    DrawArguments args = {};
    args.vertexCount = kVertexCount;
    pass->draw(args);
    // Keep the same pipeline and instance stream; only the mesh buffer changes.
    state.vertexBuffers[0] = secondBuffer;
    pass->setRenderState(state);
    pass->draw(args);
    pass->end();
    ComPtr<ICommandBuffer> commands;
    REQUIRE_CALL(encoder->finish(commands.writeRef()));
    REQUIRE_CALL(queue->submit(commands));
    REQUIRE_CALL(queue->waitOnHost());
    ComPtr<ISlangBlob> data;
    SubresourceLayout layout;
    REQUIRE_CALL(device->readTexture(test.colorBuffer, 0, 0, data.writeRef(), &layout));
    for (uint32_t y : {96u, 160u})
    {
        auto row = static_cast<const uint8_t*>(data->getBufferPointer()) + y * layout.rowPitch;
        auto pixel = reinterpret_cast<const float*>(row) + 192 * 4;
        CHECK(pixel[0] == 1);
        CHECK(pixel[1] == 0);
        CHECK(pixel[2] == 0);
        CHECK(pixel[3] == 1);
    }
}

// Render to multiple color targets in a single pass and check that each target receives its own output.
GPU_TEST_CASE("cmd-draw-multiple-render-targets", D3D11 | D3D12 | Vulkan | Metal | WGPU)
{
    const char* shaderSource = R"(
        [shader("vertex")]
        float4 vertexMain(uint vid: SV_VertexID) : SV_Position
        {
            float2 uv = float2((vid << 1) & 2, vid & 2);
            return float4(uv * float2(2, -2) + float2(-1, 1), 0, 1);
        }

        struct FragmentOutput
        {
            float4 color0 : SV_Target0;
            float4 color1 : SV_Target1;
        };

        [shader("fragment")]
        FragmentOutput fragmentMain()
        {
            FragmentOutput output;
            output.color0 = float4(1.0, 0.0, 0.0, 1.0);
            output.color1 = float4(0.0, 0.0, 1.0, 1.0);
            return output;
        }
    )";

    ComPtr<IShaderProgram> shaderProgram;
    REQUIRE_CALL(
        loadRenderProgramFromSource(device, shaderSource, "vertexMain", "fragmentMain", shaderProgram.writeRef())
    );

    const uint32_t kTargetCount = 2;
    const uint32_t kSize = 4;

    ColorTargetDesc colorTargets[kTargetCount] = {};
    ComPtr<ITexture> textures[kTargetCount];
    RenderPassColorAttachment colorAttachments[kTargetCount] = {};
    for (uint32_t i = 0; i < kTargetCount; ++i)
    {
        colorTargets[i].format = Format::RGBA32Float;

        TextureDesc textureDesc = {};
        textureDesc.format = Format::RGBA32Float;
        textureDesc.size = {kSize, kSize, 1};
        textureDesc.usage = TextureUsage::RenderTarget | TextureUsage::CopySource;
        textureDesc.defaultState = ResourceState::RenderTarget;
        REQUIRE_CALL(device->createTexture(textureDesc, nullptr, textures[i].writeRef()));

        colorAttachments[i].view = textures[i]->getDefaultView();
    }

    RenderPipelineDesc pipelineDesc = {};
    pipelineDesc.program = shaderProgram.get();
    pipelineDesc.targets = colorTargets;
    pipelineDesc.targetCount = kTargetCount;
    ComPtr<IRenderPipeline> pipeline;
    REQUIRE_CALL(device->createRenderPipeline(pipelineDesc, pipeline.writeRef()));

    auto queue = device->getQueue(QueueType::Graphics);
    auto encoder = queue->createCommandEncoder();
    RenderPassDesc renderPass = {};
    renderPass.colorAttachments = colorAttachments;
    renderPass.colorAttachmentCount = kTargetCount;
    auto pass = encoder->beginRenderPass(renderPass);
    pass->bindPipeline(pipeline);
    RenderState state = {};
    state.viewports[0] = Viewport::fromSize(kSize, kSize);
    state.viewportCount = 1;
    state.scissorRects[0] = ScissorRect::fromSize(kSize, kSize);
    state.scissorRectCount = 1;
    pass->setRenderState(state);
    DrawArguments args = {};
    args.vertexCount = 3;
    pass->draw(args);
    pass->end();
    queue->submit(encoder->finish());
    queue->waitOnHost();

    const float kExpected[kTargetCount][4] = {
        {1.0f, 0.0f, 0.0f, 1.0f},
        {0.0f, 0.0f, 1.0f, 1.0f},
    };
    for (uint32_t i = 0; i < kTargetCount; ++i)
    {
        ComPtr<ISlangBlob> data;
        SubresourceLayout layout;
        REQUIRE_CALL(device->readTexture(textures[i], 0, 0, data.writeRef(), &layout));
        for (uint32_t y = 0; y < kSize; ++y)
        {
            auto row = static_cast<const uint8_t*>(data->getBufferPointer()) + y * layout.rowPitch;
            for (uint32_t x = 0; x < kSize; ++x)
            {
                auto pixel = reinterpret_cast<const float*>(row) + x * 4;
                CAPTURE(i);
                CAPTURE(x);
                CAPTURE(y);
                CHECK(pixel[0] == kExpected[i][0]);
                CHECK(pixel[1] == kExpected[i][1]);
                CHECK(pixel[2] == kExpected[i][2]);
                CHECK(pixel[3] == kExpected[i][3]);
            }
        }
    }
}

// Small fixture for draws into a 4x4 target that check every pixel. The vertex buffer holds two
// quads of six vertices: 0 = left half red, 1 = right half green.
// The instance buffer holds two instances: 0 = no offset, red; 1 = offset by half the target, green.
struct HalvesDrawTest
{
    static const uint32_t kSize = 4;

    struct QuadVertex
    {
        float position[2];
        float color[4];
    };

    struct QuadInstance
    {
        float offset[2];
        float color[4];
    };

    ComPtr<IDevice> device;
    ComPtr<ITexture> texture;
    ComPtr<IBuffer> vertexBuffer;
    ComPtr<IBuffer> instanceBuffer;
    ComPtr<IRenderPipeline> pipeline;
    ComPtr<ICommandEncoder> encoder;
    ComPtr<IRenderPassEncoder> pass;
    bool perInstance = false;

    static constexpr float kRed[4] = {1, 0, 0, 1};
    static constexpr float kGreen[4] = {0, 1, 0, 1};
    static constexpr float kClear[4] = {0, 0, 0, 0};

    // With perInstance, the color comes from the instance buffer and the position is offset by it.
    void init(IDevice* device_, bool perInstance_)
    {
        device = device_;
        perInstance = perInstance_;

        const char* shaderSource = R"(
            struct VertexOutput
            {
                float4 position : SV_Position;
                float4 color : COLOR;
            };

            [shader("vertex")]
            VertexOutput vertexMain(float2 position: POSITION, float4 color: COLOR)
            {
                VertexOutput output;
                output.position = float4(position, 0, 1);
                output.color = color;
                return output;
            }

            [shader("vertex")]
            VertexOutput instanceVertexMain(float2 position: POSITION, float2 offset: OFFSET, float4 color: COLOR)
            {
                VertexOutput output;
                output.position = float4(position + offset, 0, 1);
                output.color = color;
                return output;
            }

            [shader("fragment")]
            float4 fragmentMain(VertexOutput input) : SV_Target
            {
                return input.color;
            }
        )";
        ComPtr<IShaderProgram> shaderProgram;
        REQUIRE_CALL(loadRenderProgramFromSource(
            device,
            shaderSource,
            perInstance ? "instanceVertexMain" : "vertexMain",
            "fragmentMain",
            shaderProgram.writeRef()
        ));

        // minX and maxX of each quad (it spans the full height), and whether it is green.
        const float kQuads[2][3] = {
            {-1, 0, 0},
            {0, 1, 1},
        };
        const int kCorners[6][2] = {{0, 0}, {1, 0}, {0, 1}, {1, 0}, {1, 1}, {0, 1}};
        QuadVertex vertices[2 * 6];
        for (int q = 0; q < 2; ++q)
        {
            for (int v = 0; v < 6; ++v)
            {
                QuadVertex& vertex = vertices[q * 6 + v];
                vertex.position[0] = kCorners[v][0] ? kQuads[q][1] : kQuads[q][0];
                vertex.position[1] = kCorners[v][1] ? 1.0f : -1.0f;
                std::memcpy(vertex.color, kQuads[q][2] != 0 ? kGreen : kRed, sizeof(vertex.color));
            }
        }
        BufferDesc bufferDesc = {};
        bufferDesc.size = sizeof(vertices);
        bufferDesc.usage = BufferUsage::VertexBuffer;
        bufferDesc.defaultState = ResourceState::VertexBuffer;
        REQUIRE_CALL(device->createBuffer(bufferDesc, vertices, vertexBuffer.writeRef()));

        const QuadInstance instances[2] = {
            {{0, 0}, {1, 0, 0, 1}},
            {{1, 0}, {0, 1, 0, 1}},
        };
        bufferDesc.size = sizeof(instances);
        REQUIRE_CALL(device->createBuffer(bufferDesc, instances, instanceBuffer.writeRef()));

        VertexStreamDesc vertexStreams[] = {
            {sizeof(QuadVertex), InputSlotClass::PerVertex, 0},
            {sizeof(QuadInstance), InputSlotClass::PerInstance, 1},
        };
        InputElementDesc vertexElements[] = {
            {"POSITION", 0, Format::RG32Float, offsetof(QuadVertex, position), 0},
            {"COLOR", 0, Format::RGBA32Float, offsetof(QuadVertex, color), 0},
        };
        InputElementDesc instanceElements[] = {
            {"POSITION", 0, Format::RG32Float, offsetof(QuadVertex, position), 0},
            {"OFFSET", 0, Format::RG32Float, offsetof(QuadInstance, offset), 1},
            {"COLOR", 0, Format::RGBA32Float, offsetof(QuadInstance, color), 1},
        };
        InputLayoutDesc inputLayoutDesc = {};
        inputLayoutDesc.inputElementCount = perInstance ? 3 : 2;
        inputLayoutDesc.inputElements = perInstance ? instanceElements : vertexElements;
        inputLayoutDesc.vertexStreamCount = perInstance ? 2 : 1;
        inputLayoutDesc.vertexStreams = vertexStreams;
        ComPtr<IInputLayout> inputLayout;
        REQUIRE_CALL(device->createInputLayout(inputLayoutDesc, inputLayout.writeRef()));

        TextureDesc textureDesc = {};
        textureDesc.format = Format::RGBA32Float;
        textureDesc.size = {kSize, kSize, 1};
        textureDesc.usage = TextureUsage::RenderTarget | TextureUsage::CopySource;
        textureDesc.defaultState = ResourceState::RenderTarget;
        REQUIRE_CALL(device->createTexture(textureDesc, nullptr, texture.writeRef()));

        ColorTargetDesc colorTarget = {};
        colorTarget.format = Format::RGBA32Float;
        RenderPipelineDesc pipelineDesc = {};
        pipelineDesc.program = shaderProgram;
        pipelineDesc.inputLayout = inputLayout;
        pipelineDesc.targets = &colorTarget;
        pipelineDesc.targetCount = 1;
        pipelineDesc.rasterizer.cullMode = CullMode::None;
        REQUIRE_CALL(device->createRenderPipeline(pipelineDesc, pipeline.writeRef()));
    }

    // Full-target viewport and scissor rect, the vertex buffer at offset 0 and, with perInstance, the
    // instance buffer. Binds exactly one buffer per vertex stream of the input layout.
    RenderState defaultState()
    {
        RenderState state = {};
        state.viewports[0] = Viewport::fromSize(kSize, kSize);
        state.viewportCount = 1;
        state.scissorRects[0] = ScissorRect::fromSize(kSize, kSize);
        state.scissorRectCount = 1;
        state.vertexBuffers[0] = vertexBuffer;
        state.vertexBufferCount = 1;
        if (perInstance)
        {
            state.vertexBuffers[1] = instanceBuffer;
            state.vertexBufferCount = 2;
        }
        return state;
    }

    void beginPass()
    {
        encoder = device->getQueue(QueueType::Graphics)->createCommandEncoder();
        RenderPassColorAttachment colorAttachment = {};
        colorAttachment.view = texture->getDefaultView();
        colorAttachment.loadOp = LoadOp::Clear;
        RenderPassDesc renderPass = {};
        renderPass.colorAttachments = &colorAttachment;
        renderPass.colorAttachmentCount = 1;
        pass = encoder->beginRenderPass(renderPass);
        pass->bindPipeline(pipeline);
    }

    // Ends the pass and checks every pixel: the left half must be `left`, the right half `right`.
    void endPassAndCheck(const float left[4], const float right[4])
    {
        pass->end();
        auto queue = device->getQueue(QueueType::Graphics);
        REQUIRE_CALL(queue->submit(encoder->finish()));
        REQUIRE_CALL(queue->waitOnHost());

        ComPtr<ISlangBlob> data;
        SubresourceLayout layout;
        REQUIRE_CALL(device->readTexture(texture, 0, 0, data.writeRef(), &layout));
        for (uint32_t y = 0; y < kSize; ++y)
        {
            auto row = static_cast<const uint8_t*>(data->getBufferPointer()) + y * layout.rowPitch;
            for (uint32_t x = 0; x < kSize; ++x)
            {
                auto pixel = reinterpret_cast<const float*>(row) + x * 4;
                const float* expected = x < kSize / 2 ? left : right;
                CAPTURE(x);
                CAPTURE(y);
                CHECK(pixel[0] == expected[0]);
                CHECK(pixel[1] == expected[1]);
                CHECK(pixel[2] == expected[2]);
                CHECK(pixel[3] == expected[3]);
            }
        }
    }
};

// A non-zero startVertexLocation selects the right-half quad.
GPU_TEST_CASE("cmd-draw-start-vertex", D3D11 | D3D12 | Vulkan | Metal | WGPU)
{
    HalvesDrawTest test;
    test.init(device, false);
    test.beginPass();
    test.pass->setRenderState(test.defaultState());
    DrawArguments args = {};
    args.vertexCount = 6;
    args.startVertexLocation = 6;
    test.pass->draw(args);
    test.endPassAndCheck(HalvesDrawTest::kClear, HalvesDrawTest::kGreen);
}

// A non-zero startInstanceLocation selects the second instance, which moves the left-half quad to
// the right half and colors it green.
GPU_TEST_CASE("cmd-draw-start-instance", D3D11 | D3D12 | Vulkan | Metal | WGPU)
{
    HalvesDrawTest test;
    test.init(device, true);
    test.beginPass();
    test.pass->setRenderState(test.defaultState());
    DrawArguments args = {};
    args.vertexCount = 6;
    args.startInstanceLocation = 1;
    test.pass->draw(args);
    test.endPassAndCheck(HalvesDrawTest::kClear, HalvesDrawTest::kGreen);
}

// Blend with BlendColor / InvBlendColor and check that each draw uses the blend constant from its render state.
GPU_TEST_CASE("cmd-draw-blend-constant", D3D11 | D3D12 | Vulkan | Metal | WGPU)
{
    const char* shaderSource = R"(
        [shader("vertex")]
        float4 vertexMain(float2 position: POSITION) : SV_Position
        {
            return float4(position, 0, 1);
        }

        [shader("fragment")]
        float4 fragmentMain() : SV_Target
        {
            return float4(1.0, 1.0, 0.0, 1.0);
        }
    )";

    ComPtr<IShaderProgram> shaderProgram;
    REQUIRE_CALL(
        loadRenderProgramFromSource(device, shaderSource, "vertexMain", "fragmentMain", shaderProgram.writeRef())
    );

    const uint32_t kSize = 4;
    const Format kFormat = Format::RGBA16Float;

    TextureDesc textureDesc = {};
    textureDesc.format = kFormat;
    textureDesc.size = {kSize, kSize, 1};
    textureDesc.usage = TextureUsage::RenderTarget | TextureUsage::CopySource;
    textureDesc.defaultState = ResourceState::RenderTarget;
    ComPtr<ITexture> texture;
    REQUIRE_CALL(device->createTexture(textureDesc, nullptr, texture.writeRef()));

    // result = src * constant + dst * (1 - constant), for color and alpha.
    ColorTargetDesc colorTarget = {};
    colorTarget.format = kFormat;
    colorTarget.enableBlend = true;
    colorTarget.color.srcFactor = BlendFactor::BlendColor;
    colorTarget.color.dstFactor = BlendFactor::InvBlendColor;
    colorTarget.alpha.srcFactor = BlendFactor::BlendColor;
    colorTarget.alpha.dstFactor = BlendFactor::InvBlendColor;

    // Vertices 0-5 cover the left half of the target, vertices 6-11 the right half.
    const float kPositions[12][2] = {
        {-1, -1},
        {0, -1},
        {-1, 1},
        {0, -1},
        {0, 1},
        {-1, 1},
        {0, -1},
        {1, -1},
        {0, 1},
        {1, -1},
        {1, 1},
        {0, 1},
    };
    BufferDesc vertexBufferDesc = {};
    vertexBufferDesc.size = sizeof(kPositions);
    vertexBufferDesc.usage = BufferUsage::VertexBuffer;
    vertexBufferDesc.defaultState = ResourceState::VertexBuffer;
    ComPtr<IBuffer> vertexBuffer;
    REQUIRE_CALL(device->createBuffer(vertexBufferDesc, kPositions, vertexBuffer.writeRef()));

    VertexStreamDesc vertexStream = {sizeof(kPositions[0]), InputSlotClass::PerVertex, 0};
    InputElementDesc inputElement = {"POSITION", 0, Format::RG32Float, 0, 0};
    InputLayoutDesc inputLayoutDesc = {};
    inputLayoutDesc.inputElementCount = 1;
    inputLayoutDesc.inputElements = &inputElement;
    inputLayoutDesc.vertexStreamCount = 1;
    inputLayoutDesc.vertexStreams = &vertexStream;
    ComPtr<IInputLayout> inputLayout;
    REQUIRE_CALL(device->createInputLayout(inputLayoutDesc, inputLayout.writeRef()));

    RenderPipelineDesc pipelineDesc = {};
    pipelineDesc.program = shaderProgram.get();
    pipelineDesc.inputLayout = inputLayout;
    pipelineDesc.targets = &colorTarget;
    pipelineDesc.targetCount = 1;
    pipelineDesc.rasterizer.cullMode = CullMode::None;
    ComPtr<IRenderPipeline> pipeline;
    REQUIRE_CALL(device->createRenderPipeline(pipelineDesc, pipeline.writeRef()));

    // The fragment shader writes (1, 1, 0, 1) over a (0, 0, 1, 0) clear. The left half is drawn with
    // the first constant and the right half with the second (the vertex buffer offset selects the
    // half), so a constant that is not updated between draws shows up as a wrong right half.
    const float kConstants[2][4] = {
        {0.25f, 0.5f, 0.75f, 0.5f},
        {0.75f, 0.25f, 0.5f, 1.0f},
    };
    const float kExpected[2][4] = {
        {0.25f, 0.5f, 0.25f, 0.5f},
        {0.75f, 0.25f, 0.5f, 1.0f},
    };

    auto queue = device->getQueue(QueueType::Graphics);
    auto encoder = queue->createCommandEncoder();
    RenderPassColorAttachment colorAttachment = {};
    colorAttachment.view = texture->getDefaultView();
    colorAttachment.loadOp = LoadOp::Clear;
    colorAttachment.clearValue[2] = 1.0f;
    RenderPassDesc renderPass = {};
    renderPass.colorAttachments = &colorAttachment;
    renderPass.colorAttachmentCount = 1;
    auto pass = encoder->beginRenderPass(renderPass);
    pass->bindPipeline(pipeline);
    for (uint32_t i = 0; i < 2; ++i)
    {
        RenderState state = {};
        state.viewports[0] = Viewport::fromSize(kSize, kSize);
        state.viewportCount = 1;
        state.scissorRects[0] = ScissorRect::fromSize(kSize, kSize);
        state.scissorRectCount = 1;
        state.vertexBuffers[0] = BufferOffsetPair(vertexBuffer, i * 6 * sizeof(kPositions[0]));
        state.vertexBufferCount = 1;
        std::memcpy(state.blendConstant, kConstants[i], sizeof(state.blendConstant));
        pass->setRenderState(state);
        DrawArguments args = {};
        args.vertexCount = 6;
        pass->draw(args);
    }
    pass->end();
    queue->submit(encoder->finish());
    queue->waitOnHost();

    ComPtr<ISlangBlob> data;
    SubresourceLayout layout;
    REQUIRE_CALL(device->readTexture(texture, 0, 0, data.writeRef(), &layout));
    for (uint32_t y = 0; y < kSize; ++y)
    {
        auto row = static_cast<const uint8_t*>(data->getBufferPointer()) + y * layout.rowPitch;
        for (uint32_t x = 0; x < kSize; ++x)
        {
            auto pixel = reinterpret_cast<const uint16_t*>(row) + x * 4;
            const float* expected = kExpected[x / (kSize / 2)];
            CAPTURE(x);
            CAPTURE(y);
            CHECK(math::halfToFloat(pixel[0]) == expected[0]);
            CHECK(math::halfToFloat(pixel[1]) == expected[1]);
            CHECK(math::halfToFloat(pixel[2]) == expected[2]);
            CHECK(math::halfToFloat(pixel[3]) == expected[3]);
        }
    }
}

GPU_TEST_CASE("cmd-draw-viewport-array", D3D11 | D3D12 | Vulkan)
{
    if (!device->hasFeature(Feature::ViewportArrayIndex))
    {
        SKIP("SV_ViewportArrayIndex not supported");
    }

    ComPtr<IShaderProgram> program;
    REQUIRE_CALL(loadProgram(
        device,
        "test-cmd-draw",
        {"viewportArrayVertexMain", "viewportArrayFragmentMain"},
        program.writeRef()
    ));
    auto target = createColorBuffer(device);
    ColorTargetDesc colorTarget = {};
    colorTarget.format = format;
    RenderPipelineDesc pipelineDesc = {};
    pipelineDesc.program = program;
    pipelineDesc.targets = &colorTarget;
    pipelineDesc.targetCount = 1;
    pipelineDesc.rasterizer.cullMode = CullMode::None;
    pipelineDesc.depthStencil.depthTestEnable = false;
    pipelineDesc.depthStencil.depthWriteEnable = false;
    ComPtr<IRenderPipeline> pipeline;
    REQUIRE_CALL(device->createRenderPipeline(pipelineDesc, pipeline.writeRef()));

    auto queue = device->getQueue(QueueType::Graphics);
    auto encoder = queue->createCommandEncoder();
    RenderPassColorAttachment color = {};
    color.view = target->getDefaultView();
    color.loadOp = LoadOp::Clear;
    color.storeOp = StoreOp::Store;
    RenderPassDesc passDesc = {};
    passDesc.colorAttachments = &color;
    passDesc.colorAttachmentCount = 1;
    auto pass = encoder->beginRenderPass(passDesc);
    REQUIRE(pass != nullptr);
    REQUIRE(pass->bindPipeline(pipeline) != nullptr);
    RenderState state = {};
    state.viewportCount = 2;
    state.scissorRectCount = 2;
    for (uint32_t i = 0; i < 2; ++i)
    {
        state.viewports[i] = Viewport::fromSize(kWidth / 2, kHeight);
        state.viewports[i].originX = float(i * kWidth / 2);
        state.scissorRects[i] = {i * kWidth / 2, 0, (i + 1) * kWidth / 2, kHeight};
    }
    pass->setRenderState(state);
    DrawArguments args = {};
    args.vertexCount = 3;
    args.instanceCount = 2;
    pass->draw(args);
    pass->end();
    auto commands = encoder->finish();
    REQUIRE(commands != nullptr);
    REQUIRE_CALL(queue->submit(commands));
    REQUIRE_CALL(queue->waitOnHost());

    ComPtr<ISlangBlob> result;
    SubresourceLayout layout = {};
    REQUIRE_CALL(device->readTexture(target, 0, 0, result.writeRef(), &layout));
    const auto* bytes = static_cast<const uint8_t*>(result->getBufferPointer());
    const float expected[2][4] = {{1.f, 0.f, 0.f, 1.f}, {0.f, 0.f, 1.f, 1.f}};
    for (uint32_t y = 0; y < kHeight; ++y)
    {
        for (uint32_t x = 0; x < kWidth; ++x)
        {
            CAPTURE(x);
            CAPTURE(y);
            CHECK(
                std::memcmp(
                    bytes + y * layout.rowPitch + x * sizeof(expected[0]),
                    expected[x / (kWidth / 2)],
                    sizeof(expected[0])
                ) == 0
            );
        }
    }
}

// Returns a pointer to the RGBA32Float pixel at (x, y) of a texture read back with readTexture.
static const float* getPixel(ISlangBlob* data, const SubresourceLayout& layout, uint32_t x, uint32_t y)
{
    auto row = static_cast<const uint8_t*>(data->getBufferPointer()) + y * layout.rowPitch;
    return reinterpret_cast<const float*>(row) + x * 4;
}

static void checkPixel(const float* pixel, float r, float g, float b, float a)
{
    CHECK(pixel[0] == r);
    CHECK(pixel[1] == g);
    CHECK(pixel[2] == b);
    CHECK(pixel[3] == a);
}

// Changing only the viewport and scissor rect between two draws must take effect for the second draw.
GPU_TEST_CASE("cmd-draw-change-viewport-scissor", D3D11 | D3D12 | Vulkan | Metal | WGPU)
{
    BaseDrawTest test;
    test.init(device);
    test.createRequiredResources();

    auto queue = device->getQueue(QueueType::Graphics);
    auto encoder = queue->createCommandEncoder();
    RenderPassColorAttachment color = {};
    color.view = test.colorBufferView;
    RenderPassDesc passDesc = {};
    passDesc.colorAttachments = &color;
    passDesc.colorAttachmentCount = 1;
    auto pass = encoder->beginRenderPass(passDesc);
    pass->bindPipeline(test.pipeline);
    RenderState state = {};
    state.vertexBuffers[0] = test.vertexBuffer;
    state.vertexBuffers[1] = test.instanceBuffer;
    state.vertexBufferCount = 2;
    // Draw the first triangle of the first instance into the top-left quarter of the target.
    state.viewports[0] = Viewport::fromSize(kWidth / 2, kHeight / 2);
    state.viewportCount = 1;
    state.scissorRects[0] = ScissorRect::fromSize(kWidth / 2, kHeight / 2);
    state.scissorRectCount = 1;
    pass->setRenderState(state);
    DrawArguments args = {};
    args.vertexCount = 3;
    pass->draw(args);
    // Draw the same triangle into the bottom-right quarter of the target.
    state.viewports[0].originX = kWidth / 2;
    state.viewports[0].originY = kHeight / 2;
    state.scissorRects[0].minX = kWidth / 2;
    state.scissorRects[0].minY = kHeight / 2;
    state.scissorRects[0].maxX = kWidth;
    state.scissorRects[0].maxY = kHeight;
    pass->setRenderState(state);
    pass->draw(args);
    pass->end();
    REQUIRE_CALL(queue->submit(encoder->finish()));
    REQUIRE_CALL(queue->waitOnHost());

    ComPtr<ISlangBlob> data;
    SubresourceLayout layout;
    REQUIRE_CALL(device->readTexture(test.colorBuffer, 0, 0, data.writeRef(), &layout));
    checkPixel(getPixel(data, layout, 80, 48), 1, 0, 0, 1);
    checkPixel(getPixel(data, layout, 208, 176), 1, 0, 0, 1);
    checkPixel(getPixel(data, layout, 80, 176), 0, 0, 0, 0);
    checkPixel(getPixel(data, layout, 208, 48), 0, 0, 0, 0);
}

// The draw count must be read from the count buffer at the offset given for the count buffer.
GPU_TEST_CASE("cmd-draw-indirect-count", D3D12 | Vulkan)
{
    DrawIndirectTest test;
    test.init(device);
    test.drawCount = 2;
    test.createRequiredResources();
    test.indirectBuffer = test.createIndirectBuffer();

    // The count lives at a different offset than the arguments, and the value at the argument offset is zero.
    const uint32_t countData[] = {0, 0, 2, 0};
    BufferDesc countBufferDesc = {};
    countBufferDesc.size = sizeof(countData);
    countBufferDesc.usage = BufferUsage::IndirectArgument;
    countBufferDesc.defaultState = ResourceState::IndirectArgument;
    ComPtr<IBuffer> countBuffer = device->createBuffer(countBufferDesc, countData);
    REQUIRE(countBuffer != nullptr);

    auto queue = device->getQueue(QueueType::Graphics);
    auto encoder = queue->createCommandEncoder();
    RenderPassColorAttachment color = {};
    color.view = test.colorBufferView;
    RenderPassDesc passDesc = {};
    passDesc.colorAttachments = &color;
    passDesc.colorAttachmentCount = 1;
    auto pass = encoder->beginRenderPass(passDesc);
    pass->bindPipeline(test.pipeline);
    RenderState state = {};
    state.viewports[0] = Viewport::fromSize(kWidth, kHeight);
    state.viewportCount = 1;
    state.scissorRects[0] = ScissorRect::fromSize(kWidth, kHeight);
    state.scissorRectCount = 1;
    state.vertexBuffers[0] = test.vertexBuffer;
    state.vertexBuffers[1] = test.instanceBuffer;
    state.vertexBufferCount = 2;
    pass->setRenderState(state);
    BufferOffsetPair argBuffer = {test.indirectBuffer, offsetof(DrawIndirectTest::IndirectArgData, args)};
    BufferOffsetPair countBufferPair = {countBuffer, 2 * sizeof(uint32_t)};
    pass->drawIndirect(2, argBuffer, countBufferPair);
    pass->end();
    REQUIRE_CALL(queue->submit(encoder->finish()));
    REQUIRE_CALL(queue->waitOnHost());

    const int kPixelCount = 4;
    const int kChannelCount = 4;
    int testXCoords[kPixelCount] = {64, 192, 64, 192};
    int testYCoords[kPixelCount] = {100, 100, 250, 250};
    float testResults[kPixelCount * kChannelCount];
    test.checkTestResults(kPixelCount, kChannelCount, testXCoords, testYCoords, testResults);
}

// A render pass that loads depth but clears stencil must leave the depth values untouched.
GPU_TEST_CASE("cmd-draw-depth-load-stencil-clear", D3D11 | D3D12 | Vulkan | WGPU)
{
    const Format depthFormat = Format::D32FloatS8Uint;

    const char* shaderSource = R"(
        [shader("vertex")]
        float4 vertexMain(uint vid: SV_VertexID) : SV_Position
        {
            float2 uv = float2((vid << 1) & 2, vid & 2);
            return float4(uv * float2(2, -2) + float2(-1, 1), 0.5, 1);
        }

        [shader("fragment")]
        float4 fragmentMain() : SV_Target
        {
            return float4(1.0, 0.0, 0.0, 1.0);
        }
    )";

    ComPtr<IShaderProgram> shaderProgram;
    REQUIRE_CALL(
        loadRenderProgramFromSource(device, shaderSource, "vertexMain", "fragmentMain", shaderProgram.writeRef())
    );

    const uint32_t kSize = 4;

    TextureDesc colorDesc = {};
    colorDesc.format = Format::RGBA32Float;
    colorDesc.size = {kSize, kSize, 1};
    colorDesc.usage = TextureUsage::RenderTarget | TextureUsage::CopySource;
    colorDesc.defaultState = ResourceState::RenderTarget;
    ComPtr<ITexture> colorTexture;
    REQUIRE_CALL(device->createTexture(colorDesc, nullptr, colorTexture.writeRef()));

    TextureDesc depthDesc = {};
    depthDesc.format = depthFormat;
    depthDesc.size = {kSize, kSize, 1};
    depthDesc.usage = TextureUsage::DepthStencil;
    depthDesc.defaultState = ResourceState::DepthWrite;
    ComPtr<ITexture> depthTexture;
    REQUIRE_CALL(device->createTexture(depthDesc, nullptr, depthTexture.writeRef()));

    ColorTargetDesc colorTarget = {};
    colorTarget.format = colorDesc.format;
    RenderPipelineDesc pipelineDesc = {};
    pipelineDesc.program = shaderProgram.get();
    pipelineDesc.targets = &colorTarget;
    pipelineDesc.targetCount = 1;
    pipelineDesc.depthStencil.format = depthFormat;
    pipelineDesc.depthStencil.depthTestEnable = true;
    pipelineDesc.depthStencil.depthWriteEnable = false;
    pipelineDesc.depthStencil.depthFunc = ComparisonFunc::Less;
    ComPtr<IRenderPipeline> pipeline;
    REQUIRE_CALL(device->createRenderPipeline(pipelineDesc, pipeline.writeRef()));

    auto queue = device->getQueue(QueueType::Graphics);
    auto encoder = queue->createCommandEncoder();

    // First pass clears depth to the near plane, so that nothing can pass the depth test afterwards.
    {
        RenderPassColorAttachment color = {};
        color.view = colorTexture->getDefaultView();
        RenderPassDepthStencilAttachment depth = {};
        depth.view = depthTexture->getDefaultView();
        depth.depthClearValue = 0.f;
        RenderPassDesc passDesc = {};
        passDesc.colorAttachments = &color;
        passDesc.colorAttachmentCount = 1;
        passDesc.depthStencilAttachment = &depth;
        encoder->beginRenderPass(passDesc)->end();
    }

    // Second pass loads depth and only clears stencil. A depth clear value that would let the draw
    // pass is provided to detect a backend clearing depth anyway.
    {
        RenderPassColorAttachment color = {};
        color.view = colorTexture->getDefaultView();
        color.loadOp = LoadOp::Load;
        RenderPassDepthStencilAttachment depth = {};
        depth.view = depthTexture->getDefaultView();
        depth.depthLoadOp = LoadOp::Load;
        depth.depthClearValue = 1.f;
        depth.stencilLoadOp = LoadOp::Clear;
        RenderPassDesc passDesc = {};
        passDesc.colorAttachments = &color;
        passDesc.colorAttachmentCount = 1;
        passDesc.depthStencilAttachment = &depth;
        auto pass = encoder->beginRenderPass(passDesc);
        pass->bindPipeline(pipeline);
        RenderState state = {};
        state.viewports[0] = Viewport::fromSize(kSize, kSize);
        state.viewportCount = 1;
        state.scissorRects[0] = ScissorRect::fromSize(kSize, kSize);
        state.scissorRectCount = 1;
        pass->setRenderState(state);
        DrawArguments args = {};
        args.vertexCount = 3;
        pass->draw(args);
        pass->end();
    }

    REQUIRE_CALL(queue->submit(encoder->finish()));
    REQUIRE_CALL(queue->waitOnHost());

    ComPtr<ISlangBlob> data;
    SubresourceLayout layout;
    REQUIRE_CALL(device->readTexture(colorTexture, 0, 0, data.writeRef(), &layout));
    checkPixel(getPixel(data, layout, 1, 1), 0, 0, 0, 0);
}

GPU_TEST_CASE("cmd-draw-no-input-layout", D3D11 | D3D12 | Vulkan | Metal | WGPU)
{
    ComPtr<IShaderProgram> program;
    REQUIRE_CALL(loadProgram(
        device,
        "test-parallel-pipeline-creation-render",
        {"vertexMain", "fragmentMain"},
        program.writeRef()
    ));

    TextureDesc textureDesc = {};
    textureDesc.type = TextureType::Texture2D;
    textureDesc.size = {4, 4, 1};
    textureDesc.format = Format::RGBA8Unorm;
    textureDesc.usage = TextureUsage::RenderTarget | TextureUsage::CopySource;
    textureDesc.defaultState = ResourceState::RenderTarget;
    auto texture = device->createTexture(textureDesc, nullptr);
    REQUIRE(texture);
    auto view = device->createTextureView(texture, {});
    REQUIRE(view);

    // A null layout and an explicitly empty layout both describe a shader that
    // generates its vertices from SV_VertexID without any vertex buffers.
    for (bool explicitEmptyLayout : {false, true})
    {
        CAPTURE(explicitEmptyLayout);
        ComPtr<IInputLayout> layout;
        if (explicitEmptyLayout)
            REQUIRE_CALL(device->createInputLayout({}, layout.writeRef()));

        ColorTargetDesc target = {};
        target.format = textureDesc.format;
        RenderPipelineDesc pipelineDesc = {};
        pipelineDesc.program = program;
        pipelineDesc.inputLayout = layout;
        pipelineDesc.targets = &target;
        pipelineDesc.targetCount = 1;
        pipelineDesc.depthStencil.depthTestEnable = false;
        pipelineDesc.depthStencil.depthWriteEnable = false;
        pipelineDesc.compilationPolicy = PipelineCompilationPolicy::Immediate;
        auto pipeline = device->createRenderPipeline(pipelineDesc);
        REQUIRE(pipeline);

        auto queue = device->getQueue(QueueType::Graphics);
        auto encoder = queue->createCommandEncoder();
        RenderPassColorAttachment attachment = {};
        attachment.view = view;
        attachment.loadOp = LoadOp::Clear;
        attachment.storeOp = StoreOp::Store;
        RenderPassDesc passDesc = {};
        passDesc.colorAttachments = &attachment;
        passDesc.colorAttachmentCount = 1;
        auto pass = encoder->beginRenderPass(passDesc);
        pass->bindPipeline(pipeline);
        RenderState state = {};
        state.viewports[0] = Viewport::fromSize(4, 4);
        state.viewportCount = 1;
        state.scissorRects[0] = ScissorRect::fromSize(4, 4);
        state.scissorRectCount = 1;
        pass->setRenderState(state);
        DrawArguments args = {};
        args.vertexCount = 3;
        pass->draw(args);
        pass->end();
        ComPtr<ICommandBuffer> commands;
        REQUIRE_CALL(encoder->finish(commands.writeRef()));
        REQUIRE_CALL(queue->submit(commands));
        REQUIRE_CALL(queue->waitOnHost());

        std::array<uint8_t, 4 * 4 * 4> expected = {};
        for (size_t i = 0; i < expected.size(); i += 4)
        {
            expected[i] = 255;
            expected[i + 3] = 255;
        }
        compareComputeResult(device, texture, 0, 0, expected);
    }
}

GPU_TEST_CASE("cmd-draw-entry-point-layout-groups", Vulkan)
{
    auto session = device->getSlangSession();
    ComPtr<ISlangBlob> diagnostics;
    auto module = session->loadModuleFromSourceString(
        "drawLayoutGroups",
        "drawLayoutGroups.slang",
        R"(
        [shader("vertex")]
        float4 vertexMain(uint id : SV_VertexID, uniform float4x4 transform) : SV_Position
        {
            float2 p = id == 0 ? float2(-1, -1) : id == 1 ? float2(3, -1) : float2(-1, 3);
            return float4(p * transform[0].xy, 0.5, 1);
        }
        [shader("fragment")]
        float4 fragmentA(uniform float4 color) : SV_Target { return color; }
        [shader("fragment")]
        float4 fragmentB(uniform float4 color, uniform float4 extra) : SV_Target { return color + extra; }
    )",
        diagnostics.writeRef()
    );
    REQUIRE(module);
    ComPtr<slang::IEntryPoint> vertex, fragmentA, fragmentB;
    REQUIRE_CALL(module->findEntryPointByName("vertexMain", vertex.writeRef()));
    REQUIRE_CALL(module->findEntryPointByName("fragmentA", fragmentA.writeRef()));
    REQUIRE_CALL(module->findEntryPointByName("fragmentB", fragmentB.writeRef()));
    slang::IComponentType* parts[] = {module, vertex, fragmentA, fragmentB};
    ComPtr<slang::IComponentType> shaders, constraints, batch, linked;
    REQUIRE_CALL(session->createCompositeComponentType(parts, 4, shaders.writeRef(), diagnostics.writeRef()));
    ComPtr<slang::IEntryPointUniformLayoutService_Experimental> service;
    REQUIRE_CALL(shaders->queryInterface(SLANG_IID_PPV_ARGS(service.writeRef())));
    SlangInt first[] = {0, 1}, second[] = {0, 2};
    slang::EntryPointUniformLayoutGroup groups[] = {{first, 2}, {second, 2}};
    REQUIRE_CALL(
        service->createEntryPointUniformLayoutConstraints(groups, 2, constraints.writeRef(), diagnostics.writeRef())
    );
    slang::IComponentType* batchParts[] = {shaders, constraints};
    REQUIRE_CALL(session->createCompositeComponentType(batchParts, 2, batch.writeRef(), diagnostics.writeRef()));
    REQUIRE_CALL(batch->link(linked.writeRef(), diagnostics.writeRef()));
    auto reflection = linked->getLayout();
    REQUIRE(reflection);
    CHECK(reflection->getEntryPointByIndex(1)->getPushConstantOffset() == 64);
    CHECK(reflection->getEntryPointByIndex(2)->getPushConstantOffset() == 64);

    ComPtr<IRenderPipeline> pipelines[2];
    for (uint32_t group = 0; group < 2; ++group)
    {
        ShaderProgramDesc programDesc;
        programDesc.slangGlobalScope = linked;
        programDesc.entryPointUniformLayoutGroupIndex = group;
        uint32_t selected[] = {group + 1, 0};
        if (group == 1)
        {
            programDesc.selectedEntryPointIndices = selected;
            programDesc.selectedEntryPointCount = 2;
        }
        auto program = device->createShaderProgram(programDesc);
        REQUIRE(program);
        ColorTargetDesc target;
        target.format = Format::RGBA32Float;
        RenderPipelineDesc pipelineDesc;
        pipelineDesc.program = program;
        pipelineDesc.targets = &target;
        pipelineDesc.targetCount = 1;
        pipelineDesc.depthStencil.depthTestEnable = false;
        pipelineDesc.depthStencil.depthWriteEnable = false;
        pipelineDesc.rasterizer.cullMode = CullMode::None;
        pipelineDesc.rasterizer.scissorEnable = true;
        pipelineDesc.compilationPolicy = PipelineCompilationPolicy::Immediate;
        pipelines[group] = device->createRenderPipeline(pipelineDesc);
        REQUIRE(pipelines[group]);
    }
    TextureDesc textureDesc;
    textureDesc.size = {8, 4, 1};
    textureDesc.format = Format::RGBA32Float;
    textureDesc.usage = TextureUsage::RenderTarget | TextureUsage::CopySource;
    auto texture = device->createTexture(textureDesc);
    REQUIRE(texture);
    auto view = device->createTextureView(texture, {});
    REQUIRE(view);
    auto queue = device->getQueue(QueueType::Graphics);
    auto encoder = queue->createCommandEncoder();
    RenderPassColorAttachment attachment;
    attachment.view = view;
    attachment.loadOp = LoadOp::Clear;
    RenderPassDesc passDesc;
    passDesc.colorAttachments = &attachment;
    passDesc.colorAttachmentCount = 1;
    auto pass = encoder->beginRenderPass(passDesc);
    for (uint32_t group = 0; group < 2; ++group)
    {
        auto root = pass->bindPipeline(pipelines[group]);
        float transform[16] = {1, 1};
        float color[4] = {group == 0 ? 1.f : 0.f, 0, 0, 1};
        float extra[4] = {0, 1, 0, 0};
        REQUIRE_CALL(root->getEntryPoint(0)->setData({}, transform, sizeof(transform)));
        REQUIRE_CALL(root->getEntryPoint(group + 1)->setData({}, color, sizeof(color)));
        if (group == 1)
        {
            ShaderOffset extraOffset;
            extraOffset.uniformOffset = 16;
            REQUIRE_CALL(root->getEntryPoint(2)->setData(extraOffset, extra, sizeof(extra)));
        }
        RenderState state;
        state.viewports[0] = Viewport::fromSize(8, 4);
        state.viewportCount = 1;
        state.scissorRects[0] = {group * 4, 0, (group + 1) * 4, 4};
        state.scissorRectCount = 1;
        pass->setRenderState(state);
        DrawArguments draw;
        draw.vertexCount = 3;
        pass->draw(draw);
    }
    pass->end();
    queue->submit(encoder->finish());
    queue->waitOnHost();
    ComPtr<ISlangBlob> pixels;
    SubresourceLayout pixelLayout;
    REQUIRE_CALL(device->readTexture(texture, 0, 0, pixels.writeRef(), &pixelLayout));
    for (uint32_t y = 0; y < 4; ++y)
    {
        auto row = reinterpret_cast<const float*>(
            static_cast<const uint8_t*>(pixels->getBufferPointer()) + y * pixelLayout.rowPitch
        );
        for (uint32_t x = 0; x < 8; ++x)
        {
            CHECK(row[x * 4] == (x < 4 ? 1.f : 0.f));
            CHECK(row[x * 4 + 1] == (x < 4 ? 0.f : 1.f));
            CHECK(row[x * 4 + 2] == 0.f);
            CHECK(row[x * 4 + 3] == 1.f);
        }
    }
}
