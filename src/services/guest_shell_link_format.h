#pragma once

// MS-SHLLINK 的檔案資料，供 IPersistFile 與 IPersistStream 共用。
#include <windows.h>
#include <string.h>

#define LINK_HEADER 76u
#define LINK_MAX_BYTES (16u * 1024u * 1024u)
#define LINK_MAX_TEXT 32767u
#define LINK_IDLIST 1u
#define LINK_INFO 2u
#define LINK_UNICODE 128u
#define LINK_SKIP_INFO 256u
#define LINK_ENVIRONMENT 512u
#define LINK_STRING_COUNT 5u

enum LinkString { Description, RelativePath, WorkingDirectory, Arguments, IconPath };

static const GUID link_class = {0x00021401,0,0,{0xc0,0,0,0,0,0,0,0x46}};

typedef struct LinkBlock {
    BYTE *bytes;
    DWORD size;
} LinkBlock;

typedef struct LinkData {
    BYTE header[LINK_HEADER];
    LinkBlock idlist, info, extras;
    WCHAR *target;
    WCHAR *strings[LINK_STRING_COUNT];
} LinkData;

static void *link_alloc(SIZE_T size) {
    return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size);
}

static void link_free(void *data) {
    if (data)
        HeapFree(GetProcessHeap(), 0, data);
}

static DWORD link_u16(const BYTE *p) {
    return (DWORD)p[0] | ((DWORD)p[1] << 8);
}

static DWORD link_u32(const BYTE *p) {
    return link_u16(p) | (link_u16(p+2) << 16);
}

static void link_put16(BYTE *p, DWORD value) {
    p[0]=(BYTE)value;
    p[1]=(BYTE)(value>>8);
}

static void link_put32(BYTE *p, DWORD value) {
    link_put16(p,value);
    link_put16(p+2,value>>16);
}

static DWORD link_text_length(const WCHAR *text) {
    DWORD length=0;
    if (text)
        while (length <= LINK_MAX_TEXT && text[length])
            ++length;
    return length;
}

static const WCHAR *link_text(const WCHAR *text) {
    return text ? text : L"";
}

static HRESULT link_copy_text(WCHAR **output, const WCHAR *text) {
    const DWORD length=link_text_length(text);
    if (length>LINK_MAX_TEXT)
        return HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);
    WCHAR *copy=NULL;
    if (length) {
        copy=link_alloc((length+1)*sizeof(WCHAR));
        if (!copy)
            return E_OUTOFMEMORY;
        memcpy(copy,text,length*sizeof(WCHAR));
    }
    link_free(*output);
    *output=copy;
    return S_OK;
}

static HRESULT link_from_ansi(WCHAR **output, const char *text, int length) {
    if (!length)
        return link_copy_text(output,NULL);
    const int count=MultiByteToWideChar(CP_ACP,0,text,length,NULL,0);
    if (count<=0 || count>(int)LINK_MAX_TEXT+1)
        return HRESULT_FROM_WIN32(count<=0 ? GetLastError() : ERROR_FILENAME_EXCED_RANGE);
    WCHAR *copy=link_alloc(((SIZE_T)count+1)*sizeof(WCHAR));
    if (!copy)
        return E_OUTOFMEMORY;
    if (!MultiByteToWideChar(CP_ACP,0,text,length,copy,count)) {
        const HRESULT failure=HRESULT_FROM_WIN32(GetLastError());
        link_free(copy);
        return failure;
    }
    link_free(*output);
    *output=copy;
    return S_OK;
}

static HRESULT link_copy_block(LinkBlock *result, const BYTE *bytes, DWORD size) {
    BYTE *copy=NULL;
    if (size) {
        copy=link_alloc(size);
        if (!copy)
            return E_OUTOFMEMORY;
        memcpy(copy,bytes,size);
    }
    link_free(result->bytes);
    *result=(LinkBlock){copy,size};
    return S_OK;
}

