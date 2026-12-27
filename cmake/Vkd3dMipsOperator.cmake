# 貼圖的 mips[級別][座標] 運算子：與 Load(int3(座標, 級別)) 相同。固定版以「無效下標」拒絕。
# mips 走既有的物件屬性入口，先記成帶標記的索引節點；第一個 [] 填入級別，第二個 [] 換成資源讀取並移除該節點，不需改動文法。
# 只寫到 mips 或 mips[級別] 時在降階階段回報錯誤。Texture2DMS 的 sample[][] 因 sample 是保留字，需要改文法，仍未支援。
x64arm_vkd3d_patch("${vkd3d_shader_SOURCE_DIR}/libs/vkd3d-shader/hlsl.h"
  [=[struct hlsl_ir_index
{
    struct hlsl_ir_node node;
    struct hlsl_src val, idx;
};]=]
  [=[enum hlsl_mips_access
{
    HLSL_MIPS_NONE = 0,
    HLSL_MIPS_PROPERTY, /* texture.mips */
    HLSL_MIPS_LEVEL,    /* texture.mips[level] */
};

struct hlsl_ir_index
{
    struct hlsl_ir_node node;
    struct hlsl_src val, idx;
    /* Incomplete mips operator, which only exists while parsing. */
    enum hlsl_mips_access mips;
};]=])
x64arm_vkd3d_patch("${vkd3d_shader_SOURCE_DIR}/libs/vkd3d-shader/hlsl.c"
  [=[    if (!(dst = hlsl_new_index(ctx, map_instr(map, src->val.node), map_instr(map, src->idx.node),
            &src->node.loc)))
        return NULL;
    return dst;]=]
  [=[    if (!(dst = hlsl_new_index(ctx, map_instr(map, src->val.node), map_instr(map, src->idx.node),
            &src->node.loc)))
        return NULL;
    hlsl_ir_index(dst)->mips = src->mips;
    dst->data_type = src->node.data_type;
    return dst;]=])
