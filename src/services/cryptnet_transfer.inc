std::string lower_url_scheme(std::string url){
    const auto colon=url.find(':');
    if(colon!=url.npos)
        std::transform(url.begin(),url.begin()+static_cast<std::ptrdiff_t>(colon),url.begin(),[](char c){
            return c>='A' && c<='Z'?static_cast<char>(c-'A'+'a'):c;
        });
    return url;
}
HttpResult cryptnet_url_transfer(ReadOnlyFiles& files,HttpInput request,std::size_t limit,
                                bool external,std::chrono::steady_clock::time_point deadline,
                                const std::function<bool()>& should_cancel={}){
    HttpResult response;
    if(request.url.starts_with("file:")){
        const auto path=file_path_from_url(utf8_to_utf16(request.url));
        if(!path || path->find(u'\0')!=path->npos){response.error=87;return response;}
        const auto file=files.open_reader(utf16_to_utf8(*path));
        if(file.error){response.error=file.error;return response;}
        if(file.metadata.size>limit){response.error=223;return response;}
        response.body.resize(static_cast<std::size_t>(file.metadata.size));
        if(!response.body.empty()){
            const auto read=file.file->read(response.body,0);
            if(read.error || read.bytes!=response.body.size()){
                response.error=read.error?read.error:38U;response.body.clear();return response;
            }
        }
        response.status=200;
        return response;
    }
    if(!request.url.starts_with("http://") && !request.url.starts_with("https://")){
        response.error=12006;return response;
    }
    if(!external){response.error=50;return response;}
    if(assign_sandbox_certificate_roots(files,request.certificate_roots,request.url.starts_with("https:"))){
        response.error=12175;return response;
    }
    if(!should_cancel)response=fetch_native_http(std::move(request),deadline);
    else{
        // 回呼始終在原客體執行緒呼叫，HTTP worker 只負責傳輸。
        if(should_cancel()){response.error=12017;return response;}
        const auto pending=start_native_http(std::move(request));
        if(!pending){response.error=50;return response;}
        const auto cancelled=[&](std::uint32_t code){pending->cancel();response.error=code;return response;};
        try{
            using Clock=std::chrono::steady_clock;
            for(;;){
                const auto now=Clock::now();
                if(pending->wait_until(std::min(deadline,now+std::chrono::milliseconds(25))))break;
                if(Clock::now()>=deadline)return cancelled(12002);
                if(should_cancel())return cancelled(12017);
            }
            response=pending->take();
        }catch(...){pending->cancel();throw;}
    }
    if(response.body.size()>limit){response.error=223;response.body.clear();}
    return response;
}
std::string cryptnet_unescape(std::string_view value){
    std::string text;
    for(std::size_t i=0;i<value.size();++i){
        const auto c=value[i];
        if(c=='%'){
            if(value.size()-i<3)throw CertificateError{87};
            const auto high=crypto_text::hex_digit(static_cast<unsigned char>(value[i+1]));
            const auto low=crypto_text::hex_digit(static_cast<unsigned char>(value[i+2]));
            if(high<0 || low<0)throw CertificateError{87};
            text.push_back(static_cast<char>(high*16+low));i+=2;
        }else text.push_back(c);
    }
    return text;
}
void cryptnet_post_request(HttpInput& input){
    const auto question=input.url.find('?');
    auto payload_url=std::string_view(input.url).substr(0,question);
    const auto start=payload_url.find("://");
    const auto slash=payload_url.rfind('/');
    if(start==payload_url.npos || slash==payload_url.npos || slash<=start+2 || slash+1>=payload_url.size())
        throw CertificateError{87};
    const auto bytes=cryptnet_unescape(payload_url.substr(slash+1));
    const auto decoded=crypto_text::base64(utf8_to_utf16(bytes),1,true);
    if(!decoded || decoded->bytes.empty())throw CertificateError{87};
    input.body=decoded->bytes;
    const auto headers=question==input.url.npos?std::string{}:cryptnet_unescape(std::string_view(input.url).substr(question+1));
    std::string_view lines(headers);
    while(!lines.empty()){
        const auto end=lines.find_first_of("\r\n");
        const auto line=lines.substr(0,end);
        if(!line.empty()){
            const auto colon=line.find(':');
            if(colon==line.npos || colon==0)throw CertificateError{87};
            auto value=line.substr(colon+1);
            const auto visible=value.find_first_not_of(" \t");
            value=visible==value.npos?std::string_view{}:value.substr(visible);
            if(std::ranges::any_of(line,[](unsigned char c){return c<32 && c!='\t';}))throw CertificateError{87};
            input.headers.emplace_back(line.substr(0,colon),value);
        }
        if(end==lines.npos)break;
        lines.remove_prefix(end+1);
    }
    input.url.resize(slash);
    input.method="POST";
}
std::vector<std::vector<std::uint8_t>> cryptnet_encoded_objects(std::vector<std::uint8_t> payload){
    if(payload.empty())throw CertificateError{0x80092009U};
    std::vector<std::vector<std::uint8_t>> objects;
    if(payload[0]!=0x30 && !payload.empty()){
        std::unique_ptr<BIO,decltype(&BIO_free)> source(BIO_new_mem_buf(payload.data(),static_cast<int>(payload.size())),BIO_free);
        if(!source)throw CertificateError{8};
        const auto release=[](void* pointer){OPENSSL_free(pointer);};
        for(;;){
            char* name=nullptr;char* header=nullptr;unsigned char* data=nullptr;long size=0;
            const auto read=PEM_read_bio(source.get(),&name,&header,&data,&size);
            std::unique_ptr<char,decltype(release)> name_holder(name,release),header_holder(header,release);
            std::unique_ptr<unsigned char,decltype(release)> data_holder(data,release);
            if(!read){ERR_clear_error();break;}
            if(size<=0 || !data)throw CertificateError{0x80092009U};
            if(objects.size()==4096)throw CertificateError{8};
            objects.emplace_back(data,data+size);
        }
        if(!objects.empty())return objects;
        const std::string_view text(reinterpret_cast<const char*>(payload.data()),payload.size());
        if(const auto decoded=crypto_text::base64(utf8_to_utf16_lossy(text),1,true);decoded && !decoded->bytes.empty())
            payload=decoded->bytes;
    }
    const auto* at=payload.data();
    const auto* end=at+payload.size();
    while(at<end){
        if(objects.size()==4096)throw CertificateError{8};
        const auto* begin=at;
        std::unique_ptr<ASN1_TYPE,decltype(&ASN1_TYPE_free)> value(
            d2i_ASN1_TYPE(nullptr,&at,static_cast<long>(end-at)),ASN1_TYPE_free);
        if(!value || value->type!=V_ASN1_SEQUENCE || at<=begin){ERR_clear_error();throw CertificateError{0x80092009U};}
        objects.emplace_back(begin,at);
        if(at==end || std::all_of(at,end,[](auto c){return c==0;}))break;
    }
    return objects;
}
