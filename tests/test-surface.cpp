#if SLANG_RHI_BUILD_TESTS_WITH_GLFW
#include "testing.h"

#if SLANG_WINDOWS_FAMILY
#define GLFW_EXPOSE_NATIVE_WIN32
#elif SLANG_LINUX_FAMILY
#define GLFW_EXPOSE_NATIVE_X11
#elif SLANG_APPLE_FAMILY
#define GLFW_EXPOSE_NATIVE_COCOA
#endif
#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>
#include <slang-rhi/glfw.h>

// X11 defines None and Always as macros, which clash with slang-rhi enum values.
#ifdef None
#undef None
#endif
#ifdef Always
#undef Always
#endif

#if SLANG_RHI_ENABLE_VULKAN
#include "../src/device.h"
#include "vulkan/vk-command.h"
#include "vulkan/vk-device.h"
#endif

using namespace rhi;
using namespace rhi::testing;

struct Vertex
{
    float position[3];
    float color[3];
};

static const int kVertexCount = 3;
static const Vertex kVertexData[kVertexCount] = {
    // Triangle 1
    {{-0.5, -0.5, 0}, {1, 0, 0}},
    {{+0.5, -0.5, 0}, {0, 1, 0}},
    {{+0.0, +0.5, 0}, {0, 0, 1}},
};

static bool hasMonitor()
{
    int count;
    glfwGetMonitors(&count);
    return count > 0;
}

struct SurfaceTest
{
    ComPtr<IDevice> device;
    ComPtr<ICommandQueue> queue;

    GLFWwindow* window;
    ComPtr<ISurface> surface;
    uint32_t configurationCount = 0;

    virtual Format getSurfaceFormat() { return surface->getInfo().preferredFormat; }
    virtual TextureUsage getSurfaceUsage() { return TextureUsage::None; }
    virtual void initResources() = 0;
    virtual void renderFrame(ITexture* texture, uint32_t width, uint32_t height, uint32_t frameIndex) = 0;

    void init(IDevice* device_)
    {
        glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);

        this->window = glfwCreateWindow(512, 512, "test-surface", nullptr, nullptr);
        REQUIRE(this->window);

        this->device = device_;
        this->queue = device->getQueue(QueueType::Graphics);
        REQUIRE(this->queue);
        this->surface = device->createSurface(getWindowHandleFromGLFW(window));
        REQUIRE(this->surface);
        CHECK(is_set(this->surface->getInfo().supportedUsage, TextureUsage::Present));
    }

    void shutdown()
    {
        this->surface = nullptr;

        glfwDestroyWindow(window);
    }

    void configureSurface(uint32_t width, uint32_t height)
    {
        queue->waitOnHost();

        SurfaceConfig config = {};
        config.format = getSurfaceFormat();
        // Exercise default usage resolution on the first configuration and explicit usage
        // validation on subsequent configurations.
        config.usage = configurationCount++ == 0 ? TextureUsage::None : getSurfaceUsage();
        config.width = width;
        config.height = height;
        config.vsync = false;
        REQUIRE_CALL(surface->configure(config));

        CHECK(surface->getConfig());
        CHECK(surface->getConfig()->width == width);
        CHECK(surface->getConfig()->height == height);
        CHECK(surface->getConfig()->usage != TextureUsage::None);
        CHECK(surface->getConfig()->usage == (surface->getConfig()->usage & surface->getInfo().supportedUsage));
        if (config.usage != TextureUsage::None)
            CHECK(surface->getConfig()->usage == config.usage);
    }

    void run()
    {
        int width, height;
        glfwGetFramebufferSize(window, &width, &height);
        configureSurface(width, height);

        // Number of frames per test stage.
        const uint32_t kFrameCount = 10;

        // Render initial frames.
        for (uint32_t i = 0; i < kFrameCount; ++i)
        {
            glfwPollEvents();
            ComPtr<ITexture> texture = surface->acquireNextImage();
            REQUIRE(texture);
            CHECK(texture->getDesc().size.width == width);
            CHECK(texture->getDesc().size.height == height);
            CHECK(texture->getDesc().usage == surface->getConfig()->usage);
            renderFrame(texture, width, height, i);
            REQUIRE_CALL(surface->present());
        }

        // Resize window.
        glfwSetWindowSize(window, 700, 700);
        glfwGetFramebufferSize(window, &width, &height);
        configureSurface(width, height);

        // Render resized frames.
        for (uint32_t i = 0; i < kFrameCount; ++i)
        {
            glfwPollEvents();
            ComPtr<ITexture> texture = surface->acquireNextImage();
            REQUIRE(texture);
            CHECK(texture->getDesc().size.width == width);
            CHECK(texture->getDesc().size.height == height);
            CHECK(texture->getDesc().usage == surface->getConfig()->usage);
            renderFrame(texture, width, height, i);
            REQUIRE_CALL(surface->present());
        }

        // Minimize window & unconfigure surface.
        glfwIconifyWindow(window);
        queue->waitOnHost();
        REQUIRE_CALL(surface->unconfigure());
        CHECK(surface->getConfig() == nullptr);
        for (uint32_t i = 0; i < kFrameCount; ++i)
        {
            glfwPollEvents();
        }

        // Restore window.
        glfwRestoreWindow(window);
        glfwGetFramebufferSize(window, &width, &height);
        configureSurface(width, height);

        // Render frames after restoring.
        for (uint32_t i = 0; i < kFrameCount; ++i)
        {
            glfwPollEvents();
            ComPtr<ITexture> texture = surface->acquireNextImage();
            REQUIRE(texture);
            CHECK(texture->getDesc().size.width == width);
            CHECK(texture->getDesc().size.height == height);
            CHECK(texture->getDesc().usage == surface->getConfig()->usage);
            renderFrame(texture, width, height, i);
            REQUIRE_CALL(surface->present());
        }

        queue->waitOnHost();
    }
};

