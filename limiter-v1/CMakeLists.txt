cmake_minimum_required(VERSION 3.22)
project(limiter-v1 VERSION 0.1.0)


set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_subdirectory(../../JUCE JUCE)


juce_add_plugin(limiter-v1
COMPANY_NAME "mudmud" 
IS_SYNTH FALSE
NEEDS_MIDI_INPUT FALSE
NEEDS_MIDI_OUTPUT FALSE
EDITOR_WANTS_KEYBOARD_FOCUS FALSE
COPY_PLUGIN_AFTER_BUILD TRUE 
PLUGIN_MANUFACTURER_CODE Mudm
PLUGIN_CODE Limi
FORMATS AU VST3 Standalone
PRODUCT_NAME "Limiter-v1"
MICROPHONE_PERMISSION_ENABLED TRUE
MICROPHONE_PERMISSION_TEXT "Limiter-v1 needs microphone access to process audio input."
)

juce_generate_juce_header(limiter-v1)

target_compile_definitions(limiter-v1
    PRIVATE
        JUCE_VST3_CAN_REPLACE_VST2=0
)


target_sources(limiter-v1
PRIVATE
	Source/Limiter.cpp
	Source/Limiter.h
	Source/TruePeakDetector.h
	Source/PluginProcessor.cpp
	Source/PluginProcessor.h
	Source/PluginEditor.cpp
	Source/PluginEditor.h
	Source/LoudnessMeter.h)	
	


target_link_libraries(limiter-v1
PRIVATE
	juce::juce_audio_utils
	juce::juce_dsp
PUBLIC
	juce::juce_recommended_config_flags
	juce::juce_recommended_lto_flags
	juce::juce_recommended_warning_flags)
