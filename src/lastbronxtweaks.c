/* LastBronxTweaks: fixes for Last Bronx (Sega AM3, PC CD, 1998), lb.exe.
 *
 * Frame rate. The game runs one logic step per turn of its main loop and has no frame limiter of its own (the display's
 * vertical sync was expected to pace it), so without one it runs far too fast. The mod holds every turn of the main
 * loop to exactly 1/60 s. This is not a setting: the game is wrong at any other rate.
 *
 * Two parts of the game measure time with a millisecond clock and would misread a 60 Hz loop, so they are patched:
 * - Frame Control "Auto" (the default) draws only every other frame once a frame takes 16 ms or more; the limit is
 *   raised to 25 ms.
 * - With the FPS display on and 35 fps or more, a second limiter drops turns of the loop that come less than 17 ms
 *   apart, which would halve the speed; it is skipped.
 *
 * Wide screen (INI Aspect):
 * - Wide3D = on (default): the 3D picture is drawn over the whole width; the 2D (HUD, menus) stays 4:3 in the middle.
 *   The game's rasterizer keeps a coverage mask of 1 bit per pixel, 80 bytes a row: it is moved to a bigger one of
 *   ours and the row size changed wherever it is used. See "wide 3D" below.
 * - The game is held to its 640x480 16-bit mode: the 320x240 and 8-bit modes (F4, options) are not used.
 * - Presentation = buffer (default): the screen keeps the desktop's size; the game gets our own W x 480 surface as its
 *   back buffer (W from the screen's shape), stretched to the screen before each Flip.
 * - Presentation = mode: the wide display mode closest in shape (864x486 or 768x480), without a surface of ours.
 * In both, the pointer Lock gives the game is moved to the middle, GDI drawing and the movie window follow, and the
 * rest is painted black. Aspect = 4:3 patches none of this.
 * - FieldOfView: the focal lengths the game hands its projection are scaled, and the sky panorama with them. The INI
 *   is read again when it changes.
 *
 * Addresses are of lb.exe (image base 0x400000, no relocations); details in docs/RESEARCH.md.
 */
#define COBJMACROS
#include <windows.h>
#include <mmsystem.h>
#include <ddraw.h>
#include <digitalv.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define VERSION "0.6.1"
#define SECTION "LastBronxTweaks"
#define INI_MAX 32768
#define GAME_RATE 60                 /* logic steps per second the game is made for */

#define ADDR_LOOP_CHECK 0x4AE1B3u    /* main loop, after the messages: cmp [1649D14h], ebp */
#define ADDR_AUTO_SKIP  0x474474u    /* Frame Control "Auto": cmp ecx, 10h (ms) */
#define ADDR_OWN_TIMING 0x4745E9u    /* fps display on and >= 35: jge to the game's millisecond limiter */

#define AUTO_SKIP_MS    25

/* wide screen */
#define ADDR_SET_MODE_START  0x41B7A2u   /* FUN_0041B760: the SetDisplayMode call with its arguments, 32 bytes */
#define ADDR_SET_MODE_CHANGE 0x41B963u   /* FUN_0041B8E0: the same for a mode change */
#define ADDR_READY_START     0x41B8BAu   /* FUN_0041B760 succeeded: mov eax, 1 */
#define ADDR_READY_CHANGE    0x41BA7Bu   /* FUN_0041B8E0 succeeded: mov eax, 1 */
#define ADDR_LOCKED          0x41BEFAu   /* FUN_0041BED0 locked the back buffer (esi = description): mov eax, 1 */
#define ADDR_PRESENT         0x41BAA0u   /* FUN_0041BAA0 (Flip): mov eax, [158EA60h] */
#define ADDR_MOVIE_MOVE_1    0x403899u   /* call [MoveWindow] of the AVI window */
#define ADDR_MOVIE_MOVE_2    0x4039BDu

#define ADDR_DDRAW      0x158EA44u   /* the game's IDirectDraw, primary surface and back buffer */
#define ADDR_PRIMARY    0x158EA48u
#define ADDR_BACK       0x158EA50u
#define ADDR_PALETTE    0x158EA54u   /* the palette of the 8-bit modes */
#define ADDR_MODE_OPTION_1   0x41C900u   /* mov ecx, [59B200h]: the screen mode chosen in the options, being applied */
#define ADDR_MODE_OPTION_2   0x41DA20u   /* the same, from the pause menu and F4 */
#define ADDR_MODE_SETTINGS   0x41DD0Eu   /* mov [59B200h], ecx: the mode read from the settings at start */
#define ADDR_SHUTDOWN        0x41BB10u   /* releases DirectDraw: mov eax, [0B47414h] */
#define ADDR_DROP_PRIMARY    0x41BAF0u   /* releases the primary surface (before a movie): mov eax, [158EA48h] */
#define ADDR_MOVIE_ID   0x2129320u   /* MCI device of the AVI being played */

/* wide 3D */
#define ADDR_3D_BASE         0x4AE3FEu   /* main loop, 16-bit drawing: mov ecx, [1649D04h] (view's x for the 3D) */
#define ADDR_VIEWPORT        0x433A21u   /* end of FUN_00433870 (clip rectangle and centre): call 43B8C0h */
#define ADDR_MASK_WINDOWS    0x475B70u   /* fills the mask and opens rectangles in it (ecx = list) */
#define ADDR_CLEAR_COUNT     0x4C769Bu   /* mov ecx, 2580h: the dwords of the mask cleared each frame */
#define ADDR_2D_MASK_1       0x489078u   /* FUN_00488F70, 2D drawn through the mask: mov [ebp-0Ch], offset mask */
#define ADDR_2D_MASK_2       0x489460u
#define ADDR_GAME_MASK       0xC4DCF0u
#define ADDR_VIEW_X          0x1649D04u
#define ADDR_VIEW_Y          0x1649D08u
#define ADDR_BASE_3D         0x1649CF0u  /* where the 3D is drawn, and its pitch */
#define ADDR_PITCH_3D        0x1649CF4u
#define ADDR_2D_VIEW_W       0xB47424u   /* view size: the 2D code clips to these */
#define ADDR_2D_VIEW_H       0xB47428u
#define ADDR_3D_VIEW_W       0x5BF4E0u   /* view width the 3D clippers and rasterizers use */
#define ADDR_MODE_INDEX      0x59B1FCu
#define ADDR_CLIP_X0         0x15A23ACu
#define ADDR_CLIP_X1         0x59FEB8u
#define ADDR_CENTRE_X        0xB479D0u
#define ADDR_CENTRE_XF       0x59FEC0u
#define VIEW_H               480         /* rows of the game's picture */
/* the sky and the pause screen */
#define ADDR_SKY_DRAW        0x488F70u   /* draws the sky panorama through the mask (fastcall x, y; image, flag) */
#define ADDR_SKY_WIDTH_1     0x48900Bu   /* in it, 16-bit: mov eax, [0B47424h], the width drawn */
#define ADDR_SKY_WIDTH_2     0x48901Cu
#define ADDR_SKY_VIEW_X      0x489081u   /* and mov eax, [1649D04h], where it starts */
#define ADDR_SKY_IMAGE       0x16C45A8u  /* the panorama: its pixels first */
#define ADDR_FILL_COLOUR     0x41C160u   /* fills the whole back buffer with the background colour */
#define ADDR_PAUSE_COPY      0x4AD801u   /* FUN_004AD800 copies the frame to dim it for the pause: mov eax, [1649CF0h] */
#define ADDR_PAUSE_KEPT      0x1649D10u  /* that copy, once made */
#define ADDR_PAUSED          0x1649CD4u
#define ADDR_PIXEL_FORMAT    0x5BF4F4u   /* 22Bh = 555 */

/* field of view */
#define ADDR_SET_FOCAL       0x433A30u   /* stdcall (float fx, float fy): the projection's focal lengths */
#define ADDR_CAMERA_FOCAL    0x415940u   /* stdcall (fx, fy): the fight and replay camera's; calls the above */
#define ADDR_SKY_MASK_STRIDE 80          /* bytes of a row of the game's own mask */
#define ADDR_SKY_IMAGE_W     0xAEEE50u
#define ADDR_SKY_IMAGE_H     0xAEEE54u
#define ADDR_SKY_ROWS        0xAEEE4Cu   /* rows of it on screen, and with what is filled below it */
#define ADDR_SKY_ALL_ROWS    0xAEEE48u
#define ADDR_STAGE_SKY       0xAEEE40u
#define ADDR_STAGE_STATE     0x20FFD10u
#define ADDR_CENTRE_Y        0xB479D4u
#define ADDR_2D_BASE         0x1615E58u  /* the surface as FUN_00488F70 has it, and its pitch */
#define ADDR_2D_PITCH        0x1615E5Cu
#define ADDR_INTERLACE       0x161A9A8u
#define FOCAL_GAME           512.0       /* the focal length of the game's normal view */
/* The sky is magnified about the middle row of the view (240), so a smaller focal length needs rows of the panorama
 * above the ones the game shows: with the factor f, 240 * (1 / f - 1) of them. The level camera has 317 above on the
 * stage measured (its panorama row at the top of the screen), and the stages' offsets take up to 70 of those. */
#define SKY_ROWS_ABOVE       240.0
#define WIDEST_FACTOR        (240.0 / (240.0 + SKY_ROWS_ABOVE))
#define NARROWEST_FACTOR     2.0         /* zooming in shows nothing new: a limit for sense only */

#define ADDR_MODE_W     0x59B1B8u    /* the mode the game asks for */
#define ADDR_MODE_H     0x59B1BCu
#define ADDR_MODE_BPP   0x59B1B4u

#define GAME_PTR(type, addr) (*(type *const volatile *)(addr))
#define GAME_INT(addr)       (*(const volatile int *)(addr))

static char g_logpath[MAX_PATH];

