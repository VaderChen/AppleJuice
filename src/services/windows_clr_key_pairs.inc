namespace {
struct ClrKeyBytes {
    Bytes data;
    ~ClrKeyBytes() { OPENSSL_cleanse(data.data(), data.size()); }
};
} // namespace
struct ClrKeySettings {
    bool machine = true;
    std::uint32_t type = 1, spec = 2, hash = 0x8004, sign = 0x2400;
    std::string csp;
    void read(const std::map<std::u16string, RegistryValue> &values) {
        const auto dword = [&](const char16_t *field, std::uint32_t fallback) {
            const auto i = values.find(field);
            if (i == values.end() || i->second.type != 4 || i->second.bytes.size() != 4)
                return fallback;
            const auto &b = i->second.bytes;
            return std::uint32_t{b[0]} | (std::uint32_t{b[1]} << 8) | (std::uint32_t{b[2]} << 16) |
                   (std::uint32_t{b[3]} << 24);
        };
        machine = dword(u"machinekeyset", 1) != 0;
        type = dword(u"provtype", type);
        spec = dword(u"keyspec", spec);
        hash = dword(u"hashalgorithm", hash);
        sign = dword(u"signalgorithm", sign);
        const auto i = values.find(u"csp");
        if (i != values.end() && i->second.type == 1 && i->second.bytes.size() % 2 == 0) {
            const auto &b = i->second.bytes;
            std::u16string value;
            for (std::size_t n = 0; n < b.size(); n += 2) {
                const auto c = static_cast<char16_t>(b[n] | (b[n + 1] << 8));
                if (!c)
                    break;
                value.push_back(c);
            }
            csp = utf16_to_utf8(value);
        }
    }
    bool select_provider() {
        if (csp.empty()) {
            if (sign == 0x2400 && hash == 0x8004)
                type = 1;
            else if (sign == 0x2400 && (hash == 0x800c || hash == 0x800d || hash == 0x800e))
                type = 24;
            else {
                const auto *h = legacy_crypto::find(hash), *s = legacy_crypto::find(sign);
                const auto it = std::ranges::find_if(legacy_crypto::providers, [&](const auto &p) {
                    return h && s && legacy_crypto::rsa(sign) && legacy_crypto::supported(*h, p.type) &&
                           legacy_crypto::supported(*s, p.type);
                });
                if (it == std::end(legacy_crypto::providers))
                    return false;
                type = it->type;
            }
        }
        return true;
    }
};
ClrKeySettings WindowsServices::clr_key_settings() {
    ClrKeySettings settings;
    // 使用客體目前的 WOW64 登錄檢視。讀完設定即釋放交易，接著才開啟 CSP。
    if (registry_file_.empty() || runtime_.network.external_io) {
        RegistryTransaction transaction(runtime_.registry, registry_file_, &registry_store_cache_, true);
        if (!transaction.error) {
            initialize_registry_views(runtime_.registry);
            const auto path =
                registry_view_path(u"\x0002\\software\\microsoft\\strongname", registry_view(0, x86_));
            const auto found = runtime_.registry.keys.find(path);
            if (found != runtime_.registry.keys.end()) {
                try {
                    (void)registry_security_access(path, 1U);
                    settings.read(found->second);
                } catch (const SecurityDescriptorError &) {
                } // 無法讀取時 CLR 採用預設值。
            }
        }
    }
    return settings;
}
// CLR 與 CryptoAPI 共用 RSA BLOB、提供者及客體磁碟上的金鑰容器格式。
std::uint32_t WindowsServices::clr_key_pair_call(GuestState &state, GuestMemory &memory, const WindowsCall &arg,
                                                 std::string_view symbol) {
    constexpr std::uint32_t pointer_error = 0x80004003U, invalid = 0x80070057U, bad_data = 0x80090005U;
    const bool generate = symbol == "StrongNameKeyGen" || symbol == "StrongNameKeyGenEx";
    const bool extended = symbol == "StrongNameKeyGenEx", public_key = symbol == "StrongNameGetPublicKey";
    const bool install = symbol == "StrongNameKeyInstall", remove = symbol == "StrongNameKeyDelete";
    const std::uint8_t width = x86_ ? 32 : 64;
    std::uint64_t allocated{}, provider{};
    const auto cleanup = [&] {
        if (allocated)
            (void)free_heap(memory, allocated, state);
        if (provider)
            (void)release_crypto_provider(provider);
    };
    const auto run = [&]() -> std::uint32_t {
        const auto name_ptr = arg(0);
        const auto input = public_key || install ? arg(1) : 0;
        const auto out = public_key ? arg(3) : generate ? arg(extended ? 3 : 2) : 0;
        const auto len = public_key ? arg(4) : generate ? arg(extended ? 4 : 3) : 0;
        if ((generate && !name_ptr && !out) || (public_key && !name_ptr && !input))
            return invalid;
        if (((install || remove) && !name_ptr) || (install && !input))
            return pointer_error;

        std::optional<LegacyCryptKey> key;
        ClrKeyBytes returned;
        auto &result = returned.data;
        if (input) {
            const auto n = static_cast<std::uint32_t>(arg(2));
            if (!n)
                return invalid;
            if (n > 20 + (8192 / 8) * 9 / 2)
                return public_key ? invalid : bad_data;
            ClrKeyBytes input_copy;
            auto &serialized = input_copy.data;
            serialized.resize(n);
            memory.read(GuestAddress{input}, serialized);
            constexpr std::array<std::uint8_t, 16> neutral{0, 0, 0, 0, 0, 0, 0, 0, 4, 0, 0, 0, 0, 0, 0, 0};
            if (public_key && std::ranges::equal(serialized, neutral))
                result = std::move(serialized);
            else {
                key = legacy_crypto::import_rsa(serialized);
                if (!key || (install && !key->private_key))
                    return public_key ? invalid : bad_data;
            }
        }
        if ((out && !len) || (public_key && !out))
            return pointer_error;
        if (out) {
            memory.check(GuestAddress{out}, width / 8, Access::Write);
            memory.check(GuestAddress{len}, 4, Access::Write);
        }
        std::string name;
        if (name_ptr && !(public_key && input)) {
            name = utf16_to_utf8(read_utf16(memory, GuestAddress{name_ptr}, 4097));
            if (name.empty() || name.size() > 4096)
                return invalid;
        }
        ClrKeySettings settings;
        if (result.empty()) {
            settings = clr_key_settings();
            if (!settings.select_provider())
                return 0x80131414U;
            const bool open_existing = public_key && !input;
            if (remove)
                return acquire_crypto_provider(name, settings.csp, settings.type, 16U | (settings.machine ? 32U : 0U))
                           ? 0
                           : 0x8013141cU;
            provider = acquire_crypto_provider(open_existing ? name : std::string{}, settings.csp, settings.type,
                                               (settings.machine ? 32U : 0U) | (open_existing ? 0U : 0xf0000000U));
            if (!provider)
                return last_error_;
            if (generate) {
                const auto algorithm = settings.spec == 1 ? 0xa400U : settings.spec == 2 ? 0x2400U : 0U;
                const auto policy = legacy_crypto::algorithm_for(algorithm, runtime_.crypt_providers.at(provider));
                if (!policy)
                    return 0x80090008U;
                auto bits = extended ? static_cast<std::uint32_t>(arg(2)) : settings.sign == 0x2400 ? 1024U : 0U;
                if (!bits)
                    bits = policy->default_bits;
                if (bits < policy->min_bits || bits > policy->max_bits || bits % 16)
                    return bad_data;
                std::uint32_t error{};
                auto der = legacy_crypto::generate_rsa(
                    runtime_, bits, [&](auto bytes) { return random_bytes(bytes); }, &error);
                if (!der)
                    return error;
                key.emplace();
                key->algorithm = algorithm;
                key->bits = bits;
                key->private_key = key->exportable = true;
                key->permissions |= 4U;
                key->der = std::move(*der);
            } else if (open_existing) {
                const auto stored = runtime_.legacy_crypto_user_keys.find({provider, settings.spec});
                if (stored == runtime_.legacy_crypto_user_keys.end())
                    return 0x8009000dU;
                key = stored->second;
            }
            if (out) {
                auto raw = legacy_crypto::export_rsa(*key, generate);
                if (raw.empty())
                    return bad_data;
                if (public_key) {
                    word(result, key->algorithm);
                    word(result, settings.hash);
                    word(result, static_cast<std::uint32_t>(raw.size()));
                    result.insert(result.end(), raw.begin(), raw.end());
                } else
                    result = std::move(raw);
            }
        }
        if (out) {
            allocated = allocate_heap(memory, result.size());
            if (!allocated)
                return 0x8007000eU;
        }
        if ((generate || install) && name_ptr) {
            // 新容器與完整金鑰一次發布；建立失敗時保留原有容器，輸出指標仍屬呼叫端。
            const auto context = private_key_context();
            std::uint32_t status;
            if (install || (arg(1) & 1U)) {
                auto saved = encode({{key->algorithm == 0x2400 ? 2U : 1U, *key}});
                status = private_key_store_write(context, settings.type, name, settings.machine, saved, true);
                OPENSSL_cleanse(saved.data(), saved.size());
            } else
                status = private_key_store_check_create(context, settings.type, name, settings.machine);
            if (status)
                return status;
        }
        if (out) {
            memory.write(GuestAddress{allocated}, result);
            memory.store(GuestAddress{out}, width, allocated);
            memory.store(GuestAddress{len}, 32, result.size());
            allocated = 0;
        }
        return 0;
    };
    std::uint32_t status;
    try {
        status = run();
    } catch (const MemoryFault &) {
        status = pointer_error;
    } catch (const std::invalid_argument &) {
        status = invalid;
    } catch (const std::bad_alloc &) {
        status = 0x8007000eU;
    } catch (const SecurityDescriptorError &e) {
        status = e.code;
    } catch (...) {
        cleanup();
        throw;
    }
    cleanup();
    if (status && !(status & 0x80000000U))
        status = 0x80070000U | (status & 0xffffU);
    threads_.items.at(threads_.current).strong_name_error = status;
    return status == 0;
}
