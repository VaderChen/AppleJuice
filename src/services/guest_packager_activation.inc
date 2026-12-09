// 開啟內嵌內容時才建立客體暫存副本。IPersistFile 來源仍開啟原本的客體檔案。
struct PackageActivation {
    PackageActivation *next;
    HANDLE process;
    HMODULE module;
    WCHAR directory[MAX_PATH+40];
    WCHAR path[MAX_PATH+40+256];
};

static BOOL package_device_name(WCHAR *name) {
    WCHAR *extension=name;
    while(*extension && *extension!=L'.')++extension;
    const WCHAR saved=*extension;
    *extension=0;
    const size_t size=(size_t)(extension-name);
    const BOOL device=!lstrcmpiW(name,L"CON") || !lstrcmpiW(name,L"PRN") ||
        !lstrcmpiW(name,L"AUX") || !lstrcmpiW(name,L"NUL") ||
        !lstrcmpiW(name,L"CONIN$") || !lstrcmpiW(name,L"CONOUT$") || !lstrcmpiW(name,L"CLOCK$") ||
        (size==4 && ((name[3]>=L'0' && name[3]<=L'9') || name[3]==0xb9 || name[3]==0xb2 || name[3]==0xb3) &&
         (CompareStringOrdinal(name,3,L"COM",3,TRUE)==CSTR_EQUAL ||
          CompareStringOrdinal(name,3,L"LPT",3,TRUE)==CSTR_EQUAL));
    *extension=saved;
    return device;
}

static void package_file_name(const NativeLabel *label,WCHAR name[256]) {
    native_label_text(label,name+1,255);
    WCHAR *end=name+1;
    for(;*end;++end){
        if(*end<32 || *end==L'/' || *end==L'\\' || *end==L':' || *end==L'*' || *end==L'?' ||
           *end==L'"' || *end==L'<' || *end==L'>' || *end==L'|')*end=L'_';
        else if(*end>=0xd800 && *end<=0xdbff){
            if(end[1]>=0xdc00 && end[1]<=0xdfff)++end;
            else *end=L'_';
        }else if(*end>=0xdc00 && *end<=0xdfff)*end=L'_';
    }
    while(end>name+1 && (end[-1]==L'.' || end[-1]==L' '))*--end=0;
    if(end==name+1){lstrcpyW(name,L"Package");return;}
    if(package_device_name(name+1)){name[0]=L'_';return;}
    for(WCHAR *at=name;at<end;++at)*at=at[1];
}

static HRESULT package_write_copy(PackageActivation *file,const NativeLabel *label,const NativePayload *contents) {
    const DWORD length=GetTempPathW(MAX_PATH,file->directory);
    if(!length)return file_error();
    if(length>=MAX_PATH)return HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);
    GUID unique;
    HRESULT hr=CoCreateGuid(&unique);
    if(FAILED(hr))return hr;
    if(!StringFromGUID2(&unique,file->directory+length,40))return E_UNEXPECTED;
    if(!CreateDirectoryW(file->directory,NULL))return file_error();
    WCHAR name[256];
    package_file_name(label,name);
    lstrcpyW(file->path,file->directory);
    lstrcatW(file->path,L"\\");
    lstrcatW(file->path,name);
    HANDLE output=CreateFileW(file->path,GENERIC_WRITE,0,NULL,CREATE_NEW,FILE_ATTRIBUTE_TEMPORARY,NULL);
    if(output==INVALID_HANDLE_VALUE){
        hr=file_error();
        RemoveDirectoryW(file->directory);
        return hr;
    }
    DWORD offset=0;
    while(offset<contents->size){
        const DWORD remaining=contents->size-offset;
        DWORD written=0;
        if(!WriteFile(output,contents->bytes+offset,remaining>1024*1024?1024*1024:remaining,&written,NULL)){
            hr=file_error();
            break;
        }
        if(!written){hr=STG_E_WRITEFAULT;break;}
        offset+=written;
    }
    if(!CloseHandle(output) && SUCCEEDED(hr))hr=file_error();
    if(FAILED(hr)){
        DeleteFileW(file->path);
        RemoveDirectoryW(file->directory);
    }
    return hr;
}

static void release_package_copy(PackageActivation *file,BOOL remove_copy) {
    if(file->process)CloseHandle(file->process);
    if(remove_copy){
        DeleteFileW(file->path);
        RemoveDirectoryW(file->directory);
    }
    deallocate(file);
}

static DWORD WINAPI await_package_viewer(void *context) {
    PackageActivation *file=context;
    HMODULE module=file->module;
    const BOOL exited=WaitForSingleObject(file->process,INFINITE)==WAIT_OBJECT_0;
    release_package_copy(file,exited);
    FreeLibraryAndExitThread(module,0);
    return 0;
}

static BOOL defer_package_copy(PackageActivation *file) {
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                          (const WCHAR *)(ULONG_PTR)await_package_viewer,&file->module))return FALSE;
    HANDLE thread=CreateThread(NULL,0,await_package_viewer,file,0,NULL);
    if(thread){CloseHandle(thread);return TRUE;}
    FreeLibrary(file->module);
    return FALSE;
}

static void close_package_files(Package *package) {
    PackageActivation *file=package->open_files;
    package->open_files=NULL;
    while(file){
        PackageActivation *next=file->next;
        const BOOL removable=!file->process || WaitForSingleObject(file->process,0)==WAIT_OBJECT_0;
        if(removable || !defer_package_copy(file))release_package_copy(file,removable);
        file=next;
    }
}

static HRESULT activate_package(Package *package,HWND parent) {
    if(!package->native)return OLE_E_BLANK;
    PackageActivation *file=NULL;
    if(!package->filename){
        NativeLabel label;
        NativePayload contents;
        if(!parse_native(package->native,package->size,&label,&contents))return STG_E_INVALIDHEADER;
        file=allocate(sizeof *file);
        if(!file)return E_OUTOFMEMORY;
        const HRESULT hr=package_write_copy(file,&label,&contents);
        if(FAILED(hr)){deallocate(file);return hr;}
    }
    SHELLEXECUTEINFOW request={0};
    request.cbSize=sizeof request;
    request.fMask=SEE_MASK_NOASYNC|SEE_MASK_FLAG_NO_UI|(file?SEE_MASK_NOCLOSEPROCESS:0);
    request.hwnd=IsWindow(parent)?parent:NULL;
    request.lpFile=file?file->path:package->filename;
    request.lpDirectory=file?file->directory:NULL;
    request.nShow=SW_SHOWNORMAL;
    if(!ShellExecuteExW(&request)){
        const HRESULT hr=file_error();
        if(file)release_package_copy(file,TRUE);
        return hr;
    }
    if(file){
        file->process=request.hProcess;
        if(file->process && defer_package_copy(file))return S_OK;
        file->next=package->open_files;
        package->open_files=file;
    }
    return S_OK;
}
