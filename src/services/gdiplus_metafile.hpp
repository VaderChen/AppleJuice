#pragma once
#include "windows_wmf.hpp"
#include <cmath>

namespace x64arm::gdiplus_meta {
// MetafileHeader 使用固定寬度欄位，x86 與 x64 都只複製 ENHMETAHEADER3 的前 88 bytes。
struct Header {
    std::uint32_t type{},size{},version{},flags{};
    float dpi_x{},dpi_y{};
    std::int32_t x{},y{},width{},height{};
    std::array<std::uint8_t,88> native{};
    std::uint32_t plus_size{},logical_x{},logical_y{};
};
static_assert(sizeof(Header)==140 && offsetof(Header,native)==40 && offsetof(Header,plus_size)==128);

struct Image {
    Header header;
    std::array<float,4> bounds{};
    std::uint64_t emf{},wmf{};
    bool own_emf{},own_wmf{};
    std::uint8_t format{0xac}; // ImageFormatEMF 或 ImageFormatWMF。
    std::uint32_t downlevel_dpi{96};
    std::shared_ptr<const std::vector<std::uint8_t>> wmf_bytes;
    struct Recording {std::uint64_t dc{},graphics{},stream{};bool borrowed{},busy{};};
    std::optional<Recording> recording;
};

struct Record {
    std::uint32_t type,flags;
    std::size_t offset,size;
};
// MS-EMFPLUS 2.1.1.1，磁碟上的記錄編號也會原樣傳給 EnumerateMetafileProc。
enum RecordType : std::uint32_t {
    FillRegion=0x4013, FillPath=0x4014, DrawPath=0x4015, FillClosedCurve=0x4016,
    DrawClosedCurve=0x4017, DrawCurve=0x4018, DrawBeziers=0x4019,
    SetAntiAliasMode=0x401e, SetTextRenderingHint=0x401f, SetTextContrast=0x4020,
    SetInterpolationMode=0x4021, SetPixelOffsetMode=0x4022, SetCompositingMode=0x4023, SetCompositingQuality=0x4024,
    Save=0x4025, Restore=0x4026, BeginContainer=0x4027, BeginContainerNoParams=0x4028, EndContainer=0x4029,
    SetWorldTransform=0x402a, ResetWorldTransform=0x402b, MultiplyWorldTransform=0x402c,
    TranslateWorldTransform=0x402d, ScaleWorldTransform=0x402e, RotateWorldTransform=0x402f, SetPageTransform=0x4030,
    ResetClip=0x4031, SetClipRect=0x4032, SetClipPath=0x4033, SetClipRegion=0x4034, OffsetClip=0x4035
};

struct Coordinates {
    std::span<const std::uint8_t> bytes;
    std::size_t offset;
    bool compact,relative;
    std::uint8_t next_byte(){
        if(offset>=bytes.size())throw std::invalid_argument("EMF+ 座標或路徑型別不完整");
        return bytes[offset++];
    }
    double next(){
        if(relative){
            const unsigned first=next_byte();
            int bits=static_cast<int>(first&127);
            if(first&128){bits=(bits<<8)|next_byte();return (bits^0x4000)-0x4000;}
            return (bits^0x40)-0x40;
        }
        if(compact){const auto n=static_cast<std::int16_t>(wmf_word(bytes,offset));offset+=2;return n;}
        const auto n=std::bit_cast<float>(emf_get(bytes,offset));offset+=4;
        if(!std::isfinite(n))throw std::invalid_argument("EMF+ 座標不是有限數值");
        return n;
    }
    bool fits(std::uint32_t count,unsigned fields) const{
        return offset<=bytes.size() && count<=(bytes.size()-offset)/(fields*(relative?1U:compact?2U:4U));
    }
};

inline void plus_record(GuiMetafile& meta,unsigned type,unsigned flags,std::span<const std::uint8_t> data={}){
    if(data.size()>16*1024*1024-32)throw std::length_error("EMF+ 記錄過大");
    const auto length=(static_cast<unsigned>(data.size())+15U)&~3U;
    auto comment=emf_record(70,16+length);
    emf_put(comment,8,4+length);emf_put(comment,12,0x2b464d45);
    emf_put(comment,16,type,2);emf_put(comment,18,flags,2);
    emf_put(comment,20,length);emf_put(comment,24,data.size());
    std::ranges::copy(data,comment.begin()+28);
    emf_append(meta,comment);
}
inline void word(std::vector<std::uint8_t>& data,std::uint32_t value){
    const auto at=data.size();data.resize(at+4);emf_put(data,at,value);
}
inline void real_word(std::vector<std::uint8_t>& data,double value){
    const auto f=static_cast<float>(value);
    if(!std::isfinite(f))throw std::invalid_argument("EMF+ 錄製座標超出範圍");
    word(data,std::bit_cast<std::uint32_t>(f));
}
// 同一次繪製可能同時產生 EMF+ 與傳統 GDI 記錄。成功後才追加到錄製 DC。
inline void append_drawing(GuiMetafile& meta,const GuiMetafile& addition,const GuiRect& bounds){
    if(addition.bytes.size()>16*1024*1024-meta.bytes.size() || addition.records>65535-meta.records)
        throw std::length_error("EMF 繪圖超出檔案上限");
    meta.bytes.insert(meta.bytes.end(),addition.bytes.begin(),addition.bytes.end());
    meta.records+=addition.records;
    if(!gui_rect_empty(bounds)){
        if(!meta.bounds)meta.bounds=bounds;
        else for(unsigned i=0;i<4;++i)(*meta.bounds)[i]=i<2?std::min((*meta.bounds)[i],bounds[i]):std::max((*meta.bounds)[i],bounds[i]);
    }
}
inline void solid_drawing(GuiMetafile& meta,const Image& image,const GuiRegion& region,std::uint32_t color,
                          std::span<const GuiPathPoint> path={},bool source_copy=false,bool clear=false){
    if(region.empty() && !clear)return;
    GuiMetafile addition;
    if(image.header.type!=3){
        if(source_copy)plus_record(addition,SetCompositingMode,1);
        std::vector<std::uint8_t> data;
        if(clear){
            word(data,color);plus_record(addition,0x4009,0,data);
        }else if(!path.empty()){
            if(path.size()>1048576)throw std::length_error("EMF+ 向量路徑太長");
            word(data,0xdbc01002);word(data,static_cast<unsigned>(path.size()));word(data,0);
            for(const auto& p:path){real_word(data,p.x);real_word(data,p.y);}
            for(const auto& p:path)data.push_back(static_cast<std::uint8_t>(((p.type&6)==6?0:(p.type&6)==4?3:1)|
                                                                             ((p.type&1)?0x80:0)|(p.type&0x20)));
            data.resize((data.size()+3)&~std::size_t{3});
            plus_record(addition,0x4008,0x033e,data);
            data.clear();word(data,color);plus_record(addition,FillPath,0x803e,data);
        }else{
            if(region.size()>1048500)throw std::length_error("EMF+ 矩形區域過大");
            word(data,color);word(data,static_cast<unsigned>(region.size()));
            for(const auto& r:region){
                real_word(data,r[0]);real_word(data,r[1]);real_word(data,static_cast<double>(r[2])-r[0]);real_word(data,static_cast<double>(r[3])-r[1]);
            }
            plus_record(addition,0x400a,0x8000,data);
        }
        if(source_copy)plus_record(addition,SetCompositingMode,0);
    }
    if(image.header.type!=4 && !region.empty()){
        const unsigned a=color>>24;
        if(a==255){
            emf_append(addition,emf_record(33,8));emf_scalar(addition,37,0x80000008);
            auto brush=emf_record(39,24);emf_put(brush,8,3);
            emf_put(brush,16,((color&255)<<16)|(color&0xff00)|((color>>16)&255));emf_append(addition,brush);
            emf_scalar(addition,37,3);for(const auto& r:region)emf_rect(addition,43,r);
            emf_scalar(addition,34,UINT32_MAX);emf_scalar(addition,40,3);
        }else if(a){
            std::uint32_t pixel=a<<24;
            for(unsigned shift=0;shift<24;shift+=8)pixel|=((((color>>shift)&255U)*a+127)/255)<<shift;
            for(const auto& r:region)emf_append(addition,emf_alpha_bitmap(r,1,1,std::span(&pixel,1)));
        }
    }
    append_drawing(meta,addition,gui_region_bounds(region));
}
inline void bitmap_drawing(GuiMetafile& meta,const Image& image,const GuiRect& dest,unsigned width,unsigned height,
                           std::span<const std::uint32_t> pixels,bool source_copy){
    if(std::uint64_t{width}*height!=pixels.size() || pixels.size()>(16*1024*1024-96)/4)
        throw std::length_error("EMF+ 點陣圖大小無效");
    GuiMetafile addition;
    if(image.header.type!=3){
        std::vector<std::uint8_t> data;
        // EmfPlusImage 的 Pixel Format 32bppPARGB，來源列由頂端開始，保留每個像素的 alpha。
        for(auto n:{0xdbc01002U,1U,width,height,width*4,0x000e200bU,0U})word(data,n);
        data.reserve(data.size()+pixels.size()*4);
        for(auto pixel:pixels)word(data,pixel);
        plus_record(addition,0x4008,0x053f,data);
        if(source_copy)plus_record(addition,SetCompositingMode,1);
        data.clear();word(data,UINT32_MAX);word(data,2);real_word(data,0);real_word(data,0);real_word(data,width);real_word(data,height);
        real_word(data,dest[0]);real_word(data,dest[1]);real_word(data,static_cast<double>(dest[2])-dest[0]);real_word(data,static_cast<double>(dest[3])-dest[1]);
        plus_record(addition,0x401a,63,data);
        if(source_copy)plus_record(addition,SetCompositingMode,0);
    }
    if(image.header.type!=4){
        const auto limited=[&](unsigned n,float dpi){
            return std::clamp(static_cast<unsigned>(std::ceil(n*std::min(1.0,static_cast<double>(image.downlevel_dpi)/dpi))),1U,n);
        };
        const auto w=limited(width,image.header.dpi_x),h=limited(height,image.header.dpi_y);
        if(w==width && h==height)emf_append(addition,emf_alpha_bitmap(dest,w,h,pixels));
        else{
            std::vector<std::uint32_t> reduced(static_cast<std::size_t>(w)*h);
            for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x){
                const auto x0=std::uint64_t{x}*width/w,x1=std::uint64_t{x+1}*width/w;
                const auto y0=std::uint64_t{y}*height/h,y1=std::uint64_t{y+1}*height/h;
                const auto count=(x1-x0)*(y1-y0);std::array<std::uint64_t,4> sums{};
                for(auto j=y0;j<y1;++j)for(auto i=x0;i<x1;++i){
                    const auto c=pixels[j*width+i];for(unsigned k=0;k<4;++k)sums[k]+=(c>>(8*k))&255;
                }
                auto& pixel=reduced[static_cast<std::size_t>(y)*w+x];
                for(unsigned k=0;k<4;++k)pixel|=static_cast<std::uint32_t>((sums[k]+count/2)/count)<<(8*k);
            }
            emf_append(addition,emf_alpha_bitmap(dest,w,h,reduced));
        }
    }
    append_drawing(meta,addition,dest);
}
inline std::vector<Record> records(const std::vector<std::uint8_t>& bytes,bool wmf){
    std::vector<Record> result;
    if(wmf){
        for(const auto& [at,length]:wmf_records(bytes))
            result.push_back({0x10000U|wmf_word(bytes,at+4),0,at+6,length-6});
        return result;
    }
    for(const auto& [at,length]:emf_validate(bytes)){
        const auto type=emf_get(bytes,at);
        if(type!=70 || length<16 || emf_get(bytes,at+12)!=0x2b464d45U){
            result.push_back({type,0,at+8,length-8});
            continue;
        }
        const auto payload=emf_get(bytes,at+8);
        if(payload<4 || payload>length-12)throw std::invalid_argument("EMF+ 註解長度無效");
        const auto end=at+12+payload;
        for(auto p=at+16;p<end;){
            if(end-p<12)throw std::invalid_argument("EMF+ 記錄標頭不完整");
            const auto size=emf_get(bytes,p+4),data=emf_get(bytes,p+8);
            if(size<12 || (size&3) || size>end-p || data>size-12)throw std::invalid_argument("EMF+ 記錄越界");
            result.push_back({wmf_word(bytes,p),wmf_word(bytes,p+2),p+12,data});
            p+=size;
        }
    }
    return result;
}

