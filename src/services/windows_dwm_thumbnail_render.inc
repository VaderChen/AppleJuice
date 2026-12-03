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
    if (!presenter || thumbnails.entries.empty()) return;
    const auto now = std::chrono::steady_clock::now();
    if (!force && now - thumbnails.last_refresh < std::chrono::milliseconds(16)) return;
    thumbnails.last_refresh = now;
    const auto saved_error = last_error_;
    for (auto it = thumbnails.entries.begin(); it != thumbnails.entries.end();) {
        const auto& [id, thumbnail] = *it;
        const auto source = dwm_window(thumbnail.source);
        if (!source || (thumbnail.destination != gui_.desktop && !gui_.windows.contains(thumbnail.destination))) {
            presenter->hide_thumbnail(id);
            it = thumbnails.entries.erase(it);
            continue;
        }
        ++it;
        if (!thumbnail.visible || !thumbnail.opacity || source->display_affinity) {
            presenter->hide_thumbnail(id);
            continue;
        }
        std::optional<GuiBitmap> image;
        auto kind = DwmThumbnailSource::Local;
        if (thumbnail.source == gui_.desktop) {
            kind = DwmThumbnailSource::Desktop;
            if (const auto base = rasters_.find(0x10000000U); base != rasters_.end()) image = base->second->snapshot();
        } else if (source->process != process_id()) {
            const auto request = [&](std::uint64_t birth, std::array<std::uint64_t, 5>& fields, int fd) {
                std::uint32_t status{};
                return remote_process_request(memory, source->process, birth, 23, 3, fields, status, fd);
            };
            image = read_dwm_window_image(*source, process_identity_birth(), request);
            kind = image && image->width == source->outer_width && image->height == source->outer_height
                ? DwmThumbnailSource::RemoteWindow : DwmThumbnailSource::RemoteClient;
            if (!image) { presenter->hide_thumbnail(id); continue; }
        }
        presenter->present_thumbnail(id, thumbnail, *source, kind, thumbnail.destination == gui_.desktop, image ? &*image : nullptr);
    }
    last_error_ = saved_error;
};
