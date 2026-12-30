cmake_minimum_required(VERSION 3.16)
project(kk-game-box VERSION 0.2.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(PkgConfig REQUIRED)
pkg_check_modules(SDL2 REQUIRED sdl2)
pkg_check_modules(SDL2_TTF REQUIRED SDL2_ttf)
pkg_check_modules(SDL2_IMAGE REQUIRED SDL2_image)
pkg_check_modules(CURL REQUIRED libcurl)
pkg_check_modules(FFMPEG libavformat libavcodec libavutil libswscale libswresample)
find_package(Threads REQUIRED)

add_executable(kk-game-box
  src/main.cpp
  src/config.cpp
  src/sync_client.cpp
  src/wifi_manager.cpp
  src/hotkey_watcher.cpp
  src/stream_runner.cpp
  src/retro_library.cpp
  src/retro_store.cpp
  src/download_manager.cpp
  src/retro_runner.cpp
  src/video_preview.cpp
  src/input.cpp
  src/gfx.cpp
  src/ui_renderer.cpp
  src/app.cpp
)

target_include_directories(kk-game-box PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/src
  ${SDL2_INCLUDE_DIRS}
  ${SDL2_TTF_INCLUDE_DIRS}
  ${SDL2_IMAGE_INCLUDE_DIRS}
  ${CURL_INCLUDE_DIRS}
)

target_link_libraries(kk-game-box PRIVATE
  ${SDL2_LIBRARIES}
  ${SDL2_TTF_LIBRARIES}
  ${SDL2_IMAGE_LIBRARIES}
  ${CURL_LIBRARIES}
  Threads::Threads
)

if(FFMPEG_FOUND)
  message(STATUS "FFmpeg found: enabling in-app retro video & audio previews")
  target_compile_definitions(kk-game-box PRIVATE KK_HAVE_FFMPEG=1)
  target_include_directories(kk-game-box PRIVATE ${FFMPEG_INCLUDE_DIRS})
  target_link_libraries(kk-game-box PRIVATE ${FFMPEG_LIBRARIES})
  target_compile_options(kk-game-box PRIVATE ${FFMPEG_CFLAGS_OTHER})
else()
  message(STATUS "FFmpeg not found: building without in-app retro video previews")
endif()

target_compile_options(kk-game-box PRIVATE
  -Wall -Wextra -Wno-unused-parameter -O2
  ${SDL2_CFLAGS_OTHER}
  ${SDL2_TTF_CFLAGS_OTHER}
  ${SDL2_IMAGE_CFLAGS_OTHER}
  ${CURL_CFLAGS_OTHER}
)

install(TARGETS kk-game-box RUNTIME DESTINATION bin)
install(PROGRAMS scripts/kk-game-box-session.sh DESTINATION bin)
install(DIRECTORY assets/ DESTINATION share/kk-game-box/assets)
