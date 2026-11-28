#pragma once
#include "msvcp_string_operations.hpp"
#include "msvcp_string_storage.hpp"

namespace x64arm::msvcp90_string {
template<class Word> struct StringIterator { Word owner,position; };
template<class Word> struct Sequence {
    Word address{},length{};
    unsigned value{};
    bool repeated{};
};

// 各版的實際參數由呼叫端依 ABI 解碼；資料移動、分享、界限及終止碼元使用同一實作。
template<bool Shared,class Memory> struct StringEdit : msvcp_string_storage::String<Shared,Memory> {
    using Base=msvcp_string_storage::String<Shared,Memory>;
    using Word=typename Memory::Word;
    using Part=Sequence<Word>;
    using Base::mem;using Base::self;

    Part slice(Word object,Word pos,Word count) const {
        Base from{mem,object};
        const Word n=from.size();
        if(pos>n)mem.range_error();
        return {from.data()+pos*mem.width,count<n-pos?count:n-pos};
    }
    Word offset(Word object,Word pointer) const {
        Base from{mem,object};
        const Word start=from.data();
        if(pointer<start || (pointer-start)%mem.width || (pointer-start)/mem.width>from.size())mem.range_error();
        return (pointer-start)/mem.width;
    }
    template<class Args> Word position(const Args& args,unsigned i,IteratorForm form) const {
        if(form!=IteratorForm::Checked)return offset(self,args.word(i));
        const auto it=args.iter(i);
        if(it.owner!=self)mem.range_error();
        return offset(self,it.position);
    }
    template<class Args> Part operand(Input input,const Args& args,unsigned i) const {
        const Word first=args.word(i);
        switch(input){
        case Input::String:return slice(first,0,mem.largest);
        case Input::Substring:return slice(first,args.word(i+1),args.word(i+2));
        case Input::Span:return {first,args.word(i+1)};
        case Input::Character:return {0,1,static_cast<unsigned>(first),true};
        case Input::Fill:return {0,first,static_cast<unsigned>(args.word(i+1)),true};
        case Input::Text:{
            Word n=0;
            while(mem.unit(first+n*mem.width)){
                if(n==this->maximum())mem.length_error();
                ++n;
            }
            return {first,n};
        }
        case Input::Range:{
            const Word last=args.word(i+1);
            if(last<first || (last-first)%mem.width)mem.range_error();
            return {first,(last-first)/mem.width};
        }
        case Input::Iterators:{
            const auto begin=args.iter(i),end=args.iter(i+1);
            if(begin.owner!=end.owner)mem.range_error();
            if(!begin.owner){
                if(begin.position || end.position)mem.range_error();
                return {};
            }
            const Word start=offset(begin.owner,begin.position),stop=offset(end.owner,end.position);
            if(stop<start)mem.range_error();
            return {begin.position,stop-start};
        }
        default:mem.range_error();
        }
    }
    void write(Word target,Part part) const {
        if(!part.length)return;
        if(part.repeated)mem.fill(target,part.length,part.value);
        else mem.move(target,part.address,part.length*mem.width);
    }
    void splice(Word pos,Word remove,Part part,bool assign) const {
        const Word old=this->size(),kept=old-remove;
        if(part.length>this->maximum()-kept)mem.length_error();
        const Word n=kept+part.length;
        if constexpr(Shared){
            if(assign && !n){this->tidy(true);return;}
        }
        if(!remove && !part.length)return;
        const Word start=this->data(),width=mem.width,tail=pos+remove;
        // 來源可以包含原字串的終止碼元。配置或右移尾端前，以碼元位移保存來源。
        const bool internal=!part.repeated && part.length && part.address>=start &&
            (part.address-start)%width==0 && (part.address-start)/width<=old;
        const Word index=internal?(part.address-start)/width:0;
        if constexpr(Shared){
            if(assign && !internal && n && this->capacity()>31){
                mem.relocate(self,n,true);
                write(this->data(),part);this->eos(n);return;
            }
        }
        this->grow(n>old?n:old,false);
        const Word buffer=this->data(),target=buffer+pos*width;
        if(internal)part.address=buffer+index*width;
        if(part.length>remove){
            const Word delta=part.length-remove;
            mem.move(buffer+(tail+delta)*width,buffer+tail*width,(old-tail+1)*width);
            if(internal){
                const Word left=index>=tail?0:(tail-index<part.length?tail-index:part.length);
                mem.move(target,part.address,left*width);
                mem.move(target+left*width,part.address+(left+delta)*width,(part.length-left)*width);
            }else write(target,part);
        }else{
            write(target,part);
            if(part.length<remove)mem.move(target+part.length*width,buffer+tail*width,(old-tail)*width);
        }
        this->eos(n);
    }
    bool share_assignment(Word source,Part part) const {
        if constexpr(!Shared)return false;
        const Base from{mem,source};
        if(part.length!=from.size())return false;
        if(source==self)return true;
        if(!part.length || mem.byte(part.address-1)>=254)return false;
        const Word cap=from.capacity();
        mem.put_byte(part.address-1,mem.byte(part.address-1)+1);
        this->tidy(true);
        mem.put_word(this->storage(),part.address);
        mem.put_word(this->size_slot(),part.length);
        mem.put_word(this->size_slot()+mem.word_bytes,cap);
        return true;
    }
    template<class Args> __attribute__((noinline)) Word apply(Op op,Input input,IteratorForm form,bool dest_range,bool text_lhs,const Args& args) const {
        if(op==Op::Concat){
            const auto left=operand(text_lhs?input:Input::String,args,1);
            const auto right=operand(text_lhs?Input::String:input,args,2);
            const Word limit=this->maximum();
            if(left.length>limit || right.length>limit-left.length)mem.length_error();
            const Word output=args.word(0),length=left.length+right.length;
            Base result{mem,output};
            result.initialize();
            if(result.grow(length,false)){
                write(result.data(),left);
                write(result.data()+left.length*mem.width,right);
                result.eos(length);
            }
            return output;
        }
        if(op==Op::Copy || op==Op::Substr){
            const Word out=args.word(0);
            if(op==Op::Copy){
                const Part part=slice(self,args.word(2),args.word(1));
                write(out,part);return part.length;
            }
            const Word pos=args.word(1),count=args.word(2);
            if(pos>this->size())mem.range_error();
            Base result{mem,out};
            result.initialize();result.assign_slice(self,pos,count);return out;
        }
        const Word old=this->size();
        Word pos=0,remove=0;
        unsigned i=0;
        const bool iter_result=op==Op::EraseIterator || op==Op::InsertIterator;
        if(iter_result && form!=IteratorForm::Pointer)++i;
        if(op==Op::Assign)remove=old;
        else if(op==Op::Append)pos=old;
        else{
            const bool iter=dest_range || iter_result || op==Op::InsertRange;
            pos=iter?position(args,i,form):args.word(i);
            ++i;
            if(pos>old)mem.range_error();
            if(op==Op::EraseIterator && input==Input::None){
                if(pos==old)mem.range_error();
                remove=1;
            }else if(op==Op::EraseIterator || op==Op::Replace || op==Op::Erase){
                if(iter){
                    const Word last=position(args,i,form);
                    if(last<pos)mem.range_error();
                    remove=last-pos;
                }else{
                    const Word requested=args.word(i);
                    remove=requested<old-pos?requested:old-pos;
                }
                ++i;
            }
        }
        Part part{};
        if(op==Op::InsertIterator && input==Input::None)part={0,1,0,true};
        else if(op!=Op::Erase && op!=Op::EraseIterator)part=operand(input,args,i);
        if(op==Op::Assign && (input==Input::String || input==Input::Substring) && share_assignment(args.word(i),part))return self;
        splice(pos,remove,part,op==Op::Assign);
        if constexpr(Shared){
            // 回傳可寫指標，或經指標區間取得可寫迭代器後，禁止再共用這個緩衝區。
            if(iter_result || input==Input::Range || dest_range || op==Op::InsertRange)this->freeze();
        }
        if(iter_result){
            const Word pointer=this->data()+pos*mem.width;
            if(form==IteratorForm::Pointer)return pointer;
            const Word output=args.word(0);
            if(form==IteratorForm::Checked){mem.put_word(output,self);mem.put_word(output+mem.word_bytes,pointer);}
            else mem.put_word(output,pointer);
            return output;
        }
        return op==Op::InsertRange?0:self;
    }
};
}
