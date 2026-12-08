#include <windows.h>
#include <stdint.h>
#include <string.h>
#include <wchar.h>

// 命令列在客體內解析，所有檔案和子程序仍經一般 Win32 入口。
enum { CommandLimit=32767, MaxArguments=256, BatchLimit=8*1024*1024, MaxBatchDepth=32 };

typedef struct CommandState {
    BOOL echo, delayed, unicode_output, exit_process;
    UINT codepage;
    DWORD status;
} CommandState;

typedef struct BatchFrame {
    WCHAR *const *arguments;
    unsigned argc, depth;
    BOOL leave;
} BatchFrame;

typedef struct CommandArgs {
    WCHAR *values[MaxArguments];
    unsigned count;
} CommandArgs;

static void *allocate(SIZE_T bytes) { return HeapAlloc(GetProcessHeap(),0,bytes); }
static void discard(void *memory) { if (memory) HeapFree(GetProcessHeap(),0,memory); }
static BOOL space(WCHAR c) { return c==L' ' || c==L'\t'; }
static WCHAR lower(WCHAR c) { return (c>=L'A' && c<=L'Z')?(WCHAR)(c+32):c; }
static const WCHAR *skip_space(const WCHAR *text) { while (space(*text)) ++text; return text; }

static BOOL equal(const WCHAR *a,const WCHAR *b) {
    while (*a && lower(*a)==lower(*b)) {++a;++b;}
    return !*a && !*b;
}

static void write_all(HANDLE output,const void *data,DWORD count) {
    const BYTE *at=data;
    while (count) {
        DWORD wrote=0;
        if (!WriteFile(output,at,count,&wrote,NULL) || !wrote) return;
        at+=wrote;
        count-=wrote;
    }
}

static void print_text(const CommandState *state,DWORD handle_kind,const WCHAR *text) {
    HANDLE output=GetStdHandle(handle_kind);
    if (!output || output==INVALID_HANDLE_VALUE || !*text) return;
    const DWORD length=(DWORD)wcslen(text);
    DWORD mode=0, completed=0;
    if (GetConsoleMode(output,&mode) && WriteConsoleW(output,text,length,&completed,NULL))
        return;
    if (state->unicode_output) {
        write_all(output,text,length*sizeof(WCHAR));
        return;
    }
    UINT cp=state->codepage?state->codepage:GetConsoleOutputCP();
    if (!cp) cp=GetOEMCP();
    const int count=WideCharToMultiByte(cp,0,text,(int)length,NULL,0,NULL,NULL);
    char *encoded=count>0?allocate((SIZE_T)count):NULL;
    if (encoded && WideCharToMultiByte(cp,0,text,(int)length,encoded,count,NULL,NULL))
        write_all(output,encoded,(DWORD)count);
    discard(encoded);
}

static DWORD error_message(const CommandState *state,DWORD error) {
    WCHAR *text=NULL;
    if (FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER|FORMAT_MESSAGE_FROM_SYSTEM|FORMAT_MESSAGE_IGNORE_INSERTS,
                       NULL,error,0,(LPWSTR)&text,0,NULL) && text) {
        print_text(state,STD_ERROR_HANDLE,text);
        LocalFree(text);
    } else print_text(state,STD_ERROR_HANDLE,L"Command failed.\r\n");
    return 1;
}

static BOOL append(WCHAR *output,SIZE_T *used,const WCHAR *input,SIZE_T count) {
    if (count>CommandLimit-*used) return FALSE;
    if (count) memcpy(output+*used,input,count*sizeof(WCHAR));
    *used+=count;
    output[*used]=0;
    return TRUE;
}

static unsigned decimal(WCHAR *out,DWORD value) {
    WCHAR reverse[10];
    unsigned count=0;
    do {reverse[count++]=(WCHAR)(L'0'+value%10);value/=10;} while (value);
    for (unsigned n=0;n<count;++n) out[n]=reverse[count-n-1];
    out[count]=0;
    return count;
}

static BOOL read_uint(const WCHAR *text,DWORD *out) {
    DWORD result=0;
    if (!*text) return FALSE;
    for (;*text;++text) {
        if (*text<L'0' || *text>L'9' || result>(UINT32_MAX-(DWORD)(*text-L'0'))/10) return FALSE;
        result=result*10+(DWORD)(*text-L'0');
    }
    *out=result;
    return TRUE;
}

