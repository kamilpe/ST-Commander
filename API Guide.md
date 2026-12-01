# ST Commander – Atari ST API Guide

This guide explains every AES, VDI and TOS (GEMDOS) function that `STCOMM.C` uses, what it does on the Atari ST, and where the program uses it. It is written for someone who knows C but is new to Atari ST programming.

*Written for Pure C, where `int` is 16 bits. Names and argument lists follow the Pure C headers `aes.h`, `vdi.h` and `tos.h`.*

## 1. How an Atari ST program is layered

An ST program talks to the machine through several layers. ST Commander uses three of them:

| Layer | Header | Job | Examples in this program |
| --- | --- | --- | --- |
| **GEMDOS** (TOS) | `tos.h` | Files, folders, drives, running programs, console | `Fopen`, `Fsfirst`, `Pexec` |
| **VDI** (Virtual Device Interface) | `vdi.h` | Drawing: text, lines, filled boxes, copying screen areas | `v_gtext`, `vr_recfl` |
| **AES** (Application Environment Services) | `aes.h` | Windows, mouse and keyboard events, the desktop | `wind_create`, `evnt_multi` |

The BIOS and XBIOS layers below them are not used directly.

How they fit together:

- **AES** decides *where* things are (windows, who is on top) and delivers input. It tells the program which window area needs repainting.
- **VDI** does the actual drawing into those areas. Every VDI call needs a *handle* that identifies a workstation (here, the screen).
- **GEMDOS** is independent of the screen. It is the operating-system layer for files and processes.

### Conventions you will see everywhere

- **Coordinates** are in pixels, with (0,0) at the top left. A rectangle is given either as `x, y, w, h` (AES) or as corner pairs `x1, y1, x2, y2` (VDI, inclusive of both corners).
- **`pxy` arrays** are VDI coordinate lists such as `int pxy[4]` for a rectangle or `int pxy[8]` for a copy (source then destination).
- **GEMDOS errors** are negative numbers (for example `-33` = file not found). Zero or a positive number means success.
- **Paths** look like `C:\FOLDER\FILE.TXT`. Names are 8.3 characters (up to 8 for the name, up to 3 after the dot), normally uppercase.
- **Drives** are numbers: 0 = A:, 1 = B:, 2 = C:, and so on.

## 2. Program structure at a glance

```
main()
  appl_init            register with AES
  graf_handle          get screen handle + character size
  v_opnvwk             open a VDI workstation for drawing
  wind_create/open     one full-screen window without gadgets
  panels read          Fsfirst/Fsnext fill the two directory lists
  loop:
    evnt_multi         wait for key / mouse / message / timer
    handle event       change data (cursor, marks, folders...)
    flush()            redraw only what changed (v_gtext, vro_cpyfm)
  wind_close/delete, v_clsvwk, appl_exit
```

The screen is treated as a grid of **character cells**. The program asks AES for the cell size (`cw` by `chh` pixels) and draws every line of text at a cell position. That is why the layout works in both medium (80x25) and high (80x25 with a taller font) resolution.

## 3. AES functions (`aes.h`)

### 3.1 Application

| Function | What it does | Used for |
| --- | --- | --- |
| `appl_init()` | Registers the program with AES and returns its *application id*. **Must be the first AES call.** A negative result means failure. | Start of `main()` |
| `appl_exit()` | Tells AES the program is finished and frees its resources. **Must be the last AES call.** | End of `main()`, and on every error exit |

### 3.2 Graphics helpers (`graf_...`)

| Function | What it does | Used for |
| --- | --- | --- |
| `graf_handle(&wchar, &hchar, &wbox, &hbox)` | Returns the VDI handle of the screen *and* the size in pixels of one system-font character cell (and of a character box). | We read the cell size into `cw` and `chh`. The returned handle is the base for opening our own VDI workstation. |
| `graf_mouse(mode, form)` | Changes the mouse pointer. `ARROW` = normal arrow, `M_OFF` = hide pointer, `M_ON` = show it again. The `form` argument is `0L` unless you supply your own shape. | **Hide before drawing, show after**, so the pointer does not leave garbage on the screen. Also resets the arrow after running a program. |
| `graf_mkstate(&x, &y, &buttons, &kstate)` | Reads the mouse position, button state and keyboard modifier keys *right now*, without waiting for an event. | Polling the **right** mouse button (see below) and waiting until the left button is released. |

`graf_mouse(M_OFF)` and `M_ON` are counted. Every hide must be paired with a show.

