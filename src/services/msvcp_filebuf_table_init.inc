// filebuf 繼承 streambuf 的區塊 I/O 與可用量查詢，只替換該版真正覆寫的槽。
for(const auto& e:msvcp_filebuf::initializers()){
    if(e.win32!=x86_)continue;
    const auto base=msvcp_filebuf::stream_image_address(x86_);
    const auto classic=msvcp_classic::image_address(x86_);
    const unsigned version=e.version,k=e.kind;
    const auto parent=version==80?90:version;
    auto& words=s.file_tables[version][k];
    words=s.stream_tables.at(parent)[k];
    const auto type=std::string(msvcp_streambuf::unit_codes[k]);
    msvc_rtti::Shape shape;
    shape.bases={{msvcp_detail::typed_stream("filebuf",type),1},{msvcp_detail::typed_stream("streambuf",type),0}};
    words[0]=rtti.add(shape);
    const auto routine="fb_delete"+std::to_string(version)+"_"+std::to_string(k);
    words[1]=base+runtime_.builtin_images.at(base).export_names.at(routine);
    const auto method=[&](unsigned slot,const std::string& symbol){
        words[1+msvcp_streambuf::virtual_slot(version,slot)]=resolve(e.dll,symbol).value;
    };
    method(3,e.overflow);method(4,e.pbackfail);method(6,e.underflow);method(7,e.uflow);
    method(10,e.seekoff);method(11,e.seekpos);method(12,e.setbuf);method(13,e.sync);
    const auto imbue=version==60?classic+runtime_.builtin_images.at(classic).export_names.at("file_imbue60_"+std::to_string(k)):
        resolve(e.dll,x86_?msvcp_cvt_links::imbue[k].x86:msvcp_cvt_links::imbue[k].x64).value;
    words[1+msvcp_streambuf::virtual_slot(version,14)]=imbue;
    if(version==90 && !k){
        // 沿用 VC9 窄字元既有的 CRT 批次傳輸與轉碼回退。
        const std::string suffix=x86_?"32":"64";
        words[7]=resolve("internal-msvcp90","FileXsgetn"+suffix).value;
        words[8]=resolve("internal-msvcp90","FileXsgetnSafe"+suffix).value;
        words[9]=resolve("internal-msvcp90","FileXsputn"+suffix).value;
    }
}
