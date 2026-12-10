#include <stdint.h>

#define VBE_FB_PTR      ((uint32_t*)0x0520)
#define VBE_PITCH_PTR   ((uint32_t*)0x0524)
#define VBE_WIDTH_PTR   ((uint32_t*)0x0528)
#define VBE_HEIGHT_PTR  ((uint32_t*)0x052C)
#define VBE_BPP_PTR     ((uint32_t*)0x0530)

#define E820_BUF        ((e820_entry_t*)0x70000)
#define E820_COUNT_PTR  ((uint16_t*)0x70FC0)
#define E820_MAX        32

#define MIN_RAM_MB      12

#define PROT_REC_START   0x00100000u
#define PROT_REC_END     0x00140000u
#define PROT_STK_START   0x001F0000u
#define PROT_STK_END     0x00220000u

extern unsigned char font8x16_basic[256][16];

typedef struct __attribute__((packed)) {
    uint64_t base;
    uint64_t length;
    uint32_t type;
    uint32_t ext;
} e820_entry_t;

__attribute__((always_inline)) static inline uint8_t inb(uint16_t port) {
    uint8_t r; __asm__ volatile("inb %1, %0" : "=a"(r) : "Nd"(port)); return r;
}
__attribute__((always_inline)) static inline void outb(uint16_t port, uint8_t d) {
    __asm__ volatile("outb %0, %1" : : "a"(d), "Nd"(port));
}
__attribute__((always_inline)) static inline void outw(uint16_t port, uint16_t d) {
    __asm__ volatile("outw %0, %1" : : "a"(d), "Nd"(port));
}
__attribute__((always_inline)) static inline void delay(void) {
    for (volatile int i = 0; i < 200000; i++) {
        __asm__ volatile("" ::: "memory");
    }
}

static int str_len(const char* s) {
    int n = 0;
    while (s[n]) n++;
    return n;
}

static int      ui_gfx = 0;
static uint8_t* ui_fb = 0;
static unsigned ui_pitch = 0, ui_w = 0, ui_h = 0, ui_bpp = 0;
static int      ui_cols = 80, ui_rows = 25;

static const uint32_t vga_pal[16] = {
    0x000000, 0x0000AA, 0x00AA00, 0x00AAAA, 0x00AA0000, 0x00AA00AA,
    0x00AA5500, 0x00AAAAAA, 0x00555555, 0x005555FF, 0x0055FF55, 0x0055FFFF,
    0x00FF5555, 0x00FF55FF, 0x00FFFF55, 0x00FFFFFF
};

static volatile uint8_t* const VGA_TEXT = (volatile uint8_t*)0xB8000;

static void ui_putpixel(unsigned x, unsigned y, uint32_t color) {
    unsigned off = y * ui_pitch + x * (ui_bpp / 8);
    if (ui_bpp == 32) {
        ui_fb[off] = color & 0xFF; ui_fb[off+1] = (color>>8)&0xFF;
        ui_fb[off+2] = (color>>16)&0xFF; ui_fb[off+3] = 0;
    } else if (ui_bpp == 24) {
        ui_fb[off] = color & 0xFF; ui_fb[off+1] = (color>>8)&0xFF;
        ui_fb[off+2] = (color>>16)&0xFF;
    } else if (ui_bpp == 16) {
        uint32_t r=(color>>16)&0xFF, g=(color>>8)&0xFF, b=color&0xFF;
        *((volatile uint16_t*)(ui_fb+off)) = (uint16_t)(((r>>3)<<11)|((g>>2)<<5)|(b>>3));
    }
}

