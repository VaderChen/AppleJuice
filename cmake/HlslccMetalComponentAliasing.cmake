# SM4／SM5 指令先讀完所有來源才寫目的；一條指令拆成多個敘述時，前面寫入的分量不得影響後面讀取的來源。
# f16tof32／f32tof16 原本逐分量指派，目的與來源同暫存器且分量交錯（例如 r2.xzw ← r2.xyz）時會讀到剛寫入的結果，
# 飽和修飾也只套用最後一個分量；改為一次組成向量再指派。
x64arm_hlslcc_patch(toMetalInstruction.cpp
  [=[            for (int i = 0; i < 4; i++)
            {
                if ((writeMask & (1 << i)) == 0)
                    continue;
                psContext->AddIndentation();
                psInst->asOperands[0].ui32CompMask = (1 << i);
                psInst->asOperands[0].eSelMode = OPERAND_4_COMPONENT_MASK_MODE;
                AddAssignToDest(&psInst->asOperands[0], SVT_UINT, 1, psInst->ui32PreciseMask, numParenthesis);

                bcatcstr(glsl, "as_type<uint>(half2(");
                glsl << TranslateOperand(&psInst->asOperands[1], TO_FLAG_NONE, (1 << i));
                bcatcstr(glsl, ", 0.0))");
                AddAssignPrologue(numParenthesis);
            }
            break;]=]
  [=[            const uint32_t x64Count = psInst->asOperands[0].GetNumSwizzleElements();
            psContext->AddIndentation();
            AddAssignToDest(&psInst->asOperands[0], SVT_UINT, x64Count, psInst->ui32PreciseMask, numParenthesis);
            bformata(glsl, "%s(", GetConstructorForTypeMetal(SVT_UINT, x64Count));
            for (int i = 0, x64First = 1; i < 4; i++)
            {
                if ((writeMask & (1 << i)) == 0)
                    continue;
                bcatcstr(glsl, x64First ? "as_type<uint>(half2(" : ", as_type<uint>(half2(");
                x64First = 0;
                glsl << TranslateOperand(&psInst->asOperands[1], TO_FLAG_NONE, (1 << i));
                bcatcstr(glsl, ", 0.0))");
            }
            bcatcstr(glsl, ")");
            AddAssignPrologue(numParenthesis);
            break;]=])
x64arm_hlslcc_patch(toMetalInstruction.cpp
  [=[            for (int i = 0; i < 4; i++)
            {
                if ((writeMask & (1 << i)) == 0)
                    continue;
                psContext->AddIndentation();
                psInst->asOperands[0].ui32CompMask = (1 << i);
                psInst->asOperands[0].eSelMode = OPERAND_4_COMPONENT_MASK_MODE;
                AddAssignToDest(&psInst->asOperands[0], SVT_FLOAT, 1, psInst->ui32PreciseMask, numParenthesis);

                bcatcstr(glsl, "as_type<half2>(");
                glsl << TranslateOperand(&psInst->asOperands[1], TO_AUTO_BITCAST_TO_UINT, (1 << i));
                bcatcstr(glsl, ").x");
                AddAssignPrologue(numParenthesis);
            }
            break;]=]
  [=[            const uint32_t x64Count = psInst->asOperands[0].GetNumSwizzleElements();
            psContext->AddIndentation();
            AddAssignToDest(&psInst->asOperands[0], SVT_FLOAT, x64Count, psInst->ui32PreciseMask, numParenthesis);
            bformata(glsl, "%s(", GetConstructorForTypeMetal(SVT_FLOAT, x64Count));
            for (int i = 0, x64First = 1; i < 4; i++)
            {
                if ((writeMask & (1 << i)) == 0)
                    continue;
                bcatcstr(glsl, x64First ? "as_type<half2>(" : ", as_type<half2>(");
                x64First = 0;
                glsl << TranslateOperand(&psInst->asOperands[1], TO_AUTO_BITCAST_TO_UINT, (1 << i));
                bcatcstr(glsl, ").x");
            }
            bcatcstr(glsl, ")");
            AddAssignPrologue(numParenthesis);
            break;]=])
# resinfo 逐分量輸出，每個敘述都重讀 mip 層級；層級與目的同暫存器時，把會覆寫它的分量留到最後。
x64arm_hlslcc_patch(toMetalInstruction.cpp
  [=[            for (int i = 0; i < 4; ++i)
            {
                if ((1 << i) & mask)
                    GetResInfoData(psInst, psInst->asOperands[2].aui32Swizzle[i], i);
            }]=]
  [=[            const uint32_t x64Last = psInst->asOperands[1].eType == OPERAND_TYPE_TEMP ? psInst->asOperands[1].GetAccessMask() : 0;
            for (int x64Pass = 0; x64Pass < 2; ++x64Pass)
            for (int i = 0; i < 4; ++i)
            {
                if (((1 << i) & mask) && !((1 << i) & x64Last) == !x64Pass)
                    GetResInfoData(psInst, psInst->asOperands[2].aui32Swizzle[i], i);
            }]=])
