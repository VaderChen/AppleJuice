// ios 的 MSVC RTTI，Win32 使用絕對位址，Win64 的定位表使用映像相對位移。
#ifdef __i386__
#define SYM(n) _##n
#define PTR .long
#define REF .long
#define ALIGN 2
#else
#define SYM(n) n
#define PTR .quad
#define REF .rva
#define ALIGN 3
#endif
.section .rdata,"dr"
.p2align ALIGN
PTR .Lios_locator
.globl SYM(ios_vtable)
SYM(ios_vtable):
    PTR SYM(ios_dispose)
.Ltype_vtable:
    PTR SYM(ios_type_dispose)
PTR .Lexception_locator
.globl SYM(exception_vtable)
SYM(exception_vtable):
    PTR SYM(exception_dispose)
    PTR SYM(exception_what)
PTR .Llogic_error_locator
.globl SYM(logic_error_vtable)
SYM(logic_error_vtable):
    PTR SYM(exception_dispose)
    PTR SYM(exception_what)
PTR .Lstreambuf_locator
.globl SYM(buffer_vtable)
SYM(buffer_vtable):
    PTR SYM(buffer_dispose)
    PTR SYM(buffer_sync)
    PTR SYM(buffer_setbuf)
    PTR SYM(buffer_seekoff)
    PTR SYM(buffer_seekpos)
    PTR SYM(buffer_xsputn)
    PTR SYM(buffer_xsgetn)
    PTR SYM(_purecall)
    PTR SYM(_purecall)
    PTR SYM(buffer_pbackfail)
    PTR SYM(buffer_doallocate)

PTR .Lstrstreambuf_locator
.globl SYM(string_vtable)
SYM(string_vtable):
    PTR SYM(string_dispose)
    PTR SYM(string_sync)
    PTR SYM(string_setbuf)
    PTR SYM(string_seekoff)
    PTR SYM(buffer_seekpos)
    PTR SYM(buffer_xsputn)
    PTR SYM(buffer_xsgetn)
    PTR SYM(string_overflow)
    PTR SYM(string_underflow)
    PTR SYM(buffer_pbackfail)
    PTR SYM(string_doallocate)

PTR .Lstdiobuf_locator
.globl SYM(stdio_vtable)
SYM(stdio_vtable):
    PTR SYM(stdio_dispose)
    PTR SYM(stdio_sync)
    PTR SYM(buffer_setbuf)
    PTR SYM(stdio_seekoff)
    PTR SYM(buffer_seekpos)
    PTR SYM(buffer_xsputn)
    PTR SYM(buffer_xsgetn)
    PTR SYM(stdio_overflow)
    PTR SYM(stdio_underflow)
    PTR SYM(stdio_pbackfail)
    PTR SYM(buffer_doallocate)

PTR .Lfilebuf_locator
.globl SYM(file_vtable)
SYM(file_vtable):
    PTR SYM(file_dispose)
    PTR SYM(file_sync)
    PTR SYM(file_setbuf)
    PTR SYM(file_seekoff)
    PTR SYM(buffer_seekpos)
    PTR SYM(buffer_xsputn)
    PTR SYM(buffer_xsgetn)
    PTR SYM(file_overflow)
    PTR SYM(file_underflow)
    PTR SYM(buffer_pbackfail)
    PTR SYM(buffer_doallocate)

.macro STREAM_TABLES type,symbol,destructor,offset
.section .rdata,"dr"
.p2align ALIGN
PTR .L\type\()_locator
.globl SYM(\symbol\()_vtable)
SYM(\symbol\()_vtable):
    PTR SYM(\destructor)
.globl SYM(\symbol\()_vbtable)
SYM(\symbol\()_vbtable):
    .long 0,\offset
.endm
#define OUTPUT_BASE (2*(1<<ALIGN))
#define INPUT_BASE ((1<<ALIGN)+8)
STREAM_TABLES istream,input,input_dispose,INPUT_BASE
STREAM_TABLES istream_withassign,input_assignable,input_dispose,INPUT_BASE
STREAM_TABLES ostream,output,output_dispose,OUTPUT_BASE
STREAM_TABLES ostream_withassign,assignable,output_dispose,OUTPUT_BASE