static char g_inipath[MAX_PATH];
static int g_wide_w, g_wide_h;       /* size of the wide picture the game draws into; 0 = picture left alone */
static int g_buffered;               /* INI Presentation = buffer: that picture is a surface of ours */
static int g_screen_w, g_screen_h;   /* the desktop, and the mode set in that case */
static int g_frame_w, g_frame_h;     /* size of the surface the game draws into now */
static int g_dx, g_dy;               /* where the game's 640x480 sits in it */
static int g_present;                /* the screen is in our mode: our surface is to be used */
static IDirectDrawSurface *g_own, *g_real;   /* our back buffer, and the flip chain's it stands in for */
static RECT g_src, g_dest;           /* the part of our surface shown, and where on the screen */
static int g_live;                   /* the game's surfaces exist: they may be drawn on */
static int g_visible_w;              /* columns of our surface that have the screen's shape */
static int g_wide3d;                 /* the 3D rasterizer is patched */
static int g_stride;                 /* bytes of a row of our coverage mask */
static unsigned char *g_mask;
static unsigned char *g_mask2d;      /* where FUN_00488F70 starts in it */
static int g_drew3d;                 /* this frame's sides belong to the 3D */
static int g_view_x_3d;              /* the view x the 3D base is made with */
static volatile int g_sky_w, g_sky_x; /* the width and view x FUN_00488F70 is to use */
static int g_sky_drawn;              /* this frame's sky has been drawn over the sides */
static volatile unsigned char g_filled;   /* this frame was filled with the background colour */
static int g_dimmed;                 /* the sides hold the dimmed picture of a pause */
static float g_zoom = 1.0f;          /* INI FieldOfView as a factor of the focal lengths; 1 = the screen's own view */
static FILETIME g_ini_time;
static int g_mark;                   /* INI MarkWideArea: paint the unused area blue */

static void Log(const char *fmt, ...)
{
    FILE *f = fopen(g_logpath, "a");
    va_list ap;
    if (!f) return;
    va_start(ap, fmt); vfprintf(f, fmt, ap); va_end(ap);
    fputc('\n', f);
    fclose(f);
}

static void CheckIni(void);

/* Called once per turn of the main loop: waits until this turn is due. The schedule is kept on the performance counter
 * with the division's remainder carried over, so it does not drift; a turn that is late by up to one frame is made up
 * by the next one, a longer stall (loading, a dragged window) starts the schedule again. */
__attribute__((used, force_align_arg_pointer))
static void __cdecl FrameLimit(void)
{
    static LONGLONG freq, due, rest;
    static DWORD report_start;
    static int frames, reports;
    LARGE_INTEGER t;
    LONGLONG step;

    if (!freq) {
        QueryPerformanceFrequency(&t);
        freq = t.QuadPart;
        timeBeginPeriod(1);          /* not in DllMain: winmm is the ASI loader itself */
        report_start = GetTickCount();
        Log("main loop reached, limiting to %d frames per second", GAME_RATE);
    }
    if (frames % GAME_RATE == 0)
        CheckIni();
    step = freq / GAME_RATE;
    QueryPerformanceCounter(&t);
    if (!due || t.QuadPart - due > step) {
        due = t.QuadPart;
        rest = 0;
    }
    while (t.QuadPart < due) {
        if (due - t.QuadPart > freq / 500)      /* more than 2 ms left: sleep, then spin */
            Sleep(1);
        else
            YieldProcessor();
        QueryPerformanceCounter(&t);
    }
    due += step;
    rest += freq % GAME_RATE;
    if (rest >= GAME_RATE) {
        rest -= GAME_RATE;
        due++;
    }

    /* the measured rate, every 10 s for the first 5 minutes of a run */
    frames++;
    if (reports < 30) {
        DWORD ms = GetTickCount() - report_start;
        if (ms >= 10000) {
            Log("%.1f loop turns per second", frames * 1000.0 / ms);
            report_start += ms;
            frames = 0;
            reports++;
        }
    }
}

/* Takes the place of the main loop's cmp: waits, then does the cmp for the jne that follows. */
__attribute__((naked)) static void LoopHook(void)
{
    __asm__("pushal\n\t"
            "call %P0\n\t"
            "popal\n\t"
            "cmpl %%ebp, 0x1649D14\n\t"
            "ret" : : "i"(FrameLimit));
}

/* ---- the INI: writing a value keeping comments and layout (for the in-game menu), and noticing changes ---- */

static int IniEdit(const char *in, int n, const char *key, const char *value, char *out, int cap)
{
    const char *const section = "[" SECTION "]";
    int at = n >= 3 && !memcmp(in, "\xEF\xBB\xBF", 3) ? 3 : 0;
    int inside = 0, found = 0, after = -1, klen = (int)strlen(key), vlen = (int)strlen(value), from = 0, to = 0, len;
    const char *nl = memchr(in, '\n', n);
    const char *eol = !nl || (nl > in && nl[-1] == '\r') ? "\r\n" : "\n";
    while (at < n && !found) {
        const char *end = memchr(in + at, '\n', n - at);
        int next = end ? (int)(end - in) + 1 : n, stop = end ? (int)(end - in) : n, i = at;
        if (stop > at && in[stop - 1] == '\r')
            stop--;
        while (i < stop && (in[i] == ' ' || in[i] == '\t'))
            i++;
        if (i < stop && in[i] == '[') {
            inside = stop - i >= (int)strlen(section) && !_strnicmp(in + i, section, strlen(section));
            if (inside)
                after = next;
        } else if (inside && i < stop && in[i] != ';') {
            after = next;
            if (stop - i > klen && !_strnicmp(in + i, key, klen)) {
                int j = i + klen;
                while (j < stop && (in[j] == ' ' || in[j] == '\t'))
                    j++;
                if (j < stop && in[j] == '=') {
                    j++;
                    while (j < stop && (in[j] == ' ' || in[j] == '\t'))
                        j++;
                    from = j;
                    to = stop;
                    found = 1;
                }
            }
        }
        at = next;
    }
    if (found) {
        int space = from == to && from > 0 && in[from - 1] == '=';     /* "Key =" with nothing after it */
        len = from + space + vlen + (n - to);
        if (len > cap)
            return -1;
        memcpy(out, in, from);
        if (space)
            out[from] = ' ';
        memcpy(out + from + space, value, vlen);
        memcpy(out + from + space + vlen, in + to, n - to);
        return len;
    }
    {
        char line[128];
        int pos = after < 0 ? n : after;
        int broken = pos > 0 && in[pos - 1] != '\n';
        int l = snprintf(line, sizeof line, "%s%s%s%s = %s%s", broken ? eol : "", after < 0 ? section : "",
                         after < 0 ? eol : "", key, value, eol);
        if (l < 0 || l >= (int)sizeof line || n + l > cap)
            return -1;
        memcpy(out, in, pos);
        memcpy(out + pos, line, l);
        memcpy(out + pos + l, in + pos, n - pos);
        return n + l;
    }
}

__attribute__((unused))   /* the in-game menu will use it */
static void IniSet(const char *key, const char *value)
{
    static char in[INI_MAX], out[INI_MAX + 256];
    char tmp[MAX_PATH + 8];
    FILE *f = fopen(g_inipath, "rb");
    int n = 0, len, ok;
    if (f) {
        n = (int)fread(in, 1, sizeof in, f);
        fclose(f);
    }
    /* too long to be edited whole, or UTF-16: left alone */
    if (n >= INI_MAX || (n >= 2 && (unsigned char)in[0] == 0xFF && (unsigned char)in[1] == 0xFE)) {
        Log("INI: not written (%s = %s): too long or not an 8-bit text file", key, value);
        return;
    }
    len = IniEdit(in, n, key, value, out, sizeof out);
    snprintf(tmp, sizeof tmp, "%s.tmp", g_inipath);
    f = len < 0 ? NULL : fopen(tmp, "wb");
    ok = f && fwrite(out, 1, len, f) == (size_t)len;
    if (f && fclose(f))
        ok = 0;
    if (ok && MoveFileExA(tmp, g_inipath, MOVEFILE_REPLACE_EXISTING))
        Log("INI: %s = %s written", key, value);
    else {
        DeleteFileA(tmp);
        Log("INI: %s = %s could not be written", key, value);
    }
}

/* ---- crash report ---- */

/* The module an address is in, and the address's offset in it. */
static const char *ModuleAt(const void *address, unsigned long *offset)
{
    static char name[MAX_PATH];
    HMODULE module = NULL;
    char *s;

    *offset = 0;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            address, &module) || !module || !GetModuleFileNameA(module, name, sizeof name))
        return "?";
    *offset = (unsigned long)((const char *)address - (const char *)module);
    s = strrchr(name, '\\');
    return s ? s + 1 : name;
}

/* Writes the first few faults to the log: where, what, the registers and the game's return addresses on the stack. It
 * only reports: the exception goes on to whoever handles it (so an entry is not always the end of the game). */
__attribute__((force_align_arg_pointer))
static LONG WINAPI CrashReport(EXCEPTION_POINTERS *e)
{
    static volatile LONG count;
    const EXCEPTION_RECORD *r = e->ExceptionRecord;
    const CONTEXT *c = e->ContextRecord;
    DWORD code = r->ExceptionCode;
    const DWORD *sp = (const DWORD *)c->Esp;
    unsigned long offset;
    const char *module;
    int i, found = 0;

    if (code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_ILLEGAL_INSTRUCTION &&
        code != EXCEPTION_PRIV_INSTRUCTION && code != EXCEPTION_INT_DIVIDE_BY_ZERO &&
        code != EXCEPTION_STACK_OVERFLOW && code != EXCEPTION_IN_PAGE_ERROR)
        return EXCEPTION_CONTINUE_SEARCH;
    if (InterlockedIncrement(&count) > 6)
        return EXCEPTION_CONTINUE_SEARCH;
    module = ModuleAt(r->ExceptionAddress, &offset);
    Log("exception %08lX at %08lX = %s+%lX", code, (unsigned long)c->Eip, module, offset);
    if (code == EXCEPTION_ACCESS_VIOLATION && r->NumberParameters >= 2)
        Log("  %s %08lX", r->ExceptionInformation[0] == 8 ? "executing" :
                r->ExceptionInformation[0] ? "writing" : "reading",
            (unsigned long)r->ExceptionInformation[1]);
    Log("  eax %08lX ebx %08lX ecx %08lX edx %08lX", c->Eax, c->Ebx, c->Ecx, c->Edx);
    Log("  esi %08lX edi %08lX ebp %08lX esp %08lX", c->Esi, c->Edi, c->Ebp, c->Esp);
    for (i = 0; i < 256 && found < 16 && !IsBadReadPtr(sp + i, 4); i++)
        if (sp[i] >= 0x401000 && sp[i] < 0x4DB000) {
            Log("  [esp+%X] %08lX", i * 4, sp[i]);
            found++;
        }
    return EXCEPTION_CONTINUE_SEARCH;
}