**Button bits** from `graf_mkstate`: bit 0 (value 1) = left button, bit 1 (value 2) = right button.

**Keyboard state bits:** 1 = right Shift, 2 = left Shift, 4 = Control, 8 = Alt.

### 3.2.1 Why the right button is polled

`evnt_multi` can wait for button events, but in this program it waits for the left button only, with double-click detection. The right button is read by `graf_mkstate` every time a 40 ms timer event arrives. That is how right-button marking and drag-marking work.

### 3.3 Windows (`wind_...`)

On the ST, a window is an area of the screen owned by a program. The program must draw its own contents.

| Function | What it does | Used for |
| --- | --- | --- |
| `wind_create(kind, x, y, w, h)` | Reserves a window handle. `kind` selects gadgets (title bar, close box, scroll bars). The rectangle is the **largest** size the window may have. | We pass `0` (no gadgets) and the whole desktop, giving a full-screen canvas. |
| `wind_open(handle, x, y, w, h)` | Makes the window visible with the given outer size. | Opening the full-screen window. |
| `wind_close(handle)` | Hides the window. | Shutdown. |
| `wind_delete(handle)` | Releases the handle. | Shutdown, after `wind_close`. |
| `wind_get(handle, field, &a, &b, &c, &d)` | Asks AES about a window. Field codes used here are listed below. | Desktop size, work area, and the visible rectangle list. |
| `wind_set(handle, field, ...)` | Changes a window property. | `WF_TOP` brings our window to the front when AES says it was clicked. |
| `wind_update(code)` | Locks or unlocks the screen against AES. `BEG_UPDATE` starts a protected drawing section, `END_UPDATE` ends it. | Wrapped around every redraw so menus and other windows cannot interrupt halfway. |

**`wind_get` field codes used:**

| Constant | Meaning |
| --- | --- |
| `WF_WORKXYWH` | The window’s **work area**: the part we draw into, without borders. Handle `0` gives the whole desktop work area (below the menu bar). |
| `WF_FIRSTXYWH` | First rectangle of the **rectangle list**: parts of the window that are actually visible. |
| `WF_NEXTXYWH` | Next rectangle of that list. A width or height of 0 means the list ended. |

#### The rectangle list (the key idea of GEM redrawing)

Windows can overlap, so you cannot just draw into your whole work area. AES keeps a list of the rectangles that are really visible. To redraw correctly the program does:

1. `wind_update(BEG_UPDATE)` and hide the mouse.
2. Get the first rectangle with `WF_FIRSTXYWH`.
3. For each rectangle: set it as the **clip area** (`vs_clip`), then draw everything. The VDI discards anything outside the clip.
4. Get the next rectangle with `WF_NEXTXYWH` until its size is zero.
5. Switch clipping off, show the mouse, `wind_update(END_UPDATE)`.

This is `refresh_rect()` in the source.

### 3.4 Events

| Function | What it does | Used for |
| --- | --- | --- |
| `evnt_multi(...)` | Waits until one or more selected events occur and returns a bit mask telling which. It is the heart of every GEM program. | The main loop, the dialog loops and the viewer loop. |
| `evnt_timer(lo, hi)` | Sleeps for a number of milliseconds (low word, high word). | Small waits: button auto-repeat in the viewer, waiting for the button release. |

**Event flags** combined in the first argument of `evnt_multi`:

| Flag | Event | Meaning |
| --- | --- | --- |
| `MU_KEYBD` | keyboard | A key was pressed. |
| `MU_BUTTON` | mouse button | The selected button was clicked. |
| `MU_MESAG` | message | AES sent a message (redraw, window on top...). |
| `MU_TIMER` | timer | The given time elapsed. |

**Arguments in the order Pure C expects:**

```
evnt_multi(flags, clicks, buttonmask, buttonstate,
           rect1 flags,x,y,w,h,   rect2 flags,x,y,w,h,   (unused here: zeros)
           message_buffer,         timer_lo, timer_hi,
           &mouse_x, &mouse_y, &button, &kstate, &key, &click_count)
```

Important detail we learned the hard way: in Pure C the **message buffer comes before the two timer values**. Other C bindings order them differently.

What the arguments mean in this program:

- `clicks = 2`: wait for up to a double click. The returned click count is 1 or 2. This is how double-click works.
- `buttonmask = 1`, `buttonstate = 1`: only the left button, pressed.
- timer 40 ms in the main loop so the program wakes up to poll the right button and flush the screen.
- timer 0 together with `MU_KEYBD`: returns at once, used to drain queued key repeats.

