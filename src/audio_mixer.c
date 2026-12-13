/* Copyright (C) 2019 Nunuhara Cabbage <nunuhara@haniwa.technology>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, see <http://gnu.org/licenses/>.
 */

#include <stdatomic.h>
#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <unistd.h>

#include <sndfile.h>
#include <SDL.h>

#include "system4.h"
#include "system4/ain.h"
#include "system4/archive.h"
#include "system4/ex.h"
#include "system4/file.h"
#include "system4/utfsjis.h"

#include "asset_manager.h"
#include "audio.h"
#include "mixer.h"
#include "perf_trace.h"
#include "vm.h"
#include "xsystem4.h"

#define clamp(min_value, max_value, value) min(max_value, max(min_value, value))
#define muldiv(x, y, denom) ((int64_t)(x) * (int64_t)(y) / (int64_t)(denom))

/*
 * The actual mixer implementation is contained in this header.
 * The rest of this file implements a high level interface for managing mixer
 * channels (loading audio, starting/stopping, etc.)
 */
#define STS_MIXER_IMPLEMENTATION
#include "sts_mixer.h"

#define CHUNK_SIZE 1024

struct fade {
	atomic_bool fading;
	bool stop;
	uint_least32_t start_pos;
	uint_least32_t frames;
	uint_least32_t elapsed;
	float start_volume;
	float end_volume;
	/*
	 * Wall time (the original's timed fades follow a timer, playing or not, as
	 * read in the v14 GBK sample). Once a v14 stop fade is interrupted, the
	 * channel's later timed v14 fades use it; so does a timed v14 fade
	 * begun while its channel does not play, and a v14 fade that is still
	 * running when its channel is stopped or its sound ends. Other fades
	 * advance with the mixed frames, as before. The getters read
	 * wall_active without the lock. Whatever settles a wall-time fade
	 * writes fading and the volume first and clears wall_active last (all
	 * atomics), so a getter that sees it clear also sees those settled. A
	 * stop the fade asks for at its end comes after that: IsPlay or GetPos
	 * read without the lock in between see the voice as it was a moment
	 * before, as any read that comes a little earlier does.
	 */
	atomic_bool wall_active;
	bool v14;
	uint64_t wall_start_ms;
	uint32_t wall_duration_ms;
};

struct channel {
	// archive data
	struct archive_data *dfile;
	int no;
	int mixer_no;

	// audio file data
	SNDFILE *file;
	SF_INFO info;
	sf_count_t offset;

	// stream data
	atomic_int voice;
	sts_mixer_stream_t stream;
	float data[CHUNK_SIZE * 2];

	// main thread read-only
	atomic_uint_least32_t frame;

	atomic_uint volume;
	atomic_bool swapped;
	uint_least32_t loop_start;
	uint_least32_t loop_end;
	atomic_uint loop_count;
	struct fade fade;
	bool v14_interruption_clock;

	// v14 sound groups: refilled by cb_read_frames_grouped (see there)
	bool grouped;
	// v14 sound groups: Prepare's bStreaming, the kind of the original's
	// buffer (false for every other way in), and whether the loop points
	// are the timemap's on a streaming channel, whose last lap then ends
	// at the loop's end (channel_set_group, cb_read_frames_grouped)
	bool streaming;
	bool stream_loop;
};

struct mixer {
	sts_mixer_t mixer;
	sts_mixer_stream_t stream;
	int voice;
	atomic_bool muted;
	float data[CHUNK_SIZE * 2];
	char *name;

	struct mixer *parent;
	struct mixer **children;
	int nr_children;

	// v14 sound groups: the integer volumes the game reads back. `volume`
	// is the current one (0..100, `mixer.gain` is volume / 100); both are
	// written on the main thread only, `mixer.gain` under the device lock.
	int volume;
	int default_volume;
};

static struct mixer *master = NULL;
static struct mixer *mixers = NULL;
static int nr_mixers = 0;

static SDL_AudioDeviceID audio_device = 0;

// v14 sound groups (see mixer_init): set once before the device starts.
static bool groups_enabled = false;
#define GROUPS_MAX 64
// The groups' internal volumes, by group, and the movies' (see
// groups_read_internal): written once before the device starts, then only
// read (also by the audio callback).
static float internal_volume[GROUPS_MAX];
static float movie_internal_volume = 1.0f;
// The game's SetGlobalFocus and the window's focus; with groups, the output
// is silent while the window is inactive and GlobalFocus is off.
static bool global_focus = false;
static bool window_active = true;
static atomic_bool focus_muted;

/*
 * The SDL2 audio callback.
 */
static void audio_callback(possibly_unused void *data, Uint8 *stream, int len)
{
	if (!master) {
		memset(stream, 0, len);
		return;
	}
	sts_mixer_mix_audio(&master->mixer, stream, len / (sizeof(float) * 2));
	if (master->muted || focus_muted) {
		memset(stream, 0, len);
	}
}

/*
 * Seek to the specified position in the stream.
 * Returns true if the seek succeeded, otherwise returns false.
 */
static bool cb_seek(struct channel *ch, uint_least32_t pos)
{
	if (pos > ch->info.frames) {
		pos = ch->info.frames;
	}
	sf_count_t r = sf_seek(ch->file, pos, SEEK_SET);
	if (r < 0) {
		WARNING("sf_seek failed");
		return false;
	}
	ch->frame = r;
	return true;
}

/*
 * Seek to loop start, if the stream should loop.
 * Returns true if the stream should loop, false if it should stop.
 */
static bool cb_loop(struct channel *ch)
{
	if (!cb_seek(ch, ch->loop_start) || ch->loop_count == 1) {
		return false;
	}
	if (ch->loop_count > 1) {
		ch->loop_count--;
	}
	return true;
}

/*
 * Callback to refill the stream's audio data.
 * Called from sys_mixer_mix_audio.
 */
static int cb_read_frames(struct channel *ch, float *out, sf_count_t frame_count, uint_least32_t *num_read)
{
	*num_read = 0;

	// handle case where chunk crosses loop point (seamless)
	// NOTE: it's assumed that the length of the loop is greater than the chunk length
	if (ch->frame + frame_count >= ch->loop_end) {
		// read frames up to loop_end
		*num_read = sf_readf_float(ch->file, out, ch->loop_end - ch->frame);
		// adjust parameters for later
		ch->frame += *num_read;
		out += *num_read;
		frame_count -= *num_read;
		// seek to loop_start
		if (!cb_loop(ch))
			return STS_STREAM_COMPLETE;
	} else if (ch->frame >= ch->loop_end) {
		// seek to loop_start
		if (!cb_loop(ch))
			return STS_STREAM_COMPLETE;
	}

	// read remaining data
	sf_count_t n = sf_readf_float(ch->file, out, frame_count);
	*num_read += n;
	ch->frame += n;
	out += *num_read;
	frame_count -= *num_read;

	// XXX: This *shouldn't* be necessary, but sometimes libsndfile seems to stop reading
	//      just before the end of file (i.e. ch->frame + frame_count is < ch->info.frames,
	//      yet sf_readf_float returns less that the requested amount of frames).
	//      Not sure if this is a bug in xsystem4 or libsndfile
	if (frame_count > 0) {
		if (!cb_loop(ch))
			return STS_STREAM_COMPLETE;
		*num_read += sf_readf_float(ch->file, out, frame_count);
	}

	return STS_STREAM_CONTINUE;
}

/*
 * The refill of a channel in the v14 sound groups (cb_read_frames is kept as it
 * is for every other channel). It fills the chunk across any number of loop
 * points, so a loop shorter than the chunk and a loop end at a chunk edge
 * work, it advances stereo data by samples, not frames, and a sound that ends
 * inside the chunk plays that chunk: the stream is complete on the next
 * refill, which reads nothing. Then refill_stream puts the channel back at
 * frame 0 (see there).
 *
 * [loop_start, loop_end) repeats while laps are left (loop_count 0 for ever,
 * n > 1 for n laps). The last lap of a streaming channel with the timemap's
 * loop points (stream_loop) ends at the loop's end: on the last lap of a
 * count above 0 the original's streaming buffer stops its refill there and
 * fills the rest with silence (0x6f8af0; its decoder position read as a
 * byte offset, an inference). The last lap of every other channel goes on
 * to the end of the file; that is the loop's end of a static channel and of
 * a streaming one without the timemap's points (see channel_set_group), and
 * port strategy, as before, for a BGM archive's file, which keeps its BGI
 * loop.
 */