static void link_init(LinkData *data) {
    memset(data,0,sizeof(*data));
    link_put32(data->header,LINK_HEADER);
    memcpy(data->header+4,&link_class,sizeof(link_class));
    link_put32(data->header+60,SW_SHOWNORMAL);
}

static void link_destroy(LinkData *data) {
    for (unsigned i=0;i<LINK_STRING_COUNT;++i)
        link_free(data->strings[i]);
    link_free(data->target);
    link_free(data->idlist.bytes);
    link_free(data->info.bytes);
    link_free(data->extras.bytes);
}

static HRESULT link_decode_text(WCHAR **out, const BYTE *text, DWORD count, BOOL unicode) {
    if (!unicode)
        return link_from_ansi(out,(const char *)text,(int)count);
    if (count>LINK_MAX_TEXT)
        return STG_E_INVALIDHEADER;
    WCHAR *copy=link_alloc((count+1)*sizeof(WCHAR));
    if (!copy)
        return E_OUTOFMEMORY;
    for (DWORD i=0;i<count;++i)
        copy[i]=(WCHAR)link_u16(text+i*2);
    link_free(*out);
    *out=copy;
    return S_OK;
}

static HRESULT link_decode_zstring(WCHAR **out, const BYTE *bytes, DWORD size,
                                  DWORD ansi, DWORD unicode, DWORD minimum) {
    const DWORD offset=unicode?unicode:ansi;
    const DWORD unit=unicode?2:1;
    if (offset<minimum || offset>=size)
        return STG_E_INVALIDHEADER;
    DWORD count=0;
    for (DWORD at=offset; size-at>=unit;at+=unit) {
        if (!(unicode?link_u16(bytes+at):bytes[at]))
            return link_decode_text(out,bytes+offset,count,unicode!=0);
        if (++count>LINK_MAX_TEXT)
            break;
    }
    return STG_E_INVALIDHEADER;
}

static HRESULT link_join_path(WCHAR **output, const WCHAR *base, const WCHAR *suffix) {
    const DWORD prefix=link_text_length(base), tail=link_text_length(suffix);
    if (prefix+tail+1>LINK_MAX_TEXT)
        return HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);
    if (!prefix || !tail)
        return link_copy_text(output,prefix?base:suffix);
    const BOOL base_separator=base[prefix-1]==L'\\' || base[prefix-1]==L'/';
    const BOOL tail_separator=suffix[0]==L'\\' || suffix[0]==L'/';
    WCHAR *joined=link_alloc((prefix+tail+2)*sizeof(WCHAR));
    if (!joined)
        return E_OUTOFMEMORY;
    memcpy(joined,base,prefix*sizeof(WCHAR));
    DWORD cursor=prefix;
    if (!base_separator && !tail_separator)
        joined[cursor++]=L'\\';
    const DWORD skip=base_separator && tail_separator;
    memcpy(joined+cursor,suffix+skip,(tail-skip)*sizeof(WCHAR));
    link_free(*output);
    *output=joined;
    return S_OK;
}

static HRESULT link_expand_path(const WCHAR *raw, WCHAR **out) {
    const DWORD count=ExpandEnvironmentStringsW(raw,NULL,0);
    if (!count)
        return HRESULT_FROM_WIN32(GetLastError());
    if (count>LINK_MAX_TEXT+1)
        return HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);
    WCHAR *path=link_alloc(count*sizeof(WCHAR));
    if (!path)
        return E_OUTOFMEMORY;
    const DWORD copied=ExpandEnvironmentStringsW(raw,path,count);
    if (!copied || copied>count) {
        const HRESULT hr=HRESULT_FROM_WIN32(copied?ERROR_INSUFFICIENT_BUFFER:GetLastError());
        link_free(path);
        return hr;
    }
    *out=path;
    return S_OK;
}

static HRESULT link_decode_environment(WCHAR **out, const BYTE *bytes) {
    const DWORD unicode=link_u16(bytes+268)?268:0;
    return link_decode_zstring(out,bytes,unicode?788:268,8,unicode,8);
}

