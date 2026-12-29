# How flimmaker encodes a flim

This explains what `flimmaker` does to turn a video into a flim, and why. The terms are defined in [GLOSSARY.md](GLOSSARY.md). The file format itself is in [FORMAT.md](FORMAT.md).

## The problem

A compact Mac can't decode video. What it can do is read bytes from disk and copy them to the screen, and on a Mac Plus not many of them: a few hundred to a few thousand bytes per tick (1/60th of a second), while a full 512×342 screen is 21,888 bytes. It must also play sound at the same time, without any gap.

So a flim isn't a compressed video in the usual sense. It's a list of very simple instructions, "write these bytes at these places on the screen", prepared on a modern computer so that each one fits in what the Mac can do in the time it has. All the intelligence is in the encoder; the player only copies.

The consequence that shapes everything: **the encoder can't send everything that changes.** Each frame has a fixed budget of bytes. When the picture changes more than the budget allows, the encoder must choose what to send now and what to leave for later.

## The steps

```
video ──► images ──► targets ──► steps ──► frames ──► .flim file
                                    ▲                  + previews (mp4, gif)
                                    └── screen (what the Mac shows)
sound ──► 370 bytes per tick ────────┘
```

### 1. Reading the video and the sound

The video is decoded into grayscale images with ffmpeg (`ffmpeg_reader.cpp`). A folder of `.pgm` pictures can also be used (`filesystem_reader.cpp`).

With an **fps ratio** of N, only one image out of N is kept. Fewer images means more ticks, and so more bytes, for each one. Slower Macs need it: the `128k`, `512k` and `xl` profiles use a ratio of 4, and `plus`, `se`, `portable` and `performer` a ratio of 2.

The sound is decoded separately, mixed to mono, scaled to use the full 8-bit range, and cut into ticks of 370 bytes, about 22,200 samples per second. That's the format the Mac's sound hardware plays.

### 2. Time: how long each frame lasts

Each image is shown from its time in the video until the next image's time, rounded to ticks. A 24 fps video gives frames of 2 or 3 ticks, alternating.

On most Macs each tick is a separate frame, so a 3-tick image becomes 3 frames. Each keeps refining the same target, with one tick of budget and one tick of sound. With **grouping** (the `se30`, `xl` and `perfect` profiles), the image is one frame of 3 ticks with 3 ticks of budget: fewer, larger screen updates, matching the video's own rhythm. An image shown for more than 12 ticks (less than 5 images per second) is still cut into several frames, because MacFlim can't read a frame of more than 32767 bytes. Above 60 images per second, the images that would get no tick are skipped.

### 3. Making targets: from a grayscale image to black and white

The target is the black and white bitmap we would like the Mac to show. To make it (`ditherer.hpp`):

1. **Resize** the image to the flim's size (512×342 by default). It's either fitted with black bars, or zoomed to fill the screen, centered on an anchor point you can move.
2. **Filter** it: gamma, sharpening, blur, rounded corners... Black and white dithering loses a lot, and these help what remains read well. Each profile has its own.
3. **Dither** it: turn shades of gray into patterns of black and white dots. There are three methods, and each profile picks one: error diffusion (`se`, `se30`, `portable`), ordered (`128k`, `512k`, `plus`, `xl`), and blue noise (`performer`).
4. Burn in the **subtitles** and the **watermark**.

Dithering matters for size, not only looks. Plain error diffusion is unstable: a tiny change in the picture moves dots all over the image, and every moved dot costs bytes. So the ditherer remembers its previous output, and **stability** makes a dot resist changing until enough error has built up. Still areas then stay exactly the same from one target to the next, and cost nothing. Too much stability leaves ghosts of earlier pictures.

### 4. Steps: from the screen towards the target

The encoder keeps its own copy of what the Mac's screen shows. For each frame, it encodes a move from that screen towards the target, within the budget (`encode_frame.cpp`).

