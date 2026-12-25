/*
WebUSB and WebAssembly RTL-SDR Example

Copyright 2019 Ahmet Inan <inan@aicodix.de>
*/

#include "quirks.hh"
#include "atan2.hh"
#include "complex.hh"
#include "webfm.hh"
#include "log2.hh"
#include "fft.hh"
#include "ema.hh"
#include "fmd.hh"
#include "biquad.hh"
#include "window.hh"
#include "filter.hh"
#include "movext.hh"
#include "osd.hh"

typedef DSP::Complex<float> cmplx;

static const int SAMPLES = 32768;
static const int BINS = 1024;
static const int INPUT = 32768;
unsigned char buffer[2 * INPUT];
cmplx samples[SAMPLES];
float dB_rf[BINS];

// The station goes from the dongle's rate to an eighth of it, 300 kHz, by fast
// convolution: one FFT over the block and OVERLAP samples before it, of which
// only the bins around the station are taken, times a filter, and a short FFT
// back. So the filter can be long, with a linear phase, which the distortion of
// FM needs, and steep against the stations beside it, and costs nothing more.
static const int DECIMATE = 8;
static const int OVERLAP = INPUT / 4;
static const int FRONT_BINS = INPUT + OVERLAP;
static const int STATION_BINS = FRONT_BINS / DECIMATE;
static const int STATION = INPUT / DECIMATE;
DSP::FastFourierTransform<FRONT_BINS, cmplx, -1> front_fwd;
DSP::FastFourierTransform<STATION_BINS, cmplx, 1> front_bwd;
// the end of the block before, then this block
cmplx front_hist[FRONT_BINS];
cmplx station_freq[STATION_BINS], station_time[STATION_BINS];

// The RF spectrum comes from the same FFT: each pixel is the mean power behind a
// filter of its own, which by Parseval is the power of the bins, weighted by the
// filter's response, without going back to time. The bins alone would see the
// block as going around in a circle, and the jump from its end to its start
// leaks everywhere. So the block has to fade in and out over the overlaps, and
// as the powers of the fades of two blocks add up to one, every sample counts
// the same. The stations need the bins without the fades, so they are done after
// the FFT: a product in time is a convolution in frequency, and as the fades are
// smooth, FADE_REACH bins to each side are enough for 80 dB.
static const int PIXEL_BINS = FRONT_BINS / BINS;
static_assert(PIXEL_BINS * BINS == FRONT_BINS, "a pixel must be a whole number of bins");
static const int FADE_REACH = 8;
float fade_freq[FADE_REACH + 1];
// Hann times a sinc with its cutoff half a pixel away: 6 dB down at the border
// to the next pixel, 60 dB at its middle and 80 dB half a pixel further
static const int PIXEL_TAPS = 8 * BINS, PIXEL_REACH = 3 * PIXEL_BINS / 2;
float pixel_weight[2 * PIXEL_REACH + 1];
// the power of the bins, from the lowest frequency to the highest, and with
// room at both ends for what goes around, as the bins themselves
float bin_power[FRONT_BINS + 2 * PIXEL_REACH];
cmplx front_ring[FRONT_BINS + 2 * FADE_REACH];
cmplx *const front_freq = front_ring + FADE_REACH;

bool show_rainbow = true;
int draw_color = 0;
int cur_irate = 0;
// after the front end, where the demodulators run
int cur_srate = 0;
int cur_orate = 0;
int cur_opos = 0;
int cur_knee = 15000;
int cur_cutoff = 100000;
bool mono = false;
bool blend = true;

template <typename TYPE, int WIDTH, int HEIGHT>
struct Image {
	static const int width = WIDTH;
	static const int height = HEIGHT;
	static const int length = WIDTH * HEIGHT;
	TYPE pixels[length];
	static TYPE overwrite(int, int, TYPE, TYPE c)
	{
		return c;
	}
	template <typename OP>
	void set(int x, int y, TYPE c, OP op)
	{
		if (0 <= x && x < width && 0 <= y && y < height)
			pixels[width * y + x] = op(x, y, pixels[width * y + x], c);
	}
	void set(int x, int y, TYPE c)
	{
		if (0 <= x && x < width && 0 <= y && y < height)
			pixels[width * y + x] = c;
	}
	template <typename OP>
	void fill(TYPE c, OP op)
	{
		for (int y = 0; y < height; ++y)
			for (int x = 0; x < width; ++x)
				pixels[width * y + x] = op(x, y, pixels[width * y + x], c);
	}
	void fill(TYPE c)
	{
		for (int i = 0; i < length; ++i)
			pixels[i] = c;
	}
	template <typename OP>
	void vline(int x, TYPE c, OP op)
	{
		if (0 <= x && x < width)
			for (int i = 0; i < height; ++i)
				set(x, i, c, op);
	}
	void vline(int x, TYPE c)
	{
		if (0 <= x && x < width)
			for (int i = 0; i < height; ++i)
				set(x, i, c);
	}
	template <typename OP>
	void hline(int y, TYPE c, OP op)
	{
		if (0 <= y && y < height)
			for (int i = 0; i < width; ++i)
				set(i, y, c, op);
	}
	void hline(int y, TYPE c)
	{
		if (0 <= y && y < height)
			for (int i = 0; i < width; ++i)
				set(i, y, c);
	}
	// only made for abs(x0-x1) <= 1
	template <typename OP>
	void vline(int x0, int y0, int x1, int y1, TYPE c, OP op)
	{
		int a0 = min(y0, (y0 + y1) / 2);
		int a1 = max(y0, (y0 + y1) / 2);
		for (int y = a0; y <= a1; ++y)
			set(x0, y, c, op);
		int b0 = min((y0 + y1) / 2, y1);
		int b1 = max((y0 + y1) / 2, y1);
		for (int y = b0; y <= b1; ++y)
			set(x1, y, c, op);
	}
	void vline(int x0, int y0, int x1, int y1, TYPE c)
	{
		vline(x0, y0, x1, y1, c, overwrite);
	}
	// only made for abs(y0-y1) <= 1
	template <typename OP>
	void hline(int x0, int y0, int x1, int y1, TYPE c, OP op)
	{
		int a0 = min(x0, (x0 + x1) / 2);
		int a1 = max(x0, (x0 + x1) / 2);
		for (int x = a0; x <= a1; ++x)
			set(x, y0, c, op);
		int b0 = min((x0 + x1) / 2, x1);
		int b1 = max((x0 + x1) / 2, x1);
		for (int x = b0; x <= b1; ++x)
			set(x, y1, c, op);
	}
	void hline(int x0, int y0, int x1, int y1, TYPE c)
	{
		hline(x0, y0, x1, y1, c, overwrite);
	}
	template <typename OP>
	void low_angle(int x0, int y0, int x1, int y1, TYPE c, OP op)
	{
		int dx = x1 - x0;
		int dy = y1 - y0;
		int yi = 1;
		if (dy < 0) {
			yi = -1;
			dy = -dy;
		}
		int D = 2 * dy - dx;
		int y = y0;
		for (int x = x0; x <= x1; ++x) {
			set(x, y, c, op);
			if (D > 0) {
				y += yi;
				D -= 2 * dx;
			}
			D += 2 * dy;
		}
	}
	template <typename OP>
	void high_angle(int x0, int y0, int x1, int y1, TYPE c, OP op)
	{
		int dx = x1 - x0;
		int dy = y1 - y0;
		int xi = 1;
		if (dx < 0) {
			xi = -1;
			dx = -dx;
		}
		int D = 2 * dx - dy;
		int x = x0;
		for (int y = y0; y <= y1; ++y) {
			set(x, y, c, op);
			if (D > 0) {
				x += xi;
				D -= 2 * dy;
			}
			D += 2 * dx;
		}
	}
	template <typename OP>
	void line(int x0, int y0, int x1, int y1, TYPE c, OP op)
	{
		if (abs(y0 - y1) < abs(x0 - x1)) {
			if (x0 < x1)
				low_angle(x0, y0, x1, y1, c, op);
			else
				low_angle(x1, y1, x0, y0, c, op);
		} else {
			if (y0 < y1)
				high_angle(x0, y0, x1, y1, c, op);
			else
				high_angle(x1, y1, x0, y0, c, op);
		}
	}
	void line(int x0, int y0, int x1, int y1, TYPE c)
	{
		line(x0, y0, x1, y1, c, overwrite);
	}
};

