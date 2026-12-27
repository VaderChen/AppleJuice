#pragma once
#include <string>
namespace x64arm::detail {
// 取得跨程序共用的 flock（LOCK_EX 或 LOCK_SH）；失敗時回傳 false 並保留 errno。解鎖仍直接用 flock(LOCK_UN) 或關閉 fd。
// flock 不會把等待者的優先權借給持有者。持有者若正因前景讓路而在背景等級，宿主滿載時可能數秒拿不到核心，
// 等它的遊戲也跟著停住。沒有競爭時與直接呼叫 flock 相同；等待超過門檻才先恢復讓路中程序的一般等級。
bool lock_shared_file(int descriptor, int mode) noexcept;
// 同上，但只鎖同一檔案的第 position 個位元組（open file description 獨占鎖，描述元全部關閉或程序結束時由核心釋放）。
// 同一描述元的各執行緒互不排斥，程序內要另以鎖序列化。try 版本不等待，已被占用時回傳 false。
bool lock_shared_range(int descriptor, unsigned long long position) noexcept;
bool try_lock_shared_range(int descriptor, unsigned long long position) noexcept;
void unlock_shared_range(int descriptor, unsigned long long position) noexcept;
// 以檔名刪除或取代檔案時，「核對檔名仍指向原本的檔案」與「更動檔名」必須是同一個動作；否則其他程序可在中間把新檔改名
// 到同一名稱，刪掉的就會是新檔。這個鎖讓同一命名空間的各程序對同一目錄的這類動作互斥；改名同時鎖住來源與目的目錄。
// 使用命名空間內的專用鎖檔，每個目錄對應一個位元組：目錄本身的 flock 已由磁碟掛載與資料流管理使用，不能再拿來用。
// 只涵蓋幾個系統呼叫，持有期間不可取得檔案共用紀錄的鎖。沒有命名空間或無法建立鎖檔時只在程序內互斥。
class DirectoryNameLock {
public:
    DirectoryNameLock(const std::string& session, int first, int second = -1);
    ~DirectoryNameLock();
    DirectoryNameLock(const DirectoryNameLock&) = delete;
    DirectoryNameLock& operator=(const DirectoryNameLock&) = delete;
private:
    int descriptor_{-1};
    unsigned long long held_[2]{};  // 0 表示沒有持有。
};
}
