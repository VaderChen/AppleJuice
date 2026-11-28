#pragma once
#include <string_view>
#include "builtin_numbered_exports.hpp"
namespace x64arm::ldap_api {
inline std::string_view canonical(std::string_view name){
    if(name.starts_with('#')){
        const auto symbol=detail::numbered_export(detail::wldap32_ordinals,name);
        if(!symbol.empty())return symbol;
    }
    return name;
}
inline bool uses_heap(std::string_view input){
    const auto name=canonical(input);
    return name!="LdapGetLastError" && !name.starts_with("ldap_get_option") && !name.starts_with("ldap_set_option") && !name.starts_with("ldap_bind_s") && !name.starts_with("ldap_simple_bind") && !name.starts_with("ldap_count_");
}
}
