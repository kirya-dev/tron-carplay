#ifndef CARLIFE_SHIM_H
#define CARLIFE_SHIM_H

#define LOG_GREEN(fmt, ...) printf("\033[1;32m[CL_SHIM] " fmt "\033[0m\n", ##__VA_ARGS__)
#define LOG_RED(fmt, ...)   fprintf(stderr, "\033[1;31m[CL_SHIM] " fmt "\033[0m\n", ##__VA_ARGS__)

#include <stdint.h>
#include <stddef.h>

void tron_init_msgs(void);
void tron_ui_off(void);

int  carlife_shim_init(int audio_rate, uint8_t dbg_level);
void carlife_shim_exit_to_home(void);

void carlife_shim_video_open();
void carlife_shim_video_stop();
int  carlife_shim_video_write(const uint8_t *annexb, size_t len);

void carlife_shim_audio_write(const void *pcm2048, size_t len);
void carlife_shim_audio_focus_set(int playing);

typedef void (*tron_input_cb_t)(const char *l);
typedef void (*tron_screen_mode_cb_t)(int mode);
void tron_set_cb(tron_input_cb_t, tron_screen_mode_cb_t);

typedef enum {
    T_UI_STATE_NO_DEVICE          = 2,
    T_UI_STATE_QR_CODE            = 3,
    T_UI_STATE_CONNECTING_PERCENT = 4,
    T_UI_STATE_CONNECTED_ANIM     = 5,
    T_UI_STATE_VIDEO_READY        = 6,
    T_UI_STATE_TAP_LINK_AGAIN     = 9,
    T_UI_STATE_ERROR              = 10,
    T_UI_STATE_TAP_START_NOW      = 11,
    T_UI_STATE_TAP_START_POPUP    = 12,
    T_UI_STATE_PHONE_TOO_OLD      = 13,
} t_ui_state_t;

/* Linux -> uTRON */
typedef enum {
    T_TX_UI_STATUS       = 0x04,
    T_TX_PHONE_STATUS    = 0x05,
    T_TX_MODE_END_REQ    = 0x06,
    T_TX_AUDIO_OUT       = 0x07,
    T_TX_VR_STATUS       = 0x08,
    T_TX_NAVI_STATUS     = 0x09,
    T_TX_CONNECT_STATUS  = 0x0A,
    T_TX_MUSIC_STATUS    = 0x0B,
    T_TX_HUINFO_REQ      = 0x0D,
    T_TX_BT_IDENTIFY_RSP = 0x0E,
    T_TX_VIDEO_RES       = 0x0F,
    T_TX_TBT_SUB_DONE    = 0x10,
    T_TX_TBT_DATA        = 0x11,
    T_TX_BT_ADDR         = 0x14,
    T_TX_ANDROID_INFO    = 0x15,
    T_TX_VR_START_OK     = 0x16,
    T_TX_VR_START_NG     = 0x17,
} utron_tx_evt_t;

/* Linux -> uTRON ACK */
typedef enum {
    T_ACK_SCREEN_ON      = 0x00,
    T_ACK_SCREEN_OFF     = 0x01,
    T_ACK_AUDIO_ON_CH1   = 0x02,
    T_ACK_AUDIO_OFF_CH1  = 0x03,
    T_ACK_AUDIO_ON_CH4   = 0x12,
    T_ACK_AUDIO_OFF_CH4  = 0x13,
    T_ACK_AUDIO_OFF_CH2  = 0x18,
} utron_ack_evt_t;

typedef enum {
    T_RX_SCREEN_ON       = 0x50,
    T_RX_AUDIO_ON        = 0x51,
    T_RX_HARDKEY         = 0x52,
    T_RX_SCREEN_OFF      = 0x53,
    T_RX_AUDIO_OFF       = 0x54,
    T_RX_CONTROL_NAVI    = 0x55,
    T_RX_CONTROL_VR      = 0x56,
    T_RX_CONTROL_MUSIC   = 0x57,
    T_RX_SCREEN_MUTE_ON  = 0x58,
    T_RX_SCREEN_MUTE_OFF = 0x59,
    T_RX_LAUNCH_APP      = 0x5A,
    T_RX_FORCE_END       = 0x5B,
    T_RX_BT_IDENTIFY     = 0x5C,
    T_RX_RECONNECT       = 0x5D,
    T_RX_HUINFO_OK       = 0x5E,
    T_RX_TOUCH           = 0x5F,
    T_RX_RUN_BACKGROUND  = 0x60,
    T_RX_SET_START_MODE  = 0x61,
    T_RX_TBT_INTERNAL    = 0x63,
    T_RX_AOA_CONNECTED   = 0xAF,
} utron_rx_evt_t;

/* Действия для исходящего события аудиофокуса (sub=0x00, evt=0x07) */
typedef enum
{
    CL_AUDIO_MUSICOUT = 0,       /* MUSICOUT: запрос основного канала (ch=0) */
    CL_AUDIO_MUSICOUTEND = 1,    /* MUSICOUTEND: освобождение основного канала */
    CL_AUDIO_NAVI_START = 2,     /* NAVIOUT: микширование навигации поверх радио (ch=1) */
    CL_AUDIO_NAVI_STOP = 3,      /* NAVIOUTEND: конец подсказки навигации */
    CL_AUDIO_VR_START = 4,       /* VROUT: запрос голосового канала / микрофона (ch=2) */
    CL_AUDIO_VR_STOP = 5,        /* VROUTEND: освобождение голосового канала */
    CL_AUDIO_BUF_READY = 6       /* START_PLAY: первый буфер PCM пошёл в ALSA (снимает системный Mute) */
} cl_audio_mode_t;

/* Битовые маски каналов во входящих событиях 0x51 (AudioOn) и 0x54 (AudioOff) */
typedef enum
{
    ITRON_CH_MASK_MUSIC = (1 << 0), /* 0x01: ch=0 (Media / Games) */
    ITRON_CH_MASK_NAVI = (1 << 1),  /* 0x02: ch=1 (TTS / Guidance) */
    ITRON_CH_MASK_VR = (1 << 2)     /* 0x04: ch=2 (Voice Assistant / Mic) */
} cl_audio_ch_mask_t;

#endif
