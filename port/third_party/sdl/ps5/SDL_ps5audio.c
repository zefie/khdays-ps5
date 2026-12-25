/* SDL3 audio on the PS5: sceAudioOut's main port, 48000 Hz, whose output call waits for the buffer
 * before. After the SDL2 backend of ps5-payload-dev/SDL (zlib licence, as SDL). An altered source,
 * not part of SDL as released. */
#include "SDL_internal.h"

#ifdef SDL_AUDIO_DRIVER_PS5

#include "../SDL_sysaudio.h"

#define PORT_MAIN 0
#define USER_SYSTEM 0xff
#define FORMAT_S16_MONO 0
#define FORMAT_S16_STEREO 1
#define FORMAT_FLOAT_MONO 3
#define FORMAT_FLOAT_STEREO 4

Sint32 sceAudioOutInit(void);
Sint32 sceAudioOutOpen(Sint32 user, Sint32 type, Sint32 index, Uint32 length, Uint32 rate, Uint32 format);
Sint32 sceAudioOutOutput(Sint32 handle, const void *samples);
Sint32 sceAudioOutClose(Sint32 handle);

struct SDL_PrivateAudioData
{
    Sint32 handle;
    Uint8 *buffer;
};

static bool PS5AUDIO_OpenDevice(SDL_AudioDevice *device)
{
    const bool is_float = SDL_AUDIO_ISFLOAT(device->spec.format);
    const int frames = SDL_clamp(device->sample_frames, 256, 2048);
    Uint32 format;

    device->hidden = (struct SDL_PrivateAudioData *)SDL_calloc(1, sizeof(*device->hidden));
    if (!device->hidden) {
        return false;
    }
    device->hidden->handle = -1;
    device->spec.format = is_float ? SDL_AUDIO_F32LE : SDL_AUDIO_S16LE;
    device->spec.channels = device->spec.channels == 1 ? 1 : 2;
    device->spec.freq = 48000;
    device->sample_frames = frames / 256 * 256; /* the port takes multiples of 256 */
    SDL_UpdatedAudioDeviceFormat(device);
    if (is_float) {
        format = device->spec.channels == 1 ? FORMAT_FLOAT_MONO : FORMAT_FLOAT_STEREO;
    } else {
        format = device->spec.channels == 1 ? FORMAT_S16_MONO : FORMAT_S16_STEREO;
    }
    device->hidden->buffer = (Uint8 *)SDL_calloc(1, device->buffer_size);
    if (!device->hidden->buffer) {
        return false;
    }
    device->hidden->handle =
        sceAudioOutOpen(USER_SYSTEM, PORT_MAIN, 0, (Uint32)device->sample_frames, 48000, format);
    if (device->hidden->handle < 1) {
        return SDL_SetError("sceAudioOutOpen: 0x%08x", (unsigned)device->hidden->handle);
    }
    return true;
}

static bool PS5AUDIO_PlayDevice(SDL_AudioDevice *device, const Uint8 *buffer, int length)
{
    return sceAudioOutOutput(device->hidden->handle, buffer) >= 0;
}

static Uint8 *PS5AUDIO_GetDeviceBuf(SDL_AudioDevice *device, int *size)
{
    return device->hidden->buffer;
}

static void PS5AUDIO_CloseDevice(SDL_AudioDevice *device)
{
    if (device->hidden) {
        if (device->hidden->handle >= 1) {
            sceAudioOutOutput(device->hidden->handle, NULL); /* waits for what still plays from the buffer */
            sceAudioOutClose(device->hidden->handle);
        }
        SDL_free(device->hidden->buffer);
        SDL_free(device->hidden);
        device->hidden = NULL;
    }
}

static bool PS5AUDIO_Init(SDL_AudioDriverImpl *impl)
{
    static bool ready;
    if (!ready) {
        const Sint32 error = sceAudioOutInit();
        if (error < 0 && (Uint32)error != 0x8026000eu) { /* already made ready is no error */
            return SDL_SetError("sceAudioOutInit: 0x%08x", (unsigned)error);
        }
        ready = true;
    }
    impl->OpenDevice = PS5AUDIO_OpenDevice;
    impl->PlayDevice = PS5AUDIO_PlayDevice;
    impl->GetDeviceBuf = PS5AUDIO_GetDeviceBuf;
    impl->CloseDevice = PS5AUDIO_CloseDevice;
    impl->OnlyHasDefaultPlaybackDevice = true;
    return true;
}

AudioBootStrap PS5AUDIO_bootstrap = { "ps5", "PS5 audio driver", PS5AUDIO_Init, false, false };

#endif /* SDL_AUDIO_DRIVER_PS5 */
