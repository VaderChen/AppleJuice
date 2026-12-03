#include "security_access_mask.h"

.macro security_mask_begin name
entry \name
#ifdef __x86_64__
    test rdx, rdx
#else
    mov ecx, [esp+4]
    mov edx, [esp+8]
    test edx, edx
#endif
    jz 9f
    xor eax, eax
.endm

.macro security_mask_add information, right
    test ecx, \information
    jz 1f
    or eax, \right
1:
.endm

.macro security_mask_end name
#ifdef __x86_64__
    mov [rdx], eax
9:  ret
#else
    mov [edx], eax
9:  ret 8
#endif
end \name
.endm

security_mask_begin QuerySecurityAccessMask
    security_mask_add AJ_QUERY_READ_CONTROL, AJ_ACCESS_READ_CONTROL
    security_mask_add AJ_QUERY_SYSTEM_SECURITY, AJ_ACCESS_SYSTEM_SECURITY
security_mask_end QuerySecurityAccessMask

security_mask_begin SetSecurityAccessMask
    security_mask_add AJ_SET_WRITE_OWNER, AJ_ACCESS_WRITE_OWNER
    security_mask_add AJ_SET_WRITE_DAC, AJ_ACCESS_WRITE_DAC
    security_mask_add AJ_SET_SYSTEM_SECURITY, AJ_ACCESS_SYSTEM_SECURITY
security_mask_end SetSecurityAccessMask
