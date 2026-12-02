# load common dependencies
# this file will also load platform specific dependencies

# boost, this should be before Simple-Web-Server as it also depends on boost
include(dependencies/Boost_Sunshine)

# submodules
# moonlight common library
set(ENET_NO_INSTALL ON CACHE BOOL "Don't install any libraries built for enet")
add_subdirectory("${CMAKE_SOURCE_DIR}/third-party/moonlight-common-c/enet")

# web server
add_subdirectory("${CMAKE_SOURCE_DIR}/third-party/Simple-Web-Server")

# libdisplaydevice
add_subdirectory("${CMAKE_SOURCE_DIR}/third-party/libdisplaydevice")

# common dependencies
include("${CMAKE_MODULE_PATH}/dependencies/nlohmann_json.cmake")
find_package(OpenSSL REQUIRED)
find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)
pkg_check_modules(CURL REQUIRED libcurl)

# libdatachannel (vendored WebRTC stack, reusing OpenSSL)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "Build libdatachannel as static libraries" FORCE)
set(BUILD_SHARED_DEPS_LIBS OFF CACHE BOOL "Build libdatachannel deps as static libraries" FORCE)
set(USE_GNUTLS OFF CACHE BOOL "Use OpenSSL instead of GnuTLS in libdatachannel" FORCE)
set(USE_MBEDTLS OFF CACHE BOOL "Use OpenSSL instead of MbedTLS in libdatachannel" FORCE)
set(USE_NICE OFF CACHE BOOL "Use libjuice instead of libnice in libdatachannel" FORCE)
set(NO_WEBSOCKET ON CACHE BOOL "Disable libdatachannel WebSocket support" FORCE)
set(NO_MEDIA OFF CACHE BOOL "Enable libdatachannel media transport support" FORCE)
set(NO_EXAMPLES ON CACHE BOOL "Disable libdatachannel examples" FORCE)
set(NO_TESTS ON CACHE BOOL "Disable libdatachannel tests" FORCE)
set(WARNINGS_AS_ERRORS OFF CACHE BOOL "Disable -Werror inside libdatachannel" FORCE)
set(ENABLE_WARNINGS_AS_ERRORS OFF CACHE BOOL "Disable -Werror inside libsrtp" FORCE)
set(BUILD_WITH_WARNINGS OFF CACHE BOOL "Disable -Werror inside libsrtp" FORCE)
set(LIBSRTP_TEST_APPS OFF CACHE BOOL "Disable libsrtp test apps" FORCE)
set(sctp_werror OFF CACHE BOOL "Disable -Werror inside usrsctp" FORCE)
set(sctp_build_programs OFF CACHE BOOL "Disable usrsctp example programs" FORCE)
set(sctp_build_shared_lib OFF CACHE BOOL "Build usrsctp as static library" FORCE)
add_subdirectory("${CMAKE_SOURCE_DIR}/third-party/libdatachannel" EXCLUDE_FROM_ALL)
foreach(_ldc_target datachannel datachannel-static juice juice-static srtp2 usrsctp)
    if(TARGET ${_ldc_target})
        target_compile_options(${_ldc_target} PRIVATE -Wno-error)
    endif()
endforeach()

# miniupnp
pkg_check_modules(MINIUPNP miniupnpc REQUIRED)
include_directories(SYSTEM ${MINIUPNP_INCLUDE_DIRS})

# opus
pkg_check_modules(OPUS REQUIRED opus)
# The code uses #include <opus/opus_multistream.h>, so we need the parent of the pkg-config include dir
get_filename_component(OPUS_PARENT_INCLUDE_DIR "${OPUS_INCLUDE_DIRS}" DIRECTORY)
include_directories(SYSTEM ${OPUS_PARENT_INCLUDE_DIR})

# ffmpeg pre-compiled binaries
include("${CMAKE_MODULE_PATH}/dependencies/ffmpeg.cmake")

# platform specific dependencies
if(WIN32)
    include("${CMAKE_MODULE_PATH}/dependencies/windows.cmake")
elseif(UNIX)
    include("${CMAKE_MODULE_PATH}/dependencies/unix.cmake")

    if(APPLE)
        include("${CMAKE_MODULE_PATH}/dependencies/macos.cmake")
    else()
        include("${CMAKE_MODULE_PATH}/dependencies/linux.cmake")
    endif()
endif()
