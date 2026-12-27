# SM5.0 HS 的 dcl_index_range 可同時涵蓋細分係數與共用同一暫存器的使用者 patch 常數
#（例如 o0.x、o1.x 為 SV_TessFactor，o0.y、o1.y 為一般常數，宣告 dcl_index_range o0.xy 2）。
# 原流程把整個範圍當成同一個陣列，簽章合併後使用者常數被併掉，後面寫入 o0.y 時找不到簽章而轉譯失敗。
# 依系統值與一般常數拆成各自連續的分量範圍再登記；兩類分量重疊時維持原流程。一般常數只有真的以動態索引存取時
# 才登記成陣列，否則保留各暫存器的變數，與 DS 端（逐暫存器宣告）的介面一致。
set(patch_ranges_ir "${vkd3d_shader_SOURCE_DIR}/libs/vkd3d-shader/ir.c")
x64arm_vkd3d_patch("${patch_ranges_ir}"
  [=[static enum vkd3d_result io_normaliser_add_index_range(struct io_normaliser *normaliser,
        const struct vkd3d_shader_instruction *ins)
{]=]
  [=[/* x64arm: whether any instruction addresses these patch constant components
 * relatively (cmake/Vkd3dPatchConstantRanges.cmake). */
static bool x64arm_patch_constants_relative(struct vsir_program *program,
        unsigned int reg_idx, unsigned int register_count, uint32_t mask)
{
    struct vsir_program_iterator it = vsir_program_iterator(&program->instructions);
    const struct vkd3d_shader_instruction *ins;
    unsigned int i, j;

    for (ins = vsir_program_iterator_head(&it); ins; ins = vsir_program_iterator_next(&it))
    {
        if (vsir_instruction_is_dcl(ins))
            continue;
        for (i = 0; i < ins->dst_count + ins->src_count; ++i)
        {
            const bool dst = i < ins->dst_count;
            const struct vsir_operand *reg = dst ? &ins->dst[i].reg : &ins->src[i - ins->dst_count].reg;
            uint32_t components = 0;

            if ((reg->type != VSIR_REGISTER_OUTPUT && reg->type != VSIR_REGISTER_PATCHCONST) || !reg->idx_count
                    || !reg->idx[reg->idx_count - 1].rel_addr || reg->idx[reg->idx_count - 1].offset < reg_idx
                    || reg->idx[reg->idx_count - 1].offset - reg_idx >= register_count)
                continue;
            if (dst)
            {
                components = ins->dst[i].write_mask;
            }
            else
            {
                for (j = 0; j < VKD3D_VEC4_SIZE; ++j)
                    components |= 1u << vsir_swizzle_get_component(ins->src[i - ins->dst_count].swizzle, j);
            }
            if (components & mask)
                return true;
        }
    }

    return false;
}

static enum vkd3d_result io_normaliser_add_index_range(struct io_normaliser *normaliser,
        const struct vkd3d_shader_instruction *ins, struct vsir_program *program)
{]=])
x64arm_vkd3d_patch("${patch_ranges_ir}"
  [=[                if ((ret = io_normaliser_add_index_range(&normaliser, ins)) < 0)]=]
  [=[                if ((ret = io_normaliser_add_index_range(&normaliser, ins, program)) < 0)]=])
x64arm_vkd3d_patch("${patch_ranges_ir}"
  [=[    reg_idx = reg->idx[reg->idx_count - 1].offset;
    mask = range->dst.write_mask;
    used_mask = 0;

    for (i = 0; i < range->register_count; ++i)
    {
        struct vsir_signature_element *element;
]=]
  [=[    reg_idx = reg->idx[reg->idx_count - 1].offset;
    mask = range->dst.write_mask;
    used_mask = 0;

    if (signature == normaliser->patch_constant_signature)
    {
        /* x64arm: split ranges covering both tessellation factors and generic
         * patch constants (cmake/Vkd3dPatchConstantRanges.cmake). */
        uint32_t masks[2] = {0}, used[2] = {0};
        unsigned int kind, first, count;
        enum vkd3d_result ret;

        for (i = 0; i < signature->element_count; ++i)
        {
            const struct vsir_signature_element *e = &signature->elements[i];

            if (e->register_index < reg_idx || e->register_index - reg_idx >= range->register_count
                    || !(e->mask & mask))
                continue;
            kind = !!e->sysval_semantic;
            masks[kind] |= e->mask;
            used[kind] |= e->used_mask;
        }
        if (masks[0] && masks[1] && !(masks[0] & masks[1]))
        {
            for (kind = 0; kind < 2; ++kind)
            {
                for (first = 0; first < VKD3D_VEC4_SIZE; first += max(count, 1))
                {
                    for (count = 0; first + count < VKD3D_VEC4_SIZE && (masks[kind] & (1u << (first + count)));)
                        ++count;
                    if (!count)
                        continue;
                    mask = ((1u << count) - 1) << first;
                    if (!kind && !x64arm_patch_constants_relative(program, reg_idx, range->register_count, mask))
                        continue;
                    if ((ret = range_map_set_register_range(normaliser, range_map, reg_idx,
                            range->register_count, mask, used[kind] & mask, true)) < 0)
                        return ret;
                }
            }
            return VKD3D_OK;
        }
    }

    for (i = 0; i < range->register_count; ++i)
    {
        struct vsir_signature_element *element;
]=])
