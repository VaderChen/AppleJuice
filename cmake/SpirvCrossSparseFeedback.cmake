# D3D12 Tiled Resources Tier 2 的殘留回饋（MSL 2.2+）：OpImageSparse* 以 Metal 的 sparse_sample／sparse_read／
# sparse_gather（含 _compare）實作，回傳 sparse_color<T>；SPIR-V 結果結構 {殘留碼, texel} 的殘留碼在所有
# texel 都已駐留時為 0、否則為 1（可直接以位元 OR 合併），OpImageSparseTexelsResident 即 (殘留碼 == 0)。
# 非稀疏紋理一律回報已駐留。深度紋理的純量結果由 sparse_color 的 value() 補成 texel 型別。
# vkd3d 端見 cmake/Vkd3dSparseFeedback.cmake。
x64arm_vkd3d_patch("${spirv_cross_SOURCE_DIR}/spirv_msl.cpp"
  [=[	// Reads == Fetches in Metal
	case OpImageRead:
	{
		// Mark that this shader reads from this image]=]
  [=[	// Reads == Fetches in Metal
	case OpImageRead:
	case OpImageSparseRead: // x64arm: residency feedback, see emit_texture_op.
	{
		// Mark that this shader reads from this image]=])

x64arm_vkd3d_patch("${spirv_cross_SOURCE_DIR}/spirv_msl.cpp"
  [=[		}

		emit_texture_op(instruction, false);
		break;
	}]=]
  [=[		}

		emit_texture_op(instruction, opcode == OpImageSparseRead);
		break;
	}]=])

x64arm_vkd3d_patch("${spirv_cross_SOURCE_DIR}/spirv_msl.cpp"
  [=[		emit_op(rslt_type_id, id, expr, should_forward(img_id));

		break;
	}]=]
  [=[		emit_op(rslt_type_id, id, expr, should_forward(img_id));

		break;
	}

	case OpImageSparseTexelsResident:
	{
		// x64arm: see emit_texture_op; code 0 means every accessed texel was resident.
		uint32_t result_type = ops[0];
		uint32_t id = ops[1];
		emit_op(result_type, id, join("(", to_enclosed_unpacked_expression(ops[2]), " == 0)"), should_forward(ops[2]));
		inherit_expression_dependencies(id, ops[2]);
		break;
	}]=])

x64arm_vkd3d_patch("${spirv_cross_SOURCE_DIR}/spirv_msl.cpp"
  [=[{
	if (sparse)
		SPIRV_CROSS_THROW("Sparse feedback not yet supported in MSL.");

	if (msl_options.use_framebuffer_fetch_subpasses)]=]
  [=[{
	if (sparse)
	{
		// x64arm: sparse residency feedback (D3D12 Tiled Resources Tier 2 status) with Metal's sparse_sample /
		// sparse_read / sparse_gather (MSL 2.2+), which return sparse_color<T> with value() and resident().
		// The SPIR-V result is struct { int code; T texel; }: code is 0 when every accessed texel is resident and 1
		// otherwise, so codes combine with bitwise OR and OpImageSparseTexelsResident is (code == 0).
		// Textures that are not sparse always report resident.
		if (!msl_options.supports_msl_version(2, 2))
			SPIRV_CROSS_THROW("Sparse feedback is only supported in MSL 2.2 and up.");
		auto *ops = stream(i);
		uint32_t result_type_id = ops[0];
		uint32_t id = ops[1];
		auto &return_type = get<SPIRType>(result_type_id);
		if (return_type.basetype != SPIRType::Struct || return_type.member_types.size() != 2)
			SPIRV_CROSS_THROW("Invalid return type for sparse feedback.");
		auto &temps = extra_sub_expressions[id];
		if (temps == 0)
			temps = ir.increase_bound_by(3);
		uint32_t code_id = temps + 0;
		uint32_t texel_id = temps + 1;
		emit_uninitialized_temporary(return_type.member_types[0], code_id);
		emit_uninitialized_temporary(return_type.member_types[1], texel_id);
		SmallVector<uint32_t> inherited_expressions;
		bool forward = false;
		string expr = to_texture_op(i, true, &forward, inherited_expressions);
		string feedback = join("_", temps + 2, "_sparse");
		statement("auto ", feedback, " = ", expr, ";");
		statement(to_expression(code_id), " = ", feedback, ".resident() ? 0 : 1;");
		auto &texel_type = get<SPIRType>(return_type.member_types[1]);
		statement(to_expression(texel_id), " = ", type_to_glsl_constructor(texel_type), "(", feedback, ".value());");
		emit_op(result_type_id, id, join(type_to_glsl(return_type), "{ ", to_expression(code_id), ", ", to_expression(texel_id), " }"), true);
		return;
	}

	if (msl_options.use_framebuffer_fetch_subpasses)]=])

x64arm_vkd3d_patch("${spirv_cross_SOURCE_DIR}/spirv_msl.cpp"
  [=[	}

	// Special-case gather. We have to alter the component being looked up in the swizzle case.
	if (msl_options.swizzle_texture_samples && args.base.is_gather && !is_dynamic_img_sampler &&]=]
  [=[	}

	// x64arm: sparse feedback has no helper-function variants.
	if (args.is_sparse_feedback && (needs_chroma_reconstruction(constexpr_sampler) || args.has_array_offsets ||
	                                (msl_options.swizzle_texture_samples && args.base.is_gather)))
		SPIRV_CROSS_THROW("Sparse feedback is not supported with chroma reconstruction, gather swizzles or offset arrays in MSL.");

	// Special-case gather. We have to alter the component being looked up in the swizzle case.
	if (msl_options.swizzle_texture_samples && args.base.is_gather && !is_dynamic_img_sampler &&]=])

x64arm_vkd3d_patch("${spirv_cross_SOURCE_DIR}/spirv_msl.cpp"
  [=[	{
		fname = to_expression(combined ? combined->image : img) + ".";

		// Texture function and sampler]=]
  [=[	{
		fname = to_expression(combined ? combined->image : img) + ".";

		// x64arm: residency feedback uses Metal's sparse_* texture functions.
		if (args.is_sparse_feedback)
			fname += "sparse_";

		// Texture function and sampler]=])

x64arm_vkd3d_patch("${spirv_cross_SOURCE_DIR}/spirv_glsl.cpp"
  [=[	case OpImageSparseFetch:
	case OpImageRead: // Reads == fetches in Metal (other langs will not get here)
		opt = &ops[4];
		length -= 4;]=]
  [=[	case OpImageSparseFetch:
	case OpImageRead: // Reads == fetches in Metal (other langs will not get here)
	case OpImageSparseRead: // x64arm: sparse reads, likewise only reached from MSL.
		opt = &ops[4];
		length -= 4;]=])

x64arm_vkd3d_patch("${spirv_cross_SOURCE_DIR}/spirv_glsl.cpp"
  [=[			image_is_depth = true;

		if (image_is_depth)
			expr = remap_swizzle(result_type, 1, expr);
	}]=]
  [=[			image_is_depth = true;

		// x64arm: sparse feedback results are structs; the texel is remapped from the sparse_color value instead.
		if (image_is_depth && !sparse)
			expr = remap_swizzle(result_type, 1, expr);
	}]=])

