#include "bt_audio.h"
#include "esp_avrc_api.h"
#include "esp_bt.h"
#include "esp_bt_main.h"
#include "esp_gap_bt_api.h"
#include "esp_a2dp_api.h"
#include "esp_log.h"
#include "audio_fifo.h"
#include "btvolume.h"
#include "nvs_flash.h"
#include "nvs.h"
#include <string.h>

static const char TAG[] = "BT_AUDIO";

static bool bt_scan_active = false;
static bool hp_connected = false;
static bool hp_connecting = false;
static esp_bd_addr_t  target_addr   = {0};

/*-----------------------------------------------------------------------
 *  A2DP SRC - data callback
 *---------------------------------------------------------------------*/
static int32_t a2dp_data_cb(uint8_t *dest, int32_t len)
{
    int32_t remaining = len;

    if (dest == NULL || len <= 0) {
        return 0;
    }

    static unsigned int beat;
    if ((++beat & 0xFF) == 0)
        ESP_LOGI("A2DP", "callback %u", beat);

    while (remaining) {
        // How many bytes are currently in the FIFO?
        size_t avail = (audio_head >= audio_tail)
                     ? (audio_head - audio_tail)
                     : (AUDIO_FIFO_SIZE - audio_tail);

        if (avail == 0) {                          // ring empty, silence
            //ESP_LOGI("A2DP", "ring empty");
            memset(dest, 0, remaining);
            break;
        }

        size_t chunk = (avail > remaining) ? remaining : avail;

        memcpy(dest, &audio_fifo[audio_tail], chunk);
        audio_tail = (audio_tail + chunk) % AUDIO_FIFO_SIZE;

        dest      += chunk;
        remaining -= chunk;
    }
    return len;                                   // always full
}

static void store_peer_info(const esp_bd_addr_t bda, const char *name)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open("bt_peers", NVS_READWRITE, &h);
    if (err != ESP_OK) { ESP_LOGE(TAG, "nvs_open failed: %d", err); return; }

    err = nvs_set_blob(h, "hp_bda", bda, ESP_BD_ADDR_LEN);
    if (err == ESP_OK) {
        err = nvs_set_str(h, "hp_name", name);
    }

    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);

    ESP_LOGI(TAG, "Stored BD_ADDR + name (%s)", esp_err_to_name(err));
}

void bt_audio_connect(esp_bd_addr_t addr, const char *peer_name)
{
    store_peer_info(addr, peer_name);
    memcpy(target_addr, addr, ESP_BD_ADDR_LEN);
    ESP_LOGI(TAG, "connecting …");
    esp_bt_gap_cancel_discovery();
    hp_connecting = true;
    esp_a2d_source_connect(target_addr);
}



bool bt_audio_reconnect()
{
    nvs_handle_t h;
    esp_bd_addr_t peer_bda;
    size_t size = ESP_BD_ADDR_LEN;
    char peer_name[ESP_BT_GAP_MAX_BDNAME_LEN + 1];
    size_t name_len = sizeof(peer_name);

    esp_err_t err = nvs_open("bt_peers", NVS_READWRITE, &h);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs_open failed: %d", err);
        BTVolume_disconnected();
        nvs_close(h);
        return false;
    }
    err = nvs_get_blob(h, "hp_bda", peer_bda, &size);
    if (err != ESP_OK){
        ESP_LOGE(TAG, "nvs_get_blob failed: %d", err);
        BTVolume_disconnected();
        nvs_close(h);
        return false;
    }
    nvs_get_str(h, "hp_name", peer_name, &name_len);
    BTVolume_save_name(peer_bda, peer_name, name_len);

    ESP_LOGI(TAG, "connecting …");
    esp_bt_gap_cancel_discovery();
    hp_connecting = true;
    esp_a2d_source_connect(peer_bda);
    nvs_close(h);
    return true;
}

