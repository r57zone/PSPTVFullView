/* PSP TV FullView 1.0
 * Stretches PSP games and homebrew to (nearly) the full TV screen.
 * Firmware 6.60/6.61, 480i TV output.
 *
 * Calls the firmware's own LCD controller scaler before the game switches
 * the video mode, then adjusts the scaler window to the configured size.
 * The scaler function and preset number were learned from
 * mayuta212/PSP-TV-Fullscreen.

 */
#include <pspkernel.h>
#include <pspsysmem_kernel.h>
#include <systemctrl.h>
#include <pspctrl.h>
#include <psputilsforkernel.h>
#include <pspintrman_kernel.h>
#include <string.h>
#include <stdarg.h>

PSP_MODULE_INFO("PSPTVFullView", 0x1000, 1, 0);

static const char *path = "ms0:/fullview.txt";
static volatile int running = 1;
static int cfg_log;
static SceUID thid = -1;

/* Tiny formatter: the kernel libc has no vsnprintf. Supports %s %d %X %0NX. */
static void format(char *out, unsigned cap, const char *f, va_list ap)
{
    unsigned n = 0;
    while (*f && n + 1 < cap) {
        if (*f != '%') { out[n++] = *f++; continue; }
        unsigned width = 0;
        for (f++; *f >= '0' && *f <= '9'; f++)
            width = width * 10 + (*f - '0');
        if (*f == 's') {
            const char *s = va_arg(ap, const char *);
            while (*s && n + 1 < cap) out[n++] = *s++;
        } else {
            unsigned v = va_arg(ap, unsigned), base = *f == 'X' ? 16 : 10, c = 0;
            char d[16];
            if (*f == 'd' && (int)v < 0 && n + 1 < cap) { out[n++] = '-'; v = 0u - v; }
            do { d[c++] = "0123456789ABCDEF"[v % base]; v /= base; } while (v);
            while (width > c && n + 1 < cap) { out[n++] = '0'; width--; }
            while (c && n + 1 < cap) out[n++] = d[--c];
        }
        if (*f) f++;
    }
    out[n] = 0;
}

