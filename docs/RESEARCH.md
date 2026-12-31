# Last Bronx (PC, 1998): research notes

lb.exe, CD USA, 18,253,824 bytes, MD5 `e0e65abe1043bcbbcad7e38e731e8d21`, built 1998-01-16. PE32, image base
0x400000, no relocations. Addresses below are virtual addresses. Static analysis (Ghidra headless and objdump);
nothing here has been confirmed in a running game yet unless it says so.

## Main loop (FUN_004adef0)

The loop starts at 0x4AE172 (PeekMessage pump). Once the queue is empty, every turn passes 0x4AE1B3
(`cmp [01649D14h], ebp`, window inactive), then does one of:

| Condition | Path |
| --- | --- |
| 01649D0C != 0 | restart to the title |
| 01649CD4 != 0 | pause / option screens: draw, Flip (FUN_0041BAA0) |
| 015B7568 != 0 and 01649D24 == 1 | FUN_00475750 (attract screens) |
| 015B7568 == 0 and 01649D24 == 1 | logic only (FUN_00443800), used while an AVI plays |
| otherwise | FUN_004745C0 (frame skipping), logic FUN_00443800, then draw and Flip if 01649D00 != 0 |

**One turn of the loop is one logic step.** FUN_00443800 dispatches on the game state through the table at 0x4F9AD0.
Nothing in the loop waits, except Flip if the driver honours vertical sync (under Wine here it does not: about
1000 fps).

FUN_0046ECE0 (inside FUN_00443800) is not a frame wait: it is the DirectPlay lockstep used in network games.

### Frame skipping (FUN_004745C0)

`00B4741C` is the "Frame Control" option: 0 none, 1 auto (the default), n > 1 draws one frame in n.

- Auto (FUN_00474450) takes the time of the last turn with timeGetTime: under 16 ms draws every turn, 16 to 33 ms
  every other turn, and so on. So the game is made for 60 steps per second, and at exactly 60 (16 or 17 ms) Auto
  would draw only 30.
- With the FPS display on, `01649D50` holds the frames drawn in the last second; at 35 or more a second path
  (0x474643) drops turns that come less than 17 ms apart (table at 0x4FC070). Against a 60 Hz loop whose turns are
  16 or 17 ms this would drop logic steps.

## Frame limiter (mod 0.1.0)

| Address | Original | Patched | Why |
| --- | --- | --- | --- |
| 0x4AE1B3 | `39 2D 14 9D 64 01` cmp | `call hook; nop` | wait, then run the cmp |
| 0x474474 | `83 F9 10` cmp ecx,16 | cmp ecx,25 | Auto draws every turn at 60 |
| 0x4745E9 | `7D 58` jge | `90 90` | the game's 17 ms limiter off |

All three are checked first; if any differs, nothing is patched.

The limiter is a QueryPerformanceCounter schedule of exactly 1/60 s with the remainder carried (no drift), Sleep(1)
down to the last 2 ms and then a spin, timeBeginPeriod(1). A turn up to one frame late is made up by the next; a
longer stall restarts the schedule. **The rate is not a user setting**: the game is wrong at any other rate, so there
is no INI key and no menu entry. A 30 fps mode was discarded.

## Renderer

The game's own software rasterizer. It locks the DirectDraw back buffer (FUN_0041BED0 Lock, FUN_0041BF10 Unlock) and
writes pixels with the surface's pitch. No Direct3D, no z-buffer: polygons are collected (list at 0x164CA80, sort
keys at 0x16C06A0) and painted in depth order (FUN_00494FB0).

### Display modes

Four modes, cycled with F4 (mode number at 0x59B1FC, FUN_0041C630 / FUN_0041C900): 640x480x16, 320x240x16,
640x480x8, 320x240x8. The table of modes looked for in EnumDisplayModes is at 0x4EFD00 (FUN_0041C2D0). The mode in
use is at 0x59B1B8 (width), 0x59B1BC (height), 0x59B1B4 (bits), set with SetDisplayMode in FUN_0041B760 /
FUN_0041B8E0.

The "screen size" option shrinks the view inside the mode: view width/height 0xB47424/0xB47428 and 0x5BF4E0/0x5BF4E4,
offsets 0x1649D04/0x1649D08 (FUN_0041C510), scale 0x59B1EC.

### Tables that depend on the size

