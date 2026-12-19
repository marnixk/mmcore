#include "mmb_priv.h"
#include <math.h>
#include <stdbool.h>

#if defined(MMB_PLATFORM_POSIX)
#include <stdio.h>
#include <stdlib.h>
#include <sys/time.h>
/* Test hook: MMCORE_MIX_TRACE=path appends a real-time microsecond stamp on
 * every mmb_play_mix() call so a test can check the mixer cadence inside a
 * specific window (e.g. a HUB asset download). */
static FILE *s_mix_trace;
static int s_mix_trace_init;

static void mix_trace_mark(void)
{
	struct timeval tv;

	if (!s_mix_trace_init)
	{
		const char *path = getenv("MMCORE_MIX_TRACE");

		s_mix_trace_init = 1;
		if (path && *path)
		{
			s_mix_trace = fopen(path, "w");
			if (s_mix_trace)
				setvbuf(s_mix_trace, 0, _IOLBF, 0);
		}
	}
	if (s_mix_trace)
	{
		gettimeofday(&tv, 0);
		fprintf(s_mix_trace, "%lld\n",
			(long long)tv.tv_sec * 1000000LL + tv.tv_usec);
	}
}
#else
#define mix_trace_mark() ((void)0)
#endif

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define DR_MP3_NO_STDIO
#define DR_MP3_IMPLEMENTATION
#include "dr_mp3.h"

#include "hxcmod.h"

#undef ALIGN
#define JAR_XM_IMPLEMENTATION
#include "jar_xm.h"

/* S3M replay lives in a separate engine (ibxm). MOD and XM keep hxcmod and
 * jar_xm; ibxm is only reached for .S3M modules. */
#include "ibxm.h"

#define MIX_RATE     44100
#define MIX_CHUNK    512
#define MIX_PREROLL  1024
/* Keep ~320ms queued. A TERM repaint on another console can spend longer
 * than the old 160ms cushion inside paint and present before the poll loop
 * reaches the mixer again. 32 chunks cover that target from an empty queue. */
#define MIX_TARGET   ((MIX_RATE * 320) / 1000)
#define MIX_FILL_MAX 32

/* ibxm emits one tracker tick per replay_get_audio() call, so a whole tick has
 * to be held between mixer chunks. Tempo is >= 32, which makes the longest tick
 * (sample_rate * 5) / (32 * 2) frames; 65 stereo frames of scratch and a *4
 * factor match ibxm's calculate_mix_buf_len() at that tempo. */
#define S3M_MIX_INTS ((((MIX_RATE * 5) / 64) + 65) * 4)
static int s_s3m_mix[S3M_MIX_INTS];

/* One audio engine, one status: shared by every virtual console so playback
 * (and the mixer pump) survives a console switch. See mmb_priv.h. */
mmb_audio g_audio;

static drmp3 s_mp3;
static int s_mp3_on;
/* MP3 frames decode at the file's own rate (22.05, 32, 44.1 or 48 kHz) but
 * the mixer always produces MIX_RATE. Resample linearly across mixer calls so
 * duration and pitch match the source; without this a 48 kHz file played 8.8%
 * fast and a 22.05 kHz file ran at double speed (#1247). */
/* 48 kHz consumes ~558 source frames per 512 output frames; refills keep this
 * buffer topped up, so the cap only sets the decode batch size. */
#define MP3_SRC_CAP (MIX_CHUNK * 2 + 8)
static short s_mp3_src[MP3_SRC_CAP * 2];    /* stereo, source rate */
static short s_mp3_decode[MP3_SRC_CAP * 2]; /* decoder output before expansion */
static unsigned s_mp3_src_n;                /* frames held in s_mp3_src */
static unsigned s_mp3_src_i;                /* next source frame to read */
static double s_mp3_frac;                   /* position between src_i and +1 */
static double s_mp3_step = 1.0;             /* source frames per mixer frame */
static unsigned s_mp3_rate = MIX_RATE;      /* source rate of the last file */
static unsigned s_mp3_src_total;            /* decoded source frames (diag) */
static unsigned s_mp3_out_total;            /* mixed 44.1 kHz frames (diag) */
static void mp3_resample_reset(void);
static modcontext s_mod;
static int s_mod_on;
static jar_xm_context_t *s_xm;
static struct module *s_s3m_mod;
static struct replay *s_s3m;
static int s_s3m_n; /* stereo frames available in s_s3m_mix */
static int s_s3m_i; /* frames already consumed from s_s3m_mix */
static unsigned char *s_moddata;
static unsigned char *s_xmdata;
static unsigned char *s_mp3_data;
static unsigned char *s_wav;
static unsigned s_wav_n, s_wav_off;
static int s_wav_ch, s_wav_bits, s_wav_rate;
static char s_tts_cb[MMB_MAX_NAME];
static double s_tone_hz_l, s_tone_hz_r;
static double s_tone_ph_l, s_tone_ph_r;
static unsigned s_tone_left; /* ~0u = hold until STOP */
static unsigned s_mix_origin;
static unsigned s_pause_at;
static unsigned s_mix_at;
static unsigned s_mix_gap_ms;
static unsigned s_underruns;
static unsigned s_audio_resets;
static short s_pending[MIX_CHUNK * 2];
static unsigned s_pending_n;

/* ---- Additive WAV sound effects (#1474) ------------------------------- *
 * Effects are a small fixed pool of voices mixed on top of whatever the main
 * engine is producing (MP3/MOD/XM/S3M/WAV/TONE) inside emit_pcm(), so starting
 * or ending one never stops, restarts or rewinds the music. When no music is
 * playing the same voices are pumped on their own as a stream of silence plus
 * effects. Each voice owns a decoded copy of its WAV data and frees it when it
 * finishes, is stopped, or is stolen by a newer trigger. */
#define MMB_SFX_VOICES 4
typedef struct mmb_sfx_voice {
	unsigned char *data;
	unsigned n;   /* bytes of PCM payload */
	unsigned pos; /* next mixer frame to render from this voice */
	int ch, bits, rate;
	int vol;      /* 0..100 per-trigger gain */
	int owner;    /* console that triggered it, -1 = none */
	unsigned seq; /* start order; lowest is stolen first */
	int active;
} mmb_sfx_voice;

static mmb_sfx_voice s_sfx[MMB_SFX_VOICES];
static unsigned s_sfx_seq;
static int s_sfx_vol = 100; /* PLAY SFX VOLUME default */
/* Standalone pump flag: set while effects are being paced on their own
 * because no music engine is running. The music path reuses
 * s_mix_origin/g_audio.samples_decoded for its clock. */
static int s_sfx_pump;
static unsigned s_sfx_origin, s_sfx_decoded;

/* ---- MP3 streaming (#1150) -------------------------------------------- *
 * The MP3 path used to allocate a buffer the size of the whole file and hand
 * it to drmp3_init_memory(). A long track could not start until the entire
 * file was resident, and the allocation grew with the file. Instead the
 * decoder now pulls through a fixed read-ahead window over the VFS, so memory
 * stays bounded by that window plus dr_mp3's own decode buffer regardless of
 * file size, and playback begins after the first window. Reads go through
 * mmb_vfs_read_at() in fixed chunks, which cooperates with the chunked,
 * yielding physical backend (#1149). */
#define MP3_READAHEAD 32768

typedef struct mp3_stream {
	char path[132]; /* "X:" + the VFS's 128-byte absolute path */
	unsigned size;     /* file size in bytes */
	unsigned pos;      /* next logical byte offset to read */
	unsigned buf_off;  /* file offset of buf[0] */
	unsigned buf_len;  /* valid bytes in buf */
	unsigned char buf[MP3_READAHEAD];
} mp3_stream;

static mp3_stream s_mp3_stream;
/* Peak bytes the decoder obtained from the platform allocator; a diagnostic
 * proving the MP3 path allocates a bounded buffer, not the file size. */
static unsigned s_mp3_peak_alloc;

static void *mp3_stream_alloc(size_t sz, void *ud)
{
	void *p;
	(void)ud;
	if (!G.plat || !G.plat->alloc || sz > 0xFFFFFFFFu)
		return 0;
	p = G.plat->alloc((unsigned)sz);
	if (p && (unsigned)sz > s_mp3_peak_alloc)
		s_mp3_peak_alloc = (unsigned)sz;
	return p;
}

static void mp3_stream_free(void *p, void *ud)
{
	(void)ud;
	if (p && G.plat && G.plat->free)
		G.plat->free(p);
}

static size_t mp3_stream_read(void *ud, void *out, size_t want)
{
	mp3_stream *s = (mp3_stream *)ud;
	unsigned char *dst = (unsigned char *)out;
	size_t done = 0;

	while (done < want)
	{
		unsigned off, avail, take;
		if (s->pos >= s->buf_off &&
		    s->pos - s->buf_off < s->buf_len)
		{
			off = s->pos - s->buf_off;
			avail = s->buf_len - off;
			take = (unsigned)(want - done);
			if (take > avail)
				take = avail;
			memcpy(dst + done, s->buf + off, take);
			s->pos += take;
			done += take;
			continue;
		}
		if (s->pos >= s->size)
			break; /* end of stream */
		{
			unsigned rn = MP3_READAHEAD;
			unsigned got = 0;
			if (rn > s->size - s->pos)
				rn = s->size - s->pos;
			if (mmb_vfs_read_at(s->path, s->pos, s->buf, rn, &got) != 0 ||
			    got == 0)
			{
				/* Read failure: stop cleanly rather than spin. */
				s->buf_off = s->pos;
				s->buf_len = 0;
				break;
			}
			s->buf_off = s->pos;
			s->buf_len = got;
		}
	}
	return done;
}

