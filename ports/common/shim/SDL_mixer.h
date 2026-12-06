/*
 * SDL_mixer.h - minimal SDL_mixer 1.2 compatible API for the ports of
 * Meritous.  Sound effects are mixed in software and music modules are
 * played with libxmp-lite (ports/common/shim/mixer.c).
 */
#ifndef MERITOUS_PORT_SDL_MIXER_H
#define MERITOUS_PORT_SDL_MIXER_H

#include "SDL.h"

#define AUDIO_U8  0x0008
#define AUDIO_S16 0x8010
#define MIX_MAX_VOLUME 128

typedef struct Mix_Chunk Mix_Chunk;
typedef struct Mix_Music Mix_Music;

int  Mix_OpenAudio(int frequency, Uint16 format, int channels, int chunksize);
void Mix_CloseAudio(void);
int  Mix_AllocateChannels(int numchans);

Mix_Chunk *Mix_LoadWAV(const char *file);
void Mix_FreeChunk(Mix_Chunk *chunk);
int  Mix_PlayChannel(int channel, Mix_Chunk *chunk, int loops);
int  Mix_HaltChannel(int channel);
int  Mix_Playing(int channel);
int  Mix_Volume(int channel, int volume);

Mix_Music *Mix_LoadMUS(const char *file);
void Mix_FreeMusic(Mix_Music *music);
int  Mix_PlayMusic(Mix_Music *music, int loops);
int  Mix_HaltMusic(void);
void Mix_PauseMusic(void);
void Mix_ResumeMusic(void);
int  Mix_VolumeMusic(int volume);

#endif
