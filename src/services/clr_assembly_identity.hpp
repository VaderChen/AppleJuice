#pragma once
#include "clr_signature_attribute.hpp"

namespace x64arm::clr {
struct AssemblyFiles {
    std::uint64_t first{};
    std::uint32_t count{}, algorithm{};
    unsigned width{}, strings{}, blobs{};
};
// ECMA-335 II.22、II.24。先由列數算出簡單與編碼索引寬度，再定位 Assembly.PublicKey。
template <class Source> FileRange assembly_public_key(Source &file, const MetadataStreams &streams, FileRange *attribute, AssemblyFiles *files = nullptr) {
    if (streams.minimal_delta && !streams.uncompressed)
        image_file::invalid();
    const auto table = streams.tables;
    std::uint64_t cursor{};
    const auto take = [&](std::uint64_t length) {
        if (length > table.size - cursor)
            image_file::invalid();
        const auto at = table.offset + cursor;
        cursor += length;
        return at;
    };
    const auto header = take(24);
    const auto flags = file.integer(header + 6, 1);
    const auto valid = file.integer(header + 8, 8);
    std::array<std::uint32_t, 64> rows{};
    for (unsigned t = 0; t < rows.size(); ++t)
        if (valid & (std::uint64_t{1} << t))
            rows[t] = static_cast<std::uint32_t>(file.integer(take(4), 4));
    if (flags & 0x40)
        take(4);
    if (rows[32] != 1)
        image_file::invalid();
    const auto index = [&](unsigned t) { return streams.minimal_delta || rows[t] >= 65536 ? 4U : 2U; };
    const auto coded = [&](unsigned bits, std::initializer_list<unsigned> tables) {
        for (auto t : tables)
            if (streams.minimal_delta || rows[t] >= (1U << (16 - bits)))
                return 4U;
        return 2U;
    };
    const auto list = [&](unsigned ptr, unsigned target) { return std::max(index(ptr), index(target)); };
    const auto heap = [&](unsigned bit) { return (flags & bit) || streams.minimal_delta ? 4U : 2U; };
    const auto str = heap(1), guid = heap(2), blob = heap(4);
    const auto type = coded(2, {2, 1, 27}), method = coded(1, {6, 10});
    const auto attributed = coded(5, {6, 4, 1, 2, 8, 9, 10, 0, 14, 23, 20, 17, 26, 27, 32, 35, 38, 39, 40, 42, 44, 43});
    const auto implementation = coded(2, {38, 35, 39});
    const auto assembly_ref = 12 + 2 * blob + 2 * str;
    const auto debug_parent = coded(5, {6,4,1,2,8,9,10,0,14,23,20,17,26,27,32,35,38,39,40,42,44,43,48,50,51,52,53});
    const std::array<unsigned, 56> widths{
        2 + str + 3 * guid,                         // Module
        coded(2, {0,26,35,1}) + 2 * str,           // TypeRef
        4 + 2 * str + type + list(3,4) + list(5,6), // TypeDef
        index(4), 2 + str + blob,                   // FieldPtr、Field
        index(6), 8 + str + blob + list(7,8),       // MethodPtr、MethodDef
        index(8), 4 + str,                          // ParamPtr、Param
        index(2) + type,                            // InterfaceImpl
        coded(3, {2,1,26,6,27}) + str + blob,       // MemberRef
        2 + coded(2, {4,8,23}) + blob,              // Constant
        attributed + coded(3, {6,10}) + blob,       // CustomAttribute
        coded(1, {4,8}) + blob,                     // FieldMarshal
        2 + coded(2, {2,6,32}) + blob,              // DeclSecurity
        6 + index(2), 4 + index(4), blob,           // ClassLayout、FieldLayout、StandAloneSig
        index(2) + list(19,20), index(20), 2 + str + type, // EventMap、EventPtr、Event
        index(2) + list(22,23), index(23), 2 + str + blob, // PropertyMap、PropertyPtr、Property
        2 + index(6) + coded(1, {20,23}),           // MethodSemantics
        index(2) + 2 * method, str, blob,           // MethodImpl、ModuleRef、TypeSpec
        2 + coded(1, {4,6}) + str + index(26),      // ImplMap
        4 + index(4), 8, 4,                         // FieldRVA、ENCLog、ENCMap
        16 + blob + 2 * str, 4, 12,                 // Assembly、AssemblyProcessor、AssemblyOS
        assembly_ref, 4 + index(35), 12 + index(35),// AssemblyRef、AssemblyRefProcessor、AssemblyRefOS
        4 + str + blob,                             // File
        8 + 2 * str + implementation,               // ExportedType
        8 + str + implementation, 2 * index(2),     // ManifestResource、NestedClass
        4 + coded(1, {2,6}) + str,                  // GenericParam
        method + blob, index(42) + type,            // MethodSpec、GenericParamConstraint
        0, 0, 0,                                    // 保留表號
        2 * blob + 2 * guid, index(48) + blob,       // Document、MethodDebugInformation
        index(6) + index(53) + index(51) + index(52) + 8, // LocalScope
        4 + str, str + blob, index(53) + blob,       // LocalVariable、LocalConstant、ImportScope
        2 * index(6), debug_parent + guid + blob     // StateMachineMethod、CustomDebugInformation
    };
    SignatureAttributeTables tables{{}, widths, rows, str, blob, attributed, coded(3,{6,10}),
        coded(3,{2,1,26,6,27}), coded(2,{0,26,35,1}), list(5,6), widths[2]-list(5,6)};
    std::uint64_t row{};
    for (unsigned t = 0; t < rows.size(); ++t) {
        if (!(valid & (std::uint64_t{1} << t)))
            continue;
        if (t >= widths.size() || !widths[t])
            image_file::invalid();
        const auto start = take(std::uint64_t{rows[t]} * widths[t]);
        tables.starts[t] = start;
        if (t == 32)
            row = start;
    }
    if (files)
        *files = {tables.starts[38], rows[38], static_cast<std::uint32_t>(file.integer(row,4)), widths[38], str, blob};
    if (attribute) *attribute = signature_attribute(file, streams, tables);
    const auto offset = file.integer(row + 16, blob);
    return offset ? length_prefixed(file, streams.blobs, offset) : FileRange{};
}
template <class Source> FileRange assembly_public_key(Source &file) {
    MetadataStreams streams;
    metadata_range(file, &streams);
    return assembly_public_key(file, streams, nullptr);
}
} // namespace x64arm::clr
