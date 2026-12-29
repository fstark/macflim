# Flim file format

Each frame stores the new values of the parts of the screen that change, written by vertical strip or line-copy codecs. They are not xor deltas: with xor, the Mac would have to read the screen before writing it, while new values are only written, which is faster. See [ENCODER.md](ENCODER.md) for how they are chosen. Dithering stability keeps pixels coherent across frames, reducing delta size.

## File layout

    1022 bytes: comment block
        bytes 0-4: 'F','L','I','M',0x0d (magic)
        bytes 5-1021: zero-padded string (encoding command, so ``head -2 x.flim`` works)
    2 bytes: Fletcher-16 checksum (big-endian) of everything after
    2 bytes: version (= 0x0001)
    2 bytes: component count
    For each component:
        2 bytes: type
        4 bytes: offset (from start of blob data area)
        4 bytes: size
    Blob data (concatenated component payloads)

### Rules for components

- **Component i is of type i.** Players up to 2.1.0 refuse a flim that breaks this rule, or that has more than 10 components.
- **An empty component (size 0) is absent.** To use a type without the ones before it, write those empty.
- **Info, movie and table of contents are required.** The others are optional, but always write a poster: players up to 2.1.0 show garbage without one.
- **Readers must not rely on the order.** They look for components by type, and ignore the types they don't know.

## Component types

### 0x00: info (16 bytes)

    2 bytes: width
    2 bytes: height
    2 bytes: silent (0 = sound, 1 = silent)
    4 bytes: frame count
    4 bytes: total ticks (1/60s units)
    2 bytes: byterate

### 0x01: movie

Frames serialized sequentially (see frame encoding below).

### 0x02: table of contents

Array of uint16, one per frame: byte size of that frame in the movie component. Enables seeking.

### 0x03: poster

Raw bitmap data, 128×86 pixels.

### 0x04: initial frame

    2 bytes: type
             bits 0-14: pixel format (0x0000 = raw 1-bit bitmap, width/8 bytes per row)
             bit 15:    loop point (0x8000): the flim ends on this image
    2 bytes: width
    2 bytes: height
    Pixels, in the given format

Used to initialize the framebuffer before playback. `flimmaker --loop` sets the loop point: the flim then ends on its initial frame, and a player can loop it seamlessly, without clearing the screen. Without the loop point, the initial frame is shown once, at the start of playback. `flimmaker FILE.flim --set-loop true|false` changes the loop point of an existing flim.

Players that do not know a format must ignore the initial frame. Players before v2.1 ignore this component entirely.

### 0x05: seek points