| Table | Size | Limit |
| --- | --- | --- |
| row offsets 0x20F6900 (filled by FUN_00475B20) | 480 entries | height 480; 0x20F7080 is other data |
| 1/x 0x16E54A0, 0x1CEE900, 0x176D4A0 (FUN_00475A40) | 8191 entries | widths are no problem |
| 2D tile mask 0x1615E78 | 80 x 60 tiles of 8 px | made for 640 wide |

### Projection (T2)

FUN_00433A30(fx, fy) sets the focal lengths; the 3D callers pass 512.0 (0x44000000). They are multiplied by the zoom
0x59B1F4 and the screen size scale 0x59B1EC, halved in the 320 modes, and stored at 0xB47968 / 0xB47974. With 512 on
640x480 the field of view is 64.0 x 50.2 degrees.

FUN_00433870(x0, y0, x1, y1, cx, cy, ...) sets the clip rectangle and projection centre (in 640x480 units, scaled by
0x59B1EC, halved in the 320 modes): centre at 0xB479D0/0xB479D4, read by the clippers at 0x4B2xxx-0x4B7xxx. It has 14
callers; FUN_004040B0 (40 callers) sets 640x480 with centre x 320 or 448.

## Wide screen (T1)

### Display modes under Wine

The 0.1.1 log on a 3840x1080 screen listed, each in 8, 16 and 32 bit: 320x200 320x240 640x350 640x400 640x480 720x400
720x480 768x480 800x500 800x600 864x486 928x580 960x540 960x600 1024x576 1024x768 1152x720 1152x864 1280x720
1280x800 1280x960 1280x1024 1368x768 1400x1050 1440x900 1440x960 1440x1080 1600x900 1680x1050 1920x800 1920x1080
2560x1080 3840x1080. Wine scales the mode to the screen keeping its shape.

### Stage 1 (mod 0.2.x): wide mode, picture centred

For 16:9 and wider shapes the mode is 864x486, for 16:10 768x480; for 4:3 nothing is patched. The game keeps
believing it is 640x480, its own primary and back buffer are just bigger, so no extra surface or stretching is
needed. 320x240 modes are left as they are.

