# SM4／SM5 的雙目的整數指令與少用指令：乘積高 32 位元、進借位、無號除法、umad、msad、取樣點位置。
# HLSLcc 原本不解碼或不產碼（目的暫存器保留舊值），除以零與「目的和來源共用暫存器」也沒有依 D3D 規定處理。
x64arm_hlslcc_patch(decode.cpp
  [==[        case OPCODE_DFMA:
        case OPCODE_IMUL:
        {
            psInst->ui32NumOperands = 4;

            if (eOpcode == OPCODE_IMUL || eOpcode == OPCODE_UDIV)
            {]==]
  [==[        case OPCODE_DFMA:
        case OPCODE_IMUL:
        case OPCODE_UMUL:
        case OPCODE_UMAD:
        case OPCODE_UADDC:
        case OPCODE_USUBB:
        case OPCODE_MSAD:
        {
            psInst->ui32NumOperands = 4;

            if (eOpcode == OPCODE_IMUL || eOpcode == OPCODE_UMUL || eOpcode == OPCODE_UDIV || eOpcode == OPCODE_UADDC || eOpcode == OPCODE_USUBB)
            {]==])
x64arm_hlslcc_patch(decode.cpp
  [==[        case OPCODE_MSAD:
        default:
        {
            ASSERT(0);]==]
  [==[        case OPCODE_SAMPLE_POS:
        {
            psInst->ui32NumOperands = 3;
            for (int x64Index = 0; x64Index < 3; ++x64Index)
                ui32OperandOffset += DecodeOperand(pui32Token + ui32OperandOffset, &psInst->asOperands[x64Index]);
            break;
        }
        default:
        {
            ASSERT(0);]==])
x64arm_hlslcc_patch(DataTypeAnalysis.cpp
  [==[                case OPCODE_UADDC:
                case OPCODE_USUBB:
]==]
  [==[                case OPCODE_UADDC:
                case OPCODE_USUBB:
                case OPCODE_MSAD:
]==])
x64arm_hlslcc_patch(DataTypeAnalysis.cpp
  [==[                case OPCODE_SAMPLE_POS:
                    MarkOperandAs(&psInst->asOperands[0], SVT_FLOAT, aeTempVecType);
]==]
  [==[                case OPCODE_SAMPLE_POS:
                    MarkOperandAs(&psInst->asOperands[0], SVT_FLOAT, aeTempVecType);
                    MarkOperandAs(&psInst->asOperands[2], SVT_UINT, aeTempVecType);
]==])
x64arm_hlslcc_patch(Instruction.cpp
  [==[        case OPCODE_SAMPLE_INFO:
            return &psInst->asOperands[1];
]==]
  [==[        case OPCODE_SAMPLE_INFO:
        case OPCODE_SAMPLE_POS:
            return &psInst->asOperands[1];
]==])
x64arm_hlslcc_patch(Instruction.cpp
  [==[        case OPCODE_UADDC:
        case OPCODE_UBFE:
]==]
  [==[        case OPCODE_UADDC:
        case OPCODE_MSAD:
        case OPCODE_UBFE:
]==])
x64arm_hlslcc_patch(toMetalOperand.cpp
  [==[case OPCODE_UADDC: case OPCODE_USUBB: case OPCODE_BFI:]==]
  [==[case OPCODE_UADDC: case OPCODE_USUBB: case OPCODE_MSAD: case OPCODE_BFI:]==])
x64arm_hlslcc_patch(toMetalInstruction.cpp
  [==[        case OPCODE_IMAD:
        {
            const uint32_t ui32Flags = TO_FLAG_UNSIGNED_INTEGER;]==]
  [==[        case OPCODE_IMAD:
        case OPCODE_UMAD:
        {
            const uint32_t ui32Flags = TO_FLAG_UNSIGNED_INTEGER;]==])
x64arm_hlslcc_patch(toMetalInstruction.cpp
  [==[            ASSERT(psInst->asOperands[0].eType == OPERAND_TYPE_NULL);

            CallBinaryOp("*", psInst, 1, 2, 3, SVT_UINT);
            break;
        }
        case OPCODE_UDIV:
        {
            if (psContext->flags & HLSLCC_FLAG_INCLUDE_INSTRUCTIONS_COMMENTS)
            {
                psContext->AddIndentation();
                bcatcstr(glsl, "//UDIV\n");
            }
            //destQuotient, destRemainder, src0, src1

            // There are cases where destQuotient is the same variable as src0 or src1. If that happens,
            // we need to compute "%" before the "/" in order to avoid src0 or src1 being overriden first.
            if ((psInst->asOperands[0].eType != psInst->asOperands[2].eType || psInst->asOperands[0].ui32RegisterNumber != psInst->asOperands[2].ui32RegisterNumber)
                && (psInst->asOperands[0].eType != psInst->asOperands[3].eType || psInst->asOperands[0].ui32RegisterNumber != psInst->asOperands[3].ui32RegisterNumber))
            {
                CallBinaryOp("/", psInst, 0, 2, 3, SVT_UINT);
                CallBinaryOp("%", psInst, 1, 2, 3, SVT_UINT);
            }
            else
            {
                CallBinaryOp("%", psInst, 1, 2, 3, SVT_UINT);
                CallBinaryOp("/", psInst, 0, 2, 3, SVT_UINT);
            }
            break;
        }
]==]
  [==[            if (psInst->asOperands[0].eType == OPERAND_TYPE_NULL)
            {
                CallBinaryOp("*", psInst, 1, 2, 3, SVT_UINT);
                break;
            }
        }
        // 兩個目的的整數指令。目的可與來源共用暫存器，兩個都要時先取出全部來源再指派。
        case OPCODE_UMUL:
        case OPCODE_UDIV:
        case OPCODE_UADDC:
        case OPCODE_USUBB:
        {
            const bool x64Both = psInst->asOperands[0].eType != OPERAND_TYPE_NULL && psInst->asOperands[1].eType != OPERAND_TYPE_NULL;
            const auto x64Source = [&](int source, int dest)
            {
                const uint32_t mask = psInst->asOperands[dest].GetAccessMask();
                return std::string(GetConstructorForTypeMetal(SVT_UINT, psInst->asOperands[dest].GetNumSwizzleElements())) + "(" +
                    TranslateOperand(&psInst->asOperands[source], TO_FLAG_UNSIGNED_INTEGER, mask) + ")";
            };
            if (x64Both)
            {
                psContext->AddIndentation();
                bcatcstr(glsl, "{\n");
                ++psContext->indent;
                for (int dest = 0; dest < 2; ++dest)
                {
                    const char* type = GetConstructorForTypeMetal(SVT_UINT, psInst->asOperands[dest].GetNumSwizzleElements());
                    psContext->AddIndentation();
                    bformata(glsl, "const %s x64a%d = %s, x64b%d = %s;\n", type, dest, x64Source(2, dest).c_str(), dest, x64Source(3, dest).c_str());
                }
            }
            for (int dest = 0; dest < 2; ++dest)
            {
                if (psInst->asOperands[dest].eType == OPERAND_TYPE_NULL)
                    continue;
                const uint32_t count = psInst->asOperands[dest].GetNumSwizzleElements();
                const std::string a = x64Both ? (dest ? "x64a1" : "x64a0") : x64Source(2, dest), b = x64Both ? (dest ? "x64b1" : "x64b0") : x64Source(3, dest);
                const char* type = GetConstructorForTypeMetal(SVT_UINT, count);
                int parenthesis = 0;
                // D3D 規定除以零時商與餘數都是 0xffffffff；Metal 未定義。
                if (psInst->eOpcode == OPCODE_UDIV && dest == 0)
                    DeclareExtraFunction("x64arm_udiv", "template <typename T> T x64arm_udiv(T a, T b) { return select(a / select(b, T(1u), b == T(0u)), T(0xffffffffu), b == T(0u)); }");
                if (psInst->eOpcode == OPCODE_UDIV && dest == 1)
                    DeclareExtraFunction("x64arm_urem", "template <typename T> T x64arm_urem(T a, T b) { return select(a % select(b, T(1u), b == T(0u)), T(0xffffffffu), b == T(0u)); }");
                psContext->AddIndentation();
                AddAssignToDest(&psInst->asOperands[dest], SVT_UINT, count, psInst->ui32PreciseMask, parenthesis);
                switch (psInst->eOpcode)
                {
                    case OPCODE_UDIV:
                        bformata(glsl, "%s(%s, %s)", dest ? "x64arm_urem" : "x64arm_udiv", a.c_str(), b.c_str());
                        break;
                    case OPCODE_UADDC:
                        if (dest) bformata(glsl, "%s(%s + %s < %s)", type, a.c_str(), b.c_str(), a.c_str());
                        else bformata(glsl, "%s + %s", a.c_str(), b.c_str());
                        break;
                    case OPCODE_USUBB:
                        if (dest) bformata(glsl, "%s(%s < %s)", type, a.c_str(), b.c_str());
                        else bformata(glsl, "%s - %s", a.c_str(), b.c_str());
                        break;
                    default:
                        if (dest) bformata(glsl, "%s * %s", a.c_str(), b.c_str());
                        else if (psInst->eOpcode == OPCODE_UMUL) bformata(glsl, "mulhi(%s, %s)", a.c_str(), b.c_str());
                        else
                        {
                            const char* sign = GetConstructorForTypeMetal(SVT_INT, count);
                            bformata(glsl, "%s(mulhi(%s(%s), %s(%s)))", type, sign, a.c_str(), sign, b.c_str());
                        }
                        break;
                }
                AddAssignPrologue(parenthesis);
            }
            if (x64Both)
            {
                --psContext->indent;
                psContext->AddIndentation();
                bcatcstr(glsl, "}\n");
            }
            break;
        }
        case OPCODE_MSAD:
        {
            // 逐位元組遮罩絕對差累加：參考值的位元組為 0 時不計。
            DeclareExtraFunction("x64arm_msad", "template <typename T> T x64arm_msad(T reference, T source, T sum) { for (uint shift = 0u; shift < 32u; shift += 8u) { "
                "const T a = (reference >> shift) & T(255u), b = (source >> shift) & T(255u); sum += select(select(b - a, a - b, a > b), T(0u), a == T(0u)); } return sum; }");
            const uint32_t count = psInst->asOperands[0].GetNumSwizzleElements(), mask = psInst->asOperands[0].GetAccessMask();
            int parenthesis = 0;
            psContext->AddIndentation();
            AddAssignToDest(&psInst->asOperands[0], SVT_UINT, count, psInst->ui32PreciseMask, parenthesis);
            bcatcstr(glsl, "x64arm_msad(");
            for (int source = 1; source < 4; ++source)
                bformata(glsl, "%s%s(%s)", source == 1 ? "" : ", ", GetConstructorForTypeMetal(SVT_UINT, count), TranslateOperand(&psInst->asOperands[source], TO_FLAG_UNSIGNED_INTEGER, mask).c_str());
            bcatcstr(glsl, ")");
            AddAssignPrologue(parenthesis);
            break;
        }
]==])
x64arm_hlslcc_patch(toMetalInstruction.cpp
  [==[            if (psInst->asOperands[0].eType == psInst->asOperands[2].eType &&
                psInst->asOperands[0].ui32RegisterNumber == psInst->asOperands[2].ui32RegisterNumber)
            {
                // sin() result overwrites source, do cos() first.]==]
  [==[            if (psInst->asOperands[0].eType == psInst->asOperands[2].eType && psInst->asOperands[1].eType == psInst->asOperands[2].eType &&
                psInst->asOperands[0].ui32RegisterNumber == psInst->asOperands[2].ui32RegisterNumber &&
                psInst->asOperands[1].ui32RegisterNumber == psInst->asOperands[2].ui32RegisterNumber)
            {
                // 兩個目的都與來源共用暫存器：先取出來源，任何一個先寫都不影響另一個。
                psContext->AddIndentation();
                bcatcstr(glsl, "{\n");
                ++psContext->indent;
                for (int dest = 0; dest < 2; ++dest)
                {
                    const char* type = GetConstructorForTypeMetal(SVT_FLOAT, psInst->asOperands[dest].GetNumSwizzleElements());
                    psContext->AddIndentation();
                    bformata(glsl, "const %s x64s%d = %s(%s);\n", type, dest, type, TranslateOperand(&psInst->asOperands[2], TO_FLAG_NONE, psInst->asOperands[dest].GetAccessMask()).c_str());
                }
                for (int dest = 0; dest < 2; ++dest)
                {
                    int parenthesis = 0;
                    psContext->AddIndentation();
                    AddAssignToDest(&psInst->asOperands[dest], SVT_FLOAT, psInst->asOperands[dest].GetNumSwizzleElements(), psInst->ui32PreciseMask, parenthesis);
                    bformata(glsl, "%s(x64s%d)", dest ? "cos" : "sin", dest);
                    AddAssignPrologue(parenthesis);
                }
                --psContext->indent;
                psContext->AddIndentation();
                bcatcstr(glsl, "}\n");
            }
            else if (psInst->asOperands[0].eType == psInst->asOperands[2].eType &&
                psInst->asOperands[0].ui32RegisterNumber == psInst->asOperands[2].ui32RegisterNumber)
            {
                // sin() result overwrites source, do cos() first.]==])
x64arm_hlslcc_patch(toMetalInstruction.cpp
  [==[            bcatcstr(glsl, TranslateOperand(&psInst->asOperands[1], TO_FLAG_NAME_ONLY).c_str());
            bcatcstr(glsl, ".get_num_samples()");
            AddAssignPrologue(numParenthesis);
            break;
        }
]==]
  [==[            if (psInst->asOperands[1].eType == OPERAND_TYPE_RASTERIZER)
                bcatcstr(glsl, "get_num_samples()");
            else
            {
                bcatcstr(glsl, TranslateOperand(&psInst->asOperands[1], TO_FLAG_NAME_ONLY).c_str());
                bcatcstr(glsl, ".get_num_samples()");
            }
            AddAssignPrologue(numParenthesis);
            break;
        }
        case OPCODE_SAMPLE_POS:
        {
            // D3D 標準取樣圖樣，單位為 1/16 像素、以像素中心為原點；超出取樣數時為 0。
            DeclareExtraFunction("x64arm_sample_position", "inline float4 x64arm_sample_position(uint samples, uint index) { const char2 pattern[14] = { "
                "char2(4,4), char2(-4,-4), char2(-2,-6), char2(6,-2), char2(-6,2), char2(2,6), char2(1,-3), char2(-1,3), char2(5,1), char2(-3,-5), char2(-5,5), char2(-7,-1), char2(3,7), char2(7,-7) }; "
                "if (index >= samples || samples < 2u || samples > 8u) return float4(0.0); return float4(float2(pattern[samples - 2u + index]) / 16.0, 0.0, 0.0); }");
            const uint32_t count = psInst->asOperands[0].GetNumSwizzleElements();
            int parenthesis = 0;
            psContext->AddIndentation();
            AddAssignToDest(&psInst->asOperands[0], SVT_FLOAT, count, psInst->ui32PreciseMask, parenthesis);
            bcatcstr(glsl, "x64arm_sample_position(");
            if (psInst->asOperands[1].eType != OPERAND_TYPE_RASTERIZER)
            {
                bcatcstr(glsl, TranslateOperand(&psInst->asOperands[1], TO_FLAG_NAME_ONLY).c_str());
                bcatcstr(glsl, ".");
            }
            bcatcstr(glsl, "get_num_samples(), uint(");
            glsl << TranslateOperand(&psInst->asOperands[2], TO_FLAG_UNSIGNED_INTEGER, OPERAND_4_COMPONENT_MASK_X);
            bcatcstr(glsl, "))");
            glsl << TranslateOperandSwizzle(&psInst->asOperands[1], psInst->asOperands[0].GetAccessMask(), 0);
            AddAssignPrologue(parenthesis);
            break;
        }
]==])
x64arm_hlslcc_patch(toMetalInstruction.cpp
  [==[        case OPCODE_MSAD:
        case OPCODE_DTOI:
        case OPCODE_DTOU:
        case OPCODE_ITOD:
        case OPCODE_UTOD:
        default:
        {
            ASSERT(0);
            break;
        }
]==]
  [==[        case OPCODE_DTOI:
        case OPCODE_DTOU:
        case OPCODE_ITOD:
        case OPCODE_UTOD:
        default:
        {
            // 沒有產碼的指令不可靜默略過：目的暫存器會保留舊值。交由反射介面回報指令編號。
            psContext->m_Reflection.OnDiagnostics("DXBC instruction is not translated: " + std::to_string(static_cast<int>(psInst->eOpcode)), 0, false);
            break;
        }
]==])
