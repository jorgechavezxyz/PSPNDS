#pragma once

#include <stdint.h>
#include <string.h>

// Plays the DS sound as long as real time asks for, at its own pitch.
//
// A DS frame holds 1/60 s of sound but may take 20 to 200 ms to emulate, so there is less
// sound than time. The emulator thread writes samples as the core makes them. The output
// thread reads them back in overlapping pieces: each piece starts a little further on in
// the recording than the last one did, by the speed the game runs at, and is joined where
// the waves match best (WSOLA). Speed is taken from how fast samples arrive.
//
// One writer, one reader, no lock: only write() changes m_wr and only read() changes the rest.
// Nothing here is seen by the emulated machine.

#ifdef PSPNDS_AUDIO_COUNTS // tests define it to read m_splices and the others
#define AUDIO_COUNT(what, n) (what += (n))
#else
#define AUDIO_COUNT(what, n) ((void)0)
#endif

class AudioStretch
{
public:
	enum {
		RING = 16384,       // stereo samples kept, a power of two
		PIECE = 2048,       // new samples in a piece, 46 ms
		OVERLAP = 384,      // joined to the piece before, 8.7 ms
		SEARCH = 448,       // furthest a join may move from its place, 10 ms
		DELAY = 4000,       // how far reading stays behind writing, about 90 ms of game time
		HOLD = 44100 / 4,   // go on this long when no samples come, then fade out
		FADE = 1024,
		COARSE = 8          // the first look for a join uses one sample in eight
	};

	void reset()
	{
		m_wr = 0;
		m_keep = 0;
		m_seenWr = 0;
		m_playing = false;
		m_starved = 0;
		m_fade = 0;
#ifdef PSPNDS_AUDIO_COUNTS
		m_splices = m_clamped = m_silent = m_dropped = 0;
#endif
	}

	// Emulator thread.
	void write(const int16_t *src, unsigned count)
	{
		const uint32_t wr = m_wr;
		if (wr - m_keep + count > RING) {
			AUDIO_COUNT(m_dropped, count);
			return;
		}
		for (unsigned i = 0; i < count; i++)
			at(wr + i) = Frame(src + i * 2);
		barrier(); // samples before the count that announces them
		m_wr = wr + count;
	}

	// Output thread. Always fills dst. With stop set, fades out and forgets what is waiting.
	void read(int16_t *dst, int count, bool stop)
	{
		while (count > 0) {
			if (!m_playing) {
				const uint32_t wr = m_wr;
				barrier();
				if (stop || wr - m_seenWr < DELAY + SEARCH) {
					if (stop)
						m_seenWr = wr;
					m_keep = m_seenWr;
					AUDIO_COUNT(m_silent, count);
					memset(dst, 0, count * 4);
					return;
				}
				start(wr);
			}
			if (m_left == 0)
				next_piece();
			int n = m_left < count ? m_left : count;
			copy(dst, n);
			for (int i = 0; i < n && m_rise < FADE; i++, m_rise++) {
				dst[i * 2] = dst[i * 2] * m_rise / FADE;
				dst[i * 2 + 1] = dst[i * 2 + 1] * m_rise / FADE;
			}
			if (stop || m_fade > 0 || m_starved > HOLD) {
				for (int i = 0; i < n; i++) {
					const int gain = m_fade < FADE ? FADE - m_fade : 0;
					dst[i * 2] = dst[i * 2] * gain / FADE;
					dst[i * 2 + 1] = dst[i * 2 + 1] * gain / FADE;
					m_fade++;
				}
				if (m_fade >= FADE) {
					m_playing = false;
					m_fade = 0;
					m_seenWr = m_keep = m_wr;
				}
			}
			dst += n * 2;
			count -= n;
		}
	}

	// Output thread. False once a stop has faded out.
	bool playing() const { return m_playing; }

#ifdef PSPNDS_AUDIO_COUNTS
	// Pieces joined away from their natural place, pieces that had to wait for samples,
	// silent samples, samples thrown away, and the speed in use.
	unsigned m_splices, m_clamped, m_silent, m_dropped;
	float speed() const { return m_tempo; }
#endif

private:
	struct __attribute__((aligned(4))) Frame {
		int16_t l, r;
		Frame() {}
		explicit Frame(const int16_t *s) : l(s[0]), r(s[1]) {}
	};

	Frame m_ring[RING];
	volatile uint32_t m_wr;     // samples ever written
	volatile uint32_t m_keep;   // samples from here on may still be read
	uint32_t m_seenWr;
	uint32_t m_from, m_old;     // next sample of this piece, and of the piece it is joined to
	float m_place;              // part of a sample left over from the last step
	uint32_t m_nominal;         // where this piece should start by speed alone
	float m_rate, m_tempo;      // samples arriving per sample played, and the speed in use
	int m_left, m_join;
	int m_starved;              // samples played since the last one came in
	int m_rise, m_fade;         // samples into the fade in and the fade out
	bool m_playing;

	static void barrier() { __asm__ volatile("" : : : "memory"); }
	Frame &at(uint32_t i) { return m_ring[i & (RING - 1)]; }
	int mono(uint32_t i) { const Frame &f = at(i); return (f.l + f.r) >> 1; }