| Address | Patched to |
| --- | --- |
| 0x41B7A2, 0x41B963 (32 bytes: SetDisplayMode with its arguments) | call SetMode (the wide mode, else the game's) |
| 0x41B8BA, 0x41BA7B (`mov eax,1` after the surfaces) | hook GetDC on both surfaces, blank the buffers |
| 0x41BEFA (`mov eax,1` after Lock) | move lpSurface to the centred 640x480 |
| 0x41BAA0 (FUN_0041BAA0, Flip) | paint around the picture first |
| 0x403899, 0x4039BD (MoveWindow of the AVI window) | move the movie with the picture |

GetDC is hooked in the surface vtable so that GDI text and boxes (back buffer and primary) get the same viewport
origin. Every pixel drawn through the locked pointer (3D, 2D, the pause screen copy) follows, since both base
pointers (0x1615E58, 0x1649CF0) come from the Lock and use the surface's pitch.

0.2.0 crashed at start: two patches of a group were in the same page (0x474474 and 0x4745E9) and the protection was
put back after each write, so the next write faulted. Since 0.2.1 a whole group is made writable first and restored
afterwards. A vectored exception handler writes the first faults to the log.

Stage 1 changes nothing on screen besides the marker: Wine already scales 640x480 to the screen keeping its shape,
so the game was pillarboxed before. A 16:9 mode is still pillarboxed on a 32:9 screen.

After the menus the test install switched to 640x480x8, where 0.2.1 painted the area around the picture with colour 0
even with MarkWideArea, so the marker was missing; 0.2.2 takes the darkest or bluest entry of the game's palette.

Seen once in 0.2.1 right after the switch to 8-bit, handled and the game went on: an access violation inside
krnl386.exe16 (`__wine_emulate_instruction` reading 0x360), during the game's DefWindowProc. It is Wine's handler
faulting while looking at an earlier exception at EIP 0x360, which the log did not see; 0.2.2's handler runs first.
Cause unknown.

Not covered: the edit boxes of the network screens (child windows created by FUN_004779xx) are not moved.

### The renderer is wired for 640 columns

The 3D rasterizers draw front to back through a **1 bit per pixel coverage mask** at 0xC4DCF0 (0x2580 dwords =
640 x 480 bits, 80 bytes per row); the 2D background is then drawn where the mask is still clear. A wider picture
needs the mask moved to a bigger buffer and its row size changed everywhere.

| Item | Where |
| --- | --- |
| mask row size 0x50, packed with the pitch (`shl eax,16; or eax,0x50`) | 4BAC5D, 4BB3A6, 4BD63B, 4C7948, 4C7A7E, 4C81AB, 4CBE07, 4CCEF8, 4CE1EC, 4CE60D (10 sites) |
| `add eax,0x50` row steps | 4BF722-4C3483, 4C8A1E-4C9E51, 4CD866-4CDCBF, 4CE9C3-4CED2A (about 26) |
| `mov edx,0x50` | 4C34D1, 4C35EF, 4C9E91, 4C9EEF |
| mask set-up and clear | 4C7610-4C768x (rows 0x1E0, step 0x50), 4C7690 (0x2580 dwords), 475B70 |
| mask base `lea/[..+0xC4DCF0]` | about 16 references: 475B7F, 475C1E, 489078, 489124, 489460, 4894D8, 4BAC4E, 4BB397, 4BD620, 4C7668, 4C7933, 4CBDF8, 4CCEE9, 4CE1DD, 4CE5FE, and the clear routines |
| 2D compositing for 640 (tiles of 8 px, 80 per row) | 488F70, 489AE0, 489D60 (19 KB of unrolled code), 4896D0, 475E20 |
| 2D images, clipped to the view width | 488A50 |
| GDI text and boxes | back buffer 471000, 41BCB0; primary 486E10, 486E50, 487430, 488070 |

`add eax,0x50` is a signed 8-bit immediate: it covers widths up to 1016 px (854 for 16:9 fits, 1708 for 32:9 does
not and needs the instructions moved to code caves). The list comes from pattern searches and is **not yet proven
complete**; shift/lea forms of "row * 80" still have to be audited.

2D and 3D use separate base pointers, which helps: the 2D code takes the locked surface pointer (copied to
0x1615E58), the 3D code takes 0x1649CF0. Shifting only the former by (W-640)/2 centres most of the 2D.

### 16-bit only (decision)

The fights can run in 8-bit, drawn by another path: the main loop calls the mask rasterizers (FUN_0043B8E0, or
FUN_0043B8F0 with MMX, at 0x4AE42D / 0x4AE426) only in the 16-bit branch (checked in the code at 0x4AE3D6). Only
16-bit is supported for the wide picture: with Aspect other than 4:3 the mod holds the game to mode 0 (640x480x16)
where it takes the mode from its options: 0x41C900, 0x41DA20 (pause menu, F4) and 0x41DD0E (saved settings). The
game then saves 640x480x16 as its setting.

### Stage 2a (mod 0.3.0): presentation through a surface of ours

The screen keeps the desktop size. After the game has made its surfaces, 0x158EA50 gets a system memory surface of
W x 480 (W = 480 x shape, a multiple of 8: 1704 for 32:9, 1136 for 2560x1080, 856 for 16:9); before each Flip it is
stretched onto the flip chain's back buffer, keeping its shape. The filtering is DirectDraw's own (Wine filters
linearly). The surface is released where the game releases its primary (0x41BAF0, 0x41BB10) and on a mode change.
GDI drawing on the primary uses an anisotropic mapping from 640x480 to the picture's place; the movie window is scaled,
and since the game never sends MCI_PUT, so is the video's destination. `Presentation = mode` keeps 0.2's wide display
mode.

The first 0.3.0 run ended with a call to NULL at quit: the Flip hook painted a back buffer whose surfaces had already
been released. Since 0.4.0 the hook draws only while the surfaces exist, and returns without the game's Flip when there
is no primary surface.

### Stage 2 (mod 0.4.0, `Wide3D = on`): the 3D over the whole width

Our surface is 640 + 64k columns (1728 for 32:9, 896 for 16:9), of which the columns with the screen's shape are
shown (1706, 854). The game's picture starts at column (W-640)/2, a multiple of 32. Mask row: W/8 bytes (216, 112).

| What | Where | Change |
| --- | --- | --- |
| row size `add eax,80` | 24 places, 4BF722-4CED2A | jmp to a code cave with `add eax,imm32` |
| row size `or eax,80` | 10 places, 4BAC5D-4CE60D | the same with `or` |
| row size in the 2D through the mask | 489108, 489318, 4894B7, 48961E | the same with `add esi/edx/edi` |
| row size `mov edx,80` | 4C34D1, 4C35EF, 4C9E91, 4C9EEF | immediate |
| mask address | 11 `lea` (4BAC4E-4CE5FE) | our mask |
| 2D through the mask | 489078, 489460 | our mask + (W-640)/16 bytes (cave: push/pop) |
| mask cleared each frame | 4C769B | W/8*480/4 dwords |
| mask with windows (FUN_00475B70) | 475B70 | replaced; rectangles shifted, the 640 edges widened |
| view width for clipping and spans | 5BF4E0 | W, set at each Lock and viewport |
| clip rectangle and centre | 433A21 (end of FUN_00433870) | shifted; a rectangle reaching 0 or 640 reaches 0 or W |
| 3D base | 4AE3FE (view x for the 3D) | the surface's left edge; the sides are blanked there |

The 2D code keeps the 640 view (0xB47424) and the base in the middle. The wide view applies only with the screen size
option at full. Side columns are blanked before the 3D of each frame (the game never clears the picture), and the
black bars are not painted over a frame that drew 3D. The mask's row table (0xC4CDF0, FUN_004C7610) is not read
anywhere and is left alone.

Not verified in the game: that the list of places is complete (a missed one would draw garbage or crash); whether the
list drawn by FUN_00494FB0 holds screen-space 2D, which would appear shifted left; object culling in the game logic,
which may drop objects at the sides; 2D backdrops made for 640 columns, which leave the sides black.

### Backdrop, pause and culling (mod 0.5.0)

**The sky is a whole panorama.** `Scroll/SKY16_n.bin` (SZDD compressed) is 2560 x 640 pixels, 16-bit, all the way
round (`SKY16S_n` 1280 x 640 for the 320 modes); loaded to the buffer at 0x16C45A4 and drawn by FUN_00488F70
(struct 0x16C45A8) through the coverage mask, from a column that follows the camera, either before the 3D (FUN_004896D0)
or after it (FUN_0048E930). Its source pointer just runs on past the end of a row into the next one. So no stretching
or mirroring is needed: the mod draws it W columns wide starting (W-640)/2 to the left (hook at its entry; the width
and view x operands at 0x48900B, 0x48901C, 0x489081 read ours). Vertical scrolling and speed are the game's. There is
no `Background` option. Stages without a panorama (and the sky option off) are filled with a colour by FUN_0041C160,
which covers the whole surface; the mod notes that so it does not blank the sides afterwards.

**Pause.** The game keeps a half-brightness copy of its 640 columns (FUN_004AD800 / 004AD980). The mod halves the side
columns once when the copy is taken and leaves them while paused.

**Culling.** The object drawing path (FUN_00433690 -> FUN_004B5370 -> FUN_004B3350) has no visibility test beyond
clipping each polygon to the view width, which is W. Whether the state functions that call it choose what to draw by
view angle has not been established: nothing was changed. Look for objects appearing or vanishing at the sides.

### Field of view (mod 0.6.0)

The wide build is true Hor+: both focal lengths stay as the game sets them, the buffer is wider with the same 480
rows, and it is shown with square pixels, so the height of view is the game's and nothing is stretched.

Focal lengths reach the projection through FUN_00433A30 (stdcall fx, fy), scaled there by the zoom 0x59B1F4 and the
screen size. Its callers:

| Call | Focal | Used by |
| --- | --- | --- |
| FUN_00415940 (from 4056B4, 4056CF) | camera's own, 192 / tan(angle / 2) in FUN_004055F0 | the fight camera (and replays through it) |
| FUN_00415940 (from 48647A, 4864DF) | the values kept at 0x20FF920/4 | FUN_00486430 (demo / attract) |
| 43E43D, 43E626, 441300, 4414F2 | 512 | FUN_0043C280, FUN_0043FB70 (selection and result screens) |
| 44D1DB | 512 | FUN_0044D130 (a preview view) |
| 49CC85, 49CDB5 | 1.0 | another projection: left alone |

FUN_00415940 also keeps its arguments (0x5990A0/4) for the trail effects, so the fight camera is scaled before that
wrapper, not inside FUN_00433A30. Which screen uses which call was read from the code, not observed.

`FieldOfView` scales all of them by one factor, tan(auto / 2) / tan(angle / 2), limited to 0.5 - 2 (34.7 to 102.7
degrees at 4:3, about 80 to 147 at 32:9). Degrees are nominal: they are the horizontal angle of a camera with the
game's 512, and the fight camera zooms on its own. The INI is checked about once a second.

The sky does not follow the game's camera zoom (2560 columns are one turn, 407 pixels a radian). With a factor other
than 1 the mod draws it itself, magnified by the factor about the view's centre column and the projection's centre
row, through the same mask, so that it keeps step with the 3D and still wraps once a turn. The 320x240 and interlaced
pictures and the 8-bit modes keep the game's sky.

### Limits of the field of view (mod 0.6.1)

0.6.0 broke the sky when widened a lot (vertical streaks across the top): its own sky drawing stopped at the first row
the game shows (the panorama row at the top of the game's view) and repeated it, though the image goes on above. From a
screenshot at factor 0.51 on the first stage the streaks are row 317 of `SKY16_12` (matched against the image). Since
0.6.1 the rows above and below the game's window are used, and past the image's edges there is a flat colour.

With the factor f, the magnified sky needs 240 * (1/f - 1) rows above the game's first one. The stages' vertical
offsets (table at 0x51F9E8, +10 to -60) leave at least 240 with a level camera, so f = 0.5 is the widest, which is also
where the FieldOfView range stops: 4:3 34.7-102.7, 16:9 45.3-118.1, 2560x1080 58.1-131.6, 32:9 79.6-146.6 degrees.
A camera looking up further than that (not measured) sees the flat colour above the panorama. Only the first stage's
position was measured in a picture.

### Interpolation (mod 0.7.0, INI FrameRate)

The game has no separate draw phase for the 3D: the step's code submits each mesh as it goes, to FUN_004B5370
(3 cdecl arguments: two tables and the vertex stream), or FUN_004B78C0 (17, the trails). Both read the model-view matrix
and the projection from globals (0xB478F0 to 0xB479E0: trail matrix at 0xB478F0, mesh matrix at 0xB47920 as 9
rotation and 3 translation floats, centre 0xB479D0, focal lengths 0xB47968), filled from the matrix stack by
FUN_00433510. They clip, project and file polygons in a depth table; FUN_004CAED0 moves that to the draw list (also at
each viewport change, which makes a layer), and the main loop rasterizes it (FUN_004C70C0 / 004CB210 with the mask,
FUN_00494FB0 for the sorted list, which it empties), with the 2D before and after (FUN_004896D0, FUN_0048E930).
The fight scene is submitted by FUN_00443460 (camera FUN_00404720, one matrix per fighter and part, FUN_004A4780).

So an in-between picture needs no game logic: the mod records the calls of each step with the globals they read,
replays them with the matrices part of the way from the step before (meshes matched by address and order; the models
are rigid parts, so camera and fighters move together), then repeats the main loop's drawing (mask, fill colour, lock,
2D, rasterizers, unlock) into its own surface and flips. The values that drawing consumes (sky flags and columns, the
sorted list's count) are saved and restored. The sky's column and row are interpolated too.

Not interpolated: the sorted list's polygons (already projected: particles and billboards stay at the step's place),
the 2D, the trail positions (only their camera), pictures outside FUN_00443460, a step whose draws mostly do not match
(camera cut), a matrix that jumps, pause, interlaced mode. Frames are spread from the step's scheduled start, at
alpha = k * 60 / rate of the step, so the screen runs up to one step behind; a frame that would make the next step late
is left out.

Not verified in the game: that replaying is free of side effects, that the recorded vertex data is still there at
replay (stack arrays are copied; static buffers rewritten within a step would repeat their last content), and the
processor time a 1728x480 frame takes.

### 0.7.0 was not smooth: the sorted list was not interpolated (mod 0.7.1)

0.7.0 reached 120 frames a second with 7 or 8 recorded draws a step: too few for a fight. The other polygons go to the
sorted list (0x16C06A0, count 0x164CA60), projected when they are submitted: FUN_00495320 (meshes: ecx points to
{vertices, count, faces, count, attributes}; used by the state functions that draw the characters), FUN_00496BA0 and
FUN_00496B40. 0.7.0 redrew that list with the step's positions, so what is in it moved 60 times a second. 0.7.1 records
those three too (with the matrix, the centre and focal lengths at 0x59FEC0 and the vertex arrays), empties the list
(FUN_00494C40) and replays them with matrices and vertices interpolated. That the fighters are in this list is read from
the code; the log's counts say so or not.

The sorted list also drops polygons outside a guard rectangle (0xB23118: -512, -512, 1151, 991), made for 640 columns:
at 32:9 (1728 columns) its right part was lost. 0.7.1 moves the right edge to W + 511.

The 10 s log gives, for each kind of draw, how many a step, how many pair and change, the size of the matrix and vertex
changes, how far the replayed values are from the step's; the tweened steps where nothing changed (a 30 Hz animation
would show as about half); the in-between fractions; the time between flips; and when the step's picture is ready and
shown.

