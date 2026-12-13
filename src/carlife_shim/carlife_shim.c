#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <dlfcn.h>
#include <sys/types.h>
#include <sys/ipc.h>
#include <sys/msg.h>

#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>

#include <signal.h>
#include <sys/wait.h>

#include "carlife_shim.h"

#define KEY_ITRON_TO_LINUX 0x3455
#define KEY_LINUX_TO_ITRON 0x5543
#define KEY_LINKMGR_TO_CL 0x9527

struct ipc_msg
{
    long mtype;
    uint8_t data[128];
};

typedef void (*fn_PlayerInit)(void);
typedef int (*fn_VideoOutputStart)(int screen, uint32_t x, uint32_t y, uint32_t w, uint32_t h, void *cfg);
typedef void (*fn_VideoOutputStop)(void);
typedef uint32_t (*fn_VideoOutputData)(const uint8_t *buf, uint32_t len);
typedef void (*fn_VideoSetMute)(int mute);

typedef void *(*fn_ISC_attach_mem)(void *desc);
typedef void (*fn_ISC_detach_mem)(void *desc);
typedef void (*fn_ISC_free_mem)(void *desc);

static fn_PlayerInit p_PlayerInit = NULL;
static fn_VideoOutputStart p_VideoOutputStart = NULL;
static fn_VideoOutputStop p_VideoOutputStop = NULL;
static fn_VideoOutputData p_VideoOutputData = NULL;
static fn_VideoSetMute p_VideoSetMute = NULL;

static fn_ISC_attach_mem p_ISC_attach_mem = NULL;
static fn_ISC_detach_mem p_ISC_detach_mem = NULL;
static fn_ISC_free_mem p_ISC_free_mem = NULL;

static tron_input_cb_t g_input_cb = NULL;
static tron_screen_mode_cb_t g_screen_mode_cb = NULL;

static int q_itron_in = -1;
static int q_itron_out = -1;
static int q_linkmgr_in = -1;

static uint32_t screen_w = 1280;
static uint32_t screen_h = 720;

static volatile int video_started = 0;
static volatile int audio_started = 0;
static int cfg_audio_rate = 44100;
static int cfg_audio_channels = 2;

static pthread_mutex_t media_lock = PTHREAD_MUTEX_INITIALIZER;

static void send_to_itron(uint8_t sub_id, utron_tx_evt_t evt_id, const void *payload, uint16_t payload_len)
{
    struct ipc_msg msg;
    memset(&msg, 0, sizeof(msg));
    msg.mtype = 1;

    uint16_t magic = 0xA55A;
    uint16_t len = (payload_len > 0) ? (uint16_t)(8 + payload_len) : 0;
    memcpy(&msg.data[0], &magic, 2);
    msg.data[2] = 0x0E;
    msg.data[3] = sub_id;
    msg.data[4] = evt_id;
    msg.data[5] = 0x00;
    memcpy(&msg.data[6], &len, 2);

    if (payload && payload_len > 0 && payload_len <= 120)
        memcpy(&msg.data[8], payload, payload_len);

    if (msgsnd(q_itron_out, &msg, 128, 0) == -1)
        LOG_RED("msgsnd failed");
}

static void send_ack_to_itron(utron_ack_evt_t evt_id)
{
    uint8_t ok = 1;
    send_to_itron(0xFF, evt_id, &ok, 1);
}

static void send_connect_status(uint8_t sts)
{
    // 0 - No Device Connected
    // 1 - Loading...
    // 2 - Loading...
    // 3 - (пусто)
    // 4 - ?
    send_to_itron(0x00, T_TX_CONNECT_STATUS, &sts, 1);
}

static void send_ui_state(t_ui_state_t state, uint32_t percent)
{
    uint32_t payload[2] = {state, percent};
    send_to_itron(0x00, T_TX_UI_STATUS, payload, 8);
}

static void handle_input(const char *l)
{
    if (g_input_cb)
        g_input_cb(l);
}

static void handle_input_play(int playing)
{
    if (playing) {
        handle_input("K 126 1\n");
        handle_input("K 126 0\n");
    } else {
        handle_input("K 127 1\n");
        handle_input("K 127 0\n");
    }
}

