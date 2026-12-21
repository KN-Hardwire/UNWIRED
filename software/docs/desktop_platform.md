# Desktop Platform

This document records the implementation decisions of the desktop platform. It
does not restate the contracts; those live in [PAL Contracts](pal_contracts.md).
Where a contract leaves a choice to the implementation, the choice taken here is
documented below together with its reason.

The desktop platform runs the simulator on a host machine. Its PAL
implementations live in `src/platforms/desktop/`, one translation unit per
service, named after the service it implements. SDL is used only by services
that need host windowing, input, timing or file system operations that standard
C cannot express; the matrix and display need none of them.

## Display

`desktop_display.c` implements `PalDisplay` by drawing into a framebuffer held
in the platform-owned `DesktopDisplay` context. The contract allows a backend
to use a framebuffer internally, so App and UI still allocate none.
Presentation is left to the entry point: after `app_render()` returns it reads
the buffer through `desktop_display_pixels()` and composites it with the virtual
panel. The service itself does not call SDL, so its tests need neither a window
nor a video driver.

### Dimensions and Pixel Format

| Value | Choice |
| --- | --- |
| `DESKTOP_DISPLAY_WIDTH` | 320 logical pixels |
| `DESKTOP_DISPLAY_HEIGHT` | 240 logical pixels |
| Framebuffer | Row-major `PalColor`, stride `DESKTOP_DISPLAY_WIDTH` |

The hardware panel has not been chosen yet, so 320×240 is a placeholder. It is
a common landscape resolution for small SPI TFT controllers. When the
hardware panel is chosen, only these two constants change. The values are
fixed so the framebuffer is sized at compile time without heap allocation.
Window scaling never changes them.

Pixels are stored as numeric RGB565 values in host byte order, the layout of
`SDL_PIXELFORMAT_RGB565`, so the entry point can upload the buffer to a texture
without converting it. `desktop_display_init()` clears it to black. The contract
leaves initial contents unspecified, and a known value keeps tests and the
first simulator frame deterministic.

### Lines

The contract requires Bresenham rasterization but leaves the tie rule open.
For a line spanning `major` steps along its longer axis and `minor` along the
other, step `i` moves one pixel along the major axis and
`round(i * minor / major)` along the minor one, with halves rounded away from
the start point. This matches incremental Bresenham with that tie rule. When
`|dx| == |dy|`, x is the major axis.

The offset is computed in closed form rather than by carrying an error term
from the start point, so drawing begins at the first step whose major
coordinate is on screen. The loop therefore runs at most `width` or `height`
times, even for lines spanning the whole `int32_t` range. Visible pixels are
the same as for the unclipped line. Steps whose minor coordinate is off screen
are skipped individually. Endpoint differences are taken in `int64_t` and the
offset product in `uint64_t`, which are exact for every `int32_t` endpoint.

Because of the tie rule, swapping a line's endpoints can move pixels at exact
ties. The contract does not require symmetric lines, and UI draws each line in
one direction.

### Text

Validation covers the whole descriptor and the whole run before any pixel
changes. Cells entirely left of the display are skipped arithmetically and the
loop stops at the right edge, so drawing work is bounded by the visible cells.
Checking that every byte is in range is still proportional to `length`. The
glyph table size is computed in `uint64_t`, because 95 glyphs of the largest
cell need more than `UINT32_MAX` bytes.

### Validation Order

Every callback checks, in order:

1. Null context: `PAL_INVALID_ARGUMENT`.
2. Context not initialised: `PAL_INVALID_STATE`.
3. Arguments, as listed below. `fill_rect` and `draw_line` take no argument
   that can be invalid.

`draw_text` then checks the font descriptor, then whether the run is empty
(`PAL_OK`), then the text pointer, then every byte. `write_pixels` then accepts
any zero-area rectangle, then checks the pixel pointer, the stride and the
required pixel count. Clipping happens only after validation succeeds, so a
rejected call never changes a pixel.

### Failure Effect

