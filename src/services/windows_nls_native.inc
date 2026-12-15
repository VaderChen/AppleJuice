// 包含於 windows_nt_native.cpp 的 Native 服務共用參數擷取與 NTSTATUS 錯誤處理範圍：NLS 資料區段。
if(name=="NtGetNlsSectionPtr"){
    // (SectionType, SectionData, ContextData, SectionPointer*, SectionSize*)：對映 NLS 資料檔的唯讀檢視。
    // - 10 大小寫對應（l_intl.nls，SectionData 必須為 0）：與 RtlUpcaseUnicodeChar／RtlDowncaseUnicodeChar 同一份對應。
    // - 11 碼頁（c_XXXX.nls，SectionData 為碼頁）：與 GetCPInfo／MultiByteToWideChar 同一份 ICU 碼頁對應，格式由
    //   RtlInitCodePageTable／RtlInitNlsTables 解析。UTF-8、UTF-16、GB18030 與狀態式碼頁沒有碼頁檔。
    // - 9 排序鍵（sortdefault.nls）與 12 正規化（norm*.nls）的檔案格式未公開，引擎的 CompareString／NormalizeString 不經由檔案：
    //   與 Windows 缺少該檔時相同回 STATUS_OBJECT_NAME_NOT_FOUND。
    // 內容放進以 \NLS\NlsSection 名稱共用的唯讀區段（同一工作階段的程序共用同一份），檢視可用 NtUnmapViewOfSection 解除。
    const auto type=static_cast<std::uint32_t>(call(0)),id=static_cast<std::uint32_t>(call(1));
    if(type==9)return finish(id?0xc00000efU:0xc0000034U); // STATUS_INVALID_PARAMETER_1
    if(type==12)return finish(0xc0000034U);
    if(type!=10 && type!=11)return finish(0xc00000efU);
    if(type==10 && id)return finish(0xc0000001U);
    memory.check(GuestAddress{call(3)},unit,Access::Write);memory.check(GuestAddress{call(4)},4,Access::Write);
    const auto image=type==10?windows_nls_casemap_file():windows_nls_codepage_file(id);
    if(!image)return finish(0xc0000034U);
    char family[32];
    if(type==10)std::snprintf(family,sizeof(family),"NlsSectionLANG_INTL");else std::snprintf(family,sizeof(family),"NlsSectionCP%03u",id);
    // 世代名稱含內容雜湊：引擎或 ICU 版本不同的程序不會共用到內容不同的舊區段。
    std::uint64_t hash=UINT64_C(0xcbf29ce484222325);for(const auto byte:*image){hash^=byte;hash*=UINT64_C(0x100000001b3);}
    char generation[24];std::snprintf(generation,sizeof(generation),"v1-%016llx",static_cast<unsigned long long>(hash));
    const auto address=map_shared_table(memory,utf8_to_utf16(family),utf8_to_utf16(generation),*image,false);
    if(!address)return finish(last_error_==8?0xc0000017U:last_error_==87?0xc000000dU:0xc0000001U);
    memory.store(GuestAddress{call(3)},bits,address);memory.store(GuestAddress{call(4)},32,image->size());
    return finish(0);
}
