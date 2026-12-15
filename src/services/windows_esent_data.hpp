#pragma once
// ESE 資料存取的共用語義：游標項目、移動／搜尋／索引範圍、欄位讀取與準備更新。同步入口與協程入口共用，
// 資料都在 Document::store（或暫存資料表的 EsentState::temp），讀取依工作階段的快照檢視。
#include "windows_esent_state.hpp"
#include "windows_locale_data.hpp"
#include "x64arm/windows_version.hpp"
#include <bit>
#include <chrono>
#include <ctime>
#include <type_traits>

namespace x64arm::ese_api {
namespace es=esent::store;
// 固定長度欄位的補齊：文字以空白（Unicode 為 0x20,0x00）、其他型別以 0；定義預設值、設定欄位與建鍵共用。
inline void pad_fixed(esent::Binary& v,const es::ColumnDef& col){
    if(es::text_type(col.type))while(v.size()<col.maximum){v.push_back(0x20);if(col.codepage==1200 && v.size()<col.maximum)v.push_back(0);}
    else v.resize(col.maximum,0);
}
using Cursor=EsentState::Cursor;
using Where=EsentState::Where;

// JET_bit* 常數（mingw 的 esent.h 缺少多數；數值依 Windows SDK）
enum : std::uint32_t {
    move_key_ne=1,
    key_new=1,key_str_limit=2,key_substr_limit=4,key_normalized=8,key_zero_length=0x10,
    key_full_start=0x100,key_full_end=0x200,key_partial_start=0x400,key_partial_end=0x800,
    seek_eq=1,seek_lt=2,seek_le=4,seek_ge=8,seek_gt=0x10,seek_set_range=0x20,seek_unique=0x40,
    range_inclusive=1,range_upper=2,range_instant=4,range_remove=8,
    set_append=1,set_overwrite=4,set_size=8,set_zero_length=0x20,set_separate=0x40,set_unique=0x80,set_unique_normalized=0x100,
    set_revert=0x200,set_intrinsic=0x400,set_uncompressed=0x10000,set_compressed=0x20000,set_contiguous=0x40000,
    retrieve_copy=1,retrieve_from_index=2,retrieve_from_bookmark=4,retrieve_tag=8,retrieve_null=0x10,retrieve_ignore_default=0x20,
    prep_insert=0,prep_replace=2,prep_cancel=3,prep_replace_no_lock=4,prep_insert_copy=5,prep_insert_copy_delete=7,prep_read_only_copy=8,
    tt_indexed=1,tt_unique=2,tt_updatable=4,tt_scrollable=8,tt_nulls_high=0x10,tt_error_on_duplicate=0x20,tt_forward_only=0x40,tt_intrinsic=0x80,tt_dotnet_guid=0x100,
};

// 文字索引鍵：與 LCMapStringW(LCMAP_SORTKEY) 同一個 ICU 後端。
inline const es::SortKey& sort_key(){
    static const es::SortKey key=[](std::u16string_view text,std::uint32_t lcid,std::uint32_t flags)->std::optional<esent::Binary>{
        return windows_nls_sort_key(std::u16string(text),lcid?lcid:0x409U,flags|0x400U);};
    return key;
}

// 物件名稱以目錄中的位元組（字碼頁 1252）保存；A／W 入口在這裡轉換。
inline std::string catalog_name(std::u16string_view text){bool lossy=false;auto out=utf16_to_cp1252(text,'?',lossy);require(!lossy,-1002);return out;}
inline std::u16string display_name(std::string_view name){return cp1252_to_utf16(name);}
// ESE 名稱規則：1～64 字元、不以空白開頭、沒有控制字元與 ! . [ ]
inline std::string valid_name(std::u16string_view text){
    require(!text.empty() && text.size()<=64 && text.front()!=u' ',-1002);
    for(const auto ch:text)require(ch>=0x20 && ch!=u'!' && ch!=u'.' && ch!=u'[' && ch!=u']',-1002);
    return catalog_name(text);
}
inline es::Store& store_of(EsentState& b,std::uint32_t database){
    if(!database)return b.temp;
    const auto it=b.documents.find(database);require(it!=b.documents.end(),-1010);return it->second.store;
}
inline es::Table& table_of(EsentState& b,const Cursor& c){
    auto& s=store_of(b,c.database);const auto it=s.tables.find(c.table);require(it!=s.tables.end(),-1310);return it->second;
}
inline es::View view_of(const EsentState& b,std::uint64_t sid){
    const auto& s=b.sessions.at(sid);return {sid,s.transaction_level?s.snapshot:UINT64_MAX};
}
// 進行中交易的最小快照（舊版本可回收的界線）。
inline std::uint64_t oldest_snapshot(const EsentState& b){
    std::uint64_t oldest=UINT64_MAX;for(const auto& [id,s]:b.sessions)if(s.transaction_level)oldest=std::min(oldest,s.snapshot);return oldest;
}
inline const es::IndexDef* index_of(const es::Table& t,const Cursor& c){
    if(c.index.empty())return t.def.primary();
    const auto* x=t.def.index(c.index);require(x!=nullptr,-1404);return x;
}
inline std::string index_name(const es::Table& t,const Cursor& c){
    if(!c.index.empty())return c.index;const auto* p=t.def.primary();return p?p->name:std::string{};
}
inline const es::ColumnDef& column_of(const es::TableDef& t,std::uint32_t id){const auto* c=t.column(id);require(c!=nullptr,-1507);return *c;}

// ======== 暫存資料表 ========
// 資訊清單、交集結果與 JetOpenTempTable 放在 EsentState::temp，游標關閉時刪除。
inline std::string add_temp_table(EsentState& b,es::TableDef def){
    def.name="$temp"+std::to_string(b.next_temp++);def.object=b.temp.next_object++;
    for(auto& x:def.indexes)if(!x.object)x.object=b.temp.next_object++;
    es::Table t;t.def=std::move(def);t.temporary=true;auto name=t.def.name;b.temp.tables.insert_or_assign(name,std::move(t));return name;
}
// 引擎產生的列直接成為對所有快照可見的已提交版本。
inline void insert_committed(EsentState& b,const std::string& table,es::Record record){
    auto& t=b.temp.tables.at(table);const auto bookmark=es::bookmark_of(t,record,sort_key());
    auto& row=t.rows[bookmark];row.history.clear();row.history.push_back({0,std::move(record)});es::schema_changed(t);
}
inline std::uint64_t open_temp_cursor(EsentState& b,std::uint64_t sid,const std::string& table,std::uint32_t flags){
    EsentState::Cursor c;c.instance=b.sessions.at(sid).instance;c.session=sid;c.table=table;c.temporary=true;c.temp_flags=flags;
    c.opened_level=b.sessions.at(sid).transaction_level;
    try{return b.add_cursor(std::move(c));}catch(...){b.temp.tables.erase(table);throw;}
}

// ======== 位置 ========
inline std::int64_t lower(const Cursor& c,const esent::Binary& key,const esent::Binary& bookmark){
    const auto it=std::lower_bound(c.entries.begin(),c.entries.end(),0,[&](const es::Entry& e,int){return e.key!=key?e.key<key:e.bookmark<bookmark;});
    return it-c.entries.begin();
}
inline std::int64_t entry_count(const Cursor& c){return static_cast<std::int64_t>(c.entries.size());}
inline const es::Entry& entry(const Cursor& c,std::int64_t p){return c.entries[static_cast<std::size_t>(p)];}
inline std::uint64_t effective(const EsentState& b,const es::View& v){return std::min(v.snapshot,b.commit_clock);}
// 快取仍有效：資料表沒有新版本，且新舊檢視看到的已提交版本相同（同一有效快照，或兩者都不早於建立時的提交序號）。
inline bool fresh(const EsentState& b,const Cursor& c,const es::Table& t){
    if(!c.built || c.built_stamp!=t.stamp)return false;
    const auto now=effective(b,view_of(b,c.session));
    return now==c.built_snapshot || (c.built_snapshot>=c.built_clock && now>=c.built_clock);
}
inline void relocate(Cursor& c){
    if(c.where==Where::At || c.where==Where::Gap){
        const auto p=lower(c,c.key,c.bookmark);c.position=p;
        // 目前項目不在了：成為同一位置的間隙（以下一個項目為標記）。
        if(c.where==Where::At && !(p<entry_count(c) && entry(c,p).key==c.key && entry(c,p).bookmark==c.bookmark)){
            if(p>=entry_count(c)){c.where=Where::After;c.position=entry_count(c);}
            else{c.where=Where::Gap;c.key=entry(c,p).key;c.bookmark=entry(c,p).bookmark;}
        }else if(c.where==Where::Gap && p>=entry_count(c)){c.where=Where::After;c.position=entry_count(c);}
    }else c.position=c.where==Where::After?entry_count(c):0;
}
inline void mark_built(EsentState& b,Cursor& c,const es::Table& t){
    c.built=true;c.built_stamp=t.stamp;c.built_snapshot=effective(b,view_of(b,c.session));c.built_clock=b.commit_clock;
}
inline void refresh(EsentState& b,Cursor& c){
    const auto& t=table_of(b,c);if(fresh(b,c,t))return;
    c.entries=es::index_entries(t,index_of(t,c),view_of(b,c.session),sort_key());
    mark_built(b,c,t);relocate(c);
}
// 本游標寫入前已是最新：只更新該列在目前索引的項目，避免逐筆寫入時重建整個索引。
inline void patch(EsentState& b,Cursor& c,const es::Table& t,const esent::Binary& bookmark,const es::Record* before,const es::Record* after){
    const auto* x=index_of(t,c);
    const auto keys=[&](const es::Record* r)->std::vector<esent::Binary>{
        if(!r)return {};if(!x || x->primary())return {bookmark};return es::index_keys(t.def,*x,*r,sort_key());};
    for(const auto& k:keys(before)){
        const auto p=lower(c,k,bookmark);
        if(p<entry_count(c) && entry(c,p).key==k && entry(c,p).bookmark==bookmark)c.entries.erase(c.entries.begin()+static_cast<std::ptrdiff_t>(p));
    }
    for(auto& k:keys(after)){const auto p=lower(c,k,bookmark);c.entries.insert(c.entries.begin()+static_cast<std::ptrdiff_t>(p),es::Entry{std::move(k),bookmark});}
    mark_built(b,c,t);relocate(c);
}
inline void invalidate(Cursor& c){c.built=false;}
inline void place(Cursor& c,std::int64_t p){c.where=Where::At;c.position=p;c.key=entry(c,p).key;c.bookmark=entry(c,p).bookmark;}
inline void gap(Cursor& c,std::int64_t p){
    // 間隙以下一個項目為標記：往後移動到它，往前移動到它的前一項。
    if(p>=entry_count(c)){c.where=Where::After;c.position=entry_count(c);return;}
    c.where=Where::Gap;c.position=p;c.key=entry(c,p).key;c.bookmark=entry(c,p).bookmark;
}
inline bool in_range(const Cursor& c,const es::Entry& e){
    if(!c.range)return true;const auto cmp=es::compare_key(e.key,c.range->key);
    return c.range->upper?(c.range->inclusive?cmp<=0:cmp<0):(c.range->inclusive?cmp>=0:cmp>0);
}
inline const es::Entry& current(EsentState& b,Cursor& c){refresh(b,c);require(c.where==Where::At,-1603);return entry(c,c.position);}
inline const es::Record& current_record(EsentState& b,Cursor& c){
    const auto& e=current(b,c);const auto& t=table_of(b,c);const auto row=t.rows.find(e.bookmark);require(row!=t.rows.end(),-1603);
    const auto* r=es::visible(row->second,view_of(b,c.session));require(r!=nullptr,-1603);return *r;
}
// 讀取用的記錄：JET_bitRetrieveCopy 時為複製緩衝區。
inline const es::Record& source_record(EsentState& b,Cursor& c,bool copy){
    if(copy && c.update)return c.update->record;return current_record(b,c);
}

inline std::int32_t move(EsentState& b,Cursor& c,std::int32_t delta,std::uint32_t grbit){
    require(!(grbit&~move_key_ne),-900);
    if(c.temporary && (c.temp_flags&tt_forward_only) && (delta==INT32_MAX || (delta<0 && delta!=INT32_MIN)))require(false,-1702);   // JET_errInvalidOnSort
    refresh(b,c);const auto n=entry_count(c);std::int64_t target{};
    if(delta==INT32_MIN){c.range.reset();target=0;}
    else if(delta==INT32_MAX){c.range.reset();target=n-1;}
    else if(!delta)return c.where==Where::At?0:-1603;
    else{
        std::int64_t at{};
        switch(c.where){
        case Where::At:at=c.position;break;
        case Where::Gap:at=delta>0?c.position-1:c.position;break;
        case Where::Before:at=-1;break;
        case Where::After:at=n;break;
        }
        if(grbit&move_key_ne){
            // 跳過與目前鍵相同的項目（多值索引的同一列等）
            const int step=delta>0?1:-1;target=at;
            for(std::int64_t k=0;k<(delta>0?std::int64_t{delta}:-std::int64_t{delta});++k){
                const auto from=target;target+=step;
                if(from>=0 && from<n)while(target>=0 && target<n && entry(c,target).key==entry(c,from).key)target+=step;
            }
        }else target=at+delta;
    }
    if(target<0){c.where=Where::Before;c.position=0;return -1603;}
    if(target>=n){c.where=Where::After;c.position=n;return -1603;}
    if(!in_range(c,entry(c,target))){
        // 離開索引範圍：停在範圍外第一項之前（往後）或之後（往前），範圍保留。
        if(delta>0)gap(c,target);else gap(c,target+1);
        return -1603;
    }
    place(c,target);return 0;
}

// ======== 搜尋鍵 ========
inline void make_key(EsentState& b,Cursor& c,const esent::Binary* data,std::uint32_t grbit){
    const auto& t=table_of(b,c);const auto* x=index_of(t,c);require(x!=nullptr,-1515);   // JET_errNoCurrentIndex
    require(!(grbit&~0xf1fU),-900);
    if(grbit&key_normalized){
        require(data && data->size()<=x->key_most+1U,-1003);
        c.search=Cursor::Search{*data,static_cast<std::uint32_t>(x->segments.size()),data->size()>x->key_most};return;
    }
    if(grbit&key_new)c.search=Cursor::Search{};else require(c.search.has_value(),-1608);   // JET_errKeyNotMade
    auto& s=*c.search;require(s.segments<x->segments.size(),-1516);   // JET_errKeyIsMade
    const auto wild=grbit&0xf00U;require(std::popcount(wild)<=1 && !(wild && (grbit&(key_str_limit|key_substr_limit))),-900);
    const auto& seg=x->segments[s.segments];const auto& col=column_of(t.def,seg.column);
    std::optional<esent::Binary> value;
    if(data && (!data->empty() || (grbit&key_zero_length))){
        auto v=*data;
        if(const auto fixed=es::fixed_size(col.type)){require(v.size()==fixed,-1047);}
        else if(col.flags&es::column_fixed){
            require(v.size()<=col.maximum,-1047);
            pad_fixed(v,col);
        }
        value=std::move(v);
    }
    const bool binary=col.type==es::coltyp_binary || col.type==es::coltyp_long_binary;
    if(wild&(key_partial_start|key_partial_end))require(es::text_type(col.type) || binary,-900);
    const bool partial=(wild&(key_partial_start|key_partial_end)) || ((grbit&(key_str_limit|key_substr_limit)) && (es::text_type(col.type) || binary));
    es::append_segment(s.bytes,col,*x,es::Segment{seg.column,seg.descending},value,sort_key(),partial && value?2U:0U);
    ++s.segments;
    if(wild&(key_full_end|key_partial_end) || (grbit&(key_str_limit|key_substr_limit))){s.bytes.push_back(0xff);s.wildcard=true;}
    else if(wild)s.wildcard=true;
    const auto most=x->key_most+(s.wildcard?1U:0U);if(s.bytes.size()>most)s.bytes.resize(most);
}

inline std::int32_t seek(EsentState& b,Cursor& c,std::uint32_t grbit){
    const auto kind=grbit&0x1fU;
    require(!(grbit&~0x7fU) && std::popcount(kind)==1 && (!(grbit&(seek_set_range|seek_unique)) || kind==seek_eq),-900);
    require(c.search.has_value(),-1608);
    const auto key=std::move(c.search->bytes);c.search.reset();c.range.reset();
    refresh(b,c);const auto n=c.entries.size();
    const auto first=static_cast<std::size_t>(std::partition_point(c.entries.begin(),c.entries.end(),[&](const es::Entry& e){return es::compare_key(e.key,key)<0;})-c.entries.begin());
    const auto after=static_cast<std::size_t>(std::partition_point(c.entries.begin(),c.entries.end(),[&](const es::Entry& e){return es::compare_key(e.key,key)<=0;})-c.entries.begin());
    std::int64_t target=-1;std::int32_t result=0;
    if(kind==seek_eq){if(first<after){target=static_cast<std::int64_t>(first);if((grbit&seek_unique) && after-first==1)result=345;}}   // JET_wrnUniqueKey
    else if(kind==seek_ge){if(first<n){target=static_cast<std::int64_t>(first);result=first<after?0:1039;}}                       // JET_wrnSeekNotEqual
    else if(kind==seek_gt){if(after<n){target=static_cast<std::int64_t>(after);result=1039;}}
    else if(kind==seek_le){if(after>0){target=static_cast<std::int64_t>(after-1);result=first<after?0:1039;}}
    else if(first>0){target=static_cast<std::int64_t>(first-1);result=1039;}
    if(target<0){
        // 找不到：停在應有的位置，但不在項目上。
        if(first>=n){c.where=Where::After;c.position=static_cast<std::int64_t>(n);}
        else gap(c,static_cast<std::int64_t>(first));
        return -1601;
    }
    place(c,target);c.update.reset();
    if(grbit&seek_set_range)c.range=Cursor::Range{key,true,true};
    return result;
}
inline std::int32_t set_range(EsentState& b,Cursor& c,std::uint32_t grbit){
    require(!(grbit&~0xfU),-900);
    if(grbit&range_remove){require(c.range.has_value(),-1906);c.range.reset();return 0;}
    const auto& t=table_of(b,c);require(index_of(t,c)!=nullptr,-1515);
    require(c.search.has_value(),-1608);
    c.range=Cursor::Range{std::move(c.search->bytes),bool(grbit&range_inclusive),bool(grbit&range_upper)};c.search.reset();
    refresh(b,c);
    const bool inside=c.where==Where::At && in_range(c,entry(c,c.position));
    if(grbit&range_instant)c.range.reset();
    return inside?0:-1603;
}

// ======== 交易 ========
template<class F> void for_each_store(EsentState& b,std::uint64_t instance,F&& action){
    action(b.temp);for(auto& [id,doc]:b.documents)if(doc.instance==instance)action(doc.store);
}
inline void begin_transaction(EsentState& b,std::uint64_t sid,bool readonly){
    auto& s=b.sessions.at(sid);require(s.transaction_level<7,-1103);   // JET_errTransTooDeep
    if(!s.transaction_level){s.snapshot=b.commit_clock;s.readonly_transaction=readonly;}
    ++s.transaction_level;
}
// 提交一層；回傳是否回到第 0 層。本工作階段在提交前已是最新、且建立時看得到全部已提交版本的游標，提交後內容不變。
inline bool commit_transaction(EsentState& b,std::uint64_t sid){
    auto& s=b.sessions.at(sid);require(s.transaction_level!=0,-1054);
    const auto level=s.transaction_level;std::vector<std::uint64_t> keep;
    if(level==1)for(auto& [id,c]:b.cursors){
        if(c.session!=sid)continue;
        es::Store& st=c.database?b.documents.at(c.database).store:b.temp;const auto t=st.tables.find(c.table);
        if(t!=st.tables.end() && fresh(b,c,t->second) && c.built_snapshot>=c.built_clock)keep.push_back(id);
    }
    const auto sequence=level==1?++b.commit_clock:0;
    for_each_store(b,s.instance,[&](es::Store& st){es::commit(st,sid,level,sequence);});
    --s.transaction_level;
    for(auto& [id,c]:b.cursors)if(c.session==sid && c.opened_level>=level)c.opened_level=level-1;
    if(s.transaction_level)return false;
    s.readonly_transaction=false;s.snapshot=UINT64_MAX;
    const auto oldest=oldest_snapshot(b);for_each_store(b,s.instance,[&](es::Store& st){es::prune(st,oldest);});
    for(const auto id:keep){auto& c=b.cursors.at(id);mark_built(b,c,table_of(b,c));}
    return true;
}
// 回復一層或全部：在回復層級中開啟的游標關閉，準備中的更新取消。
inline void rollback_transaction(EsentState& b,std::uint64_t sid,bool all){
    auto& s=b.sessions.at(sid);require(s.transaction_level!=0,-1054);
    do{
        const auto level=s.transaction_level;
        for_each_store(b,s.instance,[&](es::Store& st){es::rollback(st,sid,level);});
        b.drop_cursors([&](const Cursor& c){return c.session==sid && c.opened_level>=level;});
        --s.transaction_level;
    }while(all && s.transaction_level);
    for(auto& [id,c]:b.cursors)if(c.session==sid){c.update.reset();invalidate(c);}
    if(!s.transaction_level){s.readonly_transaction=false;s.snapshot=UINT64_MAX;}
}
// 有未寫回內容的資料庫
inline std::vector<std::uint32_t> dirty_documents(const EsentState& b,std::uint64_t instance){
    std::vector<std::uint32_t> out;for(const auto& [id,doc]:b.documents)if(doc.instance==instance && doc.store.dirty)out.push_back(id);return out;
}
// 這個工作階段在某資料庫中有未提交的修改（提交後會需要寫回）
inline bool pending_changes(const EsentState& b,std::uint64_t sid,std::uint64_t instance){
    for(const auto& [id,doc]:b.documents){
        if(doc.instance!=instance)continue;
        if(doc.store.locks.contains(sid))return true;
        for(const auto& u:doc.store.undo)if(u.session==sid)return true;
    }
    return false;
}

// ======== 關閉、卸離與終止（同步入口與寫回協程共用） ========
// 其他工作階段尚未提交的 DDL（Store 的復原紀錄）：提交到第 0 層或回復之前，其他工作階段不能開啟、修改或以同名重建這個資料表
// （JET_errTableLocked）。未提交的 DDL 對其他工作階段不可見的近似作法。
inline bool foreign_ddl(const es::Store& s,std::string_view table,std::uint64_t sid){
    const es::Folded less{};
    for(const auto& u:s.undo)if(u.session!=sid && !less(u.name,table) && !less(table,u.name))return true;
    return false;
}
// 其他工作階段在這個資料表上開著游標或有未提交的列：以整表複本復原的 DDL（刪除、更名資料表與刪除欄位）不能進行，否則回復時會蓋掉對方的修改。
inline bool foreign_use(const EsentState& b,std::uint32_t dbid,const es::Table& t,std::uint64_t sid){
    for(const auto& [id,c]:b.cursors)if(c.database==dbid && !c.temporary && c.session!=sid && c.table==t.def.name)return true;
    const auto doc=b.documents.find(dbid);if(doc==b.documents.end())return false;
    for(const auto& [session,rows]:doc->second.store.locks){if(session==sid)continue;for(const auto& [object,bookmark]:rows)if(object==t.def.object)return true;}
    return false;
}
// JET_bitForceCloseAndDetach：先關閉各工作階段對這些資料庫的開啟與游標；有未提交修改的資料庫保留（由 detach_selection 回報 -1202）。
inline void force_close(EsentState& b,std::uint64_t instance,const std::u16string& key){
    for(const auto& [id,doc]:b.documents){
        if(doc.instance!=instance || (!key.empty() && doc.key!=key) || !doc.store.locks.empty() || !doc.store.undo.empty())continue;
        const auto dbid=id;
        for(auto& [sid,s]:b.sessions)s.databases.erase(dbid);
        b.drop_cursors([&](const Cursor& c){return c.database==dbid;});
    }
}
inline void close_database(EsentState& b,std::uint64_t sid,std::uint32_t dbid){
    (void)b.document(sid,dbid);auto& s=b.session(sid);auto& open=s.databases.at(dbid);open.flags&=~2U;
    if(--open.references==0){s.databases.erase(dbid);b.drop_cursors([&](const Cursor& c){return c.session==sid && c.database==dbid;});}
}
inline std::vector<std::uint32_t> detach_selection(const EsentState& b,std::uint64_t instance,const std::u16string& key){
    std::vector<std::uint32_t> selected;for(const auto& [id,doc]:b.documents)if(doc.instance==instance && (key.empty() || doc.key==key))selected.push_back(id);
    require(key.empty() || !selected.empty(),-1203);
    for(const auto id:selected)for(const auto& [sid,s]:b.sessions){require(!s.databases.contains(id),-1202);require(!b.documents.at(id).store.locks.contains(sid),-1202);}
    return selected;
}
template<class Close> void detach_documents(EsentState& b,const std::vector<std::uint32_t>& ids,Close&& close){
    for(const auto id:ids){
        const auto it=b.documents.find(id);if(it==b.documents.end())continue;
        if(it->second.file)close(it->second.file);b.documents.erase(it);
        std::erase_if(b.callbacks,[&](const auto& entry){return entry.second.database==id;});
        std::erase_if(b.table_ls,[&](const auto& entry){return entry.first.first==id;});
    }
}
inline void rollback_instance(EsentState& b,std::uint64_t id){
    for(auto& [sid,s]:b.sessions){
        if(s.instance!=id)continue;
        for(auto level=s.transaction_level;level>=1;--level)for_each_store(b,id,[&](es::Store& st){es::rollback(st,sid,level);});
        s.transaction_level=0;s.snapshot=UINT64_MAX;s.readonly_transaction=false;
    }
}
template<class Close> void terminate_instance(EsentState& b,std::uint64_t id,Close&& close){
    rollback_instance(b,id);
    b.drop_cursors([&](const Cursor& c){return c.instance==id;});
    std::set<std::uint64_t> ended;for(const auto& [sid,s]:b.sessions)if(s.instance==id)ended.insert(sid);
    std::erase_if(b.sessions,[&](const auto& entry){return entry.second.instance==id;});
    std::erase_if(b.callbacks,[&](const auto& entry){return ended.contains(entry.second.session) && !entry.second.database;});
    std::vector<std::uint32_t> ids;for(const auto& [dbid,doc]:b.documents)if(doc.instance==id)ids.push_back(dbid);
    detach_documents(b,ids,close);
    b.instances.erase(id);if(b.legacy_instance==id)b.legacy_instance=0;
}
inline std::uint64_t term_instance(EsentState& b,std::uint64_t id,std::uint32_t flags){
    require(!(flags&~7U) && (flags&3U)!=3U,-900);
    if(!id && !b.multi_instance)id=b.legacy_instance;(void)b.instance(id);
    for(const auto& [sid,s]:b.sessions)require(s.instance!=id || !s.busy,-1914);
    return id;
}

// ======== 實例管理（停止服務、備份、快照共用） ========
inline std::array<std::uint8_t,8> logtime_now(){
    const auto now=std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());std::tm t{};gmtime_r(&now,&t);
    const auto v=[](int x){return static_cast<std::uint8_t>(x);};
    return {v(t.tm_sec),v(t.tm_min),v(t.tm_hour),v(t.tm_mday),v(t.tm_mon+1),v(t.tm_year),1,0};   // fTimeIsUTC
}
inline es::SerializeOptions serialize_options(std::uint32_t minimum_pages=0){
    es::SerializeOptions o;o.now=logtime_now();o.minimum_pages=minimum_pages;
    o.os_version={windows_version_major,windows_version_minor,windows_version_build,X64ARM_NT_SERVICE_PACK};return o;
}
inline std::uint64_t steady_ms(){
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}
// 檔案目前的資料庫頁數（不含兩個標頭頁）
inline std::uint32_t file_pages(const esent::Database& data){
    if(!data.bytes || !data.page_size)return 0;const auto pages=data.bytes->size()/data.page_size;return pages>2?static_cast<std::uint32_t>(pages-2):0;
}
// 實例 API 的實例：舊式（無實例引數）只在單一實例模式；NULL／JET_instanceNil 在單一實例模式為全域實例。
inline EsentState::Instance& running_instance(EsentState& b,std::uint64_t id,bool legacy_api,std::uint64_t nil,std::uint64_t* resolved=nullptr){
    if(legacy_api){require(!b.multi_instance,-1081);id=b.legacy_instance;}   // JET_errRunningInMultiInstanceMode
    else if(!id || id==nil){require(!b.multi_instance,-1003);id=b.legacy_instance;}
    const auto it=b.instances.find(id);require(it!=b.instances.end(),-1003);
    require(it->second.initialized,-1029);require(!it->second.stopping,-1329);   // JET_errClientRequestToStopJetService
    if(resolved)*resolved=id;return it->second;
}
// 快照凍結中（逾時後不再阻擋寫入，Thaw 回報 JET_errOSSnapshotTimeOut）
inline bool frozen(const EsentState& b,std::uint64_t instance){
    return b.snapshot && b.snapshot->phase==EsentState::SnapshotPhase::Frozen && b.snapshot->instances.contains(instance) && steady_ms()<=b.snapshot->deadline;
}
// JetOSSnapshotThaw／Abort 的狀態轉換（同步入口與寫回協程共用）；instances 取得凍結中的實例，供之後補寫回延後的提交。
inline std::int32_t snapshot_thaw(EsentState& b,std::uint64_t id,std::set<std::uint64_t>* instances=nullptr){
    require(b.snapshot.has_value() && b.snapshot->id==id,-2404);auto& snap=*b.snapshot;require(snap.phase==EsentState::SnapshotPhase::Frozen,-2401);
    if(instances)*instances=snap.instances;
    const bool late=steady_ms()>snap.deadline;
    if(late || !(snap.flags&4U))b.snapshot.reset();else snap.phase=EsentState::SnapshotPhase::Thawed;
    return late?-2402:0;   // JET_errOSSnapshotTimeOut：凍結期間已恢復寫入
}
inline void snapshot_abort(EsentState& b,std::uint64_t id,std::set<std::uint64_t>* instances=nullptr){
    require(b.snapshot.has_value() && b.snapshot->id==id,-2404);
    if(instances && b.snapshot->phase==EsentState::SnapshotPhase::Frozen)*instances=b.snapshot->instances;
    b.snapshot.reset();
}
// JetStopService 後仍可呼叫的 API；其他以工作階段或實例呼叫者回傳 JET_errClientRequestToStopJetService。
inline bool stop_blocked(const EsentState& b,std::string_view name,std::uint64_t first){
    static constexpr std::string_view exempt[]{"JetRollback","JetCloseTable","JetEndSession","JetCloseDatabase","JetDetachDatabaseA","JetDetachDatabaseW",
        "JetDetachDatabase2A","JetDetachDatabase2W","JetResetSessionContext","JetTerm","JetTerm2","JetStopService","JetStopServiceInstance","JetFreeBuffer",
        "JetStopBackup","JetStopBackupInstance","JetEndExternalBackup","JetEndExternalBackupInstance","JetEndExternalBackupInstance2",
        "JetGetSystemParameterA","JetGetSystemParameterW","JetSetSystemParameterA","JetSetSystemParameterW","JetGetInstanceInfoA","JetGetInstanceInfoW"};
    for(const auto e:exempt)if(name==e)return false;
    std::uint64_t instance{};
    if(const auto s=b.sessions.find(first);s!=b.sessions.end())instance=s->second.instance;
    else if(name.starts_with("JetBeginSession"))instance=first?first:(b.multi_instance?0:b.legacy_instance);
    else return false;
    const auto i=b.instances.find(instance);return i!=b.instances.end() && i->second.stopping;
}
// 多字串（每個字串以 NUL 結尾、最後再一個 NUL）；緩衝區不足時只複製可容納的部分，pcbActual 為完整大小（不回傳錯誤）。
inline void multi_string(GuestMemory& memory,const std::vector<std::u16string>& items,bool wide,std::uint64_t out,std::uint32_t capacity,std::uint64_t actual){
    esent::Binary bytes;
    for(const auto& item:items){
        if(wide){const auto e=utf16_bytes(item);bytes.insert(bytes.end(),e.begin(),e.end());}   // utf16_bytes 已含結尾 NUL
        else{const auto a=utf16_to_ansi(item);bytes.insert(bytes.end(),a.begin(),a.end());bytes.push_back(0);}
    }
    bytes.push_back(0);if(wide)bytes.push_back(0);
    require(out || !capacity);if(actual)writable(memory,actual,4);
    const auto copied=std::min<std::size_t>(capacity,bytes.size());
    if(copied){writable(memory,out,copied);memory.write(GuestAddress{out},std::span(bytes).first(copied));}
    if(actual)memory.store(GuestAddress{actual},32,bytes.size());
}
// 外部備份包含的資料庫（與 JetGetInstanceInfo 相同：唯讀或關閉復原的資料庫不在內）
inline std::vector<std::uint32_t> backup_documents(const EsentState& b,std::uint64_t instance){
    std::vector<std::uint32_t> out;
    for(const auto& [id,doc]:b.documents)if(doc.instance==instance && !(doc.flags&(1U|8U)) && b.instances.at(instance).parameters.at(34).text!=u"off")out.push_back(id);
    return out;
}
inline EsentState::Backup& active_backup(EsentState::Instance& inst){
    require(inst.backup.has_value(),-520);require(!inst.backup->aborted,-801);return *inst.backup;   // JET_errNoBackup／JET_errBackupAbortByServer
}