static drmp3_bool32 mp3_stream_seek(void *ud, int offset, drmp3_seek_origin origin)
{
	mp3_stream *s = (mp3_stream *)ud;
	long long base, np;

	if (origin == DRMP3_SEEK_SET)
		base = 0;
	else if (origin == DRMP3_SEEK_CUR)
		base = (long long)s->pos;
	else if (origin == DRMP3_SEEK_END)
		base = (long long)s->size;
	else
		return DRMP3_FALSE;
	np = base + offset;
	if (np < 0 || (unsigned long long)np > s->size)
		return DRMP3_FALSE;
	s->pos = (unsigned)np;
	return DRMP3_TRUE;
}

static drmp3_bool32 mp3_stream_tell(void *ud, drmp3_int64 *cursor)
{
	mp3_stream *s = (mp3_stream *)ud;
	*cursor = (drmp3_int64)s->pos;
	return DRMP3_TRUE;
}

unsigned mmb_audio_mp3_buffer_peak(void)
{
	return s_mp3_peak_alloc;
}

/* #1247 diagnostics: source rate and frame counts for the last MP3, so a test
 * can prove the mixer resamples to 44.1 kHz instead of just replaying frames. */
unsigned mmb_audio_mp3_rate(void)
{
	return s_mp3_rate;
}

unsigned mmb_audio_mp3_src_frames(void)
{
	return s_mp3_src_total;
}

unsigned mmb_audio_mp3_out_frames(void)
{
	return s_mp3_out_total;
}

/* One-shot gain for the buffer play_begin() queues. mmb_play_*() reset the
 * gain to 100 by default; JUKE arms this first so its preroll is mixed at its
 * own volume instead of blasting at 100 for the first few ms (#1113). */
static int s_begin_vol_l, s_begin_vol_r, s_begin_vol_armed;
/* Gain applied to the first buffer emitted after play_begin(); a diagnostic
 * for "did the first sample use the set volume?" (#1113). */
static int s_first_mix_vol;
static int s_first_mix_valid;

void mmb_play_set_begin_vol(int vl, int vr)
{
	if (vl < 0 || vr < 0)
	{
		s_begin_vol_armed = 0;
		return;
	}
	s_begin_vol_l = vl;
	s_begin_vol_r = vr;
	s_begin_vol_armed = 1;
}

unsigned mmb_audio_first_mix_vol(void)
{
	return s_first_mix_valid ? (unsigned)s_first_mix_vol : 0xFFFFFFFFu;
}

/* ---- Visualiser tap (JUKE) -------------------------------------------- *
 * A cheap filter-bank: a chain of one-pole low-passes with increasing cutoff.
 * The difference between adjacent stages isolates a frequency band. This
 * avoids an FFT while still giving a lively spectrum for the player. The
 * scope ring holds the most recent downsampled waveform. */
#define VIZ_BANDS MMB_AUDIO_BANDS
#define VIZ_SCOPE MMB_AUDIO_SCOPE
static int s_ended_natural;
static float s_viz_lp[VIZ_BANDS + 1];
static float s_viz_alpha[VIZ_BANDS + 1];
static float s_viz_band[VIZ_BANDS];
static int s_viz_ready;
static short s_scope[VIZ_SCOPE];
static unsigned s_scope_w;

/* Adaptive spectrum gain (#1265). The filter bank's raw magnitudes depend
 * on the track's mix and master level, so ordinary music stayed in the dark
 * end of JUKE's ramp. Track a slow running average of each frame's loudest
 * band (what counts as "middle" intensity) and map it to most of a bar's
 * height. It rises in about 0.4 s so a loud passage does not pin every bar,
 * and falls over ~2.5 s so a quiet passage stays quiet. The reference is
 * frozen while stopped/paused, so resuming a track does not slam every bar
 * to full height. */
#define VIZ_REF_TAU_MS 2500.0f /* release: quiet -> reference falls slowly */
#define VIZ_REF_ATTACK_MS 400.0f /* loud -> reference catches up quickly   */
#define VIZ_REF_FLOOR  0.06f    /* never amplify silence into full bars    */
#define VIZ_REF_KNEE   0.75f    /* running-averaged loudest band lands here */
static float s_viz_ref;
static unsigned s_viz_ref_ms;
static int s_viz_ref_valid;

static void viz_init(void)
{
	int b;
	double nyq = (double)MIX_RATE * 0.45;
	for (b = 0; b <= VIZ_BANDS; b++)
	{
		double fc = 60.0 * pow(2.0, (double)b * 7.0 / (double)VIZ_BANDS);
		if (fc > nyq)
			fc = nyq;
		s_viz_alpha[b] =
			(float)(1.0 - exp(-2.0 * M_PI * fc / (double)MIX_RATE));
	}
	s_viz_ready = 1;
}

static void viz_tap(const short *pcm, unsigned nframes)
{
	unsigned i;

	if (!s_viz_ready)
		viz_init();
	for (i = 0; i < nframes; i++)
	{
		float x = (float)((int)pcm[i * 2] + (int)pcm[i * 2 + 1]) *
			  (1.0f / 131072.0f);
		int b;
		for (b = 0; b <= VIZ_BANDS; b++)
			s_viz_lp[b] += s_viz_alpha[b] * (x - s_viz_lp[b]);
		for (b = 0; b < VIZ_BANDS; b++)
		{
			float mag = s_viz_lp[b] - s_viz_lp[b + 1];
			if (mag < 0.0f)
				mag = -mag;
			if (mag > s_viz_band[b])
				s_viz_band[b] += (mag - s_viz_band[b]) * 0.5f;
			else
				s_viz_band[b] += (mag - s_viz_band[b]) * 0.08f;
		}
	}
	for (i = 0; i + 8 <= nframes; i += 8)
	{
		int m = ((int)pcm[i * 2] + (int)pcm[i * 2 + 1]) / 2;
		if (m > 32767)
			m = 32767;
		if (m < -32768)
			m = -32768;
		s_scope[s_scope_w & (VIZ_SCOPE - 1)] = (short)m;
		s_scope_w++;
	}
}

static void apply_vol(short *pcm, unsigned nframes)
{
	int i, n = (int)(nframes * 2);
	int vl = g_audio.vol_l, vr = g_audio.vol_r;
	if (!s_first_mix_valid)
	{
		s_first_mix_vol = vl;
		s_first_mix_valid = 1;
	}
	if (vl < 0) vl = 0;
	if (vl > 100) vl = 100;
	if (vr < 0) vr = 0;
	if (vr > 100) vr = 100;
	if (vl == 100 && vr == 100)
		return;
	for (i = 0; i < n; i += 2)
	{
		int l = (pcm[i] * vl) / 100;
		int r = (pcm[i + 1] * vr) / 100;
		if (l > 32767) l = 32767;
		if (l < -32768) l = -32768;
		if (r > 32767) r = 32767;
		if (r < -32768) r = -32768;
		pcm[i] = (short)l;
		pcm[i + 1] = (short)r;
	}
}

/* Frames are attributed to the music position while a track drives the
 * mixer, or to the standalone effect clock while effects play alone. */
static void audio_count(unsigned n)
{
	if (s_sfx_pump)
		s_sfx_decoded += n;
	else
		g_audio.samples_decoded += n;
}

static int flush_pending(void)
{
	int w;

	if (!s_pending_n)
		return 1;
	if (!G.opt.audio_on || !G.plat || !G.plat->audio_write)
	{
		audio_count(s_pending_n);
		s_pending_n = 0;
		return 1;
	}
	w = G.plat->audio_write(s_pending, s_pending_n);
	if (w < 0)
		w = 0;
	if ((unsigned)w >= s_pending_n)
	{
		audio_count(s_pending_n);
		s_pending_n = 0;
		return 1;
	}
	if (w > 0)
	{
		unsigned left = s_pending_n - (unsigned)w;
		memmove(s_pending, s_pending + (unsigned)w * 2,
			left * 2 * sizeof(short));
		s_pending_n = left;
		audio_count((unsigned)w);
	}
	return 0;
}

static int sat_add(int a, int b)
{
	int v = a + b;
	if (v > 32767)
		v = 32767;
	if (v < -32768)
		v = -32768;
	return v;
}

static int sfx_active_count(void)
{
	int i, n = 0;

	for (i = 0; i < MMB_SFX_VOICES; i++)
		if (s_sfx[i].active)
			n++;
	return n;
}

static void sfx_release(mmb_sfx_voice *v)
{
	if (v->data && G.plat && G.plat->free)
		G.plat->free(v->data);
	v->data = 0;
	v->n = v->pos = 0;
	v->ch = v->bits = v->rate = 0;
	v->vol = 0;
	v->owner = -1;
	v->active = 0;
}

/* Add every active effect into a music buffer (or a silent buffer when no
 * music engine is running). The music was already scaled by g_audio volume,
 * so each voice is scaled by its own gain and summed with saturation: the
 * sum can never wrap around and flip sign. */
