#pragma once
// 每執行緒「目前獨占持有的 SRW 鎖」記錄（TEB 私有頁，客體常式與宿主共用）：取得後把鎖位址寫進由位址低位元選出的格子，釋放前清掉。
// 兩把鎖落在同一格時只留後取得者，只會少做一次優先權繼承，不影響鎖本身。鎖字組不放持有者：沒有等待者的獨占鎖在 Windows 上固定為 1，
// 程式會檢查這個值（Forza Horizon 6 看到其他數值即以 FHE01 結束）。
#define X64ARM_SRW_HELD_X64_OFFSET 0x4900
#define X64ARM_SRW_HELD_X64_MASK   0x78
#define X64ARM_SRW_HELD_X86_OFFSET 0x3e00
#define X64ARM_SRW_HELD_X86_MASK   0x3c
