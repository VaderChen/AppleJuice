// 沙箱 IME 提供兩種可登錄的詞性。穩定的樣式碼同時用於 A/W 介面與磁碟格式。
struct ImmWordStyle {
    std::uint32_t id;
    std::u16string_view key, traditional, simplified, japanese, korean;

    std::u16string_view description(std::uint32_t page) const {
        switch(page){
            case 932: return japanese;
            case 936: return simplified;
            case 949: return korean;
            default: return traditional;
        }
    }
};
constexpr ImmWordStyle imm_word_styles[]{
    {0x80000000U,u"Noun",u"名詞",u"名词",u"名詞",u"명사"},
    {0x80000001U,u"Verb",u"動詞",u"动词",u"動詞",u"동사"},
};

struct ImmWord {
    const ImmWordStyle* style;
    std::u16string reading, word;
};

struct ImmDictionaryError { std::uint32_t code; };

std::u16string imm_read_word_text(const GuestMemory& memory,std::uint64_t address,bool wide,std::uint32_t page){
    if(wide)return read_utf16(memory,GuestAddress{address});
    const auto value=windows_nls_decode(read_ansi(memory,address,65536),page,false);
    if(!value)throw ImmDictionaryError{1113};
    return *value;
}

// 回傳包含 NUL 的 Windows 字串。page=0 沿用既有 IMCC 候選緩衝區的編碼。
std::vector<std::uint8_t> imm_bytes_for_output(std::u16string_view text,bool wide,std::uint32_t page){
    if(wide)return utf16_bytes(text);
    if(!page){
        const auto utf8=utf16_to_utf8(text);
        std::vector<std::uint8_t> bytes(utf8.begin(),utf8.end());
        bytes.push_back(0);
        return bytes;
    }
    auto value=windows_nls_encode(text,page,false,"?");
    if(!value)throw ImmDictionaryError{1113};
    value->bytes.push_back(0);
    return std::move(value->bytes);
}

std::vector<std::uint8_t> imm_style_bytes(bool wide,std::uint32_t page,std::uint32_t count){
    const unsigned field_size=wide?64:32;
    std::vector<std::uint8_t> out(count*(4+field_size));
    for(unsigned i=0;i<count;++i){
        const auto& style=imm_word_styles[i];
        auto at=out.begin()+i*(4+field_size);
        for(unsigned j=0;j<4;++j)at[j]=static_cast<std::uint8_t>(style.id>>(8*j));
        const auto label=imm_bytes_for_output(style.description(page),wide,page);
        if(label.size()>field_size)throw std::length_error("IME 詞性名稱超出 STYLEBUF");
        std::copy(label.begin(),label.end(),at+4);
    }
    return out;
}

// 每組詞性、讀音和詞彙佔一個登錄值。固定長度的值名保留文字大小寫與分隔符差異，
// 讓不同程序同時增刪不同詞彙時可以各自提交，不需要重寫整份使用者詞庫。
std::u16string imm_word_value_name(const std::vector<std::uint8_t>& bytes){
    constexpr std::u16string_view hex=u"0123456789abcdef";
    const auto digest=crypto_detail::digest("SHA256",bytes);
    std::u16string name;
    name.reserve(digest.size()*2);
    for(const auto byte:digest){name.push_back(hex[byte>>4]);name.push_back(hex[byte&15]);}
    return name;
}

std::vector<ImmWord> imm_registered_words(const std::map<std::u16string,RegistryValue>& values){
    std::vector<ImmWord> words;
    for(const auto& [name,value]:values){
        if(name.size()!=64 || value.type!=7)continue;
        auto fields=registry_direct::multi_strings(&value);
        if(fields.size()!=3)continue;
        const auto style=std::ranges::find(imm_word_styles,fields[0],&ImmWordStyle::key);
        if(style!=std::end(imm_word_styles))words.push_back({style,std::move(fields[1]),std::move(fields[2])});
    }
    return words;
}

GuiImeCandidateList imm_word_candidates(const std::vector<ImmWord>& words,const GuiImeData& input,
                                        std::u16string_view source,bool reverse,bool for_context=false){
    GuiImeCandidateList list;
    list.style=1; // IME_CAND_READ
    std::set<std::u16string_view> seen;
    std::size_t context_bytes=24;
    const auto add=[&](const std::u16string& reading,const std::u16string& word){
        const auto& key=reverse?word:reading;
        const auto& value=reverse?reading:word;
        if(key!=source || value.empty())return;
        const auto entry_bytes=4+(value.size()+1)*2;
        // IMCC 提供有界的候選視窗，ImmGetConversionList 可取得完整詞庫結果。
        if(for_context && (list.text.size()==1024 || entry_bytes>1048576-context_bytes))return;
        if(seen.emplace(value).second){
            list.text.push_back(value);
            if(for_context)context_bytes+=entry_bytes;
        }
    };
    for(const auto& entry:words)add(entry.reading,entry.word);
    add(input.result_reading,input.result);
    add(input.reading,input.text);
    for(const auto& candidates:input.candidate_lists)
        for(const auto& value:candidates.text)add(input.reading,value);
    list.page_size=static_cast<std::uint32_t>(list.text.size());
    return list;
}
