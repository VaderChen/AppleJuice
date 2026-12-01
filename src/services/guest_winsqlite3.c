#include <stddef.h>
#include <stdint.h>

#if defined(__i386__) && defined(_WIN32)
#define SQLCALL __attribute__((stdcall))
#else
#define SQLCALL
#endif

static unsigned ascii_lower(unsigned c) {
    return c>='A' && c<='Z'?c+('a'-'A'):c;
}

int SQLCALL sqlite3_strnicmp(const char *left,const char *right,int count) {
    if (!left || !right) return (left!=NULL)-(right!=NULL);
    for (int i=0;i<count;++i) {
        int a=(int)ascii_lower((unsigned char)left[i]), b=(int)ascii_lower((unsigned char)right[i]);
        if (a!=b || !a) return a-b;
    }
    return 0;
}

int SQLCALL sqlite3_stricmp(const char *left,const char *right) {
    if (!left || !right) return (left!=NULL)-(right!=NULL);
    for (;;) {
        int a=(int)ascii_lower((unsigned char)*left++), b=(int)ascii_lower((unsigned char)*right++);
        if (a!=b || !a) return a-b;
    }
}

/* SQLite 將萬用字元對應到 Unicode 碼點；大小寫摺疊只適用 ASCII。 */
static uint32_t next_codepoint(const unsigned char **cursor) {
    const unsigned char *p=*cursor;
    uint32_t c=*p;
    if (!c) return 0;
    ++p;
    if (c>=0xc0) {
        c=c<0xe0?c&31:c<0xf0?c&15:c<0xf8?c&7:c<0xfc?c&3:c&1;
        while ((*p&0xc0)==0x80) c=(c<<6)|(*p++&63);
        if (c<128 || (c>=0xd800 && c<=0xdfff) || c==0xfffe || c==0xffff) c=0xfffd;
    }
    *cursor=p;
    return c;
}

static int character_set(const unsigned char **pattern,uint32_t value) {
    const unsigned char *p=*pattern;
    int negate=*p=='^', hit=0;
    if (negate) ++p;
    uint32_t previous=0;
    if (*p==']') {hit=value==']';++p;}
    while (*p && *p!=']') {
        uint32_t current=next_codepoint(&p);
        if (current=='-' && previous && *p && *p!=']') {
            uint32_t last=next_codepoint(&p);
            if (previous<=value && value<=last) hit=1;
            previous=0;
        } else {
            if (current==value) hit=1;
            previous=current;
        }
    }
    if (!*p) return 0;
    *pattern=p+1;
    return hit!=negate;
}

/* 最近一個多字元萬用字元保存重試位置。直接失配傳回 1，耗盡重試傳回 2。 */
static int match_pattern(const unsigned char *pattern,const unsigned char *text,int like,uint32_t escape) {
    if (!pattern || !text) return pattern!=text;
    uint32_t many=like?'%':'*', one=like?'_':'?';
    const unsigned char *retry_pattern=NULL,*retry_text=NULL;
    for (;;) {
        uint32_t token=next_codepoint(&pattern);
        if (token && token==many) {
            while (*pattern==many || *pattern==one) {
                if (*pattern++==one && !next_codepoint(&text)) return 2;
            }
            if (!*pattern) return 0;
            retry_pattern=pattern;
            retry_text=text;
            continue;
        }
        const unsigned char *after=text;
        uint32_t value=next_codepoint(&after);
        int matched=0;
        if (!token) {
            if (!value) return 0;
        } else if (value) {
            if (token==one && (!like || token!=escape)) matched=1;
            else if (!like && token=='[') matched=character_set(&pattern,value);
            else {
                if (like && escape && token==escape) token=next_codepoint(&pattern);
                matched=token==value || (like && ascii_lower(token)==ascii_lower(value));
            }
        }
        if (matched) {text=after;continue;}
        if (!retry_text || !*retry_text) return retry_pattern?2:1;
        next_codepoint(&retry_text);
        text=retry_text;
        pattern=retry_pattern;
    }
}

