#pragma once
// 宿主在跨入客體前保存輸入。虛擬 getter 建構成功後才交付其字串給例外清理流程。
namespace x64arm::msvcp_money {
template<class Word> struct Field {
    Word source,size,trailing,digits;
    Word version,kind,ios,fill,negative,stream,failed,zero;
    volatile Word built;
    alignas(Word) unsigned char strings[6][40];
};
}