struct RenderSurfaceTest : SurfaceTest
{
    ComPtr<IBuffer> vertexBuffer;
    ComPtr<IRenderPipeline> pipeline;

    TextureUsage getSurfaceUsage() override { return TextureUsage::Present | TextureUsage::RenderTarget; }

    void initResources() override
    {
        VertexStreamDesc vertexStreams[] = {
            {sizeof(Vertex), InputSlotClass::PerVertex, 0},
        };

        InputElementDesc inputElements[] = {
            // Vertex buffer data
            {"POSITION", 0, Format::RGB32Float, offsetof(Vertex, position), 0},
            {"COLOR", 0, Format::RGB32Float, offsetof(Vertex, color), 0},
        };
        InputLayoutDesc inputLayoutDesc = {};
        inputLayoutDesc.inputElementCount = SLANG_COUNT_OF(inputElements);
        inputLayoutDesc.inputElements = inputElements;
        inputLayoutDesc.vertexStreamCount = SLANG_COUNT_OF(vertexStreams);
        inputLayoutDesc.vertexStreams = vertexStreams;
        auto inputLayout = device->createInputLayout(inputLayoutDesc);
        REQUIRE(inputLayout);

        BufferDesc vertexBufferDesc;
        vertexBufferDesc.size = kVertexCount * sizeof(Vertex);
        vertexBufferDesc.usage = BufferUsage::VertexBuffer;
        vertexBufferDesc.defaultState = ResourceState::VertexBuffer;
        vertexBuffer = device->createBuffer(vertexBufferDesc, &kVertexData[0]);
        REQUIRE(vertexBuffer);

        ComPtr<IShaderProgram> shaderProgram;
        REQUIRE_CALL(
            loadProgram(device, "test-surface-render", {"vertexMain", "fragmentMain"}, shaderProgram.writeRef())
        );

        ColorTargetDesc colorTarget = {};
        colorTarget.format = getSurfaceFormat();

        RenderPipelineDesc pipelineDesc = {};
        pipelineDesc.program = shaderProgram.get();
        pipelineDesc.inputLayout = inputLayout;
        pipelineDesc.depthStencil.depthTestEnable = false;
        pipelineDesc.depthStencil.depthWriteEnable = false;
        pipelineDesc.targets = &colorTarget;
        pipelineDesc.targetCount = 1;
        REQUIRE_CALL(device->createRenderPipeline(pipelineDesc, pipeline.writeRef()));
    }

    void renderFrame(ITexture* texture, uint32_t width, uint32_t height, uint32_t frameIndex) override
    {
        ComPtr<ITextureView> textureView = device->createTextureView(texture, {});

        auto commandEncoder = queue->createCommandEncoder();

        RenderPassColorAttachment colorAttachment = {};
        colorAttachment.view = textureView;
        colorAttachment.loadOp = LoadOp::Clear;

        RenderPassDesc renderPass = {};
        renderPass.colorAttachments = &colorAttachment;
        renderPass.colorAttachmentCount = 1;

        auto passEncoder = commandEncoder->beginRenderPass(renderPass);
        passEncoder->bindPipeline(pipeline);

        RenderState renderState = {};
        renderState.viewports[0] = Viewport::fromSize(width, height);
        renderState.viewportCount = 1;
        renderState.scissorRects[0] = ScissorRect::fromSize(width, height);
        renderState.scissorRectCount = 1;
        renderState.vertexBuffers[0] = vertexBuffer;
        renderState.vertexBufferCount = 1;
        passEncoder->setRenderState(renderState);

        DrawArguments drawArgs = {};
        drawArgs.vertexCount = kVertexCount;
        passEncoder->draw(drawArgs);

        passEncoder->end();
        queue->submit(commandEncoder->finish());
    }
};