### Fighter textures and skipped steps (mod 0.7.2)

In 0.7.1 player 1's textures broke: each polygon of the sorted list takes the texture globals 0x164BE0C / 0x164BE10 as
they are when it is added, and the character drawing sets them per fighter (FUN_00499720 / 00499740). The replay did
not restore them, so in the in-between frames both fighters took what was set last (player 2's). 0.7.2 records them
with each draw, matches draws by them too, and also keeps copies of each sorted mesh's face and attribute arrays
(7 and 8 dwords a face). Only positions and matrices are interpolated; texture data never is.

Many steps got no in-between frame. 0.7.1 tweened only turns that ran the fight's scene function (0x443460) with a
snapshot from the turn before; 0.7.2 tweens any turn that drew 3D and whose draws pair with the one before, and the
log counts why a picture had no frame before it.

### Cuts and what still moves at 60 (mod 0.7.3)

0.7.2 called many fighting steps a camera cut (22 in 10 s): it rejected a step when a quarter of the draws "jumped",
and a jump was a rotation change that fast limbs reach. 0.7.3 reads the camera itself (eye 0x2124D18, look-at
0x2124D24, set by FUN_004055F0): a cut is a turn over 25 degrees or a move over half the distance it looks, in one
step. A single draw is left at the step's pose only if it changes beyond what one thing can. Blended rotations keep
their rows' length. The trails of FUN_004B78C0 now have their points interpolated as well as their camera.

Interpolated: all meshes and both polygon lists (fighters, stage pieces and whatever else is drawn through them; whether
shadows and particles all are has not been checked), matrices and vertices, trails, the sky's column and row. Not interpolated: the HUD and the 2D
pictures of FUN_004896D0 / FUN_0048E930 (the log counts the latter), the cloth simulation's steps (it runs in the
game's drawing and is not re-run).

The long gaps between flips are not explained yet; the log now shows the first ones of each window with the kind of
flip and its time into the step, and how long the mod's Flip calls take.

### The 2D sprites, the cloth, captures and vertical sync (mod 0.7.4)

The 2D lists are at 0x1606300: 6 blocks of 520 entries {used, x, y, image, flags}, filled by FUN_00488690 (positions on
an 8 px tile grid) and FUN_00488790, drawn by FUN_0048E930 and FUN_004896D0. The callers found are screen code (HUD,
menus); none of the 3D drawing functions is among them, so the about 35 a step seen in fights are very likely the HUD.
0.7.4 does not assume it: it compares each slot with the step before, tweens the ones that moved (same image, under
96 px) and logs how many did.

The cloth and hair chains are simulated by FUN_00416320 and drawn segment by segment with their own matrices
(FUN_004168F0 calls FUN_00433690), so the recorded draws include them and their matrices are interpolated; the
simulation itself is not re-run and need not be.

`Capture = 1` writes, three times a run, four pictures of one tweened step: the step before (a), the in-between (b),
the step (c) and the step replayed at its own pose (r). r against c shows what the replay draws differently (it should
be nothing); b against a and c shows what is not moving.

Presentation: the game flips with flags 0 and the mod's in-between Flip uses DDFLIP_WAIT; neither is known to wait for
the display under Wine. `VSync = on` calls WaitForVerticalBlank before each Flip; whether Wine's answers with the real
blank is not known, so the log measures 20 of them at start. The default is off (as before) until compared.

### Subpixel precision (T7): investigated, not implemented

Buggy draws with Glide, so multiplying its screen coordinates by 8 was enough. Here the game rasterizes in software and
whole pixels go all the way into its hand-written fillers:

| Stage | Where | Precision |
| --- | --- | --- |
| projection, meshes and trails | FUN_004B5370 / 004B78C0 | rounded to whole pixels |
| clipping | FUN_004B3350, 004B45A0 | integers; polygons filed with 16-bit x, y |
| projection, sorted list | FUN_00434A10 / 00434C00 | rounded; FUN_00494C60 stores 16-bit x, y |
| mask rasterizers, MMX (FUN_004CB210) | 004C76C0, 004C7FE0, 004CE050, 004CE4F0 | edges start at x << 16; slopes from a reciprocal table indexed by whole rows |
| mask rasterizers, plain (FUN_004C70C0) | 004B9E90, 004BCC80, 004CB6C0, 004CC9B0 | the same |
| sorted list, 16-bit (FUN_00494FB0) | 0043A180, 0042D880 | x87 float edges, set up from the integers |

Each filler sorts its vertices and sets up its edges inline; no setup routine is shared (FUN_004C7370 and its like
are shading tables). A fraction needs: the projections and the integer clipper to keep it (coordinates x8 fit 16 bits:
1728 x 8), and every filler to start its edges at the first whole row below the vertex, step them from that exact x, and
move its texture and shade gradients by the same amount. With the MMX renderer that is 4 mask fillers and 2 list
fillers plus the clipper, in assembly, before anything looks different; a missed place draws garbage.

A cheaper way to the same visible result is a finer picture: drawing at 2x (3456 x 960) and scaling down halves the
vertex snapping and smooths the edges with the fillers unchanged. It needs the 480-row items listed below and costs
about 4 times the rasterization (about 1.7 ms a frame today at 1728 x 480).

### In-game menu (mod 0.8.0, T3)

The offline pause is mode 0x80000001 (Esc; FUN_004AD800 keeps the dimmed picture), handled by FUN_00472330 from the
main loop (call at 0x4AE5CB): FUN_00471F90 draws a title and three lines (four in training, with its combination list;
string tables 0x5A2B98 and 0x5A2BE8, by language 0x158EA84) with FUN_00471000 (fastcall x, y; text; x = -10 centres;
colour 0x15B7438) and the selected one with FUN_004714B0; FUN_004720F0 reads the keys (table 0x5A1AB8: arrows, Enter,
Esc) and both pads' new presses (0x211F4C8 / 0x211F4DC: up 0x2000, down 0x1000, left 0x8000, right 0x4000, confirm
0x60000) and acts; the move sound is FUN_00492ED0(0xA01107). The cursor is 0x15B7418, the open flag 0x15B7420.

