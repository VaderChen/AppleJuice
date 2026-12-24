# Metal 的 object 函式（SPIR-V TaskEXT）只能回傳 void：與 mesh 相同不建立階段輸入／輸出介面區塊，
# 否則隱含的內建變數（例如點大小）會產生空的 _out 結構並被當成回傳型別，Metal 拒絕編譯。
x64arm_vkd3d_patch("${spirv_cross_SOURCE_DIR}/spirv_msl.cpp"
  [=[	if (is_mesh_shader())
	{
		fixup_implicit_builtin_block_names(get_execution_model());
	}
	else
	{
		stage_out_var_id = add_interface_block(StorageClassOutput);]=]
  [=[	if (is_mesh_shader())
	{
		fixup_implicit_builtin_block_names(get_execution_model());
	}
	else if (get_execution_model() != ExecutionModelTaskEXT)
	{
		stage_out_var_id = add_interface_block(StorageClassOutput);]=])

# WaveGetLaneCount：thread_execution_width 只適用於 kernel，mesh／object 函式要用 threads_per_simdgroup。
x64arm_vkd3d_patch("${spirv_cross_SOURCE_DIR}/spirv_msl.cpp"
  [=[		if (execution.model == ExecutionModelFragment)
		{
			if (!msl_options.supports_msl_version(2, 2))
				SPIRV_CROSS_THROW("threads_per_simdgroup requires Metal 2.2 in fragment shaders.");]=]
  [=[		if (execution.model == ExecutionModelMeshEXT || execution.model == ExecutionModelTaskEXT)
			return "threads_per_simdgroup";
		if (execution.model == ExecutionModelFragment)
		{
			if (!msl_options.supports_msl_version(2, 2))
				SPIRV_CROSS_THROW("threads_per_simdgroup requires Metal 2.2 in fragment shaders.");]=])

# WaveGetLaneIndex 與依賴它的 wave 操作：Metal 的 mesh／object 函式與 kernel 相同，支援 thread_index_in_simdgroup；
# 原本直接拒絕，整條 mesh 管線建立失敗。
x64arm_vkd3d_patch("${spirv_cross_SOURCE_DIR}/spirv_msl.cpp"
  [=[		else if (execution.model == ExecutionModelKernel || execution.model == ExecutionModelGLCompute ||
		         execution.model == ExecutionModelTessellationControl ||]=]
  [=[		else if (execution.model == ExecutionModelKernel || execution.model == ExecutionModelGLCompute ||
		         execution.model == ExecutionModelMeshEXT || execution.model == ExecutionModelTaskEXT ||
		         execution.model == ExecutionModelTessellationControl ||]=])
