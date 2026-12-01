# mesh shader 的 SV_ClipDistance／SV_CullDistance 頂點輸出。
# 系統值陣列正規化把 o[e] 的讀寫改到一個索引暫存，並在 RET 前整份複製回陣列輸出；mesh shader 的輸出是
# 「逐頂點」陣列 o[V][e]，原流程把頂點索引 V 當成暫存的陣列索引（越界），RET 時又只複製一份且不帶頂點索引，
# 產生的 MSL 無法編譯，整條 mesh 管線被略過。改成：暫存只當單一頂點的工作區（不帶 V），每次寫入後立刻
# 以同一個 V 複製到 o[k][V][e]（SPIR-V 取址順序為 [V][k]），RET 不再複製。
x64arm_vkd3d_patch("${X64ARM_VKD3D_MESH_DIR}/ir.c"
  [=[    unsigned int idxtemp_idx;

    enum vkd3d_shader_opcode phase;
};]=]
  [=[    unsigned int idxtemp_idx;

    enum vkd3d_shader_opcode phase;

    /* x64arm: vertex index of the last mapped mesh shader output store (cmake/Vkd3dMeshClipCull.cmake). */
    struct vsir_register_index x64arm_mesh_vertex;
    bool x64arm_mesh_stored;
};]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_MESH_DIR}/ir.c"
  [=[    if (normaliser->idxtemp_idx == ~0u)
        return VKD3D_OK;

    element = &program->output_signature.elements[normaliser->element_idx];
    loc = vsir_program_iterator_current(it)->location;

    for (unsigned int q = 0; q < normaliser->reg_count; ++q)
    {
        for (unsigned int k = 0; k < VKD3D_VEC4_SIZE; ++k)
        {
            struct vsir_src_operand *src;
            struct vsir_dst_operand *dst;

            if (!(normaliser->regs[q].mask & (1u << k)))
                continue;

            if (!(mov = vsir_program_iterator_insert_before_and_move(it, 1)))]=]
  [=[    if (normaliser->idxtemp_idx == ~0u)
        return VKD3D_OK;
    /* x64arm: mesh shader outputs are copied per vertex right after each store. */
    if (program->x64arm_mesh_kind == 1)
        return VKD3D_OK;

    element = &program->output_signature.elements[normaliser->element_idx];
    loc = vsir_program_iterator_current(it)->location;

    for (unsigned int q = 0; q < normaliser->reg_count; ++q)
    {
        for (unsigned int k = 0; k < VKD3D_VEC4_SIZE; ++k)
        {
            struct vsir_src_operand *src;
            struct vsir_dst_operand *dst;

            if (!(normaliser->regs[q].mask & (1u << k)))
                continue;

            if (!(mov = vsir_program_iterator_insert_before_and_move(it, 1)))]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_MESH_DIR}/ir.c"
  [=[    else if (reg->idx_count == 2)
    {
        i_idx = reg->idx[0];
    }

    reg->type = VSIR_REGISTER_IDXTEMP;]=]
  [=[    else if (reg->idx_count == 2)
    {
        i_idx = reg->idx[0];
    }
    /* x64arm: mesh vertex outputs are o[V][e], or o[row][V][e] for multi-row elements. V selects the vertex. */
    if (normaliser->output && program->x64arm_mesh_kind == 1 && reg->idx_count >= 2)
    {
        normaliser->x64arm_mesh_vertex = reg->idx[reg->idx_count - 2];
        normaliser->x64arm_mesh_stored = true;
        if (reg->idx_count == 3)
            i_idx = reg->idx[0];
        else
            memset(&i_idx, 0, sizeof(i_idx));
        memset(&p_idx, 0, sizeof(p_idx));
    }

    reg->type = VSIR_REGISTER_IDXTEMP;]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_MESH_DIR}/ir.c"
  [=[static enum vkd3d_result vsir_program_normalise_sysval_array(struct vsir_transformation_context *ctx,
        const char *semantic_name, enum vkd3d_shader_sysval_semantic sysval_semantic, bool output)
{]=]
  [=[/* x64arm: after a mesh shader store to a clip/cull output, copy the work register to the vertex's array output:
 *     mov o[k][V][e].x, x[idxtmp_idx][q].kkkk */
static enum vkd3d_result x64arm_sysval_array_normaliser_mesh_copy(
        struct sysval_array_normaliser *normaliser, struct vsir_program_iterator *it)
{
    struct vsir_program *program = normaliser->ctx->program;
    unsigned int output_component_count = 0, count = 0;
    struct vkd3d_shader_instruction *mov;
    struct vkd3d_shader_location loc;

    loc = vsir_program_iterator_current(it)->location;
    for (unsigned int q = 0; q < normaliser->reg_count; ++q)
        count += vkd3d_popcount(normaliser->regs[q].mask);
    if (!vsir_program_iterator_insert_after(it, count))
        return VKD3D_ERROR_OUT_OF_MEMORY;

    for (unsigned int q = 0; q < normaliser->reg_count; ++q)
    {
        for (unsigned int k = 0; k < VKD3D_VEC4_SIZE; ++k)
        {
            struct vsir_src_operand *src;
            struct vsir_dst_operand *dst;

            if (!(normaliser->regs[q].mask & (1u << k)))
                continue;

            mov = vsir_program_iterator_next(it);
            if (!vsir_instruction_init_with_params(program, mov, &loc, VSIR_OP_MOV, 1, 1))
                return VKD3D_ERROR_OUT_OF_MEMORY;

            dst = &mov->dst[0];
            vsir_dst_operand_init(dst, VSIR_REGISTER_OUTPUT, VSIR_DATA_F32, 3);
            dst->reg.idx[0].offset = output_component_count++;
            dst->reg.idx[1] = normaliser->x64arm_mesh_vertex;
            if (normaliser->x64arm_mesh_vertex.rel_addr)
            {
                if (!(dst->reg.idx[1].rel_addr = vsir_program_get_src_operands(program, 1)))
                    return VKD3D_ERROR_OUT_OF_MEMORY;
                *dst->reg.idx[1].rel_addr = *normaliser->x64arm_mesh_vertex.rel_addr;
            }
            dst->reg.idx[2].offset = normaliser->element_idx;
            dst->reg.dimension = VSIR_DIMENSION_VEC4;
            dst->write_mask = VKD3DSP_WRITEMASK_0;

            src = &mov->src[0];
            vsir_src_operand_init(src, VSIR_REGISTER_IDXTEMP, VSIR_DATA_F32, 2);
            src->reg.idx[0].offset = normaliser->idxtemp_idx;
            src->reg.idx[1].offset = q;
            src->reg.dimension = VSIR_DIMENSION_VEC4;
            src->swizzle = vsir_swizzle_from_writemask(1u << k);
        }
    }

    return VKD3D_OK;
}

static enum vkd3d_result vsir_program_normalise_sysval_array(struct vsir_transformation_context *ctx,
        const char *semantic_name, enum vkd3d_shader_sysval_semantic sysval_semantic, bool output)
{]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_MESH_DIR}/ir.c"
  [=[                if ((res = sysval_array_normaliser_map_instruction(&normaliser, &it)) < 0)
                    return res;]=]
  [=[                normaliser.x64arm_mesh_stored = false;
                if ((res = sysval_array_normaliser_map_instruction(&normaliser, &it)) < 0)
                    return res;
                if (normaliser.x64arm_mesh_stored && output && program->x64arm_mesh_kind == 1
                        && (res = x64arm_sysval_array_normaliser_mesh_copy(&normaliser, &it)) < 0)
                    return res;]=])
