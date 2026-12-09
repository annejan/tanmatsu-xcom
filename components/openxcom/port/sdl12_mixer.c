// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The part of SDL_mixer 1.2 that OpenXcom uses, as a small mixer in the SDL
// 1.2 audio callback of port/sdl12_audio.c.
//
// The game opens the mixer at 22050 Hz, signed 16 bit, stereo
// (Mix_OpenAudio). The TFTD movies open it again in mono for their own
// sound. sdl12_audio.c calls mix_callback() on the audio task (core 1), with
// the audio lock held, and converts its blocks to the codec's 44100 Hz.
//
// mix_callback() does what SDL_mixer's mix_channels() does:
//   1. silence the block;
//   2. call the music hook (Mix_HookMusic: the Adlib player or the movie
//      sound) into it, in the device format and not scaled: the Adlib player
//      applies the music volume itself;
//   3. add the playing channels on top and clip.
//
// The sounds stay in the format of their WAV file (8 bit unsigned mono
// 11025 Hz for all of X-COM's): SDL_mixer converts each to the device format
// at load time, which would take 8 times the memory. The channels step
// through them with a 16.16 position (nearest sample, as SDL 1.2's rate
// conversion does) and add them into a 32-bit sum.
//
// There are no music decoders (no MIDI, OGG, MP3, FLAC, MOD): Mix_LoadMUS*()
// return NULL, so the game falls back to its Adlib player on the hook.
//
// Differences from SDL_mixer 1.2:
//   - Mix_OpenAudio() on an open mixer also closes and opens again when only
//     the rate differs (SDL_mixer compares format and channels only).
//   - At most MAX_CHANNELS channels.
//   - The finished-channel callback of channels that end in the audio
//     callback runs after the mixing, not between two channels.
//   - Playing a chunk on a channel that is fading restores the channel's
//     volume first (SDL_mixer leaves the faded volume).
//   - No other effects than panning, position and distance. Like SDL_mixer's
//     effects, these are dropped when the channel finishes or stops.
//   - Mix_SetPosition() in stereo does not exchange left and right for angles
//     over 180. SDL_mixer 1.2 does, after it has turned the far side down,
//     so that a sound at 270 (left) comes out on the right. OpenXcom gives
//     280-359 for the left half of the screen and 0-80 for the right half,
//     and means left and right.

#include "SDL.h"
#include "SDL_mixer.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifdef ESP_PLATFORM
#include "esp_attr.h"
#include "esp_heap_caps.h"
#else
#define IRAM_ATTR
#endif

#define MAX_CHANNELS 32
#define SUB_FRAMES   256  // frames summed at a time in acc[]
#define NEUTRAL      255  // pan and distance values that change nothing

typedef struct {
    Mix_Chunk* chunk;
    bool       active;      // has a chunk that is playing
    int        loops;       // -1 forever, else how many more times
    uint32_t   idx;         // frame in the chunk
    uint32_t   frac;        // fraction of a frame, 16 bit
    uint32_t   step;        // chunk frames per device frame, 16.16
    int        volume;      // 0-128
    int        tag;         // group, -1 for none
    Uint32     paused;      // SDL_GetTicks() when paused, 0 when not
    Uint32     start_time;
    Uint32     expire;      // 0 for never
    Mix_Fading fading;
    int        fade_volume;
    int        fade_volume_reset;
    Uint32     fade_length;
    Uint32     ticks_fade;
    // Mix_SetPanning/SetPosition/SetDistance: 0-255, 255 = no change.
    uint8_t    left, right, distance;
} channel_t;

// All of this is read by the audio task and changed under SDL_LockAudio().
static int           audio_opened;  // open count, as in SDL_mixer
static SDL_AudioSpec mixer;         // what is open
static int           frame_bytes;
static channel_t     channels[MAX_CHANNELS];
static int           num_channels;
static int           reserved_channels;

static void (*music_hook)(void* udata, Uint8* stream, int len);
static void* music_arg;
static int   music_volume = MIX_MAX_VOLUME;
static bool  music_paused;
static void (*music_finished_hook)(void);
static void (*channel_done_callback)(int channel);

// Sum of one part of the block, 32 bit per sample: in internal RAM (the
// linker fragment keeps this file's .bss there).
static int32_t acc[SUB_FRAMES * 2];

// Errors as in SDL_mixer: through SDL_SetError, which takes printf formats.
#define set_error(...) SDL_SetError(__VA_ARGS__)

