const auto module=call(0);
if (!module) co_return finish(e_invalidarg);
const auto dll=service.family.substr(atl_server_prefix.size());
const bool legacy=dll=="atl.dll";
const bool add=name=="AtlModuleRegisterServer" || name=="AtlComModuleRegisterServer";
const bool short_remove=name=="AtlModuleUnregisterServer";
const bool update_library=!short_remove && static_cast<std::uint32_t>(call(1))!=0;
const auto filter=call(short_remove?1:2);
const auto pointer=[&](std::uint64_t at){return m.load(GuestAddress{at},bits);};
const auto failed=[](std::uint32_t status){return (status&0x80000000U)!=0;};
const auto size=m.load(GuestAddress{module},32);
const bool compact=legacy && size==atl_module_v1_size(unit);
const bool has_categories=!legacy || size==atl_module_term_head(unit,1)+unit;
const auto stride=(legacy?(compact?7U:9U):1U)*unit;
const auto category_slot=(dll=="atl110.dll"?6U:7U)*unit;
const auto update_categories=[&](std::uint64_t entry,std::uint64_t clsid)->service_callback::Task<std::uint32_t> {
    if (!has_categories) co_return 0;
    const auto get_map=pointer(entry+category_slot);
    if (!get_map) co_return 0;
    const auto map=co_await service_callback::call_value(get_map,{});
    co_return static_cast<std::uint32_t>(co_await api(dll,"AtlRegisterClassCategoriesHelper",{clsid,map,add}));
};
std::uint32_t hr=0;
auto cursor=pointer(module+(legacy?4U:2U)*unit);
if (legacy && !cursor) co_return finish(e_pointer);
for (;legacy || cursor<pointer(module+3*unit);cursor+=stride) {
    const auto entry=legacy?cursor:pointer(cursor);
    if (!entry) continue;
    const auto clsid=pointer(entry);
    if (!clsid && legacy) break;
    if (filter) {
        if (!clsid) co_return finish(e_pointer);
        WindowsGuid selected{},candidate{};
        m.read(GuestAddress{filter},selected);
        m.read(GuestAddress{clsid},candidate);
        if (selected!=candidate) continue;
    } else if (legacy) {
        const auto describe=pointer(entry+6*unit);
        if (describe && (co_await service_callback::call_value(describe,{}))) continue;
    }
    if (!add && !legacy) {
        hr=co_await update_categories(entry,clsid);
        if (failed(hr)) break;
    }
    const auto update=pointer(entry+unit);
    if (!update) co_return finish(e_pointer);
    hr=static_cast<std::uint32_t>(co_await service_callback::call_value(update,{add}));
    if (legacy && !add) {
        (void)co_await update_categories(entry,clsid);
        hr=0; // ATL 3 解除註冊會嘗試處理其餘項目。
    } else if (!failed(hr) && add && has_categories) {
        hr=co_await update_categories(entry,clsid);
    }
    if (failed(hr)) break;
}
if (update_library && !failed(hr)) {
    if (legacy) {
        hr=static_cast<std::uint32_t>(co_await api(dll,add?"AtlModuleRegisterTypeLib":"AtlModuleUnRegisterTypeLib",{module,0}));
        if (!add) hr=0;
    } else {
        const auto instance=pointer(module+unit);
        if (add) hr=static_cast<std::uint32_t>(co_await api(dll,"AtlRegisterTypeLib",{instance,0}));
        else {
            const auto cell=atl::has_registration_state(dll)?atl_registration_address(dll).value:0;
            hr=static_cast<std::uint32_t>(co_await api("internal-atl-typelib","AtlUnRegisterModuleTypeLib",{instance,0,cell}));
        }
    }
}
co_return finish(hr);
