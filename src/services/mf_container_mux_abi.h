#pragma once

#include <stdint.h>

enum {
    MF_MUX_MP4 = 0,
    MF_MUX_FRAGMENTED = 1,
    MF_MUX_3GP = 2
};

enum {
    MF_MUX_CLEAN_POINT_SET = 1,
    MF_MUX_CLEAN_POINT = 2
};

struct MfMuxPacketTime {
    int64_t pts, dts;
    uint64_t duration;
    uint32_t flags;
    uint32_t reserved;
};

/* ASF 媒體接收端啟用物件（MFCreateASFMediaSinkActivate／MFCreateASFStreamingMediaSinkActivate）的私有屬性，
   宿主設定、客體 CreateASFSinkFromActivate 讀取：
   {6c1a6f0e-3b0e-4c38-9e7a-1f2d5a8b3c01} 輸出檔名（字串）
   {6c1a6f0e-3b0e-4c38-9e7a-1f2d5a8b3c02} IMFASFContentInfo（IUnknown）
   {6c1a6f0e-3b0e-4c38-9e7a-1f2d5a8b3c03} 建立 byte stream 的 IMFActivate（IUnknown，串流接收端）
   {6c1a6f0e-3b0e-4c38-9e7a-1f2d5a8b3c04} 串流接收端（UINT32 非 0）
   編碼器啟用物件（MFTEnumEx 的編碼器、MFCreateWMAEncoderActivate／MFCreateWMVEncoderActivate）由 CreateEncoderFromActivate 建立，
   種類取自 MFT_TRANSFORM_CLSID_Attribute，另有：
   {6c1a6f0e-3b0e-4c38-9e7a-1f2d5a8b3c05} 預先設定的輸出型別（IUnknown，IMFMediaType）
   {6c1a6f0e-3b0e-4c38-9e7a-1f2d5a8b3c06} 編碼設定的 IPropertyStore（IUnknown，保存供應用程式讀回） */

struct MfMuxPatch {
    uint64_t offset, size;
};
