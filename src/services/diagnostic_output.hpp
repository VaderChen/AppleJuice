#pragma once
// 週期性診斷行的非同步輸出：stderr 不帶緩衝，通常導向一般檔案；磁碟忙碌時單次 write 可達數十毫秒。
// 在協調者或服務路徑上同步寫，會擋住所有等待回覆的 worker（Detroit: Become Human 量測時協調者約 12% 時間
// 卡在 XAudio 統計的 fprintf，寫入的檔案在正被其他建置大量寫入的外接磁碟上）。
// 這裡只放可遺失的週期性統計：格式化在呼叫端完成，寫入交給背景執行緒；程序結束前尚未寫出的行可能遺失。
// 生命週期、錯誤與結束摘要仍應同步寫出，供故障診斷與結束後的工具讀取。佇列上限 1024 行，滿了丟棄並計數。
#include <algorithm>
#include <condition_variable>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>
#include <utility>

namespace x64arm::diagnostic_output {
class Writer {
public:
    // 刻意不解構：程序結束時背景執行緒可能仍在寫入。
    static Writer& instance(){static Writer* writer=new Writer;return *writer;}
    void post(std::string line){
        {
            const std::lock_guard lock(mutex_);
            if(!running_){std::fwrite(line.data(),1,line.size(),stderr);return;} // 建立背景執行緒失敗時退回同步寫。
            if(lines_.size()>=1024){++dropped_;return;}
            lines_.push_back(std::move(line));
        }
        ready_.notify_one();
    }
private:
    Writer(){
        try{std::thread([this] {run();}).detach();running_=true;}catch(const std::system_error&){running_=false;}
    }
    void run(){
        std::unique_lock lock(mutex_);
        for(;;){
            ready_.wait(lock,[this] {return !lines_.empty() || dropped_;});
            auto batch=std::exchange(lines_,{});const auto dropped=std::exchange(dropped_,0);
            lock.unlock();
            std::string text;
            for(const auto& line:batch)text+=line;
            if(dropped)text+="diagnostic_output dropped="+std::to_string(dropped)+"\n";
            std::fwrite(text.data(),1,text.size(),stderr);
            lock.lock();
        }
    }
    std::mutex mutex_;
    std::condition_variable ready_;
    std::deque<std::string> lines_;
    std::uint64_t dropped_{};
    bool running_{};
};
// 與 std::fprintf(stderr,...) 相同的格式；單行上限 1023 位元組（超出截斷）。
[[gnu::format(printf,1,2)]] inline void print(const char* format,...){
    char buffer[1024];
    va_list arguments;
    va_start(arguments,format);
    const int written=std::vsnprintf(buffer,sizeof buffer,format,arguments);
    va_end(arguments);
    if(written<=0)return;
    if(static_cast<std::size_t>(written)>=sizeof buffer)buffer[sizeof buffer-2]='\n'; // 截斷時保留行尾。
    Writer::instance().post(std::string(buffer,std::min(static_cast<std::size_t>(written),sizeof buffer-1)));
}
}
