// 用客體的 DX、AL／AX／EAX 執行，讓 CPU 的權限檢查和例外恢復位置都指向同一條指令。
EXPORT int __cdecl _inp(unsigned short port){
    unsigned char value;
    __asm__ volatile("inb %w1,%0":"=a"(value):"d"(port));
    return value;
}
EXPORT unsigned short __cdecl _inpw(unsigned short port){
    unsigned short value;
    __asm__ volatile("inw %w1,%0":"=a"(value):"d"(port));
    return value;
}
EXPORT unsigned long __cdecl _inpd(unsigned short port){
    unsigned long value;
    __asm__ volatile("inl %w1,%0":"=a"(value):"d"(port));
    return value;
}
EXPORT int __cdecl _outp(unsigned short port,int value){
    __asm__ volatile("outb %b0,%w1"::"a"(value),"d"(port));
    return value;
}
EXPORT unsigned short __cdecl _outpw(unsigned short port,unsigned short value){
    __asm__ volatile("outw %w0,%w1"::"a"(value),"d"(port));
    return value;
}
EXPORT unsigned long __cdecl _outpd(unsigned short port,unsigned long value){
    __asm__ volatile("outl %0,%w1"::"a"(value),"d"(port));
    return value;
}
