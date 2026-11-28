// MRU 的登錄格位固定，排序則獨立保存。比較回呼的字元編碼取決於建立清單時使用的 ABI。
if(service.family=="internal-comctl-mru" || name=="CreateMRUListW" || name=="FreeMRUList" ||
   name=="EnumMRUListW" || name=="AddMRUStringW"){
    const auto wide_buffer=[&](std::u16string_view text){
        const auto bytes=utf16_bytes(text);
        const auto address=scratch(bytes.size());m.write(GuestAddress{address},bytes);return address;
    };
    const auto raw_buffer=[&](std::span<const std::uint8_t> bytes){
        const auto address=scratch(bytes.size()+2);m.write(GuestAddress{address},bytes);return address;
    };
    const auto as_wide=[](std::span<const std::uint8_t> bytes){
        std::u16string result;
        for(std::size_t i=0;i+1<bytes.size();i+=2){
            const auto c=static_cast<char16_t>(bytes[i]|(bytes[i+1]<<8));
            if(!c)break;
            result.push_back(c);
        }
        return result;
    };
    const bool ansi=name.ends_with('A');
    const auto bits=static_cast<std::uint8_t>(unit*8);
    if(name.starts_with("CreateMRUList")){
        const auto info=call(0);
        if(!info)co_return finish(0);
        const auto fields=info+(x86_?12:16);
        const auto root=m.load(GuestAddress{fields},bits),subkey=m.load(GuestAddress{fields+unit},bits);
        GuiMruList list;
        list.max=static_cast<std::uint32_t>(std::min(m.load(GuestAddress{info+4},32),static_cast<std::uint64_t>(list.slots.size())));
        list.flags=static_cast<std::uint32_t>(m.load(GuestAddress{info+8},32));
        if(!root || !subkey || !list.max || (list.flags&~3U))co_return finish(0);
        list.compare=m.load(GuestAddress{fields+2*unit},bits);
        list.ansi_compare=ansi;
        const auto opened=scratch(unit);
        if(api("advapi32.dll",ansi?"RegCreateKeyExA":"RegCreateKeyExW",{root,subkey,0,0,0,3,0,opened,0}))co_return finish(0);
        list.key=m.load(GuestAddress{opened},bits);
        const auto type=scratch(4),length=scratch(4);
        const auto read_value=[&](std::u16string_view key,unsigned expected)->std::optional<std::vector<std::uint8_t>>{
            const auto label=wide_buffer(key);
            if(api("advapi32.dll","RegQueryValueExW",{list.key,label,0,type,0,length}) ||
               m.load(GuestAddress{type},32)!=expected)return std::nullopt;
            const auto bytes=m.load(GuestAddress{length},32);
            if(bytes>output_limit)return std::nullopt;
            const auto buffer=scratch(bytes);
            if(api("advapi32.dll","RegQueryValueExW",{list.key,label,0,type,buffer,length}))return std::nullopt;
            std::vector<std::uint8_t> value(bytes);m.read(GuestAddress{buffer},value);return value;
        };
        if(const auto order=read_value(u"MRUList",1)){
            for(const auto letter:as_wide(*order)){
                if(letter<u'a' || letter>=u'a'+list.max || list.order.find(letter)!=list.order.npos)continue;
                if(auto item=read_value(std::u16string(1,letter),(list.flags&1U)?3:1)){
                    list.slots[letter-u'a']=std::move(*item);list.order.push_back(letter);
                }
            }
        }
        const auto handle=gui_.next_object++;
        gui_.mru_lists.emplace(handle,std::move(list));
        co_return finish(handle);
    }
    const auto handle=call(0);
    const auto found=gui_.mru_lists.find(handle);
    if(found==gui_.mru_lists.end())co_return finish(name=="DelMRUString"?0:UINT32_MAX);
    auto& list=found->second;
    const bool binary=(list.flags&1U)!=0,cached=(list.flags&2U)!=0;
    const auto flush=[&](){
        if(!list.dirty)return true;
        const auto write=[&](std::u16string_view label,std::span<const std::uint8_t> bytes,unsigned type){
            return api("advapi32.dll","RegSetKeyValueW",{list.key,0,wide_buffer(label),type,raw_buffer(bytes),bytes.size()})==0;
        };
        for(unsigned i=0;i<list.max;++i){
            if(!(list.changed_slots&(1U<<i)))continue;
            const auto letter=static_cast<char16_t>(u'a'+i);
            const std::u16string label(1,letter);
            if(list.order.find(letter)!=list.order.npos){
                if(!write(label,list.slots[i],binary?3:1))return false;
            }else{
                const auto status=api("advapi32.dll","RegDeleteValueW",{list.key,wide_buffer(label)});
                if(status && status!=2)return false;
            }
        }
        if(!write(u"MRUList",utf16_bytes(list.order),1))return false;
        list.changed_slots=0;list.dirty=false;return true;
    };
    if(name=="FreeMRUList"){
        if(!flush())co_return finish(UINT32_MAX);
        (void)api("advapi32.dll","RegCloseKey",{list.key});gui_.mru_lists.erase(found);co_return finish(1);
    }
    if(name=="DelMRUString" || name.starts_with("EnumMRUList")){
        const auto position=as_int(call(1));
        const bool remove=name=="DelMRUString";
        if(!remove && (position<0 || !call(2)))co_return finish(list.order.size());
        if(position<0 || static_cast<std::size_t>(position)>=list.order.size())co_return finish(remove?0:UINT32_MAX);
        const auto rank=static_cast<std::size_t>(position);
        const auto slot=static_cast<unsigned>(list.order[rank]-u'a');
        if(remove){
            list.order.erase(rank,1);list.slots[slot].clear();
            list.changed_slots|=1U<<slot;list.dirty=true;
            co_return finish(cached || flush());
        }
        const auto& bytes=list.slots[slot];
        const auto capacity=static_cast<std::uint32_t>(call(3));
        if(binary){
            const auto count=std::min<std::size_t>(bytes.size(),capacity);
            m.write(GuestAddress{call(2)},std::span(bytes).first(count));co_return finish(count);
        }
        const auto text=as_wide(bytes);
        if(ansi){
            const auto encoded=utf16_to_ansi(text);
            if(capacity){
                const auto n=ansi_prefix_length(encoded,capacity-1);
                m.write(GuestAddress{call(2)},{reinterpret_cast<const std::uint8_t*>(encoded.data()),n});
                m.store(GuestAddress{call(2)+n},8,0);
            }
            co_return finish(encoded.size());
        }
        if(!capacity)co_return finish(0);
        const auto count=std::min<std::size_t>(text.size(),capacity-1);
        m.write(GuestAddress{call(2)},utf16_bytes(std::u16string_view(text).substr(0,count)));co_return finish(count);
    }

    const bool data_api=name.ends_with("Data"),find_only=name.starts_with("Find");
    const auto input=call(1);
    if(!input)co_return finish(UINT32_MAX);
    std::vector<std::uint8_t> bytes;
    if(binary || data_api){
        const auto size=data_api?static_cast<std::uint32_t>(call(2)):m.load(GuestAddress{input},32);
        if(size>output_limit)co_return finish(UINT32_MAX);
        m.check(GuestAddress{input},size,Access::Read);bytes.resize(size);m.read(GuestAddress{input},bytes);
        if(!binary && (size<2 || size%2 || bytes[size-1] || bytes[size-2]))co_return finish(UINT32_MAX);
    }else{
        const auto text=ansi?ansi_to_utf16_lossy(read_ansi(m,input)):read_utf16(m,GuestAddress{input});
        bytes=utf16_bytes(text);
    }
    const auto callback_buffer=[&](const std::vector<std::uint8_t>& value){
        if(binary || !list.ansi_compare)return raw_buffer(value);
        const auto encoded=utf16_to_ansi(as_wide(value));
        return raw_buffer({reinterpret_cast<const std::uint8_t*>(encoded.data()),encoded.size()});
    };
    const auto candidate=list.compare?callback_buffer(bytes):0;
    const auto wide_candidate=!binary && !list.compare?raw_buffer(bytes):0;
    std::optional<char16_t> match;
    // 客體比較函式可以再次查詢或關閉清單，回呼後重新確認代碼及格位。
    const auto order=list.order;
    for(const auto letter:order){
        const auto index=static_cast<unsigned>(letter-u'a');
        bool equal;
        if(list.compare){
            const auto previous=list.slots[index];
            // 二進位比較由客體決定相等條件，第三參數為查詢資料長度。
            const auto stored=binary?scratch(std::max(previous.size(),bytes.size())):callback_buffer(previous);
            if(binary)m.write(GuestAddress{stored},previous);
            const auto cmp=binary?co_await service_callback::call(list.compare,{candidate,stored,bytes.size()})
                                 :co_await service_callback::call(list.compare,{candidate,stored});
            if(!gui_.mru_lists.contains(handle))co_return finish(UINT32_MAX);
            equal=!as_int(cmp) && list.order.find(letter)!=list.order.npos && list.slots[index]==previous;
        }else if(binary)equal=bytes==list.slots[index];
        else equal=!as_int(api("kernel32.dll","lstrcmpiW",{wide_candidate,raw_buffer(list.slots[index])}));
        if(equal){match=letter;break;}
    }
    if(find_only){
        if(!match)co_return finish(UINT32_MAX);
        if(const auto out=call(data_api?3:2))m.store(GuestAddress{out},32,*match);
        co_return finish(list.order.find(*match));
    }
    char16_t letter;
    if(match){
        letter=*match;list.order.erase(list.order.find(letter),1);
    }else{
        if(list.order.size()==list.max){letter=list.order.back();list.order.pop_back();}
        else{letter=u'a';while(list.order.find(letter)!=list.order.npos)++letter;}
        const auto slot=static_cast<unsigned>(letter-u'a');
        list.slots[slot]=std::move(bytes);list.changed_slots|=1U<<slot;
    }
    list.order.insert(list.order.begin(),letter);list.dirty=true;
    if((!cached || !match) && !flush())co_return finish(UINT32_MAX);
    co_return finish(letter-u'a');
}