The mod replaces that call with its own version, which adds a line, LAST BRONX TWEAKS, above the exit line, and a page: INTERPOLATION,
FIELD OF VIEW, BACK. Up and down move, left and right change a value (stopping at the ends), confirm steps it (wrapping)
or goes back. Values are written to the INI at once, keeping its comments, and INI edits show within a second. Esc is
the game's own and ends the pause from the page too. Network games keep the game's menu. The screen kept for the pause
is a still picture, so a new field of view shows after resuming.

The title and option screens draw their entries as pictures, not with the text functions, so no line was added there.
Aspect and Presentation need a restart and are not in the page.

### T7 full subpixel precision: stage A, inventory and design (chosen by the user; no code yet)

**Which path draws the fighters:** the sorted list (their textures were what broke when the replay mixed up its
globals). Its fillers are x87, not MMX: the MMX switch (0x1649CE8) only chooses between the mask rasterizers. This path
has **no polygon clipper** (FUN_00495320 rejects polygons outside the guard rectangle, the fillers clip rows and spans),
so it is the cheapest place to start and the most visible.

| Step | Where | Notes |
| --- | --- | --- |
| projection | FUN_00434A10 (ecx = model vertex, edx... -> [ecx] view x, y, z; `fistp` x to +0Ch, y to +10h) | table 0x161F2C8, 20 bytes a vertex; FUN_00434C00 the same for trails |
| list entry | FUN_00494C60 (quads), FUN_00494DD0 (effects) | 0x164CA80, 0x28 bytes, up to 2000: four x,y as int16 at +0..+0Fh; attribute pointer +10h, textures +14h/+18h |
| sort and draw | FUN_00494FB0 -> FUN_0043A180 (textured), FUN_0042D880 (flag 40h, and flat) | each sorts the four packed x\|y<<16 words (by y), splits them with sar/shl, `fild`s them and sets up x87 edges; dy reciprocals from 0x16E54A0 by whole rows; row starts from the table at 0x20F6900 |

