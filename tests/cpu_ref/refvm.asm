; Reference machine for cpu_test: a multiboot kernel that runs every case of a corpus (passed as a
; multiboot module) in ring 3 with an LDT that looks like the one MacWin3 gives its guests, and writes
; one result record per case to the QEMU debug console (port E9h).
;
;   nasm -f bin refvm.asm -o refvm.bin
;   qemu-system-i386 -cpu 486 -m 256 -display none -kernel refvm.bin -initrd corpus.bin \
;       -debugcon file:results.bin -device isa-debug-exit,iobase=0xf4
;
; Record layouts are declared in cpu_test.cpp (struct Case, struct Result).
bits 32
org 0x100000

CODE_MEM    equ 0x200000        ; 64 KB, filled with INT 3
DATA_MEM    equ 0x210000        ; three 4 KB segments: data, extra, stack
DATA_DWORDS equ 3 * 1024
KSTACK_TOP  equ 0x22F000        ; upper half shows up in ESP of 16-bit stacks
IMAGE_END   equ 0x300000

CASE_SIZE   equ 224
C_GPR       equ 0
C_EFLAGS    equ 32
C_EIP       equ 36
C_CS        equ 40
C_SS        equ 42
C_DS        equ 44
C_ES        equ 46
C_FS        equ 48
C_GS        equ 50
C_POKEOFF   equ 52
C_POKELEN   equ 54
C_POKE      equ 56
C_CODE      equ 72
C_SEED      equ 104
C_FPU       equ 110
C_FSAVE     equ 112

RESULT_SIZE equ 176
R_GPR       equ 0
R_EFLAGS    equ 32
R_EIP       equ 36
R_CS        equ 40
R_VECTOR    equ 52
R_ERROR     equ 56
R_HASH      equ 60
R_FSAVE     equ 64

header:
    dd 0x1BADB002, 0x00010000, -(0x1BADB002 + 0x00010000)
    dd header, 0x100000, image_end, IMAGE_END, entry

%macro DESC 4                   ; base, limit, access byte, flags nibble
    dw (%2) & 0xFFFF, (%1) & 0xFFFF
    db ((%1) >> 16) & 0xFF, %3, (((%2) >> 16) & 15) | ((%4) << 4), ((%1) >> 24) & 0xFF
%endmacro

align 8
gdt:
    dq 0
    DESC 0, 0xFFFFF, 0x9B, 0xC
    DESC 0, 0xFFFFF, 0x93, 0xC
%define ABS(x) ((x) - $$ + 0x100000)      ; labels are not scalars to NASM, differences are
ldt_desc: DESC ABS(ldt), ldt_end - ldt - 1, 0x82, 0
tss_desc: DESC ABS(tss), 103, 0x89, 0
gdt_end:
gdtr: dw gdt_end - gdt - 1
      dd gdt
idtr: dw 0x31 * 8 - 1
      dd idt

align 8
ldt:                            ; same indexes as enum Slot in cpu_test.cpp
    times 64 dq 0
    DESC CODE_MEM, 0xFFFF, 0xFB, 0          ; 64 code16
    DESC CODE_MEM, 0xFFFF, 0xFB, 4          ; 65 code32
    DESC DATA_MEM, 0xFFF, 0xF3, 0           ; 66 data
    DESC DATA_MEM + 0x1000, 0xFFF, 0xF3, 0  ; 67 extra
    DESC DATA_MEM + 0x2000, 0xFFF, 0xF3, 0  ; 68 stack16
    DESC DATA_MEM + 0x2000, 0xFFF, 0xF3, 4  ; 69 stack32
    DESC DATA_MEM, 0xFFF, 0xF1, 0           ; 70 read-only
    DESC DATA_MEM, 0xFFF, 0x73, 0           ; 71 not present data
    DESC CODE_MEM, 0xFFFF, 0x7B, 0          ; 72 not present code
    dq 0                                    ; 73 free
ldt_end:

align 4
tss:
    dd 0, KSTACK_TOP, 0x10
    times 23 dd 0

entry:
    mov esp, KSTACK_TOP
    cld
    mov esi, [ebx + 24]
    mov eax, [esi]
    mov [corpus], eax
    lgdt [gdtr]
    jmp 0x08:.flush
.flush:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov ax, 0x18
    lldt ax
    mov ax, 0x20
    ltr ax
    ; build the IDT: 32-bit interrupt gates, callable from ring 3
    mov edi, idt
    mov esi, stubs
    mov ecx, 0x31
.gate:
    lodsd
    mov [edi], ax
    mov word [edi + 2], 0x08
    mov word [edi + 4], 0xEE00
    shr eax, 16
    mov [edi + 6], ax
    add edi, 8
    loop .gate
    lidt [idtr]
    mov al, 0xFF
    out 0x21, al
    out 0xA1, al
    mov eax, cr0
    and eax, ~0x2C              ; EM, TS, NE off
    or eax, 2
    mov cr0, eax
    fninit
    mov edi, CODE_MEM
    mov ecx, 0x4000
    mov eax, 0xCCCCCCCC
    rep stosd

    mov esi, [corpus]
    mov eax, [esi]
    mov [left], eax
    add esi, 16
    mov [current], esi

