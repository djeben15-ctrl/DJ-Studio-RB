#pragma once
#include <juce_core/juce_core.h>
#include "MixxxIdentityCore.h"

namespace rbmixxx
{
struct NowPlaying
{
    std::string info;
    Identity identity;
    bool running = false, databaseFound = false;
};
NowPlaying readNowPlaying(const std::string& cachedInfo, const Identity& cachedIdentity);
}
