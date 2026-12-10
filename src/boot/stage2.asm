[org 0x8000]
[bits 16]

%define BOUNCE_SEG    0x6000
%define CHUNK_SECTORS 127
%define LOAD_DEST     0x100000

    mov ax, cs
    mov ds, ax
    mov es, ax
    sti
    mov si, msg_loading
    call print16
    call check_recovery
    call enable_a20
    call get_memory_map
    call init_vbe
    call load_kernel
    call switch_to_pm
    jmp $

check_recovery:
    push es
    xor ax, ax
    mov es, ax
    mov si, msg_recovery_prompt
    call print16
    mov eax, [es:0x046C]
    add eax, 9
    mov edx, eax

.loop:
    mov ah, 01h
    int 16h
    jz .no_key
    mov ah, 00h
    int 16h
    cmp ah, 0x53
    je .pressed

.no_key:
    mov eax, [es:0x046C]
    cmp eax, edx
    jl .loop
    mov byte [is_recovery], 0
    jmp .done

.pressed:
    mov si, msg_recovery_mode
    call print16
    mov byte [is_recovery], 1

.done:
    pop es
    ret

enable_a20:
    in al, 0x92
    or al, 2
    out 0x92, al
    ret

get_memory_map:
    push es
    mov ax, 0x7000
    mov es, ax
    xor di, di
    xor ebx, ebx
    xor bp, bp
    mov edx, 0x534D4150
.gm_loop:
    mov eax, 0xE820
    mov ecx, 24
    int 0x15
    jc .gm_done
    cmp eax, 0x534D4150
    jne .gm_done
    add di, 24
    inc bp
    cmp bp, 32
    jae .gm_done
    test ebx, ebx
    jnz .gm_loop
.gm_done:
    mov [es:0x0FC0], bp
    pop es
    ret

init_vbe:
    pusha
    mov byte [vbe_fail_code], 0
    push es
    mov ax, 0x9000
    mov es, ax
    xor di, di
    mov ax, 0x4F00
    int 0x10
    pop es
    cmp ax, 0x004F
    je .have_vbe
    mov byte [vbe_fail_code], 0x10
    jmp .fallback_text

.have_vbe:
    mov si, vbe_priority_list

.check_mode:
    lodsw
    test ax, ax
    jz .fallback_text
    mov [.current_mode], ax
    push es
    mov ax, 0x9000
    mov es, ax
    xor di, di
    mov ax, 0x4F01
    mov cx, [.current_mode]
    int 0x10
    pop es
    cmp ax, 0x004F
    jne .fail_info
    push es
    mov ax, 0x9000
    mov es, ax
    mov bx, [es:0x00]
    movzx edx, byte [es:0x19]
    pop es
    test bx, 0x0001
    jz .fail_attr
    test bx, 0x0080
    jz .fail_attr
    cmp edx, 16
    jl .fail_bpp
    mov ax, 0x4F02
    mov bx, [.current_mode]
    or bx, 0x4000
    int 0x10
    cmp ax, 0x004F
    jne .fail_set
    push es
    mov ax, 0x9000
    mov es, ax
    mov eax, [es:0x28]
    mov [vbe_fb], eax
    movzx eax, word [es:0x10]
    mov [vbe_pitch], eax
    movzx eax, word [es:0x12]
    mov [vbe_width], eax
    movzx eax, word [es:0x14]
    mov [vbe_height], eax
    movzx eax, byte [es:0x19]
    mov [vbe_bpp], eax
    pop es
    popa
    ret

.fail_info:
    mov byte [vbe_fail_code], 0x01
    jmp .check_mode
.fail_attr:
    mov byte [vbe_fail_code], 0x02
    jmp .check_mode
.fail_bpp:
    mov byte [vbe_fail_code], 0x03
    jmp .check_mode
.fail_set:
    mov byte [vbe_fail_code], 0x04
    jmp .check_mode

.fallback_text:
    popa
    mov byte [vbe_fb], 0
    mov si, msg_vbe_fallback
    call print16
    mov al, [vbe_fail_code]
    call print_hex8
    mov si, msg_crlf
    call print16
    ret

.current_mode: dw 0
vbe_priority_list:
    dw 0x118, 0x119, 0x11A
    dw 0x115, 0x116, 0x114
    dw 0x112, 0x111, 0x110
    dw 0

load_kernel:
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov byte [dap], 0x10
    mov byte [dap+1], 0
    mov word [dap+4], 0x0000
    mov word [dap+6], BOUNCE_SEG

    cmp byte [is_recovery], 1
    je .rec
    mov dword [cur_lba], KERNEL_LBA
    mov dword [remain], KERNEL_SECTORS
    jmp .setup
.rec:
    mov dword [cur_lba], RECOVERY_LBA
    mov dword [remain], RECOVERY_SECTORS

.setup:
    mov dword [dest_phys], LOAD_DEST
    mov dword [gdt87_src], 0x0000FFFF
    mov dword [gdt87_src+4], (0x93 << 8) | ((BOUNCE_SEG * 16 >> 16) & 0xFF)

.loop:
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov eax, [remain]
    or eax, eax
    jz .done
    cmp eax, CHUNK_SECTORS
    jbe .cnt
    mov eax, CHUNK_SECTORS