int SQLCALL sqlite3_strglob(const char *pattern,const char *text) {
    return match_pattern((const unsigned char *)pattern,(const unsigned char *)text,0,0);
}
int SQLCALL sqlite3_strlike(const char *pattern,const char *text,unsigned escape) {
    return match_pattern((const unsigned char *)pattern,(const unsigned char *)text,1,escape);
}

/* 計數介面傳回客體唯讀儲存區中的字串，位址在模組載入期間保持有效。 */
struct SqlKeyword {
    unsigned char size;
    char text[sizeof("CURRENT_TIMESTAMP ")];
};
#define KEYWORD(name) {sizeof(#name)-1, #name " "}
static const struct SqlKeyword keywords[]={
    KEYWORD(REINDEX),KEYWORD(INDEXED),KEYWORD(INDEX),KEYWORD(DESC),KEYWORD(ESCAPE),KEYWORD(EACH),
    KEYWORD(CHECK),KEYWORD(KEY),KEYWORD(BEFORE),KEYWORD(FOREIGN),KEYWORD(FOR),KEYWORD(IGNORE),
    KEYWORD(REGEXP),KEYWORD(EXPLAIN),KEYWORD(INSTEAD),KEYWORD(ADD),KEYWORD(DATABASE),KEYWORD(AS),
    KEYWORD(SELECT),KEYWORD(TABLE),KEYWORD(LEFT),KEYWORD(THEN),KEYWORD(END),KEYWORD(DEFERRABLE),
    KEYWORD(ELSE),KEYWORD(EXCLUDE),KEYWORD(DELETE),KEYWORD(TEMPORARY),KEYWORD(TEMP),KEYWORD(OR),
    KEYWORD(ISNULL),KEYWORD(NULLS),KEYWORD(SAVEPOINT),KEYWORD(INTERSECT),KEYWORD(TIES),KEYWORD(NOTNULL),
    KEYWORD(NOT),KEYWORD(NO),KEYWORD(NULL),KEYWORD(LIKE),KEYWORD(EXCEPT),KEYWORD(TRANSACTION),
    KEYWORD(ACTION),KEYWORD(ON),KEYWORD(NATURAL),KEYWORD(ALTER),KEYWORD(RAISE),KEYWORD(EXCLUSIVE),
    KEYWORD(EXISTS),KEYWORD(CONSTRAINT),KEYWORD(INTO),KEYWORD(OFFSET),KEYWORD(OF),KEYWORD(SET),
    KEYWORD(TRIGGER),KEYWORD(RANGE),KEYWORD(GENERATED),KEYWORD(DETACH),KEYWORD(HAVING),KEYWORD(GLOB),
    KEYWORD(BEGIN),KEYWORD(INNER),KEYWORD(REFERENCES),KEYWORD(UNIQUE),KEYWORD(QUERY),KEYWORD(WITHOUT),
    KEYWORD(WITH),KEYWORD(OUTER),KEYWORD(RELEASE),KEYWORD(ATTACH),KEYWORD(BETWEEN),KEYWORD(NOTHING),
    KEYWORD(GROUPS),KEYWORD(GROUP),KEYWORD(CASCADE),KEYWORD(ASC),KEYWORD(DEFAULT),KEYWORD(CASE),
    KEYWORD(COLLATE),KEYWORD(CREATE),KEYWORD(CURRENT_DATE),KEYWORD(IMMEDIATE),KEYWORD(JOIN),KEYWORD(INSERT),
    KEYWORD(MATCH),KEYWORD(PLAN),KEYWORD(ANALYZE),KEYWORD(PRAGMA),KEYWORD(MATERIALIZED),KEYWORD(DEFERRED),
    KEYWORD(DISTINCT),KEYWORD(IS),KEYWORD(UPDATE),KEYWORD(VALUES),KEYWORD(VIRTUAL),KEYWORD(ALWAYS),
    KEYWORD(WHEN),KEYWORD(WHERE),KEYWORD(RECURSIVE),KEYWORD(ABORT),KEYWORD(AFTER),KEYWORD(RENAME),
    KEYWORD(AND),KEYWORD(DROP),KEYWORD(PARTITION),KEYWORD(AUTOINCREMENT),KEYWORD(TO),KEYWORD(IN),
    KEYWORD(CAST),KEYWORD(COLUMN),KEYWORD(COMMIT),KEYWORD(CONFLICT),KEYWORD(CROSS),KEYWORD(CURRENT_TIMESTAMP),
    KEYWORD(CURRENT_TIME),KEYWORD(CURRENT),KEYWORD(PRECEDING),KEYWORD(FAIL),KEYWORD(LAST),KEYWORD(FILTER),
    KEYWORD(REPLACE),KEYWORD(FIRST),KEYWORD(FOLLOWING),KEYWORD(FROM),KEYWORD(FULL),KEYWORD(LIMIT),
    KEYWORD(IF),KEYWORD(ORDER),KEYWORD(RESTRICT),KEYWORD(OTHERS),KEYWORD(OVER),KEYWORD(RETURNING),
    KEYWORD(RIGHT),KEYWORD(ROLLBACK),KEYWORD(ROWS),KEYWORD(ROW),KEYWORD(UNBOUNDED),KEYWORD(UNION),
    KEYWORD(USING),KEYWORD(VACUUM),KEYWORD(VIEW),KEYWORD(WINDOW),KEYWORD(DO),KEYWORD(BY),
    KEYWORD(INITIALLY),KEYWORD(ALL),KEYWORD(PRIMARY),
};
#undef KEYWORD
/* 保留列舉索引，另依 ASCII 順序進行二分搜尋。 */
static const unsigned char sorted_keywords[]={
    99,42,15,100,145,45,95,86,102,17,75,69,105,8,60,70,
    143,74,77,108,6,78,109,110,111,49,79,112,115,80,114,113,
    16,76,23,89,26,3,57,90,142,103,5,24,22,4,40,25,
    47,48,13,117,119,121,122,10,9,123,124,56,59,73,72,58,
    126,11,81,107,2,1,144,61,83,14,33,50,91,30,82,7,
    118,20,39,125,84,88,44,37,36,71,35,38,31,52,51,43,
    29,127,129,67,130,104,85,87,116,146,64,46,55,98,62,12,
    0,68,101,120,128,131,132,133,135,134,32,18,53,19,28,27,
    21,34,106,41,54,136,137,63,92,138,139,93,140,94,96,97,
    141,66,65,
};
int SQLCALL sqlite3_keyword_count(void) {
    return (int)(sizeof(sorted_keywords)/sizeof(*sorted_keywords));
}
int SQLCALL sqlite3_keyword_name(int index,const char **name,int *size) {
    if (!name || !size) return 21;
    if (index<0 || index>=sqlite3_keyword_count()) return 1;
    *name=keywords[index].text;
    *size=keywords[index].size;
    return 0;
}
int SQLCALL sqlite3_keyword_check(const char *name,int size) {
    if (!name || size<=0) return 0;
    int low=0,high=sqlite3_keyword_count();
    while (low<high) {
        int mid=low+(high-low)/2;
        const struct SqlKeyword *entry=&keywords[sorted_keywords[mid]];
        const char *word=entry->text;
        int length=entry->size;
        int i=0;
        while (i<size && i<length && ascii_lower((unsigned char)name[i])==ascii_lower((unsigned char)word[i])) ++i;
        if (i==size && i==length) return 1;
        if (i==size || (i<length && ascii_lower((unsigned char)name[i])<ascii_lower((unsigned char)word[i]))) high=mid;
        else low=mid+1;
    }
    return 0;
}

