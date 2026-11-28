#pragma once

namespace x64arm::msvcp_fstream {
enum class Method : unsigned {Close, Open, Short, Shared, Wide, WideShared, Count};
constexpr unsigned slot(unsigned row,unsigned kind,Method method){
    return (3*row+kind)*static_cast<unsigned>(Method::Count)+static_cast<unsigned>(method);
}
enum class Life : unsigned {Base, BaseDestroy, Init, Table, BaseCopy, BaseAssign, Count};
constexpr unsigned life_slot(unsigned row,unsigned kind,Life op){
    return (3*row+kind)*static_cast<unsigned>(Life::Count)+static_cast<unsigned>(op);
}
inline constexpr unsigned destroy_slot=life_slot(5,0,Life::Base),locale_ctor_slot=destroy_slot+1,locale_dtor_slot=destroy_slot+2;
inline constexpr unsigned ios_assign_slot=locale_dtor_slot+1; // VC6 的 char、unsigned short 各一格。
inline constexpr unsigned raise_slot=slot(5,0,Method::Close);
}
