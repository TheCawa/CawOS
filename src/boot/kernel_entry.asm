[bits 32]
extern main
global _start
global bios_write_sector
global bios_read_sector
global bios_get_drive_size
global bios_disk_ok
global thunk_init
global fpu_init

section .text

_start:
    extern kernel_stack_top
    mov esp, kernel_stack_top
    extern __bss_start
    extern __bss_end
    mov edi, __bss_start
    mov ecx, __bss_end
    sub ecx, edi
    xor eax, eax
    rep stosb
    call main
    jmp $

thunk_init:
    push ebp
    mov ebp, esp
    mov al, [ebp + 8]
    mov [boot_drive], al
    pop ebp
    ret

bios_write_sector:
    push ebp
    mov ebp, esp
    mov byte [operation_type], 0x43
    jmp common_bios_io

bios_read_sector:
    push ebp
    mov ebp, esp
    mov byte [operation_type], 0x42
    jmp common_bios_io

bios_get_drive_size:
    push ebp
    mov ebp, esp
    mov byte [operation_type], 0x48
    jmp common_bios_io

fpu_init:
    mov eax, cr0
    and ax, 0xFFFB
    or ax, 0x2
    mov cr0, eax
    mov eax, cr4
    or ax, 0x600
    mov cr4, eax
    fninit
    ret
    
common_bios_io:
    sgdt [saved_gdtr]
    sidt [saved_idtr]
    in al, 0x21
    mov [saved_pic_master], al
    in al, 0xA1
    mov [saved_pic_slave], al
    pushad
    cld

    mov al, [operation_type]
    mov [0x9A10], al  

    mov eax, [ebp + 8]      ; LBA
    mov esi, [ebp + 12]     ; Buffer
    cmp byte [operation_type], 0x43
    jne .prepare_dap
    mov edi, 0x9D00 
    mov ecx, 512
    rep movsb

.prepare_dap:
    cmp byte [operation_type], 0x48
    je .prepare_size

    mov [dap_lba], eax
    mov dword [dap_lba + 4], 0
    mov word [dap_buffer_off], 0x0000
    mov word [dap_buffer_seg], 0x09D0
    mov esi, dap
    mov edi, 0x9B00   
    mov ecx, 16
    rep movsb
    jmp .dap_ready

.prepare_size:
    mov word [0x9B00], 0x1E
    mov dword [0x9B02], 0
    mov dword [0x9B06], 0
    mov dword [0x9B0A], 0
    mov dword [0x9B0E], 0
    mov dword [0x9B12], 0
    mov dword [0x9B16], 0
    mov dword [0x9B1A], 0

.dap_ready:
    mov esi, gdt_start2
    mov edi, 0x9C00
    mov ecx, gdt_end2 - gdt_start2
    rep movsb
    mov word [0x9A18], gdt_end2 - gdt_start2 - 1
    mov dword [0x9A1A], 0x9C00
    mov al, [boot_drive]
    mov [0x9A00], al 
    mov [0x9A04], esp 
    call .get_base
.get_base:
    pop ebx
    sub ebx, (.get_base - _start)
    lea esi, [ebx + rm_thunk_start - _start]
    mov edi, 0xA000    
    mov ecx, rm_thunk_end - rm_thunk_start
    rep movsb
    cli
    mov [0x9A04], esp
    lgdt [0x9A18]
    mov eax, cr0
    or al, 1
    mov cr0, eax
    db 0xEA
    dd 0x0000A000
    dw 0x18

[bits 16]

[bits 16]
rm_thunk_start:
    mov ax, 0x20
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x8000
    mov eax, cr0
    and al, 0xFE
    mov cr0, eax
    db 0xEA
    dw (rm_real_start - rm_thunk_start + 0xA000)
    dw 0x0000

rm_real_start:
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    mov sp, 0x8000
    mov bx, 0x7B08
    mov word [bx], 0x3FF
    mov dword [bx + 2], 0
    lidt [bx]
    mov al, 0x11        ; ICW1
    out 0x20, al
    out 0xA0, al
    mov al, 0x08        ; ICW2
    out 0x21, al
    mov al, 0x70        ; ICW2
    out 0xA1, al
    mov al, 0x04        ; ICW3
    out 0x21, al
    mov al, 0x02
    out 0xA1, al
    mov al, 0x01        ; ICW4
    out 0x21, al
    out 0xA1, al
    mov al, 0x00
    out 0x21, al
    out 0xA1, al
    sti
    mov al, [0x9A10]
    cmp al, 0x15
    je .do_mem_check
    mov dl, [0x9A00]
    test dl, dl
    jnz .drive_ok
    mov dl, 0x80
