# 緩衝原子操作的來源與比較值只取一個分量：著色器以 r0.yyyy 這類重複分量編碼純量時，原本會產生四分量建構式，Metal 拒絕編譯。
x64arm_hlslcc_patch(toMetalInstruction.cpp
  [=[        glsl << TranslateOperand(compare, ui32DataTypeFlag);]=]
  [=[        glsl << TranslateOperand(compare, ui32DataTypeFlag, OPERAND_4_COMPONENT_MASK_X);]=])
x64arm_hlslcc_patch(toMetalInstruction.cpp
  [=[    glsl << TranslateOperand(src, ui32DataTypeFlag);]=]
  [=[    glsl << TranslateOperand(src, ui32DataTypeFlag, OPERAND_4_COMPONENT_MASK_X);]=])
