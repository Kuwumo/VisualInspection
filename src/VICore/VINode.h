#pragma once

#include "VINodeArgs.h"
#include "vicore_export.h"

#include <array>
#include <cstddef>

namespace vi::core {
struct VIVariant;

// 运行时业务节点。具体工具实现参数校验、执行逻辑和资源管理。
class VINode {
public:
    static constexpr std::size_t inputCount = 256;
    static constexpr std::size_t outputCount = 256;

    using InputParameters = std::array<VIVariant*, inputCount>;
    using OutputParameters = std::array<VIVariant*, outputCount>;

    // 借用调用方提供的参数对象。调用方可在节点空闲时直接修改。
    VINodeArgs* args = nullptr;

    // 输入输出变量由外部创建并管理生命周期，未绑定的槽位为空。
    // 工具将结果写入已绑定的输出变量，变量的持久化由外部负责。
    InputParameters inputs{};
    OutputParameters outputs{};

    VICORE_EXPORT virtual ~VINode();

    // 在空闲时替换输入、输出和节点参数的指针绑定。
    VICORE_EXPORT void updateParameters(InputParameters newInputs, OutputParameters newOutputs,
                                        VINodeArgs* newArgs);

    // 调用方在初始化前创建并绑定参数和变量，并提供工具所需的预分配内存及长度。
    // 无参调用沿用参数中的日志指针。有参调用先更新日志指针，再初始化工具。
    VICORE_EXPORT void initialize();
    VICORE_EXPORT void initialize(vi::log::VILogger* logger);

    virtual void preProcess() = 0;
    virtual void run() = 0;

    // 请求当前 run 协作停止。实现需支持与 run 并发调用，调用方等待 run 退出后再继续。
    virtual void stop() = 0;

    // 一轮预处理成功后，在 run 结束时清理本轮资源，包括被停止或执行失败的情况。
    virtual void postProcess() = 0;

    // 在节点空闲时释放初始化阶段占用的业务资源。对象的销毁由调用方负责。
    virtual void release() = 0;

protected:
    // 初始化成功后可以执行多轮 preProcess、run、postProcess。
    virtual void onInitialize() = 0;
};
}
