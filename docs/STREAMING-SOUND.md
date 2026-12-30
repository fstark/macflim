# Streaming: sound and delay

How streaming works, and the plan for the next steps. Steps 1, 2, 3 and 5 are done: see "Steps".

At first, the Mac drew each frame as soon as it arrived. This worked, but it left no room for anything to go wrong: a late packet was a late picture, and a late sound would have been a click.

## The idea

**The Mac keeps a small reserve of packets, and plays them when their time comes.** Every packet says at which tick it plays.

```
server ──packets──>  [ 118 119 120 ... 146 147 ]  ──at each tick──>  sound, then picture
                       the reserve: 30 ticks                         tick 118
```

The reserve gives us three things at once:

- **Sound**, which must never wait.
- **Steady pictures**, drawn when the screen starts a new frame, so with less tearing.
- **Time to send again** what was lost, before anybody sees it.

Our flims are files, not live events. The server can read ahead, so the delay isn't something the viewer is late by. It only costs memory, and a short wait at the start.

## How long is the delay?

| Delay | Memory | Chances to send a lost packet again, at home | Over the internet (50 ms) |
|---|---|---|---|
| 15 ticks (0.25 s) | 22 KB | 5 | 2 |
| **30 ticks (0.5 s)** | **44 KB** | **10** | **5** |
| 60 ticks (1 s) | 88 KB | 20 | 10 |
| 120 ticks (2 s) | 176 KB | 40 | 20 |

This counts one packet per tick, and 3 ticks to notice a loss and get the packet again at home, 6 over the internet. These are estimates.

Even if the network loses one packet in 10, five more chances leave one packet in a million missing. The real danger is a pause of the whole network, or of the Mac: the reserve has to be longer than the pause.

**Decided: 30 ticks to start with, as a setting.** It is probably too short for the internet, where pauses can last longer than that. A longer delay only costs memory, as the Mac copies the packets (see below). The Mac tells the server how much room it has: TeleFlim keeps up to 64 packets.

### "Wrong for longer"

This is the bad side of a long delay. If a packet is lost for good, the server learns it, but its repair joins the end of the queue:

| | The picture stays wrong for |
|---|---|
| Today, without a reserve | about 0.1 s |
| With a reserve, sending nothing again | the whole delay, plus 0.1 s |
| With a reserve, sending again | nothing is wrong, unless every try fails |
| Same, with urgent repairs | about 0.1 s, whatever the delay |

An **urgent repair** is a packet to draw at once, before the queue. The server knows every packet in the queue, so it can compute which part of the screen is wrong now and won't be redrawn soon, and send only that. It makes a long delay harmless. This is the clever part, and it can wait: nothing below prevents it.

## The Mac is the clock

A Mac plays 60.15 ticks per second, as its sound hardware does. The server counts 60. The Mac is faster by 9 ticks per minute, so a reserve of 30 ticks would be **empty after 3 minutes and 24 seconds**, in the middle of a song.

So the server doesn't follow its own clock. The Mac says several times per second which tick it is playing, and the server sends what is needed to stay 30 ticks ahead. This also takes care of pauses, and of the first seconds: the server sends faster until the reserve is full.

## The packets

One kind of packet carries everything. It never has more than 1472 bytes, so Ethernet never splits it.

**From the server**

| Bytes | |
|---|---|
| 4 | `FLMD` |
| 2 | session: changes with each connection, and each jump in the flim |
| 1 | ticks of sound: 0 to 3 |
| 1 | the first one is for this many ticks after the tick below |
| 4 | packet number |
| 4 | tick at which it plays |
| 376 per tick of sound | 6 bytes of header for the sound driver (mode 0, rate 1.0, as in `.flim` files), then 370 samples |
| the rest | picture: one block, for MacFlim's decoders |

With these 6 bytes before each tick, the sound driver can play straight from the packet, as MacFlim does from a block of the flim. The Plus doesn't need them, as it copies the sound to its hardware itself.

**A packet that has room takes the sound of the next ticks**, up to 3 ticks in all. When the picture is quiet, one packet is then enough for 3 ticks. For the minute of Sweet Dreams, 4203 packets became 2909, and the picture is the same. For the same reason, with a small byte rate, the picture waits up to 2 ticks for a fuller packet.