**The returned values:**

- **`key`** is a 16-bit value: the high byte is the **scan code** (which physical key), the low byte is the **ASCII** character (0 for function keys).
- **Message buffer** `m[0..7]`: `m[0]` message type, `m[3]` window handle, `m[4..7]` the rectangle `x, y, w, h`.

**Messages handled:**

| Constant | Meaning | Action |
| --- | --- | --- |
| `WM_REDRAW` | Part of our window must be repainted. | Redraw everything inside the rectangle `m[4..7]`. |
| `WM_TOPPED` | The user clicked our window while it was behind. | `wind_set(..., WF_TOP, ...)` brings it to the front. |

**Scan codes used for navigation:**

| Key | Scan code | Key | Scan code |
| --- | --- | --- | --- |
| F1 – F10 | `0x3B` – `0x44` | Up / Down | `0x48` / `0x50` |
| Left / Right | `0x4B` / `0x4D` | Home | `0x47` |
| Return / keypad Enter | `0x1C` / `0x72` | Backspace | `0x0E` |
| Tab | `0x0F` | Esc | `0x01` |
| Insert | `0x52` | Delete | `0x53` |
| Help | `0x62` | Undo | `0x61` |
| Space | `0x39` |  |  |

### 3.5 Forms

| Function | What it does | Used for |
| --- | --- | --- |
| `form_alert(default, text)` | Shows a standard GEM alert box with an icon, up to five message lines and up to three buttons. Returns the number of the button pressed. | Only for **start-up errors** (window or memory cannot be created, screen too small), before ST Commander’s own dialog engine exists. |

The alert text has a fixed format: `[icon][line1|line2|...][button1|button2]`.

## 4. VDI functions (`vdi.h`)

VDI calls all start with a **handle**. This program opens its own *virtual workstation* so its drawing settings do not affect other programs.

### 4.1 Opening and closing

| Function | What it does | Used for |
| --- | --- | --- |
| `v_opnvwk(work_in, &handle, work_out)` | Opens a **virtual workstation** on the screen and returns its handle. `work_in` is an array of 11 settings (default line type, colour, font, and so on). `work_out` returns 57 values describing the screen (size, colours). | Once at start. `work_in[0..9] = 1` selects defaults, `work_in[10] = 2` selects raster coordinates (pixel units). |
| `v_clsvwk(handle)` | Closes the workstation. | Shutdown. |

### 4.2 Clipping

| Function | What it does | Used for |
| --- | --- | --- |
| `vs_clip(handle, flag, pxy)` | Sets (`flag = 1`) or removes (`flag = 0`) a **clip rectangle**. Nothing is drawn outside it. `pxy` is `x1, y1, x2, y2`. | Restricting drawing to each visible rectangle of the window and to a single panel during a scroll copy. |

### 4.3 Text

| Function | What it does | Used for |
| --- | --- | --- |
| `v_gtext(handle, x, y, string)` | Draws a string with the current text settings. This is the main text routine. | Every line on screen: file names, status line, dialogs, hex dump. |
| `vst_alignment(handle, hor, vert, &h, &v)` | Chooses which part of the text sits at the (x, y) point. | Set once with `hor = 0` (left) and `vert = 5` (**top of character cell**), so the y coordinate is simply the top of a text row. |
| `vst_color(handle, index)` | Sets the text colour. VDI pen 0 = white (background), 1 = black. | Black text normally, white text on inverse bars. |
| `vst_effects(handle, bits)` | Turns text effects on or off. Bits can be added together. | See the table below. |
| `vswr_mode(handle, mode)` | Sets how new pixels combine with the screen. | `1` = replace (also clears the background of each glyph), `2` = **transparent** (only paints the glyph pixels). |

**Text effect bits:**

| Value | Effect | Used in ST Commander for |
| --- | --- | --- |
| 1 | thicken (bold) | not used (it changes character widths) |
| 2 | lighten | not used |
| 4 | skew (italic) | **marked files** |
| 8 | underline | the cursor line of the **inactive** panel and the text input field |

**How inverse text works:** VDI replace mode cannot swap foreground and background. Instead the program fills a black rectangle (`vr_recfl`), then switches to transparent mode with white text (`vswr_mode(2)`, `vst_color(0)`) and draws the string on top.

### 4.4 Lines and boxes

