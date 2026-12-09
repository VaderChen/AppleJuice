constexpr auto link_iid=ole_guid(0x11d),moniker_iid=ole_guid(0x0f);
constexpr std::uint32_t cant_get_moniker=0x80040009U;
const auto file_moniker=[&](std::uint64_t name,std::uint64_t output,std::uint64_t source_class)->Task<std::uint32_t>{
    const auto needed=co_await api("kernel32.dll","GetFullPathNameW",{name,0,0,0});
    if(!needed || needed>32768)co_return stg_file_not_found;
    const auto full=scratch(static_cast<std::size_t>(needed)*2);
    const auto copied=co_await api("kernel32.dll","GetFullPathNameW",{name,needed,full,0});
    if(!copied || copied>=needed)co_return stg_file_not_found;
    const auto attributes=static_cast<std::uint32_t>(co_await api("kernel32.dll","GetFileAttributesW",{full}));
    if(attributes==0xffffffffU || (attributes&0x10U))co_return stg_file_not_found;
    if(failed(co_await api("ole32.dll","GetClassFile",{full,source_class})))m.fill(GuestAddress{source_class},0,16);
    co_return static_cast<std::uint32_t>(co_await api("ole32.dll","CreateFileMoniker",{full,output}));
};
const auto clipboard_moniker=[&](std::uint64_t output,std::uint64_t source_class)->Task<std::uint32_t>{
    const auto format=co_await clipboard_id(u"Link Source");
    if(!format)co_return e_outofmemory;
    const auto request=scratch(format_size),medium=scratch(medium_size);
    write_data_format(request,format,4);
    auto hr=static_cast<std::uint32_t>(co_await com(source_arg,3,{request,medium}));
    if(!failed(hr)){
        const auto stream=m.load(GuestAddress{medium+unit},bits);
        hr=dv_medium;
        if(m.load(GuestAddress{medium},32)==4 && stream){
            hr=static_cast<std::uint32_t>(co_await com(stream,5,x86_?std::vector<std::uint64_t>{0,0,0,0}:
                                                                     std::vector<std::uint64_t>{0,0,0}));
            if(!failed(hr))hr=static_cast<std::uint32_t>(co_await api("ole32.dll","OleLoadFromStream",{stream,bytes(moniker_iid),output}));
            if(!failed(hr))hr=static_cast<std::uint32_t>(co_await api("ole32.dll","ReadClassStm",{stream,source_class}));
        }
        (void)co_await api("ole32.dll","ReleaseStgMedium",{medium});
        co_return hr;
    }
    if(!data_format_unavailable(hr))co_return hr;
    for(bool unicode:{true,false}){
        const auto [path_status,filename]=co_await clipboard_filename(unicode);
        if(!failed(path_status))co_return co_await file_moniker(filename,output,source_class);
        if(!data_format_unavailable(path_status))co_return path_status;
    }
    co_return cant_get_moniker;
};
const auto prepare_link=[&]()->Task<std::uint32_t>{
    const auto moniker_cell=out_cell(),source_class=scratch(16);
    auto hr=s_ok;
    if(link_clipboard)hr=co_await clipboard_moniker(moniker_cell,source_class);
    else if(link_file)hr=co_await file_moniker(source_arg,moniker_cell,source_class);
    else{
        (void)co_await addref(source_arg);
        m.store(GuestAddress{moniker_cell},bits,source_arg);
    }
    const auto moniker=m.load(GuestAddress{moniker_cell},bits);
    if(!failed(hr) && !moniker)hr=cant_get_moniker;
    if(!failed(hr)){
        const auto link_class=bytes(ole_standard_guid(X64ARM_OLE_LINK_CLASS));
        m.store(GuestAddress{cell},bits,0);
        hr=static_cast<std::uint32_t>(co_await api("ole32.dll","CoCreateInstance",{link_class,0,1,bytes(iid_unknown),cell}));
        if(!failed(hr)){
            embedded=m.load(GuestAddress{cell},bits);
            hr=co_await init_new(embedded,link_class);
        }
        if(!failed(hr)){
            const auto [queried,link]=co_await query_interface(embedded,link_iid);
            hr=queried;
            link_control=link;
            if(link)hr=static_cast<std::uint32_t>(co_await com(link,5,{moniker,source_class}));
        }
    }
    (void)co_await release(moniker);
    co_return hr;
};
const auto publish_created=[&]()->Task<std::uint32_t>{
    std::uint32_t hr=s_ok;
    if(link_control){
        const auto candidate=out_cell();
        hr=static_cast<std::uint32_t>(co_await com(embedded,0,{iid,candidate}));
        const auto result=m.load(GuestAddress{candidate},bits);
        if(!failed(hr)){
            const auto [queried,persist]=co_await query_interface(embedded,iid_persist_storage);
            hr=queried;
            if(persist){
                hr=static_cast<std::uint32_t>(co_await api("ole32.dll","OleSave",{persist,storage,1}));
                if(!failed(hr))hr=static_cast<std::uint32_t>(co_await com(persist,8,{0}));
                (void)co_await release(persist);
            }
        }
        if(!failed(hr) && !(flags&1U))hr=static_cast<std::uint32_t>(co_await com(link_control,12,{}));
        if(failed(hr))(void)co_await release(result);
        else m.store(GuestAddress{output},bits,result);
    }else{
        hr=static_cast<std::uint32_t>(co_await com(embedded,0,{iid,output}));
    }
    co_return hr;
};