/* ---- wide screen ---- */

typedef HRESULT (WINAPI *GetDCFn)(IDirectDrawSurface *, HDC *);
static struct { IDirectDrawSurfaceVtbl *vtbl; GetDCFn real; } g_dc[2];

/* A column or row of our surface, on the screen. */
static int ScreenX(int x) { return g_dest.left + MulDiv(x - g_src.left, g_dest.right - g_dest.left, g_visible_w); }
static int ScreenSize(int n) { return MulDiv(n, g_dest.right - g_dest.left, g_visible_w); }

/* GDI text and boxes on the back buffer and on the screen go where the game's picture is. */
__attribute__((force_align_arg_pointer))
static HRESULT WINAPI GetDCHook(IDirectDrawSurface *surface, HDC *dc)
{
    GetDCFn real = surface->lpVtbl == g_dc[0].vtbl ? g_dc[0].real : g_dc[1].real;
    HRESULT hr = real(surface, dc);
    int primary;

    if (FAILED(hr))
        return hr;
    primary = surface == GAME_PTR(IDirectDrawSurface, ADDR_PRIMARY);
    if (primary && g_own) {
        /* the screen itself: the game's 640x480 coordinates are scaled onto its place in the stretched picture */
        SetMapMode(*dc, MM_ANISOTROPIC);
        SetWindowExtEx(*dc, 640, VIEW_H, NULL);
        SetViewportExtEx(*dc, ScreenSize(640), ScreenSize(VIEW_H), NULL);
        SetViewportOrgEx(*dc, ScreenX(g_dx), g_dest.top, NULL);
    } else {
        int game = primary || surface == GAME_PTR(IDirectDrawSurface, ADDR_BACK);
        SetMapMode(*dc, MM_TEXT);
        SetViewportOrgEx(*dc, game ? g_dx : 0, game ? g_dy : 0, NULL);
    }
    return hr;
}

static void HookGetDC(IDirectDrawSurface *surface)
{
    IDirectDrawSurfaceVtbl *v;
    DWORD old;
    int i;

    if (!surface)
        return;
    v = surface->lpVtbl;
    for (i = 0; i < 2; i++) {
        if (g_dc[i].vtbl == v)
            return;
        if (!g_dc[i].vtbl)
            break;
    }
    if (i == 2 || !VirtualProtect(&v->GetDC, sizeof v->GetDC, PAGE_READWRITE, &old)) {
        Log("GDI drawing could not be moved (GetDC not hooked)");
        return;
    }
    g_dc[i].vtbl = v;
    g_dc[i].real = v->GetDC;
    v->GetDC = GetDCHook;
    VirtualProtect(&v->GetDC, sizeof v->GetDC, old, &old);
}

