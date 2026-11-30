const bool get = name.ends_with("GetClassObject"), enroll = name.ends_with("RegisterClassObjects");
const bool legacy = name.starts_with("AtlLegacy"), split = name.starts_with("AtlSplit");
const bool module_first = legacy || name.starts_with("Atl80");
const auto module = call(0);
const auto out = get ? call(3) : 0;
const auto clsid = get ? call(1) : 0, iid = get ? call(2) : 0;
const auto context = enroll ? call(1) : 0, flags = enroll ? call(2) : 0;
const auto pointer = [&](std::uint64_t address) { return m.load(GuestAddress{address}, bits); };
const auto store_pointer = [&](std::uint64_t address, std::uint64_t value) { m.store(GuestAddress{address}, bits, value); };
if (get && !module_first) {
    if (!out) co_return finish(e_pointer);
    store_pointer(out, 0);
}
if (!module) co_return finish(e_invalidarg);
const auto size = m.load(GuestAddress{module}, 32);
if (get && !legacy && !size) co_return finish(0x8000ffffU);
if (get && module_first) {
    if (!out) co_return finish(e_pointer);
    store_pointer(out, 0);
}
constexpr std::uint32_t unavailable = 0x80040111U;
const auto failed = [](std::uint32_t hr) { return (hr & 0x80000000U) != 0; };
const bool compact = legacy && size == atl_module_v1_size(unit);
const auto stride = unit * (legacy ? (compact ? 7U : 9U) : 1U);
const auto lock = module + (legacy ? atl_module_v1_size(unit) - atl_module_section_size(unit) : 4U * unit);
auto cursor = pointer(module + (legacy ? 4U : 2U) * unit);
const auto end = legacy ? 0 : pointer(module + 3 * unit);
std::uint32_t hr = enroll && !legacy ? 1U : 0U;
std::uint64_t unknown = 0, temporary = 0;
while (legacy ? cursor != 0 : cursor < end) {
    const auto entry = legacy ? cursor : pointer(cursor);
    cursor += stride;
    if (!entry) continue;
    const auto class_id = pointer(entry);
    if (legacy && !class_id) break;
    const auto creator = pointer(entry + 2 * unit);
    if (get || enroll) {
        if (!creator) {
            if (enroll) hr = 0;
            continue;
        }
        if (get && (m.load(GuestAddress{class_id}, 64) != m.load(GuestAddress{clsid}, 64) ||
                    m.load(GuestAddress{class_id + 8}, 64) != m.load(GuestAddress{clsid + 8}, 64))) continue;
    }
    const auto cache = split ? pointer(entry + 4 * unit) : entry + 4 * unit;
    const auto cookie = cache + unit;
    if (!get && !enroll) {
        const auto token = m.load(GuestAddress{cookie}, 32);
        hr = (legacy || token) ? static_cast<std::uint32_t>(co_await api("ole32.dll","CoRevokeClassObject",{token})) : 0U;
        if (hr) break;
        continue;
    }

    if (!unknown) unknown = bytes(com_agile_iunknown);
    const auto create = pointer(entry + 3 * unit);
    if (enroll) {
        if (!temporary) temporary = scratch(unit);
        store_pointer(temporary, 0);
        hr = static_cast<std::uint32_t>(co_await service_callback::call_value(creator,{create,unknown,temporary}));
        const auto factory = pointer(temporary);
        if (!failed(hr))
            hr = static_cast<std::uint32_t>(co_await api("ole32.dll","CoRegisterClassObject",{class_id,factory,context,flags,cookie}));
        if (factory) (void)co_await com(factory,2,{});
        if (legacy ? hr != 0 : failed(hr)) break;
        continue;
    }

    if (!pointer(cache)) {
        if (split) temporary = scratch(unit);
        (void)co_await api("kernel32.dll","EnterCriticalSection",{lock});
        if (!pointer(cache)) {
            hr = static_cast<std::uint32_t>(co_await service_callback::call_value(creator,{create,unknown,split ? temporary : cache}));
            if (split && !failed(hr) && pointer(temporary)) {
                const auto encoded = co_await api("kernel32.dll","EncodePointer",{pointer(temporary)});
                store_pointer(cache,encoded);
            }
        }
        (void)co_await api("kernel32.dll","LeaveCriticalSection",{lock});
    }
    auto factory = pointer(cache);
    if (factory) {
        if (split) factory = co_await api("kernel32.dll","DecodePointer",{factory});
        hr = static_cast<std::uint32_t>(co_await com(factory,0,{iid,out}));
    }
    break;
}
if (get && !hr && !pointer(out)) hr = unavailable;
co_return finish(hr);
