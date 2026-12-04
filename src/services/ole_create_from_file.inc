// 兩個入口共用文件匯入、OLE 持久化與快取初始化，客體 COM 伺服器透過既有續行呼叫。
if(name=="OleCreateFromFile" || name=="OleCreateFromFileEx"){
    constexpr unsigned render_draw=1,render_format=2,render_as_is=3;
    constexpr std::uint32_t stg_invalid_header=0x800300fbU,stg_file_not_found=0x80030002U;
    constexpr std::uint32_t mk_cant_open_file=0x800401eaU;
    const bool extended=name=="OleCreateFromFileEx";
    const auto output=call(extended?12:7);
    if(!output)co_return finish(e_pointer);
    m.store(GuestAddress{output},bits,0);
    const auto filename=call(1),iid=call(2),site=call(extended?10:5),storage=call(extended?11:6);
    if(!filename || !iid || !storage)co_return finish(e_invalidarg);
    const auto flags=extended?static_cast<std::uint32_t>(call(3)):0U;
    const auto render=static_cast<std::uint32_t>(call(extended?4:3));
    const auto count=extended?static_cast<std::uint32_t>(call(5)):(render==render_format?1U:0U);
    const auto formats=call(extended?7:4),advise_flags=extended?call(6):0,
               sink=extended?call(8):0,connections=extended?call(9):0;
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
    auto status=static_cast<std::uint32_t>(co_await api("ole32.dll","StgOpenStorage",{filename,0,0x20,0,0,cell}));
    if(!failed(status)){
        const auto source=m.load(GuestAddress{cell},bits);
        // 複合文件的資料與類別分開複製，目的儲存空間之後由 OleLoad 接管。
        status=static_cast<std::uint32_t>(co_await api("ole32.dll","ReadClassStg",{source,clsid}));
        if(!failed(status))status=static_cast<std::uint32_t>(co_await com(source,7,{0,0,0,storage}));
        if(!failed(status))status=static_cast<std::uint32_t>(co_await api("ole32.dll","WriteClassStg",{storage,clsid}));
        (void)co_await release(source);
    }else if(status==stg_invalid_header){
        // 已登錄的普通文件依其類別載入，轉存成獨立的 IStorage 內容。
        status=static_cast<std::uint32_t>(co_await api("ole32.dll","GetClassFile",{filename,clsid}));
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
    if(failed(status))co_return finish(status==mk_cant_open_file?stg_file_not_found:status);
    m.store(GuestAddress{cell},bits,0);
    status=static_cast<std::uint32_t>(co_await api("ole32.dll","OleLoad",{storage,bytes(iid_unknown),site,cell}));
    if(failed(status))co_return finish(status);
    const auto embedded=m.load(GuestAddress{cell},bits);
    if(flags&1U)status=static_cast<std::uint32_t>(co_await api("ole32.dll","OleRun",{embedded}));
    if(!failed(status) && (render==render_format || render==render_draw)){
        const auto [query_status,handler]=co_await query_interface(embedded,sink?iid_data_object:iid_ole_cache);
        status=query_status;
        if(handler){
            const auto connection=out_cell(),medium=scratch(medium_size);
            const auto [data_status,data]=sink?std::pair{s_ok,UINT64_C(0)}:co_await query_interface(embedded,iid_data_object);
            std::vector<std::uint32_t> registered;
            if(render==render_draw){
                const auto format=scratch(format_size);
                m.store(GuestAddress{format+unit},bits,formats?m.load(GuestAddress{formats+unit},bits):0);
                m.store(GuestAddress{format+2*unit},32,formats?m.load(GuestAddress{formats+2*unit},32):1);
                m.store(GuestAddress{format+2*unit+4},32,0xffffffffU);
                status=static_cast<std::uint32_t>(co_await com(handler,3,{format,advf_primefirst,connection}));
                if(!failed(status) && data)status=static_cast<std::uint32_t>(co_await com(handler,6,{data}));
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
                if(!sink && (advf&(advf_primefirst|advf_nodata))==advf_primefirst){
                    if(failed(data_status)){status=data_status;break;}
                    m.fill(GuestAddress{medium},0,medium_size);
                    status=static_cast<std::uint32_t>(co_await com(data,3,{format,medium}));
                    if(!failed(status)){
                        status=static_cast<std::uint32_t>(co_await com(handler,7,{format,medium,1}));
                        if(failed(status))(void)co_await api("ole32.dll","ReleaseStgMedium",{medium});
                    }
                }
            }
            if(!failed(status))status=static_cast<std::uint32_t>(co_await com(embedded,0,{iid,output}));
            if(failed(status)){
                for(const auto cookie:registered)(void)co_await com(handler,sink?10:4,{cookie});
            }else if(connections){
                for(std::size_t index=0;index<registered.size();++index)m.store(GuestAddress{connections+index*4},32,registered[index]);
            }
            (void)co_await release(data);
            (void)co_await release(handler);
        }
    }else if(!failed(status))status=static_cast<std::uint32_t>(co_await com(embedded,0,{iid,output}));
    (void)co_await release(embedded);
    co_return finish(status);
}
