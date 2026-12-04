        constexpr std::uint32_t member_not_found=0x80020003U;
        if(name=="IAccessible.get_accHelpTopic"){
            if(!arg(1) || !arg(3))return finish(pointer_error);
            memory.check(GuestAddress{arg(1)},unit,Access::Write);
            memory.check(GuestAddress{arg(3)},4,Access::Write);
            put(arg(1),0);
            memory.store(GuestAddress{arg(3)},32,UINT32_MAX);
            return finish(1); // 此 HWND 沒有關聯的 WinHelp 主題。
        }
        if(name=="IAccessible.get_accSelection"){
            if(!arg(1))return finish(pointer_error);
            variant(arg(1),0,0);
            const auto object_class=object.proxy_class?std::u16string_view(*object.proxy_class):
                gui_control_class(gui_.windows.at(object.window));
            // 這些控制項的邏輯項目由控制本身管理，與目前的 HWND 子樹不同。
            if(object_class==u"listbox" || object_class==u"syslistview32" ||
               object_class==u"systreeview32" || object_class==u"systabcontrol32")
                return finish(member_not_found);
            return finish(0); // 視窗子樹沒有被選取的元素，與鍵盤焦點分開。
        }
        if(name=="IAccessible.accNavigate"){
            if(!arg(3))return finish(pointer_error);
            variant(arg(3),0,0);
            const auto direction=static_cast<std::uint32_t>(arg(1));
            if(direction<1 || direction>8 || (direction>=7 && child_id))return finish(invalid);
            if(menu){
                // 選單是簡單子項，回傳父物件之內的項目編號。
                std::size_t next=0;
                if(direction==7 && child_count)next=1;
                else if(direction==8)next=child_count;
                else if((direction==2 || direction==5) && child_id && child_id<child_count)next=child_id+1;
                else if((direction==1 || direction==6) && child_id>1)next=child_id-1;
                if(!next)return finish(1);
                variant(arg(3),3,next);
                return finish(0);
            }
            if(direction>=7){
                if(list.empty())return finish(1);
                variant(arg(3),9,create_view(direction==7?list.front():list.back()));
                return finish(0);
            }
            std::vector<Object> siblings;
            if(child_id)siblings=list;
            else {
                const auto parent=gui_.windows.at(target.window).parent;
                if(!gui_.windows.contains(parent))return finish(1);
                siblings=children(Object{parent,client_object,1,{}});
            }
            if(direction==5 || direction==6){
                const auto current=std::ranges::find(siblings,target.window,&Object::window);
                if(current==siblings.end())return finish(1);
                if(direction==5){
                    if(std::next(current)==siblings.end())return finish(1);
                    variant(arg(3),9,create_view(*std::next(current)));
                }else{
                    if(current==siblings.begin())return finish(1);
                    variant(arg(3),9,create_view(*std::prev(current)));
                }
                return finish(0);
            }
            // 方向導覽以同層可見元素的中心距離找最近者，與列舉順序無關。
            const auto origin=rectangle(target);
            const auto axis=(direction<=2)?1U:0U;
            const auto sign=(direction==1 || direction==3)?-1:1;
            std::optional<Object> nearest;
            std::pair<std::int64_t,std::int64_t> best{};
            for(const auto& candidate:siblings){
                if(candidate.window==target.window || !gui_.windows.at(candidate.window).visible)continue;
                const auto next=rectangle(candidate);
                const auto forward=sign*(2*(next[axis]-origin[axis])+next[axis+2]-origin[axis+2]);
                if(forward<=0)continue;
                const auto side=1U-axis;
                const auto cross=std::abs(2*(next[side]-origin[side])+next[side+2]-origin[side+2]);
                const std::pair penalty{forward+cross, cross};
                if(!nearest || penalty<best){nearest=candidate;best=penalty;}
            }
            if(!nearest)return finish(1);
            variant(arg(3),9,create_view(*nearest));
            return finish(0);
        }
        if(name=="IAccessible.accSelect"){
            const auto flags=static_cast<std::uint32_t>(arg(1));
            const auto selection=flags&0x1eU;
            if(!flags || flags&~0x1fU || (selection&2U && selection!=2U) ||
               (selection&8U && selection&16U))
                return finish(invalid);
            if(menu || selection || !(w.style&0x10000U))return finish(member_not_found);
            if(!w.enabled || !w.visible)return finish(1);
            const auto handle=target.window;
            return nested_continuation(state,memory,name,[this,service,handle]
                (GuestState& guest,GuestMemory& data)->service_callback::Task<std::optional<std::uint32_t>> {
                const WindowsCall call(guest,data,service);
                (void)co_await service_callback::call(resolve("user32.dll","SetFocus").value,{handle});
                call.return_to(guest,gui_.focus==handle?0U:1U);
                co_return std::nullopt;
            });
        }
        if(name=="IAccessible.accDoDefaultAction"){
            const auto handle=default_button();
            if(!handle)return finish(member_not_found);
            const auto& button=gui_.windows.at(handle);
            if(!button.enabled || !button.visible)return finish(1);
            // 依正常視窗訊息途徑按下按鈕，保留控制項本身的通知與動作。
            return nested_continuation(state,memory,name,[this,service,handle]
                (GuestState& guest,GuestMemory& data)->service_callback::Task<std::optional<std::uint32_t>> {
                const WindowsCall call(guest,data,service);
                const auto accepted=co_await service_callback::call(resolve("user32.dll","PostMessageW").value,
                                                                    {handle,0x00f5,0,0});
                call.return_to(guest,accepted?0U:0x80004005U);
                co_return std::nullopt;
            });
        }
