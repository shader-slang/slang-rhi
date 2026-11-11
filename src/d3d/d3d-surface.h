#pragma once

#include <slang-rhi.h>

#include "../rhi-shared.h"
#include "d3d-utils.h"
#include "core/common.h"
#include "core/short_vector.h"

#include <dxgi1_4.h>
#include <dxgi1_5.h>

namespace rhi {

class D3DSurface : public Surface
{
public:
    ~D3DSurface()
    {
        // DXGI transfers ownership of the latency wait handle to the application.
        if (m_frameLatencyWaitableObject)
            CloseHandle(m_frameLatencyWaitableObject);
    }

    Result init(WindowHandle windowHandle, DXGI_SWAP_EFFECT swapEffect, bool allowUnorderedAccess)
    {
        if (windowHandle.type != WindowHandleType::HWND)
        {
            return SLANG_E_INVALID_HANDLE;
        }
        m_windowHandle = (HWND)windowHandle.handleValues[0];
        m_swapEffect = swapEffect;

        m_info.preferredFormat = Format::RGBA8UnormSrgb;
        m_info.supportedUsage = TextureUsage::RenderTarget | TextureUsage::CopyDestination | TextureUsage::Present;
        if (allowUnorderedAccess)
        {
            m_info.supportedUsage |= TextureUsage::UnorderedAccess;
        }
        static const Format kSupportedFormats[] = {
            Format::RGBA8Unorm,
            Format::RGBA8UnormSrgb,
            Format::RGBA16Float,
            Format::RGB10A2Unorm,
        };
        m_info.formats = kSupportedFormats;
        m_info.formatCount = SLANG_COUNT_OF(kSupportedFormats);

        return SLANG_OK;
    }

    Result createSwapchain()
    {
        // Describe the swap chain.
        DXGI_SWAP_CHAIN_DESC swapChainDesc = {};
        swapChainDesc.BufferCount = m_config.desiredImageCount;
        swapChainDesc.BufferDesc.Width = m_config.width;
        swapChainDesc.BufferDesc.Height = m_config.height;
        swapChainDesc.BufferDesc.Format = getMapFormat(srgbToLinearFormat(m_config.format));
        // Render-target output is the internal presentation path. Optional native usages are
        // enabled only when the resolved public configuration requests them.
        swapChainDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        if (is_set(m_config.usage, TextureUsage::UnorderedAccess))
            swapChainDesc.BufferUsage |= DXGI_USAGE_UNORDERED_ACCESS;
        swapChainDesc.SwapEffect = m_swapEffect;
        swapChainDesc.OutputWindow = m_windowHandle;
        swapChainDesc.SampleDesc.Count = 1;
        swapChainDesc.Windowed = TRUE;
        // A frame-slot wait lets callers sample input after presentation backpressure, including
        // when VSync is enabled. Acquire-only callers can continue using their existing flow.
        // DXGI's default maximum latency for a waitable swapchain is one queued frame.
        swapChainDesc.Flags |= DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
        // Without tearing, a windowed flip-model swapchain is still composed by DWM and presents are
        // throttled to the display refresh rate even with a sync interval of 0.
        m_allowTearing = !m_config.vsync && isFlipModel() && isTearingSupported();
        if (m_allowTearing)
        {
            swapChainDesc.Flags |= DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;
        }

        // Swap chain needs the queue so that it can force a flush on it.
        ComPtr<IDXGIFactory2> dxgiFactory2;
        getDXGIFactory()->QueryInterface(IID_PPV_ARGS(dxgiFactory2.writeRef()));
        if (!dxgiFactory2)
        {
            ComPtr<IDXGISwapChain> swapChain;
            SLANG_D3D_RETURN_ON_FAIL(
                getDXGIFactory()->CreateSwapChain(getOwningDevice(), &swapChainDesc, swapChain.writeRef())
            );
            SLANG_D3D_RETURN_ON_FAIL(getDXGIFactory()->MakeWindowAssociation(m_windowHandle, DXGI_MWA_NO_ALT_ENTER));
            SLANG_D3D_RETURN_ON_FAIL(swapChain->QueryInterface(m_swapChain.writeRef()));
        }
        else
        {
            DXGI_SWAP_CHAIN_DESC1 desc1 = {};
            desc1.BufferCount = swapChainDesc.BufferCount;
            desc1.BufferUsage = swapChainDesc.BufferUsage;
            desc1.Flags = swapChainDesc.Flags;
            desc1.Format = swapChainDesc.BufferDesc.Format;
            desc1.Height = swapChainDesc.BufferDesc.Height;
            desc1.Width = swapChainDesc.BufferDesc.Width;
            desc1.SampleDesc = swapChainDesc.SampleDesc;
            desc1.SwapEffect = swapChainDesc.SwapEffect;
            ComPtr<IDXGISwapChain1> swapChain1;
            SLANG_D3D_RETURN_ON_FAIL(dxgiFactory2->CreateSwapChainForHwnd(
                getOwningDevice(),
                m_windowHandle,
                &desc1,
                nullptr,
                nullptr,
                swapChain1.writeRef()
            ));
            // Presenting with DXGI_PRESENT_ALLOW_TEARING is invalid in exclusive fullscreen, so keep
            // Alt+Enter from switching a tearing swapchain into that mode.
            if (m_allowTearing)
            {
                SLANG_D3D_RETURN_ON_FAIL(dxgiFactory2->MakeWindowAssociation(m_windowHandle, DXGI_MWA_NO_ALT_ENTER));
            }
            SLANG_D3D_RETURN_ON_FAIL(swapChain1->QueryInterface(m_swapChain.writeRef()));
        }

        m_frameLatencyWaitableObject = m_swapChain->GetFrameLatencyWaitableObject();
        if (!m_frameLatencyWaitableObject)
            return SLANG_FAIL;
        createSwapchainTextures(m_config.desiredImageCount);
        return SLANG_OK;
    }

