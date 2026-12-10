#include "commands.h"
#include "anim.h"
#include "libc/interrupt_state.h"
#include "libc/string.h"
#include "libc/format.h"
#include "libc/number.h"
#include "libc/random.h"
#include "libc/timer.h"
#include "drivers/screen.h"
#include "kernel/idt.h"
#include "libc/keyboard_map.h"

extern void watchdog_reset(void);

#define SC_W 0x11
#define SC_S 0x1F
#define SC_P 0x19
#define SC_SPACE 0x39

#define PONG_SUB 8
#define PONG_WIN 7

static int key_pop_raw(void) {
    if (key_queue_head == key_queue_tail) return -1;
    unsigned char sc = key_queue[key_queue_head];
    key_queue_head = (key_queue_head + 1) % KEY_QUEUE_SIZE;
    return (int)sc;
}

static void pong_clear_cell(int x, int y, int netcol) {
    if (x == netcol && (y & 1) == 0) print_char_at(':', y, x, 0x08);
    else                             print_char_at(' ', y, x, 0x00);
}

static void pong_move_paddle(int col, int oldy, int newy, int ph, int netcol, unsigned char color) {
    if (oldy == newy) return;
    for (int y = oldy; y < oldy + ph; y++)
        if (y < newy || y >= newy + ph) pong_clear_cell(col, y, netcol);
    for (int y = newy; y < newy + ph; y++)
        if (y < oldy || y >= oldy + ph) print_char_at('|', y, col, color);
}

static void pong_hud(int sl, int sr, int two, int cols) {
    char hud[256];
    if (cols >= 66) {
        if (two) snprintf(hud, 256, " PONG  LEFT %d : %d RIGHT   W/S vs UP/DOWN   P-pause  ESC-exit", sl, sr);
        else     snprintf(hud, 256, " PONG  YOU %d : %d CPU   W/S or UP/DOWN   P-pause  ESC-exit", sl, sr);
    } else if (cols >= 40) {
        if (two) snprintf(hud, 256, " PONG  L %d : %d R   W/S vs UP/DOWN", sl, sr);
        else     snprintf(hud, 256, " PONG  YOU %d : %d CPU   W/S  ESC", sl, sr);
    } else {
        snprintf(hud, 256, " PONG %d:%d", sl, sr);
    }
    int lim = (cols < 255) ? cols : 255;
    int n = strlen(hud);
    if (n > lim) n = lim;
    while (n < lim) hud[n++] = ' ';
    hud[n] = '\0';
    print_at_color(hud, 0, 0, 0x1F);
}

static void pong_serve(int* bx, int* by, int* vx, int* vy, int dir, int cols, int top, int bot) {
    *bx = (cols / 2) * PONG_SUB;
    *by = ((top + bot) / 2) * PONG_SUB;
    *vx = 5 * dir;
    *vy = (rand(0, 99) & 1) ? 2 : -2;
}