// JetDefragment(2)：寫回一律產生緊密的檔案，重組在啟動時即完成；停止時回報 JET_wrnDefragNotRunning。
inline std::int32_t defragment(EsentState& b,GuestMemory& memory,std::uint64_t sid,std::uint32_t dbid,const std::u16string& table_text,std::uint64_t passes,std::uint64_t seconds,std::uint32_t grbit){
    auto& session=b.session(sid);(void)b.document(sid,dbid);
    require(!(grbit&~0x3c3U) && (grbit&3U)!=3U,-900);   // BatchStart 1、BatchStop 2、AvailSpaceTreesOnly 0x40、NoPartialMerges 0x80、BTree 0x100、BTreeBatch 0x200
    require(!(session.databases.at(dbid).flags&1U),-1008);require(!session.readonly_transaction,-1110);
    const auto table=catalog_name(table_text);
    if(grbit&0x100U){require(!table.empty());require(es::find_table(store_of(b,dbid),table)!=nullptr,-1305);}else require(table.empty());
    for(const auto p:{passes,seconds})if(p)writable(memory,p,4);
    if(grbit&2U){for(const auto p:{passes,seconds})if(p)memory.store(GuestAddress{p},32,0);return 2001;}   // JET_wrnDefragNotRunning
    return 0;
}

