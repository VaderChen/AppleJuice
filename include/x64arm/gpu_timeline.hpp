#pragma once
#include <cstdio>
#include <cstdlib>
#include <ctime>

namespace x64arm {
// GPU 時間線診斷（X64ARM_METAL_TIMELINE=<檔案>，未設定時關閉）：命令緩衝一行八欄；另外附上開頭為字母的紀錄，
// 說明命令緩衝之間的空檔花在哪一段：Q＝編碼執行緒佇列空、K＝編碼執行緒單一工作、J＝提交執行緒的一筆工作
//（排入、開始、結束與種類）。時間一律是 CLOCK_UPTIME_RAW 秒，與命令緩衝的 GPU 起訖時間同一時鐘。
inline std::FILE* gpu_timeline(){
    static std::FILE* const file=[]()->std::FILE* {
        const auto* path=std::getenv("X64ARM_METAL_TIMELINE");if(!path)return nullptr;
        auto* opened=std::fopen(path,"w");if(opened)std::setvbuf(opened,nullptr,_IOLBF,0);return opened;}();
    return file;
}
// 診斷（X64ARM_METAL_ALTERNATE）：繪圖以外的設定也能同輪交替；沒有列出該項目時回傳 fallback。可由任何執行緒呼叫。
bool graphics_alternate(const char* name,bool fallback) noexcept;
inline double gpu_timeline_now() noexcept {return static_cast<double>(clock_gettime_nsec_np(CLOCK_UPTIME_RAW))*1e-9;}
}
