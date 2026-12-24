# 未定義分量沒有 reaching definition；保留原暫存器，不對空集合解參照或拆分。
x64arm_hlslcc_patch(UseDefineChains.cpp
  [=[                    AddDefineToList(defs, *(*ul)->psSiblings[j]->defines.begin());]=]
  [=[                    if (!(*ul)->psSiblings[j] || (*ul)->psSiblings[j]->defines.empty())
                        return 0;
                    AddDefineToList(defs, *(*ul)->psSiblings[j]->defines.begin());]=])
x64arm_hlslcc_patch(UseDefineChains.cpp
  [=[                ASSERT((*ul)->psSiblings[j] != NULL);
                ASSERT(!(*ul)->psSiblings[j]->defines.empty());]=]
  [=[                if (!(*ul)->psSiblings[j] || (*ul)->psSiblings[j]->defines.empty())
                    return 0;]=])

# Reachable 從 DE_def 開始。每個區塊的 VarKill 固定，前驅集合只增不減，
# 因此可直接累積新的定義，省掉重建整棵樹與配置已存在的節點。
x64arm_hlslcc_patch(ControlFlowGraph.cpp
  [=[    ReachableVariables newReachable = m_DEDef;
    bool hasChanges = false;

    // Loop each predecessor
    std::for_each(Preceding().begin(), Preceding().end(), [&](const Instruction *instr)
    {
        const BasicBlock *prec = m_Graph.GetBasicBlockForInstruction(instr);
        const ReachableVariables &precReachable = prec->Reachable();

        // Loop each variable*component
        std::for_each(precReachable.begin(), precReachable.end(), [&](const std::pair<uint32_t, BasicBlock::ReachableDefinitionsPerVariable> &itr2)
        {
            uint32_t regIdx = itr2.first;
            const BasicBlock::ReachableDefinitionsPerVariable &defs = itr2.second;

            // Already killed in this block?
            if (VarKill().find(regIdx) != VarKill().end())
                return;

            // Only do comparisons against current definitions if we've yet to find any changes
            BasicBlock::ReachableDefinitionsPerVariable *currReachablePerVar = 0;
            if (!hasChanges)
                currReachablePerVar = &m_Reachable[regIdx];

            BasicBlock::ReachableDefinitionsPerVariable &newReachablePerVar = newReachable[regIdx];

            // Loop each definition
            std::for_each(defs.begin(), defs.end(), [&](const BasicBlock::Definition &d)
            {
                if (!hasChanges)
                {
                    // Check if already there
                    if (currReachablePerVar->find(d) == currReachablePerVar->end())
                        hasChanges = true;
                }
                newReachablePerVar.insert(d);
            }); // definition
        }); // variable*component
    }); // predecessor

    if (hasChanges)
    {
        std::swap(m_Reachable, newReachable);
    }

    return hasChanges;]=]
  [=[    bool hasChanges = false;
    for (const Instruction *instr : Preceding())
    {
        const BasicBlock *prec = m_Graph.GetBasicBlockForInstruction(instr);
        if (prec == this)
            continue;

        for (const auto &entry : prec->Reachable())
        {
            if (VarKill().count(entry.first))
                continue;

            auto &reachable = m_Reachable[entry.first];
            for (const auto &definition : entry.second)
                hasChanges = reachable.insert(definition).second || hasChanges;
        }
    }
    return hasChanges;]=])

# 建圖完成後每個區塊已經有自己的定義。按指令次序傳播，僅在集合增加時
# 把後繼放回待處理集合。保留原本區塊的儲存與遍歷次序，不影響暫存器編號。
x64arm_hlslcc_patch(ControlFlowGraph.cpp
  [=[    // Build the reachable set for each block
    bool hadChanges;
    do
    {
        hadChanges = false;
        for_each(m_BlockStorage.begin(), m_BlockStorage.end(), [&](const shared_ptr<BasicBlock> &bb)
        {
            BasicBlock &b = *bb.get();
            if (b.RebuildReachable())
            {
                hadChanges = true;
            }
        });
    }
    while (hadChanges == true);]=]
  [=[    BasicBlock::ConnectionSet pending;
    for (const auto &entry : m_BlockMap)
        if (!entry.second->Preceding().empty())
            pending.insert(pending.end(), entry.first);
    while (!pending.empty())
    {
        const auto next = pending.begin();
        BasicBlock *block = GetBasicBlockForInstruction(*next);
        pending.erase(next);
        if (block->RebuildReachable())
            for (const Instruction *successor : block->Succeeding())
                if (successor != block->First())
                    pending.insert(successor);
    }]=])

