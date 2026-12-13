#pragma once
#include <juce_audio_utils/juce_audio_utils.h>

#include "skulpit/LatencyProfile.h"
#include "skulpit/Types.h"

// パラメータの ID。DAW のプロジェクトに保存されるので、以後変えないこと
namespace ids {
inline constexpr const char *shiftMode = "shiftMode", *formantFollow = "formantFollow", *formantShift = "formantShift",
                            *voiceStrength = "voiceStrength", *keepInflection = "keepInflection", *retune = "retune",
                            *octave = "octave", *noMidi = "noMidi", *scaleRoot = "scaleRoot", *scaleType = "scaleType",
                            *bendRange = "bendRange", *voiceGain = "voiceGain", *residualGain = "residualGain",
                            *limiter = "limiter", *bypass = "bypass", *latencyMode = "latencyMode", *overlap = "overlap",
                            *vibrato = "vibrato", *vibratoRate = "vibratoRate", *vibratoDelay = "vibratoDelay", *scoop = "scoop",
                            *scoopTime = "scoopTime", *sibilance = "sibilance",
                            *cacheMode = "cacheMode", *cacheGap = "cacheGap";
}

juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
skulpit::LatencyMode readLatencyMode(const juce::AudioProcessorValueTreeState&);
enum class CacheMode { Off, Record, Play };
CacheMode readCacheMode(const juce::AudioProcessorValueTreeState&);
bool readGapSilent(const juce::AudioProcessorValueTreeState&);  // キャッシュが無い所を無音にするか
skulpit::Params readParams(const juce::AudioProcessorValueTreeState&);  // 音声スレッドから呼んでよい
