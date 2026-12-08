#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <vector>
#include <openssl/core_names.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/pkcs7.h>
#include <openssl/rand.h>
#include <openssl/rsa.h>
#include <openssl/x509v3.h>

namespace x64arm::mf_opm {
using Bytes = std::span<const std::uint8_t>;
template<class T, auto release>
using Ref = std::unique_ptr<T, decltype(release)>;
using PublicKey = Ref<EVP_PKEY, EVP_PKEY_free>;
using Name = Ref<X509_NAME, X509_NAME_free>;

inline constexpr std::uint32_t bad_signature = 0xc00d715cU;
inline constexpr std::uint32_t old_grl = 0xc00d715fU;
inline constexpr std::uint32_t bad_grl = 0xc00d716aU;
inline constexpr std::uint32_t revoked = 0xc00d7151U;
inline constexpr std::uint32_t bad_information = 0xc2120006U;
inline constexpr std::uint32_t bad_mac = 0xc2120007U;
inline constexpr std::uint32_t crypto_failure = 0x80004005U;
inline constexpr std::size_t max_bundle = 1024 * 1024, max_grl = 8 * 1024 * 1024;
inline constexpr std::size_t request_size = 4112, reply_size = 4096, max_verifier = 4052;
inline constexpr std::string_view codec_eku = "1.3.6.1.4.1.311.10.5.10", grl_eku = "1.3.6.1.4.1.311.10.5.4";
inline constexpr unsigned codec_roots = 0x22, grl_roots = 0x46e;

inline std::uint32_t read32(Bytes bytes, std::size_t offset) {
    return std::uint32_t(bytes[offset]) | (std::uint32_t(bytes[offset + 1]) << 8) |
        (std::uint32_t(bytes[offset + 2]) << 16) | (std::uint32_t(bytes[offset + 3]) << 24);
}

inline void write32(std::span<std::uint8_t> bytes, std::size_t offset, std::uint32_t value) {
    for (unsigned i = 0; i != 4; ++i) bytes[offset + i] = static_cast<std::uint8_t>(value >> (i * 8));
}

struct Anchor {
    unsigned roles;
    Name subject;
    PublicKey key;
};

inline std::vector<std::uint8_t> base64(std::string_view input) {
    std::vector<std::uint8_t> bytes(input.size());
    const auto size = EVP_DecodeBlock(bytes.data(), reinterpret_cast<const unsigned char*>(input.data()),
        static_cast<int>(input.size()));
    if (size <= 0) return {};
    bytes.resize(static_cast<std::size_t>(size) - (input.ends_with("==") ? 2U : input.ends_with('=') ? 1U : 0U));
    return bytes;
}

inline Anchor decode_anchor(unsigned roles, std::string_view subject, std::string_view key) {
    const auto name_bytes = base64(subject);
    const auto key_bytes = base64(key);
    const auto* name_ptr = name_bytes.data();
    const auto* key_ptr = key_bytes.data();
    return {roles, Name(d2i_X509_NAME(nullptr, &name_ptr, static_cast<long>(name_bytes.size())), X509_NAME_free),
        PublicKey(d2i_PUBKEY(nullptr, &key_ptr, static_cast<long>(key_bytes.size())), EVP_PKEY_free)};
}

inline bool has_eku(X509* certificate, std::string_view expected) {
    Ref<EXTENDED_KEY_USAGE, EXTENDED_KEY_USAGE_free> usages(
        static_cast<EXTENDED_KEY_USAGE*>(X509_get_ext_d2i(certificate, NID_ext_key_usage, nullptr, nullptr)),
        EXTENDED_KEY_USAGE_free);
    if (!usages) return false;
    for (int i = 0; i < sk_ASN1_OBJECT_num(usages.get()); ++i) {
        std::array<char, 80> oid{};
        const int length = OBJ_obj2txt(oid.data(), static_cast<int>(oid.size()), sk_ASN1_OBJECT_value(usages.get(), i), 1);
        if (length == static_cast<int>(expected.size()) && std::string_view(oid.data(), expected.size()) == expected)
            return true;
    }
    return false;
}

struct Trust {
    std::span<const Anchor> anchors;
    unsigned roles;
    bool matches(X509* cert) const {
        const auto* subject = X509_get_subject_name(cert);
        const auto* key = X509_get0_pubkey(cert);
        return key && std::ranges::any_of(anchors, [&](const Anchor& anchor) {
            return (roles & anchor.roles) && anchor.subject && anchor.key &&
                X509_NAME_cmp(subject, anchor.subject.get()) == 0 && EVP_PKEY_eq(key, anchor.key.get()) == 1;
        });
    }
    const Anchor* verified_issuer(X509* cert) const {
        const auto* issuer = X509_get_issuer_name(cert);
        const auto match = std::ranges::find_if(anchors, [&](const Anchor& anchor) {
            return (roles & anchor.roles) && anchor.subject && anchor.key &&
                X509_NAME_cmp(issuer, anchor.subject.get()) == 0 && X509_verify(cert, anchor.key.get()) == 1;
        });
        return match == anchors.end() ? nullptr : &*match;
    }
};

struct TrustContext {
    Trust trust;
    const Anchor* omitted{};
};

inline int trust_context_slot() {
    static const int index = X509_STORE_CTX_get_ex_new_index(0, nullptr, nullptr, nullptr, nullptr);
    return index;
}

// 某些簽署者只附葉憑證及中繼憑證。遇到省略的根憑證時，以該用途的已知發行者名稱與公鑰驗證末端簽章。
inline int verify_omitted_root(int ok, X509_STORE_CTX* context) {
    if (ok) return ok;
    const auto error = X509_STORE_CTX_get_error(context);
    if (error != X509_V_ERR_UNABLE_TO_GET_ISSUER_CERT_LOCALLY && error != X509_V_ERR_UNABLE_TO_GET_ISSUER_CERT &&
        error != X509_V_ERR_UNABLE_TO_VERIFY_LEAF_SIGNATURE) return 0;
    auto* trust = static_cast<TrustContext*>(X509_STORE_CTX_get_ex_data(context, trust_context_slot()));
    auto* cert = X509_STORE_CTX_get_current_cert(context);
    if (!trust || !cert || X509_STORE_CTX_get_error_depth(context) != sk_X509_num(X509_STORE_CTX_get0_chain(context)) - 1)
        return 0;
    trust->omitted = trust->trust.verified_issuer(cert);
    if (!trust->omitted) return 0;
    X509_STORE_CTX_set_error(context, X509_V_OK);
    return 1;
}

inline void release_chain(STACK_OF(X509)* certificates) { sk_X509_pop_free(certificates, X509_free); }
struct VerifiedChain {
    Ref<STACK_OF(X509), release_chain> certificates{nullptr, release_chain};
    const Anchor* omitted{};
};

inline VerifiedChain verify_chain(X509* leaf, STACK_OF(X509)* certificates, Trust trust) {
    Ref<X509_STORE, X509_STORE_free> store(X509_STORE_new(), X509_STORE_free);
    Ref<X509_STORE_CTX, X509_STORE_CTX_free> context(X509_STORE_CTX_new(), X509_STORE_CTX_free);
    if (!store || !context) return {};
    for (int i = 0; i < sk_X509_num(certificates); ++i) {
        auto* cert = sk_X509_value(certificates, i);
        if (trust.matches(cert) && X509_STORE_add_cert(store.get(), cert) != 1) return {};
    }
    TrustContext policy{trust};
    if (trust_context_slot() < 0 || X509_STORE_CTX_init(context.get(), store.get(), leaf, certificates) != 1 ||
        X509_STORE_CTX_set_ex_data(context.get(), trust_context_slot(), &policy) != 1) return {};
    X509_STORE_CTX_set_verify_cb(context.get(), verify_omitted_root);
    X509_VERIFY_PARAM_set_depth(X509_STORE_CTX_get0_param(context.get()), 8);
    if (X509_verify_cert(context.get()) != 1 || X509_STORE_CTX_get_error(context.get()) != X509_V_OK) return {};
    return {{X509_STORE_CTX_get1_chain(context.get()), release_chain}, policy.omitted};
}

inline Ref<PKCS7, PKCS7_free> signed_data(Bytes bytes) {
    if (bytes.empty() || bytes.size() > max_bundle) return {nullptr, PKCS7_free};
    const auto* cursor = bytes.data();
    Ref<PKCS7, PKCS7_free> message(d2i_PKCS7(nullptr, &cursor, static_cast<long>(bytes.size())), PKCS7_free);
    if (!message || cursor != bytes.data() + bytes.size() || !PKCS7_type_is_signed(message.get()) || !message->d.sign ||
        !message->d.sign->cert || sk_X509_num(message->d.sign->cert) > 64) message.reset();
    return message;
}

inline bool verify_grl_signature(Bytes signature, Bytes bytes, Trust trust) {
    auto message = signed_data(signature);
    if (!message || !PKCS7_get_detached(message.get())) return false;
    const auto free_stack = [](STACK_OF(X509)* stack) { sk_X509_free(stack); };
    Ref<STACK_OF(X509), free_stack> signers(PKCS7_get0_signers(message.get(), nullptr, 0), free_stack);
    if (!signers || sk_X509_num(signers.get()) != 1) return false;
    auto* signer = sk_X509_value(signers.get(), 0);
    if (X509_check_ca(signer) || !has_eku(signer, grl_eku) ||
        !verify_chain(signer, message->d.sign->cert, trust).certificates) return false;
    Ref<BIO, BIO_free> input(BIO_new_mem_buf(bytes.data(), static_cast<int>(bytes.size())), BIO_free);
    // 憑證鏈已由上方的 GRL 專用信任根與 EKU 驗證。此處驗證該憑證對原始 Core bytes 的 PKCS#7 簽章。
    return input && PKCS7_verify(message.get(), nullptr, nullptr, input.get(), nullptr, PKCS7_BINARY | PKCS7_NOVERIFY) == 1;
}

struct Grl {
    Bytes certificates;
    std::uint32_t status;
};

inline Grl verify_grl(Bytes bytes, Trust trust) {
    constexpr std::array<std::uint8_t, 12> magic{'M', 0, 'S', 0, 'G', 0, 'R', 0, 'L', 0, 0, 0};
    constexpr std::size_t header = 88, entry = 20, signature_header = 8;
    if (bytes.size() < header || bytes.size() > max_grl || !std::ranges::equal(bytes.first(magic.size()), magic))
        return {{}, bad_grl};
    if ((read32(bytes, 12) & 0xffffU) > 1) return {{}, 0xc00d716bU};
    if (read32(bytes, 12) != 1 || read32(bytes, 24) < 3) return {{}, old_grl};
    const auto core = read32(bytes, 36);
    const auto binary_count = std::uint64_t(read32(bytes, 40)) + read32(bytes, 44);
    const auto cert_count = std::uint64_t(read32(bytes, 48));
    const auto end = read32(bytes, 56);
    const auto sig = read32(bytes, 80);
    const auto ext_sig = read32(bytes, 84);
    if (core != header || end != core + entry * (binary_count + cert_count + read32(bytes, 52)) ||
        sig < end || sig > bytes.size() - signature_header || ext_sig < sig + signature_header || ext_sig > bytes.size())
        return {{}, bad_grl};
    const auto sig_size = read32(bytes, sig + 4);
    if (!sig_size || sig_size > ext_sig - sig - signature_header ||
        !verify_grl_signature(bytes.subspan(sig + signature_header, sig_size), bytes.first(end), trust)) return {{}, bad_grl};
    return {bytes.subspan(static_cast<std::size_t>(core + entry * binary_count),
                         static_cast<std::size_t>(entry * cert_count)), 0};
}

inline std::uint32_t check_revocation(Bytes revocations, unsigned char* encoded, int size) {
    std::array<std::uint8_t, 20> digest{};
    unsigned count = 0;
    const bool result = size > 0 && EVP_Digest(encoded, static_cast<std::size_t>(size), digest.data(),
        &count, EVP_sha1(), nullptr) == 1 && count == digest.size();
    OPENSSL_free(encoded);
    if (!result) return bad_signature;
    for (std::size_t at = 0; at + digest.size() <= revocations.size(); at += digest.size())
        if (std::ranges::equal(revocations.subspan(at, digest.size()), digest)) return revoked;
    return 0;
}

struct HardwareKey {
    PublicKey key{nullptr, EVP_PKEY_free};
    std::uint32_t status{bad_signature};
};

inline HardwareKey verify_hardware(Bytes bundle, Bytes revocations, Trust trust) {
    auto message = signed_data(bundle);
    if (!message) return {};
    auto* certificates = message->d.sign->cert;
    for (int i = 0; i < sk_X509_num(certificates); ++i) {
        auto* leaf = sk_X509_value(certificates, i);
        if (X509_check_ca(leaf) || !has_eku(leaf, codec_eku)) continue;
        PublicKey key(X509_get_pubkey(leaf), EVP_PKEY_free);
        if (!key || EVP_PKEY_is_a(key.get(), "RSA") != 1 || EVP_PKEY_get_bits(key.get()) != 2048) continue;
        auto chain = verify_chain(leaf, certificates, trust);
        if (!chain.certificates) continue;
        auto* verified = chain.certificates.get();
        for (int j = 0; j < sk_X509_num(verified); ++j) {
            unsigned char* encoded = nullptr;
            const int size = i2d_X509_PUBKEY(X509_get_X509_PUBKEY(sk_X509_value(verified, j)), &encoded);
            if (const auto status = check_revocation(revocations, encoded, size))
                return {{nullptr, EVP_PKEY_free}, status};
        }
        if (chain.omitted) {
            unsigned char* encoded = nullptr;
            const int size = i2d_PUBKEY(chain.omitted->key.get(), &encoded);
            if (const auto status = check_revocation(revocations, encoded, size))
                return {{nullptr, EVP_PKEY_free}, status};
        }
        return {std::move(key), 0};
    }
    return {};
}

inline bool mac(Bytes key, Bytes data, std::span<std::uint8_t, 16> tag) {
    Ref<EVP_MAC, EVP_MAC_free> algorithm(EVP_MAC_fetch(nullptr, "CMAC", nullptr), EVP_MAC_free);
    Ref<EVP_MAC_CTX, EVP_MAC_CTX_free> context(algorithm ? EVP_MAC_CTX_new(algorithm.get()) : nullptr, EVP_MAC_CTX_free);
    char cipher[] = "AES-128-CBC";
    const OSSL_PARAM params[] = {OSSL_PARAM_construct_utf8_string(OSSL_MAC_PARAM_CIPHER, cipher, 0),
                                  OSSL_PARAM_construct_end()};
    std::size_t size{};
    return context && EVP_MAC_init(context.get(), key.data(), key.size(), params) == 1 &&
        EVP_MAC_update(context.get(), data.data(), data.size()) == 1 &&
        EVP_MAC_final(context.get(), tag.data(), &size, tag.size()) == 1 && size == tag.size();
}

class Session {
    std::array<std::uint8_t, 16> key_{}, nonce_{};
    std::array<std::uint8_t, 8> sequence_{};
public:
    Session() = default;
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
    ~Session() { OPENSSL_cleanse(key_.data(), key_.size()); }

