#include "anim.h"
#include "drivers/screen.h"
#include "kernel/idt.h"
#include "libc/interrupt_state.h"
#include "libc/keyboard_map.h"
#include "libc/string.h"

void anim_begin(void) {
    clear_screen();
    disable_cursor();
}

int anim_key_escape(void) {
    if (key_queue_head != key_queue_tail) {
        unsigned char scancode = key_queue[key_queue_head];
        if (!(scancode & 0x80) && scancode == ESC) {
            return 1;
        }
        key_queue_head = (key_queue_head + 1) % KEY_QUEUE_SIZE;
    }
    return 0;
}

void anim_end(void) {
    clear_interrupt();
    clear_screen();
    enable_cursor(13, 15);
}

int anim_parse_scheme(char* args, const anim_scheme_option_t* options,
                      int option_count, int scheme_count, int default_scheme) {
    if (!args || args[0] == '\0') return default_scheme;
    while (*args == ' ') args++;

    for (int i = 0; i < option_count; i++) {
        if (strcmp(args, options[i].name) == 0) return options[i].value;
        char short_arg[3] = { '-', options[i].short_name, '\0' };
        if (strcmp(args, short_arg) == 0) return options[i].value;
    }

    int scheme = 0;
    for (int i = 0; args[i] >= '0' && args[i] <= '9'; i++) {
        scheme = scheme * 10 + (args[i] - '0');
    }
    if (scheme >= 0 && scheme < scheme_count) {
        return scheme;
    }

    return default_scheme;
}