// ======== 讀取 ========
using UserDefaults=std::map<std::uint32_t,es::Values>;   // 協程入口已由回呼取得的使用者定義預設值
inline bool user_default_pending(const es::TableDef& t,const es::Record& r){
    for(const auto& [id,c]:t.columns)if((c.flags&es::column_user_default) && !r.contains(id))return true;return false;
}
inline es::Values column_values(const es::TableDef& t,const es::Record& r,const es::ColumnDef& c,bool ignore_default,const UserDefaults* user){
    if(const auto it=r.find(c.id);it!=r.end())return it->second;
    if(ignore_default)return {};
    if(c.flags&es::column_user_default){
        require(user!=nullptr,-2101);   // JET_errCallbackFailed
        const auto it=user->find(c.id);return it==user->end()?es::Values{}:it->second;
    }
    const auto v=es::values_of(t,r,c.id);return es::Values(v.begin(),v.end());
}
struct Retrieval {esent::Binary bytes;std::uint32_t actual{},sequence{},next{};std::int32_t status{};};
inline Retrieval retrieve(const es::TableDef& t,const es::Record& r,std::uint32_t id,std::uint32_t offset,std::uint32_t sequence,
                          std::uint32_t flags,std::uint32_t capacity,bool count,const UserDefaults* user){
    require(!(flags&~0x3fU) && (flags&6U)!=6U,-900);require(id!=0 || !count,-1517);require(count || sequence!=0,-1518);
    Retrieval result;result.sequence=sequence;const bool ignore=flags&retrieve_ignore_default;
    const es::ColumnDef* column{};es::Values values;
    if(id){require(!(flags&retrieve_null),-900);column=&column_of(t,id);values=column_values(t,r,*column,ignore,user);}
    else{
        // columnid 0 依 tagged 欄位與值序號列舉
        std::uint32_t remaining=sequence;
        for(const auto& [cid,c]:t.columns){
            if(cid<256)continue;auto candidate=column_values(t,r,c,ignore,user);
            const auto n=candidate.empty()?((flags&retrieve_null)?1U:0U):static_cast<std::uint32_t>(candidate.size());
            if(remaining>n){remaining-=n;continue;}
            column=&c;values=std::move(candidate);result.next=t.public_id(c);sequence=remaining;result.sequence=remaining;break;
        }
        if(!column){result.status=1004;return result;}
    }
    if(count){result.sequence=static_cast<std::uint32_t>(values.size());return result;}
    if(values.empty() || sequence>values.size()){result.status=1004;return result;}
    result.bytes=std::move(values.at(sequence-1));
    if(es::long_type(column->type)){const auto skipped=std::min<std::size_t>(offset,result.bytes.size());result.bytes.erase(result.bytes.begin(),result.bytes.begin()+static_cast<std::ptrdiff_t>(skipped));}
    require(result.bytes.size()<=UINT32_MAX,-1011);result.actual=static_cast<std::uint32_t>(result.bytes.size());
    if(result.bytes.size()>capacity){result.bytes.resize(capacity);result.status=1006;}
    return result;
}

