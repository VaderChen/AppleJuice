#pragma once
#include "x64arm/gl_draw_indices.hpp"
#include <cstdint>
#include <span>
#include <vector>

namespace x64arm {
struct GlFeedbackDrawPlan {
    std::vector<std::uint32_t> invocations,gather;
};

constexpr unsigned gl_feedback_primitive(unsigned mode){
    if(mode==0)return 0;
    if(mode<=3)return 1;
    if(mode<=6)return 4;
    return UINT32_MAX;
}

// 只執行原始頂點順序；條帶重用及重啟分段由第二階段依圖元順序讀取結果。
inline GlFeedbackDrawPlan gl_feedback_draw_plan(unsigned mode,unsigned first,unsigned count,
                                               std::span<const std::uint32_t> indices={}){
    GlFeedbackDrawPlan result;
    if(gl_feedback_primitive(mode)==UINT32_MAX || (!indices.empty() && indices.size()<count))return result;
    const auto append_segment=[&](unsigned begin,unsigned end){
        gl_visit_primitives(mode,begin,end,false,[&](std::span<const unsigned> corners,unsigned){
            result.gather.insert(result.gather.end(),corners.begin(),corners.end());
        });
    };
    result.invocations.reserve(count);
    unsigned begin=0;
    for(unsigned index=0;index<count;++index){
        const auto vertex=indices.empty()?first+index:indices[index];
        if(!indices.empty() && vertex==UINT32_MAX){
            const auto end=static_cast<unsigned>(result.invocations.size());
            append_segment(begin,end);
            begin=end;
        }else result.invocations.push_back(vertex);
    }
    append_segment(begin,static_cast<unsigned>(result.invocations.size()));
    return result;
}

constexpr std::uint64_t gl_feedback_complete_vertices(std::uint64_t available,std::uint64_t requested,unsigned primitive){
    const unsigned width=primitive==0?1U:primitive==1?2U:3U;
    const auto admitted=std::min(available,requested);
    return admitted-admitted%width;
}
}
