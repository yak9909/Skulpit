#include "PluginEditor.h"

#include "Parameters.h"
#include "Style.h"

namespace {
juce::String u8(const char* s) { return juce::String::fromUTF8(s); }
} // namespace

SkulpitEditor::Look::Look() {
  setColour(juce::Label::textColourId, style::text);
  setColour(juce::ComboBox::backgroundColourId, style::graphBack);
  setColour(juce::ComboBox::outlineColourId, style::track);
  setColour(juce::ComboBox::textColourId, style::text);
  setColour(juce::ComboBox::arrowColourId, style::dim);
  setColour(juce::PopupMenu::backgroundColourId, style::panel);
  setColour(juce::PopupMenu::textColourId, style::text);
  setColour(juce::PopupMenu::highlightedBackgroundColourId, style::accent);
  setColour(juce::PopupMenu::highlightedTextColourId, style::graphBack);
  setColour(juce::TextButton::buttonColourId, style::track);
  setColour(juce::TextButton::textColourOffId, style::text);
  setColour(juce::TooltipWindow::backgroundColourId, style::graphBack);
  setColour(juce::TooltipWindow::textColourId, style::text);
  setColour(juce::TooltipWindow::outlineColourId, style::track);
  setDefaultSansSerifTypefaceName("Yu Gothic UI");
}
juce::Font SkulpitEditor::Look::getLabelFont(juce::Label& l) {
  return dynamic_cast<juce::Slider*>(l.getParentComponent()) ? style::font(14.f) : l.getFont();
}
juce::Font SkulpitEditor::Look::getComboBoxFont(juce::ComboBox&) { return style::font(14.f); }
juce::Font SkulpitEditor::Look::getTextButtonFont(juce::TextButton&, int) { return style::font(14.f); }
juce::Font SkulpitEditor::Look::getPopupMenuFont() { return style::font(15.f); }

void SkulpitEditor::Look::drawRotarySlider(juce::Graphics& g, int x, int y, int w, int h, float pos, float from, float to,
                                           juce::Slider& s) {
  const auto area = juce::Rectangle<int>(x, y, w, h).toFloat().reduced(4.f);
  const float radius = juce::jmin(area.getWidth(), area.getHeight()) / 2.f, angle = from + pos * (to - from);
  const auto centre = area.getCentre();
  const float alpha = s.isEnabled() ? 1.f : 0.35f;
  juce::Path track, value;
  track.addCentredArc(centre.x, centre.y, radius - 2.f, radius - 2.f, 0.f, from, to, true);
  g.setColour(style::track.withMultipliedAlpha(alpha));
  const juce::PathStrokeType stroke(4.f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded);
  g.strokePath(track, stroke);
  // マイナスもあるつまみは、0 の位置から塗る
  const double lowest = s.getMinimum();
  const float zero = lowest < 0.0 ? from + static_cast<float>(s.valueToProportionOfLength(0.0)) * (to - from) : from;
  value.addCentredArc(centre.x, centre.y, radius - 2.f, radius - 2.f, 0.f, juce::jmin(zero, angle), juce::jmax(zero, angle), true);
  g.setColour(style::accent.withMultipliedAlpha(alpha));
  g.strokePath(value, stroke);
  const auto tip = centre.getPointOnCircumference(radius - 9.f, angle);
  g.setColour(style::text.withMultipliedAlpha(alpha));
  g.drawLine({centre.getPointOnCircumference(radius * 0.3f, angle), tip}, 2.5f);
}

void SkulpitEditor::Look::drawToggleButton(juce::Graphics& g, juce::ToggleButton& b, bool, bool) {
  const auto area = b.getLocalBounds().toFloat();
  const juce::Rectangle<float> pill(0.f, area.getCentreY() - 9.f, 34.f, 18.f);
  const bool on = b.getToggleState();
  g.setColour(on ? style::accent : style::track);
  g.fillRoundedRectangle(pill, 9.f);
  g.setColour(on ? style::graphBack : style::text);
  g.fillEllipse(pill.withWidth(18.f).translated(on ? 16.f : 0.f, 0.f).reduced(3.f));
  g.setColour(style::text);
  g.setFont(style::font(14.f));
  g.drawText(b.getButtonText(), area.withTrimmedLeft(42.f), juce::Justification::centredLeft);
}