// JetRetrieveColumn(sesid, tableid, columnid, pvData, cbData, pcbActual, grbit, pretinfo)；JET_RETINFO {cbStruct, ibLongValue, itagSequence, columnidNextTagged}
inline std::int32_t retrieve_column(EsentState& b,Cursor& c,GuestMemory& memory,const WindowsCall& args,bool x86,const UserDefaults* user){
    const auto d=[&](unsigned i){return static_cast<std::uint32_t>(args(i));};(void)x86;
    require(args(3) || !d(4));if(args(5))writable(memory,args(5),4);std::uint32_t offset=0,sequence=1;
    if(args(7)){memory.check(GuestAddress{args(7)},16,Access::Read);require(memory.load(GuestAddress{args(7)},32)>=16);offset=static_cast<std::uint32_t>(memory.load(GuestAddress{args(7)+4},32));sequence=static_cast<std::uint32_t>(memory.load(GuestAddress{args(7)+8},32));
        if(!d(2) || (d(6)&8))memory.check(GuestAddress{args(7)+8},8,Access::Write);}
    const auto& t=table_of(b,c);const auto& record=source_record(b,c,d(6)&retrieve_copy);
    auto value=retrieve(t.def,record,d(2),offset,sequence,d(6),d(4),false,user);
    if(!value.bytes.empty())memory.write(GuestAddress{args(3)},value.bytes);if(args(5))memory.store(GuestAddress{args(5)},32,value.actual);
    if(args(7)){if(d(6)&8)memory.store(GuestAddress{args(7)+8},32,value.sequence);if(!d(2))memory.store(GuestAddress{args(7)+12},32,value.next);}
    return value.status;
}
// JetRetrieveColumns(sesid, tableid, pretrievecolumn, cretrievecolumn)；JET_RETRIEVECOLUMN x86 36、x64 48 位元組
inline std::int32_t retrieve_columns(EsentState& b,Cursor& c,GuestMemory& memory,const WindowsCall& args,bool x86,const UserDefaults* user){
    const auto count=static_cast<std::uint32_t>(args(3));const std::uint8_t bits=x86?32:64;
    require(count<=65536);if(!count)return 0;const auto size=x86?36U:48U;const auto start=x86?8U:16U;writable(memory,args(2),static_cast<std::size_t>(size)*count);
    const auto& t=table_of(b,c);
    struct Pending {std::uint64_t address{},buffer{};std::uint32_t column{},flags{};bool count{};Retrieval value;};std::vector<Pending> results;std::int32_t status=0;
    for(std::uint32_t i=0;i<count;++i){Pending p;p.address=args(2)+static_cast<std::uint64_t>(i)*size;
        const auto load=[&](unsigned offset){return static_cast<std::uint32_t>(memory.load(GuestAddress{p.address+offset},32));};
        p.column=load(0);p.buffer=memory.load(GuestAddress{p.address+(x86?4U:8U)},bits);const auto capacity=load(start);p.flags=load(start+8);p.count=load(start+16)==0;require(p.buffer || !capacity);
        try{const auto& record=source_record(b,c,p.flags&retrieve_copy);
            p.value=retrieve(t.def,record,p.column,load(start+12),load(start+16),p.flags,capacity,p.count,user);}
        catch(const Error& error){memory.store(GuestAddress{p.address+start+24},32,static_cast<std::uint32_t>(error.code));return error.code;}
        if(!p.value.bytes.empty())memory.check(GuestAddress{p.buffer},p.value.bytes.size(),Access::Write);if(p.value.status==1006)status=1006;results.push_back(std::move(p));
    }
    for(const auto& p:results){if(!p.value.bytes.empty())memory.write(GuestAddress{p.buffer},p.value.bytes);memory.store(GuestAddress{p.address+start+4},32,p.value.actual);
        if(p.count || (p.flags&8))memory.store(GuestAddress{p.address+start+16},32,p.value.sequence);if(!p.column)memory.store(GuestAddress{p.address+start+20},32,p.value.next);memory.store(GuestAddress{p.address+start+24},32,static_cast<std::uint32_t>(p.value.status));}
    return status;
}

