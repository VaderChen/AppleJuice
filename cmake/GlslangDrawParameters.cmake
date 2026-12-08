# ARB_shader_draw_parameters 可用於 OpenGL 3.1 的頂點 shader。
# 保留 glslang 的擴充檢查和 SPIR-V 內建裝飾，只調整 ARB 變數的最低 GLSL 版本。
set(glslang_builtins "${glslang_SOURCE_DIR}/glslang/MachineIndependent/Initialize.cpp")
x64arm_vkd3d_patch("${glslang_builtins}"
  [=[        if (version >= 440) {
            stageBuiltins[EShLangVertex].append(
                "in int gl_BaseVertexARB;"]=]
  [=[        if (version >= 140) {
            stageBuiltins[EShLangVertex].append(
                "in int gl_BaseVertexARB;"]=])
x64arm_vkd3d_patch("${glslang_builtins}"
  [=[        if (profile != EEsProfile) {
            if (version >= 440) {
                symbolTable.setVariableExtensions("gl_BaseVertexARB",   1, &E_GL_ARB_shader_draw_parameters);]=]
  [=[        if (profile != EEsProfile) {
            if (version >= 140) {
                symbolTable.setVariableExtensions("gl_BaseVertexARB",   1, &E_GL_ARB_shader_draw_parameters);]=])
unset(glslang_builtins)