static void mix_sfx_into(short *pcm, unsigned nframes)
{
	int v;

	for (v = 0; v < MMB_SFX_VOICES; v++)
	{
		mmb_sfx_voice *s = &s_sfx[v];
		unsigned i, bytes, rate, pos;
		int ch, gain;

		if (!s->active || !s->data)
			continue;
		ch = s->ch < 1 ? 1 : s->ch;
		bytes = (unsigned)(s->bits / 8) * (unsigned)ch;
		rate = s->rate > 0 ? (unsigned)s->rate : MIX_RATE;
		if (!bytes)
		{
			sfx_release(s);
			continue;
		}
		gain = s->vol;
		if (gain < 0)
			gain = 0;
		if (gain > 100)
			gain = 100;
		pos = s->pos;
		for (i = 0; i < nframes; i++)
		{
			unsigned src = (unsigned)((unsigned long)pos *
						  (unsigned long)rate / MIX_RATE);
			unsigned off = src * bytes;
			int l, r;

			if (off + bytes > s->n)
			{
				sfx_release(s);
				break;
			}
			if (s->bits == 16)
			{
				l = (short)(s->data[off] | (s->data[off + 1] << 8));
				if (ch > 1)
					r = (short)(s->data[off + 2] |
						    (s->data[off + 3] << 8));
				else
					r = l;
			}
			else
			{
				l = ((int)s->data[off] - 128) << 8;
				r = ch > 1 ?
					    (((int)s->data[off + 1] - 128) << 8) :
					    l;
			}
			l = l * gain / 100;
			r = r * gain / 100;
			pcm[i * 2] = (short)sat_add(pcm[i * 2], l);
			pcm[i * 2 + 1] = (short)sat_add(pcm[i * 2 + 1], r);
			pos++;
		}
		if (s->active)
			s->pos = pos;
	}
}

static unsigned emit_pcm(short *pcm, unsigned nframes)
{
	int w;

	if (!nframes)
		return 0;
	viz_tap(pcm, nframes);
	apply_vol(pcm, nframes);
	mix_sfx_into(pcm, nframes);
	if (!G.opt.audio_on || !G.plat || !G.plat->audio_write)
	{
		audio_count(nframes);
		return nframes;
	}
	w = G.plat->audio_write(pcm, nframes);
	if (w < 0)
		w = 0;
	if ((unsigned)w < nframes)
	{
		unsigned left = nframes - (unsigned)w;
		if (left > MIX_CHUNK)
			left = MIX_CHUNK;
		memcpy(s_pending, pcm + (unsigned)w * 2, left * 2 * sizeof(short));
		s_pending_n = left;
	}
	audio_count((unsigned)w);
	return (unsigned)w;
}

/* Effects-only output when no music engine is running: the buffer starts as
 * silence, so no music volume is applied and only the voice gains matter. */
static unsigned emit_sfx_only(short *pcm, unsigned nframes)
{
	int w;

	if (!nframes)
		return 0;
	mix_sfx_into(pcm, nframes);
	if (!G.opt.audio_on || !G.plat || !G.plat->audio_write)
	{
		audio_count(nframes);
		return nframes;
	}
	w = G.plat->audio_write(pcm, nframes);
	if (w < 0)
		w = 0;
	if ((unsigned)w < nframes)
	{
		unsigned left = nframes - (unsigned)w;
		if (left > MIX_CHUNK)
			left = MIX_CHUNK;
		memcpy(s_pending, pcm + (unsigned)w * 2, left * 2 * sizeof(short));
		s_pending_n = left;
	}
	audio_count((unsigned)w);
	return (unsigned)w;
}

static void play_teardown(void)
{
	if (s_mp3_on)
	{
		drmp3_uninit(&s_mp3);
		s_mp3_on = 0;
	}
	if (s_mod_on)
	{
		hxcmod_unload(&s_mod);
		s_mod_on = 0;
	}
	if (s_xm)
	{
		jar_xm_free_context(s_xm);
		s_xm = 0;
	}
	if (s_s3m)
	{
		dispose_replay(s_s3m);
		s_s3m = 0;
	}
	if (s_s3m_mod)
	{
		dispose_module(s_s3m_mod);
		s_s3m_mod = 0;
	}
	s_s3m_n = s_s3m_i = 0;
	if (s_moddata)
	{
		G.plat->free(s_moddata);
		s_moddata = 0;
	}
	if (s_xmdata)
	{
		G.plat->free(s_xmdata);
		s_xmdata = 0;
	}
	if (s_mp3_data)
	{
		G.plat->free(s_mp3_data);
		s_mp3_data = 0;
	}
	if (s_wav)
	{
		G.plat->free(s_wav);
		s_wav = 0;
	}
	s_wav_n = s_wav_off = 0;
	s_tts_cb[0] = 0;
	g_audio.playing = 0;
	g_audio.paused = 0;
	g_audio.samples_decoded = 0;
	g_audio.name[0] = 0;
	g_audio.owner = -1;
	s_tone_left = 0;
	s_tone_hz_l = s_tone_hz_r = 0;
	s_tone_ph_l = s_tone_ph_r = 0;
	s_pending_n = 0;
}

static void play_stop_engine(void)
{
	s_ended_natural = 0;
	if (G.plat && G.plat->audio_flush)
		G.plat->audio_flush();
	play_teardown();
}

/* Explicit stop: silence the shared engine for every console. */
void mmb_play_stop(void)
{
	mmb_sfx_stop_all();
	play_stop_engine();
}

/* Program-exit teardown: only this console's music and effects (#805). */
void mmb_play_stop_owned(void)
{
	mmb_sfx_stop_owned();
	if (g_audio.owner == g_console)
		play_stop_engine();
}

/* #1024: recover a backend left dirty by USB contention or a ring underrun.
 * Tear down and re-create the output device (DMA/ring state), drop any
 * unflushed output from the stalled device, and restart the mix gap/underrun
 * window. The decoder and playback state are kept, so a playing track resumes
 * cleanly in place without a reboot. */
static void do_play_reset(void)
{
	if (G.plat && G.plat->audio_reset)
		G.plat->audio_reset();
	s_pending_n = 0;
	s_mix_gap_ms = 0;
	s_underruns = 0;
	s_mix_at = 0;
	s_audio_resets++;
}

void mmb_audio_apply_options(void)
{
	if (!G.plat)
		return;
	if (G.plat->audio_set_target)
		G.plat->audio_set_target(G.opt.audio_target);
	if (G.plat->audio_enable)
		G.plat->audio_enable(G.opt.audio_on);
}

static int load_bytes(const char *path, unsigned char **out, unsigned *n)
{
	int sz = mmb_vfs_size(path);
	unsigned got = 0;
	if (sz < 0)
		return -1;
	*out = G.plat->alloc((unsigned)sz);
	if (!*out)
		return -1;
	if (mmb_vfs_read(path, *out, (unsigned)sz, &got) != 0)
	{
		G.plat->free(*out);
		*out = 0;
		return -1;
	}
	*n = got;
	return 0;
}

/* Decode a PCM WAV file into a heap buffer. *out->data is allocated with the
 * platform allocator and the caller owns it. Shared by the primary PLAY WAV
 * engine and the effect voices. */
typedef struct wav_pcm {
	unsigned char *data;
	unsigned n;
	int ch, bits, rate;
} wav_pcm;

static int wav_load_buf(const unsigned char *buf, unsigned n, wav_pcm *out)
{
	unsigned pos, data_off = 0, data_sz = 0;
	int ch = 1, bits = 16, rate = MIX_RATE, fmt = 1;

	if (!out)
		return -1;
	out->data = 0;
	out->n = 0;
	out->ch = out->bits = out->rate = 0;
	if (!buf || n < 44)
		return -1;
	if (memcmp(buf, "RIFF", 4) != 0 || memcmp(buf + 8, "WAVE", 4) != 0)
		return -1;
	pos = 12;
	while (pos + 8 <= n)
	{
		unsigned sz = (unsigned)buf[pos + 4] | ((unsigned)buf[pos + 5] << 8) |
			      ((unsigned)buf[pos + 6] << 16) | ((unsigned)buf[pos + 7] << 24);
		if (memcmp(buf + pos, "fmt ", 4) == 0 && pos + 8 + sz <= n && sz >= 16)
		{
			fmt = buf[pos + 8] | (buf[pos + 9] << 8);
			ch = buf[pos + 10] | (buf[pos + 11] << 8);
			rate = (int)((unsigned)buf[pos + 12] | ((unsigned)buf[pos + 13] << 8) |
				     ((unsigned)buf[pos + 14] << 16) | ((unsigned)buf[pos + 15] << 24));
			bits = buf[pos + 22] | (buf[pos + 23] << 8);
		}
		else if (memcmp(buf + pos, "data", 4) == 0)
		{
			data_off = pos + 8;
			data_sz = sz;
			if (data_off + data_sz > n)
				data_sz = n - data_off;
			break;
		}
		pos += 8 + ((sz + 1) & ~1u);
	}
	if (fmt != 1 || !data_sz || (bits != 8 && bits != 16))
		return -1;
	out->data = G.plat->alloc(data_sz);
	if (!out->data)
		return -1;
	memcpy(out->data, buf + data_off, data_sz);
	out->n = data_sz;
	out->ch = ch;
	out->bits = bits;
	out->rate = rate > 0 ? rate : MIX_RATE;
	return 0;
}

