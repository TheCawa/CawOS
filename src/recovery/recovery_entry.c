#include <stdint.h>

void ui_init(void);
void recovery_main(void);

__attribute__((section(".text.entry")))
__attribute__((force_align_arg_pointer))
void _start(void) {
    __asm__ volatile("cli");
    ui_init();
    recovery_main();
    for (;;) __asm__ volatile("hlt");
}