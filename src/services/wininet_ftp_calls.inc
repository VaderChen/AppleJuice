// WinINet FTP／Gopher 呼叫（由 windows_http.cpp 的 invoke_http 在 handle 分支內引入，object 為 arg(0) 的 handle）。
// 阻塞操作以 internet_protocol::Task 掛在目標 handle 的 pending 上，呼叫執行緒以 Http 等待停駐；
// handle 的 opening[執行緒] 記錄是哪個呼叫啟動的工作，重新進入時沿用，不重送指令。
namespace ip=internet_protocol;
const bool narrow=ansi;
const auto park=[&](std::uint64_t handle){
    auto& thread=threads_.items.at(threads_.current);thread.status=ThreadStatus::Waiting;thread.wait={};thread.wait.kind=ThreadWaitKind::Http;
    thread.wait.handles={handle};threads_.yield=true;notify_concurrency_changed();
};
// 客體字串轉成線路位元組：A 版保留原始位元組，W 版依程序 ANSI 碼頁轉換（WinINet 送出 FTP 指令與選擇子的方式）。
const auto wire=[&](std::uint64_t address,bool from_ansi)->std::string{
    if(!address)return {};
    try{return from_ansi?read_ansi(memory,address,65536):utf16_to_ansi(read_utf16(memory,GuestAddress{address},65536));}
    catch(const std::invalid_argument&){throw HttpError{87};}
};
const auto local_name=[&](std::uint64_t address,bool from_ansi)->std::string{
    if(!address)throw HttpError{87};
    auto value=from_ansi?ansi_to_utf8(read_ansi(memory,address,32768)):utf16_to_utf8(read_utf16(memory,GuestAddress{address},32768));
    if(value.empty())throw HttpError{87};return value;
};
const auto guest_text=[&](std::string_view bytes,bool to_ansi){
    std::vector<std::uint8_t> out;
    if(to_ansi){out.assign(bytes.begin(),bytes.end());out.push_back(0);}else out=utf16_bytes(ansi_to_utf16_lossy(bytes));
    return out;
};
const auto record=[&](const ip::Outcome& outcome){
    if(outcome.code || !outcome.reply.empty())runtime_.http.last_responses[threads_.current]={static_cast<std::uint32_t>(outcome.code),outcome.reply};
};
const auto checked=[&](ip::Outcome outcome){record(outcome);if(outcome.error)throw HttpError{outcome.error};return outcome;};
const auto operation=static_cast<std::uint64_t>(std::hash<std::string_view>{}(service.symbol))|1U;
// 在 target 上執行工作；回傳空值表示呼叫執行緒已停駐。start 只在第一次進入時執行（含參數檢查）。
const auto await_task=[&](HttpHandle& target,std::uint64_t id,const std::function<std::shared_ptr<ip::Task>()>& start_task)->std::optional<ip::Outcome>{
    const auto owner=target.opening.find(threads_.current);
    if(owner==target.opening.end()){
        if(target.pending)throw HttpError{ip::error_transfer_in_progress};
        auto task=start_task();if(!task)throw HttpError{8};
        target.pending=std::move(task);target.opening.emplace(threads_.current,operation);
    }else if(owner->second!=operation){target.opening.erase(owner);throw HttpError{12019};}
    if(!target.pending->done()){park(id);return std::nullopt;}
    auto task=std::static_pointer_cast<ip::Task>(target.pending);target.pending.reset();target.opening.erase(threads_.current);
    return std::move(task->outcome);
};
const auto ftp_state=[&]()->InternetProtocolState&{
    if(object.kind!=HttpHandle::Kind::FtpConnection || !object.protocol || !object.protocol->ftp)throw HttpError{12018};
    return *object.protocol;
};
const auto require_idle=[&](const InternetProtocolState& protocol){if(protocol.ftp->busy)throw HttpError{ip::error_transfer_in_progress};};
const auto run=[&](const std::shared_ptr<InternetProtocolState::FtpSession>& session,std::function<ip::Outcome(ip::FtpCore&)> job){
    try{return ip::run_ftp(session->core,std::move(job));}catch(const std::system_error&){throw HttpError{8};}
};
const auto gopher_request=[&](ip::Settings settings,std::string request){
    try{return ip::run_gopher(std::move(settings),std::move(request));}catch(const std::system_error&){throw HttpError{8};}
};
// 子 handle（find／file）：持有 session，存在期間 session 標成傳輸中。
const auto child=[&](HttpHandle::Kind kind,std::uint64_t parent,std::uint64_t context,std::shared_ptr<InternetProtocolState> protocol){
    HttpHandle handle;handle.kind=kind;handle.inet=true;handle.parent=parent;handle.context=context;handle.input=object.input;handle.agent=object.agent;
    handle.protocol=std::move(protocol);return insert(std::move(handle));
};
const auto store_find=[&](std::uint64_t address,const ip::FindEntry& entry){
    if(!address)return;
    const unsigned size=narrow?320U:592U;memory.check(GuestAddress{address},size,Access::Write);std::vector<std::uint8_t> bytes(size);
    const auto put=[&](std::size_t at,std::uint64_t value,unsigned width){for(unsigned i=0;i<width;++i)bytes[at+i]=static_cast<std::uint8_t>(value>>(i*8));};
    put(0,entry.attributes,4);put(4,entry.modified,8);put(12,entry.modified,8);put(20,entry.modified,8);put(28,entry.size>>32,4);put(32,entry.size&0xffffffffU,4);
    if(narrow){std::memcpy(bytes.data()+44,entry.name.data(),std::min<std::size_t>(entry.name.size(),259));}
    else{const auto wide=ansi_to_utf16_lossy(entry.name);for(std::size_t i=0;i<std::min<std::size_t>(wide.size(),259);++i)put(44+i*2,wide[i],2);}
    memory.write(GuestAddress{address},bytes);
};
// GOPHER_FIND_DATA：A 808 位元組、W 1588 位元組（顯示文字 129 字元、類型、大小、修改時間、定位字串 654 字元）。
const auto store_gopher=[&](std::uint64_t address,const std::string& line){
    if(!address)return;
    const auto locator=ip::parse_gopher_locator(line);if(!locator)return;
    const unsigned size=narrow?808U:1588U,type_at=narrow?132U:260U,locator_at=narrow?152U:280U;
    memory.check(GuestAddress{address},size,Access::Write);std::vector<std::uint8_t> bytes(size);
    const auto put_text=[&](std::size_t at,std::string_view value,std::size_t limit){
        if(narrow){std::memcpy(bytes.data()+at,value.data(),std::min(value.size(),limit));return;}
        const auto wide=ansi_to_utf16_lossy(value);for(std::size_t i=0;i<std::min(wide.size(),limit);++i){bytes[at+i*2]=static_cast<std::uint8_t>(wide[i]);bytes[at+i*2+1]=static_cast<std::uint8_t>(wide[i]>>8);}
    };
    put_text(0,locator->display,128);
    for(unsigned i=0;i<4;++i)bytes[type_at+i]=static_cast<std::uint8_t>(locator->type>>(i*8));
    put_text(locator_at,ip::format_gopher_locator(*locator),653);
    memory.write(GuestAddress{address},bytes);
};
const auto gopher_settings=[&](const ip::GopherLocator* locator){
    if(object.kind!=HttpHandle::Kind::GopherConnection || !object.protocol)throw HttpError{12018};
    auto settings=object.protocol->gopher;settings.timeouts=object.input.timeouts;
    if(locator){settings.host=locator->host;settings.port=locator->port;}
    return settings;
};
const auto parse_locator=[&](std::uint64_t address){
    if(!address)throw HttpError{87};
    auto locator=ip::parse_gopher_locator(wire(address,narrow));if(!locator)throw HttpError{ip::error_gopher_invalid_locator};
    return *locator;
};
const auto menu_lines=[&](std::span<const std::uint8_t> data){
    std::vector<std::string> lines;const std::string_view text(reinterpret_cast<const char*>(data.data()),data.size());
    for(std::size_t begin=0;begin<text.size();){
        auto end=text.find('\n',begin);if(end==std::string_view::npos)end=text.size();
        auto line=text.substr(begin,end-begin);if(!line.empty() && line.back()=='\r')line.remove_suffix(1);begin=end+1;
        if(line==".")break;
        if(ip::parse_gopher_locator(line))lines.emplace_back(line);
    }
    return lines;
};
// FtpGetFile／FtpPutFile 的資料搬移：每次 1 MiB，直接讀寫已開啟的沙箱檔案。
constexpr std::size_t chunk_size=std::size_t{1}<<20;

