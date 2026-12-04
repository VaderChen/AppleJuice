namespace {
constexpr std::uint32_t hh_display_topic=0,hh_display_toc=1,hh_display_index=2,hh_get_win_handle=6,
    hh_help_context=0xf,hh_close_all=0x12;
// 隨著視窗物件一併回收的程式內視窗識別，區分相同文件的不同視窗類型。
constexpr std::array<std::uint8_t,20> html_help_identity{
    0xa8,0x8f,0xb0,0x41,0x9a,0xb4,0x4a,0x4d,0x95,0xce,0x71,0x67,0x7f,0xd8,0xa4,0xdc,2,0,0,0};

std::string_view html_help_member(std::string_view topic) {
    return topic.substr(0,topic.find_first_of("?#"));
}

std::vector<std::uint8_t> html_help_key(std::string file,std::u16string_view window_type) {
    file.push_back('\0');
    file += utf16_to_utf8(window_type);
    std::ranges::transform(file,file.begin(),[](unsigned char byte){return chm::CaseLess::fold(byte);});
    return {file.begin(),file.end()};
}
}

std::optional<std::uint32_t> WindowsServices::invoke_htmlhelp(GuestState& state,GuestMemory& memory,
                                                             const WindowsServiceDescriptor& service) {
    const WindowsCall arg(state,memory,service);
    const auto done=[&](std::uint64_t handle,std::uint32_t error=0){
        if(error)last_error_=error;
        arg.return_to(state,handle);
        return std::optional<std::uint32_t>{};
    };
    if(!runtime_.network.external_io)
        throw HostCallFault("比較模式不允許 HTML Help 原生視窗 I/O");
    const auto command=static_cast<std::uint32_t>(arg(2));
    if(command==hh_close_all){
        if(arg(0) || arg(1) || arg(3))return done(0,87);
        std::vector<GuestCallback> windows;
        for(const auto& [handle,window]:gui_.windows)
            if(window.shell_properties.contains(html_help_identity) && !window.destroying)
                windows.push_back({resolve("user32.dll","SendMessageW").value,{handle,0x10,0,0}});
        if(windows.empty())return done(0);
        start_callbacks(state,memory,std::move(windows),Continuation::Return,0);
        return std::nullopt;
    }
    if(command!=hh_display_topic && command!=hh_display_toc && command!=hh_display_index &&
       command!=hh_help_context && command!=hh_get_win_handle)
        return done(0,50);
    const auto owner=arg(0)==gui_.desktop?0:arg(0);
    if(owner && !gui_.windows.contains(owner))return done(0,1400);
    try{
        const auto string=[&](std::uint64_t ptr){
            if(!ptr)return std::u16string{};
            return service.symbol=="HtmlHelpW"?read_utf16(memory,GuestAddress{ptr},32768)
                                             :ansi_to_utf16(read_ansi(memory,ptr,32768));
        };
        auto file=string(arg(1));
        std::u16string topic,window_type;
        if(const auto type=file.find(u'>');type!=file.npos){
            window_type=file.substr(type+1);
            file.resize(type);
        }
        if(command==hh_get_win_handle && arg(3))
            window_type=string(arg(3));
        if(file.starts_with(u"ms-its:"))file.erase(0,7);
        if(file.starts_with(u"mk:@MSITStore:"))file.erase(0,14);
        if(const auto member=file.find(u"::");member!=file.npos){
            topic=file.substr(member+2);
            file.resize(member);
        }
        if(file.empty())return done(0,87);
        if(command==hh_display_topic && topic.empty() && arg(3))
            topic=string(arg(3));
        std::vector<std::u16string> paths{normalized_windows_path(file,runtime_.current_directory)};
        if(file.find_first_of(u"\\/:")==file.npos && !runtime_.application_directory.empty())
            paths.push_back(normalized_windows_path(file,runtime_.application_directory));
        OpenHostFile source;
        for(const auto& path:paths){
            source=filesystem_.open_reader(utf16_to_utf8(path),runtime_.application_source,utf16_to_utf8(runtime_.application_directory));
            if(!source.error)break;
        }
        if(source.error)return done(0,source.error);
        const auto key=html_help_key(source.key,window_type);
        auto existing=std::ranges::find_if(gui_.windows,[&](const auto& entry){
            const auto& window=entry.second;
            const auto identity=window.shell_properties.find(html_help_identity);
            return !window.destroying && identity!=window.shell_properties.end() && identity->second.payload==key;
        });
        if(command==hh_get_win_handle)
            return done(existing==gui_.windows.end()?0:existing->first);
        if(source.metadata.size>UINT64_C(256)*1024*1024)return done(0,8);
        std::vector<std::uint8_t> bytes(static_cast<std::size_t>(source.metadata.size));
        const auto read=source.file->read(bytes,0);
        if(read.error)return done(0,read.error);
        if(read.bytes!=bytes.size())return done(0,13);
        auto archive=std::make_shared<const chm::Archive>(std::move(bytes));
        NativeHelpRequest request;
        request.command=command;
        request.html=archive;
        if(command==hh_help_context){
            const auto mapped=archive->context(static_cast<std::uint32_t>(arg(3)));
            if(!mapped)return done(0,2);
            request.topic=*mapped;
        }else{
            request.topic=topic.empty()?archive->topic():utf16_to_utf8(topic);
            if(command==hh_display_index)request.keyword=string(arg(3));
        }
        if(request.topic.empty() || !archive->contains(html_help_member(request.topic)))return done(0,2);
        if(command==hh_display_toc && archive->contents().empty())return done(0,2);
        if(command==hh_display_index && archive->index().empty())return done(0,2);
        if(!native_gui_)return done(0,50);
        const bool fresh=existing==gui_.windows.end();
        const auto handle=fresh?allocate_gui_window():existing->first;
        try{
            if(fresh){
                GuiWindow window;
                window.owner=owner;
                window.thread=threads_.current;
                window.dpi_context=effective_dpi_context();
                window.class_name=u"HH Parent";
                window.title=utf8_to_utf16(archive->title().empty()?source.key:archive->title());
                window.procedure=resolve("user32.dll","DefWindowProcW").value;
                window.builtin=true;
                window.style=0x00cf0000U;
                window.width=840;
                window.height=620;
                window.shell_properties.emplace(html_help_identity,GuiStoredVariant{65,{},key});
                gui_.windows.emplace(handle,std::move(window));
                gui_.z_order.insert(gui_.z_order.begin(),handle);
                native_gui_->create(handle,gui_.windows.at(handle));
            }
            request.owner=handle;
            const auto error=native_gui_->help(request);
            if(error){
                if(fresh)erase_window(handle);
                return done(0,error);
            }
            auto& window=gui_.windows.at(handle);
            window.visible=true;
            window.style|=0x10000000U;
            show_native_window(handle,true);
            publish_gui_window(handle);
            return done(handle);
        }catch(...){
            if(fresh && gui_.windows.contains(handle))erase_window(handle);
            throw;
        }
    }catch(const MemoryFault&){return done(0,998);}
     catch(const std::invalid_argument&){return done(0,13);}
     catch(const std::bad_alloc&){return done(0,8);}
}
