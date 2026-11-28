#pragma once

namespace x64arm::msvcp90_string {
enum class Op { Construct,Destroy,Assign,Append,Insert,Replace,Erase,Reserve,Resize,
    Clear,Size,Capacity,Empty,Maximum,Data,NullString,InternalData,PointerSum,ReferenceCount,Distance,CheckedDistance,
    At,Index,UncheckedIndex,Begin,End,RBegin,REnd,Freeze,Split,
    Compare,Find,RFind,FirstOf,LastOf,FirstNotOf,LastNotOf,Substr,Copy,Swap,
    Tidy,Grow,Eos,Inside,Concat,Equal,NotEqual,Less,Greater,LessEqual,GreaterEqual,
    EraseIterator,InsertIterator,InsertRange,Allocator,CopySafe,CopyCapacity,CharacterAssign,PushBack };
enum class Input { None,Text,Span,String,Substring,Fill,Character,Range,Iterators };
enum class IteratorForm { Pointer, Thin, Checked };
inline constexpr bool mutation_operation(Op op){
    switch(op){
    case Op::Assign:case Op::Append:case Op::Insert:case Op::Replace:case Op::Erase:
    case Op::EraseIterator:case Op::InsertIterator:case Op::InsertRange:
    case Op::Concat:case Op::Substr:case Op::Copy:return true;
    default:return false;
    }
}
}