void tron_set_cb(tron_input_cb_t input_cb, tron_screen_mode_cb_t screen_mode_cb)
{
    g_input_cb = input_cb;
    g_screen_mode_cb = screen_mode_cb;
}

void carlife_shim_video_open(void)
{
    if (video_started)
        return;

    struct
    {
        uint32_t es_format;
        uint8_t wait_idr_en;
        uint8_t reset_en;
        uint16_t pad;
    } cfg = {1, 0, 1, 0};

    int ret = p_VideoOutputStart(0, 0, 0, screen_w, screen_h, &cfg);
    LOG_GREEN("[VIDEO] VideoOutputStart(%u x %u) -> ret=%d", screen_w, screen_h, ret);

    if (ret == 1)
    {
        p_VideoSetMute(0);
        video_started = 1;
    }

    /* 1. Сообщаем iTRON разрешение видеопотока (evt 0x0F) — нужно для маппинга тача */
    uint32_t payload[2] = {screen_w, screen_h};
    send_to_itron(0x00, T_TX_VIDEO_RES, payload, 8);

    /* 2. Подтверждаем подключение (3 -> 4) и переходим в UIState = 6 */
    send_connect_status(3);
    send_connect_status(4);
    send_ui_state(T_UI_STATE_VIDEO_READY, 100);

    /* 3. Обязательные статусы после UIState = 6 (как в FUN_0000abbc): Navi(9)=0, VR(8)=0, Phone(5)=0 */
    uint8_t zero = 0;
    send_to_itron(0x00, T_TX_NAVI_STATUS, &zero, 1);
    send_to_itron(0x00, T_TX_VR_STATUS, &zero, 1);
    send_to_itron(0x00, T_TX_PHONE_STATUS, &zero, 1);
}

static int find_sc4(const uint8_t *b, size_t len, size_t from)
{
    if (len < from + 4)
        return -1;
    for (size_t i = from; i + 3 < len; ++i)
    {
        if (b[i] == 0 && b[i + 1] == 0 && b[i + 2] == 0 && b[i + 3] == 1)
            return (int)i;
    }
    return -1;
}

typedef int (*fn_AudioWaveOutputStart)(uint32_t ch, uint32_t rate, uint32_t depth, uint32_t channels);
typedef uint32_t (*fn_AudioWaveOutputDataBySize)(uint32_t ch, const uint32_t *buf, uint32_t len, uint32_t flags);
typedef void (*fn_SetAudioWaveOutputVolume)(uint32_t ch, uint32_t vol);
typedef void (*fn_AudioWaveOutputStop)(uint32_t ch);

static fn_AudioWaveOutputStart p_AudioWaveOutputStart = NULL;
static fn_AudioWaveOutputDataBySize p_AudioWaveOutputDataBySize = NULL;
static fn_SetAudioWaveOutputVolume p_SetAudioWaveOutputVolume = NULL;
static fn_AudioWaveOutputStop p_AudioWaveOutputStop = NULL;

static void audio_focus_request(void)
{
    /* Сначала запрашиваем медиа-фокус */
    uint8_t mode = CL_AUDIO_MUSICOUT;
    send_to_itron(0x00, T_TX_AUDIO_OUT, &mode, 1);

    /* Сообщаем iTRON, что медиаплеер играет (plySts = 1) */
    uint8_t play_sts = 1;
    send_to_itron(0x00, T_TX_MUSIC_STATUS, &play_sts, 1);

    LOG_GREEN("Requested audio focus");
}

static void audio_focus_release()
{
    uint8_t end_type = CL_AUDIO_MUSICOUTEND;
    send_to_itron(0x00, T_TX_AUDIO_OUT, &end_type, 1);

    uint8_t play_sts = 0;
    send_to_itron(0x00, T_TX_MUSIC_STATUS, &play_sts, 1);

    LOG_GREEN("Realeasing audio focus");
}

static void start_audio_layer(void)
{
    pthread_mutex_lock(&media_lock);
    if (!audio_started)
    {
        int ret = p_AudioWaveOutputStart(0, (uint32_t)cfg_audio_rate, 16, (uint32_t)cfg_audio_channels);
        // p_SetAudioWaveOutputVolume(0, 0xffffffff); работает и без этого!
        LOG_GREEN("WaveStart(ch=0, rate=%d, chs=%d) -> ret=%d",
               cfg_audio_rate, cfg_audio_channels, ret);
        if (ret == 1)
        {
            audio_started = 1;
            uint8_t unmute_trig = CL_AUDIO_BUF_READY;
            send_to_itron(0x00, T_TX_AUDIO_OUT, &unmute_trig, 1);
            LOG_GREEN("Sent evt 0x07 AUDIO_OUT -> CL_AUDIO_BUF_READY.");
        }
    }
    pthread_mutex_unlock(&media_lock);
}