Drawing into memory cannot fail after validation, so this backend never
returns `PAL_IO_ERROR`. UI's redraw-after-failure path cannot be reached through
the desktop display and must be exercised by a substituted PAL implementation
in tests.

### Tests

`tests/pal_display_desktop_test.c` holds the contract tests. It compiles
`desktop_display.c` directly, without the entry point or SDL, and runs through
CTest as `pal-display-desktop`. Every check compares the whole framebuffer with
an expected frame, so a call that changes a pixel outside its coverage fails.
Lines are checked against a reference that walks every step with Bresenham's
incremental error term. Clipped lines are checked against that reference for
the unclipped line.

## Input

`desktop_input.c` implements `PalInput` on SDL keyboard, wheel and mouse
events. It owns the host's event handling: `desktop_input_pump()` drains SDL's
event queue, translates each event into the PAL queue and records quit
requests. The entry point calls it once per loop iteration before
`app_update()`, and ends the loop when `desktop_input_quit_requested()` is true.
`desktop_input_handle_event()` translates a single event, which lets the tests
feed events without a window.

### Control Map

The device's physical controls are not final, so the map follows the controls
the shared UI needs: one encoder, select, back, a touch surface and the five
programmable controls.

| Control | Identifier | Event | Desktop source |
| --- | --- | --- | --- |
| Encoder | `DESKTOP_CONTROL_ENCODER` (0) | Rotated | Mouse wheel; Down/Right `+1`, Up/Left `-1` |
| Select | `DESKTOP_CONTROL_SELECT` (1) | Button | Enter, keypad Enter, Space |
| Back | `DESKTOP_CONTROL_BACK` (2) | Button | Escape, Backspace |
| Touch | `DESKTOP_CONTROL_TOUCH` (3) | Touch | Primary mouse button |
| Programmable 1–5 | `DESKTOP_CONTROL_PROGRAMMABLE_FIRST` (4) + 0–4 | Value | Keys 1–5 raise, Shift + 1–5 lower |

Keys are matched by scancode, so the bindings stay in the same physical place
on any keyboard layout. A key bound to more than one control is not supported.

### Encoder

Each whole wheel tick, as SDL accumulates it in `integer_y`, is one detent.
Scrolling toward the user turns clockwise, the same direction as Down, so the
wheel and arrow keys move a list selection the same way. Flipped ("natural")
scrolling is normalized first. Arrow keys report a detent per press and per
auto-repeat, as a quickly turned knob would. Neither source keeps a partial
step, so the reset baseline needs no state.

### Programmable Values

Values start at 0 and move by `DESKTOP_INPUT_VALUE_STEP` (4096) per press,
clamped to 0–65535. A press that cannot change the value reports nothing. Init
queues one value event per control as their first sampling.

### Buttons

Auto-repeat is ignored because UI owns repeats. A release without a tracked
press, such as a key held down while the window gained focus, is ignored.

### Touch

Window coordinates are converted with `SDL_RenderCoordinatesFromWindow()` on
the renderer given to `desktop_input_init()`. With logical presentation on that
renderer, window scaling and letterboxing are handled there. A null renderer
means one window pixel is one display pixel. Positions are floored to whole
pixels. Motion that stays within one pixel is dropped.

Mouse capture during a gesture relies on SDL's automatic capture while a
button is held (`SDL_HINT_MOUSE_AUTO_CAPTURE`, on by default). If the mouse
leaves the window while the window is not captured, the gesture is cancelled.
Losing focus also cancels. A press outside the display suppresses touch until
release, so dragging onto the display does not start a gesture. When focus
returns with the primary button up, a release missed while unfocused no longer
suppresses touch.

### Queue and Reset

| Value | Choice |
| --- | --- |
| `DESKTOP_INPUT_QUEUE_CAPACITY` | 64 events |

Events are pushed as SDL delivers them, so at 64 the queue overflows only if
App stops polling for many frames. Consecutive touch moves, and consecutive
values of one control, replace the newest queued event. Only the newest event
is considered, so nothing is coalesced across another event. Rotations are not
coalesced because the contract permits it only for absolute values and moves.

