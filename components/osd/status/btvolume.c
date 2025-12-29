#include "btvolume.h"

#include "line.h"
#include "osd_shared.h"
#include "esp_log.h"
#include "lvgl.h"
#include "mutex.h"
#include "settings.h"
#include "bt_audio.h"

#include <stdint.h>
#include <stdbool.h>
#include <string.h>

//#define BRIGHTNESS_DISP_TEST

enum {
    kLevelOffsetX_px = 81,
    kLevelOffsetY_px = 57,
    kLevelEndPosY_px = kLevelOffsetY_px + 26,

    kBarWidth_px = 7,
    kBarGap_px   = 1,

    kTextAlignLeft = 80,
    kTextAMenuYOffset = 90,
    kTextBMenuYOffset = 100,
    kConnectedYOffset = 40,
    kDevNameYOffset = 48,
    kListGap = 10,

    kColorFilled = 0xFFFFFF,

    kNumBars = 8,

    // Aligns with 15 possible brightness levels controlled by the FPGA
    kMaxBTVolume = kNumBars * 2,

    // For 15 possible values, the minimum brightness must show one bar.
    kMinBTVolume = 1,

    kNoPartialFound = -1,
};

LV_IMG_DECLARE(img_brightness);

static const char* TAG = "bt_volume";

static Line_t _bars[kNumBars] = {
    { .points = { {0, 0}, {0, 0} }, .width = kBarWidth_px, /* color is set by level*/ },
    { .points = { {0, 0}, {0, 0} }, .width = kBarWidth_px, /* color is set by level*/ },
    { .points = { {0, 0}, {0, 0} }, .width = kBarWidth_px, /* color is set by level*/ },
    { .points = { {0, 0}, {0, 0} }, .width = kBarWidth_px, /* color is set by level*/ },
    { .points = { {0, 0}, {0, 0} }, .width = kBarWidth_px, /* color is set by level*/ },
    { .points = { {0, 0}, {0, 0} }, .width = kBarWidth_px, /* color is set by level*/ },
    { .points = { {0, 0}, {0, 0} }, .width = kBarWidth_px, /* color is set by level*/ },
    { .points = { {0, 0}, {0, 0} }, .width = kBarWidth_px, /* color is set by level*/ },
};

typedef struct {
    esp_bd_addr_t addr;
    char          name[16];
} dev_t;

typedef struct BTVolume {
    lv_obj_t* pBTVolumeImgObj;
    int8_t BTVolumeLevel;
    bool LowPowerOverride;
    bool     bt_connecting;
    uint8_t  idx;
    uint8_t  connected_device;
    uint8_t  cursor;
    uint8_t  tl;
    dev_t    devs[10];
    lv_obj_t* pLowPwrWarnObj;
    lv_obj_t* pMessageObj[10];
    lv_obj_t* pScanningObj;
    lv_obj_t* pConnectedObj;

    #ifdef BRIGHTNESS_DISP_TEST
    int32_t TestMode;
    #endif

    fnOnUpdateCb_t fnOnUpdateCb;
} BTVolume_t;

static BTVolume_t _Ctx = {
    #ifdef BRIGHTNESS_DISP_TEST
    .TestMode = -1,
    #endif
    .bt_connecting = false,
    .idx = 0,                   // Device list index
    .connected_device = 0,      // Device indexed + 1
    .cursor = 0,
    .tl = 1                     // Transaction label 0-15
};

static void SaveToSettings(const uint8_t BTVolume);
static void ClearBTVolumeBars(void);
static void ClearBTDevs(void);