static HRESULT link_decode_info(WCHAR **target, const BYTE *b, DWORD size) {
    const DWORD header=link_u32(b+4);
    const DWORD flags=link_u32(b+8);
    if ((header!=28 && header<36) || header>=size || !(flags&3))
        return STG_E_INVALIDHEADER;
    WCHAR *prefix=NULL,*suffix=NULL;
    HRESULT hr=link_decode_zstring(&suffix,b,size,link_u32(b+24),header>=36?link_u32(b+32):0,header);
    if (SUCCEEDED(hr) && (flags&1)) {
        const DWORD volume=link_u32(b+12);
        if (volume<header || volume>size || size-volume<16 ||
            link_u32(b+volume)<16 || link_u32(b+volume)>size-volume)
            hr=STG_E_INVALIDHEADER;
        else
            hr=link_decode_zstring(&prefix,b,size,link_u32(b+16),header>=36?link_u32(b+28):0,header);
    } else if (SUCCEEDED(hr)) {
        const DWORD network=link_u32(b+20);
        if (network<header || network>size || size-network<20)
            hr=STG_E_INVALIDHEADER;
        else {
            const BYTE *net=b+network;
            const DWORD span=link_u32(net),ansi=link_u32(net+8);
            if (span>size-network || span<20 || (ansi>20 && span<28))
                hr=STG_E_INVALIDHEADER;
            else
                hr=link_decode_zstring(&prefix,net,span,ansi,ansi>20?link_u32(net+20):0,ansi>20?28:20);
        }
    }
    if (SUCCEEDED(hr))
        hr=link_join_path(target,prefix,suffix);
    link_free(prefix);
    link_free(suffix);
    return hr;
}

static BOOL link_valid_idlist(const BYTE *bytes, DWORD size) {
    DWORD at=0;
    while (size-at>=2) {
        const DWORD item=link_u16(bytes+at);
        if (!item)
            return at+2==size;
        if (item<2 || item>size-at-2)
            return FALSE;
        at+=item;
    }
    return FALSE;
}

static HRESULT link_parse(LinkData *data, const BYTE *bytes, DWORD size) {
    if (size<LINK_HEADER+4 || link_u32(bytes)!=LINK_HEADER ||
        memcmp(bytes+4,&link_class,sizeof(link_class)))
        return STG_E_INVALIDHEADER;
    memcpy(data->header,bytes,LINK_HEADER);
    const DWORD flags=link_u32(bytes+20);
    DWORD at=LINK_HEADER;
    HRESULT hr=S_OK;
    if (flags&LINK_IDLIST) {
        if (size-at<2)
            return STG_E_INVALIDHEADER;
        const DWORD count=link_u16(bytes+at);
        at+=2;
        if (count>size-at || !link_valid_idlist(bytes+at,count))
            return STG_E_INVALIDHEADER;
        hr=link_copy_block(&data->idlist,bytes+at,count);
        if (FAILED(hr))
            return hr;
        at+=count;
    }
    if (flags&LINK_INFO) {
        if (size-at<28)
            return STG_E_INVALIDHEADER;
        const DWORD count=link_u32(bytes+at);
        if (count<28 || count>size-at)
            return STG_E_INVALIDHEADER;
        if (!(flags&LINK_SKIP_INFO)) {
            hr=link_decode_info(&data->target,bytes+at,count);
            if (FAILED(hr))
                return hr;
        }
        hr=link_copy_block(&data->info,bytes+at,count);
        if (FAILED(hr))
            return hr;
        at+=count;
    }
    for (unsigned i=0;i<LINK_STRING_COUNT;++i) {
        if (!(flags&(4u<<i)))
            continue;
        if (size-at<2)
            return STG_E_INVALIDHEADER;
        const DWORD count=link_u16(bytes+at), span=count*((flags&LINK_UNICODE)?2:1);
        at+=2;
        if (span>size-at)
            return STG_E_INVALIDHEADER;
        hr=link_decode_text(&data->strings[i],bytes+at,count,(flags&LINK_UNICODE)!=0);
        if (FAILED(hr))
            return hr;
        at+=span;
    }
    const DWORD extra_start=at;
    while (size-at>=4) {
        const DWORD block=link_u32(bytes+at);
        if (!block)
            return link_copy_block(&data->extras,bytes+extra_start,at-extra_start);
        if (block<8 || block>size-at)
            return STG_E_INVALIDHEADER;
        if ((flags&LINK_ENVIRONMENT) && block==788 && link_u32(bytes+at+4)==0xa0000001u) {
            hr=link_decode_environment(&data->target,bytes+at);
            if (FAILED(hr))
                return hr;
        }
        at+=block;
    }
    return STG_E_INVALIDHEADER;
}

