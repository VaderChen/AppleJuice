#pragma once
#include "lzx_decoder.hpp"
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace x64arm::chm {
using Bytes = std::span<const std::uint8_t>;

[[noreturn]] inline void invalid() { throw std::invalid_argument("CHM 目錄或資料區段無效"); }

inline Bytes range(Bytes data, std::uint64_t offset, std::uint64_t size) {
    if (offset > data.size() || size > data.size() - offset)
        invalid();
    return data.subspan(static_cast<std::size_t>(offset), static_cast<std::size_t>(size));
}
inline std::uint32_t u32(Bytes data, std::size_t offset) {
    return lzx::little32(range(data, offset, 4));
}
inline std::uint64_t u64(Bytes data, std::size_t offset) {
    return u32(data, offset) | (std::uint64_t{u32(data, offset+4)} << 32);
}
inline unsigned u16(Bytes data, std::size_t offset) {
    const auto bytes = range(data, offset, 2);
    return bytes[0] | (unsigned{bytes[1]} << 8);
}
inline std::string_view text(Bytes data) {
    return {reinterpret_cast<const char*>(data.data()), data.size()};
}
inline std::string_view zstring(Bytes data) {
    const auto value = text(data);
    return value.substr(0, value.find('\0'));
}
inline std::uint64_t encoded(Bytes data, std::size_t& offset) {
    std::uint64_t value = 0;
    for (unsigned i = 0; i < 10; ++i) {
        if (offset == data.size() || value > (std::numeric_limits<std::uint64_t>::max() >> 7))
            invalid();
        const unsigned next = data[offset++];
        value = (value << 7) | (next & 127);
        if (!(next & 128))
            return value;
    }
    invalid();
}

struct CaseLess {
    using is_transparent = void;
    static unsigned char fold(unsigned char value) {
        return value >= 'A' && value <= 'Z' ? value + ('a' - 'A') : value;
    }
    bool operator()(std::string_view a, std::string_view b) const {
        return std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end(),
            [](unsigned char l, unsigned char r){return fold(l) < fold(r);});
    }
};

class Archive {
    struct Entry { std::uint64_t section, offset, size; };
    static constexpr std::uint64_t max_output = 256ULL * 1024 * 1024;
    static constexpr std::string_view storage = "::DataSpace/Storage/MSCompressed/";
    std::vector<std::uint8_t> bytes_;
    std::map<std::string, Entry, CaseLess> entries_;
    std::uint64_t content_at_{}, compressed_at_{}, unpacked_size_{};
    std::uint32_t reset_frames_{}, window_size_{};
    std::vector<std::uint64_t> frames_;
    std::string title_, topic_, contents_, index_;
    std::uint32_t language_{};

    Bytes section_zero(const Entry& entry) const {
        if (entry.section != 0)
            invalid();
        return range(range(bytes_, content_at_, bytes_.size()-content_at_), entry.offset, entry.size);
    }

    void directory() {
        const Bytes bytes = bytes_;
        if (text(range(bytes, 0, 4)) != "ITSF")
            invalid();
        const auto version = u32(bytes, 4);
        if ((version != 2 && version != 3) || u32(bytes, 8) < (version == 3 ? 0x60U : 0x58U))
            invalid();
        const auto directory_at = u64(bytes, 0x48);
        const auto dir = range(bytes, directory_at, u64(bytes, 0x50));
        content_at_ = version == 3 ? u64(bytes, 0x58) : directory_at + dir.size();
        if (content_at_ < directory_at + dir.size() || content_at_ > bytes_.size() ||
            text(range(dir, 0, 4)) != "ITSP" || u32(dir, 4) != 1)
            invalid();
        const auto header_size = u32(dir, 8);
        const auto page_size = u32(dir, 0x10);
        const auto pages = u32(dir, 0x2c);
        if (header_size < 0x54 || page_size < 22)
            invalid();
        const auto listing = range(dir, header_size, std::uint64_t{pages} * page_size);
        for (std::uint32_t page_index = 0; page_index < pages; ++page_index) {
            const auto page = range(listing, std::uint64_t{page_index} * page_size, page_size);
            const auto signature = text(page.first(4));
            if (signature == "PMGI")
                continue; // 索引頁沒有檔案條目。
            if (signature != "PMGL")
                invalid();
            const auto free = u32(page, 4);
            if (free < 2 || free > page_size - 20)
                invalid();
            const auto records = page.first(page_size - free);
            const auto count = u16(page, page_size - 2);
            std::size_t at = 20;
            for (unsigned index = 0; index < count; ++index) {
                const auto length = encoded(records, at);
                const auto name = text(range(records, at, length));
                at += name.size();
                if (name.empty() || name.find('\0') != name.npos)
                    invalid();
                const Entry entry{encoded(records, at), encoded(records, at), encoded(records, at)};
                if (entry.section == 0)
                    (void)section_zero(entry);
                entries_.try_emplace(std::string(name), entry);
            }
        }
    }