static int wav_load(const char *path, wav_pcm *out)
{
	unsigned n = 0;
	unsigned char *buf = 0;
	int rc;

	if (load_bytes(path, &buf, &n) != 0)
		return -1;
	rc = wav_load_buf(buf, n, out);
	G.plat->free(buf);
	return rc;
}

void mmb_sfx_stop_all(void)
{
	int i;

	for (i = 0; i < MMB_SFX_VOICES; i++)
		sfx_release(&s_sfx[i]);
	s_sfx_pump = 0;
}

void mmb_sfx_stop_owned(void)
{
	int i;

	for (i = 0; i < MMB_SFX_VOICES; i++)
		if (s_sfx[i].active && s_sfx[i].owner == g_console)
			sfx_release(&s_sfx[i]);
	if (!sfx_active_count())
		s_sfx_pump = 0;
}

int mmb_sfx_active(void)
{
	return sfx_active_count();
}

void mmb_sfx_set_volume(int volume)
{
	if (volume < 0)
		volume = 0;
	if (volume > 100)
		volume = 100;
	s_sfx_vol = volume;
}

int mmb_sfx_volume(void)
{
	return s_sfx_vol;
}

static int sfx_start(wav_pcm *w, int volume)
{
	mmb_sfx_voice *v = 0;
	int i;

	for (i = 0; i < MMB_SFX_VOICES; i++)
		if (!s_sfx[i].active)
		{
			v = &s_sfx[i];
			break;
		}
	if (!v)
	{
		/* All voices busy: replace the oldest trigger (smallest seq). */
		v = &s_sfx[0];
		for (i = 1; i < MMB_SFX_VOICES; i++)
			if (s_sfx[i].seq < v->seq)
				v = &s_sfx[i];
		sfx_release(v);
	}
	v->data = w->data;
	v->n = w->n;
	v->pos = 0;
	v->ch = w->ch;
	v->bits = w->bits;
	v->rate = w->rate;
	v->vol = volume < 0 ? s_sfx_vol : volume;
	if (v->vol < 0)
		v->vol = 0;
	if (v->vol > 100)
		v->vol = 100;
	v->owner = g_console;
	s_sfx_seq++;
	if (!s_sfx_seq)
		s_sfx_seq = 1;
	v->seq = s_sfx_seq;
	v->active = 1;
	/* If music is playing this just adds the new voice to the next mix;
	 * with no music the standalone pump rebases its clock and starts. */
	if (!g_audio.playing)
		s_sfx_pump = 0;
	mmb_play_mix();
	return 0;
}

int mmb_sfx_play(const char *path, int volume)
{
	wav_pcm w;

	if (!path || !path[0])
		return -1;
	if (wav_load(path, &w) != 0)
		return -1;
	return sfx_start(&w, volume);
}

int mmb_sfx_play_buf(unsigned char *file, unsigned n, int volume)
{
	wav_pcm w;
	int rc;

	if (!file)
		return -1;
	rc = wav_load_buf(file, n, &w);
	G.plat->free(file);
	if (rc != 0)
		return -1;
	return sfx_start(&w, volume);
}

unsigned mmb_audio_position(void)
{
	return g_audio.samples_decoded;
}

static void play_begin(int kind, const char *path)
{
	g_audio.playing = kind;
	g_audio.paused = 0;
	/* Use the caller's armed gain (JUKE) for the preroll, else the historical
	 * reset to 100. Consume the arm so the next PLAY starts at 100 again. */
	if (s_begin_vol_armed)
	{
		g_audio.vol_l = s_begin_vol_l;
		g_audio.vol_r = s_begin_vol_r;
		s_begin_vol_armed = 0;
	}
	else
	{
		g_audio.vol_l = G.opt.volume_l;
		g_audio.vol_r = G.opt.volume_r;
	}
	s_first_mix_valid = 0;
	g_audio.samples_decoded = 0;
	g_audio.name[0] = 0;
	g_audio.owner = g_console;
	if (path)
		strncpy(g_audio.name, path, sizeof(g_audio.name) - 1);
	s_mix_origin = mmb_now_ms();
	s_pause_at = 0;
	s_mix_at = 0;
	s_mix_gap_ms = 0;
	s_underruns = 0;
	mmb_audio_apply_options();
	/* Queue a DMA preroll before the caller redraws HDMI. */
	mmb_play_mix();
}

int mmb_play_mp3(const char *path)
{
	drmp3_allocation_callbacks allocs;
	int sz;

	mmb_play_stop();
	/* Resolve to an absolute "X:/..." path now: reads continue after PLAY
	 * returns, so a later CHDIR must not retarget the stream. */
	if (mmb_vfs_resolve(path, s_mp3_stream.path,
			    sizeof(s_mp3_stream.path)) != 0)
		return -1;
	sz = mmb_vfs_size(s_mp3_stream.path);
	if (sz <= 0)
		return -1;
	s_mp3_stream.size = (unsigned)sz;
	s_mp3_stream.pos = 0;
	s_mp3_stream.buf_off = 0;
	s_mp3_stream.buf_len = 0;
	s_mp3_peak_alloc = 0;
	/* Route dr_mp3's decode buffer through the platform allocator so it is
	 * accounted for (and bounded) like the rest of the audio path. */
	allocs.pUserData = 0;
	allocs.onMalloc = mp3_stream_alloc;
	allocs.onRealloc = 0;
	allocs.onFree = mp3_stream_free;
	if (!drmp3_init(&s_mp3, mp3_stream_read, mp3_stream_seek, mp3_stream_tell,
			0, &s_mp3_stream, &allocs))
		return -1;
	mp3_resample_reset();
	s_mp3_on = 1;
	play_begin(1, path);
	return 0;
}

/* In-memory variant for URL loads: takes ownership of `file`. */
int mmb_play_mp3_buf(unsigned char *file, unsigned n, const char *name)
{
	drmp3_allocation_callbacks allocs;

	if (!file || n == 0)
	{
		if (file)
			G.plat->free(file);
		return -1;
	}
	mmb_play_stop();
	s_mp3_peak_alloc = 0;
	allocs.pUserData = 0;
	allocs.onMalloc = mp3_stream_alloc;
	allocs.onRealloc = 0;
	allocs.onFree = mp3_stream_free;
	s_mp3_data = file;
	if (!drmp3_init_memory(&s_mp3, s_mp3_data, n, &allocs))
	{
		G.plat->free(s_mp3_data);
		s_mp3_data = 0;
		return -1;
	}
	mp3_resample_reset();
	s_mp3_on = 1;
	play_begin(1, name);
	return 0;
}

int mmb_play_mod(const char *path)
{
	unsigned n = 0;
	mmb_play_stop();
	if (load_bytes(path, &s_moddata, &n) != 0)
		return -1;
	hxcmod_init(&s_mod);
	hxcmod_setcfg(&s_mod, MIX_RATE, 1, 1);
	if (!hxcmod_load(&s_mod, s_moddata, (int)n))
		return -1;
	s_mod_on = 1;
	play_begin(2, path);
	return 0;
}

int mmb_play_mod_buf(unsigned char *file, unsigned n, const char *name)
{
	if (!file)
		return -1;
	mmb_play_stop();
	s_moddata = file;
	hxcmod_init(&s_mod);
	hxcmod_setcfg(&s_mod, MIX_RATE, 1, 1);
	if (!hxcmod_load(&s_mod, s_moddata, (int)n))
	{
		G.plat->free(s_moddata);
		s_moddata = 0;
		return -1;
	}
	s_mod_on = 1;
	play_begin(2, name);
	return 0;
}

int mmb_play_xm(const char *path)
{
	unsigned n = 0;
	mmb_play_stop();
	if (load_bytes(path, &s_xmdata, &n) != 0)
		return -1;
	if (jar_xm_create_context_safe(&s_xm, (const char *)s_xmdata, n, MIX_RATE) != 0)
		return -1;
	/* Tracker modules play once: mix_* stops at the engine's song-end signal
	 * (see the one-shot policy in docs/help/play.txt), so JUKE advances its
	 * queue instead of looping the module forever. */
	play_begin(3, path);
	return 0;
}

int mmb_play_xm_buf(unsigned char *file, unsigned n, const char *name)
{
	if (!file)
		return -1;
	mmb_play_stop();
	s_xmdata = file;
	if (jar_xm_create_context_safe(&s_xm, (const char *)s_xmdata, n, MIX_RATE) != 0)
	{
		G.plat->free(s_xmdata);
		s_xmdata = 0;
		return -1;
	}
	play_begin(3, name);
	return 0;
}

int mmb_play_s3m(const char *path)
{
	unsigned n = 0;
	unsigned char *data = 0;
	struct data d;
	char msg[64];

	mmb_play_stop();
	if (load_bytes(path, &data, &n) != 0)
		return -1;
	d.buffer = (char *)data;
	d.length = (int)n;
	s_s3m_mod = module_load(&d, msg);
	G.plat->free(data);
	if (!s_s3m_mod)
		return -1;
	/* ibxm sizes its mix scratch for tempo >= 32; a malformed header can
	 * carry a slower default, so fold that back to the usual 125 BPM. */
	if (s_s3m_mod->default_tempo != 0 && s_s3m_mod->default_tempo < 32)
		s_s3m_mod->default_tempo = 125;
	s_s3m = new_replay(s_s3m_mod, MIX_RATE, 1);
	if (!s_s3m)
	{
		dispose_module(s_s3m_mod);
		s_s3m_mod = 0;
		return -1;
	}
	s_s3m_n = s_s3m_i = 0;
	play_begin(6, path);
	return 0;
}

