// netapi32 中服務已移除或未啟動的入口：先把輸出參數歸零，再回傳該狀態下的結果。
// - 稽核／錯誤記錄／設定檔（LAN Manager 相容）、NetService*、Messenger（NetMessage*）、Alerter（NetAlertRaise*）、目錄複寫（NetRepl*）：
//   服務自 Windows Vista 起移除，回 ERROR_NOT_SUPPORTED。
// - 工作階段／開啟檔案／連線／伺服器傳輸與別名：Server 服務未啟動，回 NERR_ServerNotStarted（與 NetSessionEnum、NetFileEnum 一致）。
// - NetWkstaTransportAdd／Del：需要系統管理員權限。
{
    struct Retired {std::string_view symbol;std::uint32_t code;std::uint16_t pointer_outputs,dword_outputs;};
    constexpr std::uint32_t not_supported=50;
    static constexpr Retired retired[]{
    {"NetAuditClear",not_supported,0x0,0x0},
    {"NetAuditRead",not_supported,0x80,0x600},
    {"NetAuditWrite",not_supported,0x0,0x0},
    {"NetErrorLogClear",not_supported,0x0,0x0},
    {"NetErrorLogRead",not_supported,0x80,0x600},
    {"NetErrorLogWrite",not_supported,0x0,0x0},
    {"NetConfigGet",not_supported,0x8,0x0},
    {"NetConfigGetAll",not_supported,0x4,0x0},
    {"NetConfigSet",not_supported,0x0,0x0},
    {"NetServiceControl",not_supported,0x10,0x0},
    {"NetServiceEnum",not_supported,0x4,0x30},
    {"NetServiceGetInfo",not_supported,0x8,0x0},
    {"NetServiceInstall",not_supported,0x10,0x0},
    {"NetMessageBufferSend",not_supported,0x0,0x0},
    {"NetMessageNameAdd",not_supported,0x0,0x0},
    {"NetMessageNameDel",not_supported,0x0,0x0},
    {"NetMessageNameEnum",not_supported,0x4,0x30},
    {"NetMessageNameGetInfo",not_supported,0x8,0x0},
    {"NetAlertRaise",not_supported,0x0,0x0},
    {"NetAlertRaiseEx",not_supported,0x0,0x0},
    {"NetReplExportDirAdd",not_supported,0x0,0x0},
    {"NetReplExportDirDel",not_supported,0x0,0x0},
    {"NetReplExportDirEnum",not_supported,0x4,0x30},
    {"NetReplExportDirGetInfo",not_supported,0x8,0x0},
    {"NetReplExportDirLock",not_supported,0x0,0x0},
    {"NetReplExportDirSetInfo",not_supported,0x0,0x0},
    {"NetReplExportDirUnlock",not_supported,0x0,0x0},
    {"NetReplGetInfo",not_supported,0x4,0x0},
    {"NetReplImportDirAdd",not_supported,0x0,0x0},
    {"NetReplImportDirDel",not_supported,0x0,0x0},
    {"NetReplImportDirEnum",not_supported,0x4,0x30},
    {"NetReplImportDirGetInfo",not_supported,0x8,0x0},
    {"NetReplImportDirLock",not_supported,0x0,0x0},
    {"NetReplImportDirUnlock",not_supported,0x0,0x0},
    {"NetReplSetInfo",not_supported,0x0,0x0},
    {"NetSessionDel",server_not_started,0x0,0x0},
    {"NetSessionGetInfo",server_not_started,0x10,0x0},
    {"NetFileClose",server_not_started,0x0,0x0},
    {"NetFileGetInfo",server_not_started,0x8,0x0},
    {"NetConnectionEnum",server_not_started,0x8,0x60},
    {"NetServerTransportAdd",server_not_started,0x0,0x0},
    {"NetServerTransportAddEx",server_not_started,0x0,0x0},
    {"NetServerTransportDel",server_not_started,0x0,0x0},
    {"NetServerTransportEnum",server_not_started,0x4,0x30},
    {"NetServerComputerNameAdd",server_not_started,0x0,0x0},
    {"NetServerComputerNameDel",server_not_started,0x0,0x0},
    {"NetShareEnumSticky",server_not_started,0x4,0x30},
    {"NetWkstaTransportAdd",access_denied,0x0,0x0},
    {"NetWkstaTransportDel",access_denied,0x0,0x0}};
    for(const auto& item:retired)if(item.symbol==name){
        for(unsigned index=0;index<16;++index){
            if((item.pointer_outputs>>index&1U) && arg(index)){memory.check(GuestAddress{arg(index)},unit,Access::Write);memory.store(GuestAddress{arg(index)},width,0);}
            if((item.dword_outputs>>index&1U) && arg(index)){memory.check(GuestAddress{arg(index)},4,Access::Write);memory.store(GuestAddress{arg(index)},32,0);}
        }
        return finish(item.code);
    }
}
