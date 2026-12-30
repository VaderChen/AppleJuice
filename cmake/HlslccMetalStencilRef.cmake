# 像素著色器的 oStencilRef（SV_StencilRef）：獨立的純量 uint 輸出，對應 Metal 的 [[ stencil ]]。
x64arm_hlslcc_patch(internal_includes/tokens.h
  [=[    OPERAND_TYPE_CYCLE_COUNTER = 40, // Cycle counter
]=]
  [=[    OPERAND_TYPE_CYCLE_COUNTER = 40, // Cycle counter
    OPERAND_TYPE_OUTPUT_STENCIL_REF = 41, // 像素著色器輸出的模板參考值（純量）
]=])
x64arm_hlslcc_patch(toMetalDeclaration.cpp
  [=[void ToMetal::DeclareOutput(const Declaration *psDecl)
{
    Shader* psShader = psContext->psShader;
]=]
  [=[void ToMetal::DeclareOutput(const Declaration *psDecl)
{
    Shader* psShader = psContext->psShader;
    if (psDecl->asOperands[0].eType == OPERAND_TYPE_OUTPUT_STENCIL_REF)
    {
        auto& members = m_StructDefinitions[GetOutputStructName()].m_Members;
        for (const auto& member : members)
            if (member.first == "mtl_StencilRef") return;
        members.push_back(std::make_pair("mtl_StencilRef", "uint mtl_StencilRef [[ stencil ]]"));
        return;
    }
]=])
x64arm_hlslcc_patch(toMetalOperand.cpp
  [=[        case OPERAND_TYPE_OUTPUT_COVERAGE_MASK:
        {]=]
  [=[        case OPERAND_TYPE_OUTPUT_STENCIL_REF:
        {
            oss << "output.mtl_StencilRef";
            *pui32IgnoreSwizzle = 1;
            break;
        }
        case OPERAND_TYPE_OUTPUT_COVERAGE_MASK:
        {]=])
x64arm_hlslcc_patch(Operand.cpp
  [=[        case OPERAND_TYPE_OUTPUT_COVERAGE_MASK:
        {]=]
  [=[        case OPERAND_TYPE_OUTPUT_STENCIL_REF:
            return SVT_UINT;
        case OPERAND_TYPE_OUTPUT_COVERAGE_MASK:
        {]=])
# oStencilRef 與 oMask 都是一個分量的暫存器：分量數與遮罩比照 oDepth，算式才不會展開成四個分量再寫入純量。
x64arm_hlslcc_patch(Operand.cpp
  [=[        case OPERAND_TYPE_OUTPUT_DEPTH:
        {
            // Translate numComponents into bitmask]=]
  [=[        case OPERAND_TYPE_OUTPUT_DEPTH:
        case OPERAND_TYPE_OUTPUT_COVERAGE_MASK:
        case OPERAND_TYPE_OUTPUT_STENCIL_REF:
        {
            // Translate numComponents into bitmask]=])
x64arm_hlslcc_patch(decode.cpp
  [=[psOperand->eType == OPERAND_TYPE_OUTPUT_DEPTH_LESS_EQUAL || psOperand->eType == OPERAND_TYPE_OUTPUT_DEPTH)]=]
  [=[psOperand->eType == OPERAND_TYPE_OUTPUT_DEPTH_LESS_EQUAL || psOperand->eType == OPERAND_TYPE_OUTPUT_DEPTH ||
        psOperand->eType == OPERAND_TYPE_OUTPUT_COVERAGE_MASK || psOperand->eType == OPERAND_TYPE_OUTPUT_STENCIL_REF)]=])
