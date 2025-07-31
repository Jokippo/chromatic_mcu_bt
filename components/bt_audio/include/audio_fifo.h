#pragma once
#include <stdint.h>
#include <stddef.h>

#define AUDIO_FIFO_SIZE   1024

extern uint8_t  audio_fifo[AUDIO_FIFO_SIZE];
extern volatile size_t audio_head;
extern volatile size_t audio_tail;
extern TaskHandle_t AudioFillHandle;
