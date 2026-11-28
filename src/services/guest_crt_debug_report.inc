/* Win32 偵錯 CRT 報告狀態屬於客體程序。組合訊息時不用配置堆積，
   所以配置失敗或堆積檢查回報仍可使用相同路徑。 */
IMPORT void __stdcall OutputDebugStringA(const char *);
IMPORT void __stdcall DebugBreak(void);
IMPORT int __stdcall WriteFile(void *,const void *,unsigned long,unsigned long *,void *);
IMPORT int __stdcall MessageBoxA(void *,const char *,const char *,unsigned);
IMPORT int __cdecl _snprintf(char *,Size,const char *,...);
IMPORT long __cdecl _get_osfhandle(int);
IMPORT __attribute__((noreturn)) void __cdecl abort(void);

enum { report_warning, report_error, report_assert };
enum { report_file=1, report_debugger=2, report_window=4, report_capacity=4096 };
typedef int (__cdecl *ReportHook)(int,char *,int *);
static struct {
    int mode[3];
    long file[3];
    ReportHook hook;
} debug_reports __attribute__((section(".data"))) = {
    {report_debugger,report_window,report_window}, {-1,-1,-1}, 0
};
ENTRY long *const volatile debug_assert_cell = 0;
ENTRY long *debug_assert_ptr(void) {return debug_assert_cell;}

static void report_invalid(void) {
    _invalid_parameter_noinfo();
    _set_errno(22);
}
ENTRY int debug_report_mode(int type,int mode) {
    if((unsigned)type>report_assert || (mode!=-1 && (mode&~7))) {report_invalid();return -1;}
    if(mode==-1) return __atomic_load_n(&debug_reports.mode[type],__ATOMIC_ACQUIRE);
    return __atomic_exchange_n(&debug_reports.mode[type],mode,__ATOMIC_ACQ_REL);
}
ENTRY long debug_report_file(int type,long handle) {
    if((unsigned)type>report_assert) {report_invalid();return -2;}
    if(handle==-6) return __atomic_load_n(&debug_reports.file[type],__ATOMIC_ACQUIRE);
    if(handle==-4 || handle==-5) handle=_get_osfhandle(handle==-4?1:2);
    return __atomic_exchange_n(&debug_reports.file[type],handle,__ATOMIC_ACQ_REL);
}
ENTRY ReportHook debug_report_hook(ReportHook hook) {
    return __atomic_exchange_n(&debug_reports.hook,hook,__ATOMIC_ACQ_REL);
}
static int report_dialog(int type,const char *file,int line,const char *module,const char *message) {
    static const char *const types[]={"Warning","Error","Assertion Failed"};
    char text[report_capacity];
    _snprintf(text,sizeof(text),"Debug %s!\n\nModule: %s\nFile: %s\nLine: %d\n\n%s",
              types[type],module?module:"",file?file:"",line,message);
    text[sizeof(text)-1]=0;
    int button=MessageBoxA(0,text,"Microsoft Visual C++ Debug Library",0x12012);
    if(button==3) abort();
    if(button==4) return 1;
    return button==5?0:-1;
}
static int report_dispatch(int type,const char *file,int line,const char *module,char *text) {
    int result=0;
    ReportHook hook=__atomic_load_n(&debug_reports.hook,__ATOMIC_ACQUIRE);
    if(hook && hook(type,text,&result)) return result;
    text[report_capacity-1]=0;
    int mode=__atomic_load_n(&debug_reports.mode[type],__ATOMIC_ACQUIRE);
    result=0;
    if(mode&report_file) {
        long handle=__atomic_load_n(&debug_reports.file[type],__ATOMIC_ACQUIRE);
        Size size=0;
        while(text[size]) ++size;
        unsigned long written=0;
        if(!WriteFile((void *)handle,text,size,&written,0) || written!=size) result=-1;
    }
    if(mode&report_debugger) OutputDebugStringA(text);
    if(mode&report_window) {
        int choice=report_dialog(type,file,line,module,text);
        if(choice) result=choice;
    }
    return result;
}
ENTRY int __cdecl debug_report(int type,const char *file,int line,const char *module,const char *format,...) {
    if((unsigned)type>report_assert) {report_invalid();return -1;}
    if(type==report_assert && __atomic_add_fetch(debug_assert_cell,1,__ATOMIC_SEQ_CST)>0) {
        OutputDebugStringA("Second Chance Assertion Failed\n");
        DebugBreak();
        __atomic_sub_fetch(debug_assert_cell,1,__ATOMIC_SEQ_CST);
        return -1;
    }
    char text[report_capacity];
    const char *prefix=type!=report_assert?"":format?"Assertion failed: ":"Assertion failed!";
    int offset=file?_snprintf(text,sizeof(text),"%s(%d) : %s",file,line,prefix)
                   :_snprintf(text,sizeof(text),"%s",prefix);
    Size suffix=type==report_assert?1:0;
    int overflow=offset<0 || (Size)offset>=sizeof(text)-suffix;
    if(!overflow && format) {
        va_list args;
        va_start(args,format);
        Size available=sizeof(text)-(Size)offset-suffix;
        int count=__stdio_common_vsprintf(0,text+offset,available,format,0,args);
        va_end(args);
        if(count<0 || (Size)count>=available) overflow=1;
        else offset+=count;
    }
    if(overflow) offset=_snprintf(text,sizeof(text),"%s","_CrtDbgReport: String too long or IO Error");
    if(suffix) text[offset++]='\n';
    text[offset]=0;
    int result=report_dispatch(type,file,line,module,text);
    if(type==report_assert) __atomic_sub_fetch(debug_assert_cell,1,__ATOMIC_SEQ_CST);
    return result;
}
