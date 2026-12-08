# D3D12 Tiled Resources Tier 2 的殘留回饋（residency feedback）與 LOD 鉗制：
# - DXIL：取出 dx.types.ResRet 第 5 個元素（status）時，把產生結果的資源指令改成 *_S 形式，第二個目的
#   接收新的 SSA status；有 LOD clamp 的 Sample* 改用 *_CL_S；DX op 71 CheckAccessFullyMapped 對應
#   VSIR_OP_CHECK_ACCESS_FULLY_MAPPED（SM 5.0 DXBC 的 *_S 指令本來就由 tpf.c 解析）。
# - SPIR-V：*_S 產生 OpImageSparse*（結果是 {殘留碼, texel} 結構），殘留碼即 status；CheckAccessFullyMapped
#   以 OpImageSparseTexelsResident 判讀；*_CL_S 加上 MinLod 影像運算元（常數 0 以下不加）。
#   全域旗標 TiledResources（0x1000）接受；緩衝區不是稀疏資源（保留緩衝區以一般緩衝區實作），讀取一律回報已駐留。
# - 掃描：*_S 形式與原形式一樣記錄 UAV 讀取與取樣器使用。
# MSL 端由 cmake/SpirvCrossSparseFeedback.cmake 以 Metal 的 sparse_sample／sparse_read／sparse_gather 實作。
set(X64ARM_VKD3D_DXIL "${vkd3d_shader_SOURCE_DIR}/libs/vkd3d-shader/dxil.c")
set(X64ARM_VKD3D_SPIRV "${vkd3d_shader_SOURCE_DIR}/libs/vkd3d-shader/spirv.c")
set(X64ARM_VKD3D_MAIN "${vkd3d_shader_SOURCE_DIR}/libs/vkd3d-shader/vkd3d_shader_main.c")