| Function | What it does | Used for |
| --- | --- | --- |
| `vsl_type(handle, style)` | Line style. `1` = solid. | Dialog frames and the panel separator. |
| `vsl_color(handle, index)` | Line colour. | Same. |
| `v_pline(handle, count, pxy)` | Draws a connected line through `count` points. | A rectangle outline is five points (back to the start). The vertical separator is two points. |
| `vsf_interior(handle, style)` | Fill style. `1` = solid. | Set once at start. |
| `vsf_color(handle, index)` | Fill colour. | Black for inverse bars. Temporarily white (0) to erase an area before restoring black. |
| `vr_recfl(handle, pxy)` | Fills a rectangle (no border) with the current fill style and colour. | Inverse text bars, dialog backgrounds and clearing the separator cell. |

### 4.5 Copying screen areas

| Function | What it does | Used for |
| --- | --- | --- |
| `vro_cpyfm(handle, mode, pxy, source_MFDB, dest_MFDB)` | **Raster copy** of a block of pixels from one place to another. `pxy[0..3]` is the source rectangle, `pxy[4..7]` the destination. `mode 3` means simply replace the destination. | **Fast scrolling.** Instead of redrawing 21 text rows, the program moves existing rows up or down by one with a single call and only draws the new row. |

The two **MFDB** (Memory Form Definition Block) arguments describe where the pixels live. A block whose first field (`fd_addr`) is **0** means *the screen itself*, so passing a zeroed MFDB for both source and destination copies screen to screen.

### 4.6 Alpha (text) mode

| Function | What it does | Used for |
| --- | --- | --- |
| `v_enter_cur(handle)` | Switches the screen to **text console mode**: clears it and turns the text cursor on. | Before running a `.TOS` or `.TTP` program, so it can print normally. |
| `v_exit_cur(handle)` | Returns to graphics mode. | After the program finishes. |

### 4.7 VDI colour numbers

VDI colour indexes are **not** the hardware palette order. They are always: 0 = white, 1 = black, 2 = red, 3 = green, and so on. That is why the program only uses 0 and 1, which work in every resolution.

## 5. TOS functions (GEMDOS, `tos.h`)

The `D…` functions deal with drives and directories, `F…` with files, `P…` with processes and `C…` with the console.

### 5.1 Drives and folders

| Function | What it does | Used for |
| --- | --- | --- |
| `Dgetdrv()` | Returns the current default drive (0 = A:). | The starting drive of both panels. |
| `Dsetdrv(drive)` | Sets the default drive. | Before running a program, so it starts on its own drive. |
| `Dgetpath(buffer, drive)` | Writes the current folder of a drive into `buffer`, **without** the drive letter and **without** a trailing backslash. `drive = 0` means the default drive. Root gives an empty string. | The starting folder, and saving the working folder before running a program. |
| `Dsetpath(path)` | Sets the current folder of the default drive. | Starting a program in its own folder, then restoring the old folder. |
| `Drvmap()` | Returns a 32-bit **bit mask** of installed drives: bit 0 = A:, bit 1 = B:, and so on. | Building the **drive list pop-up**. |
| `Dcreate(path)` | Creates a folder. | F7 (make folder), and creating destination folders for copy and move. |
| `Ddelete(path)` | Removes an **empty** folder. | After a recursive delete has removed all contents. |

### 5.2 Searching a directory

| Function | What it does | Used for |
| --- | --- | --- |
| `Fsfirst(pattern, attributes)` | Starts a directory search. Fills a **DTA** structure with the first match. Returns 0 or an error. | Reading a folder with the pattern `X:\PATH\*.*`. |
| `Fsnext()` | Next match from the same search. | Reading the rest of the folder. Returns -33 (or -49) when there are no more. |
| `Fgetdta()` | Returns a pointer to the current DTA. | Remembering the old DTA. |
| `Fsetdta(pointer)` | Tells GEMDOS where to put search results. | Pointing GEMDOS at a local `DTA` variable during a search, then restoring the old one. |

The **DTA** (Disk Transfer Area) holds one search result:

| Field | Contents |
| --- | --- |
| `d_attrib` | file attributes |
| `d_time`, `d_date` | packed DOS time and date |
| `d_length` | size in bytes (a `long`) |
| `d_fname` | the file name |

**Search attribute mask `0x17`** asks for normal files plus read-only (0x01), hidden (0x02), system (0x04) and folders (0x10). The volume label (0x08) is intentionally left out.

**Time and date format** (the same as MS-DOS):

- Date: bits 0-4 day, 5-8 month, 9-15 year since 1980.
- Time: bits 0-4 seconds / 2, 5-10 minutes, 11-15 hours.

### 5.3 Reading, writing and managing files

