#pragma once
#include "x64arm/input.hpp"
#include "x64arm/windows_abi.hpp"
#include <map>
#include <memory>

namespace x64arm {
std::span<const WindowsServiceDescriptor> pointer_service_descriptors();
struct PointerDeviceState {
    input::PointerDevice device;
    bool attached{},in_range{};
    std::uint32_t starting_id{};
    bool injected{}; // InjectTouchInput 的虛擬裝置；不隨原生裝置列舉移除。
    std::uint32_t synthetic_type{}; // CreateSyntheticPointerDevice 的 PT_TOUCH／PT_PEN；0 為原生或 InjectTouchInput 裝置。
    std::uint64_t monitor{1}; // 0 代表整個虛擬桌面。
    std::map<std::uint32_t,std::uint32_t> injected_contacts{}; // 呼叫端的 pointerId 對應到裝置的接觸位置。
    enum class Clock { System, Milliseconds, PerformanceCounter };
    Clock injection_clock{Clock::System};
    std::uint64_t injection_ticks{};
    // 指標 ID 與游標 ID 是不同的命名空間。每個接觸位置預留筆尖、橡皮擦兩端的空間。
    std::uint32_t first_cursor() const {return starting_id*2;}
    unsigned cursors_per_contact() const {return device.has_eraser ? 2U : 1U;}
};
struct PointerPacket {
    input::PointerSample sample;
    std::uint64_t device{},window{},thread{},performance{};
    std::uint32_t id{},frame{},flags{},time{},keys{},button_change{};
    std::array<std::int32_t,2> pixel{},himetric{};
    std::array<std::int32_t,4> contact_pixels{};
};
struct PointerInputState {
    std::map<input::Guid,std::uint64_t> identities;
    std::map<std::uint64_t,PointerDeviceState> devices;
    std::map<std::uint64_t,bool> registrations;
    std::map<std::uint32_t,PointerPacket> current;
    struct MessagePacket {
        std::shared_ptr<const std::vector<PointerPacket>> frame;
        std::size_t index{};
        const PointerPacket& pointer() const {return (*frame)[index];}
    };
    std::map<std::uint64_t,MessagePacket> packets;
    std::map<std::uint64_t,std::uint64_t> delivered;
    std::uint32_t next_id{2},frame{};
    // EnableMouseInPointer 的程序狀態：一般桌面程式預設關閉；第一次呼叫決定狀態，之後只接受相同的值。
    bool mouse_in_pointer{},mouse_in_pointer_set{};
    std::uint64_t next_packet{1};
    std::optional<std::uint32_t> allocate_ids(std::uint32_t count,std::uint64_t replacing=0);
};
}
