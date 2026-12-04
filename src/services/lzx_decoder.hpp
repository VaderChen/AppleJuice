#pragma once
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <vector>

namespace x64arm::lzx {
constexpr std::size_t frame_size = 32768;

[[noreturn]] inline void invalid() { throw std::invalid_argument("LZX 資料格式錯誤"); }

// LZX 先以 little-endian 讀取 16 位元字，再從最高位元解碼。
class Bits {
    std::span<const std::uint8_t> data_;
    std::size_t offset_{};
    unsigned available_{};
    std::uint32_t word_{};
public:
    explicit Bits(std::span<const std::uint8_t> data):data_(data){}

    unsigned read(unsigned count) {
        unsigned result = 0;
        while (count) {
            if (!available_) {
                const auto bytes = raw(2);
                word_ = bytes[0] | (unsigned{bytes[1]} << 8);
                available_ = 16;
            }
            const auto take = std::min(count, available_);
            available_ -= take;
            count -= take;
            result = (result << take) | ((word_ >> available_) & ((1U << take) - 1));
        }
        return result;
    }

    std::span<const std::uint8_t> raw(std::size_t size) {
        if (size > data_.size() - offset_)
            invalid();
        const auto result = data_.subspan(offset_, size);
        offset_ += size;
        return result;
    }

    void align_for_raw() {
        if (!available_)
            (void)raw(2); // 未壓縮區塊的標頭後至少補一位元。
        available_ = 0;
    }
};

class Huffman {
    struct Range { unsigned first{}, count{}, symbol{}; };
    std::array<Range,17> ranges_{};
    std::array<unsigned,656> symbols_{};
    unsigned max_length_{};
public:
    void assign(std::span<const std::uint8_t> lengths) {
        ranges_ = {};
        max_length_ = 0;
        for (auto length: lengths) {
            if (length > 16)
                invalid();
            max_length_ = std::max(max_length_, unsigned{length});
            if (length)
                ++ranges_[length].count;
        }
        unsigned code = 0, offset = 0;
        for (unsigned length = 1; length <= max_length_; ++length) {
            auto& range = ranges_[length];
            code = (code + ranges_[length-1].count) << 1;
            if (code + range.count > (1U << length) || offset + range.count > symbols_.size())
                invalid();
            range.first = code;
            range.symbol = offset;
            offset += range.count;
        }
        auto positions = ranges_;
        for (unsigned i = 0; i < lengths.size(); ++i)
            if (lengths[i])
                symbols_[positions[lengths[i]].symbol++] = i;
    }

    unsigned read(Bits& bits) const {
        unsigned code = 0;
        for (unsigned length = 1; length <= max_length_; ++length) {
            code = (code << 1) | bits.read(1);
            const auto& range = ranges_[length];
            if (code >= range.first && code - range.first < range.count)
                return symbols_[range.symbol + code - range.first];
        }
        invalid();
    }
};

inline void read_lengths(Bits& bits, std::span<std::uint8_t> lengths) {
    std::array<std::uint8_t,20> pretree_lengths{};
    for (auto& length: pretree_lengths)
        length = static_cast<std::uint8_t>(bits.read(4));
    Huffman pretree;
    pretree.assign(pretree_lengths);
    for (std::size_t index = 0; index < lengths.size();) {
        const unsigned code = pretree.read(bits);
        unsigned count = 1, value = 0;
        if (code < 17)
            value = (lengths[index] + 17 - code) % 17;
        else if (code == 19) {
            count = bits.read(1) + 4;
            const auto delta = pretree.read(bits);
            if (delta > 16)
                invalid();
            value = (lengths[index] + 17 - delta) % 17;
        } else
            count = code == 17 ? bits.read(4) + 4 : bits.read(5) + 20;
        if (count > lengths.size() - index)
            invalid();
        std::fill_n(lengths.begin() + static_cast<std::ptrdiff_t>(index), count,
                    static_cast<std::uint8_t>(value));
        index += count;
    }
}

inline std::uint32_t little32(std::span<const std::uint8_t> bytes) {
    return bytes[0] | (std::uint32_t{bytes[1]} << 8) | (std::uint32_t{bytes[2]} << 16) |
           (std::uint32_t{bytes[3]} << 24);
}

class Decoder {
    std::array<std::uint8_t,656> main_lengths_{};
    std::array<std::uint8_t,249> length_lengths_{};
    std::array<unsigned,51> position_{};
    std::array<unsigned,3> recent_{1,1,1};
    Huffman main_, length_, aligned_;
    unsigned type_{}, remaining_{}, raw_padding_{}, main_size_{}, window_size_{};
    unsigned copy_length_{}, copy_offset_{};
    std::uint32_t intel_size_{};
    bool first_{true}, intel_possible_{};

    static unsigned extra_bits(unsigned slot) {
        return slot < 4 ? 0 : std::min(17U, slot / 2 - 1);
    }

