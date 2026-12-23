#include "VIBase/VIPluginAPI.h"
#include <atomic>

#if defined(FIXTURE_Old)
VI_PLUGIN_EXPORT unsigned int VI_PLUGIN_CALL getApiVersion() noexcept { return 1; }
#elif defined(FIXTURE_Missing)
VI_PLUGIN_EXPORT unsigned int VI_PLUGIN_CALL getApiVersion() noexcept { return vi::plugin::apiVersion; }
#else
namespace {
std::atomic<int> live{0}, runs{0}, released{0}, destroyed{0};
class TestNode final : public vi::core::VINode {
public:
    TestNode() {
#ifdef FIXTURE_Throw
        throw 1;
#endif
        ++live;
    }
    ~TestNode() override { --live; ++destroyed; }
    void initialize() override {}
    void preProcess() override {}
    void run() override { ++runs; }
    void stop() override {}
    void postProcess() override {}
    void release() override { ++released; }
};
}
VI_EXPORT_NODE(TestNode)
VI_PLUGIN_EXPORT int counts(int i) {
    switch (i) {
    case 0: return live;
    case 1: return runs;
    case 2: return released;
    default: return destroyed;
    }
}
#endif
