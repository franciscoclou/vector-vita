cmake_minimum_required(VERSION 3.16)

# This project is built inside the vitasdk Docker image (see scripts/build.sh).
if(NOT DEFINED CMAKE_TOOLCHAIN_FILE)
  if(DEFINED ENV{VITASDK})
    set(CMAKE_TOOLCHAIN_FILE "$ENV{VITASDK}/share/vita.toolchain.cmake"
        CACHE PATH "toolchain file")
  else()
    message(FATAL_ERROR "VITASDK is not set. Build with ./scripts/build.sh")
  endif()
endif()

project(vector C CXX)
include("$ENV{VITASDK}/share/vita.cmake" REQUIRED)

set(VITA_APP_NAME  "Vector")
set(VITA_TITLEID   "VECT00001")
set(VITA_VERSION   "01.00")

# --- tunables --------------------------------------------------------------
# Where the game sends its live UDP log. Passed in by scripts/build.sh so the
# PC's IP can change without editing sources.
set(VEC_LOG_HOST "255.255.255.255" CACHE STRING "PC IP that receives debug logs")
set(VEC_LOG_PORT "18194"         CACHE STRING "UDP port for debug logs")
option(VEC_VERBOSE_LOG "Compile in per-frame LOGV() output" OFF)
option(VEC_RELEASE "Public build: log to the memory card only, no network" OFF)
option(VEC_RUN_ENTRY "Jump into the game's entry point (off: load the image and stop, for loader work)" ON)
option(VEC_CALLTIME "Time every s3e shim; slow frames name the ones they spent their time in" OFF)

set(CMAKE_C_STANDARD 99)
add_compile_options(
  -Wall -Wextra -Wno-unused-parameter
  -fno-strict-aliasing
  -mtune=cortex-a9 -mfpu=neon
)
# -g keeps the DWARF needed to symbolise psp2core dumps. It never reaches the
# Vita: vita-elf-create strips before packaging.
add_compile_options(-g -O2 -fno-omit-frame-pointer)

add_compile_definitions(
  VEC_LOG_HOST="${VEC_LOG_HOST}"
  VEC_LOG_PORT=${VEC_LOG_PORT}
)
if(VEC_VERBOSE_LOG)
  add_compile_definitions(VEC_VERBOSE_LOG=1)
endif()
if(VEC_RELEASE)
  add_compile_definitions(VEC_RELEASE=1)
endif()
if(VEC_RUN_ENTRY)
  add_compile_definitions(VEC_RUN_ENTRY=1)
endif()
if(VEC_CALLTIME)
  add_compile_definitions(VEC_CALLTIME=1)
endif()

include_directories(src)

enable_language(ASM)

file(GLOB_RECURSE VEC_SOURCES
  ${CMAKE_SOURCE_DIR}/src/*.c
  ${CMAKE_SOURCE_DIR}/src/*.cpp
  ${CMAKE_SOURCE_DIR}/src/*.S
)

add_executable(${PROJECT_NAME} ${VEC_SOURCES})

# vitaGL ships a C++ shader translator, so the final link must go through
# the C++ driver even though the loader is C.
set_target_properties(${PROJECT_NAME} PROPERTIES LINKER_LANGUAGE CXX)

target_link_libraries(${PROJECT_NAME}
  vitaGL
  vitashark
  SceShaccCgExt
  mathneon
  taihen_stub
  kubridge_stub_weak
  SceShaccCg_stub
  png
  z
  lzma
  m
  pthread
  SceSysmem_stub
  SceGxm_stub
  SceDisplay_stub
  SceSysmodule_stub
  SceCtrl_stub
  SceTouch_stub
  SceMotion_stub
  SceAudio_stub
  SceAvPlayer_stub
  SceCommonDialog_stub
  SceKernelDmacMgr_stub
  SceAppMgr_stub
  SceAppUtil_stub
  ScePower_stub
  SceNet_stub
  SceNetCtl_stub
  SceIme_stub
  SceVshBridge_stub
)

vita_create_self(eboot.bin ${PROJECT_NAME} UNSAFE)

# ATTRIBUTE2=12 unlocks the extended memory budget. The newlib heap
# (src/main.c) plus the game image and vitaGL's pools do not fit in the
# default one: newlib's heap block fails and the app exits at boot.
set(VITA_MKSFOEX_FLAGS "${VITA_MKSFOEX_FLAGS} -d ATTRIBUTE2=12")

vita_create_vpk(Vector.vpk ${VITA_TITLEID} eboot.bin
  VERSION ${VITA_VERSION}
  NAME ${VITA_APP_NAME}
  FILE ${CMAKE_SOURCE_DIR}/sce_sys/icon0.png                     sce_sys/icon0.png
  FILE ${CMAKE_SOURCE_DIR}/sce_sys/livearea/contents/bg.png      sce_sys/livearea/contents/bg.png
  FILE ${CMAKE_SOURCE_DIR}/sce_sys/livearea/contents/startup.png sce_sys/livearea/contents/startup.png
  FILE ${CMAKE_SOURCE_DIR}/sce_sys/livearea/contents/template.xml sce_sys/livearea/contents/template.xml
  FILE ${CMAKE_SOURCE_DIR}/LICENSE                licenses/LICENSE.txt
  FILE ${CMAKE_SOURCE_DIR}/licenses/README.txt    licenses/README.txt
  FILE ${CMAKE_SOURCE_DIR}/licenses/GPL-3.0.txt   licenses/GPL-3.0.txt
  FILE ${CMAKE_SOURCE_DIR}/licenses/LGPL-3.0.txt  licenses/LGPL-3.0.txt
  FILE ${CMAKE_SOURCE_DIR}/licenses/LGPL-2.1.txt  licenses/LGPL-2.1.txt
  FILE ${CMAKE_SOURCE_DIR}/licenses/math-neon.txt licenses/math-neon.txt
  FILE ${CMAKE_SOURCE_DIR}/licenses/xz-0BSD.txt   licenses/xz-0BSD.txt
)