static int cb_read_frames_grouped(struct channel *ch, float *out, sf_count_t frame_count, uint_least32_t *num_read)
{
	int nr_channels = ch->info.channels;
	sf_count_t done = 0;
	int idle = 0;
	while (done < frame_count && idle < 3) {
		bool looping = ch->loop_count != 1;
		uint_least32_t limit = looping || ch->stream_loop ? ch->loop_end : (uint_least32_t)ch->info.frames;
		if (ch->frame >= limit) {
			if (!looping || !cb_seek(ch, ch->loop_start))
				break;
			if (ch->loop_count > 1)
				ch->loop_count--;
			idle++;
			continue;
		}
		sf_count_t n = sf_readf_float(ch->file, out + done * nr_channels, min(frame_count - done, (sf_count_t)(limit - ch->frame)));
		if (n <= 0) {
			// The decoder stopped before the limit (see the XXX in
			// cb_read_frames): that is where this lap ends.
			if (!looping || !cb_seek(ch, ch->loop_start))
				break;
			if (ch->loop_count > 1)
				ch->loop_count--;
			idle++;
			continue;
		}
		ch->frame += n;
		done += n;
		idle = 0;
	}
	*num_read = done;
	return done > 0 ? STS_STREAM_CONTINUE : STS_STREAM_COMPLETE;
}

/*
 * Calculate the gain for a fade at a given sample.
 */
static float cb_calc_fade(struct fade *fade)
{
	if (fade->elapsed >= fade->frames)
		return fade->stop ? 0.0 : fade->end_volume;

	float progress = (float)fade->elapsed / (float)fade->frames;
	float delta_v = fade->end_volume - fade->start_volume;
	float gain = fade->start_volume + delta_v * progress;
	if (gain < 0.0) return 0.0;
	if (gain > 1.0) return 1.0;
	return gain;
}

/*
 * v14 sound groups: the gain of a channel is its group chain x its own volume
 * x the internal volume of its group (0x4a11b0; 0x4a5050 clamps that to 0..1).
 * The chain is the mixers' (see groups_init); the internal volume multiplies
 * the channel's own part, while it plays and while it fades alike: a Fade
 * (0x4a3ad6) sets the channel's volume and the target has the internal volume
 * in it, as the gain applied before does (port strategy: only the channel's
 * part is clamped; the two differ only for an internal volume over 1.0).
 * The movies' internal volume is for a channel without a name and with
 * bStreaming (+0x2c, +0x10), which a movie's sound is (0x4a3140; see
 * mixer_stream_play_group). A file's Prepare names its channel (0x4a4b20), so
 * every script channel takes its group's; so does every PlaySe sound (the
 * original's SE table makes its channels with bStreaming 0, 0x4a0040(0) at
 * 0x49b8fc, and names them as Prepare does) and every sound the engine plays
 * itself here (port strategy for these: the original plays them from memory
 * through the SE table, 0x4a3250, also on channels with bStreaming 0; the
 * group it gives them, 2, was read, 0x4a4b70, and is the timemap's here).
 */
static float channel_gain(struct channel *ch, float volume)
{
	if (!ch->grouped || ch->mixer_no < 0 || ch->mixer_no >= nr_mixers)
		return volume;
	return clamp(0.0f, 1.0f, volume * internal_volume[ch->mixer_no]);
}

/* Called under the audio device lock, or from its callback.  A stopped
 * channel has no refill, so public operations also settle this clock lazily.
 * The gain is the interpolated value itself; ch->volume keeps the integer
 * the game reads back.  Return true when the completed fade asks its playing
 * voice to stop. */
static bool channel_update_wall_fade(struct channel *ch, float *gain)
{
	struct fade *fade = &ch->fade;
	if (!fade->wall_active)
		return false;
	uint64_t elapsed = SDL_GetTicks64() - fade->wall_start_ms;
	if (elapsed >= fade->wall_duration_ms) {
		// wall_active last (see struct fade)
		fade->fading = false;
		ch->volume = fade->end_volume * 100.0f;
		fade->wall_active = false;
		if (gain)
			*gain = fade->end_volume;
		return fade->stop;
	}
	float progress = (float)elapsed / (float)fade->wall_duration_ms;
	float volume = fade->start_volume + (fade->end_volume - fade->start_volume) * progress;
	volume = clamp(0.0f, 1.0f, volume);
	ch->volume = volume * 100.0f;
	if (gain)
		*gain = volume;
	return false;
}

/*
 * A v14 fade that advances with the mixed frames would stop advancing when
 * its channel stops or its sound ends; the original's fade thread goes on by
 * wall time (read in the v14 GBK sample: 0x4a52e0 and 0x4a53d0 only set and
 * read the buffer's volume and call its Stop, they never ask whether it
 * plays; Stop, 0x4a3700, does not end the thread; no call to the cancel
 * routine, 0x4a5220, was found on the end-of-sound path). The rest of it
 * then runs on wall time from here, from the gain it has reached. Under the
 * lock or in the callback.
 */
static void channel_keep_v14_fade_running(struct channel *ch)
{
	struct fade *fade = &ch->fade;
	if (!fade->v14 || !fade->fading || fade->wall_active || fade->elapsed >= fade->frames)
		return;
	fade->start_volume = cb_calc_fade(fade);
	fade->wall_duration_ms = muldiv(fade->frames - fade->elapsed, 1000, ch->info.samplerate);
	fade->wall_start_ms = SDL_GetTicks64();
	fade->wall_active = true;
}

static void channel_stop_locked(struct channel *ch);

static void channel_sync_wall_fade_locked(struct channel *ch)
{
	if (channel_update_wall_fade(ch, NULL))
		channel_stop_locked(ch);
}

static int refill_stream(sts_mixer_sample_t *sample, void *data)
{
	struct channel *ch = data;
	uint_least32_t frames_read;
	memset(ch->data, 0, sizeof(float) * sample->length);

	// read audio data from file
	int r = ch->grouped ? cb_read_frames_grouped(ch, ch->data, CHUNK_SIZE, &frames_read)
		: cb_read_frames(ch, ch->data, CHUNK_SIZE, &frames_read);

	// convert mono to stereo
	if (ch->info.channels == 1) {
		for (int i = CHUNK_SIZE-1; i >= 0; i--) {
			ch->data[i*2+1] = ch->data[i];
			ch->data[i*2] = ch->data[i];
		}
	}

	// reverse LR channels
	else if (ch->swapped) {
		for (int i = 0; i < CHUNK_SIZE; i++) {
			float tmp = ch->data[i*2];
			ch->data[i*2] = ch->data[i*2+1];
			ch->data[i*2+1] = tmp;
		}
	}

	// set gain for fade
	if (ch->fade.wall_active) {
		float gain = ch->volume / 100.0f;
		bool stop = channel_update_wall_fade(ch, &gain);
		mixers[ch->mixer_no].mixer.voices[ch->voice].gain = channel_gain(ch, gain);
		if (stop) {
			cb_seek(ch, 0);
			r = STS_STREAM_COMPLETE;
		}
	} else if (ch->fade.fading) {
		float gain = cb_calc_fade(&ch->fade);
		mixers[ch->mixer_no].mixer.voices[ch->voice].gain = channel_gain(ch, gain);
		ch->volume = gain * 100.0;

		ch->fade.elapsed += frames_read;
		if (ch->fade.elapsed >= ch->fade.frames) {
			ch->fade.fading = false;
			ch->volume = ch->fade.end_volume * 100.0;
			if (ch->fade.stop) {
				cb_seek(ch, 0);
				r = STS_STREAM_COMPLETE;
			}
		}
	} else {
		float gain = ch->volume / 100.0;
		mixers[ch->mixer_no].mixer.voices[ch->voice].gain = channel_gain(ch, gain);
	}

	/*
	 * v14 sound groups: a stream that is complete is back at frame 0, so
	 * that IsPlay is false and GetPos 0 after the end and a Play without a
	 * new Prepare plays the sound again from its start. That is the
	 * original's static buffer (bStreaming 0, the scripts' sound effects
	 * and voices) as far as it was read: when its laps are played its
	 * thread stops the DirectSound buffer and sets its position to 0
	 * (0x6fc990), and Play starts it where it is (0x6fc5a0); those calls
	 * are read as IDirectSoundBuffer's standard vtable (Stop,
	 * SetCurrentPosition, Play), an inference, not traced into DirectSound.
	 * Port strategies: frame 0 also for a channel prepared with bStreaming,
	 * whose loop may begin later (the original's streaming buffer leaves
	 * its data at the loop's end, inferred from 0x6f8af0 and 0x6f8770; the
	 * scripts prepare a channel before every Play; a static channel's loop
	 * is the whole file, see channel_set_group); and a later Play plays
	 * one lap, since cb_read_frames_grouped used the count up (the
	 * original counts its laps anew from 0 at every Play and keeps the
	 * count, 0x6fc540, so it plays the count set again). The legacy refill
	 * keeps its own end (cb_loop: the loop's begin). This runs on the audio
	 * thread with the device locked, as every other seek of the channel's
	 * file does. The seek comes before voice = -1 and both are atomics, so
	 * for the readers that do not take the lock (IsPlay, GetPos while no
	 * wall-time fade runs; see channel_is_playing) IsPlay false implies
	 * GetPos 0; keep that order.
	 */
	if (r == STS_STREAM_COMPLETE) {
		if (ch->grouped)
			cb_seek(ch, 0);
		channel_keep_v14_fade_running(ch);
		ch->voice = -1;
	}

	return r;
}