static const int SCOPE_WIDTH = 256;
static const int SCOPE_HEIGHT = 256;
Image<int, SCOPE_WIDTH, SCOPE_HEIGHT> scope;

static const int SPECTRUM_WIDTH = BINS;
static const int SPECTRUM_HEIGHT = SPECTRUM_WIDTH / 4;
Image<int, SPECTRUM_WIDTH, SPECTRUM_HEIGHT> spectrum;

static const int SPECTROGRAM_WIDTH = SPECTRUM_WIDTH;
static const int SPECTROGRAM_HEIGHT = SPECTRUM_HEIGHT;
Image<int, SPECTROGRAM_WIDTH, SPECTROGRAM_HEIGHT> spectrogram;

// the demodulated multiplex from 0 to 100 kHz: audio, pilot, L-R and RDS
static const int MPX_WIDTH = SPECTRUM_WIDTH;
static const int MPX_HEIGHT = SPECTRUM_HEIGHT;
Image<int, MPX_WIDTH, MPX_HEIGHT> multiplex;
// 100 Hz each, so the pilot and all its harmonics are in the middle of one
static const int MPX_PIXEL = 100;
float mpx_pwr[MPX_WIDTH];

// fixed scales, the top set by a slider: the RF spectrum in dB of a full
// scale tone at the ADC, the multiplex in dB of a tone at full deviation
static const int RF_SPAN = 80, MPX_SPAN = 100;
int rf_top = 0, mpx_top = 0;

// goniometer: mono is vertical, left leans left, right leans right
static const int STEREO_WIDTH = 256;
static const int STEREO_HEIGHT = 256;
Image<int, STEREO_WIDTH, STEREO_HEIGHT> stereo;
float corr_lr, corr_ll, corr_rr;

// like robusto: the min and max of each bin over the last HOLD updates,
// at about 73 updates per second with 2.4 MHz about 1.75 seconds
static const int HOLD = 128;
typedef DSP::MovMinMax<float, HOLD> Hold;
Hold rf_hold[BINS], mpx_hold[MPX_WIDTH];
// After tuning, the blocks in flight still hold the old frequency, and the
// tuner can take longer to settle, more so after a big step, and one block of
// the old spectrum would stay in the max for all of HOLD. So the holds start
// over and wait HOLD_SETTLE blocks, about 0.7 seconds, before they show
// again: while moving, only the current spectrum, as it comes.
static const int HOLD_SETTLE = 52;
int hold_wait;
float dB_low[BINS], dB_high[BINS], mpx_dB[MPX_WIDTH], mpx_low[MPX_WIDTH], mpx_high[MPX_WIDTH];

// a line through the dB values from dB_max at the top to dB_min at the bottom
template <typename IMAGE>
// nothing where dB is below -999, as beside a moved RF spectrum
void curve(IMAGE &image, const float *dB, float dB_min, float dB_max, int color)
{
	float scale = (image.height-1) / (dB_min-dB_max);
	for (int x = 0, j0 = 0; x < image.width; ++x) {
		int j1 = min(max(int(nearbyint(scale * (dB[x]-dB_max))), 0), image.height-1);
		if (x && dB[x] >= -999.f && dB[x-1] >= -999.f)
			image.vline(x-1, j0, x, j1, color);
		j0 = j1;
	}
}

int rgba(float r, float g, float b, float a)
{
	r = min(max(r, 0.f), 1.f);
	g = min(max(g, 0.f), 1.f);
	b = min(max(b, 0.f), 1.f);
	a = min(max(a, 0.f), 1.f);
	r = sqrt(r);
	g = sqrt(g);
	b = sqrt(b);
	//a = sqrt(a);
	int R = nearbyint(255.f * r);
	int G = nearbyint(255.f * g);
	int B = nearbyint(255.f * b);
	int A = nearbyint(255.f * a);
	return (A << 24) | (B << 16) | (G << 8) | (R << 0);
}

int alpha(float a)
{
	a = min(max(a, 0.f), 1.f);
	int A = nearbyint(255.f * a);
	return A << 24;
}

int rainbow(float v)
{
	v = min(max(v, 0.f), 1.f);
	float r = 4.f * v - 2.f;
	float g = 1.f - 4.f * abs(v - .5f);
	float b = 2.f - 4.f * v;
	float a = 4.f * v;
	return rgba(r, g, b, a);
}

float decibel(float);
void setup_spectrum();

void _start()
{
	for (int i = 0; i < BINS; ++i)
		spectrogram.vline(i, rainbow((float)i/BINS));
	setup_spectrum();
}

cmplx convert(unsigned char *inp)
{
	float real(inp[0]), imag(inp[1]),
		bias(127.5), scale(0.0078125);
	return scale * cmplx(real - bias, imag - bias);
}

// The station need not be where the dongle is tuned: the front end takes it from
// where it is, while the RF spectrum shows the dongle's band around its centre,
// with the station as a rectangle as wide as the IF filter, and a line at its
// frequency.
int shift_hz;
// the shift in bins of 58.6 Hz, less than what the carriers are off anyway, and
// where its oscillator is at the first sample a block gives, in tenths of a turn
int front_turn;

// the station hz above the dongle's centre, or below for a negative hz
void set_shift(int hz)
{
	shift_hz = hz;
}

// While the dongle moves, the blocks in flight still come from where it was,
// for about 0.14 s: the RF spectrum, the waterfall and the rectangle are
// drawn view_hz farther up already, where it is going, so they follow the
// mouse at once, with nothing where the old blocks have no spectrum.
// The rectangle is drawn from what the worker set last, marker_hz from the
// dongle's centre where it is going, not from the shift of the blocks now,
// so it stays put while the dongle moves along.
int view_hz, marker_hz;

void moved();

// the holds start over whenever the picture moves, and stay where it stays
void set_view(int view, int marker)
{
	if (view != view_hz)
		moved();
	view_hz = view;
	marker_hz = marker;
}

// When the blocks from where the dongle went arrive depends on the USB stack,
// so it is seen in the RF spectrum: after a move by hz, a block looks like the
// last one before it moved by hz. The worker announces each move as it is made, with
// the station's shift from there, and the first block that shows it, or a
// few moves at once, takes their shift and moves the picture back, before the
// demodulators. A move too small to tell stays until the worker gives up and
// applies it with apply_moves.
static const int MOVES = 64;
int move_hz[MOVES], move_shift[MOVES], moves, moves_seen;
float dB_last[BINS];
bool have_last;

void expect_move(int hz, int shift)
{
	if (moves < MOVES) {
		move_hz[moves] = hz;
		move_shift[moves] = shift;
		++moves;
	}
}

// the station changed by hz while moves are on their way
void move_station(int hz)
{
	for (int i = 0; i < moves; ++i)
		move_shift[i] += hz;
}

void apply_moves(int count)
{
	count = min(count, moves);
	if (count <= 0)
		return;
	for (int i = 0; i < count; ++i)
		view_hz -= move_hz[i];
	set_shift(move_shift[count - 1]);
	moved();
	for (int i = count; i < moves; ++i) {
		move_hz[i - count] = move_hz[i];
		move_shift[i - count] = move_shift[i];
	}
	moves -= count;
	moves_seen += count;
	have_last = false;
}

// how many moves the module took since the last call
int moves_arrived()
{
	int count = moves_seen;
	moves_seen = 0;
	return count;
}

// the mean difference of this block against the last, moved by bins
float spectrum_difference(int bins)
{
	float sum = 0.f;
	int count = 0;
	for (int b = BINS / 16; b < BINS - BINS / 16; ++b) {
		int c = b + bins;
		if (c >= BINS / 16 && c < BINS - BINS / 16) {
			sum += abs(dB_rf[b] - dB_last[c]);
			++count;
		}
	}
	return count > BINS / 4 ? sum / count : 1e9f;
}