struct SqlText {const unsigned char *data; unsigned width, big_endian;};
static unsigned sql_unit(struct SqlText text,size_t i) {
    const unsigned char *p=text.data+i*text.width;
    if (text.width==1) return *p;
    return text.big_endian?((unsigned)p[0]<<8)+p[1]:((unsigned)p[1]<<8)+p[0];
}
static int sql_identifier(unsigned c) {
    return (c>='0' && c<='9') || (ascii_lower(c)>='a' && ascii_lower(c)<='z') || c=='$' || c=='_' || c>=128;
}
static int sql_word(struct SqlText text,size_t start,size_t end,const char *word) {
    for (;start<end && *word;++start,++word)
        if (ascii_lower(sql_unit(text,start))!=(unsigned char)*word) return 0;
    return start==end && !*word;
}

/* 一般敘述遇分號即完整。觸發器須在主體的分號之後讀到 END 及最後的分號。 */
enum SqlState { Empty, Complete, Statement, Explain, Create, Trigger, TriggerSemi, TriggerEnd };
static int sql_complete(struct SqlText text) {
    enum SqlState state=Empty;
    for (size_t at=0;;) {
        size_t start=at;
        unsigned c=sql_unit(text,at++);
        if (!c) return state==Complete;
        if (c==' ' || c=='\t' || c=='\r' || c=='\n' || c=='\f') continue;
        if (c=='-' && sql_unit(text,at)=='-') {
            while ((c=sql_unit(text,at)) && c!='\n') ++at;
            continue;
        }
        if (c=='/' && sql_unit(text,at)=='*') {
            ++at;
            while ((c=sql_unit(text,at)) && !(c=='*' && sql_unit(text,at+1)=='/')) ++at;
            if (!c) return 0;
            at+=2;
            continue;
        }
        if (c==';') {
            state=state==Trigger || state==TriggerSemi?TriggerSemi:Complete;
            continue;
        }
        if (sql_identifier(c)) {
            while (sql_identifier(sql_unit(text,at))) ++at;
        } else if (c=='\'' || c=='"' || c=='`' || c=='[') {
            unsigned end=c=='['?']':c;
            while ((c=sql_unit(text,at++)) && c!=end) {}
            if (!c) return 0;
        }
        switch (state) {
        case Empty: case Complete:
            if (sql_word(text,start,at,"explain")) {state=Explain;break;}
            state=sql_word(text,start,at,"create")?Create:Statement;
            break;
        case Explain:
            if (sql_word(text,start,at,"create")) state=Create;
            else if (sql_word(text,start,at,"temp") || sql_word(text,start,at,"temporary") ||
                     sql_word(text,start,at,"trigger") || sql_word(text,start,at,"end") ||
                     sql_word(text,start,at,"explain")) state=Statement;
            break;
        case Create:
            if (sql_word(text,start,at,"trigger")) state=Trigger;
            else if (!sql_word(text,start,at,"temp") && !sql_word(text,start,at,"temporary")) state=Statement;
            break;
        case TriggerSemi:
            state=sql_word(text,start,at,"end")?TriggerEnd:Trigger;
            break;
        case TriggerEnd: state=Trigger;break;
        default: break;
        }
    }
}

