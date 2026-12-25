# Streaming: sound and delay

How streaming works, and the plan for the next steps. The first step is done: see "Steps".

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
| 2 | size of the sound, with its header: 376 or 0 |
| 4 | packet number |
| 4 | tick at which it plays |
| 6 or 0 | header for the sound driver: mode 0, rate 1.0, as in `.flim` files |
| 370 or 0 | sound |
| the rest | picture: one block, for MacFlim's decoders |

With these 6 bytes in place, the sound driver can play straight from the packet, as MacFlim does from a block of the flim. The Plus doesn't need them, as it copies the sound to its hardware itself.

Each tick has at least one packet, even if the picture doesn't change, so the Mac knows how far the server is. A packet with neither sound nor picture is the end of the flim.

A tick can have several packets. Each one can be drawn alone, so losing one only loses a part of the picture. **This is also how `se30` flims will work**: an image too big for one packet is sent as several.

With sound, a packet has 1080 bytes left for the picture, against 1460 today. When an image needs more, a second packet can leave a little earlier, during a quiet moment. That is another use of the reserve.

**From the Mac**, every 6 ticks, and at once when a packet is missing:

| Bytes | |
|---|---|
| 4 | `FLMR` |
| 2 | session |
| 2 | room for how many more packets, after the last one received |
| 4 | tick being played |
| 4 | last packet received |
| 32 | which of the last 256 packets were received |

**One rule keeps both sides in agreement:** a packet that arrives after its tick has started is ignored, for ever. So a missing packet whose tick is still to come can be sent again, and one whose tick has passed is lost. The server can tell which from the feedback alone, and knows exactly what is on the screen.

The `invert` codec isn't used: losing one such packet would leave the whole screen inverted.

## On the Mac

**The main loop only receives.** It puts packets in the queue and sends feedback.

**An interrupt plays**, once per tick: it copies the sound, then draws. This is how MacFlim already works, with its reads from the disk replaced by packets from the network. So we can reuse its playback code, for the Plus and for the other Macs, whose sound driver asks for more when it is ready.

It also answers the question of giving time to the system. While playing, nobody needs it: MacTCP works with interrupts too. TeleFlim already plays without giving any.

**When something is missing**

- One packet: play the rest of the tick, with silence if the sound is missing.
- Nothing left in the reserve, because the network stopped for longer than the delay: pause, wait until the reserve is full again, and go on from there. Nothing is missed, but the flim ends later.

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

**Cost on a Plus.** TeleFlim uses 57% of the processor today. Copying the sound takes 4%, receiving it about 2%, and copying the packets up to 8%, so I expect about 70%.

## Steps

| | | What you'd see |
|---|---|---|
| 1 | **Done.** New packets, the reserve, drawing at each tick | The same flim, steadier |
| 2 | Sound, on the Plus then the Mac II | A music video |
| 3 | Sending again: works, but only once or twice in half a second. Ask at once when a packet is missing. Lower the byte rate less: with 5% of losses, all repaired, it fell from 1456 to 280 in a minute | Hold a key to lose packets: nothing happens |
| 4 | Several packets per tick: works for images that last several ticks. Allow more than one packet per tick on average | Better `se30` flims |
| 5 | Urgent repairs, a delay that adapts | A long delay, without its bad side |

## To check early

- **The sound on a Plus** must be copied right after the screen starts a new frame. A network interrupt at that moment would delay it, and make a click. maxivmac can record the sound, so we can compare it with the flim, sample by sample.
- **Real Ethernet cards**, above all on a Plus, where they use the SCSI port. They will be slower than in the emulator.

## Decisions

- **Delay:** half a second to start with, as a setting.
- **Old packets:** dropped. `flimplayer` and `flimstreamer` change together.
- **Empty reserve:** pause, as above. The other way is to skip what should have played, as live television does. The server decides what to send next, so a TV mode could do that later without changing the Mac.
- **Packets waiting on the Mac:** copied once.