void detect_moves()
{
	if (moves && have_last) {
		float still = spectrum_difference(0);
		int best = 0, total = 0;
		float best_difference = still;
		for (int k = 1; k <= moves; ++k) {
			total += move_hz[k - 1];
			int bins = int(nearbyint(float(total) * BINS / cur_irate));
				// too small to tell from staying
			if (abs(bins) < 3)
				continue;
			float difference = spectrum_difference(bins);
			if (difference < best_difference) {
				best_difference = difference;
				best = k;
			}
		}
		if (best && best_difference < 0.8f * still)
			apply_moves(best);
	}
		// while waiting for a move the last block from before it is kept, as
		// the move can come in the middle of a block, which looks like neither
	if (moves && have_last)
		return;
	for (int b = 0; b < BINS; ++b)
		dB_last[b] = dB_rf[b];
	have_last = true;
}

// The IF filter: flat to the cutoff and 80 dB down IF_EDGE above it, a sinc with
// a Kaiser window. Symmetric around zero, so its spectrum is real.
static const int IF_EDGE = 20000, IF_TAPS = 601;
static_assert(IF_TAPS / 2 <= OVERLAP / 2, "the filter must fit in the overlap");
struct Selector
{
	float response[STATION_BINS];
	void lowpass(int cutoff, int rate)
	{
		DSP::Kaiser<float> window(2.5f);
		DSP::LowPass2<float> sinc((cutoff + IF_EDGE / 2) / 100, rate / 100);
		for (int i = 0; i < FRONT_BINS; ++i)
			front_time()[i] = cmplx(0.f, 0.f);
		float sum = 0.f;
		for (int i = 0; i < IF_TAPS; ++i)
			sum += window(i, IF_TAPS) * sinc(i, IF_TAPS);
		for (int i = 0; i < IF_TAPS; ++i)
			front_time()[(i - IF_TAPS / 2 + FRONT_BINS) % FRONT_BINS] =
				cmplx(window(i, IF_TAPS) * sinc(i, IF_TAPS) / (sum * FRONT_BINS), 0.f);
		front_fwd(front_freq, front_time());
		for (int i = 0; i < STATION_BINS; ++i)
			response[i] = front_freq[i < STATION_BINS / 2 ? i : FRONT_BINS - STATION_BINS + i].real();
	}
	// only while the filter changes
	static cmplx *front_time()
	{
		static cmplx time[FRONT_BINS];
		return time;
	}
	// the station around the given bin, turned by tenths of a turn
	const cmplx *operator()(int bin, int tenths)
	{
		cmplx turn(DSP::UnitCircle<float>::cos(tenths, 10), DSP::UnitCircle<float>::sin(tenths, 10));
		for (int i = 0; i < STATION_BINS; ++i) {
			int k = (i < STATION_BINS / 2 ? i : i - STATION_BINS) + bin;
			station_freq[i] = response[i] * (turn * front_freq[(k + FRONT_BINS) % FRONT_BINS]);
		}
		front_bwd(station_time, station_freq);
			// half of the overlap before and half after are for the filter
		return station_time + OVERLAP / 2 / DECIMATE;
	}
};

void setup_spectrum()
{
	cmplx *time = Selector::front_time();
		// the fades, symmetric around the middle, so their spectrum is real
	for (int i = 0; i < FRONT_BINS; ++i) {
		int k = min(min(i, FRONT_BINS - i), OVERLAP);
		float s = DSP::UnitCircle<float>::sin(k, 4 * OVERLAP);
		// a quarter of a turn at most, in small steps
		int n = nearbyint(s * s * (1 << 24));
		time[i] = cmplx(DSP::UnitCircle<float>::sin(n, 1 << 26) / FRONT_BINS, 0.f);
	}
	front_fwd(front_freq, time);
	for (int i = 0; i <= FADE_REACH; ++i)
		fade_freq[i] = front_freq[i].real();
		// the filter of a pixel
	DSP::Hann<float> hann;
	DSP::LowPass2<float> sinc(1, 2 * BINS);
	float sum = 0.f;
	for (int i = 0; i < PIXEL_TAPS; ++i)
		sum += hann(i, PIXEL_TAPS) * sinc(i, PIXEL_TAPS);
	for (int i = 0; i < FRONT_BINS; ++i)
		time[i] = cmplx(i < PIXEL_TAPS ? hann(i, PIXEL_TAPS) * sinc(i, PIXEL_TAPS) / sum : 0.f, 0.f);
	front_fwd(front_freq, time);
		// scaled, so a tone of amplitude one gives a pixel of power one: the
		// power of the fades adds up to INPUT samples
	for (int i = -PIXEL_REACH; i <= PIXEL_REACH; ++i)
		pixel_weight[PIXEL_REACH + i] = norm(front_freq[abs(i)]) / (float(FRONT_BINS) * INPUT);
}

void measure_spectrum()
{
	for (int i = 0; i < FADE_REACH; ++i) {
		front_ring[i] = front_ring[FRONT_BINS + i];
		front_ring[FRONT_BINS + FADE_REACH + i] = front_freq[i];
	}
	float *power = bin_power + PIXEL_REACH;
	for (int i = 0; i < FRONT_BINS; ++i) {
		const cmplx *bin = front_freq + (i + FRONT_BINS / 2) % FRONT_BINS;
		cmplx sum = fade_freq[0] * bin[0];
		for (int k = 1; k <= FADE_REACH; ++k)
			sum += fade_freq[k] * (bin[-k] + bin[k]);
		power[i] = norm(sum);
	}
	for (int i = 0; i < PIXEL_REACH; ++i) {
		bin_power[i] = bin_power[FRONT_BINS + i];
		power[FRONT_BINS + i] = power[i];
	}
	for (int b = 0; b < BINS; ++b) {
		float sum = 0.f;
		for (int i = 0; i <= 2 * PIXEL_REACH; ++i)
			sum += pixel_weight[i] * bin_power[PIXEL_BINS * b + i];
		dB_rf[b] = decibel(sum + 1e-30f);
	}
}

// The phase from each sample to the next, by its real angle: at this rate the
// station turns by up to a quarter between two, too much to take the sine for
// the angle. The difference is the mean of the frequency between the samples,
// which loses 0.5 dB at 53 kHz, and with it stereo separation, so five taps
// make it flat again, to 0.002 dB at 53 kHz and 0.2 dB at 100 kHz.
struct Discriminator
{
	DSP::FMD3<cmplx> demod;
	float x[5];
	void bandwidth(float bw)
	{
		demod.bandwidth(bw);
	}
	float operator()(cmplx iq)
	{
		static constexpr float A = 0.04033576f, B = 0.00699436f;
		for (int i = 4; i; --i)
			x[i] = x[i - 1];
		x[0] = demod(iq);
		return (1.f + 2.f * A + 6.f * B) * x[2] - (A + 4.f * B) * (x[1] + x[3]) + B * (x[0] + x[4]);
	}
};
Selector select;
Discriminator demod;
cmplx station[STATION];
// A second demodulator for the multiplex spectrum and RDS, behind an IF filter
// wide enough for all an FM station sends, 75 kHz of deviation and RDS at 57 kHz,
// whatever the audio uses: with its 25 kHz for NFM there was no RDS at all, and
// even its 100 kHz for WFM cut the RDS sidebands at loud passages.
static const int MPX_CUTOFF = 130000;
Selector select_mpx;
Discriminator demod_mpx;
DSP::Biquad<float, float> bandpass;
// the pilot against the empty guard band below it, at 17.5 kHz: about 12 dB
// with any pilot, as the bandpass at 19 kHz leaks that much into the other,
// and about 0 dB without one, so stereo only opens with a pilot found
DSP::Biquad<float, float> guard;
float pilot_pwr, guard_pwr, pilot_alpha;
bool pilot_found;
static constexpr float PILOT_FOUND = 6.31f, PILOT_LOST = 3.16f;
// The audio leaves the demodulator by fast convolution too. The bins are 50 Hz
// apart, so the pilot is on one, and L-R around 38 kHz comes down by taking its
// bins from there. The hop is 190 cycles of the pilot, so its bin stands still
// from block to block, but for what the station and the crystal of the dongle
// are off, and one product with its square turns L-R into place. The inverse
// FFT is as short as the rate of the sound card needs.
static const int AUDIO_BINS = 6000, AUDIO_HOP = AUDIO_BINS / 2;
static const int AUDIO_SPACING = 50, PILOT_BIN = 19000 / AUDIO_SPACING;
static_assert(PILOT_BIN % 2 == 0 && AUDIO_BINS % 4 == 0, "the pilot must stand still from hop to hop");
// flat to 15 kHz and 80 dB down from 18 kHz on
static const int AUDIO_EDGE = 18000 / AUDIO_SPACING, AUDIO_TAPS = 501;
DSP::FastFourierTransform<AUDIO_BINS, cmplx, -1> audio_fwd;
DSP::FastFourierTransform<960, cmplx, 1> audio_bwd48;
DSP::FastFourierTransform<882, cmplx, 1> audio_bwd44;
// Both demodulators in one FFT, the audio's as the real part and the wide one's
// for RDS and the multiplex spectrum as the imaginary one: the spectrum of a real signal is symmetric, and
// so they come apart again. Only the bins the picture shows are needed.
cmplx audio_time[AUDIO_BINS], audio_both[AUDIO_BINS], audio_freq[AUDIO_BINS], wide_freq[AUDIO_BINS];
static const int MPX_BINS = MPX_PIXEL / AUDIO_SPACING;
static const int WIDE_EDGE = MPX_WIDTH * MPX_BINS;
static_assert(MPX_BINS == 2 && WIDE_EDGE < AUDIO_BINS / 2, "a pixel takes two bins");
int audio_pos = AUDIO_HOP;
// the lowpass, and with it the de-emphasis
float audio_lowpass[AUDIO_EDGE + 1];
cmplx audio_response[2 * AUDIO_EDGE + 1];
// the size of the inverse FFT, and how many of them, each a part of a sample
// later, make up the higher rates
int audio_size = 960, audio_parts = 1;
static const int AUDIO_PARTS = 4;
cmplx audio_main[AUDIO_PARTS][960], audio_side[AUDIO_PARTS][960];
DSP::EMA<cmplx, float> bias;

