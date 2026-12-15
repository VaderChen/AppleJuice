// snmpapi.dll 的 SNMP 公用函式（snmp.h，結構 4 位元組對齊）：
//   AsnOctetString｛BYTE* stream; UINT length; BOOL dynamic｝          x86 12／x64 16
//   AsnObjectIdentifier｛UINT idLength; UINT* ids｝                    x86 8／x64 12（ids 在 +4）
//   AsnAny｛BYTE asnType; union asnValue（+4）｝                        x86 16／x64 20
//   SnmpVarBind｛AsnObjectIdentifier name; AsnAny value｝              x86 24／x64 32
//   SnmpVarBindList｛SnmpVarBind* list; UINT len｝
// 記憶體以程序堆積配置（SnmpUtilMemAlloc／Free／ReAlloc 相同來源）。複製類回傳 SNMPAPI_NOERROR 1／SNMPAPI_ERROR 0。
if(service.family=="snmpapi.dll"){
    const WindowsCall call(state,memory,service);const auto name=service.symbol;
    const auto done=[&](std::uint64_t value){call.return_to(state,value);return std::optional<std::uint32_t>{};};
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const std::uint64_t octets_size=x86_?12U:16U,oid_size=x86_?8U:12U,any_size=x86_?16U:20U,bind_size=oid_size+any_size;
    const auto u32=[&](std::uint64_t at){return static_cast<std::uint32_t>(memory.load(GuestAddress{at},32));};
    const auto pointer=[&](std::uint64_t at){return memory.load(GuestAddress{at},bits);};
    const auto zero=[&](std::uint64_t at,std::uint64_t size){memory.write(GuestAddress{at},std::vector<std::uint8_t>(static_cast<std::size_t>(size)));};
    constexpr std::uint32_t limit=1U<<24;
    // 各型別的深層複製與釋放；失敗時目的端保持清空。
    const auto oid_free=[&](std::uint64_t oid){if(!oid)return;if(const auto ids=pointer(oid+4))(void)free_heap(memory,ids,state);zero(oid,oid_size);};
    const auto oid_copy=[&](std::uint64_t target,std::uint64_t source)->bool{
        if(!target)return false;zero(target,oid_size);if(!source)return true;
        const auto count=u32(source);const auto ids=pointer(source+4);if(!count || !ids)return true;if(count>limit/4)return false;
        std::vector<std::uint8_t> bytes(count*4);memory.read(GuestAddress{ids},bytes);
        const auto block=allocate_heap(memory,bytes.size());if(!block)return false;
        memory.write(GuestAddress{block},bytes);memory.store(GuestAddress{target},32,count);memory.store(GuestAddress{target+4},bits,block);return true;};
    const auto octets_free=[&](std::uint64_t octets){if(!octets)return;if(u32(octets+unit+4))if(const auto stream=pointer(octets))(void)free_heap(memory,stream,state);zero(octets,octets_size);};
    const auto octets_copy=[&](std::uint64_t target,std::uint64_t source)->bool{
        if(!target)return false;zero(target,octets_size);if(!source)return true;
        const auto length=u32(source+unit);const auto stream=pointer(source);if(!length || !stream)return true;if(length>limit)return false;
        std::vector<std::uint8_t> bytes(length);memory.read(GuestAddress{stream},bytes);
        const auto block=allocate_heap(memory,length);if(!block)return false;
        memory.write(GuestAddress{block},bytes);memory.store(GuestAddress{target},bits,block);memory.store(GuestAddress{target+unit},32,length);memory.store(GuestAddress{target+unit+4},32,1);return true;};
    const auto string_type=[](std::uint8_t type){return type==0x03 || type==0x04 || type==0x30 || type==0x40 || type==0x44;}; // BITS、OCTETSTRING、SEQUENCE、IPADDRESS、OPAQUE
    const auto any_free=[&](std::uint64_t any){if(!any)return;const auto type=static_cast<std::uint8_t>(memory.load(GuestAddress{any},8));
        if(type==0x06)oid_free(any+4);else if(string_type(type))octets_free(any+4);zero(any,any_size);memory.store(GuestAddress{any},8,0x05);}; // 釋放後為 ASN_NULL
    const auto any_copy=[&](std::uint64_t target,std::uint64_t source)->bool{
        if(!target)return false;zero(target,any_size);memory.store(GuestAddress{target},8,0x05);if(!source)return true;
        const auto type=static_cast<std::uint8_t>(memory.load(GuestAddress{source},8));bool copied=true;
        if(type==0x06)copied=oid_copy(target+4,source+4);
        else if(string_type(type))copied=octets_copy(target+4,source+4);
        else{std::vector<std::uint8_t> bytes(static_cast<std::size_t>(any_size-4));memory.read(GuestAddress{source+4},bytes);memory.write(GuestAddress{target+4},bytes);}
        if(copied)memory.store(GuestAddress{target},8,type);return copied;};
    const auto bind_free=[&](std::uint64_t bind){if(!bind)return;oid_free(bind);any_free(bind+oid_size);};
    const auto bind_copy=[&](std::uint64_t target,std::uint64_t source)->bool{
        if(!target)return false;zero(target,bind_size);memory.store(GuestAddress{target+oid_size},8,0x05);if(!source)return true;
        if(!oid_copy(target,source))return false;if(!any_copy(target+oid_size,source+oid_size)){oid_free(target);return false;}return true;};
    const auto ids_text=[&](std::uint64_t ids,std::uint32_t count){std::string text;
        for(std::uint32_t i=0;i<count && text.size()<240;++i){if(i)text+='.';text+=std::to_string(u32(ids+i*4));}return text;};
    const auto compare=[](std::uint32_t a,std::uint32_t b){return a<b?-1:a>b?1:0;};
    try{
        if(name=="SnmpUtilMemAlloc")return done(allocate_heap(memory,std::max<std::uint32_t>(static_cast<std::uint32_t>(call(0)),1U)));
        if(name=="SnmpUtilMemFree"){if(call(0))(void)free_heap(memory,call(0),state);return done(0);}
        if(name=="SnmpUtilMemReAlloc")return done(call(0)?reallocate_heap(memory,call(0),static_cast<std::uint32_t>(call(1)),state):allocate_heap(memory,std::max<std::uint32_t>(static_cast<std::uint32_t>(call(1)),1U)));
        if(name=="SnmpUtilOidCpy")return done(oid_copy(call(0),call(1))?1U:0U);
        if(name=="SnmpUtilOidFree"){oid_free(call(0));return done(0);}
        if(name=="SnmpUtilOidAppend"){
            // (pOidDst, pOidSrc)：把來源的子識別碼接到目的端之後。
            if(!call(0))return done(0);if(!call(1))return done(1);
            const auto have=u32(call(0)),extra=u32(call(1));if(!extra)return done(1);if(have>limit/4 || extra>limit/4)return done(0);
            std::vector<std::uint8_t> bytes((have+extra)*4);
            if(have)memory.read(GuestAddress{pointer(call(0)+4)},std::span(bytes.data(),have*4));
            memory.read(GuestAddress{pointer(call(1)+4)},std::span(bytes.data()+have*4,extra*4));
            const auto block=allocate_heap(memory,bytes.size());if(!block)return done(0);
            memory.write(GuestAddress{block},bytes);if(const auto old=pointer(call(0)+4))(void)free_heap(memory,old,state);
            memory.store(GuestAddress{call(0)},32,have+extra);memory.store(GuestAddress{call(0)+4},bits,block);return done(1);
        }
        if(name=="SnmpUtilOidCmp" || name=="SnmpUtilOidNCmp"){
            // 逐一比較子識別碼；NCmp 最多比較 n 個。前綴相同時較短者較小。
            const auto a=call(0),b=call(1);const auto count_a=a?u32(a):0U,count_b=b?u32(b):0U;
            const auto most=name=="SnmpUtilOidNCmp"?static_cast<std::uint32_t>(call(2)):UINT32_MAX;
            const auto shared=std::min({count_a,count_b,most});const auto ids_a=a?pointer(a+4):0,ids_b=b?pointer(b+4):0;
            for(std::uint32_t i=0;i<shared;++i)if(const auto order=compare(u32(ids_a+i*4),u32(ids_b+i*4)))return done(static_cast<std::uint32_t>(order));
            return done(static_cast<std::uint32_t>(shared==most?0:compare(count_a,count_b)));
        }
        if(name=="SnmpUtilOctetsCpy")return done(octets_copy(call(0),call(1))?1U:0U);
        if(name=="SnmpUtilOctetsFree"){octets_free(call(0));return done(0);}
        if(name=="SnmpUtilOctetsCmp" || name=="SnmpUtilOctetsNCmp"){
            const auto a=call(0),b=call(1);const auto length_a=a?u32(a+unit):0U,length_b=b?u32(b+unit):0U;
            const auto most=name=="SnmpUtilOctetsNCmp"?static_cast<std::uint32_t>(call(2)):UINT32_MAX;
            const auto shared=std::min({length_a,length_b,most});const auto stream_a=a?pointer(a):0,stream_b=b?pointer(b):0;
            for(std::uint32_t i=0;i<shared;++i)if(const auto order=compare(static_cast<std::uint32_t>(memory.load(GuestAddress{stream_a+i},8)),static_cast<std::uint32_t>(memory.load(GuestAddress{stream_b+i},8))))return done(static_cast<std::uint32_t>(order));
            return done(static_cast<std::uint32_t>(shared==most?0:compare(length_a,length_b)));
        }
        if(name=="SnmpUtilAsnAnyCpy")return done(any_copy(call(0),call(1))?1U:0U);
        if(name=="SnmpUtilAsnAnyFree"){any_free(call(0));return done(0);}
        if(name=="SnmpUtilVarBindCpy")return done(bind_copy(call(0),call(1))?1U:0U);
        if(name=="SnmpUtilVarBindFree"){bind_free(call(0));return done(0);}
        if(name=="SnmpUtilVarBindListFree"){
            if(!call(0))return done(0);const auto list=pointer(call(0));const auto count=u32(call(0)+unit);
            if(list){for(std::uint32_t i=0;i<count && i<limit/32;++i)bind_free(list+i*bind_size);(void)free_heap(memory,list,state);}
            memory.store(GuestAddress{call(0)},bits,0);memory.store(GuestAddress{call(0)+unit},32,0);return done(0);
        }
        if(name=="SnmpUtilVarBindListCpy"){
            if(!call(0))return done(0);memory.store(GuestAddress{call(0)},bits,0);memory.store(GuestAddress{call(0)+unit},32,0);
            if(!call(1))return done(1);const auto source=pointer(call(1));const auto count=u32(call(1)+unit);
            if(!count || !source)return done(1);if(count>limit/32)return done(0);
            const auto block=allocate_heap(memory,count*bind_size);if(!block)return done(0);
            zero(block,count*bind_size);
            for(std::uint32_t i=0;i<count;++i)if(!bind_copy(block+i*bind_size,source+i*bind_size)){
                for(std::uint32_t j=0;j<i;++j)bind_free(block+j*bind_size);(void)free_heap(memory,block,state);return done(0);}
            memory.store(GuestAddress{call(0)},bits,block);memory.store(GuestAddress{call(0)+unit},32,count);return done(1);
        }
        if(name=="SnmpUtilOidToA" || name=="SnmpUtilIdsToA"){
            // 回傳函式內部的靜態緩衝區（256 位元組，下次呼叫覆寫）；空指標為 "<null oid>"。
            static std::mutex lock;static std::uint64_t buffer=0;const std::lock_guard guard(lock);
            if(!buffer || !memory.query(GuestAddress{buffer})){buffer=allocate_heap(memory,256);if(!buffer)return done(0);}
            std::string text="<null oid>";
            if(name=="SnmpUtilOidToA"){if(call(0))text=ids_text(pointer(call(0)+4),u32(call(0)));}
            else if(call(0))text=ids_text(call(0),static_cast<std::uint32_t>(call(1)));
            text.resize(std::min<std::size_t>(text.size(),255));
            std::vector<std::uint8_t> bytes(text.begin(),text.end());bytes.push_back(0);memory.write(GuestAddress{buffer},bytes);return done(buffer);
        }
        if(name=="SnmpUtilPrintOid" || name=="SnmpUtilPrintAsnAny"){
            // 把內容寫到標準輸出。
            std::string text;
            if(name=="SnmpUtilPrintOid"){if(call(0))text=ids_text(pointer(call(0)+4),u32(call(0)));}
            else if(call(0)){const auto type=static_cast<std::uint8_t>(memory.load(GuestAddress{call(0)},8));const auto value=call(0)+4;
                if(type==0x02)text="Integer32 "+std::to_string(static_cast<std::int32_t>(u32(value)));
                else if(type==0x41)text="Counter32 "+std::to_string(u32(value));
                else if(type==0x42)text="Gauge32 "+std::to_string(u32(value));
                else if(type==0x43)text="TimeTicks "+std::to_string(u32(value));
                else if(type==0x47)text="Unsigned32 "+std::to_string(u32(value));
                else if(type==0x46)text="Counter64 "+std::to_string(memory.load(GuestAddress{value},64));
                else if(type==0x06)text="ObjectID "+ids_text(pointer(value+4),u32(value));
                else if(type==0x05)text="Null value";
                else if(string_type(type)){text=type==0x40?"IpAddress ":type==0x04?"String ":type==0x03?"Bits ":type==0x30?"Sequence ":"Opaque ";
                    const auto stream=pointer(value);const auto length=std::min<std::uint32_t>(u32(value+unit),1024U);
                    for(std::uint32_t i=0;i<length;++i){const auto byte=static_cast<unsigned>(memory.load(GuestAddress{stream+i},8));
                        if(type==0x40){if(i)text+='.';text+=std::to_string(byte);}
                        else if(type==0x04 && byte>=0x20 && byte<0x7f)text+=static_cast<char>(byte);
                        else{constexpr char digits[]="0123456789abcdef";text+=digits[byte>>4];text+=digits[byte&15U];}}}
                else text="Invalid type "+std::to_string(type);
                text+="\n";
            }
            if(!text.empty()){
                const auto block=allocate_heap(memory,text.size()+8);
                if(block){memory.write(GuestAddress{block+8},std::span(reinterpret_cast<const std::uint8_t*>(text.data()),text.size()));
                    const auto output=nested_service(state,memory,"kernel32.dll","GetStdHandle",{x86_?0xfffffff5ULL:0xfffffffffffffff5ULL});
                    if(output && output!=(x86_?0xffffffffULL:~0ULL))(void)nested_service(state,memory,"kernel32.dll","WriteFile",{output,block+8,text.size(),block,0});
                    (void)free_heap(memory,block,state);}
            }
            return done(0);
        }
        // 診斷記錄：SnmpSvcSetLogLevel(SNMP_LOG_SILENT 0～SNMP_LOG_VERBOSE 5)、SnmpSvcSetLogType(SNMP_OUTPUT_TO_* 位元)，各程序獨立；預設靜默、輸出到偵錯器。
        // SnmpUtilDbgPrint(INT nLogLevel, LPSTR szFormat, ...)（WINAPIV）：等級在 1 與目前設定之間才以 _vsnprintf 格式化（512 位元組），
        // 送往主控台（SNMP_OUTPUT_TO_CONSOLE，標準輸出）與偵錯器（SNMP_OUTPUT_TO_DEBUGGER，OutputDebugStringA）。
        // 限制：SNMP_OUTPUT_TO_LOGFILE 與 SNMP_OUTPUT_TO_EVENTLOG 沒有對應的記錄檔與事件來源，不輸出。
        static std::mutex log_guard;static std::map<const WindowsServices*,std::pair<std::int32_t,std::int32_t>> log_settings; // {等級, 輸出位元}
        if(name=="SnmpSvcSetLogLevel" || name=="SnmpSvcSetLogType"){
            const std::lock_guard lock(log_guard);auto& setting=log_settings.try_emplace(this,0,8).first->second;
            (name=="SnmpSvcSetLogLevel"?setting.first:setting.second)=static_cast<std::int32_t>(call(0));return done(0);
        }
        if(name=="SnmpUtilDbgPrint"){
            std::pair<std::int32_t,std::int32_t> setting{0,8};{const std::lock_guard lock(log_guard);if(const auto found=log_settings.find(this);found!=log_settings.end())setting=found->second;}
            const auto level=static_cast<std::int32_t>(call(0));const bool console=(setting.second&1)!=0,debugger=(setting.second&8)!=0;
            if(level<1 || level>setting.first || !call(1) || (!console && !debugger))return done(0);
            // 變動參數的串列：x86 在堆疊上接續；x64 先把暫存器部分寫回呼叫者保留的 home 區，使 va_list 連續。
            std::uint64_t list=0;
            if(x86_)list=state.reg(Gpr::Rsp)+4+4*2;
            else {const auto sp=state.reg(Gpr::Rsp);memory.store(GuestAddress{sp+8+8*2},64,state.reg(Gpr::R8));memory.store(GuestAddress{sp+8+8*3},64,state.reg(Gpr::R9));list=sp+8+8*2;}
            const auto format=call(1);
            return nested_continuation(state,memory,"SnmpUtilDbgPrint",[this,service,format,list,console,debugger](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
                const WindowsCall result(s,m,service);
                const auto buffer=allocate_heap(m,520);if(!buffer){result.return_to(s,0);co_return std::nullopt;}
                struct ReleaseBuffer {WindowsServices& self;GuestState& state;GuestMemory& memory;std::uint64_t address;
                    ~ReleaseBuffer(){(void)self.free_heap(memory,address,state);}} release_buffer{*this,s,m,buffer};
                m.store(GuestAddress{buffer+511},8,0);
                (void)co_await service_callback::call(resolve("crt","_vsnprintf").value,{buffer,511,format,list});
                m.store(GuestAddress{buffer+511},8,0);
                if(debugger)(void)co_await service_callback::call(resolve("kernel32.dll","OutputDebugStringA").value,{buffer});
                if(console){
                    const auto length=read_ansi(m,buffer,512).size();const auto output=nested_service(s,m,"kernel32.dll","GetStdHandle",{x86_?0xfffffff5ULL:0xfffffffffffffff5ULL});
                    if(length && output && output!=(x86_?0xffffffffULL:~0ULL))(void)nested_service(s,m,"kernel32.dll","WriteFile",{output,buffer,length,buffer+512,0});
                }
                result.return_to(s,0);co_return std::nullopt;
            });
        }
        if(name=="SnmpSvcInitUptime" || name=="SnmpSvcGetUptime"){
            // 代理程式啟動後經過的時間（百分之一秒）；InitUptime 記下起點並回傳當時的系統滴答數。
            static std::mutex lock;static std::uint64_t start=0;static bool started=false;const std::lock_guard guard(lock);
            const auto now=runtime_.host_clock?detail::monotonic_ticks():runtime_.clock_ticks; // 100 奈秒
            if(name=="SnmpSvcInitUptime"){start=now;started=true;return done(static_cast<std::uint32_t>(now/10000));}
            if(!started){start=now;started=true;}
            return done(static_cast<std::uint32_t>((now-start)/100000));
        }
        throw HostCallFault("未知的 snmpapi 入口");
    }catch(const MemoryFault&){return done(0);}
}
