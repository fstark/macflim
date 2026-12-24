# Glossary

The words used to talk about MacFlim, in the code, the docs and the issues. When the code uses another name, it is given in the last column.

See [ENCODER.md](ENCODER.md) for how these fit together in `flimmaker`, [PLAYBACK.md](PLAYBACK.md) for the Mac player, and [FORMAT.md](FORMAT.md) for the file format.

## Time

| Term | Meaning | In the code |
|---|---|---|
| **tick** | 1/60th of a second, the unit of time of a flim. Each tick carries 370 bytes of sound. | `ticks` |
| **frame** | One unit of a flim: how many ticks it lasts, the sound for those ticks, and the video data that updates the screen. A frame can last several ticks. | `frame` |
| **fps ratio** | Only one image out of N from the video is used, to give each frame more time (and more bytes). | `fps_ratio` |
| **grouping** | Whether a frame lasts as long as the video image it shows (several ticks), or is split into one-tick frames. Only the profiles for fast Macs use grouping (`se30`, `xl`, `perfect`). | `group` |

## Pictures

| Term | Meaning | In the code |
|---|---|---|
| **image** | A grayscale picture from the video, at the video's size. The encoder's input. | `grayscale` |
| **target** | The black and white bitmap, at the flim's size, that we would like the Mac to show at a given moment. Made from an image by resizing, filtering, dithering and adding subtitles and the watermark. | `frame.target`, `target_maker` |
| **screen** | The bitmap the Mac actually shows. In the encoder, it's a model of the Mac's screen: certain when writing a file, a guess when streaming. | `current_fb`, `frame.result` |
| **lag** | The difference between the screen and the target. When the byte budget is too small, the screen can't reach the target in one frame and keeps catching up on the next ones. | |
| **word** | The unit the main codec writes: 32 pixels next to each other on one line of the screen (4 bytes). | |
| **dithering** | Turning a grayscale picture into black and white dots. | `ditherer` |
| **ditherer memory** | The ditherer's previous output. It's used to keep dots where they were when the picture barely changes, so still areas don't flicker and cost no bytes. | `encoder_state::dither_memory` |
| **stability** | How much a dot resists changing: error must build up before it flips. More stability means fewer changes and smaller frames, at the cost of ghosting. | `stability` |
| **starting image** | A full screen stored in the flim, shown before the first frame. Players before 2.1.0 ignore it and start from black. | `initial` |
| **loop point** | A starting image marked as the point the flim ends on, so a player can loop it without clearing the screen. | `kFlimInitialLoopPoint` |
| **poster** | A small (128×86) picture of the flim, shown in the player's library. | `poster` |

## Encoding

| Term | Meaning | In the code |
|---|---|---|
| **byte rate** | How many bytes of video data a tick may use. It's set by what the target Mac can read from disk and copy to the screen in a tick. | `byterate` |
| **budget** | The bytes available for one frame's video data: byte rate × ticks. | `budget` |
| **codec** | A way of writing video data. The main one, z32, writes words at given positions. Others write whole lines, invert the screen, or do nothing. | `codec_spec` |
| **step** | Encoding one move from the screen towards the target, within the budget. Every codec tries; the one that gets closest wins. The result is a frame and the new screen, which may still differ from the target. | `encode_frame` |
| **quality** | How close a screen is to its target: the fraction of pixels that are right. | `proximity`, `quality` |
| **visible change** | How much changing a word would show, used to choose which words to send first when the budget is short. Moving a dot by one pixel counts half as much as making a dot appear or disappear. | `ruler::distance` |
| **pass** | A series of steps from a starting state (a screen and a ditherer memory) over all the targets. | `pass_encoder`, `encoder_state` |
| **profile** | A named set of encoding settings for a kind of Mac (`128k`, `512k`, `xl`, `plus`, `performer`, `portable`, `se`, `se30`, `perfect`): size, byte rate, dithering, codecs... | `encoding_profile` |

## Playing

| Term | Meaning | In the code |
|---|---|---|
| **replay** | Applying a series of frames' video data to a screen, to get each successive screen. This is what the Mac player does. On the PC, it's used to inspect flims, to stream them, and in tests. Video data says "write these words with these values" (the invert codec excepted), so a replay is only correct if it starts from the right screen: the starting image if there is one, black otherwise. | `apply_delta` |
| **block** | In the Mac player: a group of consecutive frames read from disk in one go, sized to fit its buffer. Blocks exist only in the player and depend on its buffer size setting. | `AccessItem`, `BlockRecord` |
| **TOC** (table of contents) | The size in bytes of each frame, stored in the flim. The player uses it to cut the file into blocks. | `toc` |
| **component** | A section of a flim file: info, movie (the frames), TOC, poster, starting image. | `component_type` |
| **seek point** | Planned (#80): part of the screen at a given frame, stored outside the frames, so a player can jump to any point by writing it and replaying a few frames. In #80, "blocks" means words. | |

## Streaming

| Term | Meaning | In the code |
|---|---|---|
| **client screen model** | The streaming server's best guess of what the client shows: the last screen the client confirmed, plus the frames sent since. Feedback from the client corrects it. | `client_state_tracker` |
| **feedback** | A message from the client saying which frames it displayed and which it missed. | `feedback_packet` |
| **rate controller** | Lowers the byte budget when the client misses frames, and raises it slowly when the link is clean. | `adaptive_rate_controller` |