static void gap_cb(esp_bt_gap_cb_event_t evt, esp_bt_gap_cb_param_t *p)
{
    switch (evt) {
        case ESP_BT_GAP_DISC_RES_EVT:

            // locate the raw EIR payload in the prop list
            uint8_t *eir = NULL;
            for (int i = 0; i < p->disc_res.num_prop; i++) {
                if (p->disc_res.prop[i].type == ESP_BT_GAP_DEV_PROP_EIR) {
                    eir = (uint8_t *)p->disc_res.prop[i].val;
                    break;
                }
            }
            if (!eir) return;                      // this hit had no EIR

            // pull complete or short-local-name from the EIR
            uint8_t len = 0;
            uint8_t *eir_name =
                esp_bt_gap_resolve_eir_data(eir,
                                            ESP_BT_EIR_TYPE_CMPL_LOCAL_NAME,
                                            &len);
            if (!eir_name)
                eir_name =
                    esp_bt_gap_resolve_eir_data(eir,
                                                ESP_BT_EIR_TYPE_SHORT_LOCAL_NAME,
                                                &len);

            // store name + address in the next slot
            if (eir_name && len) {
                BTVolume_save_name(p->disc_res.bda, (char *)eir_name, len);
            }
            break;

        case ESP_BT_GAP_DISC_STATE_CHANGED_EVT:
            if (p->disc_st_chg.state == ESP_BT_GAP_DISCOVERY_STARTED) {
                bt_scan_active = true;
                ESP_LOGI(TAG, "Inquiry started");
            } else {
                bt_scan_active = false;
                ESP_LOGI(TAG, "Inquiry finished");
            }
            break;

        case ESP_BT_GAP_CFM_REQ_EVT:  

            esp_bt_gap_ssp_confirm_reply(p->cfm_req.bda, true);  
            ESP_LOGI(TAG, "SSP confirm replied");
            break;
            

        default:
            break;
    }
}

static void a2dp_evt_cb(esp_a2d_cb_event_t evt, esp_a2d_cb_param_t *param)
{
    if (evt == ESP_A2D_CONNECTION_STATE_EVT) {
        if (param->conn_stat.state == ESP_A2D_CONNECTION_STATE_CONNECTED) {
            ESP_LOGI(TAG, "A2DP linked, starting stream");
            vTaskResume(AudioFillHandle);
            esp_a2d_media_ctrl(ESP_A2D_MEDIA_CTRL_START);
            hp_connected = true;
        } else if (param->conn_stat.state == ESP_A2D_CONNECTION_STATE_DISCONNECTED) {
            BTVolume_disconnected();
            esp_a2d_media_ctrl(ESP_A2D_MEDIA_CTRL_SUSPEND);
            ESP_LOGI(TAG, "A2DP link DOWN (reason %d)", param->conn_stat.disc_rsn);
            hp_connected = false;
            hp_connecting = false;
        }
    }
}


// ACRC Volume change
static void avrc_ct_cb(esp_avrc_ct_cb_event_t evt, esp_avrc_ct_cb_param_t *param)
{
    switch (evt) {

    case ESP_AVRC_CT_CONNECTION_STATE_EVT:
        if (param->conn_stat.connected) {
            BTVolume_connected();
        }
        break;

    case ESP_AVRC_CT_SET_ABSOLUTE_VOLUME_RSP_EVT:
        break;
    default:
        break;
    }
}


// Init

void bt_audio_start(void)
{
    // Set up controller/host
    esp_bt_controller_config_t cfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_bt_controller_init(&cfg));
    ESP_ERROR_CHECK(esp_bt_controller_enable(ESP_BT_MODE_CLASSIC_BT));

    esp_bluedroid_config_t bdcfg = BT_BLUEDROID_INIT_CONFIG_DEFAULT();
    bdcfg.ssp_en = true; // default?
    ESP_ERROR_CHECK(esp_bluedroid_init_with_cfg(&bdcfg));

    ESP_ERROR_CHECK(esp_bluedroid_enable());

    // Register callbacks
    ESP_ERROR_CHECK(esp_bt_gap_register_callback(gap_cb));

    uint8_t iocap = ESP_BT_IO_CAP_NONE; // default?
    esp_bt_gap_set_security_param(ESP_BT_SP_IOCAP_MODE, &iocap, sizeof(iocap));

    ESP_ERROR_CHECK(esp_avrc_ct_init());
    ESP_ERROR_CHECK(esp_avrc_ct_register_callback(avrc_ct_cb));
    ESP_ERROR_CHECK(esp_a2d_register_callback(a2dp_evt_cb));
    ESP_ERROR_CHECK(esp_a2d_source_register_data_callback(a2dp_data_cb));
    ESP_ERROR_CHECK(esp_a2d_source_init());
    esp_bt_gap_set_page_timeout(0x8000);

    
}

void bt_audio_discover(void)
{
    esp_bt_gap_cancel_discovery();
    // Make discoverable / Don't connect yet
    esp_bt_gap_set_scan_mode(ESP_BT_NON_CONNECTABLE, ESP_BT_GENERAL_DISCOVERABLE); 
    ESP_LOGI(TAG, "Discovery Starting...");
    esp_bt_gap_start_discovery(ESP_BT_INQ_MODE_GENERAL_INQUIRY,
                               11,   // ~12 s
                               0);
}

bool bt_audio_discover_state(void)
{
    return bt_scan_active;
}

bool bt_audio_connected_state(void)
{
    return hp_connected;
}

bool bt_audio_connecting_state(void)
{
    return hp_connecting;
}

void bt_audio_set_volume(uint8_t tl, uint8_t NewVolume){
    esp_avrc_ct_send_set_absolute_volume_cmd(tl, NewVolume << 3);
}