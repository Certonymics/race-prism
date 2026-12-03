#
# Copyright (c) 2019-2020 SRI International.
# All rights reserved.
#

cmake_minimum_required(VERSION 3.10)

if(ANDROID)
  set(ANDROID_NDK $ENV{ANDROID_NDK})
  if(NOT ANDROID_NDK)
      message(FATAL_ERROR "Environment variable ANDROID_NDK must be set to build for Android.")
  endif()
  if(NOT ANDROID_ABI)
      message(FATAL_ERROR "Environment variable ANDROID_ABI must be set to build for Android. For example, arm64-v8a")
  endif()
  if(NOT CMAKE_TOOLCHAIN_FILE)
    set(CMAKE_TOOLCHAIN_FILE ${ANDROID_NDK}/build/cmake/android.toolchain.cmake)
  endif()
  if(NOT ANDROID_API)
    set(ANDROID_API 24)
    set(ANDROID_PLATFORM android-${ANDROID_API})
  endif()
endif()

project(
  BFIBE VERSION 0.1
  DESCRIPTION "Boneh-Franklin Identity Based Encryption using the Weil pairing."
  LANGUAGES C)

set(CMAKE_MODULE_PATH "${PROJECT_SOURCE_DIR}/cmake" ${CMAKE_MODULE_PATH})

# Dummy declarations to satisfy FindJNI when some parts of JNI
# aren't available on Android. "gmp" could be replaced with anything
# that doesn't blow the world up when passed to the compiler as a -l option.
if(ANDROID)
  #set(JAVA_JVM_LIBRARY gmp)
  set(JAVA_INCLUDE_PATH2 NotNeeded)
elseif(NOT IOS AND CMAKE_HOST_SYSTEM_NAME STREQUAL "Darwin")
  # Not cross compiling on mac
  execute_process(
    COMMAND brew --prefix
    OUTPUT_VARIABLE HOMEBREW_PREFIX
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET
  )
  if(HOMEBREW_PREFIX)
    list(APPEND CMAKE_PREFIX_PATH "${HOMEBREW_PREFIX}")
  endif()
endif()
# set(JAVA_AWT_LIBRARY gmp)
# set(JAVA_AWT_INCLUDE_PATH NotNeeded)
# find_package(JNI REQUIRED)

# Compiler flags for the autoconf builds of GMP and PBC. Without them those
# builds get no optimisation at all, because setting CFLAGS replaces
# autoconf's default -g -O2. Cross builds only; native builds use the
# system's libraries. (OpenSSL's own Configure already builds with -O3.)
if(EMSCRIPTEN)
  set(BFIBE_DEP_CFLAGS "-O2")
else()
  set(BFIBE_DEP_CFLAGS "-O2 -fstack-protector-strong -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=2")
endif()

find_package(GMP REQUIRED)
find_package(PBC REQUIRED)

if(IOS OR ANDROID)
  if(ANDROID)
    set(CROSS_ANDROID ON)
    set(OPENSSL_MODULES "-U__ANDROID_API__ -D__ANDROID_API__=${ANDROID_NATIVE_API_LEVEL}")
  elseif(IOS)
    set(CROSS ON)
    set(CROSS_TARGET $<IF:$<BOOL:${IOS_SIMULATOR}>,iossimulator-arm64-xcrun,ios64-xcrun>)
    # OpenSSL's iOS targets set no deployment target, so without this
    # libcrypto is built for the SDK's own iOS version, not the 12.0 that
    # GMP, PBC and the library use (and that the app's bundle declares).
    if(IOS_SIMULATOR)
      set(OPENSSL_PARAMS "-mios-simulator-version-min=12.0")
    else()
      set(OPENSSL_PARAMS "-mios-version-min=12.0")
    endif()
  endif()

  # Build OpenSSL from source for cross compilation.
  #
  # OpenSSL 3.5 is the LTS line (supported to 2030-04-08); 3.6 reached end
  # of life on 2026-11-01. openssl-cmake is pinned to a commit (its v3.5
  # branch head on 2026-12-03); the repository has no tags. It downloads
  # OpenSSL from mirror.viaduck.org, so the patch step points it at the
  # OpenSSL project's own GitHub release instead, and OPENSSL_BUILD_HASH makes
  # it check the tarball. The hash is the one OpenSSL publishes (identical on
  # GitHub and openssl.org), and the tarball's PGP signature verifies against
  # the OpenSSL release key B146 647E 45A7 B339 47AB 226B 2A2C 87D1 6169 2D40.
  include(FetchContent)
  FetchContent_Declare(
    openssl-cmake
    GIT_REPOSITORY https://github.com/viaduck/openssl-cmake.git
    GIT_TAG 6d06668e16b255c099eaf7c694b6de39e3c9ecc7
    PATCH_COMMAND ${CMAKE_COMMAND}
      -DFILE=<SOURCE_DIR>/cmake/BuildOpenSSL.cmake
      -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/OpenSSLFromGitHub.cmake
  )
  set(BUILD_OPENSSL ON)
  set(OPENSSL_BUILD_VERSION "3.5.10")
  set(OPENSSL_BUILD_HASH "809c73022dfbda5dc7c6c6908cb838d59cbbace61c02f4e6b5cbf0b3c456ca03")
  FetchContent_MakeAvailable(openssl-cmake)