int SQLCALL sqlite3_complete(const char *sql) {
    if (!sql) return 0;
    return sql_complete((struct SqlText){(const unsigned char *)sql,1,0});
}
int SQLCALL sqlite3_complete16(const void *sql) {
    if (!sql) return 7;
    struct SqlText text={(const unsigned char *)sql,2,0};
    unsigned bom=sql_unit(text,0);
    if (bom==0xfeff || bom==0xfffe) {
        text.big_endian=bom==0xfffe;
        text.data+=2;
    }
    return sql_complete(text);
}

#ifdef _WIN32
#include <windows.h>

enum { SqlMutexFirstStatic=2, SqlMutexMemory=3, SqlMutexPageMemory=7, SqlMutexTempDir=11, SqlMutexLastStatic=13 };
struct SqlMutex {
    CRITICAL_SECTION gate;
    struct SqlMutex *next,**previous_link;
};
static struct SqlMutex static_mutexes[SqlMutexLastStatic-SqlMutexFirstStatic+1];
static struct SqlMutex *dynamic_mutexes;
static SRWLOCK mutex_list_lock=SRWLOCK_INIT;

static struct SqlMutex *sql_static_mutex(int kind) {
    return &static_mutexes[kind-SqlMutexFirstStatic];
}

#include "guest_winsqlite3_memory.inc"
#include "guest_winsqlite3_string.inc"
#include "guest_winsqlite3_library.inc"

