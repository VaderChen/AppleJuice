# DXIL 原生 16 位元型別（-enable-16bit-types，全域旗標 0x800000）。
# 前端維持「32 位元資料型別＋16 位元最低精度」的描述；SPIR-V 輸出端的 SSA 值與暫存器改為真正的 half／ushort：
# 讀取依運算元的精度標記擴展（浮點轉換、零擴充或符號擴充），寫入時縮窄，位元轉換因此保留原始 16 個位元。
# 先前一律以 32 位元運算，half 與 int16 互轉會得到 32 位元浮點的位元樣式，零擴充與右移也會帶入符號位元。
# 常用浮點運算在來源都是 half 時直接以 half 輸出（Metal 的 min、fma 等函式無法由後段編譯器自行縮窄）。
# 沒有原生 16 位元旗標的著色器（含最低精度）維持原本的 32 位元運算。
set(x64arm_vkd3d_library "${vkd3d_shader_SOURCE_DIR}/libs/vkd3d-shader")

x64arm_vkd3d_patch("${x64arm_vkd3d_library}/vkd3d_shader_private.h"
  [=[static inline bool data_type_is_64_bit(enum vsir_data_type data_type)
{
    return data_type == VSIR_DATA_F64 || data_type == VSIR_DATA_I64 || data_type == VSIR_DATA_U64;
}
]=]
  [=[static inline bool data_type_is_64_bit(enum vsir_data_type data_type)
{
    return data_type == VSIR_DATA_F64 || data_type == VSIR_DATA_I64 || data_type == VSIR_DATA_U64;
}

/* x64arm: whether an operand carries a 16-bit value (cmake/Vkd3dNative16Types.cmake). */
static inline bool x64arm_precision_is_16bit(enum vkd3d_shader_register_precision precision)
{
    return precision == VKD3D_SHADER_REGISTER_PRECISION_MIN_FLOAT_16
            || precision == VKD3D_SHADER_REGISTER_PRECISION_MIN_INT_16
            || precision == VKD3D_SHADER_REGISTER_PRECISION_MIN_UINT_16;
}
]=])

# ---- 前端 ----
# 原生 16 位元常數緩衝的一列（8 個 16 位元值）以四個 32 位元字組保存，不帶 16 位元精度。
x64arm_vkd3d_patch("${x64arm_vkd3d_library}/dxil.c"
  [=[        case VALUE_TYPE_SSA:
            VKD3D_ASSERT(sm6_type_is_numeric(value->type) || sm6_type_is_struct(value->type));
            vsir_operand_init_with_id(reg, VSIR_REGISTER_SSA, data_type, value->u.ssa.id);]=]
  [=[        case VALUE_TYPE_SSA:
            VKD3D_ASSERT(sm6_type_is_numeric(value->type) || sm6_type_is_struct(value->type));
            /* x64arm: a native 16-bit constant buffer row is held as four raw 32-bit words. */
            if (sm6_type_is_struct(value->type) && value->type->u.struc->elem_count == 8 && scalar_type->u.width == 16)
                data_type = VSIR_DATA_U32;
            vsir_operand_init_with_id(reg, VSIR_REGISTER_SSA, data_type, value->u.ssa.id);]=])

# 減法的取負值中間結果與來源同精度。
x64arm_vkd3d_patch("${x64arm_vkd3d_library}/dxil.c"
  [=[        vsir_operand_init_with_id(&dst_params[0].reg, VSIR_REGISTER_SSA, src_params[0].reg.data_type, aux_id);
    }]=]
  [=[        vsir_operand_init_with_id(&dst_params[0].reg, VSIR_REGISTER_SSA, src_params[0].reg.data_type, aux_id);
        dst_params[0].reg.precision = src_params[0].reg.precision;
    }]=])
x64arm_vkd3d_patch("${x64arm_vkd3d_library}/dxil.c"
  [=[        vsir_operand_init_with_id(&src_params[1].reg, VSIR_REGISTER_SSA, src_params[0].reg.data_type, aux_id);
    }]=]
  [=[        vsir_operand_init_with_id(&src_params[1].reg, VSIR_REGISTER_SSA, src_params[0].reg.data_type, aux_id);
        src_params[1].reg.precision = src_params[0].reg.precision;
    }]=])

