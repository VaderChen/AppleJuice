// netapi32 的帳號／群組／共用寫入端、密碼原則、排程、NetBIOS 與名稱驗證（在 invoke_netapi 的本機伺服器檢查之後展開）。
// 模型與讀取端相同：工作群組電腦 X64ARM、唯一的未提升本機帳號 user、內建本機群組、全域群組 None；沒有 Server／Schedule／NetBIOS 服務。
// 修改帳號資料庫需要系統管理員權限：先核對 level、指標與對象是否存在，再回 ERROR_ACCESS_DENIED。
{
    constexpr std::uint32_t user_exists=2224,alias_exists=1379,invalid_password=86,not_supported=50,bad_password=2203,no_more_items=259,invalid_name=123;
    const auto is_user=[&](std::uint64_t at){const auto text=folded(wide_text(at));return text==u"user" || text==u"x64arm\\user";};
    const auto parm_error=[&](std::uint64_t at,std::uint32_t value){if(at){memory.check(GuestAddress{at},4,Access::Write);memory.store(GuestAddress{at},32,value);}};
    const auto first_name=[&](std::uint64_t buffer){return buffer?wide_text(memory.load(GuestAddress{buffer},width)):std::u16string{};};
    if(name=="NetUserAdd"){
        // (servername, level, buf, parm_err)：USER_INFO_1～4。
        const auto level=u32(1);if(level<1 || level>4)return finish(invalid_level);if(!arg(2))return finish(invalid_parameter);
        const auto account=first_name(arg(2));if(account.empty() || account.size()>20){parm_error(arg(3),1);return finish(invalid_parameter);} // USER_NAME_PARMNUM
        return finish(folded(account)==u"user"?user_exists:access_denied);
    }
    if(name=="NetUserDel"){if(!arg(1))return finish(invalid_parameter);return finish(is_user(arg(1))?access_denied:user_not_found);}
    if(name=="NetUserSetInfo"){
        // (servername, username, level, buf, parm_err)
        const auto level=u32(2);const bool known=level<=4 || (level>=21 && level<=22) || (level>=1003 && level<=1053);
        if(!arg(1) || !arg(3))return finish(invalid_parameter);if(!is_user(arg(1)))return finish(user_not_found);
        return finish(known?access_denied:invalid_level);
    }
    if(name=="NetUserSetGroups"){
        // (servername, username, level, buf, num_entries)
        if(!arg(1) || (!arg(3) && u32(4)))return finish(invalid_parameter);if(!is_user(arg(1)))return finish(user_not_found);
        return finish(u32(2)>1?invalid_level:access_denied);
    }
    if(name=="NetUserChangePassword"){
        // (domainname, username, oldpassword, newpassword)：username 為 NULL 表示目前使用者。先以宿主認證後端核對舊密碼；
        // 虛擬帳號的認證屬於宿主帳號，不能由客體變更（等同 UF_PASSWD_CANT_CHANGE）。
        if(!arg(2) || !arg(3))return finish(invalid_parameter);if(arg(1) && !is_user(arg(1)))return finish(user_not_found);
        const auto backend=authentication_backend_?authentication_backend_:authentication::native_backend();if(!backend)return finish(access_denied);
        authentication::Secret old;old.value=wide_text(arg(2));
        const auto verified=backend->verify(u"user",u"",old.value);
        return finish(verified.status?invalid_password:access_denied);
    }
    if(name=="NetUserModalsGet"){
        // (servername, level, bufptr)：0 密碼原則、1 角色、2 網域名稱與 SID、3 鎖定原則。沒有設定任何原則。
        std::vector<std::uint8_t> domain_sid=user_sid;if(domain_sid.size()>=12){domain_sid.resize(domain_sid.size()-4);--domain_sid[1];}
        switch(u32(1)){
        case 0:return single(Record{0U,0xffffffffU,0U,0xffffffffU,0U},arg(2));   // 最短長度、最長使用期限（無限）、最短使用期限、強制登出（從不）、歷程長度
        case 1:return single(Record{3U,u""},arg(2));                               // UAS_ROLE_PRIMARY：獨立電腦自己保存帳號
        case 2:return single(Record{u"X64ARM",domain_sid},arg(2));
        case 3:return single(Record{1800U,1800U,0U},arg(2));                       // 鎖定時間、觀察時間、門檻 0（不鎖定）
        default:return finish(invalid_level);
        }
    }
    if(name=="NetUserModalsSet"){
        const auto level=u32(1);if(!arg(2))return finish(invalid_parameter);
        return finish(level<=3 || (level>=1001 && level<=1007)?access_denied:invalid_level);
    }
    if(name=="NetLocalGroupAdd"){
        // (servername, level, buf, parm_err)：LOCALGROUP_INFO_0／1。
        if(u32(1)>1)return finish(invalid_level);if(!arg(2))return finish(invalid_parameter);
        const auto group=first_name(arg(2));if(group.empty() || group.size()>256){parm_error(arg(3),1);return finish(invalid_parameter);}
        return finish(find_group(group)?alias_exists:access_denied);
    }
    if(name=="NetLocalGroupDel" || name=="NetLocalGroupSetInfo" || name=="NetLocalGroupAddMember" || name=="NetLocalGroupDelMember" ||
       name=="NetLocalGroupAddMembers" || name=="NetLocalGroupDelMembers" || name=="NetLocalGroupSetMembers"){
        // 第二個引數是群組名稱。SetInfo：(…, level 0／1／1002, buf, parm_err)；Add／DelMember：(…, membersid)；Add／Del／SetMembers：(…, level 0／3, buf, totalentries)。
        if(!arg(1))return finish(invalid_parameter);
        if(name=="NetLocalGroupSetInfo"){if(u32(2)>1 && u32(2)!=1002)return finish(invalid_level);if(!arg(3))return finish(invalid_parameter);}
        else if(name.ends_with("Members")){if(u32(2)!=0 && u32(2)!=3)return finish(invalid_level);if(!arg(3) && u32(4))return finish(invalid_parameter);}
        else if(name.ends_with("Member") && !arg(2))return finish(invalid_parameter);
        return finish(find_group(wide_text(arg(1)))?access_denied:local_group_not_found);
    }
    if(name=="NetGroupAdd"){
        // (servername, level, buf, parm_err)：GROUP_INFO_0～3。
        if(u32(1)>3)return finish(invalid_level);if(!arg(2))return finish(invalid_parameter);
        const auto group=first_name(arg(2));if(group.empty()){parm_error(arg(3),1);return finish(invalid_parameter);}
        return finish(folded(group)==u"none"?2223U:access_denied); // NERR_GroupExists
    }
    if(name=="NetGroupDel" || name=="NetGroupSetInfo" || name=="NetGroupSetUsers" || name=="NetGroupAddUser" || name=="NetGroupDelUser"){
        if(!arg(1))return finish(invalid_parameter);if(folded(wide_text(arg(1)))!=u"none")return finish(group_not_found);
        if(name=="NetGroupSetInfo"){const auto level=u32(2);if(level>3 && level!=1002 && level!=1005)return finish(invalid_level);if(!arg(3))return finish(invalid_parameter);}
        if(name=="NetGroupSetUsers"){if(u32(2)>1)return finish(invalid_level);if(!arg(3) && u32(4))return finish(invalid_parameter);}
        if(name.ends_with("User")){if(!arg(2))return finish(invalid_parameter);if(!is_user(arg(2)))return finish(user_not_found);}
        return finish(access_denied);
    }
    if(name=="NetGroupGetUsers"){
        // (servername, groupname, level, bufptr, prefmaxlen, entriesread, totalentries, resume)：None 的成員是 user。
        if(!arg(1))return finish(invalid_parameter);if(folded(wide_text(arg(1)))!=u"none")return finish(group_not_found);
        if(u32(2)>1)return finish(invalid_level);
        return enumerate(std::vector<Record>{u32(2)?Record{u"user",7U}:Record{u"user"}},arg(3),u32(4),arg(5),arg(6),arg(7));
    }
    if(name=="NetGetDisplayInformationIndex"){
        // (ServerName, Level, Prefix, Index)：排序清單中第一個不小於 Prefix 的項目索引。1 使用者（user）、2 電腦帳號（無）、3 群組（None）。
        const auto level=u32(1);if(level<1 || level>3)return finish(invalid_level);if(!arg(2) || !arg(3))return finish(invalid_parameter);
        memory.check(GuestAddress{arg(3)},4,Access::Write);const auto prefix=folded(wide_text(arg(2)));
        const std::u16string_view only=level==1?u"user":level==3?u"none":u"";
        if(only.empty() || std::u16string_view(prefix)>only)return finish(no_more_items);
        memory.store(GuestAddress{arg(3)},32,0);return finish(nerr_success);
    }
    if(name=="NetShareAdd" || name=="NetShareSetInfo" || name=="NetShareDel" || name=="NetShareDelSticky" || name=="NetShareDelEx" || name=="NetShareCheck"){
        // Server 服務未啟動：核對參數後回 NERR_ServerNotStarted，與本機的 NetShareEnum 一致。
        if(name=="NetShareAdd"){const auto level=u32(1);if(level!=2 && level!=502 && level!=503)return finish(invalid_level);if(!arg(2))return finish(invalid_parameter);
            if(first_name(arg(2)).empty()){parm_error(arg(3),1);return finish(invalid_parameter);}}
        else if(name=="NetShareSetInfo"){const auto level=u32(2);if(!arg(1) || !arg(3))return finish(invalid_parameter);
            if(level!=1 && level!=2 && level!=502 && level!=503 && level!=1004 && level!=1005 && level!=1006 && level!=1501)return finish(invalid_level);}
        else if(name=="NetShareCheck"){if(!arg(1) || !arg(2))return finish(invalid_parameter);memory.check(GuestAddress{arg(2)},4,Access::Write);}
        else if(name=="NetShareDelEx"){ // (servername, level, buf)：SHARE_INFO_0／1／2／502／503 的第一個欄位都是 shi*_netname
            const auto level=u32(1);if(level!=0 && level!=1 && level!=2 && level!=502 && level!=503)return finish(invalid_level);
            if(!arg(2) || first_name(arg(2)).empty())return finish(invalid_parameter);}
        else if(!arg(1) || u32(2))return finish(invalid_parameter);
        return finish(server_not_started);
    }
    if(name=="NetWkstaSetInfo" || name=="NetServerSetInfo"){
        // (servername, level, buffer, parm_err)
        const auto level=u32(1);if(!arg(2))return finish(invalid_parameter);
        const bool known=name=="NetWkstaSetInfo"?(level>=100 && level<=102) || level==502 || (level>=1010 && level<=1062):level==101 || level==102 || level==402 || level==403 || level==502 || level==503 || (level>=1005 && level<=1107);
        return finish(known?access_denied:invalid_level);
    }
    if(name=="NetUseAdd"){
        // (servername, level, buf, parm_err)：USE_INFO_1／2｛local、remote、password、status、asg_type、refcount、usecount［、username、domainname］｝，
        // 轉成 WNetAddConnection2W，與 WNet／NetUseEnum 共用同一份連線狀態。
        const auto level=u32(1);if(level!=1 && level!=2)return finish(invalid_level);const auto info=arg(2);if(!info)return finish(invalid_parameter);
        const auto local=memory.load(GuestAddress{info},width),remote=memory.load(GuestAddress{info+unit},width),password=memory.load(GuestAddress{info+2*unit},width);
        const auto type=static_cast<std::uint32_t>(memory.load(GuestAddress{info+3*unit+4},32));
        if(!remote || wide_text(remote).empty()){parm_error(arg(3),2);return finish(invalid_parameter);}
        if(type>3 && type!=0xffffffffU){parm_error(arg(3),4);return finish(invalid_parameter);}
        std::u16string account;
        if(level==2){const auto at=info+3*unit+16;const auto user=wide_text(memory.load(GuestAddress{at},width)),domain=wide_text(memory.load(GuestAddress{at+unit},width));account=domain.empty() || user.empty()?user:domain+u"\\"+user;}
        GuestScratch temporary(*this,memory,state);const auto resource=temporary.allocate(16+4*unit);const auto user=account.empty()?std::uint64_t{0}:temporary.text(account);
        if(!resource || (!account.empty() && !user))return finish(8);
        memory.fill(GuestAddress{resource},0,16+4*unit);memory.store(GuestAddress{resource+4},32,type==0?1U:type==1?2U:0U); // USE_DISKDEV→RESOURCETYPE_DISK、USE_SPOOLDEV→PRINT、其餘 ANY
        memory.store(GuestAddress{resource+16},width,local);memory.store(GuestAddress{resource+16+unit},width,remote);
        return finish(static_cast<std::uint32_t>(nested_service(state,memory,"mpr.dll","WNetAddConnection2W",{resource,password,user,0})));
    }
    if(name.starts_with("NetScheduleJob")){
        // AT 排程服務自 Windows 8 起移除，這組函式一律為 ERROR_NOT_SUPPORTED（改用 Task Scheduler）。輸出先歸零。
        if(name=="NetScheduleJobAdd"){if(!arg(1) || !arg(2))return finish(invalid_parameter);}
        else if(name=="NetScheduleJobEnum"){if(!arg(1) || !arg(3) || !arg(4))return finish(invalid_parameter);memory.store(GuestAddress{arg(1)},width,0);memory.store(GuestAddress{arg(3)},32,0);memory.store(GuestAddress{arg(4)},32,0);}
        else if(name=="NetScheduleJobGetInfo"){if(!arg(2))return finish(invalid_parameter);memory.store(GuestAddress{arg(2)},width,0);}
        return finish(not_supported);
    }
    if(name=="NetValidatePasswordPolicy"){
        // (ServerName, Qualifier, ValidationType, InputArg, OutputArg)：1 驗證、2 變更密碼、3 重設密碼。依目前的密碼原則
        // （NetUserModalsGet：無最短長度、無歷程、不鎖定、不過期）判定，並回傳呼叫端應保存的欄位。輸出以 NetValidatePasswordPolicyFree 釋放。
        const auto type=u32(2);const auto input=arg(3);if(type<1 || type>3 || !input || !arg(4))return finish(invalid_parameter);
        const unsigned persisted=x86_?40U:48U,output_size=x86_?44U:56U;memory.check(GuestAddress{arg(4)},unit,Access::Write);memory.store(GuestAddress{arg(4)},width,0);
        // NET_VALIDATE_PERSISTED_FIELDS：PresentFields、PasswordLastSet、BadPasswordTime、LockoutTime、BadPasswordCount、PasswordHistoryLength、PasswordHistory。
        memory.check(GuestAddress{input},persisted+(type==1?1U:2*unit+2*unit+2),Access::Read);
        const auto previous_bad=static_cast<std::uint32_t>(memory.load(GuestAddress{input+28},32));
        std::uint32_t present=0,status=nerr_success,bad_count=0;std::uint64_t last_set=0,bad_time=0;const auto now=runtime_.clock_ticks;
        const auto flag=[&](std::uint64_t offset){return memory.load(GuestAddress{input+offset},8)!=0;};
        const auto mismatch=[&]{status=bad_password;present=0x2U|0x8U;bad_time=now;bad_count=previous_bad+1;}; // BAD_PASSWORD_TIME｜BAD_PASSWORD_COUNT
        if(type==1){if(!flag(persisted))mismatch();else if(previous_bad)present=0x8U;}
        else{
            const std::uint64_t after_hash=persisted+2*unit+2*unit; // ClearPassword、UserAccountName、HashedPassword｛Length、Hash｝
            if(!memory.load(GuestAddress{input+persisted},width))return finish(invalid_parameter);
            if(type==2){if(!flag(after_hash))mismatch();else{present=0x1U|(previous_bad?0x8U:0U);last_set=now;}}
            else{present=0x1U;last_set=flag(after_hash)?0:now;if(flag(after_hash+1))present|=0x4U|0x8U;} // PasswordMustChangeAtNextLogon、ClearLockout
        }
        std::vector<std::uint8_t> block(output_size);const auto put=[&](std::size_t at,std::uint64_t value,unsigned bytes){for(unsigned i=0;i<bytes;++i)block[at+i]=static_cast<std::uint8_t>(value>>(i*8));};
        put(0,present,4);put(4,last_set,8);put(12,bad_time,8);put(28,bad_count,4);put(persisted,status,4);
        const auto address=allocate_heap(memory,block.size());if(!address)return finish(8);
        memory.write(GuestAddress{address},block);memory.store(GuestAddress{arg(4)},width,address);return finish(nerr_success);
    }
    if(name=="NetValidatePasswordPolicyFree"){
        // (OutputArg)：釋放並清除指標。
        if(!arg(0))return finish(invalid_parameter);memory.check(GuestAddress{arg(0)},unit,Access::Write);
        if(const auto block=memory.load(GuestAddress{arg(0)},width)){(void)free_heap(memory,block,state);memory.store(GuestAddress{arg(0)},width,0);}
        return finish(nerr_success);
    }
    if(name=="NetpNetBiosStatusToApiStatus"){
        // NCB 回傳碼對應到 NET_API_STATUS。
        switch(u32(0)&0xffU){
        case 0x00:return finish(nerr_success);
        case 0x09:return finish(2105);  // NRC_NORES → NERR_NoNetworkResource
        case 0x0d:return finish(2200);  // NRC_DUPNAME → NERR_AlreadyLoggedOn
        case 0x0e:return finish(2277);  // NRC_NAMTFUL → NERR_TooManyNames
        case 0x0f:return finish(2298);  // NRC_ACTSES → NERR_DeleteLater
        case 0x12:return finish(51);    // NRC_REMTFUL → ERROR_REM_NOT_LIST
        case 0x14:return finish(2273);  // NRC_NOCALL → NERR_NameNotFound
        case 0x15:case 0x17:return finish(invalid_parameter); // NRC_NOWILD、NRC_NAMERR
        case 0x16:case 0x19:return finish(2297); // NRC_INUSE、NRC_NAMCONF → NERR_DuplicateName
        default:return finish(2136);    // NERR_NetworkError
        }
    }
    if(name=="I_NetNameValidate" || name=="I_NetNameCompare"){
        // I_NetNameValidate(ServerName, Name, NameType, Flags)、I_NetNameCompare(ServerName, Name1, Name2, NameType, Flags)。
        // 名稱種類：1 使用者（20）、2 密碼（256）、3 群組（256）、4 電腦（15）、5 事件（16）、6 網域（15）、7 服務（80）、8 網路（15）、
        // 9 共用（80）、10 訊息（15）、11 訊息目的（15）、12 共用密碼（8）、13 工作群組（15）；括號內為長度上限。
        const bool compare=name=="I_NetNameCompare";const auto type=u32(compare?3:2),flags=u32(compare?4:3);
        static constexpr std::uint16_t limits[]{0,20,256,256,15,16,15,80,15,80,15,15,8,15};
        if(type<1 || type>13 || (flags&~0x80000000U))return finish(invalid_parameter);
        const auto valid=[&](const std::u16string& text){
            if(text.empty() || text.size()>limits[type])return type==2 || type==12?text.size()<=limits[type]:false;
            if(type==2 || type==12)return true;
            bool only_dots=true;for(const auto c:text){if(c<32 || std::u16string_view(u"\"/\\[]:|<>+=;,?*").find(c)!=std::u16string_view::npos)return false;if(c!=u'.' && c!=u' ')only_dots=false;}
            if(only_dots)return false;
            return !((type==4 || type==6 || type==13) && (text.front()==u' ' || text.back()==u' '));
        };
        const auto first=wide_text(arg(1));if(!arg(1) || !valid(first))return finish(invalid_name);
        if(!compare)return finish(nerr_success);
        const auto second=wide_text(arg(2));if(!arg(2) || !valid(second))return finish(invalid_name);
        // 密碼區分大小寫；其餘名稱不分大小寫。回傳 0 表示相同。
        const auto a=type==2 || type==12?first:folded(first),b=type==2 || type==12?second:folded(second);
        return finish(a==b?0U:a<b?0xffffffffU:1U);
    }
}
