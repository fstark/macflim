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

## Improvements

- **Memory [run].** With `--pgm-diff`, `--pgm-change` or `--pgm-target`, every frame still keeps its pictures: about 7 MB per second of video with `plus`, instead of 0.6. Fine for the short extracts they are used on.
- **Tests.** There are no complete runs with odd videos (variable rate, limited range, very large): only their parts are tested. A comparison of the encoder's screen with a decoded file is missing too. The two x86_64 references in `tests/` are older than 2.1.0 and no longer match: make them again (`make test-reference`). Since `-ffp-contract=off`, one reference may be enough for all platforms (not tested on x86).
- The macOS and x86 CI workflows only run by hand, so `flimmaker` isn't built on macOS for pull requests, and nobody noticed that the references were out of date.

---

# 3. Streaming server (`src/streaming/`, `flimstreamer`, `flimplayer`)

A base that works: a session class without threads or sockets, a separate transport, a protocol suited to the 68000, and tests with a simulated bad network (`test_streaming_loop.cpp`).

## Defects

### Medium

**S10. The client's size is ignored [read].** A 512x342 client gets a larger flim without warning. TeleFlim says that the flim is too large.

### Low

- **S11.** The server serves one client at a time: the others wait for their turn.
- **S12.** `udp_client.cpp:145` uses `iovec` and `recvmsg`, which Windows doesn't have, next to its `_WIN32` code. On Windows, `recvfrom` also reports when the other side closes, and this would throw [read].
- **S13.** Host names aren't supported, only addresses. `sendto` errors are ignored [read].
- **S14.** Sections 4 to 7 of STREAMING.md describe the old protocol. Keep what is still useful, and delete the rest.

## Simplifications

- `hello_packet` and `hello_ack_packet` are identical: one structure, two magic numbers.
- The socket code for each platform is copied in `udp_client.cpp` and `udp_transport.cpp`: one `udp_socket` class. It would also close the socket when the constructor throws.
- `flimstreamer` reads the flim twice, once for its info.

## Improvements

- **Send the original frames when possible.** When the client has everything and the budget allows, the flim's own frame is already right and costs nothing to compute. Encode only to repair a loss or fit a lower rate.

---

# How the [run] results were obtained

In a copy of `src/`, with GCC 14 on Apple Silicon. To repeat them:

- E5: videos made with ffmpeg's `color` source (`black`, `white`), with `--pgm-target 'p-%03d.pgm'`.
