# 進入點屬性（[numthreads]、[outputcontrolpoints]、[maxvertexcount]）的整數引數可以是常數運算式或 static const 變數。
# 固定版只接受已經是常數的節點，其餘以「未實作」中止（幾何著色器常以 static const 指定頂點數）。
# 作法與陣列大小的 evaluate_static_expression 相同：複製靜態初始化與屬性運算式，做常數傳播後取值；仍非常數者維持原錯誤。
x64arm_vkd3d_patch("${vkd3d_shader_SOURCE_DIR}/libs/vkd3d-shader/hlsl_codegen.c"
  [=[    if (instr->type != HLSL_IR_CONSTANT)
    {
        hlsl_fixme(ctx, &instr->loc, "Non-constant expression in [%s] initializer.", attr->name);
        return false;
    }

    *value = hlsl_ir_constant(instr)->value.u[0].i;
    return true;]=]
  [=[    if (instr->type != HLSL_IR_CONSTANT)
    {
        struct hlsl_block expr, args;
        const struct hlsl_ir_node *entry;
        struct hlsl_ir_node *copy;
        unsigned int index = 0;
        bool found = false;
        struct hlsl_src src;

        /* The clone keeps the instruction order, so the argument is found by its position. */
        LIST_FOR_EACH_ENTRY(entry, &attr->instrs.instrs, struct hlsl_ir_node, entry)
        {
            if (entry == instr)
            {
                found = true;
                break;
            }
            ++index;
        }
        if (!found)
        {
            hlsl_fixme(ctx, &instr->loc, "Non-constant expression in [%s] initializer.", attr->name);
            return false;
        }

        hlsl_block_init(&expr);
        hlsl_block_init(&args);
        if (!hlsl_clone_block(ctx, &expr, &ctx->static_initializers))
            return false;
        if (!hlsl_clone_block(ctx, &args, &attr->instrs))
        {
            hlsl_block_cleanup(&expr);
            return false;
        }
        LIST_FOR_EACH_ENTRY(copy, &args.instrs, struct hlsl_ir_node, entry)
        {
            if (!index--)
                break;
        }
        hlsl_block_add_block(&expr, &args);

        /* Wrap the node into a src to allow the reference to survive the multiple const passes. */
        hlsl_src_from_node(&src, copy);
        hlsl_lower_index_loads(ctx, &expr);
        hlsl_run_const_passes(ctx, &expr);
        copy = src.node;
        hlsl_src_remove(&src);

        if ((found = copy->type == HLSL_IR_CONSTANT))
            *value = hlsl_ir_constant(copy)->value.u[0].i;
        else
            hlsl_fixme(ctx, &instr->loc, "Non-constant expression in [%s] initializer.", attr->name);
        hlsl_block_cleanup(&expr);
        return found;
    }

    *value = hlsl_ir_constant(instr)->value.u[0].i;
    return true;]=])

# 像素著色器的 UAV 編號必須高於渲染目標：只有「輸出」語意才占用渲染目標編號。固定版連輸入的 COLOR0 也算進去，
# 使沒有輸出（只寫 UAV）的像素著色器不能使用 u0。
x64arm_vkd3d_patch("${vkd3d_shader_SOURCE_DIR}/libs/vkd3d-shader/hlsl_codegen.c"
  [=[            if (var->semantic.name && (!ascii_strcasecmp(var->semantic.name, "color")]=]
  [=[            if (var->is_output_semantic && var->semantic.name && (!ascii_strcasecmp(var->semantic.name, "color")]=])