// 在同一行切割前展開百分比變數。延遲展開則在執行各段時處理。
static BOOL append_variable(WCHAR *output,SIZE_T *used,const WCHAR *name,SIZE_T length,const CommandState *state) {
    if (length>CommandLimit) return FALSE;
    WCHAR *variable=allocate((length+1)*sizeof(WCHAR));
    if (!variable) return FALSE;
    memcpy(variable,name,length*sizeof(WCHAR));
    variable[length]=0;
    SetLastError(0);
    const DWORD count=GetEnvironmentVariableW(variable,NULL,0);
    BOOL result=TRUE;
    if (!count && GetLastError()==ERROR_ENVVAR_NOT_FOUND && equal(variable,L"ERRORLEVEL")) {
        WCHAR value[11];
        result=append(output,used,value,decimal(value,state->status));
    } else if (count) {
        if (count>CommandLimit-*used+1) result=FALSE;
        else {
            const DWORD copied=GetEnvironmentVariableW(variable,output+*used,count);
            if (copied>=count) result=FALSE;
            else *used+=copied;
        }
    }
    discard(variable);
    return result;
}

static BOOL append_quoted(WCHAR *output,SIZE_T *used,const WCHAR *value) {
    if (!append(output,used,L"\"",1)) return FALSE;
    for (const WCHAR *at=value;*at;) {
        const WCHAR *next=at;
        while (*next==L'\\') ++next;
        const SIZE_T slashes=(SIZE_T)(next-at);
        if (!append(output,used,at,slashes)) return FALSE;
        if ((*next==L'"' || !*next) && !append(output,used,at,slashes)) return FALSE;
        if (*next==L'"' && !append(output,used,L"\\",1)) return FALSE;
        if (*next && !append(output,used,next,1)) return FALSE;
        at=*next?next+1:next;
    }
    return append(output,used,L"\"",1);
}

static WCHAR *expand(const WCHAR *text,const CommandState *state,const BatchFrame *frame,WCHAR marker) {
    WCHAR *output=allocate((CommandLimit+1)*sizeof(WCHAR));
    if (!output) return NULL;
    output[0]=0;
    SIZE_T used=0;
    BOOL quote=FALSE, ok=TRUE;
    for (const WCHAR *at=text;*at && ok;) {
        if (*at==L'"') quote=!quote;
        if (*at==L'^' && !quote && at[1]) {
            ok=append(output,&used,at,2);at+=2;
        } else if (*at!=marker || !at[1]) {
            ok=append(output,&used,at++,1);
        } else if (marker==L'%' && at[1]==L'%') {
            ok=append(output,&used,at,1);at+=2;
        } else if (marker==L'%' && frame && at[1]>=L'0' && at[1]<=L'9') {
            const unsigned index=(unsigned)(at[1]-L'0');
            if (index<frame->argc) {
                const WCHAR *value=frame->arguments[index];
                ok=quote?append(output,&used,value,wcslen(value)):append_quoted(output,&used,value);
            }
            at+=2;
        } else if (marker==L'%' && frame && at[1]==L'*') {
            for (unsigned i=1;i<frame->argc && ok;++i) {
                if (i>1) ok=append(output,&used,L" ",1);
                if (ok) ok=append_quoted(output,&used,frame->arguments[i]);
            }
            at+=2;
        } else {
            const WCHAR *end=wcschr(at+1,marker);
            if (end) {
                ok=append_variable(output,&used,at+1,(SIZE_T)(end-at-1),state);
                at=end+1;
            } else ok=append(output,&used,at++,1);
        }
    }
    if (!ok) {discard(output);return NULL;}
    return output;
}

// 不透過宿主 shell 與 CRT 拆解客體命令，保留引號和 caret 的客體語義。
static BOOL tokenize(WCHAR *text,CommandArgs *result) {
    WCHAR *read=text,*write=text;
    result->count=0;
    while (*read) {
        while (space(*read)) ++read;
        if (!*read) break;
        if (result->count==MaxArguments) return FALSE;
        result->values[result->count++]=write;
        BOOL quoted=FALSE;
        while (*read && (quoted || !space(*read))) {
            if (*read==L'"') {quoted=!quoted;++read;continue;}
            if (*read==L'^' && !quoted && read[1]) ++read;
            *write++=*read++;
        }
        while (space(*read)) ++read;
        *write++=0;
    }
    return TRUE;
}

