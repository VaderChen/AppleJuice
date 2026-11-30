// GUID 和版本先由物件的 IDispatch 所屬型別庫提供。事件 IID 優先取自 IProvideClassInfo2。
const auto object=call(0), library_id=call(1), event_id=call(2), major=call(3), minor=call(4);
const bool legacy=name=="AtlLegacyGetObjectSourceInterface";
constexpr std::uint32_t failure=0x80004005U, unexpected=0x8000ffffU;
if (!legacy) {
    if (!library_id || !event_id || !major || !minor) co_return finish(e_pointer);
    m.write(GuestAddress{library_id},WindowsGuid{});
    m.write(GuestAddress{event_id},WindowsGuid{});
    m.store(GuestAddress{major},16,0);
    m.store(GuestAddress{minor},16,0);
}
if (!object) co_return finish(failure);

struct Owned { std::uint64_t owner; unsigned method; std::uint64_t attribute; };
std::vector<Owned> owned;
const auto release_last=[&]()->service_callback::Task<std::uint64_t> {
    const auto item=owned.back();
    owned.pop_back();
    if (item.attribute) co_return co_await com(item.owner,item.method,{item.attribute});
    co_return co_await com(item.owner,2,{});
};
const auto inspect=[&]()->service_callback::Task<std::uint32_t> {
    // 容量覆蓋所有同時持有的介面及描述，取得引用之後不再配置清理紀錄。
    owned.reserve(9);
    const auto slot=scratch(unit), scalar=scratch(4), clsid=scratch(16);
    constexpr WindowsGuid dispatch_id{0,4,2,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};
    constexpr WindowsGuid provider_id{0xc0,0x3a,0xbc,0xa6,0xaa,0xdb,0xce,0x11,0x9d,0xe3,0,0xaa,0,0x4b,0xb8,0x51};
    constexpr WindowsGuid persist_id{0x0c,1,0,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};
    const auto failed=[](std::uint32_t hr){return (hr&0x80000000U)!=0;};
    const auto copy_guid=[&](std::uint64_t dest,std::uint64_t src){
        WindowsGuid value{};
        m.read(GuestAddress{src},value);
        m.write(GuestAddress{dest},value);
    };
    std::uint32_t hr=0;
    const auto acquire=[&](std::uint64_t from,unsigned method,std::vector<std::uint64_t> args,
                           unsigned release_method=2)->service_callback::Task<std::uint64_t> {
        m.store(GuestAddress{slot},bits,0);
        hr=static_cast<std::uint32_t>(co_await com(from,method,std::move(args)));
        if (failed(hr)) co_return 0;
        const auto value=m.load(GuestAddress{slot},bits);
        if (value) {
            if (release_method==2) owned.push_back({value,2,0});
            else owned.push_back({from,release_method,value});
        } else hr=unexpected;
        co_return value;
    };
    const auto dispatch=co_await acquire(object,0,{bytes(dispatch_id),slot});
    if (!dispatch) co_return hr;
    const auto type=co_await acquire(dispatch,4,{0,0,slot});
    if (!type) co_return hr;
    const auto library=co_await acquire(type,18,{slot,0});
    if (!library) co_return hr;
    const auto attributes=co_await acquire(library,7,{slot},12);
    if (!attributes) co_return hr;
    copy_guid(library_id,attributes);
    m.store(GuestAddress{major},16,m.load(GuestAddress{attributes+24},16));
    m.store(GuestAddress{minor},16,m.load(GuestAddress{attributes+26},16));
    (void)co_await release_last();

    const auto provider=co_await acquire(object,0,{bytes(provider_id),slot});
    if (provider) co_return static_cast<std::uint32_t>(co_await com(provider,4,{1,event_id}));
    const auto persist=co_await acquire(object,0,{bytes(persist_id),slot});
    if (!persist) co_return hr;
    hr=static_cast<std::uint32_t>(co_await com(persist,3,{clsid}));
    if (failed(hr)) co_return hr;
    const auto coclass=co_await acquire(library,6,{clsid,slot});
    if (!coclass) co_return hr;
    const auto class_status=hr;
    const auto layout=co_await acquire(coclass,3,{slot},19);
    if (!layout) co_return class_status; // ATL 保留取得型別介面的 HRESULT。
    const auto count=m.load(GuestAddress{layout+(x86_?48U:52U)},16);
    hr=class_status;
    for (unsigned index=0;index<count;++index) {
        hr=static_cast<std::uint32_t>(co_await com(coclass,9,{index,scalar}));
        if (failed(hr) || m.load(GuestAddress{scalar},32)!=3) continue;
        hr=static_cast<std::uint32_t>(co_await com(coclass,8,{index,scalar}));
        if (failed(hr)) break;
        const auto event=co_await acquire(coclass,14,{m.load(GuestAddress{scalar},32),slot});
        if (!event) break;
        const auto event_status=hr;
        const auto event_layout=co_await acquire(event,3,{slot},19);
        if (event_layout) copy_guid(event_id,event_layout);
        hr=event_status;
        break;
    }
    co_return hr;
};
std::uint32_t result;
try { result=co_await inspect(); }
catch (const MemoryFault&) { result=e_pointer; }
catch (const std::bad_alloc&) { result=e_outofmemory; }
while (!owned.empty()) (void)co_await release_last();
co_return finish(result);
