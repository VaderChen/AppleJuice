# RWByteAddressBuffer.Load 的位址是位元組位移，須輸出 ld_raw；原本一律輸出 ld_uav_typed，位移會被當成元素索引，
# 而且與以 dcl_uav_raw 宣告的資源不符。
x64arm_vkd3d_patch("${vkd3d_shader_SOURCE_DIR}/libs/vkd3d-shader/hlsl_codegen.c"
  [=[    else if (uav)
        opcode = VSIR_OP_LD_UAV_TYPED;
    else if (raw)]=]
  [=[    else if (uav && !raw)
        opcode = VSIR_OP_LD_UAV_TYPED;
    else if (raw)]=])