void cmd_pong(char* args, int* row) {
    int cols = screen_get_cols();
    int rows = screen_get_rows();

    if (cols < 30 || rows < 12) {
        print_line_scroll("Pong: screen too small (need 30x12).", 0, row, 0x0C);
        return;
    }

    int two = 0;
    if (args && args[0] && atoi(args) == 2) two = 1;

    int top = 1, bot = rows - 1;
    int lcol = 2, rcol = cols - 3;
    int netcol = cols / 2;
    int ph = rows / 6;
    if (ph < 3) ph = 3;
    if (ph > 6) ph = 6;
    if (ph > bot - top + 1) ph = bot - top + 1;

    int ly = top + (bot - top + 1 - ph) / 2;
    int ry = ly;

    anim_begin();
    for (int y = top; y <= bot; y++)
        if ((y & 1) == 0) print_char_at(':', y, netcol, 0x08);
    for (int i = 0; i < ph; i++) {
        print_char_at('|', ly + i, lcol, 0x0B);
        print_char_at('|', ry + i, rcol, 0x0D);
    }

    int sl = 0, sr = 0, rallies = 0;
    pong_hud(sl, sr, two, cols);

    int bx, by, vx, vy;
    pong_serve(&bx, &by, &vx, &vy, (rand(0, 99) & 1) ? 1 : -1, cols, top, bot);
    print_char_at('O', by / PONG_SUB, bx / PONG_SUB, 0x0E);

    int w = 0, s = 0, up = 0, down = 0;
    int paused = 0, quit = 0, over = 0;
    int ai_err = 0;

    while (!quit && !over && !is_interrupt_requested()) {
        watchdog_reset();

        int sc;
        while ((sc = key_pop_raw()) >= 0) {
            if (sc == 0xE0) continue;
            int rel = (sc & 0x80) ? 1 : 0;
            int code = sc & 0x7F;
            if (!rel && code == ESC) { quit = 1; break; }
            if (!rel && code == SC_P) { paused = !paused; continue; }
            if      (code == SC_W)       w = !rel;
            else if (code == SC_S)       s = !rel;
            else if (code == ARROW_UP)   up = !rel;
            else if (code == ARROW_DOWN) down = !rel;
        }
        if (quit) break;
        if (paused) { sleep_ms(30); continue; }

        int old_ly = ly, old_ry = ry;
        int lmove = 0, rmove = 0;
        if (w) lmove--;
        if (s) lmove++;
        if (two) {
            if (up) rmove--;
            if (down) rmove++;
        } else {
            if (up) lmove--;
            if (down) lmove++;
            if (vx > 0) {
                int target = by / PONG_SUB + ai_err;
                int center = ry + ph / 2;
                if (target < center) rmove--;
                else if (target > center) rmove++;
            }
        }
        if (lmove > 1) lmove = 1;
        if (lmove < -1) lmove = -1;
        if (rmove > 1) rmove = 1;
        if (rmove < -1) rmove = -1;
        ly += lmove; ry += rmove;
        if (ly < top) ly = top;
        if (ly > bot - ph + 1) ly = bot - ph + 1;
        if (ry < top) ry = top;
        if (ry > bot - ph + 1) ry = bot - ph + 1;
        pong_move_paddle(lcol, old_ly, ly, ph, netcol, 0x0B);
        pong_move_paddle(rcol, old_ry, ry, ph, netcol, 0x0D);

        int obx = bx / PONG_SUB, oby = by / PONG_SUB;
        bx += vx;
        by += vy;
        if (by < top * PONG_SUB) { by = top * PONG_SUB; vy = -vy; }
        if (by > bot * PONG_SUB) { by = bot * PONG_SUB; vy = -vy; }
        int cy = by / PONG_SUB;
        int cx = bx / PONG_SUB;
        int goal = 0;

        if (vx < 0 && cx <= lcol) {
            if (cy >= ly && cy < ly + ph) {
                bx = (lcol + 1) * PONG_SUB;
                vx = -vx;
                if (vx < 8) vx++;
                int off = cy - (ly + ph / 2);
                vy = off * 2;
                if (vy > 6) vy = 6;
                if (vy < -6) vy = -6;
                ai_err = rand(0, 6) - 3;
                rallies++;
            } else goal = 1;
        } else if (vx > 0 && cx >= rcol) {
            if (cy >= ry && cy < ry + ph) {
                bx = (rcol - 1) * PONG_SUB;
                vx = -vx;
                if (vx > -8) vx--;
                int off = cy - (ry + ph / 2);
                vy = off * 2;
                if (vy > 6) vy = 6;
                if (vy < -6) vy = -6;
                rallies++;
            } else goal = -1;
        }

        pong_clear_cell(obx, oby, netcol);

        if (goal) {
            if (goal == 1) sr++; else sl++;
            pong_hud(sl, sr, two, cols);
            if (sl >= PONG_WIN || sr >= PONG_WIN) { over = 1; break; }
            pong_serve(&bx, &by, &vx, &vy, (goal == 1) ? -1 : 1, cols, top, bot);
            print_char_at('O', by / PONG_SUB, bx / PONG_SUB, 0x0E);
            sleep_ms(600);
            continue;
        }

        print_char_at('O', by / PONG_SUB, bx / PONG_SUB, 0x0E);
        sleep_ms(40);
    }

    if (over) {
        const char* t1;
        if (two) t1 = (sl > sr) ? " LEFT WINS! " : " RIGHT WINS! ";
        else     t1 = (sl > sr) ? " YOU WIN! " : " CPU WINS! ";
        const char* t2 = " ESC / ENTER - exit ";
        int r0 = rows / 2 - 1;
        print_at_color(t1, r0, (cols - strlen(t1)) / 2, 0x1F);
        print_at_color(t2, r0 + 1, (cols - strlen(t2)) / 2, 0x1F);
        while (!is_interrupt_requested()) {
            watchdog_reset();
            int sc = key_pop_raw();
            if (sc >= 0 && !(sc & 0x80)) {
                int code = sc & 0x7F;
                if (code == ESC || code == ENTER || code == SC_SPACE) break;
            }
            sleep_ms(30);
        }
    }

    while (key_pop_raw() >= 0) { }
    anim_end();

    *row = 0;
    char msg[80];
    snprintf(msg, 80, "Pong finished. %d : %d  (rallies: %d)", sl, sr, rallies);
    print_line_scroll(msg, 0, row, 0x0E);
}
REGISTER_COMMAND("pong", cmd_pong, 1);