An event that does not fit starts the reset sequence from the contract. The
queue is discarded, then come the marker, one value event per programmable
control, release gating for held buttons and touch suppression. The queue
always has room for the marker and the values. The backend never returns
`PAL_IO_ERROR`, so the I/O recovery path must be exercised by a substituted PAL
implementation in tests.

### Validation Order

`poll` checks, in order:

1. Null context or null event: `PAL_INVALID_ARGUMENT`.
2. Context not initialised: `PAL_INVALID_STATE`.
3. Empty queue: `PAL_NO_EVENT`, event not written.

### Known Simplifications

When the window loses focus, SDL releases every held key before it reports the
focus loss, and these releases look like real ones. They are reported as
ordinary button releases, so a button held while switching windows reports a
release the user did not make.

### Tests

`tests/pal_input_desktop_test.c` holds the contract tests. It compiles
`desktop_input.c` directly, without the entry point, links SDL and runs through
CTest as `pal-input-desktop`. Events are built by hand and passed to
`desktop_input_handle_event()`, so no window or video driver is needed. Window
scaling is checked with a software renderer on an off-screen surface. Pumping
and quit are checked by pushing events through SDL's event subsystem.

## Matrix

`desktop_matrix.c` implements `PalMatrix` as an in-memory simulated matrix. It
switches no signals: it validates a requested connection set and stores the
committed one, so the shared application can exercise routing and so the
simulator can later visualise it. Physical crosspoint addressing belongs to the
firmware backend.

### Capacity

| Value | Source |
| --- | --- |
| `DESKTOP_MATRIX_PORT_COUNT` | `CORE_MAX_PORTS` |
| `DESKTOP_MATRIX_MAX_CONNECTIONS` | `CORE_MAX_CONNECTIONS` |

PAL treats matrix capacity as an implementation capability, so these constants
belong to the platform rather than to `src/pal/matrix.h`. The simulator models
no hardware limits of its own, so it derives both values from
`src/core/core_limits.h` instead of duplicating the literals; the platform is the
layer allowed to read Core capacities, as described in
[Application Lifecycle](app_lifecycle.md). Deriving them also keeps the
simulator from rejecting a set that Core is able to express at all.

The values are reached through the platform's own names, never by using
`CORE_MAX_*` inside the implementation. When hardware capacity stops matching
Core's storage limits, only these two definitions change. The firmware backend
will declare its own capacity from the crosspoint topology.

### Port Map

The simulated port map is flat: valid port numbers are
`[0, DESKTOP_MATRIX_PORT_COUNT)`. Any other number is unmappable and rejected
with `PAL_INVALID_ARGUMENT`.

### Completion and Failure Effect

Completion is established by the in-memory state itself, never by electrical
readback. Validation always finishes before the commit step, so every failure
reports `PAL_MATRIX_STATE_UNCHANGED`. This backend never reports
`PAL_MATRIX_STATE_UNKNOWN`, which means App's recovery path cannot be reached
through the desktop matrix and must be exercised by a substituted PAL
implementation in tests.

### Implementation Choices Left Open by the Contract

| Case | Decision | Reason |
| --- | --- | --- |
| `(a, b)` and `(b, a)` in one set | Duplicate, `PAL_INVALID_ARGUMENT` | A crosspoint closure is bidirectional, so both records name the same route |
| `source == destination` | `PAL_INVALID_ARGUMENT` | A port has no crosspoint to itself, so the endpoint pair is unmappable |
| A port used by several connections | Accepted | A crosspoint supports fan-out; see the known simplification below |

Rejecting the reversed pair cannot reject a request App is able to make.
[Core Model](core_model.md) defines a connection as an output source and an
input destination, and a port holds one configured direction, so `(a, b)` and
`(b, a)` can never both pass Core validation. The rule therefore guards against
a malformed request, not against legitimate routing.