/* 三種檔名在同一個配置內。各名稱前的四個位元組保存相對起點，
   即使檔名或 URI 值是空字串，也能直接找回同一份 URI 參數。 */
struct SqlFilename {
    const char *names[3];
};

static size_t sql_string_bytes(const char *text) {
    const char *end=text;
    while (*end) ++end;
    return (size_t)(end-text)+1;
}

static char *sql_copy_string(char *out,const char *text) {
    do { *out++=*text; } while (*text++);
    return out;
}

static WCHAR *sql_decode(UINT page,const char *text) {
    if (!text) return NULL;
    int count=MultiByteToWideChar(page,0,text,-1,NULL,0);
    if (!count) return NULL;
    WCHAR *wide=sqlite3_malloc64((uint64_t)count*sizeof(*wide));
    if (wide && !MultiByteToWideChar(page,0,text,-1,wide,count)) {
        sqlite3_free(wide);
        return NULL;
    }
    return wide;
}

static char *sql_encode(UINT page,const WCHAR *wide) {
    if (!wide) return NULL;
    int bytes=WideCharToMultiByte(page,0,wide,-1,NULL,0,NULL,NULL);
    if (!bytes) return NULL;
    char *text=sqlite3_malloc(bytes);
    if (text && !WideCharToMultiByte(page,0,wide,-1,text,bytes,NULL,NULL)) {
        sqlite3_free(text);
        return NULL;
    }
    return text;
}

static char *sql_transcode(UINT from,UINT to,const char *text) {
    WCHAR *wide=sql_decode(from,text);
    if (!wide) return NULL;
    char *result=sql_encode(to,wide);
    sqlite3_free(wide);
    return result;
}

WCHAR *SQLCALL sqlite3_win32_utf8_to_unicode(const char *text) {
    return sql_decode(CP_UTF8,text);
}
char *SQLCALL sqlite3_win32_unicode_to_utf8(const WCHAR *wide) {
    return sql_encode(CP_UTF8,wide);
}
char *SQLCALL sqlite3_win32_mbcs_to_utf8_v2(const char *text,int ansi) {
    return sql_transcode(ansi?CP_ACP:CP_OEMCP,CP_UTF8,text);
}
char *SQLCALL sqlite3_win32_utf8_to_mbcs_v2(const char *text,int ansi) {
    return sql_transcode(CP_UTF8,ansi?CP_ACP:CP_OEMCP,text);
}
char *SQLCALL sqlite3_win32_mbcs_to_utf8(const char *text) {
    return sqlite3_win32_mbcs_to_utf8_v2(text,AreFileApisANSI());
}
char *SQLCALL sqlite3_win32_utf8_to_mbcs(const char *text) {
    return sqlite3_win32_utf8_to_mbcs_v2(text,AreFileApisANSI());
}

char *sqlite3_data_directory;
char *sqlite3_temp_directory;

