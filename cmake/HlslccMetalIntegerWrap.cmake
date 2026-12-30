# SM4／SM5 的整數加、乘、乘加與取負取結果的低 32 位元；Metal 的有號整數溢位則是未定義行為，
# 編譯器會據此推定「非負值相乘相加仍為非負」而清掉第 31 位（例如以乘加打包的 R11G11B10 會遺失高值藍色）。
# 一律以無號型別計算，位元結果相同且溢位有明確定義；目的為有號時由指派端轉回。
x64arm_hlslcc_patch(toMetalInstruction.cpp
  [=[            uint32_t ui32Flags = TO_FLAG_INTEGER;
            if (psContext->flags & HLSLCC_FLAG_INCLUDE_INSTRUCTIONS_COMMENTS)
            {
                psContext->AddIndentation();
                bcatcstr(glsl, "//IMAD\n");
            }

            if (psInst->asOperands[0].GetDataType(psContext) == SVT_UINT)
            {
                ui32Flags = TO_FLAG_UNSIGNED_INTEGER;
            }
]=]
  [=[            const uint32_t ui32Flags = TO_FLAG_UNSIGNED_INTEGER;
            if (psContext->flags & HLSLCC_FLAG_INCLUDE_INSTRUCTIONS_COMMENTS)
            {
                psContext->AddIndentation();
                bcatcstr(glsl, "//IMAD\n");
            }
]=])
x64arm_hlslcc_patch(toMetalInstruction.cpp
  [=[            SHADER_VARIABLE_TYPE eType = SVT_INT;
            if (psContext->flags & HLSLCC_FLAG_INCLUDE_INSTRUCTIONS_COMMENTS)
            {
                psContext->AddIndentation();
                bcatcstr(glsl, "//IADD\n");
            }
            //Is this a signed or unsigned add?
            if (psInst->asOperands[0].GetDataType(psContext) == SVT_UINT)
            {
                eType = SVT_UINT;
            }
            CallBinaryOp("+", psInst, 0, 1, 2, eType);]=]
  [=[            if (psContext->flags & HLSLCC_FLAG_INCLUDE_INSTRUCTIONS_COMMENTS)
            {
                psContext->AddIndentation();
                bcatcstr(glsl, "//IADD\n");
            }
            CallBinaryOp("+", psInst, 0, 1, 2, SVT_UINT);]=])
x64arm_hlslcc_patch(toMetalInstruction.cpp
  [=[            SHADER_VARIABLE_TYPE eType = SVT_INT;
            if (psContext->flags & HLSLCC_FLAG_INCLUDE_INSTRUCTIONS_COMMENTS)
            {
                psContext->AddIndentation();
                bcatcstr(glsl, "//IMUL\n");
            }
            if (psInst->asOperands[1].GetDataType(psContext) == SVT_UINT)
            {
                eType = SVT_UINT;
            }

            ASSERT(psInst->asOperands[0].eType == OPERAND_TYPE_NULL);

            CallBinaryOp("*", psInst, 1, 2, 3, eType);]=]
  [=[            if (psContext->flags & HLSLCC_FLAG_INCLUDE_INSTRUCTIONS_COMMENTS)
            {
                psContext->AddIndentation();
                bcatcstr(glsl, "//IMUL\n");
            }

            ASSERT(psInst->asOperands[0].eType == OPERAND_TYPE_NULL);

            CallBinaryOp("*", psInst, 1, 2, 3, SVT_UINT);]=])
x64arm_hlslcc_patch(toMetalInstruction.cpp
  [=[            AddAssignToDest(&psInst->asOperands[0], SVT_INT, psInst->asOperands[1].GetNumSwizzleElements(), psInst->ui32PreciseMask, numParenthesis);

            bcatcstr(glsl, "0 - ");
            glsl << TranslateOperand(&psInst->asOperands[1], TO_FLAG_INTEGER, psInst->asOperands[0].GetAccessMask());]=]
  [=[            AddAssignToDest(&psInst->asOperands[0], SVT_UINT, psInst->asOperands[1].GetNumSwizzleElements(), psInst->ui32PreciseMask, numParenthesis);

            bcatcstr(glsl, "0u - ");
            glsl << TranslateOperand(&psInst->asOperands[1], TO_FLAG_UNSIGNED_INTEGER, psInst->asOperands[0].GetAccessMask());]=])
