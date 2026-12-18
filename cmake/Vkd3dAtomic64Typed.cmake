# DXC 把 RWTexture2D<uint64_t> 的元件型別寫成 U32（兩個分量），只以 ENABLE_ATOMIC_64 標籤或描述元堆旗標註記 64 位元用途，
# cmake/Vkd3dAtomic64.cmake 以 U64 元件型別宣告影像的路徑因此不會生效，64 位元原子被截成 32 位元
#（UE5 Nanite 的可見性緩衝：深度與三角形編號都錯，整個場景沒有材質）。改由實際指令判定：有 64 位元原子的類型化 UAV
# 一律宣告成 64 位元影像；同一著色器對它的一般讀寫仍是兩個 32 位元分量，在產生 SPIR-V 時拆開與重組。
# 讀寫的修補點位於稀疏回饋（Vkd3dSparseFeedback.cmake）改寫後的程式碼，必須最後套用。
set(X64ARM_VKD3D_DXIL "${vkd3d_shader_SOURCE_DIR}/libs/vkd3d-shader/dxil.c")
set(X64ARM_VKD3D_SPIRV "${vkd3d_shader_SOURCE_DIR}/libs/vkd3d-shader/spirv.c")

# 依實際的 64 位元原子指令把類型化 UAV 宣告改成 64 位元影像（DXIL 元件型別為 U32 的情形）。
x64arm_vkd3d_patch("${X64ARM_VKD3D_DXIL}"
  [=[int dxil_parse(const struct vkd3d_shader_compile_info *compile_info, uint64_t config_flags,]=]
  [=[/* x64arm: DXC declares RWTexture2D<uint64_t> with two U32 components. See cmake/Vkd3dAtomic64.cmake. */
static void x64arm_atomic64_typed_resources(struct vsir_program *program)
{
    struct vsir_program_iterator it = vsir_program_iterator(&program->instructions), dcl_it;
    struct vkd3d_shader_instruction *ins, *dcl;
    unsigned int i;

    for (ins = vsir_program_iterator_head(&it); ins; ins = vsir_program_iterator_next(&it))
    {
        const struct vsir_operand *resource;

        if (!vsir_opcode_is_imm_atomic(ins->opcode) || ins->dst_count < 2 || ins->src_count < 2
                || !data_type_is_64_bit(ins->src[1].reg.data_type))
            continue;
        resource = &ins->dst[1].reg;
        if (resource->type != VSIR_REGISTER_UAV)
            continue;

        dcl_it = vsir_program_iterator(&program->instructions);
        for (dcl = vsir_program_iterator_head(&dcl_it); dcl; dcl = vsir_program_iterator_next(&dcl_it))
        {
            if (dcl->opcode != VSIR_OP_DCL_UAV_TYPED
                    || dcl->declaration.semantic.resource.reg.reg.idx[0].offset != resource->idx[0].offset
                    || data_type_is_64_bit(dcl->declaration.semantic.resource_data_type[0]))
                continue;
            for (i = 0; i < VKD3D_VEC4_SIZE; ++i)
                dcl->declaration.semantic.resource_data_type[i] = VSIR_DATA_U64;
            break;
        }
    }
}

int dxil_parse(const struct vkd3d_shader_compile_info *compile_info, uint64_t config_flags,]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_DXIL}"
  [=[    sm6_parser_cleanup(&sm6);

    return VKD3D_OK;
}]=]
  [=[    sm6_parser_cleanup(&sm6);
    x64arm_atomic64_typed_resources(program);

    return VKD3D_OK;
}]=])

