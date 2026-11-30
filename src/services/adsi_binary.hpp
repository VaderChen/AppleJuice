#pragma once
#include "x64arm/unicode.hpp"
#include "x64arm/windows_abi.hpp"
#include <algorithm>
#include <charconv>

namespace x64arm::adsi {
inline std::vector<std::uint8_t> encode_binary(const GuestMemory& memory, std::uint64_t address,
                                               std::uint32_t length) {
    memory.check(GuestAddress{address}, length, Access::Read);
    if ((std::uint64_t{length} + 1) * 2 > memory.limit()) throw std::bad_alloc();
    std::vector<std::uint8_t> source(length);
    if (length) memory.read(GuestAddress{address}, source);
    const auto literal = [](std::uint8_t c) {
        return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
    };
    const auto escaped = static_cast<std::uint64_t>(std::count_if(
        source.begin(), source.end(), [&](auto byte) { return !literal(byte); }));
    const auto bytes = (length + 2 * escaped + 1) * 2;
    if (bytes > memory.limit()) throw std::bad_alloc();
    std::vector<std::uint8_t> output(bytes);
    constexpr std::uint8_t hex[] = "0123456789ABCDEF";
    std::size_t offset = 0;
    const auto put = [&](std::uint8_t byte) { output[offset] = byte; offset += 2; };
    for (const auto byte : source) {
        if (literal(byte)) put(byte);
        else {
            put('\\');
            put(hex[byte >> 4]);
            put(hex[byte & 15]);
        }
    }
    return output;
}

inline std::vector<std::uint8_t> decode_binary(const GuestMemory& memory, std::uint64_t address) {
    // LDAP 篩選器中的文字使用 UTF-8，反斜線後的兩位十六進位數則表示一個原始位元組。
    const auto text = utf16_to_utf8(read_utf16(memory, GuestAddress{address}, memory.limit() / 2));
    std::vector<std::uint8_t> bytes;
    bytes.reserve(text.size());
    for (std::size_t i = 0; i < text.size();) {
        const auto c = text[i++];
        if (c != '\\') {
            bytes.push_back(static_cast<std::uint8_t>(c));
            continue;
        }
        if (text.size() - i < 2) throw std::invalid_argument("ADSI 二進位跳脫序列不完整");
        const auto end = text.data() + i + 2;
        unsigned value = 0;
        const auto parsed = std::from_chars(text.data() + i, end, value, 16);
        if (parsed.ec != std::errc{} || parsed.ptr != end)
            throw std::invalid_argument("ADSI 二進位跳脫序列含非十六進位字元");
        bytes.push_back(static_cast<std::uint8_t>(value));
        i += 2;
    }
    return bytes;
}

template<class Allocate, class Release>
std::uint32_t binary_call(GuestMemory& memory, const WindowsCall& call, bool encode, bool x86,
                          Allocate allocate, Release release) {
    constexpr std::uint32_t invalid = 0x80070057U, no_memory = 0x8007000eU, bad_pointer = 0x80004003U;
    const auto width = static_cast<std::uint8_t>(x86 ? 32 : 64);
    const auto source = call(0), output = call(encode ? 2 : 1), size_output = encode ? 0 : call(2);
    if (!output || (!encode && !size_output)) return invalid;
    std::uint64_t block = 0;
    try {
        memory.check(GuestAddress{output}, width / 8, Access::Write);
        if (!encode) memory.check(GuestAddress{size_output}, 4, Access::Write);
        memory.store(GuestAddress{output}, width, 0);
        if (!encode) memory.store(GuestAddress{size_output}, 32, 0);
        if (!source) return invalid;
        const auto bytes = encode ? encode_binary(memory, source, static_cast<std::uint32_t>(call(1)))
                                  : decode_binary(memory, source);
        if (!encode && bytes.size() > UINT32_MAX) return no_memory;
        block = allocate(bytes.size());
        if (!block) return no_memory;
        if (!bytes.empty()) memory.write(GuestAddress{block}, bytes);
        if (!encode) memory.store(GuestAddress{size_output}, 32, bytes.size());
        memory.store(GuestAddress{output}, width, block);
        return 0;
    } catch (const MemoryFault&) {
        if (block) release(block);
        return bad_pointer;
    } catch (const std::bad_alloc&) {
        if (block) release(block);
        return no_memory;
    } catch (const std::invalid_argument&) {
        return invalid;
    }
}
}
