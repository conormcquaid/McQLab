cmake_minimum_required(VERSION 3.16)
project(mcqlab C)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_EXTENSIONS OFF)

# Build type
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

set(CMAKE_C_FLAGS_RELEASE "-O2 -DNDEBUG")
set(CMAKE_C_FLAGS_DEBUG   "-g -O0 -fsanitize=address")

# Detect libgpiod version via pkg-config
find_package(PkgConfig REQUIRED)
pkg_check_modules(GPIOD REQUIRED libgpiod)
if(GPIOD_VERSION VERSION_GREATER_EQUAL "2.0")
    set(GPIOD_V2_DEFINE "LIBGPIOD_V2=1")
    message(STATUS "libgpiod ${GPIOD_VERSION} — using v2 API")
else()
    set(GPIOD_V2_DEFINE "LIBGPIOD_V2=0")
    message(STATUS "libgpiod ${GPIOD_VERSION} — using v1 API")
endif()

add_compile_definitions(
    _POSIX_C_SOURCE=200809L
    _GNU_SOURCE
    ${GPIOD_V2_DEFINE}
    MA_ENABLE_MP3
    MA_ENABLE_FLAC
    MA_ENABLE_WAV
    MG_ENABLE_WEBSOCKET=1
    MG_ENABLE_LINES=1
)

set(SRCS
    engine/main.c
    engine/engine.c
    engine/audio.c
    engine/lookahead.c
    engine/osc.c
    engine/pixelblaze.c
    engine/gpio.c
    engine/timers.c
    engine/webserver.c
    engine/project.c
    engine/settings.c
    engine/http_client.c
    deps/mongoose.c
    deps/cJSON.c
)

add_executable(mcqlab ${SRCS})
target_include_directories(mcqlab PRIVATE deps engine)
target_link_libraries(mcqlab pthread m dl asound gpiod atomic)

# Install
install(TARGETS mcqlab DESTINATION /opt/mcqlab/bin)
install(DIRECTORY web/ DESTINATION /opt/mcqlab/web)
