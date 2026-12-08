// Windows.Gaming.Input：Gamepad、RawGameController、RacingWheel、ArcadeStick、FlightStick、UINavigationController，
// 以及 ForceFeedback（馬達、Constant／Ramp／Periodic／Condition 效果與非同步作業），與 DirectInput／XInput 共用裝置、輸入、震動及力回饋後端。
// ABI 依 Windows SDK 的 windows.gaming.input.h／windows.gaming.input.forcefeedback.h；本檔在 DirectInputState 定義後引入。
namespace {
namespace wgi {
using namespace winrt_gamepad;
using ObjectKind=WinrtGamepadObject::Kind;
using Interfaces=std::vector<std::pair<Guid,unsigned>>;

std::u16string_view class_name(unsigned type){
    static constexpr std::u16string_view names[]{
        u"Windows.Gaming.Input.Gamepad",u"Windows.Gaming.Input.RawGameController",u"Windows.Gaming.Input.RacingWheel",
        u"Windows.Gaming.Input.ArcadeStick",u"Windows.Gaming.Input.FlightStick",u"Windows.Gaming.Input.UINavigationController",
        u"Windows.Gaming.Input.ForceFeedback.ForceFeedbackMotor",u"Windows.Devices.Haptics.SimpleHapticsController",
        u"Windows.Gaming.Input.ForceFeedback.ConstantForceEffect",u"Windows.Gaming.Input.ForceFeedback.RampForceEffect",
        u"Windows.Gaming.Input.ForceFeedback.PeriodicForceEffect",u"Windows.Gaming.Input.ForceFeedback.ConditionForceEffect",
        u"Windows.Foundation.IAsyncOperation`1<Windows.Gaming.Input.ForceFeedback.ForceFeedbackLoadEffectResult>",
        u"Windows.Foundation.IAsyncOperation`1<Boolean>"};
    return type<ClassCount?names[type]:std::u16string_view{};
}
// 可由 RoGetActivationFactory／DllGetActivationFactory 取得工廠的類別。
std::optional<unsigned> activatable_class(std::u16string_view name){
    for(const unsigned type:{GamepadClass,RawClass,WheelClass,ArcadeClass,FlightClass,NavigationClass,ConstantClass,RampClass,PeriodicClass,ConditionClass})
        if(class_name(type)==name)return type;
    return std::nullopt;
}
Guid controller_iid(unsigned type){
    switch(type){
    case GamepadClass:return iid_gamepad;case RawClass:return iid_raw;case WheelClass:return iid_wheel;
    case ArcadeClass:return iid_arcade;case FlightClass:return iid_flight;default:return iid_navigation;
    }
}
// QueryInterface／GetIids 的介面清單；第一項為物件的預設介面。
Interfaces interfaces(const WinrtGamepadObject& o){
    switch(o.kind){
    case ObjectKind::Factory:
        switch(o.type){
        case GamepadClass:return {{iid_statics,Statics},{iid_statics2,Statics2},{iid_activation,Activation}};
        case RawClass:return {{iid_raw_statics,StaticsFrom},{iid_activation,Activation}};
        case WheelClass:return {{iid_wheel_statics,Statics},{iid_wheel_statics2,Statics2},{iid_activation,Activation}};
        case ArcadeClass:return {{iid_arcade_statics,Statics},{iid_arcade_statics2,Statics2},{iid_activation,Activation}};
        case FlightClass:return {{iid_flight_statics,StaticsFrom},{iid_activation,Activation}};
        case NavigationClass:return {{iid_navigation_statics,Statics},{iid_navigation_statics2,Statics2},{iid_activation,Activation}};
        case PeriodicClass:return {{iid_periodic_factory,PeriodicFactory},{iid_activation,Activation}};
        case ConditionClass:return {{iid_condition_factory,ConditionFactory},{iid_activation,Activation}};
        default:return {{iid_activation,Activation}};
        }
    case ObjectKind::Pad:{
        Interfaces out;
        switch(o.type){
        case GamepadClass:out={{iid_gamepad,Gamepad},{iid_gamepad2,Gamepad2}};break;
        case RawClass:out={{iid_raw,Raw},{iid_raw2,Raw2}};break;
        case WheelClass:out={{iid_wheel,Wheel}};break;
        case ArcadeClass:out={{iid_arcade,Arcade}};break;
        case FlightClass:out={{iid_flight,Flight}};break;
        default:out={{iid_navigation,Navigation}};break;
        }
        out.push_back({iid_controller,Controller});out.push_back({iid_battery,Battery});return out;
    }
    case ObjectKind::Vector:
        if(o.type==GamepadClass)return {{iid_vector,Vector},{iid_iterable,Iterable}};
        return {{iid_collections[o.type-1][0],collection_view(o.type,0)},{iid_collections[o.type-1][1],collection_view(o.type,1)}};
    case ObjectKind::Iterator:
        return {{o.type==GamepadClass?iid_iterator:iid_collections[o.type-1][2],collection_view(o.type,2)}};
    case ObjectKind::Motor:return {{iid_motor,Motor}};
    case ObjectKind::Effect:
        switch(o.type){
        case ConstantClass:return {{iid_constant,ConstantEffect},{iid_effect,Effect}};
        case RampClass:return {{iid_ramp,RampEffect},{iid_effect,Effect}};
        case PeriodicClass:return {{iid_periodic,PeriodicEffect},{iid_effect,Effect}};
        default:return {{iid_condition,ConditionEffect},{iid_effect,Effect}};
        }
    case ObjectKind::Async:return {{o.type==AsyncLoadClass?iid_async_load:iid_async_bool,AsyncOperation},{iid_async_info,AsyncInfo}};
    }
    throw HostCallFault("WinRT 控制器物件種類無效");
}
unsigned default_view(const WinrtGamepadObject& o){return interfaces(o).front().second;}
std::u16string runtime_name(const WinrtGamepadObject& o){
    if(o.kind==ObjectKind::Vector)return u"Windows.Foundation.Collections.IVectorView`1<"+std::u16string(class_name(o.type))+u">";
    if(o.kind==ObjectKind::Iterator)return u"Windows.Foundation.Collections.IIterator`1<"+std::u16string(class_name(o.type))+u">";
    return std::u16string(class_name(o.type));
}
std::shared_ptr<WinrtGamepadObject> make_controller(unsigned type,const Guid& device){
    auto o=std::make_shared<WinrtGamepadObject>();o->kind=ObjectKind::Pad;o->type=type;o->device=device;return o;
}
std::shared_ptr<WinrtGamepadObject> make_effect(unsigned type,unsigned kind){
    auto o=std::make_shared<WinrtGamepadObject>();o->kind=ObjectKind::Effect;o->type=type;
    o->effect=std::make_shared<WinrtForceEffect>();o->effect->kind=kind;return o;
}

// ---- HID 控制器的分類與讀值 ----
bool hid_controller(const input::Device& d){
    if(!d.attached || d.objects.empty() || d.kind==input::Kind::Keyboard || d.kind==input::Kind::Mouse)return false;
    if(d.kind==input::Kind::Joystick || d.kind==input::Kind::Gamepad)return true;
    return d.usage_page==2 || (d.usage_page==1 && (d.usage==4 || d.usage==5 || d.usage==8));
}
const input::Device* find_device(const std::vector<input::Device>& devices,const Guid& id){
    for(const auto& d:devices)if(d.instance==id)return &d;
    return nullptr;
}
const input::Gamepad* find_pad(const std::vector<input::Gamepad>& pads,const Guid& id){
    for(const auto& p:pads)if(p.device==id)return &p;
    return nullptr;
}
std::optional<std::size_t> find_axis(const input::Device& d,std::uint16_t page,std::uint16_t usage){
    for(std::size_t i=0;i<d.objects.size();++i){const auto& o=d.objects[i];if(o.kind==input::ObjectKind::Axis && !o.relative && o.usage_page==page && o.usage==usage)return i;}
    return std::nullopt;
}
// RawGameController 的索引順序：絕對軸依 DirectInput 軸位、按鈕依序號、開關（POV）依序號。
struct Layout {std::vector<std::size_t> axes,buttons,povs;};
Layout layout(const input::Device& d){
    Layout out;
    for(std::size_t i=0;i<d.objects.size();++i){
        const auto& o=d.objects[i];
        if(o.kind==input::ObjectKind::Axis){if(!o.relative)out.axes.push_back(i);}
        else if(o.kind==input::ObjectKind::Button)out.buttons.push_back(i);
        else out.povs.push_back(i);
    }
    std::stable_sort(out.axes.begin(),out.axes.end(),[&](std::size_t a,std::size_t b){return std::pair{d.objects[a].axis,d.objects[a].instance}<std::pair{d.objects[b].axis,d.objects[b].instance};});
    const auto by_instance=[&](std::size_t a,std::size_t b){return d.objects[a].instance<d.objects[b].instance;};
    std::stable_sort(out.buttons.begin(),out.buttons.end(),by_instance);std::stable_sort(out.povs.begin(),out.povs.end(),by_instance);
    return out;
}
double unit_value(const input::Device& d,std::size_t i){
    if(i>=d.values.size() || i>=d.objects.size())return 0;
    const auto& o=d.objects[i];if(o.maximum<=o.minimum)return 0;
    const auto value=std::clamp<std::int64_t>(d.values[i],o.minimum,o.maximum);
    return static_cast<double>(value-o.minimum)/static_cast<double>(static_cast<std::int64_t>(o.maximum)-o.minimum);
}
double signed_value(const input::Device& d,std::optional<std::size_t> i){return i?unit_value(d,*i)*2.0-1.0:0.0;}
double pedal_value(const input::Device& d,std::optional<std::size_t> i){return i?unit_value(d,*i):0.0;}
bool pressed(const input::Device& d,std::size_t i){return i<d.values.size() && d.values[i]!=0;}
// POV 值為百分之一度（置中為負值或 ≥36000）；GameControllerSwitchPosition：Center 0、Up 1、UpRight 2 … UpLeft 8。
std::uint32_t switch_position(std::int64_t value){return value<0 || value>=36000?0U:static_cast<std::uint32_t>(((value+2250)/4500)%8+1);}
std::uint32_t switch_value(const input::Device& d,std::size_t i){return i<d.values.size()?switch_position(d.values[i]):0U;}
// GameControllerSwitchKind：依 hat 的邏輯位置數判斷 TwoWay 0／FourWay 1／EightWay 2。
std::uint32_t switch_kind(const input::Object& o){
    if(o.maximum<=o.minimum)return 2;
    const auto positions=static_cast<std::int64_t>(o.maximum)-o.minimum+1;
    return positions<=2?0U:positions<=4?1U:2U;
}
std::uint32_t dpad_bits(std::uint32_t position,std::uint32_t up,std::uint32_t down,std::uint32_t left,std::uint32_t right){
    if(!position)return 0;std::uint32_t bits=0;
    if(position==1 || position==2 || position==8)bits|=up;
    if(position>=4 && position<=6)bits|=down;
    if(position>=6 && position<=8)bits|=left;
    if(position>=2 && position<=4)bits|=right;
    return bits;
}
// 方向盤：模擬控制頁的 Steering；Automobile Simulation Device（2／0x02）集合沿用一般 X 軸。
std::optional<std::size_t> steering_axis(const input::Device& d){
    if(const auto axis=find_axis(d,2,0xc8))return axis;
    if(d.usage_page==2 && d.usage==2)return find_axis(d,1,0x30);
    return std::nullopt;
}
std::optional<std::size_t> throttle_pedal(const input::Device& d){if(const auto axis=find_axis(d,2,0xc4))return axis;return find_axis(d,2,0xbb);}
bool is_wheel(const input::Device& d){return hid_controller(d) && steering_axis(d).has_value();}
// 飛行搖桿：Joystick 集合具備 X／Y（滾轉／俯仰）、Rz 或方向舵（偏航）、滑桿或油門軸、hat 與至少兩個按鈕；
// 一般雙搖桿手把通常沒有滑桿／油門軸，不會被誤判。
struct FlightAxes {std::size_t roll,pitch,yaw,throttle;};
std::optional<FlightAxes> flight_axes(const input::Device& d){
    if(!hid_controller(d) || is_wheel(d) || d.usage_page!=1 || d.usage!=4)return std::nullopt;
    const auto roll=find_axis(d,1,0x30),pitch=find_axis(d,1,0x31);
    auto yaw=find_axis(d,1,0x35);if(!yaw)yaw=find_axis(d,2,0xba);
    auto throttle=find_axis(d,1,0x36);if(!throttle)throttle=find_axis(d,2,0xbb);
    const auto l=layout(d);
    if(!roll || !pitch || !yaw || !throttle || l.povs.empty() || l.buttons.size()<2)return std::nullopt;
    return FlightAxes{*roll,*pitch,*yaw,*throttle};
}
std::vector<const input::Object*> actuators(const input::Device& d){
    std::vector<const input::Object*> out;
    for(const auto& o:d.objects)if(o.kind==input::ObjectKind::Axis && o.actuator)out.push_back(&o);
    std::stable_sort(out.begin(),out.end(),[](const auto* a,const auto* b){return a->axis<b->axis;});
    if(out.size()>3)out.resize(3);
    return out;
}
bool force_feedback(const input::Device& d){return d.attached && d.ff_effects && !actuators(d).empty();}

// ---- 標準控制器（GameController）衍生的讀值 ----
// 未配對 HID 的手把作為 RawGameController：14 個按鈕依 GamepadButtons 位元順序，6 軸為左右搖桿 X／Y 與左右扳機（HID 慣例 [0,1]，Y 向下增加）。
constexpr std::array<std::uint16_t,14> pad_raw_buttons{0x10,0x20,0x1000,0x2000,0x4000,0x8000,1,2,4,8,0x100,0x200,0x40,0x80};
constexpr std::array<std::uint32_t,14> pad_labels{3,4,9,10,11,12,5,6,7,8,13,16,15,18};
double pad_stick(const input::Gamepad& p,unsigned i){return p.supported_sticks[i] && std::isfinite(p.sticks[i])?std::clamp<double>(p.sticks[i],-1.0,1.0):0.0;}
double pad_trigger(const input::Gamepad& p,unsigned i){return p.supported_triggers[i] && std::isfinite(p.triggers[i])?std::clamp<double>(p.triggers[i],0.0,1.0):0.0;}
std::array<double,6> pad_raw_axes(const input::Gamepad& p){
    return {(pad_stick(p,0)+1.0)/2.0,(1.0-pad_stick(p,1))/2.0,(pad_stick(p,2)+1.0)/2.0,(1.0-pad_stick(p,3))/2.0,pad_trigger(p,0),pad_trigger(p,1)};
}
// UINavigationController：Required（Menu 1、View 2、Accept 4、Cancel 8、方向 16／32／64／128）與 Optional
// （Context1～4、PageUp／Down／Left／Right、Scroll 方向）；方向鍵與左搖桿共用導覽方向，右搖桿對應捲動。
std::pair<std::uint32_t,std::uint32_t> navigation_buttons(const input::Gamepad& p){
    const auto b=static_cast<std::uint32_t>(p.buttons&p.supported_buttons);std::uint32_t required=0,optional=0;
    const auto lx=pad_stick(p,0),ly=pad_stick(p,1),rx=pad_stick(p,2),ry=pad_stick(p,3);
    if(b&0x10)required|=1;if(b&0x20)required|=2;if(b&0x1000)required|=4;if(b&0x2000)required|=8;
    if((b&1) || ly>=0.5)required|=16;if((b&2) || ly<=-0.5)required|=32;if((b&4) || lx<=-0.5)required|=64;if((b&8) || lx>=0.5)required|=128;
    if(b&0x4000)optional|=1;if(b&0x8000)optional|=2;if(b&0x40)optional|=4;if(b&0x80)optional|=8;
    if(pad_trigger(p,0)>=0.5)optional|=16;if(pad_trigger(p,1)>=0.5)optional|=32;if(b&0x100)optional|=64;if(b&0x200)optional|=128;
    if(ry>=0.5)optional|=256;if(ry<=-0.5)optional|=512;if(rx<=-0.5)optional|=1024;if(rx>=0.5)optional|=2048;
    return {required,optional};
}
std::uint32_t single_bit_label(std::uint32_t button,std::span<const std::pair<std::uint32_t,std::uint32_t>> table){
    for(const auto& [bit,label]:table)if(bit==button)return label;
    return 0;
}

// ---- 列舉與配對 ----
// 同一實體在 GameController 手把清單與 HID 清單各有一筆：依原生控制器名稱與 HID 產品字串配對，同名者依序配對。
void pair_pads(std::map<Guid,Guid>& out,const std::vector<input::Gamepad>& pads,const std::vector<input::Device>& devices){
    out.clear();std::set<Guid> used;
    for(const auto& p:pads){
        if(p.name.empty())continue;
        for(const auto& d:devices)if(hid_controller(d) && !used.contains(d.instance) && d.name==p.name){out.emplace(p.device,d.instance);used.insert(d.instance);break;}
    }
}
bool pad_based(unsigned type){return type==GamepadClass || type==NavigationClass;}
std::vector<Guid> members(unsigned type,const std::vector<input::Gamepad>& pads,const std::vector<input::Device>& devices,const std::map<Guid,Guid>& pad_hid){
    std::vector<Guid> out;
    switch(type){
    case GamepadClass:case NavigationClass:for(const auto& p:pads)out.push_back(p.device);break;
    case RawClass:
        for(const auto& d:devices)if(hid_controller(d))out.push_back(d.instance);
        for(const auto& p:pads)if(!pad_hid.contains(p.device))out.push_back(p.device);
        break;
    case WheelClass:for(const auto& d:devices)if(is_wheel(d))out.push_back(d.instance);break;
    case FlightClass:for(const auto& d:devices)if(flight_axes(d))out.push_back(d.instance);break;
    default:break; // ArcadeStick：HID 沒有通用的街機搖桿用途碼，需要個別裝置對照才能辨識，因此不列出任何裝置。
    }
    return out;
}
// 換成目標類別使用的裝置識別：手把類別用 GameController GUID，HID 類別用 HID GUID（未配對手把的 Raw 物件沿用手把 GUID）。
Guid map_identity(unsigned from,const Guid& id,unsigned to,const std::map<Guid,Guid>& pad_hid){
    if(pad_based(from)==pad_based(to))return id;
    if(pad_based(from)){const auto it=pad_hid.find(id);return it==pad_hid.end()?id:it->second;}
    for(const auto& [pad,hid]:pad_hid)if(hid==id)return pad;
    return id;
}

// ---- 力回饋：WinRT 效果參數換成 DirectInput 效果參數 ----
std::int32_t level(double value){return static_cast<std::int32_t>(std::clamp<double>(std::round(value*10000.0),-10000.0,10000.0));}
std::uint32_t magnitude(double value){return static_cast<std::uint32_t>(std::clamp<double>(std::round(std::fabs(value)*10000.0),0.0,10000.0));}
std::uint32_t microseconds(std::uint64_t ticks){return ticks/10>=UINT32_MAX?UINT32_MAX:static_cast<std::uint32_t>(ticks/10);}
void put32(std::vector<std::uint8_t>& bytes,std::uint32_t value){for(unsigned i=0;i<4;++i)bytes.push_back(static_cast<std::uint8_t>(value>>(i*8)));}
// 後端效果類型：0 Constant、1 Ramp、2～6 Periodic（Square／Sine／Triangle／SawtoothUp／SawtoothDown）、7～10 Condition（Spring／Damper／Inertia／Friction）。
unsigned backend_effect(unsigned type,unsigned kind){
    switch(type){case ConstantClass:return 0;case RampClass:return 1;case PeriodicClass:return 2+std::min(kind,4U);default:return 7+std::min(kind,3U);}
}
// 軸取馬達的致動軸（最多 3 軸，以物件偏移表示），方向為笛卡兒座標；單軸效果的方向由強度正負號表示。
// 包絡增益相對於向量強度：持續段強度＝向量長度 × sustainGain，起始／釋放層級＝向量長度 × attack／releaseGain。
std::optional<input::EffectParameters> ff_parameters(unsigned type,const WinrtForceEffect& e,const input::Device& d){
    const auto axes=actuators(d);if(axes.empty())return std::nullopt;
    input::EffectParameters p;p.flags=0x12;for(const auto* axis:axes)p.axes.push_back(input::default_offset(d,*axis));
    const auto n=axes.size();
    auto vector=e.vector;
    if(type==RampClass && vector[0]==0 && vector[1]==0 && vector[2]==0)vector=e.end_vector;
    double length=0;for(std::size_t i=0;i<n;++i)length+=static_cast<double>(vector[i])*vector[i];length=std::sqrt(length);
    const double strength=n==1?vector[0]:length; // 單軸帶正負號
    if(n==1)p.direction={0};
    else {p.direction.assign(n,0);if(length>0)for(std::size_t i=0;i<n;++i)p.direction[i]=level(vector[i]/length);else p.direction[0]=10000;}
    const double sustain=e.envelope_gains?std::clamp<double>((*e.envelope_gains)[1],0.0,1.0):1.0;
    if(type==ConditionClass)p.duration=UINT32_MAX;
    else if(e.envelope_gains){
        const auto total=e.times[1]+e.times[2]+e.times[3];
        p.duration=microseconds(total);p.delay=microseconds(e.times[0]);
        p.envelope=std::array<std::uint32_t,4>{magnitude(std::clamp<double>((*e.envelope_gains)[0],0.0,1.0)*strength),microseconds(e.times[1]),
            magnitude(std::clamp<double>((*e.envelope_gains)[2],0.0,1.0)*strength),microseconds(e.times[3])};
    }else p.duration=microseconds(e.times[0]);
    p.gain=magnitude(std::clamp(e.gain,0.0,1.0));
    switch(type){
    case ConstantClass:put32(p.specific,static_cast<std::uint32_t>(level(strength*sustain)));break;
    case RampClass:{
        // 起點強度沿方向；終點向量投影到同一方向。
        double end=0;
        if(n==1)end=e.end_vector[0];
        else if(length>0){for(std::size_t i=0;i<n;++i)end+=static_cast<double>(e.end_vector[i])*vector[i]/length;}
        const double start=(type==RampClass && e.vector==vector)?strength:0.0;
        put32(p.specific,static_cast<std::uint32_t>(level(start*sustain)));put32(p.specific,static_cast<std::uint32_t>(level(end*sustain)));
        break;
    }
    case PeriodicClass:{
        // DIPERIODIC：強度、偏移（bias）、相位（百分之一度）、週期（微秒）；單軸負向以相位 180° 表示。
        double phase=std::fmod(static_cast<double>(e.values[1]),1.0);if(phase<0)phase+=1.0;
        auto hundredths=static_cast<std::uint32_t>(std::lround(phase*36000.0))%36000U;
        if(n==1 && strength<0)hundredths=(hundredths+18000U)%36000U;
        const double frequency=e.values[0];
        const auto period=frequency>0?static_cast<std::uint32_t>(std::min<double>(std::round(1e6/frequency),UINT32_MAX-1.0)):0U;
        put32(p.specific,magnitude(strength*sustain));put32(p.specific,static_cast<std::uint32_t>(level(e.values[2])));put32(p.specific,hundredths);put32(p.specific,period);
        break;
    }
    default:
        // 單一 DICONDITION 沿方向套用：偏移（bias）、正／負係數、正／負飽和、死區。
        put32(p.specific,static_cast<std::uint32_t>(level(e.values[5])));put32(p.specific,static_cast<std::uint32_t>(level(e.values[0])));put32(p.specific,static_cast<std::uint32_t>(level(e.values[1])));
        put32(p.specific,magnitude(e.values[2]));put32(p.specific,magnitude(e.values[3]));put32(p.specific,magnitude(std::clamp<double>(e.values[4],0.0,1.0)));
        break;
    }
    return p;
}
}
}

