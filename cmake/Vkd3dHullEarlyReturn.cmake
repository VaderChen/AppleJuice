# hull shader 的 fork／join 相位提早返回。
# 相位攤平把相位內的每個 RET 都改成空指令；巢狀在 if／loop／switch 裡的 RET（HLSL 的 patch 常數函式以 return
# 提早結束，常用來把細分係數設 0 剔除 patch）因此失效，後面的寫入會覆蓋係數，多個實例的相位還會從錯誤位置複製。
# 攤平前先把含提早返回的相位主體包成只執行一次的迴圈：
#   [mov 旗標, 0]  loop  主體（巢狀 ret → break；retp → if／break／endif） break  endloop  ret
# 位於內層 loop／switch 的返回先設旗標再跳出該層，並在 endloop／endswitch 後依旗標繼續往外跳。
# 沒有提早返回的相位不改變。
set(X64ARM_VKD3D_HULL_IR "${vkd3d_shader_SOURCE_DIR}/libs/vkd3d-shader/ir.c")
x64arm_vkd3d_patch("${X64ARM_VKD3D_HULL_IR}"
  [=[static enum vkd3d_result vsir_program_flatten_hull_shader_phases(struct vsir_program *program,
        struct vsir_transformation_context *ctx)
{
    struct hull_flattener flattener = {program};
    struct vkd3d_shader_instruction *ins;
    enum vkd3d_result result = VKD3D_OK;
]=]
  [=[/* x64arm: early returns inside fork/join phases (cmake/Vkd3dHullEarlyReturn.cmake).
 * DXBC limits flow control nesting to 64 levels. */
#define X64ARM_HULL_MAX_DEPTH 65

static bool x64arm_hull_opens_block(enum vkd3d_shader_opcode opcode)
{
    return opcode == VSIR_OP_IF || opcode == VSIR_OP_LOOP || opcode == VSIR_OP_SWITCH;
}

static bool x64arm_hull_closes_block(enum vkd3d_shader_opcode opcode)
{
    return opcode == VSIR_OP_ENDIF || opcode == VSIR_OP_ENDLOOP || opcode == VSIR_OP_ENDSWITCH;
}

/* Nesting state of the phase body; block 0 is the wrapping loop. */
struct x64arm_hull_blocks
{
    unsigned int depth;
    bool breakable[X64ARM_HULL_MAX_DEPTH];
    bool returns[X64ARM_HULL_MAX_DEPTH];
};

/* The innermost loop or switch, or 0 when only the wrapping loop is left. */
static unsigned int x64arm_hull_innermost_breakable(const struct x64arm_hull_blocks *blocks)
{
    unsigned int i;

    for (i = blocks->depth; i && !blocks->breakable[i]; --i)
        ;
    return i;
}

static bool x64arm_hull_push(struct x64arm_hull_blocks *blocks, enum vkd3d_shader_opcode opcode)
{
    if (++blocks->depth >= X64ARM_HULL_MAX_DEPTH)
        return false;
    blocks->breakable[blocks->depth] = opcode != VSIR_OP_IF;
    blocks->returns[blocks->depth] = false;
    return true;
}

/* Emit `[mov flag, value]' at the iterator. */
static bool x64arm_hull_set_flag(struct vsir_program *program, struct vkd3d_shader_instruction *ins,
        const struct vkd3d_shader_location *location, unsigned int flag, uint32_t value)
{
    if (!vsir_instruction_init_with_params(program, ins, location, VSIR_OP_MOV, 1, 1))
        return false;
    vsir_dst_operand_init_temp_u32(&ins->dst[0], flag);
    vsir_src_operand_init_const_u32(&ins->src[0], value);
    return true;
}

static enum vkd3d_result x64arm_hull_lower_phase_returns(struct vsir_program *program,
        struct vsir_program_iterator *it)
{
    struct vsir_program_iterator body = *it, ins_it;
    bool early = false, inner = false, started = false;
    struct vkd3d_shader_instruction *ins;
    struct x64arm_hull_blocks blocks = {0};
    struct vkd3d_shader_location location;
    struct vsir_src_operand *condition;
    unsigned int target, flag = ~0u;
    uint32_t condition_flags;
    bool forward;

    /* The iterator points to the first instruction after the phase marker. */
    for (ins = vsir_program_iterator_current(&body); ins; ins = vsir_program_iterator_next(&body))
    {
        if (!started && !vsir_instruction_is_dcl(ins) && ins->opcode != VSIR_OP_NOP)
        {
            started = true;
            *it = body;
        }
        if (x64arm_hull_opens_block(ins->opcode))
        {
            if (!x64arm_hull_push(&blocks, ins->opcode))
                return VKD3D_ERROR_INVALID_SHADER;
        }
        else if (x64arm_hull_closes_block(ins->opcode))
        {
            if (!blocks.depth)
                return VKD3D_ERROR_INVALID_SHADER;
            --blocks.depth;
        }
        else if (ins->opcode == VSIR_OP_RETP || (ins->opcode == VSIR_OP_RET && blocks.depth))
        {
            early = true;
            inner |= x64arm_hull_innermost_breakable(&blocks) != 0;
        }
        else if (ins->opcode == VSIR_OP_RET)
        {
            break;
        }
    }
    if (!ins || !early)
    {
        *it = body;
        return VKD3D_OK;
    }

    location = vsir_program_iterator_current(it)->location;
    if (!(ins = vsir_program_iterator_insert_before_and_move(it, inner ? 2 : 1)))
        return VKD3D_ERROR_OUT_OF_MEMORY;
    if (inner)
    {
        flag = program->temp_count++;
        if (!x64arm_hull_set_flag(program, ins, &location, flag, 0))
            return VKD3D_ERROR_OUT_OF_MEMORY;
        ins = vsir_program_iterator_next(it);
    }
    vsir_instruction_init(ins, &location, VSIR_OP_LOOP);

    blocks.depth = 0;
    while ((ins = vsir_program_iterator_next(it)))
    {
        location = ins->location;
        if (x64arm_hull_opens_block(ins->opcode))
        {
            x64arm_hull_push(&blocks, ins->opcode);
            continue;
        }
        if (x64arm_hull_closes_block(ins->opcode))
        {
            forward = blocks.returns[blocks.depth];
            --blocks.depth;
            if (!forward)
                continue;
            /* if_nz flag; break; endif */
            if (!vsir_program_iterator_insert_after(it, 3))
                return VKD3D_ERROR_OUT_OF_MEMORY;
            ins = vsir_program_iterator_next(it);
            if (!vsir_instruction_init_with_params(program, ins, &location, VSIR_OP_IF, 0, 1))
                return VKD3D_ERROR_OUT_OF_MEMORY;
            ins->flags = VKD3D_SHADER_CONDITIONAL_OP_NZ;
            vsir_src_operand_init_temp_u32(&ins->src[0], flag);
            vsir_instruction_init(vsir_program_iterator_next(it), &location, VSIR_OP_BREAK);
            vsir_instruction_init(vsir_program_iterator_next(it), &location, VSIR_OP_ENDIF);
            if ((target = x64arm_hull_innermost_breakable(&blocks)))
                blocks.returns[target] = true;
            continue;
        }
        if (ins->opcode == VSIR_OP_RET && !blocks.depth)
        {
            /* The final return: leave the wrapping loop first. */
            if (!vsir_program_iterator_insert_before(it, &ins_it, 2))
                return VKD3D_ERROR_OUT_OF_MEMORY;
            vsir_instruction_init(vsir_program_iterator_current(&ins_it), &location, VSIR_OP_BREAK);
            vsir_instruction_init(vsir_program_iterator_next(&ins_it), &location, VSIR_OP_ENDLOOP);
            return VKD3D_OK;
        }
        if (ins->opcode != VSIR_OP_RET && ins->opcode != VSIR_OP_RETP)
            continue;

        /* [if cond;] [mov flag, ~0;] break; [endif] */
        condition = ins->opcode == VSIR_OP_RETP ? ins->src : NULL;
        condition_flags = ins->flags;
        target = x64arm_hull_innermost_breakable(&blocks);
        if ((condition || target) && !vsir_program_iterator_insert_after(it, (condition ? 2 : 0) + (target ? 1 : 0)))
            return VKD3D_ERROR_OUT_OF_MEMORY;
        ins = vsir_program_iterator_current(it);
        if (condition)
        {
            vsir_instruction_init(ins, &location, VSIR_OP_IF);
            ins->src = condition;
            ins->src_count = 1;
            ins->flags = condition_flags;
            ins = vsir_program_iterator_next(it);
        }
        if (target)
        {
            if (!x64arm_hull_set_flag(program, ins, &location, flag, ~0u))
                return VKD3D_ERROR_OUT_OF_MEMORY;
            blocks.returns[target] = true;
            ins = vsir_program_iterator_next(it);
        }
        vsir_instruction_init(ins, &location, VSIR_OP_BREAK);
        if (condition)
            vsir_instruction_init(vsir_program_iterator_next(it), &location, VSIR_OP_ENDIF);
    }

    return VKD3D_ERROR_INVALID_SHADER;
}

static enum vkd3d_result x64arm_hull_lower_returns(struct vsir_program *program)
{
    struct vsir_program_iterator it = vsir_program_iterator(&program->instructions);
    struct vkd3d_shader_instruction *ins;
    enum vkd3d_result result;

    for (ins = vsir_program_iterator_head(&it); ins; ins = vsir_program_iterator_next(&it))
    {
        if (!vsir_opcode_is_fork_or_join_phase(ins->opcode))
            continue;
        vsir_program_iterator_next(&it);
        if ((result = x64arm_hull_lower_phase_returns(program, &it)) < 0)
            return result;
    }

    return VKD3D_OK;
}

static enum vkd3d_result vsir_program_flatten_hull_shader_phases(struct vsir_program *program,
        struct vsir_transformation_context *ctx)
{
    struct hull_flattener flattener = {program};
    struct vkd3d_shader_instruction *ins;
    enum vkd3d_result result = VKD3D_OK;

    if ((result = x64arm_hull_lower_returns(program)) < 0)
        return result;
]=])