.cnt:
    mov [chunk_sectors], eax
    mov word [dap+2], ax
    mov eax, [cur_lba]
    mov [dap+8], eax

    mov byte [retry_count], 3
.try:
    mov ah, 0x42
    mov dl, [0x0600]
    mov si, dap
    int 0x13
    jnc .move
    mov [disk_err_code], ah
    dec byte [retry_count]
    jz .err_disk
    push cx
    mov ah, 0x00
    mov dl, [0x0600]
    int 0x13
    pop cx
    xor ax, ax
    mov ds, ax
    jmp .try

.move:
    mov eax, [dest_phys]
    mov word [gdt87_dst], 0xFFFF
    mov [gdt87_dst+2], ax
    shr eax, 16
    mov byte [gdt87_dst+4], al
    mov byte [gdt87_dst+7], ah
    mov byte [gdt87_dst+5], 0x93
    mov byte [gdt87_dst+6], 0x00
    mov eax, [chunk_sectors]
    shl eax, 8
    mov cx, ax
    push ds
    pop es
    mov ax, 0x8700
    mov si, gdt87
    int 0x15
    mov [disk_err_code], ah
    jc .err_move
    test ah, ah
    jnz .err_move
    mov eax, [chunk_sectors]
    mov ebx, eax
    shl ebx, 9
    add [dest_phys], ebx
    add [cur_lba], eax
    sub [remain], eax
    jmp .loop

.done:
    ret

.err_disk:
    mov si, msg_disk_err
    jmp .report
.err_move:
    mov si, msg_move_err
.report:
    push si
    mov ax, 0x0003
    int 0x10
    xor ax, ax
    mov ds, ax
    pop si
    call print16
    mov si, msg_code
    call print16
    mov al, [disk_err_code]
    call print_hex8
    mov si, msg_at_lba
    call print16
    mov eax, [dap+8]
    call print_hex32
    mov si, msg_crlf
    call print16
    cli
.halt:
    hlt
    jmp .halt

switch_to_pm:
    cli
    lgdt [gdt_desc]
    mov eax, cr0
    or al, 1
    mov cr0, eax
    jmp 0x08:pm32

[bits 32]
pm32:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    mov esp, 0x200000
    mov eax, [vbe_fb]
    mov [0x0520], eax
    mov eax, [vbe_pitch]
    mov [0x0524], eax
    mov eax, [vbe_width]
    mov [0x0528], eax
    mov eax, [vbe_height]
    mov [0x052C], eax
    mov eax, [vbe_bpp]
    mov [0x0530], eax
    call 0x100000
    jmp $

[bits 16]
print16:
    pusha
    mov ah, 0x0E
.l: lodsb
    test al, al
    jz .d
    int 0x10
    jmp .l
.d: popa
    ret

print_nib:
    push bx
    mov bx, hex_digits
    xlatb
    mov bx, 0x0007
    mov ah, 0x0E
    int 0x10
    pop bx
    ret

print_hex8:
    push ax
    shr al, 4
    call print_nib
    pop ax
    and al, 0x0F
    jmp print_nib

print_hex16:
    push ax
    mov al, ah
    call print_hex8
    pop ax
    jmp print_hex8

print_hex32:
    push eax
    shr eax, 16
    call print_hex16
    pop eax
    jmp print_hex16

align 4
gdt_start:
    dq 0

gdt_code:
    dw 0xFFFF
    dw 0x0000
    db 0x00
    db 0x9A
    db 0xCF
    db 0x00

gdt_data:
    dw 0xFFFF
    dw 0x0000
    db 0x00
    db 0x92
    db 0xCF
    db 0x00

gdt_end:

gdt_desc:
    dw gdt_end - gdt_start - 1
    dd gdt_start

gdt87:      times 16 db 0
gdt87_src:  times 8  db 0
gdt87_dst:  times 8  db 0
            times 16 db 0

dap: times 16 db 0
vbe_fb:     dd 0
vbe_pitch:  dd 0
vbe_width:  dd 0
vbe_height: dd 0
vbe_bpp:    dd 0

cur_lba:      dd 0
remain:       dd 0
dest_phys:    dd 0
chunk_sectors: dd 0

KERNEL_LBA equ 5

%ifndef KERNEL_SECTORS
KERNEL_SECTORS equ 384
%endif

%ifndef RECOVERY_LBA
RECOVERY_LBA equ 389
%endif

%ifndef RECOVERY_SECTORS
RECOVERY_SECTORS equ 256
%endif

is_recovery   db 0
disk_err_code db 0
retry_count   db 0
vbe_fail_code db 0

msg_loading         db "Loading CawOS...", 0x0D, 0x0A, 0
msg_recovery_prompt db "Press DEL to enter Recovery Mode...", 0x0D, 0x0A, 0
msg_recovery_mode   db "Loading Recovery Kernel...", 0x0D, 0x0A, 0
msg_vbe_fallback    db "VBE fallback to text, reason=0x", 0
msg_disk_err        db "Disk Error!", 0
msg_move_err        db "Move Error!", 0
msg_code            db " code=0x", 0
msg_at_lba          db " at LBA 0x", 0
msg_crlf            db 0x0D, 0x0A, 0
hex_digits          db "0123456789ABCDEF"

%if ($-$$) > 2048
    %error "stage2 overflow: exceeds 4 sectors (2048 bytes)"
%endif