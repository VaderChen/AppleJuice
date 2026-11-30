#pragma once
#include "clr_assembly_blob.hpp"
#include "clr_assembly_identity.hpp"
#include "cng_asymmetric.hpp"
#include "crypto_digest.hpp"
#include "legacy_crypto_catalog.hpp"
#include "x64arm/registry.hpp"

namespace x64arm::clr {
struct SignatureError {
    std::uint32_t status;
};
inline constexpr std::uint32_t invalid_signature = 0x8013141aU, invalid_public_key = 0x8013141eU,
                               missing_signature = 0x8013141bU, invalid_signing_key = 0x80131422U,
                               invalid_counter = 0x80131423U;
using SignatureBytes = std::vector<std::uint8_t>;
// ECMA 中立金鑰的對應公開驗證金鑰。這是 CLR 定義的公鑰常數。
inline constexpr std::array<std::uint8_t, 160> platform_key{
    0x00, 0x24, 0x00, 0x00, 0x04, 0x80, 0x00, 0x00, 0x94, 0x00, 0x00, 0x00, 0x06, 0x02, 0x00, 0x00, 0x00, 0x24,
    0x00, 0x00, 0x52, 0x53, 0x41, 0x31, 0x00, 0x04, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, 0x07, 0xd1, 0xfa, 0x57,
    0xc4, 0xae, 0xd9, 0xf0, 0xa3, 0x2e, 0x84, 0xaa, 0x0f, 0xae, 0xfd, 0x0d, 0xe9, 0xe8, 0xfd, 0x6a, 0xec, 0x8f,
    0x87, 0xfb, 0x03, 0x76, 0x6c, 0x83, 0x4c, 0x99, 0x92, 0x1e, 0xb2, 0x3b, 0xe7, 0x9a, 0xd9, 0xd5, 0xdc, 0xc1,
    0xdd, 0x9a, 0xd2, 0x36, 0x13, 0x21, 0x02, 0x90, 0x0b, 0x72, 0x3c, 0xf9, 0x80, 0x95, 0x7f, 0xc4, 0xe1, 0x77,
    0x10, 0x8f, 0xc6, 0x07, 0x77, 0x4f, 0x29, 0xe8, 0x32, 0x0e, 0x92, 0xea, 0x05, 0xec, 0xe4, 0xe8, 0x21, 0xc0,
    0xa5, 0xef, 0xe8, 0xf1, 0x64, 0x5c, 0x4c, 0x0c, 0x93, 0xc1, 0xab, 0x99, 0x28, 0x5d, 0x62, 0x2c, 0xaa, 0x65,
    0x2c, 0x1d, 0xfa, 0xd6, 0x3d, 0x74, 0x5d, 0x6f, 0x2d, 0xe5, 0xf1, 0x7e, 0x5e, 0xaf, 0x0f, 0xc4, 0x96, 0x3d,
    0x26, 0x1c, 0x8a, 0x12, 0x43, 0x65, 0x18, 0x20, 0x6d, 0xc0, 0x93, 0x34, 0x4d, 0x5a, 0xd2, 0x93};

struct VerificationKey {
    cng::Key native;
    const crypto_detail::HashInfo *hash;
    bool platform{};
    std::uint32_t declared_hash{};
};

inline VerificationKey verification_key(std::span<const std::uint8_t> bytes) {
    constexpr std::array<std::uint8_t, 16> neutral{0, 0, 0, 0, 0, 0, 0, 0, 4, 0, 0, 0, 0, 0, 0, 0};
    const bool is_neutral = std::ranges::equal(bytes, neutral);
    if (is_neutral)
        bytes = platform_key;
    if (bytes.size() < 32 || bytes.size() > 32 + 8192 / 8)
        throw SignatureError{invalid_public_key};
    const SnapshotReader header(bytes);
    if (header.integer(8, 4) != bytes.size() - 12 || bytes[12] != 6)
        throw SignatureError{invalid_public_key};
    const auto sign = header.integer(0, 4);
    const auto id = static_cast<std::uint32_t>(header.integer(4, 4));
    const auto *hash = crypto_detail::hash_info(id ? id : 0x8004U);
    if ((sign && sign != 0x2400) || !hash || (hash->id != 0x8004 && (hash->id < 0x800c || hash->id > 0x800e)))
        throw SignatureError{0x80131414U};
    const auto key = legacy_crypto::import_rsa(SignatureBytes(bytes.begin() + 12, bytes.end()));
    if (!key)
        throw SignatureError{invalid_public_key};
    return {cng::decode(key->der, false), hash, std::ranges::equal(bytes, platform_key), is_neutral ? 0U : id};
}

inline void verify_digest(const VerificationKey &key, std::span<const std::uint8_t> digest, SignatureBytes signature,
                          std::uint32_t failure) {
    std::reverse(signature.begin(), signature.end());
    try {
        cng::verify(key.native.get(), digest, signature, {2, EVP_get_digestbyname(key.hash->name), 0});
    } catch (const cng::Error &error) {
        throw SignatureError{error.code == cng::bad_signature ? failure : error.code};
    }
}

template <class Source>
SignatureBytes read_signature_field(Source &file, FileRange range, std::size_t maximum, std::uint32_t error) {
    if (!range.size || range.size > maximum)
        throw SignatureError{error};
    SignatureBytes data(static_cast<std::size_t>(range.size));
    file.read(range.offset, data);
    return data;
}

template <class Source>
SignatureBytes attribute_hex(Source &file, FileRange attribute, std::uint64_t &pos, std::size_t maximum,
                             std::uint32_t error) {
    const auto text = length_prefixed(file, attribute, pos);
    if (!text.size || text.size % 2 || text.size / 2 > maximum)
        throw SignatureError{error};
    pos = text.offset - attribute.offset + text.size;
    const auto nibble = [&](std::uint64_t at) -> unsigned {
        const auto c = static_cast<unsigned>(file.integer(at, 1));
        if (c >= '0' && c <= '9')
            return c - '0';
        if (c >= 'a' && c <= 'f')
            return c - 'a' + 10;
        if (c >= 'A' && c <= 'F')
            return c - 'A' + 10;
        throw SignatureError{error};
    };
    SignatureBytes data(static_cast<std::size_t>(text.size / 2));
    for (std::size_t i = 0; i < data.size(); ++i)
        data[i] = static_cast<std::uint8_t>((nibble(text.offset + i * 2) << 4) | nibble(text.offset + i * 2 + 1));
    return data;
}

inline bool keys_allowed(const RegistryState &registry, const SignatureBytes &identity,
                         const SignatureBytes &replacement) {
    bool revoked = false;
    for (const auto view : {RegistryView::Native64, RegistryView::Wow32}) {
        const auto prefix = registry_view_path(u"\x0002\\software\\microsoft\\strongname\\revokedkeys", view) + u"\\";
        for (auto it = registry.keys.lower_bound(prefix); it != registry.keys.end() && it->first.starts_with(prefix);
             ++it) {
            if (it->first.find(u'\\', prefix.size()) != it->first.npos)
                continue;
            const auto &values = it->second;
            const auto key = values.find(u"revokedkey");
            if (key == values.end() || key->second.type != 3 || key->second.bytes != identity)
                continue;
            revoked = true;
            if (!replacement.empty() && std::ranges::any_of(values, [&](const auto &entry) {
                    return entry.first != u"revokedkey" && entry.second.type == 3 && entry.second.bytes == replacement;
                }))
                return true;
        }
    }
    return !revoked;
}

template <class Source, class Policy>
VerificationKey assembly_signing_key(Source &file, FileRange identity, FileRange attribute, Policy &&allowed) {
    if (!identity.size)
        throw SignatureError{missing_signature};
    constexpr std::size_t max_key = 32 + 8192 / 8;
    const auto identity_bytes = read_signature_field(file, identity, max_key, invalid_public_key);
    auto key = verification_key(identity_bytes);
    SignatureBytes signing;
    if (attribute.offset) {
        if (attribute.size < 2 || file.integer(attribute.offset, 2) != 1)
            image_file::invalid();
        std::uint64_t cursor = 2;
        signing = attribute_hex(file, attribute, cursor, max_key, invalid_signing_key);
        auto counter = attribute_hex(file, attribute, cursor, 8192 / 8, invalid_counter);
        if (attribute.size - cursor != 2 || file.integer(attribute.offset + cursor, 2) != 0)
            image_file::invalid();
        auto replacement = [&] {
            try {
                return verification_key(signing);
            } catch (const SignatureError &) {
                throw SignatureError{invalid_signing_key};
            }
        }();
        verify_digest(key, crypto_detail::digest(key.hash->name, signing), std::move(counter), invalid_counter);
        key = std::move(replacement);
    }
    if (identity_bytes.size() != 16 && !allowed(identity_bytes, signing))
        throw SignatureError{invalid_signature};
    return key;
}

template <class Source>
SignatureBytes assembly_digest(Source &file, const AssemblyLayout &layout, const char *algorithm) {
    const auto input = assembly_blob(file, layout.header, layout.signature);
    CryptoHash hash(algorithm, false, {});
    std::array<std::uint8_t, 32768> buffer;
    for (const auto &[range, zero] : input.pieces) {
        for (std::uint64_t at = 0; at < range.size;) {
            auto part = std::span{buffer}.first(
                static_cast<std::size_t>(std::min<std::uint64_t>(buffer.size(), range.size - at)));
            if (zero)
                std::ranges::fill(part, 0);
            else
                file.read(range.offset + at, part);
            hash.update(part);
            at += part.size();
        }
    }
    return hash.digest();
}

template <class Source, class Policy>
unsigned verify_assembly_signature(Source &file, const AssemblyLayout &layout, const MetadataStreams &streams,
                                   Policy &&allowed) {
    FileRange attribute{};
    const auto identity = assembly_public_key(file, streams, &attribute);
    if (!layout.signature.size)
        throw SignatureError{missing_signature};
    const auto key = assembly_signing_key(file, identity, attribute, allowed);
    const auto digest = assembly_digest(file, layout, key.hash->name);
    verify_digest(key, digest, read_signature_field(file, layout.signature, 8192 / 8, invalid_signature),
                  invalid_signature);
    return key.platform ? 3U : 1U;
}
} // namespace x64arm::clr