# 建立使用與定義的關係時，只需合併本區塊第一次寫入前讀到的分量。
# UEVar 與下方的使用分析都先讀後寫，含間接索引。傳往其他區塊的完整
# Reachable 集合不動，區塊內的每次寫入也仍建立定義，包含未被讀取的結果。
x64arm_hlslcc_patch(UseDefineChains.cpp
  [=[        for_each(b.Preceding().begin(), b.Preceding().end(), [&](const Instruction *precBlock)
        {
            const BasicBlock &b = *cfg.GetBasicBlockForInstruction(precBlock);
            BasicBlock::RVarUnion(rvars, b.Reachable());
        });]=]
  [=[        for (const Instruction *pred : b.Preceding())
        {
            const auto &incoming = cfg.GetBasicBlockForInstruction(pred)->Reachable();
            for (const auto component : b.UEVar())
            {
                const auto found = incoming.find(component);
                if (found != incoming.end())
                    rvars[component].insert(found->second.begin(), found->second.end());
            }
        }]=])

# 直接在容器內建構，避免逐條搬動整個指令（含所有未使用的運算元）。
# 只計算目前階段需要的指令容量，包含 SWAPC 展開與下一階段的暫時標記。
# 遇到無法計數的長度就回到原容量，由既有解碼器決定是否接受。
x64arm_hlslcc_patch(decode.cpp
  [=[        psPhase->psDecl.push_back(Declaration());]=]
  [=[        psPhase->psDecl.emplace_back();]=])
x64arm_hlslcc_patch(decode.cpp
  [=[    psPhase->psInst.reserve(ui32ShaderLength);]=]
  [=[    const uint32_t *endToken = psShader->pui32FirstToken + ui32ShaderLength;
    size_t capacity = 0;
    for (const uint32_t *token = pui32CurrentToken; token < endToken; )
    {
        const OPCODE_TYPE op = DecodeOpcodeType(*token);
        const size_t remaining = static_cast<size_t>(endToken - token);
        const size_t length = op == OPCODE_CUSTOMDATA
            ? (remaining >= 2 ? token[1] : 0) : DecodeInstructionLength(*token);
        if (!length || length > remaining)
        {
            capacity = ui32ShaderLength;
            break;
        }
        capacity += op == OPCODE_SWAPC ? 3 : 1;
        if (op == OPCODE_HS_FORK_PHASE || op == OPCODE_HS_JOIN_PHASE)
            break;
        token += length;
    }
    psPhase->psInst.reserve(capacity);]=])
x64arm_hlslcc_patch(decode.cpp
  [=[        psPhase->psInst.push_back(Instruction());]=]
  [=[        psPhase->psInst.emplace_back();]=])

# 每個來源或目的運算元在走訪時已持有全部分量。直接連結同一運算元的節點，
# 保留原本逐分量的建立順序及先前由前驅取得的定義，避免事後逐條搜尋鏈結串列。
x64arm_hlslcc_patch(UseDefineChains.cpp
  [=[    psDUChain.push_front(DefineUseChainEntry());
    DefineUseChainEntry &de = *psDUChain.begin();]=]
  [=[    psDUChain.emplace_front();
    DefineUseChainEntry &de = psDUChain.front();]=])
x64arm_hlslcc_patch(UseDefineChains.cpp
  [=[                        psUDChain[regIdx].push_front(UseDefineChainEntry());
                        UseDefineChainEntry &ue = *psUDChain[regIdx].begin();]=]
  [=[                        auto &uses = psUDChain[regIdx];
                        uses.emplace_front();
                        UseDefineChainEntry &ue = uses.front();]=])
