// 每次讀取目前視窗幾何，讓來源改變尺寸、保護屬性或結束時立即生效。
const auto dwm_window = [&](std::uint64_t handle) -> std::optional<SharedWindowInfo> {
    if (handle == gui_.desktop) {
        const auto area = gui_screen_area();
        SharedWindowInfo desktop{};
        desktop.handle = handle;
        desktop.width = desktop.outer_width = static_cast<std::uint32_t>(area[2] - area[0]);
        desktop.height = desktop.outer_height = static_cast<std::uint32_t>(area[3] - area[1]);
        desktop.process = process_id();
        return desktop;
    }
    if (gui_.windows.contains(handle)) return describe_gui_window(handle);
    return shared_gui_window(handle);
};
const auto dwm_refresh = [&](DwmThumbnails& thumbnails, bool force) {
    auto* presenter = dynamic_cast<DwmThumbnailPresenter*>(native_gui_.get());
    if (!presenter) return;
    const auto now = std::chrono::steady_clock::now();
    if (!force && now - thumbnails.last_refresh < std::chrono::milliseconds(16)) return;
    thumbnails.last_refresh = now;
    const auto saved_error = last_error_;
    for(auto& [handle,iconic]:thumbnails.iconic){
        const auto found=gui_.windows.find(handle);
        if(found==gui_.windows.end())continue;
        const auto& window=found->second;
        const bool dock_visible=!window.parent && window.visible && window.show_command==2 && !window.display_affinity;
        if(dock_visible!=iconic.dock_visible){
            iconic.dock_visible=dock_visible;
            presenter->set_dock_thumbnail(handle,dock_visible && iconic.image?&*iconic.image:nullptr,iconic.frame);
        }
        if(iconic.dock_visible){
            const auto size=dwm_window(handle);
            if(size)if(const auto limits=iconic.request(size->outer_width,size->outer_height))
                enqueue_gui_message({handle,0,limits,0x0323});
        }
    }
    for (auto it = thumbnails.entries.begin(); it != thumbnails.entries.end();) {
        const auto& [id, thumbnail] = *it;
        const auto source = dwm_window(thumbnail.source);
        if (!source || (thumbnail.destination != gui_.desktop && !gui_.windows.contains(thumbnail.destination))) {
            presenter->hide_thumbnail(id);
            it = thumbnails.entries.erase(it);
            continue;
        }
        ++it;
        if (!thumbnail.visible || !thumbnail.opacity || source->display_affinity ||
            (thumbnail.destination!=gui_.desktop && !gui_.windows.at(thumbnail.destination).visible)) {
            presenter->hide_thumbnail(id);
            continue;
        }
        std::optional<GuiBitmap> image;
        const GuiBitmap* custom=nullptr;
        auto kind = DwmThumbnailSource::Local;
        auto width=source->outer_width,height=source->outer_height;
        if(thumbnail.destination_rect){
            const auto& rect=*thumbnail.destination_rect;
            width=static_cast<std::uint32_t>(std::clamp<std::int64_t>(std::int64_t{rect[2]}-rect[0],0,65535));
            height=static_cast<std::uint32_t>(std::clamp<std::int64_t>(std::int64_t{rect[3]}-rect[1],0,65535));
        }
        if (thumbnail.source == gui_.desktop) {
            kind = DwmThumbnailSource::Desktop;
            if (const auto base = rasters_.find(0x10000000U); base != rasters_.end()) image = base->second->snapshot();
        } else if (source->process != process_id()) {
            const auto request = [&](std::uint64_t birth, std::array<std::uint64_t, 5>& fields, int fd) {
                std::uint32_t status{};
                return remote_process_request(memory, source->process, birth, 23, 4, fields, status, fd);
            };
            image = read_dwm_window_image(*source, process_identity_birth(), request,width,height,kind);
            if (!image) { presenter->hide_thumbnail(id); continue; }
        } else if(const auto entry=thumbnails.iconic.find(thumbnail.source);entry!=thumbnails.iconic.end()){
            auto& iconic=entry->second;
            if(iconic.use_for_window(source->show==2,source->visible!=0)){
                if(const auto limits=iconic.request(width,height))
                    enqueue_gui_message({thumbnail.source,0,limits,0x0323});
                if(iconic.image){
                    custom=&*iconic.image;
                    kind=iconic.frame?DwmThumbnailSource::IconicFramed:DwmThumbnailSource::Iconic;
                }
            }
        }
        presenter->present_thumbnail(id, thumbnail, *source, kind, thumbnail.destination == gui_.desktop, custom?custom:image?&*image:nullptr);
    }
    auto hover=presenter->hovered_thumbnail();
    auto source=gui_.windows.end();
    if(const auto entry=thumbnails.entries.find(hover);entry!=thumbnails.entries.end())
        source=gui_.windows.find(entry->second.source);
    if(source==gui_.windows.end() || source->second.destroying || source->second.display_affinity)hover=0;
    if(hover){
        const auto iconic=thumbnails.iconic.find(source->first);
        if(iconic==thumbnails.iconic.end() || iconic->second.disallow_peek ||
           !iconic->second.use_for_window(source->second.show_command==2,source->second.visible))hover=0;
    }
    if(hover!=thumbnails.preview_thumbnail){
        presenter->hide_live_preview();
        thumbnails.preview_thumbnail=hover;
        thumbnails.preview_requested=false;
    }
    if(hover && !thumbnails.preview_requested){
        thumbnails.preview_requested=true;
        enqueue_gui_message({source->first,0,0,0x0326}); // WM_DWMSENDICONICLIVEPREVIEWBITMAP
    }
    last_error_ = saved_error;
};