void audio_split()
{
	for (int i = 0; i <= WIDE_EDGE; ++i) {
		int k = (AUDIO_BINS - i) % AUDIO_BINS;
		cmplx a = audio_both[i], b = conj(audio_both[k]);
		cmplx sum = 0.5f * (a + b), dif = 0.5f * (a - b);
		audio_freq[i] = sum;
		audio_freq[k] = conj(sum);
		wide_freq[i] = cmplx(dif.imag(), -dif.real());
	}
}

void audio_filter()
{
	DSP::Kaiser<float> window(2.5f);
	DSP::LowPass2<float> sinc(16500, AUDIO_BINS * AUDIO_SPACING);
	float sum = 0.f;
	for (int i = 0; i < AUDIO_TAPS; ++i)
		sum += window(i, AUDIO_TAPS) * sinc(i, AUDIO_TAPS);
	static cmplx taps[AUDIO_BINS];
	for (int i = 0; i < AUDIO_TAPS; ++i)
		taps[(i - AUDIO_TAPS / 2 + AUDIO_BINS) % AUDIO_BINS] =
			cmplx(window(i, AUDIO_TAPS) * sinc(i, AUDIO_TAPS) / (sum * AUDIO_BINS), 0.f);
	audio_fwd(audio_freq, taps);
	for (int i = 0; i <= AUDIO_EDGE; ++i)
		audio_lowpass[i] = audio_freq[i].real();
}

// the RC of the radios the station has its emphasis for, exactly: a one-pole
// filter at the rate of the sound card has up to 1.7 dB too much at 15 kHz
void audio_deemphasis(int knee)
{
	for (int i = -AUDIO_EDGE; i <= AUDIO_EDGE; ++i) {
		float x = float(i * AUDIO_SPACING) / knee;
		audio_response[AUDIO_EDGE + i] = (audio_lowpass[abs(i)] / (1.f + x * x)) * cmplx(1.f, -x);
	}
}

// the audio around the given bin, at the rate of the sound card
void audio_take(cmplx (*out)[960], int bin, cmplx turn)
{
	static cmplx freq[960];
	for (int part = 0; part < audio_parts; ++part) {
		for (int i = AUDIO_EDGE; i < audio_size - AUDIO_EDGE; ++i)
			freq[i] = cmplx(0.f, 0.f);
		for (int i = -AUDIO_EDGE; i <= AUDIO_EDGE; ++i) {
			cmplx tmp = audio_response[AUDIO_EDGE + i] * (turn * audio_freq[(bin + i + AUDIO_BINS) % AUDIO_BINS]);
			if (part)
				tmp *= cmplx(DSP::UnitCircle<float>::cos(i * part, audio_size * audio_parts),
					DSP::UnitCircle<float>::sin(i * part, audio_size * audio_parts));
			freq[i < 0 ? i + audio_size : i] = tmp;
		}
		if (audio_size == 882)
			audio_bwd44(out[part], freq);
		else
			audio_bwd48(out[part], freq);
	}
}

// The pilot in the middle of the block, through a Hann window, as three bins,
// so the audio does not leak into it. It turns by what it is off between two
// blocks, which hardly changes, so that is a mean over half a second, and along
// it the phase is smoothed over a few blocks. Both are running means at first, so
// it is right at once.
struct Pilot
{
	cmplx phasor, last, turns, step = cmplx(1.f, 0.f);
	int count;
	void restart()
	{
		*this = Pilot();
	}
	void operator()(const cmplx *bins)
	{
		cmplx pilot = bins[PILOT_BIN] - 0.5f * (bins[PILOT_BIN - 1] + bins[PILOT_BIN + 1]);
		count = min(count + 1, 1000);
		turns = DSP::lerp(turns, pilot * conj(last), 1.f / min(count, 50));
		last = pilot;
		float length = abs(turns);
		if (length > 0.f)
			step = turns / length;
		phasor = DSP::lerp(phasor * step, pilot, 1.f / min(count, 4));
	}
	cmplx unit() const
	{
		return phasor / (abs(phasor) + 1e-20f);
	}
};
Pilot audio_pilot, rds_pilot;

float decibel(float power)
{
	// 10*l(2)/l(10)
	return 3.010299956639812f * DSP::log2(power);
}


void plot_stereo(float l, float r)
{
	const float scale = 70.f;
	int x = nearbyint(STEREO_WIDTH / 2 + scale * (r - l));
	int y = nearbyint(STEREO_HEIGHT / 2 - scale * (l + r));
	stereo.set(x, y, 0xff000000 | draw_color);
	const float alpha = 1.f / 4800.f;
	corr_lr = DSP::lerp(corr_lr, l * r, alpha);
	corr_ll = DSP::lerp(corr_ll, l * l, alpha);
	corr_rr = DSP::lerp(corr_rr, r * r, alpha);
}

// The multiplex spectrum from the same bins, through a Hann window, again as
// three of them. A pixel takes the power of the bin in its middle and half of the
// two it shares with the pixels beside it, scaled so a sine of amplitude one in
// the middle gives a power of one. Smoothed over about 40 ms.
void measure_multiplex()
{
	const float scale = 1.f / (1.25f * (AUDIO_BINS / 2.f) * (AUDIO_BINS / 2.f));
	auto power = [](int i) {
		return norm(wide_freq[i] - 0.5f * ((i ? wide_freq[i - 1] : conj(wide_freq[1])) + wide_freq[i + 1]));
	};
	float below = power(1);
	for (int x = 0; x < MPX_WIDTH; ++x) {
		float above = power(MPX_BINS * x + 1);
		mpx_pwr[x] = DSP::lerp(mpx_pwr[x], scale * (power(MPX_BINS * x) + 0.5f * (below + above)), 0.25f);
		below = above;
	}
}

void draw_multiplex()
{
	float dB_max = mpx_top, dB_min = mpx_top - MPX_SPAN;
	multiplex.fill(draw_color);
		// pilot, L-R carrier and RDS
	for (int f = 19000; f <= 76000; f += 19000)
		multiplex.vline(f / MPX_PIXEL, 0xff7f7f7f);
	for (int x = 0; x < MPX_WIDTH; ++x) {
		mpx_dB[x] = decibel(mpx_pwr[x] + 1e-30f);
		if (hold_wait <= 0) {
			mpx_hold[x](mpx_dB[x]);
			mpx_low[x] = mpx_hold[x].minimum();
			mpx_high[x] = mpx_hold[x].maximum();
		}
	}
	if (hold_wait <= 0) {
		curve(multiplex, mpx_low, dB_min, dB_max, 0x80000000 | draw_color);
		curve(multiplex, mpx_high, dB_min, dB_max, 0x80000000 | draw_color);
	}
	curve(multiplex, mpx_dB, dB_min, dB_max, 0xff000000 | draw_color);
}