struct ComputeSurfaceTest : SurfaceTest
{
    ComPtr<ITexture> renderTexture;
    ComPtr<IComputePipeline> pipeline;

    Format getSurfaceFormat() override
    {
        // Choose a non-sRGB format that supports storage writes.
        const SurfaceInfo& info = surface->getInfo();
        for (uint32_t i = 0; i < info.formatCount; ++i)
        {
            switch (info.formats[i])
            {
            case Format::RGBA8Unorm:
            case Format::BGRA8Unorm:
            case Format::BGRX8Unorm:
                if (device->getDeviceType() == DeviceType::WGPU)
                {
                    FormatSupport support = {};
                    REQUIRE_CALL(device->getFormatSupport(info.formats[i], &support));
                    if (!is_set(support, FormatSupport::ShaderUavStore))
                        continue;
                }
                return info.formats[i];
            default:
                break;
            }
        }
        return device->getDeviceType() == DeviceType::WGPU ? Format::Undefined : info.preferredFormat;
    }

    TextureUsage getSurfaceUsage() override
    {
        // Exercise explicit storage usage on every backend where both the surface and selected
        // format support it.
        if (is_set(surface->getInfo().supportedUsage, TextureUsage::UnorderedAccess))
        {
            FormatSupport formatSupport = {};
            REQUIRE_CALL(device->getFormatSupport(getSurfaceFormat(), &formatSupport));
            if (is_set(formatSupport, FormatSupport::ShaderUavStore))
                return TextureUsage::Present | TextureUsage::UnorderedAccess;
        }
        return TextureUsage::None;
    }

    void initResources() override
    {
        ComPtr<IShaderProgram> shaderProgram;
        // Storage texture formats are part of the shader type on WebGPU.
        if (device->getDeviceType() == DeviceType::WGPU)
        {
            const char* format =
                getSurfaceFormat() == Format::BGRA8Unorm ? "bgra8" : getFormatInfo(getSurfaceFormat()).slangName;
            REQUIRE(format);
            std::string source =
                std::string("#define SURFACE_FORMAT \"") + format + "\"\n#include \"test-surface-compute.slang\"\n";
            REQUIRE_CALL(loadComputeProgramFromSource(device, source, shaderProgram.writeRef()));
        }
        else
        {
            REQUIRE_CALL(loadProgram(device, "test-surface-compute", "computeMain", shaderProgram.writeRef()));
        }

        ComputePipelineDesc pipelineDesc = {};
        pipelineDesc.program = shaderProgram.get();
        REQUIRE_CALL(device->createComputePipeline(pipelineDesc, pipeline.writeRef()));
    }

    void renderFrame(ITexture* texture, uint32_t width, uint32_t height, uint32_t frameIndex) override
    {
        bool allowUnorderedAccess = is_set(texture->getDesc().usage, TextureUsage::UnorderedAccess);

        if (!allowUnorderedAccess && (!renderTexture || renderTexture->getDesc().size.width != width ||
                                      renderTexture->getDesc().size.height != height))
        {
            TextureDesc textureDesc = {};
            textureDesc.size.width = width;
            textureDesc.size.height = height;
            textureDesc.format = getSurfaceFormat();
            textureDesc.mipCount = 1;
            textureDesc.usage = TextureUsage::UnorderedAccess | TextureUsage::CopySource;
            renderTexture = device->createTexture(textureDesc);
            REQUIRE(renderTexture);
        }

        auto commandEncoder = queue->createCommandEncoder();
        auto passEncoder = commandEncoder->beginComputePass();
        auto rootObject = passEncoder->bindPipeline(pipeline);
        ShaderCursor cursor(rootObject->getEntryPoint(0));
        cursor["texture"].setBinding(allowUnorderedAccess ? texture : renderTexture);
        uint32_t dim[2] = {width, height};
        cursor["dim"].setData(dim, sizeof(dim));
        passEncoder->dispatchCompute((width + 15) / 16, (height + 15) / 16, 1);
        passEncoder->end();
        if (!allowUnorderedAccess)
        {
            Offset3D offset = {0, 0, 0};
            commandEncoder->copyTexture(
                texture,
                {0, 0, 0, 0},
                offset,
                renderTexture,
                {0, 0, 0, 0},
                offset,
                Extent3D::kWholeTexture
            );
        }
        REQUIRE_CALL(queue->submit(commandEncoder->finish()));
    }
};