static int refill_mixer(sts_mixer_sample_t *sample, void *data)
{
	struct mixer *mixer = data;
	sts_mixer_mix_audio(&mixer->mixer, &mixer->data, CHUNK_SIZE);
	if (mixer->muted) {
		memset(mixer->data, 0, sizeof(float) * sample->length);
	}

	return STS_STREAM_CONTINUE;
}

int channel_play(struct channel *ch)
{
	SDL_LockAudioDevice(audio_device);
	channel_sync_wall_fade_locked(ch);
	if (ch->voice >= 0) {
		SDL_UnlockAudioDevice(audio_device);
		return 1;
	}
	memset(ch->data, 0, sizeof(ch->data));
	ch->voice = sts_mixer_play_stream(&mixers[ch->mixer_no].mixer, &ch->stream, 1.0f);
	SDL_UnlockAudioDevice(audio_device);
	return 1;
}

/* Caller holds the audio device lock. */
static void channel_stop_locked(struct channel *ch)
{
	if (ch->voice < 0)
		return;
	cb_seek(ch, 0);
	sts_mixer_stop_voice(&mixers[ch->mixer_no].mixer, ch->voice);
	ch->voice = -1;
}

int channel_stop(struct channel *ch)
{
	SDL_LockAudioDevice(audio_device);
	channel_sync_wall_fade_locked(ch);
	if (ch->voice >= 0)
		channel_keep_v14_fade_running(ch);
	channel_stop_locked(ch);
	SDL_UnlockAudioDevice(audio_device);
	return 1;
}

/*
 * The getters below read without the lock, as before, unless a wall-time
 * fade runs on the channel: then they take it and settle the fade first
 * (struct fade says what a read without the lock sees around a settlement).
 * They are called for many channels every frame, and the audio callback
 * holds the lock while it mixes.
 */
int channel_is_playing(struct channel *ch)
{
	if (!ch->fade.wall_active)
		return ch->voice >= 0;
	SDL_LockAudioDevice(audio_device);
	channel_sync_wall_fade_locked(ch);
	int playing = ch->voice >= 0;
	SDL_UnlockAudioDevice(audio_device);
	return playing;
}

int channel_set_loop_count(struct channel *ch, int count)
{
	SDL_LockAudioDevice(audio_device);
	ch->loop_count = count;
	SDL_UnlockAudioDevice(audio_device);
	return 1;
}

int channel_get_loop_count(struct channel *ch)
{
	return ch->loop_count;
}

int channel_set_loop_start_pos(struct channel *ch, int pos)
{
	SDL_LockAudioDevice(audio_device);
	ch->loop_start = pos;
	SDL_UnlockAudioDevice(audio_device);
	return 1;
}

int channel_set_loop_end_pos(struct channel *ch, int pos)
{
	SDL_LockAudioDevice(audio_device);
	ch->loop_end = pos;
	SDL_UnlockAudioDevice(audio_device);
	return 1;
}

static int channel_fade_impl(struct channel *ch, int time, int volume, bool stop, bool v14)
{
	SDL_LockAudioDevice(audio_device);
	channel_sync_wall_fade_locked(ch);
	/* The original waits for the old fade before replacing its stop flag
	 * (read in the v14 GBK sample, 0x4a5082..0x4a50e1). */
	bool interrupted_stop = v14 && ch->fade.fading && ch->fade.stop;
	if (interrupted_stop)
		ch->v14_interruption_clock = true;
	if (v14 && time < 1) {
		/* The original's time below 1, negative too, is immediate (v14
		 * GBK sample, 0x4a518d): the old fade ends first, then the target
		 * volume, then the stop. wall_active last (see struct fade). */
		ch->fade.fading = false;
		if (interrupted_stop)
			channel_stop_locked(ch);
		ch->volume = max(0, min(100, volume));
		if (stop)
			channel_stop_locked(ch);
		ch->fade.wall_active = false;
		SDL_UnlockAudioDevice(audio_device);
		return 1;
	}
	if (interrupted_stop || (!time && stop))
		channel_stop_locked(ch);
	if (!time && stop && !interrupted_stop) {
		SDL_UnlockAudioDevice(audio_device);
		return 1;
	}
	ch->fade.wall_active = false;
	if (!time) {
		// XXX: Fade with time=0 is used to set volume. This needs to
		//      take effect immediately, not via the audio callback
		//      because the stream isn't necessarily playing yet.
		//      E.g. the below call sequence should fade from 0 -> 33:
		//
		//          SACT2.Music_Fade(ch, 0, 0, 0);
		//          SACT2.Music_Fade(ch, 33, 4000, 0);
		//          SACT2.Music_Play(ch);
		ch->fade.fading = false;
		ch->volume = max(0, min(100, volume));
	} else {
		ch->fade.fading = true;
		ch->fade.stop = stop;
		ch->fade.start_pos = ch->frame;
		ch->fade.start_volume = (float)ch->volume / 100.0;
		ch->fade.frames = muldiv(time, ch->info.samplerate, 1000);
		ch->fade.elapsed = 0;
		ch->fade.end_volume = clamp(0.0f, 1.0f, (float)volume / 100.0f);
		ch->fade.v14 = v14;
		/* A v14 fade begun while the channel does not play runs by wall
		 * time as well: by the mixed frames it would wait for a Play. As
		 * read in the v14 GBK sample, Fade starts the timed thread
		 * whether the buffer plays or not (0x4a51fc -> 0x4a5380), and a
		 * Play after its end plays at its target (0x4a3640). It does not
		 * turn the channel's clock on. */
		if (v14 && (ch->v14_interruption_clock || ch->voice < 0)) {
			ch->fade.wall_start_ms = SDL_GetTicks64();
			ch->fade.wall_duration_ms = time;
			ch->fade.wall_active = true;
		}
	}
	SDL_UnlockAudioDevice(audio_device);
	return 1;
}

int channel_fade(struct channel *ch, int time, int volume, bool stop)
{
	return channel_fade_impl(ch, time, volume, stop, false);
}

int channel_fade_v14(struct channel *ch, int time, int volume, bool stop)
{
	return channel_fade_impl(ch, time, volume, stop, true);
}

int channel_stop_fade(struct channel *ch)
{
	SDL_LockAudioDevice(audio_device);
	channel_sync_wall_fade_locked(ch);
	if (ch->fade.wall_active) {
		// the volume stays where the sync above left it; wall_active last
		bool stop = ch->fade.stop;
		ch->fade.fading = false;
		if (stop)
			channel_stop_locked(ch);
		ch->fade.wall_active = false;
	} else {
		// XXX: let the callback finish the legacy fade.
		ch->fade.elapsed = ch->fade.frames;
	}
	SDL_UnlockAudioDevice(audio_device);
	return 1;
}

int channel_is_fading(struct channel *ch)
{
	if (!ch->fade.wall_active)
		return ch->fade.fading;
	SDL_LockAudioDevice(audio_device);
	channel_sync_wall_fade_locked(ch);
	int fading = ch->fade.fading;
	SDL_UnlockAudioDevice(audio_device);
	return fading;
}

