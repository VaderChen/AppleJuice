// 與驗章共用 PE 正規化、公鑰遷移與 RSA 後端；檔案及容器僅透過客體服務開啟。
std::uint32_t WindowsServices::clr_sign_call(GuestState &state, GuestMemory &memory, const WindowsCall &arg,
                                             std::string_view symbol) {
    constexpr std::uint32_t pointer_error = 0x80004003U, invalid = 0x80070057U;
    const auto path_ptr = arg(0), container = arg(1), input = arg(2), out = arg(4), length = arg(5);
    const auto flags = symbol.ends_with("Ex") ? static_cast<std::uint32_t>(arg(6)) : 0U;
    const std::uint8_t width = x86_ ? 32 : 64;
    std::uint64_t provider{}, allocated{}, scratch{}, assembly{}, module{};
    const auto close = [&](std::uint64_t &handle) {
        if (handle) {
            (void)nested_service(state, memory, "kernel32.dll", "CloseHandle", {handle});
            handle = 0;
        }
    };
    const auto open = [&](std::uint64_t pointer, bool writing) {
        const auto h =
            nested_service(state, memory, "kernel32.dll", "CreateFileW",
                           {pointer, writing ? 0xc0000000U : 0x80000000U, writing ? 0U : 1U, 0, 3, 0x08000000U, 0});
        if (h == UINT64_MAX || (x86_ && h == UINT32_MAX))
            throw SecurityDescriptorError{last_error_};
        return h;
    };
    const auto cleanup = [&] {
        close(module);
        close(assembly);
        if (provider)
            (void)release_crypto_provider(provider);
        if (allocated)
            (void)free_heap(memory, allocated, state);
        if (scratch)
            (void)free_heap(memory, scratch, state);
    };
    const auto run = [&]() -> std::uint32_t {
        auto settings = clr_key_settings();
        cng::Key private_key(nullptr, EVP_PKEY_free);
        if (input) {
            const auto size = static_cast<std::uint32_t>(arg(3));
            if (!size || size > 20 + (8192 / 8) * 9 / 2)
                return invalid;
            ClrKeyBytes raw;
            raw.data.resize(size);
            memory.read(GuestAddress{input}, raw.data);
            auto imported = legacy_crypto::import_rsa(raw.data);
            if (!imported || !imported->private_key)
                return invalid;
            ClrKeyBytes secret{std::move(imported->der)};
            if (imported->algorithm != (settings.spec == 1 ? 0xa400U : settings.spec == 2 ? 0x2400U : 0U))
                return 0x8009000dU;
            private_key = cng::decode(secret.data, true);
        }
        if ((out || !path_ptr) && !length)
            return pointer_error;
        if (out && path_ptr)
            memory.check(GuestAddress{out}, width / 8, Access::Write);
        if (out || !path_ptr)
            memory.check(GuestAddress{length}, 4, Access::Write);
        const auto resolve_key = [&](std::uint32_t algorithm) {
            settings.hash = algorithm;
            if (!settings.select_provider())
                throw clr::SignatureError{0x80131414U};
            std::string name;
            if (!input) {
                name = utf16_to_utf8(read_utf16(memory, GuestAddress{container}, 4097));
                if (name.empty() || name.size() > 4096)
                    throw clr::SignatureError{invalid};
            }
            provider = acquire_crypto_provider(name, settings.csp, settings.type,
                                               input              ? 0xf0000000U
                                               : settings.machine ? 32U
                                                                  : 0U);
            if (!provider)
                throw clr::SignatureError{last_error_};
            if (!legacy_crypto::algorithm_for(algorithm, runtime_.crypt_providers.at(provider)))
                throw clr::SignatureError{0x80090008U};
            if (private_key)
                return;
            const auto key = runtime_.legacy_crypto_user_keys.find({provider, settings.spec});
            if (key == runtime_.legacy_crypto_user_keys.end())
                throw clr::SignatureError{0x8009000dU};
            private_key = cng::decode(key->second.der, true);
        };
        if (!path_ptr) {
            if (!input && !container)
                return invalid;
            resolve_key(settings.hash);
            memory.store(GuestAddress{length}, 32, cng::signature_size(private_key.get()));
            return 0;
        }
        const auto path = read_utf16(memory, GuestAddress{path_ptr}, 32768);
        assembly = open(path_ptr, true);
        auto &file = files_.at(assembly);
        if (!file.native || !filesystem_.writable())
            return 5;
        if (!runtime_.network.external_io)
            throw HostCallFault("compare 不允許原生組件簽署");
        if (file.directory->loaded || file.metadata.attributes & 0x10 || file.pipe || file.hid || file.serial ||
            file.usb)
            return 6;
        image_file::Reader source(*file.native);
        if (source.size() >= UINT32_MAX)
            return 223;
        clr::SigningImage image(source);
        clr::MetadataStreams streams;
        clr::AssemblyLayout layout;
        clr::metadata_range(source, &streams, &layout);
        const auto sig = layout.signature;
        const auto overlaps = [&](clr::FileRange r) {
            return sig.size && sig.offset < r.offset + r.size && r.offset < sig.offset + sig.size;
        };
        if (overlaps({layout.cor, 72}) || overlaps(layout.metadata))
            image_file::invalid();
        clr::FileRange attribute{}, identity{};
        clr::AssemblyFiles linked;
        if ((flags & 1) || container || input) {
            identity = clr::assembly_public_key(source, streams, container || input ? &attribute : nullptr, &linked);
        }
        if (flags & 1) {
            const auto parent = path.substr(0, path.find_last_of(u"\\/") + 1);
            clr::rehash_files(source, image, streams, linked, [&](const std::u16string &name, const auto &algorithm) {
                if (parent.size() + name.size() >= 32767)
                    throw SecurityDescriptorError{206};
                const auto wide = utf16_bytes(parent + name);
                scratch = allocate_heap(memory, wide.size());
                if (!scratch)
                    throw std::bad_alloc{};
                memory.write(GuestAddress{scratch}, wide);
                module = open(scratch, false);
                (void)free_heap(memory, scratch, state);
                scratch = 0;
                auto &f = files_.at(module);
                if (f.directory->loaded || f.metadata.attributes & 0x10 || f.pipe || f.serial || f.hid || f.usb)
                    throw SecurityDescriptorError{6};
                clr::SignatureBytes digest;
                if (f.native) {
                    image_file::Reader reader(*f.native);
                    digest = clr::module_digest(reader, algorithm);
                    reader.finish();
                } else if (f.bytes) {
                    clr::SnapshotReader reader(*f.bytes);
                    digest = clr::module_digest(reader, algorithm);
                } else
                    throw SecurityDescriptorError{6};
                close(module);
                return digest;
            });
        }
        clr::SignatureBytes signature;
        if (input || container) {
            const auto public_key =
                clr::assembly_signing_key(image, identity, attribute, [](const auto &, const auto &) { return true; });
            const auto algorithm = public_key.declared_hash ? public_key.hash : crypto_detail::hash_info(settings.hash);
            if (!algorithm)
                return 0x80131414U;
            resolve_key(algorithm->id);
            if (!(flags & 2) && EVP_PKEY_eq(public_key.native.get(), private_key.get()) != 1)
                return 0x80131421U;
            if (sig.size != cng::signature_size(private_key.get()))
                return 0x80131420U;
            auto cor_flags = static_cast<std::uint32_t>(source.integer(layout.cor + 16, 4));
            image.stage_word(layout.cor + 16, flags & 2 ? cor_flags & ~8U : cor_flags | 8U);
            const auto digest = clr::assembly_digest(image, layout, algorithm->name);
            signature = cng::sign(private_key.get(), digest, {2, EVP_get_digestbyname(algorithm->name), 0});
            std::ranges::reverse(signature);
            if (out) {
                allocated = allocate_heap(memory, signature.size());
                if (!allocated)
                    throw std::bad_alloc{};
                memory.write(GuestAddress{allocated}, signature);
            } else
                image.stage(sig.offset, signature);
        }
        image.checksum(layout.header.at + 24 + 64);
        image.commit(*file.native);
        if (allocated) {
            memory.store(GuestAddress{out}, width, allocated);
            memory.store(GuestAddress{length}, 32, signature.size());
            allocated = 0;
        }
        return 0;
    };
    std::uint32_t status;
    try {
        status = run();
    } catch (const clr::SignatureError &e) {
        status = e.status;
    } catch (const cng::Error &e) {
        status = e.code;
    } catch (const SecurityDescriptorError &e) {
        status = e.code;
    } catch (const std::invalid_argument &) {
        status = 0x8013141dU;
    } catch (const MemoryFault &) {
        status = pointer_error;
    } catch (const std::bad_alloc &) {
        status = 0x8007000eU;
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
