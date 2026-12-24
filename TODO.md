# TODO — Codebase Improvements

## 1. Replace `system()` calls with safer alternatives

`writer.cpp`'s `gif_writer` calls `system(buffer)` with a `sprintf`-built command to invoke ImageMagick `convert` — and it does this *inside a destructor*, which is dangerous (exceptions from `system()` during stack unwinding = undefined behavior). It also uses a hard-coded `/tmp/gif-*.pgm` path, which is fragile and not safe for concurrent runs. Similarly, `flimmaker.cpp` shells out to `yt-dlp`/`youtube-dl` via `system()` with user-provided URLs interpolated via `sprintf`, which is a command injection risk. These should either use `fork`/`exec` (or `popen`) with proper argument lists, or be replaced with library calls where possible.

## 2. Replace hard-coded magic numbers with named constants

The codebase has many unexplained numeric literals scattered across files:
- `512` and `342` (Mac screen dimensions) appear in `ffmpeg_reader.cpp`, `filesystem_reader.cpp`, and elsewhere, but are never defined as constants
- `735` in `writer.cpp` is the number of audio samples per video frame (22257 Hz ÷ 30.27 fps) but reads as a mystery number
- `1500` in `writer.cpp` is a pts increment tied to the time base — unclear without a comment
- `370` in `flimcompressor.hpp` is the sound frame payload size — domain knowledge baked into a literal
- `15` in `grayscale.cpp` is a hard-coded PGM header size that will break on any PGM file with a different header layout

Defining these as named constants (e.g. `constexpr size_t kMacScreenW = 512`) in a shared header would make the code self-documenting and ensure consistency when the same value is used in multiple places.

## Before the next release: v2.1.0 (from the 2026-12-20 review of unreleased changes)

`main` is `v2.0.19` + ~100 commits. `v2.0.20` was cut from a side branch (ffmpeg 9 backport + CI fixes) and is not an ancestor of `main`. The next release from `main` is `v2.1.0` (new loop marker in the file format, `--loop`). `flimplayer` and `flimstreamer` are work in progress and not part of it (`make tools`).

Done: `make release` builds only `flimmaker`; `macsrc/` and `MacFlim Source Code.dsk` are in sync (`macsrc/todsk.sh` copies sources to the disk, `doit.sh` back); the XCMD project builds again (`Playback VBL Sound.c` was missing since January); loop marker in the initial frame type (bit 15), set by `--loop` or `flimmaker FILE.flim --set-loop true`, and the player only loops seamlessly on marked flims (tested in Mini vMac). Existing looping demos need `--set-loop true` once, or a re-encode, which also gives an exact loop. Crash on flims over 32 KB on a wider screen (16-bit table index in `UnpackZ32_all`, since 2.0.2) fixed and tested on a 1024x768 Mac II (#64). Sound crackles with Sound Manager 3 (it emulates the Sound Driver, one click per write): the player now uses the Sound Manager double buffer when Sound Manager 3 is present, tested on a Performa 200 (#66, probably #55). Sound Manager 2 keeps the Sound Driver: it can't keep up with one-tick double buffers (827 ticks for 300 on a SE/30 with 2.0.1). The minimum memory is lowered to 1200K at build time (`release/set_size.py`); the 4000K partition stays the preferred size, for multi-hour flims.

- **Artifact at the loop point** (#61): fixed after v2.1.0 by encoding loops twice. On land-zoom: `plus` seamless, `512k` 2 extra ticks instead of a 12-tick pause, `se30` 1 extra tick. To check on a Mac.
- **`ApplyPlay` clears the screen before the zoom-in animation**, instead of after (#68).
- **Real-hardware tests on all compact Macs** (planned by Fred): Sound Driver, Plus DMA and double-buffer sound, Mini MacFlim on 128K/512K with an initial frame.
- **Shared playback logic (#67) and the double buffer in Mini MacFlim and the XCMD (#72)**: done, to test on hardware. Plus or SE: sound on the Plus VBL path (no click at block boundaries any more) and the Sound Driver path; Performa with Sound Manager 3: MacFlim, Mini MacFlim and the XCMD. The picture side matches the old build in maxivmac on the Sound Driver, Plus VBL sound and silent VBL paths. Update the README's 2.1.0 note ("Mini MacFlim and the HyperCard XCMD are not updated yet") in the next release notes.
- **Playback controls read at interrupt time (#34)**: done, to test on hardware with a heavy flim (one that stalls): a short press of Esc, Space, Tab or Return must act at once, even during a disk read; Space must also resume on every playback path. Mini MacFlim and the XCMD: Esc, Q or the mouse stop. Checked in maxivmac at real speed with real key presses on the Sound Driver, Plus VBL sound and silent VBL paths, and Mini MacFlim on the Plus (including a key pressed between two loops).
- **Mini MacFlim under System 7**: with its 512K partition it can't allocate its buffers (2.1.0 too). Fine for its 128K/512K System 6 target? Check, or raise the partition.
- **`tests/run_tests.sh` has no `macos-arm64` reference**, so on Apple Silicon it is only a smoke test (`make test-reference`).
- **`flimmaker` only reads yuv420p video** (GIFs, for instance, must be converted first). It now says so instead of crashing.
- **Cleanup:** `NOTES.md` and the last line of `doit.sh` hold machine-specific paths; `release/README.md` still uses v2.0.19 as the tag example.
