#pragma once

#include <compression.h>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace x64arm::detail {

// 建立後很少再讀的資料（著色器原文、SPIR-V、位元組碼）：壓縮保存，讀取時才展開。複製只共用同一份內容。
class CompactBytes {
    std::shared_ptr<const std::uint8_t[]> data_;
    std::size_t size_{},stored_{}; // stored_==size_ 表示未壓縮
public:
    // LZBITMAP 對 SPIR-V、MSL 與 DXIL 的壓縮率明顯優於 LZ4、解碼速度相近；LZFSE 只再小一點，編碼卻慢一倍以上。
    // LZBITMAP 自 macOS 12 提供。
    static compression_algorithm algorithm() noexcept {
        if(__builtin_available(macOS 12.0,*))return COMPRESSION_LZBITMAP;
        return COMPRESSION_LZ4;
    }
    [[nodiscard]] std::size_t size() const noexcept {return size_;}
    [[nodiscard]] std::size_t stored_size() const noexcept {return stored_;}
    [[nodiscard]] bool empty() const noexcept {return !size_;}
    void clear() noexcept {data_.reset();size_=stored_=0;}
    // scratch 至少要有 bytes.size() 位元組。
    void assign(std::span<const std::uint8_t> bytes,std::uint8_t* scratch){
        if(bytes.empty()){clear();return;}
        const auto packed=compression_encode_buffer(scratch,bytes.size(),bytes.data(),bytes.size(),nullptr,algorithm());
        const bool smaller=packed && packed<bytes.size();const auto length=smaller?packed:bytes.size();
        auto data=std::make_shared_for_overwrite<std::uint8_t[]>(length);std::memcpy(data.get(),smaller?scratch:bytes.data(),length);
        data_=std::move(data);size_=bytes.size();stored_=length;
    }
    void assign(std::span<const std::uint8_t> bytes){
        const auto scratch=std::make_unique_for_overwrite<std::uint8_t[]>(bytes.size());assign(bytes,scratch.get());
    }
    void assign(std::string_view text){assign({reinterpret_cast<const std::uint8_t*>(text.data()),text.size()});}
    // output 必須剛好 size() 位元組。
    [[nodiscard]] bool expand(std::uint8_t* output) const noexcept {
        if(stored_==size_){if(size_)std::memcpy(output,data_.get(),size_);return true;}
        return compression_decode_buffer(output,size_,data_.get(),stored_,nullptr,algorithm())==size_;
    }
    [[nodiscard]] std::string text() const {
        std::string result(size_,'\0');if(!expand(reinterpret_cast<std::uint8_t*>(result.data())))result.clear();return result;
    }
    [[nodiscard]] std::vector<std::uint8_t> bytes() const {
        std::vector<std::uint8_t> result(size_);if(!expand(result.data()))result.clear();return result;
    }
};
}
