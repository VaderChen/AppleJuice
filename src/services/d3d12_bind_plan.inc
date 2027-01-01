// D3D12 綁定計畫：每次繪製／dispatch 都要把根參數換成共用後端的 b／t／u／s 槽位與描述元表。其中「哪些根參數、哪些描述元、放到哪個槽位」
// 只取決於著色器、根簽章與可見度，第一次綁定時算好存在管線上；資源解析、上傳與寫入追蹤仍在每次綁定時依序執行。
//
// 只解析著色器實際讀取的暫存器：根簽章的描述元表常宣告 t0–t127 等大範圍，著色器通常只用其中數個。種類 0＝b、1／3＝t、2＝s、4／5＝u
//（UAV 重新配置時 source 為原暫存器），6～13 為描述元表模式，綁定鏡像。未知種類或暫存器超出 128 時全部解析；X64ARM_D3D12_BIND_ALL=1 恢復全部解析。
// 非零 register space 與重新配置的 UAV（超出 u7）：著色器把 (類別, space, register) 放在 space 0 未占用的槽位，source 為原始暫存器
//（見 d3d12_shader.cpp）。與 space 0 的項目落在同一槽位時延到全部參數處理完才放入（late），不會被同號的暫存器覆寫。
struct D3D12BindPlan {
    struct Target {std::uint32_t slot{};bool late{};};
    enum class Kind:std::uint8_t {Values,Constant,View,Range};
    // offset：描述元在範圍內的位移。
    struct Item {std::uint32_t offset{};Target place;};
    // cls：0＝b、1＝t、2＝s、3＝u。Range 的項目為 items[begin,end)，range 為該參數的第幾個範圍。
    struct Step {Kind kind{};std::uint8_t cls{};std::uint32_t parameter{},range{};Target place;std::uint32_t begin{},end{};};
    // candidates[table_begin,table_end)：可能涵蓋這個綁定的描述元表範圍（offset 為相對表起點的描述元位移），依根簽章順序取第一個已設定者；
    // [root_begin,root_end)：可替代單項表的根 SRV／UAV。direct：SM6.6 直接索引堆積。
    struct Candidate {std::uint32_t parameter{},offset{};};
    struct Table {std::uint32_t binding{};bool direct{};std::uint32_t table_begin{},table_end{},root_begin{},root_end{};};
    struct Sampler {std::uint32_t slot{},index{};};
    std::shared_ptr<GraphicsShader> shader;std::uint64_t root{};
    // separate：每個槽位最多由一個項目寫入，未變動的根參數可以沿用上一次結果；否則每次整份重做。
    bool separate{true};
    std::vector<Step> steps;std::vector<Item> items;std::vector<Table> tables;std::vector<Candidate> candidates;std::vector<Sampler> samplers;
};
namespace {
// X64ARM_D3D12_BIND_ALL=1：每次繪製解析根簽章描述元表的全部項目（舊行為，對照用）。
bool d3d12_bind_all(){static const bool value=[] {const auto* text=std::getenv("X64ARM_D3D12_BIND_ALL");return text && std::string_view(text)=="1";}();return value;}
std::shared_ptr<const D3D12BindPlan> d3d12_make_bind_plan(const GraphicsStage& stage,const D3D12State::RootSignature& signature,std::uint32_t visibility){
    auto result=std::make_shared<D3D12BindPlan>();auto& plan=*result;plan.shader=stage.shader;plan.root=signature.serial;
    // 根參數值依索引存放，最多 64 個；超出者在設定時略過，視為未設定。
    const auto count=std::min<std::uint32_t>(static_cast<std::uint32_t>(signature.parameters.size()),64);
    const auto visible=[&](std::uint32_t parameter){return !visibility || !parameter || parameter==visibility;};
    struct Used {std::array<std::uint64_t,2> b{},t{},s{},u{};bool all{};} used;used.all=d3d12_bind_all();
    std::map<std::array<std::uint32_t,3>,std::uint32_t> spaced; // 保留完整 32-bit space，不把類別塞入其高位元。
    if(stage.shader)for(std::uint32_t at=0;at<stage.shader->bindings.size();++at){
        const auto& b=stage.shader->bindings[at];
        if(b.type<=5 && b.source!=UINT32_MAX)spaced.emplace(std::array{b.type==0?0U:b.type==2?2U:b.type==1 || b.type==3?1U:3U,b.space,b.source},b.slot);
        if(!used.all && !b.space && b.source==UINT32_MAX){
            const auto mark=[&](std::array<std::uint64_t,2>& mask,std::uint32_t reg){if(reg<128)mask[reg>>6]|=std::uint64_t{1}<<(reg&63U);else used.all=true;};
            switch(b.type){
                case 0:mark(used.b,b.slot);break;
                case 1:case 3:mark(used.t,b.slot);break;
                case 2:mark(used.s,b.slot);break;
                case 4:case 5:mark(used.u,b.slot);break;
                case 6:case 7:case 8:case 9:case 13:case 14:case 15:case 16:break; // 13／14：取樣器縮減旗標（表鏡像／依取樣器槽的常數）、15：型別化緩衝範圍常數、16：緩衝位址表，不另需暫存器解析。
                default:used.all=true;
            }
        }
        if(b.type<6 || b.type>13)continue;
        D3D12BindPlan::Table table{at,b.space>=0xffff0000U && b.space<=0xffffffefU,static_cast<std::uint32_t>(plan.candidates.size())};
        if(!table.direct){
            const std::uint32_t wanted=b.type==10?VKD3D_SHADER_DESCRIPTOR_TYPE_CBV:b.type==11 || b.type==13?VKD3D_SHADER_DESCRIPTOR_TYPE_SAMPLER:b.type==12?VKD3D_SHADER_DESCRIPTOR_TYPE_UAV:
                b.type==6 || b.type==8?VKD3D_SHADER_DESCRIPTOR_TYPE_SRV:VKD3D_SHADER_DESCRIPTOR_TYPE_UAV;
            for(std::uint32_t index=0;index<count;++index){
                const auto& parameter=signature.parameters[index];
                if(parameter.type!=VKD3D_SHADER_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE || !visible(parameter.visibility))continue;
                for(const auto& range:parameter.ranges)
                    if(range.type==wanted && range.space==b.space && b.slot>=range.base && (range.count==~0U || b.slot-range.base<range.count))
                        plan.candidates.push_back({index,range.offset+(b.slot-range.base)});
            }
        }
        table.table_end=table.root_begin=static_cast<std::uint32_t>(plan.candidates.size());
        if(!table.direct && (b.type==8 || b.type==9) && b.count==1)for(std::uint32_t index=0;index<count;++index){
            const auto& parameter=signature.parameters[index];
            if(parameter.type==(b.type==9?VKD3D_SHADER_ROOT_PARAMETER_TYPE_UAV:VKD3D_SHADER_ROOT_PARAMETER_TYPE_SRV) && visible(parameter.visibility) && parameter.reg==b.slot && parameter.space==b.space)
                plan.candidates.push_back({index,0});
        }
        table.root_end=static_cast<std::uint32_t>(plan.candidates.size());plan.tables.push_back(table);
    }
    const auto needs=[&](const std::array<std::uint64_t,2>& mask,std::uint32_t reg){return used.all || (reg<128 && ((mask[reg>>6]>>(reg&63U))&1U));};
    const std::array<std::size_t,4> limits{stage.constants.size(),stage.resources.size(),stage.samplers.size(),stage.unordered.size()};
    // 兩種槽位各自的使用紀錄：只有同一槽位兩邊都會寫入時才需要延後。
    std::set<std::pair<std::uint32_t,std::uint32_t>> plain,moved;
    const auto target=[&](std::uint32_t cls,std::uint32_t space,std::uint32_t reg)->std::optional<D3D12BindPlan::Target>{
        std::optional<D3D12BindPlan::Target> place;
        if(const auto found=spaced.find({cls,space,reg});found!=spaced.end())place=D3D12BindPlan::Target{found->second,true};
        else if(!space && needs(cls==0?used.b:cls==1?used.t:cls==2?used.s:used.u,reg))place=D3D12BindPlan::Target{reg,false};
        if(!place || place->slot>=limits[cls])return {};
        (place->late?moved:plain).emplace(cls,place->slot);return place;
    };
    for(std::uint32_t index=0;index<signature.parameters.size();++index){
        const auto& parameter=signature.parameters[index];if(!visible(parameter.visibility))continue;
        const bool constants=parameter.type==VKD3D_SHADER_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        if(index>=count && !constants)continue;
        if(parameter.type!=VKD3D_SHADER_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE){
            const std::uint32_t cls=parameter.type==VKD3D_SHADER_ROOT_PARAMETER_TYPE_UAV?3U:parameter.type==VKD3D_SHADER_ROOT_PARAMETER_TYPE_SRV?1U:0U;
            if(const auto place=target(cls,parameter.space,parameter.reg))
                plan.steps.push_back({constants?D3D12BindPlan::Kind::Values:cls?D3D12BindPlan::Kind::View:D3D12BindPlan::Kind::Constant,static_cast<std::uint8_t>(cls),index,0,*place,0,0});
            continue;
        }
        for(std::uint32_t at=0;at<parameter.ranges.size();++at){
            const auto& range=parameter.ranges[at];const auto begin=static_cast<std::uint32_t>(plan.items.size());
            const std::uint32_t cls=range.type==VKD3D_SHADER_DESCRIPTOR_TYPE_SAMPLER?2U:range.type==VKD3D_SHADER_DESCRIPTOR_TYPE_CBV?0U:range.type==VKD3D_SHADER_DESCRIPTOR_TYPE_UAV?3U:1U;
            // 共用後端最多 128 個 SRV 槽；更大的陣列只能經描述元表存取。
            const auto length=range.count==~0U?1U:std::min<std::uint32_t>(range.count,128);
            if(!range.space)for(std::uint32_t i=0;i<length;++i)if(const auto place=target(cls,0,range.base+i))plan.items.push_back({i,*place});
            // 重新配置的項目依原始 (space, register) 取描述元；space 0 的高編號（超出上面的長度）也走同一流程。
            for(const auto& [key,slot]:spaced){
                const auto reg=key[2];(void)slot;
                if(key[0]!=cls || key[1]!=range.space || reg<range.base || (range.count!=~0U && reg-range.base>=range.count))continue;
                if(!range.space && reg-range.base<length)continue;
                if(const auto place=target(cls,range.space,reg))plan.items.push_back({reg-range.base,*place});
            }
            if(plan.items.size()!=begin)plan.steps.push_back({D3D12BindPlan::Kind::Range,static_cast<std::uint8_t>(cls),index,at,{},begin,static_cast<std::uint32_t>(plan.items.size())});
        }
    }
    // 靜態取樣器在 space 0 不論著色器是否使用都放入，但不覆寫重新配置的項目占用的槽位。
    for(std::uint32_t at=0;at<signature.samplers.size();++at){
        const auto& sampler=signature.samplers[at];if(!visible(sampler.visibility))continue;
        std::uint32_t slot=sampler.reg;
        if(const auto found=spaced.find({2U,sampler.space,sampler.reg});found!=spaced.end())slot=found->second;
        else if(sampler.space || moved.contains({2U,slot}))continue;
        if(slot<limits[2])plan.samplers.push_back({slot,at});
    }
    const auto settle=[&](std::uint32_t cls,D3D12BindPlan::Target& place){place.late=place.late && plain.contains({cls,place.slot});};
    for(auto& step:plan.steps){
        settle(step.cls,step.place);for(auto at=step.begin;at<step.end;++at)settle(step.cls,plan.items[at].place);
    }
    std::set<std::pair<std::uint32_t,std::uint32_t>> taken;const auto claim=[&](std::uint32_t cls,std::uint32_t slot){plan.separate&=taken.emplace(cls,slot).second;};
    for(const auto& step:plan.steps){
        if(step.kind!=D3D12BindPlan::Kind::Range)claim(step.cls,step.place.slot);
        for(auto at=step.begin;at<step.end;++at)claim(step.cls,plan.items[at].place.slot);
        plan.separate&=step.parameter<64;
    }
    for(const auto& sampler:plan.samplers)claim(2,sampler.slot);
    return result;
}
}
