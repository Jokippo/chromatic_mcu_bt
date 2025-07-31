#pragma once

#include "osd_shared.h"
#include "settings.h"

OSD_Result_t BTVolume_Draw(void* arg);
void BTVolume_Update(const uint8_t BTVolume);
OSD_Result_t BTVolume_OnTransition(void* arg);
OSD_Result_t BTVolume_OnButton(const Button_t Button, const ButtonState_t State, void *arg);
uint8_t BTVolume_GetLevel(void);
OSD_Result_t BTVolume_ApplySetting(SettingValue_t const *const pValue);
void BTVolume_RegisterOnUpdateCb(fnOnUpdateCb_t fnOnUpdate);
void BTVolume_SetLowPowerOverride(const bool Enable);
void BTVolume_save_name(uint8_t *addr, const char *src, size_t len);
void BTVolume_disconnected(void);
void BTVolume_connected(void);
