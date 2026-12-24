#pragma once
#include <cstddef>
#include <functional>
#include <map>
#include <new>
#include <set>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace x64arm {
// 轉譯碼側表專用的小型配置池。每個已發布模組有十餘個 16～512 位元組的長壽小區塊（入口與故障表、來源範圍、相依與反向索引、
// 站點快取），網頁程序約五萬個模組共 60 MB。與一般配置混在一起時，閒置收縮清空它們之後頁面仍被零星的存活區塊占住，
// 4 KiB 頁程序的配置器也不會歸還空頁。這裡把它們集中在獨立映射的區段，一段只放一種大小；清空後由 metadata_trim() 整段解除映射。
// 超過 metadata_block_limit 的配置沿用 operator new；metadata_free 依位址分辨來源。可由任何執行緒呼叫；區段只在 trim 時歸還。
inline constexpr std::size_t metadata_block_limit=std::size_t{16}<<10;
struct MetadataPoolUsage {std::size_t mapped{},segments{},blocks{};};
#if defined(__APPLE__)
void* metadata_allocate(std::size_t bytes);
void metadata_free(void* pointer) noexcept;
// 回傳歸還的位元組數（已對映的區段大小；實際占用為其中寫過的頁）。
std::size_t metadata_trim() noexcept;
MetadataPoolUsage metadata_usage() noexcept;
#else
inline void* metadata_allocate(std::size_t bytes){return ::operator new(bytes);}
inline void metadata_free(void* pointer) noexcept {::operator delete(pointer);}
inline std::size_t metadata_trim() noexcept {return 0;}
inline MetadataPoolUsage metadata_usage() noexcept {return {};}
#endif
struct MetadataDelete {
    // 只用於不需解構的元素陣列。
    template<class T> void operator()(T* pointer) const noexcept {
        static_assert(std::is_trivially_destructible_v<T>);
        metadata_free(const_cast<std::remove_cv_t<T>*>(pointer));
    }
};
template<class T> struct MetadataAllocator {
    using value_type=T;
    MetadataAllocator() noexcept=default;
    template<class U> MetadataAllocator(const MetadataAllocator<U>&) noexcept {}
    T* allocate(std::size_t count){
        static_assert(alignof(T)<=16);
        if(count>static_cast<std::size_t>(-1)/sizeof(T))throw std::bad_array_new_length();
        return static_cast<T*>(metadata_allocate(count*sizeof(T)));
    }
    void deallocate(T* pointer,std::size_t) noexcept {metadata_free(pointer);}
    template<class U> bool operator==(const MetadataAllocator<U>&) const noexcept {return true;}
};
template<class T> using MetadataVector=std::vector<T,MetadataAllocator<T>>;
template<class K,class V> using MetadataMap=std::map<K,V,std::less<K>,MetadataAllocator<std::pair<const K,V>>>;
template<class T> using MetadataSet=std::set<T,std::less<T>,MetadataAllocator<T>>;
template<class K,class V> using MetadataHashMap=std::unordered_map<K,V,std::hash<K>,std::equal_to<K>,MetadataAllocator<std::pair<const K,V>>>;
template<class T> using MetadataHashSet=std::unordered_set<T,std::hash<T>,std::equal_to<T>,MetadataAllocator<T>>;
}