// ======== 寫入 ========
inline void writable(EsentState& b,const Cursor& c){
    if(c.database){const auto& open=b.sessions.at(c.session).databases.at(c.database);require(!(open.flags&1),-1008);}   // JET_errDatabaseFileReadOnly
    require(!(c.flags&4) || c.temporary,-1809);   // JET_errPermissionDenied（唯讀游標）
    require(!b.sessions.at(c.session).readonly_transaction,-1110);   // JET_errTransReadOnly
}
inline std::uint32_t write_level(const EsentState& b,std::uint64_t sid){const auto level=b.sessions.at(sid).transaction_level;return level?level:1U;}
// 交易外的寫入以第 1 層隱含交易完成並立即提交（延遲寫回）；失敗時回復。
template<class F>auto implicit(EsentState& b,std::uint64_t sid,es::Store& s,F&& action){
    const bool outer=!b.sessions.at(sid).transaction_level;
    try{
        if constexpr(std::is_void_v<decltype(action())>){action();if(outer){es::commit(s,sid,1,++b.commit_clock);es::prune(s,oldest_snapshot(b));}}
        else{auto value=action();if(outer){es::commit(s,sid,1,++b.commit_clock);es::prune(s,oldest_snapshot(b));}return value;}
    }catch(...){if(outer)es::rollback(s,sid,1);throw;}
}
inline esent::Binary le_bytes(std::uint64_t v,unsigned n){esent::Binary out;for(unsigned i=0;i<n;++i)out.push_back(static_cast<std::uint8_t>(v>>(8*i)));return out;}
inline std::uint64_t le_value(std::span<const std::uint8_t> b){std::uint64_t v=0;for(std::size_t i=0;i<b.size() && i<8;++i)v|=std::uint64_t(b[i])<<(8*i);return v;}