Lets a player start anywhere in the flim (#80). A seek point at frame K holds the part of the screen before frame K is drawn that the frames from K to the next seek point never write. To start at a seek point, a player draws the seek point before it, then replays the frames in between, as fast as it can and without sound: every byte of the screen then holds the last value written to it, or its value from the seek point, with the inversions of the frames applied to both. The start of the flim (initial frame, or black) is a seek point at frame 0 that holds the whole screen. Normal playback reads nothing from this component.

    2 bytes: format (0x0000: z32 video data packed with PackBits)
    2 bytes: reserved (0)
    4 bytes: count of seek points
    For each seek point, sorted by frame:
        4 bytes: frame
        4 bytes: tick at which that frame is drawn
        4 bytes: size of its packed data
        4 bytes: size of its unpacked data
    The packed data of each seek point, in the same order, each of even size

Unpacked, a seek point is video data as a frame holds it: a z32 codec header (`00 00 00 02`) then z32 runs, none crossing the bottom of a column. PackBits is the Mac toolbox's: a byte n then n+1 bytes (n from 0 to 127), or a byte -n then a byte repeated n+1 times (n from 1 to 127), -128 being a no-op.

`flimmaker --seek SECONDS` adds seek points at most SECONDS apart when encoding. `flimmaker FILE.flim --add-seek [SECONDS]` adds them to an existing flim (default 2 seconds), `--check-seek` checks that seeking gives the screen of a normal playback, and `--seek-analysis` measures the cost of different intervals.

On Sweet Dreams (`samples/`), seek points every 2 seconds cost 1% of the movie at `plus`, 0.6% at `se`, 0.1% at `se30` and 5% at `512k` (silent, so a small movie). The static parts of the screen are in every seek point: packing makes them about ten times smaller.

### 0x06: tags

Says what the flim is: its title, its artist... Players can show it, and `flimstreamer` uses the title in its list. It is UTF-8 text, with one tag per line:

    artist: Eurythmics
    title: Sweet Dreams (Are Made of This)
    album: Sweet Dreams (Are Made of This)
    label: RCA
    year: 1983

- **A name** has lowercase letters, digits and `-`, and starts with a letter. Then come a colon and a space.
- **A value** is the rest of the line. It can contain colons, but no control characters.
- **Lines end with a line feed (0x0a).** Readers ignore empty lines (there may be one at the end, as components have an even size), and lines without a colon.
- **The same name can come several times**, the most important first: a movie has several `actor` lines.
- **Any name is valid.** Readers ignore the ones they don't know, so new names don't change the format.
- **At most 32000 bytes**, so that a Mac can read it in one block. A Mac also has to convert the accents to its own character set.

Names to use when they fit, so that everyone uses the same:

| | |
|---|---|
| Everything | `title`, `year`, `genre`, `summary` |
| Music videos | `artist`, `album`, `label` |
| Movies | `director`, `actor`, `rating` |

`flimmaker` writes them with `--tag NAME=VALUE`, when encoding or on an existing flim.

## Definitions

**Tick**: 1/60th of a second. 370 bytes of 8-bit unsigned audio per tick (≈22050 Hz).

**Frame**: A single screen update + its associated audio. Frame rate is variable.

## Frame encoding

Each frame in the movie component:

    2 bytes: ticks
    Sound block:
        2 bytes: sound_size
        If sound_size == 2: no audio
        If sound_size > 2 (= ticks * 370 + 8):
            2 bytes: ffMode (0)
            4 bytes: rate (65536)
            ticks * 370 bytes: audio samples
    Video block:
        2 bytes: video_size (includes this size field)
        video_size - 2 bytes: encoded video data

## Video encoding

All video data starts with a 4-byte header: ``0x00 0x00 0x00 <codec_signature>``, followed by codec-specific data.

### 0x00: null

No payload. No screen update.

### 0x01: z16 (vertical strips, 16-bit)

Column-major 16-bit words. Stream of runs:

    uint16 header: upper 8 bits = offset delta, lower 8 bits = word count
    count * 2 bytes: data (big-endian uint16 values)
    ...
    0x0000: terminator

Empty runs (count=0) bridge offset gaps > 255.

### 0x02: z32 (vertical strips, 32-bit)

Column-major 32-bit words. Stream of runs:

    uint32 header: upper 16 bits = count - 1, lower 16 bits = (offset + 1) * 4
    count * 4 bytes: data (big-endian uint32 values)
    ...
    0x00000000: terminator

### 0x03: invert

Inverts all bits on screen. No payload.

### 0x04: lines

Copies a contiguous block of lines from the target image:

    uint16: byte_count (line_count * bytes_per_row)
    uint16: byte_offset (start_line * bytes_per_row)
    byte_count bytes: raw pixel data

Selects the line range that maximizes pixel changes.

## Lossy compression

**Byterate**: bytes of video data per tick. Frame budget = byterate × ticks.

**Codec penalty**: effective budget = budget × penalty. z16 penalty = 0.45, others = 1.0.

**Codec selection**: all configured codecs encode each frame independently; the result with highest quality (bitmap proximity) wins.

**Vertical compressor budget**: screen positions are prioritized by perceptual delta (highest first). Positions are added until the budget is exhausted.

**Stability**: controls dithering hysteresis. The binarization threshold shifts based on the previous frame's pixel value. Higher stability → fewer pixel changes → less data to compress, at the cost of ghosting.



