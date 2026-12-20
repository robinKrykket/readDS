# readDS

<img src="docs/banner.png" alt="readDS banner: an open book in a ring and angular neon blue lettering on black" width="512">

An audiobook player for the Nintendo 3DS, held sideways like a book. The left screen shows the
cover, the right (touch) screen is the menu. Dark interface with a neon blue glow.

| Home | Bookshelf |
| --- | --- |
| ![Home: cover carousel on the left, Continue card on the right](docs/screenshots/home.png) | ![Bookshelf with a book selected and previewed](docs/screenshots/shelf.png) |

| Player | Chapters |
| --- | --- |
| ![Player with progress ring, waveform scrubber and transport](docs/screenshots/player.png) | ![Chapter list with percent listened](docs/screenshots/chapters.png) |

| Playback speed | Settings |
| --- | --- |
| ![Playback speed slider](docs/screenshots/speed.png) | ![Settings](docs/screenshots/settings.png) |

*Each picture shows both screens as held: artwork on the left, touch menu on the right.
Screenshots come from the desktop preview harness (see [Tests](#tests)) with made-up covers; it
uses a different font and renderer from the console, so details differ slightly on a real 3DS.*

## Status

Built and exercised on a desktop only so far (see [Tests](#tests)). The audio engine is taken
from StreetCast, which plays on real hardware. Three things are new and have **not yet run on a
console**: the sideways drawing and touch mapping, cover textures, the chapter hand-off, and faster playback
(which also costs extra processor time, so listen for stutter at 2x on an original 3DS).
If covers appear upside down or the picture is turned the wrong way, that is where to look
(`gfx_image_new` and `gfx3ds_portrait` in `source/gfx_3ds.c`).

## Installing

You need a 3DS with custom firmware (Luma3DS) and the Homebrew Launcher.

### Option 1: scan the QR code with FBI

<img src="docs/qr-install.png" alt="QR code that installs readDS through FBI" width="260">

1. Connect the 3DS to Wi-Fi and open **FBI**.
2. Choose **Remote Install > Scan QR Code** and point the camera at the code above.
3. Confirm the install. FBI installs [`readDS.cia`](https://raw.githubusercontent.com/robinKrykket/readDS/main/readDS.cia) as a title.
4. Start readDS from the HOME menu, where it has its own banner and chime.

Scanning again later updates readDS to the newest build. If you also have an older
`readDS.3dsx` on the SD card, it still works from the Homebrew Launcher; delete it if you
don't want two copies.

### Option 2: copy the file yourself (Homebrew Launcher)

1. Download [`readDS.3dsx`](https://raw.githubusercontent.com/robinKrykket/readDS/main/readDS.3dsx).
2. Copy it to the `/3ds/` folder on the SD card.
3. Start it from the Homebrew Launcher.

## Putting books on the SD card

```
/audiobooks/
  The Hobbit/
    01 - An Unexpected Party.mp3
    02 - Roast Mutton.mp3
    cover.jpg
```

- One folder per book; the folder name is the title.
- One MP3 per chapter (MP3 only). The chapter's name is the file name without `.mp3`.
  Chapters play in natural name order, so `Chapter 2` comes before `Chapter 10`.
- The first `.jpg` / `.jpeg` in the folder is the cover. Keep it under about 1700 x 1700
  pixels; bigger pictures (and books with none) get a plain placeholder with the title.
- The first time a cover is seen it is decoded and cached, which takes a moment per book.

## Using it

Hold the console turned a quarter turn anticlockwise, top screen on the left.

| Input | Action |
| --- | --- |
| Tap | Select |
| Tap a book, then tap it again | Preview it on the left screen, then open it |
| Press and hold a book | Mark as finished / Start over |
| Drag | Scroll; scrub along the waveform |
| Speed button (under the chapters button in the player) | Playback speed, 1x to 2x: a slider in 0.05x steps, plus 1x / 1.25x / 1.5x / 2x. The pitch stays the same |
| Speaker button (under the speed button) | Volume boost, 100% to 200%, for quiet recordings: the same slider and shortcuts. Loud peaks are rounded off rather than clipped |
| L / R tap | Skip back / forward (30 s by default). **Off until turned on in Settings** |
| Hold L 3 s | Start of the chapter, or the previous chapter when already at the start |
| Hold R 5 s | Next chapter |
| START or SELECT | Quit (the position is saved) |

With nothing playing, the left screen cycles through your books every 3 seconds, most recently
played first. Listening with the lid closed works through headphones, as in StreetCast.

Settings: L / R while open (off by default), skip lengths, L + R while closed (no function,
scrub and skip, or L and R pressed together as play-pause; a console paused this way stays awake
so the same squeeze can start it again, until the lid opens or auto shutoff fires), auto shutoff (15 min to
2 h after the lid closes), stop at end of chapter, rewind 10 s on resuming after 5 minutes,
and a left-handed grip that flips both screens.

Sound needs the DSP firmware dump at `/3ds/dspfirm.cdc` (Rosalina menu > Miscellaneous
options > Dump DSP firmware).

## Where things are kept

`/3ds/readDS/` on the SD card: `state.tsv` (position in every chapter, current chapter and last
played time per book), `settings.txt`, and `covers/` (cached cover pictures; safe to delete).

## Building

devkitPro with `3ds-dev` and `3ds-mpg123`, then `make`. This produces `readDS.3dsx`; copy it
to `/3ds/` on the SD card and start it from the Homebrew Launcher.
`make cia` also packages `readDS.cia` (the installable title with the banner and chime in `cia/`);
it needs `makerom` and `bannertool` on the PATH.

| File | Role |
| --- | --- |
| `source/main.c` | Start-up, main loop, screen rotation, lid / sleep / backlight policy |
| `source/app.c` | Screens and app logic |
| `source/ui.c` | Glow, ring, waveform, text layout, icons |
| `source/gfx_3ds.c` | citro2d drawing backend, textures |
| `source/player.c`, `decoder.c` | Audio thread (NDSP) and MP3 decoding (mpg123) |
| `source/stretch.c` | Faster playback without changing pitch; volume boost |
| `source/store.c` | Library scan, saved positions, settings |
| `source/art.c` | Cover decoding (stb_image), scaling, blur, cache, background worker |

## Tests

`tests/preview.sh` (macOS) builds a made-up library with generated covers, runs the real app
logic, library scan and cover pipeline with a CoreGraphics renderer and a simulated audio
player, checks behaviour (resume, chapter hand-off, L / R holds, auto shutoff, finishing a
book) and writes screenshots to `tests/out/shots/`. `--one` and `--none` cover a single-book
and an empty library. `tests/stretch_test.c` checks the speed-up code (length, pitch, no clicks).

## Credits

Built on [libctru](https://github.com/devkitPro/libctru), citro2d / citro3d,
[mpg123](https://www.mpg123.de) and [stb_image](https://github.com/nothings/stb).
readDS is an unofficial homebrew project and is not affiliated with or endorsed by Nintendo.