int channel_pause(possibly_unused struct channel *ch)
{
	// NOTE: not implemented in Sengoku Rance's SACT2.dll
	WARNING("channel_pause not implemented");
	return 0;
}

int channel_restart(possibly_unused struct channel *ch)
{
	// NOTE: not implemented in Sengoku Rance's SACT2.dll
	WARNING("channel_restart not implemented");
	return 0;
}

int channel_is_paused(possibly_unused struct channel *ch)
{
	return 0;
}

int channel_get_pos(struct channel *ch)
{
	if (!ch->fade.wall_active)
		return muldiv(ch->frame, 1000, ch->info.samplerate);
	SDL_LockAudioDevice(audio_device);
	channel_sync_wall_fade_locked(ch);
	int pos = muldiv(ch->frame, 1000, ch->info.samplerate);
	SDL_UnlockAudioDevice(audio_device);
	return pos;
}

int channel_get_length(struct channel *ch)
{
	// FIXME: how is this different than channel_get_time_length?
	return muldiv(ch->info.frames, 1000, ch->info.samplerate);
}

int channel_get_sample_pos(struct channel *ch)
{
	if (!ch->fade.wall_active)
		return ch->frame;
	SDL_LockAudioDevice(audio_device);
	channel_sync_wall_fade_locked(ch);
	int pos = ch->frame;
	SDL_UnlockAudioDevice(audio_device);
	return pos;
}

int channel_get_sample_length(struct channel *ch)
{
	return ch->info.frames;
}

int channel_seek(struct channel *ch, int pos)
{
	// NOTE: SACT2.Music_Seek doesn't seem to do anything in Sengoku Rance...
	SDL_LockAudioDevice(audio_device);
	channel_sync_wall_fade_locked(ch);
	int r = cb_seek(ch, muldiv(pos, ch->info.samplerate, 1000));
	SDL_UnlockAudioDevice(audio_device);
	return r;
}

int channel_reverse_LR(struct channel *ch)
{
	ch->swapped = !ch->swapped;
	return 1;
}

int channel_get_volume(struct channel *ch)
{
	if (!ch->fade.wall_active)
		return ch->volume;
	SDL_LockAudioDevice(audio_device);
	channel_sync_wall_fade_locked(ch);
	int volume = ch->volume;
	SDL_UnlockAudioDevice(audio_device);
	return volume;
}

int channel_get_time_length(struct channel *ch)
{
	return muldiv(ch->info.frames, 1000, ch->info.samplerate);
}

int channel_get_data_no(struct channel *ch)
{
	return ch->dfile ? ch->dfile->no : -1;
}

static sf_count_t channel_vio_get_filelen(void *data)
{
	return ((struct channel*)data)->dfile->size;
}

static sf_count_t channel_vio_seek(sf_count_t offset, int whence, void *data)
{
	struct channel *ch = data;
	switch (whence) {
	case SEEK_CUR:
		ch->offset += offset;
		break;
	case SEEK_SET:
		ch->offset = offset;
		break;
	case SEEK_END:
		ch->offset = ch->dfile->size + offset;
		break;
	}
	ch->offset = clamp(0, (sf_count_t)ch->dfile->size, ch->offset);
	return ch->offset;
}

static sf_count_t channel_vio_read(void *ptr, sf_count_t count, void *data)
{
	struct channel *ch = data;
	sf_count_t c = min(count, (sf_count_t)ch->dfile->size - ch->offset);
	memcpy(ptr, ch->dfile->data + ch->offset, c);
	ch->offset += c;
	return c;
}

static sf_count_t channel_vio_write(possibly_unused const void *ptr,
				    possibly_unused sf_count_t count,
				    possibly_unused void *user_data)
{
	ERROR("sndfile vio write not supported");
}

static sf_count_t channel_vio_tell(void *data)
{
	return ((struct channel*)data)->offset;
}

static SF_VIRTUAL_IO channel_vio = {
	.get_filelen = channel_vio_get_filelen,
	.seek = channel_vio_seek,
	.read = channel_vio_read,
	.write = channel_vio_write,
	.tell = channel_vio_tell
};

/*
 * The length of a sound file in ms, truncated (GetLengthFromFile with groups;
 * 0x4a19c7 -> 0x4a42a0). The original picks the decoder by the first bytes
 * (0x4a2ca0: at least 12 bytes, "Ogg" for Vorbis, "RIFF" and "WAVE" at 8 for
 * a WAV, nothing for anything else, which gives 0) and divides the PCM bytes
 * x 1000 by the format's bytes per second in unsigned 64-bit arithmetic: for
 * a WAV its data chunk's size and its header's bytes per second, for Vorbis
 * the samples x channels x 2 and the rate x channels x 2 (0x49dd0e, 0x49e160).
 * Here it is the decoder's frames x 1000 / the file's rate, which is the same
 * when the data chunk holds whole frames and the header agrees with itself,
 * and for Vorbis when libsndfile's frames are the original's PCM samples
 * (port strategy; the original's count comes from its own decoder, whose
 * length was not compared with libsndfile's). dfile stays the caller's.
 */
int mixer_data_length_ms(struct archive_data *dfile)
{
	if (!dfile || !dfile->data || dfile->size < 12)
		return 0;
	const uint8_t *d = dfile->data;
	bool ogg = !memcmp(d, "Ogg", 3);
	bool wav = !memcmp(d, "RIFF", 4) && !memcmp(d + 8, "WAVE", 4);
	if (!ogg && !wav)
		return 0;
	struct channel *ch = xcalloc(1, sizeof(struct channel));
	ch->dfile = dfile;
	ch->file = sf_open_virtual(&channel_vio, SFM_READ, &ch->info, ch);
	int64_t ms = 0;
	if (ch->file && sf_error(ch->file) == SF_ERR_NO_ERROR && ch->info.samplerate > 0 && ch->info.frames > 0
	    && ch->info.frames < INT64_MAX / 1000)
		ms = ch->info.frames * 1000 / ch->info.samplerate;
	if (ch->file)
		sf_close(ch->file);
	free(ch);
	return ms > INT_MAX ? INT_MAX : (int)ms;
}

/*
 * v14 sound groups: the group and the loop points of a sound from its archive's
 * timemap (asset_sound_info_by_entry), by the file's name. A file without a row
 * (or with a negative group) takes the fallback: Prepare's bStreaming argument
 * picks it in the original (nonzero 1, zero 2; 0x4a3568, the argument reaches
 * the channel through 0x4a3430 -> 0x49a130 -> 0x4a0040), and every other way
 * in (PlaySe, a file, the engine's own sounds) takes 2 here (port strategy).
 * A group the table does not have also takes the fallback (port strategy).
 * The group is the row's for both kinds of buffer. The original hands the
 * row's loop points to the buffer when neither is negative
 * (0x4a357b..0x4a35ba, its vtable +0x34), and only the streaming buffer
 * keeps them (0x6f7ed0): the static one's +0x34 (0x49c5c0) keeps neither
 * and returns false, and its thread plays the whole buffer on every lap
 * (0x6fc5a0, 0x6fc760; the buffer read as holding the whole file, an
 * inference). So a static channel (bStreaming 0, and every other way in)
 * loops the whole file here, and a streaming one the row's points when
 * 0 <= begin < end and begin is inside the file; the end is exclusive and
 * at most the file's length (port strategy: how the original's streaming
 * buffer treats an end of 0, an end before the begin or past the file was
 * not traced). Otherwise the whole file loops, as without groups. The kind
 * is the one this Prepare is given, as every Prepare opens a new channel
 * (port strategy: the original keeps an ID's buffer once made, 0x49a130,
 * so its first creation decides the kind). A BGM archive's file has
 * no row and keeps its BGI loop with either kind, as before (port
 * strategy; how the original treats such a file was not traced).
 */
static void channel_set_group(struct channel *ch, enum asset_type type)
{
	ch->grouped = true;
	ch->mixer_no = mixer_group_fallback(ch->streaming);
	// The grouped refill needs begin < end; a BGI's loop (BGM) may not have
	// it: then the whole file loops.
	if (ch->loop_start >= ch->loop_end) {
		ch->loop_start = 0;
		ch->loop_end = ch->info.frames;
	}
	if (!ch->dfile || (type != ASSET_SOUND && type != ASSET_VOICE))
		return;
	struct sound_info si;
	if (!asset_sound_info_by_entry(type, ch->dfile->name, &si))
		return;
	if (si.group >= 0 && si.group < nr_mixers)
		ch->mixer_no = si.group;
	if (ch->streaming && si.loop_begin >= 0 && si.loop_begin < si.loop_end && si.loop_begin < ch->info.frames) {
		ch->loop_start = si.loop_begin;
		ch->loop_end = min((sf_count_t)si.loop_end, ch->info.frames);
		ch->stream_loop = true;
	}
}