# 宣告成 64 位元的影像，一般讀寫的運算元仍是 R32G32 的兩個分量：讀取拆成兩個 32 位元，寫入重組成一個 64 位元。
x64arm_vkd3d_patch("${X64ARM_VKD3D_SPIRV}"
  [=[        spirv_compiler_prepare_image(compiler, &image, &src[1].reg, NULL, VKD3D_IMAGE_FLAG_NONE);
        type_id = spirv_get_type_id(compiler, image.sampled_type, VKD3D_VEC4_SIZE);
        coordinate_mask = (1u << image.resource_type_info->coordinate_component_count) - 1;
]=]
  [=[        spirv_compiler_prepare_image(compiler, &image, &src[1].reg, NULL, VKD3D_IMAGE_FLAG_NONE);
        type_id = spirv_get_type_id(compiler, image.sampled_type, VKD3D_VEC4_SIZE);
        coordinate_mask = (1u << image.resource_type_info->coordinate_component_count) - 1;

        if (data_type_is_64_bit(image.sampled_type) && !data_type_is_64_bit(dst->reg.data_type))
        {
            /* x64arm: a 64-bit image read through its two 32-bit components. */
            uint32_t components[VKD3D_VEC4_SIZE], pair_id, k;
            uint32_t operands[2];

            operands[0] = image.image_id;
            operands[1] = spirv_compiler_emit_load_src(compiler, &src[0], coordinate_mask);
            val_id = x64arm_spirv_build_image_op(compiler, instruction, &image, SpvOpImageRead, type_id,
                    operands, ARRAY_SIZE(operands), SpvImageOperandsMaskNone, NULL, 0);
            pair_id = vkd3d_spirv_build_op_composite_extract1(builder,
                    spirv_get_type_id(compiler, image.sampled_type, 1), val_id, 0);
            pair_id = vkd3d_spirv_build_op_bitcast(builder, spirv_get_type_id(compiler, VSIR_DATA_U32, 2), pair_id);
            type_id = spirv_get_type_id(compiler, VSIR_DATA_U32, 1);
            for (k = 0; k < 2; ++k)
                components[k] = vkd3d_spirv_build_op_composite_extract1(builder, type_id, pair_id, k);
            components[2] = spirv_compiler_get_constant_uint(compiler, 0);
            components[3] = spirv_compiler_get_constant_uint(compiler, 1);
            val_id = vkd3d_spirv_build_op_composite_construct(builder,
                    spirv_get_type_id(compiler, VSIR_DATA_U32, VKD3D_VEC4_SIZE), components, VKD3D_VEC4_SIZE);
            spirv_compiler_emit_store_dst_swizzled(compiler, dst, val_id, VSIR_DATA_U32, src[1].swizzle);
            return;
        }

]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_SPIRV}"
  [=[        texel_id = spirv_compiler_emit_load_src_with_type(compiler, &src[1], dst->write_mask, image.sampled_type);

        vkd3d_spirv_build_op_image_write(builder, image.image_id, coordinate_id, texel_id,]=]
  [=[        if (data_type_is_64_bit(image.sampled_type) && !data_type_is_64_bit(src[1].reg.data_type))
        {
            /* x64arm: a 64-bit image written through its two 32-bit components. */
            uint32_t components[VKD3D_VEC4_SIZE], k;

            texel_id = spirv_compiler_emit_load_src_with_type(compiler, &src[1],
                    VKD3DSP_WRITEMASK_0 | VKD3DSP_WRITEMASK_1, VSIR_DATA_U32);
            type_id = spirv_get_type_id(compiler, image.sampled_type, 1);
            components[0] = vkd3d_spirv_build_op_bitcast(builder, type_id, texel_id);
            for (k = 1; k < VKD3D_VEC4_SIZE; ++k)
                components[k] = components[0];
            texel_id = vkd3d_spirv_build_op_composite_construct(builder,
                    spirv_get_type_id(compiler, image.sampled_type, VKD3D_VEC4_SIZE), components, VKD3D_VEC4_SIZE);
        }
        else
        {
            texel_id = spirv_compiler_emit_load_src_with_type(compiler, &src[1], dst->write_mask, image.sampled_type);
        }

        vkd3d_spirv_build_op_image_write(builder, image.image_id, coordinate_id, texel_id,]=])

# 反射：64 位元類型化資源以 R32G32_UINT 檢視，回報為整數。
x64arm_vkd3d_patch("${vkd3d_shader_SOURCE_DIR}/libs/vkd3d-shader/vkd3d_shader_main.c"
  [=[        case VSIR_DATA_UNUSED:
            return VKD3D_SHADER_RESOURCE_DATA_NONE;
        default:
            ERR("Invalid resource data type %#x.\n", data_type);]=]
  [=[        case VSIR_DATA_UNUSED:
            return VKD3D_SHADER_RESOURCE_DATA_NONE;
        case VSIR_DATA_I64: /* x64arm: SM 6.6 64-bit typed resources. */
            return VKD3D_SHADER_RESOURCE_DATA_INT;
        case VSIR_DATA_U64:
            return VKD3D_SHADER_RESOURCE_DATA_UINT;
        default:
            ERR("Invalid resource data type %#x.\n", data_type);]=])
