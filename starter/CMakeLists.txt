if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    cmake_minimum_required(VERSION 3.16)
    project(my_sdl_game LANGUAGES C CXX)
endif()

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/$<CONFIGURATION>")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/$<CONFIGURATION>")
set(CMAKE_INSTALL_PREFIX "${CMAKE_BINARY_DIR}" CACHE INTERNAL "")
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT SDL_SAMPLE_DEPENDENCIES_AVAILABLE)
    # Standalone configuration: reuse the SDL source checkouts in the parent sample.
    get_filename_component(SDL_SAMPLE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
    foreach(component SDL SDL_ttf SDL_mixer SDL_image)
        if(NOT EXISTS "${SDL_SAMPLE_ROOT}/${component}/CMakeLists.txt")
            message(FATAL_ERROR "Missing ${component}. Initialize the parent sample's git submodules first.")
        endif()
    endforeach()

    set(SDL_SHARED ON)
    add_subdirectory("${SDL_SAMPLE_ROOT}/SDL" "${CMAKE_BINARY_DIR}/SDL" EXCLUDE_FROM_ALL)
    set(SDLTTF_VENDORED ON)
    add_subdirectory("${SDL_SAMPLE_ROOT}/SDL_ttf" "${CMAKE_BINARY_DIR}/SDL_ttf" EXCLUDE_FROM_ALL)

    set(SDLMIXER_MIDI_NATIVE OFF)
    set(SDLMIXER_GME OFF)
    set(SDLMIXER_WAVPACK OFF)
    set(SDLMIXER_MOD OFF)
    set(SDLMIXER_MOD_XMP OFF)
    set(SDLMIXER_OPUS OFF)
    set(SDLMIXER_MP3_MPG123 OFF)
    set(SDLMIXER_VORBIS_VORBISFILE OFF)
    set(SDLMIXER_FLAC_LIBFLAC OFF)
    set(SDLMIXER_VENDORED ON)
    add_subdirectory("${SDL_SAMPLE_ROOT}/SDL_mixer" "${CMAKE_BINARY_DIR}/SDL_mixer" EXCLUDE_FROM_ALL)

    set(SDLIMAGE_VENDORED ON)
    set(SDLIMAGE_AVIF OFF)
    set(SDLIMAGE_BMP OFF)
    set(SDLIMAGE_JPG ON)
    set(SDLIMAGE_TIF OFF)
    set(SDLIMAGE_WEBP OFF)
    set(SDLIMAGE_PNG_LIBPNG OFF)
    add_subdirectory("${SDL_SAMPLE_ROOT}/SDL_image" "${CMAKE_BINARY_DIR}/SDL_image" EXCLUDE_FROM_ALL)
endif()

set(STARTER_TARGET my_sdl_game)
add_executable(${STARTER_TARGET} src/main.cpp src/usb_link.cpp)
target_link_libraries(${STARTER_TARGET} PRIVATE SDL3_image::SDL3_image SDL3_mixer::SDL3_mixer SDL3::SDL3)

# Copy the background music next to the game executable (desktop)
add_custom_command(TARGET ${STARTER_TARGET} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/music.mp3"
        "$<TARGET_FILE_DIR:${STARTER_TARGET}>/music.mp3"
    # Player sprites (player_tiles/ in the repo root) next to the executable too
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/../player_tiles"
        "$<TARGET_FILE_DIR:${STARTER_TARGET}>/player_tiles"
    # Maps (scenes/ in the repo root, one folder per scene)
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/../scenes"
        "$<TARGET_FILE_DIR:${STARTER_TARGET}>/scenes"
    # Player weapons beside the executable
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/weapons"
        "$<TARGET_FILE_DIR:${STARTER_TARGET}>/weapons"
)
