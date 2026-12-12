#pragma once
#include <juce_audio_utils/juce_audio_utils.h>

#include "skulpit/Types.h"

// パラメータの ID。DAW のプロジェクトに保存されるので、以後変えないこと
namespace ids {
inline constexpr const char *shiftMode = "shiftMode", *formantFollow = "formantFollow", *formantShift = "formantShift",
                            *voiceStrength = "voiceStrength", *keepInflection = "keepInflection", *retune = "retune",
                            *octave = "octave", *noMidi = "noMidi", *scaleRoot = "scaleRoot", *scaleType = "scaleType",
                            *bendRange = "bendRange", *voiceGain = "voiceGain", *residualGain = "residualGain",
                            *limiter = "limiter", *bypass = "bypass";
}

juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
skulpit::Params readParams(const juce::AudioProcessorValueTreeState&);  // 音声スレッドから呼んでよい
