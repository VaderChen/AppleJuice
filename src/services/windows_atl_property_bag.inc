const auto bag=storage, error_log=load?call(1):0;
const auto read_bag=[&](std::uint64_t key)->service_callback::Task<std::uint64_t>{
    co_return co_await com(bag,3,{key,variant,error_log});
};
const auto write_bag=[&](std::uint64_t key)->service_callback::Task<std::uint64_t>{
    co_return co_await com(bag,4,{key,variant});
};
const auto raw_property=[&](std::uint64_t key,std::uint64_t data,unsigned type)->service_callback::Task<std::uint64_t>{
    std::uint8_t width=0;
    switch (type) {
    case 16: case 17: width=8; break;     // I1、UI1
    case 11: case 18: width=16; break;   // BOOL、UI2
    case 19: case 22: case 23: width=32; break; // UI4、INT、UINT
    case 2: case 3: if (load && !legacy) width=type==2?16:32; break;
    }
    const bool string=type==8 && !legacy;
    if (load) {
        set_type(type);
        if (failed(co_await read_bag(key))) {
            if (typed) set_type(0);
            co_return 0;
        }
        if (width) m.store(GuestAddress{data},width,m.load(GuestAddress{value},width));
        else if (string) {
            auto text=pointer(value);
            if (extended) set_type(0); // 客體物件接收這份 BSTR 的所有權。
            else if (text) {
                text=co_await api("oleaut32.dll","SysAllocString",{text});
                if (!text) { m.store(GuestAddress{data},bits,0); co_return e_outofmemory; }
            }
            m.store(GuestAddress{data},bits,text);
        }
        co_return 0;
    }
    if (!width && !string) co_return 0;
    if (string) {
        const auto text=pointer(data);
        const auto copy=co_await api("oleaut32.dll","SysAllocString",{text});
        if (!copy && text) co_return e_outofmemory;
        m.store(GuestAddress{value},bits,copy);
    } else m.store(GuestAddress{value},width,m.load(GuestAddress{data},width));
    set_type(type);
    co_return co_await write_bag(key);
};
const auto dispatch_property=[&](std::uint64_t key,std::uint64_t dispid,unsigned type)->service_callback::Task<std::uint64_t>{
    if (legacy && load) set_type(type);
    if (!load || !typed || !type) {
        if (failed(co_await invoke(dispid,2))) co_return 0x80004005U;
    }
    if (!load) {
        if (typed && type && type!=vt()) {
            const auto hr=co_await api("oleaut32.dll","VariantChangeType",{variant,variant,0,type});
            if (failed(hr)) co_return hr;
        }
        if ((vt()==9 || vt()==13) && !pointer(value)) co_return 0;
        co_return co_await write_bag(key);
    }
    if (!legacy) {
        const auto expected=(!typed || !type)?vt():type;
        co_await clear();
        set_type(expected);
    }
    if (failed(co_await read_bag(key))) {
        if (typed) set_type(0);
        co_return 0;
    }
    co_return co_await put_property(dispid);
};
std::uint64_t hr=0;
for (auto entry=map;pointer(entry+page_field);entry+=stride) {
    const auto key=pointer(entry);
    if (!key) continue;
    if (!bag) { hr=e_pointer; break; }
    const auto type=static_cast<unsigned>(m.load(GuestAddress{entry+offset_field+8},16));
    if (m.load(GuestAddress{entry+offset_field+4},32)) {
        if (!object) { hr=e_pointer; break; }
        hr=co_await raw_property(key,object+m.load(GuestAddress{entry+offset_field},32),type);
    } else {
        hr=co_await select_dispatch(pointer(entry+iid_field));
        if (failed(hr)) break;
        hr=co_await dispatch_property(key,m.load(GuestAddress{entry+dispid_field},32),type);
    }
    co_await clear();
    if (failed(hr)) break;
}
if (dispatch) (void)co_await com(dispatch,2,{});
co_return finish(failed(hr)?hr:0);