    bool isFlipModel() const
    {
        return m_swapEffect == DXGI_SWAP_EFFECT_FLIP_DISCARD || m_swapEffect == DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    }

    bool isTearingSupported()
    {
        ComPtr<IDXGIFactory5> factory5;
        if (FAILED(getDXGIFactory()->QueryInterface(IID_PPV_ARGS(factory5.writeRef()))))
            return false;
        BOOL allowTearing = FALSE;
        if (FAILED(
                factory5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &allowTearing, sizeof(allowTearing))
            ))
            return false;
        return allowTearing == TRUE;
    }

    void destroySwapchain()
    {
        // A frame slot has no exposed texture ownership; rebuilding discards it directly.
        if (m_frameLatencyWaitableObject)
            CloseHandle(m_frameLatencyWaitableObject);
        m_frameLatencyWaitableObject = nullptr;
        m_frameReady = false;
        m_imageAcquired = false;
        m_textures.clear();
        m_swapChain.setNull();
    }

    virtual SLANG_NO_THROW Result SLANG_MCALL configure(const SurfaceConfig& config) override
    {
        SLANG_RETURN_ON_FAIL(validateConfig(config));
        setConfig(config);
        if (m_config.format == Format::Undefined)
        {
            m_config.format = m_info.preferredFormat;
        }
        if (m_config.usage == TextureUsage::None)
        {
            m_config.usage = m_info.supportedUsage;
        }

        m_configured = false;
        destroySwapchain();
        SLANG_RETURN_ON_FAIL(createSwapchain());
        m_configured = true;

        return SLANG_OK;
    }

    virtual SLANG_NO_THROW Result SLANG_MCALL unconfigure() override
    {
        if (!m_configured)
        {
            return SLANG_OK;
        }

        m_configured = false;
        destroySwapchain();

        return SLANG_OK;
    }

    virtual SLANG_NO_THROW Result SLANG_MCALL waitForNextImage() override
    {
        if (!m_configured || m_imageAcquired)
            return SLANG_FAIL;
        if (m_frameReady)
            return SLANG_OK;

        // Consume the DXGI readiness signal once per frame. A second wait before acquisition
        // must not wait for a presentation that the caller has not submitted yet.
        if (WaitForSingleObject(m_frameLatencyWaitableObject, INFINITE) != WAIT_OBJECT_0)
            return SLANG_FAIL;
        m_frameReady = true;
        return SLANG_OK;
    }

    virtual SLANG_NO_THROW Result SLANG_MCALL acquireNextImage(ITexture** outTexture) override
    {
        *outTexture = nullptr;

        if (!m_configured || m_imageAcquired)
        {
            return SLANG_FAIL;
        }

        uint32_t count;
        m_swapChain->GetLastPresentCount(&count);
        uint32_t index = count % m_textures.size();
        // Only public acquisition begins the interval that requires a matching present.
        m_imageAcquired = true;
        returnComPtrCopy(outTexture, m_textures[index]);
        return SLANG_OK;
    }

    virtual SLANG_NO_THROW Result SLANG_MCALL present() override
    {
        // Reserving a frame slot alone does not give the caller an image to present.
        if (!m_configured || !m_imageAcquired)
        {
            return SLANG_FAIL;
        }

        const auto res = m_swapChain->Present(m_config.vsync ? 1 : 0, m_allowTearing ? DXGI_PRESENT_ALLOW_TEARING : 0);
        // The next frame must wait for its own DXGI readiness signal.
        m_frameReady = false;
        m_imageAcquired = false;

#if SLANG_RHI_ENABLE_AFTERMATH
        // We may want to wait for crash dump completion for some kinds of debugging scenarios
        if (res == DXGI_ERROR_DEVICE_REMOVED || res == DXGI_ERROR_DEVICE_RESET)
        {
            AftermathCrashDumper::waitForDump();
        }
#endif

        return SLANG_FAILED(res) ? SLANG_FAIL : SLANG_OK;
    }

public:
    virtual void createSwapchainTextures(uint32_t count) = 0;
    virtual IDXGIFactory* getDXGIFactory() = 0;
    virtual IUnknown* getOwningDevice() = 0;
    HWND m_windowHandle;
    DXGI_SWAP_EFFECT m_swapEffect;
    bool m_allowTearing = false;
    ComPtr<IDXGISwapChain2> m_swapChain;
    short_vector<RefPtr<Texture>> m_textures;
    // Keep frame-slot readiness separate from public image ownership.
    HANDLE m_frameLatencyWaitableObject = nullptr;
    bool m_frameReady = false;
    bool m_imageAcquired = false;
};

} // namespace rhi