static struct channel *_channel_open(enum asset_type type, int no, bool streaming)
{
	// get file from archive
	struct archive_data *dfile = asset_get(type, no);
	if (!dfile) {
		WARNING("Failed to load %s %d", type == ASSET_SOUND ? "WAV" : "BGM", no);
		return NULL;
	}

	struct channel *ch = channel_open_archive_data(dfile);
	if (!ch) {
		WARNING("Failed to open %s %d", type == ASSET_SOUND ? "WAV" : "BGM", no);
		return NULL;
	}

	if (type == ASSET_SOUND || type == ASSET_VOICE) {
		struct wai *wai = (type == ASSET_SOUND) ? wai_get(no) : NULL;
		ch->volume = 100;
		ch->loop_start = 0;
		ch->loop_end = ch->info.frames;
		ch->loop_count = 1;
		ch->mixer_no = wai ? wai->channel : 1;
	} else {
		struct bgi *bgi = bgi_get(no);
		if (bgi) {
			ch->volume = clamp(0, 100, bgi->volume);
			ch->loop_start = clamp(0, ch->info.frames, bgi->loop_start);
			ch->loop_end = clamp(0, ch->info.frames, bgi->loop_end);
			ch->loop_count = max(0, bgi->loop_count);
			ch->mixer_no = clamp(0, nr_mixers, bgi->channel);
		} else {
			ch->loop_count = 0;
		}
	}
	ch->no = no;
	if (groups_enabled) {
		// the group, not the legacy WAI/BGI mixer number
		if (type == ASSET_SOUND || type == ASSET_VOICE) {
			ch->loop_start = 0;
			ch->loop_end = ch->info.frames;
		}
		ch->streaming = streaming;
		channel_set_group(ch, type);
	}

	return ch;
}

struct channel *channel_open(enum asset_type type, int no)
{
	return _channel_open(type, no, false);
}

struct channel *channel_open_streaming(enum asset_type type, int no, bool streaming)
{
	return _channel_open(type, no, streaming);
}

int channel_get_group(struct channel *ch)
{
	return ch->mixer_no;
}

static bool init_channel(struct channel *ch)
{
	if (sf_error(ch->file) != SF_ERR_NO_ERROR) {
		WARNING("sf_open_virtual failed: %s", sf_strerror(ch->file));
		return false;
	}
	if (ch->info.channels > 2) {
		WARNING("Audio file has more than 2 channels");
		return false;
	}

	// create stream
	ch->stream.userdata = ch;
	ch->stream.callback = refill_stream;
	ch->stream.sample.frequency = ch->info.samplerate;
	ch->stream.sample.audio_format = STS_MIXER_SAMPLE_FORMAT_FLOAT;
	ch->stream.sample.length = CHUNK_SIZE * 2;
	ch->stream.sample.data = ch->data;
	ch->voice = -1;

	ch->volume = 100;
	ch->loop_start = 0;
	ch->loop_end = ch->info.frames;
	ch->loop_count = 1;
	ch->mixer_no = 0;
	if (groups_enabled) {
		// a file or archive data without a timemap row (channel_set_group)
		ch->grouped = true;
		ch->mixer_no = mixer_group_fallback(false);
	}

	ch->no = -1;
	return true;
}

struct channel *channel_open_archive_data(struct archive_data *dfile)
{
	struct channel *ch = xcalloc(1, sizeof(struct channel));
	ch->dfile = dfile;

	// open file
	ch->file = sf_open_virtual(&channel_vio, SFM_READ, &ch->info, ch);

	if (!init_channel(ch)) {
		archive_free_data(dfile);
		if (ch->file)
			sf_close(ch->file);
		free(ch);
		return NULL;
	}
	return ch;
}

struct channel *channel_open_file(const char *path)
{
	struct channel *ch = xcalloc(1, sizeof(struct channel));
#ifdef _WIN32
	wchar_t *wpath = utf8_to_wchar(path);
	ch->file = sf_wchar_open(wpath, SFM_READ, &ch->info);
	free(wpath);
#else
	ch->file = sf_open(path, SFM_READ, &ch->info);
#endif

	if (!init_channel(ch)) {
		if (ch->file)
			sf_close(ch->file);
		free(ch);
		return NULL;
	}
	return ch;
}

void channel_close(struct channel *ch)
{
	channel_stop(ch);
	sf_close(ch->file);
	if (ch->dfile)
		archive_free_data(ch->dfile);
	free(ch);
}

#define SJIS_MASTER "\x83\x7d\x83\x58\x83\x5e\x81\x5b"
#define SJIS_VOICE  "\x89\xb9\x90\xba"

/*
 * v14 sound groups.
 *
 * The original builds its mixer groups from a table of the main EX file and
 * keeps every group's default and current volume as integers. Here that is
 * done for exactly AIN v14 with the GBK string rule when the table is there
 * with the shape below; every other game, and a table of another shape, keeps
 * the mixers above (Music/Sound/Master or the INI's) and their behavior.
 *
 * Original (static disassembly of the CN executable): the number of groups is
 * the first index without a default volume (0x4a1d50; at most 64, 0x49fc20);
 * the parent of group n is 0 for n <= 5, else 3 when the row's voice-group
 * column is negative and 5 when it is not (0x4a1e50); the default volume is
 * the column's float x 100.0 truncated, the current one that clamped to
 * 0..100 (0x4a20d0, 0x49fe90); a group's gain is the product of the current
 * volumes up the parent chain with the root counted once, 0 when any of them
 * is muted (0x4a5e70). Volume.sav is read after the defaults are set (0x4a28ef,
 * 0x4a28f6) and written when the sound engine is released (0x4a26f0), which a
 * restart does too.
 *
 * Here group 0 is the master mixer and every other group a mixer whose stream
 * plays in its parent's, so the chain is multiplied by the mixers themselves
 * and no channel multiplies it again. The graph is complete before the audio
 * device starts and does not change afterwards; a restart keeps it and the
 * volumes (port strategy: the original writes Volume.sav on a restart and
 * presumably reads it back when the engine is rebuilt, which was not traced).
 */
// The group table of the main EX file and its columns, by their names in the
// CN game's file (GBK): the table, the group number (an indexed int), the
// voice group (int) and the default volume (float).
#define GROUP_TABLE   "\xa3\xc5\xa3\xdf\xc2\x95\xd2\xf4\xc8\xba\xbd\x4d\xd4\x4f\xb6\xa8"
#define GROUP_NUMBER  "\xc8\xba\xbd\x4d\xbe\x8e\xcc\x96"
#define GROUP_VOICE   "\x8c\x9d\x8f\xea\xd5\x5a\xd2\xf4\xc8\xba\xbd\x4d\xbe\x8e\xcc\x96"
#define GROUP_DEFAULT "\xc4\xac\xd5\x4a\xa5\xdc\xa5\xea\xa5\xe5\xa9\x60\xa5\xe0"
#define VOLUME_SAV "Volume.sav"

// The internal volumes of the main EX file (top-level floats; their names in
// the CN game's file, GBK): a common prefix, then the movies', the BGM's, the
// sound effects' and the voices'.
#define INTERNAL_PREFIX "\xa3\xc5\xa3\xdf\xc2\x95\xd2\xf4\xa3\xdf\x83\xc8\xb2\xbf\xa5\xdc\xa5\xea\xa5\xe5\xa9\x60\xa5\xe0\xa3\xdf"
#define INTERNAL_MOVIE INTERNAL_PREFIX "\xa5\xe0\xa9\x60\xa5\xd3\xa9\x60"
#define INTERNAL_BGM   INTERNAL_PREFIX "\xa3\xc2\xa3\xc7\xa3\xcd"
#define INTERNAL_SE    INTERNAL_PREFIX "\xd2\xf4\xd0\xa7"
#define INTERNAL_VOICE INTERNAL_PREFIX "\xd5\x5a\xd2\xf4"

struct groups_config {
	int nr;
	int parent[GROUPS_MAX];
	int default_volume[GROUPS_MAX];
	float internal[GROUPS_MAX];
	float movie_internal;
};

