#pragma once
#include "clr_signature_verification.hpp"
#include "x64arm/unicode.hpp"
#include <map>

namespace x64arm::clr {
// 先在有界的讀取視窗疊加修改。模組、金鑰、輸出緩衝區皆驗證後才寫回同一檔案。
class SigningImage {
  public:
    explicit SigningImage(image_file::Reader &source) : source_(source) {}
    void check(std::uint64_t at, std::uint64_t length) const { source_.check(at, length); }
    std::uint64_t integer(std::uint64_t at, unsigned n) {
        std::array<std::uint8_t, 8> data{};
        if (n > data.size())
            image_file::invalid();
        read(at, std::span{data}.first(n));
        return SnapshotReader(data).integer(0, n);
    }
    void read(std::uint64_t at, std::span<std::uint8_t> out) {
        source_.read(at, out);
        auto it = patches_.lower_bound(at);
        if (it != patches_.begin())
            --it;
        for (; it != patches_.end() && it->first < at + out.size(); ++it) {
            const auto start = std::max(at, it->first),
                       end = std::min(at + out.size(), it->first + it->second.after.size());
            if (start < end)
                std::copy_n(it->second.after.data() + (start - it->first), end - start, out.data() + (start - at));
        }
    }
    void stage(std::uint64_t at, SignatureBytes data) {
        check(at, data.size());
        auto next = patches_.lower_bound(at);
        if (next != patches_.end() && next->first == at && next->second.after == data)
            return;
        if ((next != patches_.end() && next->first < at + data.size()) ||
            (next != patches_.begin() && std::prev(next)->first + std::prev(next)->second.after.size() > at))
            image_file::invalid();
        SignatureBytes original(data.size());
        source_.read(at, original);
        patches_.emplace_hint(next, at, Patch{std::move(original), std::move(data)});
    }
    void stage_word(std::uint64_t at, std::uint32_t value) {
        SignatureBytes data;
        cng::word(data, value);
        stage(at, std::move(data));
    }
    void checksum(std::uint64_t field) {
        std::array<std::uint8_t, 32768> buf{};
        std::uint32_t sum = 0;
        for (std::uint64_t offset = 0; offset < source_.size();) {
            auto part = std::span{buf}.first(
                static_cast<std::size_t>(std::min<std::uint64_t>(buf.size(), source_.size() - offset)));
            read(offset, part);
            for (std::uint64_t i = std::max(field, offset); i < std::min(field + 4, offset + part.size()); ++i)
                part[i - offset] = 0;
            for (std::size_t i = 0; i < part.size(); i += 2) {
                sum += part[i] | (i + 1 < part.size() ? std::uint32_t{part[i + 1]} << 8 : 0);
                sum = (sum & 0xffff) + (sum >> 16);
            }
            offset += part.size();
        }
        stage_word(field, sum + static_cast<std::uint32_t>(source_.size()));
    }
    void commit(HostFile &file) {
        for (const auto &[at, patch] : patches_) {
            if (const auto error = file.validate_io(at, patch.after.size(), true))
                throw SecurityDescriptorError{error};
        }
        source_.finish();
        auto attempted = patches_.begin();
        try {
            for (; attempted != patches_.end();) {
                const auto &[at, patch] = *attempted++;
                if (patch.before != patch.after) {
                    if (const auto error = write(file, at, patch.after))
                        throw SecurityDescriptorError{error};
                }
            }
            if (const auto error = file.flush())
                throw SecurityDescriptorError{error};
        } catch (...) {
            std::uint32_t restore_error{};
            while (attempted != patches_.begin()) {
                const auto &[at, patch] = *--attempted;
                if (patch.before != patch.after) {
                    if (const auto error = write(file, at, patch.before))
                        restore_error = error;
                }
            }
            if (const auto error = file.flush())
                restore_error = error;
            if (restore_error)
                throw SecurityDescriptorError{restore_error};
            throw;
        }
    }

  private:
    static std::uint32_t write(HostFile &file, std::uint64_t at, std::span<const std::uint8_t> input) {
        while (!input.empty()) {
            const auto io = file.write(input, at);
            if (io.error || !io.bytes)
                return io.error ? io.error : 29U;
            input = input.subspan(io.bytes);
            at += io.bytes;
        }
        return 0;
    }
    image_file::Reader &source_;
    struct Patch {
        SignatureBytes before, after;
    };
    std::map<std::uint64_t, Patch> patches_;
};

template <class Source> SignatureBytes module_digest(Source &source, const crypto_detail::HashInfo &algorithm) {
    CryptoHash hash(algorithm.name, false, {});
    std::array<std::uint8_t, 32768> buffer;
    for (std::uint64_t offset = 0; offset < source.size();) {
        auto part = std::span{buffer}.first(
            static_cast<std::size_t>(std::min<std::uint64_t>(buffer.size(), source.size() - offset)));
        source.read(offset, part);
        hash.update(part);
        offset += part.size();
    }
    return hash.digest();
}

template <class ReadModule>
void rehash_files(image_file::Reader &source, SigningImage &image, const MetadataStreams &streams,
                  const AssemblyFiles &files, ReadModule &&read_module) {
    if (!files.count)
        return;
    const auto *hash = crypto_detail::hash_info(files.algorithm ? files.algorithm : 0x8004U);
    if (!hash || hash->id == 0x8008)
        throw SignatureError{0x80131414U};
    for (std::uint32_t i = 0; i < files.count; ++i) {
        const auto row = files.first + std::uint64_t{i} * files.width;
        auto index = source.integer(row + 4, files.strings);
        std::string name;
        for (;;) {
            if (index >= streams.strings.size || name.size() >= 32767)
                image_file::invalid();
            const auto c = static_cast<char>(source.integer(streams.strings.offset + index++, 1));
            if (!c)
                break;
            name.push_back(c);
        }
        // File.Name 是與主組件同目錄的檔名。
        if (name.empty() || name == "." || name == ".." || name.find_first_of("/\\:") != name.npos)
            image_file::invalid();
        const auto value = length_prefixed(source, streams.blobs, source.integer(row + 4 + files.strings, files.blobs));
        if (value.size != hash->size)
            image_file::invalid();
        image.stage(value.offset, read_module(utf8_to_utf16(name), *hash));
    }
}
} // namespace x64arm::clr
