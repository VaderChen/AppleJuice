#pragma once
// 自動化測試用的虛擬 XInput 控制器：X64ARM_AUTOMATION_GAMEPAD=<狀態檔> 時，在原生輸入後端的手把清單後加入一個標準控制器。
// 狀態檔存在即視為已連接，內容為以空白分隔的 key=value：buttons（XInput 按鍵位元，0x1000 為 A）、
// lx／ly／rx／ry（搖桿 -1～1）、lt／rt（扳機 0～1）；刪除檔案即拔除。只在測試啟用，其餘方法全部轉交原生後端。
// X64ARM_AUTOMATION_GAMEPAD_ONLY=1 時只向該程序的 XInput 回報虛擬控制器，供重現第一個手把插槽。
// X64ARM_AUTOMATION_WHEEL=<狀態檔>：再加入一個虛擬 HID 方向盤（模擬控制頁的方向盤／油門／煞車／離合器、8 個按鈕、1 個 POV、
// 方向盤軸力回饋）。狀態檔存在即連接，key=value：wheel／throttle／brake／clutch（0～65535 邏輯值）、buttons（位元）、
// pov（百分之一度，-1 置中）。力回饋只在程序內記錄（效果、參數、啟停、狀態、增益），不送往實體裝置。
#include "x64arm/input.hpp"
#include <algorithm>
#include <vector>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <string_view>
#include <sys/stat.h>