	void start(uint32_t wr)
	{
		m_nominal = wr - DELAY;
		m_keep = m_nominal - SEARCH;
		m_from = m_nominal;
		m_place = 0;
		m_rate = m_tempo = 1.0f;
		m_seenWr = wr;
		m_left = PIECE;
		m_join = 0;
		m_starved = 0;
		m_rise = m_fade = 0;
		m_playing = true;
	}

	void next_piece()
	{
		const uint32_t wr = m_wr;
		barrier();
		const int arrived = (int)(wr - m_seenWr);
		m_seenWr = wr;
		m_starved = arrived ? 0 : m_starved + PIECE;

		// Follow the arrival rate, and lean towards the wanted delay.
		m_rate += ((float)arrived / PIECE - m_rate) * 0.15f;
		const float late = (float)((int)(wr - m_nominal) - (DELAY + PIECE / 2)) / DELAY;
		float tempo = m_rate * (1.0f + late);
		if (late > 0)
			tempo += late * late * 1.5f; // catch up at once when the game speeds up
		m_tempo = tempo < 0 ? 0 : tempo > 4.0f ? 4.0f : tempo;
		m_place += m_tempo * PIECE;
		const int step = (int)m_place;
		m_place -= step;
		m_nominal += step;

		const uint32_t last = wr - (PIECE + OVERLAP); // a piece and its tail must be there
		if ((int)(m_nominal - last) > 0) {
			m_nominal = last;
			AUDIO_COUNT(m_clamped, 1);
		}
		m_old = m_from;
		m_left = PIECE;
		m_join = 0;
		const int off = (int)(m_old - m_nominal);
		if (off < -SEARCH || off > SEARCH || (int)(m_old - last) > 0) {
			int high = (int)(last - m_nominal);
			m_from = best_join(m_nominal - SEARCH, SEARCH + (high < SEARCH ? high : SEARCH));
			m_join = OVERLAP;
			AUDIO_COUNT(m_splices, 1);
		}
		const uint32_t keep = m_nominal - SEARCH;
		barrier();
		m_keep = m_join && (int)(m_old - keep) < 0 ? m_old : keep;
	}

	// Compares the sound that would come next with range + 1 places from low on.
	uint32_t best_join(uint32_t low, int range)
	{
		enum { TAPS = OVERLAP / COARSE, PLACES = 2 * SEARCH / COARSE };
		int16_t want[TAPS], have[PLACES + TAPS];
		const int places = range / COARSE;
		int64_t energy = 0;
		for (int i = 0; i < TAPS; i++)
			want[i] = thin(m_old + i * COARSE);
		for (int i = 0; i < places + TAPS; i++)
			have[i] = thin(low + i * COARSE);
		for (int i = 0; i < TAPS; i++)
			energy += have[i] * have[i];
		int best = places / 2;
		float score = 0;
		for (int p = 0; p < places; p++) {
			int64_t sum = 0;
			for (int i = 0; i < TAPS; i++)
				sum += want[i] * have[p + i];
			rate(sum, energy, p, best, score);
			energy += have[p + TAPS] * have[p + TAPS] - have[p] * have[p];
		}
		if (score <= 0)
			return low + best * COARSE;

		int middle = best * COARSE;
		best = middle;
		score = 0;
		for (int p = middle - COARSE + 1; p < middle + COARSE; p++) {
			if (p < 0 || p > range)
				continue;
			int64_t sum = 0;
			energy = 0;
			for (int i = 0; i < OVERLAP; i += 3) {
				const int h = mono(low + p + i);
				sum += mono(m_old + i) * h;
				energy += h * h;
			}
			rate(sum, energy, p, best, score);
		}
		return low + best;
	}

	static void rate(int64_t sum, int64_t energy, int place, int &best, float &score)
	{
		if (sum <= 0)
			return;
		const float s = (float)(int32_t)(sum >> 8);
		const float v = s * s / ((float)(int32_t)(energy >> 8) + 1.0f);
		if (v > score) {
			score = v;
			best = place;
		}
	}

	int16_t thin(uint32_t i)
	{
		int sum = 0;
		for (int k = 0; k < COARSE; k++) {
			const Frame &f = at(i + k);
			sum += f.l + f.r;
		}
		return (int16_t)(sum / (2 * COARSE));
	}

	void copy(int16_t *dst, int count)
	{
		m_left -= count;
		for (; count > 0 && m_join > 0; count--, m_join--, dst += 2) {
			const Frame &f = at(m_from++);
			const Frame &o = at(m_old++);
			dst[0] = f.l + (o.l - f.l) * m_join / OVERLAP;
			dst[1] = f.r + (o.r - f.r) * m_join / OVERLAP;
		}
		while (count > 0) {
			const int here = m_from & (RING - 1);
			const int n = count < RING - here ? count : RING - here;
			memcpy(dst, &m_ring[here], n * 4);
			m_from += n;
			dst += n * 2;
			count -= n;
		}
	}
};

#undef AUDIO_COUNT
