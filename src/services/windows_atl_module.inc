// ATL 3 的模組負責物件表、臨界區段及可選的私有堆積；後續版本只共用終止回呼契約。
const auto module = call(0);
const bool legacy = name != "AtlCallTermFunc" && name != "AtlModuleAddTermFunc";
if (!module) {
    if (name == "AtlCallTermFunc")
        (void)co_await api("kernel32.dll", "RaiseException", {0xc0000005U, 1, 0, 0});
    co_return finish(e_invalidarg);
}
const auto size = static_cast<unsigned>(m.load(GuestAddress{module}, 32));
if (legacy && !atl_module_valid_size(unit, size)) co_return finish(e_invalidarg);
const bool compact = legacy && size == atl_module_v1_size(unit);
const auto read_ptr = [&](std::uint64_t address) { return m.load(GuestAddress{address}, bits); };
const auto write_ptr = [&](std::uint64_t address, std::uint64_t value) { m.store(GuestAddress{address}, bits, value); };
const auto head = module + atl_module_term_head(unit, legacy);
const auto lock = module + atl_module_term_lock(unit, legacy);
if (name.ends_with("AddTermFunc")) {
    if (compact) co_return finish(0);
    const auto callback = call(1), value = call(2);
    const auto node = co_await api("msvcrt.dll", "malloc", {3 * unit});
    if (!node) co_return finish(e_outofmemory);
    write_ptr(node, callback);
    write_ptr(node + unit, value);
    (void)co_await api("kernel32.dll", "EnterCriticalSection", {lock});
    write_ptr(node + 2 * unit, read_ptr(head));
    write_ptr(head, node);
    (void)co_await api("kernel32.dll", "LeaveCriticalSection", {lock});
    co_return finish(0);
}

const auto window_head = module + atl_window_head_offset(unit, true);
const auto section_size = atl_module_section_size(unit);
if (legacy) {
    const bool init = name == "AtlModuleInit";
    if (init) {
        const auto map = call(1), instance = call(2);
        for (unsigned i = 1; i <= 3; ++i) write_ptr(module + i * unit, instance);
        write_ptr(module + 4 * unit, map);
        m.store(GuestAddress{module + 5 * unit}, 32, 0);
        write_ptr(module + 6 * unit, 0);
        for (unsigned i = 0; i < 3; ++i)
            (void)co_await api("kernel32.dll", "InitializeCriticalSection", {lock + i * section_size});
        if (!compact) {
            write_ptr(window_head, 0);
            m.store(GuestAddress{window_head + unit}, 8, 1);
            m.store(GuestAddress{window_head + 3 * unit}, 32, 0);
            write_ptr(window_head + 4 * unit, 0);
            m.store(GuestAddress{window_head + 5 * unit}, 32, 0);
            write_ptr(head, 0);
        }
    }
    // 最後一筆以空 CLSID 表示。舊前綴用七槽物件表，完整模組用九槽。
    if (!init || !compact) {
        const auto stride = (compact ? 7U : 9U) * unit;
        for (auto entry = read_ptr(module + 4 * unit); entry && read_ptr(entry); entry += stride) {
            if (!init) {
                const auto factory = read_ptr(entry + 4 * unit);
                if (factory) {
                    (void)co_await com(factory, 2, {});
                    write_ptr(entry + 4 * unit, 0);
                }
            }
            if (!compact) {
                const auto main = read_ptr(entry + 8 * unit);
                if (main) (void)co_await service_callback::call_value(main, {init ? 1U : 0U});
            }
        }
    }
    if (init) co_return finish(0);
    for (unsigned i = 0; i < 3; ++i)
        (void)co_await api("kernel32.dll", "DeleteCriticalSection", {lock + i * section_size});
    if (compact) co_return finish(0);
}

// 回呼可查看目前節點，亦可調整下一個節點，呼叫返回後才讀取鏈結。
for (auto node = read_ptr(head); node;) {
    (void)co_await service_callback::call_value(read_ptr(node), {read_ptr(node + unit)});
    const auto done = node;
    node = read_ptr(node + 2 * unit);
    (void)co_await api("msvcrt.dll", "free", {done});
}
write_ptr(head, 0);
if (legacy) {
    const auto heap = read_ptr(module + 6 * unit);
    if (heap && m.load(GuestAddress{window_head + unit}, 8)) {
        const auto heaps = read_ptr(window_head + 4 * unit);
        if (heaps) {
            const auto last = m.load(GuestAddress{window_head + 3 * unit}, 32);
            for (std::uint64_t i = 0; i <= last; ++i)
                (void)co_await api("kernel32.dll", "HeapDestroy", {read_ptr(heaps + i * unit)});
        }
        (void)co_await api("kernel32.dll", "HeapDestroy", {heap});
    }
}
co_return finish(0);
