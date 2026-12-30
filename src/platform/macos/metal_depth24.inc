// D24 深度目標的精度模擬。Apple GPU 沒有 24 位元深度，一律以 D32F 保存；D3D 的 D24 會把幾乎共平面的表面量化成同一個值
//（平手後畫者勝，EQUAL 兩者都通過），D32F 則由低位元差異決定勝負，兩片重疊的平面因此出現階梯狀的破口。
// 作法：像素著色器輸出量化後的深度。輸出一律落在比較函數會輸的一側（四捨五入後再退一格），以 depth(less)／depth(greater) 宣告，
// GPU 仍可用光柵化的深度提早剔除；沒有量化的同面繪製（半透明、貼花）照樣通過 GREATER_EQUAL／LESS_EQUAL。
// 成本是寫入深度的繪製不能再做隱藏面消除，所以只用於簡單的場景：上一輪清除後的深度繪製不超過 32 筆、有 EQUAL 繪製、
// 寫入方向單一，且改寫後的著色器都已在背景編譯完成。超過 64 筆就從下一次清除起恢復原樣。
// 某筆繪製不能量化時（見 depth24_prepare），同一輪之後的 EQUAL 改用單向比較：保存的深度不會贏過它自己，物體不會消失。
// X64ARM_METAL_DEPTH24=0 關閉。
constexpr unsigned metal_depth24_enter=32,metal_depth24_keep=64;
static bool metal_depth24() noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_METAL_DEPTH24");return !value || std::string_view(value)!="0";}();
    return enabled;
}
// 在像素著色器加上量化的深度輸出；source 為空時產生只輸出深度的函式。無法改寫（強制提早測試、已有深度輸出、找不到入口）時回傳空字串。
// 縮放只用 2 的冪，全程沒有捨入誤差，不同著色器算出的值必定相同。
std::string metal_depth24_source(std::string source,bool up){
    const std::string output=std::string("float x64arm_depth [[depth(")+(up?"greater":"less")+")]];";
    const std::string helper=std::string("static inline float x64arm_depth24(float z){return ")+
        (up?"min(rint(z*0x1p24f)+1.0f,0x1p24f)":"max(rint(z*0x1p24f)-1.0f,0.0f)")+"*0x1p-24f;}\n";
    if(source.empty())return "#include <metal_stdlib>\nusing namespace metal;\n"+helper+"struct X64ArmDepth {"+output+"};\n"
        "fragment X64ArmDepth xlatMtlMain(float4 position [[position]]){return {x64arm_depth24(position.z)};}\n";
    if(source.find("early_fragment_tests")!=std::string::npos || metal_writes_depth(source))return {};
    static const std::regex entry(R"(\bfragment\s+(\w+)\s+xlatMtlMain\s*\()");
    std::smatch match;if(!std::regex_search(source,match,entry))return {};
    const std::string type=match[1].str();const auto begin=static_cast<std::size_t>(match.position(0)),type_at=static_cast<std::size_t>(match.position(1));
    const auto matching=[&](std::size_t open,char left,char right){
        unsigned depth=0;for(auto at=open;at<source.size();++at){if(source[at]==left)++depth;else if(source[at]==right && !--depth)return at;}
        return std::string::npos;
    };
    const auto parameters=begin+static_cast<std::size_t>(match.length(0))-1,closing=matching(parameters,'(',')');if(closing==std::string::npos)return {};
    const auto opening=source.find('{',closing);if(opening==std::string::npos)return {};
    const auto end=matching(opening,'{','}');if(end==std::string::npos)return {};
    // 像素位置：沿用既有參數；只在參數列以外（stage_in 結構）宣告時不處理。
    std::string position="x64arm_position",list=source.substr(parameters+1,closing-parameters-1);
    static const std::regex located(R"(\bfloat4\s+(\w+)\s*\[\[\s*position\b)");
    if(std::smatch found;std::regex_search(list,found,located))position=found[1].str();
    else{
        static const std::regex structures(R"(\bstruct\s+(\w+)\s*\{([^}]*)\})"),marked(R"(\[\[\s*position\b)");
        for(std::sregex_iterator at(source.begin(),source.begin()+static_cast<std::ptrdiff_t>(begin),structures),last;at!=last;++at)
            if(const auto name=(*at)[1].str(),members=(*at)[2].str();list.find(name)!=std::string::npos && std::regex_search(members,marked))return {};
        list+=std::string(list.find_first_not_of(" \t\r\n")==std::string::npos?"":",")+"\n    float4 x64arm_position [[position]]";
    }
    auto body=source.substr(opening+1,end-opening-1);
    const std::string value="x64arm_depth24("+position+".z)";
    if(type=="void"){
        static const std::regex leave(R"(\breturn\s*;)");
        body=std::regex_replace(body,leave,"return {"+value+"};")+"\n    return {"+value+"};\n";
        return source.substr(0,begin)+helper+"struct X64ArmDepth {"+output+"};\n"+source.substr(begin,type_at-begin)+"X64ArmDepth xlatMtlMain("+list+")"+source.substr(closing+1,opening-closing)+body+source.substr(end);
    }
    static const std::regex leave(R"(\breturn\s+(\w+)\s*;)");
    if(!std::regex_search(body,leave))return {};
    body=std::regex_replace(body,leave,"{$1.x64arm_depth="+value+";return $1;}");
    const std::regex declaration("\\bstruct\\s+"+type+"\\s*\\{");std::smatch structure;
    const std::string before=source.substr(0,begin);if(!std::regex_search(before,structure,declaration))return {};
    const auto member=static_cast<std::size_t>(structure.position(0)+structure.length(0));
    return source.substr(0,member)+"\n    "+output+source.substr(member,begin-member)+helper+source.substr(begin,parameters+1-begin)+list+source.substr(closing,opening+1-closing)+body+source.substr(end);
}
// 整塊複製到另一張深度貼圖時，內容是否量化跟著來源走。
static void metal_depth24_copy(MetalDepth24& target,const MetalDepth24& source) noexcept {target.mode=source.mode;target.raw=target.raw || source.raw;}
// 清除深度＝新的一輪：依上一輪看到的繪製決定是否量化。先經過一輪「準備」讓著色器在背景編好才啟用。
static void metal_depth24_clear(MetalDepth24& state) noexcept {
    const auto direction=static_cast<std::uint8_t>(state.down==state.up?0:state.down?1:2);
    const bool usable=direction && state.equal && !state.blocked && state.draws<=(state.mode?metal_depth24_keep:metal_depth24_enter);
    const bool ready=usable && state.prepared==direction && !state.waiting && !state.raw;
    state.mode=ready?direction:0;state.prepared=usable?direction:0;
    state.equal=state.down=state.up=state.waiting=state.raw=false;state.draws=0;
}
// 量化版著色器（shader 為空表示原本沒有像素著色器）：第一次需要時在背景編譯。不能改寫或編譯失敗時回傳空指標。
std::shared_ptr<MetalShader> MetalGl::depth24_shader(MetalShader* shader,unsigned mode){
    auto& slot=shader?shader->depth24[mode-1]:depth24_empty_[mode-1];
    if(shader && shader->depth24_unsupported)return nullptr;
    if(!slot){
        const auto text=metal_depth24_source(shader?shader->text():std::string{},mode==2);
        if(text.empty()){shader->depth24_unsupported=true;return nullptr;}
        auto copy=shader?std::make_shared<MetalShader>(*shader):std::make_shared<MetalShader>();
        copy->stage=1;copy->serial=++shader_serial_;copy->replace_text(text);copy->writes_depth=true;copy->depth24_only=!shader;
        copy->function=copy->dual_source_function=nil;copy->alpha_functions.clear();copy->linked_functions.clear();copy->linked_by_producer.clear();
        copy->variants.clear();copy->link_waiting.clear();copy->reduction_shader.reset();copy->reduction_by_sampler=false;copy->depth24={};
        copy->pending=metal_queue_variant(device_,text,metal_d3d_compile_options(copy->modern_math));
        slot=std::move(copy);
    }
    if(slot->pending && metal_library_done(slot->pending) && !slot->pending->library){
        std::fprintf(stderr,"[metal] D24 量化著色器編譯失敗，沿用原本的著色器：%s\n",slot->pending->error.c_str());
        slot.reset();if(shader)shader->depth24_unsupported=true;return nullptr;
    }
    return slot;
}
// 一筆深度格式為 D24 的繪製該如何處理：0 照原樣；1／2 以 replacement 輸出往小／往大量化的深度；3 EQUAL 改用單向比較。
unsigned MetalGl::depth24_prepare(const GraphicsDraw& d,const std::shared_ptr<GraphicsShader>& pixel,std::shared_ptr<MetalShader>& replacement){
    if(!metal_depth24() || !d.depth.resource || d.depth_state.size()<52 || !metal_word(d.depth_state,0))return 0;
    const auto compare=metal_word(d.depth_state,8);const bool write=metal_word(d.depth_state,4) && !(d.depth.flags&1),equal=compare==3;
    if(!write && !equal)return 0;
    auto& state=metal_resource(d.depth.resource).depth24;
    if(state.draws<=metal_depth24_keep)++state.draws;
    if(!state.mode && (state.draws>metal_depth24_enter || state.blocked))return 0;
    auto* const shader=pixel?&metal_as<MetalShader>(*pixel):nullptr;
    if(shader && shader->writes_depth)return 0; // 自己輸出深度：各 pass 的值一致，不必處理。
    state.equal=state.equal || equal;
    if(write){state.down=state.down || compare==5 || compare==7;state.up=state.up || compare==2 || compare==4;}
    const unsigned direction=state.mode?state.mode:state.prepared;if(!direction)return 0;
    // 幾何／細分／mesh、多重取樣、深度偏移與 alpha test 不改寫。偏移由光柵器加上，像素著色器看不到。
    const bool biased=d.raster.size()>=24 && (metal_word(d.raster,12) || metal_word(d.raster,20)),
        supported=!d.mesh && !d.stages[2].shader && !d.stages[3].shader && !d.stages[4].shader && d.depth.resource->desc.samples<=1 && !biased &&
            (!d.alpha_function || d.alpha_function==8);
    if(supported && state.draws<=metal_depth24_keep)replacement=depth24_shader(shader,direction);
    else if(!shader || !shader->depth24_unsupported)replacement=shader?shader->depth24[direction-1]:depth24_empty_[direction-1]; // 只用已備妥的
    if(!supported)replacement.reset();
    if(!replacement && (!supported || (shader && shader->depth24_unsupported)))state.blocked=true;
    const bool ready=replacement && (!replacement->pending || metal_library_done(replacement->pending));
    if(!ready){state.waiting=true;replacement.reset();}
    if(!state.mode){replacement.reset();return 0;}
    // 不支援的種類（如深度偏移）在 EQUAL 端同樣不支援，會各自改用單向比較；其餘無法對應到是哪一筆，整輪都改。
    if(!ready && write && supported)state.raw=true;
    if(equal && !write && (!ready || state.raw)){replacement.reset();return 3;}
    return ready?state.mode:0U;
}