So a tick may have no packet. The Mac knows that nothing is missing when it has a later one, and there is one at least every 3 ticks. A packet with neither sound nor picture is the end of the flim.

A tick can have several packets. Each one can be drawn alone, so losing one only loses a part of the picture. This is how `se30` flims work: an image too big for one packet is sent as several.

With the sound of one tick, a packet has 1080 bytes left for the picture, against 1456 without. What a quiet image doesn't use is left to the next ones, so an image that needs more gets a second packet. The byte rate counts both the sound and the picture.

**From the Mac**, every 6 ticks:

| Bytes | |
|---|---|
| 4 | `FLMR` |
| 2 | session |
| 2 | room for how many more packets, after the last one received |
| 4 | tick being played |
| 4 | last packet received |
| 32 | which of the last 256 packets were received |

The tick is `0xFFFFFFFF` when the user has stopped the flim: the server can then serve the next one at once.

**The list of flims.** `flimstreamer` takes several flims, or folders. Before it says HELLO, the Mac asks for the list:

| Bytes | From the Mac | |
|---|---|---|
| 4 | `FLML` | |
| 2 | version of the protocol: 4 | |
| 2 | the first flim wanted | |

| Bytes | From the server | |
|---|---|---|
| 4 | `FLMC` | |
| 2 | version of the protocol | |
| 2 | how many flims in all | |
| 2 | the first one in this packet | |
| 2 | how many in this packet: 30 at most | |
| 48 per flim | id (4), ticks (4), width (2), height (2), title (1 + 35, a Pascal string) | |

The title is the `title` tag of the flim (see [FORMAT.md](FORMAT.md)), or the name of the file if it has none. The id comes from the name of the file, so it stays the same when other flims are added. HELLO has the id of the flim to play, or 0 for the first one. The server gives the list to anyone, even while it plays a flim to another Mac.

**The posters.** Each flim has one, of 128x86 pixels, that `flimmaker --poster` chooses. It is 1376 bytes, so it fits in one packet. The Mac shows them in a grid: 3 rows of 3 on a 512x342 screen, 4 of 4 on a 640x480 one. It asks for those that are on the screen, three at a time, and again after half a second if nothing comes. The emulated SE shows the first nine in less than half a second:

| Bytes | From the Mac | From the server |
|---|---|---|
| 4 | `FLMP` | `FLMI` |
| 2 | version of the protocol | the same |
| 2 | 0 | 0 |
| 4 | id of the flim | the same |
| 1376 | | the poster, 1 is black. Nothing if the flim has none |

**One rule keeps both sides in agreement:** a packet that arrives after its tick has started is ignored, for ever. So a missing packet whose tick is still to come can be sent again, and one whose tick has passed is lost. The server can tell which from the feedback alone, and knows exactly what is on the screen.

**Lost, or late?** A packet is lost if one sent 3 ticks later has arrived. If nothing newer has arrived, the Mac may only be busy: the server waits for half a second before it sends anything again. The first version didn't make the difference. On a Plus, two busy seconds of a flim were enough: it sent everything twice, and the Plus never recovered.

**Which byte rate?** When packets get lost at random, sending less doesn't help: sending them again is enough. When the link, or the Mac, is too slow, sending less is the only cure. The reserve tells the difference: it only shrinks in the second case. So the server lowers the byte rate by 30% if a packet that is only slow to arrive plays in less than half of the delay, or one that is sent again in less than a quarter. Otherwise, it raises it by 5% every half second. It never goes below 500 bytes per tick, as the sound takes 376.

In a simulator, for the minute of Sweet Dreams with 1456 bytes per tick at most:

| Network | Wrong pixels, before | Now | Ticks without sound, before | Now |
|---|---|---|---|---|
| 5% lost | 0.21% | 0.04% | 0 | 0 |
| 15% lost | 4.38% | 0.05% | 7 | 7 |
| 1000 bytes per tick | 0.90% | 0.48% | 176 | 70 |
| 700 bytes per tick | 1.12% | 0.96% | 146 | 24 |
| 800 bytes per tick, 100 ms, 2% lost, 1 second in reserve | 1.41% | 0.75% | 69 | 174 |

