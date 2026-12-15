#include "windows_esent_position.hpp"
#include <bit>

// 游標的同步入口：開啟資料表、移動、搜尋鍵與索引範圍、欄位讀寫、書籤、LS、鎖定與索引交集。
// 會呼叫客體回呼的 JetUpdate／JetDelete／JetEnumerateColumns 等在 windows_esent_store.cpp。
namespace x64arm {
namespace {
namespace es=esent::store;
using ese_api::require;
esent::Binary guest_bytes(const GuestMemory& memory,std::uint64_t address,std::uint32_t size){
    esent::Binary out(size);if(size){require(address!=0);memory.read(GuestAddress{address},out);}return out;
}
// 寫出可截斷的位元組；回傳是否截斷。
bool write_truncated(GuestMemory& memory,std::uint64_t address,std::uint32_t capacity,std::uint64_t actual_out,std::span<const std::uint8_t> data){
    require(address || !capacity);if(actual_out)ese_api::writable(memory,actual_out,4);
    const auto copied=std::min<std::size_t>(capacity,data.size());
    if(copied)memory.write(GuestAddress{address},data.first(copied));
    if(actual_out)memory.store(GuestAddress{actual_out},32,data.size());
    return copied<data.size();
}
// JET_INDEXID：cbStruct 後依序為索引物件編號與名稱雜湊（只作提示，必須與名稱一致）。
std::uint32_t index_hash(std::string_view name){std::uint32_t h=2166136261U;for(const char ch:name){h^=static_cast<std::uint8_t>(ch>='A' && ch<='Z'?ch+32:ch);h*=16777619U;}return h;}
}

std::optional<std::uint32_t> WindowsServices::invoke_esent_cursor(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const WindowsCall args(state,memory,service);const auto name=service.symbol;const bool wide=name.ends_with('W');const auto saved=last_error_;const std::uint8_t bits=x86_?32:64;
    const auto d=[&](unsigned i){return static_cast<std::uint32_t>(args(i));};const auto text=[&](unsigned i){return ese_api::catalog_name(ese_api::input(memory,args(i),wide));};
    const auto done=[&](std::int32_t result){last_error_=saved;args.return_to(state,static_cast<std::uint32_t>(result));return std::optional<std::uint32_t>{};};
    auto& bridge=esent_bridge();auto& session=bridge.session(args(0));
    if(name.starts_with("JetOpenTable")){
        ese_api::writable(memory,args(6),bits/8);require(!args(3) && !d(4));(void)bridge.document(args(0),d(1));const auto table_name=text(2);require(!table_name.empty() && table_name.size()<=64,-1002);   // 名稱以目錄位元組比對
        const auto* table=es::find_table(ese_api::store_of(bridge,d(1)),table_name);require(table!=nullptr,-1305);
        require(!ese_api::foreign_ddl(ese_api::store_of(bridge,d(1)),table->def.name,args(0)),-1302);   // 其他工作階段有未提交的 DDL
        auto flags=d(5);require(!(flags&~0xf80ffU) && (flags&12U)!=12U && (!(flags&16U) || (flags&2U)),-900);
        const bool readonly=(session.databases.at(d(1)).flags&1)!=0;require(!readonly || !(flags&8),-1008);if(readonly)flags|=4;
        for(const auto& [id,c]:bridge.cursors){(void)id;if(c.database!=d(1) || c.temporary || c.table!=table->def.name || c.session==args(0))continue;
            require(!(c.flags&2) && !(flags&2),-1302);require(!((c.flags&1) && !(flags&4)) && !((flags&1) && !(c.flags&4)),-1302);}
        EsentState::Cursor cursor;cursor.instance=session.instance;cursor.session=args(0);cursor.database=d(1);cursor.table=table->def.name;cursor.flags=flags;
        cursor.opened_level=session.transaction_level;
        if(flags&0x8000)ese_api::set_sequential(cursor,0);
        const auto id=bridge.add_cursor(std::move(cursor));memory.store(GuestAddress{args(6)},bits,id);return done(0);
    }
    if(name=="JetIntersectIndexes"){
        // 每個 JET_INDEXRANGE 指向同一資料表、不同次要索引且已設定索引範圍的游標；結果為依主鍵排序的書籤暫存資料表。
        const auto ranges=args(1),list=args(3);const auto count=d(2);require(!d(4),-900);require(ranges && count>=1 && count<=64 && list);
        const unsigned stride=x86_?12U:24U,list_size=x86_?16U:24U;
        require(memory.load(GuestAddress{list},32)==list_size);ese_api::writable(memory,list,list_size);
        std::optional<std::set<esent::Binary>> result;std::set<std::string> indexes;std::uint32_t database{};std::string table;
        for(std::uint32_t i=0;i<count;++i){
            const auto at=ranges+std::uint64_t{i}*stride;
            require(memory.load(GuestAddress{at},32)==stride);
            const auto tableid=memory.load(GuestAddress{at+(x86_?4U:8U)},bits);require(memory.load(GuestAddress{at+(x86_?8U:16U)},32)<=1,-900);   // JET_bitRecordInIndex
            auto& c=bridge.cursor(args(0),tableid);require(!c.temporary && c.range.has_value(),-1906);
            const auto& t=ese_api::table_of(bridge,c);const auto* x=ese_api::index_of(t,c);require(x && !x->primary(),-1515);
            if(!i){database=c.database;table=c.table;}else require(c.database==database && c.table==table,-1003);
            require(indexes.insert(x->name).second,-1003);
            ese_api::refresh(bridge,c);std::set<esent::Binary> found;
            if(c.where==EsentState::Where::At)for(auto p=static_cast<std::size_t>(c.position);p<c.entries.size() && ese_api::in_range(c,c.entries[p]);++p)found.insert(c.entries[p].bookmark);
            if(!result)result=std::move(found);
            else{std::set<esent::Binary> both;std::set_intersection(result->begin(),result->end(),found.begin(),found.end(),std::inserter(both,both.end()));result=std::move(both);}
        }
        es::TableDef def;es::ColumnDef column;column.id=256;column.type=es::coltyp_long_binary;column.flags=es::column_tagged|es::column_ttkey;column.name="bookmark";def.columns.emplace(256,column);
        es::IndexDef primary;primary.name="primary";primary.flags=es::index_primary|es::index_unique;primary.segments={{256,false}};primary.key_most=4096;def.indexes.push_back(primary);
        const auto temp=ese_api::add_temp_table(bridge,std::move(def));
        try{for(const auto& bookmark:*result)ese_api::insert_committed(bridge,temp,es::Record{{256,{bookmark}}});}catch(...){bridge.temp.tables.erase(temp);throw;}
        const auto id=ese_api::open_temp_cursor(bridge,args(0),temp,ese_api::tt_scrollable);
        memory.store(GuestAddress{list+(x86_?4U:8U)},bits,id);memory.store(GuestAddress{list+(x86_?8U:16U)},32,result->size());memory.store(GuestAddress{list+(x86_?12U:20U)},32,256);
        auto& c=bridge.cursors.at(id);(void)ese_api::move(bridge,c,INT32_MIN,0);
        return done(0);
    }
    auto& cursor=bridge.cursor(args(0),args(1));
    if(name=="JetPrereadKeys"){ese_api::preread_keys(bridge,cursor,memory,args,bits);return done(0);}
    if(name.starts_with("JetGetCurrentIndex")){
        const auto& t=ese_api::table_of(bridge,cursor);const auto index=ese_api::index_name(t,cursor);const auto capacity=d(3);
        if(wide){
            const auto units=capacity/2;require(units,-1038);require(args(2)!=0);const auto encoded=ese_api::display_name(index);
            if(encoded.size()>=units){ese_api::writable(memory,args(2),units*2);memory.store(GuestAddress{args(2)+2ULL*(units-1)},16,0);return done(-1038);}
            memory.write(GuestAddress{args(2)},utf16_bytes(encoded));   // 含結尾 NUL（encoded.size()<units 已核對）
        }else{
            if(!capacity)return done(1006);require(args(2)!=0);
            const auto narrow=utf16_to_ansi(ese_api::display_name(index));
            const auto length=std::min<std::size_t>(capacity-1,narrow.size());
            // ANSI 入口截斷仍回傳成功，並寫入結尾的零。
            ese_api::writable(memory,args(2),length+1);
            if(length)memory.write(GuestAddress{args(2)},std::span(reinterpret_cast<const std::uint8_t*>(narrow.data()),length));
            memory.store(GuestAddress{args(2)+length},8,0);
        }
        return done(0);
    }
    if(name=="JetCloseTable"){
        // 有 LS 且設定了 JET_paramRuntimeCallback 的游標由協程入口先呼叫釋放回呼
        bridge.drop_cursors([&](const EsentState::Cursor& c){return &c==&cursor;});return done(0);
    }
    if(name=="JetDupCursor"){
        // 複本使用叢集索引並位於第一列；搜尋鍵、更新與位置不複製。
        require(d(3)==0,-900);require(!cursor.temporary,-1702);ese_api::writable(memory,args(2),bits/8);
        EsentState::Cursor copy;copy.instance=cursor.instance;copy.session=cursor.session;copy.database=cursor.database;copy.flags=cursor.flags;copy.table=cursor.table;
        copy.opened_level=session.transaction_level;
        const auto id=bridge.add_cursor(std::move(copy));(void)ese_api::move(bridge,bridge.cursors.at(id),INT32_MIN,0);
        memory.store(GuestAddress{args(2)},bits,id);return done(0);
    }
    if(name=="JetGetCursorInfo"){
        require(!d(3) && !d(4));const auto e=ese_api::current(bridge,cursor);
        const auto& t=ese_api::table_of(bridge,cursor);const auto row=t.rows.find(e.bookmark);
        require(row==t.rows.end() || !row->second.owner || row->second.owner==args(0),-1102);   // JET_errWriteConflict：他人持有更新鎖
        return done(0);
    }
    if(name=="JetSetTableSequential"){require(!(d(2)&~3U),-900);ese_api::set_sequential(cursor,d(2));return done(0);}
    if(name=="JetResetTableSequential"){require(!d(2),-900);cursor.scan=EsentState::Scan::Off;return done(0);}
    if(name=="JetGetRecordPosition"){ese_api::get_record_position(bridge,cursor,memory,args(2),d(3));return done(0);}
    if(name=="JetGotoPosition"){cursor.update.reset();ese_api::goto_position(bridge,cursor,memory,args(2));return done(0);}
    if(name=="JetIndexRecordCount" || name=="JetIndexRecordCount2"){
        const bool extended=name=="JetIndexRecordCount2";
        ese_api::index_record_count(bridge,cursor,memory,args(2),extended?args(3):d(3),extended);return done(0);
    }
    if(name=="JetMove"){cursor.update.reset();return done(ese_api::move(bridge,cursor,std::bit_cast<std::int32_t>(d(2)),d(3)));}
    if(name=="JetGetBookmark"){
        const auto bookmark=ese_api::current(bridge,cursor).bookmark;
        return done(write_truncated(memory,args(2),d(3),args(4),bookmark)?-1038:0);
    }
    if(name=="JetGotoBookmark"){
        require(args(2) && d(3) && d(3)<=2000,-1045);const auto bookmark=guest_bytes(memory,args(2),d(3));
        const auto& t=ese_api::table_of(bridge,cursor);const auto row=t.rows.find(bookmark);
        const auto* record=row==t.rows.end()?nullptr:es::visible(row->second,ese_api::view_of(bridge,args(0)));
        if(!record)return done(-1017);   // JET_errRecordDeleted
        cursor.update.reset();cursor.range.reset();ese_api::refresh(bridge,cursor);
        const auto* x=ese_api::index_of(t,cursor);esent::Binary key=bookmark;
        if(x && !x->primary()){const auto keys=es::index_keys(t.def,*x,*record,ese_api::sort_key());if(keys.empty()){cursor.where=EsentState::Where::Before;return done(-1603);}key=keys.front();}
        const auto p=ese_api::lower(cursor,key,bookmark);require(p<ese_api::entry_count(cursor),-1017);ese_api::place(cursor,p);return done(0);
    }
    if(name=="JetGetSecondaryIndexBookmark"){
        require(!d(8),-900);const auto& t=ese_api::table_of(bridge,cursor);const auto* x=ese_api::index_of(t,cursor);require(x && !x->primary(),-1515);
        const auto e=ese_api::current(bridge,cursor);
        const bool a=write_truncated(memory,args(2),d(3),args(4),e.key),b=write_truncated(memory,args(5),d(6),args(7),e.bookmark);
        return done(a || b?-1038:0);
    }
    if(name=="JetGotoSecondaryIndexBookmark"){
        require(!(d(6)&~1U),-900);const auto& t=ese_api::table_of(bridge,cursor);const auto* x=ese_api::index_of(t,cursor);require(x && !x->primary(),-1515);
        require(args(2) && d(3) && d(3)<=2001 && args(4) && d(5) && d(5)<=2000,-1045);
        const auto key=guest_bytes(memory,args(2),d(3)),bookmark=guest_bytes(memory,args(4),d(5));
        cursor.update.reset();cursor.range.reset();ese_api::refresh(bridge,cursor);const auto p=ese_api::lower(cursor,key,bookmark);
        if(p<ese_api::entry_count(cursor) && ese_api::entry(cursor,p).key==key && ese_api::entry(cursor,p).bookmark==bookmark){ese_api::place(cursor,p);return done(0);}
        if(!(d(6)&1))return done(-1017);
        // JET_bitBookmarkPermitVirtualCurrency：停在該項目原本的位置
        cursor.where=EsentState::Where::At;cursor.key=key;cursor.bookmark=bookmark;ese_api::relocate(cursor);return done(0);
    }
    if(name.starts_with("JetSetCurrentIndex")){
        // JetSetCurrentIndex[2|3|4][A|W]：名稱為空或 NULL 時使用主索引（沒有主索引則為循序索引）。
        const bool v4=name.starts_with("JetSetCurrentIndex4"),v3=name.starts_with("JetSetCurrentIndex3"),v2=name.starts_with("JetSetCurrentIndex2");
        const auto grbit=v4?d(4):(v2 || v3)?d(3):0U;const auto raw_itag=v4?d(5):v3?d(4):1U;
        const auto itag=raw_itag?raw_itag:1U;   // itagSequence：0 視為 1，只在 JET_bitNoMove 時使用
        require(grbit==0 || grbit==2,-900);
        const auto& t=ese_api::table_of(bridge,cursor);auto index=text(2);
        const es::IndexDef* x=index.empty()?t.def.primary():t.def.index(index);require(index.empty() || x!=nullptr,-1404);
        if(v4 && args(3)){
            const auto size=static_cast<std::uint32_t>(memory.load(GuestAddress{args(3)},32));require(size>=(x86_?16U:20U),-1003);
            require(x && memory.load(GuestAddress{args(3)+4},32)==x->object && memory.load(GuestAddress{args(3)+8},32)==index_hash(x->name),-1416);   // JET_errInvalidIndexId
        }
        const std::string chosen=x && !x->primary()?x->name:std::string{};
        if(grbit==0 && chosen==cursor.index)return done(0);   // 已是目前索引：JET_bitMoveFirst 被忽略，位置、範圍與搜尋鍵不變
        std::optional<esent::Binary> bookmark;
        if(grbit==2)bookmark=ese_api::current(bridge,cursor).bookmark;   // JET_bitNoMove：需要目前記錄
        cursor.index=chosen;cursor.range.reset();cursor.search.reset();ese_api::invalidate(cursor);
        if(!bookmark){
            cursor.where=EsentState::Where::Before;const auto result=ese_api::move(bridge,cursor,INT32_MIN,0);
            return done(result==-1603?0:result);
        }
        const auto& row=t.rows.at(*bookmark);const auto* record=es::visible(row,ese_api::view_of(bridge,args(0)));require(record!=nullptr,-1603);
        esent::Binary key=*bookmark;
        if(x && !x->primary()){
            // itagSequence 是索引中多值欄位的第幾個值（不是排序去重後的第幾個鍵）：只保留該值計算這一列在索引中的鍵。
            es::Record only=*record;
            for(const auto& seg:x->segments){
                const auto& col=ese_api::column_of(t.def,seg.column);if(!(col.flags&es::column_multivalued))continue;
                const auto values=es::values_of(t.def,only,seg.column);
                if(values.empty()){require(itag==1,-1603);break;}
                require(itag<=values.size(),-1603);only[seg.column]=es::Values{values[itag-1]};break;
            }
            const auto keys=es::index_keys(t.def,*x,only,ese_api::sort_key());require(!keys.empty(),-1603);key=keys.front();
        }
        ese_api::refresh(bridge,cursor);const auto p=ese_api::lower(cursor,key,*bookmark);require(p<ese_api::entry_count(cursor),-1603);
        ese_api::place(cursor,p);return done(0);
    }
    if(name=="JetMakeKey"){
        std::optional<esent::Binary> data;if(args(2) || d(3))data=guest_bytes(memory,args(2),d(3));
        ese_api::make_key(bridge,cursor,data?&*data:nullptr,d(4));return done(0);
    }
    if(name=="JetSeek"){cursor.update.reset();return done(ese_api::seek(bridge,cursor,d(2)));}
    if(name=="JetSetIndexRange")return done(ese_api::set_range(bridge,cursor,d(2)));
    if(name=="JetRetrieveKey"){
        require(!(d(5)&~1U),-900);
        if(d(5)&1){require(cursor.search.has_value(),-1608);(void)write_truncated(memory,args(2),d(3),args(4),cursor.search->bytes);return done(0);}
        const auto key=ese_api::current(bridge,cursor).key;return done(write_truncated(memory,args(2),d(3),args(4),key)?1006:0);
    }
    if(name=="JetPrepareUpdate"){ese_api::prepare_update(bridge,cursor,d(2));return done(0);}
    if(name=="JetUpdate" || name=="JetUpdate2"){
        if(name=="JetUpdate2")require(!(d(5)&~1U),-900);   // JET_bitUpdateCheckESE97Compatibility
        return done(ese_api::update_record(bridge,cursor,memory,args));
    }
    if(name=="JetDelete"){ese_api::delete_current(bridge,cursor);return done(0);}
    if(name=="JetSetColumn"){
        // JET_SETINFO {cbStruct, ibLongValue, itagSequence}
        std::uint32_t offset=0,itag=0;
        if(args(6)){memory.check(GuestAddress{args(6)},12,Access::Read);require(memory.load(GuestAddress{args(6)},32)>=12);
            offset=static_cast<std::uint32_t>(memory.load(GuestAddress{args(6)+4},32));itag=static_cast<std::uint32_t>(memory.load(GuestAddress{args(6)+8},32));}
        const auto grbit=d(5);std::optional<esent::Binary> data;
        if(grbit&ese_api::set_size)data=esent::Binary(d(4),0);
        else if(args(3))data=guest_bytes(memory,args(3),d(4));
        else require(!d(4),-1003);
        return done(ese_api::set_column(bridge,cursor,d(2),std::move(data),grbit,offset,itag));
    }
    if(name=="JetSetColumns"){
        // JET_SETCOLUMN：任何一項失敗即回傳該錯誤；最後一項的警告成為回傳值。
        const auto count=d(3);require(count<=65536);if(!count)return done(0);require(args(2)!=0);
        const unsigned size=x86_?28U:40U,pointer=x86_?4U:8U,base=x86_?8U:16U;
        memory.check(GuestAddress{args(2)},std::uint64_t{count}*size,Access::Write);
        std::int32_t result=0;
        for(std::uint32_t i=0;i<count;++i){
            const auto at=args(2)+std::uint64_t{i}*size;const auto load=[&](unsigned offset){return static_cast<std::uint32_t>(memory.load(GuestAddress{at+offset},32));};
            const auto column=load(0);const auto pv=memory.load(GuestAddress{at+pointer},bits);const auto cb=load(base),grbit=load(base+4),offset=load(base+8),itag=load(base+12);
            std::int32_t status=0;
            try{
                std::optional<esent::Binary> data;
                if(grbit&ese_api::set_size)data=esent::Binary(cb,0);else if(pv)data=guest_bytes(memory,pv,cb);else require(!cb,-1003);
                status=ese_api::set_column(bridge,cursor,column,std::move(data),grbit,offset,itag);
            }catch(const ese_api::Error& error){memory.store(GuestAddress{at+base+16},32,static_cast<std::uint32_t>(error.code));return done(error.code);}
            memory.store(GuestAddress{at+base+16},32,static_cast<std::uint32_t>(status));result=status;
        }
        return done(result);
    }
    if(name=="JetEscrowUpdate"){
        // 只用於帶 JET_bitColumnEscrowUpdate 的固定長度 Long／LongLong 欄位，必須在交易中。
        const auto grbit=d(8);require(!(grbit&~1U),-900);require(session.transaction_level>0,-1054);require(!cursor.update,-1607);
        ese_api::writable(bridge,cursor);
        auto& t=ese_api::table_of(bridge,cursor);const auto& col=ese_api::column_of(t.def,d(2));require(col.flags&es::column_escrow,-1906);
        const auto width=es::fixed_size(col.type);require(d(4)==width && args(3),-1047);require(!d(6) || d(6)==width,-1047);
        const auto e=ese_api::current(bridge,cursor);auto record=ese_api::current_record(bridge,cursor);
        const auto values=es::values_of(t.def,record,col.id);const auto old=values.empty()?esent::Binary(width,0):values[0];
        const auto delta=guest_bytes(memory,args(3),width);
        std::uint64_t sum=ese_api::le_value(old)+ese_api::le_value(delta);
        auto updated=ese_api::le_bytes(sum,width);
        if(d(6)){require(args(5)!=0);memory.write(GuestAddress{args(5)},old);}
        if(args(7)){ese_api::writable(memory,args(7),4);memory.store(GuestAddress{args(7)},32,width);}
        const bool zero=std::all_of(updated.begin(),updated.end(),[](std::uint8_t v){return v==0;});
        record[col.id]={std::move(updated)};
        auto& s=ese_api::store_of(bridge,cursor.database);const auto v=ese_api::view_of(bridge,args(0));
        const bool was_fresh=ese_api::fresh(bridge,cursor,t);const auto before=ese_api::current_record(bridge,cursor);
        // JET_bitColumnDeleteOnZero：值歸零時刪除該列（在同一交易內生效）。
        // 限制：JET_bitEscrowNoRollback 的更新仍隨交易回復（引擎沒有獨立於交易的逃逸版本）。
        const bool remove=zero && (col.flags&es::column_delete_on_zero);
        es::write_row(s,t,e.bookmark,remove?std::nullopt:std::optional<es::Record>(record),v,session.transaction_level);
        if(was_fresh)ese_api::patch(bridge,cursor,t,e.bookmark,&before,remove?nullptr:&record);else ese_api::invalidate(cursor);
        return done(0);
    }
    if(name=="JetGetRecordSize"){
        // JET_RECSIZE：InCopyBuffer 1、RunningTotal 2、Local 4（記錄本身，長值以分離後的參照計）。
        const auto grbit=d(3);require(!(grbit&~7U),-900);require(args(2)!=0);ese_api::writable(memory,args(2),64);
        const auto& t=ese_api::table_of(bridge,cursor);
        const es::Record* record{};if(grbit&1){require(cursor.update.has_value(),-1609);record=&cursor.update->record;}else record=&ese_api::current_record(bridge,cursor);
        auto size=es::record_size(t.def,*record,ese_api::store_of(bridge,cursor.database).page_size);
        if(grbit&4){size.long_data=0;size.long_overhead=0;}
        const std::uint64_t fields[]{size.data,size.long_data,size.overhead,size.long_overhead,size.non_tagged,size.tagged,size.long_values,size.multi_values};
        for(unsigned i=0;i<8;++i){const auto at=args(2)+i*8ULL;const auto base=(grbit&2)?memory.load(GuestAddress{at},64):0;memory.store(GuestAddress{at},64,base+fields[i]);}
        return done(0);
    }
    if(name=="JetGetLock"){
        // 讀取鎖由快照隔離保證；寫入鎖以不變更內容的版本取得更新權，衝突時回傳 JET_errWriteConflict。
        const auto grbit=d(2);require(grbit==1 || grbit==2,-900);require(session.transaction_level>0,-1054);
        const auto e=ese_api::current(bridge,cursor);
        if(grbit==2){
            ese_api::writable(bridge,cursor);auto& t=ese_api::table_of(bridge,cursor);const auto record=ese_api::current_record(bridge,cursor);
            const bool was_fresh=ese_api::fresh(bridge,cursor,t);
            es::write_row(ese_api::store_of(bridge,cursor.database),t,e.bookmark,record,ese_api::view_of(bridge,args(0)),session.transaction_level);
            if(was_fresh)ese_api::mark_built(bridge,cursor,t);
        }
        return done(0);
    }
    if(name=="JetSetLS" || name=="JetGetLS"){
        // LS：游標或資料表的應用程式內容；需要 JET_paramRuntimeCallback 才能在關閉時釋放。
        const auto grbit=d(3);require(!(grbit&~7U) && (grbit&6U)!=6U,-900);const bool table=grbit&4;
        const auto nil=x86_?std::uint64_t{UINT32_MAX}:UINT64_MAX;
        std::uint64_t* slot{};std::uint64_t scratch=nil;
        const auto key=std::pair{cursor.database,ese_api::table_of(bridge,cursor).def.object};
        if(table){if(const auto it=bridge.table_ls.find(key);it!=bridge.table_ls.end())scratch=it->second;}
        else if(cursor.ls)scratch=*cursor.ls;
        slot=&scratch;
        const auto store_back=[&](){
            if(table){if(*slot==nil)bridge.table_ls.erase(key);else bridge.table_ls[key]=*slot;}
            else{if(*slot==nil)cursor.ls.reset();else cursor.ls=*slot;}
        };
        if(name=="JetSetLS"){
            const auto ls=args(2);
            if(grbit&1){*slot=nil;store_back();return done(0);}   // JET_bitLSReset
            require(ls!=nil,-1003);
            require(bridge.instance(cursor.instance).parameters.at(73).number!=0,-3000);   // JET_errLSCallbackNotSpecified
            require(*slot==nil,-3001);                                                      // JET_errLSAlreadySet
            *slot=ls;store_back();return done(0);
        }
        ese_api::writable(memory,args(2),bits/8);memory.store(GuestAddress{args(2)},bits,*slot);
        if(*slot==nil)return done(-3002);   // JET_errLSNotSet
        if(grbit&1){*slot=nil;store_back();}
        return done(0);
    }
    if(name=="JetRetrieveColumn")return done(ese_api::retrieve_column(bridge,cursor,memory,args,x86_,nullptr));
    if(name=="JetRetrieveColumns")return done(ese_api::retrieve_columns(bridge,cursor,memory,args,x86_,nullptr));
    return done(-1003);
}
}