inline void prepare_update(EsentState& b,Cursor& c,std::uint32_t prep){
    if(prep==prep_cancel){require(c.update.has_value(),-1609);c.update.reset();return;}
    require(prep==prep_insert || prep==prep_replace || prep==prep_replace_no_lock || prep==prep_insert_copy || prep==prep_insert_copy_delete || prep==prep_read_only_copy,-1003);
    require(!c.update,-1607);   // JET_errAlreadyPrepared
    if(prep!=prep_read_only_copy)writable(b,c);
    auto& t=table_of(b,c);
    if(c.temporary && (prep==prep_replace || prep==prep_replace_no_lock || prep==prep_insert_copy_delete))require(c.temp_flags&tt_updatable,-1702);
    Cursor::Update u;u.prep=prep;
    const auto assign_autoincrement=[&](es::Record& r){
        for(const auto& [id,col]:t.def.columns){
            if(!(col.flags&es::column_autoincrement))continue;
            const auto width=es::fixed_size(col.type)==8?8U:4U;
            require(width==8 || t.autoincrement<UINT32_MAX,-1076);   // JET_errOutOfAutoincrementValues
            r[id]={le_bytes(++t.autoincrement,width)};
        }
    };
    if(prep==prep_insert){
        // 預設值：固定與可變長度欄位寫入複製緩衝區（等同 ESE 的預設記錄）；tagged 欄位維持未設定。
        for(const auto& [id,col]:t.def.columns){
            if(id<256 && col.default_value && !(col.flags&es::column_user_default))u.record[id]={*col.default_value};
            if(col.flags&es::column_version)u.record[id]={le_bytes(0,4)};
        }
        assign_autoincrement(u.record);
    }else{
        const auto& e=current(b,c);u.record=current_record(b,c);u.original=e.bookmark;
        if(prep==prep_replace || prep==prep_replace_no_lock){
            if(prep==prep_replace && !c.temporary){
                // 更新鎖：只能在交易中；以不變更內容的版本取得寫入權（與 JetGetLock 相同），他人已持有或快照後已被提交時衝突。
                const auto level=b.sessions.at(c.session).transaction_level;require(level>0,-1054);   // JET_errNotInTransaction
                const bool was_fresh=fresh(b,c,t);
                es::write_row(store_of(b,c.database),t,e.bookmark,u.record,view_of(b,c.session),level);
                if(was_fresh)mark_built(b,c,t);
            }else if(prep==prep_replace_no_lock && !c.temporary){
                const auto row=t.rows.find(e.bookmark);
                if(row!=t.rows.end())u.observed=row->second.history.empty()?std::uint64_t{0}:row->second.history.back().commit;
            }
            for(const auto& [id,col]:t.def.columns)if(col.flags&es::column_version){
                const auto values=es::values_of(t.def,u.record,id);const auto old=values.empty()?0:le_value(values[0]);
                u.record[id]={le_bytes(static_cast<std::uint32_t>(old+1),4)};
            }
        }else if(prep==prep_insert_copy || prep==prep_insert_copy_delete){
            if(prep==prep_insert_copy)u.original.clear();
            assign_autoincrement(u.record);
        }
    }
    c.update=std::move(u);
}