The last one is worse for the sound: on a slow link that also loses packets, a repair often comes too late. To see again when we try the internet.

The `invert` codec isn't used: losing one such packet would leave the whole screen inverted.

## Credits

Like a music channel, the server draws the credits of a flim over its picture: three strips at the bottom left (artist, title, then album, label and year), and a small logo at the top right. They come from the [tags](FORMAT.md) of the flim, and need at least `artist` and `title`.

They show for 8 seconds, twice: 5 seconds after the start, and again until 4 seconds before the end. A short flim shows them once.

The Mac knows nothing about them: they are part of the images it receives. They save bytes overall, because the picture behind the strips no longer has to be sent. Only the opening costs more. Over one minute of Sweet Dreams, at 1,200 bytes per tick, the server sends 3,332 KB with credits and 3,351 KB without, and the picture is slightly more exact.

`flimstreamer --no-credits` leaves them out. The code is in `src/streaming/credits.cpp`, and the letters come from the Jost font (`credits_font.*`, with its own licence).

## Television

T in the grid of TeleFlim asks for flim 0xFFFFFFFF: all the flims of the server, in a random order, without an end. Each one plays once before any plays again.

The server makes a single stream of them (`src/streaming/television.cpp`), so the Mac doesn't know that the flim changed: no connection, no pause. Between two flims, there is a third of a second of black and silence.

The channel is 512x342. Smaller flims play in the middle of the screen, and larger ones aren't on it. The credits show in each flim that has the tags and lasts 17 seconds or more.

Anything that gives images and sound can be on such a stream, without a change on the Mac.

## On the Mac

**The main loop receives, and draws.** It puts packets in the queue, sends feedback, and draws the packets of the current tick.

**An interrupt plays the sound**, once per tick, and counts the ticks. In the first version it also drew. This was too much for a Plus: with a network interrupt on top, it sometimes missed a tick.

**On a Plus**, the hardware reads the 370 samples of a tick one by one, from the start of each screen. A network interrupt often delays ours by 1 ms or more, and the start of the sound was then the one of the tick before: 975 ticks of 3600. So the main loop writes the start of the next tick in advance, once the hardware has read that part of the buffer. The interrupt only writes the rest, and can be 4 to 8 ms late.

**On a Mac II**, the sound driver plays the samples in place, from the packet, and calls us when it is done. It always has two ticks: one that plays, and the next one. So we can be late by a whole tick without harm. The driver is the clock there, not the screen. In the emulator, the 3600 ticks of a minute are exact, for about 58% of the processor.

This suits Sound Manager 2, as on an SE/30 with System 7.0.1.

