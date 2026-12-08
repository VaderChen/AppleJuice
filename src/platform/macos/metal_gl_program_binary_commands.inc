    case GlOperation::ProgramParameteri:{
        const auto p=program();
        if(!p)return 0;
        const auto pname=u(1);
        if(pname!=0x8257 && pname!=0x8258){error(0x500);return 0;}
        if(u(2)>1){error(0x501);return 0;}
        auto& parameter=pname==0x8257?p->retrievable:p->separable;
        parameter=u(2)!=0;
        return 0;
    }
    case GlOperation::GetProgramBinary:{
        const auto p=program();
        if(!p)return 0;
        if(!p->linked || p->binary.empty()){error(0x502);return 0;}
        if(p->binary.size()>u(1)){error(0x502);return gl_program_binary_short_buffer;}
        if(output.empty())return p->binary.size();
        if(output.size()<p->binary.size()){error(0x502);return gl_program_binary_short_buffer;}
        std::ranges::copy(p->binary,output.begin());
        return p->binary.size();
    }
    case GlOperation::ProgramBinary:{
        const auto p=program();
        if(!p)return 0;
        if(u(1))return 1; // 先核對物件，再由服務讀取客體記憶體。
        gl_begin_program_link(*p);
        try{
            const auto input=gl_decode_program_binary(data);
            gl_install_program(*p,input,data);
        }catch(const std::invalid_argument& failure){
            p->log=failure.what();
        }
        return 0;
    }
