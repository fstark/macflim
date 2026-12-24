# Music Video

## Sweet Dreams:

### Source:

https://www.youtube.com/watch?v=qeMFqkcPYcg

### Official encodes (flimmaker 2.0.0, from www.macflim.com/macflim2/samples):

Plus (the key test video for the Plus):

    ./flimmaker samples/Sweet_Dreams.mp4 --profile plus --poster 00:01:56.08 --filters w10k10g1bbsc --dither error --error-bleed 0.9

SE:

    ./flimmaker samples/Sweet_Dreams.mp4 --profile se --poster 00:01:56.08 --filters w10k10g1bbsc

SE/30:

    ./flimmaker samples/Sweet_Dreams.mp4 --profile se30 --poster 00:01:56.08 --filters w10k10g1bscZ

The official flims are in `reference/` (the command line is in each flim's comment, see `flimmaker FILE.flim --info`).