void BTVolume_save_name(uint8_t *addr, const char *src, size_t len)
{
    if (_Ctx.idx > 8)
        return;
    
    // Skip if device is already in list
    for (size_t i=0; i<_Ctx.idx; i++){
        if (memcmp(_Ctx.devs[i].addr, addr, 6) == 0)
            return;
    }
    // Truncate
    if (len >= sizeof(_Ctx.devs[_Ctx.idx].name))
        len = sizeof(_Ctx.devs[_Ctx.idx].name) - 1;

    memcpy(_Ctx.devs[_Ctx.idx].name, src, len);
    _Ctx.devs[_Ctx.idx].name[len] = '\0';

    memcpy(_Ctx.devs[_Ctx.idx].addr, addr, ESP_BD_ADDR_LEN);

    ESP_LOGI(TAG, "%02X:%02X:%02X:%02X:%02X:%02X ⇒ \"%s\"",
             _Ctx.devs[_Ctx.idx].addr[0], _Ctx.devs[_Ctx.idx].addr[1], _Ctx.devs[_Ctx.idx].addr[2],
             _Ctx.devs[_Ctx.idx].addr[3], _Ctx.devs[_Ctx.idx].addr[4], _Ctx.devs[_Ctx.idx].addr[5],
             _Ctx.devs[_Ctx.idx].name);

    _Ctx.idx++;
}

