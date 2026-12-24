#pragma once
#include <cstddef>
#include <cstdlib>
#include <memory>
#include <new>
#include <type_traits>
#if defined(__APPLE__) || defined(__linux__)
#include <sys/mman.h>
#endif

namespace x64arm {
// 大型零初值表：只有實際寫入的頁面才占用實體記憶體。
// vector 與 make_unique 會先逐項初始化，整張表立刻成為髒頁；每個程序都建立的表不可這樣配置。
// 大表直接取匿名映射：4 KiB 頁程序的 calloc 會重用配置器的區塊並先逐頁寫零，2 MiB 以下的表因此仍全部成為髒頁。
// 只用於全零位元組就是合法初值、且不需解構的型別；其他欄位由寫入端在發布前填好。
struct ZeroedArrayDelete {
    std::size_t mapped{}; // 映射的位元組數；零表示由 calloc 配置。
    void operator()(void* pointer) const noexcept {
#if defined(__APPLE__) || defined(__linux__)
        if(mapped){(void)::munmap(pointer,mapped);return;}
#endif
        std::free(pointer);
    }
};
template<class T> using ZeroedArray=std::unique_ptr<T[],ZeroedArrayDelete>;
template<class T> ZeroedArray<T> make_zeroed_array(std::size_t count) {
    static_assert(std::is_trivially_destructible_v<T> && alignof(T)<=alignof(std::max_align_t));
#if defined(__APPLE__) || defined(__linux__)
    constexpr std::size_t direct=std::size_t{64}<<10;
    if(count>=direct/sizeof(T)+1){
        if(count>static_cast<std::size_t>(-1)/sizeof(T))throw std::bad_alloc();
        const auto bytes=count*sizeof(T);
        auto* pointer=::mmap(nullptr,bytes,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANON,-1,0);
        if(pointer==MAP_FAILED)throw std::bad_alloc();
        return ZeroedArray<T>(static_cast<T*>(pointer),ZeroedArrayDelete{bytes});
    }
#endif
    auto* pointer=static_cast<T*>(std::calloc(count?count:1,sizeof(T)));
    if(!pointer)throw std::bad_alloc();
    return ZeroedArray<T>(pointer);
}
}
