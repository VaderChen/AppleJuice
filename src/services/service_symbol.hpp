#pragma once
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <type_traits>

namespace x64arm {
// 服務分派用的方法名稱（invoke_d3d9 使用）。分派是數百個「symbol=="名稱"」的長鏈，熱門方法排在後段時，每次呼叫要逐一比
// 長度與內容一百多次。與字面常數比較時改為先比 32 位元雜湊（常數端在編譯期算好），相符才比字串，結果與逐字比較相同；
// 其餘成員與 string_view 的同名成員一致。名稱字串的生命期由呼叫端負責（與 string_view 相同）。
class ServiceSymbol {
public:
    static constexpr std::uint32_t hash_of(std::string_view text) noexcept {std::uint32_t h=2166136261U;for(const char c:text){h^=static_cast<std::uint8_t>(c);h*=16777619U;}return h;}
    struct Literal {
        std::uint32_t hash;std::string_view text;
        template<std::size_t N> consteval Literal(const char(&value)[N]) noexcept:hash(hash_of(std::string_view(value,N-1))),text(value,N-1){}
    };
    template<class T> requires std::convertible_to<const T&,std::string_view> ServiceSymbol(const T& value):text_(value),hash_(hash_of(text_)){}
    operator std::string_view() const noexcept {return text_;}
    bool operator==(Literal other) const noexcept {return hash_==other.hash && text_==other.text;}
    // 執行期才知道的名稱：照字串比較。
    template<class T> requires (std::convertible_to<const T&,std::string_view> && !std::is_array_v<T> && !std::same_as<T,ServiceSymbol>)
    bool operator==(const T& other) const {return text_==std::string_view(other);}
    // 字面常數前綴：長度在編譯期已知，比較可內嵌。
    template<std::size_t N> bool starts_with(const char(&prefix)[N]) const noexcept {return text_.size()>=N-1 && std::memcmp(text_.data(),prefix,N-1)==0;}
    template<class T> requires std::same_as<T,std::string_view> bool starts_with(const T& prefix) const noexcept {return text_.starts_with(prefix);}
    bool starts_with(char prefix) const noexcept {return text_.starts_with(prefix);}
    bool ends_with(std::string_view suffix) const noexcept {return text_.ends_with(suffix);}
    bool ends_with(char suffix) const noexcept {return text_.ends_with(suffix);}
    std::size_t find(std::string_view what,std::size_t from=0) const noexcept {return text_.find(what,from);}
    std::size_t find(char what,std::size_t from=0) const noexcept {return text_.find(what,from);}
    char back() const noexcept {return text_.back();}
    std::string_view substr(std::size_t from,std::size_t count=std::string_view::npos) const {return text_.substr(from,count);}
    std::size_t size() const noexcept {return text_.size();}
    const char* data() const noexcept {return text_.data();}
    void remove_prefix(std::size_t count) noexcept {text_.remove_prefix(count);hash_=hash_of(text_);}
    static constexpr std::size_t npos=std::string_view::npos;
private:
    std::string_view text_;std::uint32_t hash_;
};
}
