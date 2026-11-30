const auto stream=storage;
constexpr std::uint32_t fail=0x80004005U, denied=0x80070005U, unregistered=0x80040154U;
const auto field=scratch(4), count=scratch(4), saved_position=scratch(8), terminator=scratch(2);
const auto class_id=scratch(16), iface_out=scratch(unit), persist_out=scratch(unit);
constexpr WindowsGuid persist_id{9,1,0,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};
constexpr WindowsGuid persist_init_id{0x80,0x23,0xd5,0x7f,0x07,0x4e,0x1b,0x10,0xae,0x2d,8,0,0x2b,0x2e,0xc7,0x13};
constexpr WindowsGuid unknown_id{0,0,0,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};
constexpr WindowsGuid dispatch_id{0,4,2,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};
const auto persist_iid=bytes(persist_id), init_iid=bytes(persist_init_id);
const auto unknown_iid=bytes(unknown_id), dispatch_iid=bytes(dispatch_id);
const auto read=[&](std::uint64_t dest,std::uint64_t size,bool measured)->service_callback::Task<std::uint64_t>{
    m.store(GuestAddress{count},32,0);
    co_return co_await com(stream,3,{dest,size,measured?count:0});
};
const auto exact=[&](std::uint64_t dest,std::uint64_t size)->service_callback::Task<std::uint64_t>{
    const auto hr=co_await read(dest,size,true);
    co_return !failed(hr) && m.load(GuestAddress{count},32)!=size?fail:hr;
};
const auto write=[&](std::uint64_t src,std::uint64_t size,bool measured)->service_callback::Task<std::uint64_t>{
    co_return co_await com(stream,4,{src,size,measured?count:0});
};
const auto seek=[&](std::uint64_t offset,unsigned origin,std::uint64_t result){
    return com(stream,5,x86_?std::vector<std::uint64_t>{static_cast<std::uint32_t>(offset),offset>>32,origin,result}:
                             std::vector<std::uint64_t>{offset,origin,result});
};
// BSTR 長度使用位元組且包含終止字元。長度零代表空指標，長度二可表示已配置的空字串。
const auto save_string=[&](std::uint64_t string)->service_callback::Task<std::uint64_t>{
    const auto length=string?2+(co_await api("oleaut32.dll","SysStringByteLen",{string})):0;
    if (length>UINT32_MAX) co_return e_outofmemory;
    m.store(GuestAddress{field},32,length);
    const auto hr=co_await write(field,4,true);
    if (failed(hr) || !length) co_return failed(hr)?hr:0;
    co_return co_await write(string,length,true);
};
const auto load_string=[&](std::uint64_t slot)->service_callback::Task<std::uint64_t>{
    m.store(GuestAddress{slot},bits,0);
    const bool can_restore=extended && !failed(co_await seek(0,1,saved_position));
    m.store(GuestAddress{field},32,0);
    auto hr=extended?co_await exact(field,4):co_await read(field,4,false);
    const auto length=m.load(GuestAddress{field},32);
    if (!failed(hr) && length) {
        if (length<2) hr=typed?fail:e_outofmemory;
        else if (typed && length>0x100000U) hr=extended?denied:fail;
        else if (extended || hr==0) {
            const auto string=co_await api("oleaut32.dll","SysAllocStringByteLen",{0,length-2});
            if (!string) hr=e_outofmemory;
            else if (extended) {
                hr=co_await exact(string,length-2);
                if (!failed(hr)) hr=co_await exact(terminator,2);
                if (!failed(hr) && m.load(GuestAddress{terminator},16)!=0) hr=fail;
            } else hr=co_await read(string,length,false);
            if (!extended && !legacy && hr!=0) (void)co_await seek(UINT64_MAX-3,1,0);
            if (extended && failed(hr)) (void)co_await api("oleaut32.dll","SysFreeString",{string});
            else m.store(GuestAddress{slot},bits,string);
        }
    }
    if (failed(hr) && can_restore) (void)co_await seek(m.load(GuestAddress{saved_position},64),0,0);
    co_return !extended && hr==1?fail:hr;
};
const auto save_object=[&](std::uint64_t obj)->service_callback::Task<std::uint64_t>{
    if (!obj) co_return co_await api("ole32.dll","WriteClassStm",{stream,iid_null});
    m.store(GuestAddress{persist_out},bits,0);
    auto hr=co_await com(obj,0,{persist_iid,persist_out});
    if (failed(hr) && !legacy) hr=co_await com(obj,0,{init_iid,persist_out});
    if (failed(hr)) co_return hr;
    const auto persist=pointer(persist_out);
    if (!persist) co_return co_await api("ole32.dll","WriteClassStm",{stream,iid_null});
    hr=co_await api("ole32.dll","OleSaveToStream",{persist,stream});
    (void)co_await com(persist,2,{});
    co_return hr;
};
const auto load_object=[&](std::uint64_t entry,std::uint64_t iid)->service_callback::Task<std::uint64_t>{
    if (!extended) {
        const auto hr=static_cast<std::uint32_t>(co_await api("ole32.dll","OleLoadFromStream",{stream,iid,value}));
        co_return legacy || hr==unregistered?0:hr;
    }
    auto hr=co_await api("ole32.dll","ReadClassStm",{stream,class_id});
    if (failed(hr)) co_return hr;
    const auto allowed=pointer(entry+3*unit), total=m.load(GuestAddress{entry+4*unit},32);
    m.store(GuestAddress{iface_out},bits,0);
    if (total) {
        if (!allowed) co_return denied;
        WindowsGuid requested{},candidate{};
        m.read(GuestAddress{class_id},requested);
        std::uint64_t i=0;
        for (;i<total;++i) {
            m.read(GuestAddress{allowed+i*16},candidate);
            if (candidate==requested) break;
        }
        if (i==total) co_return denied;
    } else if (allowed) hr=co_await service_callback::call_value(allowed,{class_id,iid,iface_out});
    if (!failed(hr) && !pointer(iface_out))
        hr=co_await api("ole32.dll","CoCreateInstance",{class_id,0,0x415U,iid,iface_out});
    const auto obj=pointer(iface_out);
    if (!failed(hr) && obj) {
        m.store(GuestAddress{persist_out},bits,0);
        hr=co_await com(obj,0,{persist_iid,persist_out});
        if (!failed(hr)) {
            const auto persist=pointer(persist_out);
            if (!persist) hr=e_pointer;
            else {
                hr=co_await com(persist,5,{stream});
                (void)co_await com(persist,2,{});
            }
        }
    }
    if (failed(hr) && obj) (void)co_await com(obj,2,{});
    else if (!failed(hr)) m.store(GuestAddress{value},bits,obj);
    co_return static_cast<std::uint32_t>(hr)==unregistered?0:hr;
};
const auto scalar_bytes=[&](std::uint64_t type)->unsigned{
    switch (type) {
    case 16: case 17: return 1;
    case 2: case 18: case 11: return 2;
    case 3: case 19: case 4: case 22: case 23: case 10: return 4;
    case 20: case 21: return legacy?0:8;
    case 5: case 6: case 7: return 8;
    default: return 0;
    }
};
const auto save_variant=[&](std::uint64_t expected)->service_callback::Task<std::uint64_t>{
    if (typed && expected && vt()!=expected) {
        const auto status=co_await api("oleaut32.dll","VariantChangeType",{variant,variant,0,expected});
        if (failed(status)) co_return status;
    }
    auto hr=co_await write(variant,2,false);
    if (failed(hr)) co_return hr;
    const auto type=vt();
    if (type==9 || type==13) co_return co_await save_object(pointer(value));
    if (const auto n=scalar_bytes(type)) co_return co_await write(value,n,false);
    if (type!=8) {
        hr=co_await api("oleaut32.dll","VariantChangeType",{variant,variant,1,8});
        if (failed(hr)) co_return hr;
    }
    const auto text=pointer(value);
    if (!legacy) co_return co_await save_string(text);
    const auto copy=co_await api("oleaut32.dll","SysAllocString",{text});
    hr=co_await save_string(copy);
    (void)co_await api("oleaut32.dll","SysFreeString",{copy});
    co_return hr;
};
const auto load_variant=[&](std::uint64_t entry,std::uint64_t expected)->service_callback::Task<std::uint64_t>{
    auto hr=co_await read(field,2,!legacy);
    if (failed(hr)) co_return hr;
    if (hr==1 || (!legacy && !hr && m.load(GuestAddress{count},32)!=2)) co_return fail;
    const auto type=m.load(GuestAddress{field},16);
    if (typed && expected && type!=expected) co_return fail;
    if (type==9 || type==13) {
        set_type(type);
        co_return co_await load_object(entry,type==9?dispatch_iid:unknown_iid);
    }
    if (const auto n=scalar_bytes(type)) {
        set_type(type);
        hr=co_await read(value,n,false);
        co_return hr==1?fail:hr;
    }
    set_type(8);
    hr=co_await load_string(value);
    if (failed(hr)) {
        if (!legacy) (void)co_await seek(UINT64_MAX-1,1,0);
        co_return hr;
    }
    if (type!=8) co_return co_await api("oleaut32.dll","VariantChangeType",{variant,variant,0,type});
    co_return hr;
};
std::uint64_t version=0;
for (const auto& v:atl::versions) if (v.dll==dll) version=v.version;
m.store(GuestAddress{field},32,load?0:version);
std::uint64_t hr=load?(extended?co_await exact(field,4):co_await read(field,4,false)):co_await write(field,4,false);
if (failed(hr)) co_return finish(hr);
if (load && m.load(GuestAddress{field},32)>version) co_return finish(fail);
for (auto entry=map;pointer(entry+page_field);entry+=stride) {
    if (!pointer(entry)) continue;
    const auto type=m.load(GuestAddress{entry+offset_field+8},16);
    const auto size=m.load(GuestAddress{entry+offset_field+4},32);
    if (size) {
        if (!object) { hr=e_pointer;break; }
        const auto data=object+m.load(GuestAddress{entry+offset_field},32);
        if (!legacy && type==8) hr=load?co_await load_string(data):co_await save_string(pointer(data));
        else if (load) hr=extended?co_await exact(data,size):co_await read(data,size,false);
        else hr=co_await write(data,size,false);
    } else {
        const auto dispid=m.load(GuestAddress{entry+dispid_field},32);
        if (load) hr=co_await load_variant(entry,type);
        if (!failed(hr)) {
            const auto status=co_await select_dispatch(pointer(entry+iid_field));
            if (failed(status)) hr=status;
            else if (load) {
                if (failed(co_await put_property(dispid))) hr=fail;
            } else if (failed(co_await invoke(dispid,2))) hr=fail;
            else hr=co_await save_variant(type);
        }
        co_await clear();
    }
    if (failed(hr)) break;
}
if (dispatch) (void)co_await com(dispatch,2,{});
co_return finish(hr);
