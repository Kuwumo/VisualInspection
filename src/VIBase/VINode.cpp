// 作者：YJ
// 修改时间：2026-12-11

#include "VINode.h"
#include "VIBaseLog.h"

namespace vi::core {
VINode::VINode() noexcept = default;
VINode::~VINode() = default;

const VIVariant* VINode::getInput(std::size_t index) const {
    return inputs_.at(index);
}

VIVariant* VINode::getOutput(std::size_t index) const {
    return outputs_.at(index);
}

const std::array<const VIVariant*, VINode::inputCount>& VINode::getInputs() const noexcept {
    return inputs_;
}

void VINode::setInputs(const std::array<VIVariant*, inputCount>& inputs) noexcept {
    for (std::size_t i = 0; i < inputCount; ++i) inputs_[i] = inputs[i];
    logBase(0, "节点输入槽位已更新", __FILE__, __LINE__);
}

const std::array<VIVariant*, VINode::outputCount>& VINode::getOutputs() const noexcept {
    return outputs_;
}

void VINode::setOutputs(const std::array<VIVariant*, outputCount>& outputs) noexcept {
    outputs_ = outputs;
    logBase(0, "节点输出槽位已更新", __FILE__, __LINE__);
}

VINodeArgs* VINode::getNodeArg() const {
    return nodeArg_;
}

void VINode::setNodeArg(VINodeArgs* arg) {
    nodeArg_ = arg;
    logBase(0, arg ? "节点参数已绑定" : "节点参数已解除", __FILE__, __LINE__);
}
}