/* Open/close per line, so the log survives a crash or power off. */
static void logf_(const char *fmt, ...)
{
    char buf[256];
    va_list ap;
    if (!cfg_log)
        return;
    va_start(ap, fmt);
    format(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    SceUID fd = sceIoOpen(path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_APPEND, 0777);
    if (fd >= 0) {
        sceIoWrite(fd, buf, strlen(buf));
        sceIoClose(fd);
    }
}

#define REG(off) (*(volatile unsigned *)(0xBE140000 + (off)))
#define PRESET_16_9 5   /* 698x480: the whole visible picture */

typedef int (*PresetFn)(int);
typedef int (*GetModeFn)(int *, int *, int *);

/* Search the export tables of all loaded modules for lib/nid. */
static unsigned find_export(const char *lib, unsigned nid, const char **owner)
{
    SceModule *m = sceKernelFindModuleByName("sceSystemMemoryManager");
    for (; (unsigned)m >= 0x88000000; m = m->next) {
        unsigned char *p = m->ent_top, *end = p + m->ent_size;
        while (p && p < end) {
            SceLibraryEntryTable *e = (SceLibraryEntryTable *)p;
            if (!e->len)
                break;
            unsigned *t = e->entrytable, count = e->stubcount + e->vstubcount, i;
            if (e->libname && !strcmp(e->libname, lib))
                for (i = 0; i < e->stubcount; i++)
                    if (t[i] == nid) {
                        *owner = m->modname;
                        return t[count + i];
                    }
            p += e->len * 4;
        }
    }
    return 0;
}

static GetModeFn get_mode;
static const char *owner = "-", *status = "not run";
static unsigned preset_func;
static int preset_result = -1;

/* Runs inside module_start, before the game gets control: no file access here. */
static void select_scaler(void)
{
    int model = sceKernelGetModel();
    unsigned fw = sceKernelDevkitVersion();
    preset_func = find_export("sceLcdc_driver", 0x451FE1A1, &owner);
    get_mode = (GetModeFn)sctrlHENFindFunction("sceDisplay_Service",
                                               "sceDisplay_driver", 0xDEA197D4);
    if (model == 0 || (fw != 0x06060110 && fw != 0x06060010)) {
        status = "skipped: model or firmware";
        return;
    }
    if (!preset_func || !get_mode) {
        status = "skipped: function not found";
        return;
    }
    int mode = -1, w = 0, h = 0;
    get_mode(&mode, &w, &h);
    /* Only touch the TV controller while TV out is active. */
    if (mode != 0xD1) {
        status = "skipped: not in 480i menu mode D1";
        return;
    }
    if (REG(0x100) != 3 || REG(0x11C) != 720 || REG(0x12C) != 503) {
        status = "skipped: unexpected TV timing";
        return;
    }
    preset_result = ((PresetFn)preset_func)(PRESET_16_9);
    status = "preset called";
}

#define CFG "ms0:/seplugins/fullview.ini"
enum { MODE_169, MODE_43, MODE_MAX, MODE_ORIG, MODE_COUNT };
static const char *const mode_name[] = { "16:9", "4:3", "max", "original" };
static int cfg_w, cfg_h, cfg_x, cfg_y, cfg_mode, cfg_max, cfg_orig, cfg_delay;
static unsigned cfg_keys;
static int need_cfg;

#define KEYS_DEFAULT (PSP_CTRL_LTRIGGER | PSP_CTRL_RTRIGGER | PSP_CTRL_VOLDOWN)

static void set_defaults(void)
{
    cfg_w = 656;
    cfg_h = 448;
    cfg_x = cfg_y = 0;
    cfg_mode = MODE_169;
    cfg_max = cfg_orig = cfg_delay = cfg_log = 0;
    cfg_keys = KEYS_DEFAULT;
}

static const struct { const char *name; unsigned bit; } key_names[] = {
    { "L", PSP_CTRL_LTRIGGER }, { "R", PSP_CTRL_RTRIGGER },
    { "SELECT", PSP_CTRL_SELECT }, { "START", PSP_CTRL_START },
    { "UP", PSP_CTRL_UP }, { "DOWN", PSP_CTRL_DOWN },
    { "LEFT", PSP_CTRL_LEFT }, { "RIGHT", PSP_CTRL_RIGHT },
    { "TRIANGLE", PSP_CTRL_TRIANGLE }, { "CIRCLE", PSP_CTRL_CIRCLE },
    { "CROSS", PSP_CTRL_CROSS }, { "SQUARE", PSP_CTRL_SQUARE },
    { "NOTE", PSP_CTRL_NOTE }, { "SCREEN", PSP_CTRL_SCREEN },
    { "VOL_UP", PSP_CTRL_VOLUP }, { "VOL_DOWN", PSP_CTRL_VOLDOWN },
};
#define KEY_COUNT (sizeof(key_names) / sizeof(key_names[0]))

static int number(const char *v)
{
    int n = 0, sign = 1;
    if (*v == '-') {
        sign = -1;
        v++;
    }
    while (*v >= '0' && *v <= '9' && n < 10000)
        n = n * 10 + *v++ - '0';
    return sign * n;
}

/* "L+R+SELECT" -> button mask, 0 if a name is unknown */
static unsigned parse_keys(char *v)
{
    unsigned mask = 0, i;
    while (*v) {
        char *end = v;
        while (*end && *end != '+')
            end++;
        int more = *end == '+';
        *end = 0;
        for (i = 0; i < KEY_COUNT && strcmp(v, key_names[i].name); i++)
            ;
        if (i == KEY_COUNT)
            return 0;
        mask |= key_names[i].bit;
        v = end + more;
    }
    return mask;
}

static void setting(char *line)
{
    char *v = line;
    while (*v && *v != '=')
        v++;
    if (!*v)
        return;
    *v++ = 0;
    int n = number(v);
    if (!strcmp(line, "MODE")) {
        static const char *const upper[] = { "16:9", "4:3", "MAX", "ORIGINAL" };
        int i;
        for (i = 0; i < MODE_COUNT; i++)
            if (!strcmp(v, upper[i]))
                cfg_mode = i;
    } else if (!strcmp(line, "WIDTH")) {
        if (n >= 560 && n <= 720)
            cfg_w = n & ~1;
    } else if (!strcmp(line, "HEIGHT")) {
        if (n >= 384 && n <= 480)
            cfg_h = n & ~3;
    } else if (!strcmp(line, "OFFSETX")) {
        if (n >= -80 && n <= 80)
            cfg_x = n / 2 * 2;
    } else if (!strcmp(line, "OFFSETY")) {
        if (n >= -48 && n <= 48)
            cfg_y = n / 2 * 2;
    } else if (!strcmp(line, "MAXMODE")) {
        cfg_max = n != 0;
    } else if (!strcmp(line, "ORIGINALMODE")) {
        cfg_orig = n != 0;
    } else if (!strcmp(line, "KEYS")) {
        unsigned k = parse_keys(v);
        if (k)
            cfg_keys = k;
    } else if (!strcmp(line, "DELAY")) {
        if (n >= 0 && n <= 10000)
            cfg_delay = n;
    } else if (!strcmp(line, "LOG")) {
        cfg_log = n != 0;
    }
}

static int mode_enabled(int mode)
{
    return mode == MODE_MAX ? cfg_max : mode == MODE_ORIG ? cfg_orig : 1;
}

/* Lines "name=value"; spaces ignored, case does not matter, # = comment */
static void load_cfg(void)
{
    static char buf[2048];
    char line[64];
    set_defaults();
    SceUID fd = sceIoOpen(CFG, PSP_O_RDONLY, 0);
    if (fd < 0) {
        need_cfg = 1;
        return;
    }
    int n = sceIoRead(fd, buf, sizeof(buf)), i, len = 0, comment = 0;
    sceIoClose(fd);
    for (i = 0; i <= n; i++) {
        char c = i < n ? buf[i] : '\n';
        if (c == '\r' || c == '\n') {
            line[len] = 0;
            setting(line);
            len = comment = 0;
        } else if (c == '#') {
            comment = 1;
        } else if (!comment && c != ' ' && c != '\t' && len < 63) {
            line[len++] = c >= 'a' && c <= 'z' ? c - 32 : c;
        }
    }
    if (!mode_enabled(cfg_mode))
        cfg_mode = MODE_169;
}

static void append(char *out, unsigned cap, const char *fmt, ...)
{
    unsigned n = strlen(out);
    va_list ap;
    va_start(ap, fmt);
    format(out + n, cap - n, fmt, ap);
    va_end(ap);
}

static void save_cfg(void)
{
    static char b[2048];
    unsigned i, first = 1;
    b[0] = 0;
    append(b, sizeof(b), "# mode: 16:9, 4:3, max or original\r\nmode=%s\r\n", mode_name[cfg_mode]);
    append(b, sizeof(b), "# width 560-720, height 384-480\r\nwidth=%d\r\nheight=%d\r\n", cfg_w, cfg_h);
    append(b, sizeof(b), "# move the picture: -80..80 and -48..48\r\noffsetx=%d\r\noffsety=%d\r\n", cfg_x, cfg_y);
    append(b, sizeof(b), "# 1 = offer these modes in the menu\r\nmaxmode=%d\r\noriginalmode=%d\r\n", cfg_max, cfg_orig);
    append(b, sizeof(b), "# button combination to open the menu, joined with +\r\n"
           "# L R SELECT START UP DOWN LEFT RIGHT\r\n"
           "# TRIANGLE CIRCLE CROSS SQUARE\r\n"
           "# NOTE SCREEN VOL_UP VOL_DOWN\r\nkeys=");
    for (i = 0; i < KEY_COUNT; i++)
        if (cfg_keys & key_names[i].bit) {
            append(b, sizeof(b), "%s%s", first ? "" : "+", key_names[i].name);
            first = 0;
        }
    append(b, sizeof(b), "\r\n# 1 = write ms0:/fullview.txt\r\nlog=%d\r\n", cfg_log);
    append(b, sizeof(b), "# wait in ms after the game picture appears (0-10000)\r\ndelay=%d\r\n", cfg_delay);
    SceUID fd = sceIoOpen(CFG, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (fd < 0)
        return;
    sceIoWrite(fd, b, strlen(b));
    sceIoClose(fd);
}

/* ---- Scaler window --------------------------------------------------- */

static int original_active; /* we switched the scaler off */

/* Only true in the 480i game mode set up by the preset. */
static int scaler_ready(void)
{
    int mode = -1, w = 0, h = 0;
    get_mode(&mode, &w, &h);
    if (mode != 0x6D1 || REG(0x100) != 3 || REG(0x11C) != 720 || REG(0x12C) != 479)
        return 0;
    if (REG(0x180) == 1)
        return REG(0x184) == 480 && REG(0x188) == 272;
    return original_active && REG(0x180) == 0;
}

static int clamp(int v, int max)
{
    return v < 0 ? 0 : v > max ? max : v;
}

static int apply_window(void)
{
    static const unsigned short off[7] = {
        0x140, 0x144, 0x148, 0x14C, 0x194, 0x198, 0x180 };
    unsigned want[7];
    int i, changed = 0;
    if (cfg_mode == MODE_ORIG) {
        /* unscaled 480x272 in the centre, as without a plugin */
        want[0] = 103;
        want[1] = 120;
        want[2] = 480;
        want[3] = 272;
        want[4] = REG(0x194);
        want[5] = REG(0x198);
        want[6] = 0;
        original_active = 1;
    } else {
        int ow = cfg_mode == MODE_MAX ? 698 : cfg_w;
        int oh = cfg_mode == MODE_MAX ? 480 :
                 cfg_mode == MODE_43 ? (cfg_h * 3 / 4) & ~1 : cfg_h;
        int mx = cfg_mode == MODE_MAX ? 0 : cfg_x;
        int my = cfg_mode == MODE_MAX ? 0 : cfg_y;
        want[0] = clamp((480 - oh) / 2 + my, 480 - oh);
        want[1] = clamp((720 - ow) / 2 + mx, 720 - ow);
        want[2] = ow;
        want[3] = oh;
        /* Step values scaled from what the firmware sets for 698x480. */
        want[4] = (2812 * 698 / ow) & ~3u;
        want[5] = (2320 * 480 / oh) & ~3u;
        want[6] = 1;
    }
    for (i = 0; i < 7; i++)
        if (REG(off[i]) != want[i]) {
            REG(off[i]) = want[i];
            changed = 1;
        }
    return changed;
}

/* ---- Menu drawing ---------------------------------------------------- */

extern const unsigned char msx[]; /* 8x8 font from PSPSDK (libpspdebug) */

typedef int (*SetFrameFn)(int, void *, int, int, int);
typedef int (*GetFrameFn)(int, void **, int *, int *, int);
typedef unsigned (*InterceptFn)(unsigned, unsigned);
static GetFrameFn get_frame;
static InterceptFn set_intercept;

#define MENU_X 104
#define MENU_W 272
#define MENU_MAX_H 192

static unsigned bitmap[MENU_MAX_H][(MENU_W + 31) / 32];
static volatile int menu_h, menu_open;
static volatile unsigned hook_frames;

/* Text at double size into the 1 bit menu bitmap. */
static void text(int x, int y, const char *s)
{
    int c, r, i;
    for (c = 0; s[c] && x + c * 16 + 16 <= MENU_W; c++)
        for (r = 0; r < 16; r++)
            for (i = 0; i < 16; i++)
                if (msx[(unsigned char)s[c] * 8 + r / 2] & (128 >> (i / 2))) {
                    int px = x + c * 16 + i;
                    bitmap[y + r][px / 32] |= 1u << (px % 32);
                }
}

/* Copy the bitmap into a frame buffer, every pixel written once. Only black
 * and white are used, so the channel order of the format does not matter. */
static void blit(void *fb, int stride, int fmt)
{
    int x, y, h = menu_h, top = (272 - h) / 2;
    if (!fb || stride < 480 || stride > 1024 || fmt < 0 || fmt > 3)
        return;
    unsigned addr = (unsigned)fb & 0x1FFFFFFF;
    int bytes = fmt == 3 ? 4 : 2;
    for (y = 0; y < h; y++) {
        unsigned row = addr + ((top + y) * stride + MENU_X) * bytes;
        /* drop the game's cached lines, write cached, flush in bursts */
        void *p = (void *)(row | 0x80000000);
        sceKernelDcacheWritebackInvalidateRange(p, MENU_W * bytes);
        for (x = 0; x < MENU_W; x++) {
            int on = bitmap[y][x / 32] >> (x % 32) & 1;
            if (bytes == 4)
                ((unsigned *)p)[x] = on ? 0xFFFFFFFF : 0;
            else
                ((unsigned short *)p)[x] = on ? 0xFFFF : 0;
        }
        sceKernelDcacheWritebackInvalidateRange(p, MENU_W * bytes);
    }
}

static void redraw_current(void)
{
    void *fb = 0;
    int stride = 0, fmt = -1;
    if (get_frame && get_frame(2, &fb, &stride, &fmt, 0) >= 0)
        blit(fb, stride, fmt);
}

/* ---- Display hook: draw into every new game frame -------------------- */

static unsigned trampoline[4] __attribute__((aligned(64)));
static unsigned *hooked;

static int frame_hook(int pri, void *fb, int stride, int fmt, int sync)
{
    if (menu_open && pri == 2) {
        hook_frames++;
        blit(fb, stride, fmt);
    }
    return ((SetFrameFn)trampoline)(pri, fb, stride, fmt, sync);
}

static void flush_caches(void)
{
    sceKernelDcacheWritebackInvalidateAll();
    sceKernelIcacheInvalidateAll();
}

/* Installed from module_start, before the game runs. */
static void install_hook(void)
{
    unsigned *f = (unsigned *)sctrlHENFindFunction("sceDisplay_Service",
                                                   "sceDisplay_driver", 0x3E17FE8D);
    /* only patch the known 6.61 prologue (both words are position free) */
    if (!f || f[0] != 0x27BDFFE0 || f[1] != 0xAFB10004)
        return;
    trampoline[0] = f[0];
    trampoline[1] = f[1];
    trampoline[2] = 0x08000000 | (((unsigned)(f + 2) & 0x0FFFFFFF) >> 2);
    trampoline[3] = 0;
    int intr = sceKernelCpuSuspendIntr();
    f[0] = 0x08000000 | (((unsigned)frame_hook & 0x0FFFFFFF) >> 2);
    f[1] = 0;
    flush_caches();
    sceKernelCpuResumeIntr(intr);
    hooked = f;
}

static void remove_hook(void)
{
    if (!hooked)
        return;
    int intr = sceKernelCpuSuspendIntr();
    hooked[0] = trampoline[0];
    hooked[1] = trampoline[1];
    flush_caches();
    sceKernelCpuResumeIntr(intr);
    hooked = 0;
}

/* ---- Fallback: pause the game ---------------------------------------- */

static SceUID paused[64];
static int paused_count;

static void pause_game(void)
{
    static SceUID ids[64];
    int count = 0, i;
    paused_count = 0;
    if (sceKernelGetThreadmanIdList(SCE_KERNEL_TMID_Thread, ids, 64, &count) < 0)
        return;
    for (i = 0; i < count && i < 64; i++) {
        SceKernelThreadInfo info;
        memset(&info, 0, sizeof(info));
        info.size = sizeof(info);
        if (sceKernelReferThreadStatus(ids[i], &info) < 0 ||
            !(info.attr & PSP_THREAD_ATTR_USER) ||
            (info.status & PSP_THREAD_SUSPEND))
            continue;
        if (sceKernelSuspendThread(ids[i]) >= 0)
            paused[paused_count++] = ids[i];
    }
}

static void resume_game(void)
{
    while (paused_count)
        sceKernelResumeThread(paused[--paused_count]);
}

/* ---- Menu ------------------------------------------------------------ */

#define GAME_KEYS (PSP_CTRL_SELECT | PSP_CTRL_START | PSP_CTRL_UP | \
    PSP_CTRL_RIGHT | PSP_CTRL_DOWN | PSP_CTRL_LEFT | PSP_CTRL_LTRIGGER | \
    PSP_CTRL_RTRIGGER | PSP_CTRL_TRIANGLE | PSP_CTRL_CIRCLE | \
    PSP_CTRL_CROSS | PSP_CTRL_SQUARE | PSP_CTRL_HOME)

enum { PAGE_MAIN, PAGE_ADVANCED };
enum { M_MODE, M_WIDTH, M_HEIGHT, M_ADVANCED, M_CLOSE, M_COUNT };
enum { A_X, A_Y, A_MAX, A_ORIG, A_LOG, A_DELAY, A_DEFAULTS, A_BACK, A_COUNT };

static void build_menu(int page, int item)
{
    char line[20];
    int i, count = page == PAGE_MAIN ? M_COUNT : A_COUNT;
    memset(bitmap, 0, sizeof(bitmap));
    text(16, 8, page == PAGE_MAIN ? "PSP TV FullView" : "Advanced");
    for (i = 0; i < count; i++) {
        line[0] = i == item ? '>' : ' ';
        line[1] = 0;
        if (page == PAGE_MAIN) {
            if (i == M_MODE) append(line, 20, " Mode %s", mode_name[cfg_mode]);
            if (i == M_WIDTH) append(line, 20, " Width    %d", cfg_w);
            if (i == M_HEIGHT) append(line, 20, " Height   %d", cfg_h);
            if (i == M_ADVANCED) append(line, 20, " Advanced...");
            if (i == M_CLOSE) append(line, 20, " Save & close");
        } else {
            if (i == A_X) append(line, 20, " Offset X %d", cfg_x);
            if (i == A_Y) append(line, 20, " Offset Y %d", cfg_y);
            if (i == A_MAX) append(line, 20, " Max mode %s", cfg_max ? "on" : "off");
            if (i == A_ORIG) append(line, 20, " Original %s", cfg_orig ? "on" : "off");
            if (i == A_LOG) append(line, 20, " Log      %s", cfg_log ? "on" : "off");
            if (i == A_DELAY) append(line, 20, " Delay    %d", cfg_delay);
            if (i == A_DEFAULTS) append(line, 20, " Defaults");
            if (i == A_BACK) append(line, 20, " Back");
        }
        text(8, 36 + i * 18, line);
    }
    menu_h = 36 + count * 18 + 6;
}

static int step_value(int v, int step, int min, int max)
{
    v += step;
    return v < min || v > max ? v - step : v;
}

static unsigned read_buttons(void)
{
    SceCtrlData pad;
    memset(&pad, 0, sizeof(pad));
    if (sceCtrlPeekBufferPositive(&pad, 1) <= 0)
        return 0;
    return pad.Buttons & 0x00FFFFFF;
}

static void wait_release(unsigned mask)
{
    while (running && (read_buttons() & mask))
        sceKernelDelayThread(16 * 1000);
}

static void menu(void)
{
    int page = PAGE_MAIN, item = 0, open = 1;
    /* live menu needs the hook and input blocking, otherwise pause */
    int live = hooked && set_intercept;
    unsigned all = cfg_keys | GAME_KEYS, last;
    unsigned seen = hook_frames = 0;
    if (live)
        set_intercept(GAME_KEYS, 1); /* hide buttons from the game */
    else
        pause_game();
    build_menu(page, item);
    menu_open = 1;
    redraw_current();
    wait_release(all);
    last = read_buttons();
    while (running && open) {
        unsigned now = read_buttons(), hit = now & ~last;
        last = now;
        int step = hit & PSP_CTRL_RIGHT ? 1 : hit & PSP_CTRL_LEFT ? -1 : 0;
        int ok = hit & (PSP_CTRL_CROSS | PSP_CTRL_CIRCLE);
        int count = page == PAGE_MAIN ? M_COUNT : A_COUNT;
        if (hit & PSP_CTRL_UP)
            item = (item + count - 1) % count;
        if (hit & PSP_CTRL_DOWN)
            item = (item + 1) % count;
        if (page == PAGE_MAIN) {
            if (item == M_MODE && step) {
                do
                    cfg_mode = (cfg_mode + MODE_COUNT + step) % MODE_COUNT;
                while (!mode_enabled(cfg_mode));
            }
            if (item == M_WIDTH)
                cfg_w = step_value(cfg_w, step * 4, 560, 720);
            if (item == M_HEIGHT)
                cfg_h = step_value(cfg_h, step * 4, 384, 480);
            if (item == M_ADVANCED && ok) {
                page = PAGE_ADVANCED;
                item = 0;
            } else if (item == M_CLOSE && ok) {
                open = 0;
            }
        } else {
            int toggle = step || ok;
            if (item == A_X)
                cfg_x = step_value(cfg_x, step * 2, -80, 80);
            if (item == A_Y)
                cfg_y = step_value(cfg_y, step * 2, -48, 48);
            if (item == A_MAX && toggle)
                cfg_max = !cfg_max;
            if (item == A_ORIG && toggle)
                cfg_orig = !cfg_orig;
            if (item == A_LOG && toggle)
                cfg_log = !cfg_log;
            if (item == A_DELAY && toggle)
                cfg_delay = cfg_delay ? 0 : 3000;
            if (item == A_DEFAULTS && ok)
                set_defaults();
            if (item == A_BACK && ok) {
                page = PAGE_MAIN;
                item = M_ADVANCED;
            }
            if (!mode_enabled(cfg_mode))
                cfg_mode = MODE_169;
        }
        /* HOME or the menu combination close from anywhere */
        if ((hit & PSP_CTRL_HOME) ||
            ((now & cfg_keys) == cfg_keys && (hit & cfg_keys)))
            open = 0;
        if (hit) {
            build_menu(page, item);
            if (scaler_ready())
                apply_window();
        }
        /* redraw ourselves only for games that do not flip buffers */
        if (open && hook_frames == seen)
            redraw_current();
        seen = hook_frames;
        sceKernelDelayThread(30 * 1000);
    }
    menu_open = 0;
    wait_release(all);
    if (live)
        set_intercept(GAME_KEYS, 0);
    else
        resume_game();
    save_cfg();
}

static void buttons(void)
{
    static int down;
    int now = (read_buttons() & cfg_keys) == cfg_keys;
    if (now && !down && scaler_ready())
        menu();
    down = now;
}

static int worker(SceSize args, void *argp)
{
    load_cfg();
    if (need_cfg)
        save_cfg();
    if (cfg_log) {
        SceUID fd = sceIoOpen(path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
        if (fd >= 0)
            sceIoClose(fd);
    }
    logf_("PSP TV FullView 1.0\r\nmodel %d fw %08X\r\n", sceKernelGetModel(), sceKernelDevkitVersion());
    logf_("preset func %08X in %s\r\n", preset_func, owner);
    logf_("result: %s, return %X\r\n", status, preset_result);
    const char *tach_owner = "-";
    unsigned tach = find_export("sceSysreg_driver", 0xE2A5D1EE, &tach_owner);
    if (tach)
        logf_("tachyon %08X\r\n", ((unsigned (*)(void))tach)());
    logf_("config %d %d mode %s keys %X\r\n", cfg_w, cfg_h, mode_name[cfg_mode], cfg_keys);
    logf_("delay %d\r\n", cfg_delay);
    if (preset_result != 0 || !get_mode)
        return 0;
    get_frame = (GetFrameFn)sctrlHENFindFunction("sceDisplay_Service",
                                                 "sceDisplay_driver", 0xF338AAE0);
    set_intercept = (InterceptFn)sctrlHENFindFunction("sceController_Service",
                                                      "sceCtrl_driver", 0x7CA723DC);
    logf_("live menu: hook %d, input blocking %d\r\n", hooked != 0, set_intercept != 0);
    int lines = 0, waiting = 1, applied = -1;
    unsigned since = 0;
    while (running) {
        buttons();
        int ok = scaler_ready();
        /* The firmware put its own window back: wait again. */
        if (ok && !waiting && applied == cfg_mode && cfg_mode != MODE_MAX &&
            REG(0x148) == 698 && REG(0x14C) == 480)
            ok = 0;
        unsigned now = sceKernelGetSystemTimeLow();
        if (!ok) {
            waiting = 1;
            since = 0;
        } else if (waiting) {
            if (!since)
                since = now | 1;
            if (now - since >= (unsigned)cfg_delay * 1000)
                waiting = 0;
        }
        if (ok && !waiting)
            applied = cfg_mode;
        if (ok && !waiting && apply_window() && lines < 60) {
            lines++;
            sceKernelDelayThread(50 * 1000);
            logf_("t %d ms set %dx%d %s read %X %X %X %X %X %X\r\n",
                  sceKernelGetSystemTimeLow() / 1000,
                  cfg_w, cfg_h, mode_name[cfg_mode], REG(0x140), REG(0x144), REG(0x148),
                  REG(0x14C), REG(0x194), REG(0x198));
        }
        sceKernelDelayThread(16 * 1000);
    }
    return 0;
}

int module_start(SceSize args, void *argp)
{
    select_scaler();
    if (preset_result == 0)
        install_hook();
    thid = sceKernelCreateThread("FullView", worker, 0x11, 0x4000, 0, NULL);
    if (thid >= 0)
        sceKernelStartThread(thid, 0, NULL);
    return 0;
}

int module_stop(SceSize args, void *argp)
{
    running = 0;
    if (thid >= 0) {
        SceUInt timeout = 1000 * 1000;
        sceKernelWaitThreadEnd(thid, &timeout);
        sceKernelTerminateDeleteThread(thid);
    }
    menu_open = 0;
    remove_hook();
    return 0;
}
