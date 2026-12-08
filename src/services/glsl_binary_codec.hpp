#pragma once

#include <cstdint>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace x64arm::detail {
struct ShaderResourceWriter {
    std::vector<std::uint8_t> bytes;
    void number(std::uint32_t value){for(unsigned i=0;i<4;++i)bytes.push_back(static_cast<std::uint8_t>(value>>(i*8)));}
    void data(std::span<const std::uint8_t> value){if(value.size()>UINT32_MAX)throw std::length_error("著色器產物過大");number(static_cast<std::uint32_t>(value.size()));bytes.insert(bytes.end(),value.begin(),value.end());}
    void text(std::string_view value){data({reinterpret_cast<const std::uint8_t*>(value.data()),value.size()});}
};
struct ShaderResourceReader {
    std::span<const std::uint8_t> bytes;
    std::uint32_t number(){if(bytes.size()<4)throw std::invalid_argument("著色器快取截斷");std::uint32_t value=0;for(unsigned i=0;i<4;++i)value|=std::uint32_t{bytes[i]}<<(i*8);bytes=bytes.subspan(4);return value;}
    std::uint32_t count(){const auto n=number();if(n>65536 || n>bytes.size()/4)throw std::invalid_argument("著色器快取數量不合法");return n;}
    std::span<const std::uint8_t> data(){const auto n=number();if(n>bytes.size())throw std::invalid_argument("著色器快取長度不合法");const auto value=bytes.first(n);bytes=bytes.subspan(n);return value;}
    std::string text(){const auto value=data();return {reinterpret_cast<const char*>(value.data()),value.size()};}
};
}
