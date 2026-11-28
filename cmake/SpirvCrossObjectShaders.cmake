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
