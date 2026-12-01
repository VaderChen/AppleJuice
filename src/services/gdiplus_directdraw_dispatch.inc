const auto surface_operation=[&](std::uint64_t handle){
    return nested_continuation(state,memory,"GdipDirectDraw",[this,service,handle]
        (GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall call(s,m,service);
        const auto done=[&](std::uint32_t status){call.return_to(s,status);return std::optional<std::uint32_t>{};};
        const bool create=service.symbol=="GdipCreateBitmapFromDirectDrawSurface";
        const bool dispose=service.symbol=="GdipDisposeImage";
        const auto surface=create?call(0):gdiplus_->directdraw_sources.at(handle).surface;
        const auto bits=static_cast<std::uint8_t>(x86_?32:64);
        GuestScratch scratch(*this,m,s);
        DirectDrawPixels io{m,scratch,bits,surface};
        if(create){
            if(!call(1))co_return done(invalid_parameter);
            m.store(GuestAddress{call(1)},bits,0);
            if(!surface)co_return done(invalid_parameter);
            const auto addref=io.method(surface,1),release=io.method(surface,2);
            (void)io.method(surface,32);
            auto status=co_await io.lock();
            if(status!=ok)co_return done(status);
            GdiplusState::Bitmap image{};
            try{
                status=io.view(image);
                if(status==ok)status=co_await io.palette(image);
            }catch(const MemoryFault&){status=invalid_parameter;}
            catch(const std::invalid_argument&){status=invalid_parameter;}
            catch(const std::bad_alloc&){status=out_of_memory;}
            const auto unlocked=co_await io.unlock();
            if(status!=ok || unlocked!=ok)co_return done(status!=ok?status:unlocked);
            image.scan0=0;
            const auto id=allocate_heap(m,16);
            if(!id)co_return done(out_of_memory);
            (void)co_await service_callback::call(addref,{surface});
            try{
                gdiplus_->bitmaps.emplace(id,std::move(image));
                gdiplus_->directdraw_sources.emplace(id,GdiplusState::DirectDrawSource{surface});
                m.store(GuestAddress{call(1)},bits,id);
            }catch(const MemoryFault&){status=invalid_parameter;}
            catch(const std::bad_alloc&){status=out_of_memory;}
            if(status!=ok){
                gdiplus_->directdraw_sources.erase(id);gdiplus_->bitmaps.erase(id);
                (void)free_heap(m,id,s);
                (void)co_await service_callback::call(release,{surface});
            }
            co_return done(status);
        }

        const auto pinned=[&]{
            const auto& images=gdiplus_->image_graphics;
            return gdiplus_->bitmaps.at(handle).lock ||
                   std::ranges::any_of(images,[&](const auto& item){return item.second.bitmap==handle;});
        };
        if(dispose && pinned())co_return done(object_busy);
        auto binding=[&]() -> GdiplusState::DirectDrawSource& {return gdiplus_->directdraw_sources.at(handle);};
        binding().operation=service_callback::active->id;
        struct Reset {
            WindowsServices& self;std::uint64_t handle;
            ~Reset(){
                auto& sources=self.gdiplus_->directdraw_sources;
                if(const auto it=sources.find(handle);it!=sources.end())it->second.operation=0;
            }
        } reset{*this,handle};
        std::uint32_t status=ok;
        // 前一次 Unlock 失敗時，先重新歸還該次鎖。任何已交回的 scan0 都不可再被解參考。
        if(binding().locked && !gdiplus_->bitmaps.at(handle).scan0 && !pinned()){
            status=co_await io.unlock();
            if(status!=ok)co_return done(status);
            binding().locked=false;
        }
        if(!dispose && !gdiplus_->bitmaps.at(handle).owned && !binding().locked){
            status=co_await io.lock();
            if(status!=ok)co_return done(status);
            binding().locked=true;
            try{
                GdiplusState::Bitmap view{};
                status=io.view(view);
                auto& image=gdiplus_->bitmaps.at(handle);
                if(status==ok && (image.width!=view.width || image.height!=view.height || image.format!=view.format))status=wrong_state;
                if(status==ok && !binding().local_palette)status=co_await io.palette(view);
                if(status==ok){
                    auto& target=gdiplus_->bitmaps.at(handle);
                    target.scan0=view.scan0;target.stride=view.stride;
                    if(!binding().local_palette && gdiplus_pixel::indexed(view.format))target.palette=std::move(view.palette);
                }
            }catch(const MemoryFault&){status=invalid_parameter;}
            catch(const std::invalid_argument&){status=invalid_parameter;}
            catch(const std::bad_alloc&){status=out_of_memory;}
        }
        if(status==ok){
            // 以原 API 的 ABI 繼續執行，保留原 XMM 引數、Win32 堆疊及 IStream 等巢狀回呼。
            try{
                GuestCallback operation{s.rip.value,{}};
                for(unsigned i=0;i<service.arguments;++i)operation.arguments.push_back(call(i));
                operation.wide_arguments=service.wide_arguments;
                status=static_cast<std::uint32_t>(co_await service_callback::call_native(std::move(operation)));
            }catch(const MemoryFault&){status=invalid_parameter;}
            catch(const std::bad_alloc&){status=out_of_memory;}
        }
        if(dispose && status==ok){
            gdiplus_->directdraw_sources.erase(handle);
            (void)co_await service_callback::call(io.method(surface,2),{surface});
        }else{
            if(status==ok && service.symbol=="GdipSetImagePalette")binding().local_palette=true;
            if(binding().locked && !pinned()){
                auto& image=gdiplus_->bitmaps.at(handle);
                // 旋轉或格式轉換可另外配置像素。其後保留來源 COM 引用，但使用新的自有格式。
                if(!image.owned)image.scan0=0;
                const auto unlocked=co_await io.unlock();
                binding().locked=unlocked!=ok;
                if(status==ok)status=unlocked;
            }
        }
        co_return done(status);
    });
};
if(symbol=="GdipCreateBitmapFromDirectDrawSurface" ||
   ((!g.directdraw_sources.empty() || symbol=="GdipDisposeImage") &&
    service_callback::completed(this,threads_.current,"GdipDirectDraw",state)))return surface_operation(0);
