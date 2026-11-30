#pragma once
#include "clr_metadata.hpp"
namespace x64arm::clr {
// ECMA-335 的 #Blob 長度和 SerString 長度共用相同的壓縮無號整數表示。
template <class Source> FileRange length_prefixed(Source &file, FileRange heap, std::uint64_t offset) {
    const auto next = [&] {
        if (offset >= heap.size)
            image_file::invalid();
        return file.integer(heap.offset + offset++, 1);
    };
    auto length = next();
    if (length & 0x80) {
        const auto first = length;
        if ((first & 0xe0) == 0xe0)
            image_file::invalid();
        const unsigned more = (first & 0x40) ? 3 : 1;
        length &= more == 3 ? 0x1fU : 0x3fU;
        for (unsigned i = 0; i < more; ++i)
            length = (length << 8) | next();
    }
    if (length > heap.size - offset)
        image_file::invalid();
    return {heap.offset + offset, length};
}

struct SignatureAttributeTables {
    std::array<std::uint64_t, 56> starts{};
    const std::array<unsigned, 56> &widths;
    const std::array<std::uint32_t, 64> &rows;
    unsigned str, blob, parent, ctor, member_parent, scope, method_list, method_start;
    std::uint64_t row(unsigned t, std::uint64_t rid) const {
        if (!rid || rid > rows[t])
            image_file::invalid();
        return starts[t] + (rid - 1) * widths[t];
    }
};

template <class Source>
FileRange signature_attribute(Source &file, const MetadataStreams &streams, const SignatureAttributeTables &t) {
    const auto matches = [&](std::uint64_t column, std::string_view text) {
        const auto at = file.integer(column, t.str);
        if (at >= streams.strings.size)
            image_file::invalid();
        if (text.size() >= streams.strings.size - at)
            return false;
        for (std::size_t i = 0; i < text.size(); ++i)
            if (file.integer(streams.strings.offset + at + i, 1) != static_cast<unsigned char>(text[i]))
                return false;
        return file.integer(streams.strings.offset + at + text.size(), 1) == 0;
    };
    const auto method_owner = [&](std::uint64_t rid) {
        auto index = rid;
        if (t.rows[5]) {
            for (index = 1; index <= t.rows[5]; ++index)
                if (file.integer(t.row(5, index), t.widths[5]) == rid)
                    break;
            if (index > t.rows[5])
                image_file::invalid();
        }
        std::uint64_t low = 1, high = std::uint64_t{t.rows[2]} + 1;
        while (low < high) {
            const auto mid = low + (high - low) / 2;
            if (file.integer(t.row(2, mid) + t.method_start, t.method_list) <= index)
                low = mid + 1;
            else
                high = mid;
        }
        return t.row(2, low - 1) + 4;
    };
    FileRange result{};
    for (std::uint64_t rid = 1; rid <= t.rows[12]; ++rid) {
        const auto row = t.row(12, rid);
        if (file.integer(row, t.parent) != ((1U << 5) | 14))
            continue; // Assembly 第一列
        const auto ctor = file.integer(row + t.parent, t.ctor), id = ctor >> 3;
        std::uint64_t type_name;
        if ((ctor & 7) == 2) {
            if (!matches(t.row(6, id) + 8, ".ctor"))
                continue;
            type_name = method_owner(id);
        } else if ((ctor & 7) == 3) {
            const auto member = t.row(10, id);
            if (!matches(member + t.member_parent, ".ctor"))
                continue;
            const auto parent = file.integer(member, t.member_parent);
            switch (parent & 7) {
            case 0:
                type_name = t.row(2, parent >> 3) + 4;
                break;
            case 1:
                type_name = t.row(1, parent >> 3) + t.scope;
                break;
            case 3:
                type_name = method_owner(parent >> 3);
                break;
            default:
                continue;
            }
        } else
            image_file::invalid();
        if (!matches(type_name, "AssemblySignatureKeyAttribute") || !matches(type_name + t.str, "System.Reflection"))
            continue;
        if (result.offset)
            image_file::invalid();
        result = length_prefixed(file, streams.blobs, file.integer(row + t.parent + t.ctor, t.blob));
    }
    return result;
}
} // namespace x64arm::clr
