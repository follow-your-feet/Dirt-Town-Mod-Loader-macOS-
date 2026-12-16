// Site fields and unslid column functions shared by the shovel and autopilot.
// The map moved inside the site and the page vectors moved inside the map.
#pragma once
#include "macloader.h"

#define G_MAP     ML_GAME_VALUE(0x3700, 0x3720)
#define G_CELL    ML_GAME_VALUE(0x37b4, 0x37bc)   // float, metres
#define G_W       ML_GAME_VALUE(0x37a4, 0x37ac)   // int cells
#define G_H       ML_GAME_VALUE(0x37a8, 0x37b0)
#define G_X0      ML_GAME_VALUE(0x37c4, 0x37cc)   // first cell in x and z
#define G_Z0      ML_GAME_VALUE(0x37c8, 0x37d0)
#define G_STRIDE  ML_GAME_VALUE(0x37ac, 0x37b4)   // stacked columns: blocks of 32 x 32 cells
#define G_PTAB    ML_GAME_VALUE(0x3908, 0x3950)
#define G_PAGES   ML_GAME_VALUE(0x3940, 0x3988)

#define COL_FIND   ML_GAME_VALUE(0x1005fe504, 0x10063ea8c)   // ColRef find(Map*, u32 cell, float below)
#define COL_GROUND ML_GAME_VALUE(0x1005f1a14, 0x10062ff84)   // Col *ground(Map*, u64 id)