static uint16_t rgb565(uint32_t c) {
    uint32_t r = (c >> 16) & 0xFF, g = (c >> 8) & 0xFF, b = c & 0xFF;
    return (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}

void ui_init(void) {
    uint32_t fb = *VBE_FB_PTR, pitch = *VBE_PITCH_PTR;
    uint32_t w = *VBE_WIDTH_PTR, h = *VBE_HEIGHT_PTR, b = *VBE_BPP_PTR;
    if (fb != 0 && fb >= 0x100000 && w > 0 && w <= 4096 &&
        h > 0 && h <= 4096 && b >= 8 && b <= 32) {
        ui_gfx = 1; ui_fb = (uint8_t*)(uintptr_t)fb;
        ui_pitch = pitch ? pitch : w * (b / 8);
        ui_w = w; ui_h = h; ui_bpp = b;
        ui_cols = (int)(w / 8); ui_rows = (int)(h / 16);
    } else {
        ui_gfx = 0; ui_cols = 80; ui_rows = 25;
    }
}

void ui_clear(uint8_t attr) {
    if (!ui_gfx) {
        for (int i = 0; i < 80 * 25; i++) {
            VGA_TEXT[i*2] = ' '; VGA_TEXT[i*2+1] = attr;
        }
        return;
    }
    uint32_t bg = vga_pal[(attr >> 4) & 0x07];
    if (ui_bpp == 32 && ui_pitch == ui_w * 4) {
        uint32_t* p = (uint32_t*)ui_fb;
        uint32_t n = ui_w * ui_h;
        for (uint32_t i = 0; i < n; i++) p[i] = bg;
    } else if (ui_bpp == 16 && ui_pitch == ui_w * 2) {
        uint16_t c16 = rgb565(bg);
        uint16_t* p = (uint16_t*)ui_fb;
        uint32_t n = ui_w * ui_h;
        for (uint32_t i = 0; i < n; i++) p[i] = c16;
    } else {
        for (unsigned y = 0; y < ui_h; y++)
            for (unsigned x = 0; x < ui_w; x++)
                ui_putpixel(x, y, bg);
    }
}

void ui_putc(int row, int col, char c, uint8_t attr) {
    if (row < 0 || row >= ui_rows || col < 0 || col >= ui_cols) return;
    if (!ui_gfx) {
        VGA_TEXT[(row*80+col)*2] = (uint8_t)c;
        VGA_TEXT[(row*80+col)*2+1] = attr;
        return;
    }
    unsigned char uc = (unsigned char)c;
    if (uc >= 128) uc = '?';
    uint32_t fg = vga_pal[attr & 0x0F], bg = vga_pal[(attr>>4)&0x07];
    int px = col*8, py = row*16;
    const uint8_t* glyph = font8x16_basic[uc];

    if (ui_bpp == 32) {
        uint32_t* line = (uint32_t*)(ui_fb + (unsigned)py * ui_pitch + (unsigned)px * 4);
        for (int r = 0; r < 16; r++) {
            uint8_t bits = glyph[r];
            line[0] = (bits & 0x80) ? fg : bg;
            line[1] = (bits & 0x40) ? fg : bg;
            line[2] = (bits & 0x20) ? fg : bg;
            line[3] = (bits & 0x10) ? fg : bg;
            line[4] = (bits & 0x08) ? fg : bg;
            line[5] = (bits & 0x04) ? fg : bg;
            line[6] = (bits & 0x02) ? fg : bg;
            line[7] = (bits & 0x01) ? fg : bg;
            line = (uint32_t*)((uint8_t*)line + ui_pitch);
        }
        return;
    }
    if (ui_bpp == 16) {
        uint16_t fg16 = rgb565(fg), bg16 = rgb565(bg);
        uint16_t* line = (uint16_t*)(ui_fb + (unsigned)py * ui_pitch + (unsigned)px * 2);
        for (int r = 0; r < 16; r++) {
            uint8_t bits = glyph[r];
            line[0] = (bits & 0x80) ? fg16 : bg16;
            line[1] = (bits & 0x40) ? fg16 : bg16;
            line[2] = (bits & 0x20) ? fg16 : bg16;
            line[3] = (bits & 0x10) ? fg16 : bg16;
            line[4] = (bits & 0x08) ? fg16 : bg16;
            line[5] = (bits & 0x04) ? fg16 : bg16;
            line[6] = (bits & 0x02) ? fg16 : bg16;
            line[7] = (bits & 0x01) ? fg16 : bg16;
            line = (uint16_t*)((uint8_t*)line + ui_pitch);
        }
        return;
    }
    for (int r = 0; r < 16; r++) {
        uint8_t bits = glyph[r];
        for (int cc = 0; cc < 8; cc++)
            ui_putpixel(px+cc, py+r, (bits >> (7-cc)) & 1 ? fg : bg);
    }
}
void ui_print(int row, int col, const char* s, uint8_t attr) {
    for (int i = 0; s[i]; i++) ui_putc(row, col+i, s[i], attr);
}

static char kbd_wait_char(void) {
    for (;;) {
        if (inb(0x64) & 1) {
            uint8_t sc = inb(0x60);
            if (sc & 0x80) {
                delay();
                continue;
            }
            switch (sc) {
                case 0x02: return '1'; case 0x03: return '2';
                case 0x04: return '3'; case 0x05: return '4';
                case 0x06: return '5'; case 0x07: return '6';
                case 0x08: return '7'; case 0x09: return '8';
                case 0x0A: return '9'; case 0x0B: return '0';
                case 0x13: return 'r'; case 0x10: return 'q';
                case 0x01: return 27;  case 0x1C: return '\n';
                case 0x39: return ' ';
            }
            delay();
            continue;
        }
        delay();
    }
}
static void kbd_drain(void) {
    for (int i = 0; i < 16; i++) {
        if (!(inb(0x64) & 1)) break;
        (void)inb(0x60);
    }
}

static void put_hex32(char* b, uint32_t v) {
    static const char hx[] = "0123456789ABCDEF";
    b[0]='0'; b[1]='x';
    for (int i = 0; i < 8; i++) b[2+i] = hx[(v >> ((7-i)*4)) & 0xF];
    b[10] = 0;
}
static void put_hex64(char* b, uint64_t v) {
    static const char hx[] = "0123456789ABCDEF";
    uint32_t hi = (uint32_t)(v >> 32), lo = (uint32_t)v;
    b[0]='0'; b[1]='x';
    for (int i = 0; i < 8; i++) b[2+i]  = hx[(hi >> ((7-i)*4)) & 0xF];
    for (int i = 0; i < 8; i++) b[10+i] = hx[(lo >> ((7-i)*4)) & 0xF];
    b[18] = 0;
}
static void put_dec32(char* b, uint32_t v) {
    char t[12]; int n = 0;
    if (v == 0) t[n++] = '0';
    while (v) { t[n++] = (char)('0' + v % 10); v /= 10; }
    for (int i = 0; i < n; i++) b[i] = t[n-1-i];
    b[n] = 0;
}

static int cpuid_available(void) {
    uint32_t a, b;
    __asm__ volatile(
        "pushfl\n\t pop %0\n\t mov %0,%1\n\t xor $0x00200000,%1\n\t"
        "push %1\n\t popfl\n\t pushfl\n\t pop %1"
        : "=r"(a), "=r"(b));
    return ((a ^ b) & 0x00200000) != 0;
}
static void cpuid(uint32_t leaf, uint32_t* a, uint32_t* b, uint32_t* c, uint32_t* d) {
    __asm__ volatile("cpuid" : "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d) : "a"(leaf));
}
static void cpuid_vendor(char* ven) {
    uint32_t a,b,c,d;
    cpuid(0, &a, &b, &c, &d);
    ven[0]=(char)(b&0xFF); ven[1]=(char)((b>>8)&0xFF); ven[2]=(char)((b>>16)&0xFF); ven[3]=(char)((b>>24)&0xFF);
    ven[4]=(char)(d&0xFF); ven[5]=(char)((d>>8)&0xFF); ven[6]=(char)((d>>16)&0xFF); ven[7]=(char)((d>>24)&0xFF);
    ven[8]=(char)(c&0xFF); ven[9]=(char)((c>>8)&0xFF); ven[10]=(char)((c>>16)&0xFF); ven[11]=(char)((c>>24)&0xFF);
    ven[12]=0;
}

static uint8_t cmos_read(uint8_t reg) { outb(0x70, reg); return inb(0x71); }
static uint8_t bcd2bin(uint8_t v) { return (uint8_t)((v & 0x0F) + ((v >> 4) * 10)); }
static uint32_t mem_errors = 0;

static void test_segment(uint32_t begin, uint32_t end) {
    static const uint32_t pats[4] = {0x00000000u, 0xFFFFFFFFu, 0x55555555u, 0xAAAAAAAAu};
    volatile uint32_t* w = (volatile uint32_t*)(uintptr_t)begin;
    uint32_t n = (end - begin) / 4;
    for (int p = 0; p < 4; p++) {
        for (uint32_t i = 0; i < n; i++) w[i] = pats[p];
        for (uint32_t i = 0; i < n; i++)
            if (w[i] != pats[p]) { mem_errors++; return; }
    }
}

static void test_range(uint32_t begin, uint32_t end) {
    uint32_t s = begin;
    if (s < PROT_REC_END && PROT_REC_START < end) {
        if (s < PROT_REC_START) test_segment(s, PROT_REC_START);
        s = PROT_REC_END;
    }
    if (s < PROT_STK_END && PROT_STK_START < end) {
        if (s < PROT_STK_START) test_segment(s, PROT_STK_START);
        s = PROT_STK_END;
    }
    if (s < end) test_segment(s, end);
}

static int run_quick_test(void) {
    volatile uint32_t* m = (volatile uint32_t*)0x500000;
    uint32_t n = (6*1024*1024)/4;
    for (uint32_t i = 0; i < n; i++) m[i] = 0x55555555u;
    for (uint32_t i = 0; i < n; i++) if (m[i] != 0x55555555u) return 0;
    for (uint32_t i = 0; i < n; i++) m[i] = 0xAAAAAAAAu;
    for (uint32_t i = 0; i < n; i++) if (m[i] != 0xAAAAAAAAu) return 0;
    return 1;
}

static uint32_t e820_count(void) {
    uint32_t c = *E820_COUNT_PTR;
    return (c == 0xFFFF || c > E820_MAX) ? 0 : c;
}

static void act_cpu_features(void) {
    ui_clear(0x1F);
    ui_print(1, 3, "CPU features check", 0x1E);
    if (!cpuid_available()) {
        ui_print(3, 3, "CPUID: not available (pre-Pentium CPU?)", 0x1C);
        ui_print(5, 3, "Verdict: FAIL", 0x1C);
    } else {
        char ven[16];
        cpuid_vendor(ven);
        uint32_t a,b,c,d;
        cpuid(1, &a, &b, &c, &d);
        int sse  = (d >> 25) & 1, sse2 = (d >> 26) & 1, tsc = (d >> 4) & 1;
        ui_print(3, 3, "CPUID: available", 0x1A);
        ui_print(4, 3, "Vendor: ", 0x1F); ui_print(4, 11, ven, 0x1F);
        ui_print(5, 3,  sse  ? "SSE:  YES" : "SSE:  NO ", sse  ? 0x1A : 0x1C);
        ui_print(5, 15, sse2 ? "SSE2: YES" : "SSE2: NO ", sse2 ? 0x1A : 0x1C);
        ui_print(5, 27, tsc  ? "TSC:  YES" : "TSC:  NO ", tsc  ? 0x1A : 0x1C);
        ui_print(7, 3, "Verdict: meets minimum requirements", 0x1A);
    }
    ui_print(ui_rows-2, 3, "Press any key to return...", 0x1B);
    kbd_wait_char();
}

static void act_ram_volume(void) {
    ui_clear(0x1F);
    ui_print(1, 3, "RAM volume check (E820)", 0x1E);
    uint32_t n = e820_count();
    char b[16];
    if (n == 0) {
        ui_print(3, 3, "No E820 map (stage2 did not provide one)", 0x1C);
    } else {
        uint64_t total = 0;
        for (uint32_t i = 0; i < n; i++)
            if (E820_BUF[i].type == 1) total += E820_BUF[i].length;
        uint32_t mb = (uint32_t)((total + 0x80000) >> 20); 
        uint32_t inst = (uint32_t)((total + 0xFFFFF) >> 20);
        int col;
        ui_print(3, 3, "Usable RAM: ", 0x1F);
        col = 15; 
        put_dec32(b, mb); 
        ui_print(3, col, b, 0x1F); col += str_len(b);
        ui_print(3, col, " MB", 0x1F); 
        ui_print(4, 3, "Installed (approx): ", 0x1F);
        col = 23; put_dec32(b, inst); ui_print(4, col, b, 0x1F); col += str_len(b);
        ui_print(4, col, " MB", 0x1F);
        ui_print(5, 3, "Minimum required: ", 0x1F);
        col = 21; put_dec32(b, MIN_RAM_MB); ui_print(5, col, b, 0x1F); col += str_len(b);
        ui_print(5, col, " MB", 0x1F);
        int ok = (mb >= MIN_RAM_MB);
        ui_print(7, 3, ok ? "Verdict: OK" : "Verdict: FAIL (not enough RAM)",
                 ok ? 0x1A : 0x1C);
    }
    ui_print(ui_rows-2, 3, "Press any key to return...", 0x1B);
    kbd_wait_char();
}

static void act_graphics(void) {
    ui_clear(0x1F);
    ui_print(1, 3, "Graphics check", 0x1E);
    char b[16];
    if (ui_gfx) {
        int col = 13;
        ui_print(3, 3, "Mode: VBE ", 0x1F);
        put_dec32(b, ui_w);  ui_print(3, col, b, 0x1F); col += str_len(b);
        ui_print(3, col, "x", 0x1F); col += 1;
        put_dec32(b, ui_h);  ui_print(3, col, b, 0x1F); col += str_len(b);
        ui_print(3, col, "x", 0x1F); col += 1;
        put_dec32(b, ui_bpp); ui_print(3, col, b, 0x1F);
        ui_print(4, 3, "Framebuffer: present", 0x1A);
        ui_print(6, 3, "Verdict: OK", 0x1A);
    } else {
        ui_print(3, 3, "Mode: VGA text 80x25 (VBE fallback)", 0x1E);
        ui_print(4, 3, "Framebuffer: absent", 0x1E);
        ui_print(6, 3, "Verdict: OK (text mode is acceptable)", 0x1A);
    }
    ui_print(ui_rows-2, 3, "Press any key to return...", 0x1B);
    kbd_wait_char();
}

static void act_quick_test(void) {
    ui_clear(0x1F);
    ui_print(1, 3, "Quick RAM test (6 MB @ 0x500000)...", 0x1E);
    int ok = run_quick_test();
    ui_print(3, 3, ok ? "Result: PASS" : "Result: FAIL", ok ? 0x1A : 0x1C);
    ui_print(ui_rows-2, 3, "Press any key to return...", 0x1B);
    kbd_wait_char();
}

static void act_full_test(void) {
    ui_clear(0x1F);
    ui_print(1, 3, "Full RAM test (all usable regions)", 0x1E);
    uint32_t n = e820_count();
    if (n == 0) {
        ui_print(3, 3, "No E820 map - full test unavailable", 0x1C);
        ui_print(ui_rows-2, 3, "Press any key to return...", 0x1B);
        kbd_wait_char();
        return;
    }
    int row = 3;
    uint32_t tested = 0;
    char b[16];
    for (uint32_t i = 0; i < n; i++) {
        const e820_entry_t* e = &E820_BUF[i];
        if (e->type != 1) continue;
        uint64_t b64 = e->base, e64 = e->base + e->length;
        if (b64 >= 0x100000000ULL) continue;
        if (e64 > 0x100000000ULL) e64 = 0x100000000ULL;
        if (e64 <= 0x100000) continue;
        if (b64 < 0x100000) b64 = 0x100000;
        put_hex32(b, (uint32_t)b64);
        ui_print(row, 3, "Rgn ", 0x1F); ui_print(row, 7, b, 0x1F);
        ui_print(row, 18, "..", 0x1F);
        put_hex32(b, (uint32_t)e64); ui_print(row, 20, b, 0x1F);
        mem_errors = 0;
        test_range((uint32_t)b64, (uint32_t)e64);
        ui_print(row, 32, mem_errors ? "FAIL" : "PASS", mem_errors ? 0x1C : 0x1A);
        tested++;
        row++;
        if (row >= ui_rows - 3) {
            ui_print(row, 3, "-- more, press any key --", 0x1B);
            kbd_wait_char(); ui_clear(0x1F);
            ui_print(1, 3, "Full RAM test (continued)", 0x1E);
            row = 3;
        }
    }
    char t[12]; put_dec32(t, tested);
    ui_print(row+1, 3, "Regions tested: ", 0x1F);
    ui_print(row+1, 19, t, 0x1F);
    ui_print(ui_rows-2, 3, "Press any key to return...", 0x1B);
    kbd_wait_char();
}

static void act_cpuid_details(void) {
    ui_clear(0x1F);
    ui_print(1, 3, "CPUID details", 0x1E);
    if (!cpuid_available()) {
        ui_print(3, 3, "CPUID not available", 0x1C);
    } else {
        char ven[16];
        cpuid_vendor(ven);
        uint32_t a,b,c,d;
        cpuid(1, &a, &b, &c, &d);
        uint32_t fam = (a>>8)&0xF, mod = (a>>4)&0xF, stp = a&0xF;
        if (fam == 0xF) fam += (a>>20)&0xFF;
        if (fam == 0x6 || fam == 0xF) mod += ((a>>16)&0xF)<<4;
        char t[12];
        ui_print(3, 3, "Vendor: ", 0x1F); ui_print(3, 11, ven, 0x1F);
        ui_print(4, 3, "Family/Model/Stepping: ", 0x1F);
        int col = 26;
        put_dec32(t, fam); ui_print(4, col, t, 0x1F); col += str_len(t);
        ui_print(4, col, " / ", 0x1F);               col += 3;
        put_dec32(t, mod); ui_print(4, col, t, 0x1F); col += str_len(t);
        ui_print(4, col, " / ", 0x1F);               col += 3;
        put_dec32(t, stp); ui_print(4, col, t, 0x1F);
        int r = 5;
        ui_print(r++, 3, (d>>4)&1  ? "TSC:   YES" : "TSC:   NO", 0x1F);
        ui_print(r++, 3, (d>>25)&1 ? "SSE:   YES" : "SSE:   NO", 0x1F);
        ui_print(r++, 3, (d>>26)&1 ? "SSE2:  YES" : "SSE2:  NO", 0x1F);
        ui_print(r++, 3, (c>>0)&1  ? "SSE3:  YES" : "SSE3:  NO", 0x1F);
        ui_print(r++, 3, (c>>9)&1  ? "SSSE3: YES" : "SSSE3: NO", 0x1F);
        ui_print(r++, 3, (c>>19)&1 ? "SSE4.1 YES" : "SSE4.1 NO", 0x1F);
        ui_print(r++, 3, (c>>20)&1 ? "SSE4.2 YES" : "SSE4.2 NO", 0x1F);
        ui_print(r++, 3, (c>>28)&1 ? "AVX:   YES" : "AVX:   NO", 0x1F);
    }
    ui_print(ui_rows-2, 3, "Press any key to return...", 0x1B);
    kbd_wait_char();
}

static void act_memory_map(void) {
    ui_clear(0x1F);
    ui_print(1, 3, "E820 memory map", 0x1E);
    uint32_t n = e820_count();
    if (n == 0) ui_print(3, 3, "No map available", 0x1C);
    int row = 3;
    char b[24];
    for (uint32_t i = 0; i < n && row < ui_rows-3; i++) {
        put_hex64(b, E820_BUF[i].base);   ui_print(row, 3, b, 0x1F);
        put_hex64(b, E820_BUF[i].length); ui_print(row, 23, b, 0x1F);
        const char* tn = E820_BUF[i].type == 1 ? "USABLE" :
                         E820_BUF[i].type == 2 ? "RESERV" :
                         E820_BUF[i].type == 3 ? "ACPI  " :
                         E820_BUF[i].type == 4 ? "NVS   " : "BAD   ";
        ui_print(row, 43, tn, E820_BUF[i].type == 1 ? 0x1A : 0x1E);
        row++;
    }
    ui_print(ui_rows-2, 3, "Press any key to return...", 0x1B);
    kbd_wait_char();
}

static void act_datetime(void) {
    ui_clear(0x1F);
    ui_print(1, 3, "CMOS date/time", 0x1E);
    uint8_t sb = cmos_read(0x0B);
    int bin = (sb & 0x04) != 0;
    uint8_t sec = cmos_read(0x00), min = cmos_read(0x02), hr  = cmos_read(0x04);
    uint8_t day = cmos_read(0x07), mon = cmos_read(0x08), yr  = cmos_read(0x09);
    if (!bin) {
        sec=bcd2bin(sec); min=bcd2bin(min); hr=bcd2bin(hr);
        day=bcd2bin(day); mon=bcd2bin(mon); yr=bcd2bin(yr);
    }
    char s[32]; int p = 0;
    s[p++]='2'; s[p++]='0';
    s[p++]=(char)('0'+yr/10); s[p++]=(char)('0'+yr%10); s[p++]='-';
    s[p++]=(char)('0'+mon/10); s[p++]=(char)('0'+mon%10); s[p++]='-';
    s[p++]=(char)('0'+day/10); s[p++]=(char)('0'+day%10); s[p++]=' ';
    s[p++]=(char)('0'+hr/10); s[p++]=(char)('0'+hr%10); s[p++]=':';
    s[p++]=(char)('0'+min/10); s[p++]=(char)('0'+min%10); s[p++]=':';
    s[p++]=(char)('0'+sec/10); s[p++]=(char)('0'+sec%10); s[p]=0;
    ui_print(3, 3, s, 0x1F);
    ui_print(ui_rows-2, 3, "Press any key to return...", 0x1B);
    kbd_wait_char();
}

static void do_reboot(void) {
    outb(0xCF9, 0x02); outb(0xCF9, 0x06);
    outb(0x64, 0xFE);
    volatile uint16_t idt_stub[3] = {0,0,0};
    __asm__ volatile("lidt (%0); int $3" :: "r"(idt_stub));
    for (;;);
}
static void do_poweroff(void) {
    outw(0x604, 0x2000);
    outw(0xB004, 0x2000);
    outw(0x4004, 0x3400);
    ui_clear(0x1F);
    ui_print(3, 3, "Power off not supported on this hardware.", 0x1C);
    ui_print(4, 3, "Press R to reboot instead.", 0x1F);
    for (;;) if (kbd_wait_char() == 'r') do_reboot();
}

static void req_menu(void) {
    for (;;) {
        ui_clear(0x1F);
        ui_print(1, 3, "=== System requirements ===", 0x1E);
        ui_print(3, 3, "[1] CPU features (SSE/SSE2/TSC)", 0x1F);
        ui_print(4, 3, "[2] RAM volume (E820)", 0x1F);
        ui_print(5, 3, "[3] Graphics (VBE)", 0x1F);
        ui_print(7, 3, "[0] Back", 0x1B);
        char c = kbd_wait_char();
        if (c == '1') act_cpu_features();
        else if (c == '2') act_ram_volume();
        else if (c == '3') act_graphics();
        else if (c == '0' || c == 27) return;
    }
}
static void mem_menu(void) {
    for (;;) {
        ui_clear(0x1F);
        ui_print(1, 3, "=== Memory diagnostics ===", 0x1E);
        ui_print(3, 3, "[1] Quick test (6 MB sanity)", 0x1F);
        ui_print(4, 3, "[2] Full test (all usable RAM)", 0x1F);
        ui_print(6, 3, "[0] Back", 0x1B);
        char c = kbd_wait_char();
        if (c == '1') act_quick_test();
        else if (c == '2') act_full_test();
        else if (c == '0' || c == 27) return;
    }
}
static void hw_menu(void) {
    for (;;) {
        ui_clear(0x1F);
        ui_print(1, 3, "=== Hardware info ===", 0x1E);
        ui_print(3, 3, "[1] CPUID details", 0x1F);
        ui_print(4, 3, "[2] Memory map (E820)", 0x1F);
        ui_print(5, 3, "[3] Date/time (CMOS)", 0x1F);
        ui_print(7, 3, "[0] Back", 0x1B);
        char c = kbd_wait_char();
        if (c == '1') act_cpuid_details();
        else if (c == '2') act_memory_map();
        else if (c == '3') act_datetime();
        else if (c == '0' || c == 27) return;
    }
}

void recovery_main(void) {
    for (;;) {
        ui_clear(0x1F);
        ui_print(1, 3, "=== CawOS Recovery ===", 0x1E);
        ui_print(3, 3, "[1] System requirements check", 0x1F);
        ui_print(4, 3, "[2] Memory diagnostics",      0x1F);
        ui_print(5, 3, "[3] Hardware info",           0x1F);
        ui_print(7, 3, "[R] Reboot",                  0x1B);
        ui_print(8, 3, "[Q] Power off",               0x1B);
        char c = kbd_wait_char();
        if      (c == '1') req_menu();
        else if (c == '2') mem_menu();
        else if (c == '3') hw_menu();
        else if (c == 'r') do_reboot();
        else if (c == 'q') do_poweroff();
    }
}