static DWORD full_path(const WCHAR *source,WCHAR **output) {
    const DWORD length=GetFullPathNameW(source,0,NULL,NULL);
    if (!length) return GetLastError();
    if (length>CommandLimit) return ERROR_FILENAME_EXCED_RANGE;
    WCHAR *path=allocate(length*sizeof(WCHAR));
    if (!path) return ERROR_NOT_ENOUGH_MEMORY;
    const DWORD copied=GetFullPathNameW(source,length,path,NULL);
    if (!copied || copied>=length) {
        const DWORD error=copied?ERROR_INSUFFICIENT_BUFFER:GetLastError();
        discard(path);return error;
    }
    *output=path;
    return 0;
}

static const WCHAR *file_name(const WCHAR *path) {
    const WCHAR *leaf=path;
    for (const WCHAR *p=path;*p;++p)
        if (*p==L'\\' || *p==L'/' || *p==L':') leaf=p+1;
    return leaf;
}

static BOOL wildcard(const WCHAR *text) {return wcschr(text,L'*') || wcschr(text,L'?');}

static BOOL confirm(const CommandState *state,const WCHAR *target) {
    print_text(state,STD_OUTPUT_HANDLE,target);
    print_text(state,STD_OUTPUT_HANDLE,L", Delete (Y/N)? ");
    HANDLE input=GetStdHandle(STD_INPUT_HANDLE);
    if (!input || input==INVALID_HANDLE_VALUE) return FALSE;
    char first=0;
    for (;;) {
        char byte;DWORD got=0;
        if (!ReadFile(input,&byte,1,&got,NULL) || !got) break;
        if (byte=='\n') break;
        if (!first && byte!=' ' && byte!='\t' && byte!='\r') first=byte;
    }
    return first=='Y' || first=='y';
}

static DWORD delete_one(const WCHAR *path,DWORD attributes,BOOL force) {
    if (attributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DEVICE))
        return ERROR_ACCESS_DENIED;
    const BOOL changed=force && (attributes&FILE_ATTRIBUTE_READONLY)!=0;
    if (changed && !SetFileAttributesW(path,attributes&~FILE_ATTRIBUTE_READONLY)) return GetLastError();
    if (DeleteFileW(path)) return 0;
    const DWORD error=GetLastError();
    if (changed) (void)SetFileAttributesW(path,attributes);
    return error;
}

static DWORD delete_pattern(const CommandState *state,const WCHAR *source,BOOL force,BOOL quiet,BOOL prompt) {
    WCHAR *path=NULL;
    DWORD error=full_path(source,&path);
    if (error) return error;
    DWORD attrs=GetFileAttributesW(path);
    const WCHAR *leaf=file_name(path);
    const BOOL directory=attrs!=INVALID_FILE_ATTRIBUTES && (attrs&FILE_ATTRIBUTE_DIRECTORY);
    if (!directory && !wildcard(leaf)) {
        if (attrs==INVALID_FILE_ATTRIBUTES) error=GetLastError();
        else if (!prompt || confirm(state,path)) error=delete_one(path,attrs,force);
        discard(path);
        return error;
    }
    if (!quiet && !prompt && (directory || equal(leaf,L"*") || equal(leaf,L"*.*")) && !confirm(state,path)) {
        discard(path);
        return 0;
    }
    WCHAR *pattern=allocate((CommandLimit+1)*sizeof(WCHAR)),*target=allocate((CommandLimit+1)*sizeof(WCHAR));
    if (!pattern || !target) {discard(path);discard(pattern);discard(target);return ERROR_NOT_ENOUGH_MEMORY;}
    SIZE_T prefix=0;
    if (directory) {
        const SIZE_T length=wcslen(path);
        if (!append(pattern,&prefix,path,length) ||
            (path[length-1]!=L'\\' && !append(pattern,&prefix,L"\\",1))) error=ERROR_FILENAME_EXCED_RANGE;
        if (!error) {SIZE_T used=prefix;if(!append(pattern,&used,L"*",1))error=ERROR_FILENAME_EXCED_RANGE;}
    } else {wcscpy(pattern,path);prefix=(SIZE_T)(leaf-path);}
    if (error) {discard(path);discard(pattern);discard(target);return error;}
    WIN32_FIND_DATAW item;
    HANDLE find=FindFirstFileW(pattern,&item);
    if (find==INVALID_HANDLE_VALUE) error=GetLastError();
    else {
        BOOL matched=FALSE;
        memcpy(target,pattern,prefix*sizeof(WCHAR));
        do {
            if (item.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_SYSTEM|FILE_ATTRIBUTE_HIDDEN)) continue;
            SIZE_T used=prefix;
            if (!append(target,&used,item.cFileName,wcslen(item.cFileName))) {
                if (!error) error=ERROR_FILENAME_EXCED_RANGE;
                continue;
            }
            matched=TRUE;
            if (!prompt || confirm(state,target)) {
                const DWORD item_error=delete_one(target,item.dwFileAttributes,force);
                if (item_error && !error) error=item_error;
            }
        } while (FindNextFileW(find,&item));
        const DWORD scan=GetLastError();
        FindClose(find);
        if (!error && scan!=ERROR_NO_MORE_FILES) error=scan;
        else if (!error && !matched) error=ERROR_FILE_NOT_FOUND;
    }
    discard(path);discard(pattern);discard(target);
    return error;
}

