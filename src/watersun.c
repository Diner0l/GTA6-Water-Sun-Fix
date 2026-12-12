/* watersun.elf: GTA VI (PPSA38500, 01.002.001) fix for the sun path on water that ignores clouds. PS5 payload, runs as a
 * background daemon.
 *
 * The bug: the water lighting shaders (PS_ResolveDeferred_0..3_014141cf) get two values per pixel: .x = sun shadow
 * (it gates and scales the sun highlight) and .y = cloud cover toward the sun. The game uses .y only to widen the
 * highlight and never to dim it, so a full-strength sun path stays on the water when the sun is behind a cloud. Land
 * does not have this problem.
 * The fix: in each of the 4 shaders, one 8-byte instruction (an SDWA v_cmpx) is re-encoded as its 4-byte equivalent,
 * and the freed 4 bytes hold v_mul_f32 shadow, shadow, cloud. Under a clear sky (cloud = 1) nothing changes, and the
 * patch can only ever dim.
 *
 * What it does: every 5 s it looks for the GTA VI process (title id PPSA38500). Once the game has loaded, it scans
 * the game's GPU memory for the 4 shaders (32-byte signatures). At each site it checks the 8 original bytes, then
 * writes the dword at +4 first and the dword at +0 second (that order never leaves a mixed instruction that would
 * clobber the saved exec mask). It then keeps checking the sites, patches again after a game restart, and puts the
 * original bytes back while /data/watersun/disabled exists. Log: /data/watersun/watersun.log.
 * Anything it does not recognise exactly is left alone. */
#include <sys/types.h>
#include <sys/sysctl.h>
#include <sys/user.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>
#include <time.h>
#include <ps5/kernel.h>

#define VERSION "1.0.0"
#define DIR "/data/watersun"
#define LOGF DIR "/watersun.log"
#define OFF DIR "/disabled"
#define PORT 47110                       /* only used so that a second copy exits at once */

typedef struct { uint32_t app_id; uint64_t unknown1; uint32_t app_type; char title_id[10]; char unknown2[0x3c]; } app_info_t;
int sceKernelGetAppInfo(pid_t pid, app_info_t *info);
struct notification_request { unsigned char head[45]; char text[3075]; };
int sceKernelSendNotificationRequest(int, struct notification_request *, size_t, int);

typedef struct { const char *name, *sig, *orig, *patch; } site_def;
static const site_def DEFS[4] = {
    { "PS_ResolveDeferred_0", "6a068686030041d51207ae012404eabef900397c030006861e0088bf3f070806", "f900397c03000686", "112522108006327c" },
    { "PS_ResolveDeferred_1", "6a068686000041d52101ae010c04eabef900397c000006861e0088bf23010206", "f900397c00000686", "204340108000327c" },
    { "PS_ResolveDeferred_2", "6a068686050041d50f0bae013204eabef900397c050006861e0088bf0d0b0c06", "f900397c05000686", "0e1f1c10800a327c" },
    { "PS_ResolveDeferred_3", "6a068686000041d51101ae010604eabef900397c000006861e0088bf20010206", "f900397c00000686", "102320108000327c" },
};
static uint8_t SIG[4][32], ORIG[4][8], NEW[4][8];
#define MAXS 16
static struct { int k; uint64_t a; } sites[MAXS];
static int nsites;

static void logf_(const char *fmt, ...) {
    FILE *f = fopen(LOGF, "a"); if (!f) return;
    time_t t = time(0); struct tm tm; localtime_r(&t, &tm);
    fprintf(f, "%02d.%02d %02d:%02d:%02d ", tm.tm_mday, tm.tm_mon + 1, tm.tm_hour, tm.tm_min, tm.tm_sec);
    va_list ap; va_start(ap, fmt); vfprintf(f, fmt, ap); va_end(ap); fputc('\n', f); fclose(f);
}
static void notify(const char *text) {
    static struct notification_request r; memset(&r, 0, sizeof r);
    snprintf(r.text, sizeof r.text, "%s", text); sceKernelSendNotificationRequest(0, &r, sizeof r, 0);
}
static void hex(uint8_t *out, const char *s, int n) { for (int i = 0; i < n; i++) { unsigned v; sscanf(s + 2 * i, "%2x", &v); out[i] = (uint8_t)v; } }
static int exists(const char *p) { struct stat st; return stat(p, &st) == 0; }

static pid_t find_game(void) {
    int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0 }; size_t n = 0; pid_t found = 0;
    if (sysctl(mib, 4, NULL, &n, NULL, 0) || !n) return 0;
    n += 64 * 1024; char *buf = malloc(n); if (!buf) return 0;
    if (!sysctl(mib, 4, buf, &n, NULL, 0)) {
        for (char *p = buf; p < buf + n; ) {
            struct kinfo_proc *ki = (struct kinfo_proc *)p; if (ki->ki_structsize <= 0) break;
            /* Games run as "eboot.bin". On 13.60 this app-info layout puts the title id 4 bytes earlier than the
               SDK sample's struct, so look for "PPSA38500" anywhere in it. The real safety check is still the exact
               shader signatures and original bytes in scan(). */
            if (!strcmp(ki->ki_comm, "eboot.bin")) {
                app_info_t ai; memset(&ai, 0, sizeof ai); int gta = 0;
                if (!sceKernelGetAppInfo(ki->ki_pid, &ai))
                    for (size_t i = 0; i + 9 <= sizeof ai; i++) if (!memcmp((char *)&ai + i, "PPSA38500", 9)) { gta = 1; break; }
                static pid_t told; if (told != ki->ki_pid) { told = ki->ki_pid; logf_("game process %d: %s", ki->ki_pid, gta ? "GTA VI" : "another game, ignored"); }
                if (gta) { found = ki->ki_pid; break; }
            }
            p += ki->ki_structsize;
        }
    }
    free(buf); return found;
}

