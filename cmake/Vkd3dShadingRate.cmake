# SV_ShadingRate（DXIL semantic kind 29，可變速率著色的逐圖元著色率）：Metal 沒有逐圖元著色率，
# 著色一律為 D3D12_SHADING_RATE_1X1（0），與 OPTIONS6 回報 VariableShadingRateTier 0 一致。
# - DXIL：新增 VKD3D_SHADER_SV_X64ARM_SHADING_RATE；輸出（VS／GS／mesh 逐圖元）改為私有變數、不占介面位置，
#   一般輸出的寫入直接捨棄；像素著色器讀取時回 0。
# - SPIR-V：此語意不對應內建變數，輸出元素以私有變數宣告且不加介面裝飾。
# 全域旗標 ShadingRate（0x1000000）接受。管線連結只比對使用者 varying（sysval 為 NONE），此元素不影響 VS→PS 對應。
# 插入點避開其他修補的修改後文字（例如 mesh 修補新增的函式），重新設定時才不會重複套用。
set(X64ARM_VKD3D_DXIL "${vkd3d_shader_SOURCE_DIR}/libs/vkd3d-shader/dxil.c")
set(X64ARM_VKD3D_SPIRV "${vkd3d_shader_SOURCE_DIR}/libs/vkd3d-shader/spirv.c")

