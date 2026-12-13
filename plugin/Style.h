#pragma once
#include <juce_audio_utils/juce_audio_utils.h>

// 画面の色と文字。見た目を変えるときはここを直す
namespace style {
inline const juce::Colour back{0xff24262b}, panel{0xff2e3138}, graphBack{0xff1a1c20}, grid{0xff25282e}, gridStrong{0xff3d424c},
    text{0xffe6e7ea}, dim{0xffa2a7b1}, source{0xff8f96a3}, accent{0xffff9a3c}, track{0xff454a55}, warn{0xffffd27a},
    ready{0xff4fae6e}, waiting{0xff4a7fc4}, changed{0xffd9534f};
inline juce::Font font(float size, bool bold = false) {
  return juce::Font(juce::FontOptions("Yu Gothic UI", size, bold ? juce::Font::bold : juce::Font::plain));
}
} // namespace style
