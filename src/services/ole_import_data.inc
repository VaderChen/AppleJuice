// 剪貼簿的複合文件可以由來源寫入 IStorage，或由 STGMEDIUM 提供。
constexpr std::uint32_t dv_format=0x80040064U,dv_medium=0x80040069U,ole_static=0x8004000bU;
const auto data_format_unavailable=[](std::uint32_t status){
    return status==dv_format || status==dv_medium || status==0x8004006aU ||
        status==0x80040065U || status==0x80040068U || status==0x8004006bU ||
        status==0x80004001U || status==0x80040007U;
};
const auto write_data_format=[&](std::uint64_t at,std::uint16_t format,std::uint32_t medium){
    m.fill(GuestAddress{at},0,format_size);
    m.store(GuestAddress{at},16,format);
    m.store(GuestAddress{at+2*unit},32,1);
    m.store(GuestAddress{at+2*unit+4},32,0xffffffffU);
    m.store(GuestAddress{at+2*unit+8},32,medium);
};
const auto available_picture=[&](std::uint64_t object,std::uint64_t format)->Task<bool>{
    constexpr std::pair<std::uint16_t,std::uint32_t> pictures[]={{14,64},{3,32},{8,1},{2,16}};
    for(const auto& [clipboard,medium]:pictures){
        write_data_format(format,clipboard,medium);
        if(co_await com(object,5,{format})==s_ok)co_return true;
    }
    co_return false;
};
const auto clipboard_id=[&](std::u16string_view label)->Task<std::uint16_t>{
    co_return static_cast<std::uint16_t>(co_await api("user32.dll","RegisterClipboardFormatW",{text(label)}));
};
const auto clipboard_filename=[&](bool unicode)->Task<std::pair<std::uint32_t,std::uint64_t>>{
    const auto descriptor=scratch(format_size),medium=scratch(medium_size);
    const auto format=co_await clipboard_id(unicode?u"FileNameW":u"FileName");
    if(!format)co_return std::pair{e_outofmemory,std::uint64_t{0}};
    write_data_format(descriptor,format,1);
    auto hr=static_cast<std::uint32_t>(co_await com(source_arg,3,{descriptor,medium}));
    if(failed(hr))co_return std::pair{hr,std::uint64_t{0}};
    const auto global=m.load(GuestAddress{medium+unit},bits);
    std::uint64_t filename=0;
    if(m.load(GuestAddress{medium},32)==1 && global){
        const auto length=co_await api("kernel32.dll","GlobalSize",{global});
        const auto locked=length && length<=131072?co_await api("kernel32.dll","GlobalLock",{global}):0;
        if(locked){
            const unsigned character=unicode?2U:1U;
            unsigned end=0;
            while(end+character<=length && m.load(GuestAddress{locked+end},unicode?16:8))end+=character;
            if(end && end+character<=length){
                if(unicode && end/2<32768){
                    filename=scratch(end+2);
                    m.move(GuestAddress{filename},GuestAddress{locked},end+2);
                }else if(!unicode){
                    const auto needed=co_await api("kernel32.dll","MultiByteToWideChar",{0,0,locked,end+1,0,0});
                    if(needed && needed<=32768){
                        filename=scratch(static_cast<std::size_t>(needed)*2);
                        if(!co_await api("kernel32.dll","MultiByteToWideChar",{0,0,locked,end+1,filename,needed}))filename=0;
                    }
                }
            }
            (void)co_await api("kernel32.dll","GlobalUnlock",{global});
        }
    }
    (void)co_await api("ole32.dll","ReleaseStgMedium",{medium});
    co_return std::pair{filename?s_ok:dv_format,filename};
};
const auto temporary_storage=[&]()->Task<std::pair<std::uint32_t,std::uint64_t>>{
    const auto ptr=out_cell();
    auto hr=static_cast<std::uint32_t>(co_await api("ole32.dll","CreateILockBytesOnHGlobal",{0,1,ptr}));
    if(failed(hr))co_return std::pair{hr,std::uint64_t{0}};
    const auto lock_bytes=m.load(GuestAddress{ptr},bits);
    m.store(GuestAddress{ptr},bits,0);
    hr=static_cast<std::uint32_t>(co_await api("ole32.dll","StgCreateDocfileOnILockBytes",{lock_bytes,0x1012,0,ptr}));
    (void)co_await release(lock_bytes);
    co_return std::pair{hr,m.load(GuestAddress{ptr},bits)};
};