static HRESULT link_build_local_info(const WCHAR *target, LinkBlock *info) {
    const DWORD length=link_text_length(target);
    const int ansi=WideCharToMultiByte(CP_ACP,0,target,-1,NULL,0,NULL,NULL);
    if (ansi<=0)
        return HRESULT_FROM_WIN32(GetLastError());
    const DWORD ansi_width=(DWORD)ansi;
    const DWORD size=56+ansi_width+1+(length+1)*2+2;
    BYTE *bytes=link_alloc(size);
    if (!bytes)
        return E_OUTOFMEMORY;
    link_put32(bytes,size);
    link_put32(bytes+4,36);
    link_put32(bytes+8,1);
    link_put32(bytes+12,36);
    link_put32(bytes+16,56);
    link_put32(bytes+24,56+ansi_width);
    link_put32(bytes+28,56+ansi_width+1);
    link_put32(bytes+32,size-2);
    link_put32(bytes+36,20);
    link_put32(bytes+40,DRIVE_FIXED);
    link_put32(bytes+48,16);
    if (!WideCharToMultiByte(CP_ACP,0,target,-1,(char *)bytes+56,ansi,NULL,NULL)) {
        const HRESULT hr=HRESULT_FROM_WIN32(GetLastError());
        link_free(bytes);
        return hr;
    }
    for (DWORD i=0;i<length;++i)
        link_put16(bytes+56+ansi_width+1+i*2,target[i]);
    *info=(LinkBlock){bytes,size};
    return S_OK;
}

static HRESULT link_build_network_info(const WCHAR *target, LinkBlock *info) {
    DWORD share=2;
    while (target[share] && target[share]!=L'\\') ++share;
    if (share==2 || !target[share] || !target[share+1])
        return STG_E_INVALIDNAME;
    DWORD root=share+1;
    while (target[root] && target[root]!=L'\\') ++root;
    if (root==share+1)
        return STG_E_INVALIDNAME;
    const WCHAR *suffix=target+root+(target[root]!=0);
    const DWORD suffix_length=link_text_length(suffix);
    const int ansi_root=WideCharToMultiByte(CP_ACP,0,target,(int)root,NULL,0,NULL,NULL);
    const int ansi_suffix=WideCharToMultiByte(CP_ACP,0,suffix,-1,NULL,0,NULL,NULL);
    if (!ansi_root || !ansi_suffix)
        return HRESULT_FROM_WIN32(GetLastError());
    const DWORD net_offset=36, name_offset=28;
    const DWORD name_wide=name_offset+(DWORD)ansi_root+1;
    const DWORD net_size=name_wide+(root+1)*2;
    const DWORD suffix_offset=net_offset+net_size;
    const DWORD suffix_wide=suffix_offset+(DWORD)ansi_suffix;
    const DWORD size=suffix_wide+(suffix_length+1)*2;
    BYTE *bytes=link_alloc(size);
    if (!bytes)
        return E_OUTOFMEMORY;
    link_put32(bytes,size);
    link_put32(bytes+4,36);
    link_put32(bytes+8,2);
    link_put32(bytes+20,net_offset);
    link_put32(bytes+24,suffix_offset);
    link_put32(bytes+32,suffix_wide);
    BYTE *network=bytes+net_offset;
    link_put32(network,net_size);
    link_put32(network+8,name_offset);
    link_put32(network+20,name_wide);
    if (!WideCharToMultiByte(CP_ACP,0,target,(int)root,(char *)network+name_offset,ansi_root,NULL,NULL) ||
        !WideCharToMultiByte(CP_ACP,0,suffix,-1,(char *)bytes+suffix_offset,ansi_suffix,NULL,NULL)) {
        const HRESULT failure=HRESULT_FROM_WIN32(GetLastError());
        link_free(bytes);
        return failure;
    }
    for (DWORD i=0;i<root;++i)
        link_put16(network+name_wide+i*2,target[i]);
    for (DWORD i=0;i<suffix_length;++i)
        link_put16(bytes+suffix_wide+i*2,suffix[i]);
    *info=(LinkBlock){bytes,size};
    return S_OK;
}