elseif(NOT EMSCRIPTEN)
  find_package(OpenSSL REQUIRED)
endif()

add_library(bfibe STATIC
  src/bfibe.c src/hash.c
  src/api.c
  src/export.c src/security.c
  include/bfibe.h
  include/api.h)
if(EMSCRIPTEN)
  target_sources(bfibe PRIVATE src/base64_wasm.c src/sha_wasm.c)
else()
  target_sources(bfibe PRIVATE src/base64_openssl.c)
endif()
target_include_directories(bfibe PUBLIC include)

if(IOS OR ANDROID OR EMSCRIPTEN)
  add_dependencies(bfibe gmp_external)
  add_dependencies(bfibe pbc_external)
  target_link_libraries(bfibe PUBLIC gmp)
  target_link_libraries(bfibe PUBLIC pbc)
  if(NOT EMSCRIPTEN)
    # EMSCRIPTEN doesn't need SSL - we have our own implementation
    target_link_libraries(bfibe PRIVATE ssl crypto)
    # Only rename for mobile
    target_compile_options(bfibe PRIVATE
      -include ${CMAKE_CURRENT_SOURCE_DIR}/include/gmp_rename.h
    )
  endif()
else()
  find_library(OPENSSL_CRYPTO_LIBRARY ssl)
  find_path(OPENSSL_INCLUDE_DIR openssl)

  target_link_libraries(bfibe ${GMP_LIBRARY})
  target_link_libraries(bfibe ${PBC_LIBRARY})
  target_link_libraries(bfibe ${OPENSSL_CRYPTO_LIBRARY})
  target_include_directories(bfibe SYSTEM PUBLIC ${GMP_INCLUDE_DIR})
  target_include_directories(bfibe SYSTEM PUBLIC ${PBC_INCLUDE_DIR})
  target_include_directories(bfibe SYSTEM PRIVATE ${OPENSSL_INCLUDE_DIR})

  # Only add executables when not cross compiling
  add_executable(genibe app/genibe.c)
  target_link_libraries(genibe PUBLIC bfibe)

  add_executable(genprivatekey app/genprivatekey.c)
  target_link_libraries(genprivatekey PUBLIC bfibe)

  add_executable(benchmark app/benchmark.c)
  target_link_libraries(benchmark PUBLIC bfibe)
  target_link_libraries(benchmark PUBLIC ${OPENSSL_CRYPTO_LIBRARY})
  target_include_directories(benchmark SYSTEM PRIVATE ${OPENSSL_INCLUDE_DIR})

  # add_library(bfibejni
  #             SHARED
  #             jni/bfibejni.c)
  # target_link_libraries(bfibejni PUBLIC bfibe)
  # target_include_directories(bfibejni SYSTEM PRIVATE ${JNI_INCLUDE_DIRS})
  # if(ANDROID)
  #   target_link_libraries(bfibejni PUBLIC log)
  # else()
  #   target_link_libraries(bfibejni PUBLIC ${JAVA_JVM_LIBRARY})
  # endif(ANDROID)

  install(TARGETS bfibe DESTINATION lib)
  # install(TARGETS bfibejni DESTINATION lib)
  # install(TARGETS genprivatekey genibe DESTINATION bin)
endif()