| Function | What it does | Used for |
| --- | --- | --- |
| `Fopen(name, mode)` | Opens a file. Mode 0 = read. Returns a **handle** (small number) or a negative error. | Opening the source of a copy and the file shown by the viewer. |
| `Fcreate(name, attr)` | Creates (or empties) a file for writing and returns a handle. | The destination of a copy. |
| `Fread(handle, count, buffer)` | Reads up to `count` bytes. Returns the number read, 0 at the end of file, or a negative error. | Copy loop and viewer loading. |
| `Fwrite(handle, count, buffer)` | Writes bytes and returns how many were written. Fewer than requested means the disk is full. | Copy loop. |
| `Fclose(handle)` | Closes a file. | Always after use. |
| `Fseek(offset, handle, mode)` | Moves the file position. Mode 0 = from start, 2 = from end. Returns the new position. | Seeking to the end and back to find the **file size** before loading it into the viewer. |
| `Fdelete(name)` | Deletes a file. | Delete operation; also removes a partly copied file. |
| `Frename(0, oldname, newname)` | Renames a file or folder. On the **same drive** it can also move it to another folder. The first argument must be 0. | Rename, and fast move on one drive. |
| `Fattrib(name, wflag, attr)` | `wflag = 0` reads the attributes, `wflag = 1` sets them. | Checking whether a path exists or is a folder (read), and clearing the **read-only** flag before deleting or overwriting (set). |
| `Fdatime(&dostime, handle, wflag)` | Reads (`wflag = 0`) or writes (`wflag = 1`) the file time and date through a **DOSTIME** structure. | Giving a copied file the same time and date as the original. |

**Attribute bits:** `0x01` read-only, `0x02` hidden, `0x04` system, `0x08` volume label, `0x10` folder, `0x20` archive.

### 5.4 Running programs

| Function | What it does | Used for |
| --- | --- | --- |
| `Pexec(mode, name, tail, env)` | Loads and runs a program. Mode 0 means load and run, waiting until it ends. `tail` is the **command tail**: the first byte is the length, then the text. `env` is the environment (0 = inherit). Returns the program’s exit code or a negative error. | Return or double-click on `.PRG`, `.APP`, `.TOS`, `.TTP` or `.GTP`. |

Before starting, the program sets the current drive and folder to those of the program, so it behaves as if started from the desktop. Afterwards it restores the old drive and folder.

### 5.5 Console input and output

| Function | What it does | Used for |
| --- | --- | --- |
| `Cconws(string)` | Prints a string to the console. | The “Press any key” message after a text-mode program. |
| `Cnecin()` | Waits for a key and returns it **without echo**. | Waiting for that keypress. |
| `Cconis()` | Returns non-zero if a key is waiting. | Checking for **Esc** during long copy or delete operations. |
| `Crawcin()` | Reads one key immediately, with no special handling. | Reading that key to see whether it was Esc. |

### 5.6 Common GEMDOS error codes

| Code | Meaning |
| --- | --- |
| -1 | general error |
| -2 | drive not ready |
| -13 | disk is write protected |
| -33 | file not found (also: directory search found nothing) |
| -34 | path not found |
| -35 | too many open files |
| -36 | access denied |
| -39 | out of memory |
| -46 | invalid drive |
| -48 | files on different drives (rename cannot move between drives) |
| -49 | no more files (end of a directory search) |

The program also uses its own value `-100` internally for **disk full**.

## 6. Data types from the headers

| Type | Header | What it is | Used in |
| --- | --- | --- | --- |
| `DTA` | `tos.h` | One directory search result (see section 5.2). | `read_dir()` |
| `DOSTIME` | `tos.h` | A structure with `time` and `date` words. | `copy_file()` |
| `MFDB` | `vdi.h` | Describes a block of pixels; a zeroed one means the screen. | `blit_rows()` |

## 7. How the pieces work together

### 7.1 Start-up

1. `appl_init` registers the program.
2. `graf_handle` returns the screen handle and the character cell size.
3. `v_opnvwk` opens a workstation with default settings.
4. `wind_get(0, WF_WORKXYWH)` gives the desktop area. `wind_create` and `wind_open` make one big window without gadgets.
5. `wind_get(WF_WORKXYWH)` for our window gives the real drawing area. Dividing by the cell size gives `cols` and `rows`.
6. The VDI text state is set once: top alignment, replace mode, black text, solid fill.
7. `Dgetdrv`, `Dgetpath` and `Fsfirst/Fsnext` fill both panels.

### 7.2 The event loop

