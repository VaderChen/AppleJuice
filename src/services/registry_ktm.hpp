#pragma once

#include "x64arm/registry.hpp"
#include <memory>
#include <utility>

namespace x64arm {
struct KtmTransaction;

struct RegistryKtmState {
    RegistryState baseline;
    RegistryState working;
};

struct RegistryKtmAccess {
    std::shared_ptr<KtmTransaction> owner;
    RegistryState* working{};
    std::uint32_t error{};
};

// 登錄鍵 handle 仍由程序統一配置。只有機碼內容使用 KTM 的私有視圖。
class RegistryKtmView {
public:
    RegistryKtmView(RegistryState& live,RegistryState* working):live_(live),working_(working){select();}
    ~RegistryKtmView(){select();}
    RegistryKtmView(const RegistryKtmView&)=delete;
    RegistryKtmView& operator=(const RegistryKtmView&)=delete;
private:
    RegistryState& live_;
    RegistryState* working_;
    void select() noexcept {
        if(!working_)return;
        std::swap(live_,*working_);
        std::swap(live_.handles,working_->handles);
        std::swap(live_.next_handle,working_->next_handle);
    }
};
}
