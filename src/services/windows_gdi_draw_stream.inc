    else if(symbol=="NtGdiDrawStream"){
        // DrwS 的影像命令可使用 32 位元 GDI handle，原生 64 位元結構的 handle 則依指標對齊。
        const auto draw_stream=[&]() -> bool {
            const auto bytes=d(1);
            const bool wide=!x86_ && bytes==112;
            const auto fail=[&](std::uint32_t error){last_error_=error;return false;};
            if(!known_dc)return fail(6);
            if((bytes!=96 && !wide) || !arg(2))return fail(87);
            std::array<std::uint8_t,112> record{};
            memory.read(GuestAddress{arg(2)},std::span(record).first(bytes));
            const auto word=[&](unsigned offset){
                std::uint32_t value;
                std::memcpy(&value,record.data()+offset,sizeof(value));return value;
            };
            const auto handle=[&](unsigned offset){
                return std::uint64_t{word(offset)} | (wide?std::uint64_t{word(offset+4)}<<32:0);
            };
            const auto rect=[&](unsigned offset){
                GuiRect value{};
                std::memcpy(value.data(),record.data()+offset,sizeof(value));return value;
            };
            const unsigned dest_at=wide?16:12,bitmap_at=wide?40:32,opcode_at=wide?48:36;
            if(word(0)!=0x44727753 || word(4)!=0 || word(dest_at+16)!=1 || word(opcode_at)!=9)return fail(87);
            if(handle(8)!=arg(0))return fail(6);
            const auto bitmap=handle(bitmap_at);
            const auto found=gui_.bitmaps.find(bitmap);
            if(found==gui_.bitmaps.end())return fail(6);
            const auto src=rect(opcode_at+20),dst=rect(dest_at);
            const auto flags=word(opcode_at+36);
            constexpr unsigned tile=2,alpha=4,color_key=8,true_size=0x20;
            const bool single=(flags&true_size) && !(flags&tile);
            struct Axis {std::array<std::int32_t,4> src,dst;};
            std::array<Axis,2> axes;
            for(unsigned i=0;i<2;++i){
                const auto extent=std::int64_t{dst[i+2]}-dst[i];
                if(extent<0 || extent>INT32_MAX || src[i]<0 || src[i+2]<=src[i] ||
                   static_cast<std::uint32_t>(src[i+2])>(i?found->second.height:found->second.width))return fail(87);
                auto before=word(opcode_at+40+i*8),after=word(opcode_at+44+i*8);
                const auto edges=std::uint64_t{before}+after;
                if(single || edges>static_cast<std::uint64_t>(extent))before=after=0;
                else if(edges>static_cast<std::uint32_t>(src[i+2]-src[i]))return fail(87);
                axes[i]={{src[i],src[i]+static_cast<int>(before),src[i+2]-static_cast<int>(after),src[i+2]},
                         {dst[i],dst[i]+static_cast<int>(before),dst[i+2]-static_cast<int>(after),dst[i+2]}};
            }
            if(dst[0]==dst[2] || dst[1]==dst[3])return true;
            auto image=raster_for_target(memory,0,bitmap,false);
            if(!image)return fail(50);
            // 多個區塊須取自同一份原圖，即使來源剛好選在目的 DC 中。
            if(dc.bitmap==bitmap){
                const GuiRect bounds{0,0,static_cast<int>(image->width()),static_cast<int>(image->height())};
                auto copy=make_hardware_raster(image->width(),image->height());
                if(!copy)return fail(8);
                copy->set_dib_alpha(true);
                copy->blit(*image,bounds,bounds,GuiDc{},UINT32_MAX);image=std::move(copy);
            }
            RasterBlit options;
            if(flags&tile)options.operation|=RasterBlit::repeat_source;
            if(!(flags&alpha) && (flags&color_key))options.transparent=word(opcode_at+56)&0xffffff;
            const auto blend=flags&alpha?0x01ff0000U:UINT32_MAX;
            auto target=dc;
            target.stretch_mode=3;
            const auto& x=axes[0];const auto& y=axes[1];
            for(unsigned j=0;j<3;++j)for(unsigned i=0;i<3;++i){
                if(x.src[i]==x.src[i+1] || y.src[j]==y.src[j+1] ||
                   x.dst[i]==x.dst[i+1] || y.dst[j]==y.dst[j+1])continue;
                const GuiRect input{x.src[i],y.src[j],x.src[i+1],y.src[j+1]};
                const GuiRect output{x.dst[i],y.dst[j],x.dst[i+1],y.dst[j+1]};
                if(!blit_raster(memory,arg(0),image.get(),output,input,target,blend,options))return false;
            }
            return true;
        };
        result=draw_stream();
    }