static void stop_audio_layer(void)
{
    pthread_mutex_lock(&media_lock);
    if (audio_started)
    {
        p_AudioWaveOutputStop(0);
        audio_started = 0;
        LOG_GREEN("WaveStop(ch=0) -> ALSA released");
    }
    pthread_mutex_unlock(&media_lock);
}

static void *linkmgr_rx_thread(void *arg)
{
    (void)arg;
    struct ipc_msg msg;
    for (;;)
    {
        if (msgrcv(q_linkmgr_in, &msg, 128, 0, 0) != -1)
        {
            uint8_t event = msg.data[4];
            if (event == 0xAF)
                LOG_GREEN("LINKMGR - USB Arrived (0x%02X)", event);
            else if (event == 0xB1)
                LOG_GREEN("LINKMGR - USB Disconnected (0x%02X)", event);
            else
                LOG_GREEN("LINKMGR - evt=0x%02X", event);
        }
    }
    return NULL;
}

static void handle_itron_msg(const uint8_t *data)
{
    utron_rx_evt_t evt = data[4];
    char line[128];

    switch (evt)
    {
    case T_RX_HUINFO_OK:
    {
        LOG_GREEN("HUINFO received!");
        uint8_t shm_desc[20];
        memset(shm_desc, 0, sizeof(shm_desc));
        memcpy(shm_desc, &data[8], 16);
        uint32_t sz = 0x10;
        memcpy(&shm_desc[16], &sz, 4);

        uint8_t *shm = (uint8_t *)p_ISC_attach_mem(shm_desc);
        if (shm)
        {
            uint32_t w = 0, h = 0;
            memcpy(&w, shm + 512, 4);
            memcpy(&h, shm + 516, 4);
            LOG_GREEN("Screen Resolution = %u x %u", w, h);
            if (w > 0 && w <= 1920 && h > 0 && h <= 1080)
            {
                screen_w = w;
                screen_h = h;
            }
            p_ISC_detach_mem(shm_desc);
        }
        p_ISC_free_mem(shm_desc);
        break;
    }

    case T_RX_RUN_BACKGROUND: /* Если подключить тел в фоне */
    case T_RX_SET_START_MODE: /* При входе в приложение + SCREEN_ON */
    case T_RX_LAUNCH_APP:
    {
        LOG_GREEN("Enter Video Mode (evt=0x%02X)", evt);

        send_connect_status(4);
        send_ui_state(T_UI_STATE_VIDEO_READY, 100);
        break;
    }

    case T_RX_SCREEN_ON: /* зашли в приложение CP. */
    {
        LOG_GREEN("SCREEN_ON mode=%d", data[8]);
        send_ack_to_itron(T_ACK_SCREEN_ON);

        if (g_screen_mode_cb)
            g_screen_mode_cb(1);
        break;
    }

    case T_RX_AUDIO_ON: /* нажали на Mute или зашли в приложение CP */
    {
        uint8_t ch_mask = data[8];
        LOG_GREEN("AUDIO_ON (0x51, type=%d)", ch_mask);

        start_audio_layer();
        handle_input_play(1);

        if (ch_mask & ITRON_CH_MASK_MUSIC)
        {
            send_ack_to_itron(T_ACK_AUDIO_ON_CH1);
        }
        if (ch_mask & ITRON_CH_MASK_VR)
        {
            send_ack_to_itron(T_ACK_AUDIO_ON_CH4);
        }
        if (ch_mask & ITRON_CH_MASK_NAVI)
        {
            /* На будущее для подсказок навигации в aasdk */
        }
        break;
    }

    case T_RX_SCREEN_OFF: /* При нажатии на HOME и на событие T_TX_MODE_END_REQ. */
    {
        LOG_GREEN("SCREEN_OFF");
        send_ack_to_itron(T_ACK_SCREEN_OFF);

        if (g_screen_mode_cb)
            g_screen_mode_cb(0);
        break;
    }

    case T_RX_AUDIO_OFF: /* AudioOff от iTRON (уход в Радио / Флешку / выключение звука) */
    {
        uint8_t ch_mask = data[8];
        LOG_GREEN("AudioOff (0x54, ch_mask=%d)", ch_mask);

        stop_audio_layer();
        handle_input_play(0);

        if (ch_mask & ITRON_CH_MASK_MUSIC)
            send_ack_to_itron(T_ACK_AUDIO_OFF_CH1);
        if (ch_mask & ITRON_CH_MASK_VR)
            send_ack_to_itron(T_ACK_AUDIO_OFF_CH4);
        if (ch_mask & ITRON_CH_MASK_NAVI)
            send_ack_to_itron(T_ACK_AUDIO_OFF_CH2);
        break;
    }

    case T_RX_CONTROL_MUSIC: /* Unmute ACK */
    {
        LOG_GREEN("Mute event (0x57) ACK: %s", data[8] ? "MUTED" : "UNMUTED");
        break;
    }

    case T_RX_TOUCH:
    {
        int32_t x = 0, y = 0, act = 0;
        memcpy(&x, &data[8], 4);
        memcpy(&y, &data[12], 4);
        memcpy(&act, &data[16], 4);

        int down = (act == 0 || act == 1) ? 1 : 0;
        snprintf(line, sizeof(line), "touch %d %d %d\n", down, x, y);
        handle_input(line);
        // printf(line);
        break;
    }

    case T_RX_HARDKEY:
    {
        uint32_t key = 0;
        memcpy(&key, &data[8], 4);
        LOG_GREEN("HARDKEY code=0x%08X", key);

        switch (key)
        {
        case 0x0E: /* Back */
            handle_input("K 4 1\n");
            handle_input("K 4 0\n");
            break;
        case 0x0F: /* Previous */
            handle_input("K 88 1\n");
            break;
        case 0x10: /* Next */
            handle_input("K 87 1\n");
            break;
        case 0x100: /* VR */
            handle_input("K 231 1\n");
            handle_input("K 231 0\n");
            break;
        default:
            break;
        }
        break;
    }

    default:
        LOG_GREEN("Unhandled evt=0x%02X", evt);
        break;
    }
}