# 由純量組成向量時，全部分量都是同一種 16 位元值就保留精度。
x64arm_vkd3d_patch("${x64arm_vkd3d_library}/dxil.c"
  [=[    vsir_operand_init_with_id(reg, VSIR_REGISTER_TEMP, operand_regs[0].data_type, state->temp_idx++);
    reg->dimension = VSIR_DIMENSION_VEC4;

    for (i = 0; i < component_count; ++i)
    {
        if (!(ins = sm6_parser_add_function_instruction(sm6, state)))
            return false;]=]
  [=[    vsir_operand_init_with_id(reg, VSIR_REGISTER_TEMP, operand_regs[0].data_type, state->temp_idx++);
    reg->dimension = VSIR_DIMENSION_VEC4;
    reg->precision = operand_regs[0].precision;
    for (i = 1; i < component_count; ++i)
    {
        if (operand_regs[i].precision != operand_regs[0].precision)
            reg->precision = VKD3D_SHADER_REGISTER_PRECISION_DEFAULT;
    }

    for (i = 0; i < component_count; ++i)
    {
        if (!(ins = sm6_parser_add_function_instruction(sm6, state)))
            return false;]=])

# 轉型：符號擴充的來源標為有號；同寬度的 16 位元位元轉換以目的端的精度讀取來源的原始位元。
x64arm_vkd3d_patch("${x64arm_vkd3d_library}/dxil.c"
  [=[        case CAST_SEXT:
            op = VSIR_OP_ITOI;]=]
  [=[        case CAST_SEXT:
            if (from->u.width == 16)
                *src_type_flags |= DXIL_TYPE_SIGNED;
            op = VSIR_OP_ITOI;]=])
x64arm_vkd3d_patch("${x64arm_vkd3d_library}/dxil.c"
  [=[    if (op == VSIR_OP_MOV)
        src_param->reg.data_type = ins->dst[0].reg.data_type;
}]=]
  [=[    if (op == VSIR_OP_MOV)
        src_param->reg.data_type = ins->dst[0].reg.data_type;
    if (op == VSIR_OP_MOV && value->type->u.width == 16 && type->u.width == 16)
        src_param->reg.precision = ins->dst[0].reg.precision;
}]=])

# ---- 中間表示 ----
# 複製傳播不得跨越 16／32 位元的寬度轉換；傳播後的精度取自使用端（同寬度的重新解讀）。
x64arm_vkd3d_patch("${x64arm_vkd3d_library}/ir.c"
  [=[    dst_data_type = ins->dst[0].reg.data_type;
    src_data_type = ins->src[0].reg.data_type;
    if (data_type_is_64_bit(dst_data_type) != data_type_is_64_bit(src_data_type))
        return false;
]=]
  [=[    dst_data_type = ins->dst[0].reg.data_type;
    src_data_type = ins->src[0].reg.data_type;
    if (data_type_is_64_bit(dst_data_type) != data_type_is_64_bit(src_data_type))
        return false;
    /* x64arm: a move between 16-bit and 32-bit operands converts the value. */
    if ((program->global_flags & VKD3DSGF_ENABLE_NATIVE_LOW_PRECISION)
            && x64arm_precision_is_16bit(ins->dst[0].reg.precision)
            != x64arm_precision_is_16bit(ins->src[0].reg.precision))
        return false;
]=])
x64arm_vkd3d_patch("${x64arm_vkd3d_library}/ir.c"
  [=[            mov_src = &mov->src[0];
            data_type = src->reg.data_type;

            TRACE("Propagating write to sr%u into %s instruction.\n",
                    src->reg.idx[0].offset, vsir_opcode_get_name(ins->opcode, "<unknown>"));

            src->reg = mov_src->reg;
            src->reg.data_type = data_type;
]=]
  [=[            mov_src = &mov->src[0];
            data_type = src->reg.data_type;
            x64arm_precision = VKD3D_SHADER_REGISTER_PRECISION_DEFAULT;
            if ((program->global_flags & VKD3DSGF_ENABLE_NATIVE_LOW_PRECISION)
                    && x64arm_precision_is_16bit(src->reg.precision))
            {
                /* x64arm: only SSA values hold raw 16-bit patterns. Constants and shader inputs hold
                 * converted 32-bit values, which cannot be reinterpreted between float and integer. */
                if (mov_src->reg.type != VSIR_REGISTER_SSA
                        && (src->reg.precision == VKD3D_SHADER_REGISTER_PRECISION_MIN_FLOAT_16)
                        != (mov_src->reg.precision == VKD3D_SHADER_REGISTER_PRECISION_MIN_FLOAT_16))
                    continue;
                x64arm_precision = src->reg.precision;
            }

            TRACE("Propagating write to sr%u into %s instruction.\n",
                    src->reg.idx[0].offset, vsir_opcode_get_name(ins->opcode, "<unknown>"));

            src->reg = mov_src->reg;
            src->reg.data_type = data_type;
            if (x64arm_precision != VKD3D_SHADER_REGISTER_PRECISION_DEFAULT)
                src->reg.precision = x64arm_precision;
]=])
x64arm_vkd3d_patch("${x64arm_vkd3d_library}/ir.c"
  [=[            const struct vkd3d_shader_instruction *mov;
            const struct vsir_src_operand *mov_src;
            enum vsir_data_type data_type;
            uint32_t new_swizzle = 0;
]=]
  [=[            enum vkd3d_shader_register_precision x64arm_precision;
            const struct vkd3d_shader_instruction *mov;
            const struct vsir_src_operand *mov_src;
            enum vsir_data_type data_type;
            uint32_t new_swizzle = 0;
]=])
# 輸出暫存器是 32 位元：縮窄後再輸出的值不可把縮窄步驟合併掉。
x64arm_vkd3d_patch("${x64arm_vkd3d_library}/ir.c"
  [=[    if (src->modifiers || (dst->modifiers & ~VKD3DSPDM_SATURATE)
            || dst->shift || data_type_is_64_bit(src->reg.data_type))
        return;
    for (unsigned int i = 0; i < dst->reg.idx_count; ++i)]=]
  [=[    if (src->modifiers || (dst->modifiers & ~VKD3DSPDM_SATURATE)
            || dst->shift || data_type_is_64_bit(src->reg.data_type))
        return;
    if (src->reg.precision != dst->reg.precision && x64arm_precision_is_16bit(src->reg.precision))
        return;
    for (unsigned int i = 0; i < dst->reg.idx_count; ++i)]=])
