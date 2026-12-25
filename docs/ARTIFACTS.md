# Commands to look for artifacts

Command lines used to see specific artifacts, and to choose the settings of the profiles. They come from the old `docs/TODO.md` (2022, last version in commit c0f1af3), translated to today's options. **To sort:** keep the useful ones, delete the others.

Run them from the root of the repository. [samples/README.md](../samples/README.md) says how to get `Sweet_Dreams.mp4`. Fred has the other videos at home. Don't run two commands with `--gif` at the same time, they use the same temporary files.

## Stability

`--error-stability` says how much a dot resists changing.

**Annie's face, `perfect`.** At 0.5, some leftover pixels around her face when she moves, but no crawling pixels around it.

```
for s in 0.5 0.3 0.2 0.0; do ./flimmaker samples/Sweet_Dreams.mp4 --profile perfect --bars false --filters Zk10w20g1bbsc --error-stability $s --from 52 --duration 5 --gif stability-1-$s.gif; done
```

**Annie's hand, `plus`.** Here stability saves bytes, and the result is closer to the video. When it's low, the encoder gives up and copies lines, which doesn't help.

```
for s in 0.5 0.3 0.2 0.0; do ./flimmaker samples/Sweet_Dreams.mp4 --profile plus --dither error --error-algorithm floyd --bars false --filters Zk10w20g1bbsc --error-stability $s --from 52 --duration 5 --gif stability-2-$s.gif; done
```

**Same, with z32 alone.**

```
for s in 0.5 0.3 0.2 0.0; do ./flimmaker samples/Sweet_Dreams.mp4 --profile plus --dither error --error-algorithm floyd --bars false --filters Zk10w20g1bbsc --error-stability $s --from 52 --duration 5 --gif stability-3-$s.gif --codec z32; done
```

**Every Breath You Take.** Compare the frame of the window, and the reflection of the drummer at the bottom.

```
for s in 0.5 0.3 0.2 0.0; do ./flimmaker everybreath.mp4 --profile perfect --bars false --filters Zg1bbsc --error-stability $s --from 2:2 --duration 5 --gif stability-4-$s.gif; done
for s in 0.5 0.3 0.2 0.0; do ./flimmaker everybreath.mp4 --profile plus --bars false --filters Zg1bbsc --error-stability $s --from 2:2 --duration 5 --dither error --error-algorithm floyd --gif stability-5-$s.gif; done
for s in 0.5 0.3 0.2 0.0; do ./flimmaker everybreath.mp4 --profile perfect --bars false --filters Zk10w20g1bbsc --error-stability $s --from 2:2 --duration 5 --dither error --error-algorithm floyd --gif stability-6-$s.gif; done
for s in 0.5 0.3 0.2 0.0; do ./flimmaker everybreath.mp4 --profile plus --bars false --filters Zk10w20g1bbsc --error-stability $s --from 2:2 --duration 5 --dither error --error-algorithm floyd --gif stability-7-$s.gif; done
```

## Many transitions

```
./flimmaker samples/Sweet_Dreams.mp4 --profile plus --bars false --from 1:27 --duration 5 --filters Zk10w20g1bbsqc --dither error --error-algorithm floyd --gif transitions.gif
```

## Profiles, filters and dithering, on the same 5 seconds

```
./flimmaker samples/Sweet_Dreams.mp4 --profile plus --from 55 --duration 5 --gif compare-1.gif
./flimmaker samples/Sweet_Dreams.mp4 --profile plus --bars false --filters Zk10w20g1bbsc --from 55 --duration 5 --gif compare-2.gif
./flimmaker samples/Sweet_Dreams.mp4 --profile plus --bars false --filters Zk10w20g1bbsc --dither error --error-algorithm floyd --from 55 --duration 5 --gif compare-3.gif
./flimmaker samples/Sweet_Dreams.mp4 --profile se --bars false --filters Zk10w20g1bbsc --from 55 --duration 5 --gif compare-4.gif
./flimmaker samples/Sweet_Dreams.mp4 --profile se30 --bars false --from 55 --duration 5 --gif compare-5.gif
./flimmaker samples/Sweet_Dreams.mp4 --profile se30 --bars false --filters Zk10w20g1bbsc --from 55 --duration 5 --gif compare-6.gif
```

## One codec alone

To see what each codec does: `z32`, `lines`, `invert` or `null`. Add `--watermark auto` to see which one was used for each frame.

```
./flimmaker gangnam-style.mp4 --duration 20 --codec z32 --mp4 codec.mp4
```

## Settings used for complete flims

```
./flimmaker samples/Sweet_Dreams.mp4 --profile plus --dither ordered --bars false --filters Zzk10w20g1bbsc --flim sweet-dreams-plus-ordered.flim --mp4 sweet-dreams-plus-ordered.mp4
./flimmaker samples/Sweet_Dreams.mp4 --profile plus --bars false --filters Z24k8w8gbbsc --mp4 sweet-dreams-plus-z24.mp4
./flimmaker samples/Sweet_Dreams.mp4 --profile plus --dither error --error-algorithm floyd --error-bleed 0.88 --error-bidi true --filters k1gbbsc --bars false --flim sweet-dreams-plus-floyd.flim --mp4 sweet-dreams-plus-floyd.mp4
./flimmaker samples/Sweet_Dreams.mp4 --profile se --bars false --filters Zzk10w20g1bbsc --flim sweet-dreams-se.flim --mp4 sweet-dreams-se.mp4
./flimmaker gangnam-style.mp4 --profile se --bars false --filters w10k10gsc --flim gangnam-style-se.flim --mp4 gangnam-style-se.mp4
./flimmaker everybreath.mp4 --profile se --bars false --filters w3k10gsc --flim everybreath-se.flim --mp4 everybreath-se.mp4
./flimmaker billiejean.mp4 --profile plus --byterate 1500 --error-stability 0.5 --fps-ratio 2 --group false --bars true --dither error --error-algorithm floyd --filters w10k10g2bszzq --codec null --codec z32 --flim billiejean-plus.flim --mp4 billiejean-plus.mp4
./flimmaker badapple.mp4 --from 0 --duration 3600 --bars false --filters k20w20c --mp4 badapple-se30.mp4
./flimmaker matrix.mp4 --profile se30 --from 01:46:27 --duration 10 --flim bullet.flim --mp4 bullet.mp4
./flimmaker ipodad1.mp4 --dither ordered --filters w10k10bsq5c --bars false --flim ipodad1.flim --mp4 ipodad1-preview.mp4
./flimmaker ipodad1.mp4 --profile plus --dither ordered --filters w10k10bsq5c --bars true --flim ipodad1-plus.flim
```

The picture of the README:

```
./flimmaker ipodad1.mp4 --profile perfect --from 9.8 --duration 2 --dither ordered --filters g0.8q5c --gif assets/macflim.gif
```
