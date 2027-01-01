#pragma once
#include <memory>
// 一組少數物件才用得到的欄位：第一次以非唯讀方式存取時才配置，多數物件只付一個指標。唯讀存取（const 物件或 peek()）在沒有配置時看到預設值。
// 取得的參照在擁有者存活期間有效。建立後不會歸還；與擁有者相同，由呼叫端保證同步。
namespace x64arm {
template<class T> class ColdFields {
public:
    T* operator->(){prepare();return value_.get();}
    const T* operator->()const {return &peek();}
    const T& peek()const {static const T none{};return value_?*value_:none;}
    void prepare(){if(!value_)value_=std::make_unique<T>();}
    explicit operator bool()const noexcept {return static_cast<bool>(value_);}
private:
    std::unique_ptr<T> value_;
};
}
