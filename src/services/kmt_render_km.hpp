#pragma once

#include "kmt_queued_dib.hpp"
#include <map>

namespace x64arm {
class KmtRenderKmBatch {
    enum class Op : std::uint32_t { bitblt=1, fill, alpha, stretch, escape, transparent, clear_type };
    struct Image {
        KmtQueuedDib dib;
        std::uint64_t address;
        bool writable{};
    };
    struct Draw {
        std::uint64_t dst{},src{},gamma{};
        GuiRect destination{},source{};
        std::vector<GuiRect> clips;
        std::uint32_t fill{},rop{0xcc},blend{UINT32_MAX},key{UINT32_MAX},stretch_mode{3};
        bool coverage{};
        std::uint32_t uncorrected{},gamma_row{};
    };
    std::map<std::uint64_t,Image> images_;
    std::vector<Draw> draws_;

    static std::uint32_t rgba(std::uint32_t argb){
        return (argb&0xff00ff00U)|((argb&255U)<<16)|((argb>>16)&255U);
    }
    static GuiRect bounds(const KmtQueuedDib& dib){
        return {0,0,static_cast<std::int32_t>(dib.width),static_cast<std::int32_t>(dib.height)};
    }
    static bool contains(const GuiRect& box,const GuiRect& rect){
        return rect[0]>=box[0] && rect[1]>=box[1] && rect[2]<=box[2] && rect[3]<=box[3];
    }
    static bool ordered(const GuiRect& rect){
        const auto width=std::int64_t{rect[2]}-rect[0],height=std::int64_t{rect[3]}-rect[1];
        return width>0 && width<=INT32_MAX && height>0 && height<=INT32_MAX;
    }

public:
    std::uint32_t capture(GuestMemory& memory,const GuiState& gui,std::span<const std::uint32_t> allocations,
                          std::uint64_t commands,std::uint32_t length,bool x86){
        constexpr std::uint32_t invalid=0xc000000dU, unsupported=0xc00000bbU;
        const auto unit=x86?4U:8U;
        const auto bits=static_cast<std::uint8_t>(unit*8);
        const auto word=[&](std::uint64_t at){return static_cast<std::uint32_t>(memory.load(GuestAddress{at},32));};
        const auto rect=[&](std::uint64_t at){
            GuiRect value{};
            for(unsigned i=0;i<value.size();++i)value[i]=static_cast<std::int32_t>(word(at+i*4));
            return value;
        };
        const auto surface=[&](std::uint32_t index,bool gamma=false){
            const auto& allocation=gui.kmt_allocations.at(allocations[index]);
            const auto& storage=allocation.backing;
            if(!storage || storage->decommitted || storage->repurposed)return std::uint64_t{0};
            const auto id=kmt_allocation_bitmap(gui,*storage);
            if(!id)return id;
            const auto& bitmap=gui.bitmaps.at(id);
            const auto& masks=bitmap.dib_masks;
            if(gamma){
                if(bitmap.bits_per_pixel!=8 || bitmap.width!=512 || bitmap.height!=16)return std::uint64_t{0};
            }else if(bitmap.bits_per_pixel!=32 || masks[0]!=0xff0000U || masks[1]!=0xff00U || masks[2]!=0xffU ||
                     (masks[3] && masks[3]!=0xff000000U))return std::uint64_t{0};
            if(!images_.contains(id)){
                images_.emplace(id,Image{{{},bitmap.width,bitmap.height,bitmap.stride,bitmap.signed_height<0,
                                         bitmap.bits_per_pixel,masks,{}},bitmap.dib_address});
            }
            return id;
        };

        memory.check(GuestAddress{commands},length,Access::Read);
        for(std::uint64_t offset=0;offset<length;){
            if(length-offset<8)return invalid;
            const auto opcode=static_cast<Op>(word(commands+offset));
            const auto size=word(commands+offset+4);
            if(size<8 || size>length-offset || (size&3U))return invalid;
            const auto data=commands+offset+8;
            offset+=size;
            if(opcode==Op::escape)continue; // 保留記錄依 CommandSize 略過。
            const bool fill=opcode==Op::fill,transparent=opcode==Op::transparent,clear_type=opcode==Op::clear_type;
            if(!fill && !transparent && !clear_type && opcode!=Op::bitblt && opcode!=Op::alpha && opcode!=Op::stretch)return unsupported;
            const unsigned clips_at=fill?20:transparent?44:clear_type?48:40;
            // NumSubRects 後的指標依客體 ABI 對齊。
            const unsigned list_at=(clips_at+4+unit-1)&~(unit-1);
            const unsigned tail=list_at+unit;
            if(size<8+tail+(opcode==Op::bitblt?12U:8U))return invalid;
            const bool stretch=opcode==Op::stretch;
            const auto dst_index=word(data+(fill?16:clear_type?28:stretch?32:36));
            const auto src_index=fill?0:word(data+(clear_type?24:stretch?36:32));
            if(dst_index>=allocations.size() || (!fill && src_index>=allocations.size()))return invalid;
            Draw draw;
            draw.dst=surface(dst_index);
            draw.src=fill?0:surface(src_index);
            if(!draw.dst || (!fill && !draw.src))return unsupported;
            auto& dst=images_.at(draw.dst);
            const auto* src=fill?nullptr:&images_.at(draw.src);
            draw.destination=rect(data+((fill || clear_type)?0:16));
            if(!ordered(draw.destination))return invalid;
            if(clear_type){
                const auto scratch=word(data+16),gamma_index=word(data+20),gamma_row=word(data+44);
                if(scratch!=UINT32_MAX && scratch>=allocations.size())return invalid;
                if(gamma_row!=UINT32_MAX){
                    if(gamma_row>=16 || gamma_index>=allocations.size())return invalid;
                    draw.gamma=surface(gamma_index,true);
                    if(!draw.gamma)return unsupported;
                    draw.gamma_row=gamma_row;
                }
                for(unsigned axis=0;axis<2;++axis){
                    const auto delta=static_cast<std::int32_t>(word(data+32+4*axis));
                    const auto begin=std::int64_t{draw.destination[axis]}+delta,end=std::int64_t{draw.destination[axis+2]}+delta;
                    if(begin<INT32_MIN || end>INT32_MAX)return invalid;
                    draw.source[axis]=static_cast<std::int32_t>(begin);
                    draw.source[axis+2]=static_cast<std::int32_t>(end);
                }
                draw.coverage=true;
                draw.fill=rgba(word(data+40));
                draw.uncorrected=rgba(word(data+tail+4));
            }else if(src){
                draw.source=rect(data);
                if(!ordered(draw.source))return invalid;
                if(opcode==Op::bitblt){
                    for(unsigned axis=0;axis<2;++axis)
                        if(draw.destination[axis+2]-draw.destination[axis]!=draw.source[axis+2]-draw.source[axis])return invalid;
                }else if(!contains(bounds(src->dib),draw.source))return invalid;
            }

            unsigned mirror=0;
            if(fill || opcode==Op::bitblt){
                constexpr std::array fill_rops{0xccU,0x66U,0x99U,0x55U,0x88U,0xeeU};
                constexpr std::array bit_rops{0xccU,0x66U,0x88U,0xeeU};
                const auto rop_at=data+tail+(fill?4U:0U);
                const auto operation=memory.load(GuestAddress{rop_at},16);
                const auto last=(fill?fill_rops.size():bit_rops.size())+1;
                if(!operation || operation>last)return invalid;
                if(operation==last){
                    const auto table=static_cast<std::uint32_t>(memory.load(GuestAddress{rop_at+2},16));
                    if(table>255)return invalid;
                    // 填色只有 P／D，複製只有 S／D。仍可用同一個 Metal ROP3 運算。
                    if(fill){
                        if((table^(table>>2))&0x33U)return unsupported;
                        draw.rop=((table&3U)|((table>>2)&12U))*0x11U;
                    }else{
                        if((table^(table>>4))&15U)return unsupported;
                        draw.rop=table;
                    }
                }else draw.rop=fill?fill_rops[operation-1]:bit_rops[operation-1];
                if(dst.dib.masks[3])draw.rop|=RasterBlit::apply_rop_to_alpha;
                if(fill)draw.fill=rgba(word(data+tail));
                else{
                    const auto dst_pitch=word(data+tail+8);
                    if(dst_pitch && dst_pitch!=dst.dib.stride)return invalid;
                }
            }else if(opcode==Op::alpha){
                const auto alpha=static_cast<std::uint32_t>(memory.load(GuestAddress{data+tail},8));
                const auto per_pixel=memory.load(GuestAddress{data+tail+1},8);
                if(per_pixel>1 || (per_pixel && !src->dib.masks[3]))return invalid;
                draw.blend=(alpha<<16)|(per_pixel?0x01000000U:0U);
            }else if(stretch){
                const auto mode=word(data+tail);
                draw.stretch_mode=mode&0xffffU;
                if((mode&~0x3ffffU) || draw.stretch_mode<1 || draw.stretch_mode>3)return invalid;
                mirror=mode>>16;
            }else if(transparent){
                const auto flags=word(data+tail);
                if(flags&~1U)return invalid;
                draw.key=rgba(word(data+40));
                if(flags&1U)draw.rop|=RasterBlit::match_key_alpha;
                else draw.key&=0xffffffU;
            }
            if(src){
                const auto pitch=word(data+tail+(clear_type?0:4));
                if(pitch && pitch!=src->dib.stride)return invalid;
            }

            const auto count=word(data+clips_at);
            if(count>16384)return unsupported;
            if(count){
                const auto list=memory.load(GuestAddress{data+list_at},bits);
                if(!list)return invalid;
                memory.check(GuestAddress{list},count*16,Access::Read);
                draw.clips.reserve(count);
                for(unsigned i=0;i<count;++i){
                    const auto clip=rect(list+i*16);
                    if(!ordered(clip) || !contains(draw.destination,clip) || !contains(bounds(dst.dib),clip))return invalid;
                    draw.clips.push_back(clip);
                }
            }else{
                const auto extent=bounds(dst.dib);
                const GuiRect clip{std::max(draw.destination[0],extent[0]),std::max(draw.destination[1],extent[1]),
                                   std::min(draw.destination[2],extent[2]),std::min(draw.destination[3],extent[3])};
                if(ordered(clip))draw.clips.push_back(clip);
            }
            if(opcode==Op::bitblt || clear_type)for(const auto& clip:draw.clips){
                const auto extent=bounds(src->dib);
                for(unsigned axis=0;axis<2;++axis){
                    const auto delta=std::int64_t{draw.source[axis]}-draw.destination[axis];
                    if(clip[axis]+delta<0 || clip[axis+2]+delta>extent[axis+2])return invalid;
                }
            }
            if(mirror&1U)std::swap(draw.source[0],draw.source[2]);
            if(mirror&2U)std::swap(draw.source[1],draw.source[3]);
            if(!draw.clips.empty()){
                dst.writable=true;
                draws_.push_back(std::move(draw));
            }
        }
        for(auto& [id,image]:images_){
            const auto bytes=std::size_t(image.dib.stride)*image.dib.height;
            const GuestAddress address{image.address};
            if(image.writable)memory.check(address,bytes,Access::Read);
            image.dib.pages=memory.pin_data_pages(address,bytes,image.writable?Access::Write:Access::Read);
        }
        return 0;
    }

