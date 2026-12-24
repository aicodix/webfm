# WebUSB and WebAssembly RTL-SDR Example

FM radio receiver for RTL-SDR dongles that runs in the browser: stereo and mono
WFM, mono NFM, I/Q scope, spectrum and spectrogram.

Supported tuners: Elonics E4000 and Rafael Micro R820T.

Try it here: <https://aicodix.github.io/webfm/>

## Tuning

The RF spectrum shows the 2.4 MHz the dongle receives, around its centre,
and the station as a faint rectangle, as wide as the IF filter, with a line
at its frequency. The dongle and the station are tuned separately:

- Drag the rectangle, in the spectrum or the waterfall, to tune. The station
  follows the mouse, and once it would leave the band, the dongle jumps to
  the stable centre nearest to it.
- Drag anywhere else to move the dongle beside the station, from one stable
  centre to the next. The station stays, with its RDS and stereo, and the
  dongle only goes as far as the station stays in its band, so the
  rectangle stops at the edge until the mouse is back in range.
- Typing a frequency, the &minus; and + buttons, the arrow keys, the mouse
  wheel over the spectrum and the favorites tune the station. Within the
  band, the dongle stays where it is, otherwise it goes to the stable centre
  nearest to the station.

The tuner button shows where the dongle is and how far the station is from
it.

Why: a strong station outside the 2.4 MHz still reaches the tuner's mixer,
as its preselection rolls off slowly, and what the mixer and the IF stage
make of it can land on a weak station. With the dongle on 103.8 MHz at full
gain, a station 2.6 MHz above was there at 104.45 MHz, clean but with three
times its deviation: the third harmonic of where it fell in the IF. Its
audio was in the station on 103.8 MHz too. Where such products land
depends on where the dongle is, so moving the dongle beside the station,
while listening, finds a centre where they fall elsewhere. Less gain helps
as well, as the third harmonic falls by 3 dB for every dB less.

Stable centres are where the tuner's oscillator needs little or no
fraction, so it is as clean as its crystal, without the spurs of a long
pattern of its sigma-delta modulator. The steps setting chooses how many
bits of a fraction it may have:

| Steps | R820T | E4000 |
|-------|-------|-------|
| whole | 1.8 MHz, the sigma-delta modulator off | 0.9 MHz |
| 1/2   | 900 kHz  | 450 kHz  |
| 1/4   | 450 kHz  | 225 kHz  |
| 1/8   | 225 kHz  | 112.5 kHz |
| 1/16  | 112.5 kHz | 56.25 kHz |

The default is 1/8. Above about 107 MHz the R820T's mixer divider halves,
and so does the number of its centres. The E4000 has no IF, so close to its
centre there is the DC of the mixer: the finer its steps, the closer a
station can end up to it when the dongle goes to the nearest centre.

## Build

Needs Clang and LLD with the WebAssembly target, the
[aicodix DSP library](https://github.com/aicodix/dsp) in `~/dsp` and the
[aicodix code library](https://github.com/aicodix/code) in `~/code`,
for the ordered statistics decoder of RDS:

```
git clone https://github.com/aicodix/dsp.git ~/dsp
git clone https://github.com/aicodix/code.git ~/code
make
```

Use `make DSP=/path/to/dsp CODE=/path/to/code` if the libraries are somewhere else.

The module is built with `-nostdlib`, so [quirks.hh](quirks.hh) and
[quirks/](quirks/) provide the few functions and headers the libraries need. [webfm.hh](webfm.hh) shows how functions
are exported to JavaScript. To read the generated code, build
[WABT](https://github.com/WebAssembly/wabt) and run:

```
wasm2wat webfm.wasm
```

## Version

The footer shows a fingerprint of the files the page runs from, as GitHub
Pages serves the files without a build step. In a checkout:

```
node version.mjs            # the fingerprint of the files as they are here
node version.mjs 3f9a1c2b   # the commits whose files have that fingerprint
make check                  # checks version.js against version.mjs
```

## Structure

- `index.html`: the controls, nothing else runs on the page itself
- `worker.js`: owns the dongle, the WebAssembly module and the canvases. The
  dongle is only tuned to centres where the tuner's oscillator needs a
  fraction of few bits, or none, as the steps setting allows: without one
  every 1.8 MHz with the R820T and 0.9 MHz with the E4000, with 1/8 every
  225 and 112.5 kHz. The module shifts the station from there, so tuning
  within the band moves only the shift
- `audio.js`: an audio worklet that plays the samples and follows the clock
  drift between the dongle and the sound card
- `e4000.js`, `r820t.js`, `rtl2832u.js`: tuner and USB drivers
- `rds.js`: block sync and the groups of RDS, with the module decoding every
  block from its soft bits and from what is known already: the PI, which it
  looks for in blocks A and C', and TP and PTY in block B. The segments of
  the name and the text are also decoded from their repeats added up
- `version.js`, `blake2s.js`: the fingerprint shown in the footer

They only talk through messages, so no `SharedArrayBuffer` and no special
HTTP headers are needed.

The page loads the committed `webfm.wasm`, so commit it again after changing
`webfm.cc`.

## Run

WebUSB needs a browser that supports it, such as Chrome, and a page served
from HTTPS or localhost:

```
python3 -m http.server
```

Open <http://localhost:8000/>, click "Connect" and drag the spectrum to tune.
Disconnect before leaving the page.

## Credits

The tuner and USB drivers were written from scratch in JavaScript. Register
numbers and values were taken from
[osmocom rtl-sdr](https://github.com/osmocom/rtl-sdr), the Linux kernel drivers
and [Google's Radio Receiver](https://github.com/google/radioreceiver).

See [LICENSE](LICENSE) for the license.
