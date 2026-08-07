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

# Detect libgpiod — prefer bundled ARMv6 static build when cross-compiling
set(BUNDLED_GPIOD_A  "${CMAKE_SOURCE_DIR}/libgpiod-1.6.3/lib/.libs/libgpiod.a")
set(BUNDLED_GPIOD_INC "${CMAKE_SOURCE_DIR}/libgpiod-1.6.3/include")
if(CMAKE_CROSSCOMPILING AND EXISTS "${BUNDLED_GPIOD_A}")
    message(STATUS "libgpiod — using bundled ARMv6 static library")
    set(GPIOD_LIBRARIES   "${BUNDLED_GPIOD_A}")
    set(GPIOD_INCLUDE_DIRS "${BUNDLED_GPIOD_INC}")
    set(GPIOD_V2_DEFINE "LIBGPIOD_V2=0")
else()
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(GPIOD REQUIRED libgpiod)
    if(GPIOD_VERSION VERSION_GREATER_EQUAL "2.0")
        set(GPIOD_V2_DEFINE "LIBGPIOD_V2=1")
        message(STATUS "libgpiod ${GPIOD_VERSION} — using v2 API")
    else()
        set(GPIOD_V2_DEFINE "LIBGPIOD_V2=0")
        message(STATUS "libgpiod ${GPIOD_VERSION} — using v1 API")
    endif()
endif()

# Detect libevdev — used for USB HID trigger input (desktop replacement for
# GPIO). Compiled unconditionally: mirrors gpio.c's philosophy of gracefully
# no-opping at runtime when no matching device is present (e.g. a Pi build
# with no HID box plugged in just idles its poll loop).
find_package(PkgConfig REQUIRED)
pkg_check_modules(EVDEV REQUIRED libevdev)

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
    engine/compat_isoc23.c
    engine/compat_atomic64.c
    engine/main.c
    engine/engine.c
    engine/audio.c
    engine/lookahead.c
    engine/network.c
    engine/osc.c
    engine/pixelblaze.c
    engine/gpio.c
    engine/hid.c
    engine/timers.c
    engine/webserver.c
    engine/project.c
    engine/settings.c
    engine/http_client.c
    deps/mongoose.c
    deps/cJSON.c
)

add_executable(mcqlab ${SRCS})
target_include_directories(mcqlab PRIVATE deps engine ${GPIOD_INCLUDE_DIRS} ${EVDEV_INCLUDE_DIRS})
target_link_libraries(mcqlab pthread m dl asound ${GPIOD_LIBRARIES} ${EVDEV_LIBRARIES})

# Boot splash — standalone helper, exec'd once by mcqlab at startup (see
# engine/main.c run_splash()), not a systemd unit of its own.
add_executable(splash splash/splash.c)

# Install
install(TARGETS mcqlab splash DESTINATION /opt/mcqlab/bin)
install(FILES splash/Untitled.bmp DESTINATION /opt/mcqlab/bin)
install(DIRECTORY web/ DESTINATION /opt/mcqlab/web)
