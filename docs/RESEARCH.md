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

## Wide screen plan (T1), not implemented

Hor+ is feasible in principle: keep the focal length, make the buffer wider (480 rows, for example 1708x480 for
32:9, 854x480 for 16:9), move the projection centre and clip rectangle, and centre the 2D.

1. Test first that the display layer accepts a wide mode (SetDisplayMode 854x480x16 under Proton; fall back to
   dgVoodoo2 or a DirectDraw wrapper if not). This is the main unknown.
2. Width: 0x59B1B8 writers (FUN_0041B760, 0041C630, 0041C900, 0041CBA0, 0041DA20, 0041DCD0) and the view width
   (FUN_0041C510 and the copies of its code).
3. 3D: patch FUN_00433870 to add (W-640)/2 to cx and to widen full-screen clip rectangles to W.
4. 2D (HUD, menus, backgrounds): offset by (W-640)/2; the drawing functions around 0x487000-0x48F600 and the tile
   compositing in FUN_004896D0 assume 640.
5. Check object culling and the polygon list sizes with the wider view.

Staying at 480 rows avoids enlarging the row table; higher resolutions would need it moved.