Every codec of the profile tries (`compressor.hpp`):
- **z32**, the main codec, compares the screen and the target in words of 32 pixels. It rates each changed word by how visible the change is: moving a dot by one pixel counts half as much as a dot appearing or disappearing. Then it sends the most visible changes first, until the budget is used. Words are sent in vertical runs of consecutive words, which the player copies with a tight loop.
- **lines** copies a band of full lines, which suits wide horizontal changes.
- **invert** flips the whole screen, for flashes and fades to white.
- **null** sends nothing, for when nothing changed.

All codecs except invert write new values, never differences (xor) from what's on screen: that way the Mac only writes to the screen, and never has to read it first.

The codec whose result is closest to the target wins. Its video data goes into the frame, and its result becomes the new screen.

### 5. The lag

When the budget is too small, the screen doesn't reach the target in one frame. The words not sent stay as they were, and the next frame starts from there, with the next target. Mostly this is invisible: the most visible changes always go first, and the rest catches up over the next frames. In fast motion or on a scene change at a low byte rate, it shows as smearing, or as the new picture building up over a few frames.

This lag is why the encoder needs its own copy of the screen: what it sends depends on what the Mac really shows, not on what it would have liked to show.

### 6. Starting image, loop and poster

**Starting image** (`--initial-frame`): a full screen stored in the flim, which players since 2.1.0 show before the first frame, so the flim doesn't start by building up from black. It's the first target, dithered on its own. The encoder starts from the starting image, because the player does: encoding must always start from the screen the player starts from, or whatever the encoder believes is already right is never sent. With `--initial-frame false`, nothing is stored and both start from black, as players before 2.1.0 do.

**Loop** (`--loop`): for flims meant to loop. The flim must end exactly on its starting image, which is marked as the loop point, so the player can restart without clearing the screen.

The obvious way, starting from a fully drawn first image and catching up with it at the end, doesn't work well: because of the lag, the end of a flim is never fully drawn, and catching up all that lag at once shows as a pause at the loop point. So the video is encoded twice (#61). The first pass only finds where the loop naturally arrives: its end state, screen and ditherer memory. The second pass starts from that state, which becomes the starting image, and its last image aims directly at it instead of at its own target. The few pixels still different, if any, are closed with one-tick frames, so the loop is at most a few ticks longer than the video.

More passes don't help: error diffusion is chaotic on moving pictures, and the same image dithered after a different history gets a different dot pattern. With `se30`, this shows as one image changing about twice as many pixels as usual at the loop point.

**Poster**: a 128×86 picture taken from the video (a third of the way in by default), shown in the player's library. As it doesn't move, it doesn't follow the profile: it always uses error diffusion, with the contrast stretched and the details sharpened (`poster.cpp`). It only keeps the filters that change what we see: flip, invert and zoom larger.

### 7. Writing the file and the previews

The frames, the TOC (each frame's size), the poster and the starting image are written into the `.flim` file (`flim.cpp`). The mp4 or gif previews (`--mp4`, `--gif`) show the screen after each frame, tick by tick, with the sound: what the Mac will show, lag included. They are made from the encoder's copy of the screen, not from the video.

## Where it is in the code

| Step | Files |
|---|---|
| Options and profiles | `cmdline.cpp`, `profile.hpp` |
| Main program | `flimmaker.cpp` |
| Reading video and sound | `ffmpeg_reader.cpp`, `filesystem_reader.cpp` |
| Overall encoding: reading images, poster, files, previews | `flimencoder.cpp` |
| Starting image and loop | `encode_images.cpp` |
| One pass: time, sound per frame, steps | `pass_encoder.cpp` |
| The state a pass starts from (screen, ditherer memory) | `encoder_state.hpp` |
| Making targets | `target_maker.hpp` |
| Dithering and filters | `ditherer.hpp`, `grayscale.cpp`, `dithering_parameters.cpp` |
| One step, choosing the codec | `encode_frame.cpp`, `encoding_result.hpp` |
| Codecs | `compressor.hpp`, `ruler.hpp` |
| Replay (decoding video data) | `decoder.cpp` |
| File format | `flim.cpp`, `frame.hpp` |

## Planned

- **#80**: seek points, computed from the frames after encoding.
