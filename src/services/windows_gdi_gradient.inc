    else if(symbol=="GradientFill" || symbol=="GdiGradientFill"){
        if(!known_dc)last_error_=6;
        else if(gui_.emf_recorders.contains(arg(0)))last_error_=50;
        else if(const auto gradient=gdi_gradient_read(memory,arg(1),d(2),arg(3),d(4),d(5));!gradient)last_error_=87;
        else if(gradient->meshes.empty())result=1;
        else {
            const auto transform=gui_device_transform(dc);
            const auto determinant=transform[0]*transform[3]-transform[1]*transform[2];
            if(!std::isfinite(determinant) || std::any_of(transform.begin(),transform.end(),[](double value){return !std::isfinite(value);}))last_error_=87;
            else if(std::abs(determinant)<1e-15)result=1;
            else if(const auto destination=raster_surface(memory,arg(0));!destination)last_error_=50;
            else {
                result=1;
                auto device=dc;
                device.world=gui_identity;device.map_mode=1;
                device.window_origin={};device.viewport_origin={};
                device.window_extent={1,1};device.viewport_extent={1,1};
                GuiRect bounds{0,0,static_cast<std::int32_t>(destination->width()),static_cast<std::int32_t>(destination->height())};
                if(dc.clipped)gdi_driver_intersect(bounds,dc.clip);
                gdi_gradient_raster(*gradient,transform,bounds,[&](const GdiGradientPatch& patch){
                    gdi_gradient_blit(*destination,patch,device);
                    if(dc.bounds_enabled){
                        GuiDraw draw;
                        draw.kind=GuiDraw::Kind::Fill;
                        draw.device_coordinates=true;
                        draw.x=patch.bounds[0];draw.y=patch.bounds[1];draw.right=patch.bounds[2];draw.bottom=patch.bounds[3];
                        accumulate_dc_bounds(dc,draw);
                    }
                });
                if(window!=gui_.windows.end())present_gui(window->first);
            }
        }
    }
