#include "x64arm/windows_graphics.hpp"
#include "hlsl_include.hpp"
#include "d3dx9_assembler.hpp"
#include "hlsl_classes.hpp"
#include "hlsl_fx_container.hpp"
#include "dxbc_reflection.hpp"
#include "shader_disassembly.hpp"
#include <vkd3d_shader.h>
#include <cstring>
#include <map>
#include <filesystem>
#include <fstream>
namespace x64arm {
namespace {
enum class ShaderInstructionKind { Executable, Declaration, Comment, End };
struct ShaderInstruction { std::uint64_t offset; ShaderInstructionKind kind; };
struct ShaderDisassemblyInput {
    vkd3d_shader_source_type source;
    std::vector<ShaderInstruction> instructions;
    std::uint64_t end;
};

ShaderDisassemblyInput decode_disassembly_input(std::span<const std::uint8_t> bytes){
    if(bytes.size()<4 || bytes.size()>16U*1024U*1024U)throw std::invalid_argument("shader bytecode 大小無效");
    const dxbc::Reader input{bytes};
    const bool container=input.u32(0)==0x43425844U;
    ShaderDisassemblyInput decoded{container?VKD3D_SHADER_SOURCE_DXBC_TPF:VKD3D_SHADER_SOURCE_D3D_BYTECODE,{},bytes.size()};
    auto tokens=bytes;
    std::uint64_t token_base=0;
    if(container){
        if(bytes.size()<32 || input.u32(24)!=bytes.size())throw std::invalid_argument("DXBC 反組譯容器無效");
        const auto count=input.u32(28);
        if(count>65536)throw std::invalid_argument("DXBC 區塊數量超過上限");
        input.check(32,std::uint64_t{count}*4);
        bool found=false;
        for(unsigned i=0;i<count;++i){
            const auto at=input.u32(32+4*i);
            input.check(at,8);
            const auto size=input.u32(at+4),tag=input.u32(at);
            input.check(std::uint64_t{at}+8,size);
            if(tag==0x4c495844U){decoded.source=VKD3D_SHADER_SOURCE_DXBC_DXIL;found=true;}
            if(tag==0x52444853U || tag==0x58454853U){
                token_base=std::uint64_t{at}+8;
                tokens=bytes.subspan(static_cast<std::size_t>(token_base),size);
                found=true;
            }
        }
        if(!found)throw std::invalid_argument("DXBC 缺少 shader 指令");
        if(decoded.source==VKD3D_SHADER_SOURCE_DXBC_DXIL)return decoded;
    }
    const dxbc::Reader code{tokens};
    if(tokens.size()%4)throw std::invalid_argument("shader token 沒有對齊");
    const auto words=tokens.size()/4;
    const auto first=container?2U:1U;
    if(container && (words<2 || code.u32(4)!=words))throw std::invalid_argument("DXBC 指令長度無效");
    const auto version=code.u32(0);
    const auto shader_model=(version>>8)&255U;
    if(!container && ((version>>16)<0xfffeU || shader_model<1 || shader_model>3))
        throw std::invalid_argument("未知的舊版 shader 版本");
    decoded.end=token_base+tokens.size();
    for(std::size_t at=first;at<words;){
        const auto token=code.u32(at*4);
        auto kind=ShaderInstructionKind::Executable;
        std::size_t length=0;
        if(container){
            const auto opcode=token&0x7ffU;
            length=opcode==53U?code.u32(at*4+4):(token>>24)&0x7fU;
            // SM4／SM5 的 dcl、立即常數區塊及 hull phase 標記。
            if(opcode==53 || (opcode>=0x58 && opcode<=0x6a) || (opcode>=0x71 && opcode<=0x74) ||
                (opcode>=0x8f && opcode<=0xa2) || opcode==0xce)kind=ShaderInstructionKind::Declaration;
        }else{
            const auto opcode=token&0xffffU;
            if(opcode==0xffffU){
                decoded.instructions.push_back({token_base+at*4,ShaderInstructionKind::End});
                decoded.end=token_base+(at+1)*4;
                return decoded;
            }
            if(opcode==0xfffeU){
                kind=ShaderInstructionKind::Comment;
                length=1+((token>>16)&0x7fffU);
            }else{
                if(opcode==31 || opcode==47 || opcode==48 || opcode==81)kind=ShaderInstructionKind::Declaration;
                length=1+((token>>24)&15U);
                if(shader_model==1){
                    const auto size=shader_disassembly::sm1_length(opcode,version);
                    if(!size)throw std::invalid_argument("SM1 shader opcode 無效");
                    length=*size;
                }
            }
        }
        if(!length || length>words-at)throw std::invalid_argument("shader 指令被截斷");
        decoded.instructions.push_back({token_base+at*4,kind});
        at+=length;
    }
    if(!container)throw std::invalid_argument("舊版 shader 缺少 END 指令");
    return decoded;
}

std::vector<std::uint64_t> disassembly_offsets(const ShaderDisassemblyInput& input){
    std::vector<std::uint64_t> offsets;
    offsets.reserve(input.instructions.size());
    for(const auto& instruction:input.instructions)
        if(instruction.kind!=ShaderInstructionKind::Comment)offsets.push_back(instruction.offset);
    return offsets;
}

void append_disassembly_layout(std::string& header,const dxbc::Reflection& reflection){
    for(const auto& buffer:reflection.buffers){
        header+="// Buffer "+buffer.name+" ("+std::to_string(buffer.size)+" bytes)\n";
        for(const auto& variable:buffer.variables)
            header+="//   "+variable.name+"  Offset: "+std::to_string(variable.offset)+"  Size: "+std::to_string(variable.size)+'\n';
    }
    if(!reflection.bindings.empty())header+="// Resource Bindings:\n";
    for(const auto& binding:reflection.bindings){
        // D3D_SHADER_INPUT_TYPE 依資源類別分別使用 b、t、s 或 u 暫存器。
        static constexpr char registers[]={'b','t','t','s','u','t','u','t','u','u','u','u','t','u'};
        header+="//   "+binding.name+"  ";
        if(binding.type<std::size(registers))header+=registers[binding.type];
        else header+="slot ";
        header+=std::to_string(binding.slot);
        if(binding.space)header+=", space"+std::to_string(binding.space);
        header+="  Count: "+std::to_string(binding.count)+'\n';
    }
    constexpr std::array headings{"Input signature","Output signature","Patch constant signature"};
    for(std::size_t i=0;i<headings.size();++i){
        if(reflection.signatures[i].empty())continue;
        header+="// ";header+=headings[i];header+=":\n";
        for(const auto& parameter:reflection.signatures[i]){
            header+="//   "+parameter.name+" "+std::to_string(parameter.index)+"  Register: ";
            header+=parameter.reg==UINT32_MAX?"N/A":std::to_string(parameter.reg);
            header+="  Mask: ";
            for(unsigned n=0;n<4;++n)if(parameter.mask&(1U<<n))header+="xyzw"[n];
            header+='\n';
        }
    }
}

std::string disassemble_shader(std::span<const std::uint8_t> bytes,vkd3d_shader_source_type source,
    std::uint32_t flags,std::string_view comments,std::span<const std::uint64_t> offsets,
    std::optional<shader_disassembly::InstructionRange> range={}){
    if(flags&~0xffU)throw std::invalid_argument("shader 反組譯旗標無效");
    struct Output{vkd3d_shader_code code{};char* messages{};~Output(){vkd3d_shader_free_shader_code(&code);vkd3d_shader_free_messages(messages);}} output;
    const std::array<vkd3d_shader_compile_option,2> options{{
        {VKD3D_SHADER_COMPILE_OPTION_FORMATTING,VKD3D_SHADER_COMPILE_OPTION_FORMATTING_INDENT},
        {VKD3D_SHADER_COMPILE_OPTION_STRIP_DEBUG,flags&0x10U?1U:0U}}};
    vkd3d_shader_compile_info info{};info.type=VKD3D_SHADER_STRUCTURE_TYPE_COMPILE_INFO;info.source={bytes.data(),bytes.size()};info.source_type=source;
    info.target_type=VKD3D_SHADER_TARGET_D3D_ASM;info.options=options.data();info.option_count=static_cast<unsigned>(options.size());info.log_level=VKD3D_SHADER_LOG_WARNING;
    const auto status=vkd3d_shader_compile(&info,&output.code,&output.messages);
    if(status==VKD3D_ERROR_OUT_OF_MEMORY)throw std::bad_alloc();
    if(status<0 || !output.code.code || !output.code.size)throw std::invalid_argument("shader 反組譯失敗："+std::string(output.messages?output.messages:""));
    std::string text(static_cast<const char*>(output.code.code),output.code.size);while(!text.empty() && !text.back())text.pop_back();
    std::string header;
    if(!(flags&0x40U) && source==VKD3D_SHADER_SOURCE_DXBC_TPF){
        const dxbc::Reflection reflection{bytes};if(!reflection.creator.empty())header+="// "+reflection.creator+"\n";
        append_disassembly_layout(header,reflection);
        if(flags&2U)for(const auto& buffer:reflection.buffers)for(const auto& variable:buffer.variables)if(!variable.initial.empty()){
            header+="// "+buffer.name+"."+variable.name+" = ";for(std::size_t at=0;at<variable.initial.size();at+=4){
                std::uint32_t value=0;for(std::size_t i=0;i<4 && at+i<variable.initial.size();++i)value|=std::uint32_t{variable.initial[at+i]}<<(i*8);
                if(at)header+=", ";header+=shader_disassembly::hex(value,8);
            }header+='\n';
        }
    }
    return shader_disassembly::format(text,flags,comments,header,offsets,range);
}
}
std::string graphics_disassemble_shader(std::span<const std::uint8_t> bytes,std::uint32_t flags,std::string_view comments){
    const auto decoded=decode_disassembly_input(bytes);
    return disassemble_shader(bytes,decoded.source,flags,comments,disassembly_offsets(decoded));
}

shader_disassembly::DisassembledRegion shader_disassembly::region(std::span<const std::uint8_t> bytes,
    std::uint32_t flags,std::string_view comments,std::uint64_t start,std::uint64_t count){
    const auto decoded=decode_disassembly_input(bytes);
    if(decoded.source==VKD3D_SHADER_SOURCE_DXBC_DXIL)throw std::invalid_argument("DXIL 不提供 DXBC 指令區段");
    auto offsets=disassembly_offsets(decoded);
    if(!decoded.instructions.empty() && decoded.instructions.back().kind==ShaderInstructionKind::End)offsets.pop_back();
    const auto first=start?std::lower_bound(offsets.begin(),offsets.end(),start):offsets.begin();
    if(start && (first==offsets.end()?start!=decoded.end:*first!=start))
        throw std::invalid_argument("shader 區段起點須對齊指令");
    const auto begin=static_cast<std::size_t>(first-offsets.begin());
    const auto end=begin+static_cast<std::size_t>(std::min<std::uint64_t>(count,offsets.size()-begin));
    const auto finish=end<offsets.size()?offsets[end]:decoded.end;
    return {disassemble_shader(bytes,decoded.source,flags&~0x40U,comments,offsets,InstructionRange{begin,end}),finish};
}

std::vector<std::uint64_t> shader_disassembly::trace_offsets(std::span<const std::uint8_t> bytes,bool include_declarations){
    const auto decoded=decode_disassembly_input(bytes);
    if(decoded.source==VKD3D_SHADER_SOURCE_DXBC_DXIL)throw std::invalid_argument("DXIL 不提供 DXBC 指令位移");
    std::vector<std::uint64_t> offsets;
    offsets.reserve(decoded.instructions.size());
    for(const auto& instruction:decoded.instructions)
        if(instruction.kind==ShaderInstructionKind::Executable ||
            (include_declarations && instruction.kind==ShaderInstructionKind::Declaration))
            offsets.push_back(instruction.offset);
    return offsets;
}

GraphicsCompilation graphics_compile_hlsl(std::span<const std::uint8_t> source,const std::string& name,
    const std::string& entry,const std::string& profile,const std::vector<std::pair<std::string,std::string>>& macros,std::uint32_t flags){
    return graphics_compile_hlsl_includes(source,name,entry,profile,macros,flags,{});
}
GraphicsCompilation graphics_preprocess_shader(std::span<const std::uint8_t> source,const std::string& name,
    const std::vector<std::pair<std::string,std::string>>& macros,const HlslIncludeLoader& loader){
    std::vector<vkd3d_shader_macro> defines;for(const auto& [key,value]:macros)defines.push_back({key.c_str(),value.c_str()});
    vkd3d_shader_preprocess_info pre{};pre.type=VKD3D_SHADER_STRUCTURE_TYPE_PREPROCESS_INFO;pre.macros=defines.data();pre.macro_count=static_cast<unsigned>(defines.size());
    struct Includes {const HlslIncludeLoader& loader;const std::string& root;std::map<const void*,HlslIncludeSource> active;std::size_t total{};};
    Includes includes{loader,name,{},0};pre.include_context=&includes;
    pre.pfn_open_include=[](const char* filename,bool local,const char* parent,void* context,vkd3d_shader_code* out){
        auto& files=*static_cast<Includes*>(context);if(!files.loader || files.active.size()>=128)return -3;
        try{
            const auto found=files.active.find(parent);auto loaded=files.loader(filename,local,found==files.active.end()?files.root:found->second.name);
            if(!loaded || loaded->bytes.size()>16U*1024U*1024U || files.total+loaded->bytes.size()>64U*1024U*1024U)return -3;
            const auto size=loaded->bytes.size();files.total+=size;loaded->bytes.push_back(0);const auto data=loaded->bytes.data();
            files.active.emplace(data,std::move(*loaded));out->code=data;out->size=size;return 0;
        }catch(...){return -3;}
    };
    pre.pfn_close_include=[](const vkd3d_shader_code* code,void* context){static_cast<Includes*>(context)->active.erase(code->code);};
    vkd3d_shader_compile_info info{};info.type=VKD3D_SHADER_STRUCTURE_TYPE_COMPILE_INFO;info.next=&pre;
    info.source={source.data(),source.size()};info.source_type=VKD3D_SHADER_SOURCE_HLSL;info.source_name=name.c_str();info.log_level=VKD3D_SHADER_LOG_WARNING;
    vkd3d_shader_code output{};char* messages=nullptr;GraphicsCompilation compiled;
    const auto result=vkd3d_shader_preprocess(&info,&output,&messages);
    if(messages){compiled.messages=messages;vkd3d_shader_free_messages(messages);}
    if(result>=0 && output.size){const auto* data=static_cast<const std::uint8_t*>(output.code);compiled.bytecode.assign(data,data+output.size);}
    vkd3d_shader_free_shader_code(&output);return compiled;
}
GraphicsCompilation graphics_assemble_shader(std::span<const std::uint8_t> source,const std::string& name,
    const std::vector<std::pair<std::string,std::string>>& macros,std::uint32_t flags,const HlslIncludeLoader& loader,bool* assembly_started){
    if(assembly_started)*assembly_started=false;
    auto expanded=graphics_preprocess_shader(source,name,macros,loader);if(expanded.bytecode.empty())return expanded;
    if(assembly_started)*assembly_started=true;
    auto result=d3dx9::Assembler{}.assemble(expanded.bytecode,name);result.messages=expanded.messages+result.messages;
    if(!result.bytecode.empty() && !(flags&2)){
        vkd3d_shader_compile_info info{};info.type=VKD3D_SHADER_STRUCTURE_TYPE_COMPILE_INFO;
        info.source={result.bytecode.data(),result.bytecode.size()};info.source_type=VKD3D_SHADER_SOURCE_D3D_BYTECODE;
        info.target_type=VKD3D_SHADER_TARGET_SPIRV_BINARY;info.source_name=name.c_str();info.log_level=VKD3D_SHADER_LOG_WARNING;
        char* messages=nullptr;const auto status=vkd3d_shader_scan(&info,&messages);
        if(messages){result.messages+=messages;vkd3d_shader_free_messages(messages);}if(status<0)result.bytecode.clear();
    }
    return result;
}
static GraphicsCompilation compile_hlsl_impl(std::span<const std::uint8_t> source,const std::string& name,
    const std::string& entry,const std::string& profile,const std::vector<std::pair<std::string,std::string>>& macros,std::uint32_t flags,const HlslIncludeLoader& loader,std::uint32_t effect_flags,const hlsl_linkage::Metadata* supplied=nullptr){
    std::array<vkd3d_shader_compile_option,5> options{{
        {VKD3D_SHADER_COMPILE_OPTION_PACK_MATRIX_ORDER,(flags&8)?VKD3D_SHADER_COMPILE_OPTION_PACK_MATRIX_ROW_MAJOR:VKD3D_SHADER_COMPILE_OPTION_PACK_MATRIX_COLUMN_MAJOR},
        {VKD3D_SHADER_COMPILE_OPTION_BACKWARD_COMPATIBILITY,(flags&0x1000)?1U:0U},
        {VKD3D_SHADER_COMPILE_OPTION_WARN_IMPLICIT_TRUNCATION,1},
        {VKD3D_SHADER_COMPILE_OPTION_CHILD_EFFECT,effect_flags&1U},
        {static_cast<vkd3d_shader_compile_option_name>(0x58434c53U),0}}};
    vkd3d_shader_preprocess_info pre{};pre.type=VKD3D_SHADER_STRUCTURE_TYPE_PREPROCESS_INFO;
    vkd3d_shader_hlsl_source_info hlsl{};hlsl.type=VKD3D_SHADER_STRUCTURE_TYPE_HLSL_SOURCE_INFO;hlsl.next=&pre;hlsl.entry_point=entry.c_str();hlsl.profile=profile.c_str();
    vkd3d_shader_compile_info info{};info.type=VKD3D_SHADER_STRUCTURE_TYPE_COMPILE_INFO;info.next=&hlsl;info.source={source.data(),source.size()};info.source_type=VKD3D_SHADER_SOURCE_HLSL;info.target_type=profile.starts_with("fx_")?VKD3D_SHADER_TARGET_FX:((profile.starts_with("vs_") || profile.starts_with("ps_")) && profile.size()>3 && profile[3]>='1' && profile[3]<='3')?VKD3D_SHADER_TARGET_D3D_BYTECODE:VKD3D_SHADER_TARGET_DXBC_TPF;info.log_level=VKD3D_SHADER_LOG_WARNING;info.source_name=name.c_str();info.options=options.data();info.option_count=static_cast<unsigned>(options.size());
    vkd3d_shader_code output{};char* messages=nullptr;
    auto compiled=graphics_preprocess_shader(source,name,macros,loader);
    if(compiled.bytecode.empty())return compiled;
    std::string expanded(reinterpret_cast<const char*>(compiled.bytecode.data()),compiled.bytecode.size());compiled.bytecode.clear();
    hlsl_linkage::Metadata linkage=supplied?*supplied:hlsl_linkage::Metadata{};
    std::unique_ptr<hlsl_linkage::FxLinkage> effect;
    std::map<std::string,std::vector<std::uint8_t>> effect_shaders;
    if(profile.starts_with("fx_") && (expanded.find("interface")!=expanded.npos || expanded.find("class")!=expanded.npos)){
        try{
            auto parsed=std::make_unique<hlsl_linkage::FxLinkage>(expanded);
            if(!parsed->parsed.classes.empty()){
                effect=std::move(parsed);
                for(const auto& shader:effect->shaders){
                    const auto bytes=std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(shader.source.data()),shader.source.size());
                    auto result=compile_hlsl_impl(bytes,name,shader.entry,shader.profile,{},flags,{},0,&shader.metadata);
                    compiled.messages+=result.messages;
                    if(result.bytecode.empty())return compiled;
                    effect_shaders.emplace(shader.key,std::move(result.bytecode));
                }
                expanded=effect->source;
            }
        }catch(const std::exception& error){compiled.messages+=name+": "+error.what()+"\n";return compiled;}
    }
    if(!supplied && !profile.starts_with("fx_") && (expanded.find("interface")!=expanded.npos || expanded.find("class")!=expanded.npos)){
        try{
            auto lowered=hlsl_linkage::lower_classes(expanded);expanded=std::move(lowered.source);linkage=std::move(lowered.metadata);
            if(!linkage.types.empty())if(const char* folder=std::getenv("X64ARM_DUMP_DXBC");folder && *folder){
                std::filesystem::create_directories(folder);
                std::ofstream diagnostic(std::filesystem::path(folder)/("linkage-"+std::to_string(std::hash<std::string>{}(name+entry+profile))+".hlsl"));diagnostic<<expanded;
            }
        }
        catch(const std::exception& error){compiled.messages+=name+": "+error.what()+"\n";return compiled;}
    }
    if((effect || supplied) && std::getenv("X64ARM_DUMP_DXBC")){
        const std::filesystem::path directory(std::getenv("X64ARM_DUMP_DXBC"));std::filesystem::create_directories(directory);
        std::ofstream diagnostic(directory/("fx-"+entry+"-"+profile+".hlsl"));diagnostic<<expanded;
    }
    options[4].value=linkage.interfaces.empty()?0U:1U;
    info.source={expanded.data(),expanded.size()};pre.macro_count=0;pre.macros=nullptr;
    const auto result=vkd3d_shader_compile(&info,&output,&messages);
    if(messages){compiled.messages+=messages;vkd3d_shader_free_messages(messages);}
    // 診斷：X64ARM_DUMP_HLSL=<目錄> 保存每份展開後原始碼（檔名為入口、profile 與原文雜湊；首行註解為結果與輸出長度）。
    if(static const char* const folder=std::getenv("X64ARM_DUMP_HLSL");folder && *folder){
        std::filesystem::create_directories(folder);
        std::ofstream(std::filesystem::path(folder)/(entry+"-"+profile+"-"+std::to_string(std::hash<std::string>{}(expanded))+".hlsl"))<<"// 結果 "<<result<<"，輸出 "<<output.size<<" 位元組\n"<<expanded;
    }
    // 診斷：X64ARM_DUMP_HLSL_FAILURES=<目錄> 保存編譯失敗的展開後原始碼與訊息（檔名為名稱／入口／profile 的雜湊）。
    if(result<0)if(const char* folder=std::getenv("X64ARM_DUMP_HLSL_FAILURES");folder && *folder){
        std::filesystem::create_directories(folder);
        const auto stem=std::filesystem::path(folder)/("failed-"+std::to_string(std::hash<std::string>{}(name+entry+profile+expanded))+"-"+profile);
        std::ofstream(stem.string()+".hlsl")<<expanded;std::ofstream(stem.string()+".txt")<<entry<<"\n"<<compiled.messages;
    }
    if(result>=0){
        if(!linkage.interfaces.empty()){
            vkd3d_shader_dxbc_desc desc{};
            if(vkd3d_shader_parse_dxbc(&output,0,&desc,nullptr)<0){vkd3d_shader_free_shader_code(&output);throw std::invalid_argument("編譯器產生無效 DXBC");}
            const auto metadata=linkage.encode();std::vector<vkd3d_shader_dxbc_section_desc> sections(desc.sections,desc.sections+desc.section_count);
            sections.push_back({hlsl_linkage::tag,{metadata.data(),metadata.size()}});vkd3d_shader_code linked{};
            const auto serialized=vkd3d_shader_serialize_dxbc(sections.size(),sections.data(),&linked,nullptr);
            vkd3d_shader_free_dxbc(&desc);vkd3d_shader_free_shader_code(&output);output=linked;
            if(serialized<0){vkd3d_shader_free_shader_code(&output);throw std::invalid_argument("無法寫入 linkage 中繼資料");}
        }
        const auto* data=static_cast<const std::uint8_t*>(output.code);compiled.bytecode.assign(data,data+output.size);
    }
    vkd3d_shader_free_shader_code(&output);
    if(effect && !compiled.bytecode.empty()){
        try{compiled.bytecode=hlsl_linkage::FxContainer(compiled.bytecode,*effect,effect_shaders).finish();}
        catch(const std::exception& error){compiled.bytecode.clear();compiled.messages+=name+": "+error.what()+"\n";}
    }
    return compiled;
}
GraphicsCompilation graphics_compile_hlsl_includes(std::span<const std::uint8_t> source,const std::string& name,
    const std::string& entry,const std::string& profile,const std::vector<std::pair<std::string,std::string>>& macros,std::uint32_t flags,const HlslIncludeLoader& loader,std::uint32_t effect_flags){
    return compile_hlsl_impl(source,name,entry,profile,macros,flags,loader,effect_flags);
}
std::vector<std::uint8_t> graphics_signature_blob(std::span<const std::uint8_t> bytes,unsigned mask){
    const vkd3d_shader_code input{bytes.data(),bytes.size()};vkd3d_shader_dxbc_desc desc{};
    if(vkd3d_shader_parse_dxbc(&input,0,&desc,nullptr)<0)throw std::invalid_argument("DXBC signature 容器不合法");
    vkd3d_shader_code output{};
    try{
        unsigned seen=0;
        std::vector<vkd3d_shader_dxbc_section_desc> sections;
        for(std::size_t i=0;i<desc.section_count;++i){const auto& section=desc.sections[i];const auto tag=section.tag;
            const unsigned kind=(tag==0x4e475349 || tag==0x31475349)?1U:
                (tag==0x4e47534f || tag==0x3147534f || tag==0x3547534f)?2U:
                (tag==0x47534350 || tag==0x31475350)?4U:0U;
            if(kind&mask){
                if(seen&kind)throw std::invalid_argument("DXBC 簽章重複");
                sections.push_back(section);seen|=kind;
            }
        }
        // ALL 可涵蓋沒有曲面細分常數的階段；指定的輸入／輸出則必須齊全。
        if((mask!=7 && seen!=mask) || sections.empty() || vkd3d_shader_serialize_dxbc(sections.size(),sections.data(),&output,nullptr)<0)throw std::invalid_argument("DXBC 缺少要求的 signature");
        const auto* data=static_cast<const std::uint8_t*>(output.code);std::vector<std::uint8_t> result(data,data+output.size);
        vkd3d_shader_free_shader_code(&output);vkd3d_shader_free_dxbc(&desc);return result;
    }catch(...){vkd3d_shader_free_shader_code(&output);vkd3d_shader_free_dxbc(&desc);throw;}
}
std::optional<std::vector<std::uint8_t>> graphics_dxbc_section(std::span<const std::uint8_t> bytes,std::uint32_t tag){
    const vkd3d_shader_code input{bytes.data(),bytes.size()};vkd3d_shader_dxbc_desc desc{};
    if(vkd3d_shader_parse_dxbc(&input,0,&desc,nullptr)<0)throw std::invalid_argument("DXBC 容器不合法");
    struct Release {vkd3d_shader_dxbc_desc& desc;~Release(){vkd3d_shader_free_dxbc(&desc);}} release{desc};
    const vkd3d_shader_dxbc_section_desc* match=nullptr;
    for(std::size_t i=0;i<desc.section_count;++i){
        if(desc.sections[i].tag!=tag)continue;
        if(match)return std::nullopt;
        match=&desc.sections[i];
    }
    if(!match)return std::nullopt;
    const auto* data=static_cast<const std::uint8_t*>(match->data.code);
    return std::vector<std::uint8_t>(data,data+match->data.size);
}
std::vector<std::uint8_t> graphics_dxbc_filter(std::span<const std::uint8_t> bytes,const std::function<bool(std::uint32_t)>& keep,
    std::optional<std::uint32_t> append_tag,std::span<const std::uint8_t> append_data){
    const vkd3d_shader_code input{bytes.data(),bytes.size()};vkd3d_shader_dxbc_desc desc{};
    if(vkd3d_shader_parse_dxbc(&input,0,&desc,nullptr)<0)throw std::invalid_argument("DXBC 容器不合法");
    vkd3d_shader_code output{};
    try{
        std::vector<vkd3d_shader_dxbc_section_desc> sections;for(std::size_t i=0;i<desc.section_count;++i)if(keep(desc.sections[i].tag))sections.push_back(desc.sections[i]);
        if(append_tag)sections.push_back({*append_tag,{append_data.data(),append_data.size()}});
        if(vkd3d_shader_serialize_dxbc(sections.size(),sections.data(),&output,nullptr)<0)throw std::invalid_argument("DXBC 無法重新序列化");
        const auto* data=static_cast<const std::uint8_t*>(output.code);std::vector<std::uint8_t> result(data,data+output.size);
        vkd3d_shader_free_shader_code(&output);vkd3d_shader_free_dxbc(&desc);return result;
    }catch(...){vkd3d_shader_free_shader_code(&output);vkd3d_shader_free_dxbc(&desc);throw;}
}
std::uint32_t graphics_format_bytes(std::uint32_t f){
    switch(f){
    case 1:case 2:case 3:case 4:return 16;
    case 5:case 6:case 7:case 8:return 12;
    case 9:case 10:case 11:case 12:case 13:case 14:case 15:case 16:case 17:case 18:case 19:case 20:case 21:case 22:return 8;
    case 23:case 24:case 25:case 26:case 27:case 28:case 29:case 30:case 31:case 32:case 33:case 34:case 35:case 36:case 37:case 38:case 39:case 40:case 41:case 42:case 43:case 44:case 45:case 46:case 47:case 67:case 87:case 88:case 90:case 91:case 92:case 93:return 4;
    case 48:case 49:case 50:case 51:case 52:case 53:case 54:case 55:case 56:case 57:case 58:case 59:case 85:case 86:case 115:return 2;
    case 60:case 61:case 62:case 63:case 64:case 65:return 1;
    default:throw std::invalid_argument("尚未映射的 DXGI 資源格式："+std::to_string(f));
    }
}
std::uint32_t graphics_format_bc_family(std::uint32_t f) noexcept {
    if(f>=70 && f<=84)return 70+(f-70)/3*3;
    if(f>=94 && f<=99)return 94+(f-94)/3*3;
    return 0;
}
std::array<std::uint32_t,2> graphics_format_pitch(std::uint32_t f,std::uint32_t width,std::uint32_t height){
    if(const auto family=graphics_format_bc_family(f))return {((width+3)/4)*(family==70 || family==79?8U:16U),(height+3)/4};
    return {width*graphics_format_bytes(f),height};
}
}