static DWORD delete_files(const CommandState *state,const CommandArgs *args) {
    BOOL force=FALSE,quiet=FALSE,prompt=FALSE;
    unsigned operands=0;
    for (unsigned i=1;i<args->count;++i) {
        const WCHAR *word=args->values[i];
        if (word[0]!=L'/') {++operands;continue;}
        if (equal(word,L"/f")) force=TRUE;
        else if (equal(word,L"/q")) quiet=TRUE;
        else if (equal(word,L"/p")) prompt=TRUE;
        else return error_message(state,ERROR_NOT_SUPPORTED);
    }
    if (!operands) return error_message(state,ERROR_INVALID_PARAMETER);
    DWORD failure=0;
    for (unsigned i=1;i<args->count;++i) {
        if (args->values[i][0]==L'/') continue;
        const DWORD error=delete_pattern(state,args->values[i],force,quiet,prompt);
        if (error) failure=error_message(state,error);
    }
    return failure;
}

static BOOL replace_name_part(WCHAR *out,SIZE_T *used,const WCHAR *name,SIZE_T length,const WCHAR *pattern,SIZE_T width) {
    SIZE_T consumed=0;
    for (SIZE_T i=0;i<width;++i) {
        if (pattern[i]==L'*') {
            if (!append(out,used,name+consumed,length-consumed)) return FALSE;
            consumed=length;
        } else {
            if (pattern[i]==L'?') {
                if (consumed<length && !append(out,used,name+consumed,1)) return FALSE;
            } else if (!append(out,used,pattern+i,1)) return FALSE;
            if (consumed<length) ++consumed;
        }
    }
    return TRUE;
}

static DWORD rename_one(WCHAR *from,WCHAR *to,SIZE_T prefix,const WCHAR *old_name,const WCHAR *new_name) {
    SIZE_T src=prefix,dst=prefix;
    if (!append(from,&src,old_name,wcslen(old_name))) return ERROR_FILENAME_EXCED_RANGE;
    if (wildcard(new_name)) {
        const WCHAR *old_dot=wcsrchr(old_name,L'.'),*new_dot=wcsrchr(new_name,L'.');
        const SIZE_T old_stem=old_dot?(SIZE_T)(old_dot-old_name):wcslen(old_name);
        const SIZE_T new_stem=new_dot?(SIZE_T)(new_dot-new_name):wcslen(new_name);
        if (!replace_name_part(to,&dst,old_name,old_stem,new_name,new_stem)) return ERROR_FILENAME_EXCED_RANGE;
        if (new_dot && new_dot[1]) {
            const WCHAR *extension=old_dot?old_dot+1:L"";
            if (!append(to,&dst,L".",1) ||
                !replace_name_part(to,&dst,extension,wcslen(extension),new_dot+1,wcslen(new_dot+1)))
                return ERROR_FILENAME_EXCED_RANGE;
        }
    } else if (!append(to,&dst,new_name,wcslen(new_name))) return ERROR_FILENAME_EXCED_RANGE;
    if (dst==prefix) return ERROR_INVALID_NAME;
    return MoveFileW(from,to)?0:GetLastError();
}

static DWORD rename_files(const CommandState *state,const CommandArgs *args) {
    if (args->count!=3 || !*args->values[2] || wcspbrk(args->values[2],L"\\/:") ||
        equal(args->values[2],L".") || equal(args->values[2],L"..")) return error_message(state,ERROR_INVALID_PARAMETER);
    WCHAR *path=NULL;
    DWORD error=full_path(args->values[1],&path);
    if (error) return error_message(state,error);
    const WCHAR *leaf=file_name(path);
    const SIZE_T prefix=(SIZE_T)(leaf-path);
    WCHAR *from=allocate((CommandLimit+1)*sizeof(WCHAR)),*to=allocate((CommandLimit+1)*sizeof(WCHAR));
    if (!from || !to) error=ERROR_NOT_ENOUGH_MEMORY;
    else {
        memcpy(from,path,prefix*sizeof(WCHAR));
        memcpy(to,path,prefix*sizeof(WCHAR));
        if (!wildcard(leaf)) error=rename_one(from,to,prefix,leaf,args->values[2]);
        else {
            WIN32_FIND_DATAW item;
            HANDLE find=FindFirstFileW(path,&item);
            if (find==INVALID_HANDLE_VALUE) error=GetLastError();
            else {
                do {
                    if (equal(item.cFileName,L".") || equal(item.cFileName,L"..")) continue;
                    const DWORD item_error=rename_one(from,to,prefix,item.cFileName,args->values[2]);
                    if (!error && item_error) error=item_error;
                } while (FindNextFileW(find,&item));
                const DWORD scan=GetLastError();
                FindClose(find);
                if (!error && scan!=ERROR_NO_MORE_FILES) error=scan;
            }
        }
    }
    discard(path);discard(from);discard(to);
    return error?error_message(state,error):0;
}

