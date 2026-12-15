#include "windows_esent_data.hpp"
#include <bit>

// 資料定義與資訊查詢的同步入口：建立／刪除／更名資料表、欄位與索引，欄位預設值，
// 資料表／索引／物件／欄位資訊（清單以暫存資料表回傳），暫存資料表與回呼登錄。
// DDL 與資料列共用交易：交易外以隱含交易立即提交，交易內由 Undo 紀錄回復。
namespace x64arm {
namespace {
namespace es=esent::store;
using ese_api::require;
using Cursor=EsentState::Cursor;

bool same(std::string_view a,std::string_view b){return !es::Folded{}(a,b) && !es::Folded{}(b,a);}
std::uint32_t key_most_limit(std::uint32_t page){return page<=2048?500U:page<=4096?1000U:2000U;}
std::uint32_t le32(std::span<const std::uint8_t> b,std::size_t at){return std::uint32_t{b[at]}|(std::uint32_t{b[at+1]}<<8)|(std::uint32_t{b[at+2]}<<16)|(std::uint32_t{b[at+3]}<<24);}
std::uint16_t le16(std::span<const std::uint8_t> b,std::size_t at){return static_cast<std::uint16_t>(b[at]|(b[at+1]<<8));}
void put32(esent::Binary& b,std::size_t at,std::uint64_t v,unsigned width=4){for(unsigned i=0;i<width;++i)b[at+i]=static_cast<std::uint8_t>(v>>(8*i));}

// 欄位類別與 columnid 範圍：固定 1～127、可變 128～255、tagged 256～65535（長值與多值一律為 tagged）。
std::uint32_t next_column_id(const es::TableDef& t,bool fixed,bool tagged){
    const std::uint32_t low=fixed?1U:tagged?256U:128U,high=fixed?127U:tagged?65535U:255U;
    std::uint32_t id=low;for(const auto& [cid,c]:t.columns)if(cid>=low && cid<=high)id=std::max(id,cid+1);
    require(id<=high,-1040);return id;   // JET_errTooManyColumns
}
struct ColumnSpec {std::string name;std::uint32_t type{},maximum{},grbit{};std::uint16_t codepage{};std::optional<esent::Binary> default_value;std::string callback;esent::Binary callback_data;};
es::ColumnDef define_column(const es::TableDef& t,ColumnSpec spec,bool temporary){
    require(!t.column(spec.name),-1508);   // JET_errColumnDuplicate
    require(spec.type>=1 && spec.type<es::coltyp_max && spec.type!=es::coltyp_slv,-1511);
    const auto g=spec.grbit;
    require(!(g&~0xAFCFFU),-900);require(temporary || !(g&(es::column_ttkey|es::column_ttdescending)),-900);   // 0x1～0x80、MultiValued～UserDefinedDefault（0x400～0x8000）、DeleteOnZero、Compressed
    const bool lv=es::long_type(spec.type),text=es::text_type(spec.type),fixed_type=es::fixed_size(spec.type)!=0;
    const bool tagged=lv || (g&(es::column_tagged|es::column_multivalued|es::column_user_default));
    require(!(g&es::column_multivalued) || tagged,-1509);
    require(!(tagged && (g&es::column_fixed)),-900);
    require(!(tagged && (g&es::column_not_null)) || lv,-1514);   // JET_errTaggedNotNULL
    const bool fixed=!tagged && (fixed_type || (g&es::column_fixed));
    es::ColumnDef c;c.name=std::move(spec.name);c.type=spec.type;c.flags=g&~es::column_updatable;
    c.flags=(c.flags&~(es::column_fixed|es::column_tagged))|(fixed?es::column_fixed:0U)|(tagged?es::column_tagged:0U);
    if(fixed_type)c.maximum=es::fixed_size(spec.type);
    else if(lv)c.maximum=spec.maximum;
    else{c.maximum=spec.maximum?spec.maximum:255U;require(c.maximum<=255 || tagged,-1506);}
    if(text){c.codepage=spec.codepage?spec.codepage:1252U;require(c.codepage==1200 || c.codepage==1252,-1063);}   // JET_errInvalidCodePage
    if(g&(es::column_autoincrement|es::column_version)){
        require(!tagged,-1511);
        if(g&es::column_version)require(spec.type==es::coltyp_long,-1511);
        else require(spec.type==es::coltyp_long || spec.type==es::coltyp_currency || spec.type==es::coltyp_longlong,-1511);
        require(!((g&es::column_autoincrement) && (g&es::column_version)),-900);
        for(const auto& [id,other]:t.columns)require(!(other.flags&g&(es::column_autoincrement|es::column_version)),-1510);   // JET_errColumnRedundant
    }
    if(g&(es::column_escrow|es::column_delete_on_zero|es::column_finalize)){
        require(fixed && (spec.type==es::coltyp_long || spec.type==es::coltyp_longlong),-1511);require(g&es::column_escrow,-900);
        require(spec.default_value.has_value(),-1003);   // 逃逸更新欄位必須有預設值
    }
    if(g&es::column_user_default){c.callback=std::move(spec.callback);c.callback_data=std::move(spec.callback_data);require(!c.callback.empty(),-1003);}
    else if(spec.default_value){
        auto& v=*spec.default_value;
        if(fixed_type)require(v.size()==c.maximum,-1047);
        else if(fixed){require(v.size()<=c.maximum,-1047);ese_api::pad_fixed(v,c);}
        else require(!c.maximum || v.size()<=c.maximum,-1524);   // JET_errDefaultValueTooBig
        require(v.size()<=255 || lv,-1524);
        c.default_value=std::move(v);
    }
    c.id=next_column_id(t,fixed,tagged);
    return c;
}
// JET_COLUMNDEF：cbStruct 0、columnid 4、coltyp 8、wCountry 12、langid 14、cp 16、wCollate 18、cbMax 20、grbit 24
ColumnSpec column_def(const GuestMemory& memory,std::uint64_t at){
    esent::Binary b(28);memory.read(GuestAddress{at},b);ColumnSpec s;
    s.type=le32(b,8);s.codepage=le16(b,16);s.maximum=le32(b,20);s.grbit=le32(b,24);return s;
}

struct Key {std::vector<es::Segment> segments;};
// "+col\0-col\0\0"：前綴 + 遞增、- 遞減；cbKey 含結尾的兩個 NUL。
Key parse_key(const es::TableDef& t,const GuestMemory& memory,std::uint64_t address,std::uint32_t size,bool wide){
    require(address && size>=(wide?6U:3U) && size<=65536,-1406);esent::Binary raw(size);memory.read(GuestAddress{address},raw);
    std::vector<std::u16string> parts;std::u16string current;
    if(wide){require(size%2==0,-1406);for(std::size_t i=0;i+1<raw.size();i+=2){const char16_t ch=static_cast<char16_t>(raw[i]|(raw[i+1]<<8));if(!ch){if(current.empty())break;parts.push_back(std::move(current));current.clear();}else current.push_back(ch);}}
    else{std::string narrow;for(const auto byte:raw){if(!byte){if(narrow.empty())break;parts.push_back(ansi_to_utf16(narrow));narrow.clear();}else narrow.push_back(static_cast<char>(byte));}}
    require(!parts.empty() && parts.size()<=16,-1406);   // JET_ccolKeyMost
    Key key;
    for(auto& part:parts){
        bool descending=false;
        if(part.front()==u'+' || part.front()==u'-'){descending=part.front()==u'-';part.erase(part.begin());}
        const auto* c=t.column(ese_api::catalog_name(part));require(c!=nullptr,-1507);
        for(const auto& s:key.segments)require(s.column!=c->id,-1406);
        key.segments.push_back({c->id,descending});
    }
    return key;
}

std::uint64_t visible_rows(EsentState& b,const es::Table& t,std::uint64_t sid){
    const auto v=ese_api::view_of(b,sid);std::uint64_t n=0;for(const auto& [k,row]:t.rows)if(es::visible(row,v))++n;return n;
}
// 估計的頁數（目錄配置與資料量）；寫回後才有確切的配置。
std::uint32_t estimated_pages(const es::Table& t,std::uint32_t page_size){
    std::uint64_t bytes=0;for(const auto& [k,row]:t.rows)if(!row.history.empty() && row.history.back().record)
        for(const auto& [id,values]:*row.history.back().record)for(const auto& v:values)bytes+=v.size()+4;
    const auto data=static_cast<std::uint32_t>(std::min<std::uint64_t>(bytes/(page_size*3/4)+1,UINT32_MAX));
    return std::max(t.def.pages,data)+static_cast<std::uint32_t>(t.def.indexes.size());
}

// 新索引：核對定義並以每一列的最新版本建立一次（唯一性、NULL 規則與截斷）。不只看呼叫端的快照：快照之後才提交的列、
// 以及其他工作階段未提交的列也算在內（其他工作階段持有列鎖時，主索引為非空表、唯一索引為寫入衝突）。
void check_index(EsentState& b,const es::Table& t,const es::IndexDef& x,std::uint64_t sid){
    (void)b;
    const auto latest=[&](const es::Row& row)->const es::Record*{
        if(!row.pending.empty() && row.owner==sid)return row.pending.back().record?&*row.pending.back().record:nullptr;
        return !row.history.empty() && row.history.back().record?&*row.history.back().record:nullptr;
    };
    const auto foreign=[&](const es::Row& row){return !row.pending.empty() && row.owner && row.owner!=sid;};
    if(x.primary()){
        require(!t.def.primary(),-1402);
        for(const auto& [bookmark,row]:t.rows)require(!latest(row) && !foreign(row),-1308);   // JET_errTableNotEmpty
    }
    if(x.tuples){
        require(!x.primary(),-1430);require(!x.unique(),-1432);require(x.segments.size()==1,-1431);   // JET_errIndexTuplesSecondaryIndexOnly／NonUniqueOnly
        const auto& c=ese_api::column_of(t.def,x.segments[0].column);require(es::text_type(c.type) || c.type==es::coltyp_binary || c.type==es::coltyp_long_binary,-1433);
        require(!x.var_seg_mac,-1434);const auto& l=*x.tuples;require(l[0]>=2 && l[1]>=l[0] && l[3]>=1,-1435);
    }
    std::set<esent::Binary> seen;
    for(const auto& [bookmark,row]:t.rows){
        if(x.unique())require(!foreign(row),-1102);   // JET_errWriteConflict：其他工作階段未提交的列無法判斷唯一性
        const auto* r=latest(row);if(!r)continue;
        for(auto& key:es::index_keys(t.def,x,*r,ese_api::sort_key()))if(x.unique())require(seen.insert(std::move(key)).second,-1605);
    }
}
// JET_INDEXCREATE／JetCreateIndex 共用的定義
struct IndexSpec {std::string name;std::uint64_t key{};std::uint32_t key_size{},grbit{},density{},lcid{},map_flags{},var_seg_mac{},key_most{};
    std::optional<std::array<std::uint32_t,5>> tuples;std::vector<std::pair<std::string,std::uint32_t>> conditions;};
es::IndexDef define_index(EsentState& b,es::Store& s,const es::Table& t,const IndexSpec& spec,const GuestMemory& memory,bool wide,std::uint64_t sid,std::uint64_t instance){
    require(!t.def.index(spec.name),-1403);   // JET_errIndexDuplicate
    require(!(spec.grbit&~0x7ffefU),-900);
    es::IndexDef x;x.name=spec.name;x.flags=spec.grbit;
    x.segments=parse_key(t.def,memory,spec.key,spec.key_size,wide).segments;
    const auto& p72=b.instance(instance).parameters.at(72);
    x.lcid=spec.lcid?spec.lcid:static_cast<std::uint32_t>(p72.number);x.map_flags=spec.map_flags?spec.map_flags:p72.mapping_flags;
    require(windows_resolved_locale_id(x.lcid).has_value(),-1619);   // JET_errLanguageNotSupported
    x.density=spec.density?spec.density:80U;require(x.density>=20 && x.density<=100,-1307);
    x.var_seg_mac=spec.var_seg_mac;x.tuples=spec.tuples;
    const auto limit=key_most_limit(s.page_size);
    x.key_most=(spec.grbit&es::index_key_most)?spec.key_most:255U;require(x.key_most>=255 && x.key_most<=limit,-1003);
    if(x.var_seg_mac)require(x.var_seg_mac<=x.key_most,-1003);
    for(const auto& [name,grbit]:spec.conditions){
        require(grbit==1 || grbit==2,-900);const auto* c=t.def.column(name);require(c!=nullptr,-1507);
        x.conditions.push_back({c->id,grbit==1});
    }
    if(x.primary()){require(!x.tuples,-1430);x.flags|=es::index_unique;require(x.conditions.empty(),-1406);x.object=t.def.object;}
    else x.object=s.next_object++;
    if(x.flags&es::index_cross_product)require(!x.primary(),-1406);
    check_index(b,t,x,sid);
    return x;
}

// 清單暫存資料表的欄位（text 以 A／W 決定字碼頁）
struct ListBuilder {
    es::TableDef def;bool wide{};std::uint32_t next_fixed{1},next_var{128},next_tagged{256};
    std::uint32_t add(std::string name,std::uint32_t type){
        es::ColumnDef c;c.name=std::move(name);c.type=type;
        const bool text=es::text_type(type),lv=es::long_type(type);
        if(lv || text){c.id=lv?next_tagged++:next_tagged++;c.flags=es::column_tagged;c.codepage=text?(wide?1200U:1252U):0U;}
        else{c.id=next_fixed++;c.flags=es::column_fixed;c.maximum=es::fixed_size(type);}
        def.columns.emplace(c.id,c);return c.id;
    }
};
esent::Binary text_value(std::string_view name,bool wide){
    const auto u=ese_api::display_name(name);
    if(wide){auto bytes=utf16_bytes(u);bytes.resize(u.size()*2);return bytes;}   // 欄位值不含結尾 NUL
    const auto a=utf16_to_ansi(u);return esent::Binary(a.begin(),a.end());
}
esent::Binary long_value(std::uint64_t v,unsigned width=4){return ese_api::le_bytes(v,width);}
}

std::optional<std::uint32_t> WindowsServices::invoke_esent_schema(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const WindowsCall args(state,memory,service);const auto name=service.symbol;const bool wide=name.ends_with('W');const auto saved=last_error_;const std::uint8_t bits=x86_?32:64;
    const unsigned ptr=x86_?4U:8U;
    const auto d=[&](unsigned i){return static_cast<std::uint32_t>(args(i));};
    const auto raw_text=[&](std::uint64_t address){return ese_api::input(memory,address,wide);};
    const auto text=[&](unsigned i){return ese_api::catalog_name(raw_text(args(i)));};
    const auto done=[&](std::int32_t result){last_error_=saved;args.return_to(state,static_cast<std::uint32_t>(result));return std::optional<std::uint32_t>{};};
    const auto load_ptr=[&](std::uint64_t at){return memory.load(GuestAddress{at},bits);};
    const auto load32=[&](std::uint64_t at){return static_cast<std::uint32_t>(memory.load(GuestAddress{at},32));};
    auto& bridge=esent_bridge();const auto sid=args(0);auto& session=bridge.session(sid);
    const auto level=[&]{return ese_api::write_level(bridge,sid);};
    const auto writable_db=[&](std::uint32_t dbid){
        (void)bridge.document(sid,dbid);require(!(session.databases.at(dbid).flags&1),-1008);require(!session.readonly_transaction,-1110);
        return &ese_api::store_of(bridge,dbid);
    };
    const auto ddl_table=[&](Cursor& c)->es::Table&{
        require(!c.temporary,-1702);if(c.database)(void)writable_db(c.database);
        auto& t=ese_api::table_of(bridge,c);require(!(t.def.flags&es::object_fixed_ddl) || (c.flags&0x10),-1323);   // JET_errFixedDDL（除非以 JET_bitTablePermitDDL 開啟）
        require(!ese_api::foreign_ddl(ese_api::store_of(bridge,c.database),t.def.name,sid),-1302);   // 其他工作階段有未提交的 DDL
        return t;
    };
    const auto in_use=[&](std::uint32_t dbid,const std::string& table){
        for(const auto& [id,c]:bridge.cursors)if(c.database==dbid && !c.temporary && c.table==table)return true;return false;
    };
    // ---------------- 資料表 ----------------
    // 建立者的游標：JET_bitTableDenyRead（獨占）｜Updatable；建立前先核對游標上限，建立後一定開得了。
    const auto creator_cursor=[&](std::uint32_t dbid,const std::string& table){
        EsentState::Cursor c;c.instance=session.instance;c.session=sid;c.database=dbid;c.table=table;c.flags=2|8;c.opened_level=session.transaction_level;return c;
    };
    const auto create_table=[&](std::uint32_t dbid,es::TableDef def)->std::string{
        auto& s=*writable_db(dbid);require(!es::find_table(s,def.name),-1303);   // JET_errTableDuplicate
        require(!ese_api::foreign_ddl(s,def.name,sid),-1302);   // 其他工作階段未提交的刪除或更名：回復時會還原同名資料表
        bridge.check_cursor(creator_cursor(dbid,def.name));
        def.object=s.next_object++;if(const auto* p=def.primary()){for(auto& x:def.indexes)if(x.primary())x.object=def.object;(void)p;}
        auto table_name=def.name;
        ese_api::implicit(bridge,sid,s,[&]{
            (void)es::save_undo(s,sid,level(),table_name,false);
            es::Table t;t.def=std::move(def);es::schema_changed(t);s.tables.emplace(table_name,std::move(t));
        });
        return table_name;
    };
    const auto open_created=[&](std::uint32_t dbid,const std::string& table,std::uint64_t out){
        const auto id=bridge.add_cursor(creator_cursor(dbid,table));memory.store(GuestAddress{out},bits,id);
    };
    if(name.starts_with("JetCreateTableColumnIndex")){
        // JET_TABLECREATE(2)：欄位、索引、樣板與（版本 2）持久回呼一次建立；建立後的資料表以獨占方式開啟。
        const bool v2=name.starts_with("JetCreateTableColumnIndex2");const auto dbid=d(1);const auto tc=args(2);require(tc!=0);
        const unsigned size=x86_?(v2?56U:48U):(v2?96U:80U);require(load32(tc)==size,-1003);
        const auto at=[&](unsigned x32,unsigned x64){return tc+(x86_?x32:x64);};
        const auto table_name=ese_api::valid_name(raw_text(load_ptr(at(4,8))));const auto template_address=load_ptr(at(8,16));
        const auto pages=load32(at(12,24)),density=load32(at(16,28));const auto columns=load_ptr(at(20,32));const auto column_count=load32(at(24,40));
        const auto indexes=load_ptr(at(28,48));const auto index_count=load32(at(32,56));
        const auto grbit=load32(v2?at(44,76):at(36,60));const auto tableid_out=v2?at(48,80):at(40,64),created_out=v2?at(52,88):at(44,72);
        require(!(grbit&~7U),-900);require(!(grbit&2) || (grbit&1),-900);   // 樣板資料表必須 FixedDDL
        require(density==0 || (density>=20 && density<=100),-1307);require(column_count<=65536 && index_count<=64);require(!column_count || columns);require(!index_count || indexes);
        ese_api::writable(memory,tableid_out,bits/8);ese_api::writable(memory,created_out,4);
        es::TableDef def;def.name=table_name;def.pages=std::max(pages,1U);def.density=density?density:80U;
        def.flags=(grbit&1?es::object_fixed_ddl:0U)|(grbit&2?es::object_template:0U)|(grbit&4?es::object_no_fixed_var_in_derived:0U);
        if(v2){
            const auto callback=load_ptr(at(36,64));const auto types=load32(at(40,72));
            if(callback){def.callback=utf16_to_utf8(raw_text(callback));def.callback_types=types;require(types && !(types&~0x7ffU),-1003);}
        }
        auto& s=*writable_db(dbid);
        if(template_address){
            const auto template_name=ese_api::catalog_name(raw_text(template_address));const auto* base=es::find_table(s,template_name);require(base!=nullptr,-1305);
            require(base->def.flags&es::object_template,-1326);   // JET_errDDLNotInheritable
            def.template_name=base->def.name;def.flags|=es::object_derived;
            for(auto [id,c]:base->def.columns){c.inherited=true;def.columns.emplace(id,std::move(c));}
            for(auto x:base->def.indexes){x.inherited=true;def.indexes.push_back(std::move(x));}
        }
        std::uint32_t created=1;
        // JET_COLUMNCREATE：x86 40、x64 56 位元組；columnid 與 err 寫回
        const unsigned column_size=x86_?40U:56U;
        for(std::uint32_t i=0;i<column_count;++i){
            const auto c=columns+std::uint64_t{i}*column_size;const auto cat=[&](unsigned x32,unsigned x64){return c+(x86_?x32:x64);};
            require(load32(c)==column_size,-1003);
            try{
                ColumnSpec spec;spec.name=ese_api::valid_name(raw_text(load_ptr(cat(4,8))));spec.type=load32(cat(8,16));spec.maximum=load32(cat(12,20));spec.grbit=load32(cat(16,24));
                spec.codepage=static_cast<std::uint16_t>(load32(cat(28,44)));
                const auto pv=load_ptr(cat(20,32));const auto cb=load32(cat(24,40));
                if(spec.grbit&es::column_user_default){
                    // JET_USERDEFINEDDEFAULT：szCallback、pbUserData、cbUserData、szDependantColumns
                    const unsigned udd=x86_?16U:32U;require(pv && cb==udd,-1003);
                    spec.callback=utf16_to_utf8(raw_text(load_ptr(pv)));const auto data=load_ptr(pv+ptr);const auto data_size=load32(pv+2*ptr);
                    spec.callback_data=esent::Binary(data_size);if(data_size){require(data!=0);memory.read(GuestAddress{data},spec.callback_data);}
                }else if(pv && cb){esent::Binary v(cb);memory.read(GuestAddress{pv},v);spec.default_value=std::move(v);}
                if(def.flags&es::object_derived){
                    const auto* base=es::find_table(s,def.template_name);
                    require(!(base->def.flags&es::object_no_fixed_var_in_derived) || (spec.grbit&(es::column_tagged|es::column_multivalued)) || es::long_type(spec.type),-1330);
                }
                auto column=define_column(def,std::move(spec),false);
                memory.store(GuestAddress{cat(32,48)},32,def.public_id(column));memory.store(GuestAddress{cat(36,52)},32,0);
                def.columns.emplace(column.id,std::move(column));++created;
            }catch(const ese_api::Error& error){memory.store(GuestAddress{cat(36,52)},32,static_cast<std::uint32_t>(error.code));throw;}
        }
        // 先建立資料表（索引建立時核對空表）
        es::Table probe;probe.def=def;
        const unsigned index_size=x86_?48U:80U,old_index_size=x86_?44U:72U;
        const auto stride=index_count?load32(indexes):index_size;require(stride==index_size || stride==old_index_size,-1003);   // 與 JetCreateIndex2 相同：以第一個元素的 cbStruct 為間距
        std::vector<es::IndexDef> made;
        for(std::uint32_t i=0;i<index_count;++i){
            const auto x=indexes+std::uint64_t{i}*stride;const auto xat=[&](unsigned x32,unsigned x64){return x+(x86_?x32:x64);};
            const auto cb=load32(x);require(cb==stride,-1003);
            try{
                IndexSpec spec;spec.name=ese_api::valid_name(raw_text(load_ptr(xat(4,8))));spec.key=load_ptr(xat(8,16));spec.key_size=load32(xat(12,24));spec.grbit=load32(xat(16,28));spec.density=load32(xat(20,32));
                if(spec.grbit&es::index_unicode){const auto u=load_ptr(xat(24,40));require(u!=0);spec.lcid=load32(u);spec.map_flags=load32(u+4);}else spec.lcid=load32(xat(24,40));
                if(spec.grbit&es::index_tuple_limits){const auto l=load_ptr(xat(28,48));require(l!=0);std::array<std::uint32_t,5> v{};for(unsigned k=0;k<5;++k)v[k]=load32(l+4ULL*k);spec.tuples=v;}
                else{spec.var_seg_mac=load32(xat(28,48));if(spec.grbit&es::index_tuples)spec.tuples=std::array<std::uint32_t,5>{3,10,32767,1,0};}
                const auto conditions=load_ptr(xat(32,56));const auto condition_count=load32(xat(36,64));require(condition_count<=12 && (!condition_count || conditions),-1003);
                const unsigned cs=x86_?12U:24U;
                for(std::uint32_t k=0;k<condition_count;++k){const auto ca=conditions+std::uint64_t{k}*cs;require(load32(ca)==cs,-1003);
                    spec.conditions.emplace_back(ese_api::catalog_name(raw_text(load_ptr(ca+ptr))),load32(ca+2*ptr));}
                if(cb==index_size)spec.key_most=load32(xat(44,72));
                auto index=define_index(bridge,s,probe,spec,memory,wide,sid,session.instance);
                memory.store(GuestAddress{xat(40,68)},32,0);probe.def.indexes.push_back(index);made.push_back(std::move(index));++created;
            }catch(const ese_api::Error& error){memory.store(GuestAddress{xat(40,68)},32,static_cast<std::uint32_t>(error.code));throw;}
        }
        def.indexes=probe.def.indexes;
        const auto table=create_table(dbid,std::move(def));open_created(dbid,table,tableid_out);memory.store(GuestAddress{created_out},32,created);
        return done(0);
    }
    if(name.starts_with("JetCreateTable")){
        ese_api::writable(memory,args(5),bits/8);es::TableDef def;def.name=ese_api::valid_name(raw_text(args(2)));def.pages=std::max(d(3),1U);
        const auto density=d(4);require(density==0 || (density>=20 && density<=100),-1307);def.density=density?density:80U;
        const auto table=create_table(d(1),std::move(def));open_created(d(1),table,args(5));return done(0);
    }
    if(name.starts_with("JetDeleteTable")){
        auto& s=*writable_db(d(1));const auto table=text(2);auto* t=const_cast<es::Table*>(es::find_table(s,table));require(t!=nullptr,-1305);
        const auto canonical=t->def.name;require(!in_use(d(1),canonical),-1304);   // JET_errTableInUse
        require(!ese_api::foreign_ddl(s,canonical,sid),-1302);require(!ese_api::foreign_use(bridge,d(1),*t,sid),-1304);
        for(const auto& [n,other]:s.tables)require(other.def.template_name.empty() || !same(other.def.template_name,canonical),-1319);   // JET_errCannotDeleteTemplateTable
        ese_api::implicit(bridge,sid,s,[&]{
            auto node=s.tables.extract(canonical);es::Undo u;u.session=sid;u.level=level();u.name=canonical;u.previous=std::move(node.mapped());s.undo.push_back(std::move(u));
            ++s.stamp;
        });
        // 登錄的回呼與資料表 LS 以物件編號為鍵，刪除不改動（回復後仍對應；殘留的 LS 在卸離或終止時以 FreeTableLS 釋放）。
        return done(0);
    }
    if(name.starts_with("JetRenameTable")){
        auto& s=*writable_db(d(1));const auto from=text(2);const auto to=ese_api::valid_name(raw_text(args(3)));
        const auto* t=es::find_table(s,from);require(t!=nullptr,-1305);const auto canonical=t->def.name;
        require(!(t->def.flags&es::object_fixed_ddl),-1323);require(!in_use(d(1),canonical),-1304);
        require(!ese_api::foreign_ddl(s,canonical,sid) && !ese_api::foreign_ddl(s,to,sid),-1302);require(!ese_api::foreign_use(bridge,d(1),*t,sid),-1304);
        if(!es::find_table(s,to) || es::find_table(s,to)==t){
            ese_api::implicit(bridge,sid,s,[&]{
                auto node=s.tables.extract(canonical);
                es::Undo old_name;old_name.session=sid;old_name.level=level();old_name.name=canonical;old_name.previous=node.mapped();s.undo.push_back(std::move(old_name));
                es::Undo new_name;new_name.session=sid;new_name.level=level();new_name.name=to;s.undo.push_back(std::move(new_name));
                auto table=std::move(node.mapped());table.def.name=to;es::schema_changed(table);s.tables.emplace(to,std::move(table));
            });
            for(auto& [id,c]:bridge.callbacks)if(c.database==d(1) && c.table==canonical)c.table=to;   // 只是顯示用名稱；比對以物件編號
            return done(0);
        }
        return done(-1303);
    }
    if(name.starts_with("JetSetColumnDefaultValue")){
        // 已存列中沒有此欄位值者改看到新的預設值（預設值存在目錄中）。
        require(!d(6),-900);auto& s=*writable_db(d(1));auto* t=const_cast<es::Table*>(es::find_table(s,text(2)));require(t!=nullptr,-1305);
        const auto column=text(3);const auto* c=t->def.column(column);require(c!=nullptr,-1507);require(!c->inherited,-1003);
        require(!(c->flags&es::column_user_default),-1003);require(!ese_api::foreign_ddl(s,t->def.name,sid),-1302);
        std::optional<esent::Binary> value;if(d(5)){require(args(4)!=0);esent::Binary v(d(5));memory.read(GuestAddress{args(4)},v);value=std::move(v);}
        if(value){
            if(const auto fixed=es::fixed_size(c->type))require(value->size()==fixed,-1047);
            else if(c->flags&es::column_fixed){require(value->size()<=c->maximum,-1047);ese_api::pad_fixed(*value,*c);}
            else require(!c->maximum || value->size()<=c->maximum,-1524);   // 可變長度與 LV 欄位：不超過 cbMax
            require(value->size()<=255 || es::long_type(c->type),-1524);
        }else require(!(c->flags&es::column_escrow),-1003);
        const auto id=c->id;
        ese_api::implicit(bridge,sid,s,[&]{(void)es::save_undo(s,sid,level(),t->def.name,true);t->def.columns.at(id).default_value=std::move(value);es::schema_changed(*t);});
        return done(0);
    }
    if(name.starts_with("JetOpenTempTable") || name=="JetOpenTemporaryTable"){
        // JetOpenTempTable／2／3 與 JetOpenTemporaryTable：TTKey 欄位組成鍵；Unique 時以主索引去除重複，否則為依插入順序排列的次要索引。
        std::uint64_t columns{},column_ids{},tableid_out{};std::uint32_t count{},grbit{},lcid{},map_flags{},key_most{},var_seg_mac{};
        if(name=="JetOpenTemporaryTable"){
            const auto o=args(1);const unsigned size=x86_?36U:64U;require(o && load32(o)==size,-1003);const auto oat=[&](unsigned x32,unsigned x64){return o+(x86_?x32:x64);};
            columns=load_ptr(oat(4,8));count=load32(oat(8,16));const auto u=load_ptr(oat(12,24));if(u){lcid=load32(u);map_flags=load32(u+4);}
            grbit=load32(oat(16,32));column_ids=load_ptr(oat(20,40));key_most=load32(oat(24,48));var_seg_mac=load32(oat(28,52));tableid_out=oat(32,56);
        }else{
            columns=args(1);count=d(2);const bool v2=name=="JetOpenTempTable2",v3=name=="JetOpenTempTable3";
            if(v2)lcid=d(3);if(v3 && args(3)){lcid=load32(args(3));map_flags=load32(args(3)+4);}
            grbit=d((v2 || v3)?4U:3U);tableid_out=args((v2 || v3)?5U:4U);column_ids=args((v2 || v3)?6U:5U);
        }
        require(columns && column_ids && count>=1 && count<=65536,-1003);require(!(grbit&~0x1ffU),-900);
        ese_api::writable(memory,tableid_out,bits/8);ese_api::writable(memory,column_ids,4ULL*count);
        es::TableDef def;std::vector<es::Segment> key;std::vector<std::uint32_t> ids;
        for(std::uint32_t i=0;i<count;++i){
            auto spec=column_def(memory,columns+28ULL*i);spec.name="c"+std::to_string(i);
            if(es::long_type(spec.type) && (grbit&ese_api::tt_intrinsic))spec.maximum=spec.maximum?std::min(spec.maximum,1024U):1024U;
            auto c=define_column(def,std::move(spec),true);
            if(c.flags&es::column_ttkey)key.push_back({c.id,(c.flags&es::column_ttdescending)!=0});
            ids.push_back(c.id);def.columns.emplace(c.id,std::move(c));
        }
        require(key.size()<=16,-1406);
        if(key_most)require(key_most>=255 && key_most<=key_most_limit(bridge.page_size),-1003);
        if(var_seg_mac)require(var_seg_mac<=(key_most?key_most:255U),-1003);
        if(!key.empty()){
            es::IndexDef x;x.name="key";x.segments=std::move(key);x.lcid=lcid?lcid:static_cast<std::uint32_t>(bridge.instance(session.instance).parameters.at(72).number);
            x.map_flags=map_flags?map_flags:bridge.instance(session.instance).parameters.at(72).mapping_flags;
            x.key_most=key_most?key_most:255U;x.var_seg_mac=var_seg_mac;x.flags=(grbit&ese_api::tt_nulls_high)?es::index_sort_nulls_high:0U;
            if(grbit&ese_api::tt_dotnet_guid)x.flags|=es::index_dotnet_guid;
            if(grbit&ese_api::tt_unique)x.flags|=es::index_primary|es::index_unique;
            def.indexes.push_back(std::move(x));
        }
        const auto table=ese_api::add_temp_table(bridge,std::move(def));
        const auto id=ese_api::open_temp_cursor(bridge,sid,table,grbit);
        auto& c=bridge.cursors.at(id);const auto& t=bridge.temp.tables.at(table);
        if(!t.def.indexes.empty() && !t.def.indexes[0].primary())c.index="key";
        memory.store(GuestAddress{tableid_out},bits,id);for(std::uint32_t i=0;i<count;++i)memory.store(GuestAddress{column_ids+4ULL*i},32,ids[i]);
        return done(0);
    }
    if(name=="JetRegisterCallback"){
        const auto& c=bridge.cursor(sid,args(1));const auto types=d(2);require(types && !(types&~0x7ffU) && args(3) && args(5),-1003);
        ese_api::writable(memory,args(5),bits/8);
        EsentState::Callback cb;cb.session=sid;cb.function=args(3);cb.context=args(4);cb.database=c.database;cb.types=types;cb.table=c.table;
        cb.object=ese_api::table_of(bridge,c).def.object;   // 以物件編號比對：更名、刪除後回復都不需要調整
        const auto handle=bridge.handle();bridge.callbacks.emplace(handle,std::move(cb));memory.store(GuestAddress{args(5)},bits,handle);return done(0);
    }
    if(name=="JetUnregisterCallback"){
        (void)bridge.cursor(sid,args(1));const auto it=bridge.callbacks.find(args(3));require(it!=bridge.callbacks.end() && (it->second.types&d(2))==d(2),-1003);
        bridge.callbacks.erase(it);return done(0);
    }
    // ---------------- 以游標指定資料表 ----------------
    if(name.starts_with("JetAddColumn")){
        auto& c=bridge.cursor(sid,args(1));auto& t=ddl_table(c);auto& s=ese_api::store_of(bridge,c.database);
        if(args(6))ese_api::writable(memory,args(6),4);require(args(3)!=0);
        auto spec=column_def(memory,args(3));spec.name=ese_api::valid_name(raw_text(args(2)));
        if(spec.grbit&es::column_user_default){
            const unsigned udd=x86_?16U:32U;require(args(4) && d(5)==udd,-1003);
            spec.callback=utf16_to_utf8(raw_text(load_ptr(args(4))));const auto data=load_ptr(args(4)+ptr);const auto data_size=load32(args(4)+2*ptr);
            spec.callback_data=esent::Binary(data_size);if(data_size){require(data!=0);memory.read(GuestAddress{data},spec.callback_data);}
        }else if(args(4) && d(5)){esent::Binary v(d(5));memory.read(GuestAddress{args(4)},v);spec.default_value=std::move(v);}
        if(t.def.flags&es::object_derived){
            if(const auto* base=es::find_table(s,t.def.template_name))
                require(!(base->def.flags&es::object_no_fixed_var_in_derived) || (spec.grbit&(es::column_tagged|es::column_multivalued)) || es::long_type(spec.type),-1330);
        }
        auto column=define_column(t.def,std::move(spec),false);const auto id=column.id;const auto public_id=t.def.public_id(column);
        ese_api::implicit(bridge,sid,s,[&]{(void)es::save_undo(s,sid,level(),t.def.name,true);t.def.columns.emplace(id,std::move(column));es::schema_changed(t);});
        if(args(6))memory.store(GuestAddress{args(6)},32,public_id);
        return done(0);
    }
    if(name.starts_with("JetDeleteColumn")){
        const bool v2=name.starts_with("JetDeleteColumn2");const auto grbit=v2?d(3):0U;require(!(grbit&~1U),-900);
        auto& c=bridge.cursor(sid,args(1));auto& t=ddl_table(c);auto& s=ese_api::store_of(bridge,c.database);const auto column=text(2);
        const es::ColumnDef* found{};
        for(const auto& [id,col]:t.def.columns)if(same(col.name,column) && (!(grbit&1) || !col.inherited)){found=&col;break;}
        require(found!=nullptr,-1507);require(!found->inherited,-1003);
        require(!ese_api::foreign_use(bridge,c.database,t,sid),-1304);   // 以整表複本復原：其他工作階段不能同時使用這個資料表
        const auto id=found->id;
        for(const auto& x:t.def.indexes){for(const auto& seg:x.segments)require(seg.column!=id,-1505);for(const auto& cond:x.conditions)require(cond.column!=id,-1505);}   // JET_errColumnIndexed
        ese_api::implicit(bridge,sid,s,[&]{
            (void)es::save_undo(s,sid,level(),t.def.name,false);
            t.def.columns.erase(id);
            for(auto& [bookmark,row]:t.rows){for(auto& h:row.history)if(h.record)h.record->erase(id);for(auto& p:row.pending)if(p.record)p.record->erase(id);}
            for(auto& [cid,cur]:bridge.cursors)if(cur.database==c.database && cur.table==t.def.name && cur.update)cur.update->record.erase(id);
            es::schema_changed(t);
        });
        return done(0);
    }
    if(name.starts_with("JetRenameColumn")){
        require(!(d(4)&~1U),-900);auto& c=bridge.cursor(sid,args(1));auto& t=ddl_table(c);auto& s=ese_api::store_of(bridge,c.database);
        const auto* col=t.def.column(text(2));require(col!=nullptr,-1507);require(!col->inherited || (d(4)&1),-1003);
        const auto to=ese_api::valid_name(raw_text(args(3)));const auto* other=t.def.column(to);require(!other || other==col,-1508);
        const auto id=col->id;
        ese_api::implicit(bridge,sid,s,[&]{(void)es::save_undo(s,sid,level(),t.def.name,true);t.def.columns.at(id).name=to;es::schema_changed(t);});
        return done(0);
    }
    if(name.starts_with("JetCreateIndex")){
        auto& c=bridge.cursor(sid,args(1));auto& t=ddl_table(c);auto& s=ese_api::store_of(bridge,c.database);
        std::vector<std::pair<IndexSpec,std::uint64_t>> specs;   // 第二項為 JET_INDEXCREATE 的位址（寫回 err）
        if(name.starts_with("JetCreateIndex2")){
            const auto array=args(2),count=static_cast<std::uint64_t>(d(3));require(array && count>=1 && count<=64,-1003);
            const auto first=load32(array);const unsigned full=x86_?48U:80U,short_size=x86_?44U:72U;require(first==full || first==short_size,-1003);
            for(std::uint64_t i=0;i<count;++i){
                const auto x=array+i*first;const auto xat=[&](unsigned x32,unsigned x64){return x+(x86_?x32:x64);};require(load32(x)==first,-1003);
                IndexSpec spec;spec.name=ese_api::valid_name(raw_text(load_ptr(xat(4,8))));spec.key=load_ptr(xat(8,16));spec.key_size=load32(xat(12,24));spec.grbit=load32(xat(16,28));spec.density=load32(xat(20,32));
                if(spec.grbit&es::index_unicode){const auto u=load_ptr(xat(24,40));require(u!=0);spec.lcid=load32(u);spec.map_flags=load32(u+4);}else spec.lcid=load32(xat(24,40));
                if(spec.grbit&es::index_tuple_limits){const auto l=load_ptr(xat(28,48));require(l!=0);std::array<std::uint32_t,5> v{};for(unsigned k=0;k<5;++k)v[k]=load32(l+4ULL*k);spec.tuples=v;}
                else{spec.var_seg_mac=load32(xat(28,48));if(spec.grbit&es::index_tuples)spec.tuples=std::array<std::uint32_t,5>{3,10,32767,1,0};}
                const auto conditions=load_ptr(xat(32,56));const auto condition_count=load32(xat(36,64));require(condition_count<=12 && (!condition_count || conditions),-1003);
                const unsigned cs=x86_?12U:24U;
                for(std::uint32_t k=0;k<condition_count;++k){const auto ca=conditions+std::uint64_t{k}*cs;require(load32(ca)==cs,-1003);
                    spec.conditions.emplace_back(ese_api::catalog_name(raw_text(load_ptr(ca+ptr))),load32(ca+2*ptr));}
                if(first==full)spec.key_most=load32(xat(44,72));
                specs.emplace_back(std::move(spec),xat(40,68));
            }
        }else{
            IndexSpec spec;spec.name=ese_api::valid_name(raw_text(args(2)));spec.grbit=d(3);spec.key=args(4);spec.key_size=d(5);spec.density=d(6);
            if(spec.grbit&es::index_tuples)spec.tuples=std::array<std::uint32_t,5>{3,10,32767,1,0};
            require(!(spec.grbit&(es::index_unicode|es::index_tuple_limits|es::index_key_most)),-900);
            specs.emplace_back(std::move(spec),0);
        }
        std::vector<es::IndexDef> made;es::Table probe;probe.def=t.def;probe.rows=t.rows;   // 同批索引彼此核對名稱
        for(auto& [spec,out]:specs){
            try{auto x=define_index(bridge,s,probe,spec,memory,wide,sid,session.instance);probe.def.indexes.push_back(x);made.push_back(std::move(x));if(out)memory.store(GuestAddress{out},32,0);}
            catch(const ese_api::Error& error){if(out)memory.store(GuestAddress{out},32,static_cast<std::uint32_t>(error.code));throw;}
        }
        ese_api::implicit(bridge,sid,s,[&]{(void)es::save_undo(s,sid,level(),t.def.name,true);for(auto& x:made)t.def.indexes.push_back(std::move(x));es::schema_changed(t);});
        return done(0);
    }
    if(name.starts_with("JetDeleteIndex")){
        auto& c=bridge.cursor(sid,args(1));auto& t=ddl_table(c);auto& s=ese_api::store_of(bridge,c.database);
        const auto index=text(2);const auto* x=t.def.index(index);require(x!=nullptr,-1404);require(!x->primary(),-1405);require(!x->inherited,-1003);
        const auto canonical=x->name;
        ese_api::implicit(bridge,sid,s,[&]{
            (void)es::save_undo(s,sid,level(),t.def.name,true);
            std::erase_if(t.def.indexes,[&](const es::IndexDef& i){return i.name==canonical;});es::schema_changed(t);
        });
        // 以該索引為目前索引的游標改回叢集索引
        for(auto& [id,cur]:bridge.cursors)if(cur.database==c.database && cur.table==t.def.name && same(cur.index,canonical)){
            cur.index.clear();cur.range.reset();cur.search.reset();cur.where=EsentState::Where::Before;ese_api::invalidate(cur);}
        return done(0);
    }
    return done(-1003);
}
}

