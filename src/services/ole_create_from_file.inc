// 類別建立和文件匯入共用呈現快取與通知；客體 COM 方法沿用既有續行呼叫。
if(name=="OleCreate" || name=="OleCreateEx" || name.starts_with("OleCreateFromFile") ||
   name.starts_with("OleCreateFromData") || name.starts_with("OleCreateLink")){
    constexpr unsigned render_draw=1,render_format=2,render_as_is=3;
    constexpr std::uint32_t stg_invalid_header=0x800300fbU,stg_file_exists=0x80030050U,stg_file_not_found=0x80030002U;
    constexpr std::uint32_t mk_cant_open_file=0x800401eaU;
    const bool from_file=name.starts_with("OleCreateFromFile"),from_data=name.starts_with("OleCreateFromData");
    const bool linking=name.starts_with("OleCreateLink"),link_file=name.starts_with("OleCreateLinkToFile"),
               link_clipboard=name.starts_with("OleCreateLinkFromData");
    const bool loading=from_file || from_data,extended=name.ends_with("Ex");
    // FromFile 在類別後多一個檔名，後續參數與相同版本的 OleCreate 一致。
    const unsigned offset=from_file?1U:0U;
    const auto output=call(offset+(extended?11:6));
    if(!output)co_return finish(e_pointer);
    m.store(GuestAddress{output},bits,0);
    const auto source_arg=call(from_file?1:0),iid=call(offset+1),
               site=call(offset+(extended?9:4)),storage=call(offset+(extended?10:5));
    if(!source_arg || !iid || !storage)co_return finish(e_invalidarg);
    const auto flags=extended?static_cast<std::uint32_t>(call(offset+2)):0U;
    const auto render=static_cast<std::uint32_t>(call(offset+(extended?3:2)));
    const auto count=extended?static_cast<std::uint32_t>(call(offset+4)):(render==render_format?1U:0U);
    const auto formats=call(offset+(extended?6:3)),advise_flags=extended?call(offset+5):0,
               sink=extended?call(offset+7):0,connections=extended?call(offset+8):0;
    if((flags&~1U) || render>render_as_is || count>4096 ||
       (render==render_format?!count || !formats || (extended && !advise_flags):count!=0 || advise_flags || sink || connections) ||
       (connections && !sink))co_return finish(e_invalidarg);
    if(count)m.check(GuestAddress{formats},std::size_t{count}*format_size,Access::Read);
    if(advise_flags)m.check(GuestAddress{advise_flags},std::size_t{count}*4,Access::Read);
    if(connections)m.fill(GuestAddress{connections},0,std::size_t{count}*4);
    const auto cell=out_cell(),clsid=scratch(16);
    const auto query_interface=[&](std::uint64_t object,const Guid& interface_id)->Task<std::pair<std::uint32_t,std::uint64_t>>{
        m.store(GuestAddress{cell},bits,0);
        const auto hr=static_cast<std::uint32_t>(co_await com(object,0,{bytes(interface_id),cell}));
        const auto pointer=failed(hr)?0:m.load(GuestAddress{cell},bits);
        co_return std::pair{!failed(hr) && !pointer?e_nointerface:hr,pointer};
    };
    const auto copy_storage=[&](std::uint64_t source,std::uint64_t exclusions)->Task<std::uint32_t>{
        auto status=static_cast<std::uint32_t>(co_await api("ole32.dll","ReadClassStg",{source,clsid}));
        if(!failed(status))status=static_cast<std::uint32_t>(co_await com(source,7,{0,0,exclusions,storage}));
        if(!failed(status))status=static_cast<std::uint32_t>(co_await api("ole32.dll","WriteClassStg",{storage,clsid}));
        co_return status;
    };
    const auto import_file=[&](std::uint64_t filename,bool force_package)->Task<std::uint32_t>{
        const auto path=read_utf16(m,GuestAddress{filename},32767);
        const auto slash=path.find_last_of(u"\\/"),dot=path.find_last_of(u'.');
        bool package=force_package;
        if(!package && dot!=path.npos && (slash==path.npos || dot>slash)){
            const auto progid=class_registry_value(path.substr(dot),u"");
            if(progid && !progid->empty()){
                package=class_registry_root(*progid+u"\\PackageOnFileDrop")>=0;
                if(!package){
                    const auto version=class_registry_value(*progid+u"\\CurVer",u"");
                    package=version && !version->empty() && class_registry_root(*version+u"\\PackageOnFileDrop")>=0;
                }
            }
        }
        auto status=stg_invalid_header;
        if(!package)status=static_cast<std::uint32_t>(co_await api("ole32.dll","StgOpenStorage",{filename,0,0x20,0,0,cell}));
        if(!failed(status)){
            const auto source=m.load(GuestAddress{cell},bits);
            // 複合文件的資料與類別分開複製，目的儲存空間之後由 OleLoad 接管。
            status=co_await copy_storage(source,0);
            (void)co_await release(source);
        }else if(status==stg_invalid_header || status==stg_file_exists){
            // 已登錄的普通文件依其類別載入，轉存成獨立的 IStorage 內容。
            if(package){
                m.write(GuestAddress{clsid},ole_standard_guid(X64ARM_OLE_PACKAGE_CLASS));
                status=s_ok;
            }else status=static_cast<std::uint32_t>(co_await api("ole32.dll","GetClassFile",{filename,clsid}));
            if(!failed(status)){
                m.store(GuestAddress{cell},bits,0);
                status=static_cast<std::uint32_t>(co_await api("ole32.dll","CoCreateInstance",{clsid,0,3,bytes(iid_unknown),cell}));
                if(!failed(status)){
                    const auto source=m.load(GuestAddress{cell},bits);
                    const auto [file_status,file]=co_await query_interface(source,iid_persist_file);
                    status=file_status;
                    if(file){
                        status=static_cast<std::uint32_t>(co_await com(file,5,{filename,0}));
                        (void)co_await release(file);
                    }
                    if(!failed(status)){
                        const auto [persist_status,persist]=co_await query_interface(source,iid_persist_storage);
                        status=persist_status;
                        if(persist){
                            status=static_cast<std::uint32_t>(co_await api("ole32.dll","OleSave",{persist,storage,0}));
                            if(!failed(status))status=static_cast<std::uint32_t>(co_await com(persist,8,{0}));
                            (void)co_await release(persist);
                        }
                    }
                    (void)co_await release(source);
                }
            }
        }
        co_return status==mk_cant_open_file?stg_file_not_found:status;
    };
    const auto init_new=[&](std::uint64_t object,std::uint64_t class_id)->Task<std::uint32_t>{
        std::pair<std::uint32_t,std::uint64_t> site_result{s_ok,0};
        if(site)site_result=co_await query_interface(object,iid_ole_object);
        auto [status,ole_object]=site_result;
        if(failed(status))co_return status;
        bool site_first=false;
        if(ole_object){
            const auto misc=scratch(4);
            if(!failed(co_await com(ole_object,22,{1,misc})))site_first=(m.load(GuestAddress{misc},32)&0x20000U)!=0;
            if(site_first)status=static_cast<std::uint32_t>(co_await com(ole_object,3,{site}));
        }
        if(!failed(status)){
            const auto [persist_status,persist]=co_await query_interface(object,iid_persist_storage);
            status=persist_status;
            if(persist){
                status=static_cast<std::uint32_t>(co_await api("ole32.dll","WriteClassStg",{storage,class_id}));
                if(!failed(status))status=static_cast<std::uint32_t>(co_await com(persist,5,{storage}));
                (void)co_await release(persist);
            }
        }
        if(!failed(status) && ole_object && !site_first)status=static_cast<std::uint32_t>(co_await com(ole_object,3,{site}));
        (void)co_await release(ole_object);
        co_return status;
    };

    enum class DataSource { EmbeddedObject, EmbedSource, PersistStorage, FileName };
    DataSource data_source=DataSource::EmbeddedObject;
    #include "ole_import_data.inc"

    std::uint32_t status=s_ok;
    std::uint64_t embedded=0,link_control=0;
    #include "ole_import_link.inc"
    if(linking){
        status=co_await prepare_link();
    }else if(loading){
        if(from_file)status=co_await import_file(source_arg,false);
        else status=co_await import_data();
        if(!failed(status)){
            m.store(GuestAddress{cell},bits,0);
            status=static_cast<std::uint32_t>(co_await api("ole32.dll","OleLoad",{storage,bytes(iid_unknown),site,cell}));
            if(!failed(status))embedded=m.load(GuestAddress{cell},bits);
        }
    }else{
        status=static_cast<std::uint32_t>(co_await api("ole32.dll","CoCreateInstance",{source_arg,0,3,bytes(iid_unknown),cell}));
        if(!failed(status))embedded=m.load(GuestAddress{cell},bits);
        if(embedded)status=co_await init_new(embedded,source_arg);
    }
    if(!embedded)co_return finish(failed(status)?status:e_nointerface);
    const bool painting=render==render_format || render==render_draw;
    if(!failed(status) && (((loading || linking) && (flags&1U)) || (linking && !link_clipboard && painting)))
        status=static_cast<std::uint32_t>(co_await api("ole32.dll","OleRun",{embedded}));
    if(!failed(status) && (render==render_format || render==render_draw)){
        const auto [query_status,handler]=co_await query_interface(embedded,sink?iid_data_object:iid_ole_cache);
        status=query_status;
        if(handler){
            const auto connection=out_cell(),medium=scratch(medium_size);
            std::pair<std::uint32_t,std::uint64_t> data_result{s_ok,0};
            if((from_file || (linking && !link_clipboard)) && !sink)data_result=co_await query_interface(embedded,iid_data_object);
            const auto [data_status,loaded_data]=data_result;
            const auto data=(from_data && (data_source==DataSource::EmbedSource || data_source==DataSource::PersistStorage)) || link_clipboard
                ?source_arg:loaded_data;
            const auto prime=[&](std::uint64_t format)->Task<std::uint32_t>{
                if(!data)co_return from_data?s_ok:data_status;
                m.fill(GuestAddress{medium},0,medium_size);
                auto hr=static_cast<std::uint32_t>(co_await com(data,3,{format,medium}));
                if(failed(hr))co_return (from_data || linking) && data_format_unavailable(hr)?s_ok:hr;
                hr=static_cast<std::uint32_t>(co_await com(handler,7,{format,medium,1}));
                if(failed(hr))(void)co_await api("ole32.dll","ReleaseStgMedium",{medium});
                co_return hr;
            };
            std::vector<std::uint32_t> registered;
            registered.reserve(render==render_draw?1:count);
            if(render==render_draw){
                const auto format=scratch(format_size);
                m.store(GuestAddress{format+unit},bits,formats?m.load(GuestAddress{formats+unit},bits):0);
                m.store(GuestAddress{format+2*unit},32,formats?m.load(GuestAddress{formats+2*unit},32):1);
                m.store(GuestAddress{format+2*unit+4},32,0xffffffffU);
                if(data && (from_data || linking)){
                    const auto picture=co_await available_picture(data,format);
                    if(!picture)write_data_format(format,0,0);
                }
                status=static_cast<std::uint32_t>(co_await com(handler,3,{format,advf_primefirst,connection}));
                if(!failed(status))registered.push_back(static_cast<std::uint32_t>(m.load(GuestAddress{connection},32)));
                if(!failed(status) && data){
                    if(!from_data && !linking)status=static_cast<std::uint32_t>(co_await com(handler,6,{data}));
                    else if(m.load(GuestAddress{format},16))status=co_await prime(format);
                }
            }
            for(unsigned index=0;index<count && !failed(status);++index){
                const auto format=formats+std::uint64_t{index}*format_size;
                const auto advf=advise_flags?static_cast<std::uint32_t>(m.load(GuestAddress{advise_flags+index*4},32)):advf_primefirst;
                m.store(GuestAddress{connection},32,0);
                const auto result=sink
                    ?co_await com(handler,9,{format,advf,sink,connection})
                    :co_await com(handler,3,{format,advf,connection});
                status=static_cast<std::uint32_t>(result);
                if(failed(status))break;
                registered.push_back(static_cast<std::uint32_t>(m.load(GuestAddress{connection},32)));
                // 貼上時若來源已有呈現就填入快取。新物件與檔案匯入沿用個別通知契約。
                const bool fill_cache=(from_data || linking)?data && !(advf&advf_nodata):
                    from_file && (advf&(advf_primefirst|advf_nodata))==advf_primefirst;
                if(fill_cache && !sink)
                    status=co_await prime(format);
            }
            if(!failed(status) && !loading && !linking && (flags&1U))status=static_cast<std::uint32_t>(co_await api("ole32.dll","OleRun",{embedded}));
            if(!failed(status))status=co_await publish_created();
            if(failed(status)){
                for(const auto cookie:registered)(void)co_await com(handler,sink?10:4,{cookie});
            }else if(connections){
                for(std::size_t index=0;index<registered.size();++index)m.store(GuestAddress{connections+index*4},32,registered[index]);
            }
            (void)co_await release(loaded_data);
            (void)co_await release(handler);
        }
    }else if(!failed(status)){
        if(!loading && !linking && (flags&1U))status=static_cast<std::uint32_t>(co_await api("ole32.dll","OleRun",{embedded}));
        if(!failed(status))status=co_await publish_created();
    }
    (void)co_await release(link_control);
    (void)co_await release(embedded);
    co_return finish(status);
}