`desktop_matrix_is_connected()` matches that same unordered pair, so it reports
a committed route in either argument order. It describes the simulated closure,
not the domain's direction; Core and UI remain the source of truth for which
endpoint is the source.

### Validation Order

1. Null context: `PAL_INVALID_ARGUMENT`.
2. Context not initialised: `PAL_INVALID_STATE`.
3. `count == 0`: success, and a null array is permitted.
4. Null array with `count > 0`: `PAL_INVALID_ARGUMENT`.
5. `count` above capacity: `PAL_UNSUPPORTED`.
6. Each record unmappable or self-connected: `PAL_INVALID_ARGUMENT`.
7. Duplicate pairs: `PAL_INVALID_ARGUMENT`.

Capacity is checked before the per-record scan, ahead of the order the contract
suggests for an otherwise valid set. A consequence is that an oversized set
containing an invalid record reports `PAL_UNSUPPORTED` rather than
`PAL_INVALID_ARGUMENT`.

This ordering is defensive, not a contract requirement. The contract already
obliges the caller to pass a valid array for a nonempty set, so a `count` that
overstates the array is a caller defect. Checking capacity first means such a
defect is rejected instead of walking the array according to an unchecked
length. The same check makes the later `count * sizeof(PalMatrixConnection)`
calculation provably free of overflow, because `count` is bounded by capacity
by then.

### Known Simplifications

The hardware review in `hardware/connection_matrix/verification_report.md`
records a topology rule for the physical matrix: two driven AUX lines must never
reach one Y pad. The simulated matrix does not model it, so a set that connects
two sources to one destination is accepted here and would be rejected by
hardware. Encoding that rule is firmware backend work, and a shared rule would
need a home outside `src/pal/`, which holds contracts only.

### Tests

`tests/pal_matrix_desktop_test.c` holds the contract tests. It compiles
`desktop_matrix.c` directly, without the entry point or SDL, and runs through
CTest as `pal-matrix-desktop`.

## Storage

`desktop_storage.c` implements `PalStorage` as one file per object in a root
directory on the host. Reads use standard C file I/O. SDL is used only for the
three operations ISO C has no portable form of: creating directories, syncing a
file to its device and replacing an existing file in one step. The platform
entry point chooses the directory and calls `desktop_storage_init()` with it,
then keeps the table from `desktop_storage_interface()` alive for as long as
App holds `Pal`.

### Root Directory

`desktop_storage_init()` copies the root path into the context; it is borrowed
only for the call. It creates the directory with `SDL_CreateDirectory()`,
including any missing parents, so a first run on a clean host needs no setup.
An existing directory is used as it is. The entry point still chooses the
location.

| Root | Result |
| --- | --- |
| Null context or null/empty root | `PAL_INVALID_ARGUMENT` |
| Longer than `DESKTOP_STORAGE_ROOT_CAPACITY - 1` bytes | `PAL_UNSUPPORTED` |
| Cannot be created, or names something other than a directory | `PAL_IO_ERROR` |

The length is checked before anything is created, so a rejected root leaves the
file system untouched.

On failure the context stays uninitialised, so the table reports
`PAL_INVALID_STATE` instead of using a partial path.

### File Layout

