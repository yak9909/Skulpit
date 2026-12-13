FetchContent_Declare(JUCE
  GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
  GIT_TAG 9.0.7
  GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(JUCE)

# PLUGIN_MANUFACTURER_CODE・PLUGIN_CODE・PRODUCT_NAME は変えないこと。変えると、保存済みの DAW のプロジェクトで開けなくなる
juce_add_plugin(Skulpit
  COMPANY_NAME "yak9909"
  PRODUCT_NAME "Skulpit"
  PLUGIN_MANUFACTURER_CODE Yak9
  PLUGIN_CODE Sklp
  FORMATS VST3
  IS_SYNTH FALSE
  NEEDS_MIDI_INPUT TRUE
  NEEDS_MIDI_OUTPUT FALSE
  IS_MIDI_EFFECT FALSE
  VST3_CATEGORIES Fx "Pitch Shift"
  COPY_PLUGIN_AFTER_BUILD FALSE)

file(GLOB SKULPIT_PLUGIN_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/*.cpp)
target_sources(Skulpit PRIVATE ${SKULPIT_PLUGIN_SOURCES})
target_compile_definitions(Skulpit PUBLIC
  JUCE_WEB_BROWSER=0
  JUCE_USE_CURL=0
  JUCE_VST3_CAN_REPLACE_VST2=0
  JUCE_MODAL_LOOPS_PERMITTED=1)
target_link_libraries(Skulpit
  PRIVATE juce::juce_audio_utils skulpit-core
  PUBLIC juce::juce_recommended_config_flags)

# 検出に要る DLL とモデルを、プラグイン本体の横に置く
add_custom_command(TARGET Skulpit_VST3 POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_if_different ${SKULPIT_ORT_DLL} $<TARGET_FILE_DIR:Skulpit_VST3>
  COMMAND ${CMAKE_COMMAND} -E copy_if_different ${SKULPIT_MODEL} $<TARGET_FILE_DIR:Skulpit_VST3>)
