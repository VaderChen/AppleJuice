# 32 位元浮點轉整數直接使用轉換指令。D3D 要求超出範圍時飽和、NaN 為 0；Metal 的 int()／uint() 對應 GPU 轉換指令，
# 結果與此相同，原本的 max、範圍比較、isnan 與兩次選擇都是多餘運算。64 位元來源或目的仍走原本的防護。
foreach(kind "ftoi;ConvertFToS;int_min_id, int_max_id, zero_id, float_max_id, condition_id, val_id" "ftou;ConvertFToU;zero_id, uint_max_id, float_max_id, condition_id, val_id")
  list(GET kind 0 name)
  list(GET kind 1 opcode)
  list(GET kind 2 ids)
  set(head "static void spirv_compiler_emit_${name}(struct spirv_compiler *compiler,
        const struct vkd3d_shader_instruction *instruction)
{
    uint32_t src_id, ${ids};
    struct vkd3d_spirv_builder *builder = &compiler->spirv_builder;
    const struct vsir_src_operand *src = instruction->src;
    const struct vsir_dst_operand *dst = instruction->dst;
    uint32_t src_type_id, dst_type_id, condition_type_id;
    unsigned int component_count;
    uint32_t write_mask;

    VKD3D_ASSERT(instruction->dst_count == 1);
    VKD3D_ASSERT(instruction->src_count == 1);
")
  x64arm_vkd3d_patch("${vkd3d_shader_SOURCE_DIR}/libs/vkd3d-shader/spirv.c" "${head}" "${head}
    if (src->reg.data_type == VSIR_DATA_F32 && !data_type_is_64_bit(dst->reg.data_type))
    {
        dst_type_id = spirv_compiler_get_type_id_for_dst(compiler, dst);
        src_id = spirv_compiler_emit_load_src(compiler, src, dst->write_mask);
        val_id = vkd3d_spirv_build_op_tr1(builder, &builder->function_stream, SpvOp${opcode}, dst_type_id, src_id);
        spirv_compiler_emit_store_dst(compiler, dst, val_id);
        return;
    }
")
endforeach()
