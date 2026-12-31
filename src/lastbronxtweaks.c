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
 * - FrameRate: more frames than the game's 60 steps a second, in fights, by drawing each step's scene again with its
 *   matrices part of the way from the step before. See "interpolation" below.
 * - Menu: the pause menu has a LAST BRONX TWEAKS line with a page of the settings. See "in-game menu" below.
 * - Subpixel (INI, off by default, in progress): see "subpixel" below.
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

#define VERSION "0.9.1"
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
#define ADDR_GUARD_RIGHT     0xB23120u   /* int 1151: right edge the sorted list's polygons must be inside */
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

static int g_subpixel;                        /* INI Subpixel */
static unsigned int g_sub_quads, g_sub_shifted, g_sub_missed;   /* for the log */
static void CheckIni(void);
static void MeasureBlank(void);

/* ---- interpolation (INI FrameRate) ----
 *
 * The game draws as it runs its step: the step's code hands each mesh to FUN_004B5370 (FUN_004B78C0 for trails) with
 * the model-view matrix and projection in a block of globals, which projects, clips and files its polygons; the main
 * loop then rasterizes them, with the 2D, and flips. So an in-between picture can be drawn without running any game
 * logic: the calls of each step are recorded, and replayed with their matrices part of the way from the step before,
 * then the game's own drawing functions are called again. Meshes are matched between the two steps by their address and
 * order. Nothing the game keeps is changed: what the drawing consumes is saved and put back.
 *
 * Pacing: a step's frames are spread over its 1/60 s; frame "alpha" shows the pose between the step before (0) and the
 * step (1) at alpha of that time, so what is on screen runs up to one step behind. Only fights (and replays and demos,
 * which run FUN_00443460); menus, pause, movies and camera cuts show the game's own frames. */

#define SPRITES_AT   0x1606300u  /* the 2D lists: 6 blocks of 520 {used, x, y, image, flags} */
#define SPRITE_BLOCKS 6
#define SPRITES      (SPRITE_BLOCKS * 520)
#define CAMERA_EYE   0x2124D18u  /* three floats; the fight camera's look-at point follows */
#define CAMERA_AT    0x2124D24u
#define STATE_AT     0xB478F0u   /* matrices (B478F0 for trails, B47920 for meshes), centre, focal lengths, light */
#define STATE_SIZE   0xF0
#define LENS_AT      0x59FEC0u   /* the centre and focal lengths the sorted list's projection uses */
#define LENS_SIZE    24
#define MAX_DRAWS    4096
#define STACK_COPY   1024        /* floats kept of a mesh that lives on the stack */
#define ARENA        (768 * 1024)/* dwords a step: vertex, face and attribute arrays kept */
#define MAX_FACES    4096
#define MAX_VERTICES 8192

/* What draws: a mesh (FUN_004B5370), a trail (FUN_004B78C0), a mesh of the sorted list (FUN_00495320: the fighters),
 * a trail of that list (FUN_00496BA0), the stage's animated pieces of that list (FUN_00496B40). */
enum { MESH, TRAIL, SORTED, SORTED_TRAIL, SORTED_STAGE, KINDS };

typedef struct {
    unsigned char kind, flush, used;
    unsigned int args[17];
    unsigned char state[STATE_SIZE];
    unsigned char lens[LENS_SIZE];
    unsigned int layer, flag;            /* 0x164CA64, 0x1630780 */
    unsigned int texture[2];             /* 0x164BE0C, 0x164BE10: whose textures the list's polygons take */
    int faces, attributes;               /* SORTED: copies of the face and attribute arrays in the arena */
    unsigned int mesh[5];                /* SORTED: its description {vertices, count, faces, count, attributes} */
    int vertices, nv;                    /* its vertex array (or a trail's 4 points) in the arena, x y z each */
} Draw;

static Draw g_draws[2][MAX_DRAWS];
static int g_count[2], g_cur;
static unsigned int g_draws_turn[2];
static float g_arena[2][ARENA];
static int g_arena_used, g_arena_over;       /* an array did not fit this step */
static unsigned int g_pool_seen;
static unsigned int g_turn;
static LONGLONG g_turn_start, g_qpc_freq;
static volatile unsigned char g_fight;      /* this turn drew a fight's scene */
static int g_rate = GAME_RATE;               /* INI FrameRate */
static int g_interp_ok;                      /* the hooks are in */
static unsigned int g_tramp[KINDS];

/* Why a picture got no frame before it. */
enum { NOT_DRAWN, PAUSED, NO_STEP_BEFORE, FEW_DRAWS, UNPAIRED, JUMPED_AWAY, LATE, FULL, REASONS };

/* Measurements, written to the log every 10 s of fighting. */
static struct {
    int kept[KINDS], paired[KINDS], jumped[KINDS], moved[KINDS];   /* per draw, over the steps tweened */
    double matrix[KINDS], matrix_most[KINDS], points[KINDS], points_most[KINDS], replayed[KINDS];
    int steps, still, in_between, at_one;
    int pictures, outside_fight, skipped[REASONS];
    double alpha_sum, alpha_low, alpha_high;
    int gaps[8];
    double gap_sum, gap_low, gap_high;
    int gap_n;
    double step_sum, step_low, step_high;     /* the step's own picture: Flip relative to the step's end, ms */
    int step_n;
    double ready_sum, ready_high;            /* from the step's start to its picture being drawn, ms */
    int ready_n;
    LONGLONG last_flip;
    int last_what;
    double last_in_turn, camera_move, camera_turn, present_sum, present_high;
    int camera_cuts, long_gaps, presents, sprites, sprite_steps, sprites_moved, sprites_far;
} g_stat;
static int g_sprite[2][SPRITES][5];       /* the 2D lists of the last two steps drawn */
static int g_capture;                     /* INI Capture: pictures of a few steps written to disk */
static int g_vsync;                       /* INI VSync: wait for the vertical blank before each Flip */static float g_camera[2][6];              /* eye and look-at point of the last two steps drawn */

/* what the game's drawing consumes, as it was before the step was drawn */
static const unsigned int g_saved_at[] = {0x161A9CC, 0x161A9AC, 0x1615E70, 0x161A978, 0x16062F8, 0x16062FC, 0x1615E68,
                                         0x164CA60};      /* the last: FUN_00494FB0 empties its list */
#define SAVED (int)(sizeof g_saved_at / sizeof g_saved_at[0])
static unsigned int g_before[SAVED], g_before_prev[SAVED];
static unsigned int g_before_turn, g_before_prev_turn;
static int g_snapped;

static void TurnStarts(LONGLONG now, LONGLONG freq)
{
    g_turn++;
    g_turn_start = now;
    g_qpc_freq = freq;
    g_fight = 0;
    g_snapped = 0;
    if (g_count[g_cur])
        g_cur ^= 1;
    g_arena_used = 0;
    g_arena_over = 0;
    g_count[g_cur] = 0;
    g_pool_seen = *(const volatile unsigned int *)0xB47C74;
}

/* Room in this step's arena for "n" floats; -1 if it is full. */
static int Keep(const void *from, int n)
{
    int at = g_arena_used;

    if (n < 0 || at + n > ARENA) {
        g_arena_over = 1;
        return -1;
    }
    if (from)
        memcpy(g_arena[g_cur] + at, from, n * sizeof(float));
    g_arena_used += n;
    return at;
}

/* Keeps one drawing call with everything it reads that changes. "regs" is the pushal block at the function's entry:
 * edi esi ebp esp ebx edx ecx eax, then the return address and the stack arguments. */
__attribute__((used, force_align_arg_pointer))
static void __cdecl Record(int kind, const unsigned int *regs)
{
    Draw *d;
    unsigned int pool, mesh;
    const unsigned int *stack = regs + 9;
    NT_TIB *tib;
    int i;

    if (g_rate <= GAME_RATE || g_count[g_cur] >= MAX_DRAWS)
        return;
    d = &g_draws[g_cur][g_count[g_cur]++];
    g_draws_turn[g_cur] = g_turn;
    d->kind = (unsigned char)kind;
    pool = *(const volatile unsigned int *)0xB47C74;    /* the polygons filed were moved to the draw list: a layer */
    d->flush = pool != g_pool_seen;
    g_pool_seen = pool;
    d->nv = 0;
    d->vertices = -1;
    d->faces = d->attributes = -1;
    memset(d->args, 0, sizeof d->args);
    memcpy(d->state, (const void *)STATE_AT, STATE_SIZE);
    memcpy(d->lens, (const void *)LENS_AT, LENS_SIZE);
    d->layer = *(const volatile unsigned int *)0x164CA64;
    d->flag = *(const volatile unsigned int *)0x1630780;
    d->texture[0] = *(const volatile unsigned int *)0x164BE0C;
    d->texture[1] = *(const volatile unsigned int *)0x164BE10;
    switch (kind) {
    case MESH:
        memcpy(d->args, stack, 3 * sizeof *stack);
        mesh = d->args[2];
        tib = (NT_TIB *)NtCurrentTeb();
        if (mesh >= (unsigned int)&mesh && mesh < (unsigned int)tib->StackBase) {   /* a local array */
            unsigned int n = ((unsigned int)tib->StackBase - mesh) / 4;
            int at = Keep((const void *)mesh, n > STACK_COPY ? STACK_COPY : (int)n);
            if (at >= 0)
                d->args[2] = (unsigned int)(g_arena[g_cur] + at);
        }
        break;
    case TRAIL:
        memcpy(d->args, stack, 17 * sizeof *stack);
        break;
    case SORTED:
        d->args[0] = regs[6];            /* ecx: the mesh's description */
        if (regs[6]) {
            memcpy(d->mesh, (const void *)regs[6], sizeof d->mesh);
            if ((int)d->mesh[1] > 0 && d->mesh[1] <= MAX_VERTICES) {
                d->vertices = Keep((const void *)d->mesh[0], d->mesh[1] * 3);
                d->nv = d->vertices < 0 ? 0 : (int)d->mesh[1];
            }
            if ((int)d->mesh[3] > 0 && d->mesh[3] <= MAX_FACES) {   /* 7 dwords a face, 8 of attributes */
                d->faces = Keep((const void *)d->mesh[2], d->mesh[3] * 7);
                d->attributes = Keep((const void *)d->mesh[4], d->mesh[3] * 8);
            }
        }
        break;
    case SORTED_TRAIL:
        d->args[0] = regs[6];
        d->args[1] = regs[5];
        for (i = 0; i < 3; i++)
            d->args[2 + i] = stack[i];
        d->vertices = Keep(NULL, 12);    /* the four points, passed by address */
        if (d->vertices >= 0) {
            d->nv = 4;
            for (i = 0; i < 4; i++)
                memcpy(g_arena[g_cur] + d->vertices + 3 * i, (const void *)d->args[1 + i], 3 * sizeof(float));
        }
        break;
    }
}

