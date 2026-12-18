# SM 6.6 的 64 位元原子（D3D12 OPTIONS9 AtomicInt64OnTypedResourceSupported）：
# - RWTexture2D<uint64_t> 等類型化資源（元件型別 U64／I64，D3D12 以 R32G32_UINT 檢視）宣告成 64 位元
#   sampled type 的影像（R64ui／R64i、Int64ImageEXT），讀寫與原子都以 uint64 進行；
# - 原始／結構化緩衝區的 64 位元原子保留 32 位元元素指標（位址 = 位元組偏移 / 4），結果與運算元為 uint64，
#   由 SPIRV-Cross（cmake/SpirvCrossAtomic64.cmake）重新解讀成 device atomic_ulong；
# - 資源標籤 ENABLE_ATOMIC_64 只是宣告用途，接受而不再拒絕整個模組。
# - DXC 通常把 RWTexture2D<uint64_t> 的元件型別寫成 U32，這種宣告由 cmake/Vkd3dAtomic64Typed.cmake 依指令判定。
# Metal 只有無號 min／max 且不回傳原值，其餘運算由 SPIRV-Cross 明確拒絕。
set(X64ARM_VKD3D_DXIL "${vkd3d_shader_SOURCE_DIR}/libs/vkd3d-shader/dxil.c")
set(X64ARM_VKD3D_SPIRV "${vkd3d_shader_SOURCE_DIR}/libs/vkd3d-shader/spirv.c")

x64arm_vkd3d_patch("${X64ARM_VKD3D_DXIL}"
  [=[    [COMPONENT_TYPE_I64]         = VSIR_DATA_UNUSED,
    [COMPONENT_TYPE_U64]         = VSIR_DATA_UNUSED,]=]
  [=[    [COMPONENT_TYPE_I64]         = VSIR_DATA_I64, /* x64arm: SM 6.6 64-bit typed resources. */
    [COMPONENT_TYPE_U64]         = VSIR_DATA_U64,]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_DXIL}"
  [=[            case RESOURCE_TAG_ENABLE_ATOMIC_64:
                if (value)
                    vkd3d_shader_parser_error(&sm6->p, VKD3D_SHADER_ERROR_DXIL_INVALID_RESOURCES,
                            "64-bit atomic ops on resources are not supported.");
                break;]=]
  [=[            case RESOURCE_TAG_ENABLE_ATOMIC_64:
                /* x64arm: 64-bit atomics are lowered per instruction (unsigned min/max on Metal). */
                break;]=])

# 64 位元影像的儲存格式。
x64arm_vkd3d_patch("${X64ARM_VKD3D_SPIRV}"
  [=[        case VSIR_DATA_U32:
            return SpvImageFormatR32ui;
        default:]=]
  [=[        case VSIR_DATA_U32:
            return SpvImageFormatR32ui;
        case VSIR_DATA_I64: /* x64arm: SM 6.6 64-bit typed resources. */
            return SpvImageFormatR64i;
        case VSIR_DATA_U64:
            return SpvImageFormatR64ui;
        default:]=])

# 64 位元 sampled type 的影像需要 Int64ImageEXT（SRV 與 UAV 皆同）。
x64arm_vkd3d_patch("${X64ARM_VKD3D_SPIRV}"
  [=[    sampled_type_id = spirv_get_type_id(compiler, data_type, 1);

    return vkd3d_spirv_get_op_type_image(]=]
  [=[    sampled_type_id = spirv_get_type_id(compiler, data_type, 1);
    if (data_type_is_64_bit(data_type))
        vkd3d_spirv_enable_capability(builder, SpvCapabilityInt64ImageEXT);

    return vkd3d_spirv_get_op_type_image(]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_SPIRV}"
  [=[    if (vkd3d_spirv_capability_is_enabled(builder, SpvCapabilityMeshShadingEXT))
        vkd3d_spirv_build_op_extension(&stream, "SPV_EXT_mesh_shader");]=]
  [=[    if (vkd3d_spirv_capability_is_enabled(builder, SpvCapabilityMeshShadingEXT))
        vkd3d_spirv_build_op_extension(&stream, "SPV_EXT_mesh_shader");
    if (vkd3d_spirv_capability_is_enabled(builder, SpvCapabilityInt64ImageEXT))
        vkd3d_spirv_build_op_extension(&stream, "SPV_EXT_shader_image_int64");]=])

# 原始／結構化緩衝區：運算元為 64 位元時，結果與運算元改為 uint64，指標維持 32 位元元素。
x64arm_vkd3d_patch("${X64ARM_VKD3D_SPIRV}"
  [=[    val_id = spirv_compiler_emit_load_src_with_type(compiler, &src[1], VKD3DSP_WRITEMASK_0, data_type);

    if (instruction->flags & VKD3DARF_VOLATILE)]=]
  [=[    if (resource->reg.type != VSIR_REGISTER_GROUPSHAREDMEM && !data_type_is_64_bit(data_type)
            && data_type_is_64_bit(src[1].reg.data_type)
            && spirv_compiler_use_storage_buffer(compiler, &resource_symbol->info.resource))
    {
        /* x64arm: the pointer stays on the 32-bit element; SPIRV-Cross emits device atomic_ulong. */
        data_type = VSIR_DATA_U64;
        type_id = spirv_get_type_id(compiler, data_type, 1);
    }
    if (data_type_is_64_bit(data_type))
        vkd3d_spirv_enable_capability(builder, SpvCapabilityInt64Atomics);
    val_id = spirv_compiler_emit_load_src_with_type(compiler, &src[1], VKD3DSP_WRITEMASK_0, data_type);

    if (instruction->flags & VKD3DARF_VOLATILE)]=])

# DXIL 全域旗標：AtomicInt64OnTypedResource（第 27 位）與 AtomicInt64OnDescriptorHeapResource（第 32 位）
# 只宣告著色器用到 64 位元原子；實際指令由上方逐條轉換。
x64arm_vkd3d_patch("${X64ARM_VKD3D_SPIRV}"
  [=[    if (flags & ignored_flags)
    {
        TRACE("Ignoring global flags %#"PRIx64".\n", flags & ignored_flags);]=]
  [=[    if (flags & (VKD3DSGF_ENABLE_ATOMIC_INT64_ON_TYPED_RESOURCE | VKD3DSGF_ENABLE_ATOMIC_INT64_ON_DESCRIPTOR_HEAP_RESOURCE))
    {
        /* x64arm: 64-bit atomics are lowered per instruction (cmake/Vkd3dAtomic64.cmake). */
        vkd3d_spirv_enable_capability(&compiler->spirv_builder, SpvCapabilityInt64Atomics);
        flags &= ~(VKD3DSGF_ENABLE_ATOMIC_INT64_ON_TYPED_RESOURCE | VKD3DSGF_ENABLE_ATOMIC_INT64_ON_DESCRIPTOR_HEAP_RESOURCE);
    }

    if (flags & ignored_flags)
    {
        TRACE("Ignoring global flags %#"PRIx64".\n", flags & ignored_flags);]=])