int mmb_play_s3m_buf(unsigned char *file, unsigned n, const char *name)
{
	struct data d;
	char msg[64];

	if (!file)
		return -1;
	mmb_play_stop();
	d.buffer = (char *)file;
	d.length = (int)n;
	s_s3m_mod = module_load(&d, msg);
	G.plat->free(file);
	if (!s_s3m_mod)
		return -1;
	if (s_s3m_mod->default_tempo != 0 && s_s3m_mod->default_tempo < 32)
		s_s3m_mod->default_tempo = 125;
	s_s3m = new_replay(s_s3m_mod, MIX_RATE, 1);
	if (!s_s3m)
	{
		dispose_module(s_s3m_mod);
		s_s3m_mod = 0;
		return -1;
	}
	s_s3m_n = s_s3m_i = 0;
	play_begin(6, name);
	return 0;
}

int mmb_play_wav(const char *path)
{
	wav_pcm w;

	mmb_play_stop();
	if (wav_load(path, &w) != 0)
		return -1;
	s_wav = w.data;
	s_wav_n = w.n;
	s_wav_off = 0;
	s_wav_ch = w.ch;
	s_wav_bits = w.bits;
	s_wav_rate = w.rate;
	play_begin(5, path);
	return 0;
}

int mmb_play_wav_buf(unsigned char *file, unsigned n, const char *name)
{
	wav_pcm w;
	int rc;

	if (!file)
		return -1;
	rc = wav_load_buf(file, n, &w);
	G.plat->free(file);
	if (rc != 0)
		return -1;
	mmb_play_stop();
	s_wav = w.data;
	s_wav_n = w.n;
	s_wav_off = 0;
	s_wav_ch = w.ch;
	s_wav_bits = w.bits;
	s_wav_rate = w.rate;
	play_begin(5, name);
	return 0;
}

static unsigned due_frames_for(unsigned origin, unsigned decoded)
{
	unsigned free_n = ~0u;

	if (G.opt.audio_on && G.plat && G.plat->audio_free_frames)
		free_n = G.plat->audio_free_frames();

	if (G.opt.audio_on && G.plat && G.plat->audio_have_device &&
	    G.plat->audio_have_device())
	{
		unsigned queued = 0;
		unsigned room;

		if (G.plat->audio_queued_frames)
			queued = G.plat->audio_queued_frames();
		if (queued >= MIX_TARGET)
			return 0;
		room = MIX_TARGET - queued;
		if (free_n < room)
			room = free_n;
		if (room > MIX_CHUNK)
			room = MIX_CHUNK;
		return room;
	}

	{
		unsigned elapsed = mmb_now_ms() - origin;
		unsigned due = MIX_PREROLL +
			(unsigned)((unsigned long)elapsed * MIX_RATE / 1000u);
		if (due < decoded)
			return 0;
		due -= decoded;
		if (due > MIX_CHUNK)
			due = MIX_CHUNK;
		if (free_n < due)
			due = free_n;
		return due;
	}
}

static unsigned due_frames(void)
{
	return due_frames_for(s_mix_origin, g_audio.samples_decoded);
}

static unsigned sfx_due_frames(void)
{
	return due_frames_for(s_sfx_origin, s_sfx_decoded);
}

static void mp3_resample_reset(void)
{
	unsigned rate = s_mp3.sampleRate;

	if (rate == 0)
		rate = MIX_RATE;
	s_mp3_rate = rate;
	s_mp3_step = (double)rate / (double)MIX_RATE;
	if (!(s_mp3_step > 0.0))
		s_mp3_step = 1.0;
	s_mp3_src_n = s_mp3_src_i = 0;
	s_mp3_frac = 0.0;
	s_mp3_src_total = s_mp3_out_total = 0;
}

/* Top up the source buffer to capacity, keeping unconsumed frames at the
 * front. Stops early at end of stream. */
static void mp3_fill(void)
{
	unsigned move = s_mp3_src_i;

	if (move >= s_mp3_src_n)
	{
		s_mp3_src_n = 0;
		s_mp3_src_i = 0;
	}
	else if (move)
	{
		unsigned left = s_mp3_src_n - move;

		memmove(s_mp3_src, s_mp3_src + move * 2,
			left * 2 * sizeof(short));
		s_mp3_src_n = left;
		s_mp3_src_i = 0;
	}
	while (s_mp3_src_n < MP3_SRC_CAP)
	{
		drmp3_uint64 got = drmp3_read_pcm_frames_s16(
			&s_mp3, MP3_SRC_CAP - s_mp3_src_n, s_mp3_decode);
		unsigned i, ch = (unsigned)s_mp3.channels;

		if (got == 0)
			break;
		if (ch < 1)
			ch = 1;
		for (i = 0; i < (unsigned)got; i++)
		{
			short l = s_mp3_decode[i * ch];
			short r = ch > 1 ? s_mp3_decode[i * ch + 1] : l;

			s_mp3_src[(s_mp3_src_n + i) * 2] = l;
			s_mp3_src[(s_mp3_src_n + i) * 2 + 1] = r;
		}
		s_mp3_src_total += (unsigned)got;
		s_mp3_src_n += (unsigned)got;
	}
}

static short mp3_clip(double v)
{
	if (v > 32767.0)
		return 32767;
	if (v < -32768.0)
		return -32768;
	return (short)(v + (v >= 0.0 ? 0.5 : -0.5));
}

static int mix_mp3(unsigned nframes)
{
	short pcm[MIX_CHUNK * 2];
	unsigned i = 0;

	while (i < nframes)
	{
		unsigned a;
		double f;
		int l0, l1, r0, r1;

		if (s_mp3_src_i + 2 > s_mp3_src_n)
		{
			mp3_fill();
			if (s_mp3_src_i >= s_mp3_src_n)
				break;
			if (s_mp3_src_i + 2 > s_mp3_src_n)
			{
				/* Last source frame: hold it, no neighbour left. */
				pcm[i * 2] = s_mp3_src[s_mp3_src_i * 2];
				pcm[i * 2 + 1] = s_mp3_src[s_mp3_src_i * 2 + 1];
				i++;
				s_mp3_src_i++;
				break;
			}
		}
		a = s_mp3_src_i;
		f = s_mp3_frac;
		l0 = s_mp3_src[a * 2];
		l1 = s_mp3_src[(a + 1) * 2];
		r0 = s_mp3_src[a * 2 + 1];
		r1 = s_mp3_src[(a + 1) * 2 + 1];
		pcm[i * 2] = mp3_clip((double)l0 + (double)(l1 - l0) * f);
		pcm[i * 2 + 1] = mp3_clip((double)r0 + (double)(r1 - r0) * f);
		i++;
		s_mp3_frac += s_mp3_step;
		while (s_mp3_frac >= 1.0)
		{
			s_mp3_frac -= 1.0;
			s_mp3_src_i++;
		}
	}
	if (!i)
		return 0;
	s_mp3_out_total += i;
	emit_pcm(pcm, i);
	return i >= nframes ? 1 : 0;
}

static int mix_mod(unsigned nframes)
{
	msample pcm[MIX_CHUNK * 2];
	int done;

	/* noloop=1: hxcmod returns 1 (and stops in place) once tablepos runs
	 * past the song length. Honour in-pattern loops/jumps inside the song;
	 * only the order-list wrap ends it. Zero the tail so a partial final
	 * chunk is silence, not stale stack. */
	memset(pcm, 0, sizeof(pcm));
	done = hxcmod_fillbuffer(&s_mod, pcm, nframes, 0, 1);
	emit_pcm((short *)pcm, nframes);
	return done ? 0 : 1;
}

static int mix_xm(unsigned nframes)
{
	float tmp[MIX_CHUNK * 2];
	short pcm[MIX_CHUNK * 2];
	unsigned i;
	jar_xm_generate_samples(s_xm, tmp, nframes);
	for (i = 0; i < nframes * 2; i++)
	{
		int v = (int)(tmp[i] * 32767.0f);
		if (v > 32767) v = 32767;
		if (v < -32768) v = -32768;
		pcm[i] = (short)v;
	}
	emit_pcm(pcm, nframes);
	/* jar_xm wraps to the restart position at song end; report one-shot
	 * playback so JUKE advances instead of looping forever. */
	return jar_xm_song_finished(s_xm) ? 0 : 1;
}

