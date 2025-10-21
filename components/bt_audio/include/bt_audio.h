#pragma once
#include "esp_gap_bt_api.h"
#include <stdint.h>
#include <stdbool.h>

void bt_audio_start(void);
void bt_audio_discover(void);
bool bt_audio_discover_state(void);
bool bt_audio_connected_state(void);
bool bt_audio_connecting_state(void);
void bt_audio_connect(esp_bd_addr_t addr, const char *peer_name);
bool bt_audio_reconnect();
void bt_audio_set_volume(uint8_t tl, uint8_t NewVolume);
