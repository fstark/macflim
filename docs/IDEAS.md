# Ideas

Things that could make MacFlim better, with what we already know about them. Nothing here is planned: when an idea is chosen, it becomes an issue and leaves this file. Bugs don't belong here.

The terms are defined in [GLOSSARY.md](GLOSSARY.md).

| Idea | What it would bring | Needs |
|---|---|---|
| [Calibration flim](#calibration-flim) | The right byte rate for each Mac | Encoder and player |
| [Disk speed test](#disk-speed-test) | Why a Mac can't go faster | A small Mac application |
| [Budget in time](#budget-in-time) | Frames that use all the time a Mac has, and no more | The disk speed test |
| [Faster z32 on a 68000](#faster-z32-on-a-68000) | 1 to 2% of a Plus | Player |
| [Smaller video](#smaller-video) | 33 to 50% fewer bytes of video for the same picture | New file format, new player |
| [Smaller sound](#smaller-sound) | 20% fewer bytes with `plus` | New file format, new player |
| [Faster encoder](#faster-encoder) | Mostly `se30` | Encoder |

---

## Finding what a Mac can do

### Calibration flim

There is no "byte rate for a Plus", only a byte rate for this Plus, with this disk and this driver (see #47). The values in the profiles are only starting points.

**The idea:** a special flim that shows its current byte rate on screen, and uses more and more of it. The player has a mode where it stops as soon as it can't keep up. The number on the screen when it stops is the limit of this Mac, and the number to give to `--byterate`. It measures everything together: reading, decoding, drawing and sound.

In the encoder:

- A byte rate that changes during the flim. `encode_frame` already takes a budget for each frame, so `pass_encoder` only needs a rate that depends on the time.
- The number burned into the picture, like the watermark. It must be the video byte rate, without the sound, as in `--byterate`.
- Images that always use the whole budget, but look like a real flim. The drawing time depends on the length of the runs, so pure noise would give a wrong result. A busy real video is probably best.
- One flim per kind of profile, with one-tick frames (`plus`, `se`) or grouped ones (`se30`), because they don't play the same way.

In the player:

- Stop when the next block isn't ready. `gStalledTicks` already counts these ticks.
- Show the byte rate of the block that was late. It can differ from the one on the screen.
- Use small buffers. With big ones, a block lasts several seconds, and the byte rate rises too far before the player notices. Each step must last at least 3 blocks.

Using the result:

- Take a margin, about 10%: a fragmented file or a slower part of the disk can be slower than the calibration flim.
- Save it in the preferences. The library already guesses which Macs a flim is for from its byte rate (`Library.c`): it could say instead whether the flim will play on this one.

### Disk speed test

The calibration flim says *what* the limit is, this small application says *why*. It reads a big file as the player does, without displaying anything, and gives the KB/s:

- alone, with several block sizes;
- while an interrupt uses 10, 20 and 40% of each tick. If the speed drops as much, the CPU is the limit, and faster code helps. If it doesn't drop, the disk is the limit, and only smaller flims help.

It must avoid the disk cache, and compare the ticks with the clock chip, in case the disk driver blocks interrupts.

### Budget in time

The encoder limits bytes, but the Mac runs out of time:

> bytes × cost of reading a byte + cycles to decode + sound

The missing number is the cost of reading a byte, which the disk speed test would give: 7,833 / (KB/s with the CPU doing nothing else). At 250 KB/s, it would be 31 cycles, and reading a long would cost over 3 times more than drawing it. A codec that saves a byte is worth it if decoding costs less than reading that byte.

---

## Making the player faster

### Where a Mac Plus spends a tick

A tick is 130,240 cycles at 7.83 MHz.

| Work | Cycles per tick | Part of the tick |
|---|---|---|
| Copying the sound (`CopyToSoundDMA`) | 3,800, every tick | 3% |
| Drawing (`UnpackZ32_same`, `plus` profile) | 7,100 on average, 20,500 at most | 5%, 16% at most |
| Reading the disk, up to about 1,880 bytes | not measured | probably most of the rest |

On a Plus, the CPU moves every byte of a SCSI transfer itself, so the reads compete with the interrupts. In #47, choppy playback on a Plus came from the disk driver.

Copying the sound took 24,400 cycles (19%) before it used `movep` (#85). In an emulated Plus, which also counts the waits for memory, it went from 31,500 cycles to 4,900.

### Faster z32 on a 68000

A run costs 72 cycles, plus 38 per long. Average part of a 68000 tick:

| | `plus` | `se` | `se30` flim |
|---|---|---|---|
| Today | 5.4% | 4.4% | 28% |
| Without the two rotations of the header (only needed above 64 KB of screen) | 4.6% | 4.0% | 26% |
| Same, plus a special case for runs of one long | 4.2% | 4.0% | 26% |
| Same, plus unrolled loops generated for the row width | 3.9% | 3.2% | 21% |

With `plus`, 82% of the runs are a single long: removing the rotations and adding the special case give most of the gain. Generating code isn't worth it for this codec.

The `se30` column doesn't apply to a real SE/30, a 68030 with a cache.

---

## Making flims smaller

Older players can't play these flims. As the byte rate is fixed, they would give better pictures instead of smaller files.

### Smaller video

60 to 64% of the bytes written by z32 are already right on the screen, and with `plus` 82% of the runs are a single long, so half header.

| Format | Size of the video, compared with z32 |
|---|---|
| **z32 with masks:** 4 bits per long say which bytes change, and only those are sent | 58 to 67% |
| Same, with 2-byte headers (13 bits of offset, 3 of length, enough for 512x342) | about 50% |
| Deflate, for comparison | 43% (`plus`) to 72% (`se30`) |

These figures re-encode existing z32 data: an encoder that knows the format should do better. Keep the masks and the data in separate streams, to avoid words at odd addresses, which a 68000 can't read.

**Decoding it fast** is where generated code helps. One small routine per mask byte (2 longs, so 256 routines), with the row width written in the instructions: `move.b (a3)+,n(a2)` for each changed byte, then `lea`, then the jump to the next one. That is up to 16 KB, with fixed slots of 64 bytes. Estimate: about 50 cycles per long against 38 today, for about half the bytes to read.

- Generate it once, before playback, never in the interrupt.
- Clear the instruction cache afterwards on a 68020 or later. On a 68040, the data cache must be written back too.
- Keep a C version, to compare.

### Smaller sound

Sound is 40% of a `plus` flim. 4-bit ADPCM (IMA) halves it, with a signal-to-noise ratio of 23 dB on the test clip. Decoding is estimated at 15% of a Plus: about what #85 freed.

---

## Faster encoder

- Filter several images in parallel. They must still be dithered in order, because stability depends on the previous image.
- Make error diffusion faster. It's the slowest step with `se30`: about 40% of the main thread.

---

## Tried or rejected

- **Flims made of 68000 code.** `move.l #data,n(a2)` takes 24 cycles and 8 bytes, the size of a z32 run of one long, which takes 110 cycles. But the row width would be fixed in the file, and a damaged or malicious flim could run anything.
- **Averaging pixels when shrinking the video**, instead of taking the nearest one: saves only 1 to 2%.
- **Runs of black or white pixels**, coded in bits: a byte is either 7 pixels, or the length of a black or white run. Good for large plain areas, but bad for grays: dithered areas have no long runs, and each 7 pixels would take 8 bits. The old experiments are in git, in `src/imgcompress.cpp` before commit b0e6a3c.

---

## Where the figures come from

- Sizes and run lengths: measured on 2026-12-24 on 30 s of `samples/Sweet_Dreams.mp4`, from 55 s.
- Cycles: counted from the 68000 tables, on the compiled application (`m68k-elf-objdump`). They ignore the cycles lost to the video hardware, so they are minimums. Nothing was timed on a Mac.