void draw_stereo()
{
	for (int y = STEREO_HEIGHT - 8; y < STEREO_HEIGHT; ++y)
		for (int x = 0; x < STEREO_WIDTH; ++x)
			stereo.set(x, y, draw_color);
	float corr = corr_lr / (sqrt(corr_ll * corr_rr) + 1e-12f);
	corr = min(max(corr, -1.f), 1.f);
	int end = nearbyint(STEREO_WIDTH / 2 + (STEREO_WIDTH / 2 - 1) * corr);
	for (int y = STEREO_HEIGHT - 6; y < STEREO_HEIGHT - 2; ++y) {
		for (int x = min(end, STEREO_WIDTH / 2); x <= max(end, STEREO_WIDTH / 2); ++x)
			stereo.set(x, y, 0xff000000 | draw_color);
		stereo.set(STEREO_WIDTH / 2, y, 0xff7f7f7f);
	}
}

// Automatic stereo blend: the quadrature of the 38 kHz subcarrier carries
// nothing from the station, so after the same filters as L-R it measures the
// noise in L-R. Compared with the power of L+R, the stereo width follows.
DSP::EMA<float, float> quad_bias;
float main_pwr, noise_pwr, blend_gain = 0.f, blend_alpha, blend_fast, blend_slow;
// the meter ignores the first half second after starting, tuning or changing
// the mode, as the filters settle, and then starts with a running mean
int blend_warmup, blend_count;

void blend_restart()
{
	blend_warmup = cur_orate / 2;
	blend_count = 0;
}
// full stereo above BLEND_STEREO dB of L+R over the noise in L-R, mono below BLEND_MONO
static constexpr float BLEND_MONO = 15.f, BLEND_STEREO = 30.f;

cmplx stereo_blend(cmplx lr, float quad)
{
	float m = 0.5f * (lr.real() + lr.imag());
	float s = 0.5f * (lr.real() - lr.imag());
	if (blend_warmup > 0) {
		--blend_warmup;
		s *= blend_gain;
		return cmplx(m + s, m - s);
	}
	float alpha = max(1.f / ++blend_count, blend_alpha);
	main_pwr = DSP::lerp(main_pwr, m * m, alpha);
	noise_pwr = DSP::lerp(noise_pwr, quad * quad, alpha);
	if (pilot_pwr > PILOT_FOUND * guard_pwr)
		pilot_found = true;
	else if (pilot_pwr < PILOT_LOST * guard_pwr)
		pilot_found = false;
	float target = 1.f;
	if (blend) {
		float snr = decibel(main_pwr + 1e-20f) - decibel(noise_pwr + 1e-20f);
		target = pilot_found ? min(max((snr - BLEND_MONO) / (BLEND_STEREO - BLEND_MONO), 0.f), 1.f) : 0.f;
	}
		// narrow quickly when a station fades, widen slowly, but quickly
		// too in the first second, as it starts in mono after tuning
	bool first = blend_count < cur_orate;
	blend_gain += (target - blend_gain) * (first || target < blend_gain ? blend_fast : blend_slow);
	s *= blend_gain;
	return cmplx(m + s, m - s);
}

// RDS: BPSK of biphase symbols on 57 kHz, 1187.5 bit/s, differentially coded.
// In stereo the carrier is locked to three times the pilot, in phase or in
// quadrature, and the pilot is far stronger than RDS, so its cube gives a much
// cleaner carrier than any loop on RDS itself, with a slow loop for the fixed
// phase between them. Without a pilot, or when RDS is not locked to it, a
// Costas loop takes out the phase and the small offset of the carrier, and
// whichever of the two gives the clearer BPSK is used.
// RDS comes from the FFT of the audio, by fast convolution as well: 57 kHz is on
// a bin too and stands still like the pilot, and at 19 kHz a bit has 16 samples.
// The filter is the matched one for the symbols as the standard shapes them, a
// biphase pair of impulses through half a cosine, up to 2375 Hz: it takes the
// least noise, no bit reaches into the next, and nothing of L-R comes through.
// Early-late timing then gives the bits for the worker.
static const int RDS_BITS = 256;
static const int RDS_RATE = 19000, RDS_SIZE = RDS_RATE / AUDIO_SPACING;
static const int RDS_BIN = 3 * PILOT_BIN, RDS_EDGE = 47, RDS_SPB = 16;
static_assert(RDS_BIN + RDS_EDGE <= WIDE_EDGE, "RDS must be in the bins");
DSP::FastFourierTransform<RDS_SIZE, cmplx, 1> rds_bwd;
cmplx rds_freq_in[RDS_SIZE], rds_time[RDS_SIZE];
float rds_response[RDS_EDGE + 1];
// soft bits: positive for a zero, negative for a one, 32 for a typical clean bit
signed char rds_bits[RDS_BITS];
int rds_count;
cmplx rds_carrier(1.f, 0.f);
// the square of RDS against the cube of the pilot, over about half a second: BPSK squared
// has a fixed phase, twice that of RDS against the pilot, as long as RDS is
// locked to it, and a phase that turns or wanders when not, or without pilot
cmplx rds_square, rds_fine(1.f, 0.f);
float rds_square_power;
int rds_square_count = -RDS_RATE / 5;
bool rds_by_pilot;
float rds_freq, rds_power = 1.f;
// the outputs of the matched filter, for the timing of the bits: the real part
// is for them, the imaginary one only for the picture
cmplx rds_hist[32];
// the symbols at the moment of each bit, the last RDS_POINTS of them, for
// the constellation
// so many, as a cloud of noise is never quite the same size: the fewer the
// points, the more it seems to breathe, by 2.5% with 1024, by 1.2% with 4096
static const int RDS_POINTS = 4096;
cmplx rds_points[RDS_POINTS];
int rds_point_pos, rds_point_count;
static const int CONSTELLATION_SIZE = 256;
Image<int, CONSTELLATION_SIZE, CONSTELLATION_SIZE> constellation;
long long rds_n;
double rds_next;
float rds_last;
// the mean magnitude at the moments of the bits and half a bit before
float rds_on, rds_off;
int rds_since;
// the power of the symbols along their axis and across it, at the moments of
// the bits: across it there is only noise, as much as along it, so the two
// give the amplitude and the noise for real LLRs. Slowly, as the amplitude
// is the injection at the transmitter, the same for a station whatever the
// reception, quickly only after tuning.
float rds_along, rds_across;
// They only start RDS_SETTLE bits after tuning, about 50 ms, and until then the
// bits count as unknown: a burst while the filters settle would look like noise
// for more than a second.
static const int RDS_SETTLE = 60;
int rds_llr_count = -RDS_SETTLE;
// soft bits in units of 1/RDS_LLR_SCALE of an LLR, so the decoder's limits
// mean the same probability on every station
#ifndef RDS_LLR_SCALE
#define RDS_LLR_SCALE 4.f
#endif
// the Costas loop, about 50 Hz wide, and the timing loop
static constexpr float RDS_ALPHA = 0.03f, RDS_BETA = 0.0003f, RDS_TIMING = 0.5f;
static const int RDS_EARLY = 2;

cmplx rds_at(double t)
{
	long long i = (long long)t;
	float f = float(t - double(i));
	return (1.f - f) * rds_hist[i & 31] + f * rds_hist[(i + 1) & 31];
}