# 共用運算式：目的端精度不同就不是同一個值；改成 MOV 時帶上原值的精度。
x64arm_vkd3d_patch("${x64arm_vkd3d_library}/ir.c"
  [=[    if ((ret = vkd3d_u32_compare(a->dst->shift, b->dst->shift)))
        return ret;

    VKD3D_ASSERT(a->src_count == b->src_count);]=]
  [=[    if ((ret = vkd3d_u32_compare(a->dst->shift, b->dst->shift)))
        return ret;
    if ((ret = vkd3d_u32_compare(a->dst->reg.precision, b->dst->reg.precision)))
        return ret;

    VKD3D_ASSERT(a->src_count == b->src_count);]=])
x64arm_vkd3d_patch("${x64arm_vkd3d_library}/ir.c"
  [=[                prev_expr->ins.dst->reg.data_type, prev_expr->ins.dst->reg.dimension);
            mov->src[0].swizzle]=]
  [=[                prev_expr->ins.dst->reg.data_type, prev_expr->ins.dst->reg.dimension);
            mov->src[0].reg.precision = prev_expr->ins.dst->reg.precision;
            mov->src[0].swizzle]=])
# firstbithigh 由最高位元起算：16 位元來源的最高位元是 15。
x64arm_vkd3d_patch("${x64arm_vkd3d_library}/ir.c"
  [=[    vsir_src_operand_init(&ins->src[1], VSIR_REGISTER_IMMCONST, dst[0].reg.data_type, 0);
    ins->src[1].reg.u.immconst_u32[0] = 0x1fu;]=]
  [=[    vsir_src_operand_init(&ins->src[1], VSIR_REGISTER_IMMCONST, dst[0].reg.data_type, 0);
    ins->src[1].reg.u.immconst_u32[0] = x64arm_precision_is_16bit(src[0].reg.precision) ? 0xfu : 0x1fu;]=])

# ---- SPIR-V 輸出 ----
x64arm_vkd3d_patch("${x64arm_vkd3d_library}/spirv.c"
  [=[    struct ssa_register_info *ssa_register_info;
    unsigned int ssa_register_count;

    uint64_t config_flags;]=]
  [=[    struct ssa_register_info *ssa_register_info;
    unsigned int ssa_register_count;

    /* x64arm: native 16-bit types (cmake/Vkd3dNative16Types.cmake). */
    bool x64arm_native16;
    enum {X64ARM_SIGN_OPERAND, X64ARM_SIGN_SIGNED, X64ARM_SIGN_UNSIGNED} x64arm_int16_sign;
    enum vsir_data_type *x64arm_temp_types;

    uint64_t config_flags;]=])
x64arm_vkd3d_patch("${x64arm_vkd3d_library}/spirv.c"
  [=[    vkd3d_free(compiler->ssa_register_info);
    vkd3d_free(compiler->block_label_ids);]=]
  [=[    vkd3d_free(compiler->ssa_register_info);
    vkd3d_free(compiler->x64arm_temp_types);
    vkd3d_free(compiler->block_label_ids);]=])
x64arm_vkd3d_patch("${x64arm_vkd3d_library}/spirv.c"
  [=[    compiler->config_flags = config_flags;
    compiler->program = program;
]=]
  [=[    compiler->config_flags = config_flags;
    compiler->program = program;
    compiler->x64arm_native16 = program->global_flags & VKD3DSGF_ENABLE_NATIVE_LOW_PRECISION;
]=])
x64arm_vkd3d_patch("${x64arm_vkd3d_library}/spirv.c"
  [=[            case VSIR_DATA_F64:
                type_id = vkd3d_spirv_get_op_type_float(builder, 64);
                break;

            case VSIR_DATA_I32:]=]
  [=[            case VSIR_DATA_F64:
                type_id = vkd3d_spirv_get_op_type_float(builder, 64);
                break;

            case VSIR_DATA_F16:
                vkd3d_spirv_enable_capability(builder, SpvCapabilityFloat16);
                type_id = vkd3d_spirv_get_op_type_float(builder, 16);
                break;

            case VSIR_DATA_U16:
                vkd3d_spirv_enable_capability(builder, SpvCapabilityInt16);
                type_id = vkd3d_spirv_get_op_type_int(builder, 16, 0);
                break;

            case VSIR_DATA_I32:]=])
x64arm_vkd3d_patch("${x64arm_vkd3d_library}/spirv.c"
  [=[        register_info->data_type = VSIR_DATA_F32;
        register_info->write_mask = VKD3DSP_WRITEMASK_ALL;
        register_info->structure_stride = 0;
        register_info->binding_base_idx = 0;]=]
  [=[        register_info->data_type = compiler->x64arm_temp_types
                ? compiler->x64arm_temp_types[reg->idx[0].offset] : VSIR_DATA_F32;
        register_info->write_mask = VKD3DSP_WRITEMASK_ALL;
        register_info->structure_stride = 0;
        register_info->binding_base_idx = 0;]=])

