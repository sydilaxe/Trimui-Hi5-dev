/* Self-update (brickio's appupdate): HI5's release, its package for this device, and the files that are the player's. */
#pragma once
#include "appupdate.h"

#ifdef HI5_BRICKPRO
#define HI5_DEVICE "brickpro"
#else
#define HI5_DEVICE "brick"
#endif
extern const UpdateApp hi5_release;
