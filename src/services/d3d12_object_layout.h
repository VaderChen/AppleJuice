#pragma once

// D3D12 橋接物件（客體 COM 物件）的共用欄位。[0] 為虛擬表，[8] 依種類保存客體常式讀取的值
// （Blob 資料、資源 GPU 位址、堆積 CPU 起點、清單錄製緩衝、裝置描述元區）。[16] 在描述元堆積是 GPU 起點，
// 在資源是 56 位元組 D3D12_RESOURCE_DESC 的位址（另配一塊，最後一次釋放時歸還並清為 0）。
// [24] 為 32 位元 COM 參照計數，客體常式與宿主都以原子操作讀寫。物件本身在釋放後保留，避免懸置的虛擬表指標。
#define X64ARM_D3D12_RESOURCE_DESC_POINTER 16
#define X64ARM_D3D12_RESOURCE_DESC_SIZE 56
#define X64ARM_D3D12_OBJECT_REFERENCES 24
#define X64ARM_D3D12_OBJECT_SIZE 32