// 只解讀決定保留呈現項目所需的標頭。資料本體與不相關的 stream 由 IStorage::CopyTo 複製。
const auto matches_presentation=[&](std::uint64_t input)->Task<bool>{
    const auto prefix=scratch(256),received=scratch(4);
    const auto read=[&](std::uint64_t buffer,unsigned size)->Task<bool>{
        m.store(GuestAddress{received},32,0);
        const auto hr=static_cast<std::uint32_t>(co_await com(input,3,{buffer,size,received}));
        co_return !failed(hr) && m.load(GuestAddress{received},32)==size;
    };
    if(!co_await read(prefix,4))co_return false;
    const auto marker=m.load(GuestAddress{prefix},32);
    std::uint32_t format=0;
    if(marker==0xffffffffU || marker==0xfffffffeU){
        if(!co_await read(prefix,4))co_return false;
        format=static_cast<std::uint32_t>(m.load(GuestAddress{prefix},32));
        if(format==2)format=8; // CF_BITMAP 在複合文件中以 CF_DIB 保存。
    }else if(marker){
        if(marker>256 || !co_await read(prefix,static_cast<unsigned>(marker)) ||
           m.load(GuestAddress{prefix+marker-1},8))co_return false;
        format=static_cast<std::uint32_t>(co_await api("user32.dll","RegisterClipboardFormatA",{prefix}));
        if(!format)co_return false;
    }
    if(!co_await read(prefix,4))co_return false;
    const auto target_size=m.load(GuestAddress{prefix},32);
    if(target_size<4 || target_size>65536)co_return false;
    const auto target=target_size>4?scratch(static_cast<std::size_t>(target_size)):0;
    if(target){
        m.store(GuestAddress{target},32,target_size);
        if(!co_await read(target+4,static_cast<unsigned>(target_size-4)))co_return false;
    }
    if(!co_await read(prefix,8))co_return false;
    const auto aspect=m.load(GuestAddress{prefix},32),index=m.load(GuestAddress{prefix+4},32);
    if(render==render_draw)co_return !target && aspect==1 && index==0xffffffffU &&
        (format==0 || format==3 || format==8 || format==14);
    for(unsigned i=0;i<count;++i){
        const auto request=formats+std::uint64_t{i}*format_size;
        const auto requested=m.load(GuestAddress{request},16),device=m.load(GuestAddress{request+unit},bits);
        if((requested==2?8:requested)!=format || aspect!=m.load(GuestAddress{request+2*unit},32) ||
           index!=m.load(GuestAddress{request+2*unit+4},32) || bool(device)!=bool(target))continue;
        if(!target)co_return true;
        if(m.load(GuestAddress{device},32)!=target_size)continue;
        std::vector<std::uint8_t> saved(target_size),wanted(target_size);
        m.read(GuestAddress{target},std::span(saved));
        m.read(GuestAddress{device},std::span(wanted));
        if(saved==wanted)co_return true;
    }
    co_return false;
};
const auto storage_exclusions=[&](std::uint64_t input)->Task<std::pair<std::uint32_t,std::uint64_t>>{
    const bool copied_embedded=data_source==DataSource::EmbeddedObject || data_source==DataSource::PersistStorage;
    if(copied_embedded && render==render_as_is)co_return std::pair{s_ok,std::uint64_t{0}};
    const auto enum_cell=out_cell(),stat=scratch(96),stream_cell=out_cell();
    auto hr=static_cast<std::uint32_t>(co_await com(input,11,{0,0,0,enum_cell}));
    if(failed(hr))co_return std::pair{hr,std::uint64_t{0}};
    const auto enumerator=m.load(GuestAddress{enum_cell},bits);
    std::vector<std::uint64_t> excluded;
    while((hr=static_cast<std::uint32_t>(co_await com(enumerator,3,{1,stat,0})))==s_ok){
        const auto stream_name=m.load(GuestAddress{stat},bits);
        const auto kind=m.load(GuestAddress{stat+unit},32);
        if(stream_name && kind==2){
            auto name=read_utf16(m,GuestAddress{stream_name},32);
            for(auto& c:name)if(c>=u'A' && c<=u'Z')c+=u'a'-u'A';
            if(name.size()==11 && name.starts_with(u"\2olepres") &&
               std::all_of(name.begin()+8,name.end(),[](char16_t c){return c>=u'0' && c<=u'9';})){
                bool keep=false;
                if(copied_embedded && (render==render_format || render==render_draw) &&
                   !failed(co_await com(input,4,{stream_name,0,0x10,0,stream_cell}))){
                    const auto stream=m.load(GuestAddress{stream_cell},bits);
                    keep=co_await matches_presentation(stream);
                    (void)co_await release(stream);
                }
                if(!keep)excluded.push_back(text(name));
            }
        }
        if(stream_name)(void)co_await api("ole32.dll","CoTaskMemFree",{stream_name});
    }
    (void)co_await release(enumerator);
    if(failed(hr) || excluded.empty())co_return std::pair{failed(hr)?hr:s_ok,std::uint64_t{0}};
    const auto list=scratch((excluded.size()+1)*unit);
    for(std::size_t i=0;i<excluded.size();++i)m.store(GuestAddress{list+i*unit},bits,excluded[i]);
    co_return std::pair{s_ok,list};
};

