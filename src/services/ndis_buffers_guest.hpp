#pragma once
#include "x64arm/windows_address_layout.hpp"
#include <string>
#include <string_view>

namespace x64arm::ndis_buffers {
inline constexpr auto image_address(bool x86) {
    constexpr unsigned slot=54;
    static_assert(slot<windows_address_layout::private_code_slots);
    return windows_address_layout::private_code_address(x86?ExecutionMode::X86:ExecutionMode::X64,slot);
}
inline bool handles(std::string_view family,std::string_view symbol) {
    if(family=="ndis.sys")return true;
    return family=="ntoskrnl.exe" && (symbol=="MmCreateMdl" || symbol=="MmSizeOfMdl" ||
        symbol=="IoAllocateMdl" || symbol=="IoFreeMdl" || symbol=="IoBuildPartialMdl" ||
        symbol=="MmMapLockedPages");
}
template<class Images>
inline GuestAddress lookup(const Images& images,bool x86,std::string_view symbol) {
    const auto base=image_address(x86);
    const auto image=images.find(base);
    if(image==images.end())return GuestAddress{};
    const auto& names=image->second.export_names;
    const auto entry=names.find(symbol.starts_with("Ndis") || symbol.starts_with("NDIS_")?std::string(symbol):"guest_"+std::string(symbol));
    return entry==names.end()?GuestAddress{}:GuestAddress{base+entry->second};
}
}
