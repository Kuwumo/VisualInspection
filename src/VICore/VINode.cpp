#include "VINode.h"

#include <stdexcept>

namespace vi::core {
VINode::~VINode() = default;

void VINode::updateParameters(InputParameters newInputs, OutputParameters newOutputs,
                              VINodeArgs* newArgs) {
    inputs = newInputs;
    outputs = newOutputs;
    args = newArgs;
}

void VINode::initialize() {
    initialize(args ? args->logger : nullptr);
}

void VINode::initialize(vi::log::VILogger* logger) {
    if (!args) {
        throw std::logic_error("Node arguments must be bound before initialization");
    }
    args->logger = logger;
    onInitialize();
}
}