// x: out of the matched filter, p: the cube of the pilot, of magnitude one
void rds_sample(cmplx x, cmplx p)
{
	cmplx zp = x * conj(p);
	// a running mean at first, so it is right from the start, but only
	// after a fifth of a second, as the filters settle after tuning
	rds_square_count = min(rds_square_count + 1, 10000);
	if (rds_square_count > 0) {
		rds_square = DSP::lerp(rds_square, zp * zp, 1.f / rds_square_count);
		rds_square_power = DSP::lerp(rds_square_power, norm(zp), 1.f / rds_square_count);
	}
	// half its angle, as the root closest to the one before, so it never
	// jumps by half a turn, which would flip the sign of the symbols
	cmplx half = rds_square / (abs(rds_square) + 1e-20f) + cmplx(1.f, 0.f);
	half = abs(half) > 1e-3f ? half / abs(half) : cmplx(0.f, 1.f);
	if (half.real() * rds_fine.real() + half.imag() * rds_fine.imag() < 0.f)
		half = -half;
	rds_fine = half;
	zp *= conj(rds_fine);
	// 1 for clean BPSK locked to the pilot, about 0 when not locked: clearly
	// apart even for RDS too weak to read, so the pilot is used if locked
	float locked = abs(rds_square) / (rds_square_power + 1e-20f);
	if (rds_square_count >= RDS_RATE / 4 && (rds_by_pilot ? locked < 0.08f : locked > 0.15f))
		rds_by_pilot = !rds_by_pilot;
	cmplx z = x * conj(rds_carrier);
	rds_power = DSP::lerp(rds_power, norm(z), 0.01f);
	float err = z.real() * z.imag() / (rds_power + 1e-20f);
	rds_freq += RDS_BETA * err;
	float d = rds_freq + RDS_ALPHA * err;
	rds_carrier *= cmplx(1.f - 0.5f * d * d, d);
	rds_carrier /= abs(rds_carrier);
	rds_hist[rds_n & 31] = rds_by_pilot ? zp : z;
	if (double(rds_n) >= rds_next + RDS_EARLY) {
		cmplx symbol = rds_at(rds_next);
		float y = symbol.real();
		float early = abs(rds_at(rds_next - RDS_EARLY).real());
		float late = abs(rds_at(rds_next + RDS_EARLY).real());
		rds_points[rds_point_pos] = symbol;
		rds_point_pos = (rds_point_pos + 1) % RDS_POINTS;
		++rds_point_count;
		float e = (late - early) / (late + early + 1e-20f);
		rds_next += RDS_SPB + RDS_TIMING * e;
		// early-late timing can also settle half a bit off, between two bits,
		// where the output is the sum of both: zero or twice as large, so the
		// constellation shows dashes and the bits are garbage. In the middle
		// the magnitude is the same every bit and larger on average, so when
		// the samples half a bit earlier are clearly larger, jump there.
		rds_on = DSP::lerp(rds_on, abs(y), 0.02f);
		rds_off = DSP::lerp(rds_off, abs(rds_at(rds_next - 1.5 * RDS_SPB).real()), 0.02f);
		if (++rds_since > 128 && rds_off > 1.25f * rds_on) {
			rds_next += .5 * RDS_SPB;
			rds_on = rds_off;
			rds_since = 0;
		}
		rds_llr_count = min(rds_llr_count + 1, 1000);
		if (rds_llr_count > 0) {
			rds_along = DSP::lerp(rds_along, y * y, 1.f / rds_llr_count);
			rds_across = DSP::lerp(rds_across, symbol.imag() * symbol.imag(), 1.f / rds_llr_count);
		}
		float noise = rds_across + 1e-20f;
		float amp = sqrt(max(rds_along - rds_across, 0.01f * rds_along));
		// differential: a one where the sign flips. The LLR of a symbol is
		// 2 a y / noise, and those of two combine as sign(a b) min(|a|, |b|),
		// not as their product, which trusts the bit too much when one symbol
		// is strong and the other almost zero.
		float soft = (y * rds_last < 0.f ? -1.f : 1.f) * min(abs(y), abs(rds_last));
		float llr = rds_llr_count > 0 ? 2.f * amp * soft / noise : 0.f;
		if (rds_count < RDS_BITS)
			rds_bits[rds_count++] = max(-127.f, min(127.f, nearbyint(RDS_LLR_SCALE * llr)));
		rds_last = y;
	}
	++rds_n;
}

void rds_filter()
{
	for (int i = 0; i <= RDS_EDGE; ++i)
		rds_response[i] = DSP::UnitCircle<float>::sin(i, 2 * RDS_EDGE + 1) *
			DSP::UnitCircle<float>::cos(i, 2 * (2 * RDS_EDGE + 1)) / AUDIO_BINS;
}

void rds_block_in()
{
	for (int i = RDS_EDGE + 1; i < RDS_SIZE - RDS_EDGE; ++i)
		rds_freq_in[i] = cmplx(0.f, 0.f);
	for (int i = 0; i <= RDS_EDGE; ++i) {
			// odd, as the second half of a bit is the first one upside down
		rds_freq_in[(RDS_SIZE - i) % RDS_SIZE] = -rds_response[i] * wide_freq[RDS_BIN - i];
		rds_freq_in[i] = rds_response[i] * wide_freq[RDS_BIN + i];
	}
	rds_bwd(rds_time, rds_freq_in);
	rds_pilot(wide_freq);
		// the pilot turns by one step over the hop, its cube by three, and starts
		// half a hop before the middle of the block
	cmplx half = rds_pilot.step + cmplx(1.f, 0.f);
	half = abs(half) > 1e-3f ? half / abs(half) : cmplx(0.f, 1.f);
	cmplx first = rds_pilot.unit() * conj(half);
	cmplx cube = first * first * first;
	float each = 3.f * DSP::atan2(rds_pilot.step.imag(), rds_pilot.step.real()) / (RDS_SIZE / 2);
	cmplx step(1.f - 0.5f * each * each, each);
	for (int i = RDS_SIZE / 4; i < RDS_SIZE / 4 + RDS_SIZE / 2; ++i) {
		rds_sample(rds_time[i], cube);
		cube *= step;
	}
}

// the BPSK of RDS: the symbols of the last RDS_POINTS bits, scaled by their
// mean magnitude, so two tight dots at a quarter of the width left and right of
// the middle are clean bits, a ring means the carrier is not locked, and a
// shapeless cloud means no RDS
void draw_constellation()
{
	constellation.fill(draw_color);
	const int mid = CONSTELLATION_SIZE / 2, quarter = CONSTELLATION_SIZE / 4;
	constellation.hline(mid, 0xff7f7f7f);
	constellation.vline(mid, 0xff7f7f7f);
	for (int y = mid - 4; y <= mid + 4; ++y) {
		constellation.set(mid - quarter, y, 0xff7f7f7f);
		constellation.set(mid + quarter, y, 0xff7f7f7f);
	}
	// only the points since tuning, so the last station does not linger
	int count = min(rds_point_count, RDS_POINTS);
	int first = (rds_point_pos + RDS_POINTS - count) % RDS_POINTS;
	// scaled by the mean magnitude of the points it shows, weighted as they
	// fade, so the picture only zooms as slowly as the points change
	float amp = 0.f, weights = 0.f;
	for (int k = 0; k < count; ++k) {
		float w = float(k + 1);
		amp += w * abs(rds_points[(first + k) % RDS_POINTS].real());
		weights += w;
	}
	float scale = quarter * weights / (amp + 1e-20f);
	// the oldest faint and the newest solid, like the phosphor of a scope,
	// so the cloud changes smoothly instead of points vanishing at once
	auto stronger = [](int, int, int old, int c) { return unsigned(old) >> 24 >= unsigned(c) >> 24 ? old : c; };
	for (int k = 0; k < count; ++k) {
		const cmplx &p = rds_points[(first + k) % RDS_POINTS];
		int x = nearbyint(mid + scale * p.real());
		int y = nearbyint(mid - scale * p.imag());
		int c = int(unsigned(255 * (k + 1 + RDS_POINTS - count) / RDS_POINTS) << 24) | draw_color;
		constellation.set(x, y, c, stronger);
	}
}