static void Fill(IDirectDrawSurface *s, int left, int top, int right, int bottom, DWORD colour)
{
    RECT r = {left, top, right, bottom};
    DDBLTFX fx;

    if (right <= left || bottom <= top)
        return;
    memset(&fx, 0, sizeof fx);
    fx.dwSize = sizeof fx;
    fx.dwFillColor = colour;
    IDirectDrawSurface_Blt(s, &r, NULL, NULL, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
}

/* The index of the darkest colour of the game's palette, or for the marker the bluest (the brightest if it has no
 * blue). The palette changes with what is on screen, so this is looked up each time. */
static DWORD PaletteColour(int mark)
{
    IDirectDrawPalette *palette = GAME_PTR(IDirectDrawPalette, ADDR_PALETTE);
    PALETTEENTRY e[256];
    int i, dark = 0, blue = 0, bright = 0, least = 1000, most_blue = -1000, most = -1;

    if (!palette || FAILED(IDirectDrawPalette_GetEntries(palette, 0, 0, 256, e)))
        return 0;
    for (i = 0; i < 256; i++) {
        int sum = e[i].peRed + e[i].peGreen + e[i].peBlue;
        int blueness = e[i].peBlue - (e[i].peRed + e[i].peGreen) / 2;
        if (sum < least) {
            least = sum;
            dark = i;
        }
        if (sum > most) {
            most = sum;
            bright = i;
        }
        if (blueness > most_blue) {
            most_blue = blueness;
            blue = i;
        }
    }
    return !mark ? dark : most_blue > 64 ? blue : bright;
}

/* Black (or blue, to see it) around the game's picture on the back buffer. */
static void FillAround(void)
{
    IDirectDrawSurface *back = GAME_PTR(IDirectDrawSurface, ADDR_BACK);
    DWORD colour;

    if (!g_live || !back || !GAME_PTR(IDirectDrawSurface, ADDR_PRIMARY) || (!g_dx && !g_dy))
        return;
    if (GAME_INT(ADDR_MODE_BPP) == 8)
        colour = PaletteColour(g_mark);
    else
        colour = g_mark ? 0x001F : 0;
    Fill(back, 0, 0, g_frame_w, g_dy, colour);
    Fill(back, 0, g_dy + 480, g_frame_w, g_frame_h, colour);
    if (g_drew3d || (g_dimmed && GAME_INT(ADDR_PAUSED)))
        return;
    Fill(back, 0, g_dy, g_dx, g_dy + 480, colour);
    Fill(back, g_dx + 640, g_dy, g_frame_w, g_dy + 480, colour);
}

/* Gives the game its own back buffer back and frees ours. */
__attribute__((used, force_align_arg_pointer))
static void __cdecl ReleaseOwn(void)
{
    g_live = 0;                      /* the callers are about to release the game's surfaces */
    if (!g_own)
        return;
    if (GAME_PTR(IDirectDrawSurface, ADDR_BACK) == g_own)
        *(IDirectDrawSurface *volatile *)ADDR_BACK = g_real;
    IDirectDrawSurface_Release(g_own);
    g_own = g_real = NULL;
    Log("own surface released");
}

/* Makes our surface and puts it where the game keeps its back buffer. */
static void CreateOwn(void)
{
    IDirectDraw *dd = GAME_PTR(IDirectDraw, ADDR_DDRAW);
    DDSURFACEDESC d;
    HRESULT hr;
    int w, h;

    memset(&d, 0, sizeof d);
    d.dwSize = sizeof d;
    d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
    d.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY;   /* drawn by the CPU */
    d.dwWidth = g_wide_w;
    d.dwHeight = g_wide_h;
    hr = IDirectDraw_CreateSurface(dd, &d, &g_own, NULL);
    if (FAILED(hr)) {
        g_own = NULL;
        g_present = 0;
        g_frame_w = g_screen_w;
        g_frame_h = g_screen_h;
        g_dx = (g_screen_w - 640) / 2;
        g_dy = (g_screen_h - 480) / 2;
        Log("own %dx%d surface failed (%08lX): the picture is centred unscaled", g_wide_w, g_wide_h, hr);
        return;
    }
    g_real = GAME_PTR(IDirectDrawSurface, ADDR_BACK);
    *(IDirectDrawSurface *volatile *)ADDR_BACK = g_own;

    /* the columns with the screen's shape, as large as they fit it; a few pixels of difference fill it */
    w = MulDiv(g_screen_h, g_visible_w, g_wide_h);
    h = g_screen_h;
    if (w > g_screen_w + g_screen_w / 100) {
        w = g_screen_w;
        h = MulDiv(g_screen_w, g_wide_h, g_visible_w);
    } else if (w > g_screen_w - g_screen_w / 100) {
        w = g_screen_w;
    }
    g_dimmed = 0;
    SetRect(&g_src, (g_wide_w - g_visible_w) / 2, 0, (g_wide_w - g_visible_w) / 2 + g_visible_w, g_wide_h);
    SetRect(&g_dest, (g_screen_w - w) / 2, (g_screen_h - h) / 2, (g_screen_w - w) / 2 + w,
            (g_screen_h - h) / 2 + h);
    Log("own %dx%d surface, columns %ld to %ld shown at %ld,%ld %dx%d", g_wide_w, g_wide_h, g_src.left, g_src.right,
        g_dest.left, g_dest.top, w, h);
}

/* Our surface stretched onto the flip chain's back buffer, which the game then flips. */
static void Stretch(void)
{
    static int failures;
    HRESULT hr;

    if (!g_live || !g_own || !GAME_PTR(IDirectDrawSurface, ADDR_PRIMARY) ||
        GAME_PTR(IDirectDrawSurface, ADDR_BACK) != g_own)
        return;
    Fill(g_real, 0, 0, g_screen_w, g_dest.top, 0);
    Fill(g_real, 0, g_dest.bottom, g_screen_w, g_screen_h, 0);
    Fill(g_real, 0, g_dest.top, g_dest.left, g_dest.bottom, 0);
    Fill(g_real, g_dest.right, g_dest.top, g_screen_w, g_dest.bottom, 0);
    hr = IDirectDrawSurface_Blt(g_real, &g_dest, g_own, &g_src, DDBLT_WAIT, NULL);
    if (FAILED(hr) && failures < 5) {
        failures++;
        Log("stretching to the screen failed (%08lX)", hr);
    }
}

/* In place of the game's SetDisplayMode call. */
__attribute__((force_align_arg_pointer))
static HRESULT __cdecl SetMode(void)
{
    IDirectDraw *dd = GAME_PTR(IDirectDraw, ADDR_DDRAW);
    int w = GAME_INT(ADDR_MODE_W), h = GAME_INT(ADDR_MODE_H), bpp = GAME_INT(ADDR_MODE_BPP);
    HRESULT hr;

    ReleaseOwn();                    /* the game has released its primary surface by now */
    g_present = 0;
    g_dx = g_dy = 0;
    g_frame_w = w;
    g_frame_h = h;
    if (w == 640 && h == 480 && bpp == 16) {
        int mw = g_buffered ? g_screen_w : g_wide_w, mh = g_buffered ? g_screen_h : g_wide_h;
        hr = IDirectDraw_SetDisplayMode(dd, mw, mh, bpp);
        if (SUCCEEDED(hr)) {
            g_present = g_buffered;
            g_frame_w = g_wide_w;
            g_frame_h = g_wide_h;
            g_dx = (g_wide_w - 640) / 2;
            g_dy = (g_wide_h - 480) / 2;
            Log("display mode %dx%dx%d, the game's picture at %d,%d of %dx%d", mw, mh, bpp, g_dx, g_dy, g_wide_w,
                g_wide_h);
            return hr;
        }
        Log("display mode %dx%dx%d refused (%08lX), using the game's", mw, mh, bpp, hr);
    }
    hr = IDirectDraw_SetDisplayMode(dd, w, h, bpp);
    Log("display mode %dx%dx%d as the game asks (%08lX)", w, h, bpp, hr);
    return hr;
}

/* The surfaces of a new mode exist: give the game ours, hook GDI access and blank the flip chain. */
__attribute__((force_align_arg_pointer))
static int __cdecl SurfacesReady(void)
{
    IDirectDrawSurface *primary = GAME_PTR(IDirectDrawSurface, ADDR_PRIMARY);
    int i;

    Log("surfaces ready");
    g_live = 1;
    HookGetDC(GAME_PTR(IDirectDrawSurface, ADDR_BACK));
    HookGetDC(primary);
    if (g_present)
        CreateOwn();
    if (g_own)
        Fill(g_own, 0, 0, g_wide_w, g_wide_h, 0);
    for (i = 0; i < 2 && primary; i++) {
        FillAround();
        Stretch();
        IDirectDrawSurface_Flip(primary, NULL, DDFLIP_WAIT);
    }
    Log("buffers blanked");
    return 1;
}

/* ---- wide 3D ---- */

/* Whether the 3D is to fill our surface: the full 640x480 view (the screen size option can shrink it). */
static int Wide3D(void)
{
    return g_wide3d && g_present && GAME_INT(ADDR_MODE_INDEX) == 0 && GAME_INT(ADDR_2D_VIEW_W) == 640 &&
           GAME_INT(ADDR_2D_VIEW_H) == VIEW_H;
}

/* The 3D's view width, and where the 2D that is drawn through the mask starts in it: the 3D's columns start at our
 * surface's left edge, the 2D's in the middle. g_dx is a multiple of 32, so that is a whole dword. */
static void SetView3D(void)
{
    static int said = -1;
    int wide = Wide3D();

    if (!g_wide3d)
        return;
    *(volatile int *)ADDR_3D_VIEW_W = wide ? g_wide_w : GAME_INT(ADDR_2D_VIEW_W);
    g_mask2d = g_mask + (wide ? g_dx / 8 : 0);
    if (wide != said) {
        said = wide;
        Log("3D view %d wide", GAME_INT(ADDR_3D_VIEW_W));
    }
}

/* The game has just set a clip rectangle and projection centre for a 640 wide view: move them to the middle of the
 * wide one, and a rectangle that reached an edge to that edge. */
__attribute__((used, force_align_arg_pointer))
static void __cdecl AfterViewport(void)
{
    static int logged;
    int x0, x1, cx;

    SetView3D();
    if (!Wide3D())
        return;
    x0 = GAME_INT(ADDR_CLIP_X0);
    x1 = GAME_INT(ADDR_CLIP_X1);
    cx = GAME_INT(ADDR_CENTRE_X);
    if (logged < 8) {
        logged++;
        Log("viewport x %d to %d, centre %d", x0, x1, cx);
    }
    *(volatile int *)ADDR_CLIP_X0 = x0 <= 0 ? 0 : x0 + g_dx;
    *(volatile int *)ADDR_CLIP_X1 = x1 >= 640 ? g_wide_w : x1 + g_dx;
    *(volatile int *)ADDR_CENTRE_X = cx + g_dx;
    *(volatile float *)ADDR_CENTRE_XF = (float)(cx + g_dx);
}

__attribute__((naked)) static void ViewportHook(void)
{
    __asm__("pushal\n\t"
            "call %P0\n\t"
            "popal\n\t"
            "pushl $0x43B8C0\n\t"
            "ret" : : "i"(AfterViewport));
}

/* ---- field of view ---- */

/* The horizontal angle, in degrees, of "columns" pixels seen with a focal length. */
static double ViewAngle(double columns, double focal)
{
    return 2.0 * atan(columns / 2.0 / focal) * 180.0 / 3.14159265358979323846;
}

/* INI FieldOfView: auto (the view the screen's shape gives) or the horizontal angle of the game's normal camera in
 * degrees. Only the ratio to the automatic view is kept: the fight camera zooms by itself and is scaled by it. */
static void ReadFov(void)
{
    char text[32];
    float zoom = 1.0f, last = g_zoom;
    double columns = g_wide3d ? g_visible_w : 640, natural = ViewAngle(columns, FOCAL_GAME), angle;
    static int said;

    GetPrivateProfileStringA(SECTION, "FieldOfView", "auto", text, sizeof text, g_inipath);
    angle = atof(text);              /* 0 for auto */
    if (angle > 0) {
        /* the most is what the sky panorama covers */
        double low = ViewAngle(columns, FOCAL_GAME * NARROWEST_FACTOR);
        double high = ViewAngle(columns, FOCAL_GAME * WIDEST_FACTOR);
        if (angle < low)
            angle = low;
        if (angle > high)
            angle = high;
        zoom = (float)(columns / 2.0 / tan(angle * 3.14159265358979323846 / 360.0) / FOCAL_GAME);
    }
    g_zoom = zoom;
    if (!said || zoom != last) {
        said = 1;
        Log("field of view %s: %.1f degrees across (the screen's own: %.1f; from %.1f to %.1f, the most the sky "
            "covers)%s", text, ViewAngle(columns, FOCAL_GAME * zoom), natural,
            ViewAngle(columns, FOCAL_GAME * NARROWEST_FACTOR), ViewAngle(columns, FOCAL_GAME * WIDEST_FACTOR),
            angle > 0 && fabs(ViewAngle(columns, FOCAL_GAME * zoom) - atof(text)) > 0.05 ? ": limited" : "");
    }
}

/* Once a second: a changed INI is read again. */
static void CheckIni(void)
{
    WIN32_FILE_ATTRIBUTE_DATA now;

    if (!GetFileAttributesExA(g_inipath, GetFileExInfoStandard, &now) ||
        !CompareFileTime(&now.ftLastWriteTime, &g_ini_time))
        return;
    g_ini_time = now.ftLastWriteTime;
    ReadFov();
}

typedef void (__stdcall *FocalFn)(float fx, float fy);

/* In place of the game's calls that set the focal lengths. The calls with unit focal lengths (not this camera) are
 * left alone. */
static void Scaled(unsigned int function, float fx, float fy)
{
    FocalFn volatile f = (FocalFn)function;

    if (fx >= 16.0f) {
        fx *= g_zoom;
        fy *= g_zoom;
    }
    f(fx, fy);
}

__attribute__((force_align_arg_pointer))
static void __stdcall SetFocal(float fx, float fy)
{
    Scaled(ADDR_SET_FOCAL, fx, fy);
}

__attribute__((force_align_arg_pointer))
static void __stdcall CameraFocal(float fx, float fy)
{
    Scaled(ADDR_CAMERA_FOCAL, fx, fy);
}

/* The sky magnified by g_zoom about the centre of the view, as the 3D is, so that it keeps step with it: it turns
 * g_zoom times as many pixels for each degree and still goes round once. Drawn here, through the same mask. The
 * game's middle column of the sky is "source"; it goes to column "centre" of the "columns" drawn from "base". */
static void DrawSkyZoomed(int x, int source, int y, const unsigned short *image, unsigned short *base, int columns, int centre,
                          const unsigned char *mask, int stride)
{
    int w = GAME_INT(ADDR_SKY_IMAGE_W), h = GAME_INT(ADDR_SKY_IMAGE_H), pitch = GAME_INT(ADDR_2D_PITCH);
    int rows = GAME_INT(ADDR_SKY_ROWS), view_h = GAME_INT(ADDR_2D_VIEW_H), cy = GAME_INT(ADDR_CENTRE_Y);
    int total = GAME_INT(ADDR_STAGE_STATE) == 8 ? GAME_INT(ADDR_SKY_ALL_ROWS) : rows;
    int step = (int)(65536.0f / g_zoom), r, c, u0, under;
    unsigned short below, above;

    if (w <= 0 || h <= 6)
        return;
    y = y < 0 ? 0 : y > h - 6 ? h - 6 : y;
    if (rows > h - y)
        rows = h - y;
    if (rows > 0)
        rows--;
    if (total > view_h)
        total = view_h;
    if (cy < 0 || cy > view_h)
        cy = view_h / 2;
    x %= w;
    if (x < 0)
        x += w;
    under = GAME_INT(ADDR_STAGE_SKY) > 9 && rows > 0;
    below = under ? image[(y + rows - 1) * w + x] : 0;
    above = image[x];                /* past the panorama's top, a flat colour: never its top row drawn out */
    /* the source column, in 65536ths, of the first column drawn */
    u0 = (int)((unsigned int)(x + source) << 16) - centre * step;

    for (r = 0; r < total; r++) {
        unsigned short *out = (unsigned short *)((unsigned char *)base + r * pitch);
        const unsigned int *covered = (const unsigned int *)(mask + r * stride);
        /* a row of the panorama: zoomed out, rows above and below the ones the game shows are used too */
        int v = y + cy + (int)((float)(r - cy) / g_zoom);
        const unsigned short *line = v >= 0 && v < h - 1 ? image + v * w : NULL;
        unsigned short flat = v < 0 ? above : below;
        int u = u0;

        for (c = 0; c < columns; c++, u += step) {
            int column;
            if (covered[c >> 5] & (1u << (c & 31)))
                continue;
            if (!line) {
                out[c] = flat;
                continue;
            }
            column = (u >> 16) % w;
            out[c] = line[column < 0 ? column + w : column];
        }
    }
}

/* The sky is a 2560 x 640 panorama all the way round, drawn from a column set by the camera: draw it as wide as the
 * 3D, starting that much to the left, so the sides show what is there. (The game reads on past a row's end into the
 * next row, which continues the panorama a line lower; that holds at any width.) */
typedef void (__attribute__((fastcall)) *SkyFn)(int x, int y, const void *image, int flag);
static volatile SkyFn g_sky_original;

__attribute__((fastcall, force_align_arg_pointer))
static void SkyHook(int x, int y, const void *image, int flag)
{
    static int logged;
    int sky = image == (const void *)ADDR_SKY_IMAGE && GAME_INT(ADDR_MODE_BPP) == 16;
    int in3d = Wide3D(), wide = sky && in3d;

    if (g_wide3d) {
        g_sky_x = GAME_INT(ADDR_VIEW_X);
        g_sky_w = GAME_INT(ADDR_2D_VIEW_W);
        g_mask2d = g_mask + (in3d ? g_dx / 8 : 0);
    }
    if (wide) {
        if (*(const volatile int *)image)
            g_sky_drawn = 1;
        if (!logged) {
            logged = 1;
            Log("sky drawn %d wide from column %d", g_wide_w, x - g_dx);
        }
    }
    /* the 320x240 and interlaced pictures keep the game's sky */
    if (sky && g_zoom != 1.0f && GAME_INT(ADDR_2D_VIEW_W) <= 640 && GAME_INT(ADDR_MODE_W) == 640 &&
        !GAME_INT(ADDR_INTERLACE)) {
        const unsigned short *pixels = *(const unsigned short *const volatile *)image;
        unsigned char *base = GAME_PTR(unsigned char, ADDR_2D_BASE);
        int view_x = GAME_INT(ADDR_VIEW_X) - (wide ? g_dx : 0);
        int columns = wide ? g_wide_w : GAME_INT(ADDR_2D_VIEW_W);

        if (!pixels || !base)
            return;
        base += GAME_INT(ADDR_VIEW_Y) * GAME_INT(ADDR_2D_PITCH) + view_x * 2;
        DrawSkyZoomed(x, wide ? 320 : columns / 2, y, pixels, (unsigned short *)base, columns,
                      wide ? g_dx + 320 : columns / 2,
                      g_wide3d ? g_mask : (const unsigned char *)ADDR_GAME_MASK,
                      g_wide3d ? g_stride : ADDR_SKY_MASK_STRIDE);
        return;
    }
    if (wide) {
        g_sky_x -= g_dx;
        g_sky_w = g_wide_w;
        g_mask2d = g_mask;
        x -= g_dx;
    }
    g_sky_original(x, y, image, flag);
}

/* The pause screen is the last frame at half brightness: the game copies and restores its 640 columns, the sides are
 * ours to dim, once, when it takes the copy. */
__attribute__((used, force_align_arg_pointer))
static void __cdecl DimSides(void)
{
    DDSURFACEDESC d;
    unsigned short mask = GAME_INT(ADDR_PIXEL_FORMAT) == 0x22B ? 0x3DEF : 0x7BEF;
    int row, i;

    if (!Wide3D() || !g_own || GAME_INT(ADDR_PAUSE_KEPT))
        return;
    memset(&d, 0, sizeof d);
    d.dwSize = sizeof d;
    if (FAILED(IDirectDrawSurface_Lock(g_own, NULL, &d, DDLOCK_WAIT, NULL))) {
        Log("pause: sides not dimmed (surface busy)");
        return;
    }
    for (row = 0; row < VIEW_H; row++) {
        unsigned short *p = (unsigned short *)((char *)d.lpSurface + row * d.lPitch);
        for (i = 0; i < g_wide_w; i++)
            if (i < g_dx || i >= g_dx + 640)
                p[i] = (p[i] >> 1) & mask;
    }
    IDirectDrawSurface_Unlock(g_own, NULL);
    g_dimmed = 1;
}

__attribute__((naked)) static void PauseCopyHook(void)
{
    __asm__("pushal\n\t"
            "call %P0\n\t"
            "popal\n\t"
            "movl 0x1649CF0, %%eax\n\t"
            "ret" : : "i"(DimSides));
}

/* Before the 3D of a frame is rasterized: its base goes to the surface's left edge. The game does not clear the
 * picture: if neither the sky nor the background colour has covered the sides this frame, they are blanked. */
__attribute__((used, force_align_arg_pointer))
static void __cdecl Before3D(void)
{
    static int logged;
    int x = GAME_INT(ADDR_VIEW_X), pitch, row, i, wide = Wide3D();
    unsigned short colour = g_mark ? 0x001F : 0, *p;
    unsigned char *base;

    g_view_x_3d = x - (wide ? g_dx : 0);
    if (!wide)
        return;
    g_drew3d = 1;
    g_dimmed = 0;
    if (g_sky_drawn || g_filled)
        return;                      /* the sides already have this frame's background */
    pitch = GAME_INT(ADDR_PITCH_3D);
    base = GAME_PTR(unsigned char, ADDR_BASE_3D) + GAME_INT(ADDR_VIEW_Y) * pitch + g_view_x_3d * 2;
    for (row = 0; row < VIEW_H; row++, base += pitch) {
        p = (unsigned short *)base;
        for (i = 0; i < g_dx; i++)
            p[i] = colour;
        for (i = g_dx + 640; i < g_wide_w; i++)
            p[i] = colour;
    }
    if (!logged) {
        logged = 1;
        Log("first wide 3D frame: pitch %d, view %d wide, mask row %d bytes", pitch, GAME_INT(ADDR_3D_VIEW_W),
            g_stride);
    }
}

__attribute__((naked)) static void Base3DHook(void)
{
    __asm__("pushal\n\t"
            "call %P0\n\t"
            "popal\n\t"
            "movl %1, %%ecx\n\t"
            "ret" : : "i"(Before3D), "m"(g_view_x_3d));
}

/* In place of the game's FUN_00475B70: sets the whole mask (nothing is drawn there) and clears the rectangles of the
 * list (x0, y0, x1, y1 in the 640 wide view; a negative x0 ends it), where the 3D may then draw. */
__attribute__((fastcall, force_align_arg_pointer))
static void MaskWindows(const int *r)
{
    int wide = Wide3D();

    memset(g_mask, 0xFF, (size_t)g_stride * VIEW_H);
    for (; r[0] >= 0; r += 4) {
        int x0 = r[0], x1 = r[2], y;
        if (wide) {
            x0 = x0 <= 0 ? 0 : x0 + g_dx;
            x1 = x1 >= 639 ? g_wide_w : x1 + g_dx;
        }
        if (x1 > g_stride * 8)
            x1 = g_stride * 8;
        for (y = r[1] < 0 ? 0 : r[1]; y < r[3] && y < VIEW_H; y++) {
            unsigned int *row = (unsigned int *)(g_mask + y * g_stride);
            int x = x0;
            while (x < x1) {
                if (!(x & 31) && x + 32 <= x1) {
                    row[x >> 5] = 0;
                    x += 32;
                } else {
                    row[x >> 5] &= ~(1u << (x & 31));
                    x++;
                }
            }
        }
    }
}

/* The game draws through this pointer: 3D, 2D and the pause screen's copy all start at the game's 640x480. */
__attribute__((used, force_align_arg_pointer))
static int __cdecl Locked(DDSURFACEDESC *d)
{
    static int logged;

    if (!logged) {
        logged = 1;
        Log("first lock: %lux%lu, pitch %ld, picture at %d,%d", d->dwWidth, d->dwHeight, d->lPitch, g_dx, g_dy);
    }
    SetView3D();
    d->lpSurface = (char *)d->lpSurface + g_dy * d->lPitch + g_dx * (GAME_INT(ADDR_MODE_BPP) / 8);
    return 1;
}

__attribute__((naked)) static void LockedHook(void)
{
    __asm__("pushl %%esi\n\t"
            "call %P0\n\t"
            "addl $4, %%esp\n\t"
            "ret" : : "i"(Locked));
}

__attribute__((used, force_align_arg_pointer))
static void __cdecl BeforeFlip(void)
{
    static int logged;

    if (!logged) {
        logged = 1;
        Log("first frame presented");
    }
    FillAround();
    Stretch();
    g_drew3d = 0;
    g_sky_drawn = 0;
    g_filled = 0;
}

__attribute__((naked)) static void PresentHook(void)
{
    /* eax other than 0 makes the game return without its Flip: it must when there is no primary surface */
    __asm__("pushal\n\t"
            "call %P0\n\t"
            "popal\n\t"
            "cmpl $0, 0x158EA48\n\t"
            "je 1f\n\t"
            "movl 0x158EA60, %%eax\n\t"
            "ret\n"
            "1:\n\t"
            "movl $1, %%eax\n\t"
            "ret" : : "i"(BeforeFlip));
}

__attribute__((naked)) static void ShutdownHook(void)
{
    __asm__("pushal\n\t"
            "call %P0\n\t"
            "popal\n\t"
            "movl 0xB47414, %%eax\n\t"
            "ret" : : "i"(ReleaseOwn));
}

__attribute__((naked)) static void DropPrimaryHook(void)
{
    __asm__("pushal\n\t"
            "call %P0\n\t"
            "popal\n\t"
            "movl 0x158EA48, %%eax\n\t"
            "ret" : : "i"(ReleaseOwn));
}

/* Where the game takes the mode from its options: always 0 (640x480, 16 bit). Only mov, so that the flags stay: the
 * game tests them after the third place. */
__attribute__((naked)) static void ModeRead(void)
{
    __asm__("movl $0, %ecx\n\t"
            "movl %ecx, 0x59B200\n\t"
            "ret");
}

/* The AVI is drawn at its own size in the window's corner: scale that with the picture, once. */
static void ScaleMovie(int w, int frame_w)
{
    MCIDEVICEID id = *(const volatile unsigned int *)ADDR_MOVIE_ID;
    MCI_DGV_RECT_PARMS source, shown;
    MCIERROR error;

    memset(&source, 0, sizeof source);
    memset(&shown, 0, sizeof shown);
    if (!id || mciSendCommandA(id, MCI_WHERE, MCI_DGV_WHERE_SOURCE, (DWORD_PTR)&source) ||
        mciSendCommandA(id, MCI_WHERE, MCI_DGV_WHERE_DESTINATION, (DWORD_PTR)&shown)) {
        Log("movie: size not read, picture left at its own");
        return;
    }
    Log("movie: video %ld,%ld,%ld,%ld shown at %ld,%ld,%ld,%ld", source.rc.left, source.rc.top, source.rc.right,
        source.rc.bottom, shown.rc.left, shown.rc.top, shown.rc.right, shown.rc.bottom);
    if (memcmp(&source.rc, &shown.rc, sizeof source.rc))
        return;                      /* already scaled, or the player does it itself */
    shown.rc.left = MulDiv(source.rc.left, w, frame_w);
    shown.rc.top = MulDiv(source.rc.top, w, frame_w);
    shown.rc.right = MulDiv(source.rc.right, w, frame_w);
    shown.rc.bottom = MulDiv(source.rc.bottom, w, frame_w);
    error = mciSendCommandA(id, MCI_PUT, MCI_DGV_PUT_DESTINATION | MCI_DGV_RECT, (DWORD_PTR)&shown);
    if (error)
        Log("movie: not scaled (MCI error %lu)", error);
}

/* The AVI window goes where the picture is. */
__attribute__((force_align_arg_pointer))
static BOOL WINAPI MovieMove(HWND window, int x, int y, int w, int h, BOOL repaint)
{
    BOOL ok;

    if (!g_present)                  /* our surface may be released already: the screen is what counts */
        return MoveWindow(window, x + g_dx, y + g_dy, w, h, repaint);
    ok = MoveWindow(window, ScreenX(x + g_dx), g_dest.top + ScreenSize(y), ScreenSize(w), ScreenSize(h), repaint);
    ScaleMovie(g_dest.right - g_dest.left, g_visible_w);
    return ok;
}

/* INI Aspect: auto (the screen's shape), 4:3, w:h or a number. Chooses the mode, or none for 4:3. */
static void ReadAspect(void)
{
    char text[32];
    float shape = 0, a, b;

    GetPrivateProfileStringA("LastBronxTweaks", "Aspect", "auto", text, sizeof text, g_inipath);
    g_mark = GetPrivateProfileIntA("LastBronxTweaks", "MarkWideArea", 0, g_inipath) != 0;
    if (sscanf(text, "%f:%f", &a, &b) == 2 && a > 0 && b > 0)
        shape = a / b;
    else if (sscanf(text, "%f", &a) == 1 && a > 0)
        shape = a;
    if (!(shape > 0)) {
        int w = GetSystemMetrics(SM_CXSCREEN), h = GetSystemMetrics(SM_CYSCREEN);
        shape = h > 0 ? (float)w / (float)h : 4.0f / 3.0f;
        Log("Aspect %s: screen %d x %d", text, w, h);
    }
    GetPrivateProfileStringA("LastBronxTweaks", "Presentation", "buffer", text, sizeof text, g_inipath);
    g_buffered = lstrcmpiA(text, "mode") != 0;
    g_screen_w = GetSystemMetrics(SM_CXSCREEN);
    g_screen_h = GetSystemMetrics(SM_CYSCREEN);
    if (shape >= 1.5f && g_buffered && g_screen_w >= 640 && g_screen_h >= 480) {
        /* the screen's shape in 480 rows; our surface is that or a little more, its sides 32k columns from the
         * game's 640 so that the mask of the 3D starts on whole dwords */
        g_visible_w = ((int)(VIEW_H * shape / 2.0f + 0.5f)) * 2;
        if (g_visible_w < 640)
            g_visible_w = 640;
        if (g_visible_w > 1920)
            g_visible_w = 1920;
        g_wide_w = 640 + (g_visible_w - 640 + 63) / 64 * 64;
        g_wide_h = VIEW_H;
        Log("shape %.3f: wide screen, %dx%d picture on a %dx%d screen", shape, g_visible_w, g_wide_h, g_screen_w,
            g_screen_h);
    } else if (shape >= 1.5f) {
        g_buffered = 0;
        g_wide_w = shape >= 1.7f ? 864 : 768;
        g_wide_h = shape >= 1.7f ? 486 : 480;
        Log("shape %.3f: wide screen, display mode %dx%d", shape, g_wide_w, g_wide_h);
    } else {
        Log("shape %.3f: picture left as the game draws it", shape);
    }
}

/* Each patch: the bytes expected there ("size" of them). If "hook" is set they become a call to it, padded with
 * nops (a jmp with "jump"); otherwise "write" replaces "count" of them from "offset". */
typedef struct {
    unsigned int addr;
    int size;
    unsigned char expect[32];
    const void *hook;
    unsigned char write[8];
    int count;
    const char *what;
    int jump;                        /* the hook is jumped to, not called */
    int offset;                      /* where "write" goes in the bytes */
} Patch;

#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))

/* All of a group or nothing: each change needs the others of its group. Patches of one group share pages, so all of
 * them are made writable before the first write, and the protections are put back afterwards, in reverse order. */
static int Apply(const Patch *patches, int n, const char *group)
{
    DWORD old[128], unused;
    int i, j;

    Log("%s: checking %d places", group, n);
    if (n > COUNT(old))
        return 0;
    for (i = 0; i < n; i++)
        if (memcmp((const void *)patches[i].addr, patches[i].expect, patches[i].size)) {
            Log("%s: unexpected code at %06X (%s): not the supported lb.exe, nothing patched", group,
                patches[i].addr, patches[i].what ? patches[i].what : "3D");
            return 0;
        }
    for (i = 0; i < n; i++)
        if (!VirtualProtect((void *)patches[i].addr, patches[i].size, PAGE_EXECUTE_READWRITE, &old[i])) {
            Log("%s: VirtualProtect failed at %06X (error %lu), nothing patched", group, patches[i].addr,
                GetLastError());
            for (j = i - 1; j >= 0; j--)
                VirtualProtect((void *)patches[j].addr, patches[j].size, old[j], &unused);
            return 0;
        }
    for (i = 0; i < n; i++) {
        unsigned char *at = (unsigned char *)patches[i].addr;
        if (patches[i].what)
            Log("patching %06X: %s", patches[i].addr, patches[i].what);
        if (patches[i].hook) {
            LONG rel = (LONG)((const unsigned char *)patches[i].hook - (at + 5));
            at[0] = patches[i].jump ? 0xE9 : 0xE8;
            memcpy(at + 1, &rel, 4);
            memset(at + 5, 0x90, patches[i].size - 5);
        } else {
            memcpy(at + patches[i].offset, patches[i].write, patches[i].count);
        }
    }
    for (i = n - 1; i >= 0; i--) {
        VirtualProtect((void *)patches[i].addr, patches[i].size, old[i], &unused);
        FlushInstructionCache(GetCurrentProcess(), (void *)patches[i].addr, patches[i].size);
    }
    Log("%s: patched", group);
    return 1;
}

/* ---- wide 3D: the patches ---- */

/* Places where the mask's row size (80) is in the instruction at "at" of "size" whole bytes: the bytes are copied to a
 * code cave with that instruction rewritten with a 32-bit "opcode" and our row size, and a jmp goes there. The other
 * instructions copied do not depend on where they are, and nothing jumps into the middle of these bytes. */
static const struct {
    unsigned int addr;
    unsigned char size, at;
    unsigned short opcode;           /* 05 add eax, 0D or eax, C681 add esi, C281 add edx, C781 add edi */
    unsigned char bytes[12];
} g_stride_sites[] = {
    {0x4BF722, 9, 0, 0x05, {0x83, 0xC0, 0x50, 0x5B, 0xA3, 0xE8, 0x4C, 0xC4, 0x00}},
    {0x4BF7C5, 9, 0, 0x05, {0x83, 0xC0, 0x50, 0x46, 0xA3, 0xE8, 0x4C, 0xC4, 0x00}},
    {0x4C0B52, 9, 0, 0x05, {0x83, 0xC0, 0x50, 0x5B, 0xA3, 0xE8, 0x4C, 0xC4, 0x00}},
    {0x4C0BF5, 9, 0, 0x05, {0x83, 0xC0, 0x50, 0x46, 0xA3, 0xE8, 0x4C, 0xC4, 0x00}},
    {0x4C1F92, 9, 0, 0x05, {0x83, 0xC0, 0x50, 0x5B, 0xA3, 0xE8, 0x4C, 0xC4, 0x00}},
    {0x4C2035, 9, 0, 0x05, {0x83, 0xC0, 0x50, 0x46, 0xA3, 0xE8, 0x4C, 0xC4, 0x00}},
    {0x4C33D2, 9, 0, 0x05, {0x83, 0xC0, 0x50, 0x5B, 0xA3, 0xE8, 0x4C, 0xC4, 0x00}},
    {0x4C3475, 9, 0, 0x05, {0x83, 0xC0, 0x50, 0x46, 0xA3, 0xE8, 0x4C, 0xC4, 0x00}},
    {0x4C8A1E, 9, 0, 0x05, {0x83, 0xC0, 0x50, 0x5B, 0xA3, 0xE8, 0x4C, 0xC4, 0x00}},
    {0x4C8A73, 9, 0, 0x05, {0x83, 0xC0, 0x50, 0x46, 0xA3, 0xE8, 0x4C, 0xC4, 0x00}},
    {0x4C90AE, 9, 0, 0x05, {0x83, 0xC0, 0x50, 0x5B, 0xA3, 0xE8, 0x4C, 0xC4, 0x00}},
    {0x4C9103, 9, 0, 0x05, {0x83, 0xC0, 0x50, 0x46, 0xA3, 0xE8, 0x4C, 0xC4, 0x00}},
    {0x4C974E, 9, 0, 0x05, {0x83, 0xC0, 0x50, 0x5B, 0xA3, 0xE8, 0x4C, 0xC4, 0x00}},
    {0x4C97A3, 9, 0, 0x05, {0x83, 0xC0, 0x50, 0x46, 0xA3, 0xE8, 0x4C, 0xC4, 0x00}},
    {0x4C9DEE, 9, 0, 0x05, {0x83, 0xC0, 0x50, 0x5B, 0xA3, 0xE8, 0x4C, 0xC4, 0x00}},
    {0x4C9E43, 9, 0, 0x05, {0x83, 0xC0, 0x50, 0x46, 0xA3, 0xE8, 0x4C, 0xC4, 0x00}},
    {0x4CD866, 9, 0, 0x05, {0x83, 0xC0, 0x50, 0x5E, 0xA3, 0xE8, 0x4C, 0xC4, 0x00}},
    {0x4CD8CF, 9, 0, 0x05, {0x83, 0xC0, 0x50, 0x8B, 0x0D, 0xF4, 0x9C, 0x64, 0x01}},
    {0x4CDC56, 9, 0, 0x05, {0x83, 0xC0, 0x50, 0x5E, 0xA3, 0xE8, 0x4C, 0xC4, 0x00}},
    {0x4CDCBF, 9, 0, 0x05, {0x83, 0xC0, 0x50, 0x8B, 0x0D, 0xF4, 0x9C, 0x64, 0x01}},
    {0x4CE9C3, 9, 0, 0x05, {0x83, 0xC0, 0x50, 0x5E, 0xA3, 0xE8, 0x4C, 0xC4, 0x00}},
    {0x4CE9FA, 9, 0, 0x05, {0x83, 0xC0, 0x50, 0x8B, 0x0D, 0xF4, 0x9C, 0x64, 0x01}},
    {0x4CECE9, 9, 0, 0x05, {0x83, 0xC0, 0x50, 0x5E, 0xA3, 0xE8, 0x4C, 0xC4, 0x00}},
    {0x4CED2A, 9, 0, 0x05, {0x83, 0xC0, 0x50, 0x8B, 0x0D, 0xF4, 0x9C, 0x64, 0x01}},
    {0x4BAC5D, 9, 0, 0x0d, {0x83, 0xC8, 0x50, 0x8B, 0x15, 0xB4, 0x4B, 0xC4, 0x00}},
    {0x4BB3A6, 9, 0, 0x0d, {0x83, 0xC8, 0x50, 0x8B, 0x15, 0xB4, 0x4B, 0xC4, 0x00}},
    {0x4BD63B, 5, 0, 0x0d, {0x83, 0xC8, 0x50, 0x2B, 0xCA}},
    {0x4C7948, 9, 0, 0x0d, {0x83, 0xC8, 0x50, 0x8B, 0x15, 0xB4, 0x4B, 0xC4, 0x00}},
    {0x4C7A7E, 9, 0, 0x0d, {0x83, 0xC8, 0x50, 0x8B, 0x15, 0xB4, 0x4B, 0xC4, 0x00}},
    {0x4C81AB, 5, 0, 0x0d, {0x83, 0xC8, 0x50, 0x2B, 0xCA}},
    {0x4CBE07, 9, 0, 0x0d, {0x83, 0xC8, 0x50, 0x8B, 0x15, 0xB4, 0x4B, 0xC4, 0x00}},
    {0x4CCEF8, 9, 0, 0x0d, {0x83, 0xC8, 0x50, 0x8B, 0x15, 0xB4, 0x4B, 0xC4, 0x00}},
    {0x4CE1EC, 9, 0, 0x0d, {0x83, 0xC8, 0x50, 0x8B, 0x15, 0xB4, 0x4B, 0xC4, 0x00}},
    {0x4CE60D, 9, 0, 0x0d, {0x83, 0xC8, 0x50, 0x8B, 0x15, 0xB4, 0x4B, 0xC4, 0x00}},
    {0x489108, 5, 0, 0xc681, {0x83, 0xC6, 0x50, 0x85, 0xD2}},
    {0x4894B7, 5, 0, 0xc681, {0x83, 0xC6, 0x50, 0x8B, 0xD7}},
    {0x489318, 5, 0, 0xc281, {0x83, 0xC2, 0x50, 0x85, 0xC0}},
    {0x48961E, 5, 0, 0xc781, {0x83, 0xC7, 0x50, 0x85, 0xD2}},
};

/* lea/mov of the mask's address (8D /r disp32) */
static const unsigned int g_mask_refs[] = {
    0x4BAC4E, 0x4BB397, 0x4BD620, 0x4C7693, 0x4C7933, 0x4C7A69, 0x4C8187, 0x4CBDF8, 0x4CCEE9, 0x4CE1DD, 0x4CE5FE
};
static const unsigned char g_mask_ref_reg[] = {0x35, 0x35, 0x35, 0x3D, 0x35, 0x35, 0x35, 0x35, 0x35, 0x35, 0x35};

/* mov edx, 80 */
static const unsigned int g_stride_edx[] = {0x4C34D1, 0x4C35EF, 0x4C9E91, 0x4C9EEF};

static unsigned char *g_cave;
static int g_cave_used;

static unsigned char *Cave(void)
{
    if (!g_cave)
        g_cave = VirtualAlloc(NULL, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    return g_cave;
}

static unsigned char *CaveJump(unsigned char *c, unsigned int to)
{
    LONG rel = (LONG)((const unsigned char *)to - (c + 5));
    *c++ = 0xE9;
    memcpy(c, &rel, 4);
    return c + 4;
}

static int Install3D(void)
{
    static Patch p[96];
    int n = 0, i;
    unsigned int mask;

    g_stride = g_wide_w / 8;
    g_mask = VirtualAlloc(NULL, (size_t)g_stride * (VIEW_H + 8), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!g_mask || !Cave()) {
        Log("wide 3D: no memory");
        return 0;
    }
    g_mask2d = g_mask;
    mask = (unsigned int)g_mask;
    memset(p, 0, sizeof p);

    for (i = 0; i < COUNT(g_stride_sites); i++, n++) {
        unsigned char *c = g_cave + g_cave_used, *start = c;
        const unsigned char *b = g_stride_sites[i].bytes;
        int at = g_stride_sites[i].at, size = g_stride_sites[i].size;
        unsigned int opcode = g_stride_sites[i].opcode;

        memcpy(c, b, at);
        c += at;
        *c++ = (unsigned char)opcode;
        if (opcode >> 8)
            *c++ = (unsigned char)(opcode >> 8);
        memcpy(c, &g_stride, 4);
        c += 4;
        memcpy(c, b + at + 3, size - at - 3);        /* the instruction replaced is 3 bytes */
        c += size - at - 3;
        c = CaveJump(c, g_stride_sites[i].addr + size);
        g_cave_used += (int)(c - start);
        p[n].addr = g_stride_sites[i].addr;
        p[n].size = size;
        memcpy(p[n].expect, b, size);
        p[n].hook = start;
        p[n].jump = 1;
    }
    for (i = 0; i < COUNT(g_mask_refs); i++, n++) {
        p[n].addr = g_mask_refs[i];
        p[n].size = 6;
        p[n].expect[0] = 0x8D;
        p[n].expect[1] = g_mask_ref_reg[i];
        p[n].expect[2] = 0xF0, p[n].expect[3] = 0xDC, p[n].expect[4] = 0xC4, p[n].expect[5] = 0x00;
        memcpy(p[n].write, &mask, 4);
        p[n].count = 4;
        p[n].offset = 2;
    }
    for (i = 0; i < COUNT(g_stride_edx); i++, n++) {
        p[n].addr = g_stride_edx[i];
        p[n].size = 5;
        p[n].expect[0] = 0xBA, p[n].expect[1] = 0x50;
        memcpy(p[n].write, &g_stride, 4);
        p[n].count = 4;
        p[n].offset = 1;
    }
    /* mov dword [ebp-0Ch], mask: push g_mask2d / pop, which changes no register and no flag */
    for (i = 0; i < 2; i++, n++) {
        static const unsigned int at[2] = {ADDR_2D_MASK_1, ADDR_2D_MASK_2};
        static const unsigned char is[7] = {0xC7, 0x45, 0xF4, 0xF0, 0xDC, 0xC4, 0x00};
        unsigned char *c = g_cave + g_cave_used, *start = c;
        unsigned int from = (unsigned int)&g_mask2d;

        *c++ = 0xFF, *c++ = 0x35;
        memcpy(c, &from, 4);
        c += 4;
        *c++ = 0x8F, *c++ = 0x45, *c++ = 0xF4;
        c = CaveJump(c, at[i] + 7);
        g_cave_used += (int)(c - start);
        p[n].addr = at[i];
        p[n].size = 7;
        memcpy(p[n].expect, is, 7);
        p[n].hook = start;
        p[n].jump = 1;
    }
    {
        unsigned int dwords = (unsigned int)g_stride * VIEW_H / 4;
        Patch rest[] = {
            {ADDR_CLEAR_COUNT, 5, {0xB9, 0x80, 0x25, 0x00, 0x00}, NULL, {0}, 4, "3D mask cleared whole", 0, 1},
            {ADDR_MASK_WINDOWS, 6, {0x83, 0xEC, 0x20, 0x56, 0x8B, 0xF1}, (const void *)MaskWindows, {0}, 0, "3D mask windows", 1, 0},
            {ADDR_3D_BASE, 6, {0x8B, 0x0D, 0x04, 0x9D, 0x64, 0x01}, (const void *)Base3DHook, {0}, 0, "3D drawn from the left edge", 0, 0},
            {ADDR_VIEWPORT, 5, {0xE8, 0x9A, 0x7E, 0x00, 0x00}, (const void *)ViewportHook, {0}, 0, "3D clip and centre", 0, 0},
            {ADDR_PAUSE_COPY, 5, {0xA1, 0xF0, 0x9C, 0x64, 0x01}, (const void *)PauseCopyHook, {0}, 0, "pause sides dimmed", 0, 0},
        };
        memcpy(rest[0].write, &dwords, 4);
        memcpy(p + n, rest, sizeof rest);
        n += COUNT(rest);
    }
    {
        /* the sky's width and x from ours (FUN_00488F70 is entered through SkyHook, see InstallFov) */
        static const unsigned int at[3] = {ADDR_SKY_WIDTH_1, ADDR_SKY_WIDTH_2, ADDR_SKY_VIEW_X};
        static const unsigned int was[3] = {ADDR_2D_VIEW_W, ADDR_2D_VIEW_W, ADDR_VIEW_X};
        const volatile int *now[3] = {&g_sky_w, &g_sky_w, &g_sky_x};

        for (i = 0; i < 3; i++, n++) {
            p[n].addr = at[i];
            p[n].size = 5;
            p[n].expect[0] = 0xA1;
            memcpy(p[n].expect + 1, &was[i], 4);
            memcpy(p[n].write, &now[i], 4);
            p[n].count = 4;
            p[n].offset = 1;
        }
    }
    {
        /* the background colour fill: notes that it ran (mov byte [g_filled], 1), then the game's own start */
        static const unsigned char entry[8] = {0x83, 0xEC, 0x6C, 0xA1, 0x14, 0x74, 0xB4, 0x00};
        unsigned char *c = g_cave + g_cave_used, *start = c;
        unsigned int flag = (unsigned int)&g_filled;

        *c++ = 0xC6, *c++ = 0x05;
        memcpy(c, &flag, 4);
        c += 4;
        *c++ = 1;
        memcpy(c, entry, sizeof entry);
        c = CaveJump(c + sizeof entry, ADDR_FILL_COLOUR + sizeof entry);
        g_cave_used += (int)(c - start);
        p[n].addr = ADDR_FILL_COLOUR;
        p[n].size = 8;
        memcpy(p[n].expect, entry, sizeof entry);
        p[n].hook = start;
        p[n].jump = 1;
        p[n].what = "background colour noted";
        n++;
    }
    FlushInstructionCache(GetCurrentProcess(), g_cave, 4096);
    Log("wide 3D: mask row %d bytes at %08X, %d bytes of code caves", g_stride, mask, g_cave_used);
    return Apply(p, n, "wide 3D");
}

/* FieldOfView: the calls that set the projection, and the sky's function. Apart from the wide screen: it works on the
 * 4:3 picture too. */
static void InstallFov(void)
{
    static const unsigned int focal[] = {0x44D1DB, 0x43E43D, 0x43E626, 0x441300, 0x4414F2};
    static const unsigned int camera[] = {0x4056B4, 0x4056CF, 0x48647A, 0x4864DF};
    static const unsigned char entry[6] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x34};
    Patch p[COUNT(focal) + COUNT(camera) + 1];
    unsigned char *c, *start;
    int n = 0, i;

    if (!Cave()) {
        Log("field of view: no memory");
        return;
    }
    memset(p, 0, sizeof p);
    for (i = 0; i < COUNT(focal) + COUNT(camera); i++, n++) {
        int set = i < COUNT(focal);
        unsigned int at = set ? focal[i] : camera[i - COUNT(focal)];
        LONG rel = (LONG)((set ? ADDR_SET_FOCAL : ADDR_CAMERA_FOCAL) - (at + 5));
        p[n].addr = at;
        p[n].size = 5;
        p[n].expect[0] = 0xE8;
        memcpy(p[n].expect + 1, &rel, 4);
        p[n].hook = set ? (const void *)SetFocal : (const void *)CameraFocal;
        p[n].what = "focal lengths";
    }
    c = start = g_cave + g_cave_used;
    memcpy(c, entry, sizeof entry);
    c = CaveJump(c + sizeof entry, ADDR_SKY_DRAW + sizeof entry);
    g_cave_used += (int)(c - start);
    g_sky_original = (SkyFn)(void *)start;
    p[n].addr = ADDR_SKY_DRAW;
    p[n].size = 6;
    memcpy(p[n].expect, entry, sizeof entry);
    p[n].hook = (const void *)SkyHook;
    p[n].jump = 1;
    p[n].what = "sky";
    n++;
    FlushInstructionCache(GetCurrentProcess(), g_cave, 4096);
    Apply(p, n, "field of view and sky");
}

static void Install(void)
{
    const Patch timing[] = {
        {ADDR_LOOP_CHECK, 6, {0x39, 0x2D, 0x14, 0x9D, 0x64, 0x01}, (const void *)LoopHook, {0}, 0,
         "frame limiter in the main loop", 0, 0},
        {ADDR_AUTO_SKIP, 5, {0x83, 0xF9, 0x10, 0x73, 0x0B}, NULL, {0x83, 0xF9, AUTO_SKIP_MS}, 3,
         "Frame Control Auto draws every frame at 60 fps", 0, 0},
        {ADDR_OWN_TIMING, 2, {0x7D, 0x58}, NULL, {0x90, 0x90}, 2, "the game's own millisecond limiter off", 0, 0},
    };
    const Patch wide[] = {
        {ADDR_DROP_PRIMARY, 5,
         {0xA1, 0x48, 0xEA, 0x58, 0x01},
         (const void *)DropPrimaryHook, {0}, 0, "own surface released with the primary", 0, 0},
        {ADDR_MODE_OPTION_1, 6,
         {0x8B, 0x0D, 0x00, 0xB2, 0x59, 0x00},
         (const void *)ModeRead, {0}, 0, "640x480x16 only (options)", 0, 0},
        {ADDR_MODE_OPTION_2, 6,
         {0x8B, 0x0D, 0x00, 0xB2, 0x59, 0x00},
         (const void *)ModeRead, {0}, 0, "640x480x16 only (pause menu, F4)", 0, 0},
        {ADDR_MODE_SETTINGS, 6,
         {0x89, 0x0D, 0x00, 0xB2, 0x59, 0x00},
         (const void *)ModeRead, {0}, 0, "640x480x16 only (saved settings)", 0, 0},
        {ADDR_SHUTDOWN, 5,
         {0xA1, 0x14, 0x74, 0xB4, 0x00},
         (const void *)ShutdownHook, {0}, 0, "own surface released with DirectDraw", 0, 0},
        {ADDR_SET_MODE_START, 32,
         {0x8B, 0x0D, 0xB4, 0xB1, 0x59, 0x00, 0xA1, 0x44, 0xEA, 0x58, 0x01, 0x51, 0x8B, 0x0D, 0xBC, 0xB1, 0x59, 0x00, 0x8B, 0x10, 0x51, 0x8B, 0x0D, 0xB8, 0xB1, 0x59, 0x00, 0x51, 0x50, 0xFF, 0x52, 0x54},
         (const void *)SetMode, {0}, 0, "wide mode at start", 0, 0},
        {ADDR_SET_MODE_CHANGE, 32,
         {0x8B, 0x15, 0xB4, 0xB1, 0x59, 0x00, 0xA1, 0x44, 0xEA, 0x58, 0x01, 0x52, 0x8B, 0x15, 0xBC, 0xB1, 0x59, 0x00, 0x8B, 0x08, 0x52, 0x8B, 0x15, 0xB8, 0xB1, 0x59, 0x00, 0x52, 0x50, 0xFF, 0x51, 0x54},
         (const void *)SetMode, {0}, 0, "wide mode on a mode change", 0, 0},
        {ADDR_READY_START, 5,
         {0xB8, 0x01, 0x00, 0x00, 0x00},
         (const void *)SurfacesReady, {0}, 0, "surfaces at start", 0, 0},
        {ADDR_READY_CHANGE, 5,
         {0xB8, 0x01, 0x00, 0x00, 0x00},
         (const void *)SurfacesReady, {0}, 0, "surfaces on a mode change", 0, 0},
        {ADDR_LOCKED, 5,
         {0xB8, 0x01, 0x00, 0x00, 0x00},
         (const void *)LockedHook, {0}, 0, "the picture centred in the back buffer", 0, 0},
        {ADDR_PRESENT, 5,
         {0xA1, 0x60, 0xEA, 0x58, 0x01},
         (const void *)PresentHook, {0}, 0, "black around the picture", 0, 0},
        {ADDR_MOVIE_MOVE_1, 6,
         {0xFF, 0x15, 0xD0, 0xB1, 0x4D, 0x00},
         (const void *)MovieMove, {0}, 0, "movie window centred", 0, 0},
        {ADDR_MOVIE_MOVE_2, 6,
         {0xFF, 0x15, 0xD0, 0xB1, 0x4D, 0x00},
         (const void *)MovieMove, {0}, 0, "movie window centred", 0, 0},
    };

    Apply(timing, COUNT(timing), "frame rate");
    ReadAspect();
    if (g_wide_w && !Apply(wide, COUNT(wide), "wide screen")) {
        g_wide_w = g_wide_h = 0;
    } else if (g_wide_w && g_buffered) {
        char text[8];
        GetPrivateProfileStringA("LastBronxTweaks", "Wide3D", "on", text, sizeof text, g_inipath);
        if (lstrcmpiA(text, "off"))
            g_wide3d = Install3D();
        else
            Log("wide 3D off: the 4:3 picture in the middle");
    }
    InstallFov();
    CheckIni();
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved)
{
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        char *s, exe[MAX_PATH];
        DisableThreadLibraryCalls(inst);
        /* The ASI loader may load the mod into other programs of the game's folder (Setup.exe): only lb.exe is
         * patched. Elsewhere the mod does nothing, not even its log. */
        GetModuleFileNameA(NULL, exe, sizeof exe);
        s = strrchr(exe, '\\');
        if (lstrcmpiA(s ? s + 1 : exe, "lb.exe"))
            return TRUE;
        GetModuleFileNameA(inst, g_logpath, sizeof g_logpath - 4);
        strcpy(g_inipath, g_logpath);
        s = strrchr(g_inipath, '.'); if (s) strcpy(s, ".ini");
        s = strrchr(g_logpath, '.'); if (s) strcpy(s, ".log");
        DeleteFileA(g_logpath);
        Log("LastBronxTweaks %s", VERSION);
        AddVectoredExceptionHandler(1, CrashReport);   /* first: before Wine's own handlers */
        Install();
    }
    return TRUE;
}
