#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <memory>
#include <string>

namespace x64arm {
using MachineTimeZone=std::array<std::uint8_t,432>; // DYNAMIC_TIME_ZONE_INFORMATION，兩種客體 ABI 相同。
struct MachineTime {
    std::uint64_t filetime{},monotonic{},revision{};
    std::uint32_t increment{10000},adjustment{10000};bool disabled{true};
};
// 時間與速率屬於同一個 sandbox 開機命名空間；單調時鐘不受 SetSystemTime 影響。
class MachineClock {
    struct Storage;std::unique_ptr<Storage> storage_;
    explicit MachineClock(std::unique_ptr<Storage>);
public:
    ~MachineClock();
    static std::shared_ptr<MachineClock> open(const std::string& session,bool host,std::uint64_t monotonic,std::uint64_t filetime);
    std::uint64_t synchronize(std::uint64_t monotonic)const noexcept;
    MachineTime snapshot(std::uint64_t monotonic)const noexcept;
    // 呼叫端剛讀過宿主單調時鐘時使用：宿主時鐘模式直接採用 now，不再讀一次硬體計數器；虛擬時鐘與 snapshot 相同。
    MachineTime snapshot_at(std::uint64_t now)const noexcept;
    std::uint64_t time_zone_revision() const noexcept;
    std::optional<MachineTimeZone> time_zone() const;
    // 持有機器鎖時提交登錄，成功後再一次發布完整快照。
    std::uint32_t set_time_zone(const MachineTimeZone&,bool only_if_empty,const std::function<std::uint32_t()>& commit={});
    void set_time(std::uint64_t monotonic,std::uint64_t filetime);
    void set_adjustment(std::uint64_t monotonic,std::uint32_t adjustment,bool disabled);
};
}
