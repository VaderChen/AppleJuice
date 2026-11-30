#pragma once
#include "image_file_metadata.hpp"

namespace x64arm::clr {
// 唯讀客體控制代碼可持有不可變快照；與宿主檔案 Reader 提供相同的有界讀取契約。
class SnapshotReader {
  public:
    explicit SnapshotReader(std::span<const std::uint8_t> bytes) : bytes_(bytes) {}
    std::size_t size() const { return bytes_.size(); }
    void check(std::uint64_t at, std::uint64_t n) const {
        if (at > size() || n > size() - at)
            image_file::invalid();
    }
    std::uint64_t integer(std::uint64_t at, unsigned n) const {
        if (n > 8)
            image_file::invalid();
        check(at, n);
        std::uint64_t value = 0;
        for (unsigned i = 0; i < n; ++i)
            value |= std::uint64_t{bytes_[at + i]} << (8 * i);
        return value;
    }
    void read(std::uint64_t at, std::span<std::uint8_t> output) const {
        check(at, output.size());
        std::copy_n(bytes_.subspan(at).begin(), output.size(), output.begin());
    }

  private:
    std::span<const std::uint8_t> bytes_;
};
struct FileRange {
    std::uint64_t offset, size;
};

struct AssemblyLayout {
    image_file::PeHeader header{};
    std::uint64_t cor{}, signature_rva{};
    FileRange signature{}, metadata{};
};

struct MetadataStreams {
    FileRange tables{}, blobs{}, strings{};
    bool minimal_delta{}, uncompressed{};
};

// ECMA-335 II.25：從 CLI 標頭定位 BSJB 中繼資料；各串流的偏移以中繼資料根為準。
template <class Source> FileRange metadata_range(Source &file, MetadataStreams *layout = nullptr, AssemblyLayout *assembly = nullptr) {
    using View = image_file::PeMetadataView<Source>;
    const View pe(file, View::Use::DataFile);
    constexpr std::uint32_t readable = 0x40000000U, writable = 0x80000000U;
    const auto &header = pe.header();
    const auto opt = header.at + 24;
    const unsigned dirs = header.magic == 0x10b ? 96 : 112;
    if (file.integer(opt + dirs - 4, 4) <= 14)
        image_file::invalid();
    const auto directory = opt + dirs + 14 * 8;
    const auto rva = file.integer(directory, 4), size = file.integer(directory + 4, 4);
    if (!rva || size < 72)
        image_file::invalid();
    const auto cor = pe.raw_offset(rva, size, readable, writable);
    if (file.integer(cor, 4) < 72 || file.integer(cor + 4, 2) != 2)
        image_file::invalid();
    const auto flags = file.integer(cor + 16, 4);
    if (flags & ~0x3001fU || ((flags & 1) && (flags & 16)))
        image_file::invalid();
    for (unsigned field = 24; field < 72; field += 8) {
        const auto addr = file.integer(cor + field, 4), length = file.integer(cor + field + 4, 4);
        if (!addr && length)
            image_file::invalid();
        if (addr) {
            const auto raw = pe.raw_offset(addr, length, 0, field <= 40 ? writable : 0);
            if (field == 32 && assembly) {
                assembly->signature_rva = addr;
                assembly->signature = {raw, length};
            }
        }
        if ((field == 32 && (flags & 8) && !addr) || ((field == 48 || field == 56) && (flags & 1) && length) ||
            (field == 64 && !(flags & 4) && length))
            image_file::invalid();
    }
    if (flags & 16)
        pe.raw_offset(file.integer(cor + 20, 4), 1);
    const auto md = file.integer(cor + 8, 4), bytes = file.integer(cor + 12, 4);
    if (!md || bytes < 20)
        image_file::invalid();
    const auto start = pe.raw_offset(md, bytes, 0, writable);
    if (file.integer(start, 4) != 0x424a5342U)
        image_file::invalid();
    const auto version_size = file.integer(start + 12, 4);
    if (version_size > bytes - 20)
        image_file::invalid();
    auto cursor = 20 + version_size;
    const auto streams = file.integer(start + cursor - 2, 2);
    if (streams > (bytes - cursor) / 12)
        image_file::invalid();
    std::vector<std::pair<std::uint64_t, std::uint64_t>> ranges;
    for (unsigned n = 0; n < streams; ++n) {
        if (bytes - cursor < 12)
            image_file::invalid();
        const auto offset = file.integer(start + cursor, 4), length = file.integer(start + cursor + 4, 4);
        if (offset > bytes || length > bytes - offset)
            image_file::invalid();
        cursor += 8;
        unsigned name = 0;
        while (name < 32 && name < bytes - cursor && file.integer(start + cursor + name, 1))
            ++name;
        if (!name || name == 32 || name == bytes - cursor)
            image_file::invalid();
        if (layout) {
            std::array<std::uint8_t, 32> text{};
            file.read(start + cursor, std::span{text}.first(name));
            const std::string_view stream(reinterpret_cast<const char *>(text.data()), name);
            FileRange *entry = nullptr;
            if (stream == "#~" || stream == "#-") {
                entry = &layout->tables;
                layout->uncompressed = stream == "#-";
            } else if (stream == "#Blob")
                entry = &layout->blobs;
            else if (stream == "#Strings")
                entry = &layout->strings;
            else if (stream == "#JTD")
                layout->minimal_delta = true;
            if (entry) {
                if (entry->offset)
                    image_file::invalid();
                *entry = {start + offset, length};
            }
        }
        cursor += (name + 4) & ~3U;
        if (cursor > bytes)
            image_file::invalid();
        ranges.emplace_back(offset, offset + length);
    }
    std::sort(ranges.begin(), ranges.end());
    for (const auto &[begin, end] : ranges) {
        if (begin < cursor)
            image_file::invalid();
        cursor = end;
    }
    if (assembly) {
        assembly->header = header;
        assembly->cor = cor;
        assembly->metadata = {start, bytes};
    }
    return {start, bytes};
}
} // namespace x64arm::clr
