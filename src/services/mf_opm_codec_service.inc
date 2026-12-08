if (service.symbol == "MFGetMFTMerit") {
    return nested_continuation(state, memory, service.symbol,
        [this, service](GuestState& guest, GuestMemory& mem) -> service_callback::Task<std::optional<std::uint32_t>> {
        using namespace mf_opm;
        const WindowsCall call(guest, mem, service);
        const auto transform = call(0), verifier_address = call(2), output = call(3);
        const auto verifier_size = static_cast<std::uint32_t>(call(1));
        const auto finish = [&](std::uint32_t hr) {
            call.return_to(guest, hr);
            return std::optional<std::uint32_t>{};
        };
        if (!transform || !verifier_address || !output || !verifier_size || verifier_size > max_verifier)
            co_return finish(invalid);
        const std::uint8_t width = x86_ ? 32 : 64;
        const auto load_grl = [&]() -> std::vector<std::uint8_t> {
            if (!runtime_.network.external_io) return {};
            std::optional<std::u16string> directory;
            {
                RegistryTransaction transaction(runtime_.registry, registry_file_, &registry_store_cache_, true);
                if (transaction.error) return {};
                try {
                    const auto machine = registry_security_handle(0x80000002U, 1).first;
                    const auto key = machine + u"\\system\\currentcontrolset\\services\\peauth";
                    (void)registry_security_access(key, 1);
                    const RegistryTextView registry{runtime_.registry, {}, std::nullopt, false};
                    directory = registry.value_at(key, u"datapath");
                } catch (const SecurityDescriptorError&) { return {}; }
            }
            if (!directory || directory->empty() || directory->size() > 259) return {};
            if (!directory->ends_with(u'\\') && !directory->ends_with(u'/')) *directory += u'\\';
            *directory += u"Active.GRL";
            const auto file = filesystem_.open_reader(utf16_to_utf8(*directory));
            if (file.error || !file.file || !file.metadata.size || file.metadata.size > max_grl) return {};
            std::vector<std::uint8_t> bytes(static_cast<std::size_t>(file.metadata.size));
            for (std::size_t offset = 0; offset < bytes.size();) {
                const auto read = file.file->read(std::span(bytes).subspan(offset), offset);
                if (read.error || !read.bytes || read.bytes > bytes.size() - offset) return {};
                offset += read.bytes;
            }
            return bytes;
        };

        GuestScratch scratch(*this, mem, guest);
        std::uint64_t endpoint = 0, task_certificate = 0;
        std::uint32_t status = 0, merit = 0;
        const auto succeeded = [](std::uint32_t hr) { return (hr & 0x80000000U) == 0; };
        try {
            const auto query = [&]() -> service_callback::Task<std::uint32_t> {
                mem.check(GuestAddress{output}, 4, Access::Write);
                std::vector<std::uint8_t> verifier(verifier_size);
                mem.read(GuestAddress{verifier_address}, verifier);
                const auto frame = scratch.allocate(64);
                if (!frame) co_return 0x8007000eU;
                const auto object_out = frame + 24, count_out = frame + 32;
                const auto nonce_out = frame + 40, certificate_out = frame + 56;
                constexpr auto opm_iid = mf::guid(0x0a15159d,0x41c7,0x4456,{0x93,0xe1,0x28,0x4c,0xd6,0x1d,0x4e,0x8d});
                constexpr auto ks_iid = mf::guid(0x28f54685,0x06fd,0x11d2,{0xb2,0x7a,0,0xa0,0xc9,0x22,0x31,0x96});
                constexpr auto ks_method_set = mf::guid(0x06f414bb,0xf43a,0x4fe2,{0xa5,0x66,0x77,0x4b,0x4c,0x81,0xf0,0xdb});
                const auto qi = mf_com_slot(mem, width, transform, 0);
                const auto query_interface = [&](const Guid& iid) -> service_callback::Task<std::uint32_t> {
                    mem.write(GuestAddress{frame}, iid);
                    mem.store(GuestAddress{object_out}, width, 0);
                    const auto hr = static_cast<std::uint32_t>(co_await service_callback::call_value(qi, {transform, frame, object_out}));
                    if (succeeded(hr)) endpoint = mem.load(GuestAddress{object_out}, width);
                    co_return endpoint ? 0U : succeeded(hr) ? no_interface : hr;
                };
                auto hr = co_await query_interface(opm_iid);
                const bool use_ks = !succeeded(hr);
                if (use_ks) {
                    hr = co_await query_interface(ks_iid);
                    if (!succeeded(hr)) co_return hr;
                }
                const auto ks_method = [&](std::uint32_t id, std::uint64_t buffer, std::uint32_t size)
                    -> service_callback::Task<std::uint32_t> {
                    mem.write(GuestAddress{frame}, ks_method_set);
                    mem.store(GuestAddress{frame + 16}, 32, id);
                    mem.store(GuestAddress{frame + 20}, 32, 1);
                    mem.store(GuestAddress{count_out}, 32, 0);
                    co_return static_cast<std::uint32_t>(co_await service_callback::call_value(
                        mf_com_slot(mem, width, endpoint, 4), {endpoint, frame, 24, buffer, size, count_out}));
                };
                std::array<std::uint8_t, 16> nonce{};
                std::vector<std::uint8_t> certificate;
                if (use_ks) {
                    hr = co_await ks_method(0, 0, 0);
                    if (hr != 0x800700eaU) co_return succeeded(hr) ? 0x8000ffffU : hr;
                    const auto capacity = static_cast<std::uint32_t>(mem.load(GuestAddress{count_out}, 32));
                    if (capacity <= nonce.size() || capacity > max_bundle + nonce.size()) co_return bad_signature;
                    const auto buffer = scratch.allocate(capacity);
                    if (!buffer) co_return 0x8007000eU;
                    hr = co_await ks_method(0, buffer, capacity);
                    if (!succeeded(hr)) co_return hr;
                    const auto total = static_cast<std::uint32_t>(mem.load(GuestAddress{count_out}, 32));
                    if (total <= nonce.size() || total > capacity) co_return bad_signature;
                    mem.read(GuestAddress{buffer}, nonce);
                    certificate.resize(total - nonce.size());
                    mem.read(GuestAddress{buffer + nonce.size()}, certificate);
                } else {
                    mem.write(GuestAddress{nonce_out}, nonce);
                    mem.store(GuestAddress{certificate_out}, width, 0);
                    mem.store(GuestAddress{count_out}, 32, 0);
                    hr = static_cast<std::uint32_t>(co_await service_callback::call_value(
                        mf_com_slot(mem, width, endpoint, 3), {endpoint, nonce_out, certificate_out, count_out}));
                    task_certificate = mem.load(GuestAddress{certificate_out}, width);
                    if (!succeeded(hr)) co_return hr;
                    const auto size = static_cast<std::uint32_t>(mem.load(GuestAddress{count_out}, 32));
                    if (!task_certificate || !size || size > max_bundle) co_return bad_signature;
                    certificate.resize(size);
                    mem.read(GuestAddress{task_certificate}, certificate);
                    mem.read(GuestAddress{nonce_out}, nonce);
                }

                const auto grl_data = load_grl();
                if (grl_data.empty()) co_return old_grl;
                const auto anchors = system_anchors();
                const auto grl = verify_grl(grl_data, {anchors, grl_roots});
                if (grl.status) co_return old_grl;
                auto hardware = verify_hardware(certificate, grl.certificates, {anchors, codec_roots});
                if (hardware.status) co_return hardware.status;

                Session session;
                std::array<std::uint8_t, 256> encrypted{};
                if (!session.initialize(hardware.key.get(), nonce, encrypted)) co_return crypto_failure;
                const auto request_at = scratch.allocate(request_size);
                if (!request_at) co_return 0x8007000eU;
                mem.write(GuestAddress{request_at}, encrypted);
                if (use_ks) hr = co_await ks_method(1, request_at, static_cast<std::uint32_t>(encrypted.size()));
                else hr = static_cast<std::uint32_t>(co_await service_callback::call_value(
                    mf_com_slot(mem, width, endpoint, 4), {endpoint, request_at}));
                if (!succeeded(hr)) co_return hr;

                std::array<std::uint8_t, request_size> request{};
                std::array<std::uint8_t, reply_size> reply{};
                if (!session.build_request(verifier, request)) co_return bad_mac;
                mem.write(GuestAddress{request_at}, request);
                auto reply_at = request_at;
                if (use_ks) {
                    hr = co_await ks_method(2, request_at, request_size);
                    if (succeeded(hr) && mem.load(GuestAddress{count_out}, 32) != reply_size) co_return 0x8007007aU;
                } else {
                    reply_at = scratch.allocate(reply_size);
                    if (!reply_at) co_return 0x8007000eU;
                    mem.write(GuestAddress{reply_at}, reply);
                    hr = static_cast<std::uint32_t>(co_await service_callback::call_value(
                        mf_com_slot(mem, width, endpoint, 5), {endpoint, request_at, reply_at}));
                }
                if (!succeeded(hr)) co_return hr;
                mem.read(GuestAddress{reply_at}, reply);
                co_return session.receive(reply, merit);
            };
            status = co_await query();
        } catch (const MemoryFault&) { status = pointer_error; }
          catch (const std::bad_alloc&) { status = 0x8007000eU; }
          catch (const std::invalid_argument&) { status = invalid; }
        try {
            if (task_certificate)
                (void)nested_service(guest, mem, "ole32.dll", "CoTaskMemFree", {task_certificate});
        } catch (const MemoryFault&) { if (succeeded(status)) status = pointer_error; }
        try {
            if (endpoint)
                (void)co_await service_callback::call_value(mf_com_slot(mem, width, endpoint, 2), {endpoint});
            if (succeeded(status)) mem.store(GuestAddress{output}, 32, merit);
        } catch (const MemoryFault&) { if (succeeded(status)) status = pointer_error; }
        ERR_clear_error();
        co_return finish(status);
    });
}