FUN_00494DD0 uses +1Ch..+27h of its entries, so fractions cannot live in the entry: a parallel array indexed by
(entry - 0x164CA80) / 0x28.

**Format:** the game's integers stay as they are (rounded, `fistp`); beside them the remainder (exact - rounded,
-0.5..0.5) as floats: per projected vertex, indexed by (table entry - 0x161F2C8) / 20, copied to the list's parallel
array by FUN_00494C60 (by its four vertex indices; zero for FUN_00494DD0).

**Fill rule:** as now the samples are at whole columns and rows; with exact vertices a row y is drawn when
y0 <= y < y1 (first row ceil(y0)) and a column x when left <= x < right. Edges start at x0 + slope * (first row - y0);
u and v along the edges move by the same prestep, and each span by (first column - exact left) times the column step.

**Stages**

| Stage | Content | State |
| --- | --- | --- |
| A | this inventory and design | done |
| B | capture the fractions (434AAA, 494C60), `Subpixel = on\|off` (default off), counts in the log | done, 0.9.0, untested |
| C1 | x fractions in 0043A180 and 0042D880 (hooks at 43A32F, 42DA2F) | done, 0.9.1, untested |
| C2 | y fractions with prestep and row counts in the same two | to do |
| D | meshes and trails: keep the fraction through FUN_004B5370 / 004B78C0, the integer clipper FUN_004B3350 / 004B45A0, then the mask rasterizers (MMX: 004C76C0, 004C7FE0, 004CE050, 004CE4F0; plain: 004B9E90, 004BCC80, 004CB6C0, 004CC9B0) | to do |

