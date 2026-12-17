#pragma once
#include <juce_core/juce_core.h>
#include <array>

namespace rblegacy
{
struct DeckView
{
    juce::String filename;
    bool playing = false;
    bool hasPlayButton = false;
};
struct Snapshot
{
    bool running = false;
    bool readable = false;
    std::array<DeckView, 2> decks;
};
bool permissionGranted();
void requestPermission();
Snapshot readDJStudio();
}
