cmake_minimum_required(VERSION 3.16)

if(NOT DEFINED CMAKE_TOOLCHAIN_FILE)
    if(DEFINED ENV{VITASDK})
        set(CMAKE_TOOLCHAIN_FILE "$ENV{VITASDK}/share/vita.toolchain.cmake" CACHE PATH "VitaSDK toolchain")
    else()
        message(FATAL_ERROR "VITASDK is not defined!")
    endif()
endif()

project(DeepSpaceWaifuVita LANGUAGES C CXX)

include("$ENV{VITASDK}/share/vita.cmake" REQUIRED)

set(VITA_APP_NAME "Deep Space Waifu")
set(VITA_TITLEID  "DSWV00001")
set(VITA_VERSION  "01.00")
# Extra space for the PNG decoder and the audio buffers.
set(VITA_MKSFOEX_FLAGS "${VITA_MKSFOEX_FLAGS} -d ATTRIBUTE2=12")

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -O2 -Wall")
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -O2 -Wall -Wextra -fno-exceptions")

add_executable(${PROJECT_NAME}
    source/main.cpp
    source/common.cpp
    source/json.cpp
    source/assets.cpp
    source/pack.cpp
    source/audio.cpp
    source/input.cpp
    source/config.cpp
    source/draw.cpp
    source/game.cpp
    source/stage.cpp
    source/rail.cpp
    source/ui.cpp
    source/menu.cpp
    source/language.cpp
)

target_compile_definitions(${PROJECT_NAME} PRIVATE VITA_VERSION_STRING="${VITA_VERSION}")

target_link_libraries(${PROJECT_NAME}
    vita2d
    freetype
    bz2
    vorbisfile
    vorbis
    ogg
    png
    pthread
    jpeg
    z
    m
    SceAppMgr_stub
    SceAppUtil_stub
    SceAudio_stub
    SceCommonDialog_stub
    SceCtrl_stub
    SceDisplay_stub
    SceGxm_stub
    ScePgf_stub
    ScePower_stub
    SceSysmem_stub
    SceSysmodule_stub
    SceTouch_stub
)

vita_create_self(${PROJECT_NAME}.self ${PROJECT_NAME})

vita_create_vpk(DeepSpaceWaifu-Vita.vpk ${VITA_TITLEID} ${PROJECT_NAME}.self
    VERSION ${VITA_VERSION}
    NAME ${VITA_APP_NAME}
    FILE sce_sys/icon0.png sce_sys/icon0.png
    FILE sce_sys/pic0.png sce_sys/pic0.png
    FILE sce_sys/livearea/contents/bg.png sce_sys/livearea/contents/bg.png
    FILE sce_sys/livearea/contents/startup.png sce_sys/livearea/contents/startup.png
    FILE sce_sys/livearea/contents/template.xml sce_sys/livearea/contents/template.xml
)
