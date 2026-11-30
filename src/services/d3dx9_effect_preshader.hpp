#pragma once
#include "d3dx9_constants.hpp"
#include "d3dx9_preshader.hpp"
#include <array>
#include <bit>
#include <cmath>
namespace x64arm::fx9 {
// FX2 ARRAY_SELECTOR 使用標準 CTAB／CLIT／FXLC；每次套用 pass 重新讀取參數。
inline unsigned select_parameter(const Runtime& fx,const Assignment& assignment) {
    if(assignment.kind==1)return fx.find(UINT32_MAX,assignment.parameter);
    if(assignment.kind!=2)throw std::invalid_argument("FX2 不是參數選擇式");
    const auto& payload=assignment.code;const auto size=Program::word(payload,0);
    if(!size || size%4 || size>payload.size()-4)throw std::invalid_argument("FX2 選擇式名稱越界");
    const auto begin=payload.begin()+4,end=begin+size,zero=std::find(begin,end,0);
    if(zero==end)throw std::invalid_argument("FX2 選擇式名稱未結束");
    const unsigned root=fx.find(UINT32_MAX,std::string(begin,zero));
    if(root==UINT32_MAX)throw std::invalid_argument("FX2 選擇式找不到陣列");
    const auto code=std::span(payload).subspan(4+size);
    if(Program::word(code,0)!=0x46580200)throw std::invalid_argument("FX2 preshader 版本無效");
    const d3dx9::Preshader program(code);
    auto registers=program.registers();
    const auto write=[&](unsigned table,unsigned offset,double value){
        if(table<1 || table>7 || offset>=65536)throw std::invalid_argument("FX2 preshader 寫入越界");
        auto& values=registers[table];if(values.size()<=offset)values.resize(offset+1);
        values[offset]=table==5?double(value!=0):table==6?std::nearbyint(value):table==1?value:double(float(value));
    };
    d3dx9::Constants constants(code,true);
    for(auto id:constants.roots){const auto& c=constants.nodes[id];const unsigned node_id=fx.find(UINT32_MAX,c.name);
        if(node_id==UINT32_MAX)throw std::invalid_argument("FX2 preshader 參數不存在");
        const auto& node=fx.nodes[node_id];if(node.type.klass>3 || c.klass>3)throw std::invalid_argument("FX2 preshader 常數型別未支援");
        const auto& bytes=fx.values[node.index]->bytes;const unsigned table=c.set==2?2:c.set==1?6:5;
        for(unsigned e=0;e<std::min(node.type.count(),c.elements);++e)for(unsigned r=0;r<std::min(node.type.rows,c.rows);++r)for(unsigned col=0;col<std::min(node.type.columns,c.columns);++col){
            const unsigned raw=Program::word(bytes,node.offset+4*(e*node.type.rows*node.type.columns+r*node.type.columns+col));
            const double value=node.type.scalar==3?std::bit_cast<float>(raw):node.type.scalar==1?double(raw!=0):double(static_cast<std::int32_t>(raw));
            const unsigned per=c.klass==2?c.rows:c.klass==3?c.columns:1;
            const unsigned offset=c.set==0?c.index+e*c.rows*c.columns+r*c.columns+col:4*(c.index+e*per+(c.klass==3?col:r))+(c.klass==3?r:col);
            write(table,offset,value);
        }
    }
    program.run(registers);
    if(registers[6].empty())throw std::invalid_argument("Missing FX2 selector result");
    const double selected=registers[6][0];if(!std::isfinite(selected) || selected<0 || selected>=static_cast<double>(fx.nodes[root].elements.size()))throw std::invalid_argument("FX2 陣列索引越界");
    return fx.nodes[root].elements[static_cast<unsigned>(selected)];
}
}
