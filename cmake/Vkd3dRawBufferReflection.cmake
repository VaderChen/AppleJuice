# ByteAddressBuffer／RWByteAddressBuffer 的反射種類：原本寫成一般貼圖與 typed UAV，
# D3DReflect 的呼叫端與 Metal 轉換都會把位元組位移當成元素索引。與 Windows 相同：種類為 BYTEADDRESS、傳回型別 MIXED、樣本數 0，也沒有分量旗標。
x64arm_vkd3d_patch("${vkd3d_shader_SOURCE_DIR}/libs/vkd3d-shader/hlsl_codegen.c"
  [=[    bool structured = type->sampler_dim == HLSL_SAMPLER_DIM_STRUCTURED_BUFFER;

    switch (type->class)
    {
        case HLSL_CLASS_SAMPLER:
            return D3D_SIT_SAMPLER;]=]
  [=[    bool structured = type->sampler_dim == HLSL_SAMPLER_DIM_STRUCTURED_BUFFER;

    if (type->sampler_dim == HLSL_SAMPLER_DIM_RAW_BUFFER)
        return type->class == HLSL_CLASS_UAV ? D3D_SIT_UAV_RWBYTEADDRESS : D3D_SIT_BYTEADDRESS;

    switch (type->class)
    {
        case HLSL_CLASS_SAMPLER:
            return D3D_SIT_SAMPLER;]=])
x64arm_vkd3d_patch("${vkd3d_shader_SOURCE_DIR}/libs/vkd3d-shader/hlsl_codegen.c"
  [=[            unsigned int dimx = resource->component_type->e.resource.format->e.numeric.dimx;

            put_u32(buffer, sm4_data_type(resource->component_type));
            put_u32(buffer, sm4_rdef_resource_dimension(resource->component_type));

            if (structured)
                put_u32(buffer, hlsl_type_get_packed_size(resource->component_type->e.resource.format));
            else
                put_u32(buffer, ~0u); /* FIXME: multisample count */

            if (!structured)]=]
  [=[            bool raw = resource->component_type->sampler_dim == HLSL_SAMPLER_DIM_RAW_BUFFER;
            unsigned int dimx = resource->component_type->e.resource.format->e.numeric.dimx;

            put_u32(buffer, raw ? D3D_RETURN_TYPE_MIXED : sm4_data_type(resource->component_type));
            put_u32(buffer, sm4_rdef_resource_dimension(resource->component_type));

            if (structured)
                put_u32(buffer, hlsl_type_get_packed_size(resource->component_type->e.resource.format));
            else
                put_u32(buffer, raw ? 0 : ~0u); /* FIXME: multisample count */

            if (!structured && !raw)]=])
