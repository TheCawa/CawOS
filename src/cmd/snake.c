#include "commands.h"
#include "anim.h"
#include "libc/interrupt_state.h"
#include "libc/memory.h"
#include "libc/string.h"
#include "libc/format.h"
#include "libc/number.h"
#include "libc/random.h"
#include "libc/timer.h"
#include "drivers/screen.h"
#include "kernel/idt.h"
#include "kernel/memory.h"
#include "libc/keyboard_map.h"

extern void watchdog_reset(void);

#define SC_W 0x11
#define SC_A 0x1E
#define SC_S 0x1F
#define SC_D 0x20
#define SC_P 0x19
#define SC_SPACE 0x39

#define DIR_UP    0
#define DIR_RIGHT 1
#define DIR_DOWN  2
#define DIR_LEFT  3

static const int s_dx[4] = { 0, 1, 0, -1 };
static const int s_dy[4] = { -1, 0, 1, 0 };

static int key_pop_make(void) {
    while (key_queue_head != key_queue_tail) {
        unsigned char sc = key_queue[key_queue_head];
        key_queue_head = (key_queue_head + 1) % KEY_QUEUE_SIZE;
        if (sc & 0x80) continue;
        return sc;
    }
    return 0;
}

static int snake_pick_free(const unsigned char* occ, int cap, int free_n) {
    int k = rand(0, free_n - 1);
    for (int i = 0; i < cap; i++) {
        if (occ[i]) continue;
        if (k-- == 0) return i;
    }
    return -1;
}

static void snake_hud(int score, int len, int level, int cols) {
    char hud[256];
    if (cols >= 68)
        snprintf(hud, 256, " SNAKE  score:%d  len:%d  speed:%d   WASD/arrows  P-pause  ESC-exit",
                 score, len, level);
    else if (cols >= 34)
        snprintf(hud, 256, " SNAKE %d  len:%d  sp:%d  ESC-exit", score, len, level);
    else
        snprintf(hud, 256, " S:%d L:%d", score, len);
    int lim = (cols < 255) ? cols : 255;
    int n = strlen(hud);
    if (n > lim) n = lim;
    while (n < lim) hud[n++] = ' ';
    hud[n] = '\0';
    print_at_color(hud, 0, 0, 0x1F);
}

static void snake_frame(int cols, int rows) {
    for (int x = 0; x < cols; x++) {
        print_char_at('-', 1, x, 0x08);
        print_char_at('-', rows - 1, x, 0x08);
    }
    for (int y = 2; y < rows - 1; y++) {
        print_char_at('|', y, 0, 0x08);
        print_char_at('|', y, cols - 1, 0x08);
    }
}

