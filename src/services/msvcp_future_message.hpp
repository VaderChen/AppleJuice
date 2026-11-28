#pragma once

namespace x64arm::msvcp_future {
inline constexpr const char* messages[]{"broken promise","future already retrieved","promise already satisfied","no state"};
constexpr const char* message(unsigned code, unsigned first=1) {
    const unsigned index=code-first;
    return index<sizeof(messages)/sizeof(*messages) ? messages[index] : nullptr;
}
}
