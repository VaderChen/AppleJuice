#pragma once
#include <memory>

namespace x64arm {
struct ProcessState;
struct SmartCardState;
std::shared_ptr<SmartCardState>& process_smart_cards(std::shared_ptr<ProcessState>&);
const SmartCardState* process_smart_cards(const std::shared_ptr<ProcessState>&) noexcept;
}