if(!g.directdraw_sources.empty()){
    std::uint64_t image=0;
    if(symbol=="GdipDeleteGraphics"){
        if(const auto target=g.image_graphics.find(arg(0));target!=g.image_graphics.end())image=target->second.bitmap;
    }else if(symbol=="GdipBitmapCreateApplyEffect"){
        if(arg(0) && u32(1)==1)image=memory.load(GuestAddress{arg(0)},pointer_bits);
    }else if(symbol=="GdipInitializePalette"){
        if(u32(1)==1)image=arg(4);
    }else if(symbol.starts_with("GdipCloneBitmapArea"))image=arg(5);
    else if(symbol.starts_with("GdipDrawImage") || symbol=="GdipSaveAddImage")image=arg(1);
    else if(symbol.starts_with("GdipBitmap") || symbol.starts_with("GdipCreateTexture") ||
            symbol.starts_with("GdipSave") || symbol=="GdipImageRotateFlip" || symbol=="GdipGetImageThumbnail" ||
            symbol=="GdipGetImagePalette" || symbol=="GdipGetImagePaletteSize" || symbol=="GdipSetImagePalette" ||
            symbol=="GdipGetImageGraphicsContext" || symbol=="GdipCreateHBITMAPFromBitmap" || symbol=="GdipCreateHICONFromBitmap" ||
            symbol=="GdipCreateCachedBitmap" || symbol=="GdipCloneImage" || symbol=="GdipDisposeImage")image=arg(0);
    if(const auto found=g.directdraw_sources.find(image);found!=g.directdraw_sources.end()){
        if(!found->second.operation)return surface_operation(image);
        const auto& frames=runtime_.callbacks;
        if(frames.empty() || frames.back().continuation!=Continuation::NestedResult ||
           frames.back().value!=found->second.operation ||
           frames.back().callbacks.at(frames.back().index).target!=state.rip.value)return finish(object_busy);
    }
}
