#pragma once
#include "clr_metadata.hpp"
#include "x64arm/memory.hpp"

namespace x64arm::clr {
// 呼叫端提供的是檔案映射，區段資料仍使用檔案偏移。依需要讀入，避免依宣告長度配置宿主記憶體。
class GuestImageReader {
  public:
    GuestImageReader(const GuestMemory &memory, std::uint64_t base, std::uint32_t length, bool small)
        : memory_(memory), base_(base), length_(length) {
        if (length && length - 1 > (small ? UINT32_MAX : UINT64_MAX) - base)
            image_file::invalid();
    }
    std::uint64_t size() const { return length_; }
    void check(std::uint64_t at, std::uint64_t n) const {
        if (at > length_ || n > length_ - at)
            image_file::invalid();
    }
    void read(std::uint64_t at, std::span<std::uint8_t> output) const {
        check(at, output.size());
        memory_.read(GuestAddress{base_ + at}, output);
    }
    std::uint64_t integer(std::uint64_t at, unsigned n) const {
        std::array<std::uint8_t, 8> bytes{};
        if (n > bytes.size())
            image_file::invalid();
        read(at, std::span{bytes}.first(n));
        return SnapshotReader(bytes).integer(0, n);
    }

  private:
    const GuestMemory &memory_;
    std::uint64_t base_, length_;
};

template <class Source> AssemblyLayout assembly_layout(Source &file) {
    AssemblyLayout layout;
    metadata_range(file, nullptr, &layout);
    return layout;
}

struct BlobPiece {
    FileRange range;
    bool zero;
};
struct AssemblyBlob {
    std::vector<BlobPiece> pieces;
    std::uint32_t size{};
};

// GetBlob 保留區段內的強式名稱簽章；依區段表順序串接，PE 校驗和與憑證目錄欄位歸零。
template <class Source> AssemblyBlob assembly_blob(Source &file, const image_file::PeHeader &header, FileRange excluded = {}) {
    const auto opt = header.at + 24;
    const unsigned directories = header.magic == 0x10b ? 96 : 112;
    const auto checksum = opt + 64, security = opt + directories + 4 * 8;
    const auto fixed_end = opt + directories + 16 * 8, sections = opt + header.optional_size;
    AssemblyBlob result;
    const auto append = [&](std::uint64_t at, std::uint64_t n, bool zero = false) {
        if (n > UINT32_MAX - result.size)
            image_file::invalid();
        file.check(at, n);
        if (n) {
            result.pieces.push_back({{at, n}, zero});
            result.size += static_cast<std::uint32_t>(n);
        }
    };
    append(0, checksum);
    append(checksum, 4, true);
    append(checksum + 4, security - (checksum + 4));
    append(security, 8, true);
    append(security + 8, fixed_end - (security + 8));
    append(sections, header.sections * 40U);
    for (unsigned i = 0; i < header.sections; ++i) {
        const auto section = sections + i * 40;
        const auto at = file.integer(section + 20, 4), size = file.integer(section + 16, 4);
        if (excluded.size && excluded.offset >= at && excluded.offset - at < size) {
            const auto prefix = excluded.offset - at;
            if (excluded.size > size - prefix) image_file::invalid();
            append(at, prefix);
            append(excluded.offset + excluded.size, size - prefix - excluded.size);
        } else append(at, size);
    }
    return result;
}

template <class Source> AssemblyBlob assembly_blob(Source &file) {
    return assembly_blob(file, assembly_layout(file).header);
}

template <class Source> AssemblyLayout comparison_layout(Source &file) {
    auto layout = assembly_layout(file);
    const auto sig = layout.signature;
    if (sig.size && sig.offset < layout.cor + 72 && layout.cor < sig.offset + sig.size)
        image_file::invalid();
    return layout;
}

// 比對完整檔案，即使差異位於標頭對齊區或檔尾也要辨識。兩檔的簽章配置必須一致。
template <class A, class B>
unsigned compare_assemblies(A &a, const AssemblyLayout &first, B &b, const AssemblyLayout &second) {
    if (a.size() != b.size() || first.header.magic != second.header.magic ||
        first.signature_rva != second.signature_rva || first.signature.size != second.signature.size)
        return 0;
    const std::array<FileRange, 3> ignored{{first.signature, {first.cor + 16, 4}, {first.header.at + 24 + 64, 4}}};
    std::array<std::uint8_t, 16384> left, right;
    unsigned result = 1;
    for (std::uint64_t pos = 0; pos < a.size();) {
        const auto count = static_cast<std::size_t>(std::min<std::uint64_t>(left.size(), a.size() - pos));
        const auto lhs = std::span{left}.first(count), rhs = std::span{right}.first(count);
        a.read(pos, lhs);
        b.read(pos, rhs);
        auto it = lhs.begin();
        while (it != lhs.end()) {
            const auto i = static_cast<std::size_t>(it - lhs.begin());
            it = std::mismatch(it, lhs.end(), rhs.subspan(i).begin()).first;
            if (it == lhs.end())
                break;
            const auto at = pos + static_cast<std::size_t>(it - lhs.begin());
            const auto region =
                std::ranges::find_if(ignored, [at](FileRange r) { return at >= r.offset && at - r.offset < r.size; });
            if (region == ignored.end())
                return 0;
            result = 2;
            it = lhs.subspan(
                        static_cast<std::size_t>(std::min<std::uint64_t>(count, region->offset + region->size - pos)))
                     .begin();
        }
        pos += count;
    }
    return result;
}
} // namespace x64arm::clr