Every pass of the main loop calls `evnt_multi` with keyboard, mouse button, message and timer events. Then:

- Messages are handled (`WM_REDRAW` repaints).
- Key presses change data only: cursor position, marks, current folder.
- A left click also changes data only.
- `graf_mkstate` polls the right button for marking.
- Finally `flush()` works out the smallest amount of drawing needed.

### 7.3 Why `flush()` is fast

The program remembers what is currently on screen (`drawn_top`, `drawn_cur`). Then:

- **Cursor moved, no scroll:** redraw only the old and new cursor rows.
- **Scrolled by 1 to 3 rows:** one `vro_cpyfm` call moves the screen content, then only the new rows are drawn.
- **Anything bigger** (page up/down, new folder): redraw the whole panel.

The scroll copy is only done when the window is **fully visible** (the rectangle list has exactly one entry equal to the work area), because otherwise copying pixels would also copy other windows.

### 7.4 Copy, move and delete

- A folder is first listed completely with `Fsfirst/Fsnext` into a memory array, and **then** processed. This avoids changing a folder while a search through it is still running.
- Folders are handled **recursively**, creating or removing them with `Dcreate` and `Ddelete`.
- A **count pass** walks the folders first, so the status line can show `[37/412]` for all files.
- Files are copied through a buffer with `Fread` and `Fwrite`. The time and date are carried over with `Fdatime`.
- While copying, `Cconis` and `Crawcin` check whether Esc was pressed so a long operation can be stopped.

### 7.5 Running a program

1. Build the command tail (length byte plus text).
2. Set the current drive and folder to the program’s folder.
3. For text programs, hide the mouse and call `v_enter_cur`.
4. `Pexec` runs the program and waits.
5. Restore the drive and folder, reset the VDI text state, show the mouse.
6. Re-read both panels and redraw the screen, because the program may have changed files.

## 8. Quick reference: where each call lives

| Source area | Calls used |
| --- | --- |
| `main()` | `appl_init`, `graf_handle`, `v_opnvwk`, `wind_get`, `wind_create`, `wind_open`, `graf_mouse`, `vst_alignment`, `vswr_mode`, `vst_color`, `vst_effects`, `vsf_interior`, `vsf_color`, `vsl_type`, `vsl_color`, `Dgetdrv`, `Dgetpath`, `wind_close`, `wind_delete`, `v_clsvwk`, `appl_exit`, `form_alert` |
| `refresh_rect()` | `wind_update`, `graf_mouse`, `wind_get`, `vs_clip` |
| `cell_text()` | `vst_effects`, `vr_recfl`, `vswr_mode`, `vst_color`, `v_gtext` |
| `draw_panel()`, `draw_dialog()` | `v_pline`, `vsl_color`, `vsl_type`, `vsf_color`, `vsf_interior`, `vr_recfl` |
| `blit_rows()` | `wind_update`, `graf_mouse`, `wind_get`, `vs_clip`, `vro_cpyfm` |
| `get_event()` | `evnt_multi` |
| `wait_release()`, `poll_right()` | `graf_mkstate`, `evnt_timer` |
| `do_message()` | `wind_set` |
| `read_dir()` | `Fgetdta`, `Fsetdta`, `Fsfirst`, `Fsnext` |
| `attr_of()`, `copy_file()`, `delete_tree()` | `Fattrib`, `Fopen`, `Fcreate`, `Fread`, `Fwrite`, `Fclose`, `Fdelete`, `Fdatime` |
| `view_file()` | `Fopen`, `Fseek`, `Fread`, `Fclose` |
| `pick_drive()`, `next_drive()` | `Drvmap` |
| `cmd_mkdir()`, `ensure_dir()`, `copy_tree()` | `Dcreate` |
| `delete_tree()` | `Ddelete` |
| `move_item()` | `Frename` |
| `run_program()` | `Dgetdrv`, `Dsetdrv`, `Dgetpath`, `Dsetpath`, `v_enter_cur`, `v_exit_cur`, `Cconws`, `Cnecin`, `Pexec`, `graf_mouse` |
| `abort_pressed()` | `Cconis`, `Crawcin` |

## 9. Further reading

If you want to go deeper, search for these topics:

- *Atari ST GEM programming* (AES and VDI reference)
- *GEMDOS reference* (the full list of `F…`, `D…`, `P…` and `C…` calls)
- The Pure C documentation for the header files `aes.h`, `vdi.h` and `tos.h`
- The EmuTOS source code, which is an open, readable implementation of the same AES, VDI and GEMDOS