What the setup showed (both fillers, same frame layout): after sorting, the vertices are turned into floats at
ebp-68h/-70h (x0, y0), -78h/-80h, -38h/-40h, -48h/-50h, the list entry is at ebp-CCh, and all further sub and reciprocal
work uses y differences only; the integer x are used just for the off-screen flags. Spans take each row's ends with
`fist` (round to nearest) from the float edges, so the x remainder needs no change in the spans or the texture stepping
(u and v run from the rounded left end to the rounded right end, as before), and a vertex's own column stays the game's
(the remainder is under half a pixel). Only x is exact: rows are whole, so the gain is in the edges' slopes between
vertices. The remainders are matched to a list entry by the vertices' x, so quads filed by FUN_00494DD0 are left as
they are; the trails (FUN_00434C00) have none.

To verify in the game: the log's "subpixel: N quads noted, M drawn with their remainders, K without" (M should be most
of N), and that nothing changes but the fighters' edges. The MMX switch 0x1649CE8 has still to be read before stage D.

#### Stage C2 (vertical fractions): studied, not implemented

What the textured filler does (0043A180; 0042D880 has the same shape):

- the four sorted vertices give up to three row segments; row counts, edge reciprocals (0x16E54A0, 1/n by whole n) and
  the ratios for the texture at the split vertices all come from the **integer** y differences;