    void compression() {
        const auto content = entries_.find(std::string(storage) + "Content");
        if (content == entries_.end()) {
            if (std::ranges::any_of(entries_, [](const auto& item){return item.second.section == 1;}))
                invalid();
            return;
        }
        const auto control = entries_.find(std::string(storage) + "ControlData");
        const auto resets = entries_.find(std::string(storage) +
            "Transform/{7FC28940-9D31-11D0-9B27-00A0C91E9C7C}/InstanceData/ResetTable");
        if (control == entries_.end() || resets == entries_.end())
            invalid();
        const auto info = section_zero(control->second);
        if (text(range(info, 4, 4)) != "LZXC")
            invalid();
        const auto version = u32(info, 8);
        if (version != 1 && version != 2)
            invalid();
        const auto unit = version == 2 ? lzx::frame_size : 1;
        const auto reset = std::uint64_t{u32(info, 12)} * unit;
        const auto window = std::uint64_t{u32(info, 16)} * unit;
        if (!reset || reset > max_output || reset % lzx::frame_size ||
            window < (1U << 15) || window > (1U << 21) || !std::has_single_bit(window))
            invalid();
        reset_frames_ = static_cast<std::uint32_t>(reset / lzx::frame_size);
        window_size_ = static_cast<std::uint32_t>(window);
        const auto table = section_zero(resets->second);
        const auto count = u32(table, 4), width = u32(table, 8), start = u32(table, 12);
        unpacked_size_ = u64(table, 16);
        const auto packed_size = u64(table, 24);
        if (u32(table, 0) != 2 || (width != 4 && width != 8) || start < 40 ||
            u64(table, 32) != lzx::frame_size || packed_size > section_zero(content->second).size() ||
            !unpacked_size_ || unpacked_size_ > max_output)
            invalid();
        const auto needed = (unpacked_size_ + lzx::frame_size - 1) / lzx::frame_size;
        if (count != needed && count != needed+1)
            invalid();
        const auto offsets = range(table, start, std::uint64_t{count} * width);
        frames_.reserve(needed+1);
        for (std::size_t i = 0; i < count; ++i) {
            const auto offset = width == 8 ? u64(offsets, i*width) : u32(offsets, i*width);
            if (offset > packed_size || (!i && offset) || (i && offset <= frames_.back()))
                invalid();
            frames_.push_back(offset);
        }
        if (frames_.size() == needed)
            frames_.push_back(packed_size);
        if (frames_.back() != packed_size || frames_[frames_.size()-2] >= packed_size)
            invalid();
        compressed_at_ = content_at_ + content->second.offset;
    }

