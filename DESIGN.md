# The signal path

How [webfm.cc](webfm.cc) gets from the samples of the dongle to audio, RDS and
the pictures, and why the numbers are what they are.

The idea: be linear for as long as possible, with long filters of linear phase,
and do all the filtering by fast convolution. Only the FM demodulator is
nonlinear, so there are two forward FFTs, one before it and one after it, and
everything else takes its bins from one of them.

```
dongle, 2.4 MHz, 8 bit I/Q, blocks of 32768
  |
FFT of 40960, a hop of 32768
  |-- power of the bins ----------------------> RF spectrum, waterfall
  |-- bins around the station, 100 kHz --> inverse FFT of 5120 --> demodulator --> real
  '-- the same bins, but 130 kHz --------> inverse FFT of 5120 --> demodulator --> imaginary
                                                                                      |
300 kHz, both demodulators as one complex signal <------------------------------------'
  |
FFT of 6000, a hop of 3000, 50 Hz per bin
  |-- real part
  |     |-- bins 0 to 360 -------> inverse FFT of 960 or 882 --> L+R
  |     |-- bin 380 -------------> phase of the pilot
  |     '-- bins 760 +- 360 -----> inverse FFT of 960 or 882 --> L-R and its noise
  '-- imaginary part
        |-- bins 0 to 2048 ------> multiplex spectrum
        |-- bin 380 -------------> phase of the pilot
        '-- bins 1140 +- 47 -----> inverse FFT of 380 --> RDS, 16 samples per bit
```

## Fast convolution

A product in frequency is a convolution in time, but one that goes around in a
circle: what a filter would reach before the start of the block, it takes from
the end. So the blocks overlap, and what the circle spoiled is thrown away
(overlap-save). A filter may be as long as the overlap, and as only the bins
that pass are taken, a short inverse FFT comes out at a lower rate right away:
filter, mixer and decimator in one.

- A shift by a whole number of bins needs no oscillator. But the bin has turned
  by some angle from one hop to the next, and that has to be put back, unless it
  is a whole number of turns.
- Any response goes, as long as its impulse response fits in the overlap: the
  exact curve of an RC, or a matched filter.

## The first FFT, 2.4 MHz

| | |
|---|---|
| FFT | 40960, 58.6 Hz per bin |
| hop | 32768, one block from the dongle, 13.7 ms |
| overlap | 8192, 3.4 ms |
| inverse FFT | 5120, an eighth, so 300 kHz |

The station's filters have 601 taps at 2.4 MHz, flat to 100 kHz for the audio
(25 kHz with NFM) and 80 dB down 20 kHz further. The second one is flat to 130
kHz, for the multiplex and RDS, whatever the audio uses.

The station is taken from the closest bin, so it is up to 29 Hz off. That is only
a small DC after the demodulator, far less than what the carriers are off anyway,
and the DC is removed at the end. A shift by one bin turns by 8/10 per hop, so
`front_turn` counts tenths of a turn, and the oscillator goes on without a jump,
even when tuning.

### RF spectrum

1024 pixels of exactly 40 bins, 2.3 kHz. Each pixel is the mean power behind a
filter of its own. By Parseval that is the power of the bins, weighted by the
response of the filter, with no need to go back to time.

One catch: the power counts everything, also what the circle spoiled and the
stations throw away. The end of the block meets its start there, and that jump
leaks everywhere: a tone was only 25 dB down one pixel beside it. So the block
fades in and out over the overlaps, with fades whose powers add up to one for
two blocks, so every sample counts the same. The stations need the bins without
the fades, so they are done after the FFT, as a convolution of the bins with
the spectrum of the fades. That one is real and so short that 8 bins to each
side are enough for 80 dB.

A plain Hann window over the block would be three bins only, but the overlap is
just a fifth, and a short burst between two blocks would almost disappear.

## The demodulators

The phase from each sample to the next, by its real angle, as at 300 kHz it can
be a quarter of a turn. The difference is the mean of the frequency between the
samples, which loses 0.5 dB at 53 kHz, and five taps make it flat again.