An object named `key` is stored at `<root>/key.bin`. The contract's key
alphabet (`A-Z`, `a-z`, `0-9`, `_`, `-`) contains no separators or dots, so a
key cannot leave the root directory and needs no escaping. A root that already
ends in `/` does not get a second separator. `\` is not treated as a trailing
separator because it is an ordinary file name character on POSIX hosts.

The file holds the object's bytes exactly as written, with no header, so
objects can be inspected with ordinary tools. While a write is in progress the
new bytes live in `<root>/key.tmp`. Keys cannot contain `.`, so a staging file
never collides with another key's object.

### Limits

| Value | Choice |
| --- | --- |
| `DESKTOP_STORAGE_ROOT_CAPACITY` | 512 bytes, including the terminator |
| `DESKTOP_STORAGE_MAX_KEY_LENGTH` | 64 characters, excluding the terminator |
| Object size | Contract maximum, `UINT32_MAX` bytes |

Both capacities are fixed so the context and every path are built without heap
allocation. 64 characters is ample for keys App chooses while keeping paths
well within host limits. Keys are not derived from Core names, so the value is
not tied to `CORE_NAME_CAPACITY`. A longer key made only of
valid characters is a valid request beyond an implementation limit and returns
`PAL_UNSUPPORTED`. The whole key is checked for invalid characters first, so a
key that is both too long and malformed returns `PAL_INVALID_ARGUMENT`.

The backend adds no object size limit of its own. A file larger than
`UINT32_MAX` bytes, which only another program could have produced, is read as
`PAL_UNSUPPORTED` with size zero.

### Read

Up to `capacity` bytes are read into the caller's buffer. If the file is
longer, the rest is counted by reading it in fixed chunks rather than with
`ftell()`, whose `long` result is 32 bits wide on some hosts. The total is then
reported with `PAL_BUFFER_TOO_SMALL`. A size query with null data and zero
capacity follows the same path.

A missing file is told apart from other open failures by `errno == ENOENT`.
ISO C does not require `fopen()` to set `errno`, but POSIX and the Windows C
runtime both do; any other failure is `PAL_IO_ERROR`.

### Write

Writes replace the object atomically, which is stronger than the contract
requires:

1. The complete object is written to `<root>/key.tmp`.
2. `SDL_FlushIO()` syncs it to the device (`fdatasync()` on POSIX,
   `FlushFileBuffers()` on Windows), so the rename below can never expose a file
   whose data has not reached the disk.
3. `SDL_RenamePath()` moves it over `<root>/key.bin`. It uses `rename()` on
   POSIX and `MoveFileExW()` with `MOVEFILE_REPLACE_EXISTING` on Windows, both
   of which replace an existing file in one step. Standard C `rename()` is not
   used because replacing an existing file with it is implementation-defined.

A reader therefore sees either the previous object or the complete new one. On
any failure the call returns `PAL_IO_ERROR`, removes the staging file and leaves
the previous object, or its absence, unchanged.

Power-loss durability is still not promised. The root directory is not synced
after the rename, so on POSIX hosts a crash shortly after a successful write can
bring back the previous object; it cannot produce a partial one. A staging file
left by a crash is overwritten by the next write of that key.

### Validation Order

Both callbacks check, in order:

1. `size` is non-null (read only); after this it is set to zero.
2. Null context: `PAL_INVALID_ARGUMENT`.
3. Context not initialised: `PAL_INVALID_STATE`.
4. Null data with nonzero capacity or size: `PAL_INVALID_ARGUMENT`.
5. Null, empty or malformed key: `PAL_INVALID_ARGUMENT`.
6. Key longer than the limit: `PAL_UNSUPPORTED`.

All argument validation finishes before any file is opened, so a rejected
write never touches the file system.

### Known Simplifications

Keys are case-sensitive in the contract, but the default filesystems on Windows
and macOS are not, so `Preset` and `preset` name the same file there. Windows
also reserves device names such as `CON` and `NUL` even with an extension. The
backend does not encode keys around either: App chooses the keys, and the
simulator is not expected to need such pairs.

Calls are serialized on the application thread, so the backend takes no file
locks. Running two simulator instances on the same root is unsupported.

### Tests

`tests/pal_storage_desktop_test.c` holds the contract tests. It compiles
`desktop_storage.c` directly, without the entry point, links SDL and runs
through CTest as `pal-storage-desktop`. CTest passes a root directory under the
build tree as its only argument, and init creates it. The tests use SDL to
inspect the file system and to block a write by placing a directory where its
staging file would go, which exercises the failure path of an atomic write.
They never read a key before writing it in the same run, never write the keys
they expect to be missing, and remove directories a check depends on first, so
files left by earlier runs do not change the results.
