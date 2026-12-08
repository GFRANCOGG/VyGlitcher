#ifndef VIDEO_H
#define VIDEO_H

#include "raylib.h"
#include <stdbool.h>

typedef enum {
    VIDEO_SOURCE_NONE = 0,
    VIDEO_SOURCE_FILE,
    VIDEO_SOURCE_CAMERA
} VideoSourceMode;

void video_init(void);
void video_close(void);

bool video_open_file(const char *filePath);
bool video_start_camera(int deviceIndex);
bool video_cycle_camera(void);
void video_stop(void);

VideoSourceMode video_get_mode(void);
bool video_is_active(void);
void video_toggle_pause(void);
bool video_is_paused(void);
const char *video_get_active_label(void);

bool video_fetch_frame(Color **outPixels, int *outW, int *outH, float dt);

#endif