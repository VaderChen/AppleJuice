#pragma once

#include "image_file_metadata.hpp"
#include "x64arm/unicode.hpp"
#include <libxml/parser.h>
#include <map>
#include <set>

namespace x64arm::activation {
constexpr std::size_t max_manifest=1024*1024;
constexpr std::u16string_view settings_namespace=u"http://schemas.microsoft.com/SMI/2005/WindowsSettings";
constexpr std::uint32_t data_magic=0x78746341; // ACTCTX_DATA
constexpr std::uint32_t string_magic=0x64487353;
constexpr unsigned dll_section=2,settings_section=10;

inline std::u16string fold(std::u16string value) {
    for(auto& c:value)if(c>=u'A' && c<=u'Z')c+=u'a'-u'A';
    return value;
}

inline std::u16string directory(std::u16string_view path) {
    const auto separator=path.find_last_of(u"\\/");
    return separator==path.npos?std::u16string{}:std::u16string(path.substr(0,separator+1));
}

inline std::u16string append_path(std::u16string directory,std::u16string_view leaf) {
    if(!directory.empty() && directory.back()!=u'\\' && directory.back()!=u'/')directory+=u'\\';
    directory+=leaf;
    return directory;
}

inline bool safe_relative(std::u16string_view path) {
    if(path.empty() || path.find(u':')!=path.npos)return false;
    while(!path.empty()){
        const auto separator=path.find_first_of(u"\\/");
        const auto component=path.substr(0,separator);
        if(component.empty() || component.back()==u'.' || component.back()==u' ' ||
           component.find_first_of(u"<>|\"?*")!=component.npos)return false;
        if(separator==path.npos)return true;
        path.remove_prefix(separator+1);
    }
    return false;
}

struct Identity {
    std::u16string name,version,architecture,token,language,type;
    auto operator<=>(const Identity&) const=default;
};
struct Dependency {Identity identity;bool optional{};};
struct Manifest {
    std::optional<Identity> identity;
    std::vector<Dependency> dependencies;
    std::vector<std::u16string> files;
    std::map<std::pair<std::u16string,std::u16string>,std::u16string> settings;
};
using XmlString=std::unique_ptr<xmlChar,decltype(xmlFree)>;

inline std::u16string attribute(xmlNodePtr node,const char* name) {
    const XmlString text(xmlGetNoNsProp(node,BAD_CAST name),xmlFree);
    return text?utf8_to_utf16(reinterpret_cast<const char*>(text.get())):std::u16string{};
}

inline bool element(xmlNodePtr node,const char* name,const char* ns="urn:schemas-microsoft-com:asm.v1") {
    return node && node->type==XML_ELEMENT_NODE && node->ns &&
           xmlStrEqual(node->ns->href,BAD_CAST ns) && xmlStrEqual(node->name,BAD_CAST name);
}

inline Identity read_identity(xmlNodePtr node) {
    Identity value{fold(attribute(node,"name")),attribute(node,"version"),fold(attribute(node,"processorArchitecture")),
        fold(attribute(node,"publicKeyToken")),fold(attribute(node,"language")),fold(attribute(node,"type"))};
    if(!safe_relative(value.name) || value.name.find_first_of(u"\\/")!=value.name.npos || value.version.empty())
        throw SecurityDescriptorError{14001};
    return value;
}

inline Manifest parse(std::span<const std::uint8_t> bytes) {
    if(bytes.empty() || bytes.size()>max_manifest)throw SecurityDescriptorError{14001};
    // 只解譯清單的宣告。DTD、外部實體與網路讀取均不屬客體檔案系統。
    const std::unique_ptr<xmlDoc,decltype(&xmlFreeDoc)> doc(
        xmlReadMemory(reinterpret_cast<const char*>(bytes.data()),static_cast<int>(bytes.size()),nullptr,nullptr,
                      XML_PARSE_NONET|XML_PARSE_NOERROR|XML_PARSE_NOWARNING),&xmlFreeDoc);
    if(!doc || doc->intSubset || doc->extSubset)throw SecurityDescriptorError{14001};
    const auto root=xmlDocGetRootElement(doc.get());
    if(!element(root,"assembly") || attribute(root,"manifestVersion")!=u"1.0")throw SecurityDescriptorError{14001};
    Manifest result;
    for(auto node=root->children;node;node=node->next){
        if(element(node,"assemblyIdentity")){
            if(result.identity)throw SecurityDescriptorError{14001};
            result.identity=read_identity(node);
        }else if(element(node,"dependency")){
            const bool optional=fold(attribute(node,"optional"))==u"yes";
            for(auto assembly=node->children;assembly;assembly=assembly->next)if(element(assembly,"dependentAssembly")){
                auto identity=assembly->children;
                while(identity && !element(identity,"assemblyIdentity"))identity=identity->next;
                if(!identity)throw SecurityDescriptorError{14001};
                result.dependencies.push_back({read_identity(identity),optional});
            }
        }else if(element(node,"file")){
            auto name=attribute(node,"name");
            if(!safe_relative(name))throw SecurityDescriptorError{14001};
            std::replace(name.begin(),name.end(),u'/',u'\\');
            result.files.push_back(std::move(name));
        }else if(element(node,"application","urn:schemas-microsoft-com:asm.v3")){
            for(auto group=node->children;group;group=group->next)
                if(element(group,"windowsSettings","urn:schemas-microsoft-com:asm.v3"))
                    for(auto entry=group->children;entry;entry=entry->next)if(entry->type==XML_ELEMENT_NODE && entry->ns){
                        auto ns=utf8_to_utf16(reinterpret_cast<const char*>(entry->ns->href));
                        auto name=utf8_to_utf16(reinterpret_cast<const char*>(entry->name));
                        const XmlString contents(xmlNodeGetContent(entry),xmlFree);
                        if(contents)result.settings.emplace(std::pair{std::move(ns),std::move(name)},
                            utf8_to_utf16(reinterpret_cast<const char*>(contents.get())));
                    }
        }
    }
    return result;
}

struct Redirect { std::u16string path;std::uint32_t assembly; };
struct ResolvedManifest {
    std::map<std::u16string,Redirect,std::less<>> dlls;
    std::map<std::pair<std::u16string,std::u16string>,std::u16string> settings;
};

inline std::vector<std::uint8_t> read_manifest(ReadOnlyFiles& files,std::u16string_view path,
                                              std::optional<std::uint16_t> resource={},unsigned language=0) {
    const auto source=files.open_reader(utf16_to_utf8(path));
    if(source.error)throw SecurityDescriptorError{source.error};
    image_file::Reader reader(*source.file);
    if(resource){
        image_file::PeMetadataView image(reader,image_file::PeMetadataView<image_file::Reader>::Use::DataFile);
        auto data=image.resource(24,*resource,max_manifest,static_cast<std::uint16_t>(language));
        if(!data)throw SecurityDescriptorError{1814};
        reader.finish();
        return std::move(*data);
    }
    if(!reader.size() || reader.size()>max_manifest)throw SecurityDescriptorError{14001};
    std::vector<std::uint8_t> data(static_cast<std::size_t>(reader.size()));
    reader.read(0,data);
    reader.finish();
    return data;
}

inline bool matches(const Identity& request,const Identity& candidate,std::u16string_view architecture) {
    const auto optional_match=[](std::u16string_view field,std::u16string_view result){
        return field.empty() || field==u"*" || field==result;
    };
    return request.name==candidate.name && request.version==candidate.version &&
           optional_match(request.token,candidate.token) && optional_match(request.language,candidate.language) &&
           optional_match(request.type,candidate.type) && optional_match(request.architecture,architecture) &&
           optional_match(candidate.architecture,architecture);
}

inline ResolvedManifest resolve(ReadOnlyFiles& files,const Manifest& root,std::u16string_view source_directory,
                                std::u16string_view assembly_directory,bool x86) {
    struct SystemAssembly {std::u16string_view name,version,filename,provider;};
    constexpr SystemAssembly builtins[]{
        {u"microsoft.windows.common-controls",u"6.0.0.0",u"comctl32.dll",u"comctl32_v6.dll"},
        {u"microsoft.windows.gdiplus",u"1.0.0.0",u"gdiplus.dll",u"gdiplus.dll"},
        {u"microsoft.windows.gdiplus",u"1.1.0.0",u"gdiplus.dll",u"gdiplus.dll"},
    };
    const std::u16string_view architecture=x86?u"x86":u"amd64";
    ResolvedManifest resolved;
    std::map<Identity,std::uint32_t> assemblies;
    std::uint32_t next=2; // 0 是空項目，1 是根組件。
    const auto visit=[&](auto&& self,const Manifest& manifest,std::u16string_view folder,std::uint32_t index,unsigned depth)->void{
        if(depth>=32 || next>256)throw SecurityDescriptorError{14001};
        for(const auto& file:manifest.files){
            const auto leaf=file.substr(file.find_last_of(u'\\')+1);
            resolved.dlls.try_emplace(fold(leaf),Redirect{append_path(std::u16string(folder),file),index});
        }
        resolved.settings.insert(manifest.settings.begin(),manifest.settings.end());
        for(const auto& dep:manifest.dependencies){
            const auto& id=dep.identity;
            if(assemblies.contains(id))continue;
            const auto found=std::find_if(std::begin(builtins),std::end(builtins),[&](const auto& system){
                const Identity builtin{std::u16string(system.name),std::u16string(system.version),std::u16string(architecture),
                    u"6595b64144ccf1df",u"*",u"win32"};
                return id.token==builtin.token && matches(id,builtin,architecture);
            });
            if(found!=std::end(builtins)){
                const auto assembly=next++;
                assemblies.emplace(id,assembly);
                resolved.dlls.try_emplace(std::u16string(found->filename),Redirect{append_path(u"C:\\Windows\\System32",found->provider),assembly});
                continue;
            }
            const auto base=std::u16string(assembly_directory.empty()?folder:assembly_directory);
            const auto subfolder=append_path(base,id.name);
            bool loaded=false;
            for(const auto& directory:{base,subfolder}){
                try{
                    const auto bytes=read_manifest(files,append_path(directory,id.name+u".manifest"));
                    const auto child=parse(bytes);
                    if(!child.identity || !matches(id,*child.identity,architecture))throw SecurityDescriptorError{14001};
                    const auto assembly=next++;
                    assemblies.emplace(id,assembly);
                    self(self,child,directory,assembly,depth+1);
                    loaded=true;
                    break;
                }catch(const SecurityDescriptorError& error){
                    if(error.code!=2 && error.code!=3)throw;
                }
            }
            if(!loaded && !dep.optional)throw SecurityDescriptorError{14003};
        }
    };
    if(root.identity)assemblies.emplace(*root.identity,1);
    visit(visit,root,source_directory,1,0);
    return resolved;
}

struct StringSection {
    std::vector<std::uint8_t> bytes;
    explicit StringSection(std::size_t elements):bytes(44+elements*24){
        set(0,string_magic);set(4,44);set(8,1);set(12,1);set(16,1);set(20,static_cast<std::uint32_t>(elements));set(24,44);
    }
    void set(std::size_t offset,std::uint32_t value){
        for(unsigned i=0;i<4;++i)bytes[offset+i]=static_cast<std::uint8_t>(value>>(i*8));
    }
    std::uint32_t reserve(std::size_t size) {
        const auto offset=static_cast<std::uint32_t>(bytes.size());
        if(size>max_manifest || bytes.size()>8*max_manifest-size)throw SecurityDescriptorError{14001};
        bytes.resize(bytes.size()+((size+3)&~std::size_t{3}));
        return offset;
    }
    std::uint32_t text(std::u16string_view value) {
        const auto at=reserve((value.size()+1)*2);
        for(std::size_t i=0;i<value.size();++i){
            bytes[at+i*2]=static_cast<std::uint8_t>(value[i]);
            bytes[at+i*2+1]=static_cast<std::uint8_t>(value[i]>>8);
        }
        return at;
    }
    void entry(unsigned index,std::u16string_view key,unsigned offset,std::size_t size,unsigned assembly){
        const auto at=44+index*24;
        const auto key_at=text(key);
        set(at+4,key_at);set(at+8,static_cast<std::uint32_t>(key.size()*2));set(at+12,offset);
        set(at+16,static_cast<std::uint32_t>(size));set(at+20,assembly);
    }
};

inline std::vector<std::uint8_t> encode(const ResolvedManifest& manifest) {
    StringSection dlls(manifest.dlls.size()),settings(manifest.settings.size());
    unsigned index=0;
    for(const auto& [name,redirect]:manifest.dlls){
        const auto at=dlls.reserve(28);
        const auto path=dlls.text(redirect.path);
        const auto length=static_cast<std::uint32_t>(redirect.path.size()*2);
        dlls.set(at,20);dlls.set(at+4,1);dlls.set(at+8,length);dlls.set(at+12,1);dlls.set(at+16,at+20);
        dlls.set(at+20,length);dlls.set(at+24,path);
        dlls.entry(index++,name,at,28,redirect.assembly);
    }
    index=0;
    for(const auto& [key,value]:manifest.settings){
        const auto at=settings.reserve(32);
        const std::u16string_view strings[]{key.first,key.second,value};
        settings.set(at,32);
        for(unsigned i=0;i<3;++i){
            const auto text=settings.text(strings[i]);
            settings.set(at+8+i*8,static_cast<std::uint32_t>(strings[i].size()*2));settings.set(at+12+i*8,text-at);
        }
        settings.entry(index++,key.second,at,settings.bytes.size()-at,1);
    }
    const auto count=static_cast<unsigned>(!manifest.dlls.empty())+static_cast<unsigned>(!manifest.settings.empty());
    std::vector<std::uint8_t> bytes(48+count*16);
    const auto set=[&](unsigned offset,std::size_t value){
        for(unsigned i=0;i<4;++i)bytes[offset+i]=static_cast<std::uint8_t>(value>>(i*8));
    };
    set(0,data_magic);set(4,32);set(8,1);set(16,32);
    set(32,16);set(36,count);set(40,48);
    unsigned toc=48;
    const auto append=[&](unsigned id,const StringSection& section){
        set(toc,id);set(toc+4,bytes.size());set(toc+8,section.bytes.size());set(toc+12,1);
        bytes.insert(bytes.end(),section.bytes.begin(),section.bytes.end());
        toc+=16;
    };
    if(!manifest.dlls.empty())append(dll_section,dlls);
    if(!manifest.settings.empty())append(settings_section,settings);
    set(12,bytes.size());
    return bytes;
}
}
