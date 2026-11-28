#pragma once
#include "crt_ieee_simd_context.h"
#include "crt_ieee_sse.hpp"
#include <algorithm>

namespace x64arm::crt_ieee {
static_assert(sizeof(IeeeSimdContext)==72);

inline unsigned gpr_offset(Gpr reg,bool x86) {
    constexpr std::array<unsigned,8> i386{176,172,168,164,196,180,160,156};
    auto index=static_cast<unsigned>(reg);
    return x86 ? i386.at(index) : 120+index*8;
}
inline DecodeResult decode_saved_instruction(const GuestMemory& memory,GuestAddress pc,bool vc9) {
    Decoder decoder(memory.execution_mode(),false);
    std::array<std::uint8_t,15> buffer{};
    std::size_t size=0;
    // 錯誤位址可位於可讀資料或跨映射邊界。只在解碼器需要更多位元組時續讀。
    while(size<buffer.size()){
        auto address=pc.value+size;
        if(memory.execution_mode()==ExecutionMode::X86)address=static_cast<std::uint32_t>(address);
        auto part=memory.readable_prefix(GuestAddress{address},buffer.size()-size);
        if(part.empty())break;
        std::copy(part.begin(),part.end(),buffer.begin()+size);
        size+=part.size();
        if(vc9){
            // VC9 只解傳統 0F 編碼。Win64 將 REX 計入長度，但以低八個暫存器與原始寬度取值。
            for(auto& prefix:std::span{buffer}.first(size)){
                if(prefix==0x0f)break;
                if(prefix==0xf2 || prefix==0xf3 || prefix==0x66)continue;
                if(memory.execution_mode()==ExecutionMode::X64 && (prefix&0xf0)==0x40){
                    prefix=0x40;
                    continue;
                }
                return {DecodeStatus::Unsupported,{},{}};
            }
        }
        auto result=decoder.decode(std::span{buffer}.first(size),pc);
        if(result.status!=DecodeStatus::Incomplete || size==buffer.size())return result;
    }
    return decoder.decode(std::span{buffer}.first(size),pc);
}
inline bool two_inputs(unsigned op) {
    return (op>=43 && op<=50) || (op>=53 && op<=60) || (op>=67 && op<=69) ||
           (op>=72 && op<=80) || (op>=83 && op<=90) || (op>=104 && op<=106) || op==109;
}
inline std::optional<IeeeSimdContext> read_simd_context(const GuestMemory& memory,
            const GuestState& calling_thread,std::uint64_t context,bool vc9=false) {
    const bool x86=memory.execution_mode()==ExecutionMode::X86;
    const std::uint8_t word=x86?32:64;
    const auto load=[&](unsigned offset,std::uint8_t bits){return memory.load(GuestAddress{context+offset},bits);};
    if(x86 && (load(0,32)&0x10020)!=0x10020)return {};
    const GuestAddress pc{load(x86?184:248,word)};
    const auto decoded=decode_saved_instruction(memory,pc,vc9);
    if(decoded.status!=DecodeStatus::Ok)return {};
    const auto& i=decoded.instruction;
    const auto form=describe_sse(i);
    if(!form || i.avx_form!=AvxForm::None)return {};
    const auto next=x86 ? std::uint64_t{static_cast<std::uint32_t>(pc.value+i.length)} : pc.value+i.length;
    const auto address_of=[&](const Operand& o)->std::uint64_t {
        if(o.kind==OperandKind::Register)return context+gpr_offset(o.reg.index,x86);
        if(o.kind==OperandKind::VectorRegister)return context+(x86?364:416)+16*o.vector_index;
        if(o.kind==OperandKind::MmxRegister){
            // FXSAVE 依 ST(i) 儲存，而 MMn 依實體暫存器編號存取。
            const unsigned fx=x86?204:256;
            unsigned top=(load(fx+2,16)>>11)&7;
            return context+fx+32+16*((o.vector_index-top)&7);
        }
        GuestState saved{};
        saved.fs_base=calling_thread.fs_base;
        saved.gs_base=calling_thread.gs_base;
        for(const auto& reg:{o.memory.base,o.memory.index})
            if(reg)saved.reg(reg->index)=load(gpr_offset(reg->index,x86),word);
        return effective_address(o,i,saved,GuestAddress{next}).value;
    };
    const unsigned op=form->operation;
    const bool flags=i.opcode==Opcode::FpCompare || i.opcode==Opcode::FpCompareQuiet;
    const bool mask=i.opcode==Opcode::FpMaskScalar || i.opcode==Opcode::FpMaskPacked;
    const auto source=address_of(i.operands[1]), target=address_of(i.operands[0]);
    const auto width=[](Format f){return f==Format::F64 || f==Format::I64 ? 8u : 4u;};
    const unsigned clear=(op==97 || op==102 || op==103) ? 8u :
        (!x86 && i.operands[0].kind==OperandKind::Register && i.operands[0].width==32 ? 4u : 0u);
    const auto immediate=i.operand_count==3 ? static_cast<unsigned>(i.operands[2].immediate) : 0;
    return IeeeSimdContext{two_inputs(op)?target:0,source,flags?context+(x86?192:68):target,next,
        op,form->lanes,immediate,form->input==Format::I64 || form->result==Format::I64 ? 64u : 32u,
        static_cast<unsigned>(form->input),static_cast<unsigned>(form->result),width(form->input),
        mask?width(form->input):width(form->result),clear,static_cast<unsigned>(flags)};
}
}