static void reset_channel(channel_t* c)
{
    memset(c, 0, sizeof(*c));
    c->volume            = MIX_MAX_VOLUME;
    c->fade_volume       = MIX_MAX_VOLUME;
    c->fade_volume_reset = MIX_MAX_VOLUME;
    c->fading            = MIX_NO_FADING;
    c->tag               = -1;
    c->left = c->right = c->distance = NEUTRAL;
}

static void clear_position(channel_t* c)
{
    c->left = c->right = c->distance = NEUTRAL;
}

// SDL_mixer's _Mix_channel_done_playing(): the callback, then the effects go.
// With the audio lock held.
static void done_playing(int which)
{
    if (channel_done_callback != NULL) {
        channel_done_callback(which);
    }
    clear_position(&channels[which]);
}

static bool valid_channel(int which)
{
    return which >= 0 && which < num_channels;
}

// ---------------------------------------------------------------------------
// The audio callback

static inline __attribute__((always_inline)) void read_frame(const Mix_Chunk* k, uint32_t i, int32_t* l, int32_t* r)
{
    if (k->bits == 8) {
        const Uint8* p = k->abuf + i * k->channels;
        *l = ((int32_t)p[0] - 128) << 8;
        *r = (k->channels == 2) ? ((int32_t)p[1] - 128) << 8 : *l;
    } else {
        const Sint16* p = (const Sint16*)k->abuf + i * k->channels;
        *l = p[0];
        *r = (k->channels == 2) ? p[1] : *l;
    }
}

// Adds n frames of channel c to acc[]. gl and gr are the gains for the
// left and right of the device, 32768 = unity. Returns false when the
// chunk ended (and does not loop).
static IRAM_ATTR bool mix_one(channel_t* c, int n, int out_channels, int32_t gl, int32_t gr)
{
    const Mix_Chunk* k      = c->chunk;
    const uint32_t   frames = k->frames;
    const uint32_t   step   = c->step;
    uint32_t         idx    = c->idx;
    uint32_t         frac   = c->frac;
    int32_t*         out    = acc;

    for (int f = 0; f < n; f++) {
        while (idx >= frames) {
            if (c->loops == 0) {
                c->active = false;
                return false;
            }
            if (c->loops > 0) {
                c->loops--;
            }
            idx -= frames;
        }
        int32_t l, r;
        read_frame(k, idx, &l, &r);
        if (out_channels == 2) {
            out[0] += (l * gl) >> 15;
            out[1] += (r * gr) >> 15;
            out += 2;
        } else {
            out[0] += ((l * gl) >> 16) + ((r * gr) >> 16);
            out += 1;
        }
        frac += step;
        idx += frac >> 16;
        frac &= 0xFFFF;
    }
    c->idx  = idx;
    c->frac = frac;
    return true;
}

static void load_acc(const Uint8* stream, int samples)
{
    switch (mixer.format) {
        case AUDIO_U8:
            for (int i = 0; i < samples; i++) {
                acc[i] = ((int32_t)stream[i] - 128) << 8;
            }
            break;
        case AUDIO_S8:
            for (int i = 0; i < samples; i++) {
                acc[i] = (int32_t)((const Sint8*)stream)[i] << 8;
            }
            break;
        default:
            for (int i = 0; i < samples; i++) {
                acc[i] = ((const Sint16*)stream)[i];
            }
            break;
    }
}

static inline int32_t clamp16(int32_t v)
{
    return v > 32767 ? 32767 : (v < -32768 ? -32768 : v);
}

static void store_acc(Uint8* stream, int samples)
{
    switch (mixer.format) {
        case AUDIO_U8:
            for (int i = 0; i < samples; i++) {
                stream[i] = (Uint8)((clamp16(acc[i]) >> 8) + 128);
            }
            break;
        case AUDIO_S8:
            for (int i = 0; i < samples; i++) {
                ((Sint8*)stream)[i] = (Sint8)(clamp16(acc[i]) >> 8);
            }
            break;
        default:
            for (int i = 0; i < samples; i++) {
                ((Sint16*)stream)[i] = (Sint16)clamp16(acc[i]);
            }
            break;
    }
}

