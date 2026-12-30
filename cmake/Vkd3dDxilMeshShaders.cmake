# Mesh／Amplification shader（SM 6.5，D3D12 MeshShaderTier 1）：
#   DXIL 前端把 MS／AS（程式型別 13／14）當成帶 x64arm_mesh_kind 的 compute 程式；進入點屬性（tag 9／10）提供 numthreads、
#   頂點與 primitive 上限、輸出拓撲及 payload 大小。頂點輸出沿用 HS 控制點的陣列索引（idx[0]＝頂點），primitive 輸出用
#   patch constant 暫存器（idx[0]＝primitive），EmitIndices 寫入合成的 primitive 索引元素（PrimitiveTriangle／LineIndicesEXT）。
#   payload 與其他群組共享 struct 一律扁平成 dword 陣列：每個純量占一個 dword，GEP 的 struct 欄位與陣列索引換算成 dword 索引；
#   AS 與 MS 由同一份 HLSL struct 編譯，扁平後的位移兩邊一致。
#   SPIR-V 輸出 MeshEXT／TaskEXT（SPV_EXT_mesh_shader）：SetMeshOutputs、EmitMeshTasks、PerPrimitiveEXT 與
#   TaskPayloadWorkgroupEXT，再由 SPIRV-Cross 產生 Metal 的 [[mesh]]／[[object]] 函式。
#   契約參照 DirectX-Specs 的 MeshShader 規格與 DXIL.rst 的運算定義。
set(X64ARM_VKD3D_MESH_DIR "${vkd3d_shader_SOURCE_DIR}/libs/vkd3d-shader")

# ---- vkd3d_shader_private.h／vkd3d_shader.h：程式屬性、payload 旗標、運算與系統語意 ----
x64arm_vkd3d_patch("${X64ARM_VKD3D_MESH_DIR}/vkd3d_shader_private.h"
  [=[    unsigned int input_control_point_count, output_control_point_count;]=]
  [=[    unsigned int input_control_point_count, output_control_point_count;
    /* x64arm: mesh (1) and amplification (2) shaders are compute programs (cmake/Vkd3dDxilMeshShaders.cmake). */
    unsigned int x64arm_mesh_kind, x64arm_mesh_max_vertices, x64arm_mesh_max_primitives;
    unsigned int x64arm_mesh_topology, x64arm_mesh_payload_size;]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_MESH_DIR}/vkd3d_shader_private.h"
  [=[    bool zero_init;
};

struct vsir_program
{]=]
  [=[    bool zero_init;
    /* x64arm: the mesh / amplification payload (TaskPayloadWorkgroupEXT). */
    bool x64arm_payload;
};

struct vsir_program
{]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_MESH_DIR}/vkd3d_shader_private.h"
  [=[    VSIR_OP_XOR,

    VSIR_OP_INVALID,]=]
  [=[    VSIR_OP_XOR,
    VSIR_OP_X64ARM_SET_MESH_OUTPUTS,
    VSIR_OP_X64ARM_EMIT_MESH_TASKS,

    VSIR_OP_INVALID,]=])

x64arm_vkd3d_patch("${vkd3d_shader_SOURCE_DIR}/include/vkd3d_shader.h"
  [=[    VKD3D_SHADER_SV_STENCIL_REF               = 0x45,
]=]
  [=[    VKD3D_SHADER_SV_STENCIL_REF               = 0x45,
    /** x64arm: mesh shader primitive culling (SV_CullPrimitive) and primitive vertex indices. */
    VKD3D_SHADER_SV_X64ARM_CULL_PRIMITIVE     = 0x46,
    VKD3D_SHADER_SV_X64ARM_TRIANGLE_INDICES   = 0x47,
    VKD3D_SHADER_SV_X64ARM_LINE_INDICES       = 0x48,
]=])

# ---- ir.c：運算名稱與分類（兩個 switch 都列舉全部運算） ----
x64arm_vkd3d_patch("${X64ARM_VKD3D_MESH_DIR}/ir.c"
  [=[        [VSIR_OP_XOR                             ] = "xor",]=]
  [=[        [VSIR_OP_XOR                             ] = "xor",
        [VSIR_OP_X64ARM_SET_MESH_OUTPUTS         ] = "x64arm_set_mesh_outputs",
        [VSIR_OP_X64ARM_EMIT_MESH_TASKS          ] = "x64arm_emit_mesh_tasks",]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_MESH_DIR}/ir.c"
  [=[        /* Store instructions always require a trivial writemask. */
        case VSIR_OP_STORE_RAW:]=]
  [=[        case VSIR_OP_X64ARM_SET_MESH_OUTPUTS:
        case VSIR_OP_X64ARM_EMIT_MESH_TASKS:
        /* Store instructions always require a trivial writemask. */
        case VSIR_OP_STORE_RAW:]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_MESH_DIR}/ir.c"
  [=[        case VSIR_OP_SYNC:
        case VSIR_OP_TEXKILL:
            return true;]=]
  [=[        case VSIR_OP_SYNC:
        case VSIR_OP_TEXKILL:
        case VSIR_OP_X64ARM_SET_MESH_OUTPUTS:
        case VSIR_OP_X64ARM_EMIT_MESH_TASKS:
            return true;]=])

# ---- dxil.c：運算編號、語意、解析器欄位 ----
x64arm_vkd3d_patch("${X64ARM_VKD3D_MESH_DIR}/dxil.c"
  [=[    DX_RAW_BUFFER_LOAD              = 139,]=]
  [=[    DX_RAW_BUFFER_LOAD              = 139,
    DX_SET_MESH_OUTPUT_COUNTS       = 168,
    DX_EMIT_INDICES                 = 169,
    DX_GET_MESH_PAYLOAD             = 170,
    DX_STORE_VERTEX_OUTPUT          = 171,
    DX_STORE_PRIMITIVE_OUTPUT       = 172,
    DX_DISPATCH_MESH                = 173,]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_MESH_DIR}/dxil.c"
  [=[    [SEMANTIC_KIND_STENCILREF]           = VKD3D_SHADER_SV_STENCIL_REF,
};]=]
  [=[    [SEMANTIC_KIND_STENCILREF]           = VKD3D_SHADER_SV_STENCIL_REF,
    [SEMANTIC_KIND_CULLPRIMITIVE]        = VKD3D_SHADER_SV_X64ARM_CULL_PRIMITIVE,
};]=])