namespace x64arm::detail {
// 虛擬方向盤的程序內力回饋效果：記錄參數與播放狀態；裝置重設或停止全部時由擁有者標記。
struct AutomationWheelEffects {
    struct Record {unsigned type{};input::EffectParameters parameters;bool playing{},downloaded{true};};
    std::mutex mutex;std::vector<std::weak_ptr<Record>> records;std::uint32_t state{0x12},gain{10000};
    static constexpr std::size_t capacity=16;
};
class AutomationWheelEffect final : public input::Effect {
    std::shared_ptr<AutomationWheelEffects> owner_;std::shared_ptr<AutomationWheelEffects::Record> record_;
public:
    AutomationWheelEffect(std::shared_ptr<AutomationWheelEffects> owner,std::shared_ptr<AutomationWheelEffects::Record> record):owner_(std::move(owner)),record_(std::move(record)){}
    std::uint32_t set(const input::EffectParameters& parameters,std::uint32_t)override{std::lock_guard lock(owner_->mutex);record_->parameters=parameters;return 0;}
    std::uint32_t start(std::uint32_t,std::uint32_t)override{std::lock_guard lock(owner_->mutex);if(!record_->downloaded)return 0x80040208U;record_->playing=true;return 0;}
    std::uint32_t stop()override{std::lock_guard lock(owner_->mutex);record_->playing=false;return 0;}
    std::uint32_t download()override{std::lock_guard lock(owner_->mutex);record_->downloaded=true;return 0;}
    std::uint32_t unload()override{std::lock_guard lock(owner_->mutex);record_->playing=false;record_->downloaded=false;return 0;}
    std::uint32_t status(std::uint32_t& value)override{std::lock_guard lock(owner_->mutex);value=record_->playing && !(owner_->state&4)?1U:0U;return 0;}
    std::uint32_t escape(std::uint32_t,std::span<const std::uint8_t>,std::vector<std::uint8_t>&)override{return 0x80004001U;}
};
class AutomationGamepadBackend final : public input::Backend {
    std::shared_ptr<input::Backend> inner_;
    std::string path_;
    bool exclusive_;
    std::string wheel_path_;
    std::mutex mutex_;
    std::chrono::steady_clock::time_point wheel_checked_{};
    struct timespec wheel_modified_{};bool wheel_present_{};std::uint64_t wheel_generation_{};
    input::Device wheel_{};
    std::shared_ptr<AutomationWheelEffects> effects_=std::make_shared<AutomationWheelEffects>();
    static input::Guid wheel_guid(){input::Guid value{};const char text[]="AJ-AUTOMATIONWHL";for(unsigned i=0;i<16;++i)value[i]=static_cast<std::uint8_t>(text[i]);return value;}
    static input::Device wheel_device(){
        input::Device d;d.instance=wheel_guid();d.kind=input::Kind::Joystick;d.usage_page=1;d.usage=4;d.name="AppleJuice Automation Wheel";d.path="automation-wheel";
        d.vendor=0x1209;d.product_id=0x4a57;d.product={0x09,0x12,0x57,0x4a,0,0,0,0,0,0,0x50,0x49,0x44,0x56,0x49,0x44};d.ff_effects=0x7ff;d.ff_storage=AutomationWheelEffects::capacity;
        const auto axis=[&](unsigned slot,std::uint16_t usage,const char* name,bool actuator){input::Object o;o.kind=input::ObjectKind::Axis;o.instance=o.axis=slot;o.usage_page=2;o.usage=usage;o.maximum=o.physical_maximum=65535;o.actuator=actuator;o.name=name;d.objects.push_back(o);d.values.push_back(0);};
        axis(0,0xc8,"Steering",true);axis(1,0xc4,"Accelerator",false);axis(5,0xc5,"Brake",false);axis(6,0xc6,"Clutch",false);
        for(unsigned i=0;i<8;++i){input::Object o;o.kind=input::ObjectKind::Button;o.instance=i;o.usage_page=9;o.usage=static_cast<std::uint16_t>(i+1);o.maximum=1;o.name="Button "+std::to_string(i+1);d.objects.push_back(o);d.values.push_back(0);}
        input::Object pov;pov.kind=input::ObjectKind::Pov;pov.usage_page=1;pov.usage=0x39;pov.maximum=7;pov.name="POV 1";d.objects.push_back(pov);d.values.push_back(-1);
        return d;
    }
    void refresh_wheel(){
        if(wheel_path_.empty())return;
        const auto now=std::chrono::steady_clock::now();if(now-wheel_checked_<std::chrono::milliseconds(10))return;wheel_checked_=now;
        struct stat info{};
        if(::stat(wheel_path_.c_str(),&info)!=0){if(wheel_present_){wheel_present_=false;++wheel_generation_;}return;}
        if(wheel_present_ && info.st_mtimespec.tv_sec==wheel_modified_.tv_sec && info.st_mtimespec.tv_nsec==wheel_modified_.tv_nsec)return;
        wheel_modified_=info.st_mtimespec;if(!wheel_present_){wheel_present_=true;++wheel_generation_;}
        auto d=wheel_device();std::ifstream stream(wheel_path_);std::string token;
        while(stream>>token){
            const auto equal=token.find('=');if(equal==std::string::npos)continue;
            const auto key=token.substr(0,equal);const auto value=std::strtoll(token.substr(equal+1).c_str(),nullptr,0);
            if(key=="wheel")d.values[0]=value;else if(key=="throttle")d.values[1]=value;else if(key=="brake")d.values[2]=value;else if(key=="clutch")d.values[3]=value;
            else if(key=="buttons")for(unsigned i=0;i<8;++i)d.values[4+i]=(value>>i)&1;
            else if(key=="pov")d.values[12]=value;
        }
        wheel_=std::move(d);
    }
    bool wheel(const input::Guid& device){if(device!=wheel_guid())return false;std::lock_guard lock(mutex_);refresh_wheel();return wheel_present_;}
    std::chrono::steady_clock::time_point checked_{};
    struct timespec modified_{};bool present_{};
    input::Gamepad pad_{};
    static input::Guid guid(){input::Guid value{};const char text[]="AJ-AUTOMATIONPAD";for(unsigned i=0;i<16;++i)value[i]=static_cast<std::uint8_t>(text[i]);return value;}
    void refresh(){
        // 每 10 ms 最多檢查一次修改時間；內容變更才重新解析。
        const auto now=std::chrono::steady_clock::now();if(now-checked_<std::chrono::milliseconds(10))return;checked_=now;
        struct stat info{};
        if(::stat(path_.c_str(),&info)!=0){present_=false;return;}
        if(present_ && info.st_mtimespec.tv_sec==modified_.tv_sec && info.st_mtimespec.tv_nsec==modified_.tv_nsec)return;
        modified_=info.st_mtimespec;present_=true;
        input::Gamepad pad{};pad.device=guid();pad.supported_buttons=0xf7ffU;pad.supported_triggers={true,true};pad.supported_sticks={true,true,true,true};pad.wireless=false;
        std::ifstream stream(path_);std::string token;
        while(stream>>token){
            const auto equal=token.find('=');if(equal==std::string::npos)continue;
            const auto key=token.substr(0,equal);const auto value=token.substr(equal+1);
            if(key=="buttons")pad.buttons=static_cast<std::uint16_t>(std::strtoul(value.c_str(),nullptr,0));
            else {const auto number=std::strtof(value.c_str(),nullptr);
                if(key=="lx")pad.sticks[0]=number;else if(key=="ly")pad.sticks[1]=number;else if(key=="rx")pad.sticks[2]=number;else if(key=="ry")pad.sticks[3]=number;
                else if(key=="lt")pad.triggers[0]=number;else if(key=="rt")pad.triggers[1]=number;}
        }
        pad_=pad;
    }
public:
    AutomationGamepadBackend(std::shared_ptr<input::Backend> inner,std::string path,bool exclusive,std::string wheel_path={})
        :inner_(std::move(inner)),path_(std::move(path)),exclusive_(exclusive),wheel_path_(std::move(wheel_path)){}
    std::vector<input::Device> devices()override{
        auto devices=inner_->devices();
        std::lock_guard lock(mutex_);refresh_wheel();if(wheel_present_)devices.push_back(wheel_);return devices;
    }
    std::uint64_t device_generation()override{std::lock_guard lock(mutex_);refresh_wheel();return inner_->device_generation()+wheel_generation_;}
    std::vector<input::Event> poll()override{return inner_->poll();}
    std::vector<input::Report> reports()override{return inner_->reports();}
    std::vector<input::Gamepad> gamepads()override{
        auto pads=exclusive_?std::vector<input::Gamepad>{}:inner_->gamepads();
        std::lock_guard lock(mutex_);if(!path_.empty()){refresh();if(present_)pads.push_back(pad_);}return pads;
    }
    std::uint32_t rumble(const input::Guid& device,std::uint16_t left,std::uint16_t right)override{return device==guid()?0:inner_->rumble(device,left,right);}
    std::uint32_t vibrate(const input::Guid& device,const std::array<std::uint16_t,4>& motors)override{return device==guid()?0:inner_->vibrate(device,motors);}
    std::vector<input::PointerDevice> pointer_devices()override{return inner_->pointer_devices();}
    std::vector<input::PointerSample> pointer_samples()override{return inner_->pointer_samples();}
    std::uint32_t set_report(const input::Guid& device,unsigned id,std::span<const std::uint8_t> bytes)override{return inner_->set_report(device,id,bytes);}
    std::uint32_t get_report(const input::Guid& device,unsigned id,std::span<std::uint8_t> bytes)override{return inner_->get_report(device,id,bytes);}
    bool available(const input::Guid& device)override{if(device==guid()){std::lock_guard lock(mutex_);if(path_.empty())return false;refresh();return present_;}if(device==wheel_guid()){std::lock_guard lock(mutex_);refresh_wheel();return wheel_present_;}return inner_->available(device);}
    std::uint32_t cooperative(const input::Guid& device,bool exclusive)override{return inner_->cooperative(device,exclusive);}
    void mouse_wheel(std::int32_t delta)override{inner_->mouse_wheel(delta);}
    void horizontal_wheel(std::int32_t delta)override{inner_->horizontal_wheel(delta);}
    void cursor_warped()override{inner_->cursor_warped();}
    bool observes_wheel()const override{return inner_->observes_wheel();}
    std::uint32_t control_panel(const input::Guid& device)override{return inner_->control_panel(device);}
    std::uint32_t configure(std::vector<input::Action>& actions,bool edit)override{return inner_->configure(actions,edit);}
    std::uint32_t ff_property(const input::Guid& device,unsigned property,std::uint32_t& value,bool set)override{
        if(device==wheel_guid()){if(!wheel(device))return 0x8007001eU;if(property!=7)return 0x80004001U;std::lock_guard lock(effects_->mutex);if(set){if(value>10000)return 0x80070057U;effects_->gain=value;}else value=effects_->gain;return 0;}
        return inner_->ff_property(device,property,value,set);}
    std::uint32_t ff_state(const input::Guid& device,std::uint32_t& state)override{
        if(device==wheel_guid()){if(!wheel(device))return 0x8007001eU;std::lock_guard lock(effects_->mutex);
            bool any=false,playing=false;for(const auto& weak:effects_->records)if(const auto r=weak.lock()){any=true;playing|=r->playing;}
            state=(effects_->state&~3U)|(any?0U:1U)|(playing?0U:2U);return 0;}
        return inner_->ff_state(device,state);}
    std::uint32_t ff_command(const input::Guid& device,std::uint32_t command)override{
        if(device==wheel_guid()){if(!wheel(device))return 0x8007001eU;std::lock_guard lock(effects_->mutex);
            const auto each=[&](auto&& f){for(const auto& weak:effects_->records)if(const auto r=weak.lock())f(*r);};
            switch(command){
            case 1:each([](auto& r){r.playing=false;r.downloaded=false;});effects_->state=(effects_->state&~4U);return 0; // DISFFC_RESET：停止並卸載全部效果
            case 2:each([](auto& r){r.playing=false;});return 0;
            case 4:effects_->state|=4U;return 0;
            case 8:effects_->state&=~4U;return 0;
            case 0x10:effects_->state=(effects_->state&~0x20U)|0x10U;return 0;
            case 0x20:effects_->state=(effects_->state&~0x10U)|0x20U;return 0;
            default:return 0x80070057U;}}
        return inner_->ff_command(device,command);}
    std::uint32_t escape(const input::Guid& device,std::uint32_t code,std::span<const std::uint8_t> in,std::vector<std::uint8_t>& out)override{return inner_->escape(device,code,in,out);}
    std::shared_ptr<input::Effect> effect(const input::Guid& device,unsigned object,const input::EffectParameters* parameters,std::uint32_t& error)override{
        if(device==wheel_guid()){
            if(!wheel(device)){error=0x8007001eU;return {};}
            if(object>=11){error=0x80004001U;return {};}
            std::lock_guard lock(effects_->mutex);std::erase_if(effects_->records,[](const auto& weak){return weak.expired();});
            if(effects_->records.size()>=AutomationWheelEffects::capacity){error=0x80040201U;return {};} // DIERR_DEVICEFULL
            auto record=std::make_shared<AutomationWheelEffects::Record>();record->type=object;if(parameters)record->parameters=*parameters;
            effects_->records.push_back(record);error=0;return std::make_shared<AutomationWheelEffect>(effects_,std::move(record));
        }
        return inner_->effect(device,object,parameters,error);}
    std::uint32_t send(const input::Guid& device,unsigned object,std::uint32_t value)override{return inner_->send(device,object,value);}
};
// 原生輸入後端；設定自動化手把狀態檔時再包一層虛擬控制器。
inline std::shared_ptr<input::Backend> make_input_backend(){
    auto backend=input::make_backend();
    const auto* path=std::getenv("X64ARM_AUTOMATION_GAMEPAD");const auto* wheel=std::getenv("X64ARM_AUTOMATION_WHEEL");
    if((path && *path) || (wheel && *wheel)){
        const auto* mode=std::getenv("X64ARM_AUTOMATION_GAMEPAD_ONLY");
        return std::make_shared<AutomationGamepadBackend>(std::move(backend),path?path:"",mode && std::string_view(mode)=="1",wheel?wheel:"");
    }
    return backend;
}
}
