#include "carlife_apl.h"
#include "carlife_shim.h"

static volatile sig_atomic_t g_daemon_quit = 0;

static int read_sysfs_hex(const char *dev_name, const char *attr, unsigned int *val)
{
    char path[256], buf[32];
    snprintf(path, sizeof(path), "/sys/bus/usb/devices/%s/%s", dev_name, attr);
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    if (!fgets(buf, sizeof(buf), f))
    {
        fclose(f);
        return -1;
    }
    fclose(f);

    char *end = NULL;
    unsigned long v = strtoul(buf, &end, 16);
    if (end == buf) return -1;

    *val = (unsigned int)v;
    return 0;
}

/* Возвращает:
 * 0 — нет телефона
 * 1 — Apple iPhone (0x05ac) -> CarPlay
 * 2 — Google AOA (0x18d1 : 0x2d00, 0x2d01, 0x2d04, 0x2d05) -> Android Auto
 */
static int detect_usb_phone(void)
{
    DIR *d = opendir("/sys/bus/usb/devices");
    if (!d) return 0;

    int result = 0;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL)
    {
        /* Пропускаем скрытые файлы, корневые хабы (usb1..) и интерфейсы (3-1:1.0) */
        if (ent->d_name[0] == '.' || strncmp(ent->d_name, "usb", 3) == 0 || strchr(ent->d_name, ':') != NULL)
            continue;

        unsigned int vid = 0, pid = 0;
        if (read_sysfs_hex(ent->d_name, "idVendor", &vid) != 0)
            continue;

        /* Игнорируем внутренний накопитель Phison (0x13fe) */
        if (0x13fe == vid)
            continue;

        if (0x05ac == vid)
        {
            result = 1; /* Apple iPhone */
            break;
        }

        if (0x18d1 == vid && read_sysfs_hex(ent->d_name, "idProduct", &pid) == 0)
        {
            if (0x2d00 == pid || 0x2d01 == pid || 0x2d04 == pid || 0x2d05 == pid)
            {
                result = 2; /* Android Auto (AOA) */
                break;
            }
        }
    }
    closedir(d);
    return result;
}

static void on_daemon_signal(int sig)
{
    (void)sig;
    g_daemon_quit = 1;
}

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IOLBF, 0);
    printf("[shim-daemon] started (pid=%d) built %s %s.\n", getpid(), __DATE__, __TIME__);

    signal(SIGPIPE, SIG_IGN);
    signal(SIGTERM, on_daemon_signal);
    signal(SIGINT, on_daemon_signal);

    tron_init_msgs();

    while (!g_daemon_quit)
    {
        int mode = detect_usb_phone(); /* 1 = CarPlay, 2 = Android Auto */
        if (mode == 0)
        {
            /* Телефон не подключён — ждём без нагрузки на CPU */
            usleep(300000); /* 300 мс */
            continue;
        }

        printf("[shim-daemon] device detected (mode=%d), forking worker...\n", mode);

        pid_t pid = fork();
        if (pid < 0)
        {
            perror("[shim-daemon] fork failed");
            sleep(1);
            continue;
        }

        if (pid == 0)
        {
            /* === ДОЧЕРНИЙ ПРОЦЕСС (ONE-SHOT ВОРКЕР) === */
            signal(SIGTERM, SIG_DFL);
            signal(SIGINT, SIG_DFL);

            char *worker_argv[2] = { argv[0], NULL };
            int rc = 1;
            if (mode == 1)
                rc = tron_carplay_main(1, worker_argv);
            else if (mode == 2)
                rc = tron_aa_main(1, worker_argv);

            _exit(rc);
        }

        /* === РОДИТЕЛЬСКИЙ ПРОЦЕСС (СУПЕРВИЗОР) === */
        int status = 0;
        while (waitpid(pid, &status, 0) < 0)
        {
            if (errno == EINTR)
            {
                if (g_daemon_quit)
                {
                    /* Если демону пришёл SIGTERM, корректно гасим дочерний процесс */
                    kill(pid, SIGTERM);
                    waitpid(pid, &status, 0);
                    break;
                }
                continue;
            }
            break;
        }

        printf("[shim-daemon] worker exited (status=%d), resetting resources\n", status);

        tron_ui_off();

        /* Небольшая пауза, чтобы ядро успело выгрузить g_carplay / очистить USB при выдёргивании кабеля */
        if (!g_daemon_quit)
            usleep(500000); /* 500 мс */
    }

    printf("[shim-daemon] stopped\n");
    return 0;
}