if(symbol=="WinHttpConnect"){
    // InternetConnect(INTERNET_SERVICE_FTP／GOPHER)：FTP 連線並登入後才回傳 handle；Gopher 不預先連線。
    require(HttpHandle::Kind::Session);if(object.asynchronous)throw HttpError{50};
    const bool gopher=d(5)==2;
    auto opening=object.opening.find(threads_.current);std::uint64_t id=0;
    if(opening==object.opening.end()){
        if(!arg(1) || d(2)>65535)throw HttpError{87};
        if(d(6)&~(gopher?0x20000000U:0x28000000U))throw HttpError{87}; // INTERNET_FLAG_EXISTING_CONNECT｜PASSIVE
        auto host=wire(arg(1),narrow);if(host.empty() || host.find_first_of("/@?# \t\r\n")!=std::string::npos)throw HttpError{12005};
        HttpHandle connection;connection.kind=gopher?HttpHandle::Kind::GopherConnection:HttpHandle::Kind::FtpConnection;connection.inet=true;
        connection.parent=arg(0);connection.context=arg(7);connection.input=object.input;connection.agent=object.agent;connection.host=host;
        connection.port=static_cast<std::uint16_t>(d(2)?d(2):(gopher?70U:21U));
        auto protocol=std::make_shared<InternetProtocolState>();
        ip::Settings settings;settings.host=host;settings.port=connection.port;settings.timeouts=object.input.timeouts;
        if(gopher){protocol->gopher=settings;connection.protocol=std::move(protocol);result=insert(std::move(connection));}
        else{
            // 使用者與密碼：都省略為匿名登入；只給使用者時密碼為空；只給密碼是參數錯誤。
            if(!arg(3) && arg(4))throw HttpError{87};
            settings.user=arg(3)?wire(arg(3),narrow):"anonymous";settings.password=arg(3)?wire(arg(4),narrow):"IEUser@";
            settings.passive=(d(6)&0x08000000U)!=0;
            connection.input.username=ansi_to_utf8(settings.user);connection.input.password=ansi_to_utf8(settings.password);
            try{protocol->ftp=std::make_shared<InternetProtocolState::FtpSession>(std::make_shared<ip::FtpCore>(settings));}catch(const std::bad_alloc&){throw HttpError{8};}
            connection.pending=run(protocol->ftp,[](ip::FtpCore& core){ip::Reply reply;const auto error=core.login(reply);return ip::outcome_of(error,reply);});
            connection.protocol=std::move(protocol);
            id=insert(std::move(connection));object.opening.emplace(threads_.current,id);
        }
    }else id=opening->second;
    if(!gopher){
        auto entry=handles.find(id);if(entry==handles.end()){object.opening.erase(threads_.current);throw HttpError{6};}
        auto& connection=entry->second;
        if(!connection.pending->done()){park(id);return std::nullopt;}
        auto task=std::static_pointer_cast<ip::Task>(connection.pending);connection.pending.reset();object.opening.erase(threads_.current);
        record(task->outcome);
        if(task->outcome.error){const auto error=task->outcome.error;close_http_callbacks(state,memory,id);handles.erase(id);throw HttpError{error};}
        result=id;
    }
}else if(symbol=="InternetOpenUrl"){
    // ftp:// 與 gopher:// 網址：建立隱含的連線，回傳檔案或 find handle（目錄以 InternetFindNextFile 列舉）。
    require(HttpHandle::Kind::Session);
    auto opening=object.opening.find(threads_.current);std::uint64_t id=0;
    if(opening==object.opening.end()){
        if(d(4)&~(wininet_http_request_flags|0x08000000U))throw HttpError{50};
        const auto url=wire(arg(1),narrow);const auto colon=url.find("://");if(colon==std::string::npos)throw HttpError{12005};
        const bool gopher=lower(url.substr(0,colon))=="gopher";
        const auto decode=[](std::string_view value){
            std::string out;const auto digit=[](char c)->int{if(c>='0' && c<='9')return c-'0';if(c>='a' && c<='f')return c-'a'+10;if(c>='A' && c<='F')return c-'A'+10;return -1;};
            for(std::size_t i=0;i<value.size();++i){if(value[i]=='%' && i+2<value.size() && digit(value[i+1])>=0 && digit(value[i+2])>=0){out+=static_cast<char>(digit(value[i+1])*16+digit(value[i+2]));i+=2;}else out+=value[i];}
            return out;
        };
        auto authority=std::string_view(url).substr(colon+3);const auto slash=authority.find('/');
        auto path=slash==std::string_view::npos?std::string_view{}:authority.substr(slash+1);authority=authority.substr(0,slash);
        std::optional<std::string> user,password;
        if(const auto at=authority.rfind('@');at!=std::string_view::npos){
            const auto info=authority.substr(0,at);const auto separator=info.find(':');
            user=decode(info.substr(0,separator));if(separator!=std::string_view::npos)password=decode(info.substr(separator+1));authority=authority.substr(at+1);
        }
        if(authority.empty())throw HttpError{12005};std::string host(authority);std::uint32_t port=gopher?70U:21U;
        const auto port_at=host.front()=='['?host.find("]:"):host.rfind(':');
        if(port_at!=std::string::npos && (host.front()!='[' || host[port_at]==']')){
            const auto digits=host.substr(port_at+(host.front()=='['?2:1));if(!ip::all_digits(digits) || digits.size()>5)throw HttpError{12005};
            port=static_cast<std::uint32_t>(ip::number_value(digits));if(!port || port>65535)throw HttpError{12005};host.resize(port_at+(host.front()=='['?1:0));
        }
        if(host.empty() || host.find_first_of(" \t\r\n/?#")!=std::string::npos)throw HttpError{12005};
        ip::Settings settings;settings.host=host;settings.port=static_cast<std::uint16_t>(port);settings.timeouts=object.input.timeouts;
        auto protocol=std::make_shared<InternetProtocolState>();HttpHandle handle;handle.inet=true;handle.parent=arg(0);handle.context=arg(5);
        handle.input=object.input;handle.agent=object.agent;handle.host=host;handle.port=settings.port;
        if(gopher){
            // gopher://主機:埠/<類型><選擇子>；沒有路徑是根目錄（類型 1）。
            const auto decoded=decode(path);const char code=decoded.empty()?'1':decoded[0];const auto selector=decoded.empty()?std::string{}:decoded.substr(1);
            const auto type=ip::gopher_type_bits(code);const bool menu=(type&(0x2U|0x80U))!=0;
            handle.kind=menu?HttpHandle::Kind::GopherFind:HttpHandle::Kind::GopherFile;protocol->gopher=settings;protocol->size=type;
            handle.pending=gopher_request(settings,selector+"\r\n");
        }else{
            // 路徑相對於登入目錄（RFC 1738），";type=a|i|d" 指定傳輸類型；結尾為 "/" 或空路徑是目錄。
            auto decoded=decode(path);bool ascii=(d(4)&3U)==1U,directory=decoded.empty() || decoded.back()=='/';
            if(const auto typecode=decoded.rfind(";type=");typecode!=std::string::npos && typecode+7==decoded.size()){
                const auto kind=static_cast<char>(std::tolower(static_cast<unsigned char>(decoded.back())));
                if(kind=='a')ascii=true;else if(kind=='i')ascii=false;else if(kind=='d')directory=true;else throw HttpError{12005};decoded.resize(typecode);
            }
            if(!user && password)throw HttpError{12005};
            settings.user=user?*user:"anonymous";settings.password=user?password.value_or(""):"IEUser@";settings.passive=(d(4)&0x08000000U)!=0;
            try{protocol->ftp=std::make_shared<InternetProtocolState::FtpSession>(std::make_shared<ip::FtpCore>(settings));}catch(const std::bad_alloc&){throw HttpError{8};}
            handle.kind=directory?HttpHandle::Kind::FtpFind:HttpHandle::Kind::FtpFile;
            handle.pending=run(protocol->ftp,[decoded,ascii,directory](ip::FtpCore& core){
                ip::Reply reply;ip::Outcome outcome;
                if(const auto error=core.login(reply))return ip::outcome_of(error,reply);
                if(directory){
                    auto target=decoded;if(target.size()>1 && target.back()=='/')target.pop_back();
                    if(const auto error=core.begin_transfer(target.empty()?"LIST":"LIST "+target,true,reply))return ip::outcome_of(error,reply);
                    while(core.transferring()){
                        std::vector<std::uint8_t> chunk;if(const auto error=core.read_transfer(chunk_size,chunk,true,reply))return ip::outcome_of(error,reply);
                        outcome.data.insert(outcome.data.end(),chunk.begin(),chunk.end());if(outcome.data.size()>ip::response_limit)return ip::outcome_of(ip::error_extended,reply);
                    }
                }else{
                    ip::Reply size;if(!core.set_type(false,size) && !core.command("SIZE "+decoded,size) && size.code==213)outcome.number=ip::number_value(std::string_view(size.text).substr(4));
                    if(const auto error=core.begin_transfer("RETR "+decoded,ascii,reply))return ip::outcome_of(error,reply);
                }
                outcome.code=reply.code;outcome.reply=reply.text;return outcome;
            });
        }
        handle.protocol=std::move(protocol);id=insert(std::move(handle));object.opening.emplace(threads_.current,id);
    }else id=opening->second;
    auto entry=handles.find(id);if(entry==handles.end()){object.opening.erase(threads_.current);throw HttpError{6};}
    auto& handle=entry->second;
    if(!handle.pending->done()){park(id);return std::nullopt;}
    auto task=std::static_pointer_cast<ip::Task>(handle.pending);handle.pending.reset();object.opening.erase(threads_.current);
    auto outcome=std::move(task->outcome);record(outcome);
    auto& protocol=*handle.protocol;
    if(!outcome.error && handle.kind==HttpHandle::Kind::GopherFind){protocol.menu=menu_lines(outcome.data);}
    else if(!outcome.error && handle.kind==HttpHandle::Kind::GopherFile){protocol.data=(protocol.size&0x1U)?ip::gopher_text(outcome.data):std::move(outcome.data);protocol.size=protocol.data.size();}
    else if(!outcome.error && handle.kind==HttpHandle::Kind::FtpFind){protocol.entries=ip::parse_listing(outcome.data,{});protocol.holds_transfer=true;protocol.ftp->busy=true;}
    else if(!outcome.error){protocol.size=outcome.number;protocol.holds_transfer=true;protocol.ftp->busy=true;}
    if(outcome.error){close_http_callbacks(state,memory,id);handles.erase(id);throw HttpError{outcome.error};}
    result=id;
}else if(symbol=="FtpGetCurrentDirectoryA" || symbol=="FtpGetCurrentDirectoryW"){
    auto& protocol=ftp_state();if(!arg(1) || !arg(2))throw HttpError{87};
    memory.check(GuestAddress{arg(2)},4,Access::Write);
    const auto outcome=await_task(object,arg(0),[&]{require_idle(protocol);return run(protocol.ftp,[](ip::FtpCore& core){
        ip::Reply reply;const auto error=core.expect("PWD",{2},reply);auto outcome=ip::outcome_of(error,reply);if(error)return outcome;
        // 257 "路徑" ...：引號內的 "" 代表一個引號。
        const auto& text=reply.text;const auto open=text.find('"');std::string path;
        if(open!=std::string::npos)for(auto i=open+1;i<text.size();++i){if(text[i]=='"'){if(i+1<text.size() && text[i+1]=='"'){path+='"';++i;continue;}break;}path+=text[i];}
        outcome.data.assign(path.begin(),path.end());return outcome;
    });});
    if(!outcome)return std::nullopt;
    const auto value=checked(*outcome);const auto bytes=guest_text(std::string_view(reinterpret_cast<const char*>(value.data.data()),value.data.size()),narrow);
    const unsigned width=narrow?1U:2U;const auto chars=bytes.size()/width;const auto capacity=memory.load(GuestAddress{arg(2)},32);
    if(capacity<chars){memory.store(GuestAddress{arg(2)},32,chars);throw HttpError{122};}
    memory.write(GuestAddress{arg(1)},bytes);memory.store(GuestAddress{arg(2)},32,chars-1);result=1;
}else if(symbol.starts_with("FtpSetCurrentDirectory") || symbol.starts_with("FtpCreateDirectory") || symbol.starts_with("FtpRemoveDirectory") ||
         symbol.starts_with("FtpDeleteFile") || symbol.starts_with("FtpRenameFile")){
    auto& protocol=ftp_state();
    const auto outcome=await_task(object,arg(0),[&]{
        require_idle(protocol);if(!arg(1))throw HttpError{87};const auto name=wire(arg(1),narrow);if(name.empty())throw HttpError{87};
        if(symbol.starts_with("FtpRenameFile")){
            if(!arg(2))throw HttpError{87};const auto target=wire(arg(2),narrow);if(target.empty())throw HttpError{87};
            return run(protocol.ftp,[name,target](ip::FtpCore& core){
                ip::Reply reply;if(const auto error=core.expect("RNFR "+name,{3},reply))return ip::outcome_of(error,reply);
                const auto error=core.expect("RNTO "+target,{2},reply);return ip::outcome_of(error,reply);
            });
        }
        const auto verb=symbol.starts_with("FtpSetCurrentDirectory")?"CWD ":symbol.starts_with("FtpCreateDirectory")?"MKD ":symbol.starts_with("FtpRemoveDirectory")?"RMD ":"DELE ";
        return run(protocol.ftp,[line=verb+name](ip::FtpCore& core){ip::Reply reply;const auto error=core.expect(line,{2},reply);return ip::outcome_of(error,reply);});
    });
    if(!outcome)return std::nullopt;
    (void)checked(*outcome);result=1;
}else if(symbol=="FtpCommandA" || symbol=="FtpCommandW"){
    // FtpCommand(hConnect, fExpectResponse, dwFlags, lpszCommand, dwContext, phFtpCommand)：需要回應時先開資料連線，回傳讀取用的 handle。
    auto& protocol=ftp_state();const bool expect_data=d(1)!=0;
    const auto outcome=await_task(object,arg(0),[&]{
        require_idle(protocol);if(!arg(3) || (expect_data && !arg(5)))throw HttpError{87};
        const auto line=wire(arg(3),narrow);if(line.empty() || line.find_first_of("\r\n")!=std::string::npos)throw HttpError{87};
        const bool ascii=(d(2)&3U)==1U;
        if(arg(5))memory.check(GuestAddress{arg(5)},unit,Access::Write);
        return run(protocol.ftp,[line,ascii,expect_data](ip::FtpCore& core){
            ip::Reply reply;
            if(expect_data){const auto error=core.begin_transfer(line,ascii,reply);return ip::outcome_of(error,reply);}
            const auto error=core.command(line,reply);return ip::outcome_of(error?error:(reply.code>=400?ip::error_extended:0U),reply);
        });
    });
    if(!outcome)return std::nullopt;
    (void)checked(*outcome);
    if(expect_data){
        auto state_object=std::make_shared<InternetProtocolState>();state_object->ftp=protocol.ftp;state_object->holds_transfer=true;protocol.ftp->busy=true;
        const auto handle=child(HttpHandle::Kind::FtpFile,arg(0),arg(4),std::move(state_object));memory.store(GuestAddress{arg(5)},pointer_bits,handle);
    }else if(arg(5))memory.store(GuestAddress{arg(5)},pointer_bits,0);
    result=1;
}else if(symbol=="FtpFindFirstFileA" || symbol=="FtpFindFirstFileW"){
    // 目錄以 LIST 完整讀入後解析（Unix 與 DOS 格式）；萬用字元在用戶端比對，沒有項目回報 ERROR_NO_MORE_FILES。
    auto& protocol=ftp_state();
    const auto outcome=await_task(object,arg(0),[&]{
        require_idle(protocol);
        const auto search=wire(arg(1),narrow);std::string target=search,filter;
        if(const auto split=search.find_last_of("/\\");search.find_first_of("*?",split==std::string::npos?0:split+1)!=std::string::npos){
            filter=split==std::string::npos?search:search.substr(split+1);target=split==std::string::npos?std::string{}:search.substr(0,split?split:1);
        }
        protocol.local_path=filter;
        return run(protocol.ftp,[target](ip::FtpCore& core){
            ip::Reply reply;ip::Outcome outcome;
            if(const auto error=core.begin_transfer(target.empty()?"LIST":"LIST "+target,true,reply))return ip::outcome_of(error,reply);
            while(core.transferring()){
                std::vector<std::uint8_t> chunk;if(const auto error=core.read_transfer(chunk_size,chunk,true,reply))return ip::outcome_of(error,reply);
                outcome.data.insert(outcome.data.end(),chunk.begin(),chunk.end());if(outcome.data.size()>ip::response_limit)return ip::outcome_of(ip::error_extended,reply);
            }
            outcome.code=reply.code;outcome.reply=reply.text;return outcome;
        });
    });
    if(!outcome)return std::nullopt;
    const auto value=checked(*outcome);auto entries=ip::parse_listing(value.data,protocol.local_path);protocol.local_path.clear();
    if(entries.empty())throw HttpError{18};
    store_find(arg(2),entries.front());
    auto find=std::make_shared<InternetProtocolState>();find->ftp=protocol.ftp;find->entries=std::move(entries);find->next=1;find->holds_transfer=true;protocol.ftp->busy=true;
    result=child(HttpHandle::Kind::FtpFind,arg(0),arg(4),std::move(find));
}else if(symbol=="InternetFindNextFileA" || symbol=="InternetFindNextFileW"){
    if((object.kind!=HttpHandle::Kind::FtpFind && object.kind!=HttpHandle::Kind::GopherFind) || !object.protocol)throw HttpError{12018};
    if(!arg(1))throw HttpError{87};auto& protocol=*object.protocol;
    if(object.kind==HttpHandle::Kind::FtpFind){if(protocol.next>=protocol.entries.size())throw HttpError{18};store_find(arg(1),protocol.entries[protocol.next]);}
    else{if(protocol.next>=protocol.menu.size())throw HttpError{18};store_gopher(arg(1),protocol.menu[protocol.next]);}
    ++protocol.next;result=1;
}else if(symbol=="FtpOpenFileA" || symbol=="FtpOpenFileW"){
    // FtpOpenFile(hConnect, lpszFileName, dwAccess, dwFlags, dwContext)：讀取先以 TYPE I 查 SIZE，再送 RETR；寫入送 STOR。
    auto& protocol=ftp_state();const bool upload=d(2)==0x40000000U;
    const auto outcome=await_task(object,arg(0),[&]{
        require_idle(protocol);if(!arg(1) || (d(2)!=0x80000000U && d(2)!=0x40000000U))throw HttpError{87};
        const auto name=wire(arg(1),narrow);if(name.empty())throw HttpError{87};const bool ascii=(d(3)&3U)==1U;
        return run(protocol.ftp,[name,ascii,upload](ip::FtpCore& core){
            ip::Reply reply;std::uint64_t size=UINT64_MAX;
            if(!upload){ip::Reply probe;if(!core.set_type(false,probe) && !core.command("SIZE "+name,probe) && probe.code==213)size=ip::number_value(std::string_view(probe.text).substr(4));}
            const auto error=core.begin_transfer((upload?"STOR ":"RETR ")+name,ascii,reply);auto outcome=ip::outcome_of(error,reply);outcome.number=size;return outcome;
        });
    });
    if(!outcome)return std::nullopt;
    const auto value=checked(*outcome);
    auto file=std::make_shared<InternetProtocolState>();file->ftp=protocol.ftp;file->upload=upload;file->size=value.number;file->holds_transfer=true;protocol.ftp->busy=true;
    result=child(HttpHandle::Kind::FtpFile,arg(0),arg(4),std::move(file));
}else if(symbol=="FtpGetFileSize"){
    // 回傳低 32 位元，高位元寫入 lpdwFileSizeHigh；大小未知時回傳 INVALID_FILE_SIZE。
    if(object.kind!=HttpHandle::Kind::FtpFile || !object.protocol)throw HttpError{12018};
    const auto size=object.protocol->size;if(size==UINT64_MAX)throw HttpError{ip::error_extended};
    if(arg(1))memory.store(GuestAddress{arg(1)},32,size>>32);
    result=static_cast<std::uint32_t>(size);last_error_=0;completed=true;
}else if(symbol=="FtpGetFileA" || symbol=="FtpGetFileW" || symbol=="FtpGetFileEx"){
    // FtpGetFile(hConnect, lpszRemoteFile, lpszNewFile, fFailIfExists, dwFlagsAndAttributes, dwFlags, dwContext)；Ex 版本機路徑為 UTF-16。
    auto& protocol=ftp_state();
    const auto outcome=await_task(object,arg(0),[&]{
        require_idle(protocol);if(!arg(1))throw HttpError{87};
        const auto remote=wire(arg(1),symbol!="FtpGetFileW");if(remote.empty())throw HttpError{87};
        const auto local=local_name(arg(2),symbol=="FtpGetFileA");const bool ascii=(d(5)&3U)==1U;
        auto output=filesystem_.open_host(local,0x40000000U,d(3)?1U:2U,d(4)&0x31a7U,0);if(output.error)throw HttpError{output.error};
        protocol.local_path=local;
        return run(protocol.ftp,[remote,ascii,file=output.file](ip::FtpCore& core){
            ip::Reply reply;if(const auto error=core.begin_transfer("RETR "+remote,ascii,reply))return ip::outcome_of(error,reply);
            std::uint64_t offset=0;
            while(core.transferring()){
                std::vector<std::uint8_t> chunk;if(const auto error=core.read_transfer(chunk_size,chunk,true,reply))return ip::outcome_of(error,reply);
                if(chunk.empty())continue;
                const auto io=file->write(chunk,offset);if(io.error || io.bytes!=chunk.size()){core.finish_transfer();return ip::outcome_of(io.error?io.error:29U,reply);}
                offset+=chunk.size();
            }
            if(const auto error=file->flush())return ip::outcome_of(error,reply);
            auto outcome=ip::outcome_of(0,reply);outcome.number=offset;return outcome;
        });
    });
    if(!outcome)return std::nullopt;
    const auto local=std::exchange(protocol.local_path,{});
    if(outcome->error)(void)filesystem_.remove(local,false);
    (void)checked(*outcome);result=1;
}else if(symbol=="FtpPutFileA" || symbol=="FtpPutFileW" || symbol=="FtpPutFileEx"){
    // FtpPutFile(hConnect, lpszLocalFile, lpszNewRemoteFile, dwFlags, dwContext)；Ex 版本機路徑為 UTF-16、遠端為 ANSI。
    auto& protocol=ftp_state();
    const auto outcome=await_task(object,arg(0),[&]{
        require_idle(protocol);const auto local=local_name(arg(1),symbol=="FtpPutFileA");
        if(!arg(2))throw HttpError{87};const auto remote=wire(arg(2),symbol!="FtpPutFileW");if(remote.empty())throw HttpError{87};const bool ascii=(d(3)&3U)==1U;
        auto input=filesystem_.open_host(local,0x80000000U,3U,0,1);if(input.error)throw HttpError{input.error};
        return run(protocol.ftp,[remote,ascii,file=input.file](ip::FtpCore& core){
            ip::Reply reply;if(const auto error=core.begin_transfer("STOR "+remote,ascii,reply))return ip::outcome_of(error,reply);
            std::vector<std::uint8_t> chunk(chunk_size);std::uint64_t offset=0;
            for(;;){
                const auto io=file->read(chunk,offset);if(io.error){core.finish_transfer();return ip::outcome_of(io.error,reply);}
                if(!io.bytes)break;
                if(const auto error=core.write_transfer(std::span<const std::uint8_t>(chunk).first(io.bytes)))return ip::outcome_of(error,reply);
                offset+=io.bytes;
            }
            const auto error=core.end_transfer(reply);auto outcome=ip::outcome_of(error,reply);outcome.number=offset;return outcome;
        });
    });
    if(!outcome)return std::nullopt;
    (void)checked(*outcome);result=1;
}else if(symbol=="WinHttpReadData" || symbol=="WinHttpQueryDataAvailable" || symbol=="InternetWriteFile" || symbol=="InternetWriteFileEx"){
    // FTP／Gopher 檔案 handle 的讀寫：FTP 由 session 的工作執行緒讀寫資料連線；Gopher 內容已完整讀入。
    // InternetWriteFileEx 把 INTERNET_BUFFERS 串列的資料串接後一次送出（沒有寫入位元組數的輸出）。
    const bool write_ex=symbol=="InternetWriteFileEx";
    const bool read=symbol=="WinHttpReadData",write=symbol=="InternetWriteFile" || write_ex;
    if(write_ex && !arg(1))throw HttpError{87};
    if((object.kind!=HttpHandle::Kind::FtpFile && object.kind!=HttpHandle::Kind::GopherFile) || !object.protocol)throw HttpError{12018};
    auto& protocol=*object.protocol;
    const auto output=read?(extended_read?arg(1)+4*unit+8:arg(3)):write?(write_ex?0:arg(3)):arg(1);
    if(output)memory.check(GuestAddress{output},4,Access::Write);
    // 串列的資料只在第一次進入時讀取（工作啟動後 handle 的 opening 記錄會讓重入略過）；這裡的 1 只表示「有資料要寫」。
    const auto capacity=read?(extended_read?static_cast<std::uint32_t>(memory.load(GuestAddress{output},32)):d(2)):write?(write_ex?1U:d(2)):0U;
    const auto buffer=read?(extended_read?memory.load(GuestAddress{arg(1)+3*unit+8},pointer_bits):arg(1)):write?arg(1):0;
    if((read || write) && capacity && !buffer)throw HttpError{87};
    if(write && (object.kind!=HttpHandle::Kind::FtpFile || !protocol.upload))throw HttpError{12019};
    if(!write && protocol.upload)throw HttpError{12019};
    if(object.kind==HttpHandle::Kind::GopherFile){
        const auto available=protocol.data.size()-std::min(protocol.cursor,protocol.data.size());
        const auto count=read?std::min<std::size_t>(available,capacity):available;
        if(read && count){memory.check(GuestAddress{buffer},count,Access::Write);memory.write(GuestAddress{buffer},std::span(protocol.data).subspan(protocol.cursor,count));protocol.cursor+=count;}
        if(output)memory.store(GuestAddress{output},32,count);result=1;
    }else if((read || write) && !capacity){if(output)memory.store(GuestAddress{output},32,0);result=1;}
    else{
        if(!protocol.ftp)throw HttpError{12018};
        const auto outcome=await_task(object,arg(0),[&]{
            if(write){
                std::vector<std::uint8_t> bytes;
                if(write_ex)bytes=gather_buffers(arg(1));else{bytes.resize(capacity);memory.read(GuestAddress{buffer},bytes);}
                return run(protocol.ftp,[bytes=std::move(bytes)](ip::FtpCore& core){ip::Outcome outcome;outcome.error=core.write_transfer(bytes);outcome.number=bytes.size();return outcome;});
            }
            if(read)return run(protocol.ftp,[capacity](ip::FtpCore& core){
                ip::Reply reply;ip::Outcome outcome;outcome.error=core.read_transfer(capacity,outcome.data,true,reply);
                outcome.code=reply.code;outcome.reply=reply.text;outcome.number=outcome.data.size();return outcome;
            });
            return run(protocol.ftp,[](ip::FtpCore& core){
                ip::Reply reply;std::size_t available=0;const auto error=core.peek_transfer(available,reply);auto outcome=ip::outcome_of(error,reply);outcome.number=available;return outcome;
            });
        });
        if(!outcome)return std::nullopt;
        const auto value=checked(*outcome);
        if(read && !value.data.empty()){memory.check(GuestAddress{buffer},value.data.size(),Access::Write);memory.write(GuestAddress{buffer},value.data);}
        if(output)memory.store(GuestAddress{output},32,value.number==UINT64_MAX?0U:value.number);
        result=1;
    }
}else if(symbol=="GopherFindFirstFileA" || symbol=="GopherFindFirstFileW"){
    // GopherFindFirstFile(hConnect, lpszLocator, lpszSearchString, lpFindData, dwFlags, dwContext)：目錄或索引伺服器的選單。
    const auto outcome=await_task(object,arg(0),[&]{
        std::optional<ip::GopherLocator> locator;if(arg(1))locator=parse_locator(arg(1));
        auto settings=gopher_settings(locator?&*locator:nullptr);
        std::string request=locator?locator->selector:std::string{};
        if(locator && !(locator->type&(0x2U|0x80U)))throw HttpError{ip::error_gopher_locator_type};
        if(locator && (locator->type&0x80U)){if(!arg(2))throw HttpError{87};request+="\t"+wire(arg(2),narrow);}
        return gopher_request(std::move(settings),request+"\r\n");
    });
    if(!outcome)return std::nullopt;
    const auto value=checked(*outcome);auto menu=menu_lines(value.data);if(menu.empty())throw HttpError{18};
    store_gopher(arg(3),menu.front());
    auto find=std::make_shared<InternetProtocolState>();find->menu=std::move(menu);find->next=1;
    result=child(HttpHandle::Kind::GopherFind,arg(0),arg(5),std::move(find));
}else if(symbol=="GopherOpenFileA" || symbol=="GopherOpenFileW"){
    // GopherOpenFile(hConnect, lpszLocator, lpszView, dwFlags, dwContext)：只接受檔案類型；Gopher+ 項目以「+長度」標頭取資料。
    std::uint32_t type=0;
    const auto outcome=await_task(object,arg(0),[&]{
        const auto locator=parse_locator(arg(1));if(!(locator.type&ip::gopher_file_mask))throw HttpError{ip::error_gopher_not_file};
        std::string request=locator.selector;if(locator.type&ip::gopher_type_plus)request+="\t+"+wire(arg(2),narrow);
        auto settings=gopher_settings(&locator);object.protocol->operation=locator.type;
        return gopher_request(std::move(settings),request+"\r\n");
    });
    if(!outcome)return std::nullopt;
    type=static_cast<std::uint32_t>(std::exchange(object.protocol->operation,0));auto value=checked(*outcome);
    auto file=std::make_shared<InternetProtocolState>();
    if(type&ip::gopher_type_plus){auto body=ip::gopher_plus_body(value.data);if(!body)throw HttpError{ip::error_gopher_protocol};file->data=std::move(*body);}
    else file->data=(type&0x1U)?ip::gopher_text(value.data):std::move(value.data);
    file->size=file->data.size();
    result=child(HttpHandle::Kind::GopherFile,arg(0),arg(4),std::move(file));
}else if(symbol=="GopherGetAttributeA" || symbol=="GopherGetAttributeW"){
    // GopherGetAttribute(hConnect, lpszLocator, lpszAttributeName, lpBuffer, dwBufferLength, lpdwCharactersReturned, lpfnEnumerator, dwContext)；類別與屬性 ID 以 0xabcccc00 為基底。
    // 沒有列舉回呼時把屬性原文（類別列＋屬性列，CRLF 分隔）複製到 lpBuffer；有回呼時逐項以 GOPHER_ATTRIBUTE_TYPE 呼叫。
    const auto outcome=await_task(object,arg(0),[&]{
        const auto locator=parse_locator(arg(1));if(!(locator.type&ip::gopher_type_plus))throw HttpError{ip::error_gopher_not_plus};
        if(!arg(3) || !d(4))throw HttpError{87};
        return gopher_request(gopher_settings(&locator),locator.selector+"\t!\r\n");
    });
    if(!outcome)return std::nullopt;
    const auto value=checked(*outcome);const auto body=ip::gopher_plus_body(value.data);if(!body)throw HttpError{ip::error_gopher_protocol};
    auto blocks=ip::parse_gopher_attributes(*body);const auto name=arg(2)?wire(arg(2),narrow):std::string{};
    const auto fold=[](std::string text){for(auto& c:text)c=static_cast<char>(std::tolower(static_cast<unsigned char>(c)));return text;};
    const auto wanted=fold(name);
    std::vector<ip::GopherAttributeBlock> selected;
    for(auto& block:blocks){
        if(wanted.empty() || fold(block.category)==wanted){selected.push_back(block);continue;}
        if(wanted[0]=='+')continue;
        ip::GopherAttributeBlock matched{block.category,{}};
        for(const auto& line:block.lines){const auto colon=line.find(':');if(colon!=std::string::npos && fold(line.substr(0,colon))==wanted)matched.lines.push_back(line);}
        if(!matched.lines.empty())selected.push_back(std::move(matched));
    }
    if(selected.empty())throw HttpError{ip::error_gopher_attribute_not_found};
    if(!arg(6)){
        std::string listing;for(const auto& block:selected){if(wanted.empty() || wanted[0]=='+')listing+=block.category+":\r\n";for(const auto& line:block.lines)listing+=" "+line+"\r\n";}
        // lpBuffer 為 LPBYTE：dwBufferLength 以位元組計，lpdwCharactersReturned 以字元計（不含結尾）。
        const auto bytes=guest_text(listing,narrow);const unsigned width=narrow?1U:2U;const auto chars=bytes.size()/width;
        if(d(4)<bytes.size()){if(arg(5))memory.store(GuestAddress{arg(5)},32,bytes.size());throw HttpError{122};}
        memory.write(GuestAddress{arg(3)},bytes);if(arg(5))memory.store(GuestAddress{arg(5)},32,chars-1);result=1;
    }else{
        // GOPHER_ATTRIBUTE_TYPE：CategoryId、AttributeId 與 24 位元組的聯合；字串放在結構之後的 lpBuffer 內。
        struct Item {std::uint32_t category{},attribute{};std::vector<std::uint64_t> scalars;std::vector<std::string> strings;std::vector<int> layout;};
        // layout：每個欄位依序 0=字串指標、4=32 位元整數、8=FILETIME。
        std::vector<Item> items;
        const auto category_id=[&](std::string_view category){
            const auto lowered=fold(std::string(category));
            return lowered=="+info"?2U:lowered=="+admin"?3U:lowered=="+views"?4U:lowered=="+abstract"?5U:lowered=="+veronica"?6U:lowered=="+ask"?7U:8U;
        };
        for(const auto& block:selected){
            const auto category=category_id(block.category);
            if(category==5){Item item{category,22,{},{},{0,0}};std::string joined;for(const auto& line:block.lines)joined+=(joined.empty()?"":"\r\n")+line;item.strings={joined,""};items.push_back(std::move(item));continue;}
            for(const auto& line:block.lines){
                const auto colon=line.find(':');const auto key=fold(colon==std::string::npos?std::string{}:line.substr(0,colon));
                auto rest=colon==std::string::npos?line:line.substr(colon+1);while(!rest.empty() && rest.front()==' ')rest.erase(rest.begin());
                Item item;item.category=category;
                const auto integers=[&](std::size_t count){std::vector<std::uint64_t> values;std::size_t at=0;
                    for(std::size_t n=0;n<count;++n){while(at<rest.size() && !(rest[at]=='-' || (rest[at]>='0' && rest[at]<='9')))++at;
                        const bool negative=at<rest.size() && rest[at]=='-';if(negative)++at;std::int64_t value=0;while(at<rest.size() && rest[at]>='0' && rest[at]<='9')value=value*10+(rest[at++]-'0');
                        values.push_back(static_cast<std::uint32_t>(static_cast<std::int32_t>(negative?-value:value)));}
                    return values;};
                if(category==4){
                    // 「text/plain En_US: <10k>」：內容類型、語言與大小。
                    const auto space=key.find(' ');item.attribute=23;item.layout={0,0,4};
                    item.strings={colon==std::string::npos?line:line.substr(0,space==std::string::npos?colon:space),space==std::string::npos?std::string{}:line.substr(space+1,colon-space-1)};
                    std::uint64_t size=0;const auto open=rest.find('<');if(open!=std::string::npos){std::size_t at=open+1;while(at<rest.size() && rest[at]>='0' && rest[at]<='9')size=size*10+static_cast<std::uint64_t>(rest[at++]-'0');
                        if(at<rest.size() && (rest[at]=='k' || rest[at]=='K'))size*=1024;else if(at<rest.size() && (rest[at]=='m' || rest[at]=='M'))size*=1024*1024;}
                    item.scalars={std::min<std::uint64_t>(size,UINT32_MAX)};
                }else if(category==6 && key=="treewalk"){item.attribute=24;item.layout={4};item.scalars={fold(rest).starts_with("y")?1U:0U};}
                else if(category==7){item.attribute=25;item.layout={0,0};item.strings={colon==std::string::npos?std::string{}:line.substr(0,colon),rest};}
                else if(key=="admin"){item.attribute=10;item.layout={0,0};const auto open=rest.rfind('<'),close=rest.rfind('>');
                    item.strings={open==std::string::npos?rest:rest.substr(0,open),open!=std::string::npos && close!=std::string::npos && close>open?rest.substr(open+1,close-open-1):std::string{}};
                    while(!item.strings[0].empty() && item.strings[0].back()==' ')item.strings[0].pop_back();}
                else if(key=="mod-date"){
                    // 「Mod-Date: 說明 <YYYYMMDDhhmmss>」。
                    item.attribute=11;item.layout={8};const auto open=rest.rfind('<');std::uint64_t time=0;
                    if(open!=std::string::npos && open+15<=rest.size() && ip::all_digits(std::string_view(rest).substr(open+1,14))){const auto field=[&](std::size_t at,std::size_t length){return static_cast<int>(ip::number_value(std::string_view(rest).substr(open+1+at,length)));};
                        time=ip::file_time(field(0,4),field(4,2),field(6,2),field(8,2),field(10,2))+static_cast<std::uint64_t>(field(12,2))*10000000ULL;}
                    item.scalars={time};
                }
                else if(key=="ttl"){item.attribute=12;item.layout={4};item.scalars=integers(1);}
                else if(key=="score"){item.attribute=13;item.layout={4};item.scalars=integers(1);}
                else if(key=="score-range"){item.attribute=14;item.layout={4,4};item.scalars=integers(2);}
                else if(key=="geog"){item.attribute=18;item.layout={4,4,4,4,4,4};item.scalars=integers(6);}
                else if(key=="tz"){item.attribute=19;item.layout={4};item.scalars=integers(1);}
                else if(key=="site" || key=="org" || key=="loc" || key=="provider" || key=="version"){
                    item.attribute=key=="site"?15U:key=="org"?16U:key=="loc"?17U:key=="provider"?20U:21U;item.layout={0};item.strings={rest};
                }else{item.attribute=25;item.layout={0};item.strings={line};}
                items.push_back(std::move(item));
            }
        }
        const auto callback=arg(6),buffer=arg(3);const auto capacity=d(4);const bool wide=!narrow;
        return nested_continuation(state,memory,"Gopher 屬性列舉",[this,service,items=std::move(items),callback,buffer,capacity,wide,unit,pointer_bits](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);
            for(const auto& item:items){
                // 結構 32 位元組（x86 與 x64 相同），字串依序接在後面。
                std::vector<std::uint8_t> bytes(32);
                const auto put=[&](std::size_t at,std::uint64_t value,unsigned width){if(bytes.size()<at+width)bytes.resize(at+width);for(unsigned i=0;i<width;++i)bytes[at+i]=static_cast<std::uint8_t>(value>>(i*8));};
                put(0,0xabcccc00U+item.category,4);put(4,0xabcccc00U+item.attribute,4); // GOPHER_ATTRIBUTE_ID_BASE＋編號
                std::size_t field=8,scalar=0,string=0;
                std::vector<std::pair<std::size_t,std::size_t>> pointers; // {欄位位移, 字串位移}
                for(const auto kind:item.layout){
                    if(kind==0){field=(field+unit-1)/unit*unit;pointers.emplace_back(field,0);field+=unit;}
                    else if(kind==4){put(field,item.scalars[scalar++],4);field+=4;}
                    else{put(field,item.scalars[scalar++],8);field+=8;}
                }
                for(auto& [at,offset]:pointers){
                    offset=bytes.size();const auto text=wide?utf16_bytes(ansi_to_utf16_lossy(item.strings[string])):[&]{std::vector<std::uint8_t> raw(item.strings[string].begin(),item.strings[string].end());raw.push_back(0);return raw;}();
                    ++string;bytes.insert(bytes.end(),text.begin(),text.end());
                }
                if(bytes.size()>capacity){last_error_=122;call.return_to(s,0);co_return std::nullopt;}
                for(const auto& [at,offset]:pointers)put(at,buffer+offset,pointer_bits/8);
                m.write(GuestAddress{buffer},bytes);
                if(!static_cast<std::uint32_t>(co_await service_callback::call_value(callback,{buffer,0})))break;
            }
            last_error_=0;call.return_to(s,1);co_return std::nullopt;
        });
    }
}else throw HttpError{12018};