static BOOL batch_name(const WCHAR *name) {
    const WCHAR *suffix=wcsrchr(file_name(name),L'.');
    return suffix && (equal(suffix,L".bat") || equal(suffix,L".cmd"));
}

static DWORD execute_line(CommandState *state,BatchFrame *frame,const WCHAR *line);

static DWORD read_batch(const CommandState *state,const WCHAR *name,WCHAR **out) {
    HANDLE input=CreateFileW(name,GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
                             NULL,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL);
    if (input==INVALID_HANDLE_VALUE) return GetLastError();
    DWORD error=0;
    LARGE_INTEGER size;
    BYTE *bytes=NULL;
    DWORD count=0;
    if (!GetFileSizeEx(input,&size)) error=GetLastError();
    else if (size.QuadPart<0 || size.QuadPart>BatchLimit) error=ERROR_FILE_TOO_LARGE;
    else if (!(bytes=allocate((SIZE_T)size.QuadPart+2))) error=ERROR_NOT_ENOUGH_MEMORY;
    else {
        const DWORD wanted=(DWORD)size.QuadPart;
        while (count<wanted) {
            DWORD read=0;
            if (!ReadFile(input,bytes+count,wanted-count,&read,NULL)) {error=GetLastError();break;}
            if (!read) break;
            count+=read;
        }
    }
    CloseHandle(input);
    WCHAR *result=NULL;
    if (!error && count>=2 && bytes[0]==0xff && bytes[1]==0xfe) {
        if (count%2) error=ERROR_NO_UNICODE_TRANSLATION;
        else if (!(result=allocate(count))) error=ERROR_NOT_ENOUGH_MEMORY;
        else {
            for (DWORD i=2;i<count;i+=2) result[(i-2)/2]=(WCHAR)(bytes[i]|((WORD)bytes[i+1]<<8));
            result[count/2-1]=0;
        }
    } else if (!error) {
        UINT cp=state->codepage?state->codepage:GetConsoleCP();
        if (!cp) cp=GetOEMCP();
        DWORD start=0;
        if (count>=3 && bytes[0]==0xef && bytes[1]==0xbb && bytes[2]==0xbf) {start=3;cp=CP_UTF8;}
        const DWORD length=count-start;
        const int chars=length?MultiByteToWideChar(cp,0,(const char *)bytes+start,(int)length,NULL,0):0;
        if (length && !chars) error=GetLastError();
        else if (!(result=allocate(((SIZE_T)chars+1)*sizeof(WCHAR)))) error=ERROR_NOT_ENOUGH_MEMORY;
        else if (chars && !MultiByteToWideChar(cp,0,(const char *)bytes+start,(int)length,result,chars)) error=GetLastError();
        else result[chars]=0;
    }
    discard(bytes);
    if (error) {discard(result);return error;}
    *out=result;
    return 0;
}