static int mix_s3m(unsigned nframes)
{
	short pcm[MIX_CHUNK * 2];
	unsigned i, take;

	if (s_s3m_i >= s_s3m_n)
	{
		s_s3m_n = replay_get_audio(s_s3m, s_s3m_mix, 0);
		s_s3m_i = 0;
		if (s_s3m_n <= 0)
			return 0;
	}
	take = (unsigned)(s_s3m_n - s_s3m_i);
	if (take > nframes)
		take = nframes;
	for (i = 0; i < take; i++)
	{
		int l = s_s3m_mix[(s_s3m_i + (int)i) * 2];
		int r = s_s3m_mix[(s_s3m_i + (int)i) * 2 + 1];
		if (l > 32767) l = 32767;
		if (l < -32768) l = -32768;
		if (r > 32767) r = 32767;
		if (r < -32768) r = -32768;
		pcm[i * 2] = (short)l;
		pcm[i * 2 + 1] = (short)r;
	}
	s_s3m_i += (int)take;
	emit_pcm(pcm, take);
	/* ibxm wraps the sequence at song end; one-shot so JUKE advances. */
	return replay_song_finished(s_s3m) ? 0 : 1;
}

static int mix_tone(unsigned nframes)
{
	short pcm[MIX_CHUNK * 2];
	unsigned i;
	double step_l = 2.0 * M_PI * s_tone_hz_l / (double)MIX_RATE;
	double step_r = 2.0 * M_PI * s_tone_hz_r / (double)MIX_RATE;

	if (s_tone_left != ~0u)
	{
		if (s_tone_left == 0)
			return 0;
		if (nframes > s_tone_left)
			nframes = s_tone_left;
	}
	for (i = 0; i < nframes; i++)
	{
		pcm[i * 2] = (short)(sin(s_tone_ph_l) * 8000.0);
		pcm[i * 2 + 1] = (short)(sin(s_tone_ph_r) * 8000.0);
		s_tone_ph_l += step_l;
		s_tone_ph_r += step_r;
		if (s_tone_ph_l > 2.0 * M_PI) s_tone_ph_l -= 2.0 * M_PI;
		if (s_tone_ph_r > 2.0 * M_PI) s_tone_ph_r -= 2.0 * M_PI;
	}
	emit_pcm(pcm, nframes);
	if (s_tone_left != ~0u)
	{
		if (s_tone_left <= nframes)
		{
			s_tone_left = 0;
			return 0;
		}
		s_tone_left -= nframes;
	}
	return 1;
}

static int mix_wav(unsigned nframes)
{
	short pcm[MIX_CHUNK * 2];
	unsigned i, pos;
	int ch = s_wav_ch < 1 ? 1 : s_wav_ch;
	int bytes = (s_wav_bits / 8) * ch;
	unsigned rate = s_wav_rate > 0 ? (unsigned)s_wav_rate : MIX_RATE;

	if (!s_wav || bytes <= 0)
		return 0;
	pos = s_wav_off;
	for (i = 0; i < nframes; i++)
	{
		unsigned src = (unsigned)((unsigned long)pos * (unsigned long)rate / MIX_RATE);
		unsigned off = src * (unsigned)bytes;
		int l = 0, r = 0;
		if (off + (unsigned)bytes > s_wav_n)
		{
			s_wav_off = s_wav_n;
			if (i)
				emit_pcm(pcm, i);
			return 0;
		}
		if (s_wav_bits == 16)
		{
			l = (short)(s_wav[off] | (s_wav[off + 1] << 8));
			if (ch > 1)
				r = (short)(s_wav[off + 2] | (s_wav[off + 3] << 8));
			else
				r = l;
		}
		else
		{
			l = ((int)s_wav[off] - 128) << 8;
			r = ch > 1 ? ((int)s_wav[off + 1] - 128) << 8 : l;
		}
		pcm[i * 2] = (short)l;
		pcm[i * 2 + 1] = (short)r;
		pos++;
	}
	s_wav_off = pos;
	emit_pcm(pcm, nframes);
	return 1;
}

unsigned mmb_audio_mix_gap_ms(void)
{
	return s_mix_gap_ms;
}

unsigned mmb_audio_underruns(void)
{
	return s_underruns;
}

unsigned mmb_audio_resets(void)
{
	return s_audio_resets;
}

void mmb_play_mix(void)
{
	unsigned n;
	unsigned now;
	unsigned gap;
	int keep = 1;
	int loops;
	int music;
	static int busy;

	mix_trace_mark();
	if (busy)
		return;
	music = g_audio.playing && !g_audio.paused;
	if (!music && !mmb_sfx_active())
	{
		s_sfx_pump = 0;
		return;
	}
	now = mmb_now_ms();
	if (g_audio.playing && g_audio.paused)
	{
		/* PLAY PAUSE holds the whole output, effects included. */
		s_mix_at = now;
		return;
	}
	busy = 1;
	if (!music)
	{
		/* No music engine: pace a stream of silence plus any live effects
		 * on its own clock, so an effect plays even when only it is active. */
		short pcm[MIX_CHUNK * 2];

		if (!s_sfx_pump)
		{
			s_sfx_pump = 1;
			s_sfx_origin = now;
			s_sfx_decoded = 0;
		}
		if (!flush_pending())
		{
			busy = 0;
			return;
		}
		for (loops = 0; loops < MIX_FILL_MAX; loops++)
		{
			n = sfx_due_frames();
			if (n == 0)
				break;
			memset(pcm, 0, n * 2 * sizeof(short));
			emit_sfx_only(pcm, n);
			if (!mmb_sfx_active())
				break;
			if (s_pending_n)
				break;
		}
		if (!mmb_sfx_active())
		{
			if (G.plat && G.plat->audio_kick)
				G.plat->audio_kick();
			s_sfx_pump = 0;
		}
		busy = 0;
		return;
	}
	s_sfx_pump = 0;
	if (s_mix_at != 0)
	{
		gap = now - s_mix_at;
		if (gap > s_mix_gap_ms)
			s_mix_gap_ms = gap;
		if (G.opt.audio_on && G.plat && G.plat->audio_have_device &&
		    G.plat->audio_have_device() && G.plat->audio_queued_frames &&
		    G.plat->audio_queued_frames() == 0)
			s_underruns++;
	}
	s_mix_at = now;
	if (!flush_pending())
	{
		busy = 0;
		return;
	}
	for (loops = 0; loops < MIX_FILL_MAX; loops++)
	{
		n = due_frames();
		if (n == 0)
			break;
		if (g_audio.playing == 1 && s_mp3_on)
			keep = mix_mp3(n);
		else if (g_audio.playing == 2 && s_mod_on)
			keep = mix_mod(n);
		else if (g_audio.playing == 3 && s_xm)
			keep = mix_xm(n);
		else if (g_audio.playing == 6 && s_s3m)
			keep = mix_s3m(n);
		else if (g_audio.playing == 4)
			keep = mix_tone(n);
		else if (g_audio.playing == 5)
			keep = mix_wav(n);
		else
			keep = 0;
		if (!keep)
			break;
		if (s_pending_n)
			break;
	}
	if (!keep)
	{
		(void)flush_pending();
		if (G.plat && G.plat->audio_kick)
			G.plat->audio_kick();
		s_ended_natural = 1;
		play_teardown();
	}
	busy = 0;
}

void mmb_play_pause(int on)
{
	if (!g_audio.playing)
		return;
	if (on && !g_audio.paused)
	{
		g_audio.paused = 1;
		s_pause_at = mmb_now_ms();
	}
	else if (!on && g_audio.paused)
	{
		g_audio.paused = 0;
		s_mix_origin += mmb_now_ms() - s_pause_at;
	}
}

/* 1 once after the current track reached its end by itself (not PLAY STOP). */
int mmb_play_take_ended(void)
{
	int e = s_ended_natural;
	s_ended_natural = 0;
	return e;
}

void mmb_audio_spectrum(float *bands, int nbands)
{
	int i, live;
	float raw[VIZ_BANDS], loud = 0.0f, gain, ref;
	unsigned now;

	if (!bands || nbands <= 0)
		return;
	live = g_audio.playing && !g_audio.paused;
	if (!live)
	{
		for (i = 0; i < VIZ_BANDS; i++)
			s_viz_band[i] *= 0.6f;
	}
	for (i = 0; i < VIZ_BANDS; i++)
	{
		float v = sqrtf(s_viz_band[i] * 12.0f);
		if (v > 1.0f)
			v = 1.0f;
		raw[i] = v;
		if (v > loud)
			loud = v;
	}

	/* Update the running reference only while audio is actually playing.
	 * The timestamp still advances while paused so resuming does not apply
	 * one huge catch-up step. */
	now = mmb_now_ms();
	if (live)
	{
		if (!s_viz_ref_valid)
		{
			if (loud > 0.0f)
			{
				s_viz_ref = loud;
				s_viz_ref_valid = 1;
			}
		}
		else if (now != s_viz_ref_ms)
		{
			unsigned dt = now - s_viz_ref_ms;
			float tau = loud > s_viz_ref ? VIZ_REF_ATTACK_MS
						     : VIZ_REF_TAU_MS;
			float a;

			/* A long pause must not jump the average in one step. */
			if (dt > 250u)
				dt = 250u;
			a = 1.0f - expf(-(float)dt / tau);
			s_viz_ref += (loud - s_viz_ref) * a;
		}
	}
	s_viz_ref_ms = now;

	ref = s_viz_ref_valid ? s_viz_ref : 0.0f;
	if (ref < VIZ_REF_FLOOR)
		ref = VIZ_REF_FLOOR;
	gain = VIZ_REF_KNEE / ref;
	for (i = 0; i < nbands; i++)
	{
		float v = i < VIZ_BANDS ? raw[i] * gain : 0.0f;
		if (v > 1.0f)
			v = 1.0f;
		bands[i] = v;
	}
}

