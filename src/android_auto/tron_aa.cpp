#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cerrno>
#include <vector>
#include <string>

#include <unistd.h>
#include <fcntl.h>
#include <dirent.h>
#include <signal.h>
#include <pthread.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <linux/usbdevice_fs.h>
#include <linux/usb/ch9.h>

#include "aa_session.hpp"

extern "C"
{
#include "..\carlife_shim\carlife_shim.h"
}

namespace
{
    static volatile sig_atomic_t g_aa_stop = 0;

    struct UsbAoaDevice
    {
        int fd;
        int iface;
        uint8_t ep_in;
        uint8_t ep_out;
        uint16_t max_pkt_out;
        int sock_fd;
    };

    static bool read_sysfs_line(const char *dev, const char *attr, char *buf, size_t sz)
    {
        char path[256];
        snprintf(path, sizeof(path), "/sys/bus/usb/devices/%s/%s", dev, attr);
        FILE *f = fopen(path, "r");
        if (!f)
            return false;
        bool ok = (fgets(buf, sz, f) != NULL);
        fclose(f);
        if (ok)
            buf[strcspn(buf, "\r\n")] = 0;
        return ok;
    }

    /* Поиск устройства 18d1:2d00..2d05 и извлечение Bulk IN / OUT эндпоинтов AOA */
    static bool open_aoa_usb(UsbAoaDevice &u)
    {
        memset(&u, 0, sizeof(u));
        u.fd = -1;
        u.iface = -1;

        DIR *d = opendir("/sys/bus/usb/devices");
        if (!d)
            return false;

        char dev_node[64] = {0};
        struct dirent *ent;
        while ((ent = readdir(d)) != NULL)
        {
            if (ent->d_name[0] == '.' || strncmp(ent->d_name, "usb", 3) == 0 || strchr(ent->d_name, ':'))
                continue;

            char vid[16], pid[16], bus[16], dev[16];
            if (!read_sysfs_line(ent->d_name, "idVendor", vid, sizeof(vid)))
                continue;
            if (!read_sysfs_line(ent->d_name, "idProduct", pid, sizeof(pid)))
                continue;

            if (strcasecmp(vid, "18d1") == 0 &&
                (strcasecmp(pid, "2d00") == 0 || strcasecmp(pid, "2d01") == 0 ||
                 strcasecmp(pid, "2d02") == 0 || strcasecmp(pid, "2d03") == 0 ||
                 strcasecmp(pid, "2d04") == 0 || strcasecmp(pid, "2d05") == 0))
            {
                if (read_sysfs_line(ent->d_name, "busnum", bus, sizeof(bus)) &&
                    read_sysfs_line(ent->d_name, "devnum", dev, sizeof(dev)))
                {
                    snprintf(dev_node, sizeof(dev_node), "/dev/bus/usb/%03d/%03d", atoi(bus), atoi(dev));
                    break;
                }
            }
        }
        closedir(d);

        if (!dev_node[0])
        {
            printf("[tron_aa] AOA device 18d1:2d0x not found in sysfs\n");
            return false;
        }

        u.fd = open(dev_node, O_RDWR);
        if (u.fd < 0)
        {
            printf("[tron_aa] open(%s) failed: %s\n", dev_node, strerror(errno));
            return false;
        }

        /* Читаем дескриптор устройства + активную конфигурацию из /dev/bus/usb */
        uint8_t desc[4096];
        ssize_t n = read(u.fd, desc, sizeof(desc));
        if (n <= (ssize_t)sizeof(struct usb_device_descriptor))
        {
            printf("[tron_aa] failed to read USB descriptors from %s\n", dev_node);
            close(u.fd);
            u.fd = -1;
            return false;
        }

        size_t pos = sizeof(struct usb_device_descriptor);
        int cur_iface = -1;
        bool cur_is_aoa = false;

        while (pos + 2 <= (size_t)n)
        {
            uint8_t len = desc[pos];
            uint8_t type = desc[pos + 1];
            if (len < 2 || pos + len > (size_t)n)
                break;

            if (type == USB_DT_INTERFACE && len >= sizeof(struct usb_interface_descriptor))
            {
                const struct usb_interface_descriptor *id = (const struct usb_interface_descriptor *)(desc + pos);
                cur_iface = id->bInterfaceNumber;
                /* AOA интерфейс: Vendor-Specific (0xFF/0xFF), исключаем ADB (SubClass 0x42) */
                cur_is_aoa = (id->bInterfaceClass == 0xFF && id->bInterfaceSubClass == 0xFF);
                if (cur_is_aoa)
                {
                    u.iface = cur_iface;
                    u.ep_in = 0;
                    u.ep_out = 0;
                }
            }
            else if (type == USB_DT_ENDPOINT && cur_is_aoa && len >= 7)
            {
                const struct usb_endpoint_descriptor *ep = (const struct usb_endpoint_descriptor *)(desc + pos);
                if ((ep->bmAttributes & USB_ENDPOINT_XFERTYPE_MASK) == USB_ENDPOINT_XFER_BULK)
                {
                    if (ep->bEndpointAddress & USB_DIR_IN)
                    {
                        u.ep_in = ep->bEndpointAddress;
                    }
                    else
                    {
                        u.ep_out = ep->bEndpointAddress;
                        u.max_pkt_out = ep->wMaxPacketSize ? (ep->wMaxPacketSize & 0x07FF) : 512;
                    }
                }
            }
            if (u.iface >= 0 && u.ep_in && u.ep_out)
                break;
            pos += len;
        }

        if (u.iface < 0 || !u.ep_in || !u.ep_out)
        {
            printf("[tron_aa] bulk endpoints not found on %s\n", dev_node);
            close(u.fd);
            u.fd = -1;
            return false;
        }

        /* Отключаем ядерный драйвер, если интерфейс занят, и захватываем интерфейс */
        struct usbdevfs_ioctl det;
        det.ifno = u.iface;
        det.ioctl_code = USBDEVFS_DISCONNECT;
        det.data = NULL;
        ioctl(u.fd, USBDEVFS_IOCTL, &det);

        int iface = u.iface;
        if (ioctl(u.fd, USBDEVFS_CLAIMINTERFACE, &iface) < 0)
        {
            printf("[tron_aa] USBDEVFS_CLAIMINTERFACE(%d) failed: %s\n", iface, strerror(errno));
            close(u.fd);
            u.fd = -1;
            return false;
        }

        printf("[tron_aa] opened %s (iface=%d, ep_in=0x%02x, ep_out=0x%02x)\n",
               dev_node, u.iface, u.ep_in, u.ep_out);
        return true;
    }