    bool initialize(EVP_PKEY* recipient, Bytes driver_nonce, std::span<std::uint8_t, 256> encrypted) {
        if (driver_nonce.size() != nonce_.size() || RAND_bytes(key_.data(), static_cast<int>(key_.size())) != 1 ||
            RAND_bytes(sequence_.data(), static_cast<int>(sequence_.size())) != 1) return false;
        Ref<EVP_PKEY_CTX, EVP_PKEY_CTX_free> cipher(EVP_PKEY_CTX_new(recipient, nullptr), EVP_PKEY_CTX_free);
        if (!cipher || EVP_PKEY_encrypt_init(cipher.get()) <= 0 ||
            EVP_PKEY_CTX_set_rsa_padding(cipher.get(), RSA_PKCS1_OAEP_PADDING) <= 0 ||
            EVP_PKEY_CTX_set_rsa_oaep_md(cipher.get(), EVP_sha512()) <= 0 ||
            EVP_PKEY_CTX_set_rsa_mgf1_md(cipher.get(), EVP_sha512()) <= 0) return false;
        std::array<std::uint8_t, 40> message{};
        std::ranges::copy(driver_nonce, message.begin());
        std::ranges::copy(key_, message.begin() + 16);
        std::ranges::copy(sequence_, message.begin() + 32);
        auto size = encrypted.size();
        const auto result = EVP_PKEY_encrypt(cipher.get(), encrypted.data(), &size, message.data(), message.size());
        OPENSSL_cleanse(message.data(), message.size());
        return result == 1 && size == encrypted.size();
    }

