    std::map<std::uint64_t, X64ArmDwmThumbnailView* __strong> thumbnail_views_;
    NSWindow* __strong thumbnail_desktop_{};
    NSPanel* __strong thumbnail_preview_{};
    std::uint64_t thumbnail_preview_id_{};

    std::uint64_t hovered_thumbnail() const override {
        if(!NSApp.active || !NSApp.keyWindow)return 0;
        auto* window=NSApp.keyWindow;
        const auto point=window.mouseLocationOutsideOfEventStream;
        for(auto item=thumbnail_views_.rbegin();item!=thumbnail_views_.rend();++item){
            auto* view=item->second;
            if(view.window==window && !view.hiddenOrHasHiddenAncestor &&
               NSPointInRect([view convertPoint:point fromView:nil],view.visibleRect))return item->first;
        }
        return 0;
    }

    void hide_live_preview() override {
        if(thumbnail_preview_){
            [thumbnail_preview_.parentWindow removeChildWindow:thumbnail_preview_];
            [thumbnail_preview_ close];
            thumbnail_preview_=nil;
        }
        thumbnail_preview_id_=0;
    }

    void hide_thumbnail(std::uint64_t id) override {
        if(thumbnail_preview_id_==id)hide_live_preview();
        const auto found = thumbnail_views_.find(id);
        if (found == thumbnail_views_.end()) return;
        [found->second removeFromSuperview];
        thumbnail_views_.erase(found);
        if (!thumbnail_desktop_.contentView.subviews.count) { [thumbnail_desktop_ close]; thumbnail_desktop_ = nil; }
    }
    NSBitmapImageRep* thumbnail_pixels(const GuiBitmap& image) {
        if (!image.width || !image.height || image.pixels.size() != std::uint64_t{image.width} * image.height) return nil;
        auto* rep = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nullptr pixelsWide:image.width pixelsHigh:image.height
            bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES isPlanar:NO colorSpaceName:NSDeviceRGBColorSpace
            bytesPerRow:image.width * 4 bitsPerPixel:32];
        if (rep) std::memcpy(rep.bitmapData, image.pixels.data(), image.pixels.size() * 4);
        return rep;
    }
    void present_live_preview(std::uint64_t thumbnail_id,std::uint64_t source,const GuiBitmap& bitmap,
                              std::optional<std::array<std::int32_t,2>> client_offset,bool frame) override {
        const auto view=thumbnail_views_.find(thumbnail_id);
        const auto window=windows_.find(source);
        if(view==thumbnail_views_.end() || window==windows_.end() || window->second.model.display_affinity)return;
        NSWindow* owner=view->second.window;
        NSWindow* native=window->second.native;
        auto* pixels=thumbnail_pixels(bitmap);
        if(!owner || !native || !pixels.CGImage)return;
        auto bounds=native.frame;
        if(!frame && !client_offset){
            const auto client=native.contentView;
            bounds=[native convertRectToScreen:[client convertRect:client.bounds toView:nil]];
        }
        if(NSIsEmptyRect(bounds))return;
        if(!thumbnail_preview_ || thumbnail_preview_.parentWindow!=owner){
            hide_live_preview();
            thumbnail_preview_=[[NSPanel alloc] initWithContentRect:bounds
                styleMask:NSWindowStyleMaskBorderless|NSWindowStyleMaskNonactivatingPanel
                backing:NSBackingStoreBuffered defer:NO];
            thumbnail_preview_.releasedWhenClosed=NO;
            thumbnail_preview_.opaque=NO;
            thumbnail_preview_.backgroundColor=NSColor.clearColor;
            thumbnail_preview_.ignoresMouseEvents=YES;
            thumbnail_preview_.collectionBehavior=NSWindowCollectionBehaviorTransient|NSWindowCollectionBehaviorIgnoresCycle;
            [owner addChildWindow:thumbnail_preview_ ordered:NSWindowAbove];
        }
        thumbnail_preview_id_=thumbnail_id;
        auto* canvas=thumbnail_preview_.contentView;
        canvas.wantsLayer=YES;
        const auto offset=frame || !client_offset?std::array<std::int32_t,2>{}:*client_offset;
        auto* image=[CALayer layer];
        image.frame=CGRectMake(offset[0],NSHeight(bounds)-offset[1]-bitmap.height,bitmap.width,bitmap.height);
        image.contents=(__bridge id)pixels.CGImage;
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        canvas.layer.masksToBounds=YES;
        canvas.layer.sublayers=@[image];
        image.borderWidth=frame?1:0;
        image.borderColor=NSColor.separatorColor.CGColor;
        [thumbnail_preview_ setFrame:bounds display:YES];
        [CATransaction commit];
        [thumbnail_preview_ orderFront:nil];
    }
    void set_dock_thumbnail(std::uint64_t handle,const GuiBitmap* pixels,bool frame) override {
        const auto found=windows_.find(handle);
        if(found==windows_.end() || !found->second.native)return;
        NSWindow* window=found->second.native;
        NSBitmapImageRep* rep=pixels && !found->second.model.display_affinity?thumbnail_pixels(*pixels):nil;
        if(!rep){window.miniwindowImage=nil;return;}
        window.miniwindowImage=[NSImage imageWithSize:rep.size flipped:NO drawingHandler:^BOOL(NSRect rect){
            [rep drawInRect:rect];
            if(frame){[NSColor.separatorColor set];NSFrameRectWithWidth(rect,1);}
            return YES;
        }];
    }
    NSBitmapImageRep* thumbnail_desktop_image(const SharedWindowInfo& info, const GuiBitmap* background) {
        if (!info.width || !info.height || std::uint64_t{info.width} * info.height > 16777216) return nil;
        auto* rep = background ? thumbnail_pixels(*background) : nil;
        if (!rep) rep = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nullptr pixelsWide:info.width pixelsHigh:info.height
            bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES isPlanar:NO colorSpaceName:NSDeviceRGBColorSpace
            bytesPerRow:info.width * 4 bitsPerPixel:32];
        if (!rep) return nil;
        [NSGraphicsContext saveGraphicsState];
        [NSGraphicsContext setCurrentContext:[NSGraphicsContext graphicsContextWithBitmapImageRep:rep]];
        if (!background) { [NSColor.blackColor setFill]; NSRectFill(NSMakeRect(0, 0, info.width, info.height)); }
        const auto desktop = coordinate_screen().frame;
        for (NSWindow* window in NSApp.orderedWindows.reverseObjectEnumerator) {
            const auto found = std::find_if(windows_.begin(), windows_.end(), [&](const auto& item) { return item.second.native == window; });
            if (found == windows_.end() || !window.visible || found->second.model.display_affinity) continue;
            auto* captured = capture_view(window.contentView.superview ?: window.contentView);
            if (!captured) continue;
            auto frame = window.frame;
            frame.origin.x -= desktop.origin.x;
            frame.origin.y -= desktop.origin.y;
            [captured drawInRect:frame];
        }
        [NSGraphicsContext restoreGraphicsState];
        return rep;
    }
    std::optional<GuiBitmap> capture_thumbnail_window(std::uint64_t handle) override {
        const auto found = windows_.find(handle);
        if (found == windows_.end() || found->second.model.display_affinity) return {};
        const auto size = gui_outer_size(found->second.model);
        if (!size[0] || !size[1] || std::uint64_t{size[0]} * size[1] > 16777216) return {};
        auto* rep = capture_view(found->second.native.contentView.superview ?: found->second.view);
        if (!rep || !rep.CGImage) return {};
        GuiBitmap result{size[0], size[1], std::vector<std::uint32_t>(std::size_t{size[0]} * size[1])};
        auto space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        auto context = CGBitmapContextCreate(result.pixels.data(), size[0], size[1], 8, std::size_t{size[0]} * 4, space,
            static_cast<CGBitmapInfo>(kCGImageAlphaPremultipliedLast) | kCGBitmapByteOrder32Big);
        CGColorSpaceRelease(space);
        if (!context) return {};
        CGContextDrawImage(context, CGRectMake(0, 0, size[0], size[1]), rep.CGImage);
        CGContextRelease(context);
        return result;
    }
    void present_thumbnail(std::uint64_t id, const DwmThumbnail& thumbnail, const SharedWindowInfo& source,
                           DwmThumbnailSource kind, bool desktop_destination, const GuiBitmap* pixels) override {
        @autoreleasepool {
            NSView* destination = nil;
            if (desktop_destination) {
                if (!thumbnail_desktop_) {
                    thumbnail_desktop_ = [[NSWindow alloc] initWithContentRect:coordinate_screen().frame
                        styleMask:NSWindowStyleMaskBorderless backing:NSBackingStoreBuffered defer:NO];
                    thumbnail_desktop_.releasedWhenClosed = NO;
                    thumbnail_desktop_.opaque = NO;
                    thumbnail_desktop_.backgroundColor = NSColor.clearColor;
                    thumbnail_desktop_.ignoresMouseEvents = YES;
                    thumbnail_desktop_.level = CGWindowLevelForKey(kCGDesktopWindowLevelKey) + 1;
                    thumbnail_desktop_.collectionBehavior = NSWindowCollectionBehaviorManaged | NSWindowCollectionBehaviorIgnoresCycle;
                    native_place_window_in_space(thumbnail_desktop_);
                    [thumbnail_desktop_ orderBack:nil];
                }
                destination = thumbnail_desktop_.contentView;
            } else if (const auto found = windows_.find(thumbnail.destination); found != windows_.end()) {
                destination = found->second.view;
            }
            if (!destination) { hide_thumbnail(id); return; }
            const auto local = windows_.find(thumbnail.source);
            const bool desktop_source = kind == DwmThumbnailSource::Desktop;
            const bool iconic=kind==DwmThumbnailSource::Iconic || kind==DwmThumbnailSource::IconicFramed;
            const double outer_width = source.outer_width, outer_height = source.outer_height;
            if (outer_width <= 0 || outer_height <= 0) { hide_thumbnail(id); return; }
            // 跨程序的 raster 是客戶區；同程序與桌面的影像包含整個來源範圍。
            const bool client_image = kind == DwmThumbnailSource::RemoteClient;
            const double left = static_cast<double>(source.client_x) - source.x, top = static_cast<double>(source.client_y) - source.y;
            const auto whole = NSMakeRect(0, 0, outer_width, outer_height);
            const auto client = NSMakeRect(left, top, source.width, source.height);
            const auto rect = [](const GuiRect& r) {
                return NSMakeRect(r[0], r[1], static_cast<double>(r[2]) - r[0], static_cast<double>(r[3]) - r[1]);
            };
            auto crop = thumbnail.source_rect ? rect(*thumbnail.source_rect) : whole;
            crop = NSIntersectionRect(crop, thumbnail.client_only || client_image ? client : whole);
            const auto bounds = destination.bounds;
            auto frame = thumbnail.destination_rect ? rect(*thumbnail.destination_rect) : NSMakeRect(0, 0, crop.size.width, crop.size.height);
            if (NSIsEmptyRect(crop) || NSIsEmptyRect(frame)) { hide_thumbnail(id); return; }
            NSSize visual=crop.size;
            if(iconic && pixels)visual=NSMakeSize(visual.width*pixels->width/outer_width,visual.height*pixels->height/outer_height);
            const double scale = std::min(frame.size.width / visual.width, frame.size.height / visual.height);
            frame.size = NSMakeSize(visual.width * scale, visual.height * scale);
            if (!destination.isFlipped) frame.origin.y = NSMaxY(bounds) - NSMaxY(frame);
            auto& overlay = thumbnail_views_[id];
            if (!overlay) {
                overlay = [[X64ArmDwmThumbnailView alloc] initWithFrame:frame];
                overlay.wantsLayer = YES;
                [destination addSubview:overlay positioned:NSWindowAbove relativeTo:nil];
            }
            overlay.frame = frame;
            overlay.alphaValue = thumbnail.opacity / 255.0;
            overlay.layer.borderWidth=kind==DwmThumbnailSource::IconicFramed?1:0;
            overlay.layer.borderColor=NSColor.separatorColor.CGColor;
            if(kind!=DwmThumbnailSource::Local && overlay.sourceWindow){
                [overlay.timer invalidate];
                overlay.timer=nil;
                overlay.sourceWindow=nil;
                overlay.captureWindow=0;
                overlay.captureFilter=nil;
            }
            const auto base = client_image ? client : whole;
            overlay.normalizedCrop = NSMakeRect((crop.origin.x - base.origin.x) / base.size.width,
                (crop.origin.y - base.origin.y) / base.size.height, crop.size.width / base.size.width, crop.size.height / base.size.height);
            NSBitmapImageRep* fallback = nil;
            if (kind == DwmThumbnailSource::Local && local != windows_.end()) {
                const auto& window = local->second;
                bool needs_capture = true;
                if (@available(macOS 14.4, *)) {
                    if (window.native.visible && window.native.windowNumber > 0) {
                        overlay.sourceWindow = window.native;
                        [overlay captureWindowNumber:static_cast<CGWindowID>(window.native.windowNumber) size:NSMakeSize(outer_width, outer_height)];
                        needs_capture = !overlay.captureFilter || !overlay.layer.contents;
                    }
                }
                if (needs_capture) fallback = capture_view(window.native.contentView.superview ?: window.view);
            } else if (desktop_source) fallback = thumbnail_desktop_image(source, pixels);
            else if (pixels) fallback = thumbnail_pixels(*pixels);
            if (fallback) [overlay applyImage:fallback.CGImage];
        }
    }
