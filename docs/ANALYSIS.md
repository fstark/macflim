# Code analysis

Defects, simplifications and improvements found in the Mac player (`macsrc/`), the encoder (`src/`) and the streaming prototype (`src/streaming/`, `flimstreamer`, `flimplayer`).

**Snapshot:** 2026-12-24, branch `seek-prototype`, commit `5d2f0d2` plus the uncommitted seek work (#80). Line numbers drift: search for the function name. Nothing listed here was fixed at that date. When you fix an item, delete it from this file. Ideas, including those on performance, are in [IDEAS.md](IDEAS.md).

**Evidence.** Each defect has one of these marks:

- **[run]**: reproduced by running the code on macOS arm64.
- **[read]**: found by reading only. Confirm it before fixing.
- **[check]**: depends on something not verified (a resource, a Mac model, the 68K compiler's behaviour).

IDs (`E5`, `S1`...) are only for reference in this file.

## Before you start

- [ENCODER.md](ENCODER.md), [PLAYBACK.md](PLAYBACK.md), [FORMAT.md](FORMAT.md) and [GLOSSARY.md](GLOSSARY.md) are good and mostly current. [STREAMING.md](STREAMING.md) is an early design and disagrees with the code (S14).
- **Video data is absolute values, not xor**, except for the invert codec. A lost frame leaves old pixels; it does not scramble the ones written later.
- **The encoder simulates the Mac's screen.** Any difference between what it believes and what the player draws stays on screen until those pixels next change. This is why small decoder bugs matter.
- On the Mac, black is 1. A flim without a starting image starts from an all-black screen (0xFF).
- THINK C: `int` is 16 bits, `long` and `Size` are 32. Many Mac defects below come from this.
- Mac code that runs at interrupt time (VBL tasks, sound callbacks) can't allocate memory, show a dialog or quit.

## What to do first

| Order | Item | Why |
|---|---|---|
| 1 | E5 black and white levels | Dots in blacks and whites, in every flim. |
| 2 | S1 to S5 | Needed before the streaming protocol is implemented on a Mac: they change what the client must do. |

---

# 1. Mac player (`macsrc/`)

## Simplifications

- **One `FileOpen` helper.** The same `PBHOpen` block is copied in `Flim.c`, `Checksum.c`, `User Interface.c` and `MacFlim Player.c`. The "FLIM\n" check is written several times.
- **One invert and one lines implementation**, taking the row width, instead of `_same`/`_all` pairs that drift apart. Speed matters less for these than for z32.
- Two copies of `TestKey`, two nearly identical VBL paths.
- The header comment of `Flim.h` describes an old format.
- The `mouse` option of the HyperCard XCMD is read and never used: a click always stops the flim. Implement it or remove it.

## Improvements

- The library window can't show more than 263 lines of flims (about 790 flims with the default width): QuickDraw coordinates are 16 bits.
- Write an assembly version of invert and lines only if measured to be useful.
- The unit tests compile the C decoders of `Codec.c` on the PC and compare them with `src/decoder.cpp` (`src/test/test_mac_codec.cpp`). The two assembly z32 decoders, the ones Macs use, are still not tested.

---

# 2. Encoder (`src/`)

## Defects

### Medium

**E5. Black isn't black, and white isn't white [run].** `grayscale::set_luma` divides luma by 255, but videos normally store black as 16 and white as 235 (limited range). Black is read as 6% and white as 92%, and dithering turns that into dots. The gamma of the profiles (1.6) hides most of it in blacks and makes whites worse. Measured on plain black and white videos, in the centre of the screen:

| Profile | White dots in black | Black dots in white |
|---|---|---|
| no gamma (`plus`, `--filters g1`) | 7.9% | 7.9% |
| `128k`, `512k`, `xl`, `plus` | 1.5% | 11% |
| `performer`, `se30`, `perfect` | 0.7 to 1.2% | 12% |
| `portable`, `se` | 0% | 12% |

Fix: use `(v - 16) / 219`, clamped to 0..1, unless the video's `color_range` is full (`AVCOL_RANGE_JPEG`). This makes every flim a little more contrasted, so the profiles, tuned by eye, need another look. Until then, `k6.3w9.2` at the start of `--filters` does the same thing. Formats other than 8 bits YUV are converted to limited range first (`luma_frame` in `ffmpeg_reader.cpp`), so they have the same problem.

### Low

- **Budget [run]:** a frame can exceed its byte budget, by at most 8 bytes (0.5%) in 25 frames of 600 with `plus`. `pack()` counts 2 bytes for a z32 header that takes 4. Harmless today, and fixing it changes every flim slightly: do it with E5.
- **Subtitles [read]:** `reverse` (text between square brackets) is read and unused. Only ASCII is drawn: accented letters give wrong characters.

## Simplifications

- **One decoder.** `decoder.cpp` (`apply_delta`: converts the whole bitmap for each frame, asserts on bad data) and `seek.cpp` (`replay_screen`: in place, checks sizes, throws) do the same thing. Keep the second one for tests, streaming and seeking.
- **One flim reader.** The TOC and the starting image are parsed in `flimplayer.cpp`, `streaming/flim_source.cpp`, `flimutil.cpp` and `seek.cpp`. A small `flim_reader` (info, starting screen, frame N) would replace all four.
- **One PackBits.** `imgcompress` has one that only the tests use, `seek.cpp` has another.
- **Dead code:** `qhistogram.hpp` is never included. `frame_t` in `reader.hpp`, `packz32`, and the declarations of `test_*` in `common.hpp` are never used. `input_reader::next_sound` is only called by tests: real sound comes from `decode_audio` (`pass_encoder::next_sound` is another function, and used). `bit_ruler` is used only by its test.
- **`compressor.hpp`:** the z32 path computes a split, then discards it. Use `if constexpr`, and remove the `#if 0` blocks.
- Codec names are listed again in `flimutil.cpp`, and the choice of dithering is written twice (`ditherer.hpp` and `process_poster`).

## Improvements

- **Memory [run].** About 7 MB per second of video with `plus` (143 MB for 10 s, 212 MB for 20 s), so roughly 1.7 GB for 4 minutes by extrapolation. Each `frame` keeps its `target` and `result` bitmaps to the end, and `result.frames = pass.frames()` (`encode_images.cpp:78`, `:134`) copies everything. First step: move instead of copying. Then give frames to the writers as they are made and drop the bitmaps.
- **Tests.** There are no complete runs with odd videos (variable rate, limited range, very large): only their parts are tested. A comparison of the encoder's screen with a decoded file is missing too. The two x86_64 references in `tests/` are older than 2.1.0 and no longer match: make them again (`make test-reference`). Since `-ffp-contract=off`, one reference may be enough for all platforms (not tested on x86).
- The macOS and x86 CI workflows only run by hand, so `flimmaker` isn't built on macOS for pull requests, and nobody noticed that the references were out of date.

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

# How the [run] results were obtained

In a copy of `src/`, with GCC 14 on Apple Silicon. To repeat them:

- E5: videos made with ffmpeg's `color` source (`black`, `white`), with `--pgm-target 'p-%03d.pgm'`.
- S1, S3 to S6: a small Python UDP client talking to `flimstreamer`.
- S2: a `transport` in memory, with a client that does what `stream_flim` does.