This is also where the noise gets its colour: 6 dB more per octave, so L-R has
much more of it than L+R. What falls into the audio no linear filter can tell
from the music, so with a weak station only a better antenna helps.

## The second FFT, 300 kHz

Its size is chosen for the pilot:

| | |
|---|---|
| FFT | 6000, 50 Hz per bin |
| hop | 3000, 10 ms, 190 cycles of the pilot |
| pilot, 19 kHz | bin 380 |
| L-R, 38 kHz | bin 760 |
| RDS, 57 kHz | bin 1140 |

So the pilot and all its harmonics are on a bin, and they stand still from hop
to hop. Taking L-R down is only a matter of where to take the bins from.

The hop also fits the rates of the sound cards: 10 ms are 480 samples at 48 kHz
and 441 at 44.1 kHz, with inverse FFTs of twice that. For two and four times
those rates, the same inverse FFT is done again for the samples in between, with
the bins turned by a part of a sample. For any other rate, the page asks for
48 kHz and the browser converts.

The blocks of the first FFT give 4096 samples and the hop takes 3000, so
sometimes one and sometimes two are done per block. `audio.js` evens that out.

Both demodulators go through the one complex FFT, as its real and imaginary
part. The spectrum of a real signal is symmetric, so `audio_split()` takes them
apart again.

### Pilot

Its phase is read off the bin, there is no loop. A Hann window, here fine with
an overlap of a half and only three bins, keeps the audio out. The pilot is never
exactly at 19 kHz, by the station and by the crystal of the dongle, so it turns a
little from hop to hop. That is a mean over half a second, and along it the phase
is smoothed over a few hops. Within a hop, L-R is turned along by the same.

It is right from the first block on, and separation is above 80 dB in the
simulation, also with the pilot 5 Hz off.

### L+R and L-R

One response for both: the lowpass, flat to 15 kHz and 80 dB down from 18 kHz
on, times the de-emphasis, exactly the RC of the radios. A one-pole filter at
the rate of the sound card has up to 1.7 dB too much at 15 kHz.

L-R is on the sine of 38 kHz, so what comes out in quadrature is only noise, as
much as there is in L-R. The auto blend uses that.

### RDS

19 kHz are 16 samples per bit of 1187.5 bit/s, and 190 per hop. The response is
the matched filter for the symbols as the standard shapes them, a biphase pair
of impulses through half a cosine up to 2375 Hz: it takes the least noise and no
bit reaches into the next one.

Its carrier is the cube of the pilot, if the station locks them together, and
else a Costas loop. Early-late timing and soft bits follow, and `rds.js` and the
decoder take it from there.

### Multiplex spectrum

1024 pixels of two bins, 100 Hz each, to 102.4 kHz. A pixel takes the bin in its
middle and half of the two beside it. The pilot, 38 kHz and RDS are in the
middle of their pixels.

## What stays in time

- The demodulators, as they are not linear.
- Removing the DC, the auto blend and the meter for the pilot, as they are slow
  and cost nothing.
- The Costas loop and the timing of RDS, as they are feedback.

## Changing the numbers

- `FRONT_BINS` must be a multiple of `BINS`, and of `DECIMATE`. The tenths in
  `front_turn` come from the hop being 8/10 of the FFT.
- `AUDIO_BINS` must put 19 kHz on a bin and `AUDIO_HOP` must be whole cycles of
  the pilot and whole samples at the sound card. At 300 kHz that leaves
  multiples of 3000 for the hop.
- An impulse response, with the de-emphasis, must fit in the overlap.
- The FFTs are templates, so each size makes the module larger.

## Tried and left out

- Separate stereo widths for the treble and the rest, so a weak station hisses
  less and stays wide below: it does take 10 dB off the hiss, but it sounds
  unnatural.
- Moving the dongle by itself, away from the spike of its DC: where the dongle
  is, is up to the operator.
