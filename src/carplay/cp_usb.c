/* cp_usb.c — адаптация под Panasonic MN (/dev/iap2 + dwc3 + g_carplay.ko) */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/usbdevice_fs.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>
#include "cp.h"
#include "cp_usb.h"

static int g_iap2_fd = -1;
static int g_detached_ticks = 0;

static int read_line(const char *path, char *buf, size_t sz)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return -1;
    ssize_t n = read(fd, buf, sz - 1);
    close(fd);
    if (n <= 0)
        return -1;
    buf[n] = '\0';
    char *nl = strchr(buf, '\n');
    if (nl)
        *nl = '\0';
    return 0;
}

static int write_str(const char *path, const char *val)
{
    int fd = open(path, O_WRONLY);
    if (fd < 0)
        return -1;
    ssize_t n = write(fd, val, strlen(val));
    close(fd);
    return n > 0 ? 0 : -1;
}

static int send_apple_role_switch(void)
{
    DIR *d = opendir("/sys/bus/usb/devices");
    if (!d)
        return -1;

    struct dirent *ent;
    int bus = -1, dev = -1;
    char vid[16], tmp[32], path[300];
    while ((ent = readdir(d)) != NULL) {
        if (ent->d_name[0] == '.')
            continue;
        snprintf(path, sizeof(path), "/sys/bus/usb/devices/%s/idVendor", ent->d_name);
        if (read_line(path, vid, sizeof(vid)) != 0 || strcasecmp(vid, "05ac") != 0)
            continue;
        snprintf(path, sizeof(path), "/sys/bus/usb/devices/%s/busnum", ent->d_name);
        if (read_line(path, tmp, sizeof(tmp)) != 0)
            continue;
        bus = atoi(tmp);
        snprintf(path, sizeof(path), "/sys/bus/usb/devices/%s/devnum", ent->d_name);
        if (read_line(path, tmp, sizeof(tmp)) != 0)
            continue;
        dev = atoi(tmp);
        break;
    }
    closedir(d);
    if (bus < 0 || dev < 0)
        return -ENODEV;

    snprintf(path, sizeof(path), "/dev/bus/usb/%03d/%03d", bus, dev);
    int fd = open(path, O_RDWR);
    if (fd < 0)
        return -errno;

    struct usbdevfs_ctrltransfer ctrl;
    memset(&ctrl, 0, sizeof(ctrl));
    ctrl.bRequestType = 0x40;
    ctrl.bRequest = 0x51;
    ctrl.timeout = 2000;
    int rc = ioctl(fd, USBDEVFS_CONTROL, &ctrl);
    close(fd);
    return rc < 0 ? -errno : 0;
}

static void ensure_iap2_devnode(void)
{
    struct stat st;
    if (stat("/dev/iap2", &st) == 0)
        return;
    FILE *f = fopen("/proc/devices", "r");
    if (!f)
        return;
    char line[128];
    int maj = -1;
    while (fgets(line, sizeof(line), f)) {
        if (strstr(line, "iap2") && sscanf(line, "%d", &maj) == 1 && maj > 0)
            break;
    }
    fclose(f);
    if (maj > 0)
        mknod("/dev/iap2", S_IFCHR | 0666, makedev(maj, 0));
}

static void restore_usb_host_mode(void)
{
    system("ip link set usb0 down 2>/dev/null || ifconfig usb0 down 2>/dev/null");
    system("rmmod g_carplay 2>/dev/null");
    unlink("/dev/iap2");
    system("rmmod dwc3 2>/dev/null");
    system("rmmod dwc3-gerdacd 2>/dev/null");
    system("insmod /lib/modules/3.14.79/kernel/drivers/usb/dwc3/dwc3-gerdacd.ko dwc3_host=1");
    system("insmod /lib/modules/3.14.79/kernel/drivers/usb/dwc3/dwc3.ko");
    write_str("/sys/class/gpio/gpio86/value", "1");
    write_str("/sys/class/gpio/gpio87/value", "0");
}