    void next_block(Bits& bits) {
        if (raw_padding_) {
            (void)bits.raw(raw_padding_);
            raw_padding_ = 0;
        }
        type_ = bits.read(3);
        remaining_ = bits.read(16) << 8;
        remaining_ |= bits.read(8);
        if (!remaining_ || type_ < 1 || type_ > 3)
            invalid();
        if (type_ == 3) {
            intel_possible_ = true;
            raw_padding_ = remaining_ & 1U;
            bits.align_for_raw();
            for (auto& offset: recent_)
                offset = little32(bits.raw(4));
            return;
        }
        if (type_ == 2) {
            std::array<std::uint8_t,8> lengths{};
            for (auto& length: lengths)
                length = static_cast<std::uint8_t>(bits.read(3));
            aligned_.assign(lengths);
        }
        auto lengths = std::span(main_lengths_).first(main_size_);
        read_lengths(bits, lengths.first(256));
        read_lengths(bits, lengths.subspan(256));
        main_.assign(lengths);
        intel_possible_ |= lengths[0xe8] != 0;
        read_lengths(bits, length_lengths_);
        length_.assign(length_lengths_);
    }

    unsigned offset(Bits& bits, unsigned slot) {
        if (slot < recent_.size()) {
            const auto selected = recent_[slot];
            recent_[slot] = recent_[0];
            recent_[0] = selected;
            return selected;
        }
        const auto width = extra_bits(slot);
        unsigned value = position_[slot] - 2;
        if (type_ == 2 && width >= 3)
            value += (bits.read(width - 3) << 3) + aligned_.read(bits);
        else
            value += bits.read(width);
        recent_ = {value, recent_[0], recent_[1]};
        return value;
    }

public:
    explicit Decoder(unsigned window_size):window_size_(window_size) {
        if (window_size < (1U << 15) || window_size > (1U << 21) || !std::has_single_bit(window_size))
            invalid();
        const auto width = static_cast<unsigned>(std::bit_width(window_size) - 1);
        const unsigned slots = width == 21 ? 50U : width == 20 ? 42U : width * 2;
        main_size_ = 256 + 8 * slots;
        for (unsigned i = 1; i < position_.size(); ++i)
            position_[i] = position_[i-1] + (1U << extra_bits(i-1));
    }

    // 每個重設區間共用字典及 Huffman 樹，各幀重新對齊 16 位元。
    void frame(std::span<const std::uint8_t> packed, std::size_t size, std::vector<std::uint8_t>& output) {
        if (size > frame_size)
            invalid();
        Bits bits(packed);
        if (first_) {
            if (bits.read(1)) {
                intel_size_ = bits.read(16) << 16;
                intel_size_ |= bits.read(16);
            }
            first_ = false;
        }
        const auto end = output.size() + size;
        while (output.size() < end) {
            if (!remaining_)
                next_block(bits);
            if (type_ == 3) {
                const auto data = bits.raw(std::min<std::size_t>(remaining_, end - output.size()));
                output.insert(output.end(), data.begin(), data.end());
                remaining_ -= static_cast<unsigned>(data.size());
                continue;
            }
            if (!copy_length_) {
                const auto symbol = main_.read(bits);
                if (symbol < 256) {
                    output.push_back(static_cast<std::uint8_t>(symbol));
                    --remaining_;
                    continue;
                }
                const auto match = symbol - 256;
                copy_length_ = 2 + (match & 7);
                if (copy_length_ == 9)
                    copy_length_ += length_.read(bits);
                copy_offset_ = offset(bits, match >> 3);
                if (copy_length_ > remaining_ || !copy_offset_ || copy_offset_ > window_size_ ||
                    copy_offset_ > output.size())
                    invalid();
            }
            const auto length = std::min<std::size_t>(copy_length_, end - output.size());
            for (std::size_t i = 0; i < length; ++i) {
                const auto byte = output[output.size() - copy_offset_];
                output.push_back(byte);
            }
            remaining_ -= static_cast<unsigned>(length);
            copy_length_ -= static_cast<unsigned>(length);
        }
    }

    void translate(std::uint64_t stream_offset, std::span<std::uint8_t> bytes) const {
        if (!intel_possible_ || !intel_size_)
            return;
        for (std::size_t frame_at = 0; frame_at < bytes.size(); frame_at += frame_size) {
            const auto start = stream_offset + frame_at;
            if (start >= (std::uint64_t{32768} * frame_size))
                break;
            auto data = bytes.subspan(frame_at, std::min(frame_size, bytes.size() - frame_at));
            for (std::size_t i = 0; i + 10 < data.size();) {
                if (data[i++] != 0xe8)
                    continue;
                const auto absolute = std::bit_cast<std::int32_t>(little32(data.subspan(i, 4)));
                const auto here = static_cast<std::int64_t>(start + i - 1);
                if (absolute >= -here && std::int64_t{absolute} < intel_size_) {
                    const auto relative = static_cast<std::uint32_t>(absolute >= 0 ? absolute - here
                                                                                 : absolute + std::int64_t{intel_size_});
                    for (unsigned n = 0; n < 4; ++n)
                        data[i+n] = static_cast<std::uint8_t>(relative >> (8*n));
                }
                i += 4;
            }
        }
    }
};
}