    static void close_aoa_usb(UsbAoaDevice &u)
    {
        if (u.fd >= 0)
        {
            if (u.iface >= 0)
                ioctl(u.fd, USBDEVFS_RELEASEINTERFACE, &(u.iface));
            ioctl(u.fd, USBDEVFS_RESET, 0);
            close(u.fd);
            u.fd = -1;
        }
    }

    /* Поток чтения из USB Bulk IN -> запись в socketpair для AASession */
    static void *usb_rx_thread(void *arg)
    {
        UsbAoaDevice *u = static_cast<UsbAoaDevice *>(arg);
        std::vector<uint8_t> buf(32768);

        while (!g_aa_stop)
        {
            struct usbdevfs_bulktransfer bulk;
            memset(&bulk, 0, sizeof(bulk));
            bulk.ep = u->ep_in;
            bulk.len = (unsigned int)buf.size();
            bulk.timeout = 500;
            bulk.data = &buf[0];

            int rc = ioctl(u->fd, USBDEVFS_BULK, &bulk);
            if (rc < 0)
            {
                if (errno == ETIMEDOUT || errno == EINTR)
                    continue;
                printf("[tron_aa] USB RX error: %s\n", strerror(errno));
                break;
            }
            if (rc == 0)
                continue;

            size_t off = 0;
            while (off < (size_t)rc && !g_aa_stop)
            {
                ssize_t w = write(u->sock_fd, &buf[off], (size_t)rc - off);
                if (w < 0)
                {
                    if (errno == EINTR)
                        continue;
                    g_aa_stop = 1;
                    break;
                }
                if (w == 0)
                {
                    g_aa_stop = 1;
                    break;
                }
                off += (size_t)w;
            }
        }

        g_aa_stop = 1;
        shutdown(u->sock_fd, SHUT_RDWR);
        return NULL;
    }

     static bool read_exact(int fd, uint8_t *dst, size_t len)
    {
        size_t off = 0;
        while (off < len && !g_aa_stop)
        {
            ssize_t r = read(fd, dst + off, len - off);
            if (r < 0)
            {
                if (errno == EINTR)
                    continue;
                return false;
            }
            if (r == 0)
                return false;
            off += (size_t)r;
        }
        return (off == len);
    }