/* 0 = original, 1 = patched, -1 = anything else (left alone) */
static int site_state(pid_t pid, int k, uint64_t a) {
    uint8_t b[8]; if (kernel_proc_copyout(pid, (intptr_t)a, b, 8)) return -1;
    return !memcmp(b, ORIG[k], 8) ? 0 : !memcmp(b, NEW[k], 8) ? 1 : -1;
}
static int put4(pid_t pid, uint64_t a, const uint8_t *v) {
    uint8_t chk[4];
    if (kernel_proc_copyin(pid, v, (intptr_t)a, 4)) return -1;
    return kernel_proc_copyout(pid, (intptr_t)a, chk, 4) || memcmp(chk, v, 4) ? -1 : 0;
}
static int set_site(pid_t pid, int k, uint64_t a, int on) {
    int st = site_state(pid, k, a);
    if (st < 0) return -1;
    if (on && st == 0) { if (put4(pid, a + 4, NEW[k] + 4) || put4(pid, a, NEW[k])) return -1; }
    if (!on && st == 1) { if (put4(pid, a, ORIG[k]) || put4(pid, a + 4, ORIG[k] + 4)) return -1; }
    return site_state(pid, k, a) == on ? 0 : -1;
}

/* scan the GPU memory window first, then the whole range the game's GPU heaps use */
static int scan(pid_t pid) {
    static const uint64_t R[2][2] = { { 0x1068000000ull, 0x1076000000ull }, { 0x1060000000ull, 0x10F4C00000ull } };
    const size_t CH = 1 << 20; uint8_t *buf = malloc(CH + 32); int seen[4] = { 0 };
    if (!buf) return 0;
    nsites = 0;
    for (int r = 0; r < 2 && nsites < 4; r++) {
        for (uint64_t x = R[r][0]; x < R[r][1]; x += CH) {
            if (r == 1 && x >= R[0][0] && x < R[0][1]) continue;
            if (kernel_proc_copyout(pid, (intptr_t)x, buf, CH + 32)) {   /* the next MB may be unmapped */
                if (kernel_proc_copyout(pid, (intptr_t)x, buf, CH)) continue;
                memset(buf + CH, 0, 32);
            }
            for (size_t i = 0; i < CH; i += 4) {
                if (buf[i] != 0x6a || buf[i + 1] != 0x06) continue;
                for (int k = 0; k < 4; k++) {
                    /* signature = 16 bytes before the site, the 8 site bytes (original OR already fixed), 8 after */
                    if (memcmp(buf + i, SIG[k], 16) || memcmp(buf + i + 24, SIG[k] + 24, 8) ||
                        (memcmp(buf + i + 16, ORIG[k], 8) && memcmp(buf + i + 16, NEW[k], 8))) continue;
                    uint64_t a = x + i + 16; int st = site_state(pid, k, a);
                    if (st >= 0 && nsites < MAXS) { sites[nsites].k = k; sites[nsites].a = a; nsites++; seen[k] = 1; }
                    logf_("found %s at %#lx (%s)", DEFS[k].name, (unsigned long)a, st == 0 ? "original" : st == 1 ? "already fixed" : "unknown bytes, left alone");
                }
            }
        }
    }
    free(buf);
    return seen[0] + seen[1] + seen[2] + seen[3];
}

int main(void) {
    int one = 1, s = socket(AF_INET, SOCK_STREAM, 0); struct sockaddr_in sa; memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_INET; sa.sin_port = htons(PORT); sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    if (s < 0 || bind(s, (struct sockaddr *)&sa, sizeof sa) || listen(s, 1)) return 0;   /* already running */
    mkdir(DIR, 0777);
    for (int k = 0; k < 4; k++) { hex(SIG[k], DEFS[k].sig, 32); hex(ORIG[k], DEFS[k].orig, 8); hex(NEW[k], DEFS[k].patch, 8); }
    logf_("watersun " VERSION " started");
    pid_t cur = 0; time_t next_scan = 0, next_check = 0; int found = 0, applied = 0, off = 0, tries = 0;
    for (;;) {
        pid_t pid = find_game(); time_t now = time(0);
        if (pid != cur) {
            if (pid) logf_("GTA VI running (pid %d)", pid); else if (cur) logf_("GTA VI closed");
            cur = pid; next_scan = now + 20; found = applied = tries = 0; nsites = 0;
        }
        int want_off = exists(OFF);
        if (pid && !found && now >= next_scan) {
            found = scan(pid); tries++;
            logf_("scan %d: %d of 4 shaders found", tries, found);
            if (found < 4) { found = 0; next_scan = now + (tries < 30 ? 20 : 300); }
        }
        if (pid && found && (!applied || want_off != off || now >= next_check)) {
            int ok = 0, gone = 0;
            for (int i = 0; i < nsites; i++) {
                int st = site_state(pid, sites[i].k, sites[i].a);
                if (st < 0) { gone = 1; continue; }
                if (st != !want_off && set_site(pid, sites[i].k, sites[i].a, !want_off) == 0)
                    logf_("%s %s at %#lx", want_off ? "restored" : "fixed", DEFS[sites[i].k].name, (unsigned long)sites[i].a);
                ok += site_state(pid, sites[i].k, sites[i].a) == !want_off;
            }
            if (gone) { logf_("a shader moved: scanning again"); found = applied = 0; next_scan = now + 5; }
            else {
                if (!applied && !want_off && ok == nsites) { notify("Water sun fix: on"); logf_("all %d sites fixed", ok); }
                applied = 1; off = want_off;
            }
            next_check = now + 15;
        }
        sleep(5);
    }
}