void cmd_snake(char* args, int* row) {
    int cols = screen_get_cols();
    int rows = screen_get_rows();

    if (cols < 24 || rows < 12) {
        print_line_scroll("Snake: screen too small (need 24x12).", 0, row, 0x0C);
        return;
    }

    int level = 5;
    if (args && args[0]) {
        int v = atoi(args);
        if (v >= 1 && v <= 9) level = v;
    }
    int delay = 220 - level * 20;

    int ox = 1, oy = 2;
    int fw = cols - 2, fh = rows - 3;
    int cap = fw * fh;

    unsigned char* occ = (unsigned char*)malloc(cap);
    int* bx = (int*)malloc(cap * (int)sizeof(int));
    int* by = (int*)malloc(cap * (int)sizeof(int));
    if (!occ || !bx || !by) {
        if (occ) free(occ);
        if (bx) free(bx);
        if (by) free(by);
        print_line_scroll("Snake: not enough memory.", 0, row, 0x0C);
        return;
    }

    anim_begin();
    snake_frame(cols, rows);
    memset(occ, 0, cap);

    int cx = ox + fw / 2;
    int cy = oy + fh / 2;
    int head = 2, tail = 0, len = 3;
    for (int i = 0; i < 3; i++) {
        bx[i] = cx - 2 + i;
        by[i] = cy;
        occ[(by[i] - oy) * fw + (bx[i] - ox)] = 1;
        print_char_at(i == 2 ? '@' : '#', by[i], bx[i], i == 2 ? 0x0E : 0x0A);
    }

    int dir = DIR_RIGHT;
    int pend[3], pn = 0;
    int score = 0;
    int quit = 0, dead = 0, won = 0, paused = 0;

    snake_hud(score, len, level, cols);
    int fi = snake_pick_free(occ, cap, cap - len);
    int fx = ox + fi % fw, fy = oy + fi / fw;
    print_char_at('*', fy, fx, 0x0C);

    while (!quit && !dead && !is_interrupt_requested()) {
        watchdog_reset();

        int sc;
        while ((sc = key_pop_make()) != 0) {
            if (sc == ESC) { quit = 1; break; }
            if (sc == SC_P) { paused = !paused; continue; }
            int nd = -1;
            if      (sc == ARROW_UP    || sc == SC_W) nd = DIR_UP;
            else if (sc == ARROW_RIGHT || sc == SC_D) nd = DIR_RIGHT;
            else if (sc == ARROW_DOWN  || sc == SC_S) nd = DIR_DOWN;
            else if (sc == ARROW_LEFT  || sc == SC_A) nd = DIR_LEFT;
            if (nd >= 0 && pn < 3) {
                int ref = pn ? pend[pn - 1] : dir;
                if (nd != ref && nd != (ref + 2) % 4) pend[pn++] = nd;
            }
        }
        if (quit) break;
        if (paused) { sleep_ms(30); continue; }

        if (pn) {
            dir = pend[0];
            for (int i = 0; i < pn - 1; i++) pend[i] = pend[i + 1];
            pn--;
        }

        int nx = bx[head] + s_dx[dir];
        int ny = by[head] + s_dy[dir];
        if (nx < ox || nx >= ox + fw || ny < oy || ny >= oy + fh) { dead = 1; break; }

        int ni = (ny - oy) * fw + (nx - ox);
        int ti = (by[tail] - oy) * fw + (bx[tail] - ox);
        int eating = (nx == fx && ny == fy);
        if (occ[ni] && !(ni == ti && !eating)) { dead = 1; break; }

        if (!eating) {
            print_char_at(' ', by[tail], bx[tail], 0x00);
            occ[ti] = 0;
            tail = (tail + 1) % cap;
        }

        print_char_at('#', by[head], bx[head], 0x0A);
        head = (head + 1) % cap;
        bx[head] = nx; by[head] = ny;
        occ[ni] = 1;
        print_char_at('@', ny, nx, 0x0E);

        if (eating) {
            len++;
            score += 10;
            snake_hud(score, len, level, cols);
            if (len >= cap) { won = 1; break; }
            fi = snake_pick_free(occ, cap, cap - len);
            fx = ox + fi % fw; fy = oy + fi / fw;
            print_char_at('*', fy, fx, 0x0C);
        }

        sleep_ms(delay);
    }

    if (dead || won) {
        const char* t1 = won ? " YOU WIN! " : " GAME OVER ";
        const char* t2 = " ESC / ENTER - exit ";
        int r0 = rows / 2 - 1;
        print_at_color(t1, r0, (cols - strlen(t1)) / 2, won ? 0x2F : 0x4F);
        print_at_color(t2, r0 + 1, (cols - strlen(t2)) / 2, 0x1F);
        while (!is_interrupt_requested()) {
            watchdog_reset();
            int sc = key_pop_make();
            if (sc == ESC || sc == ENTER || sc == SC_SPACE) break;
            sleep_ms(30);
        }
    }

    while (key_pop_make() != 0) { }
    anim_end();
    free(occ); free(bx); free(by);

    *row = 0;
    char msg[80];
    snprintf(msg, 80, "Snake finished. Score: %d  Length: %d", score, len);
    print_line_scroll(msg, 0, row, 0x0E);
}
REGISTER_COMMAND("snake", cmd_snake, 1);