static float groups_internal_key(struct ex *ex, const char *key, float dflt)
{
	struct ex_value *v = ex_get(ex, key);
	// Port strategy: a block of another type (the original's reader for one
	// was not traced) takes the default, as a missing one does.
	if (!v || v->type != EX_FLOAT || !isfinite(v->f))
		return dflt;
	return v->f;
}

/*
 * The internal volumes (0x4a11b0 multiplies a channel's gain by one; the
 * sound config object reads them from the main EX file every time, which
 * does not change while the game runs, so reading them once is the same):
 * by the channel's group (0x4a1f60): group 0 1.0 (no key), group 1 the BGM
 * key, group 2 the sound effects' key, every other group the voices' key; a
 * missing key gives 0.5, 0.5 and 1.0. The movies' (0x4a21d0) is its own key,
 * 0.5 when it is missing. GetGroupVolume does not have them (0x4a1a44,
 * 0x4a5e70).
 */
static void groups_read_internal(struct ex *ex, struct groups_config *gc)
{
	float bgm = groups_internal_key(ex, INTERNAL_BGM, 0.5f);
	float se = groups_internal_key(ex, INTERNAL_SE, 0.5f);
	float voice = groups_internal_key(ex, INTERNAL_VOICE, 1.0f);
	for (int g = 0; g < GROUPS_MAX; g++)
		gc->internal[g] = g == 0 ? 1.0f : g == 1 ? bgm : g == 2 ? se : voice;
	gc->movie_internal = groups_internal_key(ex, INTERNAL_MOVIE, 0.5f);
}

static int groups_row(struct ex_table *t, int col, int key)
{
	for (unsigned r = 0; r < t->nr_rows; r++) {
		if (t->rows[r][col].i == key)
			return r;
	}
	return -1;
}

static bool groups_read_config(struct groups_config *gc)
{
	if (!ain || ain->version != 14 || !game_charset_is_gbk() || ain_get_library(ain, "MainEXFile") < 0)
		return false;
	struct ex *ex = main_ex_file();
	struct ex_value *v = ex ? ex_get(ex, GROUP_TABLE) : NULL;
	if (!v || v->type != EX_TABLE || !v->t)
		return false;
	struct ex_table *t = v->t;
	int c_no = ex_col_from_name(t, GROUP_NUMBER);
	int c_voice = ex_col_from_name(t, GROUP_VOICE);
	int c_default = ex_col_from_name(t, GROUP_DEFAULT);
	if (c_no < 0 || c_voice < 0 || c_default < 0 || !t->nr_rows
	    || t->fields[c_no].type != EX_INT || !t->fields[c_no].is_index
	    || t->fields[c_voice].type != EX_INT || t->fields[c_default].type != EX_FLOAT)
		return false;
	for (unsigned r = 0; r < t->nr_rows; r++) {
		if (t->rows[r][c_no].type != EX_INT || t->rows[r][c_voice].type != EX_INT
		    || t->rows[r][c_default].type != EX_FLOAT)
			return false;
	}
	gc->nr = 0;
	int voice[GROUPS_MAX];
	for (int g = 0; g < GROUPS_MAX; g++) {
		int r = groups_row(t, c_no, g);
		if (r < 0)
			break;
		float f = t->rows[r][c_default].f;
		if (!isfinite(f) || fabsf(f) > 1000.0f)
			return false;
		gc->default_volume[g] = (int)(f * 100.0f);
		voice[g] = t->rows[r][c_voice].i;
		gc->nr = g + 1;
	}
	// Port strategy: the fallback groups 1 and 2 must exist.
	if (gc->nr < 3)
		return false;
	int children[GROUPS_MAX] = {0};
	for (int g = 0; g < gc->nr; g++) {
		gc->parent[g] = g == 0 ? -1 : g <= 5 ? 0 : voice[g] < 0 ? 3 : 5;
		if (g > 0)
			children[gc->parent[g]]++;
	}
	// Port strategy: a group's mixer keeps at least half of its voices for
	// sounds (STS_MIXER_VOICES each); a table that needs more is not used.
	for (int g = 0; g < gc->nr; g++) {
		if (children[g] > STS_MIXER_VOICES / 2)
			return false;
	}
	groups_read_internal(ex, gc);
	return true;
}

/*
 * Volume.sav, as the original writes it (0x49f780): 0, the number of groups,
 * then for each group its current volume, 1 when it is muted (else 0) and 0.
 * The reader (0x49f980 -> 0x49fb60) skips the first byte and the third of
 * each group, takes the volume clamped to 0..100 (0x49fe40) and the mute as a
 * bool, never changes the defaults or the number of groups, and keeps the
 * defaults when the file is missing. A group that is cut short is not applied
 * here; the ones before it are (port strategy: the order of the original's
 * writes inside a group was not traced). The file is written only when what it
 * would hold differs from what it was read or last written with, and through
 * a temporary file (port strategy: the original writes it in place every
 * time). Only the save folder is used.
 */
static uint8_t volume_sav_bytes[2 + 3 * GROUPS_MAX];
static int volume_sav_len = -1;

static void groups_read_volumes(void)
{
	if (!config.save_dir)
		return;
	char *path = savedir_path(VOLUME_SAV);
	size_t len = 0;
	uint8_t *data = file_read(path, &len);
	free(path);
	if (!data)
		return;
	if (len >= 2) {
		int count = data[1];
		for (int i = 0; i < count && i < GROUPS_MAX; i++) {
			size_t at = 2 + 3 * (size_t)i;
			if (at + 3 > len)
				break;
			if (i >= nr_mixers)
				continue;
			mixers[i].volume = clamp(0, 100, (int)data[at]);
			mixers[i].mixer.gain = mixers[i].volume / 100.0f;
			mixers[i].muted = data[at + 1] != 0;
		}
	}
	if (len <= sizeof(volume_sav_bytes)) {
		memcpy(volume_sav_bytes, data, len);
		volume_sav_len = len;
	}
	free(data);
}

static bool volume_sav_write(const char *path, const uint8_t *data, size_t size)
{
#ifdef _WIN32
	// rename() does not replace an existing file there.
	return file_write(path, (uint8_t *)data, size);
#else
	size_t tmp_len = strlen(path) + 8;
	char *tmp = xmalloc(tmp_len);
	snprintf(tmp, tmp_len, "%s.xs4tmp", path);
	FILE *fp = file_open_utf8(tmp, "wb");
	if (!fp) {
		free(tmp);
		return false;
	}
	bool ok = fwrite(data, size, 1, fp) == 1;
	ok = ok && fflush(fp) == 0;
	ok = ok && fsync(fileno(fp)) == 0;
	if (fclose(fp) != 0)
		ok = false;
	ok = ok && rename(tmp, path) == 0;
	if (!ok) {
		int err = errno;
		remove_utf8(tmp);
		errno = err;
	}
	free(tmp);
	return ok;
#endif
}

/* The time it takes goes to the opt-in diagnostics (perf_trace.h). */
static bool volume_sav_write_timed(const char *path, const uint8_t *data, size_t size)
{
	uint64_t start = perf_trace_on() ? perf_trace_now() : 0;
	bool ok = volume_sav_write(path, data, size);
	if (start)
		perf_trace_file_write(path, perf_trace_now() - start);
	return ok;
}

void mixer_groups_save(void)
{
	if (!groups_enabled || !config.save_dir)
		return;
	uint8_t buf[sizeof(volume_sav_bytes)];
	int len = 2 + 3 * nr_mixers;
	buf[0] = 0;
	buf[1] = nr_mixers;
	for (int i = 0; i < nr_mixers; i++) {
		buf[2 + 3 * i] = mixers[i].volume;
		buf[3 + 3 * i] = mixers[i].muted ? 1 : 0;
		buf[4 + 3 * i] = 0;
	}
	if (len == volume_sav_len && !memcmp(buf, volume_sav_bytes, len))
		return;
	char *path = savedir_path(VOLUME_SAV);
	if (volume_sav_write_timed(path, buf, len)) {
		memcpy(volume_sav_bytes, buf, len);
		volume_sav_len = len;
	} else {
		WARNING("Failed to save '%s': %s", display_utf0(path), strerror(errno));
	}
	free(path);
}

