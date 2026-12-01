/* SET OF 按各元素的完整編碼排序，排序後一次附加至父編碼器。 */
typedef struct SetElement SetElement;
struct SetElement { SetElement *next; U32 length; Octet bytes[]; };
struct SetBlock {
    Encoder *owner,*current;
    SetBlock *next;
    SetElement *elements,**tail;
    U32 size;
};

static void destroy_set_block(SetBlock *block){
    SetBlock **slot=&block->owner->blocks;
    while(*slot && *slot!=block)slot=&(*slot)->next;
    if(*slot)*slot=block->next;
    if(block->current){
        block->current->element_of=NULL;
        close_encoder(block->current,1);
    }
    while(block->elements){
        SetElement *element=block->elements;
        block->elements=element->next;release_mem(element);
    }
    release_mem(block);
}
static void release_encoder_blocks(Encoder *e){
    if(e->element_of)e->element_of->current=NULL;
    while(e->blocks)destroy_set_block(e->blocks);
}
int PUBLIC(ASN1CEREncBeginBlk)(ASN1encoding_t e,ASN1blocktype_e type,void **handle){
    Encoder *owner=writer(e);
    if(!owner || !handle)return enc_fail(e,ASN1_ERR_BADARGS);
    *handle=NULL;
    if(type!=ASN1_DER_SET_OF_BLOCK)return enc_fail(e,ASN1_ERR_BADARGS);
    SetBlock *block=alloc_zero(sizeof(*block));
    if(!block)return enc_fail(e,ASN1_ERR_MEMORY);
    block->owner=owner;block->tail=&block->elements;
    block->next=owner->blocks;owner->blocks=block;
    *handle=block;return 1;
}
int PUBLIC(ASN1CEREncFlushBlkElement)(void *handle){
    SetBlock *block=handle;
    if(!block)return 0;
    ASN1encoding_t e=&block->owner->pub;
    Encoder *child=block->current;
    if(!child)return enc_fail(e,ASN1_ERR_BADARGS);
    if(child->pub.err<0)return enc_fail(e,child->pub.err);
    if(!aj_ASN1BEREncFlush(&child->pub))return 0;
    U32 length=child->pub.len,total;
    SIZE_T allocation;
    if(!length)return enc_fail(e,ASN1_ERR_CORRUPT);
    if(__builtin_add_overflow(block->size,length,&total) ||
       __builtin_add_overflow(sizeof(SetElement),(SIZE_T)length,&allocation))return enc_fail(e,ASN1_ERR_OVERFLOW);
    SetElement *element=alloc_zero(allocation);
    if(!element)return enc_fail(e,ASN1_ERR_MEMORY);
    bytes_copy(element->bytes,child->pub.buf,length);
    element->length=length;*block->tail=element;block->tail=&element->next;block->size=total;
    close_encoder(child,1);
    return 1;
}
int PUBLIC(ASN1CEREncNewBlkElement)(void *handle,ASN1encoding_t *out){
    SetBlock *block=handle;
    if(!block)return 0;
    ASN1encoding_t e=&block->owner->pub;
    if(!out)return enc_fail(e,ASN1_ERR_BADARGS);
    *out=NULL;
    if(block->current && !aj_ASN1CEREncFlushBlkElement(block))return 0;
    ASN1error_e status=aj_ASN1_CreateEncoder(e->module,out,NULL,0,e);
    if(status<0)return enc_fail(e,status);
    block->current=writer(*out);block->current->element_of=block;
    return 1;
}
static int compare_elements(const SetElement *a,const SetElement *b){
    U32 common=a->length<b->length?a->length:b->length;
    for(U32 i=0;i<common;++i){
        if(a->bytes[i]!=b->bytes[i])return a->bytes[i]<b->bytes[i]?-1:1;
    }
    const SetElement *longer=a->length>b->length?a:b;
    for(U32 i=common;i<longer->length;++i){
        if(longer->bytes[i])return longer==a?1:-1;
    }
    return 0;
}
static SetElement *sort_elements(SetElement *first){
    if(!first || !first->next)return first;
    SetElement *slow=first,*fast=first->next;
    while(fast && fast->next){slow=slow->next;fast=fast->next->next;}
    SetElement *second=slow->next;
    slow->next=NULL;
    first=sort_elements(first);second=sort_elements(second);
    SetElement *result=NULL,**tail=&result;
    while(first && second){
        SetElement **chosen=compare_elements(first,second)<=0?&first:&second;
        *tail=*chosen;*chosen=(*chosen)->next;tail=&(*tail)->next;
    }
    *tail=first?first:second;
    return result;
}
int PUBLIC(ASN1CEREncEndBlk)(void *handle){
    SetBlock *block=handle;
    if(!block)return 0;
    ASN1encoding_t e=&block->owner->pub;
    if(block->current && !aj_ASN1CEREncFlushBlkElement(block))return 0;
    if(!aj_ASN1BEREncCheck(e,block->size))return 0;
    block->elements=sort_elements(block->elements);
    if(block->size){
        for(SetElement *item=block->elements;item;item=item->next){
            bytes_copy(e->pos,item->bytes,item->length);e->pos+=item->length;
        }
        e->len=(U32)(e->pos-e->buf);
    }
    destroy_set_block(block);return 1;
}
