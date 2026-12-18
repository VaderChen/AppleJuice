# 64 位元原子（D3D12 SM 6.6 的 InterlockedMax／InterlockedMin 於 uint64_t 資源）：
# Metal（Apple9）只有 ulong 的 min／max，而且不回傳原值——RG32Uint 紋理以 texture2d<ulong>::atomic_max／atomic_min、
# device 緩衝區以 atomic_max_explicit／atomic_min_explicit((device atomic_ulong*)…)。vkd3d（cmake/Vkd3dAtomic64.cmake）
# 對原始／結構化緩衝區保留 32 位元元素指標、結果型別為 uint64，這裡依結果寬度辨識並重新解讀成 atomic_ulong。
# 有號、加法、交換、比較交換等其餘運算明確拒絕；原值以未宣告的識別字表示，若被使用則 Metal 編譯明確失敗。
x64arm_vkd3d_patch("${spirv_cross_SOURCE_DIR}/spirv_msl.cpp"
  [=[	if (type.width == 64)
		SPIRV_CROSS_THROW("MSL currently does not support 64-bit atomics.");]=]
  [=[	const bool x64arm_atomic64 = type.width == 64 || get<SPIRType>(result_type).width == 64;]=])

x64arm_vkd3d_patch("${spirv_cross_SOURCE_DIR}/spirv_msl.cpp"
  [=[	bool check_discard = opcode != OpAtomicLoad && needs_frag_discard_checks() &&
	                     ptr_type.storage != StorageClassWorkgroup;
]=]
  [=[	bool check_discard = opcode != OpAtomicLoad && needs_frag_discard_checks() &&
	                     ptr_type.storage != StorageClassWorkgroup;

	if (x64arm_atomic64)
	{
		const char *op64 = opcode == OpAtomicUMax ? "max" : opcode == OpAtomicUMin ? "min" : nullptr;
		if (!op64)
			SPIRV_CROSS_THROW("MSL 64-bit atomics only support unsigned min/max.");
		string exp64;
		if (ptr_type.storage == StorageClassImage)
		{
			if (!use_native_image_atomic || !res_type)
				SPIRV_CROSS_THROW("MSL 64-bit image atomics require native texture atomics.");
			auto obj_expression = to_expression(obj);
			auto split_index = obj_expression.find_first_of('@');
			/* 需要重新編譯時，前一輪的運算式是佔位字元，只有最後一輪才有座標。 */
			if (split_index == string::npos && !is_forcing_recompilation())
				SPIRV_CROSS_THROW("MSL 64-bit image atomics require a texel coordinate.");
			auto coord = obj_expression.substr(split_index + 1);
			if (res_type->image.dim != Dim2D)
				SPIRV_CROSS_THROW("MSL 64-bit image atomics only support 2D textures.");
			exp64 = join(obj_expression.substr(0, split_index), ".atomic_", op64, "(");
			if (res_type->image.arrayed)
				exp64 += join(coord, ".xy, ", coord, ".z");
			else
				exp64 += coord;
			exp64 += join(", ", to_unpacked_expression(op1), ")");
		}
		else if (ptr_type.storage == StorageClassStorageBuffer || ptr_type.storage == StorageClassUniform ||
		         ptr_type.storage == StorageClassPhysicalStorageBuffer)
		{
			exp64 = join("atomic_", op64, "_explicit((device atomic_ulong*)&", to_enclosed_expression(obj), ", ",
			             to_unpacked_expression(op1), ", memory_order_relaxed)");
		}
		else
			SPIRV_CROSS_THROW("MSL 64-bit atomics require device buffers or 2D textures.");
		if (check_discard)
			statement("if (!", builtin_to_glsl(BuiltInHelperInvocation, StorageClassInput), ")");
		statement(exp64, ";");
		set<SPIRExpression>(result_id, "spvAtomic64ResultUnavailable", result_type, true);
		flush_all_atomic_capable_variables();
		return;
	}
]=]
  [=[	bool check_discard = opcode != OpAtomicLoad && needs_frag_discard_checks() &&
	                     ptr_type.storage != StorageClassWorkgroup;

	if (x64arm_atomic64)
	{
		const char *op64 = opcode == OpAtomicUMax ? "max" : opcode == OpAtomicUMin ? "min" : nullptr;
		if (!op64)
			SPIRV_CROSS_THROW("MSL 64-bit atomics only support unsigned min/max.");
		string exp64;
		if (ptr_type.storage == StorageClassImage)
		{
			if (!use_native_image_atomic || !res_type)
				SPIRV_CROSS_THROW("MSL 64-bit image atomics require native texture atomics.");
			auto obj_expression = to_expression(obj);
			auto split_index = obj_expression.find_first_of('@');
			if (split_index == string::npos)
				SPIRV_CROSS_THROW("MSL 64-bit image atomics require a texel coordinate.");
			auto coord = obj_expression.substr(split_index + 1);
			if (res_type->image.dim != Dim2D)
				SPIRV_CROSS_THROW("MSL 64-bit image atomics only support 2D textures.");
			exp64 = join(obj_expression.substr(0, split_index), ".atomic_", op64, "(");
			if (res_type->image.arrayed)
				exp64 += join(coord, ".xy, ", coord, ".z");
			else
				exp64 += coord;
			exp64 += join(", ", to_unpacked_expression(op1), ")");
		}
		else if (ptr_type.storage == StorageClassStorageBuffer || ptr_type.storage == StorageClassUniform ||
		         ptr_type.storage == StorageClassPhysicalStorageBuffer)
		{
			exp64 = join("atomic_", op64, "_explicit((device atomic_ulong*)&", to_enclosed_expression(obj), ", ",
			             to_unpacked_expression(op1), ", memory_order_relaxed)");
		}
		else
			SPIRV_CROSS_THROW("MSL 64-bit atomics require device buffers or 2D textures.");
		if (check_discard)
			statement("if (!", builtin_to_glsl(BuiltInHelperInvocation, StorageClassInput), ")");
		statement(exp64, ";");
		set<SPIRExpression>(result_id, "spvAtomic64ResultUnavailable", result_type, true);
		flush_all_atomic_capable_variables();
		return;
	}
]=])