    /* Поток чтения из AASession (socketpair) -> пофреймовая запись в USB Bulk OUT */
    static void *usb_tx_thread(void *arg)
    {
        UsbAoaDevice *u = static_cast<UsbAoaDevice *>(arg);
        std::vector<uint8_t> frame(65536);

        while (!g_aa_stop)
        {
            /* 1. Читаем базовый 4-байтовый заголовок AA-фрейма: [ch][flags][len_hi][len_lo] */
            if (!read_exact(u->sock_fd, &frame[0], 4))
                break;

            uint8_t flags = frame[1];
            uint16_t payload_len = ((uint16_t)frame[2] << 8) | frame[3];
            size_t hdr_len = ((flags & 0x03) == 0x01) ? 8 : 4;

            if (hdr_len == 8)
            {
                if (!read_exact(u->sock_fd, &frame[4], 4))
                    break;
            }

            size_t total_frame = hdr_len + payload_len;
            if (total_frame > frame.size())
                frame.resize(total_frame);

            if (payload_len > 0)
            {
                if (!read_exact(u->sock_fd, &frame[hdr_len], payload_len))
                    break;
            }

            /* 2. Отправляем ровно один AA-фрейм в USB Bulk OUT */
            size_t off = 0;
            while (off < total_frame && !g_aa_stop)
            {
                size_t chunk = total_frame - off;
                if (chunk > 16384)
                    chunk = 16384;

                struct usbdevfs_bulktransfer bulk;
                memset(&bulk, 0, sizeof(bulk));
                bulk.ep = u->ep_out;
                bulk.len = (unsigned int)chunk;
                bulk.timeout = 2000;
                bulk.data = &frame[off];

                int rc = ioctl(u->fd, USBDEVFS_BULK, &bulk);
                if (rc < 0)
                {
                    if (errno == EINTR)
                        continue;
                    printf("[tron_aa] USB TX error: %s\n", strerror(errno));
                    g_aa_stop = 1;
                    break;
                }
                off += (size_t)rc;
            }
        }

        g_aa_stop = 1;
        return NULL;
    }

    /* Контекст для коллбэков AASession -> carlife_shim */
    struct AaShimContext
    {
        nbt::AASession *session;
        std::vector<uint8_t> sps_pps;
        bool video_opened;
        bool sent_first_config;
    };

    static AaShimContext *g_ctx = NULL;

    static void on_codec_config(const uint8_t *data, size_t len, void *user)
    {
        AaShimContext *ctx = static_cast<AaShimContext *>(user);
        if (!data || !len)
            return;
        ctx->sps_pps.assign(data, data + len);
        ctx->sent_first_config = false;
        if (!ctx->video_opened)
        {
            carlife_shim_video_open();
            ctx->video_opened = true;
        }
        carlife_shim_video_write(data, len);
    }

    static void on_video_frame(uint32_t frame_num, std::vector<uint8_t> &frame_buf,
                               size_t offset, size_t len, uint64_t pts, void *user)
    {
        (void)frame_num;
        (void)pts;
        AaShimContext *ctx = static_cast<AaShimContext *>(user);
        if (!len || offset + len > frame_buf.size())
            return;

        if (!ctx->video_opened)
        {
            carlife_shim_video_open();
            ctx->video_opened = true;
        }

        const uint8_t *nal = &frame_buf[offset];
        /* Перед первым кадром или IDR (NAL type 5) гарантированно подкладываем SPS/PPS */
        bool is_idr = (len >= 5 && nal[0] == 0 && nal[1] == 0 && nal[2] == 0 && nal[3] == 1 && (nal[4] & 0x1F) == 5) ||
                      (len >= 4 && nal[0] == 0 && nal[1] == 0 && nal[2] == 1 && (nal[3] & 0x1F) == 5);

        if (!ctx->sps_pps.empty() && (!ctx->sent_first_config || is_idr))
        {
            carlife_shim_video_write(&ctx->sps_pps[0], ctx->sps_pps.size());
            ctx->sent_first_config = true;
        }

        carlife_shim_video_write(nal, len);
    }

    static void on_audio_frame(uint8_t channel, const uint8_t *pcm, size_t len, uint64_t pts, void *user)
    {
        (void)pts;
        (void)user;
        if (!pcm || !len)
            return;
        /* Канал 9 = основной медиапоток (48 kHz stereo s16le) */
        if (channel == 9)
        {
            carlife_shim_audio_write(pcm, len);
        }
    }

    static void on_audio_state(uint8_t channel, bool playing, uint32_t rate, uint32_t chs, void *user)
    {
        (void)user;
        printf("[tron_aa] audio ch=%u state=%s (%u Hz, %u ch)\n",
               channel, playing ? "PLAY" : "STOP", rate, chs);
        if (channel == 9)
            carlife_shim_audio_focus_set(playing);
    }

    static void on_session_ended(void *user)
    {
        (void)user;
        printf("[tron_aa] AASession ended\n");
        g_aa_stop = 1;
    }

    static void on_video_focus(bool focused, unsigned int reason, void *user)
    {
        (void)user;
        if (!focused) {
            carlife_shim_exit_to_home();
        }
    }

    static void on_video_focus_cb(int focused)
    {
        if (!g_ctx) return;

        g_ctx->session->postVideoFocus((bool)focused);
    }

