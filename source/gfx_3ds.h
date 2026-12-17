// 3DS-only side of the drawing layer.
#pragma once
#include <stdbool.h>

void gfx3ds_init(void);
void gfx3ds_exit(void);
void gfx3ds_frame(void);     // after C3D_FrameBegin
void gfx3ds_frame_end(void); // before C3D_FrameEnd
// After C2D_SceneBegin: turn the scene on its side so the app can draw in portrait. `long_side`
// is the screen's width in its normal orientation (400 top, 320 bottom).
void gfx3ds_portrait(float long_side, bool lefty);