// Called by sdl12_audio.c on the audio task with the audio lock held. No
// allocation, no logging, no floating point.
static void mix_callback(void* udata, Uint8* stream, int len)
{
    (void)udata;
    memset(stream, mixer.silence, (size_t)len);

    // The hook may call Mix_HookMusic() itself (the Adlib player does when
    // it loops): the lock is recursive.
    if (music_hook != NULL) {
        music_hook(music_arg, stream, len);
    }

    uint32_t   done = 0;  // channels that ended here
    const Uint32 now = SDL_GetTicks();
    int32_t    gl[MAX_CHANNELS], gr[MAX_CHANNELS];

    for (int i = 0; i < num_channels; i++) {
        channel_t* c = &channels[i];
        if (!c->active || c->paused) {
            continue;
        }
        if (c->expire > 0 && c->expire < now) {
            c->active = false;
            c->loops  = 0;
            c->fading = MIX_NO_FADING;
            c->expire = 0;
            done |= 1u << i;
            continue;
        }
        if (c->fading != MIX_NO_FADING) {
            const Uint32 ticks = now - c->ticks_fade;
            if (ticks >= c->fade_length) {
                c->volume = c->fade_volume_reset;
                if (c->fading == MIX_FADING_OUT) {
                    c->active = false;
                    c->loops  = 0;
                    c->expire = 0;
                    done |= 1u << i;
                }
                c->fading = MIX_NO_FADING;
                if (!c->active) {
                    continue;
                }
            } else if (c->fading == MIX_FADING_OUT) {
                c->volume = (int)((c->fade_volume * (c->fade_length - ticks)) / c->fade_length);
            } else {
                c->volume = (int)((c->fade_volume * ticks) / c->fade_length);
            }
        }
        // 0-128 * 0-128 / 128, times 0-255 * 0-255 / 255, to 0-32768.
        const int32_t vol  = (c->volume * c->chunk->volume) / MIX_MAX_VOLUME;
        const int32_t left = (c->left * c->distance) / NEUTRAL;
        const int32_t rght = (c->right * c->distance) / NEUTRAL;
        gl[i] = (vol * left * 32768) / (MIX_MAX_VOLUME * NEUTRAL);
        gr[i] = (vol * rght * 32768) / (MIX_MAX_VOLUME * NEUTRAL);
    }

    const int out_channels = mixer.channels;
    const int frames       = len / frame_bytes;
    for (int start = 0; start < frames; start += SUB_FRAMES) {
        const int n       = (frames - start < SUB_FRAMES) ? frames - start : SUB_FRAMES;
        const int samples = n * out_channels;
        Uint8*    part    = stream + (size_t)start * frame_bytes;
        bool      any     = false;
        for (int i = 0; i < num_channels; i++) {
            channel_t* c = &channels[i];
            if (!c->active || c->paused) {
                continue;
            }
            if (!any) {
                load_acc(part, samples);
                any = true;
            }
            if (!mix_one(c, n, out_channels, gl[i], gr[i])) {
                done |= 1u << i;
            }
        }
        if (any) {
            store_acc(part, samples);
        }
    }

    for (int i = 0; done != 0; i++, done >>= 1) {
        if (done & 1) {
            done_playing(i);
        }
    }
}

// ---------------------------------------------------------------------------
// Set-up

const SDL_version* Mix_Linked_Version(void)
{
    static SDL_version linked;
    SDL_MIXER_VERSION(&linked);
    return &linked;
}

int Mix_Init(int flags)
{
    if (flags != 0) {
        set_error("No music decoders on this device");
    }
    return 0;
}

void Mix_Quit(void) {}

int Mix_OpenAudio(int frequency, Uint16 format, int nchannels, int chunksize)
{
    if (audio_opened) {
        if (format == mixer.format && nchannels == mixer.channels && frequency == mixer.freq) {
            ++audio_opened;
            return 0;
        }
        // sdl12_audio.c opens once: close first, then open in the new format
        // (the TFTD movies' mono).
        while (audio_opened) {
            Mix_CloseAudio();
        }
    }
    if (format != AUDIO_S16SYS && format != AUDIO_S8 && format != AUDIO_U8) {
        set_error("Unsupported audio format 0x%x", format);
        return -1;
    }

    SDL_AudioSpec desired;
    SDL_AudioSpec obtained;
    memset(&desired, 0, sizeof(desired));
    desired.freq     = frequency;
    desired.format   = format;
    desired.channels = (Uint8)nchannels;
    desired.samples  = (Uint16)chunksize;
    desired.callback = mix_callback;
    desired.userdata = NULL;
    if (SDL_OpenAudio(&desired, &obtained) < 0) {
        return -1;
    }
    // Opened paused: the callback does not run before SDL_PauseAudio(0).
    SDL_LockAudio();
    mixer       = obtained;
    frame_bytes = mixer.channels * ((mixer.format == AUDIO_S16SYS) ? 2 : 1);
    for (int i = 0; i < MAX_CHANNELS; i++) {
        reset_channel(&channels[i]);
    }
    num_channels = MIX_CHANNELS;
    if (reserved_channels > num_channels) {
        reserved_channels = num_channels;
    }
    music_volume = MIX_MAX_VOLUME;
    audio_opened = 1;
    SDL_UnlockAudio();
    SDL_PauseAudio(0);
    return 0;
}

