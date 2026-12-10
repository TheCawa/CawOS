#ifndef AUDIO_H
#define AUDIO_H

#include <stdint.h>

void play_sound(unsigned int nFrequence);
void nosound();
void beep(int duration, int frequence);

#endif