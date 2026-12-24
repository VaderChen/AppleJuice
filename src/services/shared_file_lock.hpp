#pragma once
namespace x64arm::detail {
// 取得跨程序共用的 flock（LOCK_EX 或 LOCK_SH）；失敗時回傳 false 並保留 errno。解鎖仍直接用 flock(LOCK_UN) 或關閉 fd。
// flock 不會把等待者的優先權借給持有者。持有者若正因前景讓路而在背景等級，宿主滿載時可能數秒拿不到核心，
// 等它的遊戲也跟著停住。沒有競爭時與直接呼叫 flock 相同；等待超過門檻才先恢復讓路中程序的一般等級。
bool lock_shared_file(int descriptor, int mode) noexcept;
}
