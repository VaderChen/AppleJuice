// ninput.dll 的互動內容（interactioncontext.h）：由客體交付的 POINTER_INFO 辨識手勢，經輸出回呼回報（misc_small_entries.inc 引入）。
// - 指標來源：ProcessPointerFramesInteractionContext（GetPointerFrameInfoHistory 的排列：最新的框架在前，依舊到新處理）、
//   BufferPointerPacketsInteractionContext＋ProcessBufferedPacketsInteractionContext。FILTER_POINTERS 屬性（預設開）時只處理
//   AddPointerInteractionContext 加入的指標。座標依 MEASUREMENT_UNITS：0 為 HIMETRIC（ptHimetricLocation）、1 為螢幕像素。
// - 辨識：點選（TAP，TAP_DOUBLE 時 500 ms 內同位置第二次為 count 2）、次要點選（滑鼠右鍵、手寫筆筒鍵）、按住（HOLD，靜止超過
//   起始延遲；HOLD_MOUSE 才接受滑鼠）、拖曳（DRAG，滑鼠／手寫筆）、操作（MANIPULATION：重心平移、兩指縮放／展開／旋轉、
//   設定樞紐時單指旋轉；依組態旗標遮罩各分量，RAILS_X／Y 依起始方向鎖軸）與慣性（ProcessInertiaInteractionContext 依宿主單調時鐘減速）。
//   滑鼠滾輪封包產生一次操作（BEGIN|END）：直向／橫向滾輪平移，Ctrl 時依 DELTA_SCALE 縮放。移動門檻預設 10 像素（HIMETRIC 為 265）。
// - 不辨識 CROSS_SLIDE（參數可設定、查詢）；沒有作業系統的視覺回饋。回呼在處理函式內依序同步呼叫（客體 stdcall／x64 呼叫慣例），
//   RegisterOutputCallbackInteractionContext2 收到含 contactCount／currentContactCount 的 INTERACTION_CONTEXT_OUTPUT2。
if(service.family=="ninput.dll"){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;const auto bits=static_cast<std::uint8_t>(x86_?32:64);
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    const auto d=[&](unsigned index){return static_cast<std::uint32_t>(arg(index));};
    const auto float_arg=[&](unsigned index){
        if(x86_)return std::bit_cast<float>(d(index));
        float value=0;std::memcpy(&value,state.xmm[index].data(),4);return value;
    };
    constexpr std::uint32_t invalid_argument=0x80070057U,bad_handle=0x80070006U,bad_pointer=0x80004003U,out_of_memory=0x8007000eU;
    constexpr float unset=std::numeric_limits<float>::max(); // INERTIA_PARAMETER_INVALID_VALUE／CROSS_SLIDE_THRESHOLD_INVALID_VALUE
    struct Output{std::uint32_t id{},flags{},type{},contacts{},current{};float x{},y{};std::array<std::uint32_t,15> arguments{};};
    struct Contact{float x{},y{},start_x{},start_y{};std::uint32_t start{},type{};bool secondary{};};
    struct Context{
        std::array<std::uint32_t,4> properties{0,0,1,1}; // 屬性 1 量測單位、2 介面回饋（開）、3 篩選指標（開）
        std::array<std::uint32_t,7> enabled{};std::uint64_t callback{},data{};bool callback2{};
        std::array<float,7> inertia{unset,unset,unset,unset,unset,unset,unset};std::array<float,4> cross_slide{unset,unset,unset,unset};
        std::array<float,2> tap{1,1};std::array<float,4> hold{1,1,unset,unset};std::array<float,2> translation{1,unset};
        std::array<float,7> wheel{0,1,1,1,1,1,1};float pivot_x{},pivot_y{},pivot_radius{};bool pivot{};
        std::vector<std::uint32_t> added;std::vector<std::vector<std::uint8_t>> buffered;std::map<std::uint32_t,Contact> contacts;
        std::uint32_t input_type{},contact_peak{},last_time{},base_time{},last_tap_time{};float last_tap_x{},last_tap_y{};bool pending_tap{};
        bool moved{},manipulating{},holding{},dragging{},inertia_active{};std::uint64_t inertia_clock{};
        float center_x{},center_y{},distance{},angle{};std::uint32_t rails{};
        std::array<float,5> cumulative{0,0,1,0,0};std::array<float,4> velocity{};
        // 速度取樣：第一個樣本直接採用（不與 0 平均）；同一框架（同時間戳）的其他指標位移以上一次樣本的時間差與權重併入。
        bool velocity_seeded{};float velocity_elapsed{},velocity_weight{};
        // 最近一次兩點以上的指標距離：最後一點離開時目前距離已歸零，縮放慣性以此為基準逐步更新 scale。
        float inertia_distance{};
        // RemovePointerInteractionContext 移除部分接觸點後，下一個事件先以剩餘接觸點重新取基準。
        bool rebase_pending{};
        // 慣性：平移、擴張、旋轉的減速度，以及由 DISPLACEMENT／ANGLE／EXPANSION 參數推得時的剩餘量（負值表示不限制）。
        std::array<float,3> inertia_decel{};std::array<float,3> inertia_remaining{-1,-1,-1};
    };
    static std::mutex guard;static std::map<const WindowsServices*,std::map<std::uint64_t,Context>> tables;
    // 處理函式送出回呼後，原 API 會重新進入一次取回結果；那次不再重做辨識。
    const auto deliver=[&](std::vector<Output> outputs,std::uint64_t callback,std::uint64_t data,bool second){
        return nested_continuation(state,memory,service.symbol,[this,service,outputs=std::move(outputs),callback,data,second](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);
            const auto block=allocate_heap(m,96);
            if(!block){call.return_to(s,out_of_memory);co_return std::optional<std::uint32_t>{};}
            for(const auto& output:outputs){
                // INTERACTION_CONTEXT_OUTPUT｛id, flags, inputType, x, y, arguments[15]｝；OUTPUT2 在 inputType 後多 contactCount、currentContactCount。
                std::vector<std::uint8_t> bytes;const auto put=[&](std::uint32_t value){for(int i=0;i<4;++i)bytes.push_back(static_cast<std::uint8_t>(value>>(8*i)));};
                put(output.id);put(output.flags);put(output.type);if(second){put(output.contacts);put(output.current);}
                put(std::bit_cast<std::uint32_t>(output.x));put(std::bit_cast<std::uint32_t>(output.y));for(const auto value:output.arguments)put(value);
                try{m.write(GuestAddress{block},bytes);}catch(const MemoryFault&){break;}
                (void)co_await service_callback::call(callback,{data,block});
            }
            (void)free_heap(m,block,s);
            call.return_to(s,0);co_return std::optional<std::uint32_t>{};
        });
    };
    const bool processing=symbol=="ProcessPointerFramesInteractionContext" || symbol=="ProcessBufferedPacketsInteractionContext" ||
        symbol=="ProcessInertiaInteractionContext" || symbol=="StopInteractionContext";
    if(processing && service_callback::completed(this,threads_.current,service.symbol,state))return deliver({},0,0,false);
    try{
        std::unique_lock lock(guard);auto& table=tables[this];
        if(symbol=="CreateInteractionContext"){ // (HINTERACTIONCONTEXT*)
            if(!arg(0))return finish(bad_pointer);memory.check(GuestAddress{arg(0)},x86_?4U:8U,Access::Write);
            const auto handle=allocate_heap(memory,8);if(!handle)return finish(out_of_memory);
            table.emplace(handle,Context{});memory.store(GuestAddress{arg(0)},bits,handle);return finish(0);
        }
        const auto found=table.find(arg(0));if(found==table.end())return finish(bad_handle);auto& context=found->second;
        if(symbol=="DestroyInteractionContext"){table.erase(found);lock.unlock();(void)free_heap(memory,arg(0),state);return finish(0);}
        if(symbol=="SetPropertyInteractionContext"){ // (handle, property 1～3, value)：三個屬性的值都是 0 或 1
            if(d(1)<1 || d(1)>3 || d(2)>1)return finish(invalid_argument);context.properties[d(1)]=d(2);return finish(0);
        }
        if(symbol=="GetPropertyInteractionContext"){ // (handle, property, UINT32* value)
            if(!arg(2))return finish(bad_pointer);if(d(1)<1 || d(1)>3)return finish(invalid_argument);
            memory.store(GuestAddress{arg(2)},32,context.properties[d(1)]);return finish(0);
        }
        if(symbol=="RegisterOutputCallbackInteractionContext" || symbol=="RegisterOutputCallbackInteractionContext2"){ // (handle, callback, clientData)
            context.callback=arg(1);context.data=arg(2);context.callback2=symbol.ends_with('2');return finish(0);
        }
        if(symbol=="SetInteractionConfigurationInteractionContext" || symbol=="GetInteractionConfigurationInteractionContext"){
            // (handle, count, INTERACTION_CONTEXT_CONFIGURATION*｛interactionId 1～6, enable｝)
            const auto count=d(1);if(!count || count>64)return finish(invalid_argument);if(!arg(2))return finish(bad_pointer);
            const bool setting=symbol.starts_with("Set");
            for(std::uint32_t i=0;i<count;++i){const auto id=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(2)+std::uint64_t{i}*8},32));if(id<1 || id>6)return finish(invalid_argument);}
            for(std::uint32_t i=0;i<count;++i){
                const auto at=arg(2)+std::uint64_t{i}*8;const auto id=static_cast<std::uint32_t>(memory.load(GuestAddress{at},32));
                if(setting)context.enabled[id]=static_cast<std::uint32_t>(memory.load(GuestAddress{at+4},32));else memory.store(GuestAddress{at+4},32,context.enabled[id]);
            }
            return finish(0);
        }
        // 浮點參數：Set(handle, parameter, float value)／Get(handle, parameter, float* value)。
        const auto parameter=[&](auto& values,std::uint32_t first)->std::optional<std::uint32_t>{
            const auto index=d(1);if(index<first || index-first>=values.size())return finish(invalid_argument);
            auto& slot=values[index-first];
            if(symbol.starts_with("Set")){const auto value=float_arg(2);if(!(value==value) || value<0)return finish(invalid_argument);slot=value;return finish(0);}
            if(!arg(2))return finish(bad_pointer);memory.store(GuestAddress{arg(2)},32,std::bit_cast<std::uint32_t>(slot));return finish(0);
        };
        if(symbol.ends_with("InertiaParameterInteractionContext")){auto view=std::span(context.inertia).subspan(1);return parameter(view,1);}
        if(symbol.ends_with("TapParameterInteractionContext"))return parameter(context.tap,0);
        if(symbol.ends_with("HoldParameterInteractionContext"))return parameter(context.hold,0);
        if(symbol.ends_with("TranslationParameterInteractionContext"))return parameter(context.translation,0);
        if(symbol.ends_with("MouseWheelParameterInteractionContext")){auto view=std::span(context.wheel).subspan(1);return parameter(view,1);}
        if(symbol=="GetCrossSlideParameterInteractionContext"){ // (handle, threshold 0～3, float* distance)
            if(!arg(2))return finish(bad_pointer);if(d(1)>3)return finish(invalid_argument);
            memory.store(GuestAddress{arg(2)},32,std::bit_cast<std::uint32_t>(context.cross_slide[d(1)]));return finish(0);
        }
        if(symbol=="SetCrossSlideParametersInteractionContext"){ // (handle, count, CROSS_SLIDE_PARAMETER*｛threshold, distance｝)
            const auto count=d(1);if(!count || count>4)return finish(invalid_argument);if(!arg(2))return finish(bad_pointer);
            std::array<float,4> values=context.cross_slide;
            for(std::uint32_t i=0;i<count;++i){
                const auto at=arg(2)+std::uint64_t{i}*8;const auto threshold=static_cast<std::uint32_t>(memory.load(GuestAddress{at},32));
                const auto distance=std::bit_cast<float>(static_cast<std::uint32_t>(memory.load(GuestAddress{at+4},32)));
                if(threshold>3 || !(distance==distance) || distance<0)return finish(invalid_argument);values[threshold]=distance;
            }
            context.cross_slide=values;return finish(0);
        }
        if(symbol=="SetPivotInteractionContext"){ // (handle, float x, float y, float radius)：半徑 0 取消樞紐
            const auto x=float_arg(1),y=float_arg(2),radius=float_arg(3);
            if(!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(radius) || radius<0)return finish(invalid_argument);
            context.pivot_x=x;context.pivot_y=y;context.pivot_radius=radius;context.pivot=radius>0;return finish(0);
        }
        if(symbol=="AddPointerInteractionContext" || symbol=="RemovePointerInteractionContext"){ // (handle, pointerId)
            const auto item=std::find(context.added.begin(),context.added.end(),d(1));
            if(symbol.starts_with("Add")){if(item!=context.added.end())return finish(invalid_argument);if(context.added.size()>=256)return finish(out_of_memory);context.added.push_back(d(1));return finish(0);}
            if(item==context.added.end())return finish(invalid_argument);context.added.erase(item);
            // 指標移出篩選清單時一併移除其接觸點；最後一點被移除時進行中的互動直接結束（不送輸出）。
            if(context.contacts.erase(d(1))){if(context.contacts.empty()){context.moved=context.manipulating=context.holding=context.dragging=false;context.rebase_pending=false;}else context.rebase_pending=true;}
            return finish(0);
        }
        if(symbol=="ResetInteractionContext"){ // 回到建立後的狀態，保留組態與參數；進行中的互動直接捨棄、不送輸出
            context.buffered.clear();context.contacts.clear();context.added.clear();context.pending_tap=false;
            context.moved=context.manipulating=context.holding=context.dragging=context.inertia_active=context.rebase_pending=false;return finish(0);
        }
        if(symbol=="GetStateInteractionContext"){ // (handle, const POINTER_INFO* 可為 NULL, INTERACTION_STATE*)
            if(!arg(2))return finish(bad_pointer);
            std::uint32_t value=0;
            if(!context.contacts.empty() || context.inertia_active || context.holding || context.dragging || context.manipulating)value=1;
            else if(context.pending_tap){
                bool expired=false;
                // pointerInfo 為選用參數；NULL 時改用與 POINTER_INFO.dwTime 同時基的客體 tick（GetTickCount）。
                const auto time=arg(1)?static_cast<std::uint32_t>(memory.load(GuestAddress{arg(1)+(x86_?56U:64U)},32)):static_cast<std::uint32_t>(runtime_.clock_ticks/10000);
                expired=time-context.last_tap_time>500U;if(expired)context.pending_tap=false;
                value=expired?0U:2U;
            }
            memory.store(GuestAddress{arg(2)},32,value);return finish(0);
        }
        // 以下為處理函式：收集輸出，最後在續行內依序呼叫回呼。
        const unsigned info_size=x86_?88U:96U;
        std::vector<Output> outputs;
        const auto emit=[&](std::uint32_t id,std::uint32_t flags,float x,float y){
            Output output;output.id=id;output.flags=flags;output.type=context.input_type;output.x=x;output.y=y;
            output.contacts=context.contact_peak;output.current=static_cast<std::uint32_t>(context.contacts.size());outputs.push_back(output);return &outputs.back();
        };
        const bool himetric=context.properties[1]==0;const float threshold=context.hold[2]!=unset?context.hold[2]:(himetric?265.0f:10.0f);
        const float hold_start=context.hold[3]!=unset?context.hold[3]:800.0f; // 客體可設極大值：轉換前夾限，避免浮點轉整數溢位
        const auto hold_delay=hold_start>=4294967295.0f?std::numeric_limits<std::uint32_t>::max():static_cast<std::uint32_t>(hold_start);
        const auto manipulation=context.enabled[1];
        // 接觸點數上下限參數以浮點保存；FLT_MAX（未設定）或過大值視為不限制。
        const auto limit=[](float value){return value>=4096.0f?std::size_t{4096}:static_cast<std::size_t>(value);};
        // 重心、前兩個接觸點的距離與角度（設定樞紐且只有一點時改用相對樞紐的角度）。
        const auto measure=[&](float& x,float& y,float& distance,float& angle){
            x=y=distance=angle=0;if(context.contacts.empty())return;
            for(const auto& [id,item]:context.contacts){x+=item.x;y+=item.y;}
            x/=static_cast<float>(context.contacts.size());y/=static_cast<float>(context.contacts.size());
            if(context.contacts.size()>=2){
                const auto& a=context.contacts.begin()->second;const auto& b=std::next(context.contacts.begin())->second;
                distance=std::hypot(b.x-a.x,b.y-a.y);angle=std::atan2(b.y-a.y,b.x-a.x);
            }else if(context.pivot)angle=std::atan2(y-context.pivot_y,x-context.pivot_x);
        };
        // 基準重心與取得時間一起記錄：操作開始後第一個 delta 以此時間差計算速度。
        const auto rebase=[&](std::uint32_t time){measure(context.center_x,context.center_y,context.distance,context.angle);context.base_time=time;
            if(context.contacts.size()>=2)context.inertia_distance=context.distance;context.velocity_elapsed=0;}; // 新基準之後的位移不併入舊樣本
        const auto manipulation_output=[&](std::uint32_t flags,const std::array<float,5>& delta){
            auto* output=emit(1,flags,context.center_x,context.center_y);
            for(unsigned i=0;i<5;++i){output->arguments[i]=std::bit_cast<std::uint32_t>(delta[i]);output->arguments[5+i]=std::bit_cast<std::uint32_t>(context.cumulative[i]);}
            for(unsigned i=0;i<4;++i)output->arguments[10+i]=std::bit_cast<std::uint32_t>(context.velocity[i]);
            output->arguments[14]=context.rails&0x3U; // MANIPULATION_RAILS_STATE（高位元是內部記錄的鎖定軸）
        };
        const auto begin_manipulation=[&]{
            context.manipulating=true;context.cumulative={0,0,1,0,0};context.velocity={};context.velocity_seeded=false;context.velocity_elapsed=0;
            context.rails=(manipulation&0x300U)?0U:1U; // 有鎖軸組態時先未決定，否則為自由
            // 不重新取基準：沿用最近一次 DOWN／UP／HOLD 的重心，緊接的第一個 delta 便含門檻前的位移並計入 cumulative。
            context.pending_tap=false;manipulation_output(1,{0,0,1,0,0});
        };
        const auto finish_interaction=[&](bool cancel){
            const std::uint32_t end=cancel?6U:2U; // END，取消時加 CANCEL
            if(context.inertia_active){manipulation_output(end|8U,{0,0,1,0,0});context.inertia_active=false;context.manipulating=false;}
            if(context.manipulating){manipulation_output(end,{0,0,1,0,0});context.manipulating=false;}
            if(context.holding){emit(4,end,context.center_x,context.center_y);context.holding=false;}
            if(context.dragging){emit(5,end,context.center_x,context.center_y);context.dragging=false;}
        };
        const auto process=[&](std::uint64_t at){
            const auto load=[&](unsigned offset){return static_cast<std::uint32_t>(memory.load(GuestAddress{at+offset},32));};
            const auto type=load(0),id=load(4),flags=load(12),time=load(x86_?56U:64U);
            if(context.properties[3] && std::find(context.added.begin(),context.added.end(),id)==context.added.end())return;
            const unsigned location=himetric?(x86_?32U:40U):(x86_?24U:32U);
            const auto x=static_cast<float>(std::bit_cast<std::int32_t>(load(location))),y=static_cast<float>(std::bit_cast<std::int32_t>(load(location+4)));
            if(flags&0x180000U){ // POINTER_FLAG_WHEEL／HWHEEL：InputData 為滾動量（WHEEL_DELTA 120）
                // 進行中的觸控、滑鼠操作或慣性不受滾輪影響；先以區域值算出並遮罩 delta，確定要輸出才更新互動狀態。
                if(!(manipulation&1U) || !context.contacts.empty() || context.manipulating || context.inertia_active)return;
                const auto steps=static_cast<float>(std::bit_cast<std::int32_t>(load(x86_?64U:72U)))/120.0f;
                std::array<float,5> delta{0,0,1,0,0};
                if(load(x86_?68U:76U)&0x8U)delta[2]=std::pow(1.0f+0.1f*context.wheel[3],steps); // MK_CONTROL：DELTA_SCALE
                else if(flags&0x100000U)delta[0]=steps*context.wheel[1]*(himetric?265.0f:10.0f);
                else delta[1]=steps*context.wheel[2]*(himetric?265.0f:10.0f);
                // 與觸控相同，依組態遮罩各分量；遮罩後沒有變化就不送出空操作。
                if(!(manipulation&2U))delta[0]=0;
                if(!(manipulation&4U))delta[1]=0;
                if(!(manipulation&0x10U))delta[2]=1;
                if(delta==std::array<float,5>{0,0,1,0,0})return;
                context.input_type=type;context.center_x=x;context.center_y=y;context.velocity={};context.rails=1;context.contact_peak=1; // 滾輪由單一滑鼠指標產生
                context.cumulative=delta;manipulation_output(3,delta);return;
            }
            const bool down=flags&0x10000U,up=flags&0x40000U,canceled=flags&0x8000U;
            auto contact=context.contacts.find(id);
            if(down){
                if(context.contacts.empty()){
                    if(context.inertia_active){manipulation_output(2U|8U,{0,0,1,0,0});context.inertia_active=false;context.manipulating=false;}
                    context.input_type=type;context.moved=context.holding=context.dragging=context.manipulating=false;context.contact_peak=0;context.inertia_distance=0;
                }
                // 次要點選：滑鼠右鍵（POINTER_FLAG_SECONDBUTTON）、手寫筆筒鍵（同旗標）。
                context.contacts[id]={x,y,x,y,time,type,(flags&0x20U)!=0};context.contact_peak=std::max<std::uint32_t>(context.contact_peak,static_cast<std::uint32_t>(context.contacts.size()));
                // 第二點落下只更新基準（操作中避免重心跳動被算成平移）；操作改由移動、縮放或旋轉超過門檻時開始，多點點選／按住才能成立。
                if(context.holding && context.contacts.size()>limit(context.hold[1])){emit(4,6U,context.center_x,context.center_y);context.holding=false;context.moved=true;}
                rebase(time);context.rebase_pending=false;
                context.last_time=time;return;
            }
            if(contact==context.contacts.end())return;
            if(context.rebase_pending){rebase(context.last_time);context.rebase_pending=false;} // 以剩餘接觸點更新前的位置取基準，不遺失本次移動量
            contact->second.x=x;contact->second.y=y;
            if(!up && !canceled){
                const bool beyond=std::hypot(x-contact->second.start_x,y-contact->second.start_y)>threshold;
                if(beyond)context.moved=true;
                // 兩點以上時，重心不動的純縮放或旋轉也算移動。
                if(!context.moved && context.contacts.size()>=2){
                    float cx=0,cy=0,distance=0,angle=0;measure(cx,cy,distance,angle);auto turn=std::remainder(angle-context.angle,2*std::numbers::pi_v<float>);
                    if(std::fabs(distance-context.distance)>threshold || std::fabs(turn)>0.1f)context.moved=true;
                }
                // 按住後再滑開：回報取消（END|CANCEL），讓後續的操作或拖曳接手。
                if(context.holding && context.moved){emit(4,6U,context.center_x,context.center_y);context.holding=false;}
                const bool mouse=type==4,pen=type==3;
                const bool fresh=!context.manipulating;
                // 滑鼠與手寫筆啟用 DRAG 時以拖曳取代操作，兩者不同時開始。
                if(context.moved && !context.manipulating && !context.holding && (manipulation&1U) && !((mouse || pen) && (context.enabled[5]&1U)))begin_manipulation();
                if(context.moved && !context.dragging && !context.holding && (context.enabled[5]&1U) && (mouse || pen)){context.dragging=true;context.pending_tap=false;emit(5,1,x,y);}
                else if(context.dragging)emit(5,0,x,y);
                if(context.manipulating){
                    float cx=0,cy=0,distance=0,angle=0;measure(cx,cy,distance,angle);
                    std::array<float,5> delta{cx-context.center_x,cy-context.center_y,1,0,0};
                    if(context.contacts.size()>=2 || context.pivot){
                        if(context.contacts.size()>=2 && context.distance>0){delta[2]=distance/context.distance;delta[3]=distance-context.distance;}
                        auto turn=angle-context.angle;
                        while(turn>std::numbers::pi_v<float>)turn-=2*std::numbers::pi_v<float>;
                        while(turn<-std::numbers::pi_v<float>)turn+=2*std::numbers::pi_v<float>;
                        delta[4]=turn;
                    }
                    if(context.contacts.size()<limit(context.translation[0]) || context.contacts.size()>limit(context.translation[1]))delta[0]=delta[1]=0;
                    if(!(manipulation&2U))delta[0]=0;
                    if(!(manipulation&4U))delta[1]=0;
                    if(!(manipulation&8U))delta[4]=0;
                    if(!(manipulation&0x10U)){delta[2]=1;delta[3]=0;}
                    if(!context.rails && (std::fabs(context.cumulative[0]+delta[0])>threshold || std::fabs(context.cumulative[1]+delta[1])>threshold)){
                        const auto ax=std::fabs(context.cumulative[0]+delta[0]),ay=std::fabs(context.cumulative[1]+delta[1]);
                        context.rails=((manipulation&0x100U) && ax>2*ay) || ((manipulation&0x200U) && ay>2*ax)?2U:1U;
                        if(context.rails==2)context.rails|=ax>ay?0x100U:0x200U; // 內部記錄鎖定的軸
                    }
                    if((context.rails&0x100U))delta[1]=0;
                    if((context.rails&0x200U))delta[0]=0;
                    context.cumulative[0]+=delta[0];context.cumulative[1]+=delta[1];context.cumulative[2]*=delta[2];context.cumulative[3]+=delta[3];context.cumulative[4]+=delta[4];
                    const auto elapsed=static_cast<float>(fresh?time-context.base_time:time-context.last_time);
                    const std::array<float,4> amount{delta[0],delta[1],delta[3],delta[4]};
                    if(elapsed>0){
                        const float weight=context.velocity_seeded?0.5f:1.0f;
                        for(unsigned i=0;i<4;++i)context.velocity[i]=(1-weight)*context.velocity[i]+weight*amount[i]/elapsed;
                        context.velocity_seeded=true;context.velocity_elapsed=elapsed;context.velocity_weight=weight;
                    }else if(context.velocity_elapsed>0){
                        // 同時間戳的其他指標：平滑是線性的，把位移併入上一次樣本等同合併後一次計算。
                        for(unsigned i=0;i<4;++i)context.velocity[i]+=context.velocity_weight*amount[i]/context.velocity_elapsed;
                    }
                    // 鎖軸後被鎖的軸向不帶速度，慣性只沿鎖定的軸。
                    if(context.rails&0x100U)context.velocity[1]=0;
                    if(context.rails&0x200U)context.velocity[0]=0;
                    context.center_x=cx;context.center_y=cy;context.distance=distance;context.angle=angle;if(context.contacts.size()>=2)context.inertia_distance=distance;
                    manipulation_output(0,delta);
                }
                const bool hold_allowed=(context.enabled[4]&1U) && (!mouse || (context.enabled[4]&2U)) &&
                    context.contacts.size()>=limit(context.hold[0]) && context.contacts.size()<=limit(context.hold[1]);
                if(!context.moved && !context.holding && hold_allowed && time-contact->second.start>=hold_delay){context.holding=true;context.pending_tap=false;rebase(time);emit(4,1,context.center_x,context.center_y);}
                context.last_time=time;return;
            }
            // UP／CANCELED：最後一點離開時結束互動。
            const auto ended=contact->second;context.contacts.erase(contact);
            if(!context.contacts.empty()){rebase(time);context.last_time=time;return;}
            context.center_x=x;context.center_y=y;
            if(canceled){finish_interaction(true);return;}
            if(context.holding){emit(4,2,x,y);context.holding=false;return;}
            if(context.dragging){emit(5,2,x,y);context.dragging=false;if(!context.manipulating)return;}
            if(context.manipulating){
                const bool translation_inertia=(manipulation&0x20U) && std::hypot(context.velocity[0],context.velocity[1])>(himetric?1.3f:0.05f);
                const bool rotation_inertia=(manipulation&0x40U) && std::fabs(context.velocity[3])>0.0005f;
                const bool scaling_inertia=(manipulation&0x80U) && std::fabs(context.velocity[2])>(himetric?1.3f:0.05f);
                if(translation_inertia || rotation_inertia || scaling_inertia){
                    if(!translation_inertia)context.velocity[0]=context.velocity[1]=0;
                    if(!scaling_inertia)context.velocity[2]=0;
                    if(!rotation_inertia)context.velocity[3]=0;
                    // 減速度：明確設定者優先；否則由目標位移／角度／擴張量推得 v²/(2d)（與速度同單位），並記錄剩餘量讓慣性停在指定處；都未設定時用預設值。
                    const float scale=himetric?26.46f:1.0f;
                    const std::array<float,3> speeds{std::hypot(context.velocity[0],context.velocity[1]),std::fabs(context.velocity[2]),std::fabs(context.velocity[3])};
                    const std::array<unsigned,3> rate_index{1,5,3},target_index{2,6,4};const std::array<float,3> defaults{0.002f*scale,0.002f*scale,0.00002f};
                    for(unsigned i=0;i<3;++i){
                        const auto rate=context.inertia[rate_index[i]],target=context.inertia[target_index[i]];context.inertia_remaining[i]=-1;
                        if(rate!=unset)context.inertia_decel[i]=i==2?rate:rate*scale;
                        else if(target!=unset && target>0 && speeds[i]>0){const float goal=i==2?target:target*scale;context.inertia_decel[i]=speeds[i]*speeds[i]/(2*goal);context.inertia_remaining[i]=goal;} // 目標量與減速度同樣由 DIP 換到目前單位
                        else context.inertia_decel[i]=defaults[i];
                    }
                    context.distance=scaling_inertia?context.inertia_distance:0; // 縮放慣性以最後的兩點距離為基準
                    context.inertia_active=true;context.inertia_clock=detail::monotonic_ticks();return;
                }
                manipulation_output(2,{0,0,1,0,0});context.manipulating=false;return;
            }
            if(context.dragging){emit(5,2,x,y);context.dragging=false;return;}
            if(context.moved)return;
            const auto contacts=context.contact_peak;
            if(ended.secondary){if(context.enabled[3]&1U)emit(3,0,x,y);return;}
            if(!(context.enabled[2]&1U) || contacts<limit(context.tap[0]) || contacts>limit(context.tap[1]))return;
            std::uint32_t count=1;
            if((context.enabled[2]&2U) && context.pending_tap && time-context.last_tap_time<=500U && std::hypot(x-context.last_tap_x,y-context.last_tap_y)<=threshold){count=2;context.pending_tap=false;}
            else if(context.enabled[2]&2U){context.pending_tap=true;context.last_tap_time=time;context.last_tap_x=x;context.last_tap_y=y;}
            emit(2,0,x,y)->arguments[0]=count;
        };
        if(symbol=="BufferPointerPacketsInteractionContext"){ // (handle, entriesCount, const POINTER_INFO*)
            const auto count=d(1);if(!count)return finish(invalid_argument);if(!arg(2))return finish(bad_pointer);
            if(context.buffered.size()+count>4096)return finish(out_of_memory);
            memory.check(GuestAddress{arg(2)},std::size_t{info_size}*count,Access::Read);
            for(std::uint32_t i=0;i<count;++i){std::vector<std::uint8_t> bytes(info_size);memory.read(GuestAddress{arg(2)+std::uint64_t{i}*info_size},bytes);context.buffered.push_back(std::move(bytes));}
            return finish(0);
        }
        if(symbol=="ProcessBufferedPacketsInteractionContext"){
            const auto packets=std::move(context.buffered);context.buffered.clear();if(packets.empty())return finish(0);
            const auto scratch=allocate_heap(memory,info_size);if(!scratch)return finish(out_of_memory);
            try{for(const auto& bytes:packets){memory.write(GuestAddress{scratch},bytes);process(scratch);}}catch(...){(void)free_heap(memory,scratch,state);throw;}
            (void)free_heap(memory,scratch,state);
        }else if(symbol=="ProcessPointerFramesInteractionContext"){ // (handle, entriesCount, pointerCount, const POINTER_INFO*)
            const auto entries=d(1),pointers=d(2);if(!entries || !pointers || std::uint64_t{entries}*pointers>4096)return finish(invalid_argument);if(!arg(3))return finish(bad_pointer);
            memory.check(GuestAddress{arg(3)},std::size_t{info_size}*entries*pointers,Access::Read);
            for(std::uint32_t frame=entries;frame-->0;)for(std::uint32_t pointer=0;pointer<pointers;++pointer)process(arg(3)+(std::uint64_t{frame}*pointers+pointer)*info_size);
        }else if(symbol=="ProcessInertiaInteractionContext"){
            if(context.inertia_active){
                const auto now=detail::monotonic_ticks();auto elapsed=static_cast<float>(now-context.inertia_clock)/10000.0f;context.inertia_clock=now;
                elapsed=std::clamp(elapsed,1.0f,50.0f);
                const float translation=context.inertia_decel[0],expansion=context.inertia_decel[1],rotation=context.inertia_decel[2];
                const auto slow=[&](float value,float rate){const auto next=std::fabs(value)-rate*elapsed;return next<=0?0.0f:std::copysign(next,value);};
                const auto before=context.velocity;const auto speed=std::hypot(context.velocity[0],context.velocity[1]);
                if(speed>0){const auto next=slow(speed,translation);context.velocity[0]*=next/speed;context.velocity[1]*=next/speed;}
                context.velocity[2]=slow(context.velocity[2],expansion);context.velocity[3]=slow(context.velocity[3],rotation);
                // 梯形積分（減速前後速度的平均）：等減速的總位移與 v²/(2a) 一致，由目標量推得的慣性不會停在目標之前。
                const auto average=[&](unsigned k){return (before[k]+context.velocity[k])*0.5f*elapsed;};
                std::array<float,5> delta{average(0),average(1),1,average(2),average(3)};
                // 由目標量推得的分量：本步超過剩餘量時夾到剩餘量並停止該分量。
                if(auto& left=context.inertia_remaining[0];left>=0){const auto step=std::hypot(delta[0],delta[1]);
                    if(step>=left){const auto ratio=step>0?left/step:0.0f;delta[0]*=ratio;delta[1]*=ratio;context.velocity[0]=context.velocity[1]=0;left=0;}else left-=step;}
                if(auto& left=context.inertia_remaining[1];left>=0){if(std::fabs(delta[3])>=left){delta[3]=std::copysign(left,delta[3]);context.velocity[2]=0;left=0;}else left-=std::fabs(delta[3]);}
                if(auto& left=context.inertia_remaining[2];left>=0){if(std::fabs(delta[4])>=left){delta[4]=std::copysign(left,delta[4]);context.velocity[3]=0;left=0;}else left-=std::fabs(delta[4]);}
                if(context.distance>0 && delta[3]!=0){
                    // 收縮夾在下限（起始距離的一半與 1 取小者），到達時停止擴張慣性，scale 不會是 0 或負值。
                    const float minimum=std::min(1.0f,context.distance*0.5f);
                    if(context.distance+delta[3]<minimum){delta[3]=minimum-context.distance;context.velocity[2]=0;context.inertia_remaining[1]=-1;}
                    delta[2]=(context.distance+delta[3])/context.distance;context.distance+=delta[3];
                }
                context.center_x+=delta[0];context.center_y+=delta[1];
                context.cumulative[0]+=delta[0];context.cumulative[1]+=delta[1];context.cumulative[2]*=delta[2];context.cumulative[3]+=delta[3];context.cumulative[4]+=delta[4];
                if(context.velocity==std::array<float,4>{}){manipulation_output(2U|8U,delta);context.inertia_active=false;context.manipulating=false;}
                else manipulation_output(8,delta);
            }
        }else if(symbol=="StopInteractionContext"){ // 取消進行中的互動並回到閒置
            finish_interaction(true);context.contacts.clear();context.buffered.clear();context.pending_tap=false;context.moved=false;context.rebase_pending=false;
        }else return finish(invalid_argument);
        const auto callback=context.callback,data=context.data;const bool second=context.callback2;
        lock.unlock();
        if(outputs.empty() || !callback)return finish(0);
        return deliver(std::move(outputs),callback,data,second);
    }catch(const MemoryFault&){return finish(bad_pointer);}
     catch(const std::bad_alloc&){return finish(out_of_memory);}
}
