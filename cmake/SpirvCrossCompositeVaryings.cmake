# 依 GLSL 的陣列元素、矩陣欄順序展開介面，讓各欄沿用同一套 Metal 位址與欄位繫結。
x64arm_vkd3d_patch("${spirv_cross_SOURCE_DIR}/spirv_msl.cpp"
  [=[void CompilerMSL::add_composite_variable_to_interface_block(StorageClass storage, const string &ib_var_ref,]=]
  [=[struct X64ArmCompositeVarying
{
	vector<uint32_t> dimensions;
	uint32_t count;

	template <typename ArraySize>
	X64ArmCompositeVarying(const SPIRType &type, ArraySize array_size) : count(type.columns)
	{
		if (type.columns > 1)
			dimensions.push_back(type.columns);
		for (uint32_t i = 0; i < type.array.size(); ++i)
		{
			const auto extent = array_size(i);
			if (!extent || count > ~0u / extent)
				SPIRV_CROSS_THROW("Invalid composite stage interface dimensions.");
			dimensions.push_back(extent);
			count *= extent;
		}
	}

	string access(uint32_t index) const
	{
		string chain;
		for (auto extent : dimensions)
		{
			chain = join("[", index % extent, "]", chain);
			index /= extent;
		}
		return chain;
	}
};

void CompilerMSL::add_composite_variable_to_interface_block(StorageClass storage, const string &ib_var_ref,]=])

x64arm_vkd3d_patch("${spirv_cross_SOURCE_DIR}/spirv_msl.cpp"
  [=[	uint32_t elem_cnt = 0;

	if (add_component_variable_to_interface_block(storage, ib_var_ref, var, var_type, meta))
		return;

	if (is_matrix(var_type))
	{
		if (is_array(var_type))
			SPIRV_CROSS_THROW("MSL cannot emit arrays-of-matrices in input and output variables.");

		elem_cnt = var_type.columns;
	}
	else if (is_array(var_type))
	{
		if (var_type.array.size() != 1)
			SPIRV_CROSS_THROW("MSL cannot emit arrays-of-arrays in input and output variables.");

		elem_cnt = to_array_size_literal(var_type);
	}]=]
  [=[	if (add_component_variable_to_interface_block(storage, ib_var_ref, var, var_type, meta))
		return;

	const X64ArmCompositeVarying shape(var_type, [&](uint32_t i) { return to_array_size_literal(var_type, i); });
	const auto elem_cnt = shape.count;]=])

x64arm_vkd3d_patch("${spirv_cross_SOURCE_DIR}/spirv_msl.cpp"
  [=[		set_extended_member_decoration(ib_type.self, ib_mbr_idx, SPIRVCrossDecorationInterfaceOrigID, var.self);

		// Only flatten/unflatten IO composites for non-tessellation cases where arrays are not stripped.]=]
  [=[		set_extended_member_decoration(ib_type.self, ib_mbr_idx, SPIRVCrossDecorationInterfaceOrigID, var.self);
		const auto index = shape.access(i);

		// Only flatten/unflatten IO composites for non-tessellation cases where arrays are not stripped.]=])
x64arm_vkd3d_patch("${spirv_cross_SOURCE_DIR}/spirv_msl.cpp"
  [=[statement(to_name(var.self), "[", i, "] = ", ib_var_ref, ".", mbr_name]=]
  [=[statement(to_name(var.self), index, " = ", ib_var_ref, ".", mbr_name]=])
x64arm_vkd3d_patch("${spirv_cross_SOURCE_DIR}/spirv_msl.cpp"
  [=[join(to_name(var.self), "[", i, "]")),]=]
  [=[join(to_name(var.self), index)),]=])
x64arm_vkd3d_patch("${spirv_cross_SOURCE_DIR}/spirv_msl.cpp"
  [=[statement(ib_var_ref, ".", mbr_name, " = ", to_name(var.self), "[", i, "];");]=]
  [=[statement(ib_var_ref, ".", mbr_name, " = ", to_name(var.self), index, ";");]=])

x64arm_vkd3d_patch("${spirv_cross_SOURCE_DIR}/spirv_msl.cpp"
  [=[	bool mbr_is_indexable = false;
	uint32_t elem_cnt = 1;
	if (is_matrix(mbr_type))
	{
		if (is_array(mbr_type))
			SPIRV_CROSS_THROW("MSL cannot emit arrays-of-matrices in input and output variables.");

		mbr_is_indexable = true;
		elem_cnt = mbr_type.columns;
	}
	else if (is_array(mbr_type))
	{
		if (mbr_type.array.size() != 1)
			SPIRV_CROSS_THROW("MSL cannot emit arrays-of-arrays in input and output variables.");

		mbr_is_indexable = true;
		elem_cnt = to_array_size_literal(mbr_type);
	}]=]
  [=[	const X64ArmCompositeVarying shape(mbr_type, [&](uint32_t i) { return to_array_size_literal(mbr_type, i); });
	const auto elem_cnt = shape.count;
	const bool mbr_is_indexable = !shape.dimensions.empty();]=])
x64arm_vkd3d_patch("${spirv_cross_SOURCE_DIR}/spirv_msl.cpp"
  [=[string var_chain = join(var_chain_qual, ".", to_member_name(var_type, mbr_idx), (mbr_is_indexable ? join("[", i, "]") : ""));]=]
  [=[string var_chain = join(var_chain_qual, ".", to_member_name(var_type, mbr_idx), shape.access(i));]=])

x64arm_vkd3d_patch("${spirv_cross_SOURCE_DIR}/spirv_msl.cpp"
  [=[			uint32_t elem_cnt = 1;
			if (is_matrix(var_type))
			{
				if (is_array(var_type))
					SPIRV_CROSS_THROW("MSL cannot emit arrays-of-matrices in input and output variables.");

				elem_cnt = var_type.columns;
			}
			else if (is_array(var_type))
			{
				if (var_type.array.size() != 1)
					SPIRV_CROSS_THROW("MSL cannot emit arrays-of-arrays in input and output variables.");

				elem_cnt = to_array_size_literal(var_type);
			}]=]
  [=[			const X64ArmCompositeVarying shape(var_type, [&](uint32_t i) { return to_array_size_literal(var_type, i); });
			const auto elem_cnt = shape.count;]=])
x64arm_vkd3d_patch("${spirv_cross_SOURCE_DIR}/spirv_msl.cpp"
  [=[						if (elem_cnt > 1)
						{
							mbr_name_qual += join("_", elem_idx);
							var_chain_qual += join("[", elem_idx, "]");]=]
  [=[						if (!shape.dimensions.empty())
						{
							mbr_name_qual += join("_", elem_idx);
							var_chain_qual += shape.access(elem_idx);]=])
