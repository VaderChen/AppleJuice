// SHELL32 三個整數格式入口。地區名稱、使用者覆寫及 NUMBERFMTW 的驗證沿用 NLS。
const bool commas=name=="AddCommasW";
const auto value=commas?std::uint64_t{u32(0)}:name=="LargeIntegerToString"?
    memory.load(GuestAddress{arg(0)},64):arg(0);
const auto output=arg(1);
// DWORD 至多十個數字，各位最多以四碼元分隔，結果最多 47 個碼元（含 NUL）。
const unsigned capacity=commas?47:u32(2);
std::uint16_t digits[21];
const unsigned length=shell_integer_decimal(value,digits);
if(!commas && !u32(3)){
    if(!output || !capacity || capacity>INT32_MAX)return done(0);
    const unsigned copied=std::min(length,capacity-1);
    memory.write(GuestAddress{output},std::span(reinterpret_cast<const std::uint8_t*>(digits),copied*2));
    memory.store(GuestAddress{output+copied*2},16,0);
    return done(length<capacity?length:0);
}
if(commas)memory.check(GuestAddress{output},2,Access::Write);
const auto scratch=allocate_heap(memory,224);
if(!scratch)return done(0);
struct Release {
    WindowsServices& services;
    GuestMemory& memory;
    GuestState& state;
    std::uint64_t pointer;
    ~Release(){(void)services.free_heap(memory,pointer,state);}
} release{*this,memory,state,scratch};
memory.write(GuestAddress{scratch},std::span(reinterpret_cast<const std::uint8_t*>(digits),(length+1)*2));
const auto format=scratch+48,decimal=scratch+96,thousands=scratch+128,temporary=scratch+160;
const auto source=commas?0:arg(4);
const auto fields=source?u32(5):0U;
const unsigned pointer_offset=x86_?12:16,pointer_bytes=pointer_bits/8;
const auto query=[&](unsigned type,std::uint64_t where,unsigned units){
    return nested_service(state,memory,"kernel32.dll","GetLocaleInfoW",{0x400,type,where,units});
};
const auto number_field=[&](unsigned flag,unsigned offset,unsigned kind){
    if(fields&flag)return static_cast<unsigned>(memory.load(GuestAddress{source+offset},32));
    if(!query(kind|0x20000000U,temporary,2))return UINT32_MAX;
    return static_cast<unsigned>(memory.load(GuestAddress{temporary},32));
};
const auto text_field=[&](unsigned flag,unsigned offset,unsigned kind,std::uint64_t buffer){
    if(fields&flag)return memory.load(GuestAddress{source+offset},static_cast<std::uint8_t>(pointer_bits));
    return query(kind,buffer,16)?buffer:std::uint64_t{};
};
unsigned grouping=0;
if(fields&4)grouping=static_cast<unsigned>(memory.load(GuestAddress{source+8},32));
else{
    if(!query(0x10,temporary,32))return done(0);
    const auto groups=read_utf16(memory,GuestAddress{temporary});
    if(commas){
        // LOCALE_SGROUPING 的最後一組為 0 時，重複上一組；其他情形到最後一組即停止。
        for(const auto c:groups)if(c>=u'1' && c<=u'9')grouping=10*grouping+(c-u'0');
        if(!groups.ends_with(u";0"))grouping*=10;
    }else if(!groups.empty() && groups.front()>=u'0' && groups.front()<=u'9'){
        // 此 Shell 入口取地區字串的第一個群組；呼叫端傳入的 NUMBERFMT.Grouping 則完整使用。
        grouping=groups.front()-u'0';
    }
}
memory.store(GuestAddress{format},32,commas?0:number_field(1,0,0x11));
memory.store(GuestAddress{format+4},32,commas?1:number_field(2,4,0x12));
memory.store(GuestAddress{format+8},32,grouping);
const auto sep=text_field(8,pointer_offset,0x0e,decimal);
const auto thousands_sep=text_field(16,pointer_offset+pointer_bytes,0x0f,thousands);
memory.store(GuestAddress{format+pointer_offset},pointer_bits,sep);
memory.store(GuestAddress{format+pointer_offset+pointer_bytes},pointer_bits,thousands_sep);
const auto order_offset=pointer_offset+2*pointer_bytes;
memory.store(GuestAddress{format+order_offset},32,commas?1:number_field(32,order_offset,0x1010));
const auto count=nested_service(state,memory,"kernel32.dll","GetNumberFormatW",
                                {0x400,0,scratch,format,output,capacity});
return done(commas?output:count?count-1:0);
