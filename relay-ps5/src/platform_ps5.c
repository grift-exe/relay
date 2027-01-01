#include "platform.h"
#include "log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifdef __PROSPERO__
#include <dlfcn.h>
#include <ps5/kernel.h>
#include <sys/sysctl.h>
#endif

const char *platform_target(void)
{
    return "PS5";
}

const char *platform_state_dir(void)
{
    return "/data/relay-ps5";
}

void platform_firmware(char *out, size_t n)
{
#ifdef __PROSPERO__
    uint32_t fw = kernel_get_fw_version();
    snprintf(out, n, "%x.%02x", (fw >> 24) & 0xFF, (fw >> 16) & 0xFF);
#else
    if (n) out[0] = 0;
#endif
}

/* A process's name, as the PS5 kernel lays out kinfo_proc (the offsets BlueBird uses). Returns 1 if read. */
int platform_process_name(pid_t pid, char *out, size_t n)
{
#ifdef __PROSPERO__
    static unsigned char buf[4096];
    int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_PID, (int)pid };
    size_t sz = sizeof(buf);
    if (sysctl(mib, 4, buf, &sz, NULL, 0) != 0 || sz < 447 + 20) return 0;
    snprintf(out, n, "%.19s", (const char *)buf + 447);
    return out[0] != 0;
#else
    (void)pid;
    (void)out;
    (void)n;
    return 0;
#endif
}

void platform_payloads(jb_t *b)
{
    int known = 0, n = 0;
    jb_printf(b, "{\"ok\":true,\"names\":[");
#ifdef __PROSPERO__
    int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0 };
    size_t size = 0;
    unsigned char *buf = NULL;
    if (sysctl(mib, 4, NULL, &size, NULL, 0) == 0 && size > 0 && size < 8 * 1024 * 1024 && (buf = calloc(1, size += 65536)) != NULL &&
        sysctl(mib, 4, buf, &size, NULL, 0) == 0) {
        size_t o = 0;
        int len = 0;
        for (; o + sizeof(int) <= size; o += (size_t)len) {
            char name[20];
            memcpy(&len, buf + o, sizeof(len));
            if (len < 447 + 20 || (size_t)len > size - o) break;
            snprintf(name, sizeof(name), "%.19s", (const char *)buf + o + 447);
            /* The PS5's own programs are .self, .bin or bare names. A name is cut at 19 characters. */
            size_t l = strlen(name);
            if (l < 19 && (l < 5 || strcmp(name + l - 4, ".elf") != 0)) continue;
            if (l == 19 && strstr(name, "Sce") == name) continue;
            jb_printf(b, "%s", n++ ? "," : "");
            jb_str(b, name);
        }
        known = o == size;
    }
    free(buf);
#endif
    (void)n;
    jb_printf(b, "],\"known\":%s}", known ? "true" : "false");
}

/* Whether a process has this title ID, or with NULL that of any game or store app but this one. -1: not known. */
static int running(const char *title_id)
{
    int found = -1;
#ifdef __PROSPERO__
    /* title_id at 16 of 0x60 bytes: PS5Upload measured it (payload/include/app_info.h). The rest is room to spare. */
    static int (*info_of)(pid_t, void *);
    int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0 };
    size_t size = 0, o = 0;
    unsigned char *buf = NULL;
    if (!info_of) info_of = (int (*)(pid_t, void *))dlsym(RTLD_DEFAULT, "sceKernelGetAppInfo");
    if (info_of && sysctl(mib, 4, NULL, &size, NULL, 0) == 0 && size > 0 && size < 8 * 1024 * 1024 && (buf = calloc(1, size += 65536)) != NULL &&
        sysctl(mib, 4, buf, &size, NULL, 0) == 0) {
        int len = 0, apps = 0;
        found = 0;
        for (; !found && o + sizeof(int) <= size; o += (size_t)len) {
            unsigned char info[256];
            const char *id = (const char *)info + 16;
            pid_t pid;
            memcpy(&len, buf + o, sizeof(len));
            if (len < 447 + 20 || (size_t)len > size - o) break;
            memcpy(&pid, buf + o + 72, sizeof(pid));
            memset(info, 0, sizeof(info));
            if (info_of(pid, info) != 0) continue;
            if (info[16]) apps++;
            if (title_id ? !strncmp(id, title_id, 9) : (!strncmp(id, "PPSA", 4) || !strncmp(id, "CUSA", 4)) && strncmp(id, "PPSA98135", 9)) found = 1;
        }
        /* The home screen is always there: no app at all means that this could not be read */
        if (!found && (o != size || !apps)) found = -1;
    }
    free(buf);
#endif
    (void)title_id;
    return found;
}

int platform_title_running(const char *title_id)
{
    return running(title_id);
}

int platform_game_open(void)
{
    return running(NULL);
}

/* The rights OmniPad and BlueBird run with: the tile is registered through sceAppInstUtil, and
 * USB drives are written to */
void platform_elevate_rights(void)
{
#ifdef __PROSPERO__
    uint32_t fw = kernel_get_fw_version();
    uint8_t caps[16];
    memset(caps, 0xff, sizeof(caps));
    int a = kernel_set_ucred_authid(-1, 0x4800000000010003ULL);
    int c = kernel_set_ucred_caps(-1, caps);
    log_line("main: firmware %x.%02x, pid %d, rights raised (authid %s, caps %s)", (fw >> 24) & 0xFF, (fw >> 16) & 0xFF,
             (int)getpid(), a == 0 ? "ok" : "refused", c == 0 ? "ok" : "refused");
#endif
}

/* While there is work, the console is told that it is in use: it would go to rest mode by itself in
 * the middle of a long download */
void platform_keep_awake(void)
{
#ifdef __PROSPERO__
    static int (*tick)(void), (*reset)(void);
    static int looked, said;
    if (!looked) {
        looked = 1;
        tick = (int (*)(void))dlsym(RTLD_DEFAULT, "sceSystemServicePowerTick");
        reset = (int (*)(void))dlsym(RTLD_DEFAULT, "sceShellCoreUtilResetAutoPowerDownTimer");
    }
    int a = tick ? tick() : -1, b = reset ? reset() : -1;
    if (!said) {
        said = 1;
        log_line("main: keeping the console awake (power tick %s 0x%08x, timer reset %s 0x%08x)", tick ? "found" : "missing",
                 (unsigned)a, reset ? "found" : "missing", (unsigned)b);
    }
#endif
}

/* The call PS5Upload's Rest mode button makes (payload/src/runtime.c) */
int platform_rest(void)
{
#ifdef __PROSPERO__
    int (*rest)(void) = (int (*)(void))dlsym(RTLD_DEFAULT, "sceSystemStateMgrEnterStandby");
    return rest ? rest() : -1;
#else
    return -1;
#endif
}
