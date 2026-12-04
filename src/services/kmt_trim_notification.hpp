#pragma once

#include <cstdint>
#include <map>
#include <memory>

namespace x64arm {
struct DXCoreState;
namespace kmt_trim {
struct Completion {
    std::uint64_t event{};
    unsigned pending{};
};
struct Registration {
    std::uint32_t device{};
    std::uint64_t callback{}, context{}, bytes{}, active_thread{};
    bool queued{};
    std::shared_ptr<Completion> completion;
};
using Registrations=std::map<std::uint64_t,std::shared_ptr<Registration>>;
Registrations* get(const std::shared_ptr<DXCoreState>&);
Registrations& ensure(std::shared_ptr<DXCoreState>&);
}
}
