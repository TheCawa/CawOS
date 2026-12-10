#include "drivers/audio.h"
#include "drivers/io.h" 
#include "libc/timer.h"

void play_sound(unsigned int nFrequence) {
    if (nFrequence == 0) return;
    unsigned int Div = 1193180 / nFrequence;
    port_byte_out(0x43, 0xb6);
    port_byte_out(0x42, (unsigned char) (Div) );
    port_byte_out(0x42, (unsigned char) (Div >> 8));
    unsigned char tmp = port_byte_in(0x61);
    if (tmp != (tmp | 3)) {
        port_byte_out(0x61, tmp | 3);
    }
}

void nosound() {
    unsigned char tmp = port_byte_in(0x61) & 0xFC;
    port_byte_out(0x61, tmp);
}

void beep(int duration, int frequence) {
    play_sound(frequence);
    sleep_ms(duration);
    nosound();
}