void Mix_CloseAudio(void)
{
    if (!audio_opened) {
        return;
    }
    if (audio_opened == 1) {
        // The music hook stays set, as in SDL_mixer: the caller removes it.
        Mix_HaltMusic();
        Mix_HaltChannel(-1);
        SDL_CloseAudio();
    }
    --audio_opened;
}

int Mix_QuerySpec(int* frequency, Uint16* format, int* channels_out)
{
    if (audio_opened) {
        if (frequency != NULL) {
            *frequency = mixer.freq;
        }
        if (format != NULL) {
            *format = mixer.format;
        }
        if (channels_out != NULL) {
            *channels_out = mixer.channels;
        }
    }
    return audio_opened;
}

int Mix_AllocateChannels(int numchans)
{
    if (numchans < 0 || numchans == num_channels) {
        return num_channels;
    }
    if (numchans > MAX_CHANNELS) {
        numchans = MAX_CHANNELS;
    }
    if (numchans < num_channels) {
        for (int i = numchans; i < num_channels; i++) {
            Mix_HaltChannel(i);
        }
    }
    SDL_LockAudio();
    for (int i = num_channels; i < numchans; i++) {
        reset_channel(&channels[i]);
    }
    num_channels = numchans;
    if (reserved_channels > num_channels) {
        reserved_channels = num_channels;
    }
    SDL_UnlockAudio();
    return num_channels;
}

int Mix_ReserveChannels(int num)
{
    if (num > num_channels) {
        num = num_channels;
    }
    if (num < 0) {
        num = 0;
    }
    SDL_LockAudio();
    reserved_channels = num;
    SDL_UnlockAudio();
    return num;
}

// ---------------------------------------------------------------------------
// Chunks

