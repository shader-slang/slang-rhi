#include "testing.h"

using namespace rhi;
using namespace rhi::testing;

namespace {

class GlobalSessionProvider : public ISlangGlobalSessionProvider
{
public:
    explicit GlobalSessionProvider(slang::IGlobalSession* globalSession)
        : m_globalSession(globalSession)
    {
    }

    virtual SLANG_NO_THROW Result SLANG_MCALL getSlangGlobalSession(slang::IGlobalSession** outGlobalSession) override
    {
        callCount++;
        if (!m_globalSession)
            return SLANG_FAIL;
        m_globalSession->addRef();
        *outGlobalSession = m_globalSession;
        return SLANG_OK;
    }

    int callCount = 0;

private:
    slang::IGlobalSession* m_globalSession;
};

DeviceDesc getNewDeviceDesc(IDevice* device, std::vector<const char*>& searchPaths)
{
    DeviceDesc desc = {};
    desc.deviceType = device->getDeviceType();
    searchPaths = getSlangSearchPaths();
    desc.slang.searchPaths = searchPaths.data();
    desc.slang.searchPathCount = searchPaths.size();
    return desc;
}

} // namespace

GPU_TEST_CASE("slang-global-session-provider", ALL)
{
    slang::IGlobalSession* globalSession = device->getSlangSession()->getGlobalSession();
    GlobalSessionProvider provider(globalSession);

    std::vector<const char*> searchPaths;
    DeviceDesc newDeviceDesc = getNewDeviceDesc(device, searchPaths);
    newDeviceDesc.slang.slangGlobalSessionProvider = &provider;
    ComPtr<IDevice> newDevice;
    REQUIRE_CALL(getRHI()->createDevice(newDeviceDesc, newDevice.writeRef()));

    CHECK_EQ(provider.callCount, 1);
    CHECK_EQ(newDevice->getSlangSession()->getGlobalSession(), globalSession);

    ComPtr<IShaderProgram> shaderProgram;
    REQUIRE_CALL(loadProgram(newDevice, "test-compute-trivial", "computeMain", shaderProgram.writeRef()));
}

GPU_TEST_CASE("slang-global-session-provider-precedence", ALL)
{
    // An explicit global session takes precedence over the provider.
    slang::IGlobalSession* globalSession = device->getSlangSession()->getGlobalSession();
    GlobalSessionProvider provider(nullptr);

    std::vector<const char*> searchPaths;
    DeviceDesc newDeviceDesc = getNewDeviceDesc(device, searchPaths);
    newDeviceDesc.slang.slangGlobalSession = globalSession;
    newDeviceDesc.slang.slangGlobalSessionProvider = &provider;
    ComPtr<IDevice> newDevice;
    REQUIRE_CALL(getRHI()->createDevice(newDeviceDesc, newDevice.writeRef()));

    CHECK_EQ(provider.callCount, 0);
    CHECK_EQ(newDevice->getSlangSession()->getGlobalSession(), globalSession);
}

GPU_TEST_CASE("slang-global-session-provider-failure", ALL)
{
    GlobalSessionProvider provider(nullptr);

    std::vector<const char*> searchPaths;
    DeviceDesc newDeviceDesc = getNewDeviceDesc(device, searchPaths);
    newDeviceDesc.slang.slangGlobalSessionProvider = &provider;
    ComPtr<IDevice> newDevice;
    CHECK(SLANG_FAILED(getRHI()->createDevice(newDeviceDesc, newDevice.writeRef())));
    CHECK_EQ(provider.callCount, 1);
}
