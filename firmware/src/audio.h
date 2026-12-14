#pragma once

#include <stdbool.h>

typedef enum {
    CUE_NONE = 0,
    CUE_DONE,
    CUE_APPROVAL,
    CUE_QUESTION,
    CUE_ERROR,
    CUE_ACK,
} audio_cue_t;

/* Bring up I2C, I2S and the ES8311 codec, then enable the speaker PA. */
void audio_init(void);

/* Queue a cue. Non-blocking; ignored while muted (except CUE_ACK). */
void audio_play(audio_cue_t cue);

void audio_set_muted(bool muted);
bool audio_muted(void);