std::uint64_t WindowsServices::winrt_gamepad_view(GuestState&,GuestMemory& memory,const std::shared_ptr<WinrtGamepadObject>& object,unsigned kind){
    auto& bridge=dinput_->winrt_gamepads;
    if(const auto it=object->interfaces.find(kind);it!=object->interfaces.end())return it->second;
    const auto bits=static_cast<std::uint8_t>(x86_?32:64);const unsigned unit=bits/8;
    if(!bridge.tables.contains(kind)){
        const auto methods=winrt_gamepad::slots(kind,x86_);const auto table=allocate_heap(memory,methods.size()*unit);if(!table)throw std::bad_alloc{};
        for(unsigned i=0;i<methods.size();++i)memory.store(GuestAddress{table+i*unit},bits,resolve("internal-dinput",methods[i]).value);
        bridge.tables.emplace(kind,table);
    }
    const auto address=allocate_heap(memory,unit);if(!address)throw std::bad_alloc{};
    memory.store(GuestAddress{address},bits,bridge.tables.at(kind));bridge.views.emplace(address,WinrtGamepadBridge::Interface{object,kind});
    object->interfaces.emplace(kind,address);if(!object->canonical)object->canonical=address;return address;
}
std::uint32_t WindowsServices::release_winrt_gamepad(GuestState& state,GuestMemory& memory,const std::shared_ptr<WinrtGamepadObject>& object){
    if(!object->references)throw HostCallFault("WinRT 控制器物件重複釋放");
    if(--object->references)return object->references;
    auto items=std::move(object->items);
    for(const auto& [kind,address]:object->interfaces){(void)kind;dinput_->winrt_gamepads.views.erase(address);(void)free_heap(memory,address,state);}
    object->interfaces.clear();object->canonical=0;
    // 效果物件釋放時一併釋放已載入的後端效果（後端效果解構時自裝置移除）。
    object->effect.reset();
    for(const auto& item:items)(void)release_winrt_gamepad(state,memory,item);
    return 0;
}
std::optional<std::uint32_t> WindowsServices::activate_winrt_gamepad(GuestState& state,GuestMemory& memory,std::u16string_view name,bool activate,std::uint64_t iid_pointer,std::uint64_t output){
    using namespace winrt_gamepad;
    const auto type=wgi::activatable_class(name);if(!type)return {};
    if(!runtime_.network.external_io)return 0x80070032U;
    prepare_input_backend();if(!input_backend())return 0x80070032U;
    auto& bridge=dinput_->winrt_gamepads;
    const auto bits=static_cast<std::uint8_t>(x86_?32:64);
    if(activate){
        // RoActivateInstance：控制器由裝置列舉取得、沒有公開建構子；效果中只有 Constant／Ramp 有預設建構子。
        if(controller_class(*type))return 0x8000000eU;
        if(*type!=ConstantClass && *type!=RampClass)return 0x80004001U;
        const auto effect=wgi::make_effect(*type,0);
        memory.store(GuestAddress{output},bits,winrt_gamepad_view(state,memory,effect,wgi::default_view(*effect)));
        return 0;
    }
    auto& class_factory=bridge.factories[*type];
    if(!class_factory){class_factory=std::make_shared<WinrtGamepadObject>();class_factory->type=*type;} // 系統工廠持有一個程序內引用。
    // DLL 匯出固定取得 IActivationFactory；RoGetActivationFactory 則依呼叫端指定 IID。
    input::Guid iid=iid_activation;
    if(iid_pointer)memory.read(GuestAddress{iid_pointer},iid);
    const auto list=wgi::interfaces(*class_factory);unsigned kind=UINT32_MAX;
    if(iid==iid_inspectable || iid==iid_agile || iid==dinput::unknown)kind=list.front().second;
    else for(const auto& [id,view]:list)if(id==iid){kind=view;break;}
    if(kind==UINT32_MAX)return 0x80004002U;
    if(controller_class(*type))poll_winrt_gamepads(state,memory,true);
    if(class_factory->references==UINT32_MAX)return 0x8007000eU;
    const auto address=winrt_gamepad_view(state,memory,class_factory,kind);++class_factory->references;
    memory.store(GuestAddress{output},bits,address);
    return 0;
}
void WindowsServices::poll_winrt_gamepads(const GuestState& origin,GuestMemory& memory,bool force){
    if(!dinput_ || !dinput_->backend)return;
    using namespace winrt_gamepad;
    auto& bridge=dinput_->winrt_gamepads;
    if(bridge.factories.empty() && bridge.controllers.empty() && bridge.motors.empty() && bridge.pending.empty())return;
    const auto now=detail::monotonic_ticks();
    if(!force && bridge.polled && now-bridge.polled<20000)return;
    bridge.polled=now;
    auto state=origin;
    const auto pads=dinput_->backend->gamepads();
    const auto devices=dinput_->backend->devices();
    wgi::pair_pads(bridge.pad_hid,pads,devices);
    const auto notify=[&](const std::shared_ptr<WinrtGamepadObject>& item,unsigned event){
        const auto kind=(item->type<<3)|event;
        for(const auto& [token,subscription]:bridge.subscriptions){
            (void)token;if(subscription->kind!=kind || subscription->removed || subscription->owner->kind!=WinrtGamepadObject::Kind::Factory)continue;
            const auto id=bridge.next_event++;++subscription->pending;++item->references;
            bridge.pending.emplace(id,WinrtGamepadBridge::Event{subscription,item});
        }
    };
    std::array<std::vector<Guid>,NavigationClass+1> current;
    for(unsigned type=GamepadClass;type<=NavigationClass;++type){
        current[type]=wgi::members(type,pads,devices,bridge.pad_hid);
        if(!bridge.factories.contains(type))continue;
        for(const auto& id:current[type])if(!bridge.controllers.contains({type,id})){
            auto object=wgi::make_controller(type,id);(void)winrt_gamepad_view(state,memory,object,wgi::default_view(*object));
            bridge.controllers.emplace(std::pair{type,id},object);
            if(bridge.initialized&(1U<<type))notify(object,0);
        }
        bridge.initialized|=1U<<type;
    }
    for(auto it=bridge.controllers.begin();it!=bridge.controllers.end();){
        const auto [type,id]=it->first;const auto& list=current[type];
        if(std::find(list.begin(),list.end(),id)!=list.end()){++it;continue;}
        auto object=it->second;notify(object,1);
        if(type==GamepadClass)dinput_->gamepad_vibrations.erase(id);
        it=bridge.controllers.erase(it);(void)release_winrt_gamepad(state,memory,object);
    }
    for(auto it=bridge.motors.begin();it!=bridge.motors.end();){
        const auto* device=wgi::find_device(devices,it->first);
        if(device && wgi::force_feedback(*device)){++it;continue;}
        auto object=it->second;it=bridge.motors.erase(it);(void)release_winrt_gamepad(state,memory,object);
    }
    for(auto& [event,pending]:bridge.pending){
        if(pending.dispatched)continue;
        GuestCallback callback{resolve("internal-dinput","Winrt.Dispatch").value,{event}};callback.wide_arguments=1;
        if(queue_pool_callback(state,memory,std::move(callback)))break; // 執行緒池暫滿時保留，下一次輪詢重試。
        pending.dispatched=true;
    }
}
std::optional<std::uint32_t> WindowsServices::invoke_winrt_gamepad(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    return service_callback::invoke<std::optional<std::uint32_t>>(
        this,threads_.current,state,memory,service.symbol,
        [this](GuestState& s,GuestMemory& m,std::uint64_t target,std::vector<std::uint64_t> args,std::uint64_t id){start_callbacks(s,m,{{target,std::move(args)}},Continuation::NestedResult,id);},
        [this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            using namespace winrt_gamepad;using ObjectKind=WinrtGamepadObject::Kind;
            const WindowsCall call(s,m,service);const auto name=service.symbol;const unsigned unit=x86_?4:8;const auto bits=static_cast<std::uint8_t>(unit*8);
            const auto finish=[&](std::uint64_t value){call.return_to(s,value);return std::optional<std::uint32_t>{};};
            constexpr std::uint32_t pointer_error=0x80004003U,invalid_argument=0x80070057U,bounds=0x8000000bU,illegal_call=0x8000000eU,not_connected=0x8007048fU,not_implemented=0x80004001U;
            const auto output=[&](std::uint64_t address,std::size_t size){if(!address)throw MemoryFault(GuestAddress{},Access::Write,size,"WinRT 輸出指標為空");m.check(GuestAddress{address},size,Access::Write);};
            const auto clear=[&](std::uint64_t address){output(address,unit);m.store(GuestAddress{address},bits,0);};
            const auto method=[&](std::uint64_t address,unsigned slot){const auto table=m.load(GuestAddress{address},bits);return m.load(GuestAddress{table+slot*unit},bits);};
            const auto ticks=[]{return detail::monotonic_ticks()/10;};
            const auto failed=[](std::uint32_t result){return (result&0x80000000U)!=0;};
            if(!dinput_)co_return finish(pointer_error);
            auto& bridge=dinput_->winrt_gamepads;
            try{
                if(name=="Winrt.Dispatch"){
                    const auto event=bridge.pending.find(call(0));if(event==bridge.pending.end())co_return finish(0);
                    const auto id=event->first;const auto subscription=event->second.subscription;const auto item=event->second.pad;
                    const auto address=winrt_gamepad_view(s,m,item,wgi::default_view(*item));
                    // EventHandler<T>::Invoke(this, sender, args)，系統靜態事件的 sender 為 NULL。
                    (void)co_await service_callback::call(method(subscription->handler,3),{subscription->handler,0,address});
                    bridge.pending.erase(id);(void)release_winrt_gamepad(s,m,item);
                    if(!subscription->pending)throw HostCallFault("WinRT 控制器事件引用不平衡");
                    --subscription->pending;
                    if(subscription->removed && !subscription->pending){
                        (void)release_winrt_gamepad(s,m,subscription->owner);
                        (void)co_await service_callback::call(method(subscription->handler,2),{subscription->handler});
                    }
                    co_return finish(0);
                }
                const auto found=bridge.views.find(call(0));if(found==bridge.views.end())co_return finish(pointer_error);
                const auto object=found->second.object;
                const auto retain=[&](const std::shared_ptr<WinrtGamepadObject>& item,unsigned kind){
                    if(item->references==UINT32_MAX)throw std::bad_alloc{};
                    const auto address=winrt_gamepad_view(s,m,item,kind);++item->references;return address;
                };
                const auto retain_default=[&](const std::shared_ptr<WinrtGamepadObject>& item){return retain(item,wgi::default_view(*item));};
                const auto hstring=[&](std::u16string_view text)->std::uint64_t{
                    if(text.empty())return 0;
                    const auto bytes=utf16_bytes(text);const auto handle=allocate_heap(m,24+bytes.size());if(!handle)throw std::bad_alloc{};
                    m.write(GuestAddress{handle+24},bytes);winrt_header::write(m,handle,handle+24,static_cast<std::uint32_t>(text.size()),false);
                    runtime_.winrt_strings.emplace(handle,WinrtString{handle+24,static_cast<std::uint32_t>(text.size()),1});return handle;
                };
                const auto make_vector=[&](unsigned element,std::vector<std::shared_ptr<WinrtGamepadObject>> items)->std::uint64_t{
                    auto vector=std::make_shared<WinrtGamepadObject>();vector->kind=ObjectKind::Vector;vector->type=element;vector->items=std::move(items);
                    for(const auto& item:vector->items)++item->references;
                    try{return winrt_gamepad_view(s,m,vector,collection_view(element,0));}
                    catch(...){(void)release_winrt_gamepad(s,m,vector);throw;}
                };
                const auto make_async=[&](unsigned type,std::uint32_t result)->std::uint64_t{
                    auto operation=std::make_shared<WinrtGamepadObject>();operation->kind=ObjectKind::Async;operation->type=type;
                    operation->async_id=bridge.next_async++;if(!bridge.next_async)bridge.next_async=1;operation->async_result=result;
                    return winrt_gamepad_view(s,m,operation,AsyncOperation);
                };
                // 未列入清單類別的控制器在 FromGameController 時才建立；裝置移除時由輪詢一併釋放。
                const auto controller=[&](unsigned type,const Guid& id)->std::shared_ptr<WinrtGamepadObject>{
                    if(const auto it=bridge.controllers.find({type,id});it!=bridge.controllers.end())return it->second;
                    if(!dinput_->backend)return {};
                    const auto list=wgi::members(type,dinput_->backend->gamepads(),dinput_->backend->devices(),bridge.pad_hid);
                    if(std::find(list.begin(),list.end(),id)==list.end())return {};
                    auto item=wgi::make_controller(type,id);(void)winrt_gamepad_view(s,m,item,wgi::default_view(*item));
                    bridge.controllers.emplace(std::pair{type,id},item);return item;
                };
                const auto motor=[&](const input::Device& device)->std::shared_ptr<WinrtGamepadObject>{
                    if(const auto it=bridge.motors.find(device.instance);it!=bridge.motors.end())return it->second;
                    if(!wgi::force_feedback(device))return {};
                    auto item=std::make_shared<WinrtGamepadObject>();item->kind=ObjectKind::Motor;item->type=MotorClass;item->device=device.instance;
                    (void)winrt_gamepad_view(s,m,item,Motor);bridge.motors.emplace(device.instance,item);return item;
                };
                // Win64 的 FLOAT／DOUBLE 依位置走 XMM0～3，其後在堆疊槽；Win32 全部以值放在堆疊。
                const auto real64=[&](unsigned index)->double{
                    if(x86_ || index>=4)return std::bit_cast<double>(call(index));
                    std::uint64_t value=0;for(unsigned i=0;i<8;++i)value|=std::uint64_t{s.xmm[index][i]}<<(i*8);return std::bit_cast<double>(value);
                };
                if(name=="Winrt.QueryInterface"){
                    clear(call(2));if(!call(1))co_return finish(pointer_error);
                    Guid iid{};m.read(GuestAddress{call(1)},iid);unsigned kind=UINT32_MAX;
                    if(iid==dinput::unknown || iid==iid_inspectable || iid==iid_agile){
                        for(const auto& [key,address]:object->interfaces)if(address==object->canonical){kind=key;break;}
                    }else for(const auto& [id,key]:wgi::interfaces(*object))if(iid==id){kind=key;break;}
                    if(kind==UINT32_MAX)co_return finish(no_interface);
                    m.store(GuestAddress{call(2)},bits,retain(object,kind));co_return finish(0);
                }
                if(name=="Winrt.AddRef"){if(object->references==UINT32_MAX)co_return finish(UINT32_MAX);co_return finish(++object->references);}
                if(name=="Winrt.Release"){
                    // 非同步作業最後一個引用釋放時，一併釋放保存的完成處理常式。
                    const auto handler=object->kind==ObjectKind::Async && object->references==1?object->async_handler:0;
                    const auto remaining=release_winrt_gamepad(s,m,object);
                    if(handler){object->async_handler=0;(void)co_await service_callback::call(method(handler,2),{handler});}
                    co_return finish(remaining);
                }
                if(name=="Winrt.GetIids"){
                    output(call(1),4);output(call(2),unit);m.store(GuestAddress{call(1)},32,0);m.store(GuestAddress{call(2)},bits,0);
                    const auto ids=wgi::interfaces(*object);const auto data=allocate_heap(m,ids.size()*16);if(!data)throw std::bad_alloc{};
                    for(unsigned i=0;i<ids.size();++i)m.write(GuestAddress{data+i*16},ids[i].first);
                    m.store(GuestAddress{call(1)},32,ids.size());m.store(GuestAddress{call(2)},bits,data);co_return finish(0);
                }
                if(name=="Winrt.GetRuntimeClassName"){clear(call(1));m.store(GuestAddress{call(1)},bits,hstring(wgi::runtime_name(*object)));co_return finish(0);}
                if(name=="Winrt.GetTrustLevel"){output(call(1),4);m.store(GuestAddress{call(1)},32,0);co_return finish(0);}
                if(name=="Winrt.ActivateInstance"){
                    const auto target=call(1);clear(target);
                    if(object->kind!=ObjectKind::Factory)co_return finish(no_interface);
                    if(object->type==ConstantClass || object->type==RampClass){
                        const auto effect=wgi::make_effect(object->type,0);
                        m.store(GuestAddress{target},bits,winrt_gamepad_view(s,m,effect,wgi::default_view(*effect)));co_return finish(0);
                    }
                    // 控制器沒有公開建構子；Periodic／Condition 只能以種類參數經工廠建立。
                    co_return finish(controller_class(object->type)?illegal_call:not_implemented);
                }
                const bool add=name=="Winrt.Added" || name=="Winrt.Removed" || name=="Winrt.HeadsetConnected" || name=="Winrt.HeadsetDisconnected" || name=="Winrt.UserChanged";
                const bool remove=name=="Winrt.RemoveAdded" || name=="Winrt.RemoveRemoved" || name=="Winrt.RemoveHeadsetConnected" || name=="Winrt.RemoveHeadsetDisconnected" || name=="Winrt.RemoveUserChanged";
                const auto event_kind=[&]()->unsigned{
                    unsigned event=4;
                    if(name=="Winrt.Added" || name=="Winrt.RemoveAdded")event=0;
                    else if(name=="Winrt.Removed" || name=="Winrt.RemoveRemoved")event=1;
                    else if(name=="Winrt.HeadsetConnected" || name=="Winrt.RemoveHeadsetConnected")event=2;
                    else if(name=="Winrt.HeadsetDisconnected" || name=="Winrt.RemoveHeadsetDisconnected")event=3;
                    // 類別靜態事件依工廠類別區分；控制器執行個體事件以擁有者區分。
                    return object->kind==ObjectKind::Factory?(object->type<<3)|event:event;
                };
                if(add){
                    output(call(2),8);m.store(GuestAddress{call(2)},64,0);if(!call(1))co_return finish(pointer_error);
                    // 註冊前先取得清單，避免把既有控制器誤報為新插入。
                    poll_winrt_gamepads(s,m,true);
                    auto subscription=std::make_shared<WinrtGamepadSubscription>();subscription->handler=call(1);subscription->kind=event_kind();subscription->owner=object;
                    const auto target=call(2);
                    (void)co_await service_callback::call(method(subscription->handler,1),{subscription->handler});
                    subscription->token=bridge.next_token++;++object->references;bridge.subscriptions.emplace(subscription->token,subscription);
                    m.store(GuestAddress{target},64,subscription->token);co_return finish(0);
                }
                if(remove){
                    const auto it=bridge.subscriptions.find(call(1));
                    if(it==bridge.subscriptions.end() || it->second->kind!=event_kind() || it->second->owner!=object)co_return finish(0);
                    const auto subscription=it->second;bridge.subscriptions.erase(it);subscription->removed=true;
                    if(!subscription->pending){(void)release_winrt_gamepad(s,m,object);(void)co_await service_callback::call(method(subscription->handler,2),{subscription->handler});}
                    co_return finish(0);
                }
                if(name=="Winrt.Gamepads"){
                    const auto target=call(1);clear(target);
                    if(object->kind!=ObjectKind::Factory || !controller_class(object->type))co_return finish(no_interface);
                    poll_winrt_gamepads(s,m,true);
                    std::vector<std::shared_ptr<WinrtGamepadObject>> items;
                    for(const auto& [key,item]:bridge.controllers)if(key.first==object->type)items.push_back(item);
                    m.store(GuestAddress{target},bits,make_vector(object->type,std::move(items)));co_return finish(0);
                }
                if(name=="Winrt.FromController"){
                    const auto destination=call(2),source=call(1);
                    clear(destination);if(!source)co_return finish(invalid_argument);
                    if(object->kind!=ObjectKind::Factory || !controller_class(object->type))co_return finish(no_interface);
                    const auto target=object->type;
                    if(const auto it=bridge.views.find(source);it!=bridge.views.end()){
                        const auto from=it->second.object;
                        if(from->kind!=ObjectKind::Pad)co_return finish(0);
                        if(from->type==target){m.store(GuestAddress{destination},bits,retain_default(from));co_return finish(0);}
                        poll_winrt_gamepads(s,m,true);
                        if(const auto item=controller(target,wgi::map_identity(from->type,from->device,target,bridge.pad_hid)))m.store(GuestAddress{destination},bits,retain_default(item));
                        co_return finish(0);
                    }
                    // 客體自行實作的 IGameController：查詢目標類別的預設介面。
                    const auto scratch=allocate_heap(m,16+unit);if(!scratch)throw std::bad_alloc{};m.write(GuestAddress{scratch},wgi::controller_iid(target));m.store(GuestAddress{scratch+16},bits,0);
                    const auto result=static_cast<std::uint32_t>(co_await service_callback::call(method(source,0),{source,scratch,scratch+16}));
                    if(!failed(result))m.store(GuestAddress{destination},bits,m.load(GuestAddress{scratch+16},bits));
                    (void)free_heap(m,scratch,s);co_return finish(result==no_interface?0:result);
                }
                if(name=="Winrt.GetAt" || name=="Winrt.Current"){
                    const auto index=name=="Winrt.Current"?object->cursor:static_cast<std::size_t>(static_cast<std::uint32_t>(call(1)));const auto target=call(name=="Winrt.Current"?1:2);
                    clear(target);if(index>=object->items.size())co_return finish(bounds);
                    m.store(GuestAddress{target},bits,retain_default(object->items[index]));co_return finish(0);
                }
                if(name=="Winrt.Size"){output(call(1),4);m.store(GuestAddress{call(1)},32,object->items.size());co_return finish(0);}
                if(name=="Winrt.IndexOf"){
                    output(call(2),4);output(call(3),1);m.store(GuestAddress{call(2)},32,0);m.store(GuestAddress{call(3)},8,0);
                    const auto candidate=bridge.views.find(call(1));
                    if(candidate!=bridge.views.end())for(std::size_t i=0;i<object->items.size();++i)if(object->items[i]==candidate->second.object){m.store(GuestAddress{call(2)},32,i);m.store(GuestAddress{call(3)},8,1);break;}
                    co_return finish(0);
                }
                if(name=="Winrt.First"){
                    clear(call(1));auto iterator=std::make_shared<WinrtGamepadObject>();iterator->kind=ObjectKind::Iterator;iterator->type=object->type;iterator->items=object->items;
                    for(const auto& item:iterator->items)++item->references;
                    try{m.store(GuestAddress{call(1)},bits,winrt_gamepad_view(s,m,iterator,collection_view(object->type,2)));}
                    catch(...){(void)release_winrt_gamepad(s,m,iterator);throw;}co_return finish(0);
                }
                if(name=="Winrt.HasCurrent" || name=="Winrt.MoveNext"){
                    output(call(1),1);if(name=="Winrt.MoveNext" && object->cursor<object->items.size())++object->cursor;
                    m.store(GuestAddress{call(1)},8,object->cursor<object->items.size());co_return finish(0);
                }
                if(name=="Winrt.GetMany" || name=="Winrt.IteratorGetMany"){
                    const bool iterator=name=="Winrt.IteratorGetMany";const auto start=iterator?object->cursor:static_cast<std::size_t>(static_cast<std::uint32_t>(call(1)));
                    const auto capacity=static_cast<std::uint32_t>(call(iterator?1:2));const auto data=call(iterator?2:3),actual=call(iterator?3:4);
                    output(actual,4);m.store(GuestAddress{actual},32,0);if(start>object->items.size())co_return finish(bounds);
                    const auto count=std::min<std::size_t>(capacity,object->items.size()-start);if(capacity)output(data,static_cast<std::size_t>(capacity)*unit);
                    for(std::size_t i=0;i<count;++i)m.store(GuestAddress{data+i*unit},bits,retain_default(object->items[start+i]));
                    if(iterator)object->cursor+=count;m.store(GuestAddress{actual},32,count);co_return finish(0);
                }

                // ---- IAsyncOperation<T>／IAsyncInfo：作業建立時即已完成 ----
                if(object->kind==ObjectKind::Async){
                    if(name=="Async.PutCompleted"){
                        const auto handler=call(1),self=call(0);
                        if(!handler)co_return finish(pointer_error);
                        if(object->async_closed)co_return finish(illegal_call);
                        if(object->async_invoked)co_return finish(0x80000018U); // E_ILLEGAL_DELEGATE_ASSIGNMENT
                        object->async_invoked=true;
                        (void)co_await service_callback::call(method(handler,1),{handler});object->async_handler=handler;
                        // AsyncOperationCompletedHandler<T>::Invoke(this, asyncInfo, AsyncStatus::Completed)；回呼期間保住作業。
                        ++object->references;
                        (void)co_await service_callback::call(method(handler,3),{handler,self,1});
                        if(!release_winrt_gamepad(s,m,object) && object->async_handler){
                            const auto stored=object->async_handler;object->async_handler=0;
                            (void)co_await service_callback::call(method(stored,2),{stored});
                        }
                        co_return finish(0);
                    }
                    if(name=="Async.GetCompleted"){
                        const auto target=call(1);clear(target);const auto handler=object->async_handler;
                        if(handler){(void)co_await service_callback::call(method(handler,1),{handler});m.store(GuestAddress{target},bits,handler);}
                        co_return finish(0);
                    }
                    if(name=="Async.GetResults"){
                        if(object->async_closed)co_return finish(illegal_call);
                        if(object->type==AsyncLoadClass){output(call(1),4);m.store(GuestAddress{call(1)},32,object->async_result);}
                        else {output(call(1),1);m.store(GuestAddress{call(1)},8,object->async_result!=0);}
                        co_return finish(0);
                    }
                    if(name=="Async.Id"){output(call(1),4);m.store(GuestAddress{call(1)},32,object->async_id);co_return finish(0);}
                    if(name=="Async.Status"){output(call(1),4);if(object->async_closed)co_return finish(illegal_call);m.store(GuestAddress{call(1)},32,1);co_return finish(0);}
                    if(name=="Async.ErrorCode"){output(call(1),4);if(object->async_closed)co_return finish(illegal_call);m.store(GuestAddress{call(1)},32,0);co_return finish(0);}
                    if(name=="Async.Cancel")co_return finish(0);
                    if(name=="Async.Close"){object->async_closed=true;co_return finish(0);}
                    co_return finish(no_interface);
                }

                // ---- PeriodicForceEffect／ConditionForceEffect 工廠 ----
                if(name=="Ff.CreatePeriodic" || name=="Ff.CreateCondition"){
                    const bool periodic=name=="Ff.CreatePeriodic";const auto kind=static_cast<std::uint32_t>(call(1));const auto target=call(2);clear(target);
                    if(object->kind!=ObjectKind::Factory || object->type!=(periodic?PeriodicClass:ConditionClass))co_return finish(no_interface);
                    if(kind>(periodic?4U:3U))co_return finish(invalid_argument);
                    const auto effect=wgi::make_effect(object->type,kind);
                    m.store(GuestAddress{target},bits,winrt_gamepad_view(s,m,effect,wgi::default_view(*effect)));co_return finish(0);
                }

                // ---- IForceFeedbackEffect 與各效果的參數設定 ----
                if(object->kind==ObjectKind::Effect){
                    auto& e=*object->effect;
                    const auto motor_state=[&](std::uint32_t& flags){return dinput_->backend?dinput_->backend->ff_state(e.device,flags):not_implemented;};
                    if(name=="Ff.GetGain"){output(call(1),8);m.store(GuestAddress{call(1)},64,std::bit_cast<std::uint64_t>(e.gain));co_return finish(0);}
                    if(name=="Ff.PutGain"){
                        const auto gain=real64(1);if(!std::isfinite(gain) || gain<0 || gain>1)co_return finish(invalid_argument);
                        e.gain=gain;
                        if(e.loaded){e.parameters.gain=wgi::magnitude(gain);(void)e.loaded->set(e.parameters,0x04);} // DIEP_GAIN
                        co_return finish(0);
                    }
                    if(name=="Ff.State"){
                        // ForceFeedbackEffectState：Stopped 0、Running 1、Paused 2、Faulted 3。
                        output(call(1),4);std::uint32_t value=0;
                        if(e.loaded){
                            std::uint32_t status=0,flags=0;const auto error=e.loaded->status(status);
                            const auto paused=bridge.motors.contains(e.device) && bridge.motors.at(e.device)->paused;
                            if(failed(error))value=3;
                            else if(paused || (!failed(motor_state(flags)) && (flags&4)))value=2;
                            else value=(status&1)?1U:0U;
                        }
                        m.store(GuestAddress{call(1)},32,value);co_return finish(0);
                    }
                    if(name=="Ff.Start"){
                        if(!e.loaded)co_return finish(0); // 尚未載入馬達的效果沒有可播放的裝置
                        const auto result=e.loaded->start(std::max<std::uint32_t>(1,e.repeat),0);co_return finish(failed(result)?result:0);
                    }
                    if(name=="Ff.Stop"){if(!e.loaded)co_return finish(0);const auto result=e.loaded->stop();co_return finish(failed(result)?result:0);}
                    if(name=="Ff.PeriodicKind" || name=="Ff.ConditionKind"){output(call(1),4);m.store(GuestAddress{call(1)},32,e.kind);co_return finish(0);}
                    const bool constant=name.starts_with("Ff.Constant"),ramp=name.starts_with("Ff.Ramp"),periodic=name.starts_with("Ff.Periodic"),condition=name.starts_with("Ff.Condition");
                    if(constant || ramp || periodic || condition){
                        const unsigned expected=constant?ConstantClass:ramp?RampClass:periodic?PeriodicClass:ConditionClass;
                        if(object->type!=expected)co_return finish(no_interface);
                        const bool envelope=name.find("Envelope")!=std::string_view::npos;
                        // 依呼叫慣例逐一取出參數：Win64 的 Vector3 以指標傳入、FLOAT 依位置；Win32 以 DWORD 槽依序展開。
                        unsigned position=1;
                        const auto real32=[&]()->float{
                            const auto index=position++;std::uint32_t raw=0;
                            if(!x86_ && index<4){for(unsigned i=0;i<4;++i)raw|=std::uint32_t{s.xmm[index][i]}<<(i*8);}
                            else raw=static_cast<std::uint32_t>(call(index));
                            return std::bit_cast<float>(raw);
                        };
                        const auto vector3=[&]()->std::array<float,3>{
                            std::array<float,3> value{};
                            if(x86_){for(auto& component:value)component=std::bit_cast<float>(static_cast<std::uint32_t>(call(position++)));return value;}
                            const auto pointer=call(position++);if(!pointer)throw MemoryFault(GuestAddress{},Access::Read,12,"Vector3 指標為空");
                            m.check(GuestAddress{pointer},12,Access::Read);
                            for(unsigned i=0;i<3;++i)value[i]=std::bit_cast<float>(static_cast<std::uint32_t>(m.load(GuestAddress{pointer+i*4},32)));
                            return value;
                        };
                        const auto span=[&]()->std::int64_t{
                            if(x86_){const auto low=call(position)&0xffffffffULL,high=call(position+1)&0xffffffffULL;position+=2;return static_cast<std::int64_t>(low|(high<<32));}
                            return static_cast<std::int64_t>(call(position++));
                        };
                        const auto vector=vector3();std::array<float,3> end{};if(ramp)end=vector3();
                        std::array<float,6> values{};
                        if(periodic)for(unsigned i=0;i<3;++i)values[i]=real32();
                        if(condition)for(auto& value:values)value=real32();
                        std::optional<std::array<float,3>> gains;std::array<std::uint64_t,4> times{};std::uint32_t repeat=0;bool valid=true;
                        if(envelope){
                            std::array<float,3> g{};for(auto& value:g)value=real32();gains=g;
                            for(auto& time:times){const auto value=span();if(value<0)valid=false;time=static_cast<std::uint64_t>(std::max<std::int64_t>(value,0));}
                            repeat=static_cast<std::uint32_t>(call(position++));
                        }else if(!condition){const auto value=span();if(value<0)valid=false;times[0]=static_cast<std::uint64_t>(std::max<std::int64_t>(value,0));}
                        for(const auto value:vector)valid=valid && std::isfinite(value);
                        for(const auto value:end)valid=valid && std::isfinite(value);
                        for(const auto value:values)valid=valid && std::isfinite(value);
                        if(gains)for(const auto value:*gains)valid=valid && std::isfinite(value);
                        if(periodic)valid=valid && values[0]>=0;
                        if(!valid)co_return finish(invalid_argument);
                        e.vector=vector;e.end_vector=end;e.values=values;e.envelope_gains=gains;e.times=times;e.repeat=repeat;e.configured=true;
                        // 已載入時立即更新裝置上的效果（期間、增益、方向、包絡、類型參數、啟動延遲）。
                        if(e.loaded && dinput_->backend){
                            const auto devices=dinput_->backend->devices();
                            if(const auto* device=wgi::find_device(devices,e.device))if(auto parameters=wgi::ff_parameters(object->type,e,*device)){e.parameters=std::move(*parameters);(void)e.loaded->set(e.parameters,0x3c5);}
                        }
                        co_return finish(0);
                    }
                    co_return finish(no_interface);
                }

                // ---- ForceFeedbackMotor ----
                if(object->kind==ObjectKind::Motor){
                    if(!dinput_->backend)co_return finish(not_connected);
                    auto& backend=*dinput_->backend;const auto id=object->device;
                    const auto state_flags=[&]()->std::optional<std::uint32_t>{std::uint32_t value=0;if(failed(backend.ff_state(id,value)))return std::nullopt;return value;};
                    const auto effect_of=[&](std::uint64_t address)->std::shared_ptr<WinrtGamepadObject>{
                        const auto it=bridge.views.find(address);if(it==bridge.views.end() || it->second.object->kind!=ObjectKind::Effect)return {};
                        return it->second.object;
                    };
                    if(name=="Ff.Paused"){output(call(1),1);const auto flags=state_flags();m.store(GuestAddress{call(1)},8,flags?(*flags&4)!=0:object->paused);co_return finish(0);}
                    if(name=="Ff.GetMasterGain"){
                        output(call(1),8);std::uint32_t value=0;double gain=object->master_gain;
                        if(!failed(backend.ff_property(id,7,value,false)))gain=std::min(value,10000U)/10000.0;
                        m.store(GuestAddress{call(1)},64,std::bit_cast<std::uint64_t>(gain));co_return finish(0);
                    }
                    if(name=="Ff.PutMasterGain"){
                        const auto gain=real64(1);if(!std::isfinite(gain) || gain<0 || gain>1)co_return finish(invalid_argument);
                        std::uint32_t value=wgi::magnitude(gain);const auto result=backend.ff_property(id,7,value,true);
                        if(failed(result) && result!=not_implemented)co_return finish(result);
                        object->master_gain=gain;co_return finish(0);
                    }
                    if(name=="Ff.Enabled"){output(call(1),1);const auto flags=state_flags();m.store(GuestAddress{call(1)},8,flags?(*flags&0x20)==0:!object->disabled);co_return finish(0);}
                    if(name=="Ff.Axes"){
                        // ForceFeedbackEffectAxes：致動軸依序為 X 1、Y 2、Z 4。
                        output(call(1),4);const auto devices=backend.devices();const auto* device=wgi::find_device(devices,id);
                        const auto count=device?wgi::actuators(*device).size():0;m.store(GuestAddress{call(1)},32,(1U<<count)-1U);co_return finish(0);
                    }
                    if(name=="Ff.PauseAll" || name=="Ff.ResumeAll" || name=="Ff.StopAll"){
                        // DISFFC_PAUSE 4、DISFFC_CONTINUE 8、DISFFC_STOPALL 2。
                        const auto command=name=="Ff.PauseAll"?4U:name=="Ff.ResumeAll"?8U:2U;const auto result=backend.ff_command(id,command);
                        if(failed(result) && result!=not_implemented)co_return finish(result);
                        if(command==4)object->paused=true;else if(command==8)object->paused=false;
                        co_return finish(0);
                    }
                    if(name=="Ff.TryDisable" || name=="Ff.TryEnable" || name=="Ff.TryReset"){
                        // DISFFC_SETACTUATORSOFF 0x20、SETACTUATORSON 0x10、RESET 1；重設會卸載裝置上的全部效果。
                        const auto target=call(1);clear(target);
                        const auto command=name=="Ff.TryDisable"?0x20U:name=="Ff.TryEnable"?0x10U:1U;const bool ok=!failed(backend.ff_command(id,command));
                        if(ok){
                            if(command==0x20)object->disabled=true;else if(command==0x10)object->disabled=false;
                            else {
                                for(const auto& weak:object->loaded_effects)if(const auto effect=weak.lock();effect && effect->device==id)effect->loaded.reset();
                                object->loaded_effects.clear();object->paused=false;
                            }
                        }
                        m.store(GuestAddress{target},bits,make_async(AsyncBoolClass,ok));co_return finish(0);
                    }
                    if(name=="Ff.Load"){
                        const auto target=call(2);clear(target);
                        const auto effect_object=effect_of(call(1));if(!effect_object)co_return finish(invalid_argument);
                        const auto effect=effect_object->effect;
                        // ForceFeedbackLoadEffectResult：Succeeded 0、EffectStorageFull 1、EffectNotSupported 2。
                        std::uint32_t result=2;
                        if(effect->loaded && effect->device==id)result=0;
                        else {
                            effect->loaded.reset();
                            const auto devices=backend.devices();
                            if(const auto* device=wgi::find_device(devices,id)){
                                const auto type=wgi::backend_effect(effect_object->type,effect->kind);
                                auto parameters=wgi::ff_parameters(effect_object->type,*effect,*device);
                                if(parameters && (device->ff_effects&(1U<<type))){
                                    std::uint32_t error=0;auto loaded=backend.effect(id,type,&*parameters,error);
                                    if(loaded && !failed(error)){
                                        effect->loaded=std::move(loaded);effect->device=id;effect->parameters=std::move(*parameters);effect->backend_type=type;
                                        std::erase_if(object->loaded_effects,[](const auto& weak){return weak.expired();});object->loaded_effects.push_back(effect);result=0;
                                    }else if(error==0x80040201U)result=1; // DIERR_DEVICEFULL
                                }
                            }
                        }
                        m.store(GuestAddress{target},bits,make_async(AsyncLoadClass,result));co_return finish(0);
                    }
                    if(name=="Ff.TryUnload"){
                        const auto target=call(2);clear(target);
                        const auto effect_object=effect_of(call(1));if(!effect_object)co_return finish(invalid_argument);
                        const auto effect=effect_object->effect;const bool ok=effect->loaded && effect->device==id;
                        if(ok){(void)effect->loaded->unload();effect->loaded.reset();}
                        m.store(GuestAddress{target},bits,make_async(AsyncBoolClass,ok));co_return finish(0);
                    }
                    co_return finish(no_interface);
                }

                // ---- 控制器執行個體 ----
                if(object->kind!=ObjectKind::Pad)co_return finish(no_interface);
                if(name=="Winrt.Headset" || name=="Winrt.User"){
                    // 後端未提供與 Windows User／Headset 的關聯，這兩個可空屬性因此為 NULL。
                    clear(call(1));co_return finish(0);
                }
                if(name=="Winrt.BatteryReport"){clear(call(1));co_return finish(0);} // 後端沒有電池資訊：TryGetBatteryReport 回傳 NULL。
                if(!dinput_->backend)co_return finish(not_connected);
                std::vector<input::Gamepad> pads;std::vector<input::Device> devices;const input::Gamepad* pad=nullptr;const input::Device* device=nullptr;
                if(wgi::pad_based(object->type)){pads=dinput_->backend->gamepads();pad=wgi::find_pad(pads,object->device);}
                else {
                    devices=dinput_->backend->devices();device=wgi::find_device(devices,object->device);
                    if(!device && object->type==RawClass){pads=dinput_->backend->gamepads();pad=wgi::find_pad(pads,object->device);}
                }
                if(!pad && !device)co_return finish(not_connected);
                if(name=="Winrt.IsWireless"){
                    output(call(1),1);bool wireless=false;
                    if(pad)wireless=pad->wireless.value_or(false);
                    else {std::string path=device->path;std::transform(path.begin(),path.end(),path.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});wireless=path.find("bluetooth")!=std::string::npos;}
                    m.store(GuestAddress{call(1)},8,wireless);co_return finish(0);
                }
                if(object->type==GamepadClass){
                    if(name=="Winrt.GetVibration"){
                        output(call(1),32);const auto vibration=dinput_->gamepad_vibrations.find(object->device);
                        for(unsigned i=0;i<4;++i)m.store(GuestAddress{call(1)+i*8},64,std::bit_cast<std::uint64_t>(vibration==dinput_->gamepad_vibrations.end()?0.0:vibration->second[i]));co_return finish(0);
                    }
                    if(name=="Winrt.PutVibration" || name=="Winrt.PutVibration32"){
                        const auto data=x86_?s.reg(Gpr::Rsp)+8:call(1);m.check(GuestAddress{data},32,Access::Read);std::array<double,4> values;std::array<std::uint16_t,4> motors;
                        for(unsigned i=0;i<4;++i){values[i]=std::bit_cast<double>(m.load(GuestAddress{data+i*8},64));if(!std::isfinite(values[i]) || values[i]<0 || values[i]>1)co_return finish(invalid_argument);motors[i]=static_cast<std::uint16_t>(std::lround(values[i]*65535.0));}
                        const auto error=dinput_->backend->vibrate(object->device,motors);if(error)co_return finish(0x80070000U|(error&65535U));
                        dinput_->gamepad_vibrations[object->device]=values;co_return finish(0);
                    }
                    if(name=="Winrt.Reading"){
                        output(call(1),64);const auto data=call(1);m.write(GuestAddress{data},std::array<std::uint8_t,64>{});
                        m.store(GuestAddress{data},64,ticks());std::uint32_t buttons=0;
                        for(std::size_t i=0;i<wgi::pad_raw_buttons.size();++i)if(pad->buttons&pad->supported_buttons&wgi::pad_raw_buttons[i])buttons|=1U<<i;
                        m.store(GuestAddress{data+8},32,buttons);
                        for(unsigned i=0;i<6;++i){const auto value=i<2?wgi::pad_trigger(*pad,i):wgi::pad_stick(*pad,i-2);m.store(GuestAddress{data+16+i*8},64,std::bit_cast<std::uint64_t>(value));}
                        co_return finish(0);
                    }
                    if(name=="Winrt.ButtonLabel"){
                        output(call(2),4);const auto button=static_cast<std::uint32_t>(call(1));
                        const auto index=button?static_cast<unsigned>(std::countr_zero(button)):32U;const auto label=button && std::has_single_bit(button) && index<wgi::pad_labels.size()?wgi::pad_labels[index]:0U;
                        m.store(GuestAddress{call(2)},32,label);co_return finish(0);
                    }
                    co_return finish(no_interface);
                }
                if(object->type==NavigationClass){
                    if(name=="Winrt.NavReading"){
                        output(call(1),16);const auto data=call(1);const auto [required,optional]=wgi::navigation_buttons(*pad);
                        m.store(GuestAddress{data},64,ticks());m.store(GuestAddress{data+8},32,required);m.store(GuestAddress{data+12},32,optional);co_return finish(0);
                    }
                    if(name=="Winrt.NavRequiredLabel" || name=="Winrt.NavOptionalLabel"){
                        static constexpr std::pair<std::uint32_t,std::uint32_t> required[]{{1,3},{2,4},{4,9},{8,10},{16,5},{32,6},{64,7},{128,8}};
                        static constexpr std::pair<std::uint32_t,std::uint32_t> optional[]{{1,11},{2,12},{4,15},{8,18},{16,14},{32,17},{64,13},{128,16}};
                        output(call(2),4);const auto button=static_cast<std::uint32_t>(call(1));
                        m.store(GuestAddress{call(2)},32,name=="Winrt.NavRequiredLabel"?wgi::single_bit_label(button,required):wgi::single_bit_label(button,optional));co_return finish(0);
                    }
                    co_return finish(no_interface);
                }
                if(object->type==RawClass){
                    const auto l=device?wgi::layout(*device):wgi::Layout{};
                    const std::size_t axis_count=device?l.axes.size():6,button_count=device?l.buttons.size():wgi::pad_raw_buttons.size(),switch_count=device?l.povs.size():0;
                    if(name=="Winrt.RawAxisCount"){output(call(1),4);m.store(GuestAddress{call(1)},32,axis_count);co_return finish(0);}
                    if(name=="Winrt.RawButtonCount"){output(call(1),4);m.store(GuestAddress{call(1)},32,button_count);co_return finish(0);}
                    if(name=="Winrt.RawSwitchCount"){output(call(1),4);m.store(GuestAddress{call(1)},32,switch_count);co_return finish(0);}
                    if(name=="Winrt.RawProductId"){output(call(1),2);m.store(GuestAddress{call(1)},16,device?device->product_id:0);co_return finish(0);}
                    if(name=="Winrt.RawVendorId"){output(call(1),2);m.store(GuestAddress{call(1)},16,device?device->vendor:0);co_return finish(0);}
                    if(name=="Winrt.RawMotors"){
                        const auto target=call(1);clear(target);std::vector<std::shared_ptr<WinrtGamepadObject>> items;
                        if(device)if(const auto item=motor(*device))items.push_back(item);
                        m.store(GuestAddress{target},bits,make_vector(MotorClass,std::move(items)));co_return finish(0);
                    }
                    if(name=="Winrt.RawHaptics"){const auto target=call(1);clear(target);m.store(GuestAddress{target},bits,make_vector(HapticsClass,{}));co_return finish(0);}
                    if(name=="Winrt.RawButtonLabel"){
                        output(call(2),4);m.store(GuestAddress{call(2)},32,0);const auto index=static_cast<std::int32_t>(call(1));
                        if(index<0 || static_cast<std::size_t>(index)>=button_count)co_return finish(bounds);
                        // HID 按鈕沒有通用的標籤對照；未配對的標準控制器沿用 Gamepad 的按鈕標籤。
                        m.store(GuestAddress{call(2)},32,device?0U:wgi::pad_labels[static_cast<std::size_t>(index)]);co_return finish(0);
                    }
                    if(name=="Winrt.RawSwitchKind"){
                        output(call(2),4);m.store(GuestAddress{call(2)},32,0);const auto index=static_cast<std::int32_t>(call(1));
                        if(index<0 || static_cast<std::size_t>(index)>=switch_count)co_return finish(bounds);
                        m.store(GuestAddress{call(2)},32,wgi::switch_kind(device->objects[l.povs[static_cast<std::size_t>(index)]]));co_return finish(0);
                    }
                    if(name=="Winrt.RawReading"){
                        const auto buttons_capacity=static_cast<std::uint32_t>(call(1)),switches_capacity=static_cast<std::uint32_t>(call(3)),axes_capacity=static_cast<std::uint32_t>(call(5));
                        const auto buttons_out=call(2),switches_out=call(4),axes_out=call(6),timestamp=call(7);
                        output(timestamp,8);
                        if(buttons_capacity)output(buttons_out,buttons_capacity);
                        if(switches_capacity)output(switches_out,static_cast<std::size_t>(switches_capacity)*4);
                        if(axes_capacity)output(axes_out,static_cast<std::size_t>(axes_capacity)*8);
                        // 只填入裝置實有的項目；陣列多出的部分清為未按下／置中／0。
                        const auto fill=[&](std::uint64_t address,std::uint32_t capacity,std::size_t count,unsigned size,const auto& value){
                            for(std::size_t i=0;i<capacity;++i)m.store(GuestAddress{address+i*size},static_cast<std::uint8_t>(size*8),i<count?value(i):0);
                        };
                        if(device){
                            fill(buttons_out,buttons_capacity,l.buttons.size(),1,[&](std::size_t i)->std::uint64_t{return wgi::pressed(*device,l.buttons[i]);});
                            fill(switches_out,switches_capacity,l.povs.size(),4,[&](std::size_t i)->std::uint64_t{return wgi::switch_value(*device,l.povs[i]);});
                            fill(axes_out,axes_capacity,l.axes.size(),8,[&](std::size_t i)->std::uint64_t{return std::bit_cast<std::uint64_t>(wgi::unit_value(*device,l.axes[i]));});
                        }else {
                            const auto axes=wgi::pad_raw_axes(*pad);
                            fill(buttons_out,buttons_capacity,wgi::pad_raw_buttons.size(),1,[&](std::size_t i)->std::uint64_t{return (pad->buttons&pad->supported_buttons&wgi::pad_raw_buttons[i])!=0;});
                            fill(switches_out,switches_capacity,0,4,[](std::size_t)->std::uint64_t{return 0;});
                            fill(axes_out,axes_capacity,axes.size(),8,[&](std::size_t i)->std::uint64_t{return std::bit_cast<std::uint64_t>(axes[i]);});
                        }
                        m.store(GuestAddress{timestamp},64,ticks());co_return finish(0);
                    }
                    if(name=="Winrt.RawNonRoamableId"){
                        // 程序內穩定、不跨裝置漫遊的識別：硬體 VID／PID 與裝置執行個體 GUID。
                        const auto target=call(1);clear(target);char text[96];std::string guid;
                        for(const auto byte:object->device){char hex[3];std::snprintf(hex,sizeof hex,"%02X",byte);guid+=hex;}
                        std::snprintf(text,sizeof text,"\\\\?\\HID#VID_%04X&PID_%04X#%s",device?device->vendor&0xffffU:0U,device?device->product_id&0xffffU:0U,guid.c_str());
                        m.store(GuestAddress{target},bits,hstring(utf8_to_utf16_lossy(text)));co_return finish(0);
                    }
                    if(name=="Winrt.RawDisplayName"){const auto target=call(1);clear(target);m.store(GuestAddress{target},bits,hstring(utf8_to_utf16_lossy(device?device->name:pad->name)));co_return finish(0);}
                    co_return finish(no_interface);
                }
                if(!device)co_return finish(not_connected);
                const auto l=wgi::layout(*device);
                const auto first_switch=[&]{return l.povs.empty()?0U:wgi::switch_value(*device,l.povs.front());};
                if(object->type==WheelClass){
                    if(name=="Winrt.WheelHasClutch"){output(call(1),1);m.store(GuestAddress{call(1)},8,wgi::find_axis(*device,2,0xc6).has_value());co_return finish(0);}
                    // HID 沒有手煞車與 H 檔用途碼：這兩項與最大檔位只能由裝置對照表提供，通用裝置回報沒有。
                    if(name=="Winrt.WheelHasHandbrake" || name=="Winrt.WheelHasPatternShifter"){output(call(1),1);m.store(GuestAddress{call(1)},8,0);co_return finish(0);}
                    if(name=="Winrt.WheelMaxGear"){output(call(1),4);m.store(GuestAddress{call(1)},32,0);co_return finish(0);}
                    if(name=="Winrt.WheelMaxAngle"){
                        // 只有描述元另給物理範圍（與邏輯範圍不同）且落在合理角度時才視為旋轉角度。
                        output(call(1),8);double angle=0;
                        if(const auto axis=wgi::steering_axis(*device)){
                            const auto& o=device->objects[*axis];const auto range=static_cast<std::int64_t>(o.physical_maximum)-o.physical_minimum;
                            if((o.physical_minimum!=o.minimum || o.physical_maximum!=o.maximum) && range>=180 && range<=3600)angle=static_cast<double>(range);
                        }
                        m.store(GuestAddress{call(1)},64,std::bit_cast<std::uint64_t>(angle));co_return finish(0);
                    }
                    if(name=="Winrt.WheelMotor"){
                        const auto target=call(1);clear(target);
                        if(const auto item=motor(*device))m.store(GuestAddress{target},bits,retain(item,Motor));
                        co_return finish(0);
                    }
                    if(name=="Winrt.WheelButtonLabel"){output(call(2),4);m.store(GuestAddress{call(2)},32,0);co_return finish(0);}
                    if(name=="Winrt.WheelReading"){
                        // RacingWheelReading：Timestamp、Buttons、Gear、Wheel、Throttle、Brake、Clutch、Handbrake。
                        output(call(1),56);const auto data=call(1);m.write(GuestAddress{data},std::array<std::uint8_t,56>{});
                        m.store(GuestAddress{data},64,ticks());std::uint32_t buttons=0;
                        for(std::size_t i=0;i<l.buttons.size() && i<16;++i)if(wgi::pressed(*device,l.buttons[i]))buttons|=0x40U<<i;
                        buttons|=wgi::dpad_bits(first_switch(),4,8,0x10,0x20);
                        m.store(GuestAddress{data+8},32,buttons);
                        const std::array<double,5> values{wgi::signed_value(*device,wgi::steering_axis(*device)),wgi::pedal_value(*device,wgi::throttle_pedal(*device)),
                            wgi::pedal_value(*device,wgi::find_axis(*device,2,0xc5)),wgi::pedal_value(*device,wgi::find_axis(*device,2,0xc6)),0.0};
                        for(unsigned i=0;i<values.size();++i)m.store(GuestAddress{data+16+i*8},64,std::bit_cast<std::uint64_t>(values[i]));
                        co_return finish(0);
                    }
                    co_return finish(no_interface);
                }
                if(object->type==FlightClass){
                    const auto axes=wgi::flight_axes(*device);
                    if(name=="Winrt.FlightHatKind"){output(call(1),4);m.store(GuestAddress{call(1)},32,l.povs.empty()?2U:wgi::switch_kind(device->objects[l.povs.front()]));co_return finish(0);}
                    if(name=="Winrt.FlightButtonLabel"){output(call(2),4);m.store(GuestAddress{call(2)},32,0);co_return finish(0);}
                    if(name=="Winrt.FlightReading"){
                        // FlightStickReading：Timestamp、Buttons（FirePrimary 1、FireSecondary 2）、HatSwitch、Roll、Pitch、Yaw、Throttle。
                        output(call(1),48);const auto data=call(1);m.write(GuestAddress{data},std::array<std::uint8_t,48>{});
                        m.store(GuestAddress{data},64,ticks());std::uint32_t buttons=0;
                        for(std::size_t i=0;i<l.buttons.size() && i<2;++i)if(wgi::pressed(*device,l.buttons[i]))buttons|=1U<<i;
                        m.store(GuestAddress{data+8},32,buttons);m.store(GuestAddress{data+12},32,first_switch());
                        if(axes){
                            const std::array<double,4> values{wgi::signed_value(*device,axes->roll),wgi::signed_value(*device,axes->pitch),wgi::signed_value(*device,axes->yaw),wgi::pedal_value(*device,axes->throttle)};
                            for(unsigned i=0;i<values.size();++i)m.store(GuestAddress{data+16+i*8},64,std::bit_cast<std::uint64_t>(values[i]));
                        }
                        co_return finish(0);
                    }
                    co_return finish(no_interface);
                }
                if(object->type==ArcadeClass){
                    if(name=="Winrt.ArcadeButtonLabel"){output(call(2),4);m.store(GuestAddress{call(2)},32,0);co_return finish(0);}
                    if(name=="Winrt.ArcadeReading"){
                        // ArcadeStickReading：方向（Up 1、Down 2、Left 4、Right 8）、Action1～6（0x10～0x200）、Special1／2（0x400／0x800）。
                        output(call(1),16);const auto data=call(1);std::uint32_t buttons=wgi::dpad_bits(first_switch(),1,2,4,8);
                        for(std::size_t i=0;i<l.buttons.size() && i<8;++i)if(wgi::pressed(*device,l.buttons[i]))buttons|=0x10U<<i;
                        m.store(GuestAddress{data},64,ticks());m.store(GuestAddress{data+8},64,buttons);co_return finish(0);
                    }
                    co_return finish(no_interface);
                }
                co_return finish(no_interface);
            }catch(const MemoryFault&){co_return finish(pointer_error);}catch(const std::bad_alloc&){co_return finish(0x8007000eU);}
        });
}