struct NoRenderSurfaceTest : SurfaceTest
{
    void initResources() override {}
    void renderFrame(ITexture* texture, uint32_t width, uint32_t height, uint32_t frameIndex) override {}
};

template<typename Test>
void testSurface(IDevice* device)
{
    glfwInit();
    if (!hasMonitor())
    {
        SKIP("No monitor attached");
    }

    Test t;
    t.init(device);
    if (t.getSurfaceFormat() == Format::Undefined)
    {
        t.shutdown();
        glfwTerminate();
        SKIP("No storage-capable surface format");
    }
    t.initResources();
    t.run();
    t.shutdown();

    glfwTerminate();
}

GPU_TEST_CASE("surface-render", D3D11 | D3D12 | Vulkan | Metal | WGPU)
{
    CHECK(device->hasFeature(Feature::Surface));
    testSurface<RenderSurfaceTest>(device);
}

GPU_TEST_CASE("surface-compute", D3D11 | D3D12 | Vulkan | Metal | CUDA | WGPU)
{
    if (device->getDeviceType() == DeviceType::CUDA && SLANG_RHI_ENABLE_VULKAN == 0)
    {
        SKIP("CUDA surface requires Vulkan");
    }
    CHECK(device->hasFeature(Feature::Surface));
    testSurface<ComputeSurfaceTest>(device);
}

GPU_TEST_CASE("surface-no-render", D3D11 | D3D12 | Vulkan | Metal | CUDA | WGPU)
{
    if (device->getDeviceType() == DeviceType::CUDA && SLANG_RHI_ENABLE_VULKAN == 0)
    {
        SKIP("CUDA surface requires Vulkan");
    }
    CHECK(device->hasFeature(Feature::Surface));
    testSurface<NoRenderSurfaceTest>(device);
}

GPU_TEST_CASE("surface-resize-during-frame", Vulkan | CUDA)
{
    if (device->getDeviceType() == DeviceType::CUDA && SLANG_RHI_ENABLE_VULKAN == 0)
        SKIP("CUDA surface requires Vulkan");

    glfwInit();
    if (!hasMonitor())
        SKIP("No monitor attached");

    NoRenderSurfaceTest t;
    t.init(device);
    int width, height;
    glfwGetFramebufferSize(t.window, &width, &height);
    t.configureSurface(width, height);

    // A window thread can resize after acquisition but before presentation.
    ComPtr<ITexture> texture = t.surface->acquireNextImage();
    REQUIRE(texture);
    glfwSetWindowSize(t.window, 700, 700);
    glfwPollEvents();
    // Presenting an out-of-date image consumes it and invalidates the configuration.
    Result presentResult = t.surface->present();
    CHECK((presentResult == SLANG_OK || presentResult == SLANG_E_NOT_AVAILABLE));
    texture.setNull();

    // The render thread may attempt more frames before receiving the resize event.
    // An out-of-date acquisition must leave the frame fence signaled for the next attempt.
    // An out-of-date presentation or acquisition unconfigures the surface, and acquiring from an
    // unconfigured surface is a usage error, so the attempts stop once the configuration is gone.
    for (int i = 0; i < 2 && t.surface->getConfig(); ++i)
    {
        texture = t.surface->acquireNextImage();
        if (texture)
        {
            presentResult = t.surface->present();
            CHECK((presentResult == SLANG_OK || presentResult == SLANG_E_NOT_AVAILABLE));
        }
        texture.setNull();
    }

    glfwGetFramebufferSize(t.window, &width, &height);
    t.configureSurface(width, height);
    texture = t.surface->acquireNextImage();
    REQUIRE(texture);
    REQUIRE_CALL(t.surface->present());
    texture.setNull();
    t.queue->waitOnHost();
    t.shutdown();
    glfwTerminate();
}

