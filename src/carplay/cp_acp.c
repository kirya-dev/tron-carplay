#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/i2c-dev.h>
#include <linux/i2c.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include "cp.h"

typedef int (*iauth_open_fn)(void);
typedef int (*iauth_close_fn)(int fd);
typedef int (*iauth_read_fn)(int fd, int rst, uint8_t reg, size_t len, uint8_t *buf, int retries);
typedef int (*iauth_write_fn)(int fd, int rst, uint8_t reg, size_t len, const uint8_t *buf, int retries);

static int g_fd = -1;
static int g_rst = 0; /* 0 -> 0x10, 1 -> 0x11 */
static void *g_dl = NULL;
static iauth_open_fn  g_fn_open  = NULL;
static iauth_close_fn g_fn_close = NULL;
static iauth_read_fn  g_fn_read  = NULL;
static iauth_write_fn g_fn_write = NULL;

static pthread_mutex_t g_m = PTHREAD_MUTEX_INITIALIZER;
static unsigned char g_cert[1280];
static unsigned g_certn;
static unsigned char g_version[4];

static int raw_i2c_xfer(int fd, struct i2c_msg *msg, int retries)
{
    struct i2c_rdwr_ioctl_data rdwr = { .msgs = msg, .nmsgs = 1 };
    if (retries <= 0)
        retries = 1;
    for (int i = 0; i < retries; ++i) {
        int rc = ioctl(fd, I2C_RDWR, &rdwr);
        if (rc >= 0)
            return rc;
        usleep(500);
    }
    return -1;
}

static int reg_read_retries(unsigned reg, unsigned char *out, unsigned n, int retries)
{
    uint8_t r = (uint8_t)reg;
    if (g_fn_read)
        return g_fn_read(g_fd, g_rst, r, n, out, retries) >= 0 ? 0 : -1;

    uint16_t addr = (g_rst == 0) ? 0x10 : 0x11;
    if (ioctl(g_fd, I2C_SLAVE, addr) < 0)
        return -1;

    struct i2c_msg wmsg = { .addr = addr, .flags = 0, .len = 1, .buf = &r };
    if (raw_i2c_xfer(g_fd, &wmsg, retries) < 0)
        return -1;

    struct i2c_msg rmsg = { .addr = addr, .flags = I2C_M_RD, .len = (uint16_t)n, .buf = out };
    return raw_i2c_xfer(g_fd, &rmsg, retries) >= 0 ? 0 : -1;
}

static int reg_read(unsigned reg, unsigned char *out, unsigned n)
{
    if (reg_read_retries(reg, out, n, 100) == 0)
        return 0;
    say("acp: read of register 0x%02x (%u bytes) failed: %s", reg, n, strerror(errno));
    return -1;
}

static int reg_write(unsigned reg, const unsigned char *data, unsigned n)
{
    if (n > 128)
        return -1;
    if (g_fn_write) {
        if (g_fn_write(g_fd, g_rst, (uint8_t)reg, n, data, 100) >= 0)
            return 0;
        say("acp: write of register 0x%02x failed", reg);
        return -1;
    }

    uint16_t addr = (g_rst == 0) ? 0x10 : 0x11;
    if (ioctl(g_fd, I2C_SLAVE, addr) < 0)
        return -1;

    uint8_t tmp[1 + 128];
    tmp[0] = (uint8_t)reg;
    memcpy(tmp + 1, data, n);

    struct i2c_msg wmsg = { .addr = addr, .flags = 0, .len = (uint16_t)(n + 1), .buf = tmp };
    if (raw_i2c_xfer(g_fd, &wmsg, 100) >= 0)
        return 0;
    say("acp: write of register 0x%02x failed: %s", reg, strerror(errno));
    return -1;
}

