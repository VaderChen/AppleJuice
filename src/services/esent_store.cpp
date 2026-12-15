#include "x64arm/esent_store.hpp"
#include <algorithm>
#include <cstring>

// 鍵正規化、記錄與頁面格式依 Microsoft ESE（MIT；見 third_party/ese-reference-LICENSE）的公開格式重新實作。
namespace x64arm::esent::store {
namespace {
void put_be(Binary& b,std::uint64_t v,unsigned n){for(unsigned i=n;i-->0;)b.push_back(static_cast<std::uint8_t>(v>>(8*i)));}
void put_le(Binary& b,std::uint64_t v,unsigned n){for(unsigned i=0;i<n;++i)b.push_back(static_cast<std::uint8_t>(v>>(8*i)));}
void set_le(Binary& b,std::size_t at,std::uint64_t v,unsigned n){for(unsigned i=0;i<n;++i)b.at(at+i)=static_cast<std::uint8_t>(v>>(8*i));}
std::uint64_t get_le(std::span<const std::uint8_t> b,std::size_t at,unsigned n){
    std::uint64_t v=0;for(unsigned i=0;i<n && at+i<b.size();++i)v|=std::uint64_t(b[at+i])<<(8*i);return v;}
unsigned char fold(char c){return static_cast<unsigned char>(c>='A' && c<='Z'?c+32:c);}
bool same_name(std::string_view a,std::string_view b){
    return a.size()==b.size() && std::equal(a.begin(),a.end(),b.begin(),[](char x,char y){return fold(x)==fold(y);});}
// 文字欄位轉 UTF-16（碼頁 1200 為 UTF-16LE，其餘視為單位元組）；去掉結尾的 NUL。
std::u16string text_of(const ColumnDef& c,std::span<const std::uint8_t> v){
    std::u16string s;
    if(c.codepage==1200){for(std::size_t i=0;i+1<v.size();i+=2)s.push_back(static_cast<char16_t>(v[i]|v[i+1]<<8));}
    else for(const auto byte:v)s.push_back(byte);
    while(!s.empty() && !s.back())s.pop_back();
    return s;
}
Binary text_bytes(const ColumnDef& c,std::u16string_view s){
    Binary out;
    if(c.codepage==1200){for(const auto u:s)put_le(out,u,2);}else for(const auto u:s)out.push_back(static_cast<std::uint8_t>(u));
    return out;
}
}

bool Folded::operator()(std::string_view a,std::string_view b)const{
    return std::lexicographical_compare(a.begin(),a.end(),b.begin(),b.end(),[](char x,char y){return fold(x)<fold(y);});}

std::uint32_t fixed_size(std::uint32_t t){
    switch(t){
    case coltyp_bit:case coltyp_byte:return 1;
    case coltyp_short:case coltyp_ushort:return 2;
    case coltyp_long:case coltyp_ulong:case coltyp_single:return 4;
    case coltyp_currency:case coltyp_double:case coltyp_datetime:case coltyp_longlong:case coltyp_ulonglong:return 8;
    case coltyp_guid:return 16;
    default:return 0;
    }
}
bool long_type(std::uint32_t t){return t==coltyp_long_binary || t==coltyp_long_text;}
bool text_type(std::uint32_t t){return t==coltyp_text || t==coltyp_long_text;}

const IndexDef* TableDef::primary()const{for(const auto& x:indexes)if(x.primary())return &x;return nullptr;}
const IndexDef* TableDef::index(std::string_view n)const{for(const auto& x:indexes)if(same_name(x.name,n))return &x;return nullptr;}
const ColumnDef* TableDef::column(std::string_view n)const{for(const auto& [id,c]:columns)if(same_name(c.name,n))return &c;return nullptr;}
const ColumnDef* TableDef::column(std::uint32_t id)const{
    const auto it=columns.find(id&~template_column_bit);if(it==columns.end())return nullptr;
    if((id&template_column_bit) && !it->second.inherited && !(flags&object_template))return nullptr;
    return &it->second;
}

const Record* visible(const Row& row,const View& v){
    if(v.session && row.owner==v.session && !row.pending.empty()){const auto& r=row.pending.back().record;return r?&*r:nullptr;}
    for(auto it=row.history.rbegin();it!=row.history.rend();++it)if(it->commit<=v.snapshot)return it->record?&*it->record:nullptr;
    return nullptr;
}
Table& table(Store& s,std::string_view n){const auto it=s.tables.find(n);check(it!=s.tables.end(),-1305);return it->second;}
const Table* find_table(const Store& s,std::string_view n){const auto it=s.tables.find(n);return it==s.tables.end()?nullptr:&it->second;}
Table* table_by_object(Store& s,std::uint32_t object){for(auto& [n,t]:s.tables)if(t.def.object==object)return &t;return nullptr;}
std::span<const Binary> values_of(const TableDef& t,const Record& r,std::uint32_t id,bool ignore_default){
    id&=~template_column_bit;
    if(const auto it=r.find(id);it!=r.end())return it->second;
    if(ignore_default)return {};
    const auto c=t.columns.find(id);
    if(c==t.columns.end() || !c->second.default_value)return {};
    return std::span<const Binary>(&*c->second.default_value,1);
}

// ======== 鍵正規化 ========
namespace {
// 資料部分（不含前綴位元組）。limit：0 一般、1 字串上限、2 子字串上限。
Binary normalized(const ColumnDef& c,const IndexDef& x,std::span<const std::uint8_t> v,const SortKey& sort,unsigned limit){
    Binary out;
    const auto integer=[&](unsigned n,bool sign){
        auto value=get_le(v,0,n);
        if(sign)value^=std::uint64_t{1}<<(n*8-1);
        put_be(out,value,n);
    };
    const auto floating=[&](unsigned n){
        auto bits=get_le(v,0,n);const auto top=std::uint64_t{1}<<(n*8-1);
        const auto mask=n==8?~std::uint64_t{0}:(std::uint64_t{1}<<(n*8))-1;
        bits=(bits&top)?(~bits&mask):(bits|top);
        put_be(out,bits,n);
    };
    switch(c.type){
    case coltyp_bit:out.push_back(!v.empty() && v[0]?0xff:0x00);return out;
    case coltyp_byte:out.push_back(v.empty()?0:v[0]);return out;
    case coltyp_short:integer(2,true);return out;
    case coltyp_ushort:integer(2,false);return out;
    case coltyp_long:integer(4,true);return out;
    case coltyp_ulong:integer(4,false);return out;
    case coltyp_longlong:case coltyp_currency:integer(8,true);return out;
    case coltyp_ulonglong:integer(8,false);return out;
    case coltyp_single:floating(4);return out;
    case coltyp_double:case coltyp_datetime:floating(8);return out;
    case coltyp_guid:{
        static constexpr std::array<unsigned,16> ese{10,11,12,13,14,15,8,9,6,7,4,5,0,1,2,3},dotnet{3,2,1,0,5,4,7,6,8,9,10,11,12,13,14,15};
        const auto& order=(x.flags&index_dotnet_guid)?dotnet:ese;
        for(const auto i:order)out.push_back(i<v.size()?v[i]:0);
        return out;
    }
    default:break;
    }
    if(text_type(c.type)){
        if(c.codepage==1200){
            const auto text=text_of(c,v);
            auto key=sort?sort(text,x.lcid,x.map_flags):std::nullopt;
            check(key.has_value(),-1062);   // JET_errInvalidLanguageId
            out=std::move(*key);
            if(limit==2)out.erase(std::find(out.begin(),out.end(),std::uint8_t{1}),out.end());   // 只留主要權重
            else if(limit==1)while(!out.empty() && !out.back())out.pop_back();
            return out;
        }
        // 單位元組文字：不分大小寫（ASCII 轉大寫），以 0 結尾維持組合鍵的順序。
        for(const auto byte:v){if(!byte)break;out.push_back(byte>='a' && byte<='z'?static_cast<std::uint8_t>(byte-32):byte);}
        if(!limit)out.push_back(0);
        return out;
    }
    // 二進位：每 8 位元組一段，完整段後接 9；最後一段補零，標記為剩餘位元組數（剛好 8 為 8）。
    std::size_t i=0;const auto n=v.size();
    while(n-i>8){out.insert(out.end(),v.begin()+static_cast<std::ptrdiff_t>(i),v.begin()+static_cast<std::ptrdiff_t>(i+8));out.push_back(9);i+=8;}
    out.insert(out.end(),v.begin()+static_cast<std::ptrdiff_t>(i),v.end());
    if(limit==2)return out;   // 前綴：不補齊最後一段
    const auto rest=n-i;out.insert(out.end(),8-rest,0);out.push_back(static_cast<std::uint8_t>(rest));
    return out;
}
}
void append_segment(Binary& key,const ColumnDef& c,const IndexDef& x,const Segment& seg,const std::optional<Binary>& value,const SortKey& sort,unsigned limit){
    const auto start=key.size();
    if(!value)key.push_back((x.flags&index_sort_nulls_high)?0xc0:0x00);
    else if(value->empty() && !fixed_size(c.type))key.push_back(0x40);
    else{
        key.push_back(0x7f);
        std::span<const std::uint8_t> data(*value);
        // 長值與文字只取足以填滿 key_most 的前段（正規化後再截斷）。
        if(!fixed_size(c.type) && data.size()>8192)data=data.first(8192);
        auto part=normalized(c,x,data,sort,limit);
        if(x.var_seg_mac && !fixed_size(c.type) && part.size()>x.var_seg_mac)part.resize(x.var_seg_mac);
        key.insert(key.end(),part.begin(),part.end());
    }
    if(seg.descending)for(auto i=start;i<key.size();++i)key[i]^=0xff;
}
namespace {
// 元組索引：文字的子字串。
std::vector<Binary> tuple_values(const ColumnDef& c,const Binary& value,const std::array<std::uint32_t,5>& limits){
    const auto text=text_of(c,value);std::vector<Binary> out;
    const auto [minimum,maximum,to_index,increment,start]=limits;
    const auto end=std::min<std::size_t>(text.size(),to_index);
    for(std::size_t at=start;at<end;at+=std::max<std::uint32_t>(increment,1)){
        const auto length=std::min<std::size_t>(maximum,text.size()-at);
        if(length<minimum)break;
        out.push_back(text_bytes(c,std::u16string_view(text).substr(at,length)));
    }
    return out;
}
}
std::vector<Binary> index_keys(const TableDef& t,const IndexDef& x,const Record& r,const SortKey& sort){
    for(const auto& c:x.conditions)if(values_of(t,r,c.column).empty()!=c.must_be_null)return {};
    std::vector<std::vector<std::optional<Binary>>> choices;bool multi=false;
    for(std::size_t i=0;i<x.segments.size();++i){
        const auto& seg=x.segments[i];const auto* c=t.column(seg.column);check(c!=nullptr,-1206);
        const auto values=values_of(t,r,seg.column);std::vector<std::optional<Binary>> list;
        if(values.empty())list.push_back(std::nullopt);
        else if(x.tuples && i==0){for(const auto& v:values)for(auto& part:tuple_values(*c,v,*x.tuples))list.push_back(std::move(part));if(list.empty())return {};}
        else if((c->flags&column_multivalued) && !x.primary() && (!multi || (x.flags&index_cross_product))){
            for(const auto& v:values)list.push_back(v);multi=true;
        }else list.push_back(values[0]);
        choices.push_back(std::move(list));
    }
    std::size_t combinations=1;
    for(const auto& list:choices){combinations*=list.size();check(combinations<=65536,-1016);}   // JET_errTooManyKeys
    std::vector<Binary> keys;std::vector<std::size_t> at(choices.size(),0);
    for(std::size_t n=0;n<combinations;++n){
        std::size_t nulls=0;
        for(std::size_t i=0;i<choices.size();++i)if(!choices[i][at[i]])++nulls;
        const bool first_null=!choices.empty() && !choices[0][at[0]];
        bool skip=false;
        if(nulls){
            check(!(x.flags&index_disallow_null),-1053);   // JET_errNullKeyDisallowed
            if(x.flags&index_ignore_any_null)skip=true;
            if((x.flags&index_ignore_null) && nulls==choices.size())skip=true;
            if((x.flags&index_ignore_first_null) && first_null)skip=true;
        }
        if(!skip){
            Binary key;
            for(std::size_t i=0;i<choices.size();++i)
                append_segment(key,*t.column(x.segments[i].column),x,x.segments[i],choices[i][at[i]],sort);
            if(key.size()>x.key_most){
                check(!(x.flags&index_disallow_truncation),-346);   // JET_errKeyTruncated
                key.resize(x.key_most);
            }
            keys.push_back(std::move(key));
        }
        for(std::size_t i=choices.size();i-->0;){if(++at[i]<choices[i].size())break;at[i]=0;}
    }
    std::sort(keys.begin(),keys.end());keys.erase(std::unique(keys.begin(),keys.end()),keys.end());
    return keys;
}
Binary bookmark_of(Table& t,const Record& r,const SortKey& sort){
    if(const auto* x=t.def.primary()){
        auto keys=index_keys(t.def,*x,r,sort);
        check(keys.size()==1,-1053);
        return std::move(keys[0]);
    }
    check(t.next_dbk!=0,-1078);   // JET_errOutOfSequentialIndexValues
    Binary key;put_be(key,t.next_dbk++,4);return key;
}
int compare_key(std::span<const std::uint8_t> e,std::span<const std::uint8_t> s){
    const auto n=std::min(e.size(),s.size());
    if(n)if(const auto c=std::memcmp(e.data(),s.data(),n))return c<0?-1:1;
    return e.size()>=s.size()?0:-1;
}
std::vector<Entry> index_entries(const Table& t,const IndexDef* x,const View& v,const SortKey& sort){
    std::vector<Entry> out;
    const bool primary=!x || x->primary();
    for(const auto& [bookmark,row]:t.rows){
        const auto* r=visible(row,v);if(!r)continue;
        if(primary){out.push_back({bookmark,bookmark});continue;}
        for(auto& key:index_keys(t.def,*x,*r,sort))out.push_back({std::move(key),bookmark});
    }
    if(!primary)std::sort(out.begin(),out.end(),[](const Entry& a,const Entry& b){return a.key!=b.key?a.key<b.key:a.bookmark<b.bookmark;});
    return out;
}

// ======== 列版本與交易 ========
void write_row(Store& s,Table& t,const Binary& bookmark,std::optional<Record> value,const View& v,std::uint32_t level){
    check(v.session!=0 && level>=1,-1003);
    auto it=t.rows.find(bookmark);
    if(it!=t.rows.end()){
        const auto& row=it->second;
        check(!row.owner || row.owner==v.session,-1102);   // JET_errWriteConflict
        check(row.owner==v.session || row.history.empty() || row.history.back().commit<=v.snapshot,-1102);
    }else it=t.rows.emplace(bookmark,Row{}).first;
    auto& row=it->second;
    row.owner=v.session;
    if(!row.pending.empty() && row.pending.back().level==level)row.pending.back().record=std::move(value);
    else row.pending.push_back({level,std::move(value)});
    s.locks[v.session].emplace(t.def.object,bookmark);
    ++t.stamp;++s.stamp;   // 檔案在提交到第 0 層時才標記為需寫回
}
namespace {
void restore(Store& s,Undo& u){
    auto current=s.tables.find(u.name);
    if(!u.previous){if(current!=s.tables.end())s.tables.erase(current);return;}
    auto previous=std::move(*u.previous);
    if(u.schema_only && current!=s.tables.end()){
        previous.rows=std::move(current->second.rows);
        previous.autoincrement=std::max(previous.autoincrement,current->second.autoincrement);
        previous.next_dbk=std::max(previous.next_dbk,current->second.next_dbk);
    }
    // 戳記單調遞增：還原後必須大於任何游標曾見過的值（目前資料表或整個 Store 的戳記），其他工作階段的游標快取才會重建。
    previous.stamp=std::max({previous.stamp,current!=s.tables.end()?current->second.stamp:std::uint64_t{0},s.stamp});
    if(current!=s.tables.end())s.tables.erase(current);
    schema_changed(previous);s.stamp=std::max(s.stamp,previous.stamp);
    auto name=previous.def.name;
    s.tables.insert_or_assign(std::move(name),std::move(previous));
}
}
void commit(Store& s,std::uint64_t session,std::uint32_t level,std::uint64_t sequence){
    for(auto& u:s.undo)if(u.session==session && u.level>=level)u.level=level-1;
    // 只有提交到第 0 層的內容才需要寫回檔案；唯讀交易的提交不標記為已修改。
    bool changed=std::erase_if(s.undo,[&](const Undo& u){return u.session==session && u.level==0;})>0;
    const auto found=s.locks.find(session);
    if(found!=s.locks.end()){
        auto& rows=found->second;
        for(auto it=rows.begin();it!=rows.end();){
            auto* t=table_by_object(s,it->first);
            const auto r=t?t->rows.find(it->second):decltype(t->rows.end()){};
            if(!t || r==t->rows.end() || r->second.owner!=session){it=rows.erase(it);continue;}
            auto& row=r->second;
            if(!row.pending.empty() && row.pending.back().level>=level){
                auto top=std::move(row.pending.back());row.pending.pop_back();
                if(!row.pending.empty() && row.pending.back().level==level-1)row.pending.pop_back();
                top.level=level-1;
                if(!top.level){
                    const bool removed=!top.record;
                    row.history.push_back({sequence,std::move(top.record)});
                    row.owner=0;row.pending.clear();++t->stamp;changed=true;
                    if(row.history.size()>1 || removed)s.stale.emplace(it->first,it->second);
                    it=rows.erase(it);continue;
                }
                row.pending.push_back(std::move(top));
            }
            ++it;
        }
        if(rows.empty())s.locks.erase(found);
    }
    ++s.stamp;if(changed)s.dirty=true;
}
void rollback(Store& s,std::uint64_t session,std::uint32_t level){
    for(auto i=s.undo.size();i-->0;){
        auto& u=s.undo[i];
        if(u.session!=session || u.level<level)continue;
        auto undo=std::move(u);s.undo.erase(s.undo.begin()+static_cast<std::ptrdiff_t>(i));
        restore(s,undo);
    }
    const auto found=s.locks.find(session);
    if(found!=s.locks.end()){
        auto& rows=found->second;
        for(auto it=rows.begin();it!=rows.end();){
            auto* t=table_by_object(s,it->first);
            const auto r=t?t->rows.find(it->second):decltype(t->rows.end()){};
            if(!t || r==t->rows.end() || r->second.owner!=session){it=rows.erase(it);continue;}
            auto& row=r->second;
            while(!row.pending.empty() && row.pending.back().level>=level)row.pending.pop_back();
            ++t->stamp;
            if(row.pending.empty()){
                row.owner=0;
                if(row.history.empty())t->rows.erase(r);
                it=rows.erase(it);continue;
            }
            ++it;
        }
        if(rows.empty())s.locks.erase(found);
    }
    ++s.stamp;
}
Undo& save_undo(Store& s,std::uint64_t session,std::uint32_t level,std::string_view name,bool schema_only){
    Undo u;u.session=session;u.level=level;u.name=std::string(name);u.schema_only=schema_only;
    if(const auto* t=find_table(s,name)){
        Table copy;
        if(schema_only){copy.def=t->def;copy.autoincrement=t->autoincrement;copy.next_dbk=t->next_dbk;copy.temporary=t->temporary;}
        else copy=*t;
        u.previous=std::move(copy);
    }
    s.undo.push_back(std::move(u));
    return s.undo.back();
}
void prune(Store& s,std::uint64_t oldest){
    for(auto it=s.stale.begin();it!=s.stale.end();){
        auto* t=table_by_object(s,it->first);
        const auto r=t?t->rows.find(it->second):decltype(t->rows.end()){};
        if(!t || r==t->rows.end()){it=s.stale.erase(it);continue;}
        auto& h=r->second.history;
        std::size_t keep=0;
        for(std::size_t i=0;i<h.size();++i)if(h[i].commit<=oldest)keep=i;
        if(keep)h.erase(h.begin(),h.begin()+static_cast<std::ptrdiff_t>(keep));
        if(!r->second.owner && h.size()==1 && !h[0].record && h[0].commit<=oldest){t->rows.erase(r);it=s.stale.erase(it);continue;}
        if(h.size()<=1 && (h.empty() || h[0].record)){it=s.stale.erase(it);continue;}
        ++it;
    }
}
void check_unique(const Table& t,const Binary& bookmark,const Record& r,const View& v,const SortKey& sort){
    const auto keys_of=[&](const IndexDef& x,const Record& record){
        try{return index_keys(t.def,x,record,sort);}catch(const JetError&){return std::vector<Binary>{};}};
    if(!t.unique_valid){
        t.unique_keys.clear();
        for(const auto& x:t.def.indexes){
            if(!x.unique() || x.primary())continue;
            auto& map=t.unique_keys[x.name];
            for(const auto& [b,row]:t.rows){
                for(const auto& h:row.history)if(h.record)for(auto& k:keys_of(x,*h.record))map[k].insert(b);
                for(const auto& p:row.pending)if(p.record)for(auto& k:keys_of(x,*p.record))map[k].insert(b);
            }
        }
        t.unique_valid=true;
    }
    std::vector<std::pair<const IndexDef*,std::vector<Binary>>> checked;
    for(const auto& x:t.def.indexes){
        if(!x.unique() || x.primary())continue;
        auto keys=index_keys(t.def,x,r,sort);
        auto& map=t.unique_keys[x.name];
        for(const auto& key:keys){
            const auto found=map.find(key);if(found==map.end())continue;
            for(const auto& other:found->second){
                if(other==bookmark)continue;
                const auto row=t.rows.find(other);if(row==t.rows.end())continue;
                const auto has=[&](const Record* record){
                    if(!record)return false;const auto k=keys_of(x,*record);return std::binary_search(k.begin(),k.end(),key);};
                check(!has(visible(row->second,v)),-1605);   // JET_errKeyDuplicate
                if(row->second.owner && row->second.owner!=v.session && !row->second.pending.empty()){
                    const auto& p=row->second.pending.back().record;
                    check(!has(p?&*p:nullptr),-1605);
                }
            }
        }
        checked.emplace_back(&x,std::move(keys));
    }
    for(auto& [x,keys]:checked)for(auto& key:keys)t.unique_keys[x->name][key].insert(bookmark);
}

// ======== 記錄格式 ========
namespace {
std::uint32_t column_bytes(const ColumnDef& c){const auto n=fixed_size(c.type);return n?n:c.maximum;}
// 固定欄位在記錄中的位置（依 fid 排序，從 4 開始）。
std::map<std::uint32_t,std::uint32_t> fixed_layout(const TableDef& t){
    std::map<std::uint32_t,std::uint32_t> out;std::uint32_t at=4;
    for(const auto& [id,c]:t.columns){if(id>=128)break;out[id]=at;at+=column_bytes(c);}
    return out;
}
struct LongValues {std::uint32_t next{1};std::vector<std::pair<std::uint32_t,const Binary*>> values;};
// threshold：長值超過這個大小就分離（0：全部分離）。
Binary encode_record(const TableDef& t,const Record& r,std::uint32_t page_size,LongValues* lvs,std::size_t threshold,RecordSize* size){
    const bool large=page_size>8192;
    RecordSize local;auto& z=size?*size:local;
    std::uint32_t last_fixed=0,last_var=127;
    for(const auto& [id,v]:r){
        if(!t.columns.contains(id))continue;
        if(id<128)last_fixed=std::max(last_fixed,id);else if(id<256)last_var=std::max(last_var,id);
    }
    const auto layout=fixed_layout(t);
    const auto value_of=[&](std::uint32_t id)->const Binary*{
        const auto it=r.find(id);
        if(it!=r.end())return it->second.empty()?nullptr:&it->second[0];
        const auto c=t.columns.find(id);
        return c!=t.columns.end() && c->second.default_value?&*c->second.default_value:nullptr;
    };
    Binary out(4,0);std::uint32_t fixed_end=4;
    for(const auto& [id,at]:layout)if(id<=last_fixed)fixed_end=std::max(fixed_end,at+column_bytes(t.columns.at(id)));
    out.resize(fixed_end,0);
    std::vector<std::uint8_t> bitmap((last_fixed+7)/8,0xff);
    for(std::uint32_t fid=1;fid<=last_fixed;++fid){
        const auto at=layout.find(fid);if(at==layout.end())continue;
        const auto* v=value_of(fid);if(!v)continue;
        const auto n=column_bytes(t.columns.at(fid));
        std::copy_n(v->begin(),std::min<std::size_t>(n,v->size()),out.begin()+at->second);
        bitmap[(fid-1)/8]&=static_cast<std::uint8_t>(~(1U<<((fid-1)%8)));
        z.data+=n;++z.non_tagged;
    }
    out.insert(out.end(),bitmap.begin(),bitmap.end());
    check(out.size()<0x10000,-1026);
    out[0]=static_cast<std::uint8_t>(last_fixed);out[1]=static_cast<std::uint8_t>(last_var);set_le(out,2,out.size(),2);
    Binary variable;std::vector<std::uint16_t> ends;
    for(std::uint32_t fid=128;fid<=last_var;++fid){
        const auto* v=t.columns.contains(fid)?value_of(fid):nullptr;
        if(v){variable.insert(variable.end(),v->begin(),v->end());z.data+=v->size();++z.non_tagged;}
        check(variable.size()<0x8000,-1026);
        ends.push_back(static_cast<std::uint16_t>(variable.size()|(v?0:0x8000)));
    }
    for(const auto e:ends)put_le(out,e,2);
    out.insert(out.end(),variable.begin(),variable.end());
    z.overhead+=out.size()-variable.size();
    // tagged 欄位：{fid, 偏移｜旗標}，之後是各欄資料。
    struct Field {std::uint32_t fid{};std::uint16_t flags{};Binary data;};
    std::vector<Field> fields;
    for(const auto& [id,v]:r){
        if(id<256)continue;
        const auto c=t.columns.find(id);if(c==t.columns.end())continue;
        Field f;f.fid=id;if(c->second.inherited)f.flags|=0x8000;
        const bool lv=long_type(c->second.type);
        const auto separate=[&](const Binary& value){return lv && lvs && value.size()>threshold && value.size()>4;};
        const auto reference=[&](const Binary& value){
            Binary b;const auto lid=lvs->next++;check(lid!=0,-1075);lvs->values.push_back({lid,&value});put_le(b,lid,4);
            z.long_data+=value.size();++z.long_values;z.long_overhead+=8+(value.size()/long_value_chunk(page_size)+1)*12;return b;};
        std::optional<std::uint8_t> header;Binary payload;const std::uint8_t base=lv?0x01:0x00;
        ++z.tagged;
        if(v.empty()){
            if(large)header=0x20;else f.flags|=0x2000;
        }else if(v.size()==1){
            if(separate(v[0])){header=0x05;payload=reference(v[0]);}
            else{payload=v[0];z.data+=v[0].size();if(large || lv)header=base;}
        }else{
            ++z.multi_values;
            if(!lv && v.size()==2 && v[0].size()<256){
                header=0x18;payload.push_back(static_cast<std::uint8_t>(v[0].size()));
                payload.insert(payload.end(),v[0].begin(),v[0].end());payload.insert(payload.end(),v[1].begin(),v[1].end());
                z.data+=v[0].size()+v[1].size();
            }else{
                header=static_cast<std::uint8_t>(0x08|base);
                std::vector<Binary> parts;std::vector<bool> separated;
                for(const auto& value:v){
                    if(separate(value)){parts.push_back(reference(value));separated.push_back(true);}
                    else{parts.push_back(value);separated.push_back(false);z.data+=value.size();}
                }
                std::size_t at=parts.size()*2;
                for(std::size_t i=0;i<parts.size();++i){check(at<0x8000,-1026);put_le(payload,at|(separated[i]?0x8000:0),2);at+=parts[i].size();}
                for(const auto& part:parts)payload.insert(payload.end(),part.begin(),part.end());
                check(payload.size()<0x8000,-1026);
            }
        }
        if(header){f.data.push_back(*header);if(!large)f.flags|=0x4000;}
        f.data.insert(f.data.end(),payload.begin(),payload.end());
        z.overhead+=4+(header?1:0);
        fields.push_back(std::move(f));
    }
    if(!fields.empty()){
        const auto mask=large?0x7fffU:0x1fffU;
        std::size_t at=fields.size()*4;
        Binary data;
        for(const auto& f:fields){
            check(at<=mask,-1026);
            put_le(out,f.fid,2);put_le(out,at|f.flags,2);at+=f.data.size();
            data.insert(data.end(),f.data.begin(),f.data.end());
        }
        check(at<=mask+1,-1026);
        out.insert(out.end(),data.begin(),data.end());
    }
    return out;
}
std::size_t header_size(std::uint32_t page_size){return page_size>8192?80:40;}
// 葉節點可容納的記錄位元組（扣掉頁首、兩個 tag、根頁空間標頭、鍵長與鍵）。
std::size_t record_limit(std::uint32_t page_size,std::size_t key){return page_size-header_size(page_size)-8-16-2-key;}
std::size_t key_room(const TableDef& t){const auto* x=t.primary();return x?x->key_most:4;}
// 先以 1023 位元組為分離門檻；放不下時分離全部長值；仍放不下：-1026。
Binary encode_fit(const TableDef& t,const Record& r,std::uint32_t page_size,LongValues* lvs,std::size_t key,RecordSize* size){
    const auto limit=record_limit(page_size,key);
    const auto mark=lvs?lvs->values.size():0;const auto next=lvs?lvs->next:0;
    RecordSize first;auto out=encode_record(t,r,page_size,lvs,1023,&first);
    if(out.size()<=limit){if(size)*size=first;return out;}
    if(lvs){lvs->values.resize(mark);lvs->next=next;}
    RecordSize second;LongValues scratch;out=encode_record(t,r,page_size,lvs?lvs:&scratch,0,&second);
    check(out.size()<=limit,-1026);   // JET_errRecordTooBig
    if(size)*size=second;
    return out;
}
}
std::uint32_t long_value_chunk(std::uint32_t page_size){return page_size-static_cast<std::uint32_t>(header_size(page_size))-42;}
RecordSize record_size(const TableDef& t,const Record& r,std::uint32_t page_size){
    RecordSize size;LongValues lvs;(void)encode_fit(t,r,page_size,&lvs,key_room(t),&size);return size;}
void check_record_fits(const TableDef& t,const Record& r,std::uint32_t page_size){LongValues lvs;(void)encode_fit(t,r,page_size,&lvs,key_room(t),nullptr);}

// ======== 目錄 ========
namespace {
constexpr std::pair<std::uint32_t,std::uint32_t> field_flags[]={{4,1},{8,2},{0x10,4},{0x400,8},{0x800,0x20},{0x4000,0x40},{0x8000,0x80},{0x20000,0x200},{0x80000,0x1000},{0x100000,0x2000}};
std::uint32_t public_column_flags(std::uint32_t stored,std::uint32_t id){
    std::uint32_t flags=(id&0xffffU)<128?column_fixed:(id&0xffffU)>=256?column_tagged:0U;
    for(const auto [pub,raw]:field_flags)if(stored&raw)flags|=pub;
    return flags;
}
std::uint32_t stored_column_flags(const ColumnDef& c){
    std::uint32_t flags=0;for(const auto [pub,raw]:field_flags)if(c.flags&pub)flags|=raw;
    if(c.default_value)flags|=0x10;
    return flags;
}
std::uint32_t public_index_flags(const Index& x){
    std::uint32_t f=0;const auto fidb=x.fidb;
    if(fidb&0x1)f|=index_unique;
    if(x.primary)f|=index_primary|index_unique;
    const bool all=fidb&0x2,first=fidb&0x4,some=fidb&0x8;
    if(!some)f|=index_ignore_any_null;else if(!first)f|=index_ignore_first_null;else if(!all)f|=index_ignore_null;
    if(fidb&0x10)f|=index_disallow_null;
    if(fidb&0x800)f|=index_sort_nulls_high;
    if(fidb&0x2000)f|=index_cross_product;
    if(fidb&0x4000)f|=index_disallow_truncation;
    if(fidb&0x8000)f|=index_nested_table;
    if(x.idx_flags&0x2)f|=index_dotnet_guid;
    if(x.tuples)f|=index_tuples|index_tuple_limits;
    if(x.key_most!=255)f|=index_key_most;
    return f;
}
std::uint32_t stored_index_flags(const IndexDef& x,const TableDef& t){
    std::uint32_t f=0x2|0x4|0x8;
    if(x.flags&index_ignore_any_null)f&=~0xeU;else if(x.flags&index_ignore_first_null)f&=~0x6U;else if(x.flags&index_ignore_null)f&=~0x2U;
    if(x.flags&index_disallow_null)f|=0x10;
    if(x.unique())f|=0x1;
    if(x.primary())f|=0x20;
    for(const auto& seg:x.segments)if(const auto* c=t.column(seg.column)){
        if(c->flags&column_multivalued)f|=0x80;
        if(text_type(c->type) && c->codepage==1200)f|=0x40|0x400;
    }
    if(t.flags&object_template)f|=0x100;
    if(x.flags&index_sort_nulls_high)f|=0x800;
    if(x.flags&index_cross_product)f|=0x2000;
    if(x.flags&index_disallow_truncation)f|=0x4000;
    if(x.flags&index_nested_table)f|=0x8000;
    const std::uint32_t extra=0x1|((x.flags&index_dotnet_guid)?0x2U:0U);   // ExtendedColumns、DotNetGuid
    return f|(extra<<16);
}
TableDef catalog_def(){
    TableDef t;t.name="MSysObjects";t.object=2;t.flags=object_system|object_fixed_ddl;t.density=80;t.pages=20;
    const auto col=[&](std::uint32_t id,const char* name,std::uint32_t type,std::uint32_t maximum=0,std::uint32_t cp=1252){
        ColumnDef c;c.id=id;c.name=name;c.type=type;c.maximum=maximum?maximum:fixed_size(type);c.codepage=text_type(type)?cp:0;
        c.flags=id<128?column_fixed:id>=256?column_tagged:0U;
        if(id<=3)c.flags|=column_not_null;
        t.columns[id]=c;};
    col(1,"ObjidTable",coltyp_long);col(2,"Type",coltyp_short);col(3,"Id",coltyp_long);col(4,"ColtypOrPgnoFDP",coltyp_long);
    col(5,"SpaceUsage",coltyp_long);col(6,"Flags",coltyp_long);col(7,"PagesOrLocale",coltyp_long);col(8,"RootFlag",coltyp_bit);
    col(9,"RecordOffset",coltyp_short);col(10,"LCMapFlags",coltyp_long);col(11,"KeyMost",coltyp_ushort);col(12,"LVChunkMax",coltyp_long);
    col(13,"PgnoFDPLastSetTime",coltyp_longlong);
    col(128,"Name",coltyp_text,255);col(129,"Stats",coltyp_binary,255);col(130,"TemplateTable",coltyp_text,255);col(131,"DefaultValue",coltyp_binary,255);
    col(132,"KeyFldIDs",coltyp_binary,255);col(133,"VarSegMac",coltyp_binary,255);col(134,"ConditionalColumns",coltyp_binary,255);
    col(135,"TupleLimits",coltyp_binary,255);col(136,"Version",coltyp_binary,255);col(137,"SortID",coltyp_binary,255);
    col(256,"CallbackData",coltyp_long_binary,0x7fffffff);col(257,"CallbackDependencies",coltyp_long_binary,0x7fffffff);
    col(258,"SeparateLV",coltyp_long_binary,0x7fffffff);col(259,"SpaceHints",coltyp_binary,255);col(260,"SpaceDeferredLVHints",coltyp_binary,255);
    col(261,"LocaleName",coltyp_long_text,0x7fffffff,1200);
    IndexDef id;id.name="Id";id.segments={{1,false},{2,false},{3,false}};id.flags=index_primary|index_unique;id.object=2;id.density=100;
    IndexDef name;name.name="Name";name.segments={{1,false},{2,false},{128,false}};name.flags=index_unique;name.object=4;name.density=80;
    IndexDef root;root.name="RootObjects";root.segments={{8,false},{128,false}};root.flags=index_unique|index_ignore_any_null;root.object=5;root.density=80;
    t.indexes={id,name,root};
    return t;
}
Values le_value(std::uint64_t v,unsigned n){Binary b;put_le(b,v,n);return {b};}
Values text_value(std::string_view text){return {Binary(text.begin(),text.end())};}
Record catalog_row(std::uint32_t table,std::uint16_t type,std::uint32_t id,std::uint32_t coltyp_or_pgno,std::uint32_t space,std::uint32_t flags,
                   std::uint32_t pages_or_locale,std::string_view name){
    Record r;
    r[1]=le_value(table,4);r[2]=le_value(type,2);r[3]=le_value(id,4);r[4]=le_value(coltyp_or_pgno,4);r[5]=le_value(space,4);
    r[6]=le_value(flags,4);r[7]=le_value(pages_or_locale,4);
    for(std::uint32_t fid=8;fid<=13;++fid)r[fid]={};   // 明確 NULL：每列都寫滿 13 個固定欄位
    r[128]=text_value(name);
    return r;
}
Binary segments_bytes(const std::vector<Segment>& segments,const std::vector<Condition>* conditions,const TableDef& t){
    Binary out;
    if(conditions)for(const auto& c:*conditions){
        const auto* col=t.column(c.column);
        out.push_back(static_cast<std::uint8_t>((c.must_be_null?0x20:0)|(col && col->inherited?0x80:0)));out.push_back(0);put_le(out,c.column&0xffffU,2);}
    else for(const auto& s:segments){
        const auto* col=t.column(s.column);
        out.push_back(static_cast<std::uint8_t>((s.descending?0x40:0)|(col && col->inherited?0x80:0)));out.push_back(0);put_le(out,s.column&0xffffU,2);}
    return out;
}
}

// ======== 載入 ========
namespace {
bool regenerated_system(std::string_view name){return same_name(name,"MSysObjects") || same_name(name,"MSysObjectsShadow");}
}
Store load(const Database& db,const SortKey& sort){
    Store s;s.page_size=db.page_size;
    const auto h=std::span<const std::uint8_t>(*db.bytes).subspan(db.backup_header?db.page_size:0,db.page_size);
    s.header.random=static_cast<std::uint32_t>(get_le(h,24,4));
    std::copy_n(h.begin()+28,8,s.header.created.begin());std::copy_n(h.begin()+36,16,s.header.computer.begin());
    s.header.dbtime=get_le(h,16,8);s.header.raw.assign(h.begin(),h.end());
    if(db.version)s.header.create_version=db.version;
    if(db.revision)s.header.create_update=db.revision;
    std::uint32_t last_object=std::max<std::uint32_t>(5,static_cast<std::uint32_t>(get_le(h,212,4)));
    for(const auto& [name,t]:db.tables){
        last_object=std::max(last_object,t.object);
        for(const auto& x:t.indexes)last_object=std::max(last_object,x.object);
        if(regenerated_system(name))continue;
        Table out;auto& def=out.def;
        def.name=name;def.template_name=t.template_name;def.object=t.object;def.pages=t.pages?t.pages:1;def.density=t.density?t.density:80;def.flags=t.flags;
        def.callback=t.callback;def.callback_types=t.callback_types;
        for(const auto& [id,c]:t.columns){
            ColumnDef d;d.id=id;d.type=c.type;d.maximum=c.maximum;d.flags=public_column_flags(c.flags,id);d.codepage=c.codepage;d.name=c.name;
            d.default_value=c.default_value;d.callback=c.callback;d.callback_data=c.callback_data;d.inherited=c.inherited;
            def.columns.emplace(id,std::move(d));
        }
        for(const auto& x:t.indexes){
            IndexDef d;d.name=x.name;d.flags=public_index_flags(x);d.lcid=x.lcid?x.lcid:0x409;d.map_flags=x.map_flags?x.map_flags:0x30401;
            d.key_most=x.key_most?x.key_most:255;d.var_seg_mac=x.var_seg_mac;d.density=x.density?x.density:80;d.object=x.object;
            d.tuples=x.tuples;d.inherited=x.inherited;
            for(const auto& seg:x.segments)d.segments.push_back({seg.column,seg.descending});
            for(const auto& c:x.conditions)d.conditions.push_back({c.column,c.must_be_null});
            def.indexes.push_back(std::move(d));
        }
        // 長值樹：根（4 位元組鍵）記錄大小；區塊（8 位元組鍵）依偏移。
        // 長值樹只走一次（依鍵排序）；與解析器相同：根的鍵是參照位元組反轉（大端序 LID），區塊鍵再加 4 位元組偏移。
        std::vector<std::pair<Binary,std::span<const std::uint8_t>>> lv_nodes;
        if(t.long_root)for(const auto& row:tree_rows(db,t.long_root))lv_nodes.emplace_back(row.key,row_bytes(db,row));
        const auto long_value=[&](const Binary& reference){
            check(reference.size()==4 || reference.size()==8,-1206);
            const Binary key(reference.rbegin(),reference.rend());
            auto it=std::lower_bound(lv_nodes.begin(),lv_nodes.end(),key,[](const auto& node,const Binary& k){return node.first<k;});
            check(it!=lv_nodes.end() && it->first==key && it->second.size()>=8,-1526);   // JET_errLVCorrupted
            const auto size=static_cast<std::uint32_t>(get_le(it->second,4,4));
            std::map<std::uint32_t,std::span<const std::uint8_t>> chunks;
            for(++it;it!=lv_nodes.end() && it->first.size()==key.size()+4 && std::equal(key.begin(),key.end(),it->first.begin());++it){
                std::uint32_t offset=0;for(std::size_t i=key.size();i<it->first.size();++i)offset=(offset<<8)|it->first[i];
                check(chunks.emplace(offset,it->second).second,-1526);
            }
            Binary out;out.reserve(size);
            for(auto chunk=chunks.begin();chunk!=chunks.end();++chunk){
                check(chunk->first==out.size(),-1526);
                const auto next=std::next(chunk);const auto end=next==chunks.end()?size:next->first;check(end>=chunk->first && end<=size,-1526);
                const auto expected=end-chunk->first;
                const auto part=chunk->second.size()==expected?Binary(chunk->second.begin(),chunk->second.end()):decompress(chunk->second,expected);
                check(part.size()==expected,-1526);out.insert(out.end(),part.begin(),part.end());
            }
            check(out.size()==size,-1526);
            return out;
        };
        std::uint32_t max_dbk=0;
        for(const auto& row:rows(db,t)){
            Record r;
            for(const auto& [id,c]:t.columns){
                const auto cell=stored_cell(db,t,row,id);if(!cell)continue;
                Values values;
                if(!cell->is_null)for(const auto& v:cell->values)values.push_back(v.separated?long_value(v.bytes):esent::value(db,t,v));
                r[id]=std::move(values);
                if((def.columns.at(id).flags&column_autoincrement) && !r[id].empty())
                    out.autoincrement=std::max<std::uint64_t>(out.autoincrement,get_le(r[id][0],0,fixed_size(c.type)==8?8:4));
            }
            Binary bookmark=row.key;
            if(def.primary()){
                try{auto keys=index_keys(def,*def.primary(),r,sort);if(keys.size()==1 && !out.rows.contains(keys[0]))bookmark=std::move(keys[0]);}
                catch(const JetError&){}
            }else if(row.key.size()==4){
                std::uint32_t dbk=0;for(const auto b:row.key)dbk=(dbk<<8)|b;max_dbk=std::max(max_dbk,dbk);
            }
            check(!out.rows.contains(bookmark),-1206);
            Row stored;stored.history.push_back({0,std::move(r)});
            out.rows.emplace(std::move(bookmark),std::move(stored));
        }
        out.next_dbk=max_dbk+1;
        s.tables.emplace(name,std::move(out));
    }
    s.next_object=last_object+1;
    return s;
}
Store create(std::uint32_t page_size,const Header& header){
    check(page_size==2048 || page_size==4096 || page_size==8192 || page_size==16384 || page_size==32768,-1213);
    Store s;s.page_size=page_size;s.header=header;return s;
}

// ======== 寫回 ========
namespace {
struct Writer {
    std::uint32_t page_size{};std::size_t header{};bool large{};std::uint64_t dbtime{};
    std::map<std::uint32_t,Binary> pages;std::uint32_t next{34};
    Binary& page(std::uint32_t pgno,std::uint32_t object,std::uint32_t flags){
        auto& p=pages[pgno];p.assign(page_size,0);
        set_le(p,8,dbtime,8);set_le(p,24,object,4);set_le(p,36,flags|0x2000U,4);if(large)set_le(p,64,pgno,8);
        return p;
    }
    std::size_t capacity(std::size_t external)const{return page_size-header-4-external;}
    void fill(Binary& p,const Binary& external,const std::vector<Binary>& nodes)const{
        std::size_t at=header;
        const auto tag=[&](std::size_t i,std::size_t size,std::size_t offset){const auto t=page_size-(i+1)*4;set_le(p,t,size,2);set_le(p,t+2,offset-header,2);};
        std::copy(external.begin(),external.end(),p.begin()+static_cast<std::ptrdiff_t>(at));tag(0,external.size(),at);at+=external.size();
        for(std::size_t i=0;i<nodes.size();++i){
            std::copy(nodes[i].begin(),nodes[i].end(),p.begin()+static_cast<std::ptrdiff_t>(at));tag(i+1,nodes[i].size(),at);at+=nodes[i].size();}
        const auto count=nodes.size()+1;
        check(at+count*4<=page_size,-1026);
        set_le(p,28,page_size-at-count*4,2);set_le(p,32,at-header,2);set_le(p,34,count,2);
    }
};
Binary node_of(const Binary& key,const Binary& data){Binary n;put_le(n,key.size(),2);n.insert(n.end(),key.begin(),key.end());n.insert(n.end(),data.begin(),data.end());return n;}
Binary space_header(std::uint32_t primary,std::uint32_t parent,bool unique,std::uint32_t oe){
    Binary h;put_le(h,primary,4);put_le(h,parent,4);put_le(h,1U|(unique?2U:0U),4);put_le(h,oe,4);return h;}
std::vector<std::pair<std::uint32_t,std::uint32_t>> extents(std::vector<std::uint32_t> pages){
    std::sort(pages.begin(),pages.end());std::vector<std::pair<std::uint32_t,std::uint32_t>> out;
    for(const auto p:pages){if(!out.empty() && out.back().first+out.back().second==p)++out.back().second;else out.push_back({p,1});}
    return out;
}
// OE／AE 樹：鍵為範圍最後一頁（大端序），資料為頁數。
void space_tree(Writer& w,std::uint32_t pgno,std::uint32_t object,const std::vector<std::pair<std::uint32_t,std::uint32_t>>& list){
    std::vector<Binary> nodes;
    for(const auto& [first,count]:list){Binary key,data;put_be(key,first+count-1,4);put_le(data,count,4);nodes.push_back(node_of(key,data));}
    auto& p=w.page(pgno,object,0x23);w.fill(p,{},nodes);
}
// 依序的節點寫成 B 樹；root 已配置，其他頁從 w.next 起配置並記入 owned。
void build_tree(Writer& w,std::uint32_t object,std::uint32_t root,std::uint32_t flags,const Binary& external,
                const std::vector<std::pair<Binary,Binary>>& records,std::vector<std::uint32_t>& owned){
    std::vector<Binary> nodes,firsts;const bool non_unique=flags&0x400U;
    for(const auto& [k,d]:records){
        nodes.push_back(node_of(k,d));
        Binary first=k;if(non_unique)first.insert(first.end(),d.begin(),d.end());
        firsts.push_back(std::move(first));
    }
    const auto cost=[](const std::vector<Binary>& list){std::size_t n=0;for(const auto& x:list)n+=x.size()+4;return n;};
    if(cost(nodes)<=w.capacity(external.size())){auto& p=w.page(root,object,0x3U|flags);w.fill(p,external,nodes);return;}
    struct Child {Binary first;std::uint32_t pgno{};};
    const auto pack=[&](const std::vector<Binary>& level,const std::vector<Binary>& level_firsts,std::uint32_t page_flags){
        std::vector<std::vector<Binary>> contents;std::vector<Binary> heads;std::size_t i=0;
        while(i<level.size()){
            std::vector<Binary> chunk;std::size_t used=0;heads.push_back(level_firsts[i]);
            while(i<level.size() && used+level[i].size()+4<=w.capacity(0)){used+=level[i].size()+4;chunk.push_back(level[i]);++i;}
            check(!chunk.empty(),-1026);
            contents.push_back(std::move(chunk));
        }
        std::vector<Child> out;std::vector<std::uint32_t> numbers;
        for(std::size_t j=0;j<contents.size();++j){numbers.push_back(w.next++);owned.push_back(numbers.back());}
        for(std::size_t j=0;j<contents.size();++j){
            auto& p=w.page(numbers[j],object,page_flags);
            set_le(p,16,j?numbers[j-1]:0,4);set_le(p,20,j+1<numbers.size()?numbers[j+1]:0,4);
            w.fill(p,{},contents[j]);out.push_back({heads[j],numbers[j]});
        }
        return out;
    };
    auto children=pack(nodes,firsts,0x2U|flags);
    bool parent_of_leaf=true;
    for(;;){
        std::vector<Binary> branch,branch_firsts;
        for(std::size_t j=0;j<children.size();++j){
            // 子頁 j 的鍵都小於下一個子頁的第一個鍵；最後一個分隔鍵為空（無上限）。
            const auto key=j+1<children.size()?children[j+1].first:Binary{};
            Binary data;put_le(data,children[j].pgno,4);branch.push_back(node_of(key,data));branch_firsts.push_back(children[j].first);
        }
        const std::uint32_t level_flags=(parent_of_leaf?0x4U:0U)|flags;
        if(cost(branch)<=w.capacity(external.size())){auto& p=w.page(root,object,0x1U|level_flags);w.fill(p,external,branch);return;}
        children=pack(branch,branch_firsts,level_flags);parent_of_leaf=false;
    }
}
void checksum(Writer& w){
    for(auto& [pgno,p]:w.pages){
        if(!w.large){set_le(p,0,block_checksum(p,pgno,true),8);continue;}
        const std::size_t block=w.page_size<=16384?4096:8192;
        for(std::size_t i=1;i*block<p.size();++i)set_le(p,40+(i-1)*8,block_checksum(std::span<const std::uint8_t>(p).subspan(i*block,block),pgno,false),8);
        set_le(p,0,block_checksum(std::span<const std::uint8_t>(p).first(block),pgno,true),8);
    }
}
}
Binary serialize(const Store& s,const SerializeOptions& o,const SortKey& sort){
    Writer w;w.page_size=s.page_size;w.large=s.page_size>8192;w.header=header_size(s.page_size);w.dbtime=s.header.dbtime+1;
    const auto catalog=catalog_def();
    std::uint32_t next_object=std::max<std::uint32_t>(s.next_object,6);
    for(const auto& [name,t]:s.tables){
        if(t.temporary)continue;
        next_object=std::max(next_object,t.def.object+1);
        for(const auto& x:t.def.indexes)next_object=std::max(next_object,x.object+1);
    }
    std::vector<Record> rows;   // 目錄列
    std::uint32_t last_object=5;
    const auto chunk=long_value_chunk(s.page_size);
    // ---- 使用者資料表 ----
    for(const auto& [name,t]:s.tables){
        if(t.temporary)continue;
        const auto& def=t.def;last_object=std::max(last_object,def.object);
        const auto root=w.next;w.next+=3;std::vector<std::uint32_t> owned{root,root+1,root+2};
        LongValues lvs;std::vector<std::pair<Binary,Binary>> records;std::vector<std::pair<Binary,const Record*>> committed;
        for(const auto& [bookmark,row]:t.rows){
            if(row.history.empty() || !row.history.back().record)continue;
            const auto& r=*row.history.back().record;
            records.emplace_back(bookmark,encode_fit(def,r,s.page_size,&lvs,bookmark.size(),nullptr));
            committed.emplace_back(bookmark,&r);
        }
        const bool unique_tree=true;
        build_tree(w,def.object,root,0x800,space_header(3,1,unique_tree,root+1),records,owned);
        space_tree(w,root+1,def.object,extents(owned));space_tree(w,root+2,def.object,{});
        // 目錄：資料表
        auto table_row=catalog_row(def.object,1,def.object,root,def.density,def.flags,def.pages,def.name);
        table_row[8]=le_value(1,1);table_row[12]=le_value(chunk,4);
        if(!def.template_name.empty())table_row[130]=text_value(def.template_name);
        rows.push_back(std::move(table_row));
        // 欄位
        const auto layout=fixed_layout(def);
        for(const auto& [id,c]:def.columns){
            if(c.inherited)continue;
            const auto maximum=(id<128)?column_bytes(c):c.maximum;
            auto r=catalog_row(def.object,2,id,c.type,maximum,stored_column_flags(c),c.codepage,c.name);
            if(id<128)r[9]=le_value(layout.at(id),2);
            if(c.default_value)r[131]={*c.default_value};
            if(!c.callback.empty())r[130]=text_value(c.callback);
            if(!c.callback_data.empty())r[256]={c.callback_data};
            rows.push_back(std::move(r));
        }
        // 索引
        for(const auto& x:def.indexes){
            if(x.inherited)continue;
            std::uint32_t object=x.object,index_root=root;
            if(!x.primary()){
                if(!object || object<=5)object=next_object++;
                index_root=w.next;w.next+=3;std::vector<std::uint32_t> index_owned{index_root,index_root+1,index_root+2};
                std::vector<std::pair<Binary,Binary>> entries;
                for(const auto& [bookmark,r]:committed)for(auto& key:index_keys(def,x,*r,sort))entries.emplace_back(std::move(key),bookmark);
                std::sort(entries.begin(),entries.end());
                build_tree(w,object,index_root,0x40U|(x.unique()?0U:0x400U)|0x800U,space_header(3,root,x.unique(),index_root+1),entries,index_owned);
                space_tree(w,index_root+1,object,extents(index_owned));space_tree(w,index_root+2,object,{});
            }else object=def.object;
            last_object=std::max(last_object,object);
            auto r=catalog_row(def.object,3,object,index_root,x.density,stored_index_flags(x,def),x.lcid,x.name);
            r[10]=le_value(x.map_flags,4);r[11]=le_value(x.key_most,2);
            r[132]={segments_bytes(x.segments,nullptr,def)};
            if(x.var_seg_mac)r[133]=le_value(x.var_seg_mac,2);
            if(!x.conditions.empty())r[134]={segments_bytes({},&x.conditions,def)};
            if(x.tuples){Binary b;for(const auto v:*x.tuples)put_le(b,v,4);r[135]={b};}
            rows.push_back(std::move(r));
        }
        // 長值
        if(!lvs.values.empty()){
            const auto object=next_object++;last_object=std::max(last_object,object);
            const auto lv_root=w.next;w.next+=3;std::vector<std::uint32_t> lv_owned{lv_root,lv_root+1,lv_root+2};
            std::vector<std::pair<Binary,Binary>> nodes;
            for(const auto& [lid,value]:lvs.values){
                Binary key,data;put_be(key,lid,4);put_le(data,1,4);put_le(data,value->size(),4);nodes.emplace_back(key,data);
                for(std::size_t at=0;at<value->size();at+=chunk){
                    Binary k=key;put_be(k,at,4);
                    nodes.emplace_back(std::move(k),Binary(value->begin()+static_cast<std::ptrdiff_t>(at),value->begin()+static_cast<std::ptrdiff_t>(std::min<std::size_t>(value->size(),at+chunk))));
                }
            }
            build_tree(w,object,lv_root,0x80,space_header(3,root,true,lv_root+1),nodes,lv_owned);
            space_tree(w,lv_root+1,object,extents(lv_owned));space_tree(w,lv_root+2,object,{});
            rows.push_back(catalog_row(def.object,4,object,lv_root,100,0,0,"LV"));
        }
        if(!def.callback.empty()){
            auto r=catalog_row(def.object,5,def.object,0,0,def.callback_types,0,def.callback);
            r[130]=text_value(def.callback);rows.push_back(std::move(r));
        }
    }
    // ---- 系統資料表本身的目錄列 ----
    for(const auto& [object,root,name]:{std::tuple<std::uint32_t,std::uint32_t,const char*>{2,4,"MSysObjects"},{3,24,"MSysObjectsShadow"}}){
        auto table_row=catalog_row(object,1,object,root,80,object_system|object_fixed_ddl,20,name);
        table_row[8]=le_value(1,1);table_row[12]=le_value(chunk,4);rows.push_back(std::move(table_row));
        const auto layout=fixed_layout(catalog);
        for(const auto& [id,c]:catalog.columns){
            auto r=catalog_row(object,2,id,c.type,id<128?column_bytes(c):c.maximum,stored_column_flags(c),c.codepage,c.name);
            if(id<128)r[9]=le_value(layout.at(id),2);
            rows.push_back(std::move(r));
        }
        for(const auto& x:catalog.indexes){
            if(object==3 && !x.primary())continue;
            const auto index_object=x.primary()?object:x.object;
            const auto index_root=x.primary()?root:(x.object==4?7U:10U);
            auto r=catalog_row(object,3,index_object,index_root,x.density,stored_index_flags(x,catalog),x.lcid,x.name);
            r[10]=le_value(x.map_flags,4);r[11]=le_value(x.key_most,2);r[132]={segments_bytes(x.segments,nullptr,catalog)};
            rows.push_back(std::move(r));
        }
    }
    // ---- 目錄樹（pgno 4）、Name（7）、RootObjects（10）、Shadow（24） ----
    std::vector<std::pair<Binary,Binary>> catalog_records;std::vector<std::pair<Binary,const Record*>> keyed;
    for(const auto& r:rows){
        Binary key;for(const auto& seg:catalog.indexes[0].segments)append_segment(key,catalog.columns.at(seg.column),catalog.indexes[0],seg,r.at(seg.column)[0],sort);
        keyed.emplace_back(key,&r);
    }
    std::sort(keyed.begin(),keyed.end(),[](const auto& a,const auto& b){return a.first<b.first;});
    for(std::size_t i=1;i<keyed.size();++i)check(keyed[i-1].first!=keyed[i].first,-1220);   // JET_errCatalogCorrupted
    for(const auto& [key,r]:keyed)catalog_records.emplace_back(key,encode_record(catalog,*r,s.page_size,nullptr,~std::size_t{0},nullptr));
    std::vector<std::uint32_t> mso_owned{4,5,6};
    build_tree(w,2,4,0x800,space_header(3,1,true,5),catalog_records,mso_owned);
    space_tree(w,5,2,extents(mso_owned));space_tree(w,6,2,{});
    for(const auto& [object,root]:{std::pair<std::uint32_t,std::uint32_t>{4,7},{5,10}}){
        const auto& x=catalog.indexes[object==4?1:2];
        std::vector<std::pair<Binary,Binary>> entries;
        for(const auto& [bookmark,r]:keyed)for(auto& key:index_keys(catalog,x,*r,sort))entries.emplace_back(std::move(key),bookmark);
        std::sort(entries.begin(),entries.end());
        for(std::size_t i=1;i<entries.size();++i)check(entries[i-1].first!=entries[i].first,-1220);
        std::vector<std::uint32_t> owned{root,root+1,root+2};
        build_tree(w,object,root,0x840,space_header(3,4,true,root+1),entries,owned);
        space_tree(w,root+1,object,extents(owned));space_tree(w,root+2,object,{});
    }
    std::vector<std::uint32_t> shadow_owned{24,25,26};
    build_tree(w,3,24,0x800,space_header(3,1,true,25),catalog_records,shadow_owned);
    space_tree(w,25,3,extents(shadow_owned));space_tree(w,26,3,{});
    // ---- 資料庫根（pgno 1）：擁有全部頁，可用＝未配置的頁 ----
    // 擴充的頁為可用空間（零頁）。以 64 位元計算檔案大小：超過剖析器上限的檔案無法再讀回（JET_errOutOfDatabaseSpace）。
    const auto last64=std::max<std::uint64_t>(w.next-1,o.minimum_pages);
    check((last64+2)*s.page_size<=esent::default_limit,-1012);
    const auto last=static_cast<std::uint32_t>(last64);
    {auto& p=w.page(1,1,0x3);w.fill(p,space_header(last,0,true,2),{});}
    std::vector<std::uint32_t> free_pages;for(std::uint32_t pgno=1;pgno<=last;++pgno)if(pgno>3 && !w.pages.contains(pgno))free_pages.push_back(pgno);
    space_tree(w,2,1,{{1,last}});space_tree(w,3,1,extents(free_pages));
    checksum(w);
    // ---- 標頭（主與備援相同） ----
    Binary header=s.header.raw.size()==s.page_size?s.header.raw:Binary(s.page_size,0);
    set_le(header,4,0x89abcdefU,4);set_le(header,8,s.header.create_version,4);set_le(header,12,0,4);set_le(header,16,w.dbtime,8);
    set_le(header,24,s.header.random,4);std::copy(s.header.created.begin(),s.header.created.end(),header.begin()+28);
    std::copy(s.header.computer.begin(),s.header.computer.end(),header.begin()+36);
    set_le(header,52,3,4);   // JET_dbstateCleanShutdown
    std::copy(o.now.begin(),o.now.end(),header.begin()+64);std::copy(o.now.begin(),o.now.end(),header.begin()+72);
    std::copy(o.now.begin(),o.now.end(),header.begin()+88);
    set_le(header,212,std::max(last_object,next_object-1),4);
    for(unsigned i=0;i<4;++i)set_le(header,216+i*4,o.os_version[i],4);
    set_le(header,232,s.header.create_update,4);set_le(header,236,s.page_size,4);
    set_le(header,0,header_checksum(header),4);
    Binary file(static_cast<std::size_t>(last+2)*s.page_size,0);
    std::copy(header.begin(),header.end(),file.begin());std::copy(header.begin(),header.end(),file.begin()+s.page_size);
    for(const auto& [pgno,p]:w.pages)std::copy(p.begin(),p.end(),file.begin()+static_cast<std::ptrdiff_t>(static_cast<std::size_t>(pgno+1)*s.page_size));
    return file;
}
}
