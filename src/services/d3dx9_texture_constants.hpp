#pragma once
#include "d3dx9_constants.hpp"
#include <bit>
#include <cmath>
namespace x64arm::d3dx9 {
inline std::vector<std::uint8_t> texture_defaults(const Constants &table) {
    size_t size = 0;
    for (auto id : table.roots) {
        const auto &c = table.nodes[id];
        if (c.set != 2 || c.index > 65535 || c.registers > 65536 - c.index)
            throw std::invalid_argument("Invalid TX constant registers");
        size = std::max(size, size_t(c.index + c.registers) * 16);
    }
    std::vector<std::uint8_t> bytes(size);
    for (auto id : table.roots) {
        const auto &c = table.nodes[id];
        if (!c.default_offset)
            continue;
        const size_t length = size_t(c.registers) * 16;
        if (c.default_offset > table.data.size() || length > table.data.size() - c.default_offset)
            throw std::invalid_argument("Invalid TX constant defaults");
        std::memcpy(bytes.data() + c.index * 16, table.data.data() + c.default_offset, length);
    }
    return bytes;
}
// 依 CTAB 的葉節點將連續輸入值寫回 float4 暫存器；結構成員與矩陣均保留暫存器填補。
template <class Value>
void texture_values(const Constants &table, unsigned id, std::span<std::uint8_t> storage, unsigned &cursor,
                    unsigned limit, Value &&value) {
    const auto &c = table.nodes.at(id);
    if (!c.array.empty() || !c.members.empty()) {
        for (auto child : c.array.empty() ? c.members : c.array)
            texture_values(table, child, storage, cursor, limit, value);
        return;
    }
    for (unsigned row = 0; row < c.rows; ++row)
        for (unsigned col = 0; col < c.columns; ++col) {
            if (cursor == limit)
                return;
            const unsigned reg = c.klass == 3 ? col : row, component = c.klass == 3 ? row : col;
            const float converted = value(cursor++, c.type, row, col);
            if (reg >= c.registers)
                continue;
            const size_t off = size_t(c.index + reg) * 16 + component * 4;
            if (off + 4 > storage.size())
                throw std::invalid_argument("Invalid TX register offset");
            std::memcpy(storage.data() + off, &converted, 4);
        }
}
} // namespace x64arm::d3dx9