OSD_Result_t BTVolume_Draw(void* arg)
{
    if (arg == NULL)
    {
        return kOSD_Result_Err_NullDataPtr;
    }

    lv_obj_t *const pScreen = (lv_obj_t *const) arg;

    if (_Ctx.pBTVolumeImgObj == NULL)
    {
        _Ctx.pBTVolumeImgObj = lv_img_create(pScreen);
        lv_obj_align(_Ctx.pBTVolumeImgObj, LV_ALIGN_CENTER, 29, -2);
    }

    if(_Ctx.bt_connecting){
        if (bt_audio_connected_state()){
            // Draw the brightness image indicating no brightness
            lv_img_set_src(_Ctx.pBTVolumeImgObj, &img_brightness);

            static uint8_t PrevBTVolume = 0;
            const bool RecalculateBars = (_Ctx.BTVolumeLevel != PrevBTVolume);
            PrevBTVolume = _Ctx.BTVolumeLevel;

            if (_Ctx.LowPowerOverride)
            {
                ClearBTVolumeBars();

                if (_Ctx.pLowPwrWarnObj == NULL)
                {
                    _Ctx.pLowPwrWarnObj = lv_label_create(pScreen);
                    lv_obj_add_style(_Ctx.pLowPwrWarnObj, OSD_GetStyleTextWhite(), 0);
                    lv_obj_set_align(_Ctx.pLowPwrWarnObj, LV_ALIGN_TOP_LEFT);
                    lv_obj_set_pos(_Ctx.pLowPwrWarnObj, kLevelOffsetX_px - 5, kLevelEndPosY_px + 5);

                    lv_label_set_text_static(_Ctx.pLowPwrWarnObj, "POWER SAVE MODE ON,\nREPLACE BATTERIES.");
                }

                return kOSD_Result_Ok;
            }
            else
            {
                if (_Ctx.pLowPwrWarnObj != NULL)
                {
                    lv_obj_del(_Ctx.pLowPwrWarnObj);
                    _Ctx.pLowPwrWarnObj = NULL;
                }
            }

            // Overlay any solid bars based on the actual level
            const size_t BTVolumeBars = MIN(_Ctx.BTVolumeLevel, kMaxBTVolume);

            // An odd brightness level means the final bar is partially filled
            int32_t PartialBarNum = kNoPartialFound;
            if ((BTVolumeBars % 2) != 0)
            {
                if (BTVolumeBars == 1)
                {
                    PartialBarNum = 1;
                }
                else
                {
                    PartialBarNum = (int32_t)(BTVolumeBars)/2 + 1;
                }
            }

            const uint32_t FullBarCount = BTVolumeBars / 2;

            // Fill in all full bars
            for (size_t i=0; i<kNumBars; i++)
            {
                if (RecalculateBars)
                {
                    // The brightness could have been modified by a hotkey. Start over
                    if (_bars[i].pObj != NULL)
                    {
                        lv_obj_del(_bars[i].pObj);
                        _bars[i].pObj = NULL;
                    }
                }

                if (_bars[i].pObj == NULL)
                {
                    // Cache the line object the very first time. The line needs to persist for the duration of the draw event
                    _bars[i].pObj = lv_line_create(pScreen);
                }
            }

            for (size_t i=0; i<FullBarCount; i++)
            {
                if (RecalculateBars)
                {
                    const lv_point_t FullBarPoints[kLineConst_NumPoints] = {
                        {.x = kLevelOffsetX_px, .y = kLevelOffsetY_px},
                        {.x = kLevelOffsetX_px, .y = kLevelEndPosY_px },
                    };

                    memcpy(_bars[i].points, FullBarPoints, sizeof(FullBarPoints));

                    _bars[i].points[kLineConst_PointStartIdx].x += i * ( kBarWidth_px + kBarGap_px);
                    _bars[i].points[kLineConst_PointEndIdx].x   += i * ( kBarWidth_px + kBarGap_px);
                }

                lv_line_set_points(_bars[i].pObj, _bars[i].points, kLineConst_NumPoints);
                lv_obj_set_style_line_color(_bars[i].pObj, lv_color_hex(kColorFilled), LV_PART_MAIN);
                lv_obj_set_style_line_width(_bars[i].pObj, _bars[i].width, LV_PART_MAIN);
            }

            // Fill in the final partial bar
            if ((PartialBarNum != 0) && (PartialBarNum != kNoPartialFound))
            {
                // All bars are zero-indexed
                PartialBarNum--;

                const lv_point_t PartialBarPoints[kLineConst_NumPoints] = {
                    {.x = 81, .y = 57},
                    {.x = 81, .y = 71},
                };

                if (RecalculateBars)
                {
                    memcpy(_bars[PartialBarNum].points, PartialBarPoints, sizeof(PartialBarPoints));

                    _bars[PartialBarNum].points[kLineConst_PointStartIdx].x += PartialBarNum * ( kBarWidth_px + kBarGap_px);
                    _bars[PartialBarNum].points[kLineConst_PointEndIdx].x   += PartialBarNum * ( kBarWidth_px + kBarGap_px);
                }

                lv_line_set_points(_bars[PartialBarNum].pObj, _bars[PartialBarNum].points, kLineConst_NumPoints);
                lv_obj_set_style_line_color(_bars[PartialBarNum].pObj, lv_color_hex(kColorFilled), LV_PART_MAIN);
                lv_obj_set_style_line_width(_bars[PartialBarNum].pObj, _bars[PartialBarNum].width, LV_PART_MAIN);
            }
            else if ((BTVolumeBars < kMaxBTVolume) && (BTVolumeBars % 2 == 0))
            {
                size_t PartialBarToDel = FullBarCount;
                lv_obj_set_style_line_width(_bars[PartialBarToDel].pObj, 0, LV_PART_MAIN);
            }
        }
        // Draw connected text and device name
        if (_Ctx.pScanningObj == NULL)
        {
            _Ctx.pScanningObj = lv_label_create(pScreen);
            lv_obj_add_style(_Ctx.pScanningObj, OSD_GetStyleTextGrey(), 0);
                
        } 
        if (bt_audio_connected_state()){
            lv_obj_align(_Ctx.pScanningObj, LV_ALIGN_TOP_LEFT, kTextAlignLeft, kConnectedYOffset);
            lv_label_set_text(_Ctx.pScanningObj, "CONNECTED TO:");
        }else{
            lv_obj_align(_Ctx.pScanningObj, LV_ALIGN_TOP_LEFT, kTextAlignLeft, kConnectedYOffset);
            lv_label_set_text(_Ctx.pScanningObj, "CONNECTING TO...");
        }
                
            
        if (_Ctx.pConnectedObj == NULL)
        {
            _Ctx.pConnectedObj = lv_label_create(pScreen);
            lv_obj_add_style(_Ctx.pConnectedObj, OSD_GetStyleTextWhite(), 0);
                
        } 
        lv_obj_align(_Ctx.pConnectedObj, LV_ALIGN_TOP_LEFT, kTextAlignLeft, kDevNameYOffset);
        lv_label_set_text(_Ctx.pConnectedObj, _Ctx.devs[_Ctx.connected_device - 1].name);
    }
    // Not Connected
    else{
        
        if (_Ctx.pScanningObj == NULL)
        {
            _Ctx.pScanningObj = lv_label_create(pScreen);
            
        }
        if (_Ctx.cursor){
            lv_obj_remove_style_all(_Ctx.pScanningObj);
            lv_obj_add_style(_Ctx.pScanningObj, OSD_GetStyleTextGrey(), 0);
        }
        else{
            lv_obj_remove_style_all(_Ctx.pScanningObj);
            lv_obj_add_style(_Ctx.pScanningObj, OSD_GetStyleTextWhite(), 0);
        }

        if (bt_audio_discover_state()){
            lv_obj_align(_Ctx.pScanningObj, LV_ALIGN_TOP_LEFT, kTextAlignLeft, kTextAMenuYOffset);
            lv_label_set_text(_Ctx.pScanningObj, "SCANNING...");
        } else if (_Ctx.cursor) {
            lv_obj_align(_Ctx.pScanningObj, LV_ALIGN_TOP_LEFT, kTextAlignLeft, kTextAMenuYOffset);
            lv_label_set_text(_Ctx.pScanningObj, "(A) SELECT");
        } else{
            lv_obj_align(_Ctx.pScanningObj, LV_ALIGN_TOP_LEFT, kTextAlignLeft, kTextAMenuYOffset);
            lv_label_set_text(_Ctx.pScanningObj, "(A) SCAN");
        }
        
        for (size_t i=0; i<_Ctx.idx; i++){
            if (_Ctx.pMessageObj[i] == NULL){
                _Ctx.pMessageObj[i] = lv_label_create(pScreen);
            } 
            if (i == (_Ctx.cursor-1)){
                lv_obj_remove_style_all(_Ctx.pMessageObj[i]);
                lv_obj_add_style(_Ctx.pMessageObj[i], OSD_GetStyleTextWhite(), 0);
            }
            else{
                lv_obj_remove_style_all(_Ctx.pMessageObj[i]);
                lv_obj_add_style(_Ctx.pMessageObj[i], OSD_GetStyleTextGrey(), 0);
            }

            lv_obj_align(_Ctx.pMessageObj[i], LV_ALIGN_TOP_LEFT, kTextAlignLeft, kConnectedYOffset + (i*kListGap));
            lv_label_set_text(_Ctx.pMessageObj[i], _Ctx.devs[i].name);
            
        }

        // Draw reconnect/scan
        if (_Ctx.idx == 0  && !bt_audio_discover_state()){
            if (_Ctx.pConnectedObj == NULL)
                {
                    _Ctx.pConnectedObj = lv_label_create(pScreen);
                    lv_obj_add_style(_Ctx.pConnectedObj, OSD_GetStyleTextWhite(), 0);
                }
            lv_obj_align(_Ctx.pConnectedObj, LV_ALIGN_TOP_LEFT, kTextAlignLeft, kTextBMenuYOffset);
            lv_label_set_text(_Ctx.pConnectedObj, "(B) RECONNECT");
        } else if (_Ctx.idx != 0){
            if (_Ctx.pConnectedObj == NULL)
                {
                    _Ctx.pConnectedObj = lv_label_create(pScreen);
                    lv_obj_add_style(_Ctx.pConnectedObj, OSD_GetStyleTextWhite(), 0);
                }
            lv_obj_align(_Ctx.pConnectedObj, LV_ALIGN_TOP_LEFT, kTextAlignLeft, kTextBMenuYOffset);
            lv_label_set_text(_Ctx.pConnectedObj, "(B) SCROLL");
        } else{
            if (_Ctx.pConnectedObj != NULL){
                lv_obj_del(_Ctx.pConnectedObj);
                _Ctx.pConnectedObj = NULL;
            }
        }

        if (_Ctx.pBTVolumeImgObj != NULL){
                lv_obj_del(_Ctx.pBTVolumeImgObj);
                _Ctx.pBTVolumeImgObj = NULL;
            }
        
        ClearBTVolumeBars();

        
    }

    return kOSD_Result_Ok;
}

