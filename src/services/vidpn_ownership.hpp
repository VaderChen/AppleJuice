#pragma once
#include <cstdint>
#include <memory>
#include <optional>
#include <string>

namespace x64arm {
struct GuiState;
struct DXCoreState;
// type 無值時查詢；0 釋放，device 為 0 時釋放整個程序。pid 為 0 的查詢涵蓋所有程序。
std::uint32_t vidpn_ownership(GuiState&,const std::string& directory,std::uint32_t self,std::uint32_t pid,
                              std::uint32_t device,std::optional<std::uint32_t> type,std::uint32_t& current,std::uint32_t* owner_pid=nullptr);
std::uint32_t vidpn_set_owner(GuiState&,const std::string& directory,std::uint32_t self,std::uint32_t device,
                              std::uint32_t type,bool local_fse_block);
bool local_vidpn_fse_block(const std::shared_ptr<DXCoreState>&);
void set_local_vidpn_fse_block(std::shared_ptr<DXCoreState>&,bool blocked);
bool vidpn_fse_block(const std::string& directory,std::optional<bool> set,bool local_block);
std::uint32_t vidpn_private_format(const std::string& directory,std::uint32_t pid,std::uint32_t device,
                                   std::optional<std::uint32_t> requested,std::uint32_t& format);
}
