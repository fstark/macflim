# Test videos

The videos and flims we test with. They are too big for git: this page has the commands to get or make them again on another machine. Run everything from the root of the repository.

You need `flimmaker` (`cd src && make`), `ffmpeg`, `yt-dlp` and `curl`.

| Folder | Contents | In git |
|---|---|---|
| `samples/` | source videos | only this page |
| `samples/reference/` | official flims, from the web site | no |
| `samples/out/` | flims and disk images made while testing | no |
| `loop-tests/` | small clips for loops and sound | no |

## Sweet Dreams

The main test video, and the key one for the Plus. 1920x1080, 25 fps, 3:34, 55 MB.

Source: https://www.youtube.com/watch?v=qeMFqkcPYcg

    yt-dlp -f 137+140 --merge-output-format mp4 -o samples/Sweet_Dreams.mp4 "https://www.youtube.com/watch?v=qeMFqkcPYcg"

Don't let `flimmaker` download it: it would take a 640x360 version, and the flims would be different.

To check that you have the same video (YouTube may encode it again one day):

    ffmpeg -v error -i samples/Sweet_Dreams.mp4 -map 0 -c copy -f streamhash -hash md5 -

The last two lines, for the video and the sound, should be:

    0,    51330625, 4c28f8f55df32c47d4265b3256aa6eef
    1,     3425036, 36091447489bc55eac41a93c1c232494

### Official flims

Made with flimmaker 2.0.0:

    mkdir -p samples/reference
    for p in plus se se30; do
        curl -L -o samples/reference/SweetDreams-$p.flim https://www.macflim.com/macflim2/samples/SweetDreams-$p.flim
    done

### Encoding it again

With the same options as the official flims. The result isn't identical, as the encoder has changed since.

    mkdir -p samples/out

Plus:

    ./flimmaker samples/Sweet_Dreams.mp4 --profile plus --poster 00:01:56.08 --filters w10k10g1bbsc --dither error --error-bleed 0.9 --flim samples/out/Sweet_Dreams-plus.flim

SE:

    ./flimmaker samples/Sweet_Dreams.mp4 --profile se --poster 00:01:56.08 --filters w10k10g1bbsc --flim samples/out/Sweet_Dreams-se.flim

SE/30:

    ./flimmaker samples/Sweet_Dreams.mp4 --profile se30 --poster 00:01:56.08 --filters w10k10g1bscZ --flim samples/out/Sweet_Dreams-se30.flim

512K:

    ./flimmaker samples/Sweet_Dreams.mp4 --profile 512k --poster 00:01:56.08 --flim samples/out/Sweet_Dreams-512k.flim

Add `--seek 2` for seek points every 2 seconds. The options used for a flim are in its header: `./flimmaker FILE.flim --info`.

## Loop and sound clips

    mkdir -p loop-tests/sound

**land-zoom**: a GIF that loops, 38 images at 20 fps (#61). Source: https://tenor.com/view/land-zoom-island-gif-17674902

    curl -L -o loop-tests/land-zoom.gif https://media1.tenor.com/m/A7uhfk7MAS8AAAAC/land-zoom.gif
    ffmpeg -i loop-tests/land-zoom.gif -c:v libx264 -crf 12 -pix_fmt yuv420p loop-tests/land-zoom.mp4

    for p in 512k plus se30; do
        ./flimmaker loop-tests/land-zoom.mp4 --profile $p --loop true --flim loop-tests/land-zoom-$p.flim --mp4 loop-tests/land-zoom-$p-preview.mp4
    done

**source**: a square that moves, 6 seconds. The colors and the sound change in the middle, so the loop point is easy to see and hear.

    ffmpeg -f lavfi -i "color=black:s=512x342:r=30:d=6" -f lavfi -i "aevalsrc='0.3*sin(2*PI*if(lt(t,3),440,660)*t)':d=6:s=22050" -vf "drawbox=x='mod(t*120,440)':y=135:w=72:h=72:color=white:t=fill:enable='lt(t,3)',drawbox=x=0:y=0:w=iw:h=ih:color=white:t=fill:enable='gte(t,3)',drawbox=x='mod(t*120,440)':y=135:w=72:h=72:color=black:t=fill:enable='gte(t,3)'" -c:v libx264 -pix_fmt yuv420p -c:a aac -shortest loop-tests/source.mp4

    ./flimmaker loop-tests/source.mp4 --loop true --flim loop-tests/loop.flim
    ./flimmaker loop-tests/source.mp4 --flim loop-tests/restart.flim

**tone**: a steady 440 Hz tone on a test pattern, where any click can be heard. 30 seconds, and a 6 second version.

    ffmpeg -f lavfi -i "testsrc2=s=512x342:r=30:d=30" -f lavfi -i "sine=frequency=440:sample_rate=22050:duration=30" -shortest -pix_fmt yuv420p -c:v libx264 -c:a aac loop-tests/sound/tone.mp4
    ffmpeg -i loop-tests/sound/tone.mp4 -t 6 -c copy loop-tests/sound/tone6.mp4

    for p in plus se se30; do
        ./flimmaker loop-tests/sound/tone.mp4 --profile $p --flim loop-tests/sound/tone-$p.flim
    done

## Adding a video

Add here where it comes from, the command to download it (with the exact `yt-dlp -f` format), and the command to encode it.