    void execute() const {
        std::map<std::uint64_t,std::shared_ptr<RasterSurface>> surfaces;
        std::map<std::pair<std::uint64_t,std::uint32_t>,std::shared_ptr<RasterSurface>> gamma_rows;
        const auto surface=[&](std::uint64_t id){
            auto& raster=surfaces[id];
            if(!raster){
                const auto& dib=images_.at(id).dib;
                raster=dib.upload();
                raster->set_dib_alpha(dib.masks[3]!=0);
            }
            return raster;
        };
        const auto gamma_surface=[&](const Draw& draw)->RasterSurface*{
            if(!draw.gamma)return nullptr;
            auto& raster=gamma_rows[{draw.gamma,draw.gamma_row}];
            if(!raster){
                const auto& dib=images_.at(draw.gamma).dib;
                const auto bytes=dib.read_bytes();
                std::array<std::uint32_t,512> row{};
                // P8 gamma 配置保存查表值，逐位元組取值，與 DIB 色盤無關。
                std::copy_n(bytes.data()+dib.row_offset(draw.gamma_row),row.size(),row.data());
                raster=make_hardware_raster(row.size(),1,row);
                if(!raster)throw std::runtime_error("KMT 無法建立 gamma 查表表面");
            }
            return raster.get();
        };
        for(const auto& draw:draws_){
            const auto dst=surface(draw.dst);
            auto src=draw.src?surface(draw.src):make_hardware_raster(1,1);
            RasterBlit options;
            options.operation=draw.rop;
            options.transparent=draw.key;
            GuiRect source=draw.source;
            if(!draw.src){
                if(!src)throw std::runtime_error("KMT 無法建立填色來源");
                src->upload(std::span(&draw.fill,1),true);
                options.operation|=RasterBlit::repeat_source;
                source={0,0,1,1};
            }else if(src==dst && draw.clips.size()>1){
                // 同一筆重疊複製的子矩形須讀取同一份舊像素。
                auto copy=make_hardware_raster(src->width(),src->height());
                if(!copy)throw std::runtime_error("KMT 無法暫存重疊來源");
                copy->set_dib_alpha(true);
                const auto whole=bounds(images_.at(draw.src).dib);
                copy->blit(*src,whole,whole,GuiDc{},UINT32_MAX);
                src=std::move(copy);
            }
            GuiDc dc;
            dc.clipped=true;
            dc.stretch_mode=draw.stretch_mode;
            const RasterCoverageBlend coverage{draw.fill,draw.uncorrected,gamma_surface(draw)};
            for(const auto& clip:draw.clips){
                dc.clip=clip;
                if(draw.coverage)blend_raster_coverage(*dst,*src,draw.destination,source,dc,coverage);
                else dst->blit(*src,draw.destination,source,dc,draw.blend,options);
            }
        }
        for(const auto& [id,image]:images_)if(image.writable){
            const auto& dib=image.dib;
            const auto pixels=surfaces.at(id)->snapshot();
            auto bytes=dib.read_bytes(); // 保留列填充及 X8 的未用位元。
            const DibRowCodec codec(dib.depth,dib.masks);
            for(unsigned y=0;y<dib.height;++y){
                if(!codec.encode(std::span(pixels.pixels).subspan(std::size_t(y)*dib.width,dib.width),
                                 std::span(bytes).subspan(dib.row_offset(y),dib.stride),true))
                    throw std::runtime_error("KMT 輸出掃描列格式不符");
            }
            if(!write_kmt_pinned_bytes(dib.pages,bytes))throw std::runtime_error("KMT 無法寫回已釘選的映射");
        }
    }
};
}
