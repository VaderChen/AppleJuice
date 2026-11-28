// 呼叫端已持有 CRT locale 鎖。靜態 _Locimp_ctor 只負責 facet 陣列，
// 成員建構子已經依該版 CRT 的 std::string 或 _Yarn 版面初始化名稱與基底。
const bool body=op==Op::CopyBody,allocate=op==Op::NewCopy;
const auto target=allocate?allocate_heap(m,object_size):body?value:self;
if(!target && allocate)throw std::bad_alloc{};
const auto name_at=target+4*p+8;
MsvcpStringMemory strings{*this,m,cpu,p,1,x86_?UINT32_MAX:UINT64_MAX};
const msvcp_string_storage::String<false,MsvcpStringMemory> label{strings,name_at};
std::uint64_t array=0,held=0,text=0;
bool label_initialized=false;
std::exception_ptr error;
try{
    m.check(GuestAddress{copy_source},body?4*p:object_size,Access::Read);
    m.check(GuestAddress{target},body?4*p:object_size,Access::Write);
    const auto count=mem.pointer(copy_source+3*p),src=mem.pointer(copy_source+2*p);
    if(count>GuestMemory::maximum_capacity/p)throw std::bad_alloc{};
    if(count){
        m.check(GuestAddress{src},count*p,Access::Read);
        array=allocate_heap(m,count*p);if(!array)throw std::bad_alloc{};
        m.move(GuestAddress{array},GuestAddress{src},count*p);
    }
    if(!body){
        if(compact){
            const auto source_name=mem.pointer(copy_source+4*p+8);
            if(source_name){
                text=crt_duplicate_string(m,source_name);
                if(!text)throw std::bad_alloc{};
            }
            mem.put_pointer(name_at,text);m.store(GuestAddress{name_at+p},8,0);
        }else{
            label.initialize();label_initialized=true;
            label.assign_slice(copy_source+4*p+8,0,UINT64_MAX);
        }
        mem.put_pointer(target,imp_table);mem.put_pointer(target+p,1);
        mem.put_pointer(target+3*p,count);
        m.store(GuestAddress{target+4*p},32,static_cast<std::uint32_t>(mem.count(copy_source+4*p)));
        m.store(GuestAddress{target+4*p+4},8,mem.byte(copy_source+4*p+4));
    }
    for(;held<count;++held){
        const auto facet=mem.pointer(array+held*p);
        if(!facet)continue;
        if(ver<110)msvcp_streambuf::adjust_legacy_reference(mem,facet,true);
        else{
            GuestCallback cb{mem.pointer(mem.pointer(facet)+p),{facet}};
            cb.x86_register_arguments=x86_?1:0;cb.exception_policy=GuestExceptionPolicy::NoexceptCpp;
            (void)co_await service_callback::call_native(std::move(cb));
        }
    }
    if(!body && ver>=120)msvcp100_->owned_locale_imps.insert(target);
    mem.put_pointer(target+2*p,array);
    result=body?0:target;
}catch(...){error=std::current_exception();}
if(error){
    while(held)(void)co_await retire(mem.pointer(array+(--held)*p));
    if(array)(void)free_heap(m,array,cpu);
    if(label_initialized)label.tidy(true);
    if(text)(void)free_heap(m,text,cpu);
    if(allocate)(void)free_heap(m,target,cpu);
    std::rethrow_exception(error);
}
