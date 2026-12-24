// t2embed 的嵌入字型串流家族（font_embedding_handlers.inc 在名稱正規化後引入）：資料格式為 Embedded OpenType（EOT，版本 0x00020001）。
// - TTEmbedFont／TTEmbedFontEx／TTEmbedFontFromFileA：取得 DC 選取字型（FromFileA 為指定檔案，TTC 取 usTTCIndex 號字型重組成單一 sfnt）的完整
//   sfnt 資料，依 OS/2、head、name 表填寫 EOT 標頭（PANOSE、粗細、fsType、Unicode／字碼頁範圍、CheckSumAdjustment、四個名稱與
//   TTEMBEDINFO 的根字串），經 WRITEEMBEDPROC 依序寫出。OS/2.fsType 為「限制授權」的字型回 E_FONTNOTEMBEDDABLE。
//   限制：不做子集化（TTEMBED_SUBSET 時嵌入完整字型並在 *pulStatus 回 TTEMBED_SUBSETCANCEL）、不做 MicroType Express 壓縮
//   （TTEMBED_TTCOMPRESSED 時輸出未壓縮資料、不設壓縮旗標）、不嵌入 EUDC；TTEMBED_ENCRYPTDATA 以 0x50 XOR 混淆字型資料。
// - TTLoadEmbeddedFont：經 READEMBEDPROC 讀入 EOT，檢查 magic、根字串（TTLOADINFO 的參考字串須以其中一個根字串開頭，不分大小寫）、
//   授權；指定 szWinFamilyName／szMacFamilyName 時改寫 name 表的家族與完整名稱（ID 1、4、16、21）並重算表與整檔校驗和，
//   再以 AddFontMemResourceEx 安裝（程序私有；沒有 TTLOAD_PRIVATE 時也一樣）。壓縮的 EOT 回 E_ERRORDECOMPRESSINGFONTDATA。
// - TTGetEmbeddedFontInfo：只讀標頭部分，回報授權與子集狀態；TTDeleteEmbeddedFont 以 RemoveFontMemResourceEx 移除；
//   TTGetNewFontName 回報載入時使用的 Windows／Mac 家族名稱。
// - TTCharToUnicode：符號字集字型為 0xF000＋字碼，其他依字型字集的字碼頁逐字轉換。
// - TTRunValidationTests／Ex：檢查 DC 字型的 sfnt 目錄、必要表（cmap、head、hhea、hmtx、maxp、name、post 與 glyf＋loca 或 CFF）、
//   head magic 與各表校驗和；不做逐點大小的字形光柵測試（lTestFromSize／lTestToSize 只檢查順序）。
if(name=="TTEmbedFont" || name=="TTEmbedFontEx" || name=="TTEmbedFontFromFileA" || name=="TTLoadEmbeddedFont" || name=="TTGetEmbeddedFontInfo" ||
   name=="TTDeleteEmbeddedFont" || name=="TTGetNewFontName" || name=="TTCharToUnicode" || name=="TTRunValidationTests" || name=="TTRunValidationTestsEx"){
    struct EmbeddedFont {std::uint64_t resource{};std::u16string windows_name;std::string mac_name;};
    static std::mutex embedded_guard;static std::map<std::pair<const WindowsServices*,std::uint64_t>,EmbeddedFont> embedded_fonts;
    constexpr std::uint32_t e_none=0,e_charcode_count=2,e_charcode_set=3,e_hdc=6,e_memory=7,e_reference=8,e_not_truetype=0xa,e_access_data=0xc,
        e_charset=0x15,e_input=0x19,e_data_invalid=0x102,e_not_embeddable=0x104,e_no_os2=0x109,
        e_flags=0x10c,e_stream=0x114,e_status=0x115,e_priv_status=0x116,e_permissions=0x117;
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    static constexpr auto be16=[](std::span<const std::uint8_t> b,std::size_t at)->std::uint32_t{return at+2<=b.size()?(std::uint32_t{b[at]}<<8)|b[at+1]:0U;};
    static constexpr auto be32=[](std::span<const std::uint8_t> b,std::size_t at)->std::uint32_t{
        return at+4<=b.size()?(std::uint32_t{b[at]}<<24)|(std::uint32_t{b[at+1]}<<16)|(std::uint32_t{b[at+2]}<<8)|b[at+3]:0U;};
    static constexpr auto le=[](std::span<const std::uint8_t> b,std::size_t at,unsigned width)->std::uint32_t{
        std::uint32_t v=0;for(unsigned i=0;i<width && at+i<b.size();++i)v|=std::uint32_t{b[at+i]}<<(8*i);return v;};
    // sfnt 的表目錄：offset 為檔頭位置（TTC 時為各字型的位移表）。
    struct Table {std::uint32_t tag{},checksum{},offset{},length{};};
    static constexpr auto tables_of=[](std::span<const std::uint8_t> b,std::size_t offset)->std::optional<std::vector<Table>>{
        const auto count=be16(b,offset+4);if(offset+12+std::size_t{count}*16>b.size() || !count)return std::nullopt;
        std::vector<Table> result;
        for(std::uint32_t i=0;i<count;++i){
            const auto at=offset+12+std::size_t{i}*16;Table t{be32(b,at),be32(b,at+4),be32(b,at+8),be32(b,at+12)};
            if(std::uint64_t{t.offset}+t.length>b.size())return std::nullopt;result.push_back(t);
        }
        return result;
    };
    static constexpr auto table_sum=[](std::span<const std::uint8_t> data){
        std::uint32_t sum=0;
        for(std::size_t i=0;i<data.size();i+=4){std::uint32_t word=0;for(std::size_t k=0;k<4;++k)word=(word<<8)|(i+k<data.size()?data[i+k]:0U);sum+=word;}
        return sum;
    };
    static constexpr auto slice=[](std::span<const std::uint8_t> b,std::size_t at,std::size_t size){return std::vector<std::uint8_t>(b.begin()+static_cast<std::ptrdiff_t>(at),b.begin()+static_cast<std::ptrdiff_t>(at+size));};
    // 依標籤排序重組 sfnt，重算各表校驗和與 head.checkSumAdjustment。
    static constexpr auto rebuild=[](std::uint32_t version,std::vector<std::pair<std::uint32_t,std::vector<std::uint8_t>>> parts){
        std::sort(parts.begin(),parts.end(),[](const auto& a,const auto& b){return a.first<b.first;});
        const auto count=static_cast<std::uint16_t>(parts.size());std::uint16_t power=1,exponent=0;while(power*2U<=count){power=static_cast<std::uint16_t>(power*2);++exponent;}
        std::vector<std::uint8_t> out(12+parts.size()*16);
        const auto put=[&](std::size_t at,std::uint32_t value,unsigned width){for(unsigned i=0;i<width;++i)out[at+i]=static_cast<std::uint8_t>(value>>(8*(width-1-i)));};
        put(0,version,4);put(4,count,2);put(6,power*16U,2);put(8,exponent,2);put(10,count*16U-power*16U,2);
        std::size_t head_at=0;
        for(std::size_t i=0;i<parts.size();++i){
            auto& data=parts[i].second;if(parts[i].first==0x68656164U && data.size()>=12){data[8]=data[9]=data[10]=data[11]=0;head_at=out.size();}
            const auto at=12+i*16;put(at,parts[i].first,4);put(at+4,table_sum(data),4);put(at+8,static_cast<std::uint32_t>(out.size()),4);put(at+12,static_cast<std::uint32_t>(data.size()),4);
            out.insert(out.end(),data.begin(),data.end());while(out.size()%4)out.push_back(0);
        }
        if(head_at)put(head_at+8,0xb1b0afbaU-table_sum(out),4);
        return out;
    };
    // name 表：取 Windows 平台（英文優先）的字串。
    static constexpr auto font_name=[](std::span<const std::uint8_t> names,std::uint32_t id)->std::u16string{
        const auto count=be16(names,2),storage=be16(names,4);std::u16string best;int rank=-1;
        for(std::uint32_t i=0;i<count;++i){
            const auto at=6+std::size_t{i}*12;if(be16(names,at+6)!=id || be16(names,at)!=3)continue;
            const auto language=be16(names,at+4),length=be16(names,at+8),offset=be16(names,at+10);const int score=language==0x409?2:1;
            if(score<=rank || std::size_t{storage}+offset+length>names.size())continue;
            std::u16string value;for(std::uint32_t c=0;c+1<length;c+=2)value.push_back(static_cast<char16_t>(be16(names,storage+offset+c)));
            best=std::move(value);rank=score;
        }
        return best;
    };
    const auto table=[&](std::span<const std::uint8_t> font,std::uint32_t tag)->std::span<const std::uint8_t>{
        const auto list=tables_of(font,0);if(!list)return {};
        for(const auto& t:*list)if(t.tag==tag)return font.subspan(t.offset,t.length);
        return {};
    };
    const auto dc_font=[&](std::uint64_t dc,GuiFont* model_out)->std::optional<NativeFontFace>{
        if(!valid_dc(dc))return std::nullopt;const auto model=selected_font(gui_.contexts.find(dc));if(model_out)*model_out=model;return native_resolve_font(model);};
    try{
        if(name=="TTDeleteEmbeddedFont" || name=="TTGetNewFontName"){
            // 先確認 pulStatus 可寫，避免移除表格項目後才故障而留下已安裝的字型與控制代碼。
            if(name=="TTDeleteEmbeddedFont" && arg(2))memory.check(GuestAddress{arg(2)},4,Access::Write);
            const auto key=name=="TTDeleteEmbeddedFont"?arg(0):(arg(0)?memory.load(GuestAddress{arg(0)},bits):0);
            EmbeddedFont font;
            {const std::lock_guard lock(embedded_guard);const auto found=embedded_fonts.find({this,key});if(!key || found==embedded_fonts.end())return finish(e_reference);
             font=found->second;if(name=="TTDeleteEmbeddedFont")embedded_fonts.erase(found);}
            if(name=="TTDeleteEmbeddedFont"){
                if(arg(2))memory.store(GuestAddress{arg(2)},32,0);
                (void)nested_service(state,memory,"gdi32.dll","RemoveFontMemResourceEx",{font.resource});(void)free_heap(memory,key,state);return finish(e_none);
            }
            // (phFontReference, wzWinFamilyName, cchMaxWinName, szMacFamilyName, cchMaxMacName)
            const auto win_capacity=static_cast<std::int32_t>(arg(2)),mac_capacity=static_cast<std::int32_t>(arg(4));
            if(arg(1)){if(win_capacity<=static_cast<std::int32_t>(font.windows_name.size()))return finish(e_input);memory.write(GuestAddress{arg(1)},utf16_bytes(font.windows_name));}
            if(arg(3)){
                if(mac_capacity<=static_cast<std::int32_t>(font.mac_name.size()))return finish(e_input);
                std::vector<std::uint8_t> bytes(font.mac_name.begin(),font.mac_name.end());bytes.push_back(0);memory.write(GuestAddress{arg(3)},bytes);
            }
            return finish(e_none);
        }
        if(name=="TTCharToUnicode"){
            // (hDC, pucCharCodes, ulCharCodeSize, pusShortCodes, ulShortCodeSize, ulFlags)
            GuiFont model;const auto face=dc_font(arg(0),&model);if(!valid_dc(arg(0)))return finish(e_hdc);if(!face)return finish(e_not_truetype);
            const auto count=static_cast<std::uint32_t>(arg(2)),capacity=static_cast<std::uint32_t>(arg(4));
            if(!arg(1) || !arg(3) || count>1024U*1024U)return finish(e_input);
            if(capacity<count)return finish(e_charcode_count);
            std::vector<std::uint8_t> codes(count);if(count)memory.read(GuestAddress{arg(1)},codes);
            std::vector<std::uint8_t> out(std::size_t{count}*2);
            const bool symbol=model.charset==2 || (face->signature[4]&0x80000000U); // FONTSIGNATURE.fsCsb[0] 第 31 位元：符號字碼頁
            if(symbol){for(std::size_t i=0;i<codes.size();++i){const auto v=0xf000U|codes[i];out[i*2]=static_cast<std::uint8_t>(v);out[i*2+1]=static_cast<std::uint8_t>(v>>8);}}
            else{
                GuestScratch scratch(*this,memory,state);const auto source=scratch.allocate(1),target=scratch.allocate(4);if(!source || !target)return finish(e_memory);
                const auto code_page=gdi_charset_code_page(model.charset);
                for(std::size_t i=0;i<codes.size();++i){
                    memory.store(GuestAddress{source},8,codes[i]);
                    const auto made=nested_service(state,memory,"kernel32.dll","MultiByteToWideChar",{code_page,0,source,1,target,2})&UINT32_MAX;
                    const auto v=made==1?static_cast<std::uint32_t>(memory.load(GuestAddress{target},16)):std::uint32_t{codes[i]};
                    out[i*2]=static_cast<std::uint8_t>(v);out[i*2+1]=static_cast<std::uint8_t>(v>>8);
                }
            }
            if(!out.empty())memory.write(GuestAddress{arg(3)},out);
            return finish(e_none);
        }
        if(name=="TTRunValidationTests" || name=="TTRunValidationTestsEx"){
            // (hDC, TTVALIDATIONTESTSPARAMS(EX)*｛ulStructSize, lTestFromSize, lTestToSize, ulCharSet, usReserved1, usCharCodeCount, 字碼表｝)
            if(!valid_dc(arg(0)))return finish(e_hdc);
            const auto face=dc_font(arg(0),nullptr);if(!face || !(face->type&4U))return finish(e_not_truetype);
            if(!arg(1))return finish(e_input);
            const auto size=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(1)},32));
            if(size<(x86_?24U:32U))return finish(e_input);
            if(static_cast<std::int32_t>(memory.load(GuestAddress{arg(1)+4},32))>static_cast<std::int32_t>(memory.load(GuestAddress{arg(1)+8},32)))return finish(e_input);
            const auto file=native_font_file(*face);const auto& font=*file;
            if(font.size()<12)return finish(e_access_data);
            const auto list=tables_of(font,0);if(!list)return finish(e_data_invalid);
            const auto has=[&](std::uint32_t tag){return std::any_of(list->begin(),list->end(),[&](const Table& t){return t.tag==tag;});};
            for(const auto tag:{0x636d6170U,0x68656164U,0x68686561U,0x686d7478U,0x6d617870U,0x6e616d65U,0x706f7374U})if(!has(tag))return finish(e_data_invalid);
            if(!(has(0x676c7966U) && has(0x6c6f6361U)) && !has(0x43464620U) && !has(0x43464632U))return finish(e_data_invalid);
            for(const auto& t:*list){
                auto data=slice(font,t.offset,t.length);
                if(t.tag==0x68656164U){if(data.size()<54 || be32(data,12)!=0x5f0f3cf5U)return finish(e_data_invalid);data[8]=data[9]=data[10]=data[11]=0;}
                if(table_sum(data)!=t.checksum)return finish(e_data_invalid);
            }
            return finish(e_none);
        }
        if(name=="TTEmbedFont" || name=="TTEmbedFontEx" || name=="TTEmbedFontFromFileA"){
            // TTEmbedFont(Ex)(hDC, ulFlags, ulCharSet, pulPrivStatus, pulStatus, lpfnWriteToStream, lpvWriteStream, 字碼表, usCharCodeCount, usLanguage, pTTEmbedInfo)
            // TTEmbedFontFromFileA(hDC, szFontFileName, usTTCIndex, ulFlags, ulCharSet, …其後同上)
            const bool from_file=name=="TTEmbedFontFromFileA";const unsigned shift=from_file?2U:0U;
            const auto flags=static_cast<std::uint32_t>(arg(1+shift)),charset=static_cast<std::uint32_t>(arg(2+shift));
            const auto priv_out=arg(3+shift),status_out=arg(4+shift),writer=arg(5+shift),stream=arg(6+shift),code_set=arg(7+shift);
            const auto code_count=static_cast<std::uint32_t>(arg(8+shift)&0xffffU);const auto info=arg(10+shift);
            if(!from_file && !valid_dc(arg(0)))return finish(e_hdc);
            if(!priv_out)return finish(e_priv_status);if(!status_out)return finish(e_status);if(!writer)return finish(e_stream);
            if(flags&~0x100000b5U)return finish(e_flags); // SUBSET 1、TTCOMPRESSED 4、FAILIFVARIATIONSIMULATED 0x10、EMBEDEUDC 0x20、WEBOBJECT 0x80、ENCRYPTDATA 0x10000000
            if(charset<1 || charset>3)return finish(e_charset);
            if((flags&1U) && (!code_set || !code_count))return finish(code_set?e_charcode_count:e_charcode_set);
            std::vector<std::uint8_t> font;
            if(from_file){
                if(!arg(1))return finish(e_input);
                const auto path=read_ansi(memory,arg(1),32768);GuestScratch scratch(*this,memory,state);
                const auto path_text=scratch.text(ansi_to_utf16(path));const auto cell=scratch.allocate(4),buffer=scratch.allocate(65536);
                if(!path_text || !cell || !buffer)return finish(e_memory);
                const auto file=nested_service(state,memory,"kernel32.dll","CreateFileW",{path_text,0x80000000U,1,0,3,0x80,0});
                if(file==(x86_?UINT64_C(0xffffffff):UINT64_MAX))return finish(0x17); // E_FILE_NOT_FOUND
                memory.store(GuestAddress{cell},32,0);
                const auto size=static_cast<std::uint32_t>(nested_service(state,memory,"kernel32.dll","GetFileSize",{file,cell}));
                bool ok=!memory.load(GuestAddress{cell},32) && size<native_font_file_limit;font.resize(ok?size:0);
                for(std::size_t done=0;ok && done<font.size();){
                    const auto part=static_cast<std::uint32_t>(std::min<std::size_t>(65536,font.size()-done));memory.store(GuestAddress{cell},32,0);
                    ok=(nested_service(state,memory,"kernel32.dll","ReadFile",{file,buffer,part,cell,0})&UINT32_MAX)!=0;
                    const auto got=static_cast<std::uint32_t>(memory.load(GuestAddress{cell},32));if(!got || got>part)ok=false;
                    if(ok){memory.read(GuestAddress{buffer},std::span(font).subspan(done,got));done+=got;}
                }
                (void)nested_service(state,memory,"kernel32.dll","CloseHandle",{file});
                if(!ok)return finish(0x10b); // E_ERRORREADINGFONTDATA
                if(be32(font,0)==0x74746366U){
                    // TTC：取 usTTCIndex 號字型的表重組成單一 sfnt。
                    const auto index=static_cast<std::uint32_t>(arg(2)&0xffffU);
                    if(index>=be32(font,8))return finish(0x18); // E_TTC_INDEX_OUT_OF_RANGE
                    const auto offset=be32(font,12+index*4ULL);const auto list=tables_of(font,offset);if(!list)return finish(e_data_invalid);
                    std::vector<std::pair<std::uint32_t,std::vector<std::uint8_t>>> parts;
                    for(const auto& t:*list)parts.emplace_back(t.tag,slice(font,t.offset,t.length));
                    font=rebuild(be32(font,offset),std::move(parts));
                }
            }else{
                const auto face=dc_font(arg(0),nullptr);if(!face || !(face->type&4U))return finish(e_not_truetype);
                {const auto file=native_font_file(*face);font.assign(file->begin(),file->end());}
            }
            if(font.size()<12 || !tables_of(font,0))return finish(e_data_invalid);
            const auto os2=table(font,0x4f532f32U),head=table(font,0x68656164U),names=table(font,0x6e616d65U);
            if(os2.empty())return finish(e_no_os2);if(os2.size()<78 || head.size()<54)return finish(e_data_invalid);
            const auto fs_type=static_cast<std::uint16_t>(be16(os2,8));const auto privilege=font_embedding::privilege(fs_type);
            memory.store(GuestAddress{priv_out},32,privilege);
            if(privilege==4)return finish(e_not_embeddable);
            // EOT 標頭（小端）：大小、版本、旗標、PANOSE、字集、斜體、粗細、fsType、magic、範圍、校驗和調整、保留、四個名稱與根字串。
            std::vector<std::uint8_t> eot;
            const auto put=[&](std::uint32_t value,unsigned width){for(unsigned i=0;i<width;++i)eot.push_back(static_cast<std::uint8_t>(value>>(8*i)));};
            const bool encrypt=(flags&0x10000000U)!=0;
            put(0,4);put(static_cast<std::uint32_t>(font.size()),4);put(0x00020001U,4);put(encrypt?0x10000000U:0U,4);
            eot.insert(eot.end(),os2.begin()+32,os2.begin()+42); // PANOSE
            put(charset==2?2U:1U,1);put(be16(os2,62)&1U,1);put(be16(os2,4),4);put(fs_type,2);put(0x504cU,2);
            for(unsigned i=0;i<4;++i)put(be32(os2,42+i*4),4);
            for(unsigned i=0;i<2;++i)put(be16(os2,0)>=1 && os2.size()>=86?be32(os2,78+i*4):0U,4);
            put(be32(head,8),4);for(unsigned i=0;i<4;++i)put(0,4);put(0,2);
            const auto add_name=[&](std::u16string_view value,bool padding){if(padding)put(0,2);put(static_cast<std::uint32_t>(value.size()*2),2);for(const auto c:value)put(c,2);};
            add_name(font_name(names,1),false);add_name(font_name(names,2),true);add_name(font_name(names,5),true);add_name(font_name(names,4),true);
            std::u16string root;
            if(info){
                // TTEMBEDINFO｛usStructSize, usRootStrSize（字元數，含結尾）, pusRootStr｝
                const auto root_count=static_cast<std::uint32_t>(memory.load(GuestAddress{info+2},16));const auto root_text=memory.load(GuestAddress{info+unit},bits);
                if(root_count && root_text){std::vector<std::uint8_t> raw(std::size_t{root_count}*2);memory.read(GuestAddress{root_text},raw);for(std::size_t i=0;i+1<raw.size();i+=2)root.push_back(static_cast<char16_t>(raw[i]|(raw[i+1]<<8)));}
            }
            add_name(root,true);
            const auto data_at=eot.size();eot.insert(eot.end(),font.begin(),font.end());
            if(encrypt)for(auto i=data_at;i<eot.size();++i)eot[i]=static_cast<std::uint8_t>(eot[i]^0x50U);
            for(unsigned i=0;i<4;++i)eot[i]=static_cast<std::uint8_t>(eot.size()>>(8*i));
            memory.store(GuestAddress{status_out},32,flags&1U?1U:0U); // TTEMBED_SUBSETCANCEL：沒有子集化
            return nested_continuation(state,memory,service.symbol,[this,service,writer,stream,eot](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
                const WindowsCall call(s,m,service);std::uint32_t status=0;
                const auto block=allocate_heap(m,65536);
                if(!block)status=7;
                for(std::size_t done=0;!status && done<eot.size();){
                    const auto part=std::min<std::size_t>(65536,eot.size()-done);m.write(GuestAddress{block},std::span(eot).subspan(done,part));
                    if(static_cast<std::uint32_t>(co_await service_callback::call(writer,{stream,block,part}))!=part)status=0x108; // E_SAVETOSTREAMFAILED
                    done+=part;
                }
                if(block)(void)free_heap(m,block,s);
                call.return_to(s,status);co_return std::optional<std::uint32_t>{};
            });
        }
        // TTLoadEmbeddedFont(phFontReference, ulFlags, pulPrivStatus, ulPrivs, pulStatus, lpfnReadFromStream, lpvReadStream, szWinFamilyName, szMacFamilyName, pTTLoadInfo)
        // TTGetEmbeddedFontInfo(ulFlags, pulPrivStatus, ulPrivs, pulStatus, lpfnReadFromStream, lpvReadStream, pTTLoadInfo)
        const bool load=name=="TTLoadEmbeddedFont";const unsigned shift=load?1U:0U;
        const auto reference=load?arg(0):0,priv_out=arg(1+shift),status_out=arg(3+shift),reader=arg(4+shift),stream=arg(5+shift),load_info=arg(load?9:6);
        const auto privs=static_cast<std::uint32_t>(arg(2+shift));
        if(load && !reference)return finish(e_reference);
        if(!priv_out)return finish(e_priv_status);if(!status_out)return finish(e_status);if(!reader)return finish(e_stream);
        if(privs&~0xeU)return finish(e_permissions);
        std::u16string reference_text,windows_name;std::string mac_name;
        if(load_info){
            // TTLOADINFO｛usStructSize, usRefStrSize（字元數，含結尾）, pusRefStr｝
            const auto count=static_cast<std::uint32_t>(memory.load(GuestAddress{load_info+2},16));const auto text=memory.load(GuestAddress{load_info+unit},bits);
            // usRefStrSize 為字元數（含結尾），參考字串截到第一個 NUL。
            if(count && text){reference_text=read_utf16_counted(memory,GuestAddress{text},count);if(const auto end=reference_text.find(u'\0');end!=reference_text.npos)reference_text.resize(end);}
        }
        // 家族名稱最長 31 字元；以較大上限讀入後再判斷，過長回 E_NAMECHANGEFAILED（不讓讀取上限的例外中止程序）。
        try{
            if(load && arg(7))windows_name=read_utf16(memory,GuestAddress{arg(7)},4096);
            if(load && arg(8))mac_name=read_ansi(memory,arg(8),4096);
        }catch(const std::invalid_argument&){return finish(0x103);}
         catch(const HostCallFault&){return finish(0x103);}
        if(windows_name.size()>=32 || mac_name.size()>=32)return finish(0x103); // E_NAMECHANGEFAILED
        // 協程內才寫入的輸出指標先確認可寫：協程中途故障會略過緩衝區釋放與已安裝字型的登錄。
        memory.check(GuestAddress{priv_out},4,Access::Write);memory.check(GuestAddress{status_out},4,Access::Write);
        if(load)memory.check(GuestAddress{reference},unit,Access::Write);
        return nested_continuation(state,memory,service.symbol,[this,service,load,reference,priv_out,status_out,reader,stream,privs,reference_text,windows_name,mac_name]
                                   (GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);std::uint32_t status=0;std::vector<std::uint8_t> eot;
            const auto block=allocate_heap(m,65536);
            const auto read=[&](std::size_t size)->service_callback::Task<bool>{
                for(std::size_t done=0;done<size;){
                    const auto part=std::min<std::size_t>(65536,size-done);
                    const auto got=static_cast<std::uint32_t>(co_await service_callback::call(reader,{stream,block,part}));
                    if(!got || got>part)co_return false;
                    const auto old=eot.size();eot.resize(old+got);m.read(GuestAddress{block},std::span(eot).subspan(old));done+=got;
                }
                co_return true;
            };
            if(!block)status=7;
            else if(!co_await read(8))status=0x107;
            const auto total=le(eot,0,4),data_size=le(eot,4,4);
            if(!status && (total<82+8 || data_size>total-82 || total>native_font_file_limit+65536U))status=0x102;
            // 只取資訊時讀到字型資料之前為止。
            if(!status && !co_await read((load?total:total-data_size)-8))status=0x107;
            if(!status && le(eot,34,2)!=0x504cU)status=0x102;
            const auto version=le(eot,8,4),flags=le(eot,12,4),fs_type=le(eot,32,2);
            if(!status && load && (flags&4U))status=0x111; // MicroType Express 壓縮：只有載入需要解壓縮，取資訊只讀標頭
            // 名稱區：FamilyName（82 起）、Padding＋StyleName、Padding＋VersionName、Padding＋FullName、v2.1 起 Padding＋RootString。
            std::u16string root;
            if(!status){
                std::size_t at=82;bool valid=true;
                for(unsigned i=0;i<4 && valid;++i){if(i)at+=2;const auto size=le(eot,at,2);at+=2+size;valid=at<=eot.size();}
                if(valid && version>=0x00020001U){at+=2;const auto size=le(eot,at,2);at+=2;valid=at+size<=eot.size();
                    for(std::size_t i=0;valid && i+1<size;i+=2)root.push_back(static_cast<char16_t>(le(eot,at+i,2)));}
                if(!valid)status=0x102;
            }
            if(!status && !root.empty() && !reference_text.empty()){
                // 根字串可含多個以 NUL 分隔的網址；參考字串須以其中一個開頭（不分大小寫）。
                const auto lower=[](std::u16string text){for(auto& c:text)if(c>=u'A' && c<=u'Z')c=static_cast<char16_t>(c+32);return text;};
                const auto ref=lower(reference_text);bool matched=false;
                for(std::size_t at=0;at<root.size() && !matched;){
                    const auto end=root.find(u'\0',at);const auto entry=lower(root.substr(at,end==root.npos?root.npos:end-at));
                    if(!entry.empty() && ref.starts_with(entry))matched=true;
                    if(end==root.npos)break;at=end+1;
                }
                if(!matched)status=0x11a; // E_SUBSTRING_TEST_FAIL
            }
            const auto font_privilege=font_embedding::privilege(static_cast<std::uint16_t>(fs_type));
            if(!status && font_privilege==4)status=0x117;
            if(!status){
                // 回報較嚴格者：呼叫端指定的 LICENSE_* 與字型 fsType。
                auto granted=font_privilege;
                if(privs&2U)granted=4;else if(privs&4U)granted=granted==3 || granted==2?1U:granted;else if((privs&8U) && granted==3)granted=2;
                m.store(GuestAddress{priv_out},32,granted);m.store(GuestAddress{status_out},32,flags&1U?1U:0U); // TTLOAD_FONT_SUBSETTED
            }
            if(!status && load){
                std::vector<std::uint8_t> font(eot.end()-static_cast<std::ptrdiff_t>(data_size),eot.end());
                if(flags&0x10000000U)for(auto& b:font)b=static_cast<std::uint8_t>(b^0x50U);
                const auto list=tables_of(font,0);if(!list)status=0x102;
                std::u16string final_name;std::string final_mac;
                if(!status){
                    std::vector<std::pair<std::uint32_t,std::vector<std::uint8_t>>> parts;std::span<const std::uint8_t> names;
                    for(const auto& t:*list){parts.emplace_back(t.tag,slice(font,t.offset,t.length));if(t.tag==0x6e616d65U)names=std::span<const std::uint8_t>(font).subspan(t.offset,t.length);}
                    final_name=windows_name.empty()?font_name(names,1):windows_name;
                    final_mac=mac_name;
                    if(final_mac.empty())for(const auto c:final_name)final_mac.push_back(c<0x80?static_cast<char>(c):'?');
                    if(!windows_name.empty() || !mac_name.empty()){
                        // 重建 name 表：移除家族／完整名稱類（1、4、16、21）後加入新名稱（Windows UTF-16BE 與 Mac Roman）。
                        const auto style=font_name(names,2);const bool regular=style.empty() || style==u"Regular";
                        struct Record {std::uint32_t platform,encoding,language,id;std::vector<std::uint8_t> text;};
                        std::vector<Record> records;const auto count=be16(names,2),storage=be16(names,4);
                        for(std::uint32_t i=0;i<count;++i){
                            const auto at=6+std::size_t{i}*12;const auto id=be16(names,at+6),length=be16(names,at+8),offset=be16(names,at+10);
                            if(id==1 || id==4 || id==16 || id==21 || std::size_t{storage}+offset+length>names.size())continue;
                            records.push_back({be16(names,at),be16(names,at+2),be16(names,at+4),id,slice(names,std::size_t{storage}+offset,length)});
                        }
                        const auto windows_text=[](std::u16string_view text){std::vector<std::uint8_t> out;for(const auto c:text){out.push_back(static_cast<std::uint8_t>(c>>8));out.push_back(static_cast<std::uint8_t>(c));}return out;};
                        const auto full=regular?final_name:final_name+u" "+style;
                        records.push_back({3,1,0x409,1,windows_text(final_name)});records.push_back({3,1,0x409,4,windows_text(full)});
                        const std::string mac_full=regular?final_mac:final_mac+" "+[&]{std::string text;for(const auto c:style)text.push_back(c<0x80?static_cast<char>(c):'?');return text;}();
                        records.push_back({1,0,0,1,std::vector<std::uint8_t>(final_mac.begin(),final_mac.end())});records.push_back({1,0,0,4,std::vector<std::uint8_t>(mac_full.begin(),mac_full.end())});
                        std::sort(records.begin(),records.end(),[](const Record& a,const Record& b){return std::tie(a.platform,a.encoding,a.language,a.id)<std::tie(b.platform,b.encoding,b.language,b.id);});
                        std::vector<std::uint8_t> name_table(6+records.size()*12),strings;
                        const auto put=[&](std::size_t at,std::uint32_t value){name_table[at]=static_cast<std::uint8_t>(value>>8);name_table[at+1]=static_cast<std::uint8_t>(value);};
                        put(2,static_cast<std::uint32_t>(records.size()));put(4,static_cast<std::uint32_t>(name_table.size()));
                        for(std::size_t i=0;i<records.size();++i){
                            const auto at=6+i*12;const auto& r=records[i];put(at,r.platform);put(at+2,r.encoding);put(at+4,r.language);put(at+6,r.id);
                            put(at+8,static_cast<std::uint32_t>(r.text.size()));put(at+10,static_cast<std::uint32_t>(strings.size()));strings.insert(strings.end(),r.text.begin(),r.text.end());
                        }
                        if(strings.size()>0xffffU)status=0x103;
                        name_table.insert(name_table.end(),strings.begin(),strings.end());
                        for(auto& part:parts)if(part.first==0x6e616d65U)part.second=std::move(name_table);
                        if(!status)font=rebuild(be32(font,0),std::move(parts));
                    }
                }
                std::uint64_t resource=0;
                if(!status){
                    const auto data=allocate_heap(m,font.size()),cell=allocate_heap(m,4);
                    if(!data || !cell)status=7;
                    else{
                        m.write(GuestAddress{data},font);m.store(GuestAddress{cell},32,0);
                        resource=nested_service(s,m,"gdi32.dll","AddFontMemResourceEx",{data,font.size(),0,cell});
                        if(!resource)status=0x110; // E_FONTINSTALLFAILED
                    }
                    if(data)(void)free_heap(m,data,s);if(cell)(void)free_heap(m,cell,s);
                }
                if(!status){
                    const auto handle=allocate_heap(m,16);
                    if(!handle){(void)nested_service(s,m,"gdi32.dll","RemoveFontMemResourceEx",{resource});status=7;}
                    else{
                        {const std::lock_guard lock(embedded_guard);embedded_fonts[{this,handle}]=EmbeddedFont{resource,final_name,final_mac};}
                        m.store(GuestAddress{reference},x86_?32:64,handle);
                    }
                }
            }
            if(block)(void)free_heap(m,block,s);
            call.return_to(s,status);co_return std::optional<std::uint32_t>{};
        });
    }catch(const MemoryFault&){return finish(e_input);}
     catch(const std::bad_alloc&){return finish(e_memory);}
     catch(const std::invalid_argument&){return finish(e_input);} // 路徑等字串超過讀取上限
     catch(const HostCallFault&){return finish(e_input);}
}