    std::vector<std::uint8_t> decompress(const Entry& entry) const {
        if (!reset_frames_ || entry.offset > unpacked_size_ || entry.size > unpacked_size_ - entry.offset)
            invalid();
        std::vector<std::uint8_t> result;
        result.reserve(static_cast<std::size_t>(entry.size));
        const auto finish = entry.offset + entry.size;
        auto frame = (entry.offset / lzx::frame_size / reset_frames_) * reset_frames_;
        while (frame * lzx::frame_size < finish) {
            const auto start = frame * lzx::frame_size;
            const auto last = std::min<std::uint64_t>(frame + reset_frames_, (finish-1) / lzx::frame_size + 1);
            lzx::Decoder decoder(window_size_);
            std::vector<std::uint8_t> group;
            group.reserve(static_cast<std::size_t>((last-frame) * lzx::frame_size));
            for (; frame < last; ++frame) {
                const auto frame_bytes = range(bytes_, compressed_at_ + frames_[frame],
                                               frames_[frame+1] - frames_[frame]);
                const auto amount = std::min<std::uint64_t>(lzx::frame_size, unpacked_size_ - frame*lzx::frame_size);
                decoder.frame(frame_bytes, static_cast<std::size_t>(amount), group);
            }
            decoder.translate(start, group);
            const auto lo = std::max(start, entry.offset)-start;
            const auto size = std::min(finish, start + group.size())-start-lo;
            const auto selected = range(group, lo, size);
            result.insert(result.end(), selected.begin(), selected.end());
        }
        return result;
    }

    void metadata() {
        const auto system = read("/#SYSTEM");
        if (!system || system->size() < 4)
            return;
        const Bytes data = *system;
        std::string compiled;
        for (std::size_t at = 4; at < data.size();) {
            const auto code = u16(data, at);
            const auto length = u16(data, at+2);
            at += 4;
            const auto field = range(data, at, length);
            at += length;
            switch (code) {
            case 0: contents_ = zstring(field); break;
            case 1: index_ = zstring(field); break;
            case 2: topic_ = zstring(field); break;
            case 3: title_ = zstring(field); break;
            case 4: if (field.size() >= 4) language_ = u32(field, 0); break;
            case 6: compiled = zstring(field); break;
            }
        }
        if (contents_.empty() && !compiled.empty() && contains(compiled + ".hhc"))
            contents_ = compiled + ".hhc";
        if (index_.empty() && !compiled.empty() && contains(compiled + ".hhk"))
            index_ = compiled + ".hhk";
    }

    static std::string rooted(std::string_view path) {
        std::string name(path);
        std::ranges::replace(name, '\\', '/');
        if (!name.starts_with('/') && !name.starts_with("::"))
            name.insert(name.begin(), '/');
        return name;
    }

public:
    explicit Archive(std::vector<std::uint8_t> bytes):bytes_(std::move(bytes)) {
        directory();
        compression();
        metadata();
    }

    bool contains(std::string_view path) const { return entries_.contains(rooted(path)); }
    const std::string& title() const { return title_; }
    const std::string& topic() const { return topic_; }
    const std::string& contents() const { return contents_; }
    const std::string& index() const { return index_; }
    std::uint32_t language() const { return language_; }

    std::optional<std::vector<std::uint8_t>> read(std::string_view path) const {
        const auto found = entries_.find(rooted(path));
        if (found == entries_.end())
            return std::nullopt;
        const auto& entry = found->second;
        if (!entry.size)
            return std::vector<std::uint8_t>{};
        if (entry.section == 1)
            return decompress(entry);
        const auto data = section_zero(entry);
        return std::vector<std::uint8_t>(data.begin(), data.end());
    }

    std::optional<std::string> context(std::uint32_t identifier) const {
        const auto map = read("/#IVB");
        if (!map || map->size() < 4)
            return std::nullopt;
        const auto size = u32(*map, 0);
        if (size % 8)
            invalid();
        const auto records = range(*map, 4, size);
        for (std::size_t at = 0; at < records.size(); at += 8) {
            if (u32(records, at) != identifier)
                continue;
            const auto strings = read("/#STRINGS");
            if (!strings)
                invalid();
            const auto offset = u32(records, at+4);
            const auto tail = range(*strings, offset, offset < strings->size() ? strings->size()-offset : 0);
            const auto value = zstring(tail);
            if (value.empty() || value.size() == tail.size())
                invalid();
            return std::string(value);
        }
        return std::nullopt;
    }
};
}