static DWORD run_batch(CommandState *state,BatchFrame *parent,const CommandArgs *args,BOOL called) {
    const unsigned depth=parent?parent->depth+1:1;
    if (depth>MaxBatchDepth) return error_message(state,ERROR_STACK_OVERFLOW);
    WCHAR *path=NULL,*text=NULL;
    DWORD error=full_path(args->values[0],&path);
    if (!error) error=read_batch(state,path,&text);
    discard(path);
    if (error) return error_message(state,error);
    if (parent && !called) parent->leave=TRUE;
    BatchFrame frame={args->values,args->count,depth,FALSE};
    WCHAR *line=allocate((CommandLimit+1)*sizeof(WCHAR));
    if (!line) {discard(text);return error_message(state,ERROR_NOT_ENOUGH_MEMORY);}
    const WCHAR *at=text;
    while (*at && *at!=0x1a && !frame.leave && !state->exit_process) {
        SIZE_T length=0;
        line[0]=0;
        BOOL continued;
        do {
            const WCHAR *first=at;
            while (*at && *at!=L'\r' && *at!=L'\n' && *at!=0x1a) ++at;
            const WCHAR *last=at;
            for (const WCHAR *p=last;p>first && p[-1]==L'^';--p) --last;
            continued=(*at==L'\r' || *at==L'\n') && ((SIZE_T)(at-last)&1);
            if (!append(line,&length,first,(SIZE_T)(at-first)-(continued?1u:0u))) {
                state->status=error_message(state,ERROR_FILENAME_EXCED_RANGE);
                frame.leave=TRUE;
                break;
            }
            if (*at==L'\r') ++at;
            if (*at==L'\n') ++at;
        } while (continued && *at && *at!=0x1a);
        if (!frame.leave) state->status=execute_line(state,&frame,line);
    }
    discard(line);discard(text);
    return state->status;
}

static DWORD external_command(const CommandState *state,const CommandArgs *args) {
    WCHAR *line=allocate((CommandLimit+1)*sizeof(WCHAR));
    if (!line) return error_message(state,ERROR_NOT_ENOUGH_MEMORY);
    SIZE_T used=0;
    BOOL ok=TRUE;
    for (unsigned i=0;i<args->count && ok;++i) {
        if (i) ok=append(line,&used,L" ",1);
        if (ok) ok=append_quoted(line,&used,args->values[i]);
    }
    if (!ok) {discard(line);return error_message(state,ERROR_FILENAME_EXCED_RANGE);}
    STARTUPINFOW startup={0};
    startup.cb=sizeof(startup);
    PROCESS_INFORMATION process={0};
    const BOOL started=CreateProcessW(NULL,line,NULL,NULL,TRUE,0,NULL,NULL,&startup,&process);
    const DWORD launch_error=started?0:GetLastError();
    discard(line);
    if (!started) {
        if (launch_error==ERROR_FILE_NOT_FOUND || launch_error==ERROR_PATH_NOT_FOUND) {
            print_text(state,STD_ERROR_HANDLE,L"The command or executable was not found.\r\n");
            return 9009;
        }
        return error_message(state,launch_error);
    }
    CloseHandle(process.hThread);
    DWORD result=0;
    DWORD error=0;
    if (WaitForSingleObject(process.hProcess,INFINITE)!=WAIT_OBJECT_0 || !GetExitCodeProcess(process.hProcess,&result))
        error=GetLastError();
    CloseHandle(process.hProcess);
    return error?error_message(state,error):result;
}

