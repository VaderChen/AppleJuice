        const auto open_video=[&](std::u16string requested,bool quartz){
            std::u16string path;
            try{path=normalized_windows_path(std::move(requested),runtime_.current_directory);}
            catch(const std::invalid_argument&){throw mci::Error(mci::file_missing);}
            const auto utf8=utf16_to_utf8(path);
            const auto file=filesystem_.information(utf8);
            if(file.error)throw mci::Error(file_error(file.error));
            std::unique_ptr<VideoPreview> clip;
            try{
                if(quartz){
                    const auto source=filesystem_.open_reader(utf8);
                    if(source.error)throw mci::Error(file_error(source.error));
                    clip=Mp4Preview::open(source);
                    if(!clip)clip=MpegPreview::open(source);
                }
                if(!clip)clip=AviPreviewClip::open(filesystem_,utf8,true);
            }
            catch(const mci::Error&){throw;}
            catch(const std::length_error&){throw mci::Error(mci::memory);}
            catch(const std::bad_alloc&){throw;}
            catch(const std::exception& error){
                if(quartz && std::getenv("X64ARM_TRACE_MCI_VIDEO"))std::fprintf(stderr,"[mci-video] open: %s\n",error.what());
                throw mci::Error(mci::invalid_file);
            }
            if(!clip)throw mci::Error(mci::invalid_file);
            auto media=std::make_shared<mci::AviDevice>(std::move(clip));
            media->quartz=quartz;
            if(quartz)media->format=0;
            media->file=std::move(path);
            return media;
        };
        if(!wave_installable && !sequencer_installable && command==mci::open && (flags&mci::open_element) && !(flags&mci::open_element_id)){
            block(4*p+4);
            const auto requested=string(field(2*p+4,p));
            const auto type=flags&0x2000U?field(p+4,p):0;
            const auto type_name=(flags&0x2000U) && !(flags&0x1000U)?fold(string(type)):std::u16string{};
            const auto lower=fold(requested);
            // Windows 的 [MCI Extensions] 預設對應到 MPEGVideo 的副檔名（含 Windows Media 的 ASF 系列）。
            constexpr std::u16string_view quartz_extensions[]{u".mp4",u".m4v",u".mov",u".m4a",u".mpg",u".mpeg",u".m1v",u".m2v",u".vob",u".mp3",
                u".mp2",u".mpa",u".mpe",u".mpv2",u".wmv",u".wma",u".wm",u".asf",u".asx",u".wax",u".wmx",u".wvx"};
            const bool quartz_extension=std::any_of(std::begin(quartz_extensions),std::end(quartz_extensions),
                [&](std::u16string_view extension){return lower.ends_with(extension);});
            const bool quartz=quartz_installable || (!avi_installable &&
                (type_name==u"mpegvideo" || (quartz_extension && type_name!=u"avivideo")));
            const bool video=video_installable || (flags&0x2000U?
                (flags&0x1000U?type==mci::avi_device:(type_name==u"avivideo" || type_name==u"digitalvideo" || type_name==u"mpegvideo")):
                quartz_extension || lower.ends_with(u".avi"));
            if(video){
                check_flags(0x3700|mci::video_open_style|mci::video_open_parent|mci::video_open_nostatic);
                auto media=open_video(requested,quartz);
                // MCI_DGV_OPEN_PARMS：dwStyle 在 lpstrAlias 之後、hWndParent 之前（pack(1)，MCIDEVICEID 後無對齊填補）。
                if(flags&mci::video_open_style)media->style=static_cast<std::uint32_t>(field(4*p+4,4));
                media->creator=threads_.current;
                media->shareable=(flags&0x100U)!=0;
                if(flags&mci::video_open_parent){
                    const auto parent=field(4*p+8,p);
                    if(!parent || !gui_.windows.contains(parent))throw mci::Error(mci::bad_constant);
                    media->parent=parent;
                }
                if(flags&0x400U){
                    media->alias=string(field(3*p+4,p));
                    if(media->alias.empty())throw mci::Error(mci::missing_parameter);
                    if(find_device(bridge,media->alias))throw mci::Error(mci::duplicate_alias);
                }
                for(const auto& [other,item]:bridge.videos){
                    (void)other;
                    if(fold(item->file)==fold(media->file) && (!item->shareable || !media->shareable))throw mci::Error(265);
                }
                memory.check(GuestAddress{parameters+p},4,Access::Write);
                const auto created=video_installable?id:bridge.allocate_device();
                // 每個影片都有自己的呈現代號：播放中由 poll_mci 依時間自動繪到顯示視窗（經 winmm 開啟的 AVI 也是）。
                media->presentation=bridge.next_presentation++;
                const bool visual=media->clip->visual();
                bridge.videos.emplace(created,std::move(media));
                memory.store(GuestAddress{parameters+p},32,created);
                if(visual)return open_video_window(created);
                if(flags&mci::notify)notify_mci(created,callback,1);
                return finish(0);
            }
        }
        // 只以裝置型別開啟（不帶元素）：複合裝置可先開驅動供 MCI_GETDEVCAPS／MCI_INFO 查詢與確認驅動存在，
        // 沒有載入片段（長度 0、無畫面），之後的播放立即完成。遊戲常以「open avivideo」探測影片驅動。
        if(!wave_installable && !sequencer_installable && command==mci::open && (flags&0x2000U) && !(flags&mci::open_element)){
            block(4*p+4);
            const auto type=field(p+4,p);
            const auto type_name=(flags&0x1000U)?std::u16string{}:fold(string(type));
            const bool video=video_installable || ((flags&0x1000U)?type==mci::avi_device:(type_name==u"avivideo" || type_name==u"digitalvideo" || type_name==u"mpegvideo"));
            if(video){
                check_flags(0x3700|mci::video_open_style|mci::video_open_parent|mci::video_open_nostatic);
                auto media=std::make_shared<mci::AviDevice>(std::make_unique<EmptyVideoPreview>());
                media->quartz=quartz_installable || type_name==u"mpegvideo";
                media->creator=threads_.current;
                media->shareable=(flags&0x100U)!=0;
                if(flags&mci::video_open_style)media->style=static_cast<std::uint32_t>(field(4*p+4,4));
                if(flags&mci::video_open_parent){
                    const auto parent=field(4*p+8,p);
                    if(!parent || !gui_.windows.contains(parent))throw mci::Error(mci::bad_constant);
                    media->parent=parent;
                }
                if(flags&0x400U){
                    media->alias=string(field(3*p+4,p));
                    if(media->alias.empty())throw mci::Error(mci::missing_parameter);
                    if(find_device(bridge,media->alias))throw mci::Error(mci::duplicate_alias);
                }
                memory.check(GuestAddress{parameters+p},4,Access::Write);
                const auto created=video_installable?id:bridge.allocate_device();
                bridge.videos.emplace(created,std::move(media));
                memory.store(GuestAddress{parameters+p},32,created);
                if(flags&mci::notify)notify_mci(created,callback,1);
                return finish(0);
            }
        }
        if(command!=mci::sysinfo){
            const auto entry=bridge.videos.find(id);
            if(entry!=bridge.videos.end()){
                auto& video=*entry->second;
                const auto now=runtime_.clock_ticks;
                const auto succeeded=[&]{
                    if(flags&mci::notify)notify_mci(id,callback,1);
                    return finish(0);
                };
                if(command==mci::close || command==mci::stop){
                    check_flags(0);
                    complete_mci_transport(id,4);
                    if(command==mci::stop)return succeeded();
                    const auto window=video.own_window;
                    bridge.videos.erase(entry);
                    return window?close_video_windows({window}):succeeded();
                }
                if(command==mci::play){
                    // MCI_MCIAVI_PLAY_WINDOW（0x01000000）：在顯示視窗播放，即預設行為。全螢幕（0x02000000）與 2 倍全螢幕（0x04000000）
                    // 需要暫時的全螢幕播放視窗，尚未提供，維持「不支援」。
                    if(flags&0x06000000U)throw mci::Error(mci::unsupported);
                    check_flags(mci::from|mci::to|mci::video_reverse|mci::video_repeat|0x01000000U);
                    const auto backwards=bool(flags&mci::video_reverse);
                    const auto first=flags&mci::from?video.from_time(static_cast<std::uint32_t>(field(p))):
                        backwards?0:video.current(now);
                    const auto last=flags&mci::to?video.from_time(static_cast<std::uint32_t>(field(p+4))):
                        backwards?std::min(video.length(),video.current(now)+1):video.length();
                    if(first>last || last>video.length())throw mci::Error(mci::out_of_range);
                    if(video.audible() && !output_available())throw mci::Error(mci::hardware);
                    if(video.own_window && video.window==video.own_window && !video.showing)
                        if(const auto display=gui_.windows.find(video.own_window);display!=gui_.windows.end() && !display->second.visible)
                            return show_and_repeat(entry->second,(display->second.style&0xc0000000U)==0x40000000U);
                    complete_mci_transport(id,4);
                    video.play(first,last,backwards,flags&mci::video_repeat,now);
                    if(std::getenv("X64ARM_TRACE_MCI"))std::fprintf(stderr,"[mci-video] play id=%u first=%llu last=%llu length=%llu mode=%d audible=%d window=0x%llx\n",id,
                        static_cast<unsigned long long>(first),static_cast<unsigned long long>(last),static_cast<unsigned long long>(video.length()),static_cast<int>(video.mode),video.audible()?1:0,static_cast<unsigned long long>(video.window));
                    if(video.mode==mci::Mode::Stopped)return succeeded();
                    video.notify_window=callback;
                    if(flags&mci::wait)return wait_transport(video.waiters);
                    return finish(0);
                }
                if(command==mci::pause || command==mci::resume){
                    check_flags(0);
                    if(command==mci::pause && video.mode==mci::Mode::Playing)video.pause(now);
                    else if(command==mci::resume && video.mode==mci::Mode::Paused)video.resume(now);
                    else throw mci::Error(mci::not_ready);
                    return succeeded();
                }
                if(command==mci::seek || command==mci::video_step){
                    const auto stepping=command==mci::video_step;
                    check_flags(stepping?0x30000U:mci::to|0x300U);
                    std::uint64_t position=0;
                    if(stepping){
                        const auto count=(flags&0x20000U)?field(p):1;
                        const auto current=video.current(now);
                        position=(flags&0x10000U)?current-std::min(current,count):std::min(video.length(),current+count);
                    }else{
                        const auto choices=flags&(mci::to|0x300U);
                        if(!choices || (choices&(choices-1)))throw mci::Error(mci::conflicting_flags);
                        position=flags&0x100U?0:flags&0x200U?video.length():
                            video.from_time(static_cast<std::uint32_t>(field(p)));
                    }
                    if(position>video.length())throw mci::Error(mci::out_of_range);
                    complete_mci_transport(id,4);
                    video.position=position;
                    return succeeded();
                }
                if(command==mci::status || command==mci::getcaps){
                    const bool status=command==mci::status;
                    check_flags((status?0xc00310U:0x100U)|mci::test_flag);
                    if(!(flags&0x100U))throw mci::Error(mci::missing_parameter);
                    const auto item=field(status?2*p:p+4);
                    if(status && (flags&0x10U) && field(2*p+4)!=1)throw mci::Error(mci::out_of_range);
                    if(flags&mci::test_flag)return finish(0);
                    std::uint64_t result=0;
                    if(status){
                        switch(item){
                        case 1: result=video.as_time(video.length());break;
                        case 2: result=video.as_time(flags&0x200U?0:video.current(now));break;
                        case 3:case 5:case 7:case 8:result=1;break;
                        case 4: result=video.status_mode();break;
                        case 6: result=video.format;break;
                        case 0x4001: result=video.window;break;
                        case 0x4003: result=video.speed;break;
                        case 0x4014: result=video.audible();break;
                        case 0x4019: result=(video.left+video.right)/2;break;
                        default:throw mci::Error(mci::unsupported);
                        }
                    }else{
                        switch(item){
                        case 1:case 7:case 9:break;
                        case 2: result=video.audible();break;
                        case 3: result=video.clip->visual();break;
                        case 5:case 6:case 8: result=1;break;
                        case 4: result=mci::avi_device;break;
                        default:throw mci::Error(mci::unsupported);
                        }
                    }
                    bool resource=false;
                    if(installable){
                        const auto value=static_cast<unsigned>(result);
                        if(!status || item==5 || item==7){
                            result=!status && item==4?mci::resource(value,value):mci::boolean_resource(value!=0);
                            resource=true;
                        }else if(item==4 || item==6){
                            result=mci::resource(value,item==6?value+533:value);
                            resource=true;
                        }
                    }
                    memory.store(GuestAddress{parameters+p},static_cast<std::uint8_t>(status?bits:32),result);
                    if(resource){
                        if(flags&mci::notify)notify_mci(id,callback,1);
                        return finish(mci::resource_returned);
                    }
                    return succeeded();
                }
                if(command==mci::info){
                    check_flags(0x300U);
                    const auto item=flags&0x300U;
                    if(item!=0x100U && item!=0x200U)throw mci::Error(mci::conflicting_flags);
                    write_string(field(p,p),static_cast<std::uint32_t>(field(2*p)),
                                 item==0x100U?std::u16string_view(video.quartz?u"MPEG digital video":u"AVI digital video"):std::u16string_view(video.file));
                    return succeeded();
                }
                if(command==mci::load){
                    check_flags(0x100U);
                    if(!(flags&0x100U))throw mci::Error(mci::missing_parameter);
                    auto replacement=open_video(string(field(p,p)),video.quartz);
                    for(const auto& [other,item]:bridge.videos)
                        if(other!=id && fold(item->file)==fold(replacement->file) && (!item->shareable || !video.shareable))
                            throw mci::Error(265);
                    static_cast<mci::DeviceControl&>(*replacement)=video;
                    replacement->window=video.window;
                    replacement->own_window=video.own_window;
                    replacement->parent=video.parent;
                    replacement->style=video.style;
                    replacement->alias=video.alias;
                    replacement->shareable=video.shareable;
                    replacement->format=video.format;
                    replacement->speed=video.speed;
                    replacement->left=video.left;
                    replacement->right=video.right;
                    replacement->fixed_target=video.fixed_target;
                    if(video.fixed_target)replacement->target=video.target;
                    if(video.presentation)replacement->presentation=bridge.next_presentation++;
                    complete_mci_transport(id,4);
                    entry->second=std::move(replacement);
                    if(entry->second->clip->visual() && !entry->second->own_window){
                        // 開啟時沒有影片，載入後才建立預設視窗；已改用應用程式視窗者維持不變。
                        const auto selected=entry->second->window;
                        return window_steps(id,[id,video=entry->second,selected,create_video_window](const auto& api,GuestMemory& m,GuestScratch& scratch)
                            ->service_callback::Task<std::uint32_t>{
                            const auto error=co_await create_video_window(api,m,scratch,id,video);
                            if(!error && selected)video->window=selected;
                            co_return error;
                        });
                    }
                    return succeeded();
                }
                if(command==mci::cue){
                    check_flags(0x70000U);
                    if(flags&0x10000U)throw mci::Error(mci::unsupported);
                    const auto frame=static_cast<std::size_t>(std::min(video.current(now),video.length()-1));
                    try{if(video.clip->visual() && !video.clip->at(frame))throw mci::Error(mci::invalid_file);}
                    catch(const std::runtime_error&){throw mci::Error(mci::invalid_file);}
                    return succeeded();
                }
                if(command==mci::set){
                    check_flags(0x20400U);
                    const auto format=(flags&0x400U)?field(p):video.format;
                    const auto speed=(flags&0x20000U)?field(p+12):video.speed;
                    if(format && format!=mci::time_frames)throw mci::Error(mci::bad_time);
                    if(!speed || speed>10000)throw mci::Error(mci::out_of_range);
                    if(speed!=video.speed){
                        video.position=video.current(now);
                        video.anchor=now;
                        video.speed=static_cast<unsigned>(speed);
                        if(video.wave.buffer){
                            std::lock_guard lock(video.wave.buffer->mutex);
                            video.wave.buffer->frequency=std::max(1U,video.wave.format.rate*video.speed/1000U);
                        }
                    }
                    video.format=static_cast<unsigned>(format);
                    return succeeded();
                }
                if(command==mci::video_set_audio){
                    check_flags(0x1e00000U);
                    if((flags&0x1800000U)!=0x1800000U || field(p)!=0x4002)throw mci::Error(mci::unsupported);
                    const auto value=field(p+4);
                    if(value>1000)throw mci::Error(mci::out_of_range);
                    const auto channels=flags&0x600000U;
                    if(!channels || (channels&0x200000U))video.left=static_cast<unsigned>(value);
                    if(!channels || (channels&0x400000U))video.right=static_cast<unsigned>(value);
                    if(video.wave.buffer){
                        std::lock_guard lock(video.wave.buffer->mutex);
                        video.wave.buffer->left=static_cast<float>(video.left)/1000.F;
                        video.wave.buffer->right=static_cast<float>(video.right)/1000.F;
                    }
                    return succeeded();
                }
                if(command==mci::video_window){
                    // MCI_DGV_WINDOW_PARMS：dwCallback、hWnd、nCmdShow（UINT）、lpstrText；旗標 HWND 0x10000、STATE 0x40000、TEXT 0x80000。
                    check_flags(0xd0000U);
                    if(!(flags&0xd0000U))throw mci::Error(mci::missing_parameter);
                    std::uint64_t target=video.window,concealed=0;
                    std::optional<std::uint32_t> show;
                    std::optional<std::u16string> caption;
                    if(flags&0x10000U){ // MCI_DGV_WINDOW_DEFAULT（0）換回開檔時建立的視窗
                        const auto hwnd=field(p,p);
                        if(hwnd && !gui_.windows.contains(hwnd))throw mci::Error(mci::bad_constant);
                        target=hwnd?hwnd:video.own_window;
                        const auto own=gui_.windows.find(video.own_window);
                        if(own!=gui_.windows.end()){
                            if(target!=video.own_window && own->second.visible)concealed=video.own_window;
                            if(target==video.own_window && !own->second.visible && video.mode!=mci::Mode::Stopped)show=8;
                        }
                    }
                    if(flags&0x40000U){
                        show=static_cast<std::uint32_t>(field(2*p,4));
                        if(*show>11)throw mci::Error(mci::bad_constant);
                    }
                    if(flags&0x80000U)caption=string(field(2*p+4,p));
                    if((show || caption) && !gui_.windows.contains(target))throw mci::Error(mci::no_window);
                    video.window=target;
                    video.presented_frame=UINT64_MAX;
                    if(!concealed && !show && !caption)return succeeded();
                    return window_steps(id,[target,concealed,show,caption](const auto& api,GuestMemory&,GuestScratch& scratch)->service_callback::Task<std::uint32_t>{
                        if(concealed)(void)co_await api("user32.dll","ShowWindow",{concealed,0});
                        if(caption){
                            const auto text=scratch.text(*caption);
                            if(!text)co_return mci::memory;
                            (void)co_await api("user32.dll","SetWindowTextW",{target,text});
                        }
                        if(show)(void)co_await api("user32.dll","ShowWindow",{target,*show});
                        co_return 0U;
                    });
                }
                if(command==mci::video_put || command==mci::video_where){
                    const bool putting=command==mci::video_put;
                    check_flags(mci::video_rect|mci::video_source|mci::video_destination|mci::video_frame|mci::video_input|mci::video_display|mci::video_client);
                    const auto choice=flags&(mci::video_source|mci::video_destination|mci::video_frame|mci::video_input|mci::video_display);
                    if(!choice || (choice&(choice-1)))throw mci::Error(mci::conflicting_flags);
                    if(choice&(mci::video_frame|mci::video_input))throw mci::Error(mci::unsupported);
                    const bool display=choice==mci::video_display,source=choice==mci::video_source;
                    const auto found=gui_.windows.find(video.window);
                    if(display && found==gui_.windows.end())throw mci::Error(mci::no_window);
                    const GuiRect picture{0,0,static_cast<std::int32_t>(video.clip->width()),static_cast<std::int32_t>(video.clip->height())};
                    const auto client=found==gui_.windows.end()?picture:
                        GuiRect{0,0,static_cast<std::int32_t>(found->second.width),static_cast<std::int32_t>(found->second.height)};
                    if(putting){
                        const bool client_area=(flags&mci::video_client)!=0,given=(flags&mci::video_rect)!=0;
                        if(client_area && !display)throw mci::Error(mci::conflicting_flags);
                        GuiRect requested{};
                        if(given){
                            for(unsigned i=0;i<4;++i)requested[i]=static_cast<std::int32_t>(field(p+4*i));
                            for(const unsigned i:{0U,1U}){
                                const auto edge=std::int64_t{requested[i]}+requested[i+2];
                                if(requested[i+2]<(display?0:1) || edge>INT32_MAX)throw mci::Error(mci::out_of_range);
                                requested[i+2]=static_cast<std::int32_t>(edge);
                            }
                        }
                        video.presented_frame=UINT64_MAX;
                        if(display){
                            // 沒有矩形時恢復影片大小並顯示；寬高皆為 0 時只移動。CLIENT 指定的是客戶區，換算成外框後再套用。
                            const auto target=video.window;
                            const auto style=found->second.style;
                            return window_steps(id,[target,style,given,client_area,requested,picture](const auto& api,GuestMemory& m,GuestScratch& scratch)
                                ->service_callback::Task<std::uint32_t>{
                                const auto block=scratch.allocate(16);
                                if(!block)co_return mci::memory;
                                auto rect=given?requested:picture;
                                const bool fixed_size=rect[0]==rect[2] && rect[1]==rect[3];
                                if(client_area || !given){
                                    for(unsigned i=0;i<4;++i)m.store(GuestAddress{block+4*i},32,static_cast<std::uint32_t>(rect[i]));
                                    (void)co_await api("user32.dll","AdjustWindowRect",{block,style,0});
                                    for(unsigned i=0;i<4;++i)rect[i]=static_cast<std::int32_t>(m.load(GuestAddress{block+4*i},32));
                                }
                                const std::uint64_t options=0x14U|(given?0U:0x42U)|(fixed_size?1U:0U); // NOZORDER、NOACTIVATE；SHOWWINDOW、NOMOVE；NOSIZE
                                const auto moved=co_await api("user32.dll","SetWindowPos",{target,0,static_cast<std::uint32_t>(rect[0]),static_cast<std::uint32_t>(rect[1]),
                                    static_cast<std::uint32_t>(rect[2]-rect[0]),static_cast<std::uint32_t>(rect[3]-rect[1]),options});
                                co_return moved?0U:mci::no_window;
                            });
                        }
                        if(source && given && (requested[0]<0 || requested[1]<0 || requested[2]>picture[2] || requested[3]>picture[3]))
                            throw mci::Error(mci::out_of_range);
                        if(source)video.source=given?requested:picture;
                        else{
                            video.target=given?requested:picture;
                            video.fixed_target=given;
                        }
                        return succeeded();
                    }
                    const bool maximum=(flags&mci::video_where_max)!=0;
                    memory.check(GuestAddress{parameters+p},16,Access::Write);
                    const auto output=GuestAddress{parameters+p};
                    if(display){
                        const auto target=video.window,parent=(found->second.style&0x40000000U)?found->second.parent:0;
                        return window_steps(id,[target,parent,output,maximum](const auto& api,GuestMemory& m,GuestScratch& scratch)->service_callback::Task<std::uint32_t>{
                            const auto block=scratch.allocate(16);
                            if(!block)co_return mci::memory;
                            m.fill(GuestAddress{block},0,16);
                            if(maximum){
                                for(const unsigned i:{0U,1U})m.store(GuestAddress{block+8+4*i},32,co_await api("user32.dll","GetSystemMetrics",{i}));
                            }else{
                                if(!(co_await api("user32.dll","GetWindowRect",{target,block})))co_return mci::no_window;
                                if(parent)(void)co_await api("user32.dll","MapWindowPoints",{0,parent,block,2});
                            }
                            for(unsigned i=0;i<4;++i){
                                const auto value=static_cast<std::uint32_t>(m.load(GuestAddress{block+4*i},32));
                                const auto origin=i<2?0U:static_cast<std::uint32_t>(m.load(GuestAddress{block+4*(i-2)},32));
                                m.store(GuestAddress{output.value+4*i},32,value-origin);
                            }
                            co_return 0U;
                        });
                    }
                    const auto rect=maximum?(source?picture:client):source?video.source:video.fixed_target?video.target:client;
                    for(unsigned i=0;i<4;++i)
                        memory.store(GuestAddress{output.value+4*i},32,static_cast<std::uint32_t>(i<2?rect[i]:rect[i]-rect[i-2]));
                    return succeeded();
                }
                if(command==mci::video_update){
                    check_flags(0x30000U);
                    std::uint64_t dc=flags&0x20000U?field(p+16,p):0;
                    const auto target=gui_.windows.find(video.window);
                    if(!dc && target!=gui_.windows.end()){
                        dc=video.window+0x10000000U;
                        gui_.contexts.try_emplace(dc);
                    }
                    auto rect=video.target;
                    if(flags&0x10000U)
                        for(unsigned i=0;i<4;++i)rect[i]=static_cast<std::int32_t>(field(p+i*4));
                    else if(!(flags&0x20000U) && !video.fixed_target && target!=gui_.windows.end())
                        rect={0,0,static_cast<std::int32_t>(target->second.width),static_cast<std::int32_t>(target->second.height)};
                    const auto frame=std::min(video.current(now),video.length()-1);
                    if(const auto error=paint_video(video,dc,rect,frame))throw mci::Error(error);
                    return succeeded();
                }
                throw mci::Error(mci::unrecognized);
            }
        }
