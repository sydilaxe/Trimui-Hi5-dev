#include "update.h"

#include <string.h>

#include "engine.h"

/* the song and what is saved beside it, the songs kept by name, the log, the recordings */
static int mine(const char *rel, int exists)
{
    (void)exists;
    return !strncmp(rel, "hi5.sav", 7) || !strcmp(rel, "log.txt") || !strncmp(rel, "rec/", 4) || !strncmp(rel, "songs/", 6);
}

const UpdateApp hi5_release = {
    .repo = "sydilaxe/Trimui-Hi5-dev",
    .version = HI5_VERSION,
    .asset = "HI5-mustardos-" HI5_DEVICE ".muxapp",
    .folder = "HI5/",
    .binary = "hi5",
    .api_env = "HI5_UPDATE_API",
    .mine = mine,
};