.drive_ok:
    cmp al, 0x48
    je .do_size
    mov byte [0x9A14], 0
    mov ah, al
    mov si, 0x9B00
    int 0x13
    cli
    jc .disk_error
    jmp .back_to_pm

.do_size:
    mov byte [0x9A14], 0
    mov ah, 0x48
    mov si, 0x9B00
    int 0x13
    jnc .back_to_pm
    mov dl, [0x9A00]
    test dl, dl
    jnz .chs_drive_ok
    mov dl, 0x80
.chs_drive_ok:
    mov ah, 0x08
    int 0x13
    jc .disk_error
    movzx eax, cl
    and eax, 0x3F           ; sectors per track
    movzx ebx, dh
    inc ebx                 ; heads
    movzx esi, ch
    movzx edi, cl
    shr edi, 6
    shl edi, 8
    add esi, edi
    inc esi                 ; cylinders
    imul eax, ebx
    imul eax, esi
    mov [0x9B10], eax
    mov dword [0x9B14], 0
    jmp .back_to_pm

.do_mem_check:
    xor ax, ax
    xor bx, bx
    xor cx, cx
    xor dx, dx
    mov ax, 0xE801
    int 0x15
    cli
    jc .disk_error
    
    test ax, ax
    jnz .use_axbx
    mov ax, cx
    mov bx, dx
.use_axbx:
    mov [0x9D00], ax
    mov [0x9D02], bx
    jmp .back_to_pm

.disk_error:
    mov byte [0x9A14], 1
    jmp .back_to_pm

.back_to_pm:
    cli
    mov bx, 0x7B00
    mov word [bx], gdt_end2 - gdt_start2 - 1
    mov dword [bx + 2], 0x9C00
    lgdt [bx]

    mov eax, cr0
    or al, 1
    mov cr0, eax
    db 0x66, 0xEA
    dd .apply_pm32   
    dw 0x08          

[bits 32]
.apply_pm32:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    mov esp, [0x9A04]
    jmp pm32_return
rm_thunk_end:

[bits 32]
pm32_return:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    mov al, [0x9A10]
    cmp al, 0x15
    je .process_mem
    cmp al, 0x48
    je .process_size
    cmp al, 0x42
    jne .done
    mov edi, [ebp + 12]
    mov esi, 0x9D00
    mov ecx, 512
    rep movsb
    jmp .done

.process_size:
    mov edi, [ebp + 8]
    mov byte [bios_disk_ok], 0
    cmp byte [0x9A14], 0
    jne .done
    mov eax, [0x9B10]
    test eax, eax
    jz .done
    mov [edi], eax
    mov byte [bios_disk_ok], 1
    jmp .done

.process_mem:
    movzx ebx, word [0x9D02]
    shl ebx, 6
    movzx eax, word [0x9D00]
    add eax, ebx
    add eax, 1024
    shr eax, 10
    mov [0x9D04], eax
    
.done:
    lgdt [saved_gdtr]
    lidt [saved_idtr]
    mov al, [saved_pic_slave]
    out 0xA1, al
    mov al, [saved_pic_master]
    out 0x21, al
    popad
    pop ebp
    ret


saved_gdtr: dw 0
            dd 0
saved_idtr: dw 0
            dd 0
saved_pic_master: db 0
saved_pic_slave:  db 0
align 16
gdt_start2:
    dq 0x0                        ; Null
    dq 0x00cf9a000000ffff         ; 0x08: 32-bit Code (Flat)
    dq 0x00cf92000000ffff         ; 0x10: 32-bit Data (Flat)
    dq 0x00009a000000ffff         ; 0x18: 16-bit Code (64KB limit)
    dq 0x000092000000ffff         ; 0x20: 16-bit Data (64KB limit)
gdt_end2:

boot_drive: db 0
bios_disk_ok: db 0
operation_type: db 0 ; 0x42 = Read, 0x43 = Write, 0x48 = Disk size

align 16
dap:
    db 0x10, 0
    dw 1
dap_buffer_off: dw 0
dap_buffer_seg: dw 0
dap_lba:         dq 0