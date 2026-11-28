// 四個匯出物件各有自己的 ios 與 streambuf；描述元 2 同時供 cerr 和 clog 使用。
CompleteInput standard_cin;
CompleteOutput standard_cout,standard_cerr,standard_clog;

enum {StandardInput,StandardOutput,StandardError,StandardLog,StandardCount};
static CompleteOutput *const standard_outputs[]={&standard_cout,&standard_cerr,&standard_clog};
static const struct StandardChannel { unsigned fd; int init_mode,stdio_capacity; } channels[StandardCount]={
    {0,0,0},{1,-1,80},{2,1,80},{2,0,512}
};
static CRITICAL_SECTION standard_sync_lock;
int ios_sunk_with_stdio;

void *MEMBER standard_init_ios(void *self,Ios *ios,int mode){
    ios->delete_buffer=1;
    if(mode>=0)ios->tie=&standard_cout.stream;
    if(mode>0)ios_setf(ios,0x2000);
    return self;
}
// Iostream_init 是空類別；其狀態保存在指定的 ios 物件上。
void *MEMBER standard_init_ctor(void *self){return self;}
void *MEMBER standard_init_assign(void *self,const void *other){(void)other;return self;}
void MEMBER standard_init_destroy(void *self){(void)self;}

static void standard_attach(void){
    InitializeCriticalSection(&standard_sync_lock);
    for(unsigned i=0;i<StandardCount;++i){
        FileBuffer *file=stream_allocate(sizeof(*file));
        Buffer *b=file?&file_fd_ctor(file,channels[i].fd)->buffer:NULL;
        Ios *ios;
        if(i==StandardInput){
            input_assignable_buffer_ctor(&standard_cin.stream,b,1);
            ios=&standard_cin.ios;
        }else{
            CompleteOutput *out=standard_outputs[i-1];
            assignable_buffer_ctor(&out->stream,b,1);
            ios=&out->ios;
        }
        standard_init_ios(NULL,ios,channels[i].init_mode);
    }
}
static void standard_detach(void){
    for(unsigned i=StandardCount-1;i;--i)output_complete_destroy(standard_outputs[i-1]);
    input_complete_destroy(&standard_cin);
    DeleteCriticalSection(&standard_sync_lock);
}
void __cdecl standard_sync_with_stdio(void){
    EnterCriticalSection(&standard_sync_lock);
    if(!ios_sunk_with_stdio){
        ios_sunk_with_stdio=1;
        for(unsigned i=0;i<StandardCount;++i){
            StdioBuffer *file=stream_allocate(sizeof(*file));
            if(file){
                stdio_file_ctor(file,__acrt_iob_func(channels[i].fd));
                if(channels[i].stdio_capacity)stdio_setrwbuf(file,0,channels[i].stdio_capacity);
            }
            Ios *ios=i==StandardInput?&standard_cin.ios:&standard_outputs[i-1]->ios;
            Buffer *b=file?&file->buffer:NULL;
            ios_lock(ios);
            if(i==StandardInput)input_assign_buffer(&standard_cin.stream,b);
            else output_assign_buffer(&standard_outputs[i-1]->stream,b);
            ios->delete_buffer=1;
            ios->flags|=i==StandardOutput || i==StandardError?0x6000:0x4000;
            ios_unlock(ios);
        }
    }
    LeaveCriticalSection(&standard_sync_lock);
}
Ios *__cdecl standard_dec(Ios *s){ios_setf_mask(s,0x10,ios_basefield);return s;}
Ios *__cdecl standard_hex(Ios *s){ios_setf_mask(s,0x40,ios_basefield);return s;}
Ios *__cdecl standard_oct(Ios *s){ios_setf_mask(s,0x20,ios_basefield);return s;}
Output *__cdecl standard_flush(Output *s){return output_flush(s);}
Output *__cdecl standard_endl(Output *s){return output_flush(output_char(s,'\n'));}
Output *__cdecl standard_ends(Output *s){return output_char(s,0);}
Input *__cdecl standard_ws(Input *s){input_eatwhite(s);return s;}
