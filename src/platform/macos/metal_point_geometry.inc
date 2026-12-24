// 從 SPIRV-Cross 的頂點介面取回實際成員名稱，依 D3D 簽章連結兩個階段。
std::vector<MetalVarying> metal_point_members(const std::string& source,const std::vector<GraphicsShaderSemantic>& signature,bool input){
    static const std::regex member(R"(\b(float|uint|int)([234]?)\s+(\w+)\s*\[\[\s*(?:attribute\((\d+)\)|user\(locn(\d+)(?:_(\d+))?\)))");
    std::vector<MetalVarying> fields;
    for(std::sregex_iterator it(source.begin(),source.end(),member),end;it!=end;++it){
        const auto& m=*it;
        if(input!=m[4].matched)continue;
        const auto location=std::stoul(m[input?4:5].str());
        const auto first=m[6].matched?std::stoul(m[6].str()):0UL;
        const unsigned width=m[2].length()?unsigned(m[2].str()[0]-'0'):1;
        if(first>4-width)throw std::invalid_argument("幾何階段的 Metal 成員分量超界");
        const unsigned lanes=((1U<<width)-1U)<<first;
        const unsigned type=m[1]=="uint"?INOUT_COMPONENT_UINT32:m[1]=="int"?INOUT_COMPONENT_SINT32:INOUT_COMPONENT_FLOAT32;
        // SPIRV-Cross 可把同一暫存器的數個 D3D 語意合成一個向量。
        // 擷取運算式選取相對於 Metal 成員開頭的分量，每個語意各佔一格。
        unsigned covered=0;
        for(const auto& sem:signature){
            if(sem.location!=location || !(sem.mask&lanes))continue;
            if((sem.mask&~lanes) || (sem.mask&covered))
                throw std::invalid_argument("幾何階段的簽章跨越成員或分量重疊");
            covered|=sem.mask;
            auto field=m[3].str();
            if(sem.mask!=lanes){
                field+='.';
                for(unsigned i=0;i<width;++i)if(sem.mask&(1U<<(first+i)))field+="xyzw"[i];
            }
            fields.push_back({std::move(field),sem.semantic,sem.index,static_cast<unsigned>(std::popcount(sem.mask)),type,0});
        }
        if(!covered)throw std::invalid_argument("幾何階段的 Metal 成員缺少對應簽章");
    }
    // 輸出端的 [[position]] 成員（SV_Position，不帶 location）：GS 讀取 VS 位置時依它擷取；原本漏掉，現代 VS 接 GS 時位置全為 0。
    // 語意名稱沿用簽章中的寫法（D3D 語意不分大小寫）。
    if(!input){
        static const std::regex position(R"(\bfloat4\s+(\w+)\s*\[\[\s*position\s*\]\])");
        if(std::smatch m;std::regex_search(source,m,position)){
            std::string semantic="SV_Position";
            for(const auto& e:signature)if(e.semantic.size()==11 && std::equal(e.semantic.begin(),e.semantic.end(),"SV_POSITION",[](char a,char b){return std::toupper(static_cast<unsigned char>(a))==b;})){semantic=e.semantic;break;}
            fields.insert(fields.begin(),MetalVarying{m[1].str(),semantic,0,4,INOUT_COMPONENT_FLOAT32,unsigned(NAME_POSITION)});
        }
    }
    return fields;
}