STREAM_TABLES iostream,two_way_input,two_way_dispose,(INPUT_BASE+OUTPUT_BASE)
.globl SYM(two_way_vtable)
.set SYM(two_way_vtable),SYM(two_way_input_vtable)
.globl SYM(two_way_output_vbtable)
SYM(two_way_output_vbtable):
    .long 0,OUTPUT_BASE

STREAM_TABLES ifstream,file_input,input_dispose,INPUT_BASE
STREAM_TABLES ofstream,file_output,output_dispose,OUTPUT_BASE
.macro DUPLEX_TABLES type,symbol
STREAM_TABLES \type,\symbol,two_way_dispose,(INPUT_BASE+OUTPUT_BASE)
.globl SYM(\symbol\()_output_vbtable)
SYM(\symbol\()_output_vbtable):
    .long 0,OUTPUT_BASE
.endm
DUPLEX_TABLES fstream,file_both
DUPLEX_TABLES strstream,string_both
DUPLEX_TABLES stdiostream,stdio_stream
STREAM_TABLES istrstream,string_input,input_dispose,INPUT_BASE
STREAM_TABLES ostrstream,string_output,output_dispose,OUTPUT_BASE

.macro RTTI type,parent,ancestors=0,virtual_ios=0,two_way=0,primary
.section .rdata,"dr"
.p2align 2
.L\type\()_locator:
#ifdef __i386__
    .long 0,\virtual_ios,0
#else
    .long 1,\virtual_ios,0
#endif
    REF .L\type\()_type
    REF .L\type\()_tree
#ifndef __i386__
    REF .L\type\()_locator
#endif
.L\type\()_tree:
    .long 0,(3*\two_way),1+\ancestors
    REF .L\type\()_array
.L\type\()_array:
    REF .L\type\()_descriptor
    .ifnb \parent
    REF .L\parent\()_descriptor
    .endif
    .ifnb \primary
    REF .L\primary\()_descriptor
    .endif
    .if \virtual_ios
    REF .Lios_virtual_descriptor
    .endif
    .if \two_way
    REF .Ltwo_way_output_descriptor
    REF .Lios_virtual_descriptor
    .endif
.L\type\()_descriptor:
    REF .L\type\()_type
    .long \ancestors,0,-1,0,64
    REF .L\type\()_tree
.data
.p2align ALIGN
.L\type\()_type:
    PTR .Ltype_vtable
    PTR 0
    .asciz ".?AV\type\()@@"
.endm
RTTI ios
RTTI exception
RTTI logic_error,exception,1
RTTI iostream,istream,4,(INPUT_BASE+OUTPUT_BASE),1
RTTI fstream,iostream,5,(INPUT_BASE+OUTPUT_BASE),1,istream
RTTI ifstream,istream,2,INPUT_BASE
RTTI ofstream,ostream,2,OUTPUT_BASE
RTTI strstream,iostream,5,(INPUT_BASE+OUTPUT_BASE),1,istream
RTTI stdiostream,iostream,5,(INPUT_BASE+OUTPUT_BASE),1,istream
RTTI istrstream,istream,2,INPUT_BASE
RTTI ostrstream,ostream,2,OUTPUT_BASE
RTTI streambuf
RTTI strstreambuf,streambuf,1
RTTI stdiobuf,streambuf,1
RTTI filebuf,streambuf,1
RTTI ostream,,1,OUTPUT_BASE
RTTI ostream_withassign,ostream,2,OUTPUT_BASE
RTTI istream,,1,INPUT_BASE
RTTI istream_withassign,istream,2,INPUT_BASE
.section .rdata,"dr"
.p2align 2
.Ltwo_way_output_descriptor:
    REF .Lostream_type
    .long 1,INPUT_BASE,-1,0,64
    REF .Lostream_tree
.Lios_virtual_descriptor:
    REF .Lios_type
    .long 0,0,0,4,80
    REF .Lios_tree
.bss
.p2align ALIGN
.globl SYM(ios_words)
SYM(ios_words):
    .space 32
.globl SYM(ios_lock_refs)
SYM(ios_lock_refs):
    .space 4
.p2align ALIGN
.globl SYM(ios_global_lock)
SYM(ios_global_lock):
#ifdef __i386__
    .space 24
#else
    .space 40
#endif

.text
.globl SYM(destroy_type)
SYM(destroy_type):
#ifdef __i386__
    jmp *"__imp_??1type_info@@UAE@XZ"
#else
    jmp *"__imp_??1type_info@@UEAA@XZ"(%rip)
#endif
