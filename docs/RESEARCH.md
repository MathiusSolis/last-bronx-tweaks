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

### Next

1. Test the presentation.
2. Mask relocated, row size W/8 rounded up to 4 (216 for 1704: beyond the imm8, so code caves); view width 0x5BF4E0 /
   0xB47424 = W; 3D base at the left edge; projection centre and clip rectangle (FUN_00433870) shifted; the 2D
   composition through the mask (FUN_00488F70) offset by (W-640)/2.
3. 2D compositing that assumes 640 columns, screen by screen; object culling; polygon list sizes.
