# 資源讀取結果（dx.types.ResRet.*）的 phi：dxc 對「不同分支各自取樣／讀取、之後合併」的程式產生結構型別的 phi
#（Forza Horizon 6 的像素著色器）。結果與取樣指令本身相同，以一個 vec4 SSA 值表示四個分量：phi 的輸出與各來源
# 都是 vec4（來源不重排），VSIR 驗證器接受 dst 為 vec4 的 phi；phi 降階成暫存器時以整個向量 MOV。
# 狀態分量（第 5 個元素，CheckAccessFullyMapped）只能由取樣指令本身取得，經過 phi 的結果讀到 0。
set(X64ARM_VKD3D_DXIL "${vkd3d_shader_SOURCE_DIR}/libs/vkd3d-shader/dxil.c")
set(X64ARM_VKD3D_IR "${vkd3d_shader_SOURCE_DIR}/libs/vkd3d-shader/ir.c")

x64arm_vkd3d_patch("${X64ARM_VKD3D_DXIL}"
  [=[}

static void sm6_parser_emit_phi(struct sm6_parser *dxil, struct function_emission_state *state)
{]=]
  [=[}

/* x64arm: a phi of a resource operation result (dx.types.ResRet.*) merges the four
 * components as one vec4 SSA value, like the result of the sample/load itself. */
static bool x64arm_phi_aggregate(const struct sm6_type *type)
{
    if (!sm6_type_is_struct(type))
        return false;
    switch (type->u.struc->well_known)
    {
        case WELL_KNOWN_RESRET_F16:
        case WELL_KNOWN_RESRET_F32:
        case WELL_KNOWN_RESRET_I16:
        case WELL_KNOWN_RESRET_I32:
            return true;
        default:
            return false;
    }
}

static void sm6_parser_emit_phi(struct sm6_parser *dxil, struct function_emission_state *state)
{]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_DXIL}"
  [=[    const struct sm6_value *src;
    const struct sm6_type *type;

    if (!(record->operand_count & 1))]=]
  [=[    const struct sm6_value *src;
    const struct sm6_type *type;
    bool aggregate;

    if (!(record->operand_count & 1))]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_DXIL}"
  [=[    if (!(type = sm6_parser_get_type(dxil, record->operands[0])))
        return;
    if (!sm6_type_is_numeric(type))
    {
        /* dxc doesn't seem to use buffer/resource read return types here. */]=]
  [=[    if (!(type = sm6_parser_get_type(dxil, record->operands[0])))
        return;
    aggregate = x64arm_phi_aggregate(type);
    if (!sm6_type_is_numeric(type) && !aggregate)
    {
        /* dxc doesn't seem to use buffer/resource read return types here. */]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_DXIL}"
  [=[        j = i * 2u;
        src_param_init_from_value(&src_params[j], incoming[i].src, 0, dxil);
        vsir_src_operand_init_label(&src_params[j + 1], incoming[i].block_idx + 1);
    }

    if (!instruction_dst_param_init_ssa_scalar(ins, 0, dxil))
        vkd3d_shader_instruction_make_nop(ins);
]=]
  [=[        j = i * 2u;
        src_param_init_from_value(&src_params[j], incoming[i].src, 0, dxil);
        if (aggregate)
        {
            src_params[j].reg.dimension = VSIR_DIMENSION_VEC4;
            src_params[j].swizzle = VKD3D_SHADER_NO_SWIZZLE;
        }
        vsir_src_operand_init_label(&src_params[j + 1], incoming[i].block_idx + 1);
    }

    if (!(aggregate ? instruction_dst_param_init_ssa_vector(ins, VKD3D_VEC4_SIZE, dxil)
            : instruction_dst_param_init_ssa_scalar(ins, 0, dxil)))
        vkd3d_shader_instruction_make_nop(ins);
]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_IR}"
  [=[static void vsir_validate_phi(struct validation_context *ctx, const struct vkd3d_shader_instruction *instruction)
{
    unsigned int i, incoming_count;
]=]
  [=[static void vsir_validate_phi(struct validation_context *ctx, const struct vkd3d_shader_instruction *instruction)
{
    /* x64arm: phis of resource operation results (dx.types.ResRet) are vec4, see sm6_parser_emit_phi(). */
    enum vsir_dimension dimension = instruction->dst_count && instruction->dst[0].reg.dimension == VSIR_DIMENSION_VEC4
            ? VSIR_DIMENSION_VEC4 : VSIR_DIMENSION_SCALAR;
    unsigned int i, incoming_count;
]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_IR}"
  [=[                    "expected SSA, IMMCONST or IMMCONST64.", i, instruction->src[value_idx].reg.type);

        if (instruction->src[value_idx].reg.dimension != VSIR_DIMENSION_SCALAR)
            validator_error(ctx, VKD3D_SHADER_ERROR_VSIR_INVALID_DIMENSION,
                    "Invalid value dimension %#x for incoming %u in PHI instruction, expected scalar.",]=]
  [=[                    "expected SSA, IMMCONST or IMMCONST64.", i, instruction->src[value_idx].reg.type);

        if (instruction->src[value_idx].reg.dimension != dimension)
            validator_error(ctx, VKD3D_SHADER_ERROR_VSIR_INVALID_DIMENSION,
                    "Invalid value dimension %#x for incoming %u in PHI instruction, expected scalar.",]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_IR}"
  [=[                instruction->dst[0].reg.type);

    if (instruction->dst[0].reg.dimension != VSIR_DIMENSION_SCALAR)
        validator_error(ctx, VKD3D_SHADER_ERROR_VSIR_INVALID_DIMENSION,
                "Invalid destination dimension %#x in PHI instruction, expected scalar.",]=]
  [=[                instruction->dst[0].reg.type);

    if (instruction->dst[0].reg.dimension != dimension)
        validator_error(ctx, VKD3D_SHADER_ERROR_VSIR_INVALID_DIMENSION,
                "Invalid destination dimension %#x in PHI instruction, expected scalar.",]=])

