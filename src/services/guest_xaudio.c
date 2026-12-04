#include "xaudio_layout.h"
#include "x3daudio_initialization.h"
typedef __UINT32_TYPE__ Word;
#if defined(__i386__)
#define CALL __attribute__((stdcall))
#define CDECL __attribute__((cdecl))
#else
#define CALL
#define CDECL
#endif
#define EXPORT __declspec(dllexport) Word CALL
#define CELL(self,offset) (*(Word*)((unsigned char*)(self)+(offset)))
struct __attribute__((packed,may_alias)) Value {Word bits;};
static void copy_words(void* out,const void* source,unsigned count){
    struct Value* to=out;const struct Value* from=source;
    /* 輸出先探測完整範圍；故障不留下部分寫入。 */
    for(unsigned i=0;i<count;++i){volatile struct Value* probe=to+i;Word old=probe->bits;probe->bits=old;}
    for(unsigned i=0;i<count;++i)to[i].bits=from[i].bits;
}
EXPORT GetVoiceDetails(void* self,void* out){
    Word values[4]={CELL(self,XA_FLAGS),CELL(self,XA_ACTIVE),CELL(self,XA_CHANNELS),CELL(self,XA_RATE)};
    if(CELL(self,XA_VERSION)<=7){values[1]=values[2];values[2]=values[3];copy_words(out,values,3);}else copy_words(out,values,4);return 0;
}
EXPORT GetVolume(void* self,void* out){copy_words(out,(unsigned char*)self+XA_VOLUME,1);return 0;}
EXPORT GetFrequencyRatio(void* self,void* out){copy_words(out,(unsigned char*)self+XA_RATIO,1);return 0;}
EXPORT GetFilterParameters(void* self,void* out){if(!(CELL(self,XA_FLAGS)&8U))return 0x88960001U;copy_words(out,(unsigned char*)self+XA_FILTER,3);return 0;}
EXPORT GetChannelVolumes(void* self,Word channels,void* out){if(channels!=CELL(self,XA_CHANNELS))return 0x88960001U;copy_words(out,(unsigned char*)self+XA_VOLUMES,channels);return 0;}
EXPORT GetChannelMask(void* self,void* out){if(!out)return 0x80004003U;copy_words(out,(unsigned char*)self+XA_MASK,1);return 0;}
static Word voice_state(void* self,void* out){
    Word values[sizeof(void*)/4+3];
    values[0]=CELL(self,XA_CONTEXT);
#if !defined(__i386__)
    values[1]=CELL(self,XA_CONTEXT+4);
#endif
    values[sizeof(void*)/4]=CELL(self,XA_QUEUED);
    values[sizeof(void*)/4+1]=CELL(self,XA_SAMPLES);
    values[sizeof(void*)/4+2]=CELL(self,XA_SAMPLES+4);
    copy_words(out,values,sizeof values/sizeof values[0]);return 0;
}
EXPORT GetState27(void* self,void* out){return voice_state(self,out);}
EXPORT GetState28(void* self,void* out,Word flags){if(flags&~256U)return 0x88960001U;return voice_state(self,out);}

static Word spatial_initialize(Word channels,float speed,void *out)
{
    const union {float value;Word bits;} raw={speed};
    if(!out || !x3daudio_valid_instance(channels,raw.bits))return X3DAUDIO_INVALID_ARGUMENT;
    const Word words[X3DAUDIO_INSTANCE_WORDS]={X3DAUDIO_INSTANCE_SIGNATURE,channels,raw.bits,0,0};
    copy_words(out,words,X3DAUDIO_INSTANCE_WORDS);
    return 0;
}

EXPORT SpatialInitializeStdcall(Word channels,float speed,void *out)
{
    return spatial_initialize(channels,speed,out);
}

__declspec(dllexport) Word CDECL SpatialInitializeCdecl(Word channels,float speed,void *out)
{
    return spatial_initialize(channels,speed,out);
}

/* 批次回呼：宿主把一個量子內連續的客體回呼（各語音的 OnVoiceProcessingPassStart／End、引擎回呼、XAPO Process）寫成表，
   由這裡依序呼叫完再回到宿主一次；回傳值不使用。表項固定 64 位元組：目標、六個引數（64 位元欄位）、引數個數。 */
typedef unsigned long long Quad;
struct __attribute__((packed,may_alias)) CallEntry {Quad target;Quad a[6];Word count;Word reserved;};
#define ARG(entry,index) ((void*)(__UINTPTR_TYPE__)(entry)->a[index])
/* IXAudio2Voice::GetEffectParameters 轉給客體 XAPO 的 IXAPOParameters::GetParameters（vtable 第 4 格，無回傳值）後回報成功。
   worker 查出參數介面指標後直接跳到這裡，不經協調者。 */
EXPORT CallParameters(void* object,void* data,Word size){
    void** table=*(void***)object;
    ((void(CALL*)(void*,void*,Word))table[4])(object,data,size);
    return 0;
}
/* IXAudio2Voice::SetEffectParameters 對客體 XAPO：轉給 IXAPOParameters::SetParameters（vtable 第 3 格），回 S_OK。 */
EXPORT CallSetParameters(void* object,void* data,Word size){
    void** table=*(void***)object;
    ((void(CALL*)(void*,void*,Word))table[3])(object,data,size);
    return 0;
}
EXPORT RunCalls(const struct CallEntry* calls,Word count){
    for(Word i=0;i<count;++i){
        const struct CallEntry* e=calls+i;void* target=(void*)(__UINTPTR_TYPE__)e->target;
#if defined(__i386__)
        /* stdcall 由被呼叫端清堆疊，引數個數必須相符。 */
        switch(e->count){
        case 0:((Word(CALL*)(void))target)();break;
        case 1:((Word(CALL*)(void*))target)(ARG(e,0));break;
        case 2:((Word(CALL*)(void*,void*))target)(ARG(e,0),ARG(e,1));break;
        case 3:((Word(CALL*)(void*,void*,void*))target)(ARG(e,0),ARG(e,1),ARG(e,2));break;
        case 4:((Word(CALL*)(void*,void*,void*,void*))target)(ARG(e,0),ARG(e,1),ARG(e,2),ARG(e,3));break;
        case 5:((Word(CALL*)(void*,void*,void*,void*,void*))target)(ARG(e,0),ARG(e,1),ARG(e,2),ARG(e,3),ARG(e,4));break;
        default:((Word(CALL*)(void*,void*,void*,void*,void*,void*))target)(ARG(e,0),ARG(e,1),ARG(e,2),ARG(e,3),ARG(e,4),ARG(e,5));break;
        }
#else
        ((Word(*)(void*,void*,void*,void*,void*,void*))target)(ARG(e,0),ARG(e,1),ARG(e,2),ARG(e,3),ARG(e,4),ARG(e,5));
#endif
    }
    return 0;
}
