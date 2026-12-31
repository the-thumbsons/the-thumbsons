cmake_minimum_required(VERSION 3.10...4.0)
project(thumbsons-host LANGUAGES C CXX)

# Built as a subdirectory of the mcpelauncher tree so its targets (linker, libc-shim, jnivm, SDL3) are available.
add_executable(thumbsons-host
    src/main.cpp
    src/host_paths.cpp
    src/bionic_extras.cpp
    src/gles_bridge.cpp
    src/mac_ui.mm
    src/updater.mm
    src/backend.cpp
    src/saves.cpp
    src/test_script.cpp
    src/java/android_info.cpp
    src/java/jni_classes.cpp
    src/java/game_java.cpp
    src/java/prefs.cpp
    src/java/java_std.cpp src/java/nimble_java.cpp
    src/apk/zip.cpp src/apk/arsc.cpp src/apk/axml.cpp src/apk/signing.cpp
    src/setup/setup.cpp src/settings.cpp src/language.cpp src/manage.cpp
)
# The game build The Thumbsons checks a player's copy against: APK_* and LIBSCORPIO_SHA256 from deps/versions.env.
set(THUMBSONS_VERSIONS_FILE "${CMAKE_SOURCE_DIR}/../deps/versions.env")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${THUMBSONS_VERSIONS_FILE}")
file(STRINGS "${THUMBSONS_VERSIONS_FILE}" THUMBSONS_VERSION_LINES REGEX "^(APK_[A-Z0-9_]+|LIBSCORPIO_SHA256)=")
foreach(line IN LISTS THUMBSONS_VERSION_LINES)
    if(line MATCHES "^([A-Z0-9_]+)=\"?([^\"]*)\"?$")
        target_compile_definitions(thumbsons-host PRIVATE "THUMBSONS_${CMAKE_MATCH_1}=\"${CMAKE_MATCH_2}\"")
    endif()
endforeach()
# Native macOS dialogs (Cocoa), compiled as Objective-C++ by the C++ compiler.
set_source_files_properties(src/mac_ui.mm src/updater.mm PROPERTIES LANGUAGE CXX COMPILE_FLAGS "-x objective-c++ -fobjc-arc")
target_include_directories(thumbsons-host PRIVATE src
    ${CMAKE_SOURCE_DIR}/minecraft-imported-symbols/include
    ${CMAKE_BINARY_DIR}/_deps/nlohmann_json_ext-src/single_include)
target_link_libraries(thumbsons-host
    logger file-util mcpelauncher-core linker libc-shim baron android-support-headers SDL3::SDL3 z curl)
# A development build, run from the build folder, finds ANGLE and the Android-side support libraries in the source
# tree through these paths, relative to its executable: no folder of the building Mac is compiled in.
get_filename_component(THUMBSONS_ROOT_DIR "${CMAKE_SOURCE_DIR}/.." ABSOLUTE)
file(RELATIVE_PATH THUMBSONS_DEV_ANGLE "${CMAKE_CURRENT_BINARY_DIR}" "${THUMBSONS_ROOT_DIR}/third_party/angle")
file(RELATIVE_PATH THUMBSONS_DEV_ANDROID "${CMAKE_CURRENT_BINARY_DIR}"
    "${CMAKE_SOURCE_DIR}/mcpelauncher-mac-bin/lib/arm64-v8a")
target_compile_definitions(thumbsons-host PRIVATE
    THUMBSONS_DEV_ANGLE_DIR="${THUMBSONS_DEV_ANGLE}"
    THUMBSONS_DEV_ANDROID_LIBS="${THUMBSONS_DEV_ANDROID}")
if(APPLE)
    # SDL3 is built statically in this tree; pull in the system frameworks it uses.
    target_link_libraries(thumbsons-host "-framework IOKit" "-framework CoreFoundation" "-framework Cocoa"
        "-framework Carbon" "-framework ForceFeedback" "-framework CoreVideo" "-framework CoreAudio"
        "-framework AudioToolbox" "-framework OpenAL" "-framework GameController" "-framework Metal" "-framework QuartzCore"
        "-framework CoreHaptics" "-framework ImageIO" "-framework CoreGraphics" "-framework UniformTypeIdentifiers" "-framework AVFoundation" "-framework WebKit" "-framework CoreMedia" "-framework Security")
endif()