#define RECORD_HOOK(name, kind) \
    __attribute__((naked)) static void name(void) \
    { \
        __asm__("pushal\n\t" \
                "pushl %%esp\n\t" \
                "pushl %1\n\t" \
                "call %P0\n\t" \
                "addl $8, %%esp\n\t" \
                "popal\n\t" \
                "jmp *%2" : : "i"(Record), "i"(kind), "m"(g_tramp[kind])); \
    }

RECORD_HOOK(RecordMesh, MESH)
RECORD_HOOK(RecordTrail, TRAIL)
RECORD_HOOK(RecordSorted, SORTED)
RECORD_HOOK(RecordSortedTrail, SORTED_TRAIL)
RECORD_HOOK(RecordSortedStage, SORTED_STAGE)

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
    if (g_subpixel && g_turn % 600 == 599)
        Log("subpixel: %u quads noted, %u drawn with their remainders, %u without", g_sub_quads, g_sub_shifted,
            g_sub_missed), g_sub_quads = g_sub_shifted = g_sub_missed = 0;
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
    TurnStarts(due, freq);           /* the turn's scheduled start: its frames are spread from it */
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
    MeasureBlank();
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
static void ReadRate(void);
static void ReadSubpixel(void);

static void CheckIni(void)
{
    WIN32_FILE_ATTRIBUTE_DATA now;

    if (!GetFileAttributesExA(g_inipath, GetFileExInfoStandard, &now) ||
        !CompareFileTime(&now.ftLastWriteTime, &g_ini_time))
        return;
    g_ini_time = now.ftLastWriteTime;
    ReadFov();
    ReadRate();
    ReadSubpixel();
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
    if (!g_snapped && g_count[g_cur] && g_draws_turn[g_cur] == g_turn) {   /* the first lock after the step */
        int i;
        g_snapped = 1;
        memcpy(g_before_prev, g_before, sizeof g_before);
        g_before_prev_turn = g_before_turn;
        for (i = 0; i < SAVED; i++)
            g_before[i] = *(const volatile unsigned int *)g_saved_at[i];
        g_before_turn = g_turn;
        memcpy(g_sprite[0], g_sprite[1], sizeof g_sprite[0]);
        memcpy(g_sprite[1], (const void *)SPRITES_AT, sizeof g_sprite[1]);
        memcpy(g_camera[0], g_camera[1], sizeof g_camera[0]);
        memcpy(g_camera[1], (const void *)CAMERA_EYE, 12);
        memcpy(g_camera[1] + 3, (const void *)CAMERA_AT, 12);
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

/* Calls a function of the game that need not keep any register, and leaves the FPU free after its MMX. */
__attribute__((naked)) static void __cdecl Call(unsigned int function __attribute__((unused)), unsigned int ecx __attribute__((unused)))
{
    __asm__("pushal\n\t"
            "movl 36(%esp), %eax\n\t"
            "movl 40(%esp), %ecx\n\t"
            "cld\n\t"
            "call *%eax\n\t"
            "popal\n\t"
            "emms\n\t"
            "ret");
}

/* FUN_0041C160(cl, dl, third): the background colour fill. */
__attribute__((naked)) static void __cdecl CallFill(unsigned int cl __attribute__((unused)), unsigned int dl __attribute__((unused)),
                             unsigned int third __attribute__((unused)))
{
    __asm__("pushal\n\t"
            "movl 36(%esp), %ecx\n\t"
            "movl 40(%esp), %edx\n\t"
            "pushl 44(%esp)\n\t"
            "movl $0x41C160, %eax\n\t"
            "call *%eax\n\t"
            "popal\n\t"
            "ret");
}

/* Whether two draws are the same thing: the same kind and object and, for a mesh of the sorted list, the same sizes and
 * textures (which tell the fighters apart). Array addresses are not compared: they may differ from step to step. */
static int Same(const Draw *a, const Draw *b)
{
    if (a->kind != b->kind || a->nv != b->nv)
        return 0;
    if (a->kind == MESH)
        return a->args[2] == b->args[2] && a->args[0] == b->args[0];
    if (a->kind == TRAIL)
        return a->args[8] == b->args[8] && a->args[0] == b->args[0];
    if (a->kind == SORTED && a->args[0])
        return a->args[0] == b->args[0] && a->mesh[3] == b->mesh[3] && a->texture[0] == b->texture[0] &&
               a->texture[1] == b->texture[1];
    return a->args[0] == b->args[0];
}

/* The draw of prev that is the same thing as cur, taken in order. */
static int Match(const Draw *cur, Draw *prev, int count, int *cursor)
{
    int i, j;

    for (i = 0; i < count; i++) {
        j = (*cursor + i) % count;
        if (!prev[j].used && Same(cur, &prev[j])) {
            prev[j].used = 1;
            *cursor = j + 1;
            return j;
        }
    }
    return -1;
}

/* Where the draw's matrix is in its saved state: 9 rotation floats, then the translation. */
static int MatrixAt(const Draw *d) { return d->kind == TRAIL ? 0 : 0xB47920 - STATE_AT; }

static int Jumped(const float *a, const float *b)
{
    float turn = 0, move = 0, size = 0;
    int i;

    for (i = 0; i < 9; i++)
        turn += fabsf(a[i] - b[i]);   /* limbs turn far in a step: only a different thing turns this much */
    for (i = 9; i < 12; i++) {
        move += (a[i] - b[i]) * (a[i] - b[i]);
        size += b[i] * b[i];
    }
    return !(turn < 4.0f) || !(move < 1.0f + 0.25f * size);
}

static int g_match[MAX_DRAWS];

/* A real cut: the camera is somewhere else, or looks another way, far beyond what it does in 1/60 s. */
static int CameraCut(void)
{
    const float *a = g_camera[0], *b = g_camera[1];
    double move = 0, reach = 0, da[3], db[3], la = 0, lb = 0, dot = 0, turn = 0;
    int i;

    for (i = 0; i < 3; i++) {
        move += ((double)b[i] - a[i]) * ((double)b[i] - a[i]);
        da[i] = (double)a[3 + i] - a[i];
        db[i] = (double)b[3 + i] - b[i];
        la += da[i] * da[i];
        lb += db[i] * db[i];
        dot += da[i] * db[i];
    }
    move = sqrt(move);
    reach = sqrt(lb);
    if (la > 0 && lb > 0) {
        double c = dot / sqrt(la * lb);
        turn = acos(c > 1 ? 1 : c < -1 ? -1 : c) * 180.0 / 3.14159265358979323846;
    }
    if (move > g_stat.camera_move)
        g_stat.camera_move = move;
    if (turn > g_stat.camera_turn)
        g_stat.camera_turn = turn;
    if (turn > 25.0 || (reach > 0 && move > 0.5 * reach)) {
        if (g_stat.camera_cuts++ < 4)
            Log("  camera cut: moved %.2f (it looks %.2f far), turned %.1f degrees", move, reach, turn);
        return 1;
    }
    return 0;
}

/* Pairs the two steps' draws, measuring how much changed; 0 if the picture changed too much to be tweened (a camera
 * cut, a new scene). */
static int Pair(void)
{
    Draw *cur = g_draws[g_cur], *prev = g_draws[g_cur ^ 1];
    int n = g_count[g_cur], m = g_count[g_cur ^ 1], i, k, cursor = 0, matched = 0, jumps = 0, moved = 0;

    if (CameraCut()) {
        g_stat.skipped[JUMPED_AWAY]++;
        return 0;
    }
    for (i = 0; i < m; i++)
        prev[i].used = 0;
    for (i = 0; i < n; i++) {
        int j = Match(&cur[i], prev, m, &cursor), kind = cur[i].kind;
        g_stat.kept[kind]++;
        if (j >= 0) {
            const float *a = (const float *)(prev[j].state + MatrixAt(&cur[i]));
            const float *b = (const float *)(cur[i].state + MatrixAt(&cur[i]));
            double matrix = 0, points = 0;
            matched++;
            g_stat.paired[kind]++;
            for (k = 0; k < 12; k++)
                matrix += fabs((double)a[k] - b[k]);
            for (k = 0; k < 3 * cur[i].nv; k++)
                points += fabs((double)g_arena[g_cur][cur[i].vertices + k] -
                               g_arena[g_cur ^ 1][prev[j].vertices + k]);
            if (cur[i].nv)
                points /= 3 * cur[i].nv;
            g_stat.matrix[kind] += matrix;
            g_stat.points[kind] += points;
            if (matrix > g_stat.matrix_most[kind])
                g_stat.matrix_most[kind] = matrix;
            if (points > g_stat.points_most[kind])
                g_stat.points_most[kind] = points;
            if (matrix > 1e-4 || points > 1e-4) {
                g_stat.moved[kind]++;
                moved++;
            }
            if (Jumped(a, b) || points > 200.0) {
                jumps++;
                g_stat.jumped[kind]++;
                j = -1;                  /* that one stays where the step has it */
            }
        }
        g_match[i] = j;
    }
    if (matched * 10 < n * 7) {
        g_stat.skipped[UNPAIRED]++;
        return 0;
    }
    if (jumps * 2 > n) {
        g_stat.skipped[JUMPED_AWAY]++;
        return 0;
    }
    g_stat.steps++;
    if (!moved)
        g_stat.still++;
    return 1;
}

typedef void (__cdecl *Draw17)(unsigned int, unsigned int, unsigned int, unsigned int, unsigned int, unsigned int,
                               unsigned int, unsigned int, unsigned int, unsigned int, unsigned int, unsigned int,
                               unsigned int, unsigned int, unsigned int, unsigned int, unsigned int);
typedef void (__attribute__((fastcall)) *SortedFn)(const void *mesh);
typedef void (__attribute__((fastcall)) *SortedTrailFn)(unsigned int, const float *, const float *, const float *,
                                                        const float *);

/* Draws the step's scene again, with each matrix and vertex array "alpha" of the way from the step before. */
static void Replay(float alpha)
{
    static float points[3 * MAX_VERTICES];
    const Draw *cur = g_draws[g_cur], *prev = g_draws[g_cur ^ 1];
    unsigned char state[STATE_SIZE], lens[LENS_SIZE];
    unsigned int layer = *(const volatile unsigned int *)0x164CA64;
    unsigned int flag = *(const volatile unsigned int *)0x1630780;
    unsigned int texture0 = *(const volatile unsigned int *)0x164BE0C;
    unsigned int texture1 = *(const volatile unsigned int *)0x164BE10;
    int i, k;

    memcpy(state, (const void *)STATE_AT, STATE_SIZE);
    memcpy(lens, (const void *)LENS_AT, LENS_SIZE);
    Call(0x494C40, 0);                   /* the sorted list starts empty, as at the start of a step */
    for (i = 0; i < g_count[g_cur]; i++) {
        const Draw *d = &cur[i];
        const Draw *from = g_match[i] >= 0 ? &prev[g_match[i]] : NULL;
        const unsigned int *a = d->args;

        if (d->flush)
            Call(0x43B8C0, 0);
        memcpy((void *)STATE_AT, d->state, STATE_SIZE);
        memcpy((void *)LENS_AT, d->lens, LENS_SIZE);
        *(volatile unsigned int *)0x164CA64 = d->layer;
        *(volatile unsigned int *)0x1630780 = d->flag;
        *(volatile unsigned int *)0x164BE0C = d->texture[0];
        *(volatile unsigned int *)0x164BE10 = d->texture[1];
        if (from) {
            const float *f = (const float *)(from->state + MatrixAt(d));
            const float *t = (const float *)(d->state + MatrixAt(d));
            float *out = (float *)(STATE_AT + MatrixAt(d));
            for (k = 0; k < 12; k++)
                out[k] = f[k] + (t[k] - f[k]) * alpha;
            /* a straight blend of two rotations is shorter than either: give each row its length back */
            for (k = 0; k < 9; k += 3) {
                float lf = sqrtf(f[k] * f[k] + f[k + 1] * f[k + 1] + f[k + 2] * f[k + 2]);
                float lt = sqrtf(t[k] * t[k] + t[k + 1] * t[k + 1] + t[k + 2] * t[k + 2]);
                float lo = sqrtf(out[k] * out[k] + out[k + 1] * out[k + 1] + out[k + 2] * out[k + 2]);
                if (lo > 1e-6f) {
                    float r = (lf + (lt - lf) * alpha) / lo;
                    out[k] *= r;
                    out[k + 1] *= r;
                    out[k + 2] *= r;
                }
            }
            for (k = 0; k < 12; k++)
                g_stat.replayed[d->kind] += fabs((double)out[k] - t[k]);
        }
        for (k = 0; k < 3 * d->nv; k++) {
            float t = g_arena[g_cur][d->vertices + k];
            points[k] = from ? g_arena[g_cur ^ 1][from->vertices + k] * (1.0f - alpha) + t * alpha : t;
            if (from)
                g_stat.replayed[d->kind] += fabs((double)points[k] - t) / (3 * d->nv);
        }
        if (d->kind == TRAIL && from) {
            /* the trail's points come by value: arguments 2 to 7 and 11 to 16 */
            static const int point[12] = {2, 3, 4, 5, 6, 7, 11, 12, 13, 14, 15, 16};
            unsigned int tween[17];
            Draw17 volatile f = (Draw17)g_tramp[TRAIL];
            memcpy(tween, d->args, sizeof tween);
            for (k = 0; k < 12; k++) {
                float u, v, w;
                memcpy(&u, &from->args[point[k]], 4);
                memcpy(&v, &d->args[point[k]], 4);
                if (!(fabsf(v - u) < 200.0f))
                    continue;
                w = u + (v - u) * alpha;
                memcpy(&tween[point[k]], &w, 4);
                g_stat.replayed[TRAIL] += fabs((double)w - v);
            }
            f(tween[0], tween[1], tween[2], tween[3], tween[4], tween[5], tween[6], tween[7], tween[8], tween[9],
              tween[10], tween[11], tween[12], tween[13], tween[14], tween[15], tween[16]);
            continue;
        }
        switch (d->kind) {
        case MESH:
        case TRAIL: {
            Draw17 volatile f = (Draw17)g_tramp[d->kind];
            f(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], a[11], a[12], a[13], a[14], a[15],
              a[16]);
            break;
        }
        case SORTED: {
            SortedFn volatile f = (SortedFn)g_tramp[SORTED];
            unsigned int mesh[5];
            memcpy(mesh, d->mesh, sizeof mesh);
            if (a[0]) {
                /* as at the step: positions in between, faces and attributes (which the list keeps a pointer to) the
                 * step's copies; texture coordinates are never touched */
                if (d->nv)
                    mesh[0] = (unsigned int)points;
                if (d->faces >= 0 && d->attributes >= 0) {
                    mesh[2] = (unsigned int)(g_arena[g_cur] + d->faces);
                    mesh[4] = (unsigned int)(g_arena[g_cur] + d->attributes);
                }
                f(mesh);
            }
            break;
        }
        case SORTED_TRAIL: {
            SortedTrailFn volatile f = (SortedTrailFn)g_tramp[SORTED_TRAIL];
            if (d->nv)
                f(a[0], points, points + 3, points + 6, points + 9);
            break;
        }
        case SORTED_STAGE:
            Call(g_tramp[SORTED_STAGE], 0);
            break;
        }
    }
    memcpy((void *)STATE_AT, state, STATE_SIZE);
    memcpy((void *)LENS_AT, lens, LENS_SIZE);
    *(volatile unsigned int *)0x164CA64 = layer;
    *(volatile unsigned int *)0x1630780 = flag;
    *(volatile unsigned int *)0x164BE0C = texture0;
    *(volatile unsigned int *)0x164BE10 = texture1;
}

/* The sky's column goes round at 2560: take the short way. */
static unsigned int Between(unsigned int from, unsigned int to, float alpha, int wrap)
{
    int d = (int)(to - from), v;

    if (wrap) {
        d = ((d % wrap) + wrap) % wrap;
        if (d > wrap / 2)
            d -= wrap;
    }
    if (d > 200 || d < -200)
        return to;
    v = (int)from + (int)(d * alpha);
    if (wrap)
        v = ((v % wrap) + wrap) % wrap;
    return (unsigned int)v;
}

/* The 2D pictures that moved between the two steps (same place in the list, same image) are put part of the way; what
 * stays put (the HUD, text) is as the step has it either way. A long jump is a different thing in the same place. */
static void TweenSprites(float alpha)
{
    int (*list)[5] = (int (*)[5])SPRITES_AT;
    int i;

    for (i = 0; i < SPRITES; i++) {
        const int *a = g_sprite[0][i], *b = g_sprite[1][i];
        int dx = b[1] - a[1], dy = b[2] - a[2];

        if (!a[0] || !b[0] || a[3] != b[3] || (!dx && !dy) || abs(dx) > 96 || abs(dy) > 96)
            continue;
        list[i][1] = a[1] + (int)floorf(dx * alpha + 0.5f);
        list[i][2] = a[2] + (int)floorf(dy * alpha + 0.5f);
    }
}

/* One picture at "alpha" into the game's back buffer: the main loop's drawing (0x4AE2C0 on) done again. */
static void DrawFrame(float alpha, int filled, int sky_between)
{
    unsigned int state = *(const volatile unsigned int *)0x20FFD08, sub = *(const volatile unsigned int *)0x20FFD10;
    unsigned int base, pitch;
    int i;

    for (i = 0; i < SAVED; i++)
        *(volatile unsigned int *)g_saved_at[i] = g_before[i];
    if (sky_between) {           /* 16062F8 and 1615E68 are columns, 16062FC the row */
        *(volatile unsigned int *)0x16062F8 = Between(g_before_prev[4], g_before[4], alpha, 2560);
        *(volatile unsigned int *)0x16062FC = Between(g_before_prev[5], g_before[5], alpha, 0);
        *(volatile unsigned int *)0x1615E68 = Between(g_before_prev[6], g_before[6], alpha, 2560);
    }
    g_sky_drawn = 0;
    g_filled = 0;
    if (sky_between)             /* the snapshot before is the step before's */
        TweenSprites(alpha);

    /* the coverage mask, as the main loop sets it up */
    if (state == 5)
        Call(0x475CF0, 0);
    else if (state == 6 && sub == 0x1E)
        Call(0x475C90, 0);
    else if (state == 6 && sub == 0x16)
        Call(0x475CA0, 0);
    else
        Call(0x43B900, 0);

    Replay(alpha);

    if (filled) {
        unsigned int k = *(const volatile unsigned int *)0x164BE08;
        if (k < 9 || (k >= 10 && k < 19)) {
            const unsigned char *c = (const unsigned char *)0x1649D30 + 3 * (k < 9 ? k : k - 10);
            CallFill(c[0], c[1], c[2]);
        }
    }
    Call(0x41BED0, 0x2100160);
    if (!*(const volatile int *)0x158EA58)
        return;                                              /* not locked */
    pitch = *(const volatile unsigned int *)0x2100170;
    base = *(const volatile unsigned int *)0x2100184;
    *(volatile unsigned int *)ADDR_PITCH_3D = pitch;
    *(volatile unsigned int *)ADDR_BASE_3D = base;
    Call(0x475B20, 0);
    Call(0x4896D0, 0x2100160);
    Before3D();
    *(volatile unsigned int *)ADDR_BASE_3D = base + GAME_INT(ADDR_VIEW_Y) * pitch + g_view_x_3d * 2;
    Call(*(const volatile int *)0x1649CE8 ? 0x43B8F0 : 0x43B8E0, 0);
    Call(0x494FB0, 0);
    *(volatile unsigned int *)ADDR_BASE_3D = base;
    Call(0x48E930, 0x2100160);
    Call(0x41BF10, 0);
}

/* The 2D lists as they are now, and back. */
static int g_sprite_now[SPRITES][5];

static void WaitUntil(LONGLONG due)
{
    LARGE_INTEGER t;

    QueryPerformanceCounter(&t);
    while (t.QuadPart < due) {
        if (due - t.QuadPart > g_qpc_freq / 500)
            Sleep(1);
        else
            YieldProcessor();
        QueryPerformanceCounter(&t);
    }
}

/* The step's own picture kept aside while the in-between ones are drawn over it. */
static int Hold(unsigned short *hold, int back)
{
    DDSURFACEDESC d;
    int row;

    memset(&d, 0, sizeof d);
    d.dwSize = sizeof d;
    if (FAILED(IDirectDrawSurface_Lock(g_own, NULL, &d, DDLOCK_WAIT, NULL)))
        return 0;
    for (row = 0; row < g_wide_h; row++) {
        void *line = (char *)d.lpSurface + row * d.lPitch;
        if (back)
            memcpy(line, hold + row * g_wide_w, g_wide_w * 2);
        else
            memcpy(hold + row * g_wide_w, line, g_wide_w * 2);
    }
    IDirectDrawSurface_Unlock(g_own, NULL);
    return 1;
}

static struct {
    double sum, most;
    int n;
} g_blank;                                /* time spent waiting for the vertical blank */

/* INI VSync = on: the Flip that follows is made right after the display's vertical blank begins, if Wine's DirectDraw
 * tells when that is (the log's measurement says). */
static void WaitBlank(void)
{
    IDirectDraw *dd = GAME_PTR(IDirectDraw, ADDR_DDRAW);
    LARGE_INTEGER a, b;
    double ms;

    if (!g_vsync || !dd || !g_qpc_freq)
        return;
    QueryPerformanceCounter(&a);
    IDirectDraw_WaitForVerticalBlank(dd, DDWAITVB_BLOCKBEGIN, NULL);
    QueryPerformanceCounter(&b);
    ms = (b.QuadPart - a.QuadPart) * 1000.0 / g_qpc_freq;
    g_blank.sum += ms;
    g_blank.n++;
    if (ms > g_blank.most)
        g_blank.most = ms;
}

/* Once: what DirectDraw says of the display, and how far apart its vertical blanks come (20 of them). */
static void MeasureBlank(void)
{
    static int done;
    IDirectDraw *dd = GAME_PTR(IDirectDraw, ADDR_DDRAW);
    LARGE_INTEGER freq, last, t;
    double ms, low = 1e9, high = 0, sum = 0;
    DWORD hz = 0;
    HRESULT hr, waited = DD_OK;
    int i;

    if (done || !dd)
        return;
    done = 1;
    QueryPerformanceFrequency(&freq);
    hr = IDirectDraw_GetMonitorFrequency(dd, &hz);
    IDirectDraw_WaitForVerticalBlank(dd, DDWAITVB_BLOCKBEGIN, NULL);
    QueryPerformanceCounter(&last);
    for (i = 0; i < 20 && SUCCEEDED(waited); i++) {
        waited = IDirectDraw_WaitForVerticalBlank(dd, DDWAITVB_BLOCKBEGIN, NULL);
        QueryPerformanceCounter(&t);
        ms = (t.QuadPart - last.QuadPart) * 1000.0 / freq.QuadPart;
        last = t;
        sum += ms;
        if (ms < low)
            low = ms;
        if (ms > high)
            high = ms;
    }
    Log("display: %lu Hz (%08lX); vertical blank waits %08lX, apart %.3f to %.3f ms, average %.3f", hz, hr, waited,
        low, high, i ? sum / i : 0.0);
}

/* A Flip is about to happen: the time since the one before. */
static void CountFlip(int what)                 /* 0 an in-between frame, 1 the game's own Flip */
{
    static const double edge[7] = {2, 6, 7.5, 9.2, 10.5, 14, 19};
    LARGE_INTEGER t;
    double ms;
    int i;

    double in_turn;

    QueryPerformanceCounter(&t);
    in_turn = g_qpc_freq ? (t.QuadPart - g_turn_start) * 1000.0 / g_qpc_freq : 0;
    if (g_qpc_freq && g_stat.last_flip) {
        ms = (t.QuadPart - g_stat.last_flip) * 1000.0 / g_qpc_freq;
        if (ms < 100.0) {
            for (i = 0; i < 7 && ms >= edge[i]; i++)
                ;
            g_stat.gaps[i]++;
            g_stat.gap_sum += ms;
            if (!g_stat.gap_n || ms < g_stat.gap_low)
                g_stat.gap_low = ms;
            if (ms > g_stat.gap_high)
                g_stat.gap_high = ms;
            g_stat.gap_n++;
        }
        if (ms >= 12.0 && ms < 100.0 && g_stat.long_gaps++ < 6)
            Log("  gap %.1f ms: %s flip %.1f ms into its step, after an %s flip %.1f ms into its step", ms,
                what ? "a step's" : "an in-between", in_turn, g_stat.last_what ? "own" : "in-between",
                g_stat.last_in_turn);
    }
    g_stat.last_flip = t.QuadPart;
    g_stat.last_what = what;
    g_stat.last_in_turn = in_turn;
}

static void Report(int frames, int dropped, int cuts, int steps, double drawn_ms)
{
    static const char *const name[KINDS] = {"meshes", "trails", "fighter meshes (sorted list)", "sorted trails",
                                            "stage pieces"};
    int k, st = g_stat.steps ? g_stat.steps : 1;

    Log("interpolation: %.1f frames a second of 3D (asked %d), %d left out as late, %.1f ms a drawn frame, "
        "%d cuts", steps ? frames * (double)GAME_RATE / steps : 0.0, g_rate, dropped, drawn_ms, cuts);
    for (k = 0; k < KINDS; k++)
        if (g_stat.kept[k])
            Log("  %s: %.1f a step, %d%% paired, %d%% of those changed, %d jumped; matrix change %.3f (most %.3f), "
                "vertex change %.3f (most %.3f); replayed %.3f from the step's", name[k],
                (double)g_stat.kept[k] / st, g_stat.paired[k] * 100 / g_stat.kept[k],
                g_stat.paired[k] ? g_stat.moved[k] * 100 / g_stat.paired[k] : 0, g_stat.jumped[k],
                g_stat.paired[k] ? g_stat.matrix[k] / g_stat.paired[k] : 0.0, g_stat.matrix_most[k],
                g_stat.paired[k] ? g_stat.points[k] / g_stat.paired[k] : 0.0, g_stat.points_most[k],
                g_stat.in_between ? g_stat.replayed[k] / g_stat.in_between : 0.0);
    Log("  steps tweened %d, of them with nothing changed %d; in-between frames %d at alpha %.2f to %.2f "
        "(average %.2f), step frames %d", g_stat.steps, g_stat.still, g_stat.in_between, g_stat.alpha_low,
        g_stat.alpha_high, g_stat.in_between ? g_stat.alpha_sum / g_stat.in_between : 0.0, g_stat.at_one);
    Log("  pictures of 3D %d (%d of them outside the fight's scene function); tweened %d; no frame between because: "
        "no lock %d, paused or not 16-bit %d, no step before %d, hardly any draws %d, unpaired %d, too much jumped "
        "(camera cut) %d, too late %d, too many draws or arrays %d", g_stat.pictures, g_stat.outside_fight,
        g_stat.steps, g_stat.skipped[NOT_DRAWN], g_stat.skipped[PAUSED], g_stat.skipped[NO_STEP_BEFORE],
        g_stat.skipped[FEW_DRAWS], g_stat.skipped[UNPAIRED], g_stat.skipped[JUMPED_AWAY], g_stat.skipped[LATE],
        g_stat.skipped[FULL]);
    Log("  time between flips: %.1f to %.1f ms, average %.2f; <2: %d, 2-6: %d, 6-7.5: %d, 7.5-9.2: %d, "
        "9.2-10.5: %d, 10.5-14: %d, 14-19: %d, 19+: %d", g_stat.gap_low, g_stat.gap_high,
        g_stat.gap_n ? g_stat.gap_sum / g_stat.gap_n : 0.0, g_stat.gaps[0], g_stat.gaps[1], g_stat.gaps[2],
        g_stat.gaps[3], g_stat.gaps[4], g_stat.gaps[5], g_stat.gaps[6], g_stat.gaps[7]);
    Log("  camera: most moved %.2f and turned %.1f degrees in a step, %d cuts; long gaps %d; in-between Flip call "
        "%.2f ms (most %.2f); 2D sprites %.1f a step, moved and tweened %.2f a step, jumped %d", g_stat.camera_move, g_stat.camera_turn,
        g_stat.camera_cuts, g_stat.long_gaps, g_stat.presents ? g_stat.present_sum / g_stat.presents : 0.0,
        g_stat.present_high, g_stat.sprite_steps ? (double)g_stat.sprites / g_stat.sprite_steps : 0.0,
        g_stat.sprite_steps ? (double)g_stat.sprites_moved / g_stat.sprite_steps : 0.0, g_stat.sprites_far);
    if (g_blank.n)
        Log("  vertical sync on: waited %.2f ms a Flip (most %.2f)", g_blank.sum / g_blank.n, g_blank.most);
    memset(&g_blank, 0, sizeof g_blank);
    Log("  step's picture ready %.2f ms after the step began (most %.2f); shown %.2f ms from the step's end "
        "(%.2f to %.2f): the screen runs that much behind the step", g_stat.ready_n ? g_stat.ready_sum /
        g_stat.ready_n : 0.0, g_stat.ready_high, g_stat.step_n ? g_stat.step_sum / g_stat.step_n : 0.0,
        g_stat.step_low, g_stat.step_high);
}

/* ---- capture (INI Capture = 1): what is in an in-between picture, to look at ---- */

/* Writes our surface's picture ("pixels", 16-bit, g_wide_w x 480) as a BMP next to the mod. */
static void WriteBmp(const char *name, int set, const unsigned short *pixels)
{
    static unsigned char line[1920 * 3 + 4];
    int w = g_wide_w, h = VIEW_H, row = (w * 3 + 3) & ~3, x, y;
    int is555 = GAME_INT(ADDR_PIXEL_FORMAT) == 0x22B;
    char path[MAX_PATH + 32], *slash;
    BITMAPFILEHEADER file;
    BITMAPINFOHEADER info;
    FILE *f;

    lstrcpynA(path, g_inipath, MAX_PATH);
    slash = strrchr(path, '\\');
    if (!slash)
        return;
    sprintf(slash + 1, "lbt-capture%d-%s.bmp", set, name);
    f = fopen(path, "wb");
    if (!f)
        return;
    memset(&file, 0, sizeof file);
    memset(&info, 0, sizeof info);
    file.bfType = 0x4D42;
    file.bfOffBits = sizeof file + sizeof info;
    file.bfSize = file.bfOffBits + row * h;
    info.biSize = sizeof info;
    info.biWidth = w;
    info.biHeight = h;
    info.biPlanes = 1;
    info.biBitCount = 24;
    fwrite(&file, sizeof file, 1, f);
    fwrite(&info, sizeof info, 1, f);
    for (y = h - 1; y >= 0; y--) {
        for (x = 0; x < w; x++) {
            unsigned int p = pixels[y * w + x];
            line[3 * x] = (unsigned char)((p & 31) << 3);
            line[3 * x + 1] = (unsigned char)(is555 ? (p >> 5 & 31) << 3 : (p >> 5 & 63) << 2);
            line[3 * x + 2] = (unsigned char)((is555 ? p >> 10 & 31 : p >> 11) << 3);
        }
        fwrite(line, 1, row, f);
    }
    fclose(f);
}

/* How much of two pictures differs, and where. */
static void Compare(const char *what, const unsigned short *a, const unsigned short *b)
{
    int x, y, n = 0, x0 = g_wide_w, x1 = -1, y0 = VIEW_H, y1 = -1;

    for (y = 0; y < VIEW_H; y++)
        for (x = 0; x < g_wide_w; x++)
            if (a[y * g_wide_w + x] != b[y * g_wide_w + x]) {
                n++;
                if (x < x0) x0 = x;
                if (x > x1) x1 = x;
                if (y < y0) y0 = y;
                if (y > y1) y1 = y;
            }
    Log("  capture: %s: %.2f%% of the pixels differ, within x %d..%d y %d..%d", what,
        n * 100.0 / (g_wide_w * VIEW_H), x0, x1, y0, y1);
}

static void DrawFrame(float alpha, int filled, int sky_between);
static int Hold(unsigned short *hold, int back);

/* Every 300 tweened steps, three times a run: the step before (a), the in-between picture (b), the step's own (c), and
 * the step replayed at its own pose (r), which should be the same as c. "when" is 0 before the step's frames are
 * drawn, 1 after. */
static void Capture(int when, int filled)
{
    static unsigned short *shot[4];
    static int steps, sets, armed;
    int i;

    if (!g_capture || sets >= 3)
        return;
    if (!shot[0]) {
        for (i = 0; i < 4; i++)
            shot[i] = VirtualAlloc(NULL, 1920 * VIEW_H * 2, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!shot[0] || !shot[1] || !shot[2] || !shot[3]) {
            g_capture = 0;
            return;
        }
    }
    if (when == 0) {
        steps++;
        if (steps % 300 == 299)
            Hold(shot[0], 0);                    /* the step's picture: the next one's "before" */
        armed = steps % 300 == 0;
        if (armed)
            Hold(shot[2], 0);
        return;
    }
    if (!armed)
        return;
    armed = 0;
    Hold(shot[1], 0);                            /* the last in-between picture drawn */
    DrawFrame(1.0f, filled, 1);
    Hold(shot[3], 0);
    sets++;
    Log("  capture %d written (lbt-capture%d-a/b/c/r.bmp)", sets, sets);
    Compare("the step replayed against the step", shot[3], shot[2]);
    Compare("the in-between against the step", shot[1], shot[2]);
    Compare("the step before against the step", shot[0], shot[2]);
    WriteBmp("a", sets, shot[0]);
    WriteBmp("b", sets, shot[1]);
    WriteBmp("c", sets, shot[2]);
    WriteBmp("r", sets, shot[3]);
}

static struct {
    int frames, dropped, drawn;
    LONGLONG spent;
} g_totals;

/* The frames that come before a step's own picture in its 1/60 s; returns early, noting why, if there can be none. */
static void Tween(IDirectDrawSurface *primary)
{
    static unsigned short *hold;
    static double next = 1.0, cost;          /* the next frame's place in steps; milliseconds a replay takes */
    static unsigned int last_turn;
    float alpha[8];
    int n = 0, i, filled = g_filled, drew3d = g_drew3d, held = 0, shown_step = 0;
    unsigned int after[SAVED];
    LONGLONG step, limit;
    LARGE_INTEGER t0, t1;
    double ms;

    if (!g_snapped) {
        g_stat.skipped[NOT_DRAWN]++;
        return;
    }
    if (GAME_INT(ADDR_INTERLACE) || GAME_INT(ADDR_PAUSED) || GAME_INT(ADDR_MODE_BPP) != 16 ||
        GAME_PTR(IDirectDrawSurface, ADDR_BACK) != g_own) {
        g_stat.skipped[PAUSED]++;
        return;
    }
    if (g_draws_turn[g_cur ^ 1] != g_turn - 1) {
        g_stat.skipped[NO_STEP_BEFORE]++;
        return;
    }
    if (g_count[g_cur] < 4) {
        g_stat.skipped[FEW_DRAWS]++;
        return;
    }
    if (g_count[g_cur] >= MAX_DRAWS || g_arena_over) {
        g_stat.skipped[FULL]++;
        return;
    }
    if (!hold)
        hold = VirtualAlloc(NULL, 1920 * VIEW_H * 2, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!hold)
        return;

    step = g_qpc_freq / GAME_RATE;
    limit = g_turn_start + step;
    QueryPerformanceCounter(&t0);
    ms = (t0.QuadPart - g_turn_start) * 1000.0 / g_qpc_freq;
    g_stat.ready_sum += ms;
    g_stat.ready_n++;
    if (ms > g_stat.ready_high)
        g_stat.ready_high = ms;

    /* this step's frames: every 60/rate of a step */
    if (last_turn != g_turn - 1)
        next = (double)GAME_RATE / g_rate;
    last_turn = g_turn;
    while (next <= 1.0005 && n < 8) {
        alpha[n++] = (float)(next > 0.999 ? 1.0 : next);
        next += (double)GAME_RATE / g_rate;
    }
    next -= 1.0;
    if (!n)
        return;                                 /* no frame falls in this step (not at rates over 60) */
    if (!Pair())
        return;
    for (i = 0; i < SAVED; i++)
        after[i] = *(const volatile unsigned int *)g_saved_at[i];
    memcpy(g_sprite_now, (const void *)SPRITES_AT, sizeof g_sprite_now);
    Capture(0, filled);

    for (i = 0; i < n; i++) {
        LONGLONG due = g_turn_start + (LONGLONG)(alpha[i] * (double)step);

        if (alpha[i] >= 0.999f) {               /* the step's own picture */
            shown_step = 1;
            break;
        }
        QueryPerformanceCounter(&t0);
        if (t0.QuadPart + (LONGLONG)(cost * g_qpc_freq / 1000.0) > limit) {
            g_stat.skipped[LATE]++;             /* would make the next step late */
            g_totals.dropped++;
            cost *= 0.98;                       /* try again now and then */
            continue;
        }
        if (!held && !(held = Hold(hold, 0)))
            break;
        DrawFrame(alpha[i], filled, g_before_prev_turn == g_turn - 1);
        QueryPerformanceCounter(&t1);
        g_totals.spent += t1.QuadPart - t0.QuadPart;
        g_totals.drawn++;
        ms = (t1.QuadPart - t0.QuadPart) * 1000.0 / g_qpc_freq;
        cost = cost ? cost * 0.9 + 0.1 * ms : ms;
        if (!g_stat.in_between || alpha[i] < g_stat.alpha_low)
            g_stat.alpha_low = alpha[i];
        if (alpha[i] > g_stat.alpha_high)
            g_stat.alpha_high = alpha[i];
        g_stat.alpha_sum += alpha[i];
        g_stat.in_between++;
        WaitUntil(due);
        g_totals.frames++;
        if (i == n - 1)
            break;                              /* left in the surface for the game's Flip */
        FillAround();
        Stretch();
        WaitBlank();
        CountFlip(0);
        QueryPerformanceCounter(&t0);
        IDirectDrawSurface_Flip(primary, NULL, DDFLIP_WAIT);
        QueryPerformanceCounter(&t1);
        ms = (t1.QuadPart - t0.QuadPart) * 1000.0 / g_qpc_freq;
        g_stat.present_sum += ms;
        g_stat.presents++;
        if (ms > g_stat.present_high)
            g_stat.present_high = ms;
    }
    if (held)
        Capture(1, filled);
    memcpy((void *)SPRITES_AT, g_sprite_now, sizeof g_sprite_now);
    for (i = 0; i < SAVED; i++)
        *(volatile unsigned int *)g_saved_at[i] = after[i];

    if (shown_step || !held) {
        /* the step's own picture goes last (at rates like 75 a step's time may end between two steps) */
        if (held) {
            Hold(hold, 1);
            g_drew3d = drew3d;
        }
        if (shown_step) {
            WaitUntil(limit);
            g_stat.at_one++;
        }
        g_totals.frames++;
        QueryPerformanceCounter(&t1);
        ms = (t1.QuadPart - limit) * 1000.0 / g_qpc_freq;
        g_stat.step_sum += ms;
        if (!g_stat.step_n || ms < g_stat.step_low)
            g_stat.step_low = ms;
        if (!g_stat.step_n || ms > g_stat.step_high)
            g_stat.step_high = ms;
        g_stat.step_n++;
    }

}

/* The 2D pictures listed: how many, and how many moved since the step before. */
static void CountSprites(void)
{
    int i;

    for (i = 0; i < SPRITES; i++) {
        const int *a = g_sprite[0][i], *b = g_sprite[1][i];
        if (!b[0])
            continue;
        g_stat.sprites++;
        if (a[0] && a[3] == b[3] && (a[1] != b[1] || a[2] != b[2])) {
            if (abs(b[1] - a[1]) > 96 || abs(b[2] - a[2]) > 96)
                g_stat.sprites_far++;
            else {
                if (g_stat.sprites_moved++ < 6)
                    Log("  a 2D sprite moved: image %d, block %d, %d,%d to %d,%d", b[3], i / 520, a[1], a[2], b[1],
                        b[2]);
            }
        }
    }
    g_stat.sprite_steps++;
}

/* At the Flip of a step's own picture: draws and shows the frames that come before it. The game's Flip, which follows,
 * shows whatever is left in the surface. */
static void Interpolate(void)
{
    static unsigned int done_turn;
    static DWORD since;
    IDirectDrawSurface *primary = GAME_PTR(IDirectDrawSurface, ADDR_PRIMARY);
    int before, pictures;

    /* once a turn, for turns that drew 3D: any scene, a fight or not */
    if (g_rate <= GAME_RATE || !g_live || !g_own || !primary || done_turn == g_turn || !g_count[g_cur] ||
        g_draws_turn[g_cur] != g_turn)
        return;
    done_turn = g_turn;
    g_stat.pictures++;
    CountSprites();
    if (!g_fight)
        g_stat.outside_fight++;
    before = g_totals.frames;
    Tween(primary);
    if (g_totals.frames == before)
        g_totals.frames++;                      /* only the step's own picture */

    if (!since)
        since = GetTickCount();
    if (GetTickCount() - since >= 10000) {
        LONGLONG last = g_stat.last_flip;
        pictures = g_stat.pictures;
        Report(g_totals.frames, g_totals.dropped, g_stat.skipped[JUMPED_AWAY], pictures,
               g_totals.drawn ? g_totals.spent * 1000.0 / g_qpc_freq / g_totals.drawn : 0.0);
        since = GetTickCount();
        memset(&g_totals, 0, sizeof g_totals);
        memset(&g_stat, 0, sizeof g_stat);
        g_stat.last_flip = last;
    }
}

__attribute__((used, force_align_arg_pointer))
static void __cdecl BeforeFlip(void)
{
    static int logged;

    if (!logged) {
        logged = 1;
        Log("first frame presented");
    }
    Interpolate();
    FillAround();
    Stretch();
    WaitBlank();
    CountFlip(1);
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

/* INI FrameRate: native (60, no interpolation) or one of the listed rates. */
static void ReadRate(void)
{
    static const int rates[] = {60, 75, 90, 100, 120, 144, 165, 180, 240, 360};
    char text[32];
    int asked, rate = GAME_RATE, i, best = 1000;
    static int said;

    g_capture = GetPrivateProfileIntA(SECTION, "Capture", 0, g_inipath) != 0;
    {
        static int said = -1;
        GetPrivateProfileStringA(SECTION, "VSync", "off", text, sizeof text, g_inipath);
        g_vsync = !lstrcmpiA(text, "on");
        if (g_vsync != said) {
            said = g_vsync;
            Log("vertical sync %s", g_vsync ? "on: each Flip waits for the vertical blank" : "off");
        }
    }
    GetPrivateProfileStringA(SECTION, "FrameRate", "120", text, sizeof text, g_inipath);
    asked = atoi(text);                        /* "native" reads as 0 */
    for (i = 0; asked > 0 && i < (int)(sizeof rates / sizeof rates[0]); i++)
        if (abs(rates[i] - asked) < best) {
            best = abs(rates[i] - asked);
            rate = rates[i];
        }
    if (!g_interp_ok)
        rate = GAME_RATE;
    if (!said || rate != g_rate) {
        said = 1;
        Log("frame rate %s: %d frames per second%s", text, rate,
            !g_interp_ok ? " (interpolation needs the wide screen with Presentation = buffer)" :
            rate == GAME_RATE ? ", the game's own" : " by interpolation in fights");
    }
    g_rate = rate;
}

static void InstallInterpolation(void)
{
    /* the entries of the drawing functions: the whole instructions that the jmp covers */
    static const struct {
        unsigned int at;
        int size;
        unsigned char bytes[6];
        const void *hook;
        const char *what;
    } entry[KINDS] = {
        {0x4B5370, 5, {0x55, 0x8B, 0xEC, 0x50, 0x53}, (const void *)RecordMesh, "meshes recorded"},
        {0x4B78C0, 5, {0x55, 0x8B, 0xEC, 0x50, 0x53}, (const void *)RecordTrail, "trails recorded"},
        {0x495320, 5, {0x83, 0xEC, 0x54, 0x53, 0x55}, (const void *)RecordSorted, "sorted list meshes recorded"},
        {0x496BA0, 6, {0x8B, 0x02, 0x53, 0x55, 0x8B, 0xE9}, (const void *)RecordSortedTrail,
         "sorted list trails recorded"},
        {0x496B40, 6, {0x8B, 0x0D, 0x08, 0xBE, 0x64, 0x01}, (const void *)RecordSortedStage,
         "sorted list stage pieces recorded"},
    };
    static const unsigned char scene[6] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x0C};
    Patch p[KINDS + 1];
    unsigned char *c, *start;
    unsigned int flag = (unsigned int)&g_fight;
    int i;

    if (!g_wide_w || !g_buffered || !Cave()) {
        Log("interpolation off: it needs the wide screen with Presentation = buffer");
        return;
    }
    memset(p, 0, sizeof p);
    for (i = 0; i < KINDS; i++) {
        c = start = g_cave + g_cave_used;
        memcpy(c, entry[i].bytes, entry[i].size);
        c = CaveJump(c + entry[i].size, entry[i].at + entry[i].size);
        g_cave_used += (int)(c - start);
        g_tramp[i] = (unsigned int)start;
        p[i].addr = entry[i].at;
        p[i].size = entry[i].size;
        memcpy(p[i].expect, entry[i].bytes, entry[i].size);
        p[i].hook = entry[i].hook;
        p[i].jump = 1;
        p[i].what = entry[i].what;
    }
    /* the fight's scene: mov byte [g_fight], 1, then the function's own start */
    c = start = g_cave + g_cave_used;
    *c++ = 0xC6, *c++ = 0x05;
    memcpy(c, &flag, 4);
    c += 4;
    *c++ = 1;
    memcpy(c, scene, sizeof scene);
    c = CaveJump(c + sizeof scene, 0x443460 + sizeof scene);
    g_cave_used += (int)(c - start);
    p[KINDS].addr = 0x443460;
    p[KINDS].size = 6;
    memcpy(p[KINDS].expect, scene, sizeof scene);
    p[KINDS].hook = start;
    p[KINDS].jump = 1;
    p[KINDS].what = "fight scene noted";
    FlushInstructionCache(GetCurrentProcess(), g_cave, 4096);
    g_interp_ok = Apply(p, KINDS + 1, "interpolation");
}

/* ---- in-game menu ----
 *
 * The pause menu (FUN_00472330: text drawn over the dimmed picture) gets a line, LAST BRONX TWEAKS, above its exit line, which
 * opens a page of the mod's settings. It is drawn with the game's text functions, moved with the game's keys (arrows,
 * Enter) and each player's pad as the game reads them, and writes the INI at once. Network games keep the game's menu. */

#define ADDR_PAUSE_CALL      0x4AE5CBu   /* main loop: call FUN_00472330 */
#define ADDR_PAUSE_MENU      0x472330u
#define ADDR_PAUSE_OPEN      0x15B7420u  /* cleared when the pause ends */
#define ADDR_PAUSE_CURSOR    0x15B7418u
#define ADDR_KEY_HELD        0x5A16FCu   /* 1 while a key that has acted is still down */
#define ADDR_KEY_TABLE       0x5A1AB8u   /* {virtual key, bit} pairs, a zero ends it */
#define ADDR_PAD_1           0x211F4C8u  /* each player's newly pressed buttons */
#define ADDR_PAD_2           0x211F4DCu
#define ADDR_LANGUAGE        0x158EA84u
#define ADDR_TEXT_COLOUR     0x15B7438u  /* 0 title, 2 line */
#define SOUND_MOVE           0xA01107u

enum { KEY_UP = 1, KEY_DOWN = 2, KEY_LEFT = 4, KEY_RIGHT = 8, KEY_OK = 16 };

typedef void (__attribute__((fastcall)) *TextFn)(int x, int y, const char *text);

static const int g_line_y[5] = {0xB9, 0xD2, 0xEB, 0x104, 0x11D};
static int g_page, g_row;                    /* on our page; the line of it */

/* A line of the pause screen: centred (x = -10) or the game's column; highlighted or not. */
static void Text(int x, int y, const char *text, int selected)
{
    TextFn volatile normal = (TextFn)0x471000, marked = (TextFn)0x4714B0;

    if (selected)
        marked(x, y, text);
    else {
        *(volatile int *)ADDR_TEXT_COLOUR = x < 0 && y == 0xA0 ? 0 : 2;
        normal(x, y, text);
    }
}

/* What the game's pause menu reads: the keys (once a press) and both pads. */
static int ReadKeys(void)
{
    const unsigned int *key = (const unsigned int *)ADDR_KEY_TABLE;
    unsigned int held = 0, pads, keys, out = 0;

    Call(0x46EC80, 0);
    Call(0x413C10, 0);
    for (; key[0]; key += 2)
        if (GetAsyncKeyState(key[0]) < 0)
            held |= key[1];
    keys = held;
    if (*(volatile int *)ADDR_KEY_HELD == 1) {
        if (!held)
            *(volatile int *)ADDR_KEY_HELD = 0;
        else
            keys = 0;
    }
    if (keys)
        *(volatile int *)ADDR_KEY_HELD = 1;
    pads = *(const volatile unsigned int *)ADDR_PAD_1 | *(const volatile unsigned int *)ADDR_PAD_2;
    if ((pads & 0x2000) || (keys & 1))
        out |= KEY_UP;
    else if ((pads & 0x1000) || (keys & 2))
        out |= KEY_DOWN;
    else if ((pads & 0x8000) || (keys & 4))
        out |= KEY_LEFT;
    else if ((pads & 0x4000) || (keys & 8))
        out |= KEY_RIGHT;
    else if ((pads & 0x60000) || (keys & 16))
        out |= KEY_OK;
    return out;
}

static const int g_menu_rates[] = {60, 75, 90, 100, 120, 144, 165, 180, 240, 360};
#define MENU_RATES (int)(sizeof g_menu_rates / sizeof g_menu_rates[0])

static void RateText(char *out, int size)
{
    if (!g_interp_ok)
        snprintf(out, size, "INTERPOLATION: NOT AVAILABLE");
    else if (g_rate <= GAME_RATE)
        snprintf(out, size, "INTERPOLATION: 60 FPS - NATIVE");
    else
        snprintf(out, size, "INTERPOLATION: %d FPS%s", g_rate, g_rate == 120 ? " (DEFAULT)" : "");
}

/* One step along the list, ending at its ends; with "wrap", from the last back to the first. */
static void ChangeRate(int dir, int wrap)
{
    char value[16];
    int i, at = 0;

    if (!g_interp_ok)
        return;
    for (i = 0; i < MENU_RATES; i++)
        if (g_menu_rates[i] == g_rate)
            at = i;
    at += dir;
    if (at < 0)
        at = wrap ? MENU_RATES - 1 : 0;
    if (at >= MENU_RATES)
        at = wrap ? 0 : MENU_RATES - 1;
    if (g_menu_rates[at] == GAME_RATE)
        strcpy(value, "native");
    else
        sprintf(value, "%d", g_menu_rates[at]);
    IniSet("FrameRate", value);
    ReadRate();
}

/* The view's angles, to the nearest 5 degrees the menu steps by; "own" is the screen's, "asked" the INI's (0 auto). */
static void Angles(int *own, int *low, int *high, int *now)
{
    double columns = g_wide3d ? g_visible_w : 640;
    char text[32];
    double asked;

    *own = (int)(ViewAngle(columns, FOCAL_GAME) / 5.0 + 0.5) * 5;
    *low = (int)ceil(ViewAngle(columns, FOCAL_GAME * NARROWEST_FACTOR) / 5.0 - 1e-6) * 5;
    *high = (int)floor(ViewAngle(columns, FOCAL_GAME * WIDEST_FACTOR) / 5.0 + 1e-6) * 5;
    GetPrivateProfileStringA(SECTION, "FieldOfView", "auto", text, sizeof text, g_inipath);
    asked = atof(text);
    *now = asked > 0 ? (int)(asked + 0.5) : 0;
    if (*now && *now < *low)
        *now = *low;
    if (*now > *high)
        *now = *high;
}

static void FovText(char *out, int size)
{
    int own, low, high, now;

    Angles(&own, &low, &high, &now);
    if (!now)
        snprintf(out, size, "FIELD OF VIEW: %d (DEFAULT)", own);
    else
        snprintf(out, size, "FIELD OF VIEW: %d", now);
}

/* To the next multiple of 5; the screen's own is written as auto. */
static void ChangeFov(int dir, int wrap)
{
    char value[16];
    int own, low, high, now, next;

    Angles(&own, &low, &high, &now);
    if (!now)
        now = own;
    next = dir > 0 ? (now / 5 + 1) * 5 : ((now + 4) / 5 - 1) * 5;
    if (next > high)
        next = wrap ? low : high;
    if (next < low)
        next = wrap ? high : low;
    if (next == own)
        strcpy(value, "auto");
    else
        sprintf(value, "%d", next);
    IniSet("FieldOfView", value);
    ReadFov();
}

/* Our page: two settings and BACK. */
static void Page(void)
{
    char line[3][64];
    int key, i;

    RateText(line[0], sizeof line[0]);
    FovText(line[1], sizeof line[1]);
    strcpy(line[2], "BACK");
    Text(-10, 0xA0, "LAST BRONX TWEAKS", 0);
    for (i = 0; i < 3; i++)
        Text(-10, g_line_y[i], line[i], i == g_row);

    key = ReadKeys();
    if (key & (KEY_UP | KEY_DOWN)) {
        g_row = (g_row + (key & KEY_UP ? 2 : 1)) % 3;
        Call(0x492ED0, SOUND_MOVE);
    } else if (key & (KEY_LEFT | KEY_RIGHT | KEY_OK)) {
        int dir = key & KEY_LEFT ? -1 : 1, wrap = (key & KEY_OK) != 0;
        if (g_row == 0)
            ChangeRate(dir, wrap);
        else if (g_row == 1)
            ChangeFov(dir, wrap);
        else if (key & KEY_OK)
            g_page = 0;
        else
            return;
        Call(0x492ED0, SOUND_MOVE);
    }
}

/* What the game's own lines do (FUN_004720F0); "training" has one more, its combination list. */
static void GameLine(int line, int training)
{
    HWND window = *(HWND *)0x1649CD8;
    WPARAM key = *(const volatile unsigned short *)0x1649D20;

    *(volatile int *)ADDR_PAUSE_OPEN = 0;
    if (line == 0)
        PostMessageA(window, WM_KEYDOWN, key, 0);            /* the key that paused: resume */
    else if (training && line == 1) {
        Call(0x493300, 0);
        Call(0x4A3910, 0);
        *(volatile int *)0x20FFD08 = 8;
        *(volatile int *)0x20FFD10 = 0;
        PostMessageA(window, WM_KEYDOWN, key, 0);
    } else if (line == (training ? 2 : 1))
        *(volatile int *)0x1649D0C = 1;                      /* restart */
    else
        DestroyWindow(window);                               /* exit */
}

/* In place of the pause menu's function. */
__attribute__((force_align_arg_pointer))
static void __cdecl PauseMenu(void)
{
    int training = *(const volatile int *)0x20FFEDC == 10 && *(const volatile int *)0x20FFD08 == 6;
    int own = training ? 4 : 3, lines = own + 1, i, key;          /* the game's lines, and all of them with ours */
    int ours = own - 1;                                            /* our place: just above the game's last, exit */
    int language = GAME_INT(ADDR_LANGUAGE), *cursor = (int *)ADDR_PAUSE_CURSOR;
    const char *const *text;

    if (GAME_INT(0x15B7680) != 0) {                                /* network game */
        Call(ADDR_PAUSE_MENU, 0);
        return;
    }
    if (!GAME_INT(ADDR_PAUSE_OPEN)) {
        *cursor = 0;
        g_page = 0;
        *(volatile int *)ADDR_PAUSE_OPEN = 1;
    }
    if (g_page) {
        Page();
        return;
    }
    /* the title and lines in the game's language */
    text = (const char *const *)(training ? 0x5A2BE8 + language * 20 : 0x5A2B98 + language * 16);
    Text(-10, 0xA0, text[0], 0);
    if (*cursor < 0 || *cursor >= lines)
        *cursor = 0;
    for (i = 0; i < lines; i++)                    /* i > ours: the game's line i - 1, in the table at [i] */
        Text(0xFF, g_line_y[i], i == ours ? "LAST BRONX TWEAKS" : text[i < ours ? i + 1 : i], 0);
    /* the highlight goes over the plain line, as the game draws it */
    i = *cursor;
    Text(0xFF, g_line_y[i], i == ours ? "LAST BRONX TWEAKS" : text[i < ours ? i + 1 : i], 1);

    key = ReadKeys();
    if (key & KEY_UP) {
        if (*cursor > 0) {
            --*cursor;
            Call(0x492ED0, SOUND_MOVE);
        }
    } else if (key & KEY_DOWN) {
        if (*cursor < lines - 1) {
            ++*cursor;
            Call(0x492ED0, SOUND_MOVE);
        }
    } else if (key & KEY_OK) {
        if (*cursor == ours) {
            g_page = 1;
            g_row = 0;
            Call(0x492ED0, SOUND_MOVE);
        } else
            GameLine(*cursor < ours ? *cursor : *cursor - 1, training);
    }
}

static void InstallMenu(void)
{
    Patch p[1];
    LONG rel = (LONG)(ADDR_PAUSE_MENU - (ADDR_PAUSE_CALL + 5));

    memset(p, 0, sizeof p);
    p[0].addr = ADDR_PAUSE_CALL;
    p[0].size = 5;
    p[0].expect[0] = 0xE8;
    memcpy(p[0].expect + 1, &rel, 4);
    p[0].hook = (const void *)PauseMenu;
    p[0].what = "pause menu with the mod's line";
    Apply(p, 1, "in-game menu");
}

/* ---- subpixel (in progress; INI Subpixel) ----
 *
 * The fighters are in the sorted list: FUN_00434A10 projects each vertex and rounds it to a whole pixel, FUN_00494C60
 * files quads of them, FUN_00494FB0's fillers draw them. Beside the game's whole numbers the mod keeps what rounding
 * dropped (-0.5 to 0.5 pixel): per vertex at the projection, and per list entry when a quad is filed. The two 16-bit
 * fillers turn their vertices into floats before making the edges: the x remainders are added there (rows are still
 * whole; the vertices' own columns stay the game's, the edges between them move). */

#define PROJECTED     0x161F2C8u  /* the projected vertices, 20 bytes each: view x, y, z, screen x, y */
#define VERTICES_KEPT 4096
#define LIST_ENTRIES  0x164CA80u  /* 0x28 bytes each, x and y of four vertices as int16 first */
#define LIST_NEXT     0x1660304u
#define LIST_MOST     2000

static float g_vertex_fx[VERTICES_KEPT];
static struct {
    short x[4];
    float fx[4];
} g_entry_sub[LIST_MOST];
static long double g_exact_x, g_exact_y;
static unsigned int g_tramp_listed;

/* In place of the two fistp that store a projected vertex's screen x and y (st0, st1; ecx = the vertex): stores them
 * as the game does and keeps x's remainder. */
__attribute__((naked)) static void KeepFraction(void)
{
    __asm__("fstpt %0\n\t"
            "fstpt %1\n\t"
            "fldt %0\n\t"
            "fistpl 0xC(%%ecx)\n\t"
            "fldt %1\n\t"
            "fistpl 0x10(%%ecx)\n\t"
            "pushl %%eax\n\t"
            "pushl %%edx\n\t"
            "movl %%ecx, %%eax\n\t"
            "subl $0x161F2C8, %%eax\n\t"
            "xorl %%edx, %%edx\n\t"
            "pushl $20\n\t"
            "divl (%%esp)\n\t"
            "addl $4, %%esp\n\t"
            "cmpl $4096, %%eax\n\t"
            "jae 1f\n\t"
            "fldt %0\n\t"
            "fisubl 0xC(%%ecx)\n\t"
            "fstps %c2(,%%eax,4)\n"
            "1:\n\t"
            "popl %%edx\n\t"
            "popl %%eax\n\t"
            "ret" : : "m"(g_exact_x), "m"(g_exact_y), "i"(g_vertex_fx));
}

/* At FUN_00494C60 (quad of vertices ecx, edx and two on the stack): notes their x and remainders by the entry. */
__attribute__((used, force_align_arg_pointer))
static void __cdecl Listed(const unsigned int *regs)
{
    unsigned int at = (*(const volatile unsigned int *)LIST_NEXT - LIST_ENTRIES) / 0x28;
    unsigned int v[4];
    int i;

    if (at >= LIST_MOST)
        return;
    v[0] = regs[6], v[1] = regs[5], v[2] = regs[9], v[3] = regs[10];
    for (i = 0; i < 4; i++) {
        if (v[i] >= VERTICES_KEPT) {
            g_entry_sub[at].fx[i] = 0;
            continue;
        }
        g_entry_sub[at].x[i] = *(const volatile short *)(PROJECTED + v[i] * 20 + 0xC);
        g_entry_sub[at].fx[i] = g_vertex_fx[v[i]];
    }
    g_sub_quads++;
}

__attribute__((naked)) static void ListedHook(void)
{
    __asm__("pushal\n\t"
            "pushl %%esp\n\t"
            "call %P0\n\t"
            "addl $4, %%esp\n\t"
            "popal\n\t"
            "jmp *%1" : : "i"(Listed), "m"(g_tramp_listed));
}

/* In a filler (ebp = its frame), its vertices just turned into floats: x0..x3 at ebp-68h, -78h, -38h, -48h and
 * y0..y3 at -70h, -80h, -40h, -50h; the list entry at ebp-CCh. Each is given its x remainder, if the entry is the one
 * the remainders were noted for. */
__attribute__((used, force_align_arg_pointer))
static void __cdecl Shift(unsigned char *frame)
{
    static const int fx[4] = {-0x68, -0x78, -0x38, -0x48}, fy[4] = {-0x70, -0x80, -0x40, -0x50};
    const short *entry = *(const short *const *)(frame - 0xCC);
    unsigned int at = ((unsigned int)entry - LIST_ENTRIES) / 0x28;
    int k, j;

    if (!g_subpixel)
        return;
    if (at >= LIST_MOST || ((unsigned int)entry - LIST_ENTRIES) % 0x28) {
        g_sub_missed++;
        return;
    }
    for (j = 0; j < 4; j++)
        if (g_entry_sub[at].x[j] != entry[2 * j]) {      /* another quad's (an effect's, filed by 494DD0) */
            g_sub_missed++;
            return;
        }
    for (k = 0; k < 4; k++) {
        float *x = (float *)(frame + fx[k]);
        float y = *(const float *)(frame + fy[k]);
        for (j = 0; j < 4; j++)
            if ((float)entry[2 * j] == *x && (float)entry[2 * j + 1] == y) {
                float f = g_entry_sub[at].fx[j];
                *x += f > 0.49f ? 0.49f : f < -0.49f ? -0.49f : f;
                break;
            }
    }
    g_sub_shifted++;
}

/* In place of "xor esi, esi; mov eax, [ebp-0D0h]" after the fillers' conversions. */
__attribute__((naked)) static void ShiftHook(void)
{
    __asm__("pushal\n\t"
            "pushl %%ebp\n\t"
            "call %P0\n\t"
            "addl $4, %%esp\n\t"
            "popal\n\t"
            "xorl %%esi, %%esi\n\t"
            "movl -0xD0(%%ebp), %%eax\n\t"
            "ret" : : "i"(Shift));
}

static void InstallSubpixel(void)
{
    static const unsigned char listed[7] = {0x56, 0x8B, 0x35, 0x60, 0xCA, 0x64, 0x01};
    static const unsigned char store[6] = {0xDB, 0x59, 0x0C, 0xDB, 0x59, 0x10};
    static const unsigned char loaded[8] = {0x33, 0xF6, 0x8B, 0x85, 0x30, 0xFF, 0xFF, 0xFF};
    static const unsigned int fillers[2] = {0x43A32F, 0x42DA2F};
    Patch p[4];
    int i;
    unsigned char *c, *start;

    if (!Cave()) {
        Log("subpixel: no memory");
        return;
    }
    memset(p, 0, sizeof p);
    p[0].addr = 0x434AAA;
    p[0].size = 6;
    memcpy(p[0].expect, store, 6);
    p[0].hook = (const void *)KeepFraction;
    p[0].what = "vertex remainders kept";
    c = start = g_cave + g_cave_used;
    memcpy(c, listed, sizeof listed);
    c = CaveJump(c + sizeof listed, 0x494C60 + sizeof listed);
    g_cave_used += (int)(c - start);
    g_tramp_listed = (unsigned int)start;
    p[1].addr = 0x494C60;
    p[1].size = 7;
    memcpy(p[1].expect, listed, sizeof listed);
    p[1].hook = (const void *)ListedHook;
    p[1].jump = 1;
    p[1].what = "quads' remainders kept";
    for (i = 0; i < 2; i++) {
        p[2 + i].addr = fillers[i];
        p[2 + i].size = 8;
        memcpy(p[2 + i].expect, loaded, sizeof loaded);
        p[2 + i].hook = (const void *)ShiftHook;
        p[2 + i].what = i ? "flat filler's edges" : "textured filler's edges";
    }
    FlushInstructionCache(GetCurrentProcess(), g_cave, 4096);
    Apply(p, 4, "subpixel");
}

static void ReadSubpixel(void)
{
    static int said = -1;
    char text[8];

    GetPrivateProfileStringA(SECTION, "Subpixel", "off", text, sizeof text, g_inipath);
    g_subpixel = !lstrcmpiA(text, "on");
    if (g_subpixel != said) {
        said = g_subpixel;
        Log("subpixel %s", g_subpixel ? "on" : "off");
    }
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
        /* the sorted list (fighters) drops polygons past a guard of 512 around the 640 columns: move its right edge */
        if (g_wide3d && GAME_INT(ADDR_GUARD_RIGHT) == 1151) {
            *(volatile int *)ADDR_GUARD_RIGHT = g_wide_w + 511;
            Log("sorted list guard widened to %d", g_wide_w + 511);
        }
        else
            Log("wide 3D off: the 4:3 picture in the middle");
    }
    InstallFov();
    InstallInterpolation();
    InstallMenu();
    InstallSubpixel();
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
