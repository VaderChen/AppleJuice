# D3D11 的緩衝存取越界是安全的：讀回 0、寫入丟棄，未綁定的 view 長度視為 0。Metal 的 device 指標沒有這層保護，
# 負值或過大的索引會寫到其他資源（UE5 Skin Cache 的切線累加把泛光核心貼圖寫壞、造成頁面錯誤與 GPU 卡死）。
# 原子操作與 raw／structured 讀寫一律以 x64arm_buffer_views 的 view 長度檢查；THREAD_GROUP_SHARED_MEMORY 不受影響。
x64arm_hlslcc_patch(toMetalInstruction.cpp
  [=[            psContext->AddIndentation();
            glsl << TranslateOperand(psDest, TO_FLAG_DESTINATION | TO_FLAG_NAME_ONLY);

            if (psDestAddr)
            {
                bcatcstr(glsl, "[");
                glsl << TranslateOperand(psDestAddr, TO_FLAG_INTEGER | TO_FLAG_UNSIGNED_INTEGER, OPERAND_4_COMPONENT_MASK_X);
                bcatcstr(glsl, "].value");
            }]=]
  [=[            psContext->AddIndentation();
            if (psDest->eType == OPERAND_TYPE_UNORDERED_ACCESS_VIEW)
            {
                const unsigned x64View = psDest->ui32RegisterNumber + 128;
                bcatcstr(glsl, "if (");
                if (psDestAddr)
                {
                    bcatcstr(glsl, "uint(");
                    glsl << TranslateOperand(psDestAddr, TO_FLAG_INTEGER | TO_FLAG_UNSIGNED_INTEGER, OPERAND_4_COMPONENT_MASK_X);
                    bformata(glsl, ") < x64arm_buffer_views[%u].y && ", x64View);
                }
                if (psInst->eOpcode == OPCODE_STORE_UAV_TYPED)
                {
                    bcatcstr(glsl, "uint(");
                    glsl << TranslateOperand(psDestByteOff, dstOffFlag, OPERAND_4_COMPONENT_MASK_X);
                    bformata(glsl, ") < x64arm_buffer_views[%u].y", x64View);
                }
                else
                {
                    bcatcstr(glsl, "(uint(");
                    glsl << TranslateOperand(psDestByteOff, dstOffFlag, OPERAND_4_COMPONENT_MASK_X);
                    if (psDestAddr)
                        bformata(glsl, ") >> 2u) + %du < x64arm_buffer_views[%u].z / 4u", component, x64View);
                    else
                        bformata(glsl, ") >> 2u) + %du < x64arm_buffer_views[%u].y", component, x64View);
                }
                bcatcstr(glsl, ") ");
            }
            glsl << TranslateOperand(psDest, TO_FLAG_DESTINATION | TO_FLAG_NAME_ONLY);

            if (psDestAddr)
            {
                bcatcstr(glsl, "[");
                glsl << TranslateOperand(psDestAddr, TO_FLAG_INTEGER | TO_FLAG_UNSIGNED_INTEGER, OPERAND_4_COMPONENT_MASK_X);
                bcatcstr(glsl, "].value");
            }]=])
x64arm_hlslcc_patch(toMetalInstruction.cpp
  [=[        glsl << TranslateOperand(psSrc, TO_FLAG_NAME_ONLY);

        if (psSrcAddr)
        {
            bcatcstr(glsl, "[");
            glsl << TranslateOperand(psSrcAddr, TO_FLAG_UNSIGNED_INTEGER | TO_FLAG_INTEGER, OPERAND_4_COMPONENT_MASK_X);
            bcatcstr(glsl, "].value");
        }]=]
  [=[        const bool x64Guarded = psSrc->eType == OPERAND_TYPE_UNORDERED_ACCESS_VIEW || psSrc->eType == OPERAND_TYPE_RESOURCE;
        if (x64Guarded)
        {
            const unsigned x64View = psSrc->ui32RegisterNumber + (psSrc->eType == OPERAND_TYPE_UNORDERED_ACCESS_VIEW ? 128 : 0);
            const int x64Word = psSrc->eSelMode == OPERAND_4_COMPONENT_SWIZZLE_MODE ? psSrc->aui32Swizzle[component] : component;
            bcatcstr(glsl, "((");
            if (psSrcAddr)
            {
                bcatcstr(glsl, "uint(");
                glsl << TranslateOperand(psSrcAddr, TO_FLAG_UNSIGNED_INTEGER | TO_FLAG_INTEGER, OPERAND_4_COMPONENT_MASK_X);
                bformata(glsl, ") < x64arm_buffer_views[%u].y && ", x64View);
            }
            if (psInst->eOpcode == OPCODE_LD_UAV_TYPED)
            {
                bcatcstr(glsl, "uint(");
                glsl << TranslateOperand(psSrcByteOff, srcOffFlag, OPERAND_4_COMPONENT_MASK_X);
                bformata(glsl, ") < x64arm_buffer_views[%u].y", x64View);
            }
            else
            {
                bcatcstr(glsl, "(uint(");
                glsl << TranslateOperand(psSrcByteOff, srcOffFlag, OPERAND_4_COMPONENT_MASK_X);
                if (psSrcAddr)
                    bformata(glsl, ") >> 2u) + %du < x64arm_buffer_views[%u].z / 4u", x64Word, x64View);
                else
                    bformata(glsl, ") >> 2u) + %du < x64arm_buffer_views[%u].y", x64Word, x64View);
            }
            bcatcstr(glsl, ") ? ");
        }
        glsl << TranslateOperand(psSrc, TO_FLAG_NAME_ONLY);

        if (psSrcAddr)
        {
            bcatcstr(glsl, "[");
            glsl << TranslateOperand(psSrcAddr, TO_FLAG_UNSIGNED_INTEGER | TO_FLAG_INTEGER, OPERAND_4_COMPONENT_MASK_X);
            bcatcstr(glsl, "].value");
        }]=])