int SQLCALL sqlite3_win32_set_directory8(DWORD type,const char *value) {
    char **directory;
    if (type==1) directory=&sqlite3_data_directory;
    else if (type==2) directory=&sqlite3_temp_directory;
    else return 1;
    CRITICAL_SECTION *gate=&sql_static_mutex(SqlMutexTempDir)->gate;
    EnterCriticalSection(gate);
    char *copy=NULL;
    if (value && *value) {
        copy=sqlite3_malloc64(sql_string_bytes(value));
        if (!copy) {
            LeaveCriticalSection(gate);
            return 7;
        }
        sql_copy_string(copy,value);
    }
    /* 呼叫端可傳入目前的目錄字串，先完成複製才釋放舊值。 */
    sqlite3_free(*directory);
    *directory=copy;
    LeaveCriticalSection(gate);
    return 0;
}

int SQLCALL sqlite3_win32_set_directory16(DWORD type,const WCHAR *value) {
    char *text=sqlite3_win32_unicode_to_utf8(value);
    if (value && !text) return 7;
    int result=sqlite3_win32_set_directory8(type,text);
    sqlite3_free(text);
    return result;
}
int SQLCALL sqlite3_win32_set_directory(DWORD type,const WCHAR *value) {
    return sqlite3_win32_set_directory16(type,value);
}

int SQLCALL sqlite3_win32_is_nt(void) {
    OSVERSIONINFOW version;
    version.dwOSVersionInfoSize=sizeof(version);
    return GetVersionExW(&version) && version.dwPlatformId==VER_PLATFORM_WIN32_NT;
}
void SQLCALL sqlite3_win32_sleep(DWORD milliseconds) {
    Sleep(milliseconds);
}
void SQLCALL sqlite3_win32_write_debug(const char *text,int length) {
    if (!text) return;
    if (length<=0) {
        OutputDebugStringA(text);
        return;
    }
    char message[4096-sizeof(DWORD)];
    unsigned count=(unsigned)length;
    if (count>=sizeof(message)) count=sizeof(message)-1;
    for (unsigned i=0;i<count;++i) message[i]=text[i];
    message[count]=0;
    OutputDebugStringA(message);
}

static const struct SqlFilename *sql_filename_owner(const char *name) {
    const unsigned char *p=(const unsigned char *)name-4;
    uint32_t offset=p[0] | ((uint32_t)p[1]<<8) | ((uint32_t)p[2]<<16) | ((uint32_t)p[3]<<24);
    return (const struct SqlFilename *)(name-offset);
}

const char *SQLCALL sqlite3_create_filename(const char *db,const char *journal,const char *wal,
                                            int pairs,const char **params) {
    const char *names[]={db,journal,wal};
    if (!db || !journal || !wal || pairs<0 || (pairs && !params)) return NULL;
    uint64_t bytes=sizeof(struct SqlFilename)+3*(4+1);
    for (int i=0;i<3;++i) bytes+=sql_string_bytes(names[i]);
    size_t count=(size_t)pairs*2;
    for (size_t i=0;i<count;++i) {
        if (!params[i] || (!(i&1) && !*params[i])) return NULL;
        bytes+=sql_string_bytes(params[i]);
        if (bytes>INT32_MAX) return NULL;
    }
    struct SqlFilename *file=sqlite3_malloc64(bytes);
    if (!file) return NULL;
    char *out=(char *)(file+1);
    for (int i=0;i<3;++i) {
        uint32_t offset=(uint32_t)(out+4-(char *)file);
        for (unsigned shift=0;shift<32;shift+=8) *out++=(char)(offset>>shift);
        file->names[i]=out;
        out=sql_copy_string(out,names[i]);
        if (i==0) {
            for (size_t j=0;j<count;++j) out=sql_copy_string(out,params[j]);
        }
        *out++=0;
    }
    return file->names[0];
}

void SQLCALL sqlite3_free_filename(const char *name) {
    if (name) sqlite3_free((void *)sql_filename_owner(name));
}

