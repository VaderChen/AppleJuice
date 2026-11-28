// 三種檔案串流的物件沿用其基底版面；filebuf 的所有權記在共享的 ios。
extern const int file_both_output_vbtable[];
DERIVED_STREAM_TYPE(file_input,StreamInput,NULL);
DERIVED_STREAM_TYPE(file_output,StreamOutput,NULL);
DERIVED_STREAM_TYPE(file_both,StreamDuplex,file_both_output_vbtable);

static void *file_stream_from_fd(void *s,const DerivedStreamType *type,int fd,unsigned char *storage,int size,int use_storage,int complete){
    FileBuffer *file=stream_allocate(sizeof(*file));
    if(!file)return NULL;
    if(use_storage)file_storage_ctor(file,fd,storage,size);
    else file_fd_ctor(file,fd);
    return derived_stream_construct(s,type,&file->buffer,NULL,complete);
}
FileBuffer *MEMBER file_stream_rdbuf(const void *s){return (FileBuffer*)derived_stream_ios(s)->buffer;}
int MEMBER file_stream_fd(const void *s){
    FileBuffer *file=file_stream_rdbuf(s);
    return file?file_fd(file):-1;
}
int MEMBER file_stream_is_open(const void *s){return file_stream_fd(s)!=-1;}
static void file_stream_fail(void *s){
    Ios *ios=derived_stream_ios(s);
    ios_lock(ios);
    ios->state|=2;
    ios_unlock(ios);
}
static void file_stream_open(void *s,const char *path,int mode,int protection){
    FileBuffer *file=file_stream_rdbuf(s);
    if(!file || !file_open(file,path,mode,protection))file_stream_fail(s);
}
void MEMBER file_stream_attach(void *s,int fd){
    FileBuffer *file=file_stream_rdbuf(s);
    if(!file || !file_attach(file,fd))file_stream_fail(s);
}
void MEMBER file_stream_close(void *s){
    FileBuffer *file=file_stream_rdbuf(s);
    if(file && file_close(file))ios_clear(derived_stream_ios(s),0);
    else file_stream_fail(s);
}
Buffer *MEMBER file_stream_setbuf(void *s,unsigned char *storage,int size){
    FileBuffer *file=file_stream_rdbuf(s);
    if(!file || file_is_open(file)){
        file_stream_fail(s);
        return NULL;
    }
    return file_setbuf(file,storage,size);
}
int MEMBER file_stream_setmode(void *s,int mode){
    FileBuffer *file=file_stream_rdbuf(s);
    return file?file_setmode(file,mode):-1;
}
#define FILE_STREAM_ENTRIES(prefix,ctor_mode,open_mode) \
void *MEMBER prefix##_ctor(void *s,int complete){ \
    return file_stream_from_fd(s,&prefix##_type,-1,NULL,0,0,complete); \
} \
void *MEMBER prefix##_fd_ctor(void *s,int fd,int complete){ \
    return file_stream_from_fd(s,&prefix##_type,fd,NULL,0,0,complete); \
} \
void *MEMBER prefix##_storage_ctor(void *s,int fd,unsigned char *storage,int size,int complete){ \
    return file_stream_from_fd(s,&prefix##_type,fd,storage,size,1,complete); \
} \
void *MEMBER prefix##_open_ctor(void *s,const char *path,int mode,int protection,int complete){ \
    if(!prefix##_ctor(s,complete))return NULL; \
    file_stream_open(s,path,mode|ctor_mode,protection); \
    return s; \
} \
DERIVED_STREAM_COPY(prefix) \
void MEMBER prefix##_open(void *s,const char *path,int mode,int protection){ \
    file_stream_open(s,path,mode|open_mode,protection); \
}
FILE_STREAM_ENTRIES(file_input,FileIn,FileIn)
FILE_STREAM_ENTRIES(file_output,FileOut,FileOut)
FILE_STREAM_ENTRIES(file_both,0,FileOut)
#undef FILE_STREAM_ENTRIES