uint8_t BTVolume_GetLevel(void)
{
    if (_Ctx.BTVolumeLevel == 0)
    {
        return 0;
    }
    else if (_Ctx.LowPowerOverride)
    {
        return kMinBTVolume - 1;
    }
    else
    {
        return _Ctx.BTVolumeLevel - 1;
    }
}

void BTVolume_Update(const uint8_t NewBTVolume)
{
    #ifdef BRIGHTNESS_DISP_TEST
    if (_Ctx.TestMode != 0)
    {
        if (_Ctx.TestMode == 1)
        {
            _Ctx.BTVolumeLevel--;
            if (_Ctx.BTVolumeLevel <= 0) {
                _Ctx.TestMode = -1;
            }
        }
        else
        {
            _Ctx.BTVolumeLevel++;
            if (_Ctx.BTVolumeLevel >= kMaxBTVolume) {
                _Ctx.TestMode = 1;
            }
        }
    }
    else
    #endif
    if (_Ctx.LowPowerOverride)
    {
        return;
    }
    else if ((NewBTVolume > 0) && (NewBTVolume <= kMaxBTVolume))
    {
        if (Mutex_Take(kMutexKey_BTVolume) == kMutexResult_Ok)
        {
            const int8_t CurrentBTVolume = _Ctx.BTVolumeLevel;

            if (CurrentBTVolume != NewBTVolume)
            {
                SaveToSettings(NewBTVolume);
                bt_audio_set_volume((_Ctx.tl++) & 0x0F, NewBTVolume);
            }

            _Ctx.BTVolumeLevel = NewBTVolume;

            (void) Mutex_Give(kMutexKey_BTVolume);
        }

        if (_Ctx.fnOnUpdateCb != NULL)
        {
            _Ctx.fnOnUpdateCb();
        }
    }
}

