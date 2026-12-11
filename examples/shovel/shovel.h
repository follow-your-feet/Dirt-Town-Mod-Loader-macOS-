// The shovel's state, shared by shovel.c (the ground, clicks) and shovel_ui.cpp (keys, slot 9, settings).
#pragma once
#include "macloader.h"

#ifdef __cplusplus
extern "C" {
#endif

extern volatile int shovel_on;      // in hand
extern volatile int shovel_foot;    // the local player is on foot
extern volatile int shovel_mouse_free;   // no game window wants the mouse: a click is the shovel's
extern volatile float shovel_load;  // m3 on the shovel
extern char shovel_dir[1024];       // the mod's folder: shovel.toml, assets/
void shovel_hands_free(void);       // presses the game's "no tool" key (1), so the game's tool is put away
void shovel_ui_frame(void);         // shovel_ui.cpp: keys, slot 9, settings card; each frame

#ifdef __cplusplus
}
#endif
