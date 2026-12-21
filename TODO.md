### TODO

* Co-channel canceller from the gist: start with a button that records the raw IQ to a file, then test the canceller from the simulation offline on a recording of two stations on one frequency, the stronger 6 to 20 dB above the weaker, then port it to C++ at around 400 kHz and add a switch between the strong and the weak station. Mono first, it fails for stereo so far
* Lock onto a station while dragging the spectrum, in two layers. Coarse, in `worker.js` from the averaged spectrum (a new export for it): look within about ±100 kHz of the drag position for a lump of power about 200 kHz wide and tune to its centre of power, keeping it until the drag is about 100 kHz further, so it feels like a magnet and not sticky. Fine, in `webfm.cc`: the mean of the discriminator output over about a second is the carrier offset, as music has no DC, so correct it with a complex mixer before the channel filter, without retuning the tuner and its glitch. That also takes out the crystal error, about 5 kHz at 100 MHz for 50 ppm. The thresholds need a real mouse and real stations
* Tuning stops at 88 MHz, but the band starts at 87.5 MHz in Europe (`mouseMove` in `index.html`)
* The headers of `e4000.js`, `r820t.js` and `rtl2832u.js` still say "JavaScript port of original work", while the README says the drivers were written from scratch, taking only register numbers and values
* The title still says "WebUSB and WebAssembly RTL-SDR Example" instead of webfm
* Remember the gain and the other settings over a reload
