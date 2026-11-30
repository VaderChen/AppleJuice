// A／W 共用類別註冊及繼承流程，實際類別與視窗程序交由 User32 持有。
const bool direct = name.find("RegisterClassEx") != std::string_view::npos;
const bool wide = name.ends_with("W");
const auto base = (legacy || direct) ? module : call(1);
const auto info = call(legacy || direct ? 1 : 2);
const auto previous = direct ? 0 : call(legacy ? 2 : 3);
if (!module || !base || !info || (!legacy && !direct && !previous)) co_return finish(0);
const GuiClassAbi wc{x86_, true};
const auto original = info + wc.size;
const auto atom_slot = info + atl_window_atom_offset(unit);
const auto ptr = [&](std::uint64_t address) { return m.load(GuestAddress{address}, bits); };
const auto set_ptr = [&](std::uint64_t address, std::uint64_t value) { m.store(GuestAddress{address}, bits, value); };
const auto query = wide ? "GetClassInfoExW" : "GetClassInfoExA";
const auto register_class = wide ? "RegisterClassExW" : "RegisterClassExA";

const auto register_locked = [&]() -> service_callback::Task<std::uint64_t> {
    if (!direct) {
        if (const auto cached = m.load(GuestAddress{atom_slot}, 16)) co_return cached;
        const auto instance = ptr(base + unit);
        const auto copy = scratch(wc.size);
        m.store(GuestAddress{copy}, 32, wc.size);
        if (const auto parent = ptr(original)) {
            if (!(co_await api("user32.dll", query, {0, parent, copy})) &&
                !(co_await api("user32.dll", query, {instance, parent, copy}))) co_return 0;
            const auto replacement = ptr(info + wc.procedure), label = ptr(info + wc.name);
            std::vector<std::uint8_t> fields(wc.size);
            m.read(GuestAddress{copy}, fields);
            m.write(GuestAddress{info}, fields);
            set_ptr(original + unit, ptr(info + wc.procedure));
            set_ptr(info + wc.procedure, replacement);
            set_ptr(info + wc.name, label);
        } else {
            const bool system = m.load(GuestAddress{original + 3 * unit}, 32) != 0;
            const auto resource = system ? 0 : (legacy ? instance : ptr(base + 2 * unit));
            const auto cursor = co_await api("user32.dll", wide ? "LoadCursorW" : "LoadCursorA",
                                             {resource, ptr(original + 2 * unit)});
            set_ptr(info + wc.cursor, cursor);
        }
        set_ptr(info + wc.instance, instance);
        m.store(GuestAddress{info + wc.style}, 32, m.load(GuestAddress{info + wc.style},32) & ~0x4000U);
        if (!ptr(info + wc.name)) {
            constexpr char hex[] = "0123456789ABCDEF";
            std::string generated = "ATL:";
            for (unsigned digit = 2 * unit; digit; --digit)
                generated.push_back(hex[(info >> (4 * (digit - 1))) & 15U]);
            const auto buffer = atom_slot + 2;
            const unsigned width = wide ? 16U : 8U;
            generated.push_back(0);
            for (std::size_t i = 0; i < generated.size(); ++i)
                m.store(GuestAddress{buffer + i * (width / 8)}, static_cast<std::uint8_t>(width),
                        static_cast<unsigned char>(generated[i]));
            set_ptr(info + wc.name, buffer);
        }
        const auto existing = co_await api("user32.dll", query, {instance, ptr(info + wc.name), copy});
        if (existing) co_return existing;
    }
    const auto atom = co_await api("user32.dll", register_class, {info});
    if (!atom || legacy) co_return atom;
    // 新註冊的類別才加入本模組的 CSimpleArray<ATOM>，AtlWinModuleTerm 以同一陣列解除註冊。
    const auto array = module + atl_window_head_offset(unit, false) + unit;
    auto storage = ptr(array);
    const auto used = m.load(GuestAddress{array + unit}, 32);
    const auto capacity = m.load(GuestAddress{array + unit + 4}, 32);
    if (used == capacity) {
        const auto next = used ? 2 * used : 1;
        if (next > INT32_MAX / 2) co_return atom;
        const auto resized = co_await api("msvcrt.dll", "_recalloc", {storage, next, 2});
        if (!resized) co_return atom;
        storage = resized;
        set_ptr(array, storage);
        m.store(GuestAddress{array + unit + 4}, 32, next);
    } else if (used > capacity) co_return atom;
    m.store(GuestAddress{storage + 2 * used}, 16, atom);
    m.store(GuestAddress{array + unit}, 32, used + 1);
    co_return atom;
};

auto atom = direct ? 0 : m.load(GuestAddress{atom_slot}, 16);
if (!atom) {
    (void)co_await api("kernel32.dll", "EnterCriticalSection", {lock});
    atom = co_await register_locked();
    if (!direct && atom) m.store(GuestAddress{atom_slot}, 16, atom);
    (void)co_await api("kernel32.dll", "LeaveCriticalSection", {lock});
}
if (!direct && atom && previous && ptr(original)) set_ptr(previous, ptr(original + unit));
co_return finish(atom);
