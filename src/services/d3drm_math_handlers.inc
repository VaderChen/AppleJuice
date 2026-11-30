// 關閉常駐映像或啟用追蹤時，由相同的運算函式承接。先讀來源再寫目的，允許就地運算。
if(service.family=="d3drm.dll"){
    const auto read=[&]<class T>(unsigned i,T value){
        memory.read(GuestAddress{arg(i)},{reinterpret_cast<std::uint8_t*>(&value),sizeof(value)});
        return value;
    };
    const auto store=[&](unsigned i,const auto& value){
        memory.write(GuestAddress{arg(i)},{reinterpret_cast<const std::uint8_t*>(&value),sizeof(value)});
    };
    const auto v=[&](unsigned i){return read(i,RmVector{});};
    const auto q=[&](unsigned i){return read(i,RmQuat{});};
    const auto f=[&](unsigned i){return x86_?std::bit_cast<float>(static_cast<unsigned>(arg(i))):scalar_float(state,i);};
    auto result=arg(0);
    if(symbol.starts_with("D3DRMColorGet")){
        unsigned shift=symbol=="D3DRMColorGetAlpha"?24:symbol=="D3DRMColorGetRed"?16:symbol=="D3DRMColorGetGreen"?8:0;
        conversion_result(state,x86_,rm_component(static_cast<unsigned>(result),shift),true);
    }else if(symbol.starts_with("D3DRMCreateColor"))
        result=rm_color(f(0),f(1),f(2),symbol=="D3DRMCreateColorRGB"?1.0f:f(3));
    else if(symbol=="D3DRMVectorDotProduct")conversion_result(state,x86_,rm_dot(v(0),v(1)),true);
    else if(symbol=="D3DRMVectorModulus")conversion_result(state,x86_,rm_length(v(0)),true);
    else if(symbol=="D3DRMVectorNormalize")store(0,rm_unit(v(0)));
    else if(symbol=="D3DRMVectorAdd")store(0,rm_add(v(1),v(2)));
    else if(symbol=="D3DRMVectorSubtract")store(0,rm_sub(v(1),v(2)));
    else if(symbol=="D3DRMVectorCrossProduct")store(0,rm_cross(v(1),v(2)));
    else if(symbol=="D3DRMVectorReflect")store(0,rm_reflect(v(1),v(2)));
    else if(symbol=="D3DRMVectorScale")store(0,rm_scale(v(1),f(2)));
    else if(symbol=="D3DRMVectorRandom"){
        const GuestAddress cell{threads_.items.at(threads_.current).teb+crt_random_offset(x86_?4:8,crt_random::slot("msvcrt.dll"))};
        const auto next=[&](){return static_cast<float>(crt_random_value(crt_random::update(memory,cell,false,0)));};
        store(0,rm_unit({next(),next(),next()}));
    }else if(symbol=="D3DRMVectorRotate"){
        const auto axis=rm_unit(v(2));store(2,axis);store(0,rm_rotate(v(1),axis,f(3)));
    }else if(symbol=="D3DRMQuaternionFromRotation"){
        const auto axis=rm_unit(v(1));store(1,axis);store(0,rm_axis(axis,f(2)));
    }else if(symbol=="D3DRMQuaternionMultiply")store(0,rm_product(q(1),q(2)));
    else if(symbol=="D3DRMQuaternionSlerp")store(0,rm_slerp(q(1),q(2),f(3)));
    else if(symbol=="D3DRMMatrixFromQuaternion")store(0,rm_matrix(q(1)));
    else throw HostCallFault("未知的 Retained Mode 數學入口");
    arg.return_to(state,result);return std::nullopt;
}
