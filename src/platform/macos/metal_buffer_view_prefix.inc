// HLSLcc 的檢視表先放 128 個 SRV，再放 8 個 UAV。只縮短繫結時傳送的尾端，
// 保留槽號與 MSL 中的範圍檢查。動態索引、別名及其他未辨識的形式使用完整表。
constexpr unsigned metal_buffer_view_limit=136;
static unsigned metal_buffer_view_prefix(std::string_view source) noexcept {
    constexpr std::string_view name="x64arm_buffer_views";
    constexpr std::string_view declaration="constant uint4* x64arm_buffer_views [[buffer(";
    const auto decl=source.find(declaration);
    if(decl==source.npos || source.find(name)!=decl+declaration.find(name))return metal_buffer_view_limit;
    unsigned count=0;
    auto pos=decl+declaration.size();
    while((pos=source.find(name,pos))!=source.npos){
        // 僅接受產碼器的直接取欄位或依值傳入 typed buffer helper。
        const auto end=pos+name.size();
        if(end==source.size() || source[end]!='[')return metal_buffer_view_limit;
        unsigned index=0;
        const auto* last=source.data()+source.size();
        const auto parsed=std::from_chars(source.data()+end+1,last,index);
        if(parsed.ec!=std::errc{} || index>=metal_buffer_view_limit || last-parsed.ptr<2 ||
           parsed.ptr[0]!=']' || (parsed.ptr[1]!='.' && parsed.ptr[1]!=','))return metal_buffer_view_limit;
        const auto before=source.find_last_not_of(" \t\r\n",pos-1);
        if(before!=source.npos && source[before]=='&')return metal_buffer_view_limit;
        count=std::max(count,index+1);
        pos=static_cast<std::size_t>(parsed.ptr-source.data())+1;
    }
    return count?count:metal_buffer_view_limit;
}
