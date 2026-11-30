// 提供者命名空間依沙箱登錄及目前客體的登錄檢視解析；帳密只交給選定的 COM 物件。
const bool implicit=name=="ADsGetObject";
const auto path=call(0), iid=call(implicit?1:4), output=call(implicit?2:5);
if (!output) co_return finish(e_invalidarg);
m.store(GuestAddress{output},bits,0);
if (!path || !iid) co_return finish(e_invalidarg);
constexpr std::uint32_t bad_path=0x80005000U;
const auto full_path=read_utf16(m,GuestAddress{path});
const auto colon=full_path.find(u':');
if (!colon || colon==full_path.npos || colon>255) co_return finish(bad_path);
const auto scheme=full_path.substr(0,colon);
if (scheme.find_first_of(u"/\\")!=scheme.npos) co_return finish(bad_path);
const auto text=[&](const std::u16string& s){
    const auto buffer=utf16_bytes(s);
    return bytes(buffer);
};
const auto root=std::u16string(u"Software\\Microsoft\\ADs\\Providers");
const auto size=scratch(4);
std::uint64_t progid=0;
const auto read_progid=[&](std::uint64_t key,std::uint64_t value_name)->service_callback::Task<std::uint32_t>{
    constexpr std::uint64_t machine=0x80000002U, reg_sz=2;
    m.store(GuestAddress{size},32,0);
    auto status=co_await api("advapi32.dll","RegGetValueW",{machine,key,value_name,reg_sz,0,0,size});
    while (!status || status==234) {
        const auto length=m.load(GuestAddress{size},32);
        if (length<2 || length%2) co_return 13; // ERROR_INVALID_DATA
        const auto buffer=scratch(length+2);
        status=co_await api("advapi32.dll","RegGetValueW",{machine,key,value_name,reg_sz,0,buffer,size});
        if (!status) {
            if (!m.load(GuestAddress{buffer},16)) co_return 13;
            progid=buffer;
            break;
        }
    }
    co_return static_cast<std::uint32_t>(status);
};
auto status=co_await read_progid(text(root+u"\\"+scheme),0);
if (status==2 || status==3) status=co_await read_progid(text(root),text(scheme));
if (status==2 || status==3) co_return finish(bad_path);
if (status) co_return finish(0x80070000U|(status&0xffffU));

constexpr WindowsGuid open_ds{0x1e,0x89,0xf2,0xdd,0x9c,0x0f,0xd0,0x11,0x8a,0xd4,0,0xc0,0x4f,0xd8,0xd5,3};
const auto clsid=scratch(16), provider_out=scratch(unit), bound_out=scratch(unit);
const auto provider_iid=bytes(open_ds);
auto hr=static_cast<std::uint32_t>(co_await api("ole32.dll","CLSIDFromProgID",{progid,clsid}));
if (hr&0x80000000U) co_return finish(hr);
hr=static_cast<std::uint32_t>(co_await api("ole32.dll","CoCreateInstance",{clsid,0,1,provider_iid,provider_out}));
if (hr&0x80000000U) co_return finish(hr);
const auto provider=m.load(GuestAddress{provider_out},bits);
if (!provider) co_return finish(e_nointerface);

const std::array<std::uint64_t,3> inputs{path,implicit?0:call(1),implicit?0:call(2)};
std::array<std::uint64_t,3> args{};
for (unsigned i=0;i<args.size();++i) {
    if (!inputs[i]) continue;
    args[i]=co_await api("oleaut32.dll","SysAllocString",{inputs[i]});
    if (!args[i]) { hr=e_outofmemory;break; }
}
const auto open=[&](std::uint32_t flags)->service_callback::Task<std::uint32_t>{
    co_return static_cast<std::uint32_t>(co_await com(provider,7,{args[0],args[1],args[2],flags,bound_out}));
};
if (!(hr&0x80000000U)) {
    hr=co_await open(implicit?1U:static_cast<std::uint32_t>(call(3)));
    // 使用呼叫執行緒身分的便捷入口允許在認證遭拒時以匿名重試。
    // 指定帳密與旗標的入口必須將第一次繫結結果交還呼叫者。
    if (implicit) {
        switch (hr) {
        case 0x80070005U: case 0x8007051fU: case 0x8007052eU:
        case 0x80072027U: case 0x80072029U:
        case 0x80090302U: case 0x80090305U: case 0x8009030cU:
        case 0x8009030eU: case 0x80090311U:
            hr=co_await open(0);
            break;
        }
    }
    if (!(hr&0x80000000U)) {
        const auto object=m.load(GuestAddress{bound_out},bits);
        if (!object) hr=e_nointerface;
        else {
            hr=static_cast<std::uint32_t>(co_await com(object,0,{iid,output}));
            (void)co_await com(object,2,{});
        }
    }
}
for (const auto bstr:args) if (bstr) (void)co_await api("oleaut32.dll","SysFreeString",{bstr});
(void)co_await com(provider,2,{});
co_return finish(hr);
