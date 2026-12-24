# SV_CullDistance 輸出：Metal 沒有 cull_distance 屬性，SPIRV-Cross 只在輸出結構宣告攤平後的
# gl_CullDistance_N [[user(cullN)]]，陣列本體是入口函式的區域變數（返回前逐項複製到結構）。
# 但內建變數名稱仍比照 ClipDistance（結構內另有 [[clip_distance]] 陣列成員）加上 out. 前綴，
# 產生 out.gl_CullDistance[i] = ... 而編譯失敗；CullDistance 的寫入改指向區域陣列。
x64arm_vkd3d_patch("${spirv_cross_SOURCE_DIR}/spirv_msl.cpp"
  [=[	case BuiltInCullDistance:
	case BuiltInLayer:
		if (is_tesc_shader())
			break;
		if (is_mesh_shader())
			break;]=]
  [=[	case BuiltInCullDistance:
	case BuiltInLayer:
		if (is_tesc_shader())
			break;
		if (is_mesh_shader())
			break;
		if (builtin == BuiltInCullDistance && storage == StorageClassOutput)
			break;]=])

# mesh shader 的獨立（非 gl_PerVertex 區塊）Clip／CullDistance 輸出：逐頂點陣列的每個元素是 float[N]，
# 攤平成 gl_CullDistance_N [[user(cullN)]] 時要再取第 N 個元素；原本只有區塊成員會補索引，
# 獨立變數產生 spvV.gl_CullDistance_0 = gl_CullDistance[spvVI]（把陣列指派給 float）而編譯失敗。
# ClipDistance 另有真正用於裁剪的 [[clip_distance]] 陣列成員，同時寫入。
x64arm_vkd3d_patch("${spirv_cross_SOURCE_DIR}/spirv_msl.cpp"
  [=[			statement("spvV.", to_member_name(type_vert, index), " = ", to_name(orig_var), "[spvVI]", access, ";");
			if (options.vertex.flip_vert_y && builtin == BuiltInPosition)]=]
  [=[			if (orig_type.basetype != SPIRType::Struct && has_member_decoration(type_vert.self, index, DecorationIndex) &&
			    has_decoration(orig_var, DecorationBuiltIn))
			{
				BuiltIn array_builtin = BuiltIn(get_decoration(orig_var, DecorationBuiltIn));
				if (array_builtin == BuiltInClipDistance || array_builtin == BuiltInCullDistance)
				{
					const uint32_t array_index = get_member_decoration(type_vert.self, index, DecorationIndex);
					access = "[" + to_string(array_index) + "]";
					// x64arm: the rasterizer reads the [[clip_distance]] array, not the [[user(clipN)]] copy.
					if (array_builtin == BuiltInClipDistance)
						statement("spvV.", builtin_to_glsl(BuiltInClipDistance, StorageClassOutput), access, " = ",
						          to_name(orig_var), "[spvVI]", access, ";");
				}
			}
			statement("spvV.", to_member_name(type_vert, index), " = ", to_name(orig_var), "[spvVI]", access, ";");
			if (options.vertex.flip_vert_y && builtin == BuiltInPosition)]=]
  [=[			if (orig_type.basetype != SPIRType::Struct && has_member_decoration(type_vert.self, index, DecorationIndex) &&
			    has_decoration(orig_var, DecorationBuiltIn))
			{
				BuiltIn array_builtin = BuiltIn(get_decoration(orig_var, DecorationBuiltIn));
				if (array_builtin == BuiltInClipDistance || array_builtin == BuiltInCullDistance)
					access = "[" + to_string(get_member_decoration(type_vert.self, index, DecorationIndex)) + "]";
			}
			statement("spvV.", to_member_name(type_vert, index), " = ", to_name(orig_var), "[spvVI]", access, ";");
			if (options.vertex.flip_vert_y && builtin == BuiltInPosition)]=])

# mesh shader 的獨立 ClipDistance 輸出是 float[頂點數][N]。輸出結構描述單一頂點，[[clip_distance]] 成員要去掉
# 頂點維度，否則產生 float gl_ClipDistance [[clip_distance]] [256][1] 而編譯失敗，整條 mesh 管線的繪製都不見。
x64arm_vkd3d_patch("${spirv_cross_SOURCE_DIR}/spirv_msl.cpp"
  [=[		ib_type.member_types.push_back(get_variable_data_type_id(var));
		set_member_decoration(ib_type.self, clip_array_mbr_idx, DecorationBuiltIn, BuiltInClipDistance);]=]
  [=[		ib_type.member_types.push_back(meta.strip_array && is_mesh_shader() ? uint32_t(get_variable_data_type(var).parent_type) :
		                                                                     get_variable_data_type_id(var));
		set_member_decoration(ib_type.self, clip_array_mbr_idx, DecorationBuiltIn, BuiltInClipDistance);]=])
