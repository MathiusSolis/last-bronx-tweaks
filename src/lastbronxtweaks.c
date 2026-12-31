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
 * Wide screen (INI Aspect), first part: presentation. The game does not draw a wider view yet; its 4:3 picture is in
 * the middle of a wider one.
 * - The game is held to its 640x480 16-bit mode: the 320x240 and 8-bit modes (F4, options) are not used.
 * - Presentation = buffer (default): the screen keeps the desktop's size; the game gets our own W x 480 surface as its
 *   back buffer (W from the screen's shape), stretched to the screen before each Flip.
 * - Presentation = mode: the wide display mode closest in shape (864x486 or 768x480), without a surface of ours.
 * In both, the pointer Lock gives the game is moved to the middle, GDI drawing and the movie window follow, and the
 * rest is painted black. Aspect = 4:3 patches none of this.
 *
 * Addresses are of lb.exe (image base 0x400000, no relocations); details in docs/RESEARCH.md.
 */
#define COBJMACROS
#include <windows.h>
#include <mmsystem.h>
#include <ddraw.h>
#include <digitalv.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define VERSION "0.3.0"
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
static RECT g_dest;                  /* where our surface goes on the screen */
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
        int w = g_dest.right - g_dest.left, h = g_dest.bottom - g_dest.top;
        SetMapMode(*dc, MM_ANISOTROPIC);
        SetWindowExtEx(*dc, 640, 480, NULL);
        SetViewportExtEx(*dc, MulDiv(640, w, g_frame_w), MulDiv(480, h, g_frame_h), NULL);
        SetViewportOrgEx(*dc, g_dest.left + MulDiv(g_dx, w, g_frame_w), g_dest.top, NULL);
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

    if (!back || (!g_dx && !g_dy))
        return;
    if (GAME_INT(ADDR_MODE_BPP) == 8)
        colour = PaletteColour(g_mark);
    else
        colour = g_mark ? 0x001F : 0;
    Fill(back, 0, 0, g_frame_w, g_dy, colour);
    Fill(back, 0, g_dy + 480, g_frame_w, g_frame_h, colour);
    Fill(back, 0, g_dy, g_dx, g_dy + 480, colour);
    Fill(back, g_dx + 640, g_dy, g_frame_w, g_dy + 480, colour);
}

/* Gives the game its own back buffer back and frees ours. */
__attribute__((used, force_align_arg_pointer))
static void __cdecl ReleaseOwn(void)
{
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

    /* as large as fits the screen with its shape kept; a few pixels of difference fill it */
    w = MulDiv(g_screen_h, g_wide_w, g_wide_h);
    h = g_screen_h;
    if (w > g_screen_w + g_screen_w / 100) {
        w = g_screen_w;
        h = MulDiv(g_screen_w, g_wide_h, g_wide_w);
    } else if (w > g_screen_w - g_screen_w / 100) {
        w = g_screen_w;
    }
    SetRect(&g_dest, (g_screen_w - w) / 2, (g_screen_h - h) / 2, (g_screen_w - w) / 2 + w,
            (g_screen_h - h) / 2 + h);
    Log("own %dx%d surface, shown at %ld,%ld %dx%d", g_wide_w, g_wide_h, g_dest.left, g_dest.top, w, h);
}

