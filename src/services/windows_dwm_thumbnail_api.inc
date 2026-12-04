        else if (symbol == "DwmRegisterThumbnail" || symbol == "DwmUpdateThumbnailProperties" ||
                 symbol == "DwmUnregisterThumbnail" || symbol == "DwmQueryThumbnailSourceSize" ||
                 symbol == "DwmSetIconicThumbnail" || symbol == "DwmSetIconicLivePreviewBitmap" ||
                 symbol == "DwmInvalidateIconicBitmaps" ||
                 (symbol == "DwmSetWindowAttribute" && (d(1)==7 || d(1)==10 || d(1)==11))) {
#include "windows_dwm_thumbnail_render.inc"
            constexpr std::uint32_t invalid = 0x80070057U;
            result = [&]() -> std::uint32_t {
              try {
                if(symbol=="DwmSetWindowAttribute" || symbol=="DwmSetIconicThumbnail" ||
                   symbol=="DwmSetIconicLivePreviewBitmap" || symbol=="DwmInvalidateIconicBitmaps"){
                    const auto window=gui_.windows.find(arg(0));
                    if(window==gui_.windows.end() || window->second.destroying)return 0x80070578U;
                    auto* presenter=dynamic_cast<DwmThumbnailPresenter*>(native_gui_.get());
                    const auto invalidate_preview=[&](DwmThumbnails& thumbnails){
                        const auto hover=thumbnails.entries.find(thumbnails.preview_thumbnail);
                        if(hover!=thumbnails.entries.end() && hover->second.source==arg(0)){
                            if(presenter)presenter->hide_live_preview();
                            thumbnails.preview_requested=false;
                        }
                    };
                    if(symbol=="DwmSetWindowAttribute"){
                        if(!arg(2) || d(3)!=4)return invalid;
                        const bool enabled=memory.load(GuestAddress{arg(2)},32)!=0;
                        auto& thumbnails=*dwm_thumbnails(processes_,true);
                        auto& iconic=thumbnails.iconic[arg(0)];
                        auto& value=d(1)==7?iconic.forced:d(1)==10?iconic.supplied:iconic.disallow_peek;
                        if(value!=enabled){
                            value=enabled;
                            invalidate_preview(thumbnails);
                            if(d(1)!=11){
                                iconic.invalidate();
                                if(presenter)presenter->set_dock_thumbnail(arg(0),nullptr,false);
                            }
                            if(!iconic.forced && !iconic.supplied && !iconic.disallow_peek)thumbnails.iconic.erase(arg(0));
                            dwm_refresh(thumbnails,true);
                        }else if(!iconic.forced && !iconic.supplied && !iconic.disallow_peek)thumbnails.iconic.erase(arg(0));
                        return 0;
                    }
                    auto* thumbnails=dwm_thumbnails(processes_);
                    if(symbol=="DwmSetIconicLivePreviewBitmap"){
                        const auto bitmap=gui_.bitmaps.find(arg(1));
                        if(bitmap==gui_.bitmaps.end() || d(3)>1)return invalid;
                        const bool frame=d(3)==1;
                        const auto size=frame?gui_outer_size(window->second):
                            std::array{window->second.width,window->second.height};
                        if(!dwm_valid_preview_bitmap(bitmap->second,size[0],size[1]))return invalid;
                        std::optional<std::array<std::int32_t,2>> offset;
                        if(arg(2)){
                            memory.check(GuestAddress{arg(2)},8,Access::Read);
                            offset=std::array{s32(memory.load(GuestAddress{arg(2)},32)),s32(memory.load(GuestAddress{arg(2)+4},32))};
                        }
                        // 預覽結束後不保存應用程式交付的圖像。
                        if(!presenter || !thumbnails || !thumbnails->preview_requested || window->second.display_affinity)return 0;
                        const auto hover=thumbnails->entries.find(presenter->hovered_thumbnail());
                        if(hover==thumbnails->entries.end() || hover->first!=thumbnails->preview_thumbnail || hover->second.source!=arg(0))return 0;
                        sync_raster_bitmap(memory,arg(1));
                        presenter->present_live_preview(hover->first,arg(0),bitmap->second,offset,frame);
                        return 0;
                    }
                    if(!thumbnails || !thumbnails->iconic.contains(arg(0)))return symbol=="DwmInvalidateIconicBitmaps"?0U:invalid;
                    auto& iconic=thumbnails->iconic.at(arg(0));
                    if(symbol=="DwmInvalidateIconicBitmaps"){
                        iconic.invalidate();
                        invalidate_preview(*thumbnails);
                        if(presenter)presenter->set_dock_thumbnail(arg(0),nullptr,false);
                    }else{
                        const auto bitmap=gui_.bitmaps.find(arg(1));
                        if(bitmap==gui_.bitmaps.end())return invalid;
                        sync_raster_bitmap(memory,arg(1));
                        if(!iconic.set_bitmap(bitmap->second,d(2)))return invalid;
                        if(iconic.dock_visible && presenter)
                            presenter->set_dock_thumbnail(arg(0),&*iconic.image,iconic.frame);
                    }
                    dwm_refresh(*thumbnails,true);
                    return 0;
                }
                if (symbol == "DwmRegisterThumbnail") {
                    if (!arg(2) || !arg(0) || !arg(1)) return invalid;
                    const auto destination = dwm_window(arg(0)), source = dwm_window(arg(1));
                    if (!destination || !source || destination->process != process_id() ||
                        destination->parent || source->parent || ((destination->style | source->style) & 0x40000000U)) return invalid;
                    memory.check(GuestAddress{arg(2)}, x86_ ? 4 : 8, Access::Write);
                    auto& thumbnails = *dwm_thumbnails(processes_, true);
                    const auto id = gui_.next_object++;
                    thumbnails.entries.emplace(id, DwmThumbnail{arg(0), arg(1), {}, {}});
                    memory.store(GuestAddress{arg(2)}, x86_ ? 32 : 64, id);
                    return 0;
                }
                auto* thumbnails = dwm_thumbnails(processes_);
                if (!thumbnails) return invalid;
                const auto it = thumbnails->entries.find(arg(0));
                if (it == thumbnails->entries.end()) return invalid;
                if (symbol == "DwmUnregisterThumbnail") {
                    if (auto* presenter = dynamic_cast<DwmThumbnailPresenter*>(native_gui_.get())) presenter->hide_thumbnail(it->first);
                    thumbnails->entries.erase(it);
                    return 0;
                }
                const auto source = dwm_window(it->second.source);
                if (!source || !arg(1)) return invalid;
                if (symbol == "DwmQueryThumbnailSourceSize") {
                    memory.check(GuestAddress{arg(1)}, 8, Access::Write);
                    memory.store(GuestAddress{arg(1)}, 32, source->outer_width);
                    memory.store(GuestAddress{arg(1) + 4}, 32, source->outer_height);
                    return 0;
                }
                const auto address = arg(1);
                const auto flags = memory.load(GuestAddress{address}, 32);
                if (flags & ~31U) return invalid;
                const auto rect = [&](unsigned offset) {
                    GuiRect value{};
                    for (unsigned i = 0; i < 4; ++i)
                        value[i] = static_cast<std::int32_t>(memory.load(GuestAddress{address + offset + i * 4}, 32));
                    return value;
                };
                auto next = it->second;
                if (flags & 1U) next.destination_rect = rect(4);
                if (flags & 2U) next.source_rect = rect(20);
                if (flags & 4U) next.opacity = static_cast<unsigned char>(memory.load(GuestAddress{address + 36}, 8));
                if (flags & 8U) next.visible = memory.load(GuestAddress{address + 37}, 32) != 0;
                if (flags & 16U) next.client_only = memory.load(GuestAddress{address + 41}, 32) != 0;
                it->second = next;
                dwm_refresh(*thumbnails, true);
                return 0;
            } catch (const MemoryFault&) { return invalid; }
              catch (const std::bad_alloc&) { return 0x8007000eU; }
            }();
        }