const auto import_data=[&]()->Task<std::uint32_t>{
    const auto descriptor=scratch(format_size),medium=scratch(medium_size);
    const auto duplicate=[&](std::uint64_t input)->Task<std::uint32_t>{
        const auto [hr,exclusions]=co_await storage_exclusions(input);
        if(failed(hr))co_return hr;
        co_return co_await copy_storage(input,exclusions);
    };
    for(auto kind:{DataSource::EmbeddedObject,DataSource::EmbedSource}){
        const auto format=co_await clipboard_id(kind==DataSource::EmbeddedObject?u"Embedded Object":u"Embed Source");
        if(!format)co_return e_outofmemory;
        write_data_format(descriptor,format,8);
        const auto [created,stage]=co_await temporary_storage();
        if(failed(created))co_return created;
        m.fill(GuestAddress{medium},0,medium_size);
        m.store(GuestAddress{medium},32,8);
        m.store(GuestAddress{medium+unit},bits,stage);
        auto hr=static_cast<std::uint32_t>(co_await com(source_arg,4,{descriptor,medium}));
        const bool delivered=!failed(hr);
        if(delivered){
            data_source=kind;
            hr=co_await duplicate(stage);
        }
        (void)co_await release(stage);
        if(delivered || !data_format_unavailable(hr))co_return hr;
        m.fill(GuestAddress{medium},0,medium_size);
        hr=static_cast<std::uint32_t>(co_await com(source_arg,3,{descriptor,medium}));
        if(failed(hr)){
            if(data_format_unavailable(hr))continue;
            co_return hr;
        }
        data_source=kind;
        const auto input=m.load(GuestAddress{medium+unit},bits);
        hr=dv_medium;
        if(m.load(GuestAddress{medium},32)==8 && input)hr=co_await duplicate(input);
        (void)co_await api("ole32.dll","ReleaseStgMedium",{medium});
        co_return hr;
    }

    // 檔案資料仍透過隔離磁碟及既有 Packager 讀取。
    std::uint32_t file_error=dv_format;
    for(bool unicode:{true,false}){
        const auto [hr,filename]=co_await clipboard_filename(unicode);
        if(failed(hr)){
            if(data_format_unavailable(hr))continue;
            co_return hr;
        }
        data_source=DataSource::FileName;
        const auto current_error=co_await import_file(filename,true);
        if(!failed(current_error))co_return current_error;
        if(file_error==dv_format)file_error=current_error;
    }
    const auto [queried,persist]=co_await query_interface(source_arg,iid_persist_storage);
    if(persist){
        const auto [created,stage]=co_await temporary_storage();
        auto hr=created;
        if(!failed(hr)){
            data_source=DataSource::PersistStorage;
            hr=static_cast<std::uint32_t>(co_await api("ole32.dll","OleSave",{persist,stage,0}));
            if(!failed(hr))hr=static_cast<std::uint32_t>(co_await com(persist,8,{0}));
            if(!failed(hr))hr=co_await duplicate(stage);
        }
        (void)co_await release(stage);
        (void)co_await release(persist);
        co_return hr;
    }
    if(queried!=e_nointerface)co_return queried;
    if(co_await available_picture(source_arg,descriptor))co_return ole_static;
    co_return file_error;
};
