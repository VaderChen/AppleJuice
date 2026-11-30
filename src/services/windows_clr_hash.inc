// 兩個 CLR DLL 共用程序的 CryptoAPI 演算法與客體執行緒錯誤狀態。
std::uint32_t WindowsServices::clr_hash_call(GuestState &state, GuestMemory &memory, const WindowsCall &arg,
                                             std::string_view symbol) {
    const auto u32 = [&](unsigned i) { return static_cast<std::uint32_t>(arg(i)); };
    const auto default_hash = [](std::uint32_t id) { return id ? id : 0x8004U; };
    constexpr std::uint32_t no_provider = 0x80131414U;
    if (symbol == "StrongNameHashSize" || symbol == "StrongNameErrorInfo") {
        auto &error = threads_.items.at(threads_.current).strong_name_error;
        if (symbol == "StrongNameErrorInfo")
            return error;
        const auto *info = crypto_detail::hash_info(default_hash(u32(0)));
        if (!arg(1))
            error = 0x80004003U;
        else if (!info)
            error = no_provider;
        else {
            try {
                memory.store(GuestAddress{arg(1)}, 32, info->size);
                error = 0;
            } catch (const MemoryFault &) {
                error = 0x80004003U;
            }
        }
        return error == 0;
    }
    const bool blob = symbol == "GetHashFromBlob";
    if (symbol == "StrongNameFreeBuffer") {
        if (arg(0))
            (void)free_heap(memory, arg(0), state);
        return 0;
    }
    const bool assembly_token = symbol.starts_with("StrongNameTokenFromAssembly");
    const bool signature_size = symbol == "StrongNameSignatureSize";
    const bool image_blob = symbol == "StrongNameGetBlobFromImage";
    const bool file_blob = symbol == "StrongNameGetBlob";
    const bool comparing = symbol == "StrongNameCompareAssemblies";
    const bool identity = assembly_token || signature_size || symbol == "StrongNameTokenFromPublicKey";
    const bool verify_image = symbol == "StrongNameSignatureVerificationFromImage";
    const bool verify_ex = symbol == "StrongNameSignatureVerificationEx";
    const bool verifying = verify_image || verify_ex || symbol == "StrongNameSignatureVerification";
    const bool strong_name = verifying || identity || image_blob || file_blob || comparing;
    constexpr std::uint32_t bad_pointer = 0x80004003U, bad_key = 0x8013141eU;
    constexpr std::size_t largest_key = 12 + 20 + 8192 / 8;
    const auto identify = [&](std::span<const std::uint8_t> key) -> std::uint32_t {
        if (key.size() <= 12)
            return bad_key;
        const clr::SnapshotReader header(key);
        const auto sig = header.integer(0, 4), hash = header.integer(4, 4);
        if (header.integer(8, 4) != key.size() - 12)
            return bad_key;
        const bool neutral = key.size() == 16 && !sig && !hash && !header.integer(12, 4);
        if (!neutral && ((sig && (sig & 0xe000) != 0x2000) ||
                         (hash && ((hash & 0xe000) != 0x8000 || (hash & 511) < 4)) || key[12] != 6))
            return bad_key;
        const auto out = arg(assembly_token ? 1 : 2);
        if (!out)
            return bad_pointer;
        if (signature_size) {
            if (!crypto_detail::hash_info(default_hash(static_cast<std::uint32_t>(hash))) || (sig && sig != 0x2400))
                return no_provider;
            const auto bits = neutral ? 1024U : legacy_crypto::rsa_public_bits(key.subspan(12));
            if (!bits)
                return 0x80090005U;
            memory.store(GuestAddress{out}, 32, bits / 8);
            return 0;
        }
        const auto len = arg(assembly_token ? 2 : 3);
        if (!len)
            return bad_pointer;
        const std::uint8_t width = x86_ ? 32 : 64;
        const auto extended = symbol == "StrongNameTokenFromAssemblyEx";
        const auto key_out = extended ? arg(3) : 0, key_len = extended ? arg(4) : 0;
        memory.check(GuestAddress{out}, width / 8, Access::Write);
        memory.check(GuestAddress{len}, 4, Access::Write);
        if (key_out)
            memory.check(GuestAddress{key_out}, width / 8, Access::Write);
        if (key_len)
            memory.check(GuestAddress{key_len}, 4, Access::Write);
        if (!neutral && !legacy_crypto::rsa_public_bits(key.subspan(12))) {
            memory.store(GuestAddress{out}, width, 0);
            memory.store(GuestAddress{len}, 32, 8);
            return 0x80090005U;
        }
        const auto digest = crypto_detail::digest("SHA1", key);
        std::array<std::uint8_t, 8> token;
        std::copy_n(digest.rbegin(), token.size(), token.begin());
        const auto token_ptr = allocate_heap(memory, token.size());
        if (!token_ptr) {
            memory.store(GuestAddress{out}, width, 0);
            return 0x8007000eU;
        }
        std::uint64_t key_ptr{};
        try {
            if (key_out) {
                key_ptr = allocate_heap(memory, key.size());
                if (!key_ptr)
                    throw std::bad_alloc{};
                memory.write(GuestAddress{key_ptr}, key);
            }
            memory.write(GuestAddress{token_ptr}, token);
            memory.store(GuestAddress{out}, width, token_ptr);
            memory.store(GuestAddress{len}, 32, token.size());
            if (key_len)
                memory.store(GuestAddress{key_len}, 32, key.size());
            if (key_out)
                memory.store(GuestAddress{key_out}, width, key_ptr);
        } catch (...) {
            if (key_ptr)
                (void)free_heap(memory, key_ptr, state);
            (void)free_heap(memory, token_ptr, state);
            throw;
        }
        return 0;
    };
    const auto hash_input = [&](auto &&visit) -> std::uint32_t {
        const unsigned alg_index = blob ? 2 : 1;
        const auto algorithm = arg(alg_index), output = arg(alg_index + 1), length = arg(alg_index + 3);
        const auto capacity = u32(alg_index + 2);
        // 檔案入口先完成讀取才公布雜湊參數，讀取失敗須保留呼叫端的原值。
        const auto discard = [](auto) {};
        if (!algorithm || !output || !length) {
            if (!blob)
                visit(discard);
            return 0x80070057U;
        }
        const auto id = static_cast<std::uint32_t>(memory.load(GuestAddress{algorithm}, 32));
        const auto publish_parameters = [&] {
            if (!id)
                memory.store(GuestAddress{algorithm}, 32, default_hash(id));
            memory.store(GuestAddress{length}, 32, capacity);
        };
        if (blob)
            publish_parameters();
        const auto *info = crypto_detail::hash_info(default_hash(id));
        if (!info) {
            if (!blob) {
                visit(discard);
                publish_parameters();
            }
            return no_provider;
        }
        const bool combined = info->id == 0x8008;
        CryptoHash hash(combined ? "MD5" : info->name, false, {});
        std::optional<CryptoHash> tail;
        if (combined)
            tail.emplace("SHA1", false, std::span<const std::uint8_t>{});
        visit([&](std::span<const std::uint8_t> data) {
            hash.update(data);
            if (tail)
                tail->update(data);
        });
        if (!blob)
            publish_parameters();
        memory.store(GuestAddress{length}, 32, info->size);
        if (capacity < info->size)
            return 0x800700eaU;
        auto bytes = hash.digest();
        if (tail) {
            const auto extra = tail->digest();
            bytes.insert(bytes.end(), extra.begin(), extra.end());
        }
        memory.write(GuestAddress{output}, bytes);
        return 0;
    };
    std::uint32_t status{};
    std::array<std::uint64_t, 2> owned_handles{};
    unsigned owned_count{};
    const auto close = [&] {
        while (owned_count)
            (void)nested_service(state, memory, "kernel32.dll", "CloseHandle", {owned_handles[--owned_count]});
    };
    const auto open_file = [&](std::uint64_t path, bool wide) {
        if (!path)
            throw SecurityDescriptorError{87};
        const auto handle = nested_service(state, memory, "kernel32.dll", wide ? "CreateFileW" : "CreateFileA",
                                            {path, 0x80000000, 1, 0, 3, 0x08000000, 0});
        if (handle == (x86_ ? UINT32_MAX : UINT64_MAX) || handle == UINT64_MAX)
            throw SecurityDescriptorError{last_error_};
        owned_handles.at(owned_count++) = handle;
        return handle;
    };
    const auto check_unchanged = [](auto &reader) {
        if constexpr (requires { reader.finish(); })
            reader.finish();
    };
    const auto with_reader = [&](std::uint64_t handle, auto &&visit) {
        const auto it = files_.find(handle);
        if (it == files_.end())
            throw SecurityDescriptorError{6};
        const auto &file = it->second;
        if (file.directory->loaded || file.metadata.attributes & 0x10 || (!file.native && !file.bytes) ||
            file.pipe || file.serial || file.hid || file.usb)
            throw SecurityDescriptorError{6};
        const auto checked = [&](auto &reader) {
            if (reader.size() >= UINT32_MAX)
                throw SecurityDescriptorError{223};
            visit(reader, file);
        };
        if (file.native) {
            if (!runtime_.network.external_io)
                throw HostCallFault("compare 不允許 CLR 檔案 I/O");
            image_file::Reader reader(*file.native);
            checked(reader);
        } else {
            clr::SnapshotReader reader(*file.bytes);
            checked(reader);
        }
    };
    try {
        std::array<std::uint8_t, 32768> scratch;
        const auto chunks = [&](std::uint64_t count, auto &&read, auto &&accept) {
            for (std::uint64_t offset = 0; offset < count;) {
                auto part = std::span{scratch}.first(
                    static_cast<std::size_t>(std::min<std::uint64_t>(scratch.size(), count - offset)));
                read(offset, part);
                accept(part);
                offset += part.size();
            }
        };
        const auto collect = [&](auto &reader) -> std::uint32_t {
            const auto layout = clr::assembly_blob(reader);
            const auto out = arg(image_blob ? 2 : 1), len = arg(image_blob ? 3 : 2);
            memory.check(GuestAddress{len}, 4, Access::Write);
            if (memory.load(GuestAddress{len}, 32) < layout.size) {
                memory.store(GuestAddress{len}, 32, layout.size);
                return 0x80070057U;
            }
            memory.check(GuestAddress{out}, layout.size, Access::Write);
            const auto source = arg(0);
            const bool overlap = image_blob && (out >= source ? out - source < reader.size() : source - out < layout.size);
            std::vector<std::uint8_t> snapshot;
            if (overlap)
                snapshot.resize(layout.size);
            if (image_blob)
                for (const auto &[range, zero] : layout.pieces)
                    if (!zero)
                        memory.check(GuestAddress{source + range.offset}, range.size, Access::Read);
            std::uint32_t written{};
            for (const auto &[range, zero] : layout.pieces) {
                chunks(range.size, [&](auto offset, auto part) {
                    if (zero)
                        std::fill(part.begin(), part.end(), 0);
                    else
                        reader.read(range.offset + offset, part);
                }, [&](auto part) {
                    if (overlap)
                        std::copy(part.begin(), part.end(), snapshot.begin() + written);
                    else
                        memory.write(GuestAddress{out + written}, part);
                    written += static_cast<std::uint32_t>(part.size());
                });
            }
            check_unchanged(reader);
            if (overlap)
                memory.write(GuestAddress{out}, snapshot);
            memory.store(GuestAddress{len}, 32, written);
            return 0;
        };
        const auto verify = [&](auto &reader) {
            const auto out = arg(verify_image ? 3 : 2);
            if (out)
                memory.check(GuestAddress{out}, verify_ex ? 1 : 4, Access::Write);
            clr::MetadataStreams streams;
            clr::AssemblyLayout layout;
            clr::metadata_range(reader, &streams, &layout);
            const auto sig = layout.signature;
            const auto overlaps = [&](clr::FileRange field) {
                return sig.size && sig.offset < field.offset + field.size && field.offset < sig.offset + sig.size;
            };
            if (overlaps({layout.cor, 72}) || overlaps(layout.metadata))
                image_file::invalid();
            const auto allowed = [&](const auto &identity_key, const auto &replacement) {
                // 僅使用客體登錄。複本比較模式使用已載入的記憶體狀態。
                if (!registry_file_.empty() && !runtime_.network.external_io)
                    return clr::keys_allowed(runtime_.registry, identity_key, replacement);
                RegistryTransaction transaction(runtime_.registry, registry_file_, &registry_store_cache_, true);
                if (transaction.error)
                    throw SecurityDescriptorError{transaction.error};
                return clr::keys_allowed(runtime_.registry, identity_key, replacement);
            };
            unsigned flags{};
            try {
                flags = clr::verify_assembly_signature(reader, layout, streams, allowed);
                check_unchanged(reader);
            } catch (...) {
                if (out && !verify_ex)
                    memory.store(GuestAddress{out}, 32, 0);
                throw;
            }
            if (out)
                memory.store(GuestAddress{out}, verify_ex ? 8 : 32, verify_ex ? 1U : flags);
        };
        if (verifying && !arg(0)) {
            status = bad_pointer;
        } else if (verify_image) {
            clr::GuestImageReader image(memory,arg(0),u32(1),x86_);
            verify(image);
        } else if ((file_blob || comparing) && (!arg(0) || !arg(1) || !arg(2))) {
            status = bad_pointer;
        } else if (image_blob) {
            if (!arg(0) || !arg(2) || !arg(3))
                status = bad_pointer;
            else {
                clr::GuestImageReader image(memory, arg(0), u32(1), x86_);
                status = collect(image);
            }
        } else if (identity && (!arg(0) || (assembly_token && (!arg(1) || !arg(2))))) {
            status = bad_pointer;
        } else if (identity && !assembly_token) {
            const auto size = u32(1);
            if (size > largest_key)
                status = bad_key;
            else {
                std::vector<std::uint8_t> key(size);
                memory.read(GuestAddress{arg(0)}, key);
                status = identify(key);
            }
        } else if (blob) {
            status = hash_input([&](auto accept) {
                chunks(
                    u32(1), [&](auto offset, auto part) { memory.read(GuestAddress{arg(0) + offset}, part); },
                    accept);
            });
        } else {
            const auto handle = symbol == "GetHashFromHandle" ? arg(0)
                : open_file(arg(0), strong_name || symbol.ends_with("W"));
            with_reader(handle, [&](auto &reader, const auto &file) {
                if (verifying) {
                    verify(reader);
                    return;
                }
                if (file_blob) {
                    status = collect(reader);
                    return;
                }
                if (comparing) {
                    const auto first = clr::comparison_layout(reader);
                    with_reader(open_file(arg(1), true), [&](auto &other, const auto &) {
                        const auto second = clr::comparison_layout(other);
                        const auto result = clr::compare_assemblies(reader, first, other, second);
                        check_unchanged(reader);
                        check_unchanged(other);
                        memory.store(GuestAddress{arg(2)}, 32, result);
                    });
                    return;
                }
                if (assembly_token) {
                    const auto key_range = clr::assembly_public_key(reader);
                    if (!key_range.size)
                        status = 0x8013141bU;
                    else if (key_range.size > largest_key)
                        status = bad_key;
                    else {
                        std::vector<std::uint8_t> key(key_range.size);
                        reader.read(key_range.offset, key);
                        status = identify(key);
                    }
                    return;
                }
                auto range = clr::FileRange{0, reader.size()};
                if (symbol.starts_with("GetHashFromAssembly"))
                    range = clr::metadata_range(reader);
                auto &cursor = runtime_.win_file_positions.at(file.object);
                const auto guard = cursor.lock();
                cursor = range.offset;
                if (!(file.access & 0x80000001U))
                    throw SecurityDescriptorError{5};
                // CLR 從檔案起點讀取。參數或緩衝區有誤時，共用游標仍停在讀取終點。
                status = hash_input([&](auto accept) {
                    chunks(
                        range.size,
                        [&](auto offset, auto part) {
                            reader.read(range.offset + offset, part);
                            cursor = range.offset + offset + part.size();
                        },
                        accept);
                });
            });
        }
    } catch (const clr::SignatureError &error) {
        status = error.status;
    } catch (const cng::Error &error) {
        status = error.code;
    } catch (const SecurityDescriptorError &error) {
        status = 0x80070000U | (error.code & 0xffff);
    } catch (const MemoryFault &) {
        status = strong_name ? bad_pointer : 0x800703e6U;
    } catch (const std::invalid_argument &) {
        status = 0x8013141dU;
    } catch (const std::bad_alloc &) {
        status = 0x8007000eU;
    } catch (...) {
        close();
        throw;
    }
    close();
    if (strong_name) {
        threads_.items.at(threads_.current).strong_name_error = status;
        return status == 0;
    }
    return status;
}
