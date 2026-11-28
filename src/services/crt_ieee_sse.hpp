#pragma once
#include "x64arm/decoder.hpp"
#include <optional>

namespace x64arm::crt_ieee {
// _FP_OPERATION_CODE 以個別指令區分 SSE 的 scalar、packed 及截斷轉換。
// 使用 SDK 已解出的操作與運算元寬度，保留 REX.W 所指定的整數寬度。
enum class Format : unsigned { F32=0, F64=1, I32=5, I64=6, Compare=11 };
enum class LaneOrder { Parallel, Alternating, Horizontal, Dot };
struct SseForm {
    unsigned operation;
    Format input, result;
    unsigned lanes;
    LaneOrder order=LaneOrder::Parallel;
};
inline std::optional<SseForm> describe_sse(const Instruction& i) {
    if (i.operand_count<2 || (i.width!=32 && i.width!=64)) return {};
    const bool wide=i.width==64;
    const Format fp=wide ? Format::F64 : Format::F32;
    const unsigned packed=wide ? 2 : 4;
    auto pair=[&](unsigned single,unsigned dbl,bool scalar) -> SseForm {
        return {(wide ? dbl : single)+unsigned(scalar),fp,fp,scalar ? 1u : packed};
    };
    switch(i.opcode){
    case Opcode::FpAdd: case Opcode::FpPackedAdd: return pair(43,73,i.opcode==Opcode::FpAdd);
    case Opcode::FpSub: case Opcode::FpPackedSub: return pair(45,75,i.opcode==Opcode::FpSub);
    case Opcode::FpMul: case Opcode::FpPackedMul: return pair(47,77,i.opcode==Opcode::FpMul);
    case Opcode::FpDiv: case Opcode::FpPackedDiv: return pair(49,79,i.opcode==Opcode::FpDiv);
    case Opcode::FpSqrt: case Opcode::FpPackedSqrt: return pair(51,81,i.opcode==Opcode::FpSqrt);
    case Opcode::FpMax: case Opcode::FpPackedMax: return pair(53,83,i.opcode==Opcode::FpMax);
    case Opcode::FpMin: case Opcode::FpPackedMin: return pair(55,85,i.opcode==Opcode::FpMin);
    case Opcode::FpMaskPacked: case Opcode::FpMaskScalar:{
        auto f=pair(57,87,i.opcode==Opcode::FpMaskScalar); f.result=Format::Compare; return f;
    }
    case Opcode::FpCompare: case Opcode::FpCompareQuiet:
        return SseForm{(wide?89u:59u)+unsigned(i.opcode==Opcode::FpCompareQuiet),fp,Format::Compare,1};
    case Opcode::FpRound: case Opcode::FpPackedRound: return pair(70,107,i.opcode==Opcode::FpRound);
    case Opcode::FpDotProduct: return SseForm{wide?109u:72u,fp,fp,packed,LaneOrder::Dot};
    case Opcode::FpPackedAddSub: return SseForm{wide?104u:67u,fp,fp,packed,LaneOrder::Alternating};
    case Opcode::FpPackedHorizontalAdd: case Opcode::FpPackedHorizontalSub:
        return SseForm{(wide?105u:68u)+unsigned(i.opcode==Opcode::FpPackedHorizontalSub),fp,fp,
                       packed,LaneOrder::Horizontal};
    case Opcode::FpFromMmx:
        if(!wide) return SseForm{61,Format::I32,fp,2};
        break;
    case Opcode::FpFromInt:
        if(!wide) return SseForm{62,i.operands[1].width==64?Format::I64:Format::I32,fp,1};
        break;
    case Opcode::FpToMmx: case Opcode::FpTruncToMmx:
        return SseForm{(wide?91u:63u)+(i.opcode==Opcode::FpTruncToMmx?2u:0u),fp,Format::I32,2};
    case Opcode::FpToInt: case Opcode::FpTruncToInt:
        return SseForm{(wide?92u:64u)+(i.opcode==Opcode::FpTruncToInt?2u:0u),fp,
                       i.operands[0].width==64?Format::I64:Format::I32,1};
    case Opcode::FpPackedWiden: return SseForm{95,Format::F32,Format::F64,2};
    case Opcode::FpWiden: return SseForm{96,Format::F32,Format::F64,1};
    case Opcode::FpPackedNarrow: return SseForm{97,Format::F64,Format::F32,2};
    case Opcode::FpNarrow: return SseForm{98,Format::F64,Format::F32,1};
    case Opcode::FpPackedFromInt:
        if(!wide) return SseForm{99,Format::I32,Format::F32,4};
        break;
    case Opcode::FpPackedToInt: case Opcode::FpPackedTruncToInt:
        return SseForm{(wide?102u:100u)+unsigned(i.opcode==Opcode::FpPackedToInt),fp,Format::I32,packed};
    default:break;
    }
    return {};
}
}