OSD_Result_t BTVolume_OnTransition(void* arg)
{
    (void)(arg);

    if (_Ctx.pBTVolumeImgObj != NULL)
    {
        lv_obj_del(_Ctx.pBTVolumeImgObj);
        _Ctx.pBTVolumeImgObj = NULL;
    }

    if (_Ctx.pLowPwrWarnObj != NULL)
    {
        lv_obj_del(_Ctx.pLowPwrWarnObj);
        _Ctx.pLowPwrWarnObj = NULL;
    }

    if (_Ctx.pScanningObj != NULL)
    {
        lv_obj_del(_Ctx.pScanningObj);
        _Ctx.pScanningObj = NULL;
    }

    if (_Ctx.pConnectedObj != NULL)
    {
        lv_obj_del(_Ctx.pConnectedObj);
        _Ctx.pConnectedObj = NULL;
    }

    ClearBTVolumeBars();
    ClearBTDevs();
    _Ctx.cursor = 0;

    return kOSD_Result_Ok;
}

OSD_Result_t BTVolume_OnButton(const Button_t Button, const ButtonState_t State, void *arg)
{
    (void)arg;

    if (_Ctx.bt_connecting){
        switch (Button)
        {
            case kButton_B:
                if (State == kButtonState_Pressed)
                {
                    BTVolume_Update(_Ctx.BTVolumeLevel - 1);
                }
                break;
            case kButton_A:
                if (State == kButtonState_Pressed)
                {
                    BTVolume_Update(_Ctx.BTVolumeLevel + 1);
                }
                break;
            default:
                break;
        }
    } else{
        switch (Button)
        {
            case kButton_A:
                if (State == kButtonState_Pressed)
                {
                    if (!bt_audio_discover_state() && (_Ctx.cursor == 0)){       // Scan
                        ClearBTDevs();
                        bt_audio_discover();
                    }
                    else if(_Ctx.cursor != 0){
                        bt_audio_connect(_Ctx.devs[_Ctx.cursor-1].addr, _Ctx.devs[_Ctx.cursor-1].name); // Connect
                        _Ctx.bt_connecting = true;
                        _Ctx.connected_device = _Ctx.cursor;
                        ClearBTDevs();
                    }
                }
                break;
            case kButton_B:
                if (State == kButtonState_Pressed)      // Scroll
                {
                    if (_Ctx.idx != 0){
                        if (_Ctx.cursor < _Ctx.idx)
                        _Ctx.cursor++;
                        else
                        _Ctx.cursor = 0;
                    }
                    else {
                        if (!bt_audio_discover_state()){        // Reconnect
                            if (!bt_audio_reconnect())
                                break;
                            _Ctx.bt_connecting = true;
                            _Ctx.connected_device = 1;          // First device in list contains prev connected device
                            ClearBTDevs();
                        }
                    }
                }
                break;
            default:
                break;
        }
    }
    return kOSD_Result_Ok;
}

