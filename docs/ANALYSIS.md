# Code analysis

Defects, simplifications and improvements found in the Mac player (`macsrc/`), the encoder (`src/`) and the streaming prototype (`src/streaming/`, `flimstreamer`, `flimplayer`).

**Snapshot:** 2026-12-24, branch `seek-prototype`, commit `5d2f0d2` plus the uncommitted seek work (#80). Line numbers drift: search for the function name. Nothing listed here was fixed at that date. When you fix an item, delete it from this file.

**Evidence.** Each defect has one of these marks:

- **[run]**: reproduced by running the code on macOS arm64.
- **[read]**: found by reading only. Confirm it before fixing.
- **[check]**: depends on something not verified (a resource, a Mac model, the 68K compiler's behaviour).

No Mac code was run: every `macsrc/` item is [read] or [check].

IDs (`M1`, `E1`, `S1`...) are only for reference in this file.

## Before you start

- [ENCODER.md](ENCODER.md), [PLAYBACK.md](PLAYBACK.md), [FORMAT.md](FORMAT.md) and [GLOSSARY.md](GLOSSARY.md) are good and mostly current. [STREAMING.md](STREAMING.md) is an early design and disagrees with the code (S14).
- **Video data is absolute values, not xor**, except for the invert codec. A lost frame leaves old pixels; it does not scramble the ones written later.
- **The encoder simulates the Mac's screen.** Any difference between what it believes and what the player draws stays on screen until those pixels next change. This is why small decoder bugs matter (M1).
- On the Mac, black is 1. A flim without a starting image starts from an all-black screen (0xFF).
- THINK C: `int` is 16 bits, `long` and `Size` are 32. Many Mac defects below come from this.
- Mac code that runs at interrupt time (VBL tasks, sound callbacks) can't allocate memory, show a dialog or quit.
- **Clean before you build a release** (E1).

## What to do first

| Order | Item | Why |
|---|---|---|
| 1 | E1 build flags | A `flimmaker` 6 to 7 times slower, from following AGENTS.md. Small Makefile fix. |
| 2 | M1 invert misses the last line | Wrong pixels on every full-width Mac. One-line fix. |
| 3 | M2 Play All stops after one flim | Visible feature broken. |
| 4 | E2 start screen in the seek code | Fix before #80 is merged. |
| 5 | M3, M4, M5 | Wrong file modified, address 0 accessed, memory reservation wrong. |
| 6 | E3, E4, E5 | Crashes and corrupt files on valid or slightly unusual input. |
| 7 | S1 to S5 | Needed before the streaming protocol is implemented on a Mac: they change what the client must do. |

---

# 1. Mac player (`macsrc/`)

## Defects

### High

**M1. The invert codec misses the last line on full-width screens [read].** `Codec.c:267`, `Invert_same_ref`: `y = source_height; while (--y)` runs `source_height - 1` times. `Invert_all_ref` (`Codec.c:283`) correctly starts from `source_height + 1`. The `_same` version is the one used when the flim is as wide as the screen, so on every compact Mac. The encoder believes the last line was inverted, so it stays wrong until rewritten. Fix: start from `source_height + 1`. Invert is rare (never chosen in 10 s of `samples/Sweet_Dreams.mp4` with `se30`, `se` or `plus`), so test with a flim made with `--codec invert --codec z32` from a flashing video.

**M2. "Play All" uses the iteration result the wrong way round [read].** `User Interface.c:773`, `UserInterfaceIterateAll`: it returns when the callback's result is non-zero, but `kIterateStop` is 0 and `kIterateNext` is 3 (`:626`). So playback with no selection stops after the first flim, and Escape goes to the next one. `UserInterfaceIterateSelection`, just above, handles the values properly. Fix: merge both into one function with a "selected only" flag.

**M3. Autoplay installs into the wrong file name [read].** `Library.c:1002`, `LibraryAutostartSelectedFlims` passes `lef->name`, the display name (no `.flim`, `_` and `-` replaced by spaces), where the file name `lef->fName` is needed. `SelfInstallPlayer` then creates a new file instead of changing the flim. The result is ignored too.

**M4. NULL test on the wrong thing [read].** `Util.c:426`, `UtilGetFileTypeCreator`: `if (*creator)` should be `if (creator)`. `IsFlimTypeCorrect` passes NULL, so this reads address 0, and may write there.

**M5. Screen size is read before it is known [read].** `GetScreenSaveSize()` (`Util.c:367`) uses `sGrafPtr`, which `InitUtilities()` sets. `MacFlim Player.c:193` and `Mini Player.c:33` call it before `InitUtilities()` (`:205`, `:44`). The memory reserved for saving the screen is then computed from low memory garbage. `XCMD.c:208` has the right order.

**M6. False "corrupted" result for some file sizes [read].** `Checksum.c`, `ChecksumFlimPerformDialog`: when the file size minus 1024 is a multiple of 20000, the last `FSRead` returns 0 bytes with `eofErr`, and `ChecksumFletcher16x` is called with a count of 0, which the assembly takes as 65536 words. Fix: return early when `count == 0`.

**M7. Directory IDs cut to 16 bits [read].** HFS directory IDs are `long`. They are `short` in `struct LibraryEntryFlim` (`Library.c:27`) and `SelfInstallPlayer` (`Self Player.c:107`). Flims in directories with an ID above 32767, common on large or old disks, are not found. The library structure is saved in the 'FLIM' resource: changing it needs a version bump and a migration.

### Medium

**M8. 16-bit overflows on large or long flims [read].**

- `Codec.c:309`, `CopyLines_same_ref`: `len` and `offset` are signed. From byte 32768 of the screen (640x480 is 38400 bytes), it writes before the screen. `CopyLines_all_ref` uses unsigned.
- `Flim.c:136` and `:251`: the TOC is read as signed `short`. A frame over 32767 bytes gets a negative size. It needs a large screen and long grouped frames. See also E4: the encoder has its own limit at 65535.
- `Flim.c:256` and `:83`: in network mode, `int l = frameCount` and `short blockCount` overflow after 32767 frames, about 9 minutes at 60 frames per second.

**M9. The flim header is barely checked [read].** `Flim.c:190`: only a read of 0 bytes is an error. A negative `streamCount`, or one below 3, is accepted (`:208` checks only the maximum), and an info stream larger than the structure overflows it. A damaged file can crash the Mac.

**M10. Failed offset table is ignored [read].** `Screen.c:493` ignores the result of `CreateOffsetTable`. With a NULL table, the "all" codecs (flim narrower than the screen) write to random addresses. It should refuse to play. The table is also filled twice.

**M11. `Self Player.c` leaves things in a bad state [read].** `:158` restores the working directory with the flim's `dirID` instead of `saveDirID`. `:37` doesn't check that the 'COPY' resource exists. On an early return the source resource file stays open.

**M12. HyperCard XCMD options [read].** `XCMD.c:181` stores the `sound` option in `loop`: it has no effect on sound and changes looping. The option globals (`error`, `loop`, `mouse`, `x`, `y`) are not reset between calls, so an option can leak into the next call. `mouse` is parsed and never used. The preferences handle is never released.

**M13. Interrupt-time code that can show a dialog or quit [read].** `Screen.c:512` calls `ExitToShell` on an unknown codec, and `Playback Sound.c:45` and `:51` use `assert`, which opens a dialog. Both can run at interrupt time. Set an error flag and let the main loop stop playback.

**M14. Silence buffer is 12 ticks [read].** `Playback Sound.c:124`. A muted or silent frame longer than 12 ticks plays whatever follows the buffer. Clamp or loop.

**M15. Library window [read].**

- `case inGrow` (`User Interface.c:1232`) has no `break` and falls into `inGoAway`, so releasing a resize calls the close box code. It also resizes `FrontWindow()`, not the clicked window.
- "Previous" does `i -= 2` (`:752`) without skipping unselected flims. With a selection that has gaps, it goes back to an unselected index, then forward again to the same flim.
- `NoteAlert(kALRTConfirmAutoplayID)` (`:863`): the result is ignored, so if the alert has a Cancel button, it doesn't cancel [check].
- `UtilRealloc` (`Library.c:178`) leaks the old block.
- `LibraryRemoveFlim` unloads an entry with an index that may no longer be valid.
- A flim whose checksum fails is still added by "find all".
- A file information error ends the whole app (`CheckErr`).
- `contentHeight` is a `short` and overflows at about 790 flims.

### Low

- `Playback VBL Sound.c` writes to Plus hardware addresses when `MachineIsPlusOrEarlier()`. This is also true for minimal machines, which include the Mac XL [check]. In practice the preferences choose plain VBL there, except in Mini MacFlim.
- `MacFlim Player.c:232` gives an ALRT id to a function that opens a DLOG. Check that a DLOG with the same id exists [check].
- `Screen.c:243` and `:252`: `ScreenPrint` moves by 64 times too much at a new line, and writes outside the screen. Debug only.
- The event loop uses `GetNextEvent` without `SystemTask`, so desk accessories get no time.
- `ChecksumFlim...` doesn't check that its 20000-byte buffer was allocated.
- The Fletcher sum may give 0xFFFF where the encoder writes 0 (equal modulo 65535) [check].
- `Preferences.c`: an upgrade from an older version sets only 3 fields.
- `Util.c`: `StrCatPP` copies one byte too many, `DebugStrLong` prints the wrong string.
- `Mouse.c` (XCMD): the cursor is written with longs and spills over the right edge of the screen.
- `Playback Sync.c` disposes of the flim twice (development only).

## Simplifications

- **One `FileOpen` helper.** The same `PBHOpen`/`PBOpen` block is copied about 6 times (`Flim.c`, `Checksum.c` twice, `User Interface.c` twice, `MacFlim Player.c`). The "FLIM\n" check is written 3 times.
- **One iteration function** instead of `UserInterfaceIterateSelection` and `UserInterfaceIterateAll` (fixes M2, and is the place to fix "previous").
- **One invert and one lines implementation**, taking the row width, instead of `_same`/`_all` pairs that drift apart (M1, M8). Speed matters less for these than for z32.
- Unused, according to grep (confirm with a build): `FlimGetMaxBlockSize` (`Flim.h:84`) and `BlockKill` (`Playback.h:86`) are declared but never defined. `FileFilter` (`MacFlim Player.c:108`), `LibraryOffscreenDispos` (`Library.c:167`) and `gOffsets` (`Screen.c:430`) are never used.
- The dead `if (FALSE)` MFS branches in `Checksum.c`.
- Two copies of `TestKey`, two nearly identical VBL paths.
- The header comment of `Flim.h` describes an old format.

## Improvements

- Replace the byte loop `my_memcpy` used for the starting image with `BlockMove`.
- Write an assembly version of invert and lines only if measured to be useful.
- Validate a flim once when opening it (header, component sizes, TOC sum equal to the movie size, frame sizes), so that the interrupt code can trust it.
- The decoders have no automatic test. `Codec.c`'s `_ref` functions are plain C: compiling them on the PC with 16-bit types and comparing them with `src/decoder.cpp` on random frames would have caught M1 and M8.

---

# 2. Encoder (`src/`)

## Defects

### High

**E1. The optimised build is easily lost [run].** Only the `release` target sets `-O3`, and all targets share the same `.o` files. `make unit_tests && ./unit_tests` (what AGENTS.md asks for) followed by `make` reuses the unoptimised objects:

| 10 s of `samples/Sweet_Dreams.mp4` | after `unit_tests` | clean `-O3` |
|---|---|---|
| `--profile se30` | 18.4 s CPU | 2.9 s CPU |
| `--profile plus` | 17.7 s CPU | 2.5 s CPU |

`make tools` never uses `-O3` for the objects it compiles itself. Fix: put `-O3` in the default flags and give `debug` and `coverage` their own object directories.

**The two builds also write different flims [run]** (1,524,104 and 1,525,556 bytes): on arm64, GCC merges multiplications and additions when optimising, which changes the rounding in the ditherer. With `-ffp-contract=off`, the `-O0` and `-O3` flims are identical. That flag is worth adding: it makes reference files usable whatever the optimisation, and may allow one reference for several platforms (not tested on x86; `pow` can still differ). Its cost in speed was not measured.

**E2. Seek code starts from white instead of black [run].** `seek.cpp:172`, `start_screen()` creates a `replay_screen` filled with 0, which is white, although its own comment says black. For flims without a starting image, seek points and `--screen` are wrong. `--screen 0` on a flim made with `--initial-frame false` gives a white image. `--check-seek` can't see it: it uses the same function on both sides. Fix: fill with 0xFF, and test against `decoder.cpp`.

### Medium

**E3. Crashes on bad or unusual input [run].**

- `--error-algorithm foo`: segmentation fault. `get_error_diffusion_by_name` returns nullptr and is dereferenced (`ditherer.hpp:51`, `flimencoder.cpp:154`).
- A video above 60 frames per second (tested at 120): `assert(ticks > 0)` in `pass_encoder.cpp:50`. Two images can fall on the same tick: skip the first.
- `--fps-ratio 0`: same assert. `--fps 0` and `--byterate 0` are not checked either [read].

**E4. Frames above 65535 bytes give a corrupt flim, with exit code 0 [run].** The TOC entry (`flim.cpp:213`), the sound size and the video size (`frame.hpp:47`, `:54`) are 16 bits and never checked. Reproduced with a 640x480 noise video at 0.5 frames per second: the TOC no longer matches the frames. The case is extreme, but the player breaks earlier, at 32767 (M8). Fix: refuse in `write2`, or split long frames. The lines codec has the same limit on its byte offset, for screens above 64 KB [read].

**E5. Black isn't black, and white isn't white [run].** `grayscale::set_luma` (`grayscale.hpp:70`) divides luma by 255, but videos normally store black as 16 and white as 235 (limited range). Black is read as 6% and white as 92%, and dithering turns that into dots. The gamma of the profiles (1.6) hides most of it in blacks and makes whites worse. Measured on plain black and white videos, in the centre of the screen:

| Profile | White dots in black | Black dots in white |
|---|---|---|
| no gamma (`plus`, `--filters g1`) | 7.9% | 7.9% |
| `128k`, `512k`, `xl`, `plus` | 1.5% | 11% |
| `performer`, `se30`, `perfect` | 0.7 to 1.2% | 12% |
| `portable`, `se` | 0% | 12% |

Fix: use `(v - 16) / 219`, clamped to 0..1, unless the video's `color_range` is full (`AVCOL_RANGE_JPEG`). This makes every flim a little more contrasted, so the profiles, tuned by eye, need another look. Until then, `k6.3w9.2` at the start of `--filters` does the same thing. The `k` filter seems to have been written for this (its comment says "1/16 -> 0"), but its default value is broken (see Filters, below).

**E6. PGM input [run].**

- Images numbered from 1, as the code comment says, give "no input images": the default start is 0.
- `--from 1` alone gives no image either: the default `--to` is the largest double, converted to `size_t` (undefined), and then `from + count` overflows. `--from 1 --to 24` works.
- `--audio` is accepted, documented and ignored.
- `--from` and `--to` are parsed as seconds but used as an image number and a count. `--duration` is ignored [read].
- Only 512x342 with a header of exactly 15 bytes [read].

**E7. Variable frame rate videos [read].** The reader uses `r_frame_rate` and counts images, ignoring timestamps. Phone and screen recordings will drift from the sound. Use the timestamps.

**E8. Sound reading [read].** `ffmpeg_reader.cpp:132`: scaling from minimum and maximum moves silence away from 128 when the sound isn't symmetrical, and divides by zero on constant sound. It is undefined with no data. Resampling takes the nearest sample without a low-pass filter, which adds aliasing (#44 asked about a filter). `swresample` would replace this code.

**E9. mp4 preview sound [read].** `writer.cpp:172`: on `EAGAIN`, the rest of the samples is lost. The sound encoder isn't flushed at the end, so the last sounds are missing.

**E10. No check when writing [read].** `flim.cpp:148` to `:156` never look at the result of `fwrite` or `fclose`. On a full disk, the flim is truncated and `flimmaker` reports success.

**E11. `--pgm` pattern [run].** The README says `--pgm out-%06d.pgm`. The code writes with `std::vformat`, so this makes a single file literally named `out-%06d.pgm`. `{:06}` works for writing, but the deletion of old files still uses the `%` form. Choose one, preferably keeping `%d`.

### Low

- **Budget [run]:** a frame can exceed its byte budget, by at most 8 bytes (0.5%) in 25 frames of 600 with `plus`. `pack()` counts 2 bytes for a z32 header that takes 4. Harmless today.
- **`--codec z16` [read]** is accepted, but the Mac player ignores z16: wrong pictures. Remove it from the options.
- **`lines:count=N` [read]** is in every profile and does nothing. Unknown codec parameters are silently accepted.
- **Filters [read]:** `k` and `w` have a default of 1/16, then divided by 100 (`grayscale.cpp:441`, `:227`). 6.25 was probably intended, so without a number they do almost nothing. `q1` divides by zero.
- **Options [run]:** `--silent True` means false, as does anything except `true`. `--byterate 1000 --profile plus` gives 1500: the profile erases the options before it. Apply the profile first, or refuse.
- **`packzmap::clear` [read]** is wrong for `n` of 0 and 1.
- **GIF [read]:** fixed names in `/tmp`, so two runs collide. The first file is left behind. `convert` gets the file name in quotes through `system()`: a `'` in the name breaks it, or runs a command. The same applies to the URL and cache name in `flimmaker.cpp:157`.
- **Subtitles [read]:** only the first line is drawn (`subtitle_burner.hpp:34`). `reverse` is parsed and unused. An SRT starting with a byte order mark isn't handled.
- **Video formats [read]:** only yuv420p. `swscale` to GRAY8 would accept everything.
- **Seeking in the source [read]:** `AVSEEK_FLAG_ANY` can start on an image that can't be decoded alone.
- **Watermark [read]** wraps at 62 characters whatever the width: assert on narrow flims.

## Simplifications

- **One decoder.** `decoder.cpp` (`apply_delta`: converts the whole bitmap for each frame, asserts on bad data) and `seek.cpp` (`replay_screen`: in place, checks sizes, throws) do the same thing. Keep the second one, after E2, for tests, streaming and seeking.
- **One flim reader.** The TOC and the starting image are parsed in `flimplayer.cpp`, `streaming/flim_source.cpp`, `flimutil.cpp` and `seek.cpp`. A small `flim_reader` (info, starting screen, frame N) would replace all four.
- **One PackBits.** `imgcompress` has one that only the tests use, `seek.cpp` has another.
- **Dead code:** `qhistogram.hpp` is never included. `frame_t` in `reader.hpp`, `packz32`, and the declarations of `test_*` in `common.hpp` are never used. `input_reader::next_sound` is only called by tests: real sound comes from `decode_audio` (`pass_encoder::next_sound` is another function, and used). `bit_ruler` is used only by its test.
- **`compressor.hpp`:** the z32 path computes a split, then discards it. Use `if constexpr`, and remove the `#if 0` blocks.
- Codec names are listed again in `flimutil.cpp`, and the choice of dithering is written twice (`ditherer.hpp` and `process_poster`).

## Improvements

- **Memory [run].** About 7 MB per second of video with `plus` (143 MB for 10 s, 212 MB for 20 s), so roughly 1.7 GB for 4 minutes by extrapolation. Each `frame` keeps its `target` and `result` bitmaps to the end, and `result.frames = pass.frames()` (`encode_images.cpp:78`, `:134`) copies everything. First step: move instead of copying. Then give frames to the writers as they are made and drop the bitmaps.
- **Speed.** An unoptimised profile is dominated by `grayscale::at` and iterators. Profile a clean `-O3` build before changing anything. Likely candidates: the assert in each `at()` (asserts stay on in release), and filters that go through images by columns.
- **Tests.** The 521 unit tests pass. What they lack, given the defects above: complete runs with odd videos (120 fps, limited range, variable rate, very large), a comparison of the encoder's screen with a decoded file, and a `macos-arm64` reference.
- The macOS and x86 CI workflows only run by hand, so `flimmaker` isn't built on macOS for pull requests.

---

# 3. Streaming server (`src/streaming/`, `flimstreamer`, `flimplayer`)

A working prototype on a good base: a session class without threads or sockets, a separate transport, and a protocol suited to the 68000. In simulation, plain packet loss is handled correctly: no wrong pixel after 10% of frames were lost. The problems are in the assumptions about the network.

## Defects

### High

**S1. Flims play too fast [run].** `flim_source` gives one image per *frame* and drops `ticks`. `streaming_session.cpp:43` always sends `ticks = 1`, and the server sends 60 frames per second. An `se30` flim of 600 ticks (10 s) in 250 frames was sent in 5.3 s, and would take 4.2 s if the unoptimised server kept up. Fix: `frame_source` returns the image and its duration, the server waits that long, and the budget is multiplied by it.

**S2. Reordered or duplicated packets corrupt the client's screen for good [run].** `flimplayer.cpp:345` applies frames as they arrive, including late ones and duplicates, and reports them as displayed. The server replays them in order. The two screens differ, and the server doesn't know, so it never repairs them. In simulation, after 4 s of still picture:

| Network | Wrong pixels |
|---|---|
| clean, or 10% lost | 0 |
| 1 frame in 10 arrives after the next one | 23 |
| 1 frame in 10 duplicated, with invert frames | 12,800 to 86,880 |

Fix in the client: **drop any frame whose number isn't greater than the last one displayed**, and don't report it as displayed. Write this rule in the protocol: the Mac client needs it too.

**S3. Reading outside an array from a network value [run].** `flimstreamer.cpp:89` loops up to `hello.num_codecs` (0 to 255) over 8 entries. A HELLO with 255 made a session with 190 codecs, read past the end of the packet structure. `parse_hello` checks neither the version, nor the size, nor the count. Do it there.

**S4. Any packet can stop the server [run].** `wait_for_hello` throws if the first packet isn't a HELLO, and `flimstreamer` exits with code 1. Ignore the packet and keep waiting.

**S5. Feedback isn't checked [run].** Feedback for frame 1,000,000 after 20 frames was accepted, and the server continued from 1,000,001. Refuse a number above the last one sent. Feedback is also accepted from any address, and from an earlier session [read]: add a session number to HELLO_ACK, FRAME and FEEDBACK.

### Medium

**S6. Frames don't fit in a packet [run].** With `se30`, all 250 frames were above 1472 bytes (largest 5482), so IP splits them into up to 4 pieces. Losing one loses the frame, and MacTCP has to reassemble them. STREAMING.md says that frames fit. Either limit the budget to one packet, or cut a frame into parts that can each be applied alone: z32 data can be cut between runs. Splitting also makes losses less visible.

**S7. The handshake can hang [read].** The client sends HELLO once and waits for ever, though its header promises an exception after a timeout. If HELLO or its answer is lost, nothing happens. Repeat HELLO until an answer or the first frame arrives.

**S8. Long gaps in feedback [read].**

- Frames older than the 128 of the history are considered missed, even if displayed: the screens can then differ, as in S2.
- The design says to stop after 2 s without feedback. This isn't implemented: the server sends for ever to a client that left, and `in_flight_` grows without limit.
- Fix: stop sending, or after a long gap send the whole screen again, over several frames.

**S9. Rate control ignores the newest frames [read].** `streaming_session.cpp:66`: with more than 128 new frames, the loop stops at 128 steps counted from the oldest, before reaching those in the history.

**S10. What was agreed isn't what is used [read].** HELLO_ACK gives the flim's byte rate, not the minimum really used. The client's size is ignored: a 512x342 client gets a larger flim without warning. HELLO_ACK is sent before the flim is decoded, so the client waits for a long flim.

### Low

- **S11.** The server serves one client, then exits [read].
- **S12.** `udp_client.cpp:145` uses `iovec` and `recvmsg`, which Windows doesn't have, next to its `_WIN32` code. On Windows, `recvfrom` also reports when the other side closes, and this would throw [read].
- **S13.** Host names aren't supported, only addresses. `sendto` errors are ignored. An unknown packet ends the reading of feedback for this step. `feedbacks_processed` is always 0 [read].
- **S14.** STREAMING.md to correct: xor patches (`:356`, `:362`), the HELLO format (the code uses a fixed 22 bytes, without a profile name), the FEEDBACK format (24 bytes), the threshold before raising the rate (120 in the text and a code comment, 60 in the code), the starting rate (50%, 75% in the code), the packet size (`:260`), and the file names.

## Simplifications

- `hello_packet` and `hello_ack_packet` are identical: one structure, two magic numbers.
- The socket code for each platform is copied in `udp_client.cpp` and `udp_transport.cpp`: one `udp_socket` class. It would also close the socket when the constructor throws.
- `flimstreamer` reads the flim twice, once for its info.

## Improvements

- **Keep the current screen.** `current_client_screen()` replays all the frames in flight for each frame sent. Keep a second bitmap, updated when sending, and recompute it only when feedback reports a loss.
- **Don't decode the whole flim first.** 22 KB per frame, so about 0.8 GB for 10 minutes at 60 frames per second. Decode as frames are needed.
- **Send the original frames when possible.** When the client has everything and the budget allows, the flim's own frame is already right and costs nothing to compute. Encode only to repair a loss or fit a lower rate.
- **Sound** isn't in the protocol. Decide this before writing a Mac client: sound can't be late or repaired, and it sets the clock. The Mac's tick is 60.15 Hz, not 60, so the client's clock must lead, through feedback, or the two drift apart.
- **Test the network.** A transport that loses, reorders, duplicates and delays packets, compared with a real client model after each run, would cover S2, S5, S8 and S9 in the unit tests. Move the client's logic out of `flimplayer.cpp`, away from SDL, so it can be tested.

---

# 4. Performance ideas

Measured on 2026-12-24 on 30 s of `samples/Sweet_Dreams.mp4` (from 55 s). Encoder speedups are in #84.

## Where a Mac Plus spends a tick

A tick is 130,240 cycles at 7.83 MHz. Cycles are counted from the 68000 tables, on the compiled application (`m68k-elf-objdump`). They ignore the cycles lost to the video hardware, so they are minimums. Nothing was timed on a Mac.

| Work | Cycles per tick | Part of the tick |
|---|---|---|
| Copying the sound (`CopyToSoundDMA`) | 24,400, every tick | 19% |
| Drawing (`UnpackZ32_same`, `plus` profile) | 7,100 on average, 20,500 at most | 5%, 16% at most |
| Reading the disk, up to about 1,880 bytes | not measured | probably most of the rest |

On a Plus, the CPU moves every byte of a SCSI transfer itself, so the reads compete with the interrupts. In #47, choppy playback on a Plus came from the disk driver.

- **`CopyToSoundDMA` (`Playback VBL Sound.c`), #85,** is a C loop of 66 cycles per sample. The 68000's `movep.l` writes 4 bytes to every other address, which is the layout of the sound buffer: `move.l (a0)+,d0` then `movep.l d0,n(a1)`, unrolled, takes 9 cycles per sample, so about 3,400 per tick. This frees about 16% of the CPU. It is the first thing to do. The 370 samples are 92 longs and one word. Only this playback method uses it (Plus and earlier, one-tick frames).
- **z32:** a run costs 72 cycles, plus 38 per long. Average part of a 68000 tick, counted on real flims:

| | `plus` | `se` | `se30` flim |
|---|---|---|---|
| Today | 5.4% | 4.4% | 28% |
| Without the two rotations of the header (only needed above 64 KB of screen) | 4.6% | 4.0% | 26% |
| Same, plus a special case for runs of one long | 4.2% | 4.0% | 26% |
| Same, plus unrolled loops generated for the row width | 3.9% | 3.2% | 21% |

With `plus`, 82% of the runs are a single long: removing the rotations and adding the special case give most of the gain, without generated code. The `se30` column is in 68000 cycles: an SE/30 is a 68030 with a cache, where these counts don't apply.

## Generated code

- **For today's z32: not worth it**, see the table.
- **For a z32 with masks (below): yes.** One small routine per mask byte (2 longs, so 256 routines), with the row width written in the instructions: `move.b (a3)+,n(a2)` for each changed byte, then `lea`, then the jump to the next one. Up to 16 KB with fixed slots of 64 bytes. Estimate: about 50 cycles per long, against 38 today, for about half the bytes to read.
- Generate once, before playback, never in the interrupt. Clear the instruction cache afterwards on a 68020 or later (on a 68040, the data cache must be written back too). Keep the C version, to compare.
- **Not flims made of 68000 code**, even if `move.l #data,n(a2)` takes 24 cycles and 8 bytes, the size of a z32 run of one long (110 cycles): the row width would be fixed in the file, and a damaged or malicious flim could run anything.

## Budget in time instead of bytes

The encoder limits bytes, but the Mac runs out of time: `bytes x cost of reading a byte + cycles to decode + sound`. The missing number is the cost of reading a byte: 7,833 / (KB/s with the CPU doing nothing else). At 250 KB/s, it would be 31 cycles, and reading a long would cost over 3 times more than drawing it. It depends on the disk and its driver as much as on the Mac: see the calibration flim and the disk speed test in [IDEAS.md](../IDEAS.md). A codec that saves a byte is worth it if decoding that byte's share costs less.

## Smaller flims

These need a new player: older ones can't play them. With a fixed byte rate, they give better pictures instead of smaller files.

- **Video.** 60 to 64% of the bytes written by z32 are already right on the screen, and with `plus` 82% of the runs are a single long, so half header. A 4-bit mask per long, sending only the changed bytes, takes 58 to 67% of today's size. With 2-byte headers (13 bits of offset, 3 of length, enough for 512x342), about 50%. Deflate, for comparison: 43% (`plus`) to 72% (`se30`). These figures re-encode existing z32 data: an encoder that knows the format should do better. On a 68000, keep masks and data in separate streams, to avoid words at odd addresses.
- **Sound** is 40% of a `plus` flim. 4-bit ADPCM (IMA) halves it, with a signal-to-noise ratio of 23 dB on this clip. Decoding is estimated at 15% of a Plus: about what `movep` frees.
- **Tried, little gain:** averaging pixels when shrinking the video, instead of taking the nearest one, saves 1 to 2%.

---

# How the [run] results were obtained

In a copy of `src/`, with GCC 14 on Apple Silicon. To repeat them:

- E1: `make clean && make unit_tests && make`, then `time ../flimmaker samples/Sweet_Dreams.mp4 --from 55 --duration 10 --profile se30 --flim a.flim`. Same after `make clean && make`. Compare flims from byte 1024 on: the header holds the command line.
- E2: `flimmaker x.mp4 --initial-frame false --flim x.flim`, then `flimmaker x.flim --screen 0 s.pgm`.
- E3, E5: videos made with ffmpeg's `testsrc` (`rate=120`) and `color` (`black`, `white`) sources, with `--pgm-target 'p-{:03}.pgm'`.
- E4: random noise at 640x480, `rate=0.5`, `--width 640 --height 480`, then `--check-seek` on the flim.
- S1, S3 to S6: a small Python UDP client talking to `flimstreamer`.
- S2: a `transport` in memory, with a client that does what `stream_flim` does.
