cmake_minimum_required(VERSION 3.22)
project(StemForge VERSION 1.1.2)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_OSX_DEPLOYMENT_TARGET "14.0" CACHE STRING "")
add_subdirectory("${JUCE_PATH}" JUCE)
juce_add_plugin(StemForge
    COMPANY_NAME "Kurenai Audio"
    BUNDLE_ID "audio.kurenai.stemforge"
    PLUGIN_MANUFACTURER_CODE Krna
    PLUGIN_CODE StFg
    FORMATS VST3 AU Standalone
    PRODUCT_NAME "StemForge"
    PLIST_TO_MERGE "<plist><dict><key>CFBundleDevelopmentRegion</key><string>ja</string><key>CFBundleLocalizations</key><array><string>ja</string><string>en</string></array></dict></plist>"
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE)
target_sources(StemForge PRIVATE Plugin.cpp)
target_include_directories(StemForge SYSTEM PUBLIC "${JUCE_PATH}/modules/juce_audio_processors_headless/format_types/VST3_SDK")
target_compile_definitions(StemForge PUBLIC JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0 STEMFORGE_VERSION="${PROJECT_VERSION}")
target_link_libraries(StemForge PRIVATE juce::juce_audio_utils PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)

set(STEMFORGE_ENGINE_SRC "${CMAKE_CURRENT_SOURCE_DIR}/../engine")
set(STEMFORGE_ENGINE_FILES worker.py downloads.py models_cli.py setup.sh updater.py requirements.txt)

foreach(target_name IN ITEMS StemForge_VST3 StemForge_AU StemForge_Standalone)
    if(TARGET ${target_name})
        add_custom_command(TARGET ${target_name} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_BUNDLE_CONTENT_DIR:${target_name}>/Resources/engine"
            COMMENT "Bundling StemForge engine scripts into ${target_name}")
        foreach(f IN LISTS STEMFORGE_ENGINE_FILES)
            add_custom_command(TARGET ${target_name} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different "${STEMFORGE_ENGINE_SRC}/${f}" "$<TARGET_BUNDLE_CONTENT_DIR:${target_name}>/Resources/engine/${f}")
        endforeach()
    endif()
endforeach()
