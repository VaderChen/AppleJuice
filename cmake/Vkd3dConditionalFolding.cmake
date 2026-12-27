# HLSL 條件化簡（cond ? x : y 的巢狀化簡）把共用運算元的運算圖當成樹走訪：連續的 if 每多一個，時間加倍，
# 數十個 if 的像素著色器等於永遠編不完（D3DCompile 的呼叫端就此停住）。
# 同一次查詢（條件與真假值固定）內每個節點只計算一次並沿用結果，時間隨 if 的數量近似線性，產生的位元組碼不變。
set(X64ARM_VKD3D_FOLD_H "${vkd3d_shader_SOURCE_DIR}/libs/vkd3d-shader/hlsl.h")
set(X64ARM_VKD3D_FOLD_C "${vkd3d_shader_SOURCE_DIR}/libs/vkd3d-shader/hlsl_codegen.c")

x64arm_vkd3d_patch("${X64ARM_VKD3D_FOLD_H}"
  [=[    /* Temp. register allocated to store the result of this instruction (if any). */
    struct hlsl_reg reg;
};]=]
  [=[    /* Temp. register allocated to store the result of this instruction (if any). */
    struct hlsl_reg reg;

    /* x64arm: result of evaluate_conditionals_recurse() for this node, valid
     * while "evaluate_query" matches hlsl_ctx.evaluate_query. */
    uint64_t evaluate_query;
    struct hlsl_ir_node *evaluate_result;
};]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_FOLD_H}"
  [=[    struct vkd3d_string_buffer_cache string_buffers;
    /* A value from enum vkd3d_result]=]
  [=[    struct vkd3d_string_buffer_cache string_buffers;
    /* x64arm: current query of evaluate_conditionals_recurse(). */
    uint64_t evaluate_query;
    /* A value from enum vkd3d_result]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_FOLD_C}"
  [=[    expr = hlsl_ir_expr(instr);

    if (expr->op == HLSL_OP3_TERNARY && nodes_are_equivalent(cond, expr->operands[0].node))
    {
        struct hlsl_ir_node *x = cond_value ? expr->operands[1].node : expr->operands[2].node;

        res = evaluate_conditionals_recurse(ctx, block, cond, cond_value, x, loc);
        return res ? res : x;
    }
]=]
  [=[    expr = hlsl_ir_expr(instr);

    /* x64arm: expressions share operands, so this is a DAG, and walking it as
     * a tree takes exponential time for a chain of conditionals. Evaluate each
     * node once per query. */
    if (instr->evaluate_query == ctx->evaluate_query)
        return instr->evaluate_result;
    instr->evaluate_query = ctx->evaluate_query;
    instr->evaluate_result = NULL;

    if (expr->op == HLSL_OP3_TERNARY && nodes_are_equivalent(cond, expr->operands[0].node))
    {
        struct hlsl_ir_node *x = cond_value ? expr->operands[1].node : expr->operands[2].node;

        res = evaluate_conditionals_recurse(ctx, block, cond, cond_value, x, loc);
        return instr->evaluate_result = res ? res : x;
    }
]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_FOLD_C}"
  [=[    if (progress)
        return hlsl_block_add_expr(ctx, block, expr->op, operands, expr->node.data_type, loc);

    return NULL;
}

static struct hlsl_ir_node *fold_conditional_identities(]=]
  [=[    if (progress)
        instr->evaluate_result = hlsl_block_add_expr(ctx, block, expr->op, operands, expr->node.data_type, loc);

    return instr->evaluate_result;
}

static struct hlsl_ir_node *fold_conditional_identities(]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_FOLD_C}"
  [=[    res_x = evaluate_conditionals_recurse(ctx, block, c, true, x, &instr->loc);
    res_y = evaluate_conditionals_recurse(ctx, block, c, false, y, &instr->loc);]=]
  [=[    ++ctx->evaluate_query;
    res_x = evaluate_conditionals_recurse(ctx, block, c, true, x, &instr->loc);
    ++ctx->evaluate_query;
    res_y = evaluate_conditionals_recurse(ctx, block, c, false, y, &instr->loc);]=])