inline std::int32_t rounded(float coordinate){
    const double value=std::floor(static_cast<double>(coordinate)+0.5);
    if(!std::isfinite(value) || value<INT32_MIN || value>INT32_MAX)throw std::invalid_argument("中繼檔邊界超出範圍");
    return static_cast<std::int32_t>(value);
}

inline Image emf_image(const std::vector<std::uint8_t>& data){
    const auto records=emf_validate(data);
    Image result{};
    auto& h=result.header;
    h.type=3;h.size=emf_get(data,48);h.version=emf_get(data,44);
    std::copy_n(data.begin(),h.native.size(),h.native.begin());
    const auto integer=[&](std::size_t at){return static_cast<std::int32_t>(emf_get(data,at));};
    if(integer(80)<=0 || integer(84)<=0)throw std::invalid_argument("EMF 裝置尺寸無效");
    h.dpi_x=static_cast<float>(integer(72)*25.4/integer(80));
    h.dpi_y=static_cast<float>(integer(76)*25.4/integer(84));
    const double left=integer(24),top=integer(28);
    result.bounds={static_cast<float>(left*h.dpi_x/2540),static_cast<float>(top*h.dpi_y/2540),
                   static_cast<float>((integer(32)-left)*h.dpi_x/2540),static_cast<float>((integer(36)-top)*h.dpi_y/2540)};
    h.x=rounded(result.bounds[0]);h.y=rounded(result.bounds[1]);
    h.width=rounded(result.bounds[2]);h.height=rounded(result.bounds[3]);
    if(records.size()>1){
        const auto [at,length]=records[1];
        const auto comment=std::span(data).subspan(at,length);
        if(emf_get(comment,0)==70 && length>=16 && emf_get(comment,12)==0x2b464d45U){
            const auto payload=emf_get(comment,8);
            if(payload<32 || payload>length-12 || wmf_word(comment,16)!=0x4001 ||
               emf_get(comment,20)<28 || emf_get(comment,20)>payload-4 || emf_get(comment,24)!=16)
                throw std::invalid_argument("EMF+ 標頭記錄無效");
            h.type=4+(wmf_word(comment,18)&1);h.plus_size=emf_get(comment,20);
            h.version=emf_get(comment,28);h.flags=emf_get(comment,32);
            h.logical_x=emf_get(comment,36);h.logical_y=emf_get(comment,40);
        }
    }
    return result;
}

inline void set_wmf_header(Image& image,std::span<const std::uint8_t> data,std::span<const std::uint8_t> placeable){
    auto& h=image.header;
    h.type=1;h.size=static_cast<std::uint32_t>(windows_metafile_size(data));h.version=wmf_word(data,4);
    h.native.fill(0);std::copy_n(data.begin(),18,h.native.begin());
    h.flags=h.plus_size=h.logical_x=h.logical_y=0;
    if(!placeable.empty()){
        const auto coord=[&](unsigned at){return static_cast<std::int16_t>(wmf_word(placeable,at));};
        const auto inch=wmf_word(placeable,14);
        if(!inch)throw std::invalid_argument("WMF 缺少每英吋單位數");
        h.type=2;h.dpi_x=h.dpi_y=static_cast<float>(inch);
        h.width=coord(10)-coord(6);h.height=coord(12)-coord(8);
        image.bounds={coord(6)/h.dpi_x,coord(8)/h.dpi_y,static_cast<float>(h.width),static_cast<float>(h.height)};
    }
}
}