    static void aa_input(const char *l)
    {
        if (!g_ctx) return;

        int down = 0, x = 0, y = 0;
        if (sscanf(l, "touch %d %d %d", &down, &x, &y) == 3) {
            static bool g_down = false;
            nbt::TouchEventOut ev = {};
            ev.n = 1;
            ev.p[0].x = x;
            ev.p[0].y = y;

            if (down != 0) {
                ev.action = g_down ? 2 : 0; /* 0 = ACTION_DOWN, 2 = ACTION_MOVED */
                g_down = true;
            } else {
                ev.action = 1;               /* 1 = ACTION_UP */
                g_down = false;
            }
            g_ctx->session->postTouchEvent(ev);
            return;
        }

        unsigned code = 0;
        if (sscanf(l, "K %u %d", &code, &down) == 2)
            g_ctx->session->postKeyEvent(code, down != 0);
    }
} // namespace

extern "C" int tron_aa_main(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    setvbuf(stdout, NULL, _IOLBF, 0);
    printf("[tron_aa] starting Android Auto session...\n");
    g_aa_stop = 0;

    setenv("NBT_AA_TLS_CERT", "/usr/share/aa_tls/cert.pem", 1);
    setenv("NBT_AA_TLS_KEY",  "/usr/share/aa_tls/key.pem",  1);
    setenv("NBT_AA_TLS_CA",   "/usr/share/aa_tls/ca.pem",   1);
    setenv("NBT_AA_TLS_PEER", "chain",                      1);

    setenv("NBT_CAR_MAKE",     "Honda",         1);
    setenv("NBT_CAR_MODEL",    "Display Audio", 1);
    setenv("NBT_CAR_YEAR",     "2022",          1);
    setenv("NBT_HU_MODEL",     "HU_HONDA_MN",   1);
    setenv("NBT_TOUCH_FWD",    "1",             1);

    setenv("NBT_VID_DPI",      "180",           1);
    setenv("NBT_VID_RES",      "2",             1); // 2 = 1280x720
    setenv("NBT_VID_INSETS",   "0,0,0,0",       1);
    setenv("NBT_SDR_DROP",     "2,4",           1);
    setenv("NBT_GUIDANCE_BT",  "0",             1);
    setenv("NBT_RX_TIMEOUT_S", "15",            1);

    if (carlife_shim_init(48000, 1) != 0)
    {
        printf("[tron_aa] carlife_shim_init failed\n");
        return 1;
    }
    UsbAoaDevice usb;
    if (!open_aoa_usb(usb))
    {
        return 1;
    }
    int sv[2] = {-1, -1};
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0)
    {
        printf("[tron_aa] socketpair failed: %s\n", strerror(errno));
        close_aoa_usb(usb);
        return 1;
    }
    usb.sock_fd = sv[0];
    pthread_t t_rx, t_tx;
    if (pthread_create(&t_rx, NULL, usb_rx_thread, &usb) != 0)
    {
        close(sv[0]);
        close(sv[1]);
        close_aoa_usb(usb);
        return 1;
    }
    if (pthread_create(&t_tx, NULL, usb_tx_thread, &usb) != 0)
    {
        g_aa_stop = 1;
        shutdown(sv[0], SHUT_RDWR);
        pthread_join(t_rx, NULL);
        close(sv[0]);
        close(sv[1]);
        close_aoa_usb(usb);
        return 1;
    }
    nbt::AASession session;
    AaShimContext ctx;
    g_ctx = &ctx;
    ctx.session = &session;
    ctx.video_opened = false;
    ctx.sent_first_config = false;
    session.setCodecConfigCallback(on_codec_config, &ctx);
    session.setVideoFrameCallback(on_video_frame, &ctx);
    session.setAudioFrameCallback(on_audio_frame, &ctx);
    session.setAudioStateCallback(on_audio_state, &ctx);
    session.setDisconnectCallback(on_session_ended, &ctx);
    session.setVideoFocusCallback(on_video_focus, &ctx);
    tron_set_cb(aa_input, on_video_focus_cb);
    if (!session.start(sv[1]))
    {
        printf("[tron_aa] AASession::start failed\n");
        g_aa_stop = 1;
    }
    else
        while (!g_aa_stop)
        {
            usleep(200000);
        }
    g_aa_stop = 1;
    session.stop();
    shutdown(sv[0], SHUT_RDWR);
    pthread_join(t_rx, NULL);
    pthread_join(t_tx, NULL);
    close(sv[0]);
    if (ctx.video_opened)
        carlife_shim_video_stop();
    carlife_shim_audio_focus_set(0);
    close_aoa_usb(usb);
    printf("[tron_aa] Android Auto worker finished\n");
    g_ctx = NULL;
    return 0;
}