int mmb_audio_scope(short *out, int n)
{
	int i;

	if (!out || n <= 0)
		return 0;
	if (n > VIZ_SCOPE)
		n = VIZ_SCOPE;
	for (i = 0; i < n; i++)
	{
		unsigned idx = (s_scope_w - (unsigned)n + (unsigned)i) &
			       (unsigned)(VIZ_SCOPE - 1);
		out[i] = s_scope[idx];
	}
	return n;
}

static int title_clean(char *s)
{
	char *r, *w;

	if (!s)
		return 0;
	r = s;
	while (*r == ' ')
		r++;
	w = s;
	while (*r)
	{
		unsigned char c = (unsigned char)*r++;
		if (c < 32 || c > 126)
		{
			s[0] = 0;
			return 0;
		}
		*w++ = (char)c;
	}
	while (w > s && w[-1] == ' ')
		w--;
	*w = 0;
	return w != s;
}

static int title_store(const unsigned char *p, int n, char *dst, int dstn)
{
	int i, o = 0;

	if (!dst || dstn < 2)
		return 0;
	for (i = 0; i < n && o < dstn - 1; i++)
	{
		if (p[i] == 0)
			break;
		dst[o++] = (char)p[i];
	}
	dst[o] = 0;
	return title_clean(dst);
}

static int id3_text(const unsigned char *p, int n, char *dst, int dstn)
{
	int enc, i, o = 0;

	if (n < 1 || dstn < 2)
		return 0;
	enc = p[0];
	p++;
	n--;
	if (enc == 0 || enc == 3)
		return title_store(p, n, dst, dstn);
	if (enc == 1 && n >= 2)
	{
		int le = p[0] == 0xFF && p[1] == 0xFE;
		int be = p[0] == 0xFE && p[1] == 0xFF;
		if (!le && !be)
			return 0;
		for (i = 2; i + 1 < n && o < dstn - 1; i += 2)
		{
			unsigned c = le ? (unsigned)p[i] | ((unsigned)p[i + 1] << 8)
					: ((unsigned)p[i] << 8) | (unsigned)p[i + 1];
			if (c == 0)
				break;
			if (c < 32 || c > 126)
			{
				dst[0] = 0;
				return 0;
			}
			dst[o++] = (char)c;
		}
		dst[o] = 0;
		return title_clean(dst);
	}
	return 0;
}

static int synchsafe(const unsigned char *p)
{
	return ((p[0] & 0x7f) << 21) | ((p[1] & 0x7f) << 14) |
	       ((p[2] & 0x7f) << 7) | (p[3] & 0x7f);
}

static int id3v2_title(const unsigned char *p, unsigned n, char *dst, int dstn)
{
	unsigned off, end, ver;
	int tag;

	if (n < 10 || memcmp(p, "ID3", 3) != 0)
		return 0;
	if (p[5] & 0xC0)
		return 0;
	ver = p[3];
	tag = synchsafe(p + 6);
	end = 10u + (unsigned)tag;
	if (end > n)
		end = n;
	off = 10;
	if (ver == 2)
	{
		while (off + 6 <= end)
		{
			int sz = ((int)p[off + 3] << 16) | ((int)p[off + 4] << 8) |
				 (int)p[off + 5];
			if (p[off] == 0)
				break;
			if (sz < 0 || off + 6u + (unsigned)sz > end)
				break;
			if (memcmp(p + off, "TT2", 3) == 0 &&
			    id3_text(p + off + 6, sz, dst, dstn))
				return 1;
			off += 6u + (unsigned)sz;
		}
		return 0;
	}
	if (ver != 3 && ver != 4)
		return 0;
	while (off + 10 <= end)
	{
		int sz = ver == 4 ? synchsafe(p + off + 4)
				  : (int)(((unsigned)p[off + 4] << 24) |
					  ((unsigned)p[off + 5] << 16) |
					  ((unsigned)p[off + 6] << 8) |
					  (unsigned)p[off + 7]);
		if (p[off] == 0)
			break;
		if (sz < 0 || off + 10u + (unsigned)sz > end)
			break;
		if (memcmp(p + off, "TIT2", 4) == 0 &&
		    id3_text(p + off + 10, sz, dst, dstn))
			return 1;
		off += 10u + (unsigned)sz;
	}
	return 0;
}

static int id3v1_title(const unsigned char *p, unsigned n, char *dst, int dstn)
{
	if (n < 128 || memcmp(p + n - 128, "TAG", 3) != 0)
		return 0;
	return title_store(p + n - 128 + 3, 30, dst, dstn);
}

static const char *title_ext(const char *p)
{
	const char *dot = 0;
	if (!p)
		return "";
	for (; *p; p++)
		if (*p == '.')
			dot = p + 1;
	return dot ? dot : "";
}

int mmb_audio_title(char *dst, int n)
{
	if (!dst || n < 2)
		return 0;
	dst[0] = 0;
	if (g_audio.playing == 2 && s_mod_on)
		return title_store(s_mod.song.title, 20, dst, n);
	if (g_audio.playing == 3 && s_xm)
		return title_store((const unsigned char *)jar_xm_get_module_name(s_xm),
				   20, dst, n);
	if (g_audio.playing == 6 && s_s3m_mod)
		return title_store((const unsigned char *)s_s3m_mod->name, 28, dst, n);
	if (g_audio.playing == 1 && s_mp3_on && g_audio.name[0])
		/* The streamed MP3 no longer keeps the file in RAM; read the tags
		 * back through the VFS (bounded ID3v2 window + ID3v1 tail). */
		return mmb_media_title(g_audio.name, dst, n);
	return 0;
}

int mmb_media_title(const char *path, char *dst, int n)
{
	static unsigned char buf[2048];
	unsigned got = 0;
	int sz;

	if (!dst || n < 2)
		return 0;
	dst[0] = 0;
	if (!path || !path[0])
		return 0;
	if (mmb_keyword_eq(title_ext(path), "MP3"))
	{
		unsigned char hdr[10];
		if (mmb_vfs_read_at(path, 0, hdr, sizeof(hdr), &got) == 0 &&
		    got == sizeof(hdr) && memcmp(hdr, "ID3", 3) == 0 &&
		    (hdr[5] & 0xC0) == 0)
		{
			unsigned need = 10u + (unsigned)synchsafe(hdr + 6);
			if (need > sizeof(buf))
				need = sizeof(buf);
			if (mmb_vfs_read_at(path, 0, buf, need, &got) == 0 &&
			    id3v2_title(buf, got, dst, n))
				return 1;
		}
		sz = mmb_vfs_size(path);
		if (sz >= 128 &&
		    mmb_vfs_read_at(path, (unsigned)sz - 128, buf, 128, &got) == 0 &&
		    got == 128)
			return id3v1_title(buf, 128, dst, n);
		return 0;
	}
	if (mmb_keyword_eq(title_ext(path), "MOD"))
	{
		if (mmb_vfs_read_at(path, 0, buf, 20, &got) != 0)
			return 0;
		return title_store(buf, (int)got, dst, n);
	}
	if (mmb_keyword_eq(title_ext(path), "XM"))
	{
		if (mmb_vfs_read_at(path, 0, buf, 37, &got) != 0 || got < 37)
			return 0;
		if (memcmp(buf, "Extended Module: ", 17) != 0)
			return 0;
		return title_store(buf + 17, 20, dst, n);
	}
	if (mmb_keyword_eq(title_ext(path), "S3M"))
	{
		if (mmb_vfs_read_at(path, 0, buf, 48, &got) != 0 || got < 48)
			return 0;
		if (memcmp(buf + 44, "SCRM", 4) != 0)
			return 0;
		return title_store(buf, 28, dst, n);
	}
	return 0;
}

/* Copy a path expression before a later HEADERS expression can reuse the
 * string arena. mmb_tmp_alloc() keeps it valid for this command. */
static char *play_copy_path(mmb_val v)
{
	int n;
	char *p;

	if (v.type != T_STR)
		mmb_syntax();
	n = (int)strlen(v.s ? v.s : "");
	p = mmb_tmp_alloc(n + 1);
	if (!p)
		mmb_error("?OUT OF MEMORY");
	memcpy(p, v.s ? v.s : "", (size_t)n + 1);
	return p;
}

static void play_fetch_url(const char *path, mmb_arrview *hdr, int have_hdr,
			   unsigned char **file, unsigned *n)
{
	void *token = 0;

	mmb_url_fetch(path, have_hdr ? hdr : 0, have_hdr, file, n, &token);
}