static DWORD execute_segment(CommandState *state,BatchFrame *frame,WCHAR *line) {
    WCHAR *temporary=state->delayed?expand(line,state,frame,L'!'):NULL;
    if (state->delayed && !temporary) return error_message(state,ERROR_NOT_ENOUGH_MEMORY);
    if (temporary) line=temporary;
    const WCHAR *begin=skip_space(line);
    if (!*begin || (begin[0]==L':' && begin[1]==L':')) {discard(temporary);return state->status;}
    const WCHAR *tail=begin;
    while (*tail && !space(*tail)) ++tail;
    tail=skip_space(tail);
    // 內建命令的引數先保留原文，echo/SET 仍可帶空格與引號。
    WCHAR *raw=allocate((wcslen(tail)+1)*sizeof(WCHAR));
    if (!raw) {discard(temporary);return error_message(state,ERROR_NOT_ENOUGH_MEMORY);}
    wcscpy(raw,tail);
    CommandArgs args;
    DWORD result=state->status;
    if (!tokenize(line,&args)) result=error_message(state,ERROR_FILENAME_EXCED_RANGE);
    else if (args.count) {
        const WCHAR *command=args.values[0];
        if (equal(command,L"rem") || *command==L':') {
            // 註解與標籤不改變 ERRORLEVEL。
        } else if (equal(command,L"echo") || equal(command,L"echo.")) {
            if (equal(raw,L"off")) state->echo=FALSE;
            else if (equal(raw,L"on")) state->echo=TRUE;
            else {
                print_text(state,STD_OUTPUT_HANDLE,*raw?raw:equal(command,L"echo.")?L"":state->echo?L"ECHO is on.":L"ECHO is off.");
                print_text(state,STD_OUTPUT_HANDLE,L"\r\n");
            }
        } else if (equal(command,L"del") || equal(command,L"erase")) result=delete_files(state,&args);
        else if (equal(command,L"ren") || equal(command,L"rename")) result=rename_files(state,&args);
        else if (equal(command,L"chcp")) {
            DWORD cp=0;
            const UINT console_codepage=GetConsoleCP();
            if (args.count==1) {
                WCHAR value[11];
                const UINT active=state->codepage?state->codepage:console_codepage;
                decimal(value,active?active:GetOEMCP());
                print_text(state,STD_OUTPUT_HANDLE,L"Active code page: ");
                print_text(state,STD_OUTPUT_HANDLE,value);
                print_text(state,STD_OUTPUT_HANDLE,L"\r\n");
            } else if (args.count!=2 || !read_uint(args.values[1],&cp) || !IsValidCodePage(cp))
                result=error_message(state,ERROR_INVALID_PARAMETER);
            else if (console_codepage && (!SetConsoleCP(cp) || !SetConsoleOutputCP(cp)))
                result=error_message(state,GetLastError());
            else {
                // 無主控台的批次同樣保留自己的解碼及重新導向輸出字碼頁。
                state->codepage=cp;
                result=0;
            }
        } else if (equal(command,L"set")) {
            WCHAR *value=raw;
            const SIZE_T length=wcslen(value);
            if (length>=2 && value[0]==L'"' && value[length-1]==L'"') {value[length-1]=0;++value;}
            WCHAR *separator=wcschr(value,L'=');
            if (!separator || separator==value) result=error_message(state,ERROR_NOT_SUPPORTED);
            else {
                *separator++=0;
                result=SetEnvironmentVariableW(value,*separator?separator:NULL)?0:error_message(state,GetLastError());
            }
        } else if (equal(command,L"cd") || equal(command,L"chdir")) {
            unsigned index=1;
            if (args.count>1 && equal(args.values[1],L"/d")) ++index;
            if (args.count==1) {
                WCHAR *directory=allocate((CommandLimit+1)*sizeof(WCHAR));
                if (!directory) result=error_message(state,ERROR_NOT_ENOUGH_MEMORY);
                else {
                    const DWORD length=GetCurrentDirectoryW(CommandLimit+1,directory);
                    if (!length || length>CommandLimit) result=error_message(state,length?ERROR_FILENAME_EXCED_RANGE:GetLastError());
                    else {print_text(state,STD_OUTPUT_HANDLE,directory);print_text(state,STD_OUTPUT_HANDLE,L"\r\n");}
                    discard(directory);
                }
            } else if (args.count!=index+1) result=error_message(state,ERROR_INVALID_PARAMETER);
            else result=SetCurrentDirectoryW(args.values[index])?0:error_message(state,GetLastError());
        } else if (equal(command,L"exit")) {
            unsigned index=1;
            const BOOL return_from_batch=args.count>1 && equal(args.values[1],L"/b");
            if (return_from_batch) ++index;
            if (args.count>index+1 || (args.count==index+1 && !read_uint(args.values[index],&result)))
                result=error_message(state,ERROR_INVALID_PARAMETER);
            else if (frame && return_from_batch) frame->leave=TRUE;
            else state->exit_process=TRUE;
        } else if (equal(command,L"call")) {
            CommandArgs called={0};
            called.count=args.count-1;
            for (unsigned i=0;i<called.count;++i) called.values[i]=args.values[i+1];
            if (!called.count || !batch_name(called.values[0])) result=error_message(state,ERROR_NOT_SUPPORTED);
            else result=run_batch(state,frame,&called,TRUE);
        } else if (batch_name(command)) result=run_batch(state,frame,&args,FALSE);
        else result=external_command(state,&args);
    }
    discard(raw);discard(temporary);
    return result;
}

enum CommandGate { Always, OnSuccess, OnFailure };
static BOOL command_boundary(const WCHAR *at,BOOL quoted) {
    return !quoted && (*at==L'&' || (*at==L'|' && at[1]==L'|'));
}

static BOOL supported_line(const WCHAR *line) {
    BOOL quote=FALSE;
    for (const WCHAR *at=line;*at;++at) {
        if (*at==L'^' && at[1] && !quote) {++at;continue;}
        if (*at==L'"') quote=!quote;
        if (quote) continue;
        if (*at==L'|' && at[1]==L'|') {++at;continue;}
        if (*at==L'|' || *at==L'<' || *at==L'>' || *at==L'(' || *at==L')') return FALSE;
    }
    return !quote;
}