static uint32_t le32(const Uint8* p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint16_t le16(const Uint8* p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

static void* alloc_samples(size_t size)
{
#ifdef ESP_PLATFORM
    // PSRAM: about 1 MB for all of a game's sounds.
    void* p = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (p != NULL) {
        return p;
    }
#endif
    return malloc(size);
}

// RIFF WAV, PCM, 8 bit unsigned or 16 bit signed, mono or stereo, any rate.
// Skip `n` bytes of a WAV chunk. False when the file has fewer left: a
// size from a broken file must not become a negative seek (an int of
// 2^31 or more), which would parse earlier bytes as a chunk again, and
// again.
static bool skip_bytes(SDL_RWops* src, uint32_t n)
{
    if (n == 0) {
        return true;
    }
    const int here = SDL_RWseek(src, 0, RW_SEEK_CUR);
    const int end  = SDL_RWseek(src, 0, RW_SEEK_END);
    if (here < 0 || end < here || n > (uint32_t)(end - here)) {
        return false;
    }
    return SDL_RWseek(src, here + (int)n, RW_SEEK_SET) >= 0;
}

static Mix_Chunk* load_wav(SDL_RWops* src)
{
    Uint8 head[12];
    if (SDL_RWread(src, head, 1, 12) != 12) {
        set_error("Short sound file");
        return NULL;
    }
    if (memcmp(head, "RIFF", 4) != 0 || memcmp(head + 8, "WAVE", 4) != 0) {
        set_error("Unrecognized sound file type");
        return NULL;
    }

    bool     have_fmt = false;
    uint16_t channels_in = 0, bits = 0;
    uint32_t freq = 0;
    for (;;) {
        Uint8 ch[8];
        if (SDL_RWread(src, ch, 1, 8) != 8) {
            set_error("WAV file has no data chunk");
            return NULL;
        }
        const uint32_t size = le32(ch + 4);
        if (memcmp(ch, "fmt ", 4) == 0) {
            Uint8 fmt[16];
            if (size < 16 || SDL_RWread(src, fmt, 1, 16) != 16) {
                set_error("Bad WAV fmt chunk");
                return NULL;
            }
            const uint16_t tag = le16(fmt);
            channels_in        = le16(fmt + 2);
            freq               = le32(fmt + 4);
            bits               = le16(fmt + 14);
            if (tag != 1 || (bits != 8 && bits != 16) || channels_in < 1 || channels_in > 2 || freq == 0 ||
                freq > 192000) {
                set_error("Unsupported WAV: format %u, %u bit, %u channels, %u Hz", (unsigned)tag, (unsigned)bits,
                          (unsigned)channels_in, (unsigned)freq);
                return NULL;
            }
            have_fmt = true;
            const uint32_t rest = size - 16 + (size & 1);
            if (!skip_bytes(src, rest)) {
                set_error("Bad WAV fmt chunk");
                return NULL;
            }
        } else if (memcmp(ch, "data", 4) == 0) {
            if (!have_fmt) {
                set_error("WAV data before fmt");
                return NULL;
            }
            // Trust the bytes that are there over the size field.
            const int here = SDL_RWseek(src, 0, RW_SEEK_CUR);
            const int end  = SDL_RWseek(src, 0, RW_SEEK_END);
            if (here < 0 || end < here || SDL_RWseek(src, here, RW_SEEK_SET) < 0) {
                set_error("Cannot seek in sound file");
                return NULL;
            }
            uint32_t len = size;
            if (len > (uint32_t)(end - here)) {
                len = (uint32_t)(end - here);
            }
            const uint32_t fb = (uint32_t)channels_in * (bits / 8);
            len -= len % fb;
            if (len == 0) {
                set_error("WAV file has no samples");
                return NULL;
            }
            Mix_Chunk* chunk = (Mix_Chunk*)malloc(sizeof(Mix_Chunk));
            Uint8*     buf   = (Uint8*)alloc_samples(len);
            if (chunk == NULL || buf == NULL) {
                free(chunk);
                free(buf);
                set_error("Out of memory");
                return NULL;
            }
            if (SDL_RWread(src, buf, 1, (int)len) != (int)len) {
                free(chunk);
                free(buf);
                set_error("Short sound file");
                return NULL;
            }
#if SDL_BYTEORDER == SDL_BIG_ENDIAN
            if (bits == 16) {
                for (uint32_t i = 0; i + 1 < len; i += 2) {
                    const Uint8 t = buf[i];
                    buf[i]        = buf[i + 1];
                    buf[i + 1]    = t;
                }
            }
#endif
            chunk->allocated = 1;
            chunk->abuf      = buf;
            chunk->alen      = len;
            chunk->volume    = MIX_MAX_VOLUME;
            chunk->bits      = (Uint8)bits;
            chunk->channels  = (Uint8)channels_in;
            chunk->frames    = len / fb;
            chunk->freq      = freq;
            return chunk;
        } else {
            const uint32_t skip = size + (size & 1);
            if (!skip_bytes(src, skip)) {
                set_error("Bad WAV chunk");
                return NULL;
            }
        }
    }
}

Mix_Chunk* Mix_LoadWAV_RW(SDL_RWops* src, int freesrc)
{
    if (src == NULL) {
        // SDL_RWFromFile() has set the error.
        return NULL;
    }
    Mix_Chunk* chunk = load_wav(src);
    if (freesrc) {
        SDL_RWclose(src);
    }
    return chunk;
}

void Mix_FreeChunk(Mix_Chunk* chunk)
{
    if (chunk == NULL) {
        return;
    }
    SDL_LockAudio();
    for (int i = 0; i < num_channels; i++) {
        if (channels[i].chunk == chunk) {
            channels[i].active = false;
            channels[i].loops  = 0;
            channels[i].chunk  = NULL;
        }
    }
    SDL_UnlockAudio();
    if (chunk->allocated) {
        free(chunk->abuf);
    }
    free(chunk);
}

int Mix_VolumeChunk(Mix_Chunk* chunk, int volume)
{
    if (chunk == NULL) {
        return -1;
    }
    const int prev = chunk->volume;
    if (volume >= 0) {
        chunk->volume = (Uint8)((volume > MIX_MAX_VOLUME) ? MIX_MAX_VOLUME : volume);
    }
    return prev;
}

// ---------------------------------------------------------------------------
// Channels

static int start_channel(int which, Mix_Chunk* chunk, int loops, int fade_ms, int ticks)
{
    if (chunk == NULL) {
        set_error("Tried to play a NULL chunk");
        return -1;
    }
    if (chunk->frames == 0) {
        set_error("Tried to play a chunk with a bad frame");
        return -1;
    }
    if (!audio_opened) {
        set_error("Audio device hasn't been opened");
        return -1;
    }
    SDL_LockAudio();
    if (which == -1) {
        int i;
        for (i = reserved_channels; i < num_channels; i++) {
            if (!channels[i].active) {
                break;
            }
        }
        which = (i < num_channels) ? i : -1;
        if (which == -1) {
            set_error("No free channels available");
        }
    } else if (!valid_channel(which)) {
        set_error("Invalid channel %d", which);
        which = -1;
    }
    if (which >= 0) {
        channel_t*   c   = &channels[which];
        const Uint32 now = SDL_GetTicks();
        if (c->active) {
            done_playing(which);
        }
        // Volume and group stay: the game sets them once per channel.
        if (c->fading != MIX_NO_FADING) {
            c->volume = c->fade_volume_reset;
        }
        c->chunk      = chunk;
        c->idx        = 0;
        c->frac       = 0;
        c->step       = (uint32_t)(((uint64_t)chunk->freq << 16) / (uint32_t)mixer.freq);
        c->loops      = loops;
        c->paused     = 0;
        c->fading     = MIX_NO_FADING;
        c->start_time = now;
        c->expire     = (ticks > 0) ? now + (Uint32)ticks : 0;
        if (fade_ms > 0) {
            c->fade_volume_reset = c->volume;
            c->fade_volume       = c->volume;
            c->volume            = 0;
            c->fade_length       = (Uint32)fade_ms;
            c->ticks_fade        = now;
            c->fading            = MIX_FADING_IN;
        }
        c->active = true;
    }
    SDL_UnlockAudio();
    return which;
}

int Mix_PlayChannelTimed(int which, Mix_Chunk* chunk, int loops, int ticks)
{
    return start_channel(which, chunk, loops, 0, ticks);
}

int Mix_FadeInChannelTimed(int which, Mix_Chunk* chunk, int loops, int ms, int ticks)
{
    return start_channel(which, chunk, loops, ms > 0 ? ms : 1, ticks);
}

int Mix_Volume(int which, int volume)
{
    int prev = 0;
    SDL_LockAudio();
    if (which == -1) {
        for (int i = 0; i < num_channels; i++) {
            prev += Mix_Volume(i, volume);
        }
        if (num_channels > 0) {
            prev /= num_channels;
        }
    } else if (valid_channel(which)) {
        prev = channels[which].volume;
        if (volume >= 0) {
            channels[which].volume = (volume > MIX_MAX_VOLUME) ? MIX_MAX_VOLUME : volume;
        }
    }
    SDL_UnlockAudio();
    return prev;
}

int Mix_HaltChannel(int which)
{
    if (which == -1) {
        for (int i = 0; i < num_channels; i++) {
            Mix_HaltChannel(i);
        }
    } else if (valid_channel(which)) {
        SDL_LockAudio();
        channel_t* c = &channels[which];
        if (c->active) {
            done_playing(which);
            c->active = false;
            c->loops  = 0;
        }
        c->expire = 0;
        if (c->fading != MIX_NO_FADING) {
            c->volume = c->fade_volume_reset;
        }
        c->fading = MIX_NO_FADING;
        SDL_UnlockAudio();
    }
    return 0;
}

int Mix_HaltGroup(int tag)
{
    for (int i = 0; i < num_channels; i++) {
        if (channels[i].tag == tag) {
            Mix_HaltChannel(i);
        }
    }
    return 0;
}

int Mix_ExpireChannel(int which, int ticks)
{
    int status = 0;
    if (which == -1) {
        for (int i = 0; i < num_channels; i++) {
            status += Mix_ExpireChannel(i, ticks);
        }
    } else if (valid_channel(which)) {
        SDL_LockAudio();
        channels[which].expire = (ticks > 0) ? SDL_GetTicks() + (Uint32)ticks : 0;
        SDL_UnlockAudio();
        status++;
    }
    return status;
}

int Mix_FadeOutChannel(int which, int ms)
{
    int status = 0;
    if (!audio_opened) {
        return 0;
    }
    if (which == -1) {
        for (int i = 0; i < num_channels; i++) {
            status += Mix_FadeOutChannel(i, ms);
        }
    } else if (valid_channel(which)) {
        SDL_LockAudio();
        channel_t* c = &channels[which];
        if (c->active && c->volume > 0 && c->fading != MIX_FADING_OUT) {
            c->fade_volume = c->volume;
            c->fade_length = (ms > 0) ? (Uint32)ms : 0;
            c->ticks_fade  = SDL_GetTicks();
            if (c->fading == MIX_NO_FADING) {
                c->fade_volume_reset = c->volume;
            }
            c->fading = MIX_FADING_OUT;
            status++;
        }
        SDL_UnlockAudio();
    }
    return status;
}

int Mix_FadeOutGroup(int tag, int ms)
{
    int status = 0;
    for (int i = 0; i < num_channels; i++) {
        if (channels[i].tag == tag) {
            status += Mix_FadeOutChannel(i, ms);
        }
    }
    return status;
}

Mix_Fading Mix_FadingChannel(int which)
{
    return valid_channel(which) ? channels[which].fading : MIX_NO_FADING;
}

void Mix_Pause(int which)
{
    const Uint32 now = SDL_GetTicks();
    SDL_LockAudio();
    for (int i = 0; i < num_channels; i++) {
        if ((which == -1 || which == i) && channels[i].active) {
            channels[i].paused = now ? now : 1;
        }
    }
    SDL_UnlockAudio();
}

void Mix_Resume(int which)
{
    const Uint32 now = SDL_GetTicks();
    SDL_LockAudio();
    for (int i = 0; i < num_channels; i++) {
        channel_t* c = &channels[i];
        if ((which == -1 || which == i) && c->active && c->paused) {
            if (c->expire > 0) {
                c->expire += now - c->paused;
            }
            c->paused = 0;
        }
    }
    SDL_UnlockAudio();
}

int Mix_Paused(int which)
{
    int status = 0;
    SDL_LockAudio();
    for (int i = 0; i < num_channels; i++) {
        if ((which < 0 || which == i) && channels[i].paused) {
            status++;
        }
    }
    SDL_UnlockAudio();
    return status;
}

int Mix_Playing(int which)
{
    int status = 0;
    SDL_LockAudio();
    for (int i = 0; i < num_channels; i++) {
        if ((which == -1 || which == i) && channels[i].active) {
            status++;
        }
    }
    SDL_UnlockAudio();
    return status;
}

Mix_Chunk* Mix_GetChunk(int which)
{
    return valid_channel(which) ? channels[which].chunk : NULL;
}

void Mix_ChannelFinished(void (*channel_finished)(int channel))
{
    SDL_LockAudio();
    channel_done_callback = channel_finished;
    SDL_UnlockAudio();
}

// ---------------------------------------------------------------------------
// Groups

int Mix_GroupChannel(int which, int tag)
{
    if (!valid_channel(which)) {
        return 0;
    }
    SDL_LockAudio();
    channels[which].tag = tag;
    SDL_UnlockAudio();
    return 1;
}

int Mix_GroupChannels(int from, int to, int tag)
{
    int status = 0;
    for (; from <= to; from++) {
        status += Mix_GroupChannel(from, tag);
    }
    return status;
}

int Mix_GroupAvailable(int tag)
{
    int found = -1;
    SDL_LockAudio();
    for (int i = 0; i < num_channels; i++) {
        if ((tag == -1 || tag == channels[i].tag) && !channels[i].active) {
            found = i;
            break;
        }
    }
    SDL_UnlockAudio();
    return found;
}

int Mix_GroupCount(int tag)
{
    int count = 0;
    for (int i = 0; i < num_channels; i++) {
        if (tag == -1 || channels[i].tag == tag) {
            count++;
        }
    }
    return count;
}

int Mix_GroupOldest(int tag)
{
    int    chan    = -1;
    Uint32 mintime = SDL_GetTicks();
    SDL_LockAudio();
    for (int i = 0; i < num_channels; i++) {
        const channel_t* c = &channels[i];
        if ((tag == -1 || c->tag == tag) && c->active && c->start_time <= mintime) {
            mintime = c->start_time;
            chan    = i;
        }
    }
    SDL_UnlockAudio();
    return chan;
}

int Mix_GroupNewer(int tag)
{
    int    chan    = -1;
    Uint32 maxtime = 0;
    SDL_LockAudio();
    for (int i = 0; i < num_channels; i++) {
        const channel_t* c = &channels[i];
        if ((tag == -1 || c->tag == tag) && c->active && c->start_time >= maxtime) {
            maxtime = c->start_time;
            chan    = i;
        }
    }
    SDL_UnlockAudio();
    return chan;
}

// ---------------------------------------------------------------------------
// Panning and position (SDL_mixer's effect_position.c, in integers)

int Mix_SetPanning(int which, Uint8 left, Uint8 right)
{
    if (!valid_channel(which)) {
        set_error("Invalid channel number");
        return 0;
    }
    if (mixer.channels != 2) {
        return 1;  // a no-op in mono, as in SDL_mixer
    }
    SDL_LockAudio();
    channels[which].left  = left;
    channels[which].right = right;
    SDL_UnlockAudio();
    return 1;
}

int Mix_SetDistance(int which, Uint8 distance)
{
    if (!valid_channel(which)) {
        set_error("Invalid channel number");
        return 0;
    }
    SDL_LockAudio();
    channels[which].distance = (Uint8)(255 - distance);
    SDL_UnlockAudio();
    return 1;
}

int Mix_SetPosition(int which, Sint16 angle, Uint8 distance)
{
    if (!valid_channel(which)) {
        set_error("Invalid channel number");
        return 0;
    }
    int a = angle % 360;
    if (a < 0) {
        a += 360;
    }
    SDL_LockAudio();
    channel_t* c = &channels[which];
    if (a == 0 && distance == 0) {
        clear_position(c);  // SDL_mixer removes the effect
        SDL_UnlockAudio();
        return 1;
    }
    // Only the side away from the sound is turned down: 0 is ahead, 90
    // right, 180 behind, 270 left. SDL_mixer's amplitudes, without its
    // exchange of the sides over 180 (see the top of this file).
    int left = 255, right = 255;
    if (a < 90) {
        left = 255 - (255 * a) / 89;
    } else if (a < 180) {
        left = (255 * (a - 90)) / 89;
    } else if (a < 270) {
        right = 255 - (255 * (a - 180)) / 89;
    } else {
        right = (255 * (a - 270)) / 89;
    }
    c->left     = (Uint8)(left < 0 ? 0 : (left > 255 ? 255 : left));
    c->right    = (Uint8)(right < 0 ? 0 : (right > 255 ? 255 : right));
    c->distance = (Uint8)(255 - distance);
    SDL_UnlockAudio();
    return 1;
}

// ---------------------------------------------------------------------------
// Music: only the hook. No decoders.

void Mix_HookMusic(void (*mix_func)(void* udata, Uint8* stream, int len), void* arg)
{
    SDL_LockAudio();
    music_hook = mix_func;
    music_arg  = (mix_func != NULL) ? arg : NULL;
    SDL_UnlockAudio();
}

void* Mix_GetMusicHookData(void)
{
    return music_arg;
}

void Mix_HookMusicFinished(void (*music_finished)(void))
{
    SDL_LockAudio();
    music_finished_hook = music_finished;
    SDL_UnlockAudio();
}

int Mix_VolumeMusic(int volume)
{
    const int prev = music_volume;
    if (volume >= 0) {
        // Kept for the game to read back; the hook's output is not scaled.
        music_volume = (volume > MIX_MAX_VOLUME) ? MIX_MAX_VOLUME : volume;
    }
    return prev;
}

Mix_Music* Mix_LoadMUS(const char* file)
{
    (void)file;
    set_error("No music decoders on this device");
    return NULL;
}

Mix_Music* Mix_LoadMUS_RW(SDL_RWops* rw)
{
    (void)rw;
    set_error("No music decoders on this device");
    return NULL;
}

Mix_Music* Mix_LoadMUSType_RW(SDL_RWops* rw, Mix_MusicType type, int freesrc)
{
    (void)type;
    if (rw != NULL && freesrc) {
        SDL_RWclose(rw);
    }
    set_error("No music decoders on this device");
    return NULL;
}

void Mix_FreeMusic(Mix_Music* music)
{
    (void)music;
}

Mix_MusicType Mix_GetMusicType(const Mix_Music* music)
{
    (void)music;
    return MUS_NONE;
}

int Mix_PlayMusic(Mix_Music* music, int loops)
{
    (void)music;
    (void)loops;
    set_error("No music decoders on this device");
    return -1;
}

int Mix_FadeInMusic(Mix_Music* music, int loops, int ms)
{
    (void)ms;
    return Mix_PlayMusic(music, loops);
}

// No music plays, so the finished hook never runs (as SDL_mixer with no
// music playing).
int Mix_HaltMusic(void)
{
    return 0;
}

int Mix_FadeOutMusic(int ms)
{
    (void)ms;
    return 0;
}

Mix_Fading Mix_FadingMusic(void)
{
    return MIX_NO_FADING;
}

// As in SDL_mixer, pausing the music does not stop the hook.
void Mix_PauseMusic(void)
{
    music_paused = true;
}

void Mix_ResumeMusic(void)
{
    music_paused = false;
}

void Mix_RewindMusic(void) {}

int Mix_PausedMusic(void)
{
    return music_paused ? 1 : 0;
}

int Mix_PlayingMusic(void)
{
    return 0;
}
