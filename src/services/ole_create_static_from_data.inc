if(name=="OleCreateStaticFromData"){
    constexpr std::uint32_t content=1,draw=1,explicit_format=2;
    constexpr std::uint32_t wrong_format=0x80040064U,wrong_target=0x80040065U,
        wrong_index=0x80040068U,wrong_medium=0x80040069U,wrong_aspect=0x8004006bU,
        wrong_clipboard=0x8004006aU;
    constexpr auto iid_cache2=ole_guid(0x128);
    struct PictureFormat {std::uint16_t clipboard;std::uint32_t medium,class_id;};
    constexpr std::array formats{
        PictureFormat{14,64,X64ARM_OLE_STATIC_EMF_CLASS},
        PictureFormat{3,32,X64ARM_OLE_STATIC_WMF_CLASS},
        PictureFormat{8,1,X64ARM_OLE_STATIC_DIB_CLASS},
        PictureFormat{2,16,X64ARM_OLE_STATIC_DIB_CLASS}
    };
    const auto source=call(0),iid=call(1),site=call(4),storage=call(5),output=call(6);
    const auto render=static_cast<std::uint32_t>(call(2));
    if(!output)co_return finish(e_invalidarg);
    m.store(GuestAddress{output},bits,0);
    const auto specified=call(3);
    if(!source || !iid || !storage || (render!=draw && render!=explicit_format) ||
       (render==explicit_format && !specified))co_return finish(e_invalidarg);

    const auto format=scratch(format_size),medium=scratch(medium_size);
    const PictureFormat* selected=nullptr;
    const auto offer=[&](const PictureFormat& image){
        m.store(GuestAddress{format},16,image.clipboard);
        m.store(GuestAddress{format+2*unit},32,content);
        m.store(GuestAddress{format+2*unit+4},32,0xffffffffU);
        m.store(GuestAddress{format+2*unit+8},32,image.medium);
    };
    std::uint32_t status=wrong_format;
    if(render==explicit_format){
        m.move(GuestAddress{format},GuestAddress{specified},format_size);
        if(m.load(GuestAddress{format+unit},bits))co_return finish(wrong_target);
        if(m.load(GuestAddress{format+2*unit},32)!=content)co_return finish(wrong_aspect);
        if(m.load(GuestAddress{format+2*unit+4},32)!=0xffffffffU)co_return finish(wrong_index);
        for(const auto& image:formats)if(m.load(GuestAddress{format},16)==image.clipboard){selected=&image;break;}
        if(!selected)co_return finish(wrong_clipboard);
        if(!(m.load(GuestAddress{format+2*unit+8},32)&selected->medium))co_return finish(wrong_medium);
        status=static_cast<std::uint32_t>(co_await com(source,3,{format,medium}));
    }else{
        for(const auto& image:formats){
            offer(image);
            m.fill(GuestAddress{medium},0,medium_size);
            status=static_cast<std::uint32_t>(co_await com(source,3,{format,medium}));
            if(!failed(status)){selected=&image;break;}
            if(status!=wrong_format && status!=wrong_clipboard && status!=wrong_medium)break;
        }
    }
    if(failed(status))co_return finish(status);

    const auto object_cell=out_cell(),persist_cell=out_cell(),cache_cell=out_cell(),requested_cell=out_cell();
    const auto clsid=bytes(ole_standard_guid(selected->class_id));
    const auto create_status=co_await api("ole32.dll","CoCreateInstance",{clsid,0,1,bytes(iid_ole_object),object_cell});
    status=static_cast<std::uint32_t>(create_status);
    const auto object=m.load(GuestAddress{object_cell},bits);
    if(!failed(status))status=static_cast<std::uint32_t>(co_await com(object,0,{iid,requested_cell}));
    if(!failed(status))status=static_cast<std::uint32_t>(co_await com(object,0,{bytes(iid_persist_storage),persist_cell}));
    if(!failed(status))status=static_cast<std::uint32_t>(co_await com(object,0,{bytes(iid_cache2),cache_cell}));
    const auto requested=m.load(GuestAddress{requested_cell},bits),persist=m.load(GuestAddress{persist_cell},bits),
               cache=m.load(GuestAddress{cache_cell},bits);
    if(!failed(status))status=static_cast<std::uint32_t>(co_await com(persist,5,{storage}));
    if(!failed(status) && site)status=static_cast<std::uint32_t>(co_await com(object,3,{site}));
    if(!failed(status))status=static_cast<std::uint32_t>(co_await com(cache,7,{format,medium,0}));
    (void)co_await api("ole32.dll","ReleaseStgMedium",{medium});
    if(!failed(status))status=static_cast<std::uint32_t>(co_await com(persist,7,{storage,1}));
    if(!failed(status))status=static_cast<std::uint32_t>(co_await com(persist,8,{0}));
    if(failed(status))(void)co_await release(requested);
    else m.store(GuestAddress{output},bits,requested);
    (void)co_await release(cache);
    (void)co_await release(persist);
    (void)co_await release(object);
    co_return finish(status);
}
