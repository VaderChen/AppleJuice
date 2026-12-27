# 資源與取樣器陣列作為函式參數。
# 一、長度不同的物件陣列可以傳給參數（例如把 TextureCube[12] 傳給 TextureCube[64]）：只放寬函式呼叫，
#     元素型別必須相同，較短者只複製存在的元素；長度相同的多載優先。
# 二、以變數索引參數陣列（c[i].Sample）：固定版的複製傳播只解析常數索引，其餘以「沒有單一 uniform 來源」中止。
#     改為確認索引所在的那一層陣列全部來自同一個 uniform 陣列的連續元素後，換成該 uniform 並保留變數索引。
#     以變數索引取出的單一物件再當成引數（f(c[i], s)）也以同一方式解析。
#     只有從未寫入的尾端元素（較短的來源陣列，含再往下一層傳遞者）可以略過；有不確定值（條件指定等）時維持原錯誤。
# hlsl.y 與預先產生的 hlsl.tab.c 文字相同，兩者同步修補。
foreach(path "${vkd3d_shader_SOURCE_DIR}/libs/vkd3d-shader/hlsl.y" "${vkd3d_parsers_SOURCE_DIR}/hlsl.tab.c")
x64arm_vkd3d_patch("${path}"
  [=[static bool func_is_compatible_match(struct hlsl_ctx *ctx, const struct hlsl_ir_function_decl *decl,]=]
  [=[/* Arrays of objects may be passed to parameters which declare a different number of elements. */
static bool is_resized_object_array(const struct hlsl_type *src, const struct hlsl_type *dst)
{
    if (src->class != HLSL_CLASS_ARRAY || dst->class != HLSL_CLASS_ARRAY
            || src->e.array.array_type != HLSL_ARRAY_GENERIC || dst->e.array.array_type != HLSL_ARRAY_GENERIC
            || src->e.array.elements_count == dst->e.array.elements_count)
        return false;

    switch (hlsl_get_multiarray_element_type(src)->class)
    {
        case HLSL_CLASS_SAMPLER:
        case HLSL_CLASS_TEXTURE:
        case HLSL_CLASS_UAV:
            return hlsl_types_are_equal(src->e.array.type, dst->e.array.type);
        default:
            return false;
    }
}

static bool func_is_compatible_match(struct hlsl_ctx *ctx, const struct hlsl_ir_function_decl *decl,]=])
x64arm_vkd3d_patch("${path}"
  [=[        if (!implicit_compatible_data_types(ctx, args->args[k]->data_type, decl->parameters.vars[i]->data_type))
            return false;

        ++k;]=]
  [=[        if (!implicit_compatible_data_types(ctx, args->args[k]->data_type, decl->parameters.vars[i]->data_type)
                && !is_resized_object_array(args->args[k]->data_type, decl->parameters.vars[i]->data_type))
            return false;

        ++k;]=])
x64arm_vkd3d_patch("${path}"
  [=[    /* TODO: Non-numeric types. */
    if (!hlsl_is_numeric_type(arg->data_type))
        return 0;]=]
  [=[    /* TODO: Non-numeric types. */
    if (!hlsl_is_numeric_type(arg->data_type))
        return is_resized_object_array(arg->data_type, parameter->data_type) ? COMPONENT_COUNT_WIDENING : 0;]=])
x64arm_vkd3d_patch("${path}"
  [=[        if (param->storage_modifiers & HLSL_STORAGE_IN)
        {
            arg = add_cast(ctx, args->instrs, arg, param->data_type, &arg->loc);]=]
  [=[        if ((param->storage_modifiers & HLSL_STORAGE_IN) && is_resized_object_array(arg->data_type, param->data_type))
        {
            unsigned int count = min(hlsl_type_component_count(arg->data_type), hlsl_type_component_count(param->data_type));
            struct hlsl_deref param_deref;

            hlsl_deref_init_simple(&param_deref, param);
            for (j = 0; j < count; ++j)
                hlsl_block_add_store_component(ctx, args->instrs, &param_deref, j,
                        hlsl_add_load_component(ctx, args->instrs, arg, j, &arg->loc));
        }
        else if (param->storage_modifiers & HLSL_STORAGE_IN)
        {
            arg = add_cast(ctx, args->instrs, arg, param->data_type, &arg->loc);]=])
endforeach()
unset(path)
x64arm_vkd3d_patch("${vkd3d_shader_SOURCE_DIR}/libs/vkd3d-shader/hlsl_codegen.c"
  [=[static bool copy_propagation_transform_object_load(struct hlsl_ctx *ctx,
        struct hlsl_deref *deref, struct copy_propagation_state *state, unsigned int time)
{]=]
  [=[/* Whether a component was never written before the given time, as opposed to holding an unknown value. */
static bool copy_propagation_is_unwritten(const struct copy_propagation_state *state,
        const struct hlsl_ir_var *var, unsigned int component, unsigned int time)
{
    for (size_t i = 0; i < state->scope_count; ++i)
    {
        struct rb_entry *entry = rb_get(&state->scope_var_defs[i], var);

        if (entry && copy_propagation_get_value_at_time(
                &RB_ENTRY_VALUE(entry, struct copy_propagation_var_def, entry)->traces[component], time))
            return false;
    }

    return true;
}

/* Resolve a dynamically indexed object array, whose elements were all copied in order from a single uniform array. */
static bool copy_propagation_transform_object_array_load(struct hlsl_ctx *ctx,
        struct hlsl_deref *deref, struct copy_propagation_state *state, unsigned int time)
{
    unsigned int base = 0, first = 0, start, count, index, level, prefix_len;
    struct hlsl_type *type = deref->var->data_type, *src_type;
    const struct hlsl_deref *src = NULL;
    struct hlsl_deref new_deref;

    if (deref->var->is_uniform)
        return false;

    for (level = 0; level < deref->path_len && deref->path[level].node->type == HLSL_IR_CONSTANT; ++level)
    {
        if (!component_index_from_deref_path_node(deref->path[level].node, type, &index))
            return false;
        base += index;
        type = hlsl_get_element_type_from_path_index(ctx, type, deref->path[level].node);
    }
    if (level == deref->path_len || type->class != HLSL_CLASS_ARRAY)
        return false;

    for (unsigned int i = 0; i < hlsl_type_component_count(type); ++i)
    {
        struct copy_propagation_value *value;
        const struct hlsl_ir_load *load;

        if (!(value = copy_propagation_get_value(state, deref->var, base + i, time)))
        {
            /* A shorter array leaves the remaining elements unwritten. */
            if (i && copy_propagation_is_unwritten(state, deref->var, base + i, time))
                continue;
            return false;
        }
        if (value->node->type != HLSL_IR_LOAD)
            return false;
        load = hlsl_ir_load(value->node);
        if (!hlsl_component_index_range_from_deref(ctx, &load->src, &start, &count) || count != 1)
            return false;
        if (!load->src.var->is_uniform)
        {
            /* Those elements remain unwritten when the array is passed on to another function. */
            if (i && copy_propagation_is_unwritten(state, load->src.var, start, load->node.index))
                continue;
            return false;
        }

        if (!i)
        {
            src = &load->src;
            first = start;
        }
        else if (load->src.var != src->var || start != first + i)
        {
            return false;
        }
    }

    if (!src || src->path_len < deref->path_len - level)
        return false;
    prefix_len = src->path_len - (deref->path_len - level);
    src_type = src->var->data_type;
    for (unsigned int i = 0; i < prefix_len; ++i)
        src_type = hlsl_get_element_type_from_path_index(ctx, src_type, src->path[i].node);
    if (src_type->class != HLSL_CLASS_ARRAY || !hlsl_types_are_equal(src_type->e.array.type, type->e.array.type))
        return false;

    if (!hlsl_deref_init(&new_deref, src->var, src->path_len, ctx))
        return false;
    for (unsigned int i = 0; i < prefix_len; ++i)
        hlsl_src_from_node(&new_deref.path[i], src->path[i].node);
    for (unsigned int i = prefix_len; i < src->path_len; ++i)
        hlsl_src_from_node(&new_deref.path[i], deref->path[level + i - prefix_len].node);
    hlsl_deref_cleanup(deref);
    *deref = new_deref;

    return true;
}

static bool copy_propagation_transform_object_load(struct hlsl_ctx *ctx,
        struct hlsl_deref *deref, struct copy_propagation_state *state, unsigned int time)
{]=])
x64arm_vkd3d_patch("${vkd3d_shader_SOURCE_DIR}/libs/vkd3d-shader/hlsl_codegen.c"
  [=[    if (!hlsl_component_index_range_from_deref(ctx, deref, &start, &count))
        return false;
    VKD3D_ASSERT(count == 1);

    if (!(value = copy_propagation_get_value(state, deref->var, start, time)))
        return false;
    VKD3D_ASSERT(value->component == 0);]=]
  [=[    if (!hlsl_component_index_range_from_deref(ctx, deref, &start, &count))
        return copy_propagation_transform_object_array_load(ctx, deref, state, time);
    VKD3D_ASSERT(count == 1);

    if (!(value = copy_propagation_get_value(state, deref->var, start, time)))
        return false;
    VKD3D_ASSERT(value->component == 0);]=])
x64arm_vkd3d_patch("${vkd3d_shader_SOURCE_DIR}/libs/vkd3d-shader/hlsl_codegen.c"
  [=[static bool copy_propagation_transform_load(struct hlsl_ctx *ctx,
        struct hlsl_ir_load *load, struct copy_propagation_state *state)
{
    struct hlsl_type *type = load->node.data_type;
]=]
  [=[static bool copy_propagation_transform_object_array_load(struct hlsl_ctx *ctx,
        struct hlsl_deref *deref, struct copy_propagation_state *state, unsigned int time);

static bool copy_propagation_transform_load(struct hlsl_ctx *ctx,
        struct hlsl_ir_load *load, struct copy_propagation_state *state)
{
    struct hlsl_type *type = load->node.data_type;

    if ((type->class == HLSL_CLASS_SAMPLER || type->class == HLSL_CLASS_TEXTURE || type->class == HLSL_CLASS_UAV)
            && copy_propagation_transform_object_array_load(ctx, &load->src, state, load->node.index))
        return true;
]=])