# 不配置暫存列的 SV_CullPrimitive 與合成的索引元素仍是一般 primitive 輸出（不是專用 I/O 暫存器）。
x64arm_vkd3d_patch("${X64ARM_VKD3D_MESH_DIR}/dxil.c"
  [=[        case VKD3D_SHADER_SV_SAMPLE_INDEX:
            return VSIR_REGISTER_NULL;]=]
  [=[        case VKD3D_SHADER_SV_SAMPLE_INDEX:
        case VKD3D_SHADER_SV_X64ARM_CULL_PRIMITIVE:
        case VKD3D_SHADER_SV_X64ARM_TRIANGLE_INDICES:
        case VKD3D_SHADER_SV_X64ARM_LINE_INDICES:
            return VSIR_REGISTER_NULL;]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_MESH_DIR}/dxil.c"
  [=[    unsigned int tgsm_count;]=]
  [=[    unsigned int tgsm_count;
    /* x64arm: mesh shaders (cmake/Vkd3dDxilMeshShaders.cmake): synthesized GEP index values,
     * the payload TGSM id + 1 and the primitive index element id + 1. */
    struct x64arm_mesh_value *x64arm_mesh_values;
    unsigned int x64arm_mesh_payload, x64arm_mesh_index_element;]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_MESH_DIR}/dxil.c"
  [=[static void sm6_parser_cleanup(struct sm6_parser *sm6)
{
    dxil_cleanup_fixups(sm6);]=]
  [=[static void sm6_parser_cleanup(struct sm6_parser *sm6)
{
    while (sm6->x64arm_mesh_values)
    {
        struct x64arm_mesh_value *next = sm6->x64arm_mesh_values->next;

        vkd3d_free(sm6->x64arm_mesh_values);
        sm6->x64arm_mesh_values = next;
    }
    dxil_cleanup_fixups(sm6);]=])

# ---- dxil.c：程式型別 ----
x64arm_vkd3d_patch("${X64ARM_VKD3D_MESH_DIR}/dxil.c"
  [=[    if ((version.type = version_token >> 16) >= VKD3D_SHADER_TYPE_COUNT)]=]
  [=[    /* x64arm: mesh (13) and amplification (14) shaders are compute programs with mesh properties. */
    if ((version.type = version_token >> 16) == 13 || version.type == 14)
        version.type = VKD3D_SHADER_TYPE_COMPUTE;
    else if (version.type >= VKD3D_SHADER_TYPE_COUNT)]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_MESH_DIR}/dxil.c"
  [=[    sm6->ptr = &sm6->start[1];
    sm6->bitpos = 2;
    sm6->program = program;]=]
  [=[    sm6->ptr = &sm6->start[1];
    sm6->bitpos = 2;
    sm6->program = program;
    program->x64arm_mesh_kind = (version_token >> 16) == 13 ? 1 : (version_token >> 16) == 14 ? 2 : 0;]=])

# ---- dxil.c：扁平群組共享記憶體的共用輔助（常數 GEP 之前） ----
x64arm_vkd3d_patch("${X64ARM_VKD3D_MESH_DIR}/dxil.c"
  [=[static enum vkd3d_result sm6_parser_init_constexpr_gep(struct sm6_parser *sm6, const struct dxil_record *record,
        struct sm6_value *dst)
{]=]
  [=[/* x64arm: flattened groupshared aggregates (cmake/Vkd3dDxilMeshShaders.cmake). Every scalar takes one dword,
 * matching the promoted 32-bit model used for minimum precision types. */
struct x64arm_mesh_value
{
    struct x64arm_mesh_value *next;
    struct sm6_value value;
};

static unsigned int x64arm_flat_dwords(const struct sm6_type *type)
{
    unsigned int i, size, total;

    switch (type->class)
    {
        case TYPE_CLASS_INTEGER:
        case TYPE_CLASS_FLOAT:
            return type->u.width <= 32 ? 1 : 0;

        case TYPE_CLASS_ARRAY:
        case TYPE_CLASS_VECTOR:
            if (!(size = x64arm_flat_dwords(type->u.array.elem_type)) || type->u.array.count > 65536)
                return 0;
            return size * type->u.array.count;

        case TYPE_CLASS_STRUCT:
            for (i = 0, total = 0; i < type->u.struc->elem_count; ++i)
            {
                if (!(size = x64arm_flat_dwords(type->u.struc->elem_types[i])))
                    return 0;
                total += size;
            }
            return total;

        default:
            return 0;
    }
}

static const struct sm6_type *x64arm_i32_type(struct sm6_parser *sm6)
{
    size_t i;

    for (i = 0; i < sm6->type_count; ++i)
    {
        if (sm6->types[i].class == TYPE_CLASS_INTEGER && sm6->types[i].u.width == 32)
            return &sm6->types[i];
    }
    return NULL;
}

static struct sm6_value *x64arm_mesh_new_value(struct sm6_parser *sm6)
{
    struct x64arm_mesh_value *node;

    if (!(node = vkd3d_calloc(1, sizeof(*node))))
    {
        vkd3d_shader_parser_error(&sm6->p, VKD3D_SHADER_ERROR_DXIL_OUT_OF_MEMORY,
                "Out of memory allocating a GEP index value.");
        return NULL;
    }
    node->next = sm6->x64arm_mesh_values;
    sm6->x64arm_mesh_values = node;
    return &node->value;
}

static struct sm6_value *x64arm_flat_constant(struct sm6_parser *sm6, unsigned int value)
{
    const struct sm6_type *type;
    struct sm6_value *dst;

    if (!(type = x64arm_i32_type(sm6)) || !(dst = x64arm_mesh_new_value(sm6)))
        return NULL;
    dst->type = type;
    dst->value_type = VALUE_TYPE_CONSTANT;
    dst->u.constant.immconst.immconst_u32[0] = value;
    return dst;
}

static const struct sm6_index *x64arm_flat_index(const struct sm6_value *value)
{
    return value->value_type == VALUE_TYPE_IDXTEMP ? &value->u.idxtemp.index : &value->u.groupsharedmem.index;
}

/* A GEP into a flattened aggregate, or a chained GEP into dword-strided groupshared or temporary memory. */
static bool x64arm_flat_gep_applies(const struct sm6_value *value)
{
    const struct sm6_type *pointee;

    if (value->value_type != VALUE_TYPE_IDXTEMP
            && (value->value_type != VALUE_TYPE_GROUPSHAREDMEM || value->structure_stride != 4))
        return false;
    if (!sm6_type_is_pointer(value->type))
        return false;
    if (x64arm_flat_index(value)->index)
        return true;
    pointee = value->type->u.pointer.type;
    return !sm6_type_is_array(pointee) || !sm6_type_is_scalar(pointee->u.array.elem_type);
}

/* Advances one GEP index over the current type. Struct members need constant indices. */
static bool x64arm_flat_step(struct sm6_parser *sm6, const struct sm6_type **type, bool first,
        const struct sm6_value *index, unsigned int *stride, unsigned int *constant)
{
    const struct sm6_type *current = *type;
    unsigned int member, k;

    *stride = 0;
    if (first)
    {
        *stride = x64arm_flat_dwords(current);
        return *stride != 0;
    }
    if (current->class == TYPE_CLASS_STRUCT)
    {
        if (!sm6_value_is_constant(index) || (member = sm6_value_get_constant_uint(index, sm6)) >= current->u.struc->elem_count)
            return false;
        for (k = 0; k < member; ++k)
            *constant += x64arm_flat_dwords(current->u.struc->elem_types[k]);
        *type = current->u.struc->elem_types[member];
        return true;
    }
    if (current->class != TYPE_CLASS_ARRAY && current->class != TYPE_CLASS_VECTOR)
        return false;
    *type = current->u.array.elem_type;
    *stride = x64arm_flat_dwords(*type);
    return *stride != 0;
}

static enum vkd3d_result x64arm_flat_constexpr_gep(struct sm6_parser *sm6, const struct dxil_record *record,
        struct sm6_value **operands, unsigned int count, struct sm6_value *dst)
{
    const struct sm6_value *base = operands[0], *index = x64arm_flat_index(base)->index;
    const struct sm6_type *type = base->type->u.pointer.type;
    unsigned int constant = 0, stride, k;
    struct sm6_index *dst_index;

    if (index && !sm6_value_is_constant(index))
    {
        vkd3d_shader_parser_error(&sm6->p, VKD3D_SHADER_ERROR_DXIL_INVALID_OPERAND,
                "A constexpr GEP on a dynamically indexed pointer is not supported.");
        return VKD3D_ERROR_INVALID_SHADER;
    }
    if (index)
        constant = sm6_value_get_constant_uint(index, sm6);
    for (k = 1; k < count; ++k)
    {
        if (!sm6_value_is_constant(operands[k]) || !sm6_type_is_integer(operands[k]->type)
                || !x64arm_flat_step(sm6, &type, k == 1, operands[k], &stride, &constant))
        {
            vkd3d_shader_parser_error(&sm6->p, VKD3D_SHADER_ERROR_DXIL_INVALID_OPERAND,
                    "Invalid constexpr GEP index %u into a groupshared aggregate.", k);
            return VKD3D_ERROR_INVALID_SHADER;
        }
        constant += stride * sm6_value_get_constant_uint(operands[k], sm6);
    }

    *dst = *base;
    if (!(dst->type = sm6_type_get_pointer_to_type(type, base->type->u.pointer.addr_space, sm6)))
    {
        vkd3d_shader_parser_error(&sm6->p, VKD3D_SHADER_ERROR_DXIL_INVALID_MODULE,
                "Module does not define a pointer type for a constexpr GEP result.");
        return VKD3D_ERROR_INVALID_SHADER;
    }
    dst_index = sm6_get_value_index(sm6, dst);
    if (!(dst_index->index = x64arm_flat_constant(sm6, constant)))
        return VKD3D_ERROR_OUT_OF_MEMORY;
    dst_index->is_in_bounds = record->code == CST_CODE_CE_INBOUNDS_GEP;
    return VKD3D_OK;
}

static enum vkd3d_result sm6_parser_init_constexpr_gep(struct sm6_parser *sm6, const struct dxil_record *record,
        struct sm6_value *dst)
{]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_MESH_DIR}/dxil.c"
  [=[    struct sm6_value *operands[3];
    unsigned int i, j, offset;
    struct sm6_index *index;
    uint64_t value;

    i = 0;
    pointee_type = (record->operand_count & 1) ? sm6_parser_get_type(sm6, record->operands[i++]) : NULL;

    if (!dxil_record_validate_operand_count(record, i + 6, i + 6, sm6))
        return VKD3D_ERROR_INVALID_SHADER;]=]
  [=[    struct sm6_value *operands[8];
    unsigned int i, j, offset;
    struct sm6_index *index;
    uint64_t value;

    i = 0;
    pointee_type = (record->operand_count & 1) ? sm6_parser_get_type(sm6, record->operands[i++]) : NULL;

    /* x64arm: GEPs into flattened groupshared aggregates take longer index lists (x64arm_flat_constexpr_gep). */
    if (!dxil_record_validate_operand_count(record, i + 6, i + 16, sm6))
        return VKD3D_ERROR_INVALID_SHADER;]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_MESH_DIR}/dxil.c"
  [=[    *dst = *operands[0];
    index = sm6_get_value_index(sm6, dst);]=]
  [=[    if (x64arm_flat_gep_applies(operands[0]))
        return x64arm_flat_constexpr_gep(sm6, record, operands, j, dst);
    if (j != 3)
    {
        vkd3d_shader_parser_error(&sm6->p, VKD3D_SHADER_ERROR_DXIL_INVALID_OPERAND,
                "Multi-dimensional addressing in constexpr GEPs is not supported.");
        return VKD3D_ERROR_INVALID_SHADER;
    }

    *dst = *operands[0];
    index = sm6_get_value_index(sm6, dst);]=])

# ---- dxil.c：群組共享 struct／struct 陣列扁平成 dword 陣列 ----
x64arm_vkd3d_patch("${X64ARM_VKD3D_MESH_DIR}/dxil.c"
  [=[    struct sm6_value *dst;
    bool is_constant;

    if (!dxil_record_validate_operand_min_count(record, 6, sm6))
        return false;

    if (!(type = sm6_parser_get_type(sm6, record->operands[0])))
        return false;
    if (sm6_type_is_array(type))
    {]=]
  [=[    struct sm6_value *dst;
    bool is_constant, x64arm_flat = false;

    if (!dxil_record_validate_operand_min_count(record, 6, sm6))
        return false;

    if (!(type = sm6_parser_get_type(sm6, record->operands[0])))
        return false;
    /* x64arm: resource declarations keep their symbol in modules which are not stripped, as external constants or
     * structs without an initialiser. Resources are accessed through handles, so any use of the value is still an error. */
    if ((record->operands[1] & GLOBALVAR_FLAG_EXPLICIT_TYPE)
            && (record->operands[1] >> GLOBALVAR_ADDRESS_SPACE_SHIFT) == ADDRESS_SPACE_DEFAULT
            && ((record->operands[1] & GLOBALVAR_FLAG_IS_CONSTANT) || !x64arm_flat_dwords(type) || sm6_type_is_struct(type))
            && !record->operands[2] && record->operands[3] == LINKAGE_EXTERNAL)
    {
        dst = sm6_parser_get_current_value(sm6);
        if (!(dst->type = sm6_type_get_pointer_to_type(type, record->operands[1] >> GLOBALVAR_ADDRESS_SPACE_SHIFT, sm6)))
            dst->type = type;
        dst->value_type = VALUE_TYPE_UNDEFINED;
        ++sm6->value_count;
        return true;
    }
    if ((sm6_type_is_array(type) && !sm6_type_is_scalar(type->u.array.elem_type)) || sm6_type_is_struct(type))
    {
        /* x64arm: aggregates are flattened into dwords; only groupshared memory accepts them (see below). */
        count = x64arm_flat_dwords(type);
        scalar_type = x64arm_i32_type(sm6);
        if (!count || !scalar_type)
        {
            vkd3d_shader_parser_error(&sm6->p, VKD3D_SHADER_ERROR_DXIL_NOT_IMPLEMENTED,
                    "Global aggregate variables of type class %u are not supported.", type->class);
            return false;
        }
        x64arm_flat = true;
    }
    else if (sm6_type_is_array(type))
    {]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_MESH_DIR}/dxil.c"
  [=[    if (address_space == ADDRESS_SPACE_DEFAULT)
    {
        if (is_constant)
            sm6_parser_declare_icb(sm6, scalar_type, count, alignment, init, dst);]=]
  [=[    if (x64arm_flat && address_space != ADDRESS_SPACE_GROUPSHARED)
    {
        vkd3d_shader_parser_error(&sm6->p, VKD3D_SHADER_ERROR_DXIL_NOT_IMPLEMENTED,
                "Aggregate global variables with address space %"PRIu64" are not supported.", address_space);
        return false;
    }

    if (address_space == ADDRESS_SPACE_DEFAULT)
    {
        if (is_constant)
            sm6_parser_declare_icb(sm6, scalar_type, count, alignment, init, dst);]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_MESH_DIR}/dxil.c"
  [=[        if (count == 1)
            sm6_parser_declare_tgsm_raw(sm6, scalar_type, alignment, init, dst);]=]
  [=[        if (count == 1 && !x64arm_flat)
            sm6_parser_declare_tgsm_raw(sm6, scalar_type, alignment, init, dst);]=])

# ---- dxil.c：mesh 簽章（頂點輸出與 primitive 輸出都以元素索引為第一維） ----
x64arm_vkd3d_patch("${X64ARM_VKD3D_MESH_DIR}/dxil.c"
  [=[    is_control_point = false;
    if (!is_patch_constant)
    {]=]
  [=[    is_control_point = !is_input && sm6->program->x64arm_mesh_kind == 1;
    if (!is_patch_constant)
    {]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_MESH_DIR}/dxil.c"
  [=[            if (reg_type == VSIR_REGISTER_OUTPUT)
            {
                if (!(param->reg.idx[count].rel_addr = vsir_program_create_outpointid_param(sm6->program)))]=]
  [=[            if (reg_type == VSIR_REGISTER_OUTPUT && !sm6->program->x64arm_mesh_kind)
            {
                if (!(param->reg.idx[count].rel_addr = vsir_program_create_outpointid_param(sm6->program)))]=])

# ---- dxil.c：進入點屬性、payload 宣告與合成的 primitive 索引元素 ----
x64arm_vkd3d_patch("${X64ARM_VKD3D_MESH_DIR}/dxil.c"
  [=[static enum vkd3d_result sm6_parser_signatures_init(struct sm6_parser *sm6, const struct sm6_metadata_value *m,]=]
  [=[static enum vkd3d_result sm6_parser_emit_thread_group(struct sm6_parser *sm6, const struct sm6_metadata_value *m);

/* x64arm: the payload is a flattened dword array of groupshared memory flagged for TaskPayloadWorkgroupEXT. */
static struct vsir_tgsm *x64arm_mesh_declare_payload(struct sm6_parser *sm6, unsigned int dword_count)
{
    struct vkd3d_shader_instruction *ins;
    struct vsir_tgsm *t;
    unsigned int id;

    if (!(ins = sm6_parser_add_instruction(sm6, VSIR_OP_DCL_TGSM_STRUCTURED)))
        return NULL;
    id = sm6->tgsm_count++;
    dst_param_init(&ins->declaration.tgsm_structured.reg);
    vsir_operand_init(&ins->declaration.tgsm_structured.reg.reg, VSIR_REGISTER_GROUPSHAREDMEM, VSIR_DATA_U32, 2);
    ins->declaration.tgsm_structured.reg.reg.idx[0].offset = id;
    ins->declaration.tgsm_structured.reg.reg.idx[1].offset = 0;
    ins->declaration.tgsm_structured.alignment = 4;
    ins->declaration.tgsm_structured.byte_stride = 4;
    ins->declaration.tgsm_structured.structure_count = dword_count;
    if (!(t = vsir_program_add_tgsm(sm6->program, id, dword_count * 4, 4)))
    {
        vkd3d_shader_parser_error(&sm6->p, VKD3D_SHADER_ERROR_DXIL_OUT_OF_MEMORY, "Failed to add the payload TGSM.");
        return NULL;
    }
    t->alignment = 4;
    t->x64arm_payload = true;
    sm6->x64arm_mesh_payload = id + 1;
    return t;
}

/* Mesh: !{numthreads, max vertices, max primitives, topology, payload bytes}; amplification: !{numthreads, payload bytes}. */
static enum vkd3d_result x64arm_mesh_properties_init(struct sm6_parser *sm6, unsigned int tag,
        const struct sm6_metadata_value *m)
{
    struct vsir_program *program = sm6->program;
    unsigned int values[4] = {0}, count, k;
    const struct sm6_metadata_node *node;
    enum vkd3d_result ret;

    if (program->x64arm_mesh_kind != (tag == SHADER_PROPERTIES_MESH ? 1u : 2u)
            || !m || !sm6_metadata_value_is_node(m) || !m->u.node->operand_count)
    {
        vkd3d_shader_parser_error(&sm6->p, VKD3D_SHADER_ERROR_DXIL_INVALID_PROPERTIES,
                "Invalid mesh / amplification shader properties.");
        return VKD3D_ERROR_INVALID_SHADER;
    }
    node = m->u.node;
    if ((ret = sm6_parser_emit_thread_group(sm6, node->operands[0])) < 0)
        return ret;
    count = tag == SHADER_PROPERTIES_MESH ? 4 : 1;
    for (k = 0; k < count; ++k)
    {
        if (k + 1 >= node->operand_count || !sm6_metadata_get_uint_value(sm6, node->operands[k + 1], &values[k]))
        {
            vkd3d_shader_parser_error(&sm6->p, VKD3D_SHADER_ERROR_DXIL_INVALID_PROPERTIES,
                    "Mesh shader property %u is not an integer.", k + 1);
            return VKD3D_ERROR_INVALID_SHADER;
        }
    }
    if (tag == SHADER_PROPERTIES_MESH)
    {
        program->x64arm_mesh_max_vertices = values[0];
        program->x64arm_mesh_max_primitives = values[1];
        program->x64arm_mesh_topology = values[2];
        program->x64arm_mesh_payload_size = values[3];
        if (values[0] > 256 || values[1] > 256 || (values[2] != 1 && values[2] != 2))
        {
            vkd3d_shader_parser_error(&sm6->p, VKD3D_SHADER_ERROR_DXIL_INVALID_PROPERTIES,
                    "Invalid mesh output limits %u / %u or topology %u.", values[0], values[1], values[2]);
            return VKD3D_ERROR_INVALID_SHADER;
        }
    }
    else
    {
        program->x64arm_mesh_payload_size = values[0];
    }
    if (program->x64arm_mesh_payload_size > 16384)
    {
        vkd3d_shader_parser_error(&sm6->p, VKD3D_SHADER_ERROR_DXIL_INVALID_PROPERTIES,
                "Mesh payload size %u is invalid.", program->x64arm_mesh_payload_size);
        return VKD3D_ERROR_INVALID_SHADER;
    }
    /* The mesh shader reads the payload written by the amplification shader. */
    if (tag == SHADER_PROPERTIES_MESH && program->x64arm_mesh_payload_size
            && !x64arm_mesh_declare_payload(sm6, (program->x64arm_mesh_payload_size + 3) / 4))
        return VKD3D_ERROR_OUT_OF_MEMORY;
    return VKD3D_OK;
}

/* EmitIndices writes this synthesized primitive output (PrimitiveTriangleIndicesEXT / PrimitiveLineIndicesEXT). */
static enum vkd3d_result x64arm_mesh_add_index_element(struct sm6_parser *sm6)
{
    struct vsir_signature *s = &sm6->program->patch_constant_signature;
    bool lines = sm6->program->x64arm_mesh_topology == 1;
    struct vsir_signature_element *elements, *e;

    if (!(elements = vkd3d_realloc(s->elements, (s->element_count + 1) * sizeof(*elements))))
        return VKD3D_ERROR_OUT_OF_MEMORY;
    s->elements = elements;
    e = &elements[s->element_count];
    memset(e, 0, sizeof(*e));
    if (!(e->semantic_name = vkd3d_strdup("X64ARM_PRIMITIVE_INDICES")))
        return VKD3D_ERROR_OUT_OF_MEMORY;
    e->sort_index = s->element_count;
    e->sysval_semantic = lines ? VKD3D_SHADER_SV_X64ARM_LINE_INDICES : VKD3D_SHADER_SV_X64ARM_TRIANGLE_INDICES;
    e->component_type = VKD3D_SHADER_COMPONENT_UINT;
    e->register_index = UINT_MAX;
    e->register_count = 1;
    e->mask = e->used_mask = lines ? 0x3 : 0x7;
    e->interpolation_mode = VKD3DSIM_CONSTANT;
    e->target_location = vsir_signature_next_location(s);
    sm6->x64arm_mesh_index_element = ++s->element_count;
    return VKD3D_OK;
}

static enum vkd3d_result sm6_parser_signatures_init(struct sm6_parser *sm6, const struct sm6_metadata_value *m,]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_MESH_DIR}/dxil.c"
  [=[    if ((ret = sm6_parser_init_input_signature(sm6, &program->input_signature)) < 0)
        return ret;]=]
  [=[    if (program->x64arm_mesh_kind == 1 && (ret = x64arm_mesh_add_index_element(sm6)) < 0)
        return ret;

    if ((ret = sm6_parser_init_input_signature(sm6, &program->input_signature)) < 0)
        return ret;]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_MESH_DIR}/dxil.c"
  [=[                case SHADER_PROPERTIES_FLAGS:
                    sm6_parser_emit_global_flags(sm6, node->operands[i + 1]);]=]
  [=[                case SHADER_PROPERTIES_MESH:
                case SHADER_PROPERTIES_AMPLIFICATION:
                    if ((ret = x64arm_mesh_properties_init(sm6, tag, node->operands[i + 1])) < 0)
                        return ret;
                    break;
                case SHADER_PROPERTIES_FLAGS:
                    sm6_parser_emit_global_flags(sm6, node->operands[i + 1]);]=])

# ---- dxil.c：GEP（執行期） ----
x64arm_vkd3d_patch("${X64ARM_VKD3D_MESH_DIR}/dxil.c"
  [=[    *dst = *src;
    index = sm6_get_value_index(dxil, dst);

    if (!index)
        return;

    if (index->index)
    {
        vkd3d_shader_parser_error(&dxil->p, VKD3D_SHADER_ERROR_DXIL_INVALID_OPERAND,
                "A GEP instruction on the result of a previous GEP is unsupported.");
        return;
    }]=]
  [=[    if (x64arm_flat_gep_applies(src))
    {
        x64arm_flat_gep(dxil, state, record, src, operand_idx, dst);
        return;
    }

    *dst = *src;
    index = sm6_get_value_index(dxil, dst);

    if (!index)
        return;

    if (index->index)
    {
        vkd3d_shader_parser_error(&dxil->p, VKD3D_SHADER_ERROR_DXIL_INVALID_OPERAND,
                "A GEP instruction on the result of a previous GEP is unsupported.");
        return;
    }]=])

# ---- dxil.c：mesh 運算與執行期 GEP 的實作（運算表之前，沿用 Vkd3dDxilSm6Ops 的 x64arm_emit 輔助） ----
x64arm_vkd3d_patch("${X64ARM_VKD3D_MESH_DIR}/dxil.c"
  [=[static const struct sm6_dx_opcode_info sm6_dx_op_table[] =
{]=]
  [=[/* x64arm: dword offset of a GEP into flattened groupshared memory; dynamic indices emit IMUL_LOW / IADD. */
static void x64arm_flat_gep(struct sm6_parser *dxil, struct function_emission_state *state,
        const struct dxil_record *record, const struct sm6_value *src, unsigned int operand_idx, struct sm6_value *dst)
{
    const struct sm6_value *base = x64arm_flat_index(src)->index, *elem_value, *offset_value = NULL;
    const struct sm6_type *type = src->type->u.pointer.type;
    struct vsir_src_operand offset, term, srcs[2];
    unsigned int constant = 0, stride, id, offset_id = UINT_MAX;
    const struct sm6_value *index_value;
    struct sm6_value *ssa_value;
    struct sm6_index *dst_index;
    bool dynamic = false, first = true;

    if (base && sm6_value_is_constant(base))
        constant = sm6_value_get_constant_uint(base, dxil);
    else if (base && !sm6_value_is_undef(base))
    {
        offset = x64arm_src_value(dxil, base, 0);
        offset_value = base;
        dynamic = true;
    }

    while (operand_idx < record->operand_count)
    {
        if (!(elem_value = sm6_parser_get_value_by_ref(dxil, record, NULL, &operand_idx)))
            return;
        if (!x64arm_flat_step(dxil, &type, first, elem_value, &stride, &constant))
        {
            vkd3d_shader_parser_error(&dxil->p, VKD3D_SHADER_ERROR_DXIL_INVALID_OPERAND,
                    "Invalid GEP index into groupshared memory.");
            return;
        }
        first = false;
        if (!stride)
            continue;
        if (sm6_value_is_constant(elem_value))
        {
            constant += stride * sm6_value_get_constant_uint(elem_value, dxil);
            continue;
        }
        term = x64arm_src_value(dxil, elem_value, 0);
        id = UINT_MAX;
        if (stride != 1)
        {
            srcs[0] = term;
            srcs[1] = x64arm_src_u32(stride, VSIR_DATA_U32);
            if ((id = x64arm_emit(dxil, state, VSIR_OP_IMUL_LOW, VSIR_DATA_U32, 1, srcs, 2)) == UINT_MAX)
                return;
            term = x64arm_src_ssa(id, VSIR_DATA_U32);
        }
        if (dynamic)
        {
            srcs[0] = offset;
            srcs[1] = term;
            if ((offset_id = x64arm_emit(dxil, state, VSIR_OP_IADD, VSIR_DATA_U32, 1, srcs, 2)) == UINT_MAX)
                return;
            offset = x64arm_src_ssa(offset_id, VSIR_DATA_U32);
            offset_value = NULL;
        }
        else
        {
            offset = term;
            offset_id = id;
            offset_value = id == UINT_MAX ? elem_value : NULL;
        }
        dynamic = true;
    }

    if (dynamic && constant)
    {
        srcs[0] = offset;
        srcs[1] = x64arm_src_u32(constant, VSIR_DATA_U32);
        if ((offset_id = x64arm_emit(dxil, state, VSIR_OP_IADD, VSIR_DATA_U32, 1, srcs, 2)) == UINT_MAX)
            return;
        offset_value = NULL;
    }

    if (!dynamic)
    {
        index_value = x64arm_flat_constant(dxil, constant);
    }
    else if (offset_value)
    {
        index_value = offset_value;
    }
    else
    {
        if (!(ssa_value = x64arm_mesh_new_value(dxil)))
            return;
        ssa_value->type = x64arm_i32_type(dxil);
        ssa_value->value_type = VALUE_TYPE_SSA;
        ssa_value->u.ssa.id = offset_id;
        index_value = ssa_value;
    }
    if (!index_value)
        return;

    *dst = *src;
    if (!(dst->type = sm6_type_get_pointer_to_type(type, src->type->u.pointer.addr_space, dxil)))
    {
        vkd3d_shader_parser_error(&dxil->p, VKD3D_SHADER_ERROR_DXIL_INVALID_MODULE,
                "Module does not define a pointer type for a GEP instruction.");
        return;
    }
    dst_index = sm6_get_value_index(dxil, dst);
    dst_index->index = index_value;
    dst_index->is_in_bounds = record->operands[0];
}

static bool x64arm_mesh_require(struct sm6_parser *dxil, unsigned int kind, const char *name)
{
    if (dxil->program->x64arm_mesh_kind == kind)
        return true;
    vkd3d_shader_parser_error(&dxil->p, VKD3D_SHADER_ERROR_DXIL_INVALID_OPERAND,
            "%s is only valid in a %s shader.", name, kind == 1 ? "mesh" : "amplification");
    return false;
}

/* One component store into a vertex / primitive output element: idx[0] selects the vertex or primitive. */
static void x64arm_mesh_store(struct sm6_parser *dxil, struct function_emission_state *state,
        const struct vsir_dst_operand *template, const struct vsir_signature_element *e, const struct sm6_value *row,
        unsigned int column, const struct sm6_value *element_index, const struct sm6_value *value)
{
    struct vkd3d_shader_instruction *ins;
    struct vsir_src_operand *src_param;
    struct vsir_dst_operand *dst_param;

    if (!(ins = sm6_parser_add_function_instruction(dxil, state)))
        return;
    vsir_instruction_init(ins, &dxil->p.location, VSIR_OP_MOV);
    if (!(dst_param = instruction_dst_params_alloc(ins, 1, dxil)))
    {
        vkd3d_shader_instruction_make_nop(ins);
        return;
    }
    dst_param_init_scalar(dst_param, column);
    if (!dxil_copy_template_operand(dxil, &dst_param->reg, &template->reg))
    {
        vkd3d_shader_instruction_make_nop(ins);
        return;
    }
    /* CullPrimitiveEXT is a bool built-in; the signature records bool I/O as uint. */
    if (e->sysval_semantic == VKD3D_SHADER_SV_X64ARM_CULL_PRIMITIVE)
        dst_param->reg.data_type = VSIR_DATA_BOOL;
    /* Aggregate outputs are dereferenced as [idx[1]][idx[0]] when they have three indices, and the vertex or
     * primitive is the outer SPIR-V dimension: multi-row elements take the row in idx[0]. */
    if (e->register_count > 1)
    {
        register_index_address_init(&dst_param->reg.idx[0], row, dxil);
        register_index_address_init(&dst_param->reg.idx[1], element_index, dxil);
    }
    else
    {
        register_index_address_init(&dst_param->reg.idx[0], element_index, dxil);
    }
    if (!(src_param = instruction_src_params_alloc(ins, 1, dxil)))
    {
        vkd3d_shader_instruction_make_nop(ins);
        return;
    }
    src_param_init_from_value(src_param, value, 0, dxil);
}

static void sm6_parser_emit_dx_store_mesh_output(struct sm6_parser *dxil, enum dx_intrinsic_opcode op,
        const struct sm6_value **operands, struct function_emission_state *state)
{
    bool primitive = op == DX_STORE_PRIMITIVE_OUTPUT;
    struct vsir_program *program = dxil->program;
    const struct vsir_signature_element *e;
    const struct vsir_signature *signature;
    unsigned int row_index, column_index;

    if (!x64arm_mesh_require(dxil, 1, primitive ? "StorePrimitiveOutput" : "StoreVertexOutput"))
        return;
    signature = primitive ? &program->patch_constant_signature : &program->output_signature;
    row_index = sm6_value_get_constant_uint(operands[0], dxil);
    column_index = sm6_value_get_constant_uint(operands[2], dxil);
    if (row_index >= signature->element_count || (primitive && dxil->x64arm_mesh_index_element == row_index + 1))
    {
        vkd3d_shader_parser_error(&dxil->p, VKD3D_SHADER_ERROR_DXIL_INVALID_OPERAND,
                "Invalid mesh output row index %u.", row_index);
        return;
    }
    e = &signature->elements[row_index];
    column_index += vsir_write_mask_get_component_idx(e->mask);
    if (column_index >= VKD3D_VEC4_SIZE || !sm6_value_is_register(operands[3]))
    {
        vkd3d_shader_parser_error(&dxil->p, VKD3D_SHADER_ERROR_DXIL_INVALID_OPERAND,
                "Invalid mesh output column %u or value.", column_index);
        return;
    }
    x64arm_mesh_store(dxil, state, primitive ? &dxil->patch_constant_params[row_index] : &dxil->output_params[row_index],
            e, operands[1], column_index, operands[4], operands[3]);
}

static void sm6_parser_emit_dx_emit_indices(struct sm6_parser *dxil, enum dx_intrinsic_opcode op,
        const struct sm6_value **operands, struct function_emission_state *state)
{
    const struct vsir_signature *signature = &dxil->program->patch_constant_signature;
    unsigned int element, i, count;

    if (!x64arm_mesh_require(dxil, 1, "EmitIndices"))
        return;
    if (!dxil->x64arm_mesh_index_element)
    {
        vkd3d_shader_parser_error(&dxil->p, VKD3D_SHADER_ERROR_DXIL_INVALID_OPERAND, "Mesh primitive indices are not declared.");
        return;
    }
    element = dxil->x64arm_mesh_index_element - 1;
    count = dxil->program->x64arm_mesh_topology == 1 ? 2 : 3;
    for (i = 0; i < count; ++i)
        x64arm_mesh_store(dxil, state, &dxil->patch_constant_params[element], &signature->elements[element],
                NULL, i, operands[0], operands[1 + i]);
}

static void sm6_parser_emit_dx_set_mesh_output_counts(struct sm6_parser *dxil, enum dx_intrinsic_opcode op,
        const struct sm6_value **operands, struct function_emission_state *state)
{
    struct vkd3d_shader_instruction *ins;
    struct vsir_src_operand *src;

    if (!x64arm_mesh_require(dxil, 1, "SetMeshOutputCounts") || !(ins = sm6_parser_add_function_instruction(dxil, state)))
        return;
    vsir_instruction_init(ins, &dxil->p.location, VSIR_OP_X64ARM_SET_MESH_OUTPUTS);
    if (!(src = instruction_src_params_alloc(ins, 2, dxil)))
    {
        vkd3d_shader_instruction_make_nop(ins);
        return;
    }
    src_param_init_from_value(&src[0], operands[0], 0, dxil);
    src_param_init_from_value(&src[1], operands[1], 0, dxil);
}

static void sm6_parser_emit_dx_get_mesh_payload(struct sm6_parser *dxil, enum dx_intrinsic_opcode op,
        const struct sm6_value **operands, struct function_emission_state *state)
{
    struct sm6_value *dst = sm6_parser_get_current_value(dxil);
    unsigned int dwords, i;

    if (!x64arm_mesh_require(dxil, 1, "GetMeshPayload"))
        return;
    if (!dxil->x64arm_mesh_payload || !sm6_type_is_pointer(dst->type))
    {
        vkd3d_shader_parser_error(&dxil->p, VKD3D_SHADER_ERROR_DXIL_INVALID_OPERAND, "The mesh shader has no payload.");
        return;
    }
    /* The flattened layout of the payload type sizes the payload, as in the amplification shader. */
    dwords = x64arm_flat_dwords(dst->type->u.pointer.type);
    for (i = 0; i < dxil->program->tgsm_count; ++i)
    {
        struct vsir_tgsm *t = &dxil->program->tgsms[i];

        if (t->id == dxil->x64arm_mesh_payload - 1 && t->byte_count < dwords * 4u)
            t->byte_count = dwords * 4u;
    }
    dst->value_type = VALUE_TYPE_GROUPSHAREDMEM;
    dst->u.groupsharedmem.id = dxil->x64arm_mesh_payload - 1;
    dst->u.groupsharedmem.index.index = NULL;
    dst->u.groupsharedmem.index.is_in_bounds = true;
    dst->structure_stride = 4;
}

static void sm6_parser_emit_dx_dispatch_mesh(struct sm6_parser *dxil, enum dx_intrinsic_opcode op,
        const struct sm6_value **operands, struct function_emission_state *state)
{
    const struct sm6_value *payload = operands[3];
    struct vkd3d_shader_instruction *ins;
    struct vsir_src_operand *src;
    unsigned int i;

    if (!x64arm_mesh_require(dxil, 2, "DispatchMesh"))
        return;
    if (payload->value_type == VALUE_TYPE_GROUPSHAREDMEM && !payload->u.groupsharedmem.index.index)
    {
        for (i = 0; i < dxil->program->tgsm_count; ++i)
        {
            struct vsir_tgsm *t = &dxil->program->tgsms[i];

            if (t->id == payload->u.groupsharedmem.id)
            {
                t->x64arm_payload = true;
                t->zero_init = false;
            }
        }
    }
    else if (!sm6_value_is_undef(payload))
    {
        vkd3d_shader_parser_error(&dxil->p, VKD3D_SHADER_ERROR_DXIL_INVALID_OPERAND,
                "The DispatchMesh payload is not a groupshared variable.");
        return;
    }
    if (!(ins = sm6_parser_add_function_instruction(dxil, state)))
        return;
    vsir_instruction_init(ins, &dxil->p.location, VSIR_OP_X64ARM_EMIT_MESH_TASKS);
    if (!(src = instruction_src_params_alloc(ins, 3, dxil)))
    {
        vkd3d_shader_instruction_make_nop(ins);
        return;
    }
    for (i = 0; i < 3; ++i)
        src_param_init_from_value(&src[i], operands[i], 0, dxil);
}

static const struct sm6_dx_opcode_info sm6_dx_op_table[] =
{]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_MESH_DIR}/dxil.c"
  [=[    [DX_IS_HELPER_LANE                ] = {"1", "",     sm6_parser_emit_dx_is_helper_lane},]=]
  [=[    [DX_IS_HELPER_LANE                ] = {"1", "",     sm6_parser_emit_dx_is_helper_lane},
    [DX_SET_MESH_OUTPUT_COUNTS        ] = {"v", "ii",   sm6_parser_emit_dx_set_mesh_output_counts},
    [DX_EMIT_INDICES                  ] = {"v", "iiii", sm6_parser_emit_dx_emit_indices},
    [DX_GET_MESH_PAYLOAD              ] = {"o", "",     sm6_parser_emit_dx_get_mesh_payload},
    [DX_STORE_VERTEX_OUTPUT           ] = {"v", "ii8oi", sm6_parser_emit_dx_store_mesh_output},
    [DX_STORE_PRIMITIVE_OUTPUT        ] = {"v", "ii8oi", sm6_parser_emit_dx_store_mesh_output},
    [DX_DISPATCH_MESH                 ] = {"v", "iiio", sm6_parser_emit_dx_dispatch_mesh},]=])

# ---- spirv.c：執行模型、能力、執行模式 ----
set(X64ARM_VKD3D_MESH_SPIRV "${X64ARM_VKD3D_MESH_DIR}/spirv.c")
x64arm_vkd3d_patch("${X64ARM_VKD3D_MESH_SPIRV}"
  [=[        case SpvExecutionModelGeometry:
            vkd3d_spirv_enable_capability(builder, SpvCapabilityGeometry);
            break;]=]
  [=[        case SpvExecutionModelGeometry:
            vkd3d_spirv_enable_capability(builder, SpvCapabilityGeometry);
            break;
        case SpvExecutionModelMeshEXT:
        case SpvExecutionModelTaskEXT:
            vkd3d_spirv_enable_capability(builder, SpvCapabilityShader);
            vkd3d_spirv_enable_capability(builder, SpvCapabilityMeshShadingEXT);
            break;]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_MESH_SPIRV}"
  [=[    if (vkd3d_spirv_capability_is_enabled(builder, SpvCapabilityShaderViewportIndexLayerEXT))
        vkd3d_spirv_build_op_extension(&stream, "SPV_EXT_shader_viewport_index_layer");]=]
  [=[    if (vkd3d_spirv_capability_is_enabled(builder, SpvCapabilityShaderViewportIndexLayerEXT))
        vkd3d_spirv_build_op_extension(&stream, "SPV_EXT_shader_viewport_index_layer");
    if (vkd3d_spirv_capability_is_enabled(builder, SpvCapabilityMeshShadingEXT))
        vkd3d_spirv_build_op_extension(&stream, "SPV_EXT_mesh_shader");]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_MESH_SPIRV}"
  [=[        case VKD3D_SHADER_TYPE_COMPUTE:
            vkd3d_spirv_set_execution_model(builder, SpvExecutionModelGLCompute);
            break;]=]
  [=[        case VKD3D_SHADER_TYPE_COMPUTE:
            /* x64arm: mesh / amplification shaders (cmake/Vkd3dDxilMeshShaders.cmake). */
            vkd3d_spirv_set_execution_model(builder, compiler->program->x64arm_mesh_kind == 1 ? SpvExecutionModelMeshEXT
                    : compiler->program->x64arm_mesh_kind == 2 ? SpvExecutionModelTaskEXT : SpvExecutionModelGLCompute);
            break;]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_MESH_SPIRV}"
  [=[        case VKD3D_SHADER_TYPE_COMPUTE:
            spirv_compiler_emit_thread_group_size(compiler, &program->thread_group_size);
            break;]=]
  [=[        case VKD3D_SHADER_TYPE_COMPUTE:
            spirv_compiler_emit_thread_group_size(compiler, &program->thread_group_size);
            if (program->x64arm_mesh_kind == 1)
            {
                spirv_compiler_emit_execution_mode1(compiler, SpvExecutionModeOutputVertices,
                        program->x64arm_mesh_max_vertices);
                spirv_compiler_emit_execution_mode1(compiler, SpvExecutionModeOutputPrimitivesEXT,
                        program->x64arm_mesh_max_primitives);
                spirv_compiler_emit_execution_mode(compiler, program->x64arm_mesh_topology == 1
                        ? SpvExecutionModeOutputLinesEXT : SpvExecutionModeOutputTrianglesEXT, NULL, 0);
            }
            break;]=])

# ---- spirv.c：頂點與 primitive 輸出（陣列、PerPrimitiveEXT、內建變數） ----
x64arm_vkd3d_patch("${X64ARM_VKD3D_MESH_SPIRV}"
  [=[    {VKD3D_SHADER_SV_PRIMITIVE_ID,              {VSIR_DATA_I32,  1, SpvBuiltInPrimitiveId}},]=]
  [=[    {VKD3D_SHADER_SV_PRIMITIVE_ID,              {VSIR_DATA_I32,  1, SpvBuiltInPrimitiveId}},
    {VKD3D_SHADER_SV_X64ARM_CULL_PRIMITIVE,     {VSIR_DATA_BOOL, 1, SpvBuiltInCullPrimitiveEXT}},
    {VKD3D_SHADER_SV_X64ARM_TRIANGLE_INDICES,   {VSIR_DATA_U32,  3, SpvBuiltInPrimitiveTriangleIndicesEXT}},
    {VKD3D_SHADER_SV_X64ARM_LINE_INDICES,       {VSIR_DATA_U32,  2, SpvBuiltInPrimitiveLineIndicesEXT}},]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_MESH_SPIRV}"
  [=[    array_sizes[0] = signature_element->register_count;
    array_sizes[1] = (reg_type == VSIR_REGISTER_PATCHCONST ? 0 : compiler->output_control_point_count);]=]
  [=[    array_sizes[0] = signature_element->register_count;
    array_sizes[1] = (reg_type == VSIR_REGISTER_PATCHCONST ? 0 : compiler->output_control_point_count);
    /* x64arm: mesh shader vertex and primitive outputs are arrays over vertices and primitives. */
    if (compiler->program->x64arm_mesh_kind == 1)
        array_sizes[1] = is_patch_constant ? compiler->program->x64arm_mesh_max_primitives
                : compiler->program->x64arm_mesh_max_vertices;]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_MESH_SPIRV}"
  [=[    if (is_patch_constant)
        vkd3d_spirv_build_op_decorate(builder, id, SpvDecorationPatch, NULL, 0);

    spirv_compiler_decorate_xfb_output(compiler, id, output_component_count, signature_element);]=]
  [=[    if (is_patch_constant && compiler->program->x64arm_mesh_kind == 1)
    {
        if (sysval != VKD3D_SHADER_SV_X64ARM_TRIANGLE_INDICES && sysval != VKD3D_SHADER_SV_X64ARM_LINE_INDICES)
            vkd3d_spirv_build_op_decorate(builder, id, SpvDecorationPerPrimitiveEXT, NULL, 0);
    }
    else if (is_patch_constant)
        vkd3d_spirv_build_op_decorate(builder, id, SpvDecorationPatch, NULL, 0);

    spirv_compiler_decorate_xfb_output(compiler, id, output_component_count, signature_element);]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_MESH_SPIRV}"
  [=[        if (compiler->shader_type == VKD3D_SHADER_TYPE_HULL)
            spirv_compiler_emit_output(compiler, VSIR_REGISTER_PATCHCONST, i);]=]
  [=[        if (compiler->shader_type == VKD3D_SHADER_TYPE_HULL || compiler->program->x64arm_mesh_kind == 1)
            spirv_compiler_emit_output(compiler, VSIR_REGISTER_PATCHCONST, i);]=])

# ---- spirv.c：payload 與兩個 mesh 運算 ----
x64arm_vkd3d_patch("${X64ARM_VKD3D_MESH_SPIRV}"
  [=[    const SpvStorageClass storage_class = SpvStorageClassWorkgroup;
    struct vkd3d_symbol reg_symbol;
    struct vsir_operand reg;

    if (t->zero_init && !compiler->compile_info.feature_zero_init_tgsm)]=]
  [=[    /* x64arm: the mesh / amplification payload lives in TaskPayloadWorkgroupEXT and is never zero-initialised. */
    const SpvStorageClass storage_class = t->x64arm_payload ? SpvStorageClassTaskPayloadWorkgroupEXT : SpvStorageClassWorkgroup;
    struct vkd3d_symbol reg_symbol;
    struct vsir_operand reg;

    if (t->zero_init && !t->x64arm_payload && !compiler->compile_info.feature_zero_init_tgsm)]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_MESH_SPIRV}"
  [=[    init_id = t->zero_init ? vkd3d_spirv_get_op_constant_null(builder, array_type_id) : 0;]=]
  [=[    init_id = t->zero_init && !t->x64arm_payload ? vkd3d_spirv_get_op_constant_null(builder, array_type_id) : 0;]=])

# SetMeshOutputCounts 超出宣告上限（D3D12 未定義）：2026-11-30 起由「夾到上限」改為整個放棄該 meshlet（兩個數量都設為 0），
# 資料池讀到無效內容的 meshlet 不再畫出一整批無效的頂點／圖元。既有依賴快取裡的舊版先就地升級，下方的插入修補才會判定已套用。
file(READ "${X64ARM_VKD3D_MESH_SPIRV}" x64arm_mesh_spirv_source)
set(x64arm_mesh_clamp_block [=[        /* Counts above the declared maxima are undefined in D3D12; the Metal copy-out loops index the
         * threadgroup output arrays with them, so clamp to the declared limits. */
        uint32_t type_id = spirv_get_type_id(compiler, VSIR_DATA_U32, 1);

        for (i = 0; i < 2; ++i)
        {
            if (instruction->src[i].reg.data_type != VSIR_DATA_U32)
                ids[i] = vkd3d_spirv_build_op_bitcast(builder, type_id, ids[i]);
            ids[i] = vkd3d_spirv_build_op_glsl_std450_umin(builder, type_id, ids[i], spirv_compiler_get_constant_uint(compiler,
                    i ? program->x64arm_mesh_max_primitives : program->x64arm_mesh_max_vertices));
        }
        vkd3d_spirv_build_op2(&builder->function_stream, SpvOpSetMeshOutputsEXT, ids[0], ids[1]);]=])
string(FIND "${x64arm_mesh_spirv_source}" "${x64arm_mesh_clamp_block}" x64arm_mesh_clamp_found)
if(NOT x64arm_mesh_clamp_found EQUAL -1)
  string(REPLACE "${x64arm_mesh_clamp_block}" [=[        /* Counts above the declared maxima are undefined in D3D12; the Metal copy-out loops index the
         * threadgroup output arrays with them. A meshlet that asks for more than the declared limits is
         * dropped as a whole (both counts become zero) instead of emitting a clamped, invalid batch. */
        uint32_t type_id = spirv_get_type_id(compiler, VSIR_DATA_U32, 1);
        uint32_t bool_id = vkd3d_spirv_get_op_type_bool(builder), valid_id = 0;

        for (i = 0; i < 2; ++i)
        {
            uint32_t within_id;

            if (instruction->src[i].reg.data_type != VSIR_DATA_U32)
                ids[i] = vkd3d_spirv_build_op_bitcast(builder, type_id, ids[i]);
            within_id = vkd3d_spirv_build_op_tr2(builder, &builder->function_stream, SpvOpULessThanEqual, bool_id, ids[i],
                    spirv_compiler_get_constant_uint(compiler,
                    i ? program->x64arm_mesh_max_primitives : program->x64arm_mesh_max_vertices));
            valid_id = valid_id ? vkd3d_spirv_build_op_tr2(builder, &builder->function_stream, SpvOpLogicalAnd,
                    bool_id, valid_id, within_id) : within_id;
        }
        for (i = 0; i < 2; ++i)
            ids[i] = vkd3d_spirv_build_op_select(builder, type_id, valid_id, ids[i],
                    spirv_compiler_get_constant_uint(compiler, 0));
        vkd3d_spirv_build_op2(&builder->function_stream, SpvOpSetMeshOutputsEXT, ids[0], ids[1]);]=] x64arm_mesh_spirv_source "${x64arm_mesh_spirv_source}")
  file(WRITE "${X64ARM_VKD3D_MESH_SPIRV}" "${x64arm_mesh_spirv_source}")
endif()

x64arm_vkd3d_patch("${X64ARM_VKD3D_MESH_SPIRV}"
  [=[static void spirv_compiler_handle_instruction(struct spirv_compiler *compiler,]=]
  [=[/* x64arm: SetMeshOutputCounts and DispatchMesh (SPV_EXT_mesh_shader, cmake/Vkd3dDxilMeshShaders.cmake). */
static void x64arm_spirv_emit_mesh(struct spirv_compiler *compiler, const struct vkd3d_shader_instruction *instruction)
{
    struct vkd3d_spirv_builder *builder = &compiler->spirv_builder;
    const struct vsir_program *program = compiler->program;
    uint32_t ids[3] = {0}, payload_id = 0;
    struct vkd3d_symbol reg_symbol;
    struct rb_entry *entry;
    struct vsir_operand reg;
    unsigned int i;

    for (i = 0; i < instruction->src_count && i < 3; ++i)
        ids[i] = spirv_compiler_emit_load_src(compiler, &instruction->src[i], VKD3DSP_WRITEMASK_0);
    if (instruction->opcode == VSIR_OP_X64ARM_SET_MESH_OUTPUTS)
    {
        /* Counts above the declared maxima are undefined in D3D12; the Metal copy-out loops index the
         * threadgroup output arrays with them. A meshlet that asks for more than the declared limits is
         * dropped as a whole (both counts become zero) instead of emitting a clamped, invalid batch. */
        uint32_t type_id = spirv_get_type_id(compiler, VSIR_DATA_U32, 1);
        uint32_t bool_id = vkd3d_spirv_get_op_type_bool(builder), valid_id = 0;

        for (i = 0; i < 2; ++i)
        {
            uint32_t within_id;

            if (instruction->src[i].reg.data_type != VSIR_DATA_U32)
                ids[i] = vkd3d_spirv_build_op_bitcast(builder, type_id, ids[i]);
            within_id = vkd3d_spirv_build_op_tr2(builder, &builder->function_stream, SpvOpULessThanEqual, bool_id, ids[i],
                    spirv_compiler_get_constant_uint(compiler,
                    i ? program->x64arm_mesh_max_primitives : program->x64arm_mesh_max_vertices));
            valid_id = valid_id ? vkd3d_spirv_build_op_tr2(builder, &builder->function_stream, SpvOpLogicalAnd,
                    bool_id, valid_id, within_id) : within_id;
        }
        for (i = 0; i < 2; ++i)
            ids[i] = vkd3d_spirv_build_op_select(builder, type_id, valid_id, ids[i],
                    spirv_compiler_get_constant_uint(compiler, 0));
        vkd3d_spirv_build_op2(&builder->function_stream, SpvOpSetMeshOutputsEXT, ids[0], ids[1]);
        return;
    }
    for (i = 0; i < program->tgsm_count; ++i)
    {
        if (!program->tgsms[i].x64arm_payload)
            continue;
        vsir_operand_init(&reg, VSIR_REGISTER_GROUPSHAREDMEM, VSIR_DATA_U32, 1);
        reg.idx[0].offset = program->tgsms[i].id;
        vkd3d_symbol_make_register(&reg_symbol, &reg);
        if ((entry = rb_get(&compiler->symbol_table, &reg_symbol)))
            payload_id = RB_ENTRY_VALUE(entry, struct vkd3d_symbol, entry)->id;
    }
    if (payload_id)
        vkd3d_spirv_build_op3v(&builder->function_stream, SpvOpEmitMeshTasksEXT, ids[0], ids[1], ids[2], &payload_id, 1);
    else
        vkd3d_spirv_build_op3(&builder->function_stream, SpvOpEmitMeshTasksEXT, ids[0], ids[1], ids[2]);
    /* OpEmitMeshTasksEXT terminates its block; whatever follows is unreachable. */
    vkd3d_spirv_build_op_label(builder, vkd3d_spirv_alloc_id(builder));
}

static void spirv_compiler_handle_instruction(struct spirv_compiler *compiler,]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_MESH_SPIRV}"
  [=[        case VSIR_OP_SYNC:
            spirv_compiler_emit_sync(compiler, instruction);
            break;]=]
  [=[        case VSIR_OP_SYNC:
            spirv_compiler_emit_sync(compiler, instruction);
            break;
        case VSIR_OP_X64ARM_SET_MESH_OUTPUTS:
        case VSIR_OP_X64ARM_EMIT_MESH_TASKS:
            x64arm_spirv_emit_mesh(compiler, instruction);
            break;]=])

# SPIRV-Cross 的 mesh／object 代理入口以 Metal 要求的 uint 型別把群組／執行緒 ID 傳給原本的主函式；
# vkd3d 的這些內建變數是 int，參數型別不符而無法編譯。mesh／task 改宣告為 uint（讀取時 vkd3d 依暫存器型別轉型）。
x64arm_vkd3d_patch("${X64ARM_VKD3D_MESH_SPIRV}"
  [=[static const struct vkd3d_symbol *spirv_compiler_emit_io_register(struct spirv_compiler *compiler,]=]
  [=[static const struct vkd3d_spirv_builtin x64arm_mesh_unsigned_builtins[] =
{
    {VSIR_DATA_U32, 3, SpvBuiltInGlobalInvocationId},
    {VSIR_DATA_U32, 3, SpvBuiltInLocalInvocationId},
    {VSIR_DATA_U32, 1, SpvBuiltInLocalInvocationIndex},
    {VSIR_DATA_U32, 3, SpvBuiltInWorkgroupId},
};

static const struct vkd3d_spirv_builtin *x64arm_mesh_builtin(const struct spirv_compiler *compiler,
        const struct vkd3d_spirv_builtin *builtin)
{
    unsigned int i;

    if (!compiler->program->x64arm_mesh_kind || builtin->data_type != VSIR_DATA_I32)
        return builtin;
    for (i = 0; i < ARRAY_SIZE(x64arm_mesh_unsigned_builtins); ++i)
    {
        if (x64arm_mesh_unsigned_builtins[i].spirv_builtin == builtin->spirv_builtin)
            return &x64arm_mesh_unsigned_builtins[i];
    }
    return builtin;
}

static const struct vkd3d_symbol *spirv_compiler_emit_io_register(struct spirv_compiler *compiler,]=])

x64arm_vkd3d_patch("${X64ARM_VKD3D_MESH_SPIRV}"
  [=[        FIXME("Unhandled register %#x.\n", reg->type);
        return NULL;
    }

    /* vPrim may be declared in multiple hull shader phases. */]=]
  [=[        FIXME("Unhandled register %#x.\n", reg->type);
        return NULL;
    }
    builtin = x64arm_mesh_builtin(compiler, builtin);

    /* vPrim may be declared in multiple hull shader phases. */]=])

# ---- dxil.c：函式內的結構與巢狀陣列變數 ----
# 傳給 DispatchMesh 的區域變數直接使用整組共用的 payload；其餘攤平成可索引的暫存陣列。
x64arm_vkd3d_patch("${X64ARM_VKD3D_MESH_DIR}/dxil.c"
  [=[static void sm6_parser_emit_alloca(struct sm6_parser *sm6, struct function_emission_state *state)
{
]=]
  [=[/* x64arm: the scalar type of a flattened aggregate when every member has the same type, or else i32. */
static const struct sm6_type *x64arm_flat_scalar(struct sm6_parser *sm6, const struct sm6_type *type)
{
    const struct sm6_type *scalar, *next;
    unsigned int i;

    while (type->class == TYPE_CLASS_ARRAY || type->class == TYPE_CLASS_VECTOR)
        type = type->u.array.elem_type;
    if (type->class != TYPE_CLASS_STRUCT)
        return type;
    for (i = 0, scalar = NULL; i < type->u.struc->elem_count; ++i, scalar = next)
    {
        next = x64arm_flat_scalar(sm6, type->u.struc->elem_types[i]);
        if (scalar && next != scalar)
            return x64arm_i32_type(sm6);
    }
    return scalar;
}

/* x64arm: a local variable passed to DispatchMesh(). Every thread of the group stores its own part of the payload,
 * so the variable has to be the group's payload memory itself. */
static bool x64arm_is_payload_alloca(struct sm6_parser *sm6, const struct sm6_type *type)
{
    const struct sm6_type *function;
    size_t i;

    if (sm6->program->x64arm_mesh_kind != 2 || sm6->x64arm_mesh_payload || !sm6_type_is_struct(type))
        return false;
    for (i = 0; i < sm6->value_count; ++i)
    {
        const struct sm6_value *value = &sm6->values[i];

        if (value->value_type != VALUE_TYPE_FUNCTION || !value->u.function.name
                || strncmp(value->u.function.name, "dx.op.dispatchMesh.", strlen("dx.op.dispatchMesh.")))
            continue;
        function = value->type;
        if (sm6_type_is_pointer(function))
            function = function->u.pointer.type;
        if (function->class != TYPE_CLASS_FUNCTION || !function->u.function->param_count)
            continue;
        function = function->u.function->param_types[function->u.function->param_count - 1];
        if (sm6_type_is_pointer(function) && function->u.pointer.type == type
                && function->u.pointer.addr_space == ADDRESS_SPACE_DEFAULT)
            return true;
    }
    return false;
}

static struct vsir_tgsm *x64arm_mesh_declare_payload(struct sm6_parser *sm6, unsigned int dword_count);

static void sm6_parser_emit_alloca(struct sm6_parser *sm6, struct function_emission_state *state)
{
    unsigned int x64arm_count = 0;
]=])
x64arm_vkd3d_patch("${X64ARM_VKD3D_MESH_DIR}/dxil.c"
  [=[    if (packed_operands)
        WARN("Ignoring flags %#"PRIx64".\n", packed_operands);

    if (!(ins = sm6_parser_add_function_instruction(sm6, state)))]=]
  [=[    if (packed_operands)
        WARN("Ignoring flags %#"PRIx64".\n", packed_operands);

    if (x64arm_count && x64arm_is_payload_alloca(sm6, type[0]))
    {
        if (!x64arm_mesh_declare_payload(sm6, x64arm_count))
            return;
        dst->value_type = VALUE_TYPE_GROUPSHAREDMEM;
        dst->u.groupsharedmem.id = sm6->x64arm_mesh_payload - 1;
        dst->u.groupsharedmem.index.index = NULL;
        dst->u.groupsharedmem.index.is_in_bounds = true;
        dst->structure_stride = 4;
        return;
    }

    if (!(ins = sm6_parser_add_function_instruction(sm6, state)))]=])