void produce_audio()
{
	audio_fwd(audio_both, audio_time);
	audio_split();
	measure_multiplex();
	rds_block_in();
	audio_take(audio_main, 0, cmplx(1.f, 0.f));
	cmplx turn, step;
	if (!mono) {
		audio_pilot(audio_freq);
			// twice the pilot's phase, and L-R is on the sine
		cmplx unit = audio_pilot.unit();
		turn = cmplx(0.f, -2.f) * conj(unit * unit);
		audio_take(audio_side, 2 * PILOT_BIN, turn);
			// it turns twice as fast as the pilot, so from half a hop before
			// the middle, where the output starts, by one step of the pilot
		float each = -2.f * DSP::atan2(audio_pilot.step.imag(), audio_pilot.step.real()) / (audio_parts * audio_size / 2);
		step = cmplx(1.f - 0.5f * each * each, each);
		turn = audio_pilot.step;
	}
		// the first and the last quarter are for the filter
	for (int i = audio_parts * audio_size / 4; i < audio_parts * audio_size * 3 / 4; ++i) {
		float level = audio_main[i % audio_parts][i / audio_parts].real();
		cmplx side(0.f, 0.f);
		if (!mono) {
			side = turn * audio_side[i % audio_parts][i / audio_parts];
			turn *= step;
		}
		cmplx tmp(level + side.real(), level - side.real());
		tmp -= bias(tmp);
		float quad = side.imag();
		quad -= quad_bias(quad);
		if (!mono)
			tmp = stereo_blend(tmp, quad);
		samples[cur_opos] = tmp;
		plot_stereo(tmp.real(), tmp.imag());
		cur_opos = min(cur_opos+1, SAMPLES-1);
	}
}

void produce_output()
{
		// the station's filters, both from the one FFT, as the RF spectrum
	int bin = int(nearbyint(float(shift_hz) * (float(FRONT_BINS) / cur_irate)));
		// so the oscillator goes on from block to block, also when the shift
		// changes: a tenth of a turn per bin over half of the overlap, where
		// the output starts, and eight over the block, the other way around
	int tenths = ((bin - front_turn) % 10 + 10) % 10;
	front_turn = (front_turn + 8 * bin) % 10;
	const cmplx *selected = select(bin, tenths);
	for (int i = 0; i < STATION; ++i)
		station[i] = selected[i];
	const cmplx *wide = select_mpx(bin, tenths);
	for (int i = 0; i < STATION; ++i) {
		float phase = demod(station[i]);
		float multiplex = demod_mpx(wide[i]);
		if (!mono) {
			float pilot = bandpass(phase), g = guard(phase);
			pilot_pwr = DSP::lerp(pilot_pwr, pilot * pilot, pilot_alpha);
			guard_pwr = DSP::lerp(guard_pwr, g * g, pilot_alpha);
		}
		audio_time[audio_pos] = cmplx(phase, multiplex);
		if (++audio_pos >= AUDIO_BINS) {
			produce_audio();
			for (int k = 0; k < AUDIO_HOP; ++k)
				audio_time[k] = audio_time[AUDIO_HOP + k];
			audio_pos = AUDIO_HOP;
		}
	}
}

void process_input()
{
	for (int i = 0; i < OVERLAP; ++i)
		front_hist[i] = front_hist[INPUT + i];
	for (int i = 0; i < INPUT; ++i)
		front_hist[OVERLAP + i] = convert(buffer + 2 * i);
	front_fwd(front_freq, front_hist);
		// the RF spectrum first, to see whether the dongle moved, before the demodulators
	measure_spectrum();
	detect_moves();
	stereo.fill(draw_color);
	produce_output();
	draw_stereo();
	draw_constellation();
	draw_multiplex();
	scope.fill(draw_color);
	spectrum.fill(draw_color);
	for (int i = 0; i < INPUT; ++i) {
		int real(buffer[2*i+0]), imag(buffer[2*i+1]);
		scope.pixels[scope.width*imag+real] = 0xff000000 | draw_color;
	}
	if (view_hz) {
		int offset = int(nearbyint(float(view_hz) * BINS / cur_irate));
		static float dB_moved[BINS];
		for (int b = 0; b < BINS; ++b)
			dB_moved[b] = b + offset >= 0 && b + offset < BINS ? dB_rf[b + offset] : -1000.f;
		for (int b = 0; b < BINS; ++b)
			dB_rf[b] = dB_moved[b];
	}
	bool settled = hold_wait <= 0;
	for (int b = 0; b < BINS && settled; ++b) {
		rf_hold[b](dB_rf[b]);
		dB_low[b] = rf_hold[b].minimum();
		dB_high[b] = rf_hold[b].maximum();
	}
	if (hold_wait > 0)
		--hold_wait;
	float dB_max = rf_top, dB_min = rf_top - RF_SPAN;
		// the station: its IF filter faintly, its frequency as a line
	int station_bin = BINS/2 + int(nearbyint(float(marker_hz) * BINS / cur_irate));
	int station_width = int(nearbyint(float(cur_cutoff) * BINS / cur_irate));
	for (int b = station_bin - station_width; b <= station_bin + station_width; ++b)
		spectrum.vline(b, 0x207f7f7f);
	spectrum.vline(station_bin, 0xff7f7f7f);
		// min and max dimmed, the current spectrum on top
	if (settled) {
		curve(spectrum, dB_low, dB_min, dB_max, 0x80000000 | draw_color);
		curve(spectrum, dB_high, dB_min, dB_max, 0x80000000 | draw_color);
	}
	curve(spectrum, dB_rf, dB_min, dB_max, 0xff000000 | draw_color);
	for (int j = spectrogram.height-1; j; --j)
		for (int i = 0; i < spectrogram.width; ++i)
			spectrogram.pixels[spectrogram.width*j+i] = spectrogram.pixels[spectrogram.width*(j-1)+i];
	for (int b = 0; b < BINS; ++b) {
		if (dB_rf[b] < -999.f) {
			spectrogram.pixels[b] = 0;
			continue;
		}
		float dB = dB_rf[b];
		float scale = (1.f / (dB_min-dB_max));
		float v = scale * (dB-dB_max);
		if (show_rainbow)
			spectrogram.pixels[b] = rainbow(1.f-v);
		else
			spectrogram.pixels[b] = alpha(1.f-v) | draw_color;
	}
}

// the dongle moved: the holds of the RF spectrum start over, hidden until
// they have enough of the new spectrum, as while sliding
void moved()
{
	hold_wait = HOLD_SETTLE;
	for (Hold &hold: rf_hold)
		hold = Hold();
}

// after tuning: the holds start over, and the stereo blend, maybe for another station
void tuned()
{
	moved();
	for (Hold &hold: mpx_hold)
		hold = Hold();
	blend_restart();
		// mono until a pilot is found
	if (blend)
		blend_gain = 0.f;
	pilot_found = false;
	pilot_pwr = guard_pwr = 0.f;
	audio_pilot.restart();
	rds_pilot.restart();
		// the loop may have drifted off in noise, and the phase against the
		// pilot was that of another station
	rds_freq = 0.f;
	rds_by_pilot = false;
	rds_llr_count = -RDS_SETTLE;
	rds_square_count = -RDS_RATE / 5;
	rds_point_count = 0;
}

void change_rf_top(int dB)
{
	rf_top = dB;
}

void change_mpx_top(int dB)
{
	mpx_top = dB;
}

// how far the station reaches either side of its frequency: the IF filter
int station_cutoff()
{
	return cur_cutoff;
}

// the stereo width of the blend in percent, -1 in mono
int blend_width()
{
	return mono ? -1 : int(nearbyint(100.f * blend_gain));
}

// the RDS bits since the last call of rds_clear()
int rds_count_bits()
{
	return rds_count;
}

signed char *rds_pointer()
{
	return rds_bits;
}

void rds_clear()
{
	rds_count = 0;
}

// Every block, decoded with ordered statistics from its soft bits: the best
// codeword for each offset it could have, how far it beats the next best, and
// how much soft weight the best had to flip, 32 being about one clean bit.
// A block that slipped by a bit is a random word, which costs more to fit.
// What is known already of a block helps: a whole word known, as the PI in
// blocks A and C', is looked for among the 32 best codewords, and some bits
// known, as TP and PTY in block B, are given to the decoder as sure.
CODE::OrderedStatisticsDecoder<26, 16, 2> rds_osd;
CODE::OrderedStatisticsListDecoder<26, 16, 2, 32> rds_osld;
int8_t rds_genmat[26 * 16];
signed char rds_block[26];
bool rds_genmat_done;

int rds_check(int data)
{
	int reg = data << 10;
	for (int bit = 25; bit >= 10; --bit)
		if (reg & (1 << bit))
			reg ^= 0x5B9 << (bit - 10);
	return reg & 0x3FF;
}

signed char *rds_block_pointer()
{
	return rds_block;
}

