const auto clsid=call(0), map=call(1);
const bool add=static_cast<std::uint32_t>(call(2))!=0;
const bool modern=name=="AtlRegisterClassCategoriesHelper";
if (!map) co_return finish(0);
if (!clsid) co_return finish(e_pointer);
WindowsGuid class_id{};
m.read(GuestAddress{clsid},class_id);
if (modern && class_id==WindowsGuid{}) co_return finish(0);
constexpr WindowsGuid manager_id{5,0xe0,2,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};
constexpr WindowsGuid register_id{0x12,0xe0,2,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};
const auto slot=scratch(unit), category=scratch(16);
const auto activated=co_await api("ole32.dll","CoCreateInstance",{bytes(manager_id),0,1,bytes(register_id),slot});
if (activated&0x80000000U) co_return finish(0); // ATL 允許未安裝類別管理員的環境。
const auto manager=m.load(GuestAddress{slot},bits);
std::uint32_t hr=0;
try {
    for (auto entry=map;;entry+=2*unit) {
        const auto kind=m.load(GuestAddress{entry},32);
        if (!kind) break;
        const auto id=m.load(GuestAddress{entry+unit},bits);
        if (!id) { hr=e_pointer;break; }
        m.move(GuestAddress{category},GuestAddress{id},16);
        const auto member_slot=(kind==1?5U:7U)+(add?0U:1U);
        const auto status=co_await com(manager,member_slot,{clsid,1,category});
        if (add && (status&0x80000000U)) { hr=static_cast<std::uint32_t>(status);break; }
    }
    if (!add && modern && !hr) {
        const auto base=u"CLSID\\"+windows_guid_text(class_id)+u"\\";
        for (const auto group:{u"Implemented Categories",u"Required Categories"}) {
            // RegDeleteKeyW 只移除沒有子機碼的容器，其他元件的成員仍在時會保留。
            (void)co_await api("advapi32.dll","RegDeleteKeyW",{0x80000000U,bytes(utf16_bytes(base+group))});
        }
    }
} catch (const MemoryFault&) { hr=e_pointer; }
catch (const std::bad_alloc&) { hr=e_outofmemory; }
(void)co_await com(manager,2,{});
co_return finish(hr);