int acp_open(void)
{
    unsigned char n[2];
    unsigned i;
    int tries;

    pthread_mutex_lock(&g_m);
    if (g_fd >= 0) {
        pthread_mutex_unlock(&g_m);
        return 0;
    }

    const char *libs[] = { "/usr/lib/libiauth-i2c.so", "/data/lib/libiauth-i2c.so", NULL };
    for (i = 0; libs[i]; ++i) {
        g_dl = dlopen(libs[i], RTLD_NOW | RTLD_LOCAL);
        if (g_dl)
            break;
    }
    if (g_dl) {
        g_fn_open  = (iauth_open_fn)dlsym(g_dl, "iauth_i2c_open");
        g_fn_close = (iauth_close_fn)dlsym(g_dl, "iauth_i2c_close");
        g_fn_read  = (iauth_read_fn)dlsym(g_dl, "iauth_i2c_read");
        g_fn_write = (iauth_write_fn)dlsym(g_dl, "iauth_i2c_write");
        if (g_fn_open && g_fn_close && g_fn_read && g_fn_write) {
            g_fd = g_fn_open();
        } else {
            dlclose(g_dl);
            g_dl = NULL;
            g_fn_open = NULL;
            g_fn_close = NULL;
            g_fn_read = NULL;
            g_fn_write = NULL;
        }
    }
    if (g_fd < 0)
        g_fd = open("/dev/i2c-4", O_RDWR);
    if (g_fd < 0) {
        say("acp: /dev/i2c-4: %s", strerror(errno));
        goto fail;
    }

    int found = 0;
    for (int rst = 0; rst <= 1 && !found; ++rst) {
        g_rst = rst;
        for (tries = 0; tries < 3; ++tries) {
            if (!reg_read_retries(0x00, g_version, 4, 20) && g_version[0] != 0xff) {
                found = 1;
                break;
            }
        }
    }
    if (!found)
        goto fail;

    say("acp: rst=%d (addr 0x%02x) version 0x%02x (%s), protocol %u.%u",
        g_rst, g_rst == 0 ? 0x10 : 0x11, g_version[0],
        g_version[0] == 0x03 ? "2.0B" : g_version[0] == 0x05 ? "2.0C" : g_version[0] == 0x07 ? "3.0" : "?",
        g_version[2], g_version[3]);

    if (reg_read(0x30, n, 2))
        goto fail;
    g_certn = get16(n);
    if (!g_certn || g_certn > sizeof(g_cert)) {
        say("acp: certificate length %u", g_certn);
        goto fail;
    }
    for (i = 0; i * 128 < g_certn; ++i) {
        unsigned chunk = g_certn - i * 128 < 128 ? g_certn - i * 128 : 128;
        if (reg_read(0x31 + i, g_cert + i * 128, chunk))
            goto fail;
    }
    say("acp: certificate %u bytes", g_certn);
    pthread_mutex_unlock(&g_m);
    return 0;

fail:
    if (g_fd >= 0) {
        if (g_fn_close) g_fn_close(g_fd);
        else close(g_fd);
        g_fd = -1;
    }
    if (g_dl) {
        dlclose(g_dl);
        g_dl = NULL;
    }
    g_fn_open = NULL;
    g_fn_close = NULL;
    g_fn_read = NULL;
    g_fn_write = NULL;
    pthread_mutex_unlock(&g_m);
    return -1;
}

int acp_cert(const unsigned char **cert, unsigned *n)
{
    if (acp_open())
        return -1;
    *cert = g_cert;
    *n = g_certn;
    return 0;
}

int acp_major(void)
{
    return g_version[2] ? g_version[2] : 2;
}

int acp_sign(const unsigned char *challenge, unsigned clen, unsigned char *sig, unsigned *slen)
{
    unsigned char b[2];
    unsigned i, status = 0, n;
    const long long t0 = ms_now();
    int r = -1;

    if (clen == 0 || clen > 128 || acp_open())
        return -1;
    pthread_mutex_lock(&g_m);
    put16(b, clen);
    if (reg_write(0x20, b, 2) || reg_write(0x21, challenge, clen))
        goto out;
    b[0] = 1;
    if (reg_write(0x10, b, 1))
        goto out;
    for (i = 0; i < 250; ++i) {
        usleep(20000);
        if (reg_read_retries(0x10, b, 1, 10) == 0) {
            status = b[0];
            if ((status & 0x70) == 0x10 || (status & 0x80))
                break;
        }
    }
    if ((status & 0x70) != 0x10) {
        say("acp: signing ended with status 0x%02x after %lld ms", status, ms_now() - t0);
        if (reg_read_retries(0x05, b, 1, 10) == 0)
            say("acp: error code 0x%02x", b[0]);
        goto out;
    }
    if (reg_read(0x11, b, 2))
        goto out;
    n = get16(b);
    if (n == 0 || n > 128 || reg_read(0x12, sig, n))
        goto out;
    *slen = n;
    say("acp: signed %u bytes in %lld ms", clen, ms_now() - t0);
    r = 0;
out:
    pthread_mutex_unlock(&g_m);
    return r;
}
