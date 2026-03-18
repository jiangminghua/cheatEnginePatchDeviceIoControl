; 64-bit MASM thread entry that forwards to DriverCheckThread (WINAPI)

option casemap:none

EXTERN DriverCheckThread:PROC

.code
AsmThreadEntry PROC
    sub     rsp, 28h            ; shadow space (32 bytes) + align to 16 bytes
    mov rax,403D43h
    mov r11,0C3h
    mov qword ptr [rax], r11
    add rax,8
    mov r11,02A058A0000000000h
    mov qword ptr [rax], r11
    call    DriverCheckThread   ; lpParam already in RCX (Windows x64)
    add     rsp, 28h
    ret
AsmThreadEntry ENDP

END