# 讀取。
x64arm_vkd3d_patch("${x64arm_vkd3d_library}/spirv.c"
  [=[static uint32_t spirv_compiler_emit_load_reg(struct spirv_compiler *compiler,
        const struct vsir_operand *reg, uint32_t swizzle, uint32_t write_mask)
{
    struct vkd3d_spirv_builder *builder = &compiler->spirv_builder;
    struct vkd3d_shader_register_info reg_info;
    unsigned int component_count;
    uint32_t type_id, val_id;
    uint32_t val_write_mask;
]=]
  [=[static uint32_t spirv_compiler_emit_load_reg(struct spirv_compiler *compiler,
        const struct vsir_operand *reg, uint32_t swizzle, uint32_t write_mask);

/* x64arm: native 16-bit types (cmake/Vkd3dNative16Types.cmake).
 * The DXIL front end describes 16-bit values as 32-bit operands with a 16-bit minimum precision. SSA values and
 * temporaries hold the actual half/ushort value here. The precision of the operand, not its data type, selects how
 * the 16 bits are widened, so bit casts between half and 16-bit integers keep the raw bits. An operand whose data
 * type is F16/U16 reads or writes the 16-bit value itself. Memory registers keep their 32-bit elements. */
static uint32_t x64arm_emit_convert(struct spirv_compiler *compiler, SpvOp op,
        enum vsir_data_type data_type, unsigned int component_count, uint32_t val_id)
{
    struct vkd3d_spirv_builder *builder = &compiler->spirv_builder;

    return vkd3d_spirv_build_op_tr1(builder, &builder->function_stream, op,
            spirv_get_type_id(compiler, data_type, component_count), val_id);
}

/* The 16-bit type held by an SSA value or temporary; VSIR_DATA_UNUSED for everything else. */
static enum vsir_data_type x64arm_held_16bit_type(const struct spirv_compiler *compiler, const struct vsir_operand *reg)
{
    enum vsir_data_type data_type = VSIR_DATA_UNUSED;

    if (reg->type == VSIR_REGISTER_SSA)
        data_type = compiler->ssa_register_info[reg->idx[0].offset].data_type;
    else if (reg->type == VSIR_REGISTER_TEMP && compiler->x64arm_temp_types)
        data_type = compiler->x64arm_temp_types[reg->idx[0].offset];

    return data_type == VSIR_DATA_F16 || data_type == VSIR_DATA_U16 ? data_type : VSIR_DATA_UNUSED;
}

/* Exact for values converted from half by the front end. */
static uint32_t x64arm_f16_bits(uint32_t value)
{
    uint32_t sign = (value >> 16) & 0x8000, exponent = (value >> 23) & 0xff, mantissa = value & 0x7fffff;

    if (exponent == 0xff)
        return sign | 0x7c00 | (mantissa ? 0x200 | (mantissa >> 13) : 0);
    if (exponent >= 143)
        return sign | 0x7c00;
    if (exponent >= 113)
        return sign | ((exponent - 112) << 10) | (mantissa >> 13);
    if (exponent >= 102)
        return sign | ((mantissa | 0x800000) >> (126 - exponent));
    return sign;
}

static uint32_t x64arm_emit_load_reg16(struct spirv_compiler *compiler,
        const struct vsir_operand *reg, uint32_t swizzle, uint32_t write_mask)
{
    bool is_float = reg->precision == VKD3D_SHADER_REGISTER_PRECISION_MIN_FLOAT_16, is_signed, native;
    unsigned int i, component_count = vsir_write_mask_component_count(write_mask);
    enum vsir_data_type held, wide;
    struct vsir_operand raw = *reg;
    uint32_t val_id;

    raw.precision = VKD3D_SHADER_REGISTER_PRECISION_DEFAULT;
    native = reg->data_type == VSIR_DATA_F16 || reg->data_type == VSIR_DATA_U16;
    is_signed = compiler->x64arm_int16_sign == X64ARM_SIGN_OPERAND
            ? reg->precision == VKD3D_SHADER_REGISTER_PRECISION_MIN_INT_16
            : compiler->x64arm_int16_sign == X64ARM_SIGN_SIGNED;

    if (reg->type == VSIR_REGISTER_UNDEF)
        return spirv_compiler_emit_load_undef(compiler, &raw, write_mask);

    if (reg->type == VSIR_REGISTER_IMMCONST)
    {
        for (i = 0; i < (reg->dimension == VSIR_DIMENSION_VEC4 ? VKD3D_VEC4_SIZE : 1); ++i)
        {
            uint32_t value = reg->u.immconst_u32[i];

            if (is_float)
                raw.u.immconst_u32[i] = native ? x64arm_f16_bits(value) : value;
            else
                raw.u.immconst_u32[i] = native || !is_signed ? value & 0xffff : (uint32_t)(int32_t)(int16_t)value;
        }
        return spirv_compiler_emit_load_constant(compiler, &raw, swizzle, write_mask);
    }

    if ((held = x64arm_held_16bit_type(compiler, reg)) != VSIR_DATA_UNUSED)
    {
        raw.data_type = held;
        val_id = spirv_compiler_emit_load_reg(compiler, &raw, swizzle, write_mask);
    }
    else if (is_float && reg->type != VSIR_REGISTER_TEMP)
    {
        if (!native)
            return spirv_compiler_emit_load_reg(compiler, &raw, swizzle, write_mask);
        raw.data_type = VSIR_DATA_F32;
        val_id = spirv_compiler_emit_load_reg(compiler, &raw, swizzle, write_mask);
        return x64arm_emit_convert(compiler, SpvOpFConvert, VSIR_DATA_F16, component_count, val_id);
    }
    else
    {
        /* An integer in memory, or the raw bits in a temporary which also holds 32-bit values. */
        raw.data_type = VSIR_DATA_U32;
        val_id = spirv_compiler_emit_load_reg(compiler, &raw, swizzle, write_mask);
        val_id = x64arm_emit_convert(compiler, SpvOpUConvert, VSIR_DATA_U16, component_count, val_id);
        held = VSIR_DATA_U16;
    }

    if ((held == VSIR_DATA_F16) != is_float)
        val_id = x64arm_emit_convert(compiler, SpvOpBitcast,
                is_float ? VSIR_DATA_F16 : VSIR_DATA_U16, component_count, val_id);
    if (native)
        return val_id;

    wide = is_float ? VSIR_DATA_F32 : is_signed ? VSIR_DATA_I32 : VSIR_DATA_U32;
    val_id = x64arm_emit_convert(compiler, is_float ? SpvOpFConvert : is_signed ? SpvOpSConvert : SpvOpUConvert,
            wide, component_count, val_id);
    if (wide != reg->data_type)
        val_id = x64arm_emit_convert(compiler, SpvOpBitcast, reg->data_type, component_count, val_id);
    return val_id;
}

static uint32_t spirv_compiler_emit_load_reg(struct spirv_compiler *compiler,
        const struct vsir_operand *reg, uint32_t swizzle, uint32_t write_mask)
{
    struct vkd3d_spirv_builder *builder = &compiler->spirv_builder;
    struct vkd3d_shader_register_info reg_info;
    unsigned int component_count;
    uint32_t type_id, val_id;
    uint32_t val_write_mask;

    if (compiler->x64arm_native16)
    {
        struct vsir_operand narrow = *reg;

        if (reg->precision == VKD3D_SHADER_REGISTER_PRECISION_DEFAULT
                && reg->data_type != VSIR_DATA_F16 && reg->data_type != VSIR_DATA_U16)
        {
            enum vsir_data_type held = x64arm_held_16bit_type(compiler, reg);

            if (held != VSIR_DATA_UNUSED)
                narrow.precision = held == VSIR_DATA_F16 ? VKD3D_SHADER_REGISTER_PRECISION_MIN_FLOAT_16
                        : VKD3D_SHADER_REGISTER_PRECISION_MIN_UINT_16;
        }
        if (x64arm_precision_is_16bit(narrow.precision))
            return x64arm_emit_load_reg16(compiler, &narrow, swizzle, write_mask);
    }
]=])

# 寫入。
x64arm_vkd3d_patch("${x64arm_vkd3d_library}/spirv.c"
  [=[static void spirv_compiler_emit_store_reg(struct spirv_compiler *compiler,
        const struct vsir_operand *reg, uint32_t write_mask, uint32_t val_id)
{
    struct vkd3d_spirv_builder *builder = &compiler->spirv_builder;
    struct vkd3d_shader_register_info reg_info;
    uint32_t src_write_mask = write_mask;
    enum vsir_data_type data_type;
    uint32_t type_id;

    VKD3D_ASSERT(!vsir_operand_is_constant_or_undef(reg));
]=]
  [=[static void spirv_compiler_emit_store_reg(struct spirv_compiler *compiler,
        const struct vsir_operand *reg, uint32_t write_mask, uint32_t val_id);

/* x64arm: narrows a value to the 16 bits of its destination (cmake/Vkd3dNative16Types.cmake). */
static void x64arm_emit_store_reg16(struct spirv_compiler *compiler,
        const struct vsir_operand *reg, uint32_t write_mask, uint32_t val_id)
{
    bool is_float = reg->precision == VKD3D_SHADER_REGISTER_PRECISION_MIN_FLOAT_16;
    bool is_signed = reg->precision == VKD3D_SHADER_REGISTER_PRECISION_MIN_INT_16;
    bool is_value = reg->type == VSIR_REGISTER_SSA || reg->type == VSIR_REGISTER_TEMP;
    unsigned int component_count = vsir_write_mask_component_count(write_mask);
    enum vsir_data_type held = reg->data_type, temp_type;
    struct vsir_operand raw = *reg;

    raw.precision = VKD3D_SHADER_REGISTER_PRECISION_DEFAULT;
    if (held != VSIR_DATA_F16 && held != VSIR_DATA_U16)
    {
        if (!is_value && is_float)
        {
            spirv_compiler_emit_store_reg(compiler, &raw, write_mask, val_id);
            return;
        }
        if (is_float && (held == VSIR_DATA_F32 || held == VSIR_DATA_SNORM || held == VSIR_DATA_UNORM))
        {
            held = VSIR_DATA_F16;
            val_id = x64arm_emit_convert(compiler, SpvOpFConvert, held, component_count, val_id);
        }
        else
        {
            if (held != VSIR_DATA_I32 && held != VSIR_DATA_U32)
                val_id = x64arm_emit_convert(compiler, SpvOpBitcast, VSIR_DATA_U32, component_count, val_id);
            held = VSIR_DATA_U16;
            val_id = x64arm_emit_convert(compiler, SpvOpUConvert, held, component_count, val_id);
        }
    }

    if (reg->type == VSIR_REGISTER_SSA)
    {
        raw.data_type = held;
    }
    else if (reg->type == VSIR_REGISTER_TEMP)
    {
        temp_type = x64arm_held_16bit_type(compiler, reg);
        if (temp_type == VSIR_DATA_UNUSED)
        {
            /* The temporary also holds 32-bit values: keep the raw bits in its low half. */
            if (held == VSIR_DATA_F16)
                val_id = x64arm_emit_convert(compiler, SpvOpBitcast, VSIR_DATA_U16, component_count, val_id);
            val_id = x64arm_emit_convert(compiler, SpvOpUConvert, VSIR_DATA_U32, component_count, val_id);
            temp_type = VSIR_DATA_U32;
        }
        else if (temp_type != held)
        {
            val_id = x64arm_emit_convert(compiler, SpvOpBitcast, temp_type, component_count, val_id);
        }
        raw.data_type = temp_type;
    }
    else
    {
        raw.data_type = held == VSIR_DATA_F16 ? VSIR_DATA_F32 : is_signed ? VSIR_DATA_I32 : VSIR_DATA_U32;
        val_id = x64arm_emit_convert(compiler, held == VSIR_DATA_F16 ? SpvOpFConvert
                : is_signed ? SpvOpSConvert : SpvOpUConvert, raw.data_type, component_count, val_id);
    }
    spirv_compiler_emit_store_reg(compiler, &raw, write_mask, val_id);
}

static void spirv_compiler_emit_store_reg(struct spirv_compiler *compiler,
        const struct vsir_operand *reg, uint32_t write_mask, uint32_t val_id)
{
    struct vkd3d_spirv_builder *builder = &compiler->spirv_builder;
    struct vkd3d_shader_register_info reg_info;
    uint32_t src_write_mask = write_mask;
    enum vsir_data_type data_type;
    uint32_t type_id;

    VKD3D_ASSERT(!vsir_operand_is_constant_or_undef(reg));

    if (compiler->x64arm_native16 && x64arm_precision_is_16bit(reg->precision))
    {
        x64arm_emit_store_reg16(compiler, reg, write_mask, val_id);
        return;
    }
]=])
x64arm_vkd3d_patch("${x64arm_vkd3d_library}/spirv.c"
  [=[        zero_id = spirv_compiler_get_constant_double_vector(compiler, 0.0, component_count);
        one_id = spirv_compiler_get_constant_double_vector(compiler, 1.0, component_count);
    }
    else
    {]=]
  [=[        zero_id = spirv_compiler_get_constant_double_vector(compiler, 0.0, component_count);
        one_id = spirv_compiler_get_constant_double_vector(compiler, 1.0, component_count);
    }
    else if (reg->data_type == VSIR_DATA_F16)
    {
        zero_id = spirv_compiler_get_constant_vector(compiler, VSIR_DATA_F16, component_count, 0);
        one_id = spirv_compiler_get_constant_vector(compiler, VSIR_DATA_F16, component_count, 0x3c00);
    }
    else
    {]=])

# 暫存器宣告：只存放 16 位元值的暫存器直接宣告為 half／ushort。
x64arm_vkd3d_patch("${x64arm_vkd3d_library}/spirv.c"
  [=[static void spirv_compiler_emit_temps(struct spirv_compiler *compiler, uint32_t count)
{]=]
  [=[struct x64arm_native16_instruction
{
    struct vkd3d_shader_instruction ins;
    struct vsir_dst_operand dst;
    struct vsir_src_operand src[4];
};

/* x64arm: selects how 16-bit integer sources widen, and rewrites half operations and 16-bit moves to work on the
 * 16-bit values themselves (cmake/Vkd3dNative16Types.cmake). Every other instruction computes in 32 bits. */
static const struct vkd3d_shader_instruction *x64arm_native16_prepare(struct spirv_compiler *compiler,
        const struct vkd3d_shader_instruction *instruction, struct x64arm_native16_instruction *copy)
{
    const enum vkd3d_shader_register_precision half = VKD3D_SHADER_REGISTER_PRECISION_MIN_FLOAT_16;
    unsigned int i, first = 0, count = instruction->src_count;
    bool move = false, compare = false, is_float;

    compiler->x64arm_int16_sign = X64ARM_SIGN_OPERAND;
    switch (instruction->opcode)
    {
        case VSIR_OP_IDIV:
        case VSIR_OP_IGE:
        case VSIR_OP_ILOG2:
        case VSIR_OP_ILT:
        case VSIR_OP_IMAX:
        case VSIR_OP_IMIN:
        case VSIR_OP_IREM:
        case VSIR_OP_ISHR:
        case VSIR_OP_ITOD:
        case VSIR_OP_ITOF:
        case VSIR_OP_ITOI:
        case VSIR_OP_WAVE_OP_IMAX:
        case VSIR_OP_WAVE_OP_IMIN:
            compiler->x64arm_int16_sign = X64ARM_SIGN_SIGNED;
            return instruction;

        case VSIR_OP_BFREV:
        case VSIR_OP_COUNTBITS:
        case VSIR_OP_FIRSTBIT_LO:
        case VSIR_OP_UDIV_SIMPLE:
        case VSIR_OP_UGE:
        case VSIR_OP_ULOG2:
        case VSIR_OP_ULT:
        case VSIR_OP_UMAX:
        case VSIR_OP_UMIN:
        case VSIR_OP_UREM:
        case VSIR_OP_USHR:
        case VSIR_OP_UTOD:
        case VSIR_OP_UTOF:
        case VSIR_OP_UTOU:
        case VSIR_OP_WAVE_OP_UMAX:
        case VSIR_OP_WAVE_OP_UMIN:
            compiler->x64arm_int16_sign = X64ARM_SIGN_UNSIGNED;
            return instruction;

        case VSIR_OP_MOV:
        case VSIR_OP_QUAD_READ_ACROSS_D:
        case VSIR_OP_QUAD_READ_ACROSS_X:
        case VSIR_OP_QUAD_READ_ACROSS_Y:
        case VSIR_OP_QUAD_READ_LANE_AT:
        case VSIR_OP_WAVE_READ_LANE_AT:
        case VSIR_OP_WAVE_READ_LANE_FIRST:
            move = true;
            count = 1;
            break;

        case VSIR_OP_MOVC:
            move = true;
            first = 1;
            break;

        case VSIR_OP_ABS:
        case VSIR_OP_ADD:
        case VSIR_OP_COS:
        case VSIR_OP_DIV:
        case VSIR_OP_DP2:
        case VSIR_OP_DP3:
        case VSIR_OP_DP4:
        case VSIR_OP_EXP:
        case VSIR_OP_FRC:
        case VSIR_OP_LOG:
        case VSIR_OP_MAD:
        case VSIR_OP_MAX:
        case VSIR_OP_MIN:
        case VSIR_OP_MUL:
        case VSIR_OP_NEG:
        case VSIR_OP_ROUND_NE:
        case VSIR_OP_ROUND_NI:
        case VSIR_OP_ROUND_PI:
        case VSIR_OP_ROUND_Z:
        case VSIR_OP_RSQ:
        case VSIR_OP_SATURATE:
        case VSIR_OP_SIN:
        case VSIR_OP_SQRT:
            break;

        case VSIR_OP_EQO:
        case VSIR_OP_EQU:
        case VSIR_OP_GEO:
        case VSIR_OP_GEU:
        case VSIR_OP_ISFINITE:
        case VSIR_OP_ISINF:
        case VSIR_OP_ISNAN:
        case VSIR_OP_LTO:
        case VSIR_OP_LTU:
        case VSIR_OP_NEO:
        case VSIR_OP_NEU:
        case VSIR_OP_ORD:
        case VSIR_OP_UNO:
            compare = true;
            break;

        default:
            return instruction;
    }

    if (instruction->dst_count != 1 || instruction->src_count > ARRAY_SIZE(copy->src) || count <= first)
        return instruction;
    is_float = instruction->src[first].reg.precision == half;
    if (!move && !is_float)
        return instruction;
    for (i = first; i < count; ++i)
    {
        if (!x64arm_precision_is_16bit(instruction->src[i].reg.precision)
                || (instruction->src[i].reg.precision == half) != is_float || instruction->src[i].modifiers)
            return instruction;
    }
    if (!compare && (!x64arm_precision_is_16bit(instruction->dst->reg.precision)
            || (instruction->dst->reg.precision == half) != is_float || instruction->dst->modifiers))
        return instruction;

    copy->ins = *instruction;
    copy->dst = *instruction->dst;
    copy->ins.dst = &copy->dst;
    copy->ins.src = copy->src;
    for (i = 0; i < instruction->src_count; ++i)
    {
        copy->src[i] = instruction->src[i];
        if (i >= first && i < count)
            copy->src[i].reg.data_type = is_float ? VSIR_DATA_F16 : VSIR_DATA_U16;
    }
    if (!compare)
        copy->dst.reg.data_type = is_float ? VSIR_DATA_F16 : VSIR_DATA_U16;
    return &copy->ins;
}

static void x64arm_classify_temp(const struct spirv_compiler *compiler, const struct vsir_operand *reg, uint32_t count)
{
    enum vsir_data_type *type, use = VSIR_DATA_F32;
    unsigned int i;

    for (i = 0; i < reg->idx_count; ++i)
    {
        if (reg->idx[i].rel_addr)
            x64arm_classify_temp(compiler, &reg->idx[i].rel_addr->reg, count);
    }
    if (reg->type != VSIR_REGISTER_TEMP || reg->idx[0].offset >= count)
        return;
    if (x64arm_precision_is_16bit(reg->precision))
        use = reg->precision == VKD3D_SHADER_REGISTER_PRECISION_MIN_FLOAT_16 ? VSIR_DATA_F16 : VSIR_DATA_U16;
    type = &compiler->x64arm_temp_types[reg->idx[0].offset];
    if (*type == VSIR_DATA_UNUSED || use == VSIR_DATA_F32)
        *type = use;
}

/* x64arm: temporaries which only ever hold 16-bit values are declared with a 16-bit type. */
static void x64arm_classify_temps(struct spirv_compiler *compiler, uint32_t count)
{
    struct vsir_program_iterator it = vsir_program_iterator(&compiler->program->instructions);
    const struct vkd3d_shader_instruction *ins;
    unsigned int i;

    if (!(compiler->x64arm_temp_types = vkd3d_calloc(count, sizeof(*compiler->x64arm_temp_types))))
    {
        spirv_compiler_error(compiler, VKD3D_SHADER_ERROR_SPV_OUT_OF_MEMORY, "Failed to allocate temporary types.");
        return;
    }
    for (i = 0; i < count; ++i)
        compiler->x64arm_temp_types[i] = VSIR_DATA_UNUSED;
    for (ins = vsir_program_iterator_head(&it); ins; ins = vsir_program_iterator_next(&it))
    {
        for (i = 0; i < ins->dst_count; ++i)
            x64arm_classify_temp(compiler, &ins->dst[i].reg, count);
        for (i = 0; i < ins->src_count; ++i)
            x64arm_classify_temp(compiler, &ins->src[i].reg, count);
    }
    for (i = 0; i < count; ++i)
    {
        if (compiler->x64arm_temp_types[i] == VSIR_DATA_UNUSED)
            compiler->x64arm_temp_types[i] = VSIR_DATA_F32;
    }
}

static void spirv_compiler_emit_temps(struct spirv_compiler *compiler, uint32_t count)
{]=])
x64arm_vkd3d_patch("${x64arm_vkd3d_library}/spirv.c"
  [=[    VKD3D_ASSERT(!compiler->temp_count);
    compiler->temp_count = count;
    for (i = 0; i < compiler->temp_count; ++i)
    {
        id = spirv_compiler_emit_variable(compiler, &builder->global_stream,
                SpvStorageClassPrivate, VSIR_DATA_F32, VKD3D_VEC4_SIZE);]=]
  [=[    VKD3D_ASSERT(!compiler->temp_count);
    compiler->temp_count = count;
    if (compiler->x64arm_native16)
    {
        x64arm_classify_temps(compiler, count);
        /* Declare the types first: the temporaries must get consecutive ids. */
        for (i = 0; compiler->x64arm_temp_types && i < count; ++i)
            vkd3d_spirv_get_op_type_pointer(builder, SpvStorageClassPrivate,
                    spirv_get_type_id(compiler, compiler->x64arm_temp_types[i], VKD3D_VEC4_SIZE));
    }
    for (i = 0; i < compiler->temp_count; ++i)
    {
        id = spirv_compiler_emit_variable(compiler, &builder->global_stream, SpvStorageClassPrivate,
                compiler->x64arm_temp_types ? compiler->x64arm_temp_types[i] : VSIR_DATA_F32, VKD3D_VEC4_SIZE);]=])

# 整塊複製只適用於精度相同的兩個運算元。
x64arm_vkd3d_patch("${x64arm_vkd3d_library}/spirv.c"
  [=[            || src->reg.type == VSIR_REGISTER_PARAMETER || dst->modifiers || src->modifiers)
        goto general_implementation;]=]
  [=[            || src->reg.type == VSIR_REGISTER_PARAMETER || dst->modifiers || src->modifiers
            || (compiler->x64arm_native16 && src->reg.precision != dst->reg.precision))
        goto general_implementation;]=])

# 16 位元的位元反轉：32 位元反轉後取高 16 位元。
x64arm_vkd3d_patch("${x64arm_vkd3d_library}/spirv.c"
  [=[    val_id = vkd3d_spirv_build_op_trv(builder, &builder->function_stream, op, type_id,
            src_ids, instruction->src_count);
    if (instruction->flags & VKD3DSI_PRECISE_XYZW)
        vkd3d_spirv_build_op_decorate(builder, val_id, SpvDecorationNoContraction, NULL, 0);
]=]
  [=[    val_id = vkd3d_spirv_build_op_trv(builder, &builder->function_stream, op, type_id,
            src_ids, instruction->src_count);
    if (instruction->flags & VKD3DSI_PRECISE_XYZW)
        vkd3d_spirv_build_op_decorate(builder, val_id, SpvDecorationNoContraction, NULL, 0);
    if (instruction->opcode == VSIR_OP_BFREV && compiler->x64arm_native16
            && x64arm_precision_is_16bit(src->reg.precision))
        val_id = vkd3d_spirv_build_op_tr2(builder, &builder->function_stream, SpvOpShiftRightLogical, type_id, val_id,
                spirv_compiler_get_constant_uint_vector(compiler, 16, vsir_write_mask_component_count(dst->write_mask)));
]=])

# 逐指令：依指令決定 16 位元整數的擴充方式，並把只處理 half 的運算改成 half。
# 函式定義放在暫存器宣告之前（上方），此處只插入呼叫；函式標頭第一行屬於網格著色器修補的範圍，不得改動。
x64arm_vkd3d_patch("${x64arm_vkd3d_library}/spirv.c"
  [=[        const struct vkd3d_shader_instruction *instruction)
{
    compiler->location = instruction->location;]=]
  [=[        const struct vkd3d_shader_instruction *instruction)
{
    struct x64arm_native16_instruction native16;

    if (compiler->x64arm_native16)
        instruction = x64arm_native16_prepare(compiler, instruction, &native16);
    compiler->location = instruction->location;]=])
