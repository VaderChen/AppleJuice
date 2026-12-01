#pragma once
#include "d3d9_validator.hpp"
#include "x64arm/memory.hpp"
#include <array>
#include <cstring>

namespace x64arm::d3d8_validation {
struct Limits {
    std::uint32_t constants{96},streams{16},stride{UINT32_MAX};
};

// D3D8 將頂點輸入宣告與著色器位元碼分開傳遞，常數與擴充 token 的後續 DWORD 是資料。
inline const char* declaration(const GuestMemory& memory,std::uint64_t address,const Limits& caps,
                               std::bitset<16>& inputs){
    if(!address){inputs.set();return nullptr;}
    enum class Stream { None, Data, Tessellator };
    Stream stream=Stream::None;
    bool missing_data=false;
    std::bitset<16> streams;
    std::uint32_t stride=0;
    constexpr unsigned word_limit=1U<<20;
    for(unsigned at=0;at<word_limit;){
        const auto token=static_cast<std::uint32_t>(memory.load(GuestAddress{address+4ULL*at++},32));
        if(!token)continue;
        const auto kind=token>>29,reg=token&31,subtype=(token>>16)&15;
        if(kind!=2 && kind!=3 && missing_data)return "A vertex stream selector has no data.";
        if(token==UINT32_MAX)return nullptr;
        if(kind==1){
            if(token&0x0ffffff0U)return "Invalid vertex stream selector.";
            const auto index=token&15;
            stream=token&0x10000000U?Stream::Tessellator:Stream::Data;
            if(stream==Stream::Data){
                if(index>=caps.streams || streams.test(index))return "Vertex stream index is unavailable.";
                streams.set(index);
            }else if(index)return "Invalid tessellator stream.";
            stride=0;missing_data=true;
        }else if(kind==2){
            if(stream!=Stream::Data)return "Vertex data requires a stream.";
            unsigned bytes=0;
            if(token&0x10000000U){
                if(token&0x0ff0ffffU)return "Invalid vertex stream skip.";
                bytes=4*subtype;
            }else{
                constexpr std::array<unsigned,8> sizes{4,8,12,16,4,4,4,8};
                if((token&0x0ff0ffe0U) || subtype>=sizes.size() || reg>=inputs.size() || inputs.test(reg))
                    return "Invalid or repeated vertex input.";
                inputs.set(reg);bytes=sizes[subtype];
            }
            if(bytes>caps.stride-stride)return "Vertex stream exceeds the device stride.";
            stride+=bytes;missing_data=false;
        }else if(kind==3){
            const bool uv=(token&0x10000000U)!=0;
            const auto source=(token>>20)&15;
            if(stream!=Stream::Tessellator || (token&0x0f00ffe0U) || reg>=inputs.size() || inputs.test(reg) ||
               (uv?(subtype!=1 || source!=0):(subtype!=2 || !inputs.test(source))))
                return "Invalid tessellator input.";
            inputs.set(reg);missing_data=false;
        }else if(kind==4 || kind==5){
            stream=Stream::None;
            const auto vectors=(token>>25)&15;
            const auto words=kind==4?4*vectors:(token>>24)&31;
            if(kind==4 && ((token&0x01ffff80U) || (token&127)+vectors>caps.constants))
                return "Vertex declaration constant exceeds the device range.";
            if(words>word_limit-at)return "Vertex declaration exceeds its length limit.";
            if(words)memory.check(GuestAddress{address+4ULL*at},words*4,Access::Read);
            at+=words;
        }else return "Unknown vertex declaration token.";
    }
    return "Unterminated vertex declaration.";
}

inline bool pixel_instruction(unsigned op,unsigned minor){
    switch(op){
    case 0:case 1:case 2:case 3:case 4:case 5:case 8:case 18:case 64:case 65:case 66:case 80:case 81:return true;
    case 9:case 88:return minor>=2;
    case 67:case 68:case 69:case 70:case 71:case 72:case 73:case 74:case 76:case 77:return minor<4;
    case 82:case 83:case 85:case 86:return minor==2 || minor==3;
    case 84:return minor==3;
    case 87:case 89:case 0xfffd:return minor==4;
    default:return false;
    }
}

inline std::optional<std::string> program(std::span<const std::uint8_t> code,bool pixel,
                                          const Limits& caps,const std::bitset<16>& inputs){
    if(code.size()<8 || code.size()%4)return "Invalid shader bytecode size.";
    const auto word=[&](std::size_t at){std::uint32_t v;std::memcpy(&v,code.data()+4*at,4);return v;};
    const auto version=word(0),minor=version&255;
    std::bitset<12> temps;
    unsigned position_mask=0,vertex_slots=0,texture_slots=0,arithmetic_slots=0;
    bool phase=false,depth=false,previous_arithmetic=false,reads_color=false;
    for(std::size_t at=1;at<code.size()/4;){
        const auto instruction=word(at),op=instruction&0xffffU;
        const auto length=legacy_shader_instruction_words(version,instruction);
        if(!length || *length>code.size()/4-at)return "Invalid shader instruction length.";
        const auto start=at;at+=*length;
        if(op==0xfffe)continue;
        if(op==0xffff){
            if(instruction!=0xffff)return "Invalid shader end token.";
            if(pixel?!temps.test(0) && !depth:position_mask!=15)return "Shader output is incomplete.";
            break;
        }
        const bool coissue=(instruction&0x40000000U)!=0;
        if((instruction&0xbfff0000U) || (!pixel && coissue))return "Invalid shader instruction flags.";
        if(pixel){
            if(!pixel_instruction(op,minor))return "Instruction is unavailable in this pixel shader model.";
            if(op==0xfffd){
                if(phase || coissue || reads_color)return "Invalid pixel shader phase.";
                phase=true;previous_arithmetic=false;texture_slots=arithmetic_slots=0;
                continue;
            }
        }else if((op>24 || op==18) && op!=78 && op!=79 && op!=81)
            return "Instruction is unavailable in this vertex shader model.";
        const bool texture=(op>=64 && op<=77) || (op>=82 && op<=87);
        if(pixel){
            if(coissue && (!previous_arithmetic || texture || op==81 || !op))return "Invalid paired pixel shader instruction.";
            if(texture)++texture_slots;
            if(op==68)++arithmetic_slots;
            if(!texture && !coissue && op && op!=81)arithmetic_slots+=op==89 || ((op==9 || op==88) && minor<4)?2:1;
            previous_arithmetic=!texture && op && op!=81 && !coissue;
            if(texture_slots>(minor==4?6U:4U) || arithmetic_slots>8)return "Pixel shader instruction budget exceeded.";
        }
        constexpr std::array<unsigned,5> matrix_rows{4,3,4,3,2};
        const auto rows=op>=20 && op<=24?matrix_rows[op-20]:1;
        if(!pixel){
            vertex_slots+=op==81?0:op==14 || op==15?10:op==19?3:rows;
            if(vertex_slots>128)return "Vertex shader instruction budget exceeded.";
        }
        if(!op)continue;
        const auto count=op==81?2U:*length; // def 的後四個 DWORD 為立即數。
        unsigned temp_write=UINT32_MAX;
        std::array<std::uint32_t,4> first_read{UINT32_MAX,UINT32_MAX,UINT32_MAX,UINT32_MAX},second_read=first_read;
        const std::array<unsigned,4> ports=pixel?std::array<unsigned,4>{minor==4?3U:2U,2,2,minor==4?1U:minor<2?2U:3U}:
                                                  std::array<unsigned,4>{3,1,1,1};
        for(unsigned i=1;i<count;++i){
            const auto operand=word(start+i),type=d3d9_validator::Shader::register_type(operand),index=operand&0x7ff;
            const bool dest=i==1,read=!dest || op==65 || op==87;
            if(!(operand&0x80000000U))return "Missing shader register token.";
            if(op==81 && type!=2)return "Constant definition requires a constant register.";
            if(read && type<ports.size() && index!=first_read[type] && index!=second_read[type]){
                if(first_read[type]==UINT32_MAX)first_read[type]=index;
                else if(ports[type]<2)return "Shader register read-port limit exceeded.";
                else if(second_read[type]==UINT32_MAX)second_read[type]=index;
                else if(ports[type]<3)return "Shader register read-port limit exceeded.";
            }
            switch(type){
            case 0:
                if(index>=(pixel?(minor==4?6U:2U):12U))return "Temporary register is out of range.";
                if(read && !temps.test(index))return "Temporary register is read before its first write.";
                if(dest && !read)temp_write=index;
                break;
            case 1:
                if(dest || (pixel?index>=2:index>=inputs.size() || !inputs.test(index)))
                    return "Shader input is unavailable or undeclared.";
                if(pixel)reads_color=true;
                break;
            case 2:{
                const auto limit=pixel?8U:caps.constants;
                const auto needed=!pixel && i==3?rows:1;
                if(pixel && texture && op!=76)return "A texture instruction cannot read a constant here.";
                if((dest && op!=81) || index>=limit || needed>limit-index)return "Shader constant is out of range.";
                break;
            }
            case 3:
                if(pixel){
                    if(index>=(minor==4?6U:4U) || (dest && minor==4 && op!=65))
                        return "Invalid texture register.";
                }else if(index || !dest || op!=1)return "Invalid address register.";
                break;
            case 4:case 5:case 6:
                if(pixel || !dest || index>=(type==4?3U:type==5?2U:8U))return "Invalid vertex shader output.";
                if(type==4 && !index)position_mask|=(operand>>16)&15;
                break;
            default:return "Unknown shader register type.";
            }
        }
        if(temp_write!=UINT32_MAX)temps.set(temp_write);
        if(op==84 || op==87)depth=true;
    }
    return legacy_shader_validation_error(code);
}
}
