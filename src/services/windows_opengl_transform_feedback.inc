if(operation_in({GlOperation::TransformFeedbackVaryings,GlOperation::GetTransformFeedbackVarying})){
    if(c.beginning || !c.native->programmable()){error(c,invalid_operation);return finish(0);}
    try{
        if(found->operation==GlOperation::TransformFeedbackVaryings){
            const auto count=n(1);
            const auto mode=d(3);
            if(count<0){error(c,invalid_value);return finish(0);}
            if(mode!=gl_feedback_interleaved && mode!=gl_feedback_separate){error(c,invalid_enum);return finish(0);}
            if(mode==gl_feedback_separate && d(1)>gl_feedback_buffer_count){error(c,invalid_value);return finish(0);}
            auto& input=c.input_scratch;
            input.clear();
            const unsigned width=win32_gl?4:8;
            if(d(1)>transfer_limit/width){error(c,out_of_memory);return finish(0);}
            for(unsigned i=0;i<d(1);++i){
                const auto address=memory.load(GuestAddress{arg(2)+std::uint64_t{i}*width},static_cast<std::uint8_t>(width*8));
                const auto name=read_ansi(memory,address,gl_feedback_name_limit);
                if(input.size()>transfer_limit-name.size()-1){error(c,out_of_memory);return finish(0);}
                input.insert(input.end(),name.begin(),name.end());
                input.push_back(0);
            }
            c.native->execute(found->operation,std::array<std::uint64_t,2>{d(0),mode},input);
        }else{
            if(n(2)<0){error(c,invalid_value);return finish(0);}
            constexpr auto header=3*sizeof(std::uint32_t);
            const auto capacity=std::min<std::size_t>(d(2),gl_feedback_name_limit+1);
            auto& output=c.output_scratch;
            output.resize(header+capacity);
            const std::array<std::uint64_t,3> args{d(0),d(1),d(2)};
            const auto written=c.native->execute(found->operation,args,{},output);
            if(written<header || written>output.size())return finish(0);
            for(unsigned i=0;i<3;++i)if(arg(3+i))memory.check(GuestAddress{arg(3+i)},sizeof(std::uint32_t),Access::Write);
            if(written>header && arg(6))memory.check(GuestAddress{arg(6)},written-header,Access::Write);
            for(unsigned i=0;i<3;++i)if(arg(3+i)){
                std::uint32_t value;
                std::memcpy(&value,output.data()+i*sizeof(value),sizeof(value));
                memory.store(GuestAddress{arg(3+i)},32,value);
            }
            if(written>header && arg(6))memory.write(GuestAddress{arg(6)},std::span(output).subspan(header,written-header));
        }
    }catch(const std::bad_alloc&){error(c,out_of_memory);}
    return finish(0);
}
if(operation_in({GlOperation::GenTransformFeedbacks,GlOperation::CreateTransformFeedbacks,GlOperation::DeleteTransformFeedbacks,
                 GlOperation::IsTransformFeedback,GlOperation::BindTransformFeedback,GlOperation::BeginTransformFeedback,
                 GlOperation::EndTransformFeedback,GlOperation::PauseTransformFeedback,GlOperation::ResumeTransformFeedback,
                 GlOperation::TransformFeedbackBuffer,GlOperation::GetTransformFeedbackState})){
    if(c.beginning || !c.native->programmable()){error(c,invalid_operation);return finish(0);}
    const auto operation=found->operation;
    try{
        switch(operation){
        case GlOperation::GenTransformFeedbacks:case GlOperation::CreateTransformFeedbacks:case GlOperation::DeleteTransformFeedbacks:{
            if(n(0)<0){error(c,invalid_value);return finish(0);}
            if(d(0)>gl_max_buffer_objects){error(c,out_of_memory);return finish(0);}
            const auto bytes=std::size_t{d(0)}*4;
            const std::array<std::uint64_t,1> args{d(0)};
            if(operation==GlOperation::DeleteTransformFeedbacks){
                auto& input=c.input_scratch;
                if(bytes)read_reusable(memory,arg(1),bytes,input);
                c.native->execute(operation,args,std::span(input).first(bytes));
            }else if(bytes){
                memory.check(GuestAddress{arg(1)},bytes,Access::Write);
                auto& output=c.output_scratch;
                output.resize(bytes);
                if(c.native->execute(operation,args,{},output))memory.write(GuestAddress{arg(1)},output);
            }
            return finish(0);
        }
        case GlOperation::TransformFeedbackBuffer:{
            const bool range=symbol=="glTransformFeedbackBufferRange";
            OpenGlIndexedBufferRequest request;
            request.name=d(2);
            if(range && request.name){request.offset=gl_size(3);request.size=gl_size(4);}
            const std::array<std::uint64_t,3> args{d(0),d(1),range};
            c.native->execute(operation,args,{reinterpret_cast<const std::uint8_t*>(&request),sizeof(request)});
            return finish(0);
        }
        case GlOperation::GetTransformFeedbackState:{
            const bool indexed=symbol!="glGetTransformFeedbackiv";
            const bool wide=symbol=="glGetTransformFeedbacki64_v";
            const std::array<std::uint64_t,5> args{d(0),d(1),indexed?d(2):0U,indexed,wide};
            std::array<std::uint8_t,8> bytes{};
            auto output=std::span(bytes).first(wide?8:4);
            if(c.native->execute(operation,args,{},output))memory.write(GuestAddress{arg(indexed?3:2)},output);
            return finish(0);
        }
        default:{
            std::array<std::uint64_t,2> args{};
            for(unsigned i=0;i<found->arguments;++i)args[i]=d(i);
            return finish(c.native->execute(operation,std::span(args).first(found->arguments)));
        }
        }
    }catch(const std::bad_alloc&){error(c,out_of_memory);return finish(0);}
}