const char *SQLCALL sqlite3_filename_database(const char *name) {
    return name?sql_filename_owner(name)->names[0]:NULL;
}
const char *SQLCALL sqlite3_filename_journal(const char *name) {
    return name?sql_filename_owner(name)->names[1]:NULL;
}
const char *SQLCALL sqlite3_filename_wal(const char *name) {
    return name?sql_filename_owner(name)->names[2]:NULL;
}

static const char *sql_find_parameter(const char *name,const char *key,int index) {
    const char *db=sqlite3_filename_database(name);
    if (!db) return NULL;
    const char *entry=db+sql_string_bytes(db);
    while (*entry) {
        const char *value=entry+sql_string_bytes(entry);
        if (key) {
            const char *left=entry,*right=key;
            while (*left && *left==*right) { ++left; ++right; }
            if (*left==*right) return value;
        } else if (index--==0) {
            return entry;
        }
        entry=value+sql_string_bytes(value);
    }
    return NULL;
}

const char *SQLCALL sqlite3_uri_parameter(const char *name,const char *key) {
    return key?sql_find_parameter(name,key,0):NULL;
}
const char *SQLCALL sqlite3_uri_key(const char *name,int index) {
    return index>=0?sql_find_parameter(name,NULL,index):NULL;
}

static unsigned sql_digit(unsigned char c) {
    if (c>='0' && c<='9') return c-'0';
    c=(unsigned char)ascii_lower(c);
    return c>='a' && c<='f'?(unsigned)(c-'a'+10):16;
}

/* 共同處理十進位和十六進位的溢位，以無號幅值涵蓋 INT64_MIN。 */
static int sql_read_magnitude(const char **text,unsigned radix,uint64_t limit,uint64_t *result) {
    uint64_t value=0;
    uint64_t cutoff=limit/radix;
    unsigned last=(unsigned)(limit%radix);
    const char *p=*text;
    unsigned digit;
    while ((digit=sql_digit((unsigned char)*p))<radix) {
        if (value>cutoff || (value==cutoff && digit>last)) return 0;
        value=value*radix+digit;
        ++p;
    }
    *text=p;
    *result=value;
    return 1;
}

int SQLCALL sqlite3_uri_boolean(const char *name,const char *key,int fallback) {
    const char *p=sqlite3_uri_parameter(name,key);
    if (!p) return fallback!=0;
    if (*p>='0' && *p<='9') {
        unsigned radix=10;
        if (*p=='0' && ascii_lower((unsigned char)p[1])=='x' && sql_digit((unsigned char)p[2])<16) {
            radix=16;
            p+=2;
        }
        uint64_t value;
        return sql_read_magnitude(&p,radix,INT32_MAX,&value) && (uint8_t)value!=0;
    }
    if (!sqlite3_stricmp(p,"on") || !sqlite3_stricmp(p,"yes") || !sqlite3_stricmp(p,"true")) return 1;
    if (!sqlite3_stricmp(p,"off") || !sqlite3_stricmp(p,"no") || !sqlite3_stricmp(p,"false")) return 0;
    return fallback!=0;
}

static int sql_decimal_space(char c) {
    return c==' ' || c=='\t' || c=='\n';
}

int64_t SQLCALL sqlite3_uri_int64(const char *name,const char *key,int64_t fallback) {
    const char *p=sqlite3_uri_parameter(name,key);
    if (!p) return fallback;
    uint64_t value;
    if (*p=='0' && ascii_lower((unsigned char)p[1])=='x') {
        p+=2;
        if (!sql_read_magnitude(&p,16,UINT64_MAX,&value) || *p) return fallback;
        return (int64_t)value;
    }
    while (sql_decimal_space(*p)) ++p;
    int negative=*p=='-';
    if (negative || *p=='+') ++p;
    if (*p<'0' || *p>'9') return fallback;
    if (!sql_read_magnitude(&p,10,(uint64_t)INT64_MAX+negative,&value)) return fallback;
    while (sql_decimal_space(*p)) ++p;
    /* SQLite 在第一個 CR、FF 或 VT 截止數字詞元，並接受該空白。 */
    if (*p && *p!='\r' && *p!='\f' && *p!='\v') return fallback;
    return negative?(int64_t)(UINT64_C(0)-value):(int64_t)value;
}


