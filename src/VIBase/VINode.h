// 作者：YJ
// 修改时间：2026-12-14

#pragma once

#include "VINodeArgs.h"
#include "vibase_export.h"

#include <array>
#include <cstddef>

namespace vi::core {
struct VIBASE_EXPORT VIVariant;

// 节点开发者从 VINode 派生，并实现初始化、执行和资源管理。
class VIBASE_EXPORT VINode {
public:
    static constexpr std::size_t inputCount = 256;
    static constexpr std::size_t outputCount = 256;
    VINode() noexcept;
    virtual ~VINode();

    // 参数对象和变量由调用方创建并管理生命周期，输出变量也由调用方负责持久化。
    // 返回指向外部变量的指针。输入只读，输出可写，未绑定的槽位返回 nullptr。
    // 下标超出对应数组范围时抛出 std::out_of_range。
    const VIVariant* getInput(std::size_t index) const;
    VIVariant* getOutput(std::size_t index) const;

    // 调用方可在节点空闲时整组绑定槽位，nullptr 表示未绑定。
    void setInputs(const std::array<VIVariant*, inputCount>& inputs) noexcept;
    void setOutputs(const std::array<VIVariant*, outputCount>& outputs) noexcept;

    // 未绑定时返回 nullptr。节点空闲时可绑定参数对象或传入 nullptr 解除绑定。
    VINodeArgs* getNodeArg() const;
    void setNodeArg(VINodeArgs* arg);

    // 调用方先绑定工具所需的节点参数和输入输出变量，再调用 initialize()。
    // 如工具需要预分配内存，调用方通过 VINodeArgs 提供内存地址和大小。
    // 派生类负责校验所需参数并初始化业务资源，可通过 getNodeArg() 取得参数后访问 logger。
    // 创建时槽位可能仍为 Unknown。初始化失败时抛出异常，并允许稍后重试或释放。
    // 成功后可执行多轮 preProcess、run、stop、postProcess。每轮应重新获取可能变更的槽位指针。
    virtual void initialize() = 0;

    virtual void preProcess() = 0;
    virtual void run() = 0; 

    // 每次 run 都对应一次 stop。正常时在 run 返回后调用，主动停止时可能与 run 并发。
    // 两者都退出后才执行 postProcess。
    virtual void stop() = 0;

    // 一轮预处理成功后，在 run 结束时清理本轮资源，包括被停止或执行失败的情况。
    virtual void postProcess() = 0;

    // 在节点空闲时释放初始化阶段占用的业务资源。
    // 节点对象由创建它的模块销毁。
    virtual void release() = 0;

protected:
    const std::array<const VIVariant*, inputCount>& getInputs() const noexcept;
    const std::array<VIVariant*, outputCount>& getOutputs() const noexcept;

private:
    std::array<const VIVariant*, inputCount> inputs_{};
    std::array<VIVariant*, outputCount> outputs_{};
    VINodeArgs* nodeArg_ = nullptr;
};
}
