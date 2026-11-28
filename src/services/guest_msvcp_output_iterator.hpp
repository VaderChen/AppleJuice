#pragma once
// VC8 的零售迭代器在失敗旗標前另存一個容器指標。
namespace {
struct NumDest {unsigned char failed; void* stream;};
struct NumDest80 {void* container; unsigned char failed; void* stream;};
static_assert(sizeof(NumDest)==2*sizeof(void*) && sizeof(NumDest80)==3*sizeof(void*));
#define NUM_STREAM(ver) \
    extern "C" __declspec(dllimport) int MEMBER npstream##ver##d(void*,unsigned char); \
    extern "C" __declspec(dllimport) Wide MEMBER npstream##ver##w(void*,Wide);
NUM_STREAM(60) NUM_STREAM(90) NUM_STREAM(100) NUM_STREAM(140)
#undef NUM_STREAM

template<class It,class Unit,class Write>
void emit_numeric_unit(It& iter,Unit c,Write write) {
    // 失敗旗標一旦設立就保留。MSVC 仍會將後續字元交給有效的 streambuf。
    if(!iter.stream || write(iter.stream,c)==static_cast<decltype(write(iter.stream,c))>(-1))
        iter.failed=1;
}

}