x64arm_vkd3d_patch("${X64ARM_VKD3D_DXIL}"
  [=[    DX_BUFFER_STORE                 =  69,
    DX_BUFFER_UPDATE_COUNTER        =  70,
    DX_GET_DIMENSIONS               =  72,
    DX_TEXTURE_GATHER               =  73,]=]
  [=[    DX_BUFFER_STORE                 =  69,
    DX_BUFFER_UPDATE_COUNTER        =  70,
    DX_CHECK_ACCESS_FULLY_MAPPED    =  71,
    DX_GET_DIMENSIONS               =  72,
    DX_TEXTURE_GATHER               =  73,]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_DXIL}"
  [=[    switch (op)
    {
        case DX_ISNAN:
            return VSIR_OP_ISNAN;]=]
  [=[    switch (op)
    {
        case DX_CHECK_ACCESS_FULLY_MAPPED:
            return VSIR_OP_CHECK_ACCESS_FULLY_MAPPED;
        case DX_ISNAN:
            return VSIR_OP_ISNAN;]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_DXIL}"
  [=[    }

    if (clamp_idx && !sm6_value_is_undef(operands[clamp_idx]))
        vkd3d_shader_parser_warning(&dxil->p, VKD3D_SHADER_WARNING_DXIL_IGNORING_OPERANDS,
                "Ignoring LOD clamp value for a sample operation.");

    src_param_init_vector_from_reg(&src_params[0], &coord);]=]
  [=[    }

    /* x64arm: an LOD clamp selects the *_CL_S form (Tiled Resources Tier 2), with a null status until element 4
     * of the result is extracted (see x64arm_dxil_status). */
    if (clamp_idx && !sm6_value_is_undef(operands[clamp_idx]))
    {
        struct vsir_src_operand *clamp_params;
        unsigned int count = ins->src_count;

        if (!(clamp_params = instruction_src_params_alloc(ins, count + 1, dxil)))
        {
            vkd3d_shader_instruction_make_nop(ins);
            return;
        }
        memcpy(clamp_params, src_params, count * sizeof(*clamp_params));
        src_params = clamp_params;
        src_param_init_from_value(&src_params[count], operands[clamp_idx], 0, dxil);
        ins->opcode = op == DX_SAMPLE ? VSIR_OP_SAMPLE_CL_S : op == DX_SAMPLE_B ? VSIR_OP_SAMPLE_B_CL_S
                : op == DX_SAMPLE_C ? VSIR_OP_SAMPLE_C_CL_S : VSIR_OP_SAMPLE_GRAD_CL_S;
    }

    src_param_init_vector_from_reg(&src_params[0], &coord);]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_DXIL}"
  [=[
    if (!instruction_dst_param_init_ssa_vector(ins, component_count, dxil))
        vkd3d_shader_instruction_make_nop(ins);
}
]=]
  [=[
    if (!instruction_dst_param_init_ssa_vector(ins, component_count, dxil))
    {
        vkd3d_shader_instruction_make_nop(ins);
        return;
    }
    if (ins->src_count > 3 && (ins->opcode == VSIR_OP_SAMPLE_CL_S || ins->opcode == VSIR_OP_SAMPLE_B_CL_S
            || ins->opcode == VSIR_OP_SAMPLE_C_CL_S || ins->opcode == VSIR_OP_SAMPLE_GRAD_CL_S))
    {
        struct vsir_dst_operand *dst_params, texel = ins->dst[0];

        if (!(dst_params = instruction_dst_params_alloc(ins, 2, dxil)))
        {
            vkd3d_shader_instruction_make_nop(ins);
            return;
        }
        dst_params[0] = texel;
        vsir_dst_operand_init_null(&dst_params[1]);
    }
}
]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_DXIL}"
  [=[    [DX_CALCULATE_LOD                 ] = {"f", "HHfffb", sm6_parser_emit_dx_calculate_lod},
    [DX_CBUFFER_LOAD_LEGACY           ] = {"o", "Hi",   sm6_parser_emit_dx_cbuffer_load},
    [DX_COS                           ] = {"g", "R",    sm6_parser_emit_dx_unary},
    [DX_COUNT_BITS                    ] = {"i", "m",    sm6_parser_emit_dx_unary},]=]
  [=[    [DX_CALCULATE_LOD                 ] = {"f", "HHfffb", sm6_parser_emit_dx_calculate_lod},
    [DX_CBUFFER_LOAD_LEGACY           ] = {"o", "Hi",   sm6_parser_emit_dx_cbuffer_load},
    [DX_CHECK_ACCESS_FULLY_MAPPED     ] = {"1", "i",    sm6_parser_emit_dx_unary},
    [DX_COS                           ] = {"g", "R",    sm6_parser_emit_dx_unary},
    [DX_COUNT_BITS                    ] = {"i", "m",    sm6_parser_emit_dx_unary},]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_DXIL}"
  [=[}

static void sm6_parser_emit_extractval(struct sm6_parser *dxil, struct function_emission_state *state)
{]=]
  [=[}

/* x64arm: D3D12 Tiled Resources Tier 2 status, element 4 of dx.types.ResRet. Extracting it turns the resource
 * operation that produced the result into its *_S form, whose second destination receives the status as a new SSA
 * value; the clampless sample forms become *_CL_S with a clamp of 0. Returns false when no producing resource
 * operation is found (the status then reads as resident). */
static enum vkd3d_shader_opcode x64arm_dxil_status_opcode(enum vkd3d_shader_opcode opcode, unsigned int *clamp_src)
{
    *clamp_src = 0;
    switch (opcode)
    {
        case VSIR_OP_SAMPLE: *clamp_src = 3; return VSIR_OP_SAMPLE_CL_S;
        case VSIR_OP_SAMPLE_B: *clamp_src = 4; return VSIR_OP_SAMPLE_B_CL_S;
        case VSIR_OP_SAMPLE_C: *clamp_src = 4; return VSIR_OP_SAMPLE_C_CL_S;
        case VSIR_OP_SAMPLE_GRAD: *clamp_src = 5; return VSIR_OP_SAMPLE_GRAD_CL_S;
        case VSIR_OP_SAMPLE_LOD: return VSIR_OP_SAMPLE_LOD_S;
        case VSIR_OP_SAMPLE_C_LZ: return VSIR_OP_SAMPLE_C_LZ_S;
        case VSIR_OP_LD: return VSIR_OP_LD_S;
        case VSIR_OP_LD2DMS: return VSIR_OP_LD2DMS_S;
        case VSIR_OP_LD_UAV_TYPED: return VSIR_OP_LD_UAV_TYPED_S;
        case VSIR_OP_LD_RAW: return VSIR_OP_LD_RAW_S;
        case VSIR_OP_LD_STRUCTURED: return VSIR_OP_LD_STRUCTURED_S;
        case VSIR_OP_GATHER4: return VSIR_OP_GATHER4_S;
        case VSIR_OP_GATHER4_C: return VSIR_OP_GATHER4_C_S;
        case VSIR_OP_GATHER4_PO: return VSIR_OP_GATHER4_PO_S;
        case VSIR_OP_GATHER4_PO_C: return VSIR_OP_GATHER4_PO_C_S;
        case VSIR_OP_SAMPLE_CL_S:
        case VSIR_OP_SAMPLE_B_CL_S:
        case VSIR_OP_SAMPLE_C_CL_S:
        case VSIR_OP_SAMPLE_GRAD_CL_S:
        case VSIR_OP_SAMPLE_LOD_S:
        case VSIR_OP_SAMPLE_C_LZ_S:
        case VSIR_OP_LD_S:
        case VSIR_OP_LD2DMS_S:
        case VSIR_OP_LD_UAV_TYPED_S:
        case VSIR_OP_LD_RAW_S:
        case VSIR_OP_LD_STRUCTURED_S:
        case VSIR_OP_GATHER4_S:
        case VSIR_OP_GATHER4_C_S:
        case VSIR_OP_GATHER4_PO_S:
        case VSIR_OP_GATHER4_PO_C_S:
            return opcode;
        default:
            return VSIR_OP_INVALID;
    }
}

static bool x64arm_dxil_status(struct sm6_parser *dxil, struct function_emission_state *state,
        const struct sm6_value *src, struct vsir_operand *status)
{
    struct vkd3d_shader_instruction_array *instructions = &state->function->instructions;
    struct vsir_dst_operand *dst_params, texel;
    enum vkd3d_shader_opcode opcode;
    struct vkd3d_shader_instruction *ins;
    unsigned int clamp_src;
    size_t i;

    if (state->fixup || src->value_type != VALUE_TYPE_SSA)
        return false;

    for (i = instructions->count; i-- > 0;)
    {
        ins = &instructions->elements[i];
        if (!ins->dst_count || ins->dst[0].reg.type != VSIR_REGISTER_SSA
                || ins->dst[0].reg.idx[0].offset != src->u.ssa.id)
            continue;

        if ((opcode = x64arm_dxil_status_opcode(ins->opcode, &clamp_src)) == VSIR_OP_INVALID)
            return false;
        if (ins->dst_count > 1 && ins->dst[1].reg.type == VSIR_REGISTER_SSA)
        {
            *status = ins->dst[1].reg;
            return true;
        }
        if (clamp_src && opcode != ins->opcode)
        {
            struct vsir_src_operand *src_params, *old_params = ins->src;

            if (ins->src_count != clamp_src || !(src_params = instruction_src_params_alloc(ins, clamp_src + 1, dxil)))
                return false;
            memcpy(src_params, old_params, clamp_src * sizeof(*src_params));
            src_param_init(&src_params[clamp_src]);
            vsir_operand_init(&src_params[clamp_src].reg, VSIR_REGISTER_IMMCONST, VSIR_DATA_F32, 0);
            src_params[clamp_src].reg.dimension = VSIR_DIMENSION_SCALAR;
            src_params[clamp_src].reg.u.immconst_f32[0] = 0.0f;
        }

        texel = ins->dst[0];
        if (!(dst_params = instruction_dst_params_alloc(ins, 2, dxil)))
            return false;
        dst_params[0] = texel;
        dst_param_init(&dst_params[1]);
        vsir_operand_init_with_id(&dst_params[1].reg, VSIR_REGISTER_SSA, VSIR_DATA_U32, sm6_parser_alloc_ssa_id(dxil));
        dst_params[1].reg.dimension = VSIR_DIMENSION_SCALAR;
        ins->opcode = opcode;
        *status = dst_params[1].reg;
        return true;
    }

    return false;
}

static void sm6_parser_emit_extractval(struct sm6_parser *dxil, struct function_emission_state *state)
{]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_DXIL}"
  [=[        return;
    }
    dst->type = type;
]=]
  [=[        return;
    }
    if (elem_idx == 4 && sm6_type_is_struct(src->type) && src->type->u.struc->elem_count == 5
            && sm6_type_is_integer(type))
    {
        /* x64arm: the status of a resource operation (dx.types.ResRet). */
        struct vsir_operand status;
        bool found = x64arm_dxil_status(dxil, state, src, &status);

        dst->type = type;
        if (!(ins = sm6_parser_add_function_instruction(dxil, state)))
            return;
        vsir_instruction_init(ins, &dxil->p.location, VSIR_OP_MOV);
        if (!(src_param = instruction_src_params_alloc(ins, 1, dxil)))
        {
            vkd3d_shader_instruction_make_nop(ins);
            return;
        }
        if (found)
        {
            src_param_init(src_param);
            src_param->reg = status;
        }
        else
        {
            src_param_make_constant_uint(src_param, 0);
        }
        if (!instruction_dst_param_init_ssa_scalar(ins, 0, dxil))
            vkd3d_shader_instruction_make_nop(ins);
        return;
    }

    dst->type = type;
]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_SPIRV}"
  [=[        flags &= ~VKD3DSGF_ENABLE_WAVE_INTRINSICS;
    }

    if (flags & (VKD3DSGF_ENABLE_ATOMIC_INT64_ON_TYPED_RESOURCE | VKD3DSGF_ENABLE_ATOMIC_INT64_ON_DESCRIPTOR_HEAP_RESOURCE))]=]
  [=[        flags &= ~VKD3DSGF_ENABLE_WAVE_INTRINSICS;
    }

    if (flags & VKD3DSGF_ENABLE_TILED_RESOURCE_INTRINSICS)
    {
        /* x64arm: Tiled Resources Tier 2 residency feedback and LOD clamps; the SparseResidency and MinLod
         * capabilities are enabled by the instructions that use them. */
        flags &= ~VKD3DSGF_ENABLE_TILED_RESOURCE_INTRINSICS;
    }

    if (flags & (VKD3DSGF_ENABLE_ATOMIC_INT64_ON_TYPED_RESOURCE | VKD3DSGF_ENABLE_ATOMIC_INT64_ON_DESCRIPTOR_HEAP_RESOURCE))]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_SPIRV}"
  [=[}

static void spirv_compiler_emit_ld(struct spirv_compiler *compiler,
        const struct vkd3d_shader_instruction *instruction)]=]
  [=[}

/* x64arm: D3D12 Tiled Resources Tier 2 residency feedback. The *_S instructions also write a status to dst[1];
 * it is the residency code of the OpImageSparse* result struct, which CHECK_ACCESS_FULLY_MAPPED interprets with
 * OpImageSparseTexelsResident (with SPIRV-Cross's MSL output, 0 means every accessed texel was resident).
 * The *_CL_S instructions additionally clamp the LOD with the MinLod image operand. Buffers are never sparse,
 * so their loads always report resident. */
static bool x64arm_spirv_has_status(const struct vkd3d_shader_instruction *instruction)
{
    return instruction->dst_count > 1 && instruction->dst[1].reg.type != VSIR_REGISTER_NULL;
}

static uint32_t x64arm_spirv_build_op_type_struct2(struct vkd3d_spirv_builder *builder,
        uint32_t member0, uint32_t member1)
{
    uint32_t members[] = {member0, member1};

    return vkd3d_spirv_build_op_type_struct(builder, members, ARRAY_SIZE(members));
}

static void x64arm_spirv_store_status(struct spirv_compiler *compiler,
        const struct vkd3d_shader_instruction *instruction, uint32_t code_id)
{
    if (!x64arm_spirv_has_status(instruction))
        return;
    if (!code_id)
        code_id = spirv_compiler_get_constant_uint(compiler, 0);
    spirv_compiler_emit_store_dst_scalar(compiler, &instruction->dst[1], code_id, VSIR_DATA_U32, 0);
}

static SpvOp x64arm_spirv_sparse_op(SpvOp op)
{
    switch (op)
    {
        case SpvOpImageSampleImplicitLod: return SpvOpImageSparseSampleImplicitLod;
        case SpvOpImageSampleExplicitLod: return SpvOpImageSparseSampleExplicitLod;
        case SpvOpImageSampleDrefImplicitLod: return SpvOpImageSparseSampleDrefImplicitLod;
        case SpvOpImageSampleDrefExplicitLod: return SpvOpImageSparseSampleDrefExplicitLod;
        case SpvOpImageFetch: return SpvOpImageSparseFetch;
        case SpvOpImageGather: return SpvOpImageSparseGather;
        case SpvOpImageDrefGather: return SpvOpImageSparseDrefGather;
        case SpvOpImageRead: return SpvOpImageSparseRead;
        default: return op;
    }
}

/* Builds an image instruction. With a status destination it builds the sparse form instead, stores the residency
 * code and returns the texel; buffers keep the plain form and report resident. */
static uint32_t x64arm_spirv_build_image_op(struct spirv_compiler *compiler,
        const struct vkd3d_shader_instruction *instruction, const struct vkd3d_shader_image *image,
        SpvOp op, uint32_t result_type, const uint32_t *operands, unsigned int operand_count,
        uint32_t image_operands_mask, const uint32_t *image_operands, unsigned int image_operand_count)
{
    struct vkd3d_spirv_builder *builder = &compiler->spirv_builder;
    uint32_t code_type_id, struct_id, val_id;

    if (!x64arm_spirv_has_status(instruction) || image->resource_type_info->resource_type == VKD3D_SHADER_RESOURCE_BUFFER)
    {
        x64arm_spirv_store_status(compiler, instruction, 0);
        return vkd3d_spirv_build_image_instruction(builder, op, result_type, operands, operand_count,
                image_operands_mask, image_operands, image_operand_count);
    }

    vkd3d_spirv_enable_capability(builder, SpvCapabilitySparseResidency);
    code_type_id = spirv_get_type_id(compiler, VSIR_DATA_U32, 1);
    struct_id = vkd3d_spirv_build_once2(builder, SpvOpTypeStruct, code_type_id, result_type,
            x64arm_spirv_build_op_type_struct2);
    val_id = vkd3d_spirv_build_image_instruction(builder, x64arm_spirv_sparse_op(op), struct_id,
            operands, operand_count, image_operands_mask, image_operands, image_operand_count);
    x64arm_spirv_store_status(compiler, instruction,
            vkd3d_spirv_build_op_composite_extract1(builder, code_type_id, val_id, 0));
    return vkd3d_spirv_build_op_composite_extract1(builder, result_type, val_id, 1);
}

/* Appends the MinLod image operand for a LOD clamp; a constant clamp of 0 or less does not restrict anything. */
static void x64arm_spirv_add_min_lod(struct spirv_compiler *compiler, const struct vsir_src_operand *clamp,
        SpvImageOperandsMask *operands_mask, uint32_t *image_operands, unsigned int *image_operand_count)
{
    if (!clamp || vsir_operand_is_undef(&clamp->reg))
        return;
    if (clamp->reg.type == VSIR_REGISTER_IMMCONST
            && clamp->reg.u.immconst_f32[vsir_swizzle_get_component(clamp->swizzle, 0)] <= 0.0f)
        return;
    vkd3d_spirv_enable_capability(&compiler->spirv_builder, SpvCapabilityMinLod);
    *operands_mask |= SpvImageOperandsMinLodMask;
    image_operands[(*image_operand_count)++] = spirv_compiler_emit_load_src(compiler, clamp, VKD3DSP_WRITEMASK_0);
}

static void x64arm_spirv_emit_check_access_fully_mapped(struct spirv_compiler *compiler,
        const struct vkd3d_shader_instruction *instruction)
{
    struct vkd3d_spirv_builder *builder = &compiler->spirv_builder;
    const struct vsir_dst_operand *dst = instruction->dst;
    uint32_t code_id, val_id;

    vkd3d_spirv_enable_capability(builder, SpvCapabilitySparseResidency);
    code_id = spirv_compiler_emit_load_src(compiler, &instruction->src[0], VKD3DSP_WRITEMASK_0);
    val_id = vkd3d_spirv_build_op_tr1(builder, &builder->function_stream, SpvOpImageSparseTexelsResident,
            spirv_get_type_id(compiler, VSIR_DATA_BOOL, 1), code_id);
    if (dst->reg.data_type == VSIR_DATA_BOOL)
    {
        spirv_compiler_emit_store_dst_scalar(compiler, dst, val_id, VSIR_DATA_BOOL, 0);
        return;
    }
    val_id = spirv_compiler_emit_bool_to_int(compiler, 1, val_id, true);
    spirv_compiler_emit_store_dst_scalar(compiler, dst, val_id, VSIR_DATA_U32, 0);
}

static void spirv_compiler_emit_ld(struct spirv_compiler *compiler,
        const struct vkd3d_shader_instruction *instruction)]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_SPIRV}"
  [=[    bool multisample;

    multisample = instruction->opcode == VSIR_OP_LD2DMS;

    spirv_compiler_prepare_image(compiler, &image, &src[1].reg, NULL, VKD3D_IMAGE_FLAG_NONE);]=]
  [=[    bool multisample;

    multisample = instruction->opcode == VSIR_OP_LD2DMS || instruction->opcode == VSIR_OP_LD2DMS_S;

    spirv_compiler_prepare_image(compiler, &image, &src[1].reg, NULL, VKD3D_IMAGE_FLAG_NONE);]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_SPIRV}"
  [=[    }
    VKD3D_ASSERT(image_operand_count <= ARRAY_SIZE(image_operands));
    val_id = vkd3d_spirv_build_op_image_fetch(builder, type_id,
            image.image_id, coordinate_id, operands_mask, image_operands, image_operand_count);

    spirv_compiler_emit_store_dst_swizzled(compiler, dst, val_id, image.sampled_type, src[1].swizzle);]=]
  [=[    }
    VKD3D_ASSERT(image_operand_count <= ARRAY_SIZE(image_operands));
    {
        const uint32_t operands[] = {image.image_id, coordinate_id};

        val_id = x64arm_spirv_build_image_op(compiler, instruction, &image, SpvOpImageFetch, type_id,
                operands, ARRAY_SIZE(operands), operands_mask, image_operands, image_operand_count);
    }

    spirv_compiler_emit_store_dst_swizzled(compiler, dst, val_id, image.sampled_type, src[1].swizzle);]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_SPIRV}"
  [=[    const struct vsir_dst_operand *dst = instruction->dst;
    unsigned int image_operand_count = 0, component_count;
    const struct vsir_src_operand *resource, *sampler;
    uint32_t sampled_type_id, coordinate_id, val_id;
    SpvImageOperandsMask operands_mask = 0;
    struct vkd3d_shader_image image;
    uint32_t image_operands[3];
    uint32_t coordinate_mask;
    SpvOp op;]=]
  [=[    const struct vsir_dst_operand *dst = instruction->dst;
    unsigned int image_operand_count = 0, component_count;
    const struct vsir_src_operand *resource, *sampler, *clamp = NULL;
    uint32_t sampled_type_id, coordinate_id, val_id;
    SpvImageOperandsMask operands_mask = 0;
    struct vkd3d_shader_image image;
    uint32_t image_operands[4];
    uint32_t coordinate_mask;
    SpvOp op;]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_SPIRV}"
  [=[    switch (instruction->opcode)
    {
        case VSIR_OP_SAMPLE:
            op = SpvOpImageSampleImplicitLod;
            break;
        case VSIR_OP_SAMPLE_B:
            op = SpvOpImageSampleImplicitLod;]=]
  [=[    switch (instruction->opcode)
    {
        case VSIR_OP_SAMPLE_CL_S:
            clamp = &src[3];
            /* fall through */
        case VSIR_OP_SAMPLE:
            op = SpvOpImageSampleImplicitLod;
            break;
        case VSIR_OP_SAMPLE_B_CL_S:
            clamp = &src[4];
            /* fall through */
        case VSIR_OP_SAMPLE_B:
            op = SpvOpImageSampleImplicitLod;]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_SPIRV}"
  [=[                    &src[3], VKD3DSP_WRITEMASK_0);
            break;
        case VSIR_OP_SAMPLE_GRAD:
            op = SpvOpImageSampleExplicitLod;]=]
  [=[                    &src[3], VKD3DSP_WRITEMASK_0);
            break;
        case VSIR_OP_SAMPLE_GRAD_CL_S:
            clamp = &src[5];
            /* fall through */
        case VSIR_OP_SAMPLE_GRAD:
            op = SpvOpImageSampleExplicitLod;]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_SPIRV}"
  [=[            break;
        case VSIR_OP_SAMPLE_LOD:
            op = SpvOpImageSampleExplicitLod;
            operands_mask |= SpvImageOperandsLodMask;]=]
  [=[            break;
        case VSIR_OP_SAMPLE_LOD:
        case VSIR_OP_SAMPLE_LOD_S:
            op = SpvOpImageSampleExplicitLod;
            operands_mask |= SpvImageOperandsLodMask;]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_SPIRV}"
  [=[    }

    sampled_type_id = spirv_get_type_id(compiler, image.sampled_type, VKD3D_VEC4_SIZE);
    coordinate_id = spirv_compiler_emit_load_src(compiler, &src[0], VKD3DSP_WRITEMASK_ALL);
    VKD3D_ASSERT(image_operand_count <= ARRAY_SIZE(image_operands));
    val_id = vkd3d_spirv_build_op_image_sample(builder, op, sampled_type_id,
            image.sampled_image_id, coordinate_id, operands_mask, image_operands, image_operand_count);

    spirv_compiler_emit_store_dst_swizzled(compiler, dst, val_id, image.sampled_type, resource->swizzle);]=]
  [=[    }

    x64arm_spirv_add_min_lod(compiler, clamp, &operands_mask, image_operands, &image_operand_count);

    sampled_type_id = spirv_get_type_id(compiler, image.sampled_type, VKD3D_VEC4_SIZE);
    coordinate_id = spirv_compiler_emit_load_src(compiler, &src[0], VKD3DSP_WRITEMASK_ALL);
    VKD3D_ASSERT(image_operand_count <= ARRAY_SIZE(image_operands));
    {
        const uint32_t operands[] = {image.sampled_image_id, coordinate_id};

        val_id = x64arm_spirv_build_image_op(compiler, instruction, &image, op, sampled_type_id,
                operands, ARRAY_SIZE(operands), operands_mask, image_operands, image_operand_count);
    }

    spirv_compiler_emit_store_dst_swizzled(compiler, dst, val_id, image.sampled_type, resource->swizzle);]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_SPIRV}"
  [=[    unsigned int image_operand_count = 0;
    struct vkd3d_shader_image image;
    uint32_t image_operands[2];
    SpvOp op;

    if (instruction->opcode == VSIR_OP_SAMPLE_C_LZ)
    {
        op = SpvOpImageSampleDrefExplicitLod;]=]
  [=[    unsigned int image_operand_count = 0;
    struct vkd3d_shader_image image;
    uint32_t image_operands[3];
    SpvOp op;

    if (instruction->opcode == VSIR_OP_SAMPLE_C_LZ || instruction->opcode == VSIR_OP_SAMPLE_C_LZ_S)
    {
        op = SpvOpImageSampleDrefExplicitLod;]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_SPIRV}"
  [=[    }

    sampled_type_id = spirv_get_type_id(compiler, image.sampled_type, 1);
    coordinate_id = spirv_compiler_emit_load_src(compiler, &src[0], VKD3DSP_WRITEMASK_ALL);
    dref_id = spirv_compiler_emit_load_src(compiler, &src[3], VKD3DSP_WRITEMASK_0);
    val_id = vkd3d_spirv_build_op_image_sample_dref(builder, op, sampled_type_id,
            image.sampled_image_id, coordinate_id, dref_id, operands_mask,
            image_operands, image_operand_count);

    spirv_compiler_emit_store_dst_scalar(compiler, dst, val_id, image.sampled_type, src[1].swizzle);]=]
  [=[    }

    if (instruction->opcode == VSIR_OP_SAMPLE_C_CL_S)
        x64arm_spirv_add_min_lod(compiler, &src[4], &operands_mask, image_operands, &image_operand_count);

    sampled_type_id = spirv_get_type_id(compiler, image.sampled_type, 1);
    coordinate_id = spirv_compiler_emit_load_src(compiler, &src[0], VKD3DSP_WRITEMASK_ALL);
    dref_id = spirv_compiler_emit_load_src(compiler, &src[3], VKD3DSP_WRITEMASK_0);
    {
        const uint32_t operands[] = {image.sampled_image_id, coordinate_id, dref_id};

        val_id = x64arm_spirv_build_image_op(compiler, instruction, &image, op, sampled_type_id,
                operands, ARRAY_SIZE(operands), operands_mask, image_operands, image_operand_count);
    }

    spirv_compiler_emit_store_dst_scalar(compiler, dst, val_id, image.sampled_type, src[1].swizzle);]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_SPIRV}"
  [=[    bool extended_offset;

    if (instruction->opcode == VSIR_OP_GATHER4_C
            || instruction->opcode == VSIR_OP_GATHER4_PO_C)
        image_flags |= VKD3D_IMAGE_FLAG_DEPTH;

    extended_offset = instruction->opcode == VSIR_OP_GATHER4_PO
            || instruction->opcode == VSIR_OP_GATHER4_PO_C;

    addr = &src[0];]=]
  [=[    bool extended_offset;

    if (instruction->opcode == VSIR_OP_GATHER4_C || instruction->opcode == VSIR_OP_GATHER4_PO_C
            || instruction->opcode == VSIR_OP_GATHER4_C_S || instruction->opcode == VSIR_OP_GATHER4_PO_C_S)
        image_flags |= VKD3D_IMAGE_FLAG_DEPTH;

    extended_offset = instruction->opcode == VSIR_OP_GATHER4_PO || instruction->opcode == VSIR_OP_GATHER4_PO_C
            || instruction->opcode == VSIR_OP_GATHER4_PO_S || instruction->opcode == VSIR_OP_GATHER4_PO_C_S;

    addr = &src[0];]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_SPIRV}"
  [=[    if (image_flags & VKD3D_IMAGE_FLAG_DEPTH)
    {
        dref_id = spirv_compiler_emit_load_src(compiler,
                &src[3 + extended_offset], VKD3DSP_WRITEMASK_0);
        val_id = vkd3d_spirv_build_op_image_dref_gather(builder, sampled_type_id,
                image.sampled_image_id, coordinate_id, dref_id,
                operands_mask, image_operands, image_operand_count);
    }
    else]=]
  [=[    if (image_flags & VKD3D_IMAGE_FLAG_DEPTH)
    {
        uint32_t operands[3];

        dref_id = spirv_compiler_emit_load_src(compiler,
                &src[3 + extended_offset], VKD3DSP_WRITEMASK_0);
        operands[0] = image.sampled_image_id;
        operands[1] = coordinate_id;
        operands[2] = dref_id;
        val_id = x64arm_spirv_build_image_op(compiler, instruction, &image, SpvOpImageDrefGather, sampled_type_id,
                operands, ARRAY_SIZE(operands), operands_mask, image_operands, image_operand_count);
    }
    else]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_SPIRV}"
  [=[        /* Nvidia driver requires signed integer type. */
        component_id = spirv_compiler_get_constant(compiler, VSIR_DATA_I32, 1, &component_idx);
        val_id = vkd3d_spirv_build_op_image_gather(builder, sampled_type_id,
                image.sampled_image_id, coordinate_id, component_id,
                operands_mask, image_operands, image_operand_count);
    }
]=]
  [=[        /* Nvidia driver requires signed integer type. */
        component_id = spirv_compiler_get_constant(compiler, VSIR_DATA_I32, 1, &component_idx);
        {
            const uint32_t operands[] = {image.sampled_image_id, coordinate_id, component_id};

            val_id = x64arm_spirv_build_image_op(compiler, instruction, &image, SpvOpImageGather, sampled_type_id,
                    operands, ARRAY_SIZE(operands), operands_mask, image_operands, image_operand_count);
        }
    }
]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_SPIRV}"
  [=[        default:
            ERR("Unexpected register type %#x.\n", reg_type);
    }
}