static HRESULT link_build_info(const LinkData *data, LinkBlock *out) {
    const DWORD flags=link_u32(data->header+20);
    if ((flags&LINK_SKIP_INFO) || !data->target || !*data->target)
        return S_OK;
    WCHAR *expanded=NULL;
    HRESULT hr=(flags&LINK_ENVIRONMENT)?link_expand_path(data->target,&expanded):S_OK;
    const WCHAR *path=expanded?expanded:data->target;
    if (SUCCEEDED(hr)) {
        if (path[0]==L'\\' && path[1]==L'\\')
            hr=link_build_network_info(path,out);
        else if (path[0] && path[1]==L':')
            hr=link_build_local_info(path,out);
    }
    link_free(expanded);
    return hr;
}

static DWORD link_storage_flags(const LinkData *data, const LinkBlock *info) {
    DWORD flags=(link_u32(data->header+20)&~255u)|LINK_UNICODE;
    if (data->idlist.size)
        flags|=LINK_IDLIST;
    if (info->size)
        flags|=LINK_INFO;
    for (unsigned i=0;i<LINK_STRING_COUNT;++i)
        if (data->strings[i] && *data->strings[i])
            flags|=4u<<i;
    return flags;
}

static HRESULT link_serialize(const LinkData *data, LinkBlock *result) {
    LinkBlock generated={0};
    LinkBlock info=data->info;
    if (!info.size) {
        const HRESULT hr=link_build_info(data,&generated);
        if (FAILED(hr))
            return hr;
        info=generated;
    }
    DWORD length=LINK_HEADER+info.size+data->extras.size+4;
    const DWORD flags=link_storage_flags(data,&info);
    if (data->idlist.size)
        length+=2+data->idlist.size;
    for (unsigned i=0;i<LINK_STRING_COUNT;++i)
        if (flags&(4u<<i))
            length+=2+link_text_length(data->strings[i])*2;
    if (length>LINK_MAX_BYTES) {
        link_free(generated.bytes);
        return STG_E_MEDIUMFULL;
    }
    BYTE *bytes=link_alloc(length);
    if (!bytes) {
        link_free(generated.bytes);
        return E_OUTOFMEMORY;
    }
    memcpy(bytes,data->header,LINK_HEADER);
    link_put32(bytes+20,flags);
    DWORD at=LINK_HEADER;
    if (data->idlist.size) {
        link_put16(bytes+at,data->idlist.size);
        at+=2;
        memcpy(bytes+at,data->idlist.bytes,data->idlist.size);
        at+=data->idlist.size;
    }
    if (info.size) {
        memcpy(bytes+at,info.bytes,info.size);
        at+=info.size;
    }
    for (unsigned i=0;i<LINK_STRING_COUNT;++i) {
        if (!(flags&(4u<<i)))
            continue;
        const DWORD count=link_text_length(data->strings[i]);
        link_put16(bytes+at,count);
        at+=2;
        for (DWORD j=0;j<count;++j,at+=2)
            link_put16(bytes+at,data->strings[i][j]);
    }
    if (data->extras.size)
        memcpy(bytes+at,data->extras.bytes,data->extras.size);
    link_free(generated.bytes);
    *result=(LinkBlock){bytes,length};
    return S_OK;
}
