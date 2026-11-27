#pragma once
#include <juce_audio_utils/juce_audio_utils.h>

namespace dc
{
// Los seis elementos que detecta el plugin (el orden es el de los carriles del mapa MIDI)
enum DrumType { Kick = 0, Snare, Clap, Hat, OpenHat, Perc, NumTypes };

inline const char* drumName (int t)  { static const char* n[] = { "Kick", "Snare", "Clap", "Hat", "Open Hat", "Perc" }; return n[t]; }
inline const char* noteName (int t)  { static const char* n[] = { "C1", "D1", "D#1", "F#1", "A#1", "A1" }; return n[t]; }
inline int drumNote (int t)          { static const int n[] = { 36, 38, 39, 42, 46, 45 }; return n[t]; }
inline juce::Colour drumColour (int t)
{
    static const juce::uint32 c[] = { 0xffff6b35, 0xfff5b83d, 0xffff4fa3, 0xff2fd0e8, 0xff5b7cfa, 0xff4cd98a };
    return juce::Colour (c[t]);
}
}