static void groups_init(const struct groups_config *gc)
{
	nr_mixers = gc->nr;
	mixers = xcalloc(nr_mixers, sizeof(struct mixer));
	master = &mixers[0];
	memcpy(internal_volume, gc->internal, sizeof(internal_volume));
	movie_internal_volume = gc->movie_internal;
	for (int i = 0; i < nr_mixers; i++) {
		sts_mixer_init(&mixers[i].mixer, 44100, STS_MIXER_SAMPLE_FORMAT_FLOAT);
		mixers[i].default_volume = gc->default_volume[i];
		mixers[i].volume = clamp(0, 100, gc->default_volume[i]);
		mixers[i].mixer.gain = mixers[i].volume / 100.0f;
		if (!i)
			continue;
		struct mixer *parent = &mixers[gc->parent[i]];
		mixers[i].parent = parent;
		parent->children = xrealloc_array(parent->children, parent->nr_children, parent->nr_children+1, sizeof(struct mixer*));
		parent->children[parent->nr_children++] = &mixers[i];
	}
	groups_read_volumes();
	// Parents come first (a parent's number is lower), so every stream is
	// played in a mixer that is set up.
	for (int i = 1; i < nr_mixers; i++) {
		mixers[i].stream.userdata = &mixers[i];
		mixers[i].stream.callback = refill_mixer;
		mixers[i].stream.sample.frequency = 44100;
		mixers[i].stream.sample.audio_format = STS_MIXER_SAMPLE_FORMAT_FLOAT;
		mixers[i].stream.sample.length = CHUNK_SIZE * 2;
		mixers[i].stream.sample.data = mixers[i].data;
		mixers[i].voice = sts_mixer_play_stream(&mixers[i].parent->mixer, &mixers[i].stream, 1.0f);
	}
	asset_sound_info_load();
	groups_enabled = true;
	NOTICE("Sound groups: %d groups from the main EX file", nr_mixers);
}

static void legacy_mixers_init(void)
{
	// initialize mixer naming
	if (!config.mixer_nr_channels) {
		nr_mixers = 3;
		mixers = xcalloc(nr_mixers, sizeof(struct mixer));
		mixers[0].name = strdup("Music");
		mixers[1].name = strdup("Sound");
		mixers[2].name = strdup("Master");
		master = &mixers[2];
	} else {
		// NOTE: Older games don't have an explicit master channel.
		//       We add an extra mixer in this case for consistency.
		int need_master = 1;
		if (!strcmp(config.mixer_channels[0], "Master") || !strcmp(config.mixer_channels[0], SJIS_MASTER)) {
			need_master = 0;
		}
		nr_mixers = config.mixer_nr_channels + need_master;
		mixers = xcalloc(nr_mixers, sizeof(struct mixer));
		for (unsigned i = 0; i < config.mixer_nr_channels; i++) {
			mixers[i].name = strdup(config.mixer_channels[i]);
		}
		if (need_master) {
			mixers[nr_mixers-1].name = strdup("Master");
			master = &mixers[nr_mixers-1];
		} else {
			master = &mixers[0];
		}
	}

	// initialize mixer hierarchy
	// NOTE: "Master" and "Voice" are special nodes; all channels following
	//       them in the list become their children. This appears to be
	//       hardcoded behavior in system 4.
	struct mixer *parent = master;
	for (int i = 0; i < nr_mixers; i++) {
		if (&mixers[i] == master)
			continue;
		mixers[i].parent = parent;
		parent->children = xrealloc_array(parent->children, parent->nr_children, parent->nr_children+1, sizeof(struct mixer*));
		parent->children[parent->nr_children++] = &mixers[i];
		if (!strcmp(mixers[i].name, "Voice") || !strcmp(mixers[i].name, SJIS_VOICE)) {
			parent = &mixers[i];
		}
	}

	// initialize mixers
	for (int i = 0; i < nr_mixers; i++) {
		sts_mixer_init(&mixers[i].mixer, 44100, STS_MIXER_SAMPLE_FORMAT_FLOAT);
		int volume = i < (int)config.mixer_nr_channels ? config.mixer_volumes[i] : config.default_volume;
		mixers[i].mixer.gain = clamp(0.0f, 1.0f, (float)volume / 100.0f);
	}

	// initialize mixer streams
	for (int i = 0; i < nr_mixers; i++) {
		if (&mixers[i] == master)
			continue;
		mixers[i].stream.userdata = &mixers[i];
		mixers[i].stream.callback = refill_mixer;
		mixers[i].stream.sample.frequency = 44100;
		mixers[i].stream.sample.audio_format = STS_MIXER_SAMPLE_FORMAT_FLOAT;
		mixers[i].stream.sample.length = CHUNK_SIZE * 2;
		mixers[i].stream.sample.data = mixers[i].data;
		mixers[i].voice = sts_mixer_play_stream(&mixers[i].parent->mixer, &mixers[i].stream, 1.0f);
	}
}

void mixer_init(void)
{
	struct groups_config gc;
	if (groups_read_config(&gc))
		groups_init(&gc);
	else
		legacy_mixers_init();

	// read audio metadata
	if (config.bgi_path)
		bgi_read(config.bgi_path);
	if (config.wai_path)
		wai_load(config.wai_path);

	// Audio modules can start before video. Reuse an existing subsystem
	// without adding a reference; keep the mixer usable if output is unavailable.
	if (!(SDL_WasInit(SDL_INIT_AUDIO) & SDL_INIT_AUDIO)
	    && SDL_InitSubSystem(SDL_INIT_AUDIO) < 0) {
		WARNING("SDL_InitSubSystem(SDL_INIT_AUDIO) failed: %s", SDL_GetError());
		return;
	}

	SDL_AudioSpec have;
	SDL_AudioSpec want = {
		.format = AUDIO_F32,
		.freq = 44100,
		.channels = 2,
		.samples = CHUNK_SIZE,
		.callback = audio_callback,
	};
	audio_device = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
	if (!audio_device) {
		WARNING("SDL_OpenAudioDevice failed: %s", SDL_GetError());
		return;
	}
	SDL_PauseAudioDevice(audio_device, 0);
}

int mixer_get_numof(void)
{
	return nr_mixers;
}

const char *mixer_get_name(int n)
{
	if (n < 0 || n >= nr_mixers)
		return NULL;
	return mixers[n].name;
}

int mixer_set_name(int n, const char *name)
{
	if (n < 0 || n >= nr_mixers)
		return 0;
	free(mixers[n].name);
	mixers[n].name = strdup(name);
	return 1;
}

int mixer_get_volume(int n, int *volume)
{
	if (n < 0 || n >= nr_mixers) {
		return 0;
	}
	if (groups_enabled) {
		// the integer, so that a volume reads back as it was set
		*volume = mixers[n].volume;
		return 1;
	}
	SDL_LockAudioDevice(audio_device);
	*volume = clamp(0, 100, (int)(mixers[n].mixer.gain * 100));
	SDL_UnlockAudioDevice(audio_device);
	return 1;
}

int mixer_set_volume(int n, int volume)
{
	if (n < 0 || n >= nr_mixers)
		return 0;
	SDL_LockAudioDevice(audio_device);
	if (groups_enabled) {
		// 0x49fc90: the current volume clamped to 0..100
		mixers[n].volume = clamp(0, 100, volume);
		mixers[n].mixer.gain = mixers[n].volume / 100.0f;
	} else {
		mixers[n].mixer.gain = clamp(0.0f, 1.0f, (float)volume / 100.0f);
	}
	SDL_UnlockAudioDevice(audio_device);
	return 1;
}

bool mixer_groups_enabled(void)
{
	return groups_enabled;
}

// The fallback group of a sound without a timemap row (channel_set_group).
int mixer_group_fallback(bool streaming)
{
	return groups_enabled ? (streaming ? 1 : 2) : 0;
}

int mixer_get_default_volume(int n, int *volume)
{
	if (!groups_enabled || n < 0 || n >= nr_mixers)
		return 0;
	*volume = mixers[n].default_volume;
	return 1;
}

/*
 * GetGroupVolume with groups: the product of the current volumes from the
 * group up to the root (counted once), 0 when one of them is muted
 * (0x4a5e70), and 0 while the output is silent for the inactive window
 * (0x4a1a7c). A group the table does not have counts 1.0 itself (port
 * strategy; the original takes 1.0 for a node it does not find).
 */
