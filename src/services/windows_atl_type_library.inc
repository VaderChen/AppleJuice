// 模組名稱與索引使用 Windows 客體路徑；PE 資源、外部 TLB、BSTR 及登錄共用 OleAut32。
const bool legacy = name.starts_with("AtlModule");
const bool load = name.ends_with("LoadTypeLib");
const bool scoped_remove = name=="AtlUnRegisterModuleTypeLib";
const bool remove = scoped_remove || name.ends_with("UnRegisterTypeLib");
const auto registration_cell = scoped_remove ? call(2) : 0;
const auto owner = call(0), index_address = call(1);
const auto path_out = load ? call(2) : 0;
if (load && (!path_out || !call(3))) co_return finish(e_pointer);
const auto lib_out = load ? call(3) : scratch(unit);
if (load) m.store(GuestAddress{path_out},bits,0);
m.store(GuestAddress{lib_out},bits,0);
if (legacy && !owner) co_return finish(e_invalidarg);
const auto instance = legacy ? m.load(GuestAddress{owner + 3 * unit},bits) : owner;
constexpr unsigned max_path = 260, buffer_chars = max_path + 10;
const auto buffer = scratch(buffer_chars * 2);
const auto length = co_await api("kernel32.dll","GetModuleFileNameW",{instance,buffer,max_path});
if (!length) {
    const auto error = static_cast<std::uint32_t>(co_await api("kernel32.dll","GetLastError",{}));
    co_return finish(error ? 0x80070000U | (error & 0xffffU) : 0x80004005U);
}
if (length >= max_path) co_return finish(0x8007007aU);
const auto module_path = read_utf16(m, GuestAddress{buffer});
std::u16string index;
if (index_address) {
    // 大小檢查在讀入附加文字時完成，避免無效超長路徑覆蓋緩衝區。
    for (unsigned i = 0; ; ++i) {
        const auto ch = static_cast<char16_t>(m.load(GuestAddress{index_address + 2U * i},16));
        if (!ch) break;
        if (length + i + 1 >= buffer_chars) co_return finish(0x80004005U);
        index.push_back(ch);
    }
}
auto path = module_path + index;
if (!index.empty()) m.write(GuestAddress{buffer + length * 2},utf16_bytes(index));
auto hr = static_cast<std::uint32_t>(co_await api("oleaut32.dll","LoadTypeLib",{buffer,lib_out}));
if (hr & 0x80000000U) {
    if (!legacy) path = module_path;
    const auto separator = path.find_last_of(u"\\/");
    const auto dot = path.rfind(u'.');
    if (dot != path.npos && (legacy || separator == path.npos || dot > separator)) path.resize(dot);
    path += u".tlb";
    if (path.size() >= (legacy ? buffer_chars : max_path)) co_return finish(0x80004005U);
    m.write(GuestAddress{buffer},utf16_bytes(path));
    hr = static_cast<std::uint32_t>(co_await api("oleaut32.dll","LoadTypeLib",{buffer,lib_out}));
}
if (hr & 0x80000000U) co_return finish(hr);
const auto lib = m.load(GuestAddress{lib_out},bits);
const auto bstr = co_await api("oleaut32.dll","SysAllocString",{buffer});
if (!bstr && !legacy) hr = e_outofmemory;
if (load) {
    m.store(GuestAddress{path_out},bits,bstr);
    co_return finish(hr);
}
if (!(hr & 0x80000000U)) {
    if (remove) {
        const auto slot = scratch(unit);
        auto status = static_cast<std::uint32_t>(co_await com(lib,7,{slot}));
        if (!(status & 0x80000000U)) {
            const auto attr = m.load(GuestAddress{slot},bits);
            const bool per_user=registration_cell && m.load(GuestAddress{registration_cell},8);
            status = static_cast<std::uint32_t>(co_await api("oleaut32.dll",per_user?"UnRegisterTypeLibForUser":"UnRegisterTypeLib",{
                attr,m.load(GuestAddress{attr+24},16),m.load(GuestAddress{attr+26},16),
                m.load(GuestAddress{attr+16},32),m.load(GuestAddress{attr+20},32)}));
            (void)co_await com(lib,12,{attr});
        }
        // ATL 3 的外層回傳載入結果；ATL 8 會回傳解除註冊的結果。
        if (!legacy) hr = status;
    } else {
        if (!legacy && !index.empty() && path.ends_with(index)) path.resize(path.size() - index.size());
        const auto separator = path.find_last_of(u"\\/:");
        path.resize(separator == path.npos ? 0 : separator + 1);
        m.write(GuestAddress{buffer},utf16_bytes(path));
        hr = static_cast<std::uint32_t>(co_await api("oleaut32.dll","RegisterTypeLib",{lib,bstr,buffer}));
    }
}
(void)co_await api("oleaut32.dll","SysFreeString",{bstr});
(void)co_await com(lib,2,{});
co_return finish(hr);