x64arm_vkd3d_patch("${vkd3d_shader_SOURCE_DIR}/libs/vkd3d-shader/hlsl_codegen.c"
  [=[    val = index->val.node;

    if (hlsl_index_is_resource_access(index))
    {
        unsigned int dim_count]=]
  [=[    val = index->val.node;

    if (index->mips)
    {
        hlsl_error(ctx, &instr->loc, VKD3D_SHADER_ERROR_HLSL_INVALID_SYNTAX,
                "The 'mips' operator must be followed by a mipmap level and coordinates.");
        return hlsl_block_add_uint_constant(ctx, block, 0, &instr->loc);
    }

    if (hlsl_index_is_resource_access(index))
    {
        unsigned int dim_count]=])
foreach(path "${vkd3d_shader_SOURCE_DIR}/libs/vkd3d-shader/hlsl.y" "${vkd3d_parsers_SOURCE_DIR}/hlsl.tab.c")
x64arm_vkd3d_patch("${path}"
  [=[static bool add_array_access(struct hlsl_ctx *ctx, struct hlsl_block *block, struct hlsl_ir_node *array,
        struct hlsl_ir_node *index, const struct vkd3d_shader_location *loc)
{
    const struct hlsl_type *expr_type = array->data_type, *index_type = index->data_type;
]=]
  [=[static struct hlsl_ir_node *add_implicit_conversion(struct hlsl_ctx *ctx, struct hlsl_block *block,
        struct hlsl_ir_node *node, struct hlsl_type *dst_type, const struct vkd3d_shader_location *loc);

/* texture.mips[level][coords]: the first subscript is stored in the pending
 * index node, and the second one replaces it with a resource load. */
static bool add_mips_access(struct hlsl_ctx *ctx, struct hlsl_block *block, struct hlsl_ir_index *access,
        struct hlsl_ir_node *index, const struct vkd3d_shader_location *loc)
{
    struct hlsl_ir_node *texture = access->val.node;
    unsigned int dim_count = hlsl_sampler_dim_count(texture->data_type->sampler_dim);
    struct hlsl_resource_load_params params = {.type = HLSL_RESOURCE_LOAD};
    struct hlsl_deref coords_deref;
    struct hlsl_ir_var *coords;

    if (access->mips == HLSL_MIPS_PROPERTY)
    {
        if (!hlsl_is_vec1(index->data_type))
        {
            hlsl_error(ctx, &index->loc, VKD3D_SHADER_ERROR_HLSL_INVALID_TYPE, "Mipmap level is not scalar.");
            return false;
        }

        index = add_implicit_conversion(ctx, block, index, hlsl_get_scalar_type(ctx, HLSL_TYPE_INT), &index->loc);
        hlsl_src_remove(&access->idx);
        hlsl_src_from_node(&access->idx, index);
        access->mips = HLSL_MIPS_LEVEL;
        list_remove(&access->node.entry);
        hlsl_block_add_instr(block, &access->node);
        return true;
    }

    if (index->data_type->class > HLSL_CLASS_VECTOR || index->data_type->e.numeric.dimx != dim_count)
    {
        hlsl_error(ctx, &index->loc, VKD3D_SHADER_ERROR_HLSL_INVALID_TYPE,
                "Coordinates of the 'mips' operator must be of type 'uint%u'.", dim_count);
        return false;
    }

    index = add_implicit_conversion(ctx, block, index,
            hlsl_get_vector_type(ctx, HLSL_TYPE_INT, dim_count), &index->loc);
    if (!(coords = hlsl_new_synthetic_var(ctx, "mips-coords",
            hlsl_get_vector_type(ctx, HLSL_TYPE_INT, dim_count + 1), loc)))
        return false;
    hlsl_deref_init_simple(&coords_deref, coords);
    hlsl_block_add_store_index(ctx, block, &coords_deref, NULL, index, (1u << dim_count) - 1, loc);
    hlsl_block_add_store_component(ctx, block, &coords_deref, dim_count, access->idx.node);

    params.resource = texture;
    params.coords = hlsl_block_add_simple_load(ctx, block, coords, loc);
    params.format = texture->data_type->e.resource.format;
    list_remove(&access->node.entry);
    hlsl_free_instr(&access->node);
    hlsl_block_add_resource_load(ctx, block, &params, loc);
    return true;
}

static bool add_array_access(struct hlsl_ctx *ctx, struct hlsl_block *block, struct hlsl_ir_node *array,
        struct hlsl_ir_node *index, const struct vkd3d_shader_location *loc)
{
    const struct hlsl_type *expr_type = array->data_type, *index_type = index->data_type;

    if (array->type == HLSL_IR_INDEX && hlsl_ir_index(array)->mips && index_type->class != HLSL_CLASS_ERROR)
        return add_mips_access(ctx, block, hlsl_ir_index(array), index, loc);
]=])
x64arm_vkd3d_patch("${path}"
  [=[    struct hlsl_ir_node *zero;
    unsigned int sampler_dim;

    if (!strcmp(name, "Length"))]=]
  [=[    struct hlsl_ir_node *zero;
    unsigned int sampler_dim;

    if (!strcmp(name, "mips") && object_type->class == HLSL_CLASS_TEXTURE)
    {
        struct hlsl_ir_node *access;

        switch (object_type->sampler_dim)
        {
            case HLSL_SAMPLER_DIM_1D:
            case HLSL_SAMPLER_DIM_2D:
            case HLSL_SAMPLER_DIM_3D:
            case HLSL_SAMPLER_DIM_1DARRAY:
            case HLSL_SAMPLER_DIM_2DARRAY:
                break;

            default:
                return false;
        }

        zero = hlsl_block_add_uint_constant(ctx, block, 0, loc);
        access = hlsl_block_add_index(ctx, block, object, zero, loc);
        if (access->type == HLSL_IR_INDEX)
        {
            hlsl_ir_index(access)->mips = HLSL_MIPS_PROPERTY;
            access->data_type = ctx->builtin_types.error;
        }
        return true;
    }

    if (!strcmp(name, "Length"))]=])
endforeach()
unset(path)