// JetSetColumn：data 為 nullopt 表示 NULL（pvData NULL 或 cbData 0 且無 ZeroLength）。回傳警告碼。
inline std::int32_t set_column(EsentState& b,Cursor& c,std::uint32_t id,std::optional<esent::Binary> data,std::uint32_t grbit,
                               std::uint32_t offset,std::uint32_t itag){
    require(!(grbit&~0x707edU),-900);
    require(c.update.has_value() && c.update->prep!=prep_read_only_copy,-1609);   // JET_errUpdateNotPrepared
    const auto& t=table_of(b,c);auto& record=c.update->record;
    if(!id){
        // columnid 0：所有 tagged 欄位視為一欄，只允許以 NULL 刪除第 itag 個值。
        require(!data && itag,-1003);std::uint32_t remaining=itag;
        for(auto& [cid,values]:record){
            if(cid<256)continue;
            if(remaining>values.size()){remaining-=static_cast<std::uint32_t>(values.size());continue;}
            values.erase(values.begin()+static_cast<std::ptrdiff_t>(remaining-1));return 0;
        }
        return 0;
    }
    const auto& col=column_of(t.def,id);const bool replace=c.update->prep==prep_replace || c.update->prep==prep_replace_no_lock;
    require(!(col.flags&(es::column_autoincrement|es::column_version)),-1048);   // JET_errColumnNotUpdatable
    require(!(col.flags&es::column_escrow) || !replace,-1048);
    const bool lv=es::long_type(col.type),tagged=col.id>=256;
    if(grbit&set_revert){require(tagged,-900);record.erase(col.id);return 0;}
    require(!(grbit&(set_append|set_overwrite|set_size)) || lv,-900);
    require(!(grbit&(set_unique|set_unique_normalized)) || !(grbit&(set_append|set_overwrite|set_size)),-900);
    if(data && data->empty() && !(grbit&(set_zero_length|set_size)))data.reset();
    if(data && data->empty() && col.id<128)data.reset();   // 固定欄位不接受零長度值
    std::int32_t warning=0;
    // 在副本上修改，所有檢查通過後才寫回；失敗的 JetSetColumn 不改動複製緩衝區（未設定的欄位仍取預設值）。
    es::Values values;if(const auto found=record.find(col.id);found!=record.end())values=found->second;
    const bool multi=col.flags&es::column_multivalued;
    if(!multi)require(itag<=1,-1518);
    const std::size_t slot=itag?itag-1:values.size();
    const bool existing=slot<values.size();
    if(lv && (grbit&(set_append|set_overwrite|set_size)) && data){
        esent::Binary base=existing?values[slot]:esent::Binary{};
        if(grbit&set_size)base.resize(data->size(),0);
        else if(grbit&set_append)base.insert(base.end(),data->begin(),data->end());
        else{if(base.size()<offset+data->size())base.resize(offset+data->size(),0);std::copy(data->begin(),data->end(),base.begin()+offset);}
        data=std::move(base);
    }else if(lv && data && offset){
        esent::Binary base=existing?values[slot]:esent::Binary{};base.resize(std::min<std::size_t>(base.size(),offset),0);base.resize(offset,0);
        base.insert(base.end(),data->begin(),data->end());data=std::move(base);
    }
    if(data){
        if(const auto fixed=es::fixed_size(col.type))require(data->size()==fixed,-1047);
        else if(col.flags&es::column_fixed){
            require(data->size()<=col.maximum,-1047);
            pad_fixed(*data,col);
        }else if(!lv){if(col.maximum && data->size()>col.maximum){data->resize(col.maximum);warning=1512;}}   // JET_wrnColumnMaxTruncated
        else require(!col.maximum || data->size()<=col.maximum,-1506);   // JET_errColumnTooBig
        require(!(grbit&set_intrinsic) || data->size()<=1024,-1506);
        if(grbit&(set_unique|set_unique_normalized)){
            for(std::size_t i=0;i<values.size();++i){
                if(i==slot)continue;
                bool same=values[i]==*data;
                if(!same && (grbit&set_unique_normalized)){
                    es::IndexDef x;x.lcid=static_cast<std::uint32_t>(b.instance(c.instance).parameters.at(72).number);
                    x.map_flags=b.instance(c.instance).parameters.at(72).mapping_flags;
                    esent::Binary l,r;es::append_segment(l,col,x,{col.id,false},values[i],sort_key());es::append_segment(r,col,x,{col.id,false},*data,sort_key());same=l==r;
                }
                require(!same,-1525);   // JET_errMultiValuedDuplicate
            }
        }
    }else require(!(col.flags&es::column_not_null) || multi,-1504);   // JET_errNullInvalid
    if(!multi){values.clear();if(data)values.push_back(std::move(*data));}
    else if(existing){if(data)values[slot]=std::move(*data);else values.erase(values.begin()+static_cast<std::ptrdiff_t>(slot));}
    else if(data)values.push_back(std::move(*data));
    record[col.id]=std::move(values);
    return warning;
}

