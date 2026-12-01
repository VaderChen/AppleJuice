namespace {
// DDSURFACEDESC2 與 COM vtable 都是客體 ABI。Lock 傳回的列指標只在 Unlock 之前有效。
struct DirectDrawPixels {
    GuestMemory& memory;
    WindowsServices::GuestScratch& scratch;
    std::uint8_t bits;
    std::uint64_t surface,descriptor{};

    std::uint64_t method(std::uint64_t object,unsigned slot) const {
        const auto table=memory.load(GuestAddress{object},bits);
        const auto target=memory.load(GuestAddress{table+slot*(bits/8)},bits);
        if(!target)throw std::invalid_argument("DirectDraw 介面缺少方法");
        return target;
    }
    static std::uint32_t status(std::uint32_t hr) {
        if(!(hr&0x80000000U))return ok;
        switch(hr){
        case 0x80070057U:return invalid_parameter;
        case 0x8007000eU:case 0x8876017cU:return out_of_memory;
        case 0x887600a0U:case 0x887601aeU:case 0x8876021cU:return object_busy;
        case 0x88760091U:return unknown_image_format;
        default:return generic_error;
        }
    }
    service_callback::Task<std::uint32_t> lock() {
        const unsigned size=bits==32?124:136;
        descriptor=scratch.allocate(size);
        if(!descriptor)co_return out_of_memory;
        memory.fill(GuestAddress{descriptor},0,size);
        memory.store(GuestAddress{descriptor},32,size);
        co_return status(co_await service_callback::call(method(surface,25),{surface,0,descriptor,0x801,0}));
    }
    service_callback::Task<std::uint32_t> unlock() {
        co_return status(co_await service_callback::call(method(surface,32),{surface,0}));
    }
    std::uint32_t format(std::uint64_t base) const {
        using namespace gdiplus_pixel;
        const auto field=[&](unsigned offset){return memory.load(GuestAddress{base+offset},32);};
        const auto flags=field(4),width=field(12);
        if(field(0)!=32 || (flags&(0x4|0x80|0x200|0x400|0x2000|0x4000)))return 0;
        if((flags&0x800) && width==1)return indexed1;
        if((flags&0x8) && width==4)return indexed4;
        if((flags&0x20) && width==8)return indexed8;
        const auto red=field(16),green=field(20),blue=field(24),alpha_mask=(flags&1)?field(28):0;
        if((flags&0x20000) && width==16 && red==0xffff && !alpha_mask)return gray16;
        if(!(flags&0x40))return 0;
        if(width==16 && blue==31){
            if(red==0xf800 && green==0x7e0 && !alpha_mask)return rgb565;
            if(red==0x7c00 && green==0x3e0){
                if(alpha_mask==0x8000)return argb1555;
                if(!alpha_mask)return rgb555;
            }
        }
        if(red!=0xff0000 || green!=0xff00 || blue!=0xff)return 0;
        if(width==24 && !alpha_mask)return gdiplus_pixel::rgb24;
        if(width!=32)return 0;
        if(!alpha_mask)return gdiplus_pixel::rgb32;
        if(alpha_mask!=0xff000000)return 0;
        return flags&0x8000?gdiplus_pixel::pargb32:gdiplus_pixel::argb32;
    }
    std::uint32_t view(GdiplusState::Bitmap& image) const {
        const auto value=[&](unsigned at){return static_cast<std::uint32_t>(memory.load(GuestAddress{descriptor+at},32));};
        const auto width=value(12),height=value(8);
        const std::int64_t pitch=std::bit_cast<std::int32_t>(value(16));
        const auto pixels=memory.load(GuestAddress{descriptor+(bits==32?36U:40U)},bits);
        const auto type=format(descriptor+(bits==32?72U:80U));
        if(!type)return unknown_image_format;
        if(!width || !height || width>INT32_MAX || height>INT32_MAX || !pixels)return invalid_parameter;
        const auto row=(std::uint64_t{width}*gdiplus_pixel::bits(type)+7)/8;
        const auto step=static_cast<std::uint64_t>(std::abs(pitch));
        if(step<row)return invalid_parameter;
        const auto travel=step*(height-1),limit=bits==32?std::uint64_t{UINT32_MAX}:UINT64_MAX;
        if((pitch<0 && pixels<travel) || (pitch>=0 && travel>limit-pixels))return invalid_parameter;
        const auto last=pitch>=0?pixels+travel:pixels;
        if(row-1>limit-last)return invalid_parameter;
        memory.check(GuestAddress{pitch<0?pixels-travel:pixels},travel+row,Access::Read);
        if(image.width && (image.width!=width || image.height!=height || image.format!=type))return wrong_state;
        image.width=width;image.height=height;image.format=type;image.stride=pitch;image.scan0=pixels;
        return ok;
    }
    service_callback::Task<std::uint32_t> palette(GdiplusState::Bitmap& image) {
        if(!gdiplus_pixel::indexed(image.format))co_return ok;
        const auto count=1U<<gdiplus_pixel::bits(image.format);
        const auto block=scratch.allocate(8+count*4);
        if(!block)co_return out_of_memory;
        memory.store(GuestAddress{block},bits,0);
        const auto hr=co_await service_callback::call(method(surface,20),{surface,block});
        if(hr==0x8876023cU){image.palette=gdiplus_pixel::default_palette(image.format);co_return ok;}
        if(status(hr)!=ok)co_return status(hr);
        const auto object=memory.load(GuestAddress{block},bits);
        if(!object)co_return generic_error;
        std::uint32_t result=generic_error;
        try{
            result=status(co_await service_callback::call(method(object,4),{object,0,0,count,block+8}));
            if(result==ok){
                std::vector<std::uint32_t> colors(count);
                for(unsigned i=0;i<count;++i){
                    const auto entry=static_cast<std::uint32_t>(memory.load(GuestAddress{block+8+i*4},32));
                    colors[i]=0xff000000U|((entry&255)<<16)|(entry&0xff00)|((entry>>16)&255);
                }
                image.palette=std::move(colors);
            }
        }catch(const MemoryFault&){result=invalid_parameter;}
        catch(const std::invalid_argument&){result=invalid_parameter;}
        catch(const std::bad_alloc&){result=out_of_memory;}
        (void)co_await service_callback::call(method(object,2),{object});
        co_return result;
    }
};
}