static void sql_detach_database(void);
int SQLCALL SqliteModuleEntry(void *module,unsigned reason,void *reserved) {
    (void)module;
    if (reason==DLL_PROCESS_ATTACH) {
        if (!sql_init_library()) return 0;
        for (int i=SqlMutexFirstStatic;i<=SqlMutexLastStatic;++i) {
            if (!InitializeCriticalSectionEx(&sql_static_mutex(i)->gate,0,0)) {
                while (i>SqlMutexFirstStatic) DeleteCriticalSection(&sql_static_mutex(--i)->gate);
                return 0;
            }
        }
    } else if (reason==DLL_PROCESS_DETACH && !reserved) {
        sql_detach_database();
        sql_free_constants();
        /* 卸載時先回收尚未釋放的臨界區，再由私有 heap 一次回收其儲存空間。 */
        for (struct SqlMutex *m=dynamic_mutexes;m;m=m->next) DeleteCriticalSection(&m->gate);
        for (int i=SqlMutexFirstStatic;i<=SqlMutexLastStatic;++i) DeleteCriticalSection(&sql_static_mutex(i)->gate);
        if (sql_memory.heap && HeapDestroy(sql_memory.heap))
            sql_adjust_memory(-sql_memory.bytes,-sql_memory.blocks,0);
    }
    return 1;
}

int SQLCALL sqlite3_threadsafe(void) {return 1;}

struct SqlMutex *SQLCALL sqlite3_mutex_alloc(int kind) {
    if (kind>=SqlMutexFirstStatic && kind<=SqlMutexLastStatic) return sql_static_mutex(kind);
    if (kind!=0 && kind!=1) return NULL;
    struct SqlMutex *m=sqlite3_malloc(sizeof(*m));
    if (!m) return NULL;
    if (!InitializeCriticalSectionEx(&m->gate,0,0)) {
        sqlite3_free(m);
        return NULL;
    }
    AcquireSRWLockExclusive(&mutex_list_lock);
    m->previous_link=&dynamic_mutexes;
    m->next=dynamic_mutexes;
    if (m->next) m->next->previous_link=&m->next;
    dynamic_mutexes=m;
    ReleaseSRWLockExclusive(&mutex_list_lock);
    return m;
}

void SQLCALL sqlite3_mutex_free(struct SqlMutex *m) {
    if (!m) return;
    AcquireSRWLockExclusive(&mutex_list_lock);
    if (!m->previous_link) {
        ReleaseSRWLockExclusive(&mutex_list_lock);
        return;
    }
    *m->previous_link=m->next;
    if (m->next) m->next->previous_link=m->previous_link;
    ReleaseSRWLockExclusive(&mutex_list_lock);
    DeleteCriticalSection(&m->gate);
    sqlite3_free(m);
}

void SQLCALL sqlite3_mutex_enter(struct SqlMutex *m) {
    if (m) EnterCriticalSection(&m->gate);
}
void SQLCALL sqlite3_mutex_leave(struct SqlMutex *m) {
    if (m) LeaveCriticalSection(&m->gate);
}
int SQLCALL sqlite3_mutex_try(struct SqlMutex *m) {
    return !m || TryEnterCriticalSection(&m->gate)?0:5;
}

#include "guest_winsqlite3_database.inc"
#include "guest_winsqlite3_value.inc"
#include "guest_winsqlite3_table.inc"
#include "guest_winsqlite3_storage.inc"
#include "guest_winsqlite3_function.inc"
#include "guest_winsqlite3_collation.inc"
#include "guest_winsqlite3_rtree.inc"
#include "guest_winsqlite3_hooks.inc"
#include "guest_winsqlite3_connection.inc"
#endif