- the span routine (0x43A8F7) takes each row's ends with `fist`, gets the column count as right - left + 1, steps u and
  v (16.16) from the left value to the right one by 1/count, clips by hand, and reads 16-bit texels through a row offset
  table (0x172D4A0), skipping 0xFFFF; four loops for the mirrored and rotated cases, chosen from a table (0x59FF70) by
  how the vertices were sorted.

So an exact vertical rule cannot be had by adjusting the floats it loads, as x was: rows, counts, reciprocals and the
texture's starting values are all built from whole rows, and two vertices whose exact heights cross inside one pixel
change the sort and the texture's orientation. A wrong row count writes outside the picture.

Two ways, in order of preference:

1. write both fillers again in C (exact vertices, top-left rule, bounds checked), used only with `Subpixel = on`, and
   check them against the originals off line by running both on the same made-up quads before the game sees them. It
   needs the whole setup of each filler decoded first (the u, v of each sorted vertex and the orientation table);
2. patch the assembly setup: at every edge, slope (xb - xa) / (yb - ya) from the exact values and a start of
   xa - slope * (ya - rounded ya). Rows stay whole (only the first and last row of an edge keep snapping), but it is
   some eight x87 sites a filler, each with its own register and stack layout.

### A taller picture (higher internal resolution), not implemented

Wanted later as a menu option (960x720, 1280x960, 1440x1080, 1920x1080). What it needs besides the above:

- the row offset table at 0x20F6900 has 480 entries (other data follows): move it and patch its readers;
- the mask: W/8 x H bytes (already ours), the clear count, and the 480 in FUN_00475B70's replacement;
- projection: focal lengths (FUN_00433A30) and viewport (FUN_00433870) scaled by H/480;
- 2D and fonts are made for 640x480 (tile mask 80x60 at 0x1615E78, images blitted 1:1): they would have to be drawn
  into a 640x480 layer and scaled, or stay small;
- the software rasterizer's cost grows with the pixels: 1706x480 is 2.7 times 640x480, 1920x1080 is 6.75 times.

### Next

1. Test 0.4.0.
2. 2D backdrops over the sides, object culling.