x64arm_hlslcc_patch(UseDefineChains.cpp
  [=[                        ue.psSiblings[k] = &ue;
                        // ue.siblings will be filled out later.]=]
  [=[                        ue.psSiblings[k] = &ue;
                        for (int j = 0; j < k; ++j)
                        {
                            if (!(accessMask & (1 << j)))
                                continue;
                            auto &sibling = psUDChain[tempReg * 4 + j].front();
                            sibling.psSiblings[k] = &ue;
                            ue.psSiblings[j] = &sibling;
                        }]=])
x64arm_hlslcc_patch(UseDefineChains.cpp
  [=[            // Then the destination operands
            ForEachOperand(inst, inst + 1, FEO_FLAG_DEST_OPERAND,
                [&](const Instruction *psInst, const Operand *psOperand, uint32_t ui32OperandType)
                {
                    if (psOperand->eType != OPERAND_TYPE_TEMP)
                        return;]=]
  [=[            // Then the destination operands
            ForEachOperand(inst, inst + 1, FEO_FLAG_DEST_OPERAND,
                [&](const Instruction *psInst, const Operand *psOperand, uint32_t ui32OperandType)
                {
                    if (psOperand->eType != OPERAND_TYPE_TEMP)
                        return;
                    DefineUseChainEntry *siblings[4] = {};]=])
x64arm_hlslcc_patch(UseDefineChains.cpp
  [=[                        GetOrCreateDefinition(BasicBlock::Definition(psInst, psOperand), psDUChain[regIdx], k);]=]
  [=[                        auto *def = GetOrCreateDefinition(BasicBlock::Definition(psInst, psOperand), psDUChain[regIdx], k);
                        siblings[k] = def;
                        for (int j = 0; j < k; ++j)
                        {
                            if (!siblings[j])
                                continue;
                            siblings[j]->psSiblings[k] = def;
                            def->psSiblings[j] = siblings[j];
                        }]=])
x64arm_hlslcc_patch(UseDefineChains.cpp
  [=[    // Connect the siblings for all uses and definitions
    for_each(psUDChain.begin(), psUDChain.end(), [&](std::pair<const uint32_t, UseDefineChain> &udpair)
    {
        UseDefineChain &ud = udpair.second;
        // Clear out the bottom 2 bits to get the actual base reg
        uint32_t baseReg = udpair.first & ~(3);

        for_each(ud.begin(), ud.end(), [&](UseDefineChainEntry &ue)
        {
            ASSERT(baseReg / 4 == ue.psOp->ui32RegisterNumber);

            // Go through each component
            for (int k = 0; k < 4; k++)
            {
                // Skip components that we don't access, or the one that's our own
                if (!(ue.accessMask & (1 << k)) || ue.index == k)
                    continue;

                // Find the corresponding sibling. We can uniquely identify it by the operand pointer alone.
                UseDefineChain::iterator siblItr = std::find_if(psUDChain[baseReg + k].begin(), psUDChain[baseReg + k].end(), [&](const UseDefineChainEntry &_sibl) -> bool { return _sibl.psOp == ue.psOp; });
                ASSERT(siblItr != psUDChain[baseReg + k].end());
                UseDefineChainEntry &sibling = *siblItr;
                ue.psSiblings[k] = &sibling;
            }
        });
    });

    // Same for definitions
    for_each(psDUChain.begin(), psDUChain.end(), [&](std::pair<const uint32_t, DefineUseChain> &dupair)
    {
        DefineUseChain &du = dupair.second;
        // Clear out the bottom 2 bits to get the actual base reg
        uint32_t baseReg = dupair.first & ~(3);

        for_each(du.begin(), du.end(), [&](DefineUseChainEntry &de)
        {
            ASSERT(baseReg / 4 == de.psOp->ui32RegisterNumber);

            // Go through each component
            for (int k = 0; k < 4; k++)
            {
                // Skip components that we don't access, or the one that's our own
                if (!(de.writeMask & (1 << k)) || de.index == k)
                    continue;

                // Find the corresponding sibling. We can uniquely identify it by the operand pointer alone.
                DefineUseChain::iterator siblItr = std::find_if(psDUChain[baseReg + k].begin(), psDUChain[baseReg + k].end(), [&](const DefineUseChainEntry &_sibl) -> bool { return _sibl.psOp == de.psOp; });
                ASSERT(siblItr != psDUChain[baseReg + k].end());
                DefineUseChainEntry &sibling = *siblItr;
                de.psSiblings[k] = &sibling;
            }
        });
    });]=]
  [=[    // 同一運算元的分量已在走訪時相互連結。]=])

# 拆分後 std::map 原節點仍在，僅移動其中的串列元素。重用工作陣列，
# 在每次嘗試前清空，保留拆分成功後由串列開頭重新檢查的行為。
x64arm_hlslcc_patch(UseDefineChains.cpp
  [=[    for (i = 0; i < tempsAtStart * 4; i++)
    {
        // No definitions?
        if (psDUChains[i].empty())
            continue;

        DefineUseChain::iterator du = psDUChains[i].begin();
        // Ok we have multiple definitions for a temp, check them through
        while (du != psDUChains[i].end())
        {
            SplitDefinitions sd;
            AddDefineToList(sd, &*du);
            du++;
            // If we split, we'll have to start from the beginning of this chain because du might no longer be in this chain
            if (AttemptSplitDefinitions(sd, psNumTemps, psDUChains, psUDChains, pui32SplitTable))
            {
                du = psDUChains[i].begin();
            }
        }
    }]=]
  [=[    SplitDefinitions sd;
    for (i = 0; i < tempsAtStart * 4; i++)
    {
        auto &chain = psDUChains[i];
        if (chain.empty())
            continue;

        DefineUseChain::iterator du = chain.begin();
        // Ok we have multiple definitions for a temp, check them through
        while (du != chain.end())
        {
            sd.clear();
            AddDefineToList(sd, &*du);
            du++;
            // If we split, we'll have to start from the beginning of this chain because du might no longer be in this chain
            if (AttemptSplitDefinitions(sd, psNumTemps, psDUChains, psUDChains, pui32SplitTable))
            {
                du = chain.begin();
            }
        }
    }]=])
x64arm_hlslcc_patch(UseDefineChains.cpp
  [=[UseDefineChain::iterator udLoc = psUDChains[oldReg * 4 + oldIdx].begin();
                while (udLoc != psUDChains[oldReg * 4 + oldIdx].end())
                {
                    if (&*udLoc == *ul)
                    {
                        // Move to new list
                        psUDChains[newReg * 4 + oldIdx - rebase].splice(psUDChains[newReg * 4 + oldIdx - rebase].begin(), psUDChains[oldReg * 4 + oldIdx], udLoc);

                        if (rebase > 0)
                        {
                            (*ul)->accessMask >>= rebase;
                            (*ul)->index -= rebase;
                            memmove((*ul)->psSiblings, (*ul)->psSiblings + rebase, (4 - rebase) * sizeof(UseDefineChain *));
                        }
                        break;
                    }]=]
  [=[auto &uses = psUDChains[oldReg * 4 + oldIdx];
                UseDefineChain::iterator udLoc = uses.begin();
                while (udLoc != uses.end())
                {
                    if (&*udLoc == *ul)
                    {
                        // Move to new list
                        auto &target = psUDChains[newReg * 4 + oldIdx - rebase];
                        target.splice(target.begin(), uses, udLoc);

                        if (rebase > 0)
                        {
                            (*ul)->accessMask >>= rebase;
                            (*ul)->index -= rebase;
                            memmove((*ul)->psSiblings, (*ul)->psSiblings + rebase, (4 - rebase) * sizeof(UseDefineChain *));
                        }
                        break;
                    }]=])
x64arm_hlslcc_patch(UseDefineChains.cpp
  [=[DefineUseChain::iterator duLoc = psDUChains[oldReg * 4 + oldIdx].begin();
            while (duLoc != psDUChains[oldReg * 4 + oldIdx].end() && ((&*duLoc) != defineToSplit))
            {
                duLoc++;
            }
            ASSERT(duLoc != psDUChains[oldReg * 4 + oldIdx].end());
            {
                // Move directly to new chain
                psDUChains[newReg * 4 + oldIdx - rebase].splice(psDUChains[newReg * 4 + oldIdx - rebase].begin(), psDUChains[oldReg * 4 + oldIdx], duLoc);]=]
  [=[auto &definitions = psDUChains[oldReg * 4 + oldIdx];
            DefineUseChain::iterator duLoc = definitions.begin();
            while (duLoc != definitions.end() && ((&*duLoc) != defineToSplit))
            {
                duLoc++;
            }
            ASSERT(duLoc != definitions.end());
            {
                // Move directly to new chain
                auto &target = psDUChains[newReg * 4 + oldIdx - rebase];
                target.splice(target.begin(), definitions, duLoc);]=])
