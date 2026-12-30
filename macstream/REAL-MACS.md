# Streaming to a real Mac: what to run, what to note

For an SE or an SE/30 with an Ethernet card. "The computer" is the modern one, which runs the servers. Only tested in an emulator so far, with System 7.0.1 and 7.5.3, MacTCP 2.0.6 and 4 MB of memory or more.

## Before

On the computer, at the root of macflim:

```
make -C src && make -C src tools
./flimmaker samples/Sweet_Dreams.mp4 --from 40 --duration 60 --profile plus --flim sweet.flim
./flimmaker samples/Sweet_Dreams.mp4 --from 55 --duration 10 --profile se30 --flim se30.flim
macstream/disk.sh            # makes release/build/MacFlim Streaming.dsk (800K)
ipconfig getifaddr en0       # the address of the computer (en0 may be another name)
```

**Firewall** (macOS): in System Settings > Network > Firewall > Options, "Python" must be allowed to receive connections, for NetSpeed. For `flimstreamer`, macOS should ask the first time: Allow.

On the Mac:

1. In the MacTCP control panel, choose Ethernet. Then More: address given manually, on the same network as the computer and not used by anything else. Restart.
2. Copy NetSpeed and TeleFlim to the hard disk. They remember the address of the server, so they must not run from a locked disk.

## 1. Does the network work? NetSpeed

On the computer:

```
python3 tests/netspeed/net_speed.py 978:60 1472:60 1472:75 1472:120
```

Then open NetSpeed on the Mac. Type the address of the computer, and Return. The test takes 20 seconds, and the results are on the computer. Copy them all.

| Size, packets per second | Lost, emulator | Processor, emulated SE | Processor, emulated Mac II |
|---|---|---|---|
| 978, 60 | 0% | 34% | 17% |
| 1472, 60 | 0% | 37% | 18% |
| 1472, 75 | 0% | 47% | 23% |
| 1472, 120 | 0% | 77% | 37% |

A real card costs more. **On an SE, the first two lines decide:** TeleFlim needs about 40% more for the picture and the sound.

If nothing happens:

- NetSpeed shows the address of the Mac. If there is none, or a strange one, the problem is in MacTCP.
- Try `ping` with that address, from the computer. If it answers, the problem is the firewall, or the address typed on the Mac.

## 2. Does it play? TeleFlim

On the computer. Leave it running: it serves one Mac after the other, and shows the address of each. Ctrl-C stops it.

```
./flimstreamer sweet.flim
```

Open TeleFlim on the Mac, type the address, and Return. It plays one minute. Take a photo of the last screen. A click then shows the posters of the flims: Return plays again, and ⌘Q quits.

With several flims, or a folder, TeleFlim starts with their posters: `./flimstreamer sweet.flim se30.flim`. Choose with the arrows and Return, or with a click, then a second one to play. T plays them all, one after the other, until a click. Typing digits there changes the address of the server.

TeleFlim and `flimstreamer` must come from the same version of macflim: if TeleFlim doesn't find the server, make the disk again.

| Last screen | Emulated SE | Emulated Mac II |
|---|---|---|
| Pauses | 0 | 0 |
| Late images | 75 | 0 |
| Processor used | 75% | 58% |
| Longest time between two ticks | 20 to 22 ms | 20 ms |
| Very late | 0 | 0 |

**The longest time between two ticks is the number we want most.** It says whether the network card blocks our interrupts. On an SE, the sound suffers from about 24 ms, and on an SE/30 from about 33 ms.

Listen for: clicks, echoes (the same tick twice), holes. Look for: a picture that stays wrong, or tears.

On an SE/30, also play `se30.flim`. The emulated Mac II uses 73% of its processor. The picture is better with more bytes per tick, so try how far the SE/30 can go: `./flimstreamer --byterate 2500 se30.flim`, then 3000. The normal value there is 2000. The highest one without pauses, and with few late images, is worth noting.

If the SE can't follow, try fewer bytes: `./flimstreamer --byterate 800 sweet.flim`. The normal value there is 1200. The emulated SE then uses about 60% of its processor instead of 75%, but the picture is less exact.

## To note for each Mac

- Model, memory, System, card, and the version of MacTCP
- The results of NetSpeed
- A photo of the last screen of TeleFlim, for each flim
- What you heard and saw

On a IIsi, LC or Color Classic: set the monitor to black and white first. With Sound Manager 3 (System 7.5 has it), TeleFlim plays the sound in another way, to avoid clicks. Do you hear any?