static void spirv_compiler_emit_store_uav_raw_structured(struct spirv_compiler *compiler,]=]
  [=[        default:
            ERR("Unexpected register type %#x.\n", reg_type);
    }

    /* x64arm: LD_RAW_S / LD_STRUCTURED_S; buffers are always resident. */
    x64arm_spirv_store_status(compiler, instruction, 0);
}

static void spirv_compiler_emit_store_uav_raw_structured(struct spirv_compiler *compiler,]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_SPIRV}"
  [=[        val_id = vkd3d_spirv_build_op_load(builder, type_id, ptr_id, SpvMemoryAccessMaskNone);

        spirv_compiler_emit_store_dst_swizzled(compiler, dst, val_id,
                resource_symbol->info.resource.sampled_type, src[1].swizzle);]=]
  [=[        val_id = vkd3d_spirv_build_op_load(builder, type_id, ptr_id, SpvMemoryAccessMaskNone);

        x64arm_spirv_store_status(compiler, instruction, 0);
        spirv_compiler_emit_store_dst_swizzled(compiler, dst, val_id,
                resource_symbol->info.resource.sampled_type, src[1].swizzle);]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_SPIRV}"
  [=[        coordinate_id = spirv_compiler_emit_load_src(compiler, &src[0], coordinate_mask);

        val_id = vkd3d_spirv_build_op_image_read(builder, type_id,
                image.image_id, coordinate_id, SpvImageOperandsMaskNone, NULL, 0);

        spirv_compiler_emit_store_dst_swizzled(compiler, dst, val_id, image.sampled_type, src[1].swizzle);]=]
  [=[        coordinate_id = spirv_compiler_emit_load_src(compiler, &src[0], coordinate_mask);

        {
            const uint32_t operands[] = {image.image_id, coordinate_id};

            val_id = x64arm_spirv_build_image_op(compiler, instruction, &image, SpvOpImageRead, type_id,
                    operands, ARRAY_SIZE(operands), SpvImageOperandsMaskNone, NULL, 0);
        }

        spirv_compiler_emit_store_dst_swizzled(compiler, dst, val_id, image.sampled_type, src[1].swizzle);]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_SPIRV}"
  [=[        case VSIR_OP_LD2DMS:
        case VSIR_OP_LD:
            spirv_compiler_emit_ld(compiler, instruction);
            break;]=]
  [=[        case VSIR_OP_LD2DMS:
        case VSIR_OP_LD:
        case VSIR_OP_LD2DMS_S:
        case VSIR_OP_LD_S:
            spirv_compiler_emit_ld(compiler, instruction);
            break;]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_SPIRV}"
  [=[        case VSIR_OP_SAMPLE_GRAD:
        case VSIR_OP_SAMPLE_LOD:
            spirv_compiler_emit_sample(compiler, instruction);
            break;
        case VSIR_OP_SAMPLE_C:
        case VSIR_OP_SAMPLE_C_LZ:
            spirv_compiler_emit_sample_c(compiler, instruction);
            break;]=]
  [=[        case VSIR_OP_SAMPLE_GRAD:
        case VSIR_OP_SAMPLE_LOD:
        case VSIR_OP_SAMPLE_CL_S:
        case VSIR_OP_SAMPLE_B_CL_S:
        case VSIR_OP_SAMPLE_GRAD_CL_S:
        case VSIR_OP_SAMPLE_LOD_S:
            spirv_compiler_emit_sample(compiler, instruction);
            break;
        case VSIR_OP_SAMPLE_C:
        case VSIR_OP_SAMPLE_C_LZ:
        case VSIR_OP_SAMPLE_C_CL_S:
        case VSIR_OP_SAMPLE_C_LZ_S:
            spirv_compiler_emit_sample_c(compiler, instruction);
            break;]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_SPIRV}"
  [=[        case VSIR_OP_GATHER4_PO:
        case VSIR_OP_GATHER4_PO_C:
            spirv_compiler_emit_gather4(compiler, instruction);
            break;
        case VSIR_OP_LD_RAW:
        case VSIR_OP_LD_STRUCTURED:
            spirv_compiler_emit_ld_raw_structured(compiler, instruction);
            break;]=]
  [=[        case VSIR_OP_GATHER4_PO:
        case VSIR_OP_GATHER4_PO_C:
        case VSIR_OP_GATHER4_S:
        case VSIR_OP_GATHER4_C_S:
        case VSIR_OP_GATHER4_PO_S:
        case VSIR_OP_GATHER4_PO_C_S:
            spirv_compiler_emit_gather4(compiler, instruction);
            break;
        case VSIR_OP_CHECK_ACCESS_FULLY_MAPPED:
            x64arm_spirv_emit_check_access_fully_mapped(compiler, instruction);
            break;
        case VSIR_OP_LD_RAW:
        case VSIR_OP_LD_STRUCTURED:
        case VSIR_OP_LD_RAW_S:
        case VSIR_OP_LD_STRUCTURED_S:
            spirv_compiler_emit_ld_raw_structured(compiler, instruction);
            break;]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_SPIRV}"
  [=[            break;
        case VSIR_OP_LD_UAV_TYPED:
            spirv_compiler_emit_ld_uav_typed(compiler, instruction);
            break;]=]
  [=[            break;
        case VSIR_OP_LD_UAV_TYPED:
        case VSIR_OP_LD_UAV_TYPED_S:
            spirv_compiler_emit_ld_uav_typed(compiler, instruction);
            break;]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_MAIN}"
  [=[    return (VSIR_OP_ATOMIC_AND <= opcode && opcode <= VSIR_OP_ATOMIC_XOR)
            || vsir_opcode_is_imm_atomic(opcode) || opcode == VSIR_OP_LD_UAV_TYPED
            || (opcode == VSIR_OP_LD_RAW && instruction->src[1].reg.type == VSIR_REGISTER_UAV)
            || (opcode == VSIR_OP_LD_STRUCTURED && instruction->src[2].reg.type == VSIR_REGISTER_UAV);
}
]=]
  [=[    return (VSIR_OP_ATOMIC_AND <= opcode && opcode <= VSIR_OP_ATOMIC_XOR)
            || vsir_opcode_is_imm_atomic(opcode) || opcode == VSIR_OP_LD_UAV_TYPED
            || opcode == VSIR_OP_LD_UAV_TYPED_S /* x64arm: residency feedback forms. */
            || ((opcode == VSIR_OP_LD_RAW || opcode == VSIR_OP_LD_RAW_S) && instruction->src[1].reg.type == VSIR_REGISTER_UAV)
            || ((opcode == VSIR_OP_LD_STRUCTURED || opcode == VSIR_OP_LD_STRUCTURED_S)
                    && instruction->src[2].reg.type == VSIR_REGISTER_UAV);
}
]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_MAIN}"
  [=[        case VSIR_OP_SAMPLE_GRAD:
        case VSIR_OP_SAMPLE_LOD:
            vkd3d_shader_scan_combined_sampler_usage(context, &instruction->src[1].reg, &instruction->src[2].reg);
            break;
        case VSIR_OP_GATHER4_PO:
        case VSIR_OP_GATHER4_PO_C:
            vkd3d_shader_scan_combined_sampler_usage(context, &instruction->src[2].reg, &instruction->src[3].reg);
            break;
        case VSIR_OP_LD:
        case VSIR_OP_LD2DMS:
            vkd3d_shader_scan_combined_sampler_usage(context, &instruction->src[1].reg, NULL);
            break;]=]
  [=[        case VSIR_OP_SAMPLE_GRAD:
        case VSIR_OP_SAMPLE_LOD:
        case VSIR_OP_GATHER4_S: /* x64arm: residency feedback forms. */
        case VSIR_OP_GATHER4_C_S:
        case VSIR_OP_SAMPLE_CL_S:
        case VSIR_OP_SAMPLE_B_CL_S:
        case VSIR_OP_SAMPLE_C_CL_S:
        case VSIR_OP_SAMPLE_C_LZ_S:
        case VSIR_OP_SAMPLE_GRAD_CL_S:
        case VSIR_OP_SAMPLE_LOD_S:
            vkd3d_shader_scan_combined_sampler_usage(context, &instruction->src[1].reg, &instruction->src[2].reg);
            break;
        case VSIR_OP_GATHER4_PO:
        case VSIR_OP_GATHER4_PO_C:
        case VSIR_OP_GATHER4_PO_S:
        case VSIR_OP_GATHER4_PO_C_S:
            vkd3d_shader_scan_combined_sampler_usage(context, &instruction->src[2].reg, &instruction->src[3].reg);
            break;
        case VSIR_OP_LD:
        case VSIR_OP_LD2DMS:
        case VSIR_OP_LD_S:
        case VSIR_OP_LD2DMS_S:
            vkd3d_shader_scan_combined_sampler_usage(context, &instruction->src[1].reg, NULL);
            break;]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_MAIN}"
  [=[            break;
        case VSIR_OP_LD_RAW:
        case VSIR_OP_RESINFO:
            if (instruction->src[1].reg.type == VSIR_REGISTER_RESOURCE)]=]
  [=[            break;
        case VSIR_OP_LD_RAW:
        case VSIR_OP_LD_RAW_S:
        case VSIR_OP_RESINFO:
            if (instruction->src[1].reg.type == VSIR_REGISTER_RESOURCE)]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_MAIN}"
  [=[            break;
        case VSIR_OP_LD_STRUCTURED:
            if (instruction->src[2].reg.type == VSIR_REGISTER_RESOURCE)
                vkd3d_shader_scan_combined_sampler_usage(context, &instruction->src[2].reg, NULL);]=]
  [=[            break;
        case VSIR_OP_LD_STRUCTURED:
        case VSIR_OP_LD_STRUCTURED_S:
            if (instruction->src[2].reg.type == VSIR_REGISTER_RESOURCE)
                vkd3d_shader_scan_combined_sampler_usage(context, &instruction->src[2].reg, NULL);]=])

