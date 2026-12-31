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
 * Addresses are of lb.exe (image base 0x400000, no relocations); details in docs/RESEARCH.md.
 */
#include <windows.h>
#include <mmsystem.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define VERSION "0.1.0"
#define GAME_RATE 60                 /* logic steps per second the game is made for */

#define ADDR_LOOP_CHECK 0x4AE1B3u    /* main loop, after the messages: cmp [1649D14h], ebp */
#define ADDR_AUTO_SKIP  0x474474u    /* Frame Control "Auto": cmp ecx, 10h (ms) */
#define ADDR_OWN_TIMING 0x4745E9u    /* fps display on and >= 35: jge to the game's millisecond limiter */

#define AUTO_SKIP_MS    25

static char g_logpath[MAX_PATH];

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

/* Each patch: the bytes expected there, and what replaces the first "size" of them. */
typedef struct {
    unsigned int addr;
    int check, size;
    unsigned char expect[8];
    unsigned char write[8];
    const char *what;
} Patch;

static void Install(void)
{
    Patch patches[] = {
        {ADDR_LOOP_CHECK, 8, 6, {0x39, 0x2D, 0x14, 0x9D, 0x64, 0x01, 0x75, 0xB7}, {0xE8, 0, 0, 0, 0, 0x90},
         "frame limiter in the main loop"},
        {ADDR_AUTO_SKIP, 5, 3, {0x83, 0xF9, 0x10, 0x73, 0x0B}, {0x83, 0xF9, AUTO_SKIP_MS},
         "Frame Control Auto draws every frame at 60 fps"},
        {ADDR_OWN_TIMING, 2, 2, {0x7D, 0x58}, {0x90, 0x90}, "the game's own millisecond limiter off"},
    };
    const int n = sizeof patches / sizeof patches[0];
    LONG rel = (LONG)((char *)LoopHook - (char *)(ADDR_LOOP_CHECK + 5));
    int i;

    memcpy(patches[0].write + 1, &rel, 4);
    /* all or nothing: the two fixes only make sense with the limiter, and it needs them */
    for (i = 0; i < n; i++)
        if (memcmp((const void *)patches[i].addr, patches[i].expect, patches[i].check)) {
            Log("unexpected code at %06X (%s): not the supported lb.exe, nothing patched", patches[i].addr,
                patches[i].what);
            return;
        }
    for (i = 0; i < n; i++) {
        void *at = (void *)patches[i].addr;
        DWORD old;
        if (!VirtualProtect(at, patches[i].size, PAGE_EXECUTE_READWRITE, &old)) {
            Log("VirtualProtect failed at %06X (error %lu): %s not applied", patches[i].addr, GetLastError(),
                patches[i].what);
            return;                  /* the limiter goes first, so nothing is left patched without it */
        }
        memcpy(at, patches[i].write, patches[i].size);
        VirtualProtect(at, patches[i].size, old, &old);
        FlushInstructionCache(GetCurrentProcess(), at, patches[i].size);
        Log("patched %06X: %s", patches[i].addr, patches[i].what);
    }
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
        s = strrchr(g_logpath, '.'); if (s) strcpy(s, ".log");
        DeleteFileA(g_logpath);
        Log("LastBronxTweaks %s", VERSION);
        Install();
    }
    return TRUE;
}