static int init_isc_symbols(void)
{
    const char *candidates[] = {"libisc.so", "libisc.so.0", "libipc.so", NULL};
    void *h_isc = NULL;
    for (int i = 0; candidates[i] != NULL; i++)
    {
        h_isc = dlopen(candidates[i], RTLD_NOW | RTLD_GLOBAL);
        if (h_isc)
            break;
    }
    void *sym_handle = h_isc ? h_isc : RTLD_DEFAULT;
    p_ISC_attach_mem = (fn_ISC_attach_mem)dlsym(sym_handle, "ISC_attach_mem");
    p_ISC_detach_mem = (fn_ISC_detach_mem)dlsym(sym_handle, "ISC_detach_mem");
    p_ISC_free_mem = (fn_ISC_free_mem)dlsym(sym_handle, "ISC_free_mem");

    return (p_ISC_attach_mem && p_ISC_detach_mem && p_ISC_free_mem) ? 0 : -1;
}

static volatile int g_shim_run = 0;
static pthread_t g_itron_tid, g_lm_tid;

static void *itron_rx_thread(void *arg)
{
    (void)arg;
    struct ipc_msg msg;
    while (g_shim_run)
    {
        if (msgrcv(q_itron_in, &msg, 128, 0, 0) != -1)
            handle_itron_msg(msg.data);
        else if (errno == EIDRM || errno == EINVAL)
            break;
    }
    return NULL;
}

void tron_init_msgs()
{
    q_itron_in = msgget(KEY_ITRON_TO_LINUX, 0666 | IPC_CREAT);
    q_itron_out = msgget(KEY_LINUX_TO_ITRON, 0666 | IPC_CREAT);
    q_linkmgr_in = msgget(KEY_LINKMGR_TO_CL, 0666 | IPC_CREAT);
}

