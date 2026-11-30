#pragma once
#include <algorithm>
#include "mpr_state.hpp"
#include "x64arm/unicode.hpp"
#include "x64arm/windows_abi.hpp"

namespace x64arm::adsi {
// 目錄服務與 WNet 各自保存錯誤資料，兩者的生命期皆跟隨客體執行緒。
template<class SystemMessage>
std::uint32_t provider_error(GuestMemory& memory, const WindowsCall& call, bool setting,
                             MprState& state, std::uint64_t thread, SystemMessage system_message) {
    constexpr std::uint32_t extended_error = 1208;  // ERROR_EXTENDED_ERROR
    constexpr std::uint32_t invalid = 0x80070057U, pointer_error = 0x80004003U, no_memory = 0x8007000eU;
    try {
        if (setting) {
            const auto code = static_cast<std::uint32_t>(call(0));
            const auto text = [&](std::uint64_t address) {
                return address ? read_utf16(memory, GuestAddress{address}, memory.limit() / 2) : std::u16string{};
            };
            // 延伸錯誤由 provider 描述。Windows 已知代碼使用系統的訊息資源。
            auto description = code == extended_error ? std::u16string{} : system_message(code);
            if (description.empty()) description = text(call(1));
            MprState::ExtendedError value{code, std::move(description), text(call(2))};
            state.errors[thread].directory = std::move(value);
            return 0;
        }
        const auto code = call(0), description = call(1), provider = call(3);
        const auto description_size = static_cast<std::uint32_t>(call(2));
        const auto provider_size = static_cast<std::uint32_t>(call(4));
        if (!code || (!description && description_size) || (!provider && provider_size)) return invalid;
        const MprState::ExtendedError empty;
        const auto found = state.errors.find(thread);
        const auto& record = found == state.errors.end() ? empty : found->second.directory;
        const auto bounded = [](std::u16string_view text, std::uint32_t capacity) {
            if (!capacity) return std::vector<std::uint8_t>{};
            auto count = std::min<std::size_t>(text.size(), capacity - 1U);
            if (count && count < text.size() && text[count-1] >= 0xd800 && text[count-1] <= 0xdbff &&
                text[count] >= 0xdc00 && text[count] <= 0xdfff) --count;
            return utf16_bytes(text.substr(0, count));
        };
        const auto message = bounded(record.description, description_size);
        const auto name = bounded(record.provider, provider_size);
        memory.check(GuestAddress{code}, 4, Access::Write);
        if (!message.empty()) memory.check(GuestAddress{description}, message.size(), Access::Write);
        if (!name.empty()) memory.check(GuestAddress{provider}, name.size(), Access::Write);
        memory.store(GuestAddress{code}, 32, record.code);
        if (!message.empty()) memory.write(GuestAddress{description}, message);
        if (!name.empty()) memory.write(GuestAddress{provider}, name);
        return 0;
    } catch (const MemoryFault&) {
        return pointer_error;
    } catch (const std::bad_alloc&) {
        return no_memory;
    } catch (const std::invalid_argument&) {
        return invalid;
    }
}
}