/* Our surface stretched onto the flip chain's back buffer, which the game then flips. */
static void Stretch(void)
{
    static int failures;
    HRESULT hr;

    if (!g_own || GAME_PTR(IDirectDrawSurface, ADDR_BACK) != g_own)
        return;
    Fill(g_real, 0, 0, g_screen_w, g_dest.top, 0);
    Fill(g_real, 0, g_dest.bottom, g_screen_w, g_screen_h, 0);
    Fill(g_real, 0, g_dest.top, g_dest.left, g_dest.bottom, 0);
    Fill(g_real, g_dest.right, g_dest.top, g_screen_w, g_dest.bottom, 0);
    hr = IDirectDrawSurface_Blt(g_real, &g_dest, g_own, NULL, DDBLT_WAIT, NULL);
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

/* The game draws through this pointer: 3D, 2D and the pause screen's copy all start at the game's 640x480. */
__attribute__((used, force_align_arg_pointer))
static int __cdecl Locked(DDSURFACEDESC *d)
{
    static int logged;

    if (!logged) {
        logged = 1;
        Log("first lock: %lux%lu, pitch %ld, picture at %d,%d", d->dwWidth, d->dwHeight, d->lPitch, g_dx, g_dy);
    }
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
}

__attribute__((naked)) static void PresentHook(void)
{
    __asm__("pushal\n\t"
            "call %P0\n\t"
            "popal\n\t"
            "movl 0x158EA60, %%eax\n\t"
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
    int dw = g_dest.right - g_dest.left;
    BOOL ok;

    if (!g_present)                  /* our surface may be released already: the screen is what counts */
        return MoveWindow(window, x + g_dx, y + g_dy, w, h, repaint);
    ok = MoveWindow(window, g_dest.left + MulDiv(x + g_dx, dw, g_frame_w), g_dest.top + MulDiv(y, dw, g_frame_w),
                    MulDiv(w, dw, g_frame_w), MulDiv(h, dw, g_frame_w), repaint);
    ScaleMovie(dw, g_frame_w);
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
        g_wide_w = ((int)(480.0f * shape / 8.0f + 0.5f)) * 8;
        if (g_wide_w > 1920)
            g_wide_w = 1920;
        g_wide_h = 480;
        Log("shape %.3f: wide screen, %dx%d picture on a %dx%d screen", shape, g_wide_w, g_wide_h, g_screen_w,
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
 * nops; otherwise "write" replaces the first "count" of them. */
typedef struct {
    unsigned int addr;
    int size;
    unsigned char expect[32];
    const void *hook;
    unsigned char write[3];
    int count;
    const char *what;
} Patch;

/* All of a group or nothing: each change needs the others of its group. Patches of one group share pages, so all of
 * them are made writable before the first write, and the protections are put back afterwards, in reverse order. */
static int Apply(const Patch *patches, int n, const char *group)
{
    DWORD old[16], unused;
    int i, j;

    Log("%s: checking %d places", group, n);
    for (i = 0; i < n; i++)
        if (memcmp((const void *)patches[i].addr, patches[i].expect, patches[i].size)) {
            Log("%s: unexpected code at %06X (%s): not the supported lb.exe, nothing patched", group,
                patches[i].addr, patches[i].what);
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
        Log("patching %06X: %s", patches[i].addr, patches[i].what);
        if (patches[i].hook) {
            LONG rel = (LONG)((const unsigned char *)patches[i].hook - (at + 5));
            at[0] = 0xE8;
            memcpy(at + 1, &rel, 4);
            memset(at + 5, 0x90, patches[i].size - 5);
        } else {
            memcpy(at, patches[i].write, patches[i].count);
        }
    }
    for (i = n - 1; i >= 0; i--) {
        VirtualProtect((void *)patches[i].addr, patches[i].size, old[i], &unused);
        FlushInstructionCache(GetCurrentProcess(), (void *)patches[i].addr, patches[i].size);
    }
    Log("%s: patched", group);
    return 1;
}

#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))

static void Install(void)
{
    const Patch timing[] = {
        {ADDR_LOOP_CHECK, 6, {0x39, 0x2D, 0x14, 0x9D, 0x64, 0x01}, (const void *)LoopHook, {0}, 0,
         "frame limiter in the main loop"},
        {ADDR_AUTO_SKIP, 5, {0x83, 0xF9, 0x10, 0x73, 0x0B}, NULL, {0x83, 0xF9, AUTO_SKIP_MS}, 3,
         "Frame Control Auto draws every frame at 60 fps"},
        {ADDR_OWN_TIMING, 2, {0x7D, 0x58}, NULL, {0x90, 0x90}, 2, "the game's own millisecond limiter off"},
    };
    const Patch wide[] = {
        {ADDR_DROP_PRIMARY, 5,
         {0xA1, 0x48, 0xEA, 0x58, 0x01},
         (const void *)DropPrimaryHook, {0}, 0, "own surface released with the primary"},
        {ADDR_MODE_OPTION_1, 6,
         {0x8B, 0x0D, 0x00, 0xB2, 0x59, 0x00},
         (const void *)ModeRead, {0}, 0, "640x480x16 only (options)"},
        {ADDR_MODE_OPTION_2, 6,
         {0x8B, 0x0D, 0x00, 0xB2, 0x59, 0x00},
         (const void *)ModeRead, {0}, 0, "640x480x16 only (pause menu, F4)"},
        {ADDR_MODE_SETTINGS, 6,
         {0x89, 0x0D, 0x00, 0xB2, 0x59, 0x00},
         (const void *)ModeRead, {0}, 0, "640x480x16 only (saved settings)"},
        {ADDR_SHUTDOWN, 5,
         {0xA1, 0x14, 0x74, 0xB4, 0x00},
         (const void *)ShutdownHook, {0}, 0, "own surface released with DirectDraw"},
        {ADDR_SET_MODE_START, 32,
         {0x8B, 0x0D, 0xB4, 0xB1, 0x59, 0x00, 0xA1, 0x44, 0xEA, 0x58, 0x01, 0x51, 0x8B, 0x0D, 0xBC, 0xB1, 0x59, 0x00, 0x8B, 0x10, 0x51, 0x8B, 0x0D, 0xB8, 0xB1, 0x59, 0x00, 0x51, 0x50, 0xFF, 0x52, 0x54},
         (const void *)SetMode, {0}, 0, "wide mode at start"},
        {ADDR_SET_MODE_CHANGE, 32,
         {0x8B, 0x15, 0xB4, 0xB1, 0x59, 0x00, 0xA1, 0x44, 0xEA, 0x58, 0x01, 0x52, 0x8B, 0x15, 0xBC, 0xB1, 0x59, 0x00, 0x8B, 0x08, 0x52, 0x8B, 0x15, 0xB8, 0xB1, 0x59, 0x00, 0x52, 0x50, 0xFF, 0x51, 0x54},
         (const void *)SetMode, {0}, 0, "wide mode on a mode change"},
        {ADDR_READY_START, 5,
         {0xB8, 0x01, 0x00, 0x00, 0x00},
         (const void *)SurfacesReady, {0}, 0, "surfaces at start"},
        {ADDR_READY_CHANGE, 5,
         {0xB8, 0x01, 0x00, 0x00, 0x00},
         (const void *)SurfacesReady, {0}, 0, "surfaces on a mode change"},
        {ADDR_LOCKED, 5,
         {0xB8, 0x01, 0x00, 0x00, 0x00},
         (const void *)LockedHook, {0}, 0, "the picture centred in the back buffer"},
        {ADDR_PRESENT, 5,
         {0xA1, 0x60, 0xEA, 0x58, 0x01},
         (const void *)PresentHook, {0}, 0, "black around the picture"},
        {ADDR_MOVIE_MOVE_1, 6,
         {0xFF, 0x15, 0xD0, 0xB1, 0x4D, 0x00},
         (const void *)MovieMove, {0}, 0, "movie window centred"},
        {ADDR_MOVIE_MOVE_2, 6,
         {0xFF, 0x15, 0xD0, 0xB1, 0x4D, 0x00},
         (const void *)MovieMove, {0}, 0, "movie window centred"},
    };

    Apply(timing, COUNT(timing), "frame rate");
    ReadAspect();
    if (g_wide_w && !Apply(wide, COUNT(wide), "wide screen"))
        g_wide_w = g_wide_h = 0;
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
