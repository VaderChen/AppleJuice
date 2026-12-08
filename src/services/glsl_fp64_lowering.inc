    std::set<unsigned> fp64_types_;

    void prepare_fp64(){
        using spirv_cross::SPIRType;
        bool matrices=false;
        ir.for_each_typed_id<SPIRType>([&](unsigned,SPIRType& type){
            if(type.basetype!=SPIRType::Double)return;
            matrices|=type.columns>1;
            fp64_types_.insert(type.self);
            // 保留 SPIR-V 宣告的大小與步幅，讓 SPIRV-Cross 以等寬的整數配置其原始位元。
            type.basetype=SPIRType::UInt64;
        });
        if(fp64_types_.empty())return;
        add_header_line(gl_msl_fp64_source);
        if(matrices)add_header_line(gl_msl_fp64_matrix_source);
        // GLSL 可以對 uint64 和 double 多載，兩者共用 Metal 表示後需要各自的函式名稱。
        ir.for_each_typed_id<spirv_cross::SPIRFunction>([&](unsigned name,spirv_cross::SPIRFunction&){
            if(name==get_entry_point().self)return;
            const auto original=get_name(name);
            set_name(name,original+"_x64fp64_"+std::to_string(name));
        });
    }

    bool fp64_value(unsigned id)const{return fp64_type(expression_type(id));}
    std::string fp64_component(unsigned id,unsigned column,unsigned row){
        auto text=to_enclosed_unpacked_expression(id);
        const auto& type=expression_type(id);
        if(type.columns>1)text+="["+std::to_string(column)+"]";
        if(type.vecsize>1)text+="["+std::to_string(row)+"]";
        return text;
    }
    std::string fp64_lane(unsigned id,unsigned lane){return fp64_component(id,0,lane);}
    template<class MakeExpression>
    std::string fp64_components(const spirv_cross::SPIRType& type,MakeExpression&& make){
        auto vector=type;vector.columns=1;
        std::string value;
        if(type.columns>1)value=type_to_glsl(type)+"(";
        for(unsigned column=0;column<type.columns;++column){
            if(column)value+=", ";
            if(type.vecsize>1)value+=type_to_glsl(vector)+"(";
            for(unsigned row=0;row<type.vecsize;++row){
                if(row)value+=", ";
                value+=make(column,row);
            }
            if(type.vecsize>1)value+=")";
        }
        if(type.columns>1)value+=")";
        return value;
    }
    template<class MakeExpression>
    void emit_fp64_components(unsigned type,unsigned result,MakeExpression&& make){
        emit_op(type,result,fp64_components(get_type(type),std::forward<MakeExpression>(make)),false);
    }

    static std::string fp64_call(std::string_view function,std::string_view first,std::string_view second={}){
        std::string text="x64arm_fp64::";
        text+=function;
        text+="(";
        text+=first;
        if(!second.empty()){text+=", ";text+=second;}
        text+=")";
        return text;
    }

    bool emit_fp64_instruction(const spirv_cross::Instruction& instruction){
        if(fp64_types_.empty())return false;
        const auto op=static_cast<spv::Op>(instruction.op);
        const auto* args=stream(instruction);
        using namespace spv;
        switch(op){
        case OpFAdd:case OpFSub:case OpFMul:case OpFDiv:case OpFNegate:
        case OpFRem:case OpFMod:case OpFConvert:case OpConvertSToF:case OpConvertUToF:
        case OpConvertFToS:case OpConvertFToU:case OpVectorTimesScalar:case OpDot:
        case OpMatrixTimesScalar:case OpMatrixTimesMatrix:case OpMatrixTimesVector:case OpVectorTimesMatrix:
        case OpOuterProduct:case OpTranspose:
        case OpIsNan:case OpIsInf:case OpIsFinite:case OpIsNormal:case OpSignBitSet:
        case OpFOrdEqual:case OpFUnordEqual:case OpFOrdNotEqual:case OpFUnordNotEqual:
        case OpFOrdLessThan:case OpFUnordLessThan:case OpFOrdGreaterThan:case OpFUnordGreaterThan:
        case OpFOrdLessThanEqual:case OpFUnordLessThanEqual:case OpFOrdGreaterThanEqual:case OpFUnordGreaterThanEqual:
        case OpLessOrGreater:case OpOrdered:case OpUnordered:break;
        default:return false;
        }
        const auto type=args[0],result=args[1];
        const bool output_fp64=fp64_type(get_type(type)),input_fp64=fp64_value(args[2]);
        if(!output_fp64 && !input_fp64)return false;
        if(op==OpDot){
            std::string sum;
            for(unsigned lane=0;lane<expression_type(args[2]).vecsize;++lane){
                const auto product=fp64_call("mul",fp64_lane(args[2],lane),fp64_lane(args[3],lane));
                sum=sum.empty()?product:fp64_call("add",sum,product);
            }
            emit_op(type,result,sum,false);
            return true;
        }
        emit_fp64_components(type,result,[&](unsigned column,unsigned row)->std::string{
            if(op==OpTranspose)return fp64_component(args[2],row,column);
            if(op==OpMatrixTimesMatrix || op==OpMatrixTimesVector || op==OpVectorTimesMatrix){
                const auto& lhs=expression_type(args[2]);
                const auto dimension=op==OpVectorTimesMatrix?lhs.vecsize:lhs.columns;
                std::string sum;
                for(unsigned i=0;i<dimension;++i){
                    const auto left=op==OpVectorTimesMatrix?fp64_lane(args[2],i):fp64_component(args[2],i,row);
                    const auto right=op==OpVectorTimesMatrix?fp64_component(args[3],row,i):fp64_component(args[3],column,i);
                    const auto product=fp64_call("mul",left,right);
                    sum=sum.empty()?product:fp64_call("add",sum,product);
                }
                return sum;
            }
            const auto a=fp64_component(args[2],column,row);
            switch(op){
            case OpFNegate:return "("+a+" ^ x64arm_fp64::sign_bit)";
            case OpIsNan:return fp64_call("nan",a);
            case OpIsInf:return fp64_call("infinite",a);
            case OpIsFinite:return "(("+a+" & ~x64arm_fp64::sign_bit) < x64arm_fp64::infinity)";
            case OpIsNormal:return "((("+a+" >> 52) & 0x7fful) != 0 && (("+a+" >> 52) & 0x7fful) != 0x7fful)";
            case OpSignBitSet:return "(("+a+" & x64arm_fp64::sign_bit) != 0)";
            case OpFConvert:
                if(output_fp64)return fp64_call("from_f32_bits","as_type<uint>(float("+a+"))");
                return (get_type(type).width==16?"half(":"float(")+
                    std::string("as_type<float>(")+fp64_call("to_f32_bits",a)+"))";
            case OpConvertSToF:
                return fp64_call("from_integer","("+a+" < 0 ? 0ul - ulong("+a+") : ulong("+a+"))",
                                 "("+a+" < 0 ? x64arm_fp64::sign_bit : 0ul)");
            case OpConvertUToF:return fp64_call("from_integer","ulong("+a+")","0ul");
            case OpConvertFToS:case OpConvertFToU:{
                auto scalar=get_type(type);scalar.vecsize=scalar.columns=1;
                return type_to_glsl(scalar)+"("+fp64_call("to_integer",a)+")";
            }
            default:break;
            }
            if(op==OpOuterProduct)return fp64_call("mul",a,fp64_lane(args[3],column));
            const auto b=fp64_component(args[3],column,row);
            switch(op){
            case OpFAdd:return fp64_call("add",a,b);
            case OpFSub:return fp64_call("sub",a,b);
            case OpFMul:case OpVectorTimesScalar:case OpMatrixTimesScalar:return fp64_call("mul",a,b);
            case OpFDiv:return fp64_call("div",a,b);
            case OpFRem:return fp64_call("rem",a,b);
            case OpFMod:return fp64_call("mod",a,b);
            case OpFOrdEqual:return fp64_call("eq",a,b);
            case OpFOrdLessThan:return fp64_call("lt",a,b);
            case OpFOrdGreaterThan:return fp64_call("lt",b,a);
            default:break;
            }
            const auto nans="("+fp64_call("nan",a)+" || "+fp64_call("nan",b)+")";
            const auto eq=fp64_call("eq",a,b);
            const auto le="("+fp64_call("lt",a,b)+" || "+eq+")";
            const auto ge="("+fp64_call("lt",b,a)+" || "+eq+")";
            switch(op){
            case OpFOrdNotEqual:case OpLessOrGreater:return "(!"+nans+" && !"+eq+")";
            case OpFOrdLessThanEqual:return le;
            case OpFOrdGreaterThanEqual:return ge;
            case OpFUnordEqual:return "("+nans+" || "+eq+")";
            case OpFUnordNotEqual:return "(!"+eq+")";
            case OpFUnordLessThan:return "("+nans+" || "+fp64_call("lt",a,b)+")";
            case OpFUnordGreaterThan:return "("+nans+" || "+fp64_call("lt",b,a)+")";
            case OpFUnordLessThanEqual:return "("+nans+" || "+le+")";
            case OpFUnordGreaterThanEqual:return "("+nans+" || "+ge+")";
            case OpOrdered:return "!"+nans;
            case OpUnordered:return nans;
            default:throw std::invalid_argument("尚未實作的 Metal 雙精度 SPIR-V 運算 "+std::to_string(instruction.op));
            }
        });
        return true;
    }

    void emit_glsl_op(unsigned type,unsigned result,unsigned op,const unsigned* args,unsigned count)override{
        // Unpack 的結果是 uint2。Pack 及 Unpack 都只重排位元。
        if(!fp64_types_.empty() && (op==GLSLstd450PackDouble2x32 || op==GLSLstd450UnpackDouble2x32)){
            emit_op(type,result,"as_type<"+type_to_glsl(get_type(type))+">("+to_unpacked_expression(args[0])+")",false);
            return;
        }
        bool has_fp64=!fp64_types_.empty() && fp64_type(get_type(type));
        if(!fp64_types_.empty())for(unsigned i=0;i<count && !has_fp64;++i)has_fp64=fp64_value(args[i]);
        if(!has_fp64){CompilerMSL::emit_glsl_op(type,result,op,args,count);return;}
        if(op==GLSLstd450Determinant || op==GLSLstd450MatrixInverse){
            std::string function=op==GLSLstd450Determinant?"x64arm_fp64::determinant<":"x64arm_fp64::inverse<";
            function+=std::to_string(expression_type(args[0]).columns)+">("+to_unpacked_expression(args[0])+")";
            emit_op(type,result,function,false);
            return;
        }
        if(op==GLSLstd450FrexpStruct || op==GLSLstd450ModfStruct || op==GLSLstd450Frexp || op==GLSLstd450Modf){
            const bool frexp=op==GLSLstd450FrexpStruct || op==GLSLstd450Frexp;
            const bool structure=op==GLSLstd450FrexpStruct || op==GLSLstd450ModfStruct;
            const auto& info=get_type(type);
            const auto& first_type=structure?get_type(info.member_types[0]):info;
            const auto& second_type=structure?get_type(info.member_types[1]):expression_type(args[1]);
            const auto first=[&](unsigned column,unsigned row){
                return fp64_call(frexp?"significand_part":"fraction_part",fp64_component(args[0],column,row));
            };
            const auto second=[&](unsigned column,unsigned row){
                const auto a=fp64_component(args[0],column,row);
                return frexp?fp64_call("exponent_part",a):fp64_call("round_integer",a,"x64arm_fp64::toward_zero");
            };
            if(structure){
                emit_op(type,result,type_to_glsl(info)+"{"+fp64_components(first_type,first)+", "+
                    fp64_components(second_type,second)+"}",false);
            }else{
                emit_fp64_components(type,result,first);
                statement(to_expression(args[1])," = ",fp64_components(second_type,second),";");
                register_write(args[1]);
            }
            return;
        }
        emit_fp64_components(type,result,[&](unsigned column,unsigned row)->std::string{
            const auto a=fp64_component(args[0],column,row);
            switch(op){
            case GLSLstd450FAbs:return "("+a+" & ~x64arm_fp64::sign_bit)";
            case GLSLstd450FSign:return fp64_call("sign",a);
            case GLSLstd450Sqrt:return fp64_call("sqrt",a);
            case GLSLstd450InverseSqrt:return fp64_call("div","0x3ff0000000000000ul",fp64_call("sqrt",a));
            case GLSLstd450Floor:return fp64_call("round_integer",a,"x64arm_fp64::toward_minus");
            case GLSLstd450Ceil:return fp64_call("round_integer",a,"x64arm_fp64::toward_plus");
            case GLSLstd450Trunc:return fp64_call("round_integer",a,"x64arm_fp64::toward_zero");
            case GLSLstd450RoundEven:return fp64_call("round_integer",a,"x64arm_fp64::nearest_even");
            case GLSLstd450Round:return fp64_call("round_integer",a,"x64arm_fp64::nearest_away");
            case GLSLstd450Fract:return fp64_call("sub",a,fp64_call("round_integer",a,"x64arm_fp64::toward_minus"));
            case GLSLstd450Ldexp:return fp64_call("ldexp",a,fp64_component(args[1],column,row));
            case GLSLstd450Fma:
                return "x64arm_fp64::fma("+a+", "+fp64_component(args[1],column,row)+", "+
                    fp64_component(args[2],column,row)+")";
            case GLSLstd450Step:
                return "("+fp64_call("lt",fp64_component(args[1],column,row),a)+" ? 0ul : 0x3ff0000000000000ul)";
            case GLSLstd450FMix:{
                const auto weight=fp64_component(args[2],column,row);
                return fp64_call("add",fp64_call("mul",a,fp64_call("sub","0x3ff0000000000000ul",weight)),
                    fp64_call("mul",fp64_component(args[1],column,row),weight));
            }
            case GLSLstd450FMin:case GLSLstd450NMin:return fp64_call("min",a,fp64_component(args[1],column,row));
            case GLSLstd450FMax:case GLSLstd450NMax:return fp64_call("max",a,fp64_component(args[1],column,row));
            case GLSLstd450FClamp:case GLSLstd450NClamp:
                return fp64_call("min",fp64_call("max",a,fp64_component(args[1],column,row)),fp64_component(args[2],column,row));
            default:throw std::invalid_argument("尚未實作的 Metal 雙精度 GLSL 運算 "+std::to_string(op));
            }
        });
    }
