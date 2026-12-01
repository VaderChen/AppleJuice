#pragma once
#include "gdiplus_metafile.hpp"

namespace x64arm::gdiplus_meta {
inline void conversion_rect(std::vector<std::uint8_t>& data,const GuiRect& r){
    real_word(data,r[0]);real_word(data,r[1]);
    real_word(data,static_cast<double>(r[2])-r[0]);real_word(data,static_cast<double>(r[3])-r[1]);
}
inline bool convert_draw(GuiMetafile& output,const GuiDraw& draw){
    using Kind=GuiDraw::Kind;
    if(draw.rop2!=13 || (draw.kind!=Kind::Rectangle && draw.kind!=Kind::Ellipse &&
                         draw.kind!=Kind::Line && draw.kind!=Kind::Icon))return false;
    std::vector<std::uint8_t> data;
    word(data,1);plus_record(output,Save,0,data);
    const auto clip=[&](const GuiRect& rect,unsigned mode){
        data.clear();conversion_rect(data,rect);plus_record(output,SetClipRect,mode<<8,data);
    };
    if(draw.clipped)clip(draw.clip,1);
    for(const auto& hole:draw.excluded)clip(hole,4);
    if(draw.transform!=gui_identity){
        data.clear();for(double value:draw.transform)real_word(data,value);
        plus_record(output,SetWorldTransform,0,data);
    }
    const GuiRect rect{draw.x,draw.y,draw.right,draw.bottom};
    const auto argb=[](std::uint32_t color){return 0xff000000U|((color&255)<<16)|(color&0xff00)|((color>>16)&255);};
    if(draw.kind==Kind::Icon){
        // 標準 EMR DIB 解碼後使用 BMPV5 的直式 BGRA，再轉成 EMF+ 的預乘像素。
        const auto& bmp=draw.image;
        if(bmp.size()<138 || emf_get(bmp,10)!=138 || emf_get(bmp,14)!=124 || emf_get(bmp,66)!=0xff000000)return false;
        const auto w=emf_get(bmp,18),h=0U-emf_get(bmp,22);
        if(!w || !h || std::uint64_t{w}*h!=(bmp.size()-138)/4)return false;
        std::vector<std::uint32_t> pixels(static_cast<std::size_t>(w)*h);
        for(std::size_t i=0;i<pixels.size();++i){
            const auto c=emf_get(bmp,138+4*i),alpha=c>>24;
            auto& target=pixels[i];target=alpha<<24;
            for(unsigned shift=0;shift<24;shift+=8)target|=((((c>>shift)&255)*alpha+127)/255)<<shift;
        }
        Image destination;destination.header.type=4;
        bitmap_drawing(output,destination,rect,w,h,pixels,false);
    }else{
        const bool rectangle=draw.kind==Kind::Rectangle;
        if(draw.filled && draw.kind!=Kind::Line){
            data.clear();word(data,argb(draw.fill_color));if(rectangle)word(data,1);
            conversion_rect(data,rect);plus_record(output,rectangle?0x400aU:0x400eU,0x8000,data);
        }
        if(draw.pen_width>0){
            data.clear();word(data,0xdbc01002);word(data,0);word(data,0);word(data,2);real_word(data,draw.pen_width);
            word(data,0xdbc01002);word(data,0);word(data,argb(draw.color));
            plus_record(output,0x4008,0x0201,data);
            data.clear();
            if(draw.kind==Kind::Line){
                word(data,2);for(auto value:rect)real_word(data,value);
                plus_record(output,0x400d,1,data);
            }else{
                if(rectangle)word(data,1);conversion_rect(data,rect);
                plus_record(output,rectangle?0x400bU:0x400fU,1,data);
            }
        }
    }
    data.clear();word(data,1);plus_record(output,Restore,0,data);
    return true;
}

struct ConvertedMetafile {std::vector<std::uint8_t> bytes;bool converted;};
inline ConvertedMetafile convert_emf(const std::vector<std::uint8_t>& source,std::u16string description,bool dual,
                                     unsigned device,unsigned dpi_x,unsigned dpi_y,
                                     std::span<const std::pair<unsigned,unsigned>> settings){
    const auto records=emf_validate(source);
    GuiMetafile result;result.description=std::move(description);emf_begin(result);
    // 沿用原圖的座標、實體畫框、裝置比例與物件表大小。選用的新描述由新標頭持有。
    std::copy_n(source.begin()+8,40,result.bytes.begin()+8);
    std::copy_n(source.begin()+56,4,result.bytes.begin()+56);
    std::copy_n(source.begin()+72,16,result.bytes.begin()+72);
    const auto desc=emf_get(source,64),header=emf_get(source,4);
    if(header>=108 && (!desc || desc>=108))std::copy_n(source.begin()+100,8,result.bytes.begin()+100);
    std::vector<std::uint8_t> fields;
    for(unsigned word_value:{0xdbc01002U,device,dpi_x,dpi_y})word(fields,word_value);
    plus_record(result,0x4001,dual?1U:0U,fields);
    for(const auto& [type,flags]:settings)plus_record(result,type,flags);
    GuiMetafile vectors;
    EmfDecoder decoder;
    const std::span<const std::uint8_t> bytes=source;
    bool converted=true;
    try{
        for(const auto& [at,size]:records){
            const auto rec=bytes.subspan(at,size);
            const auto draws=emf_decode_record(decoder,rec);
            if(emf_get(rec,0)==70){
                const auto count=emf_get(rec,8);
                if(count>=4 && emf_get(rec,12)==0x43494447U){converted=false;break;}
                plus_record(vectors,0x4003,0,rec.subspan(12,count));
            }
            for(const auto& draw:draws)if(!convert_draw(vectors,draw)){converted=false;break;}
            if(!converted)break;
        }
    }catch(const std::domain_error&){converted=false;}
    if(converted){
        append_drawing(result,vectors,{});
        plus_record(result,0x4002,0);
    }else{
        // 文字、特殊 ROP 與尚無 EMF+ 對應的記錄以 GetDC 區段保留原有 GDI 畫面和物件狀態。
        plus_record(result,0x4004,0);
    }
    if(dual || !converted)for(std::size_t i=1;i+1<records.size();++i){
        const auto [at,size]=records[i];const auto rec=bytes.subspan(at,size);
        emf_append(result,std::vector<std::uint8_t>(rec.begin(),rec.end()));
    }
    if(!converted)plus_record(result,0x4002,0);
    const auto [at,size]=records.back();const auto eof=bytes.subspan(at,size);
    emf_append(result,std::vector<std::uint8_t>(eof.begin(),eof.end()));
    emf_put(result.bytes,48,result.bytes.size());emf_put(result.bytes,52,result.records);
    return {std::move(result.bytes),converted};
}
}
