if(const auto* entry=service.family=="msvcp90.dll"?msvcp90_string::binding(symbol):
       msvcp90_string::query_provider(service.family)?msvcp90_string::query_binding(symbol):nullptr){
    using namespace msvcp90_string;
    const unsigned p=x86_?4U:8U,e=entry->element;
    const auto bits=static_cast<std::uint8_t>(p*8),cbits=static_cast<std::uint8_t>(e*8);
    const bool shared=service.family=="msvcp60.dll";
    const std::uint64_t npos=x86_?UINT32_MAX:UINT64_MAX,limit=msvcp_string_abi::maximum(npos,e,shared),small=16/e-1;
    const unsigned storage=shared?p:16;
    const auto pointer=[&](std::uint64_t at){return memory.load(GuestAddress{at},bits);};
    const auto put=[&](std::uint64_t at,std::uint64_t value){memory.store(GuestAddress{at},bits,value);};
    const auto size=[&](std::uint64_t o){return pointer(o+p+storage);};
    const auto capacity=[&](std::uint64_t o){return pointer(o+2*p+storage);};
    const auto data=[&](std::uint64_t o){return shared || capacity(o)>small?pointer(o+p):o+p;};
    const auto self=entry->member?(x86_?state.reg(Gpr::Rcx)&UINT32_MAX:arg(0)):0;
    const auto a=[&](unsigned i){return arg(i+(!x86_ && entry->member?1U:0U));};
    const auto done=[&](std::uint64_t value)->std::optional<std::uint32_t>{arg.return_to(state,value);return {};};
    const auto length_error=[] {throw MsvcExceptionKind::LengthError;};
    const auto range_error=[] {throw MsvcExceptionKind::OutOfRange;};
#include "msvcp_string_storage_host.inc"
    using Text=std::vector<std::uint16_t>;
    try {
        const auto read=[&](std::uint64_t at,std::uint64_t n){
            if(n>limit)length_error();memory.check(GuestAddress{at},static_cast<std::size_t>(n*e),Access::Read);
            Text text(static_cast<std::size_t>(n));for(std::size_t i=0;i<text.size();++i)text[i]=static_cast<std::uint16_t>(memory.load(GuestAddress{at+i*e},cbits));return text;
        };
        const auto contents=[&](std::uint64_t o){const auto n=size(o);if(n>capacity(o))throw HostCallFault("VC9 字串長度超出容量");return read(data(o),n);};
        const auto sub=[&](Text value,std::uint64_t pos,std::uint64_t count){if(pos>value.size())range_error();count=std::min<std::uint64_t>(count,value.size()-pos);return Text(value.begin()+static_cast<std::ptrdiff_t>(pos),value.begin()+static_cast<std::ptrdiff_t>(pos+count));};
        const auto iterator=[&](std::uint64_t value){return x86_?std::array<std::uint64_t,2>{value&UINT32_MAX,value>>32}:std::array<std::uint64_t,2>{pointer(value),pointer(value+p)};};
        const unsigned explicit_args=entry->arguments-(!x86_ && entry->member?1U:0U);
        const auto storage_result=[&]<bool counted>() -> std::uint64_t {
            const msvcp_string_storage::String<counted,StringMemory> object{storage_memory,self};
            switch(entry->op){
            case Op::Construct:
                object.initialize();
                switch(entry->input){
                case Input::None:break;
                case Input::Text:object.assign_text(a(0));break;
                case Input::Span:object.assign_span(a(0),a(1));break;
                case Input::Fill:object.assign_fill(a(0),static_cast<unsigned>(a(1)));break;
                case Input::Range:object.assign_range(a(0),a(1));break;
                case Input::String:object.assign_slice(a(0),0,npos);break;
                case Input::Substring:object.assign_slice(a(0),a(1),a(2));break;
                case Input::Iterators:{
                    const auto left=iterator(a(0)),right=iterator(a(1));
                    object.assign_iterators(left[0],left[1],right[0],right[1]);break;
                }
                default:throw HostCallFault("字串建構參數不符");
                }
                return self;
            case Op::Destroy:object.tidy(true);return self;
            case Op::Tidy:object.tidy((a(0)&255U)!=0,explicit_args==2?a(1):0);break;
            case Op::Grow:return object.grow(a(0),(a(1)&255U)!=0);
            case Op::Eos:object.eos(a(0));break;
            case Op::CopyCapacity:object.copy_capacity(a(0),counted?0:a(1));break;
            case Op::Clear:object.eos(0);break;
            case Op::PushBack:object.push(static_cast<unsigned>(a(0)));break;
            case Op::Resize:object.resize(a(0),explicit_args==2?static_cast<unsigned>(a(1)):0);break;
            case Op::Reserve:object.reserve(a(0));break;
            case Op::Swap:object.swap(a(0));break;
            case Op::CharacterAssign:object.fill_at(a(0),a(1),static_cast<unsigned>(a(2)));break;
            default:throw HostCallFault("字串儲存操作不符");
            }
            return 0;
        };
        switch(entry->op){
        case Op::Construct:case Op::Destroy:case Op::Tidy:case Op::Grow:case Op::Eos:case Op::CopyCapacity:
        case Op::Clear:case Op::PushBack:case Op::Resize:case Op::Reserve:case Op::Swap:case Op::CharacterAssign:
            return done(shared?storage_result.template operator()<true>():storage_result.template operator()<false>());
        case Op::Assign:case Op::Append:case Op::Insert:case Op::Replace:case Op::Erase:
        case Op::EraseIterator:case Op::InsertIterator:case Op::InsertRange:
        case Op::Concat:case Op::Substr:case Op::Copy:{
            struct Arguments {
                const decltype(a)& value;
                const decltype(iterator)& decode;
                std::uint64_t word(unsigned i) const {return value(i);}
                StringIterator<std::uint64_t> iter(unsigned i) const {
                    const auto pair=decode(value(i));return {pair[0],pair[1]};
                }
            } args{a,iterator};
            const auto form=shared?IteratorForm::Pointer:(service.family=="msvcp70.dll" || service.family=="msvcp71.dll")?
                IteratorForm::Thin:IteratorForm::Checked;
            const auto edit=[&]<bool counted>(){
                const StringEdit<counted,StringMemory> object{{storage_memory,self}};
                return object.apply(entry->op,entry->input,form,entry->iterator_range,entry->text_lhs,args);
            };
            return done(shared?edit.template operator()<true>():edit.template operator()<false>());
        }
        case Op::Size:return done(size(self));
        case Op::Capacity:return done(capacity(self));
        case Op::Empty:return done(size(self)==0);
        case Op::Maximum:return done(limit);
        case Op::InternalData:case Op::Data:{
            const auto buffer=data(self);
            if(buffer || !shared)return done(buffer);
            [[fallthrough]];
        }
        case Op::NullString:return done(builtin_constant_address("msvcp60.dll",msvcp_string_abi::empty_storage(e,x86_)).value);
        case Op::ReferenceCount:return done((a(0)-1)&npos);
        case Op::PointerSum:{const auto at=a(0);return done(at?(at+a(1)*e)&npos:0);}
        case Op::Distance:return done(msvcp_string_abi::distance(a(0),a(1),e)&npos);
        case Op::CheckedDistance:{
            const auto end=iterator(a(0)),begin=iterator(a(1));
            if(end[0]!=begin[0] || (!end[0] && end[1]))
                return invoke_runtime(state,memory,{"crt","_invalid_parameter_noinfo",0,0,0,0,true});
            return done(msvcp_string_abi::distance(end[1],begin[1],e)&npos);
        }
        case Op::Freeze:cow.freeze();return done(0);
        case Op::Split:cow.split();return done(0);
        case Op::At:case Op::Index:case Op::UncheckedIndex:{
            const auto pos=a(0);
            if(entry->op==Op::At && pos>=size(self))range_error();
            if(shared){
                if(entry->op==Op::Index && (!data(self) || (!entry->read_only && pos>size(self))))
                    return done(builtin_constant_address("msvcp60.dll",msvcp_string_abi::empty_storage(e,x86_)).value);
                if(!entry->read_only)cow.freeze();
            }else if(entry->op==Op::Index && service.family=="msvcp90.dll"){
                constexpr std::string_view operation="basic_string::operator[]";
                // 回呼可更換 handler、長度及緩衝區。重入時取回既有結果，避免重新檢查已變動的物件。
                if(service_callback::completed(this,threads_.current,operation,state) || pos>size(self))
                    return nested_continuation(state,memory,operation,
                    [this,service,self,p,e,bits,pos,npos](GuestState& s,GuestMemory& mem)->service_callback::Task<std::optional<std::uint32_t>>{
                        const auto callback=current_invalid_parameter_handler();
                        if(!callback)co_return invoke_runtime(s,mem,{"crt","_invalid_parameter_noinfo",0,0,0,0,true});
                        const WindowsCall call(s,mem,service);
                        (void)co_await service_callback::call(callback,{0,0,0,0,0});
                        const auto cap=mem.load(GuestAddress{self+2*p+16},bits);
                        const auto buffer=cap<16/e?self+p:mem.load(GuestAddress{self+p},bits);
                        call.return_to(s,(buffer+pos*e)&npos);co_return std::nullopt;
                    });
            }
            return done((data(self)+pos*e)&npos);
        }
        case Op::Begin:case Op::End:case Op::RBegin:case Op::REnd:{
            const bool past=entry->op==Op::End || entry->op==Op::RBegin;
            if(shared && !entry->read_only)cow.freeze();
            const auto buffer=data(self),address=buffer && past?(buffer+size(self)*e)&npos:buffer;
            if(shared && (entry->op==Op::Begin || entry->op==Op::End))return done(address);
            const auto output=a(0);
            if(service.family=="msvcp90.dll"){memory.check(GuestAddress{output},2*p,Access::Write);put(output,self);put(output+p,address);}
            else put(output,address);
            return done(output);
        }
        case Op::Inside:return done(a(0)>=data(self) && a(0)-data(self)<size(self)*e);
        case Op::Compare:
        case Op::Equal:case Op::NotEqual:case Op::Less:case Op::Greater:case Op::LessEqual:case Op::GreaterEqual:{
            struct View {std::uint64_t address,length;};
            const auto object_view=[&](std::uint64_t object){return View{data(object),size(object)};};
            const auto text_view=[&](std::uint64_t address){
                std::uint64_t n=0;
                while(memory.load(GuestAddress{(address+n*e)&npos},cbits))++n;
                return View{address,n};
            };
            const auto slice=[&](View s,std::uint64_t pos,std::uint64_t count){
                if(pos>s.length)range_error();
                return View{(s.address+pos*e)&npos,std::min(count,s.length-pos)};
            };
            View lhs{},rhs{};
            if(entry->member){
                const unsigned i=entry->substring_lhs?2:0;
                const auto source=a(i);
                switch(entry->input){
                case Input::Text:rhs=text_view(source);break;
                case Input::Span:rhs={source,a(i+1)};break;
                case Input::String:rhs=object_view(source);break;
                case Input::Substring:rhs=slice(object_view(source),a(i+1),a(i+2));break;
                default:throw HostCallFault("字串比較引數型態無效");
                }
                lhs=object_view(self);
                if(entry->substring_lhs)lhs=slice(lhs,a(0),a(1));
            }else{
                lhs=entry->text_lhs?text_view(a(0)):object_view(a(0));
                rhs=entry->input==Input::Text && !entry->text_lhs?text_view(a(1)):object_view(a(1));
            }
            const int c=msvcp_string_compare::order(lhs.length,rhs.length,
                [&](auto i){return memory.load(GuestAddress{(lhs.address+i*e)&npos},cbits);},
                [&](auto i){return memory.load(GuestAddress{(rhs.address+i*e)&npos},cbits);});
            switch(entry->op){
            case Op::Equal:return done(c==0);case Op::NotEqual:return done(c!=0);
            case Op::Less:return done(c<0);case Op::Greater:return done(c>0);
            case Op::LessEqual:return done(c<=0);case Op::GreaterEqual:return done(c>=0);
            default:return done(static_cast<std::uint32_t>(c));
            }
        }
        case Op::CopySafe:{
            auto value=sub(contents(self),a(3),a(2));
            if(!value.empty() && (!a(0) || a(1)<value.size())){
                if(a(0) && a(1))memory.fill(GuestAddress{a(0)},0,static_cast<std::size_t>(a(1)*e));
                memory.store(GuestAddress{runtime_.errno_cell},32,a(0)?34:22);
                if(const auto handler=current_invalid_parameter_handler()){start_callbacks(state,memory,{{handler,{0,0,0,0,0}}},Continuation::Return,value.size());return std::nullopt;}
                return 0xc0000417U;
            }
            memory.check(GuestAddress{a(0)},value.size()*e,Access::Write);for(std::size_t i=0;i<value.size();++i)memory.store(GuestAddress{a(0)+i*e},cbits,value[i]);return done(value.size());
        }
        case Op::Allocator:return done(a(0)); // std::allocator 沒有需要複製的成員。
        case Op::Find:case Op::RFind:case Op::FirstOf:case Op::LastOf:case Op::FirstNotOf:case Op::LastNotOf:{
            const auto load_unit=[&](std::uint64_t at,std::uint64_t i){return memory.load(GuestAddress{(at+i*e)&npos},cbits);};
            const auto value=data(self),argument=a(0);
            auto source=argument;
            std::uint64_t count=0;
            switch(entry->input){
            case Input::Character:count=1;break;
            case Input::Span:count=a(2);break;
            case Input::String:source=data(argument);count=size(argument);break;
            case Input::Text:while(load_unit(source,count))++count;break;
            default:throw HostCallFault("字串搜尋引數型態無效");
            }
            const auto unit=argument&(e==1?255U:65535U);
            return done(msvcp_string_search::locate(search_mode(entry->op),size(self),a(1),count,
                [&](auto i){return load_unit(value,i);},
                [&](auto i){return entry->input==Input::Character?unit:load_unit(source,i);}));
        }
        }
    }catch(MsvcExceptionKind kind){
        if(kind==MsvcExceptionKind::OutOfRange || kind==MsvcExceptionKind::LengthError)throw_string_error(kind);
        else throw_msvc_exception(state,memory,service,kind);
        return std::nullopt;
    }
    catch(const std::bad_alloc&){throw_msvc_exception(state,memory,service,MsvcExceptionKind::BadAlloc);return std::nullopt;}
    catch(const std::length_error&){throw_string_error(MsvcExceptionKind::LengthError);return std::nullopt;}
    throw HostCallFault("VC9 字串操作缺少處理");
}