#if SLANG_RHI_ENABLE_VULKAN
// Acquiring a surface texture sets up synchronization (wait on image available, signal render finished
// and the frame fence) for the application's next submit. Internal submits made by the device in the
// meantime, such as for texture creation or readback, must leave it for that submit.
GPU_TEST_CASE("surface-internal-submits-preserve-sync", Vulkan)
{
    glfwInit();
    if (!hasMonitor())
        SKIP("No monitor attached");

    NoRenderSurfaceTest t;
    t.init(device);
    int width, height;
    glfwGetFramebufferSize(t.window, &width, &height);
    t.configureSurface(width, height);

    auto& surfaceSync = checked_cast<vk::DeviceImpl*>(getUnderlyingDevice(device))->m_queue->m_surfaceSync;

    ComPtr<ITexture> surfaceTexture = t.surface->acquireNextImage();
    REQUIRE(surfaceTexture);
    const VkFence fence = surfaceSync.fence;
    const VkSemaphore imageAvailableSemaphore = surfaceSync.imageAvailableSemaphore;
    const VkSemaphore renderFinishedSemaphore = surfaceSync.renderFinishedSemaphore;
    REQUIRE(fence != VK_NULL_HANDLE);
    REQUIRE(imageAvailableSemaphore != VK_NULL_HANDLE);
    REQUIRE(renderFinishedSemaphore != VK_NULL_HANDLE);

    // Internal submits: texture creation without and with init data, and a texture readback.
    {
        TextureDesc desc = {};
        desc.format = Format::RGBA8Unorm;
        desc.size = {16, 16, 1};
        desc.usage = TextureUsage::ShaderResource | TextureUsage::CopyDestination | TextureUsage::CopySource;

        ComPtr<ITexture> texture;
        REQUIRE_CALL(device->createTexture(desc, nullptr, texture.writeRef()));

        std::vector<uint32_t> data(16 * 16, 0x12345678);
        SubresourceData initData = {data.data(), 16 * 4, 16 * 16 * 4};
        REQUIRE_CALL(device->createTexture(desc, &initData, texture.writeRef()));

        ComPtr<ISlangBlob> blob;
        SubresourceLayout layout;
        REQUIRE_CALL(device->readTexture(texture, 0, 0, blob.writeRef(), &layout));
    }

    CHECK(surfaceSync.fence == fence);
    CHECK(surfaceSync.imageAvailableSemaphore == imageAvailableSemaphore);
    CHECK(surfaceSync.renderFinishedSemaphore == renderFinishedSemaphore);

    // Without an application submit, present() falls back to its own submit, which consumes it.
    REQUIRE_CALL(t.surface->present());
    CHECK(surfaceSync.fence == VK_NULL_HANDLE);
    CHECK(surfaceSync.imageAvailableSemaphore == VK_NULL_HANDLE);
    CHECK(surfaceSync.renderFinishedSemaphore == VK_NULL_HANDLE);

    surfaceTexture.setNull();
    t.queue->waitOnHost();
    t.shutdown();
    glfwTerminate();
}
#endif // SLANG_RHI_ENABLE_VULKAN

GPU_TEST_CASE("surface-present-invalidation", Vulkan)
{
    REQUIRE(glfwInit());
    if (!hasMonitor())
    {
        glfwTerminate();
        SKIP("Surface test requires a monitor");
    }

    NoRenderSurfaceTest test;
    test.init(device);
    int width, height;
    glfwGetFramebufferSize(test.window, &width, &height);
    test.configureSurface(width, height);
    ComPtr<ITexture> texture = test.surface->acquireNextImage();
    REQUIRE(texture);

    // Minimize between acquisition and presentation, after the caller's last extent check.
    // A platform may still present successfully, but an out-of-date image is recoverable.
    glfwIconifyWindow(test.window);
    glfwPollEvents();
    Result result = test.surface->present();
    CHECK((result == SLANG_OK || result == SLANG_E_NOT_AVAILABLE));
    if (result == SLANG_E_NOT_AVAILABLE)
        CHECK(test.surface->getConfig() == nullptr);
    texture = nullptr;
    REQUIRE_CALL(test.queue->waitOnHost());
    REQUIRE_CALL(test.surface->unconfigure());

    glfwRestoreWindow(test.window);
    glfwPollEvents();
    glfwGetFramebufferSize(test.window, &width, &height);
    test.configureSurface(width, height);
    texture = test.surface->acquireNextImage();
    REQUIRE(texture);
    REQUIRE_CALL(test.surface->present());
    texture = nullptr;
    REQUIRE_CALL(test.queue->waitOnHost());
    test.shutdown();
    glfwTerminate();
}

#endif // SLANG_RHI_BUILD_TESTS_WITH_GLFW
