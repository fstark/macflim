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

## Before the next release (from the 2026-12-20 review of unreleased changes)

`main` is `v2.0.19` + ~95 commits. `v2.0.20` was cut from a side branch (ffmpeg 9 backport + CI fixes) and is not an ancestor of `main`: the next release from `main` must be at least `v2.0.21`.

- **CI: `make release` builds `flimplayer` and `flimstreamer`.** They need SDL2 and POSIX sockets (`recvmsg`, `msghdr`), so the Windows builds fail, and the Homebrew formula (`make release`, no `sdl2` dependency) would fail too. Keep `release` building only `flimmaker` and give the new tools their own target.
- **CI: `macsrc/` is out of sync with `MacFlim Source Code.dsk`.** The July 2026 player changes (z32 > 64K, initial frame, seamless loop) were edited in `macsrc/` only: never copied to the `.dsk`, never compiled with THINK C, never run. The `.bin` binaries date from February.
- **Seamless loop on ordinary flims.** The Mac player loops seamlessly (no screen clear) whenever the flim *has an initial frame*, which is now every flim (`--initial-frame optional` is the default), not only `--loop` ones. On a normal flim, the first frames are encoded as changes from black, so parts of the last frame probably stay on screen when it loops. Also, `--loop` with the default `optional` mode still encodes from black, so the loop is not exact: should `--loop` imply `--initial-frame true`?
- **`UnpackZ32_all` (68k asm, flim smaller than screen).** The offset-table index uses word arithmetic (`add.w d0,d0` / `add.w d0,a2`): it breaks past 8192 entries (e.g. 640x480), so z32 > 64K does not work in this path. `UnpackZ32_same` correctly uses `add.l`.
- **`ApplyPlay` clears the screen before the zoom-in animation**, instead of after. Possibly unintended.
- **`tests/run_tests.sh` has no `macos-arm64` reference**, so on Apple Silicon it is only a smoke test (`make test-reference`).
- **Cleanup:** `NOTES.md` and the last line of `doit.sh` hold machine-specific paths; `release/README.md` still uses v2.0.19 as the tag example.