static DWORD execute_line(CommandState *state,BatchFrame *frame,const WCHAR *line) {
    line=skip_space(line);
    if (!*line) return state->status;
    const BOOL hidden=*line==L'@';
    if (hidden) line=skip_space(line+1);
    if (line[0]==L':' || (lower(line[0])==L'r' && lower(line[1])==L'e' && lower(line[2])==L'm' && (!line[3] || space(line[3]))))
        return state->status;
    WCHAR *expanded=expand(line,state,frame,L'%');
    if (!expanded) return error_message(state,ERROR_NOT_ENOUGH_MEMORY);
    if (frame && state->echo && !hidden) {
        print_text(state,STD_OUTPUT_HANDLE,expanded);
        print_text(state,STD_OUTPUT_HANDLE,L"\r\n");
    }
    if (!supported_line(expanded)) {discard(expanded);return error_message(state,ERROR_NOT_SUPPORTED);}
    enum CommandGate gate=Always;
    WCHAR *at=expanded;
    while (*at && !state->exit_process && (!frame || !frame->leave)) {
        WCHAR *start=at;
        BOOL quoted=FALSE;
        while (*at && !command_boundary(at,quoted)) {
            if (*at==L'^' && at[1] && !quoted) {at+=2;continue;}
            if (*at==L'"') quoted=!quoted;
            ++at;
        }
        enum CommandGate next=Always;
        if (*at) {
            const WCHAR op=*at;
            const BOOL conditional=at[1]==op;
            if (conditional) next=op==L'&'?OnSuccess:OnFailure;
            *at=0;at+=conditional?2:1;
        }
        if (gate==Always || (gate==OnSuccess && !state->status) || (gate==OnFailure && state->status))
            state->status=execute_segment(state,frame,start);
        gate=next;
    }
    discard(expanded);
    return state->status;
}

static BOOL option_equal(const WCHAR *text,SIZE_T width,const WCHAR *value) {
    if (width!=wcslen(value)) return FALSE;
    for (SIZE_T i=0;i<width;++i) if (lower(text[i])!=lower(value[i])) return FALSE;
    return TRUE;
}

void entry(void) {
    CommandState state={TRUE,FALSE,FALSE,FALSE,0,0};
    const WCHAR *cursor=skip_space(GetCommandLineW());
    BOOL quoted=FALSE;
    while (*cursor && (quoted || !space(*cursor))) {if (*cursor==L'"') quoted=!quoted;++cursor;}
    BOOL run=FALSE, strip=FALSE;
    cursor=skip_space(cursor);
    while (*cursor==L'/') {
        const WCHAR *start=cursor;
        ++cursor;
        if (lower(*cursor)==L'c') {run=TRUE;cursor=skip_space(cursor+1);break;}
        while (*cursor && !space(*cursor)) ++cursor;
        const SIZE_T width=(SIZE_T)(cursor-start);
        if (option_equal(start,width,L"/d") || option_equal(start,width,L"/a")) {
            // 一般啟動使用客體的 console 碼頁；批次啟動不執行 AutoRun。
        } else if (option_equal(start,width,L"/s")) strip=TRUE;
        else if (option_equal(start,width,L"/q")) state.echo=FALSE;
        else if (option_equal(start,width,L"/u")) state.unicode_output=TRUE;
        else if (option_equal(start,width,L"/v:on")) state.delayed=TRUE;
        else if (option_equal(start,width,L"/v:off")) state.delayed=FALSE;
        else if (option_equal(start,width,L"/?")) {
            print_text(&state,STD_OUTPUT_HANDLE,L"CMD /D /S /Q /A /U /V:ON /C command\r\n");
            ExitProcess(0);
        } else ExitProcess(error_message(&state,ERROR_NOT_SUPPORTED));
        cursor=skip_space(cursor);
    }
    if (!run) ExitProcess(error_message(&state,ERROR_NOT_SUPPORTED));
    const WCHAR *end=cursor+wcslen(cursor);
    while (end>cursor && space(end[-1])) --end;
    if (end>cursor+1 && cursor[0]==L'"' && end[-1]==L'"' && (strip || cursor[1]==L'"')) {++cursor;--end;}
    const SIZE_T count=(SIZE_T)(end-cursor);
    if (count>CommandLimit) ExitProcess(error_message(&state,ERROR_FILENAME_EXCED_RANGE));
    WCHAR *command=allocate((count+1)*sizeof(WCHAR));
    if (!command) ExitProcess(error_message(&state,ERROR_NOT_ENOUGH_MEMORY));
    memcpy(command,cursor,count*sizeof(WCHAR));command[count]=0;
    const DWORD status=execute_line(&state,NULL,command);
    discard(command);
    ExitProcess(status);
}
