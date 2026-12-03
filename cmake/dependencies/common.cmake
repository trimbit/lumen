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
# Keep BUILD_SHARED_LIBS scoped locally so we do not pollute subsequent
# subdirectories (e.g. googletest) and so libdatachannel sets
# INSTALL_DEPS_LIBS=OFF while building all vendored deps as static libraries.
set(_LUMEN_HAD_CMP0077 FALSE)
if(DEFINED CMAKE_POLICY_DEFAULT_CMP0077)
    set(_LUMEN_HAD_CMP0077 TRUE)
    set(_LUMEN_SAVED_CMP0077 "${CMAKE_POLICY_DEFAULT_CMP0077}")
endif()
set(_LUMEN_HAD_BUILD_SHARED_LIBS FALSE)
if(DEFINED BUILD_SHARED_LIBS)
    set(_LUMEN_HAD_BUILD_SHARED_LIBS TRUE)
    set(_LUMEN_SAVED_BUILD_SHARED_LIBS "${BUILD_SHARED_LIBS}")
endif()
set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
set(BUILD_SHARED_LIBS ON)
set(BUILD_SHARED_DEPS_LIBS OFF CACHE BOOL "Build libdatachannel deps as static libraries" FORCE)
set(PREFER_SYSTEM_LIB OFF CACHE BOOL "Prefer vendored libdatachannel deps over system libraries" FORCE)
set(USE_SYSTEM_SRTP OFF CACHE BOOL "Use vendored libsrtp in libdatachannel" FORCE)
set(USE_SYSTEM_JUICE OFF CACHE BOOL "Use vendored libjuice in libdatachannel" FORCE)
set(USE_SYSTEM_USRSCTP OFF CACHE BOOL "Use vendored usrsctp in libdatachannel" FORCE)
set(USE_SYSTEM_PLOG OFF CACHE BOOL "Use vendored plog in libdatachannel" FORCE)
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
if(_LUMEN_HAD_BUILD_SHARED_LIBS)
    set(BUILD_SHARED_LIBS "${_LUMEN_SAVED_BUILD_SHARED_LIBS}")
else()
    unset(BUILD_SHARED_LIBS)
endif()
if(_LUMEN_HAD_CMP0077)
    set(CMAKE_POLICY_DEFAULT_CMP0077 "${_LUMEN_SAVED_CMP0077}")
else()
    unset(CMAKE_POLICY_DEFAULT_CMP0077)
endif()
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