x64arm_hlslcc_patch(toMetalInstruction.cpp
  [=[                bcatcstr(glsl, "u");
        }
        bcatcstr(glsl, "]");

        if (addedBitcast)
            bcatcstr(glsl, ")");
    }
    AddAssignPrologue(numParenthesis);]=]
  [=[                bcatcstr(glsl, "u");
        }
        bcatcstr(glsl, "]");
        if (x64Guarded)
            bcatcstr(glsl, " : 0u)");

        if (addedBitcast)
            bcatcstr(glsl, ")");
    }
    AddAssignPrologue(numParenthesis);]=])
# SRV 的連續結構欄位只檢查一次索引。元素尾端逐字檢查，未綁定的資源不會被解參照。
# 依目的遮罩和實際來源 swizzle 決定第一個字。重排、重複、非連續、窄型別以及
# UAV 和群組共享記憶體沿用上方各分量的處理。
x64arm_hlslcc_patch(toMetalInstruction.cpp
  [=[    if (srcOffType == SVT_INT || srcOffType == SVT_INT16 || srcOffType == SVT_INT12)
        srcOffFlag = TO_FLAG_INTEGER;

    psContext->AddIndentation();
    AddAssignToDest(psDest, destDataType, destCount, psInst->ui32PreciseMask, numParenthesis);]=]
  [=[    if (srcOffType == SVT_INT || srcOffType == SVT_INT16 || srcOffType == SVT_INT12)
        srcOffFlag = TO_FLAG_INTEGER;

    psContext->AddIndentation();
    AddAssignToDest(psDest, destDataType, destCount, psInst->ui32PreciseMask, numParenthesis);
    if (psSrcAddr && psSrc->eType == OPERAND_TYPE_RESOURCE && destCount >= 2 && destCount <= 4 &&
        (destDataType == SVT_FLOAT || destDataType == SVT_UINT || destDataType == SVT_INT))
    {
        unsigned first = 0, count = 0;
        for (unsigned lane = 0; lane < 4; ++lane)
        {
            if (!(destMask & (1u << lane))) continue;
            const unsigned word = psSrc->eSelMode == OPERAND_4_COMPONENT_SWIZZLE_MODE ? psSrc->aui32Swizzle[lane] : lane;
            if (!count) first = word;
            if (word >= 4 || word != first + count) break;
            ++count;
        }
        if (count == destCount)
        {
            if (destDataType != SVT_UINT)
                bformata(glsl, "as_type<%s>(", GetConstructorForTypeMetal(destDataType, destCount));
            bformata(glsl, "x64arm_structured_read<%u>(", destCount);
            glsl << TranslateOperand(psSrc, TO_FLAG_NAME_ONLY);
            bformata(glsl, ", x64arm_buffer_views[%u], uint(", psSrc->ui32RegisterNumber);
            glsl << TranslateOperand(psSrcAddr, TO_FLAG_UNSIGNED_INTEGER | TO_FLAG_INTEGER, OPERAND_4_COMPONENT_MASK_X);
            bcatcstr(glsl, "), (uint(");
            glsl << TranslateOperand(psSrcByteOff, srcOffFlag, OPERAND_4_COMPONENT_MASK_X);
            bformata(glsl, ") >> 2u) + %uu)", first);
            if (destDataType != SVT_UINT) bcatcstr(glsl, ")");
            AddAssignPrologue(numParenthesis);
            return;
        }
    }]=])
x64arm_hlslcc_patch(toMetalInstruction.cpp
  [=[        // Structured buf if we have both x & y swizzles. Raw buf has only x -> no .value[]
        if (destAddr->GetNumSwizzleElements(OPERAND_4_COMPONENT_MASK_X | OPERAND_4_COMPONENT_MASK_Y) == 2)]=]
  [=[        // Structured buf if we have both x & y swizzles. Raw buf has only x -> no .value[]
        if (x64Structured)]=])
