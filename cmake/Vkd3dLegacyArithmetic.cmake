# VS／PS 1–3 尚未降階的算術指令：expp、logp、dst、crs、sgn、cnd。逐分量先讀來源再寫目的（目的可與來源同暫存器），保留寫入遮罩。
# https://learn.microsoft.com/en-us/windows/win32/direct3dhlsl/expp---vs
# https://learn.microsoft.com/en-us/windows/win32/direct3dhlsl/logp---vs
# https://learn.microsoft.com/en-us/windows/win32/direct3dhlsl/dst---vs
# https://learn.microsoft.com/en-us/windows/win32/direct3dhlsl/crs---vs
# https://learn.microsoft.com/en-us/windows/win32/direct3dhlsl/sgn---vs
# https://learn.microsoft.com/en-us/windows/win32/direct3dhlsl/cnd---ps
x64arm_vkd3d_patch("${vkd3d_shader_SOURCE_DIR}/libs/vkd3d-shader/spirv.c"
  [=[static void spirv_compiler_emit_lit(struct spirv_compiler *compiler,]=]
  [=[static void spirv_compiler_emit_legacy_arithmetic(struct spirv_compiler *compiler,
        const struct vkd3d_shader_instruction *instruction)
{
    struct vkd3d_spirv_builder *builder = &compiler->spirv_builder;
    const struct vsir_src_operand *src = instruction->src;
    const struct vsir_dst_operand *dst = instruction->dst;
    uint32_t type = spirv_get_type_id(compiler, VSIR_DATA_F32, 1);
    uint32_t boolean = spirv_get_type_id(compiler, VSIR_DATA_BOOL, 1);
    uint32_t zero = spirv_compiler_get_constant_float(compiler, 0.0f);
    uint32_t one = spirv_compiler_get_constant_float(compiler, 1.0f);
    uint32_t set = vkd3d_spirv_get_glsl_std450_instr_set(builder);
    uint32_t values[4] = {zero, zero, zero, zero}, packed[4], a[4], b[4], c[4], operands[2], test;
    unsigned int count = 0, i;

#define X64ARM_LOAD(array, operand, index) ((array)[index] = spirv_compiler_emit_load_src(compiler, &src[operand], 1u << (index)))
#define X64ARM_OP2(op, left, right) vkd3d_spirv_build_op_tr2(builder, &builder->function_stream, op, type, left, right)
#define X64ARM_EXT1(op, value) (operands[0] = (value), vkd3d_spirv_build_op_ext_inst(builder, type, set, op, operands, 1))
    switch (instruction->opcode)
    {
        case VSIR_OP_EXPP:
            if (compiler->program->shader_version.major < 2)
            {
                /* vs_1_1：x = 2^floor(w)、y = w - floor(w)、z = 2^w、w = 1。 */
                uint32_t w = X64ARM_LOAD(a, 0, 3), whole = X64ARM_EXT1(GLSLstd450Floor, w);
                values[0] = X64ARM_EXT1(GLSLstd450Exp2, whole);
                values[1] = X64ARM_OP2(SpvOpFSub, w, whole);
                values[2] = X64ARM_EXT1(GLSLstd450Exp2, w);
                values[3] = one;
                break;
            }
            for (i = 0; i < 4; ++i)
                if (dst->write_mask & (1u << i))
                    values[i] = X64ARM_EXT1(GLSLstd450Exp2, X64ARM_LOAD(a, 0, i));
            break;

        case VSIR_OP_LOGP:
            /* v = |src|；v 為 0 時結果是 -FLT_MAX。 */
            for (i = 0; i < 4; ++i)
            {
                if (!(dst->write_mask & (1u << i)))
                    continue;
                a[i] = X64ARM_EXT1(GLSLstd450FAbs, X64ARM_LOAD(a, 0, i));
                test = vkd3d_spirv_build_op_tr2(builder, &builder->function_stream, SpvOpFOrdNotEqual, boolean, a[i], zero);
                /* 0 不送入 log2，避免未選中的分支產生未定義運算。 */
                b[i] = X64ARM_EXT1(GLSLstd450Log2, vkd3d_spirv_build_op_select(builder, type, test, a[i], one));
                values[i] = vkd3d_spirv_build_op_select(builder, type, test, b[i],
                        spirv_compiler_get_constant_float(compiler, -3.402823466e+38f));
            }
            break;

        case VSIR_OP_DST:
            /* x = 1、y = src0.y * src1.y、z = src0.z、w = src1.w。 */
            values[0] = one;
            if (dst->write_mask & VKD3DSP_WRITEMASK_1)
                values[1] = X64ARM_OP2(SpvOpFMul, X64ARM_LOAD(a, 0, 1), X64ARM_LOAD(b, 1, 1));
            if (dst->write_mask & VKD3DSP_WRITEMASK_2)
                values[2] = X64ARM_LOAD(a, 0, 2);
            if (dst->write_mask & VKD3DSP_WRITEMASK_3)
                values[3] = X64ARM_LOAD(b, 1, 3);
            break;

        case VSIR_OP_CRS:
            for (i = 0; i < 3; ++i)
            {
                X64ARM_LOAD(a, 0, i);
                X64ARM_LOAD(b, 1, i);
            }
            for (i = 0; i < 3; ++i)
                values[i] = X64ARM_OP2(SpvOpFSub, X64ARM_OP2(SpvOpFMul, a[(i + 1) % 3], b[(i + 2) % 3]),
                        X64ARM_OP2(SpvOpFMul, a[(i + 2) % 3], b[(i + 1) % 3]));
            break;

        case VSIR_OP_SGN:
            /* 第二、三個來源只是暫存用的暫存器，結果與它們無關。 */
            for (i = 0; i < 4; ++i)
                if (dst->write_mask & (1u << i))
                    values[i] = X64ARM_EXT1(GLSLstd450FSign, X64ARM_LOAD(a, 0, i));
            break;

        case VSIR_OP_CND:
            /* 逐分量 src0 > 0.5 ? src1 : src2；ps_1_1～1_3 的 src0 是 r0.a（重複同一分量），結果相同。 */
            for (i = 0; i < 4; ++i)
            {
                if (!(dst->write_mask & (1u << i)))
                    continue;
                X64ARM_LOAD(a, 0, i);
                X64ARM_LOAD(b, 1, i);
                X64ARM_LOAD(c, 2, i);
                test = vkd3d_spirv_build_op_tr2(builder, &builder->function_stream, SpvOpFOrdGreaterThan, boolean, a[i],
                        spirv_compiler_get_constant_float(compiler, 0.5f));
                values[i] = vkd3d_spirv_build_op_select(builder, type, test, b[i], c[i]);
            }
            break;

        default:
            vkd3d_unreachable();
    }
#undef X64ARM_LOAD
#undef X64ARM_OP2
#undef X64ARM_EXT1
    for (i = 0; i < 4; ++i)
        if (dst->write_mask & (1u << i)) packed[count++] = values[i];
    spirv_compiler_emit_store_dst_components(compiler, dst, VSIR_DATA_F32, packed);
}

static void spirv_compiler_emit_lit(struct spirv_compiler *compiler,]=])
x64arm_vkd3d_patch("${vkd3d_shader_SOURCE_DIR}/libs/vkd3d-shader/spirv.c"
  [=[        case VSIR_OP_LIT:
            spirv_compiler_emit_lit(compiler, instruction);]=]
  [=[        case VSIR_OP_EXPP:
        case VSIR_OP_LOGP:
        case VSIR_OP_DST:
        case VSIR_OP_CRS:
        case VSIR_OP_SGN:
        case VSIR_OP_CND:
            spirv_compiler_emit_legacy_arithmetic(compiler, instruction);
            break;
        case VSIR_OP_LIT:
            spirv_compiler_emit_lit(compiler, instruction);]=])