OSD_Result_t BTVolume_ApplySetting(SettingValue_t const *const pValue)
{
    if (pValue == NULL)
    {
        return kOSD_Result_Err_NullDataPtr;
    }

    if (pValue->eType == kSettingDataType_U8)
    {
        _Ctx.BTVolumeLevel = MIN(pValue->U8, kMaxBTVolume);
        _Ctx.BTVolumeLevel = MAX(_Ctx.BTVolumeLevel, kMinBTVolume);
    }
    else
    {
        return kOSD_Result_Err_UnexpectedSettingDataType;
    }

    return kOSD_Result_Ok;
}

void BTVolume_RegisterOnUpdateCb(fnOnUpdateCb_t fnOnUpdate)
{
    _Ctx.fnOnUpdateCb = fnOnUpdate;
}

void BTVolume_SetLowPowerOverride(const bool Enable)
{
    _Ctx.LowPowerOverride = Enable;

    if (_Ctx.fnOnUpdateCb != NULL)
    {
        _Ctx.fnOnUpdateCb();
    }
}

static void SaveToSettings(const uint8_t BTVolume)
{
    OSD_Result_t eResult;
    if ((eResult = Settings_Update(kSettingKey_BTVolume, BTVolume)) != kOSD_Result_Ok)
    {
        ESP_LOGE(TAG, "BTVolume save failed: %d", eResult);
    }
}

static void ClearBTVolumeBars(void)
{
    // Delete all volume bar objects
    for (size_t i=0; i<kNumBars; i++)
    {
        if (_bars[i].pObj != NULL)
        {
            lv_obj_del(_bars[i].pObj);
            _bars[i].pObj = NULL;
        }
    }
}

static void ClearBTDevs(void)
{
    // Delete all bt devices objects
    for (size_t i=0; i<_Ctx.idx; i++)
    {
        if (_Ctx.pMessageObj[i] != NULL)
        {
            lv_obj_del(_Ctx.pMessageObj[i]);
            _Ctx.pMessageObj[i] = NULL;
        }
    }
    if (_Ctx.pScanningObj != NULL)
        {
            lv_obj_del(_Ctx.pScanningObj);
            _Ctx.pScanningObj = NULL;
        }
    _Ctx.idx = 0;
    _Ctx.cursor = 0;
}

void BTVolume_disconnected(void)
{
    _Ctx.bt_connecting = false;
    _Ctx.connected_device = 0;
}

void BTVolume_connected(void)
{
    // Set volume on connected
    bt_audio_set_volume((_Ctx.tl++) & 0x0F, _Ctx.BTVolumeLevel);
}