// JetUpdate 的檢查與寫入計畫（回呼在檢查之後、寫入之前）。
struct UpdatePlan {bool insert{},delete_original{};esent::Binary bookmark,original;es::Record record;};
inline UpdatePlan plan_update(EsentState& b,Cursor& c){
    require(c.update.has_value() && c.update->prep!=prep_read_only_copy,-1609);
    writable(b,c);auto& t=table_of(b,c);const auto& u=*c.update;
    UpdatePlan p;p.record=u.record;p.original=u.original;
    p.insert=u.prep==prep_insert || u.prep==prep_insert_copy || u.prep==prep_insert_copy_delete;p.delete_original=u.prep==prep_insert_copy_delete;
    for(const auto& [id,col]:t.def.columns)if((col.flags&es::column_not_null) && es::values_of(t.def,p.record,id).empty() && !(col.flags&es::column_user_default))require(false,-1504);
    es::check_record_fits(t.def,p.record,store_of(b,c.database).page_size);
    if(p.insert){
        p.bookmark=es::bookmark_of(t,p.record,sort_key());   // 沒有主索引時配置下一個循序書籤
        if(const auto row=t.rows.find(p.bookmark);row!=t.rows.end())require(!es::visible(row->second,view_of(b,c.session)),-1605);
    }else{
        p.bookmark=t.def.primary()?es::bookmark_of(t,p.record,sort_key()):p.original;
        require(p.bookmark==p.original,-1604);   // JET_errRecordPrimaryChanged
        const auto row=t.rows.find(p.original);require(row!=t.rows.end() && es::visible(row->second,view_of(b,c.session)),-1603);
        if(u.observed){   // JET_prepReplaceNoLock：準備之後他人已修改或正在修改這一列
            const auto& r=row->second;
            require((!r.owner || r.owner==c.session) && (r.history.empty()?std::uint64_t{0}:r.history.back().commit)==*u.observed,-1102);
        }
    }
    for(const auto& x:t.def.indexes)if(!x.primary())(void)es::index_keys(t.def,x,p.record,sort_key());   // NullKeyDisallowed／KeyTruncated
    return p;
}
// 寫入（含唯一索引檢查）；暫存資料表的唯一鍵重複在沒有 JET_bitTTErrorOnDuplicateInsertion 時靜默略過。回傳是否寫入。
inline bool apply_update(EsentState& b,Cursor& c,const UpdatePlan& p){
    auto& s=store_of(b,c.database);auto& t=table_of(b,c);const auto v=view_of(b,c.session);
    const bool was_fresh=fresh(b,c,t);
    std::optional<es::Record> before;   // 被取代或（InsertCopyDeleteOriginal）被刪除的原記錄，用於更新游標的索引項目
    if(!p.insert || p.delete_original){if(const auto row=t.rows.find(p.original);row!=t.rows.end())if(const auto* r=es::visible(row->second,v))before=*r;}
    const auto written=implicit(b,c.session,s,[&]{
        try{es::check_unique(t,p.bookmark,p.record,v,sort_key());}
        catch(const es::JetError& e){if(e.code==-1605 && c.temporary && (c.temp_flags&tt_unique) && !(c.temp_flags&tt_error_on_duplicate))return false;throw;}
        if(p.delete_original){
            // 先核對原記錄可以刪除（與 write_row 相同的衝突條件），兩次寫入才不會只完成一半
            const auto row=t.rows.find(p.original);require(row!=t.rows.end() && es::visible(row->second,v),-1603);
            require(!row->second.owner || row->second.owner==c.session,-1102);
            require(row->second.owner==c.session || row->second.history.empty() || row->second.history.back().commit<=v.snapshot,-1102);
        }
        const auto level=write_level(b,c.session);
        es::write_row(s,t,p.bookmark,p.record,v,level);
        if(p.delete_original)es::write_row(s,t,p.original,std::nullopt,v,level);
        return true;
    });
    c.update.reset();
    if(!written)return false;
    if(!p.insert && c.where==Where::At && c.bookmark==p.bookmark){
        // 取代後游標仍在同一列：以新的索引鍵重新定位
        const auto* x=index_of(t,c);
        if(x && !x->primary()){const auto keys=es::index_keys(t.def,*x,p.record,sort_key());if(!keys.empty())c.key=keys.front();}
    }
    if(was_fresh){
        if(p.delete_original){patch(b,c,t,p.original,before?&*before:nullptr,nullptr);before.reset();}
        patch(b,c,t,p.bookmark,before?&*before:nullptr,&p.record);
    }else invalidate(c);
    return true;
}
// JetUpdate 的前置檢查（回呼之前）：回傳是否為插入。
inline bool update_is_insert(EsentState& b,Cursor& c){
    require(c.update.has_value() && c.update->prep!=prep_read_only_copy,-1609);writable(b,c);
    return c.update->prep==prep_insert || c.update->prep==prep_insert_copy || c.update->prep==prep_insert_copy_delete;
}
// JetUpdate(sesid, tableid, pvBookmark, cbBookmark, pcbActual[, grbit])：寫入並輸出新記錄的書籤。
inline std::int32_t update_record(EsentState& b,Cursor& c,GuestMemory& memory,const WindowsCall& args){
    const auto capacity=static_cast<std::uint32_t>(args(3));require(args(2) || !capacity);if(args(4))writable(memory,args(4),4);if(capacity)writable(memory,args(2),capacity);
    const auto plan=plan_update(b,c);(void)apply_update(b,c,plan);
    const auto copied=std::min<std::size_t>(capacity,plan.bookmark.size());
    if(copied)memory.write(GuestAddress{args(2)},std::span(plan.bookmark).first(copied));
    if(args(4))memory.store(GuestAddress{args(4)},32,plan.bookmark.size());
    return args(2) && copied<plan.bookmark.size()?-1038:0;   // 記錄已寫入；緩衝區不足只影響書籤輸出
}
inline void delete_current(EsentState& b,Cursor& c){
    writable(b,c);if(c.temporary)require(c.temp_flags&tt_updatable,-1702);
    const auto e=current(b,c);const auto record=current_record(b,c);
    auto& s=store_of(b,c.database);auto& t=table_of(b,c);const auto v=view_of(b,c.session);
    const bool was_fresh=fresh(b,c,t);
    implicit(b,c.session,s,[&]{es::write_row(s,t,e.bookmark,std::nullopt,v,write_level(b,c.session));});
    c.update.reset();c.where=Where::At;c.key=e.key;c.bookmark=e.bookmark;   // 重新定位後成為原位置的間隙
    if(was_fresh)patch(b,c,t,e.bookmark,&record,nullptr);else invalidate(c);
}
}
