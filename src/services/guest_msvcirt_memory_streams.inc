// 字串串流擁有 strstreambuf；固定儲存區始終屬於呼叫端，動態區由 str() 凍結。
extern const int string_both_output_vbtable[],stdio_stream_output_vbtable[];
DERIVED_STREAM_TYPE(string_input,StreamInput,NULL);
DERIVED_STREAM_TYPE(string_output,StreamOutput,NULL);
DERIVED_STREAM_TYPE(string_both,StreamDuplex,string_both_output_vbtable);
DERIVED_STREAM_TYPE(stdio_stream,StreamDuplex,stdio_stream_output_vbtable);
DERIVED_STREAM_COPY(string_input)
DERIVED_STREAM_COPY(string_output)
DERIVED_STREAM_COPY(string_both)
DERIVED_STREAM_COPY(stdio_stream)

static void *string_stream_dynamic(void *s,const DerivedStreamType *type,int complete){
    StringBuffer *buffer=stream_allocate(sizeof(*buffer));
    if(!buffer)return NULL;
    string_ctor(buffer);
    return derived_stream_construct(s,type,&buffer->buffer,NULL,complete);
}
static void *string_stream_fixed(void *s,const DerivedStreamType *type,unsigned char *text,int length,int append,int complete){
    StringBuffer *buffer=stream_allocate(sizeof(*buffer));
    if(!buffer)return NULL;
    string_fixed_ctor(buffer,text,length,type->direction==StreamInput?NULL:text);
    if(append && text){
        // 正長度可包含完整的非 NUL 結尾陣列，搜尋不得越過呼叫端給的容量。
        int used=0;
        if(length>0){while(used<length && text[used])++used;}
        else used=lstrlenA((const char*)text);
        buffer->buffer.put=text+used;
    }
    return derived_stream_construct(s,type,&buffer->buffer,NULL,complete);
}
void *MEMBER string_input_buffer_ctor(void *s,unsigned char *text,int length,int complete){
    return string_stream_fixed(s,&string_input_type,text,length,0,complete);
}
void *MEMBER string_input_text_ctor(void *s,unsigned char *text,int complete){
    return string_input_buffer_ctor(s,text,0,complete);
}
void *MEMBER string_output_ctor(void *s,int complete){return string_stream_dynamic(s,&string_output_type,complete);}
void *MEMBER string_both_ctor(void *s,int complete){return string_stream_dynamic(s,&string_both_type,complete);}
void *MEMBER string_output_buffer_ctor(void *s,unsigned char *text,int length,int mode,int complete){
    return string_stream_fixed(s,&string_output_type,text,length,mode&(FileAppend|FileAtEnd),complete);
}
void *MEMBER string_both_buffer_ctor(void *s,unsigned char *text,int length,int mode,int complete){
    int append=(mode&FileOut) && (mode&(FileAppend|FileAtEnd));
    return string_stream_fixed(s,&string_both_type,text,length,append,complete);
}
int MEMBER string_stream_pcount(const void *s){
    Buffer *buffer=derived_stream_rdbuf(s);
    return buffer?buffer_out_waiting(buffer):0;
}
unsigned char *MEMBER string_stream_str(void *s){
    StringBuffer *buffer=(StringBuffer*)derived_stream_rdbuf(s);
    return buffer?string_str(buffer):NULL;
}
void *MEMBER stdio_stream_file_ctor(void *s,LegacyFile *file,int complete){
    StdioBuffer *buffer=stream_allocate(sizeof(*buffer));
    if(!buffer)return NULL;
    stdio_file_ctor(buffer,file);
    return derived_stream_construct(s,&stdio_stream_type,&buffer->buffer,NULL,complete);
}