**With Sound Manager 3**, some Macs click each time a sound ends (#55, #66). So TeleFlim gives the Sound Manager two buffers of one tick that it plays in turn without a stop, as MacFlim does. It asks for two or three ticks in a row, then for none during that time: drawing at that rhythm made half of the images late. So the interrupt of the screen counts the ticks for the picture, and only follows the sound. On the emulated Mac II with System 7.5.3, the 3600 ticks and the last image are exact, even with lost packets. The emulator doesn't imitate the clicks, with either method: only a real Mac can tell that they are gone.

It also answers the question of giving time to the system. While playing, nobody needs it: MacTCP works with interrupts too. TeleFlim already plays without giving any.

**When something is missing**

- One packet: play the rest of the tick, with silence if the sound is missing.
- Nothing left in the reserve, because the network stopped for longer than the delay: pause, wait until the reserve is full again **and has no holes**, and go on from there. Nothing is missed, but the flim ends later. After a cut, new packets can come before the lost ones are sent again: without the second condition, 11 ticks were skipped. With 5% of losses, it makes the pause after a 2-second cut last 3 seconds instead of 1.7.

**Where the packets wait.** We give MacTCP one block of memory per port. `UDPRead` tells us where it put a packet in that block, and `UDPBfrReturn` gives this memory back. We can't choose where a packet goes. So either the packets wait in MacTCP's block until they play, or we copy them. I tried several ways with modified versions of NetSpeed, in the emulator, on 60 packets of 1472 bytes per second, with 30 of them waiting:

| | Processor used, Plus | Mac II | |
|---|---|---|---|
| Nothing kept: the minimum | 43% | 25% | |
| Left in MacTCP's block | 56% | 31% | worse with a longer delay |
| Two blocks and two ports, each one released whole | 53% | 31% | |
| Four ports in turn, 7 or 8 packets waiting in each | 49% | 28% | probably worse with a longer delay |
| One port, `UDPRelease` then `UDPCreate` with another block every 8 packets | 50% | 31% | loses packets |
| **Copied once to our memory** | **53%** | **29%** | the same for any delay |

`UDPRead` gets slower with each packet we haven't given back. Changing the block of a port loses packets, as MacTCP does both calls a little after we make them, and nobody listens in between.

**So we copy each packet once, when it arrives.** The sound driver and the decoders then read it in place. The player only sees a list of packets, so we can try four ports again on a real Plus.

**Cost**, in the emulator, for one minute of a `plus` flim with sound: about 75% of the processor of an SE or a Plus, and 58% of a Mac II, for 50 packets and 55 KB per second. The number of packets counts more than their size: 20 packets less per second, with the same data, save 7% of an SE. The Plus and the SE ask for 1200 bytes per tick: with 1456, and a packet for each tick, a Plus couldn't follow the busiest seconds (98 packets, 85 KB).

**`se30` flims** change much more than `plus` ones, so the picture depends on the byte rate. For one minute of Sweet Dreams:

| Bytes per tick | Wrong pixels | Processor of the emulated Mac II |
|---|---|---|
| 1456 | 6.9% | 62% (10 seconds) |
| **2000** | 4.8% | 73% (10 seconds) |
| 2500 | 3.6% | 85% |
| 3000 | 2.8% | 87% (10 quieter seconds) |
| 6000, as in the flim | 1.2% | too much |

A Mac II asks for 2000, to leave some time for a real network card. `flimstreamer --byterate` changes that, up or down. Asked for 4000, the emulated Mac II pauses once, then the byte rate adapts. The server fills the reserve with at most one more packet per tick: twice the normal speed was too much at the start.

The first versions of TeleFlim and NetSpeed showed too much, by up to 24% on an SE without any packet: they counted the free time in a loop that was shorter than the real one. The table above is from that time: only compare its lines with each other.

## Steps

| | | What you'd see |
|---|---|---|
| 1 | **Done.** New packets, the reserve, drawing at each tick | The same flim, steadier |
| 2 | **Done.** Sound, on the Plus and the Mac II | A music video |
| 3 | **Done.** Sending again, 3 or 4 times in half a second, without lowering the byte rate when the losses are repaired | Hold a key to lose packets: nothing happens |
| 4 | **Done.** More than one packet per tick on average: a Mac II asks for 2000 bytes per tick, instead of 1456 | Better `se30` flims |
| 5 | **Done.** Fewer packets: the sound of several ticks in one. It saves 7% of an SE | Nothing, but real Macs need it more |
| | **Done.** A grid of flims, with their posters | Choose what to watch |
| | **Done.** Credits, and television | Watch without choosing |
| 6 | Urgent repairs, a delay that adapts | A long delay, without its bad side |

## To check early

- **Interrupts blocked by a real network card.** We need ours at every tick. The floppy driver switches interrupts off while it reads, and the driver of a network card could do the same. The emulator can't tell. The last screen of TeleFlim shows the longest time between two ticks, and how many were too late for the sound: more than 8 ms on a Plus, a whole tick on a Mac II. If a tick is missed, a Plus plays the sound of the one before again. What to run on a real Mac: [REAL-MACS.md](../macstream/REAL-MACS.md).
- **Sound Manager 3** (IIsi, LC or Color Classic with a recent System): are the clicks gone? See above.
- **Real Ethernet cards**, above all on a Plus, where they use the SCSI port. They will be slower than in the emulator.

## Decisions

- **Delay:** half a second to start with, as a setting.
- **Old packets:** dropped. `flimplayer` and `flimstreamer` change together.
- **Empty reserve:** pause, as above. The other way is to skip what should have played, as live television does. The server decides what to send next, so a TV mode could do that later without changing the Mac.
- **Packets waiting on the Mac:** copied once.
