#include "testing.h"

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

// Small fixture for draws into a 4x4 target that check every pixel. The vertex buffer holds four
// quads of six vertices: 0 = left half red, 1 = right half green, 2 = full red, 3 = full green.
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
        const float kQuads[4][3] = {
            {-1, 0, 0},
            {0, 1, 1},
            {-1, 1, 0},
            {-1, 1, 1},
        };
        const int kCorners[6][2] = {{0, 0}, {1, 0}, {0, 1}, {1, 0}, {1, 1}, {0, 1}};
        QuadVertex vertices[4 * 6];
        for (int q = 0; q < 4; ++q)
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
        // D3D11 only applies scissor rects when this is set.
        pipelineDesc.rasterizer.scissorEnable = true;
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

// Two full-target draws in one pass, each limited to one half by its scissor rect.
GPU_TEST_CASE("cmd-draw-change-scissor-rect", D3D11 | D3D12 | Vulkan | Metal | WGPU)
{
    const uint32_t half = HalvesDrawTest::kSize / 2;
    HalvesDrawTest test;
    test.init(device, false);
    test.beginPass();
    for (uint32_t i = 0; i < 2; ++i)
    {
        RenderState state = test.defaultState();
        state.scissorRects[0] = {i * half, 0, (i + 1) * half, HalvesDrawTest::kSize};
        // Quad 2 (full red) for the first draw, quad 3 (full green) for the second.
        state.vertexBuffers[0].offset = (2 + i) * 6 * sizeof(HalvesDrawTest::QuadVertex);
        test.pass->setRenderState(state);
        DrawArguments args = {};
        args.vertexCount = 6;
        test.pass->draw(args);
    }
    test.endPassAndCheck(HalvesDrawTest::kRed, HalvesDrawTest::kGreen);
}

// Two full-target draws in one pass, each mapped to one half by its viewport.
GPU_TEST_CASE("cmd-draw-change-viewport", D3D11 | D3D12 | Vulkan | Metal | WGPU)
{
    const uint32_t half = HalvesDrawTest::kSize / 2;
    HalvesDrawTest test;
    test.init(device, false);
    test.beginPass();
    for (uint32_t i = 0; i < 2; ++i)
    {
        RenderState state = test.defaultState();
        state.viewports[0] = Viewport::fromSize(float(half), float(HalvesDrawTest::kSize));
        state.viewports[0].originX = float(i * half);
        // Quad 2 (full red) for the first draw, quad 3 (full green) for the second.
        state.vertexBuffers[0].offset = (2 + i) * 6 * sizeof(HalvesDrawTest::QuadVertex);
        test.pass->setRenderState(state);
        DrawArguments args = {};
        args.vertexCount = 6;
        test.pass->draw(args);
    }
    test.endPassAndCheck(HalvesDrawTest::kRed, HalvesDrawTest::kGreen);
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
