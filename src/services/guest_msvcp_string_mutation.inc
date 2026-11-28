#include "msvcp_string_mutation.hpp"
using x64arm::msvcp90_string::Op;
using x64arm::msvcp90_string::Input;
using x64arm::msvcp90_string::IteratorForm;

struct NativeEditArguments {
    const Size* values;
    Size word(unsigned i) const {return values[i];}
    CheckedIterator iter(unsigned i) const {return *reinterpret_cast<const CheckedIterator*>(values[i]);}
};
template<class Unit,bool shared>
static Size native_edit(Size self,Op op,Input input,IteratorForm form,bool dest_range,bool text_lhs,const Size* values){
    const x64arm::msvcp90_string::StringEdit<shared,DirectStringMemory<Unit>> object{writable_string<Unit,shared>(self)};
    return object.apply(op,input,form,dest_range,text_lhs,NativeEditArguments{values});
}
