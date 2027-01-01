#pragma once

// 清單 COM 物件的快速錄製緩衝指標。緩衝以 32 位元槽數開頭，資料從位移 16 開始。
#define X64ARM_D3D12_LIST_ROOT_BUFFER 8
#define X64ARM_D3D12_ROOT_BUFFER_HEADER 16
#define X64ARM_D3D12_ROOT_BUFFER_CAPACITY 126
#define X64ARM_D3D12_ROOT_BINDING_SHIFT 4
#define X64ARM_D3D12_ROOT_BINDING_METHODS(APPLY) \
    APPLY(SetGraphicsRootDescriptorTable, 0) \
    APPLY(SetComputeRootDescriptorTable, 1) \
    APPLY(SetGraphicsRootConstantBufferView, 2) \
    APPLY(SetComputeRootConstantBufferView, 3) \
    APPLY(SetGraphicsRootShaderResourceView, 4) \
    APPLY(SetComputeRootShaderResourceView, 5) \
    APPLY(SetGraphicsRootUnorderedAccessView, 6) \
    APPLY(SetComputeRootUnorderedAccessView, 7)

// 繪製占用兩槽。首槽依序存方法、數量、實例數與起始索引。次槽存餘下的堆疊參數。
#define X64ARM_D3D12_DRAW_INSTANCED 8
#define X64ARM_D3D12_DRAW_INDEXED_INSTANCED 9
// 輸入檢視也占用兩槽。首槽存方法、頂點槽及 GPU 位址。次槽存大小及 stride／format。
#define X64ARM_D3D12_IA_VERTEX_BUFFER 10
#define X64ARM_D3D12_IA_INDEX_BUFFER 11

// 清單狀態與派送。單一參數的方法只用首槽的 64 位元值；三個 DWORD 參數的方法依序存在首槽的 first 與值的低、高半部。
#define X64ARM_D3D12_VALUE_METHODS(APPLY) \
    APPLY(SetPipelineState, 12) \
    APPLY(SetGraphicsRootSignature, 13) \
    APPLY(SetComputeRootSignature, 14) \
    APPLY(OMSetStencilRef, 15) \
    APPLY(IASetPrimitiveTopology, 16)
#define X64ARM_D3D12_TRIPLE_METHODS(APPLY) \
    APPLY(SetGraphicsRoot32BitConstant, 17) \
    APPLY(SetComputeRoot32BitConstant, 18) \
    APPLY(Dispatch, 19)
// 單一視埠（24 位元組）與單一剪裁矩形（16 位元組）占用兩槽：內容從首槽的值開始連續存放。
#define X64ARM_D3D12_RS_VIEWPORT 20
#define X64ARM_D3D12_RS_SCISSOR 21
#define X64ARM_D3D12_SCISSOR_LIMIT 16
// 根常數區段：首槽存參數索引、數量與目的位移，其後每槽存四個 DWORD。一般根簽章最多 64 個 DWORD。
#define X64ARM_D3D12_ROOT_CONSTANTS_LIMIT 64
#define X64ARM_D3D12_CONSTANTS_METHODS(APPLY) \
    APPLY(SetGraphicsRoot32BitConstants, 22) \
    APPLY(SetComputeRoot32BitConstants, 23)
