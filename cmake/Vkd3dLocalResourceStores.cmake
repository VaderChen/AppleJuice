# 可寫資源作為函式參數或區域別名時的索引寫入（b[i] = v、b[i].member = v、t[xy] = v）。
# 固定版的 lower_resource_stores 只處理直接指向 uniform 變數的寫入；參數與別名是區域變數，寫入會留成一般區域寫入，
# 隨後被無用程式碼消除整個刪掉，沒有任何訊息（逐像素串列的節點因此全為 0，走訪時無限循環而卡住 GPU）。
# 改為只要存取路徑穿過資源型別就轉成資源寫入，資源本身由複製傳播解析到 uniform，與 interlocked 操作相同；
# 對資源變數本身的指定（alias = nodes）不是資源寫入，維持原狀。
x64arm_vkd3d_patch("${vkd3d_shader_SOURCE_DIR}/libs/vkd3d-shader/hlsl_codegen.c"
  [=[/* Lowers stores to resources and TGSM objects to resource stores. */
static struct hlsl_ir_node *lower_resource_stores(]=]
  [=[/* Whether the deref indexes into a resource, as opposed to naming the resource object itself. */
static bool deref_indexes_resource(struct hlsl_ctx *ctx, const struct hlsl_deref *deref)
{
    struct hlsl_type *type = deref->var->data_type;

    for (unsigned int i = 0; i < deref->path_len; ++i)
    {
        if (type->class == HLSL_CLASS_UAV || type->class == HLSL_CLASS_TEXTURE)
            return true;
        type = hlsl_get_element_type_from_path_index(ctx, type, deref->path[i].node);
    }

    return false;
}

/* Lowers stores to resources and TGSM objects to resource stores. */
static struct hlsl_ir_node *lower_resource_stores(]=])
x64arm_vkd3d_patch("${vkd3d_shader_SOURCE_DIR}/libs/vkd3d-shader/hlsl_codegen.c"
  [=[    if (!tgsm && !(deref->var->is_uniform && deref->path_len))
        return NULL;

    if (resource_access_from_deref(ctx, block, deref, &resource_deref, &resource_type,
            &val_type, &coords, &field_offset, &instr->loc) != VKD3D_OK)
        return NULL;

    if (resource_type->class == HLSL_CLASS_TEXTURE)]=]
  [=[    if (!tgsm && !deref_indexes_resource(ctx, deref))
        return NULL;

    if (resource_access_from_deref(ctx, block, deref, &resource_deref, &resource_type,
            &val_type, &coords, &field_offset, &instr->loc) != VKD3D_OK)
        return NULL;

    if (resource_type->class == HLSL_CLASS_TEXTURE)]=])