int usb_open(struct usb *u, unsigned wait_s)
{
    char state[64];
    memset(u, 0, sizeof(*u));
    g_detached_ticks = 0;

    if (read_line("/sys/class/udc/6c300000.dwc3/state", state, sizeof(state)) != 0 ||
        strcmp(state, "configured") != 0) {
        unsigned waited = 0;
        while (send_apple_role_switch() < 0) {
            if (wait_s && waited >= wait_s * 1000U) {
                say("usb: no Apple 05ac:* device found (wait_s=%u)", wait_s);
                return -1;
            }
            usleep(250000);
            waited += 250;
        }
        system("rmmod g_carplay g_iap2 g_iap2_usb3 g_zero 2>/dev/null");
        usleep(400000);
        write_str("/sys/class/gpio/gpio86/value", "0");
        write_str("/sys/class/gpio/gpio87/value", "0");
        system("rmmod panasonic_udc 2>/dev/null");
        system("rmmod dwc3 2>/dev/null");
        system("rmmod dwc3-gerdacd 2>/dev/null");
        system("insmod /lib/modules/3.14.79/kernel/drivers/usb/dwc3/dwc3-gerdacd.ko dwc3_host=0");
        system("insmod /lib/modules/3.14.79/kernel/drivers/usb/dwc3/dwc3.ko");
        system("insmod /lib/modules/3.14.79/kernel/drivers/usb/gadget/g_carplay.ko "
               "idVendor=0x04da idProduct=0x1234 bcdDevice=0x0250 "
               "iManufacturer=\"Panasonic\" iProduct=\"CarPlay\" iSerialNumber=\"00000001\" "
               "dev_addr=02:11:22:33:44:55 host_addr=02:11:22:33:44:56 qmult=5");
        ensure_iap2_devnode();
        write_str("/proc/sys/net/ipv6/conf/usb0/disable_ipv6", "0");
        system("killall udhcpd 2>/dev/null");
        system("ifconfig usb0 192.168.50.1 netmask 255.255.255.0 up 2>/dev/null");
        system("printf 'start 192.168.50.2\\nend 192.168.50.10\\ninterface usb0\\nopt subnet 255.255.255.0\\nopt router 192.168.50.1\\nopt lease 86400\\nlease_file /tmp/udhcpd.leases\\n' > /tmp/udhcpd.conf && : > /tmp/udhcpd.leases && udhcpd /tmp/udhcpd.conf");

        int ok = 0;
        for (int i = 0; i < 40; ++i) {
            if (read_line("/sys/class/udc/6c300000.dwc3/state", state, sizeof(state)) == 0 &&
                strcmp(state, "configured") == 0) {
                ok = 1;
                break;
            }
            usleep(100000);
        }
        if (!ok) {
            say("usb: timeout waiting for configured (last state='%s')", state);
            restore_usb_host_mode();
            return -1;
        }
    } else {
        ensure_iap2_devnode();
    }

    g_iap2_fd = open("/dev/iap2", O_RDWR);
    if (g_iap2_fd < 0) {
        say("usb: open /dev/iap2: %s", strerror(errno));
        restore_usb_host_mode();
        return -1;
    }

    u->mux_in.in = 1;
    u->mux_out.in = 0;
    u->mux_in.interrupt = 0;
    u->mux_out.interrupt = 0;
    u->ncm_in.interrupt = 1;
    u->ncm_out.interrupt = 1;
    u->ncm_int.interrupt = 1;
    const unsigned char mac[6] = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x55 };
    memcpy(u->mac, mac, 6);
    u->have_mac = 1;
    u->ncm_ctrl = 1; // важно!
    return 0;
}

int usb_xfer(struct usb_pipe *p, void *data, unsigned n, unsigned ms, unsigned *actual)
{
    if (p->interrupt) {
        usleep(50000);
        return ETIMEDOUT;
    }
    if (actual)
        *actual = 0;
    if (g_iap2_fd < 0)
        return ENODEV;

    struct pollfd pfd = { .fd = g_iap2_fd, .events = p->in ? POLLIN : POLLOUT };
    int r = poll(&pfd, 1, ms ? (int)ms : -1);
    if (r == 0)
        return ETIMEDOUT;
    if (r < 0)
        return errno;
    if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL))
        return EIO;

    ssize_t k = p->in ? read(g_iap2_fd, data, n) : write(g_iap2_fd, data, n);
    if (k < 0) {
        p->status = (unsigned)errno;
        return errno;
    }
    p->actual = (unsigned)k;
    p->status = 0;
    if (actual)
        *actual = (unsigned)k;
    return 0;
}

int usb_gone(void)
{
    static long long last_ms = 0;
    static int last_rc = -999;
    static char last_state[64] = "";

    if (g_iap2_fd < 0)
        return 0;

    long long now = ms_now();
    if (now - last_ms < 500)
        return 0;
    last_ms = now;

    char state[64] = "";
    int rc = read_line("/sys/class/udc/6c300000.dwc3/state", state, sizeof(state));
    if (rc != last_rc || strcmp(state, last_state) != 0) {
        say("usb_gone() rc=%d state=%s", rc, state);
        last_rc = rc;
        snprintf(last_state, sizeof(last_state), "%s", state);
    }

    if (rc != 0 || strcmp(state, "configured") != 0) {
        if (++g_detached_ticks >= 6) {
            say("usb: detached (rc=%d state=%s)", rc, state);
            return 1;
        }
    } else {
        g_detached_ticks = 0;
    }
    return 0;
}


void usb_close(struct usb *u)
{
    (void)u;
    if (g_iap2_fd >= 0) {
        close(g_iap2_fd);
        g_iap2_fd = -1;
    }
    restore_usb_host_mode();
}