SkulpitEditor::Control& SkulpitEditor::make(const char* id, bool named) {
  auto& c = *controls_.emplace_back(std::make_unique<Control>());
  if (named) {
    c.name.setText(proc_.state.getParameter(id)->getName(64), juce::dontSendNotification);
    c.name.setFont(style::font(13.f));
    c.name.setColour(juce::Label::textColourId, style::dim);
    c.name.setJustificationType(juce::Justification::centred);
    c.name.setMinimumHorizontalScale(0.8f);
    addAndMakeVisible(c.name);
  }
  return c;
}

SkulpitEditor::Control& SkulpitEditor::knob(const char* id, const char* help) {
  auto& c = make(id, true);
  auto s = std::make_unique<juce::Slider>(juce::Slider::RotaryVerticalDrag, juce::Slider::TextBoxBelow);
  s->setColour(juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
  s->setColour(juce::Slider::textBoxTextColourId, style::text);
  s->setTextBoxStyle(juce::Slider::TextBoxBelow, false, 76, 18);
  s->setTooltip(u8(help));
  c.slider = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(proc_.state, id, *s);
  const auto unit = proc_.state.getParameter(id)->getLabel();
  s->setTextValueSuffix(unit.isEmpty() ? unit : " " + unit);
  s->setDoubleClickReturnValue(true, proc_.state.getParameter(id)->convertFrom0to1(proc_.state.getParameter(id)->getDefaultValue()));
  addAndMakeVisible(*s);
  c.part = std::move(s);
  return c;
}

SkulpitEditor::Control& SkulpitEditor::combo(const char* id, const char* help) {
  auto& c = make(id, true);
  auto b = std::make_unique<juce::ComboBox>();
  b->addItemList(proc_.state.getParameter(id)->getAllValueStrings(), 1);
  b->setTooltip(u8(help));
  c.combo = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(proc_.state, id, *b);
  addAndMakeVisible(*b);
  c.part = std::move(b);
  return c;
}

SkulpitEditor::Control& SkulpitEditor::toggle(const char* id, const char* help) {
  auto& c = make(id, false);
  auto b = std::make_unique<juce::ToggleButton>(proc_.state.getParameter(id)->getName(64));
  b->setTooltip(u8(help));
  c.button = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(proc_.state, id, *b);
  addAndMakeVisible(*b);
  c.part = std::move(b);
  return c;
}

SkulpitEditor::SkulpitEditor(SkulpitProcessor& p) : AudioProcessorEditor(p), proc_(p), strip_(p.cache()) {
  setLookAndFeel(&look_);
  octave_ = &knob(ids::octave, "合わせる高さ全体を、オクターブ単位でずらします。");
  retune_ = &knob(ids::retune, "高さが次の音へ移る速さです。0 にすると、一瞬で切り替わります。");
  inflection_ = &knob(ids::keepInflection, "元の声の上がり下がりをどれだけ残すかです。0 で平ら、100 で元の揺れのまま。");
  bend_ = &knob(ids::bendRange, "ピッチベンドをいっぱいに動かしたときに、高さが動く幅です。");
  noMidi_ = &combo(ids::noMidi, "MIDI ノートが鳴っていない間の動きです。「そのまま通す」なら元の音のままです。");
  overlap_ = &combo(ids::overlap, "ノートが同時に鳴っているとき、全部を和音で鳴らすか（6 音まで）、最後の音だけにするかです。");
  root_ = &combo(ids::scaleRoot, "音階の始まりの音です。");
  scale_ = &combo(ids::scaleType, "ノートがないとき、この音階のいちばん近い音に合わせます。");
  mode_ = &combo(ids::shiftMode, "高さの動かし方です。迷ったら「波を並べ直す」のままにしてください。");
  follow_ = &knob(ids::formantFollow, "声の質感を、高さと一緒に動かす割合です。0 で元の声の質感のまま。");
  shift_ = &knob(ids::formantShift, "声の質感だけを上下させます。下げると太く、上げると細く聞こえます。");
  strength_ = &knob(ids::voiceStrength, "どこまでを声として動かすかです。元の声が残るときは上げ、サ行や雑音まで動くときは下げます。");
  voice_ = &knob(ids::voiceGain, "高さを動かした声の音量です。");
  rest_ = &knob(ids::residualGain, "動かさない音（サ行・息・雑音）の音量です。");
  sibilance_ = &knob(ids::sibilance, "サ行など、高い「シー」という音だけの音量です。「声以外の音量」に重ねて効きます。");
  vibrato_ = &knob(ids::vibrato, "伸ばした音を揺らす深さです。0 で揺らしません。");
  vibratoRate_ = &knob(ids::vibratoRate, "1 秒に何回揺らすかです。");
  vibratoDelay_ = &knob(ids::vibratoDelay, "ノートの中で声が始まってから、揺れ始めるまでの時間です。");
  scoop_ = &knob(ids::scoop, "ノートの頭を、この分だけ低い音から始めて、目標まですくい上げます。0 で使いません。");
  scoopTime_ = &knob(ids::scoopTime, "すくい上げるのにかける時間です。");
  limiter_ = &toggle(ids::limiter, "動かした声が大きくなりすぎて割れるのを防ぎます。");
  bypass_ = &toggle(ids::bypass, "補正せず、元の音をそのまま出します。");

  latency_ = &combo(ids::latencyMode, "操作してから音に出るまでの時間です。編集中は短く、仕上げと書き出しは「高品質」がおすすめです。");

  cacheMode_ = &combo(ids::cacheMode, "「録音する」で再生すると、高品質の音を裏で作ってためます。「キャッシュを再生」で、それを遅れなしで鳴らします。");
  cacheGap_ = &combo(ids::cacheGap, "キャッシュがない所や、元の音が変わった所で鳴らす音です。");
  strip_.setTooltip(u8("緑＝使える、青＝作っている途中、赤＝元の音かノートが変わった、暗い色＝録音していない"));
  addAndMakeVisible(strip_);
  clear_.setButtonText(u8("全部消す"));
  clear_.setTooltip(u8("ためた録音とキャッシュを全部消します。元の素材や MIDI は消えません。"));
  clear_.onClick = [this] { proc_.clearCache(); };
  addAndMakeVisible(clear_);
  cacheText_.setFont(style::font(13.f));
  cacheText_.setColour(juce::Label::textColourId, style::dim);
  cacheText_.setMinimumHorizontalScale(0.8f);
  addAndMakeVisible(cacheText_);

  title_.setText("Skulpit", juce::dontSendNotification);
  title_.setFont(style::font(22.f, true));
  addAndMakeVisible(title_);
  warning_.setFont(style::font(13.f));
  warning_.setColour(juce::Label::textColourId, style::warn);
  addChildComponent(warning_);
  addAndMakeVisible(graph_);
  setSize(720, 704);
  timerCallback();
  startTimerHz(30);
}

SkulpitEditor::~SkulpitEditor() { setLookAndFeel(nullptr); }

void SkulpitEditor::timerCallback() {
  graph_.setSampleRate(proc_.getSampleRate() > 0 ? proc_.getSampleRate() : 48000.0);
  skulpit::HistoryPoint buf[512];
  for (int n; (n = proc_.history().pop(buf, 512)) > 0;) graph_.add(buf, n);
  const auto cacheMode = readCacheMode(proc_.state);
  const bool playing = cacheMode == CacheMode::Play;
  cacheText_.setText(proc_.positionMissing() && cacheMode != CacheMode::Off ? u8("DAW から曲の位置が届かないため、使えません") : strip_.summary(),
                     juce::dontSendNotification);
  strip_.repaint();
  latency_->part->setEnabled(!playing);  // キャッシュの再生中は、決まった速さになる
  cacheGap_->part->setEnabled(playing);

  // 反応の速さによって、使えない動かし方がある。キャッシュは、いつも高品質で作るので全部使える
  const auto profile = skulpit::profileFor(playing ? skulpit::LatencyMode::Quality : readLatencyMode(proc_.state));
  auto* modes = static_cast<juce::ComboBox*>(mode_->part.get());
  modes->setItemEnabled(1, profile.stretch);
  modes->setItemEnabled(3, profile.world);
  const int chosen = modes->getSelectedId();
  const bool unusable = (chosen == 1 && !profile.stretch) || (chosen == 3 && !profile.world);
  const bool noModel = proc_.getSampleRate() > 0 && !proc_.usingModel();
  warning_.setText(noModel ? u8("検出モデルを読み込めないため、簡易検出で動いています")
                           : u8("この速さでは「波を並べ直す」で動きます"), juce::dontSendNotification);
  warning_.setVisible(noModel || unusable);
  // 「そのまま通す」の間は、キーと音階は効かない
  const bool scale = *proc_.state.getRawParameterValue(ids::noMidi) < 0.5f;
  root_->part->setEnabled(scale);
  scale_->part->setEnabled(scale);
}

void SkulpitEditor::paint(juce::Graphics& g) {
  g.fillAll(style::back);
  for (const auto& p : panels_) {
    g.setColour(style::panel);
    g.fillRoundedRectangle(p.area.toFloat(), 6.f);
    g.setColour(style::text);
    g.setFont(style::font(14.f, true));
    g.drawText(p.name, p.area.reduced(10, 6).removeFromTop(18), juce::Justification::left);
  }
}

void SkulpitEditor::resized() {
  auto area = getLocalBounds().reduced(10);
  auto top = area.removeFromTop(28);
  title_.setBounds(top.removeFromLeft(96));
  bypass_->part->setBounds(top.removeFromRight(112));
  latency_->name.setBounds(top.removeFromLeft(78));
  latency_->part->setBounds(top.removeFromLeft(184).reduced(0, 1));
  top.removeFromLeft(8);
  warning_.setBounds(top);
  area.removeFromTop(6);
  graph_.setBounds(area.removeFromTop(188));
  area.removeFromTop(8);

  panels_.clear();
  auto band = area.removeFromTop(76);
  area.removeFromTop(8);
  panels_.push_back({{}, band});
  band = band.reduced(8, 6);
  strip_.setBounds(band.removeFromBottom(16));
  band.removeFromBottom(4);
  clear_.setBounds(band.removeFromRight(76).withSizeKeepingCentre(76, 24));
  auto panel = [&](const char* name, juce::Rectangle<int> r) {
    panels_.push_back({u8(name), r});
    return r.reduced(8, 6).withTrimmedTop(20);
  };
  auto place = [](Control& c, juce::Rectangle<int> r) {
    c.name.setBounds(r.removeFromTop(18));
    c.part->setBounds(r);
  };
  auto placeCombo = [](Control& c, juce::Rectangle<int> r) {
    c.name.setJustificationType(juce::Justification::centredLeft);
    c.name.setBounds(r.removeFromTop(18));
    c.part->setBounds(r.removeFromTop(26).reduced(2, 0));
  };
  placeCombo(*cacheMode_, band.removeFromLeft(158));
  placeCombo(*cacheGap_, band.removeFromLeft(158));
  cacheText_.setBounds(band.withTrimmedLeft(6).withTrimmedTop(16));
  constexpr int gap = 8;
  auto lower = area.removeFromBottom(132);
  area.removeFromBottom(gap);
  auto pitch = panel("高さ", area.removeFromLeft(300));
  area.removeFromLeft(gap);
  auto shift = panel("動かし方", area.removeFromLeft(226));
  area.removeFromLeft(gap);
  auto voice = panel("声の判定", area);
  auto sing = panel("歌い方", lower.removeFromLeft(394));
  lower.removeFromLeft(gap);
  auto level = panel("音量", lower);

  auto knobs = [&](juce::Rectangle<int> r, std::initializer_list<Control*> list) {
    const int w = r.getWidth() / static_cast<int>(list.size());
    for (auto* c : list) place(*c, r.removeFromLeft(w));
  };
  knobs(pitch.removeFromTop(100), {octave_, retune_, inflection_, bend_});
  pitch.removeFromTop(6);
  auto row = pitch.removeFromTop(46);
  placeCombo(*noMidi_, row.removeFromLeft(124));
  placeCombo(*root_, row.removeFromLeft(54));
  placeCombo(*scale_, row);
  pitch.removeFromTop(2);
  placeCombo(*overlap_, pitch.removeFromTop(46).removeFromLeft(178));

  knobs(shift.removeFromTop(100), {follow_, shift_});
  shift.removeFromTop(6);
  placeCombo(*mode_, shift.removeFromTop(46));
  knobs(voice.removeFromTop(100), {strength_});

  knobs(sing, {vibrato_, vibratoRate_, vibratoDelay_, scoop_, scoopTime_});
  limiter_->part->setBounds(level.removeFromRight(112).withSizeKeepingCentre(112, 26));
  knobs(level, {voice_, rest_, sibilance_});
}
