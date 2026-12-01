#pragma once
#include <array>
#include <bitset>
#include <cstdint>
#include <initializer_list>
#include <map>
#include <stdexcept>
#include <utility>

namespace x64arm {
// D3D9 render／sampler 狀態表：鍵值範圍固定且很小，每次繪製要讀數十個狀態，以陣列＋存在位元取代紅黑樹。
// 介面沿用原本使用的 std::map 子集（at、contains、operator[]、find、依鍵遞增走訪）。
template<std::size_t N> class D3D9StateTable {
    std::array<std::uint32_t,N> values_{};
    std::bitset<N> present_{};
public:
    using value_type=std::pair<std::uint32_t,std::uint32_t>;
    class const_iterator {
        const D3D9StateTable* table_{};std::size_t index_{};
        void skip(){while(index_<N && !table_->present_[index_])++index_;}
    public:
        struct Arrow {value_type value;const value_type* operator->()const{return &value;}};
        const_iterator(const D3D9StateTable* table,std::size_t index):table_(table),index_(index){skip();}
        value_type operator*()const{return {static_cast<std::uint32_t>(index_),table_->values_[index_]};}
        Arrow operator->()const{return {**this};}
        const_iterator& operator++(){++index_;skip();return *this;}
        bool operator==(const const_iterator& other)const{return index_==other.index_;}
        bool operator!=(const const_iterator& other)const{return index_!=other.index_;}
    };
    D3D9StateTable()=default;
    D3D9StateTable(std::initializer_list<value_type> values){for(const auto& [key,value]:values)(*this)[key]=value;}
    explicit D3D9StateTable(const std::map<std::uint32_t,std::uint32_t>& values){for(const auto& [key,value]:values)(*this)[key]=value;}
    bool contains(std::uint32_t key)const{return key<N && present_[key];}
    std::uint32_t at(std::uint32_t key)const{if(!contains(key))throw std::out_of_range("D3D9 狀態不存在");return values_[key];}
    std::uint32_t& operator[](std::uint32_t key){if(key>=N)throw std::out_of_range("D3D9 狀態超出範圍");present_.set(key);return values_[key];}
    const_iterator begin()const{return {this,0};}
    const_iterator end()const{return {this,N};}
    const_iterator find(std::uint32_t key)const{return contains(key)?const_iterator{this,key}:end();}
};
}
