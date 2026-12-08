#pragma once

#include "x64arm/graphics_index_range.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <numeric>
#include <optional>
#include <vector>

namespace x64arm {

// 索引繪製參數在既有欄位之後加上頂點與實例基址。舊呼叫預設為零。
inline std::int32_t gl_draw_base_vertex(std::span<const std::uint64_t> args){
    return args.size()>5?std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(args[5])):0;
}
inline std::uint32_t gl_draw_base_instance(std::span<const std::uint64_t> args){
    return args.size()>6?static_cast<std::uint32_t>(args[6]):0;
}
// 用 64 位元保存「索引 + 1」，使停用狀態與 0xffffffff 均有獨立表示。
inline constexpr bool gl_is_restart(std::uint32_t index,std::uint64_t restart){
    return std::uint64_t{index}+1==restart;
}
inline std::uint64_t gl_draw_restart(std::span<const std::uint64_t> args){return args.size()>7?args[7]:0;}
inline bool gl_draw_array_indices(std::span<const std::uint64_t> args){return args.size()>8 && args[8]!=0;}
inline std::uint32_t gl_draw_id(std::span<const std::uint64_t> args){return args.size()>9?static_cast<std::uint32_t>(args[9]):0;}
// 非零值為間接指令的緩衝區位移加一，保留位移零的原生路徑。
inline std::uint64_t gl_draw_indirect_offset(std::span<const std::uint64_t> args){return args.size()>10?args[10]:0;}

inline std::uint32_t gl_index_at(std::span<const std::uint8_t> bytes,std::size_t offset,unsigned width){
    std::uint32_t raw=0;
    std::memcpy(&raw,bytes.data()+offset,width);
    return raw;
}

struct GlIndexRange {
    GraphicsIndexRange adjusted;
    bool native_indices;
    bool has_restart{};
    bool has_vertices{true};
};

inline std::optional<GlIndexRange> gl_index_range(std::span<const std::uint8_t> bytes,unsigned width,std::int32_t base,std::uint64_t restart=0){
    if(bytes.empty())return GlIndexRange{{},false,false,false};
    GraphicsIndexRange raw;
    if(width==1){
        const auto extremes=std::minmax_element(bytes.begin(),bytes.end());
        raw={*extremes.first,*extremes.second};
    }else raw=graphics_index_range(bytes,width);

    const auto sentinel=width==2?UINT32_C(0xffff):UINT32_MAX;
    if(restart>raw.minimum && restart<=std::uint64_t{raw.maximum}+1){
        GlIndexRange range{{UINT32_MAX,0},width>=2,false,false};
        for(std::size_t offset=0;offset<bytes.size();offset+=width){
            const auto index=gl_index_at(bytes,offset,width);
            if(gl_is_restart(index,restart)){
                range.has_restart=true;
                range.native_indices&=index==sentinel;
                continue;
            }
            const auto effective=std::int64_t{index}+base;
            if(effective<0)return std::nullopt;
            range.native_indices&=index!=sentinel && effective<=UINT32_MAX;
            const auto value=static_cast<std::uint32_t>(effective);
            range.adjusted.minimum=std::min(range.adjusted.minimum,value);
            range.adjusted.maximum=std::max(range.adjusted.maximum,value);
            range.has_vertices=true;
        }
        return range;
    }

    const auto lo=std::int64_t{raw.minimum}+base,hi=std::int64_t{raw.maximum}+base;
    if(lo<0)return std::nullopt;
    if(hi<=UINT32_MAX){
        // Metal 的索引重啟值保留為全 1，OpenGL 在未啟用重啟時仍可用作原始索引。
        return GlIndexRange{{static_cast<std::uint32_t>(lo),static_cast<std::uint32_t>(hi)},width>=2 && raw.maximum!=sentinel};
    }
    if(lo>UINT32_MAX)return GlIndexRange{{static_cast<std::uint32_t>(lo),static_cast<std::uint32_t>(hi)},false};

    // 32 位元加法跨越邊界時，實際的最小和最大值不一定是原始端點。
    GraphicsIndexRange wrapped{UINT32_MAX,0};
    for(std::size_t offset=0;offset<bytes.size();offset+=width){
        const auto value=gl_index_at(bytes,offset,width)+static_cast<std::uint32_t>(base);
        wrapped.minimum=std::min(wrapped.minimum,value);
        wrapped.maximum=std::max(wrapped.maximum,value);
    }
    return GlIndexRange{wrapped,false};
}

// 組裝一段 OpenGL 圖元。條帶的繞向與指定頂點是兩個獨立的決定，
// 四邊形與多邊形保留原邊界，供繪製、選取及回饋共用。
template<class Emit>
void gl_visit_primitives(unsigned mode,unsigned begin,unsigned end,bool last,const Emit& emit){
    const auto size=end-begin;
    const auto line=[&](unsigned a,unsigned b){emit(std::array{a,b},last?b:a);};
    switch(mode){
    case 0:
        for(unsigned i=begin;i<end;++i)emit(std::array{i},i);
        break;
    case 1:
        for(unsigned i=begin;i+1<end;i+=2)line(i,i+1);
        break;
    case 2:case 3:
        for(unsigned i=begin+1;i<end;++i)line(i-1,i);
        if(mode==2 && size>=2)line(end-1,begin);
        break;
    case 4:
        for(unsigned i=begin;i+2<end;i+=3)emit(std::array{i,i+1,i+2},last?i+2:i);
        break;
    case 5:
        for(unsigned i=begin;i+2<end;++i){
            const bool odd=(i-begin)%2!=0;
            emit(std::array{i+odd,i+!odd,i+2},last?i+2:i);
        }
        break;
    case 6:
        for(unsigned i=begin+2;i<end;++i)emit(std::array{begin,i-1,i},last?i:i-1);
        break;
    case 7:
        for(unsigned i=begin;i+3<end;i+=4)emit(std::array{i,i+1,i+2,i+3},last?i+3:i);
        break;
    case 8:
        for(unsigned i=begin;i+3<end;i+=2)emit(std::array{i,i+1,i+3,i+2},last?i+3:i);
        break;
    case 9:
        if(size>=3){
            std::vector<unsigned> polygon(size);
            std::iota(polygon.begin(),polygon.end(),begin);
            emit(polygon,begin);
        }
        break;
    }
}

// Metal 取第一個頂點的 flat 值。循環移動三角形而保留繞向；
// 平面著色的四邊形由包含指定頂點的對角線分割。
template<class Emit>
void gl_emit_raster_vertices(std::span<const unsigned> vertices,unsigned provoking,bool flat,const Emit& emit){
    const auto first=flat?static_cast<std::size_t>(std::find(vertices.begin(),vertices.end(),provoking)-vertices.begin()):0;
    const auto vertex=[&](std::size_t i){return vertices[(first+i)%vertices.size()];};
    if(vertices.size()<=3){
        for(std::size_t i=0;i<vertices.size();++i)emit(vertex(i));
    }else for(std::size_t i=2;i<vertices.size();++i){
        emit(vertex(0));
        emit(vertex(i-1));
        emit(vertex(i));
    }
}

} // namespace x64arm