void tron_ui_off(void)
{
   /* 1. Сброс аудиофокуса (Music, Navi, VR) */
    uint8_t aud_end[] = { 1, 3, 5 };
    for (int i = 0; i < 3; i++)
        send_to_itron(0x00, T_TX_AUDIO_OUT, &aud_end[i], 1);

    send_connect_status(0);
    send_ui_state(T_UI_STATE_NO_DEVICE, 0);
}


int carlife_shim_init(int audio_rate, uint8_t dbg_level)
{
    cfg_audio_rate = audio_rate;
    void *h_player = dlopen("libcplayer.so", RTLD_NOW | RTLD_GLOBAL);
    if (!h_player)
    {
        LOG_RED("dlopen libcplayer.so failed: %s\n", dlerror());
        return -1;
    }

    uint8_t *p_dbg = (uint8_t *)dlsym(h_player, "cap_dbg_level");
    if (p_dbg)
        *p_dbg = dbg_level;

    p_PlayerInit = (fn_PlayerInit)dlsym(h_player, "PlayerInit");
    p_VideoOutputStart = (fn_VideoOutputStart)dlsym(h_player, "VideoOutputStart");
    p_VideoOutputStop = (fn_VideoOutputStop)dlsym(h_player, "VideoOutputStop");
    p_VideoOutputData = (fn_VideoOutputData)dlsym(h_player, "VideoOutputData");
    p_VideoSetMute = (fn_VideoSetMute)dlsym(h_player, "VideoSetMute");

    p_AudioWaveOutputStart = (fn_AudioWaveOutputStart)dlsym(h_player, "AudioWaveOutputStart");
    p_AudioWaveOutputDataBySize = (fn_AudioWaveOutputDataBySize)dlsym(h_player, "AudioWaveOutputDataBySize");
    p_SetAudioWaveOutputVolume = (fn_SetAudioWaveOutputVolume)dlsym(h_player, "SetAudioWaveOutputVolume");
    p_AudioWaveOutputStop = (fn_AudioWaveOutputStop)dlsym(h_player, "AudioWaveOutputStop");

    if (!(p_PlayerInit && p_VideoOutputStart && p_VideoOutputStop && p_VideoOutputData && p_VideoSetMute && p_AudioWaveOutputStart && p_AudioWaveOutputDataBySize && p_SetAudioWaveOutputVolume && p_AudioWaveOutputStop))
        return -1;

    if (init_isc_symbols())
        return -1;

    p_PlayerInit();

    g_shim_run = 1;

    if (pthread_create(&g_lm_tid, NULL, linkmgr_rx_thread, NULL) != 0)
        return -1;
    if (pthread_create(&g_itron_tid, NULL, itron_rx_thread, NULL) != 0)
        return -1;

    send_to_itron(0x00, T_TX_HUINFO_REQ, NULL, 0);
    usleep(100000);

    send_connect_status(1);
    send_connect_status(4);
    send_ui_state(T_UI_STATE_CONNECTED_ANIM, 100);

    return 0;
}

void carlife_shim_exit_to_home(void)
{
    uint8_t dummy = 0;
    send_to_itron(0x00, T_TX_MODE_END_REQ, &dummy, 1);
}

int carlife_shim_video_write(const uint8_t *annexb, size_t len)
{
    if (!annexb || !len)
        return 0;

    int pos = find_sc4(annexb, len, 0);
    if (pos < 0)
        return p_VideoOutputData(annexb, len);

    while (pos >= 0)
    {
        int next = find_sc4(annexb, len, (size_t)pos + 4);
        size_t nal_len = (next >= 0) ? (size_t)(next - pos) : (len - (size_t)pos);
        int r = p_VideoOutputData(annexb + pos, nal_len);
        if (r < 0)
            return r;
        pos = next;
    }
    return 0;
}

void carlife_shim_audio_write(const void *pcm2048, size_t len)
{
    if (audio_started)
        p_AudioWaveOutputDataBySize(0, pcm2048, len, 0);
}

void carlife_shim_audio_focus_set(int playing)
{
    if (playing)
    {
        start_audio_layer();
        audio_focus_request();
    }
    else
    {
        stop_audio_layer();
        audio_focus_release();
    }
}

void carlife_shim_video_stop()
{
    pthread_mutex_lock(&media_lock);
    p_VideoSetMute(1);
    p_VideoOutputStop();
    pthread_mutex_unlock(&media_lock);
}
