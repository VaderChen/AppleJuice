# SPIR-V 的 OpIAdd／OpISub／OpIMul／OpSNegate 取結果的低位元；MSL 的有號溢位是未定義行為，編譯器會據此刪掉最高位元。
# 有號型別改以同寬度的無號型別計算再轉回，位元結果相同。
set(X64ARM_SPIRV_MSL "${spirv_cross_SOURCE_DIR}/spirv_msl.cpp")
x64arm_vkd3d_patch("${X64ARM_SPIRV_MSL}"
  [=[	switch (opcode)
	{
	case OpLoad:
	{
		uint32_t id = ops[1];
		uint32_t ptr = ops[2];
		if (is_tessellation_shader())]=]
  [=[	switch (opcode)
	{
	case OpIAdd:
	case OpISub:
	case OpIMul:
	{
		auto &wrap_type = get<SPIRType>(ops[0]);
		if (wrap_type.basetype == SPIRType::Int || wrap_type.basetype == SPIRType::Int64)
			emit_binary_op_cast(ops[0], ops[1], ops[2], ops[3], opcode == OpIAdd ? "+" : opcode == OpISub ? "-" : "*",
			                    to_unsigned_basetype(wrap_type.width), false, false);
		else
			CompilerGLSL::emit_instruction(instruction);
		break;
	}
	case OpSNegate:
	{
		auto &wrap_type = get<SPIRType>(ops[0]);
		if (wrap_type.basetype == SPIRType::Int || wrap_type.basetype == SPIRType::Int64)
		{
			auto unsigned_type = wrap_type;
			unsigned_type.basetype = to_unsigned_basetype(wrap_type.width);
			emit_op(ops[0], ops[1],
			        join(type_to_glsl(wrap_type), "(", type_to_glsl(unsigned_type), "(0) - ",
			             type_to_glsl(unsigned_type), "(", to_unpacked_expression(ops[2]), "))"),
			        should_forward(ops[2]));
			inherit_expression_dependencies(ops[1], ops[2]);
		}
		else
			CompilerGLSL::emit_instruction(instruction);
		break;
	}
	case OpLoad:
	{
		uint32_t id = ops[1];
		uint32_t ptr = ops[2];
		if (is_tessellation_shader())]=])