    bool build_request(Bytes verifier, std::span<std::uint8_t, request_size> request) {
        if (verifier.size() > max_verifier || RAND_bytes(nonce_.data(), static_cast<int>(nonce_.size())) != 1) return false;
        constexpr std::array<std::uint8_t, 16> query{0x91,0x44,0x37,0x4f,0x5f,0x8f,0x45,0x44,0x9d,0xba,0x95,0x58,0x8f,0x6b,0x58,0xb4};
        std::ranges::fill(request, 0);
        std::ranges::copy(nonce_, request.begin() + 16);
        std::ranges::copy(query, request.begin() + 32);
        std::copy_n(sequence_.begin(), 4, request.begin() + 48);
        write32(request, 52, static_cast<std::uint32_t>(4 + verifier.size()));
        write32(request, 56, static_cast<std::uint32_t>(verifier.size()));
        std::ranges::copy(verifier, request.begin() + 60);
        return mac(key_, request.subspan(16), request.first<16>());
    }

    std::uint32_t receive(std::span<const std::uint8_t, reply_size> reply, std::uint32_t& merit) const {
        std::array<std::uint8_t, 16> expected{};
        if (!mac(key_, reply.subspan(16), expected) ||
            CRYPTO_memcmp(expected.data(), reply.data(), expected.size()) != 0) return bad_mac;
        if (read32(reply, 16) != 20 || CRYPTO_memcmp(nonce_.data(), reply.data() + 20, nonce_.size()) != 0)
            return bad_information;
        merit = read32(reply, 36);
        return 0;
    }
};
}