namespace x64arm {
// 資訊查詢：欄位、資料表、索引與物件。清單層級建立暫存資料表並回傳 JET_*LIST，游標停在第一列。
std::optional<std::uint32_t> WindowsServices::invoke_esent_info(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const WindowsCall args(state,memory,service);const auto name=service.symbol;const bool wide=name.ends_with('W');const auto saved=last_error_;const std::uint8_t bits=x86_?32:64;
    const auto d=[&](unsigned i){return static_cast<std::uint32_t>(args(i));};
    const auto raw_text=[&](std::uint64_t address){return ese_api::input(memory,address,wide);};
    const auto done=[&](std::int32_t result){last_error_=saved;args.return_to(state,static_cast<std::uint32_t>(result));return std::optional<std::uint32_t>{};};
    auto& bridge=esent_bridge();const auto sid=args(0);auto& session=bridge.session(sid);
    // 輸出 JET_*LIST：cbStruct、tableid、cRecord，其後為各欄位的 columnid
    const auto list_output=[&](std::uint64_t out,std::uint32_t capacity,ListBuilder&& builder,const std::vector<es::Record>& rows,const std::vector<std::uint32_t>& ids){
        const unsigned head=x86_?12U:20U;const unsigned size=(head+4U*static_cast<unsigned>(ids.size())+(x86_?0U:7U))&(x86_?~0U:~7U);
        require(out!=0);require(capacity>=size,-1038);ese_api::writable(memory,out,size);
        const auto table=ese_api::add_temp_table(bridge,std::move(builder.def));
        try{for(const auto& r:rows)ese_api::insert_committed(bridge,table,r);}catch(...){bridge.temp.tables.erase(table);throw;}
        const auto id=ese_api::open_temp_cursor(bridge,sid,table,ese_api::tt_scrollable|ese_api::tt_updatable);
        (void)ese_api::move(bridge,bridge.cursors.at(id),INT32_MIN,0);
        memory.fill(GuestAddress{out},0,size);memory.store(GuestAddress{out},32,size);memory.store(GuestAddress{out+(x86_?4U:8U)},bits,id);
        memory.store(GuestAddress{out+(x86_?8U:16U)},32,rows.size());
        for(std::size_t i=0;i<ids.size();++i)memory.store(GuestAddress{out+head+4*i},32,ids[i]);
    };
    const auto string_output=[&](std::uint64_t out,std::uint32_t capacity,std::string_view value){
        return ese_api::text_output(memory,ese_api::display_name(value),wide,out,capacity);
    };
    const auto updatable_of=[&](const Cursor* c,std::uint32_t dbid){return c?(!(c->flags&4) && (!c->database || !(session.databases.at(c->database).flags&1))):!(session.databases.at(dbid).flags&1);};
    const auto object_info=[&](std::uint64_t out,std::uint32_t capacity,const es::Table& t,bool updatable,bool stats,std::uint32_t page_size){
        require(out!=0);require(capacity>=40,-1038);ese_api::writable(memory,out,40);memory.fill(GuestAddress{out},0,40);
        memory.store(GuestAddress{out},32,40);memory.store(GuestAddress{out+4},32,1);   // JET_objtypTable
        memory.store(GuestAddress{out+24},32,(updatable?1U:0U)|2U|4U);                    // Updatable、Bookmark、Rollback
        memory.store(GuestAddress{out+28},32,t.def.flags);
        if(stats){memory.store(GuestAddress{out+32},32,std::min<std::uint64_t>(visible_rows(bridge,t,sid),UINT32_MAX));memory.store(GuestAddress{out+36},32,estimated_pages(t,page_size));}
    };
    const auto page_of=[&](std::uint32_t dbid){return ese_api::store_of(bridge,dbid).page_size;};
    if(name.starts_with("JetGetTableColumnInfo") || name.starts_with("JetGetColumnInfo")){
        const bool by_table=name.starts_with("JetGetTable");const unsigned shift=by_table?0U:1U;const es::Table* table{};bool updatable{};
        if(by_table){const auto& c=bridge.cursor(sid,args(1));table=&ese_api::table_of(bridge,c);updatable=updatable_of(&c,0);}
        else{(void)bridge.document(sid,d(1));table=es::find_table(ese_api::store_of(bridge,d(1)),ese_api::catalog_name(raw_text(args(2))));require(table!=nullptr,-1305);updatable=updatable_of(nullptr,d(1));}
        const auto info=d(5+shift);const auto level=info&0x0fffffffU;const auto grbit=info&0xf0000000U;
        const auto out=args(3+shift);const auto capacity=d(4+shift);
        const auto public_flags=[&](const es::ColumnDef& c){auto f=c.flags;if(updatable && !(f&(es::column_autoincrement|es::column_version)))f|=es::column_updatable;return f;};
        if(level==1 || level==5 || level==7){
            const bool by_id=level==7 || (grbit&0x20000000U),non_derived=grbit&0x80000000U;
            ListBuilder b;b.wide=wide;
            const std::vector<std::uint32_t> ids{b.add("PresentationOrder",es::coltyp_long),b.add("ColumnName",es::coltyp_text),b.add("ColumnId",es::coltyp_long),
                b.add("ColTyp",es::coltyp_long),b.add("Country",es::coltyp_short),b.add("Langid",es::coltyp_short),b.add("Cp",es::coltyp_short),b.add("Collate",es::coltyp_short),
                b.add("cbMax",es::coltyp_long),b.add("grbit",es::coltyp_long),b.add("Default",es::coltyp_long_binary),b.add("BaseTableName",es::coltyp_text),
                b.add("BaseColumnName",es::coltyp_text),b.add("DefinitionName",es::coltyp_text)};
            std::vector<const es::ColumnDef*> columns;for(const auto& [id,c]:table->def.columns)if(!non_derived || !c.inherited)columns.push_back(&c);
            if(!by_id)std::sort(columns.begin(),columns.end(),[](const es::ColumnDef* a,const es::ColumnDef* b){return es::Folded{}(a->name,b->name);});
            std::vector<es::Record> rows;std::uint32_t order=0;
            for(const auto* c:columns){
                es::Record r;const auto& base=c->inherited?table->def.template_name:table->def.name;
                r[ids[0]]={long_value(order++)};r[ids[1]]={text_value(c->name,wide)};r[ids[2]]={long_value(table->def.public_id(*c))};r[ids[3]]={long_value(c->type)};
                r[ids[4]]={long_value(0,2)};r[ids[5]]={long_value(0,2)};r[ids[6]]={long_value(c->codepage,2)};r[ids[7]]={long_value(0,2)};
                r[ids[8]]={long_value(c->maximum)};r[ids[9]]={long_value(public_flags(*c))};if(c->default_value)r[ids[10]]={*c->default_value};
                r[ids[11]]={text_value(base,wide)};r[ids[12]]={text_value(c->name,wide)};r[ids[13]]={text_value(c->name,wide)};
                rows.push_back(std::move(r));
            }
            list_output(out,capacity,std::move(b),rows,ids);return done(0);
        }
        require(level==0 || level==4 || level==6 || level==8,-1001);const bool base=level==4 || level==8;
        const auto size=base?(wide?1052U:540U):28U;require(capacity>=size,-1038);ese_api::writable(memory,out,size);const es::ColumnDef* column{};
        if(level==6 || level==8){require(args(2+shift)!=0);const auto id=static_cast<std::uint32_t>(memory.load(GuestAddress{args(2+shift)},32));column=table->def.column(id);require(column!=nullptr,-1507);}
        else{const auto name_value=ese_api::catalog_name(raw_text(args(2+shift)));require(!name_value.empty(),-1002);column=table->def.column(name_value);require(column!=nullptr,-1507);}
        esent::Binary bytes(size);put32(bytes,0,size);put32(bytes,4,table->def.public_id(*column));put32(bytes,8,column->type);put32(bytes,16,column->codepage,2);
        put32(bytes,20,column->maximum);put32(bytes,24,public_flags(*column));
        if(base){
            const auto put=[&](std::size_t at,std::string_view value){
                const auto u=ese_api::display_name(value).substr(0,255);
                if(wide){const auto encoded=utf16_bytes(u);std::copy(encoded.begin(),encoded.end(),bytes.begin()+static_cast<std::ptrdiff_t>(at));}
                else{const auto a=utf16_to_ansi(u);std::copy_n(a.begin(),std::min<std::size_t>(255,a.size()),bytes.begin()+static_cast<std::ptrdiff_t>(at));}};
            put(28,column->inherited?table->def.template_name:table->def.name);put(28+(wide?512:256),column->name);
        }
        memory.write(GuestAddress{out},bytes);return done(0);
    }
    if(name.starts_with("JetGetTableInfo")){
        auto& c=bridge.cursor(sid,args(1));const auto& t=ese_api::table_of(bridge,c);const auto out=args(2);const auto capacity=d(3);const auto level=d(4);
        const auto page=c.database?page_of(c.database):4096U;
        const auto words=[&](std::initializer_list<std::uint32_t> values){
            require(out!=0);require(capacity>=4*values.size(),-1038);ese_api::writable(memory,out,4*values.size());
            std::size_t i=0;for(const auto v:values)memory.store(GuestAddress{out+4*i++},32,v);return done(0);};
        switch(level){
        case 0:object_info(out,capacity,t,updatable_of(&c,0),true,page);return done(0);
        case 1:return done(string_output(out,capacity,t.def.name));
        case 2:return words({c.database});
        case 7:return words({estimated_pages(t,page),0});
        case 9:return words({t.def.pages,t.def.density});
        case 10:return words({estimated_pages(t,page)});
        case 11:return words({0});
        case 12:return done(string_output(out,capacity,t.def.template_name));
        default:return done(-1001);
        }
    }
    if(name.starts_with("JetGetIndexInfo") || name.starts_with("JetGetTableIndexInfo")){
        const bool by_table=name.starts_with("JetGetTableIndexInfo");const unsigned shift=by_table?0U:1U;const es::Table* table{};std::uint32_t page=4096;
        if(by_table){const auto& c=bridge.cursor(sid,args(1));table=&ese_api::table_of(bridge,c);if(c.database)page=page_of(c.database);}
        else{(void)bridge.document(sid,d(1));table=es::find_table(ese_api::store_of(bridge,d(1)),ese_api::catalog_name(raw_text(args(2))));require(table!=nullptr,-1305);page=page_of(d(1));}
        (void)page;
        const auto index_name=ese_api::catalog_name(raw_text(args(2+shift)));const auto out=args(3+shift);const auto capacity=d(4+shift);const auto level=d(5+shift);
        const auto selected=[&]()->const es::IndexDef&{
            const es::IndexDef* x=index_name.empty()?table->def.primary():table->def.index(index_name);require(x!=nullptr,-1404);return *x;};
        const auto small=[&](std::uint64_t value,unsigned width){require(out!=0);require(capacity>=width,-1038);ese_api::writable(memory,out,width);memory.store(GuestAddress{out},static_cast<std::uint8_t>(width*8),value);return done(0);};
        if(level==0 || level==1){
            ListBuilder b;b.wide=wide;
            const std::vector<std::uint32_t> ids{b.add("IndexName",es::coltyp_text),b.add("grbitIndex",es::coltyp_long),b.add("cKey",es::coltyp_long),b.add("cEntry",es::coltyp_long),
                b.add("cPage",es::coltyp_long),b.add("cColumn",es::coltyp_long),b.add("iColumn",es::coltyp_long),b.add("columnid",es::coltyp_long),b.add("coltyp",es::coltyp_long),
                b.add("Country",es::coltyp_short),b.add("Langid",es::coltyp_short),b.add("Cp",es::coltyp_short),b.add("Collate",es::coltyp_short),b.add("grbitColumn",es::coltyp_long),
                b.add("ColumnName",es::coltyp_text),b.add("LCMapFlags",es::coltyp_long)};
            std::vector<const es::IndexDef*> indexes;
            if(level==0 && !index_name.empty())indexes.push_back(&selected());else for(const auto& x:table->def.indexes)indexes.push_back(&x);
            std::sort(indexes.begin(),indexes.end(),[](const es::IndexDef* a,const es::IndexDef* b){return es::Folded{}(a->name,b->name);});
            const auto rows_total=visible_rows(bridge,*table,sid);std::vector<es::Record> rows;
            for(const auto* x:indexes){
                std::uint64_t entries=rows_total;
                if(!x->primary())entries=es::index_entries(*table,x,ese_api::view_of(bridge,sid),ese_api::sort_key()).size();
                for(std::size_t i=0;i<x->segments.size();++i){
                    const auto& seg=x->segments[i];const auto* c=table->def.column(seg.column);
                    es::Record r;r[ids[0]]={text_value(x->name,wide)};r[ids[1]]={long_value(x->flags)};r[ids[2]]={long_value(std::min<std::uint64_t>(entries,UINT32_MAX))};
                    r[ids[3]]={long_value(std::min<std::uint64_t>(entries,UINT32_MAX))};r[ids[4]]={long_value(1)};r[ids[5]]={long_value(x->segments.size())};r[ids[6]]={long_value(i)};
                    r[ids[7]]={long_value(c?table->def.public_id(*c):seg.column)};r[ids[8]]={long_value(c?c->type:0)};r[ids[9]]={long_value(0,2)};r[ids[10]]={long_value(x->lcid&0xffffU,2)};
                    r[ids[11]]={long_value(c?c->codepage:0,2)};r[ids[12]]={long_value(0,2)};r[ids[13]]={long_value(seg.descending?1U:0U)};
                    if(c)r[ids[14]]={text_value(c->name,wide)};r[ids[15]]={long_value(x->map_flags)};
                    rows.push_back(std::move(r));
                }
            }
            list_output(out,capacity,std::move(b),rows,ids);return done(0);
        }
        switch(level){
        case 5:return small(selected().density,4);
        case 6:{const auto lcid=selected().lcid;return capacity>=4?small(lcid,4):small(lcid&0xffffU,2);}
        case 7:return small(table->def.indexes.size(),4);
        case 8:return small(selected().var_seg_mac,2);
        case 10:return small(selected().key_most,2);
        case 9:{
            // JET_INDEXID：cbStruct、索引物件編號、名稱雜湊（JetSetCurrentIndex4 只作提示）
            const unsigned size=x86_?16U:20U;require(out!=0);require(capacity>=size,-1038);ese_api::writable(memory,out,size);const auto& x=selected();
            std::uint32_t h=2166136261U;for(const char ch:x.name){h^=static_cast<std::uint8_t>(ch>='A' && ch<='Z'?ch+32:ch);h*=16777619U;}
            memory.fill(GuestAddress{out},0,size);memory.store(GuestAddress{out},32,size);memory.store(GuestAddress{out+4},32,x.object);memory.store(GuestAddress{out+8},32,h);return done(0);
        }
        case 14:{
            const auto locale=windows_locale_name_of(selected().lcid);require(locale.has_value(),-1619);
            require(out!=0);const auto bytes=utf16_bytes(*locale);require(capacity>=bytes.size(),-1038);ese_api::writable(memory,out,bytes.size());   // 含結尾 NUL
            memory.write(GuestAddress{out},bytes);return done(0);
        }
        case 11:case 12:case 13:{
            // JET_INDEXCREATE（2／3）與其字串、鍵描述、條件欄位一併放在呼叫端緩衝區中。
            const auto& x=selected();const unsigned ptr=x86_?4U:8U;
            const unsigned head=level==11?(x86_?48U:80U):(x86_?52U:88U);
            const unsigned condition=x86_?12U:24U;
            const auto encode=[&](std::string_view value){
                const auto u=ese_api::display_name(value);esent::Binary bytes;
                if(wide)bytes=utf16_bytes(u);else{const auto a=utf16_to_ansi(u);bytes.assign(a.begin(),a.end());bytes.push_back(0);}   // utf16_bytes 已含結尾 NUL
                return bytes;};
            esent::Binary key;for(const auto& seg:x.segments){const auto* c=table->def.column(seg.column);std::string part=std::string(seg.descending?"-":"+")+(c?c->name:std::string{});const auto e=encode(part);key.insert(key.end(),e.begin(),e.end());}
            key.push_back(0);if(wide)key.push_back(0);
            const auto index_text=encode(x.name);
            std::vector<esent::Binary> condition_names;for(const auto& cond:x.conditions){const auto* c=table->def.column(cond.column);condition_names.push_back(encode(c?c->name:std::string{}));}
            std::size_t total=head+condition*x.conditions.size()+(x.tuples?20U:0U)+(level==13?2U*ptr:0U);
            const auto align=[&](std::size_t v){return (v+ptr-1)&~std::size_t(ptr-1);};
            total=align(total);const auto locale=level==13?windows_locale_name_of(x.lcid):std::nullopt;
            const esent::Binary locale_text=locale?utf16_bytes(*locale):esent::Binary{};   // 含結尾 NUL
            std::size_t strings=index_text.size()+key.size()+locale_text.size();for(const auto& n:condition_names)strings+=n.size();
            require(out!=0);require(capacity>=total+strings,-1038);ese_api::writable(memory,out,total+strings);
            esent::Binary buffer(total+strings,0);std::size_t cursor_at=head;
            const auto put_ptr=[&](std::size_t at,std::uint64_t v){put32(buffer,at,v,ptr);};
            const auto at=[&](unsigned x32,unsigned x64){return static_cast<std::size_t>(x86_?x32:x64);};
            std::size_t conditions_at=0,tuples_at=0,unicode_at=0;
            if(!x.conditions.empty()){conditions_at=cursor_at;cursor_at+=condition*x.conditions.size();}
            if(x.tuples){tuples_at=cursor_at;cursor_at+=20;}
            if(level==13){unicode_at=cursor_at;cursor_at+=2*ptr;}
            std::size_t text_at=total;
            const auto place_text=[&](const esent::Binary& v){const auto p=text_at;std::copy(v.begin(),v.end(),buffer.begin()+static_cast<std::ptrdiff_t>(p));text_at+=v.size();return out+p;};
            put32(buffer,0,head);put_ptr(at(4,8),place_text(index_text));put_ptr(at(8,16),place_text(key));put32(buffer,at(12,24),key.size());
            auto grbit=x.flags;if(level==13)grbit|=es::index_unicode;else grbit&=~es::index_unicode;
            if(x.key_most!=255)grbit|=es::index_key_most;if(x.tuples && x.tuples!=std::array<std::uint32_t,5>{3,10,32767,1,0})grbit|=es::index_tuple_limits;
            put32(buffer,at(16,28),grbit);put32(buffer,at(20,32),x.density);
            if(level==13){
                put_ptr(at(24,40),out+unicode_at);
                if(locale)put_ptr(unicode_at,place_text(locale_text));
                put32(buffer,unicode_at+ptr,x.map_flags);
            }else put32(buffer,at(24,40),x.lcid);
            if(grbit&es::index_tuple_limits){put_ptr(at(28,48),out+tuples_at);for(unsigned k=0;k<5;++k)put32(buffer,tuples_at+4*k,(*x.tuples)[k]);}
            else put32(buffer,at(28,48),x.var_seg_mac);
            if(!x.conditions.empty()){
                put_ptr(at(32,56),out+conditions_at);
                for(std::size_t k=0;k<x.conditions.size();++k){const auto ca=conditions_at+condition*k;put32(buffer,ca,condition);put_ptr(ca+ptr,place_text(condition_names[k]));put32(buffer,ca+2*ptr,x.conditions[k].must_be_null?1U:2U);}
            }
            put32(buffer,at(36,64),x.conditions.size());put32(buffer,at(44,72),x.key_most);
            memory.write(GuestAddress{out},buffer);return done(0);
        }
        default:return done(-1001);
        }
    }
    if(name.starts_with("JetGetObjectInfo")){
        const auto dbid=d(1);(void)bridge.document(sid,dbid);const auto objtyp=d(2);require(objtyp<=1,-1003);
        const auto container=raw_text(args(3));require(container.empty(),-1305);
        const auto out=args(5);const auto capacity=d(6);const auto level=d(7);const auto& s=ese_api::store_of(bridge,dbid);
        const bool updatable=updatable_of(nullptr,dbid);
        if(level==0 || level==5){
            const auto* t=es::find_table(s,ese_api::catalog_name(raw_text(args(4))));require(t!=nullptr,-1305);
            object_info(out,capacity,*t,updatable,level==0,s.page_size);return done(0);
        }
        require(level==1 || level==2,-1001);
        ListBuilder b;b.wide=wide;
        const std::vector<std::uint32_t> ids{b.add("ContainerName",es::coltyp_text),b.add("ObjectName",es::coltyp_text),b.add("ObjTyp",es::coltyp_long),
            b.add("DtCreate",es::coltyp_datetime),b.add("DtUpdate",es::coltyp_datetime),b.add("grbit",es::coltyp_long),b.add("flags",es::coltyp_long),
            b.add("cRecord",es::coltyp_long),b.add("cPage",es::coltyp_long)};
        std::vector<es::Record> rows;
        for(const auto& [n,t]:s.tables){
            es::Record r;r[ids[1]]={text_value(t.def.name,wide)};r[ids[2]]={long_value(1)};r[ids[3]]={long_value(0,8)};r[ids[4]]={long_value(0,8)};
            r[ids[5]]={long_value((updatable?1U:0U)|6U)};r[ids[6]]={long_value(t.def.flags)};
            r[ids[7]]={long_value(level==2?std::min<std::uint64_t>(visible_rows(bridge,t,sid),UINT32_MAX):0)};r[ids[8]]={long_value(level==2?estimated_pages(t,s.page_size):0)};
            rows.push_back(std::move(r));
        }
        list_output(out,capacity,std::move(b),rows,ids);return done(0);
    }
    return done(-1003);
}
}
