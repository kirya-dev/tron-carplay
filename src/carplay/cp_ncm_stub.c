/* cp_ncm_stub.c — заглушка user-space NCM для Linux (usb0 обслуживается ядром f_ncm) */
#include <stdio.h>
#include <string.h>

typedef int (*ncm_send_fn)(void* ctx, const unsigned char* block, unsigned n);

void ncm_pcap(const char *path)
{
    (void)path;
}

int ncm_start(const unsigned char mac[6], ncm_send_fn send, void *ctx)
{
    (void)mac;
    (void)send;
    (void)ctx;
    return 0;
}

void ncm_input(const unsigned char *data, unsigned n)
{
    (void)data;
    (void)n;
}

void ncm_counts(unsigned long long *in, unsigned long long *out)
{
    if (in)
        *in = 0;
    if (out)
        *out = 0;
}

const char *ncm_address(void)
{
    // мгновенный вовзврат. если тут происходит подвисание - то айфон дальше не коннектится.
    say("ncm_address: fe80::11:22ff:fe33:4455");
    return "fe80::11:22ff:fe33:4455";
}