float mixer_group_gain(int n)
{
	if (!groups_enabled)
		return 1.0f;
	if (focus_muted)
		return 0.0f;
	float gain = 1.0f;
	int k = n >= 0 && n < nr_mixers ? n : 0;
	if (k != n)
		gain = mixers[0].muted ? 0.0f : mixers[0].volume / 100.0f;
	else {
		for (int depth = 0; k >= 0 && depth < nr_mixers; depth++) {
			if (mixers[k].muted)
				return 0.0f;
			gain *= mixers[k].volume / 100.0f;
			k = mixers[k].parent ? (int)(mixers[k].parent - mixers) : -1;
		}
	}
	return gain;
}

/*
 * SetGlobalFocus (0x4a1438 keeps it with the groups, +0x30) and the window's
 * activation (+0x31; taken to be the window's, from the writes 0x4bdc14 and
 * 0x4be5e7 with the shape of WM_ACTIVATE): with both off a channel's gain and
 * GetGroupVolume are 0 (0x4a11b0, 0x4a1a7c). Here the whole output is silent
 * then (port strategy); the sounds go on playing and the user's volumes and
 * mutes are not touched.
 */
static void mixer_update_focus(void)
{
	focus_muted = groups_enabled && !global_focus && !window_active;
}

void mixer_set_global_focus(bool on)
{
	global_focus = on;
	mixer_update_focus();
}

void mixer_set_window_focus(bool active)
{
	window_active = active;
	mixer_update_focus();
}
int mixer_get_mute(int n, int *mute)
{
	if (n < 0 || n >= nr_mixers)
		return 0;
	*mute = mixers[n].muted;
	return 1;
}

int mixer_set_mute(int n, int mute)
{
	if (n < 0 || n >= nr_mixers)
		return 0;
	mixers[n].muted = !!mute;
	return 1;
}

/*
 * A stream's handle (mixer_stream_play*): a voice of the master mixer is its
 * number, as before; a movie's sound in a group (mixer_stream_play_group) is
 * STREAM_IN_GROUP | the group << 8 | the voice, and has the movies' internal
 * volume.
 */
#define STREAM_IN_GROUP 0x10000

static struct mixer *stream_voice(int handle, int *voice, bool *in_group)
{
	if (handle < 0)
		return NULL;
	*in_group = handle & STREAM_IN_GROUP;
	if (!*in_group) {
		*voice = handle;
		return handle < STS_MIXER_VOICES && master ? master : NULL;
	}
	int m = (handle >> 8) & 0xff;
	*voice = handle & 0xff;
	return m < nr_mixers && *voice < STS_MIXER_VOICES ? &mixers[m] : NULL;
}

static float stream_gain(int volume, bool in_group)
{
	float gain = clamp(0.0f, 1.0f, (float)volume / 100.0f);
	return in_group ? clamp(0.0f, 1.0f, gain * movie_internal_volume) : gain;
}

int mixer_stream_play(sts_mixer_stream_t* stream, int volume)
{
	SDL_LockAudioDevice(audio_device);
	int voice = sts_mixer_play_stream(&master->mixer, stream, stream_gain(volume, false));
	SDL_UnlockAudioDevice(audio_device);
	return voice;
}

/*
 * A parts movie's sound with groups (CreatePartsMovie's SoundGroup, resolved
 * by mixer_movie_sound_set): the original makes it a channel with bStreaming
 * and no name (0x4a3140), so it plays in that group, through the group's
 * chain, and has the movies' internal volume (0x4a11b0, 0x4a21d0). Without
 * groups it plays on the master mixer as every movie does.
 */
int mixer_stream_play_group(sts_mixer_stream_t *stream, int volume, int group)
{
	if (!groups_enabled || group < 0 || group >= nr_mixers)
		return mixer_stream_play(stream, volume);
	SDL_LockAudioDevice(audio_device);
	int voice = sts_mixer_play_stream(&mixers[group].mixer, stream, stream_gain(volume, true));
	SDL_UnlockAudioDevice(audio_device);
	return voice < 0 ? -1 : STREAM_IN_GROUP | group << 8 | voice;
}

bool mixer_stream_set_volume(int handle, int volume)
{
	int voice;
	bool in_group;
	struct mixer *m = stream_voice(handle, &voice, &in_group);
	if (!m)
		return false;
	SDL_LockAudioDevice(audio_device);
	m->mixer.voices[voice].gain = stream_gain(volume, in_group);
	SDL_UnlockAudioDevice(audio_device);
	return true;
}

void mixer_stream_stop(int handle)
{
	int voice;
	bool in_group;
	struct mixer *m = stream_voice(handle, &voice, &in_group);
	if (!m)
		return;
	SDL_LockAudioDevice(audio_device);
	sts_mixer_stop_voice(&m->mixer, voice);
	SDL_UnlockAudioDevice(audio_device);
}

/*
 * The SoundIDs of the parts movies, for GetGroupNum (0x4a3da0 reads the group
 * of the channel 0x4a3140 made for the SoundID). The original's group is
 * CreatePartsMovie's SoundGroup, and 1 for a negative one (0x4a3203; the new
 * channel has bStreaming). The SoundID has one channel: a later movie with
 * the same ID takes it over (0x49a130 finds the one there), and a movie's
 * release removes the SoundID's channel whoever made it (0x449e10 ->
 * 0x49a1c0: it looks the ID up, 0x49a1ec, then calls 0x47aa40 and
 * 0x4a01e0, 0x49a244, 0x49a259, read as erasing the ID from the table and
 * freeing the channel; there is no owner check). Both only for a movie
 * with sound data: 0x449f50 takes the channel only then (and with a flag
 * of the engine set, [0x888280]+0x93c), and 0x449e10 releases it under
 * the same condition; a movie without sound neither takes nor releases
 * the ID. The ffmpeg backend does not load a movie without an audio
 * stream, so it is the same there; the plmpeg backend loads one and still
 * calls this, so there a silent movie shadows another movie's ID and its
 * release forgets it, unlike the original (not covered). So here the
 * latest movie made with an ID gives its group, and the release of any
 * movie made with the ID forgets the ID, also when a movie made after
 * another release took it again: every other movie with the ID is kept,
 * shadowed (it gives no group), until its own release, which then knows
 * its ID. Port strategies:
 * a group the table does not have is 1 too (as a sound's,
 * channel_set_group); the movie's sound is not a channel of the scripts'
 * pool (IsPlay, Stop and the rest do not reach it), and every movie keeps
 * its own stream, so two movies with one SoundID both sound and the release
 * of one does not stop the other's (this game makes one movie at a time).
 * Main thread only.
 */
#define MOVIE_SOUNDS_MAX 16
static struct { const void *owner; int id; int group; bool shadowed; } movie_sounds[MOVIE_SOUNDS_MAX];

int mixer_movie_sound_set(int id, int group, const void *owner)
{
	if (!groups_enabled || !owner)
		return -1;
	if (group < 0 || group >= nr_mixers)
		group = 1;
	int free_slot = -1;
	for (int i = 0; i < MOVIE_SOUNDS_MAX; i++) {
		if (movie_sounds[i].owner == owner)
			movie_sounds[i].owner = NULL;
		else if (movie_sounds[i].owner && movie_sounds[i].id == id)
			movie_sounds[i].shadowed = true;
		if (!movie_sounds[i].owner && free_slot < 0)
			free_slot = i;
	}
	if (free_slot < 0) {
		WARNING("Too many movie sounds; GetGroupNum(%d) will not know this one", id);
		return group;
	}
	movie_sounds[free_slot].owner = owner;
	movie_sounds[free_slot].id = id;
	movie_sounds[free_slot].group = group;
	movie_sounds[free_slot].shadowed = false;
	return group;
}

void mixer_movie_sound_release(const void *owner)
{
	for (int i = 0; owner && i < MOVIE_SOUNDS_MAX; i++) {
		if (movie_sounds[i].owner != owner)
			continue;
		int id = movie_sounds[i].id;
		movie_sounds[i].owner = NULL;
		for (int j = 0; j < MOVIE_SOUNDS_MAX; j++) {
			if (movie_sounds[j].owner && movie_sounds[j].id == id)
				movie_sounds[j].shadowed = true;
		}
	}
}

int mixer_movie_sound_group(int id)
{
	for (int i = 0; i < MOVIE_SOUNDS_MAX; i++) {
		if (movie_sounds[i].owner && !movie_sounds[i].shadowed && movie_sounds[i].id == id)
			return movie_sounds[i].group;
	}
	return -1;
}
