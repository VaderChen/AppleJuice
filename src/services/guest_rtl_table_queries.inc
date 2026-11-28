// 兩種 RTL 泛用表的項目數都是 ULONG；查詢不需要比較或配置回呼。
.macro table_query name, offset32, offset64, empty
entry \name
#ifdef __x86_64__
    mov eax, [rcx+\offset64]
#else
    mov ecx, [esp+4]
    mov eax, [ecx+\offset32]
#endif
.if \empty
    test eax, eax
    sete al
    movzx eax, al
.endif
#ifdef __x86_64__
    ret
#else
    ret 4
#endif
end \name
.endm
table_query RtlNumberGenericTableElements, 20, 36, 0
table_query RtlIsGenericTableEmpty, 20, 36, 1
table_query RtlNumberGenericTableElementsAvl, 24, 44, 0
table_query RtlIsGenericTableEmptyAvl, 24, 44, 1