void mmb_cmd_play(void)
{
	if (mmb_match("STOP"))
	{
		mmb_play_stop();
		return;
	}
	if (mmb_match("RESET"))
	{
		do_play_reset();
		return;
	}
	if (mmb_match("PAUSE"))
	{
		if (g_audio.playing && !g_audio.paused)
		{
			g_audio.paused = 1;
			s_pause_at = mmb_now_ms();
		}
		return;
	}
	if (mmb_match("RESUME"))
	{
		if (g_audio.playing && g_audio.paused)
		{
			g_audio.paused = 0;
			s_mix_origin += mmb_now_ms() - s_pause_at;
		}
		return;
	}
	if (mmb_match("VOLUME"))
	{
		int vl = (int)mmb_as_int(mmb_expr());
		int vr;
		mmb_skip_sp();
		if (*G.p == ',')
		{
			G.p++;
			vr = (int)mmb_as_int(mmb_expr());
		}
		else
			vr = vl;
		if (vl < 0)
			vl = 0;
		if (vl > 100)
			vl = 100;
		if (vr < 0)
			vr = 0;
		if (vr > 100)
			vr = 100;
		G.opt.volume_l = g_audio.vol_l = vl;
		G.opt.volume_r = g_audio.vol_r = vr;
		mmb_settings_save();
		return;
	}
	if (mmb_match("TONE"))
	{
		mmb_val l = mmb_expr();
		mmb_val r;
		unsigned dur = 0;
		mmb_skip_sp();
		if (*G.p != ',')
			mmb_syntax();
		G.p++;
		r = mmb_expr();
		mmb_skip_sp();
		if (*G.p == ',')
		{
			G.p++;
			dur = (unsigned)mmb_as_int(mmb_expr());
		}
		mmb_play_stop();
		s_tone_hz_l = mmb_as_float(l);
		s_tone_hz_r = mmb_as_float(r);
		s_tone_ph_l = s_tone_ph_r = 0;
		if (dur)
		{
			s_tone_left = (unsigned)((unsigned long)dur * MIX_RATE / 1000u);
			if (s_tone_left == 0)
				s_tone_left = 1;
		}
		else
			s_tone_left = ~0u;
		play_begin(4, "TONE");
		return;
	}
	if (mmb_match("MP3"))
	{
		char *path = play_copy_path(mmb_expr());
		mmb_arrview hdr;
		int have_hdr;

		mmb_skip_sp();
		have_hdr = mmb_parse_headers_clause(&hdr);
		if (mmb_url_is_url(path))
		{
			unsigned char *file = 0;
			unsigned n = 0;

			play_fetch_url(path, &hdr, have_hdr, &file, &n);
			if (mmb_play_mp3_buf(file, n, path) != 0)
				mmb_error("?MP3");
		}
		else if (mmb_play_mp3(path) != 0)
			mmb_error("?MP3");
		return;
	}
	if (mmb_match("MODFILE") || mmb_match("MOD"))
	{
		char *path = play_copy_path(mmb_expr());
		mmb_arrview hdr;
		int have_hdr;

		mmb_skip_sp();
		have_hdr = mmb_parse_headers_clause(&hdr);
		if (mmb_url_is_url(path))
		{
			unsigned char *file = 0;
			unsigned n = 0;

			play_fetch_url(path, &hdr, have_hdr, &file, &n);
			if (mmb_play_mod_buf(file, n, path) != 0)
				return;
		}
		else if (mmb_play_mod(path) != 0)
			return;
		return;
	}
	if (mmb_match("XM") || mmb_match("XMFILE"))
	{
		char *path = play_copy_path(mmb_expr());
		mmb_arrview hdr;
		int have_hdr;

		mmb_skip_sp();
		have_hdr = mmb_parse_headers_clause(&hdr);
		if (mmb_url_is_url(path))
		{
			unsigned char *file = 0;
			unsigned n = 0;

			play_fetch_url(path, &hdr, have_hdr, &file, &n);
			if (mmb_play_xm_buf(file, n, path) != 0)
				mmb_error("?XM");
		}
		else if (mmb_play_xm(path) != 0)
			mmb_error("?XM");
		return;
	}
	if (mmb_match("S3M") || mmb_match("S3MFILE"))
	{
		char *path = play_copy_path(mmb_expr());
		mmb_arrview hdr;
		int have_hdr;

		mmb_skip_sp();
		have_hdr = mmb_parse_headers_clause(&hdr);
		if (mmb_url_is_url(path))
		{
			unsigned char *file = 0;
			unsigned n = 0;

			play_fetch_url(path, &hdr, have_hdr, &file, &n);
			if (mmb_play_s3m_buf(file, n, path) != 0)
				mmb_error("?S3M");
		}
		else if (mmb_play_s3m(path) != 0)
			mmb_error("?S3M");
		return;
	}
	if (mmb_match("SFX"))
	{
		/* PLAY SFX file$ [, volume] adds an effect on top of the music;
		 * PLAY SFX VOLUME n sets the default effect gain (0..100);
		 * PLAY SFX STOP silences effects only. */
		if (mmb_match("VOLUME"))
		{
			int vol = (int)mmb_as_int(mmb_expr());
			mmb_sfx_set_volume(vol);
			return;
		}
		if (mmb_match("STOP"))
		{
			mmb_sfx_stop_all();
			return;
		}
		{
			char *path = play_copy_path(mmb_expr());
			mmb_arrview hdr;
			int have_hdr, vol = -1;

			mmb_skip_sp();
			if (*G.p == ',')
			{
				G.p++;
				vol = (int)mmb_as_int(mmb_expr());
			}
			mmb_skip_sp();
			have_hdr = mmb_parse_headers_clause(&hdr);
			/* A missing/unsupported clip is not fatal, matching PLAY WAV. */
			if (mmb_url_is_url(path))
			{
				unsigned char *file = 0;
				unsigned n = 0;

				play_fetch_url(path, &hdr, have_hdr, &file, &n);
				(void)mmb_sfx_play_buf(file, n, vol);
			}
			else
				(void)mmb_sfx_play(path, vol);
			return;
		}
	}
	if (mmb_match("WAV") || mmb_match("EFFECT") || mmb_match("SOUND"))
	{
		char *path = play_copy_path(mmb_expr());
		mmb_arrview hdr;
		int have_hdr;

		mmb_skip_sp();
		have_hdr = mmb_parse_headers_clause(&hdr);
		if (mmb_url_is_url(path))
		{
			unsigned char *file = 0;
			unsigned n = 0;

			play_fetch_url(path, &hdr, have_hdr, &file, &n);
			(void)mmb_play_wav_buf(file, n, path);
		}
		else if (mmb_play_wav(path) != 0)
			return; /* missing/unsupported clip: keep the program running */
		return;
	}
	if (mmb_match("TTS") || mmb_match("SPEAK"))
	{
		mmb_val v;
		char cb[MMB_MAX_NAME];
		cb[0] = 0;
		v = mmb_expr();
		(void)v;
		mmb_skip_sp();
		while (*G.p == ',')
		{
			G.p++;
			mmb_skip_sp();
			if (*G.p == ',' || *G.p == 0 || *G.p == ':' || *G.p == '\'')
				continue;
			if (((*G.p >= 'A' && *G.p <= 'Z') || (*G.p >= 'a' && *G.p <= 'z') || *G.p == '_') &&
			    strchr(G.p, '(') != G.p)
			{
				const char *save = G.p;
				mmb_ident(cb, sizeof(cb));
				mmb_type_suffix(cb);
				mmb_skip_sp();
				if (*G.p == 0 || *G.p == ':' || *G.p == '\'' || *G.p == ',')
					continue;
				G.p = save;
				cb[0] = 0;
			}
			(void)mmb_expr();
			mmb_skip_sp();
		}
		mmb_play_stop();
		s_tone_hz_l = s_tone_hz_r = 660;
		s_tone_ph_l = s_tone_ph_r = 0;
		s_tone_left = (unsigned)(80ul * MIX_RATE / 1000u);
		if (s_tone_left == 0)
			s_tone_left = 1;
		play_begin(4, "TTS");
		if (cb[0])
			mmb_call_named_sub(cb);
		return;
	}
	mmb_syntax();
}

void mmb_cmd_beep(void)
{
	/* QuickBasic BEEP. Optional frequency (Hz) and duration (ms). */
	double hz = 800.0;
	unsigned dur = 120;
	mmb_skip_sp();
	if (*G.p && *G.p != ':' && *G.p != '\'')
	{
		hz = mmb_as_float(mmb_expr());
		mmb_skip_sp();
		if (*G.p == ',')
		{
			G.p++;
			dur = (unsigned)mmb_as_int(mmb_expr());
		}
	}
	if (hz <= 0)
		hz = 800.0;
	if (dur == 0)
		dur = 120;
	mmb_play_stop();
	s_tone_hz_l = s_tone_hz_r = hz;
	s_tone_ph_l = s_tone_ph_r = 0;
	s_tone_left = (unsigned)((unsigned long)dur * MIX_RATE / 1000u);
	if (s_tone_left == 0)
		s_tone_left = 1;
	play_begin(4, "BEEP");
}

#if !defined(MMB_PLATFORM_POSIX)
/* jar_xm's stdio API is unused (we call jar_xm_create_context_safe), but its
 * strong definitions would interpose on libc in a native build. */
#include <stdio.h>
FILE *fopen(const char *p, const char *m)
{
	(void)p;
	(void)m;
	return 0;
}
int fclose(FILE *f)
{
	(void)f;
	return 0;
}
size_t fread(void *p, size_t s, size_t n, FILE *f)
{
	(void)p;
	(void)s;
	(void)n;
	(void)f;
	return 0;
}
int fseek(FILE *f, long o, int w)
{
	(void)f;
	(void)o;
	(void)w;
	return -1;
}
long ftell(FILE *f)
{
	(void)f;
	return 0;
}
int fprintf(FILE *f, const char *fmt, ...)
{
	(void)f;
	(void)fmt;
	return 0;
}
#endif /* !MMB_PLATFORM_POSIX */