next_case:
    cmp dword [left], 0
    je done
    mov esi, [current]
    ; deterministic memory contents
    mov eax, [esi + C_SEED]
    mov edi, DATA_MEM
    mov ecx, DATA_DWORDS
.fill:
    imul eax, eax, 1664525
    add eax, 1013904223
    mov edx, eax
    shr edx, 15
    xor edx, eax
    mov [edi], edx
    add edi, 4
    dec ecx
    jnz .fill
    movzx ecx, word [esi + C_POKELEN]
    movzx edi, word [esi + C_POKEOFF]
    add edi, DATA_MEM
    push esi
    add esi, C_POKE
    rep movsb
    pop esi
    mov edi, [esi + C_EIP]
    add edi, CODE_MEM
    mov ecx, 8
    push esi
    add esi, C_CODE
    rep movsd
    pop esi
    cmp byte [esi + C_FPU], 0
    je .nofpu
    frstor [esi + C_FSAVE]
.nofpu:
    movzx eax, word [esi + C_SS]
    push eax
    push dword [esi + C_GPR + 16]
    push dword [esi + C_EFLAGS]
    movzx eax, word [esi + C_CS]
    push eax
    push dword [esi + C_EIP]
    mov ecx, 0
.gpr:
    push dword [esi + C_GPR + ecx * 4]      ; AX CX DX BX SP BP SI DI, as POPAD wants them
    inc ecx
    cmp ecx, 8
    jb .gpr
    push dword [esi + C_DS]
    push dword [esi + C_ES]
    push dword [esi + C_FS]
    push dword [esi + C_GS]
    pop gs
    pop fs
    pop es
    pop ds
    popad
    iretd

done:
    mov dx, 0xF4
    mov al, 0
    out dx, al
.halt:
    hlt
    jmp .halt

%assign v 0
%rep 0x31
stub_ %+ v:
%if !(v == 8 || (v >= 10 && v <= 14) || v == 17)
    push dword 0
%endif
    push dword v
    jmp trap_entry
%assign v v + 1
%endrep

align 4
stubs:
%assign v 0
%rep 0x31
    dd stub_ %+ v
%assign v v + 1
%endrep

; ESP -> gs fs es ds edi esi ebp - ebx edx ecx eax vector error eip cs eflags esp ss
trap_entry:
    pushad
    push ds
    push es
    push fs
    push gs
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    cld
    mov ebp, esp
    test byte [ebp + 60], 3
    jnz .guest
    ; fault inside this kernel: report and stop, the record count will not match
    mov al, 0xEE
    out 0xE9, al
    mov dx, 0xF4
    mov al, 1
    out dx, al
.guest:
    mov edi, result
    mov ecx, RESULT_SIZE / 4
    xor eax, eax
    rep stosd
    mov eax, [ebp + 44]
    mov [result + R_GPR + 0], eax
    mov eax, [ebp + 40]
    mov [result + R_GPR + 4], eax
    mov eax, [ebp + 36]
    mov [result + R_GPR + 8], eax
    mov eax, [ebp + 32]
    mov [result + R_GPR + 12], eax
    mov eax, [ebp + 68]
    mov [result + R_GPR + 16], eax
    mov eax, [ebp + 24]
    mov [result + R_GPR + 20], eax
    mov eax, [ebp + 20]
    mov [result + R_GPR + 24], eax
    mov eax, [ebp + 16]
    mov [result + R_GPR + 28], eax
    mov eax, [ebp + 64]
    mov [result + R_EFLAGS], eax
    mov eax, [ebp + 56]
    mov [result + R_EIP], eax
    mov eax, [ebp + 60]
    mov [result + R_CS], ax
    mov eax, [ebp + 72]
    mov [result + R_CS + 2], ax
    mov eax, [ebp + 12]
    mov [result + R_CS + 4], ax
    mov eax, [ebp + 8]
    mov [result + R_CS + 6], ax
    mov eax, [ebp + 4]
    mov [result + R_CS + 8], ax
    mov eax, [ebp + 0]
    mov [result + R_CS + 10], ax
    mov eax, [ebp + 48]
    mov [result + R_VECTOR], eax
    mov eax, [ebp + 52]
    mov [result + R_ERROR], eax
    mov esi, [current]
    cmp byte [esi + C_FPU], 0
    je .nofpu
    fnsave [result + R_FSAVE]
.nofpu:
    mov esi, DATA_MEM
    mov ecx, DATA_DWORDS
    xor eax, eax
.hash:
    rol eax, 5
    xor eax, [esi]
    add eax, 0x9E3779B9
    add esi, 4
    dec ecx
    jnz .hash
    mov [result + R_HASH], eax
    ; wipe the case's code again
    mov esi, [current]
    mov edi, [esi + C_EIP]
    add edi, CODE_MEM
    mov ecx, 8
    mov eax, 0xCCCCCCCC
    rep stosd
    mov esi, result
    mov ecx, RESULT_SIZE
    mov dx, 0xE9
    rep outsb
    mov esp, KSTACK_TOP
    add dword [current], CASE_SIZE
    dec dword [left]
    jmp next_case

align 16
corpus:  dd 0
left:    dd 0
current: dd 0
align 16
result:  times RESULT_SIZE db 0
align 8
idt:     times 0x31 dq 0
image_end:
