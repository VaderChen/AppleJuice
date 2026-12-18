# SPIR-V NoContraction（HLSL precise、DXIL 非 fast 運算）的輔助函式。
# 上游以 [[clang::optnone]] 包住 fma(l, r, 0)／fma(1, l, r) 避免與相鄰運算融合，但 optnone 同時禁止內嵌，
# 每個乘、加都變成函式呼叫（M4 Pro 離線實測 1200 個相依運算：48.96 ms 對內嵌 3.13 ms，約 15.6 倍）。
# 改為內嵌並以 Metal 的浮點 pragma 關閉融合與重新結合：relaxed 數學模式下仍逐運算捨入（65536 組輸入全部與分開捨入相同、
# 沒有融合），語義與 D3D 的 precise 一致。矩陣版本本身就以 fma 表示，同樣只關閉額外的重新結合。
set(X64ARM_SPIRV_MSL "${spirv_cross_SOURCE_DIR}/spirv_msl.cpp")

x64arm_vkd3d_patch("${X64ARM_SPIRV_MSL}"
  [=[			statement("[[clang::optnone]] T spvFAdd(T l, T r)");
			begin_scope();
			statement("return fma(T(1), l, r);");]=]
  [=[			statement("inline T spvFAdd(T l, T r)");
			begin_scope();
			statement_no_indent("#pragma METAL fp math_mode(safe)");
			statement_no_indent("#pragma METAL fp contract(off)");
			statement("return l + r;");]=])
x64arm_vkd3d_patch("${X64ARM_SPIRV_MSL}"
  [=[			statement("[[clang::optnone]] T spvFSub(T l, T r)");
			begin_scope();
			statement("return fma(T(-1), r, l);");]=]
  [=[			statement("inline T spvFSub(T l, T r)");
			begin_scope();
			statement_no_indent("#pragma METAL fp math_mode(safe)");
			statement_no_indent("#pragma METAL fp contract(off)");
			statement("return l - r;");]=])
x64arm_vkd3d_patch("${X64ARM_SPIRV_MSL}"
  [=[			statement("[[clang::optnone]] T spvFMul(T l, T r)");
			begin_scope();
			statement("return fma(l, r, T(0));");]=]
  [=[			statement("inline T spvFMul(T l, T r)");
			begin_scope();
			statement_no_indent("#pragma METAL fp math_mode(safe)");
			statement_no_indent("#pragma METAL fp contract(off)");
			statement("return l * r;");]=])
x64arm_vkd3d_patch("${X64ARM_SPIRV_MSL}"
  [=[			statement("[[clang::optnone]] vec<T, Cols> spvFMulVectorMatrix(vec<T, Rows> v, matrix<T, Cols, Rows> m)");
			begin_scope();]=]
  [=[			statement("inline vec<T, Cols> spvFMulVectorMatrix(vec<T, Rows> v, matrix<T, Cols, Rows> m)");
			begin_scope();
			statement_no_indent("#pragma METAL fp math_mode(safe)");
			statement_no_indent("#pragma METAL fp contract(off)");]=])
x64arm_vkd3d_patch("${X64ARM_SPIRV_MSL}"
  [=[			statement("[[clang::optnone]] vec<T, Rows> spvFMulMatrixVector(matrix<T, Cols, Rows> m, vec<T, Cols> v)");
			begin_scope();]=]
  [=[			statement("inline vec<T, Rows> spvFMulMatrixVector(matrix<T, Cols, Rows> m, vec<T, Cols> v)");
			begin_scope();
			statement_no_indent("#pragma METAL fp math_mode(safe)");
			statement_no_indent("#pragma METAL fp contract(off)");]=])
x64arm_vkd3d_patch("${X64ARM_SPIRV_MSL}"
  [=[			statement("[[clang::optnone]] matrix<T, RCols, LRows> spvFMulMatrixMatrix(matrix<T, LCols, LRows> l, matrix<T, RCols, RRows> r)");
			begin_scope();]=]
  [=[			statement("inline matrix<T, RCols, LRows> spvFMulMatrixMatrix(matrix<T, LCols, LRows> l, matrix<T, RCols, RRows> r)");
			begin_scope();
			statement_no_indent("#pragma METAL fp math_mode(safe)");
			statement_no_indent("#pragma METAL fp contract(off)");]=])
