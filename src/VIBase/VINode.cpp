#include "VINode.h"

namespace vi::core {
VINode::VINode() noexcept = default;
VINode::~VINode() = default;

VIVariant* VINode::getInput(std::size_t index) const {
    return inputs_.at(index);
}

void VINode::setInput(std::size_t index, VIVariant* input) {
    inputs_.at(index) = input;
}

VIVariant* VINode::getOutput(std::size_t index) const {
    return outputs_.at(index);
}

void VINode::setOutput(std::size_t index, VIVariant* output) {
    outputs_.at(index) = output;
}

VINodeArgs* VINode::getNodeArg() const {
    return nodeArg_;
}

void VINode::setNodeArg(VINodeArgs* arg) {
    nodeArg_ = arg;
}
}