x64arm_vkd3d_patch("${vkd3d_shader_SOURCE_DIR}/include/vkd3d_shader.h"
  [=[    VKD3D_SHADER_SV_X64ARM_TRIANGLE_INDICES   = 0x47,
    VKD3D_SHADER_SV_X64ARM_LINE_INDICES       = 0x48,

    VKD3D_FORCE_32_BIT_ENUM(VKD3D_SHADER_SYSVAL_SEMANTIC),]=]
  [=[    VKD3D_SHADER_SV_X64ARM_TRIANGLE_INDICES   = 0x47,
    VKD3D_SHADER_SV_X64ARM_LINE_INDICES       = 0x48,
    /** x64arm: per-primitive shading rate (SV_ShadingRate); Metal shades at 1x1, outputs are dropped and inputs read 0. */
    VKD3D_SHADER_SV_X64ARM_SHADING_RATE       = 0x49,

    VKD3D_FORCE_32_BIT_ENUM(VKD3D_SHADER_SYSVAL_SEMANTIC),]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_DXIL}"
  [=[         * signature element has a register index of UINT_MAX and it is
         * convenient to return a valid register type here to handle it. */
        case VKD3D_SHADER_SV_SAMPLE_INDEX:
        case VKD3D_SHADER_SV_X64ARM_CULL_PRIMITIVE:]=]
  [=[         * signature element has a register index of UINT_MAX and it is
         * convenient to return a valid register type here to handle it. */
        case VKD3D_SHADER_SV_X64ARM_SHADING_RATE:
        case VKD3D_SHADER_SV_SAMPLE_INDEX:
        case VKD3D_SHADER_SV_X64ARM_CULL_PRIMITIVE:]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_DXIL}"
  [=[    }

    if (!(dxil_copy_template_operand(sm6, &src_param->reg, &params[row_index].reg)))
    {]=]
  [=[    }

    /* x64arm: SV_ShadingRate reads D3D12_SHADING_RATE_1X1 (see the signature parser). */
    if (e->sysval_semantic == VKD3D_SHADER_SV_X64ARM_SHADING_RATE)
    {
        vsir_src_operand_init(src_param, VSIR_REGISTER_IMMCONST, VSIR_DATA_U32, 0);
        src_param->reg.u.immconst_u32[0] = 0;
        if (!instruction_dst_param_init_ssa_scalar(ins, 0, sm6))
            vkd3d_shader_instruction_make_nop(ins);
        return;
    }

    if (!(dxil_copy_template_operand(sm6, &src_param->reg, &params[row_index].reg)))
    {]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_DXIL}"
  [=[        return;
    }
    e = &signature->elements[row_index];
    column_index += vsir_write_mask_get_component_idx(e->mask);

    if (column_index >= VKD3D_VEC4_SIZE)]=]
  [=[        return;
    }
    e = &signature->elements[row_index];
    /* x64arm: SV_ShadingRate has no Metal equivalent; shading stays 1x1 and the store is dropped. */
    if (e->sysval_semantic == VKD3D_SHADER_SV_X64ARM_SHADING_RATE)
        return;
    column_index += vsir_write_mask_get_component_idx(e->mask);

    if (column_index >= VKD3D_VEC4_SIZE)]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_DXIL}"
  [=[    [SEMANTIC_KIND_DEPTHLESSEQUAL]       = VKD3D_SHADER_SV_DEPTH_LESS_EQUAL,
    [SEMANTIC_KIND_DEPTHGREATEREQUAL]    = VKD3D_SHADER_SV_DEPTH_GREATER_EQUAL,
    [SEMANTIC_KIND_STENCILREF]           = VKD3D_SHADER_SV_STENCIL_REF,
    [SEMANTIC_KIND_CULLPRIMITIVE]        = VKD3D_SHADER_SV_X64ARM_CULL_PRIMITIVE,]=]
  [=[    [SEMANTIC_KIND_DEPTHLESSEQUAL]       = VKD3D_SHADER_SV_DEPTH_LESS_EQUAL,
    [SEMANTIC_KIND_DEPTHGREATEREQUAL]    = VKD3D_SHADER_SV_DEPTH_GREATER_EQUAL,
    [SEMANTIC_KIND_SHADINGRATE]          = VKD3D_SHADER_SV_X64ARM_SHADING_RATE,
    [SEMANTIC_KIND_STENCILREF]           = VKD3D_SHADER_SV_STENCIL_REF,
    [SEMANTIC_KIND_CULLPRIMITIVE]        = VKD3D_SHADER_SV_X64ARM_CULL_PRIMITIVE,]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_DXIL}"
  [=[        if (e->component_type == VKD3D_SHADER_COMPONENT_BOOL)
            e->component_type = VKD3D_SHADER_COMPONENT_UINT;

        m = element_node->operands[4];]=]
  [=[        if (e->component_type == VKD3D_SHADER_COMPONENT_BOOL)
            e->component_type = VKD3D_SHADER_COMPONENT_UINT;

        /* x64arm: Metal has no per-primitive shading rate, so shading is always D3D12_SHADING_RATE_1X1 (0).
         * SV_ShadingRate outputs become private variables (no interface location; stores have no effect)
         * and input loads read 0. */
        if (e->sysval_semantic == VKD3D_SHADER_SV_X64ARM_SHADING_RATE)
        {
            e->target_location = SIGNATURE_TARGET_LOCATION_UNUSED;
            if (is_input)
                e->used_mask = 0;
        }

        m = element_node->operands[4];]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_SPIRV}"
  [=[    unsigned int i;

    if (sysval == VKD3D_SHADER_SV_NONE || sysval == VKD3D_SHADER_SV_TARGET)
        return NULL;
]=]
  [=[    unsigned int i;

    if (sysval == VKD3D_SHADER_SV_NONE || sysval == VKD3D_SHADER_SV_TARGET
            || sysval == VKD3D_SHADER_SV_X64ARM_SHADING_RATE)
        return NULL;
]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_SPIRV}"
  [=[        return builtin;

    if ((sysval != VKD3D_SHADER_SV_NONE && sysval != VKD3D_SHADER_SV_TARGET)
            || (reg_type != VSIR_REGISTER_OUTPUT && reg_type != VSIR_REGISTER_PATCHCONST))
    {]=]
  [=[        return builtin;

    if ((sysval != VKD3D_SHADER_SV_NONE && sysval != VKD3D_SHADER_SV_TARGET
            && sysval != VKD3D_SHADER_SV_X64ARM_SHADING_RATE)
            || (reg_type != VSIR_REGISTER_OUTPUT && reg_type != VSIR_REGISTER_PATCHCONST))
    {]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_SPIRV}"
  [=[    }

    if (is_patch_constant && compiler->program->x64arm_mesh_kind == 1)
    {]=]
  [=[    }

    /* x64arm: SV_ShadingRate is a private variable without interface decorations (see dxil.c). */
    if (signature_element->sysval_semantic == VKD3D_SHADER_SV_X64ARM_SHADING_RATE)
        goto x64arm_private_output;

    if (is_patch_constant && compiler->program->x64arm_mesh_kind == 1)
    {]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_SPIRV}"
  [=[
    spirv_compiler_decorate_xfb_output(compiler, id, output_component_count, signature_element);

    if (!is_patch_constant)]=]
  [=[
    spirv_compiler_decorate_xfb_output(compiler, id, output_component_count, signature_element);
x64arm_private_output:

    if (!is_patch_constant)]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_SPIRV}"
  [=[            | VKD3DSGF_ENABLE_RESOURCE_DESCRIPTOR_HEAP_INDEXING
            | VKD3DSGF_ENABLE_SAMPLER_DESCRIPTOR_HEAP_INDEXING;

    if (flags & VKD3DSGF_FORCE_EARLY_DEPTH_STENCIL)]=]
  [=[            | VKD3DSGF_ENABLE_RESOURCE_DESCRIPTOR_HEAP_INDEXING
            | VKD3DSGF_ENABLE_SAMPLER_DESCRIPTOR_HEAP_INDEXING;

    /* x64arm: shaders using SV_ShadingRate are accepted; shading stays 1x1 (cmake/Vkd3dShadingRate.cmake). */
    flags &= ~VKD3DSGF_ENABLE_SHADINGRATE;

    if (flags & VKD3DSGF_FORCE_EARLY_DEPTH_STENCIL)]=])