// the data of a codeword the decoder gave and how well it fits the soft bits
int rds_fit(const uint8_t *hard, const int8_t *soft, int *data)
{
	int fit = 0;
	*data = 0;
	for (int i = 0; i < 26; ++i) {
		int b = (hard[i / 8] >> (7 - i % 8)) & 1;
		if (i < 16)
			*data = *data << 1 | b;
		fit += b ? -soft[i] : soft[i];
	}
	return fit;
}

struct rds_candidate
{
	int data, fit, dist, total;
	bool known;
	// the best without what is known, for when the other offset fits better than the known word
	int plain_data, plain_fit, plain_dist;
};

// the best for an offset, given the mask of the data bits known in the high
// 16 bits of known and their values in the low, none if zero
rds_candidate rds_try(int offset, int known)
{
	rds_candidate c;
	int8_t soft[26];
	c.total = 0;
	for (int i = 0; i < 26; ++i) {
		soft[i] = i >= 16 && (offset >> (25 - i)) & 1 ? -rds_block[i] : rds_block[i];
		c.total += abs(soft[i]);
	}
	uint8_t hard[4 * 32];
	c.dist = rds_osd(hard, soft, rds_genmat);
	c.fit = rds_fit(hard, soft, &c.data);
	c.known = false;
	c.plain_data = c.data;
	c.plain_fit = c.fit;
	c.plain_dist = c.dist;
	int mask = (known >> 16) & 0xFFFF, value = known & mask;
	if (!mask)
		return c;
	if (mask == 0xFFFF) {
		// the whole word known: take it if it is among the 32 best
		int rank[32];
		rds_osld(rank, hard, soft, rds_genmat);
		for (int l = 0; l < 32; ++l) {
			int data, fit = rds_fit(hard + 4 * l, soft, &data);
			if (data == value) {
				c.data = data;
				c.fit = fit;
				c.known = true;
				break;
			}
		}
		return c;
	}
	// some bits known: decode with them sure, unless without them the block is
	// sure of others, as when the station changed them
	if ((c.data & mask) != value && c.dist >= 96 && c.total - c.fit <= 32)
		return c;
	int8_t prior[26];
	for (int i = 0; i < 26; ++i)
		prior[i] = soft[i];
	for (int i = 0; i < 16; ++i)
		if ((mask >> (15 - i)) & 1)
			prior[i] = (value >> (15 - i)) & 1 ? -127 : 127;
	c.dist = rds_osd(hard, prior, rds_genmat);
	c.fit = rds_fit(hard, soft, &c.data);
	return c;
}

// the data of the block in the low 16 bits, then a bit for the second offset,
// 8 bits for the margin, 6 bits for the cost, both as far as they fit, and a
// bit for a known word found
int rds_decode(int first, int second, int first_known, int second_known)
{
	if (!rds_genmat_done) {
		for (int j = 0; j < 16; ++j) {
			int word = (1 << (25 - j)) | rds_check(1 << (15 - j));
			for (int i = 0; i < 26; ++i)
				rds_genmat[26 * j + i] = (word >> (25 - i)) & 1;
		}
		rds_genmat_done = true;
	}
	rds_candidate c[2];
	c[0] = rds_try(first, first_known);
	if (second >= 0)
		c[1] = rds_try(second, second_known);
	else
		c[1] = { 0, -10000, 0, 0, false, 0, -10000, 0 };
	// a known word found wins, as the other offset would fit it only by chance,
	// unless that fits better still
	for (int k = 0; k < 2; ++k) {
		if (c[k].known && c[!k].fit > c[k].fit) {
			c[k].known = false;
			c[k].data = c[k].plain_data;
			c[k].fit = c[k].plain_fit;
			c[k].dist = c[k].plain_dist;
		}
	}
	int best = c[0].known ? 0 : c[1].known ? 1 : c[1].fit > c[0].fit;
	int margin = 255;
	if (!c[best].known) {
		// the next best of all is the next best for the same offset or the best for the other
		int next = max(c[best].fit - c[best].dist, c[!best].fit);
		margin = min(c[best].fit - next, 255);
	}
	int cost = min((c[best].total - c[best].fit) / 2, 63);
	return c[best].data | best << 16 | margin << 17 | cost << 25 | (c[best].known ? int(1u << 31) : 0);
}

void consumed_output(int len)
{
	len = min(len, cur_opos);
	cur_opos -= len;
	for (int i = 0; i < cur_opos; ++i)
		samples[i] = samples[i+len];
}

int output_count()
{
	return cur_opos;
}

void change_irate(int rate)
{
	cur_irate = rate;
	cur_srate = rate / DECIMATE;
	select.lowpass(cur_cutoff, rate);
	demod.bandwidth(150000.f / cur_srate);
	select_mpx.lowpass(MPX_CUTOFF, rate);
	demod_mpx.bandwidth(150000.f / cur_srate);
	audio_filter();
	audio_deemphasis(cur_knee);
	bandpass.bandpass(19000, cur_srate, 24);
	guard.bandpass(17500, cur_srate, 24);
	pilot_alpha = 1.f / (0.05f * cur_srate);
	rds_filter();
}

void change_orate(int rate)
{
	cur_orate = rate;
		// 44.1 or 48 kHz, or two or four times that, the page asks for no other
	audio_size = rate % 48000 ? 882 : 960;
	audio_parts = min(max(rate / (AUDIO_SPACING * audio_size), 1), AUDIO_PARTS);
	bias.cutoff(30, rate);
	quad_bias.cutoff(30, rate);
	blend_alpha = 1.f / (2.f * rate);
	blend_fast = 1.f / (0.3f * rate);
	blend_slow = 1.f / (3.f * rate);
	blend_restart();
}

void change_region(int region)
{
	switch (region) {
	case 1:
		// Europe and Asia: 50µs or 3183Hz
		cur_knee = 3183;
		break;
	case 2:
		// The Americas: 75µs or 2122Hz
		cur_knee = 2122;
		break;
	default:
		cur_knee = 15000;
	}
	audio_deemphasis(cur_knee);
}

void change_type(int type)
{
	switch (type) {
		case 1:
			// Mono WFM
			cur_cutoff = 100000;
			mono = true;
			break;
		case 2:
			// Mono NFM
			cur_cutoff = 25000;
			mono = true;
			break;
		case 3:
			// Stereo WFM, always stereo
			cur_cutoff = 100000;
			mono = false;
			blend = false;
			blend_gain = 1.f;
			break;
		default:
			// Stereo WFM, blending to mono with noise
			cur_cutoff = 100000;
			mono = false;
			blend = true;
	}
	audio_pilot.restart();
	select.lowpass(cur_cutoff, cur_irate);
	blend_restart();
}

void toggle_rainbow()
{
	show_rainbow = !show_rainbow;
}

void change_color(int color)
{
	draw_color = 0x00ffffff & color;
}

int input_length()
{
	return INPUT;
}

unsigned char *input_pointer()
{
	return buffer;
}

int output_length()
{
	return SAMPLES;
}

float *output_pointer()
{
	return reinterpret_cast<float *>(samples);
}

int scope_length()
{
	return scope.length;
}

int scope_width()
{
	return scope.width;
}

int scope_height()
{
	return scope.height;
}

int *scope_pointer()
{
	return scope.pixels;
}

int spectrum_length()
{
	return spectrum.length;
}

int spectrum_width()
{
	return spectrum.width;
}

int spectrum_height()
{
	return spectrum.height;
}

int *spectrum_pointer()
{
	return spectrum.pixels;
}

int spectrogram_length()
{
	return spectrogram.length;
}

int spectrogram_width()
{
	return spectrogram.width;
}

int spectrogram_height()
{
	return spectrogram.height;
}

int *spectrogram_pointer()
{
	return spectrogram.pixels;
}

int multiplex_length()
{
	return multiplex.length;
}

int multiplex_width()
{
	return multiplex.width;
}

int multiplex_height()
{
	return multiplex.height;
}

int *multiplex_pointer()
{
	return multiplex.pixels;
}

int constellation_length()
{
	return constellation.length;
}

int constellation_width()
{
	return constellation.width;
}

int constellation_height()
{
	return constellation.height;
}

int *constellation_pointer()
{
	return constellation.pixels;
}

int stereo_length()
{
	return stereo.length;
}

int stereo_width()
{
	return stereo.width;
}

int stereo_height()
{
	return stereo.height;
}

int *stereo_pointer()
{
	return stereo.pixels;
}