# 原子操作：比較交換越界時舊值為 0；其他操作越界時不執行，舊值為 0。
x64arm_hlslcc_patch(toMetalInstruction.cpp
  [=[    if (compare)
    {
        bcatcstr(glsl, "{\n");
        ++psContext->indent;
        psContext->AddIndentation();
        bcatcstr(glsl, "uint compare_value = ");]=]
  [=[    // 位元組緩衝與結構化緩衝以宣告為準：位址取自重複分量（例如 r1.wwww）時，分量數與結構化的兩個分量相同。
    bool x64Structured = destAddr->GetNumSwizzleElements(OPERAND_4_COMPONENT_MASK_X | OPERAND_4_COMPONENT_MASK_Y) == 2;
    if (psBinding && psBinding->eType == RTYPE_UAV_RWBYTEADDRESS)
        x64Structured = false;
    else if (dest->eType == OPERAND_TYPE_THREAD_GROUP_SHARED_MEMORY)
        for (const auto& x64Phase : psContext->psShader->asPhases)
            for (const auto& x64Decl : x64Phase.psDecl)
                if (x64Decl.eOpcode == OPCODE_DCL_THREAD_GROUP_SHARED_MEMORY_RAW && x64Decl.asOperands[0].ui32RegisterNumber == dest->ui32RegisterNumber)
                    x64Structured = false;
    std::string x64Guard;
    if (dest->eType == OPERAND_TYPE_UNORDERED_ACCESS_VIEW)
    {
        const std::string x64View = "x64arm_buffer_views[" + std::to_string(dest->ui32RegisterNumber + 128) + "]";
        const uint32_t x64AddrFlag = destAddr->GetDataType(psContext) == SVT_INT || destAddr->GetDataType(psContext) == SVT_INT16 || destAddr->GetDataType(psContext) == SVT_INT12 ? TO_FLAG_INTEGER : TO_FLAG_UNSIGNED_INTEGER;
        const std::string x64First = "uint(" + std::string(TranslateOperand(destAddr, x64AddrFlag, OPERAND_4_COMPONENT_MASK_X)) + ")";
        if (psBinding && psBinding->eType == RTYPE_UAV_RWTYPED)
            x64Guard = x64First + " < " + x64View + ".y";
        else if (x64Structured)
            x64Guard = x64First + " < " + x64View + ".y && (uint(" + std::string(TranslateOperand(destAddr, x64AddrFlag, OPERAND_4_COMPONENT_MASK_Y)) + ") >> 2u) < " + x64View + ".z / 4u";
        else
            x64Guard = "(" + x64First + " >> 2u) < " + x64View + ".y";
    }
    if (compare)
    {
        bcatcstr(glsl, "{\n");
        ++psContext->indent;
        psContext->AddIndentation();
        bcatcstr(glsl, "uint compare_value = ");]=])
x64arm_hlslcc_patch(toMetalInstruction.cpp
  [=[        bcatcstr(glsl, "const uint x64_compare_expected = compare_value;\n");
        psContext->AddIndentation();
        bcatcstr(glsl, "while (!");
    }
    else if (previousValue)
        AddAssignToDest(previousValue, isUint ? SVT_UINT : SVT_INT, 1, psInst->ui32PreciseMask, numParenthesis);

    bcatcstr(glsl, func);]=]
  [=[        bcatcstr(glsl, "const uint x64_compare_expected = compare_value;\n");
        psContext->AddIndentation();
        if (!x64Guard.empty())
            bformata(glsl, "if (%s) ", x64Guard.c_str());
        bcatcstr(glsl, "while (!");
    }
    else if (previousValue)
    {
        AddAssignToDest(previousValue, isUint ? SVT_UINT : SVT_INT, 1, psInst->ui32PreciseMask, numParenthesis);
        if (!x64Guard.empty())
            bformata(glsl, "((%s) ? ", x64Guard.c_str());
    }
    else if (!x64Guard.empty())
        bformata(glsl, "if (%s) ", x64Guard.c_str());

    bcatcstr(glsl, func);]=])
x64arm_hlslcc_patch(toMetalInstruction.cpp
  [=[    if (compare)
        bcatcstr(glsl, " && compare_value == x64_compare_expected) {}\n");
    else if (previousValue)
    {
        AddAssignPrologue(numParenthesis);
    }]=]
  [=[    if (compare)
    {
        bcatcstr(glsl, " && compare_value == x64_compare_expected) {}\n");
        if (!x64Guard.empty())
        {
            psContext->AddIndentation();
            bcatcstr(glsl, "else compare_value = 0u;\n");
        }
    }
    else if (previousValue)
    {
        if (!x64Guard.empty())
            bcatcstr(glsl, " : 0u)");
        AddAssignPrologue(numParenthesis);
    }]=])
