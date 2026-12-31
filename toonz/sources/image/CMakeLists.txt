set(HEADERS
    jxlcodec.h
    tiio_jxl.h
    sgi/tiio_sgi.h
    pli/pli_io.h
    pli/tiio_pli.h
    tga/tiio_tga.h
    compatibility/inforegion.h
    compatibility/tfile_io.h
    compatibility/tnz4.h
    quantel/filequantel.h
    quantel/filequantelP.h
    quantel/tiio_quantel.h
    png/tiio_png.h
    psd/tiio_psd.h
    svg/tiio_svg.h
    tzl/tiio_tzl.h
    ../include/tnzimage.h
    ../include/tpsdlayerwriter.h
    mov/tiio_mov_proxy.h
    3gp/tiio_3gp_proxy.h
    ffmpeg/tiio_gif.h
    ffmpeg/tiio_webm.h
    ffmpeg/tiio_apng.h
    ffmpeg/tiio_mp4.h
    ffmpeg/tiio_ffmpeg.h
    ffmpeg/tiio_ff_mov.h
    sprite/tiio_sprite.h
    mesh/tiio_mesh.h
    exr/tiio_exr.h
    tzm/tiio_tzm.h
)

set(SOURCES
    tiio.cpp
    jxlcodec.cpp
    tiio_jxl.cpp
    sgi/filesgi.cpp
    pli/pli_io.cpp
    pli/tags.cpp
    pli/tiio_pli.cpp
    tga/tiio_tga.cpp
    compatibility/inforegion.c
    compatibility/tfile_io.c
    compatibility/tnz4.c
    compatibility/tnz4_cpp.cpp
    quantel/filequantel.c
    quantel/tiio_quantel.cpp
    png/tiio_png.cpp
    psd/tiio_psd.cpp
    svg/tiio_svg.cpp
    tzl/tiio_tzl.cpp
    mov/tiio_mov_proxy.cpp
    3gp/tiio_3gp_proxy.cpp
    ffmpeg/tiio_gif.cpp
    ffmpeg/tiio_webm.cpp
    ffmpeg/tiio_apng.cpp
    ffmpeg/tiio_mp4.cpp
    ffmpeg/tiio_ffmpeg.cpp
    ffmpeg/tiio_ff_mov.cpp
    sprite/tiio_sprite.cpp
    mesh/tiio_mesh.cpp
    exr/tiio_exr.cpp
    tzm/tiio_tzm.cpp
)


# Can't build this on FreeBSD: libtiff requires internal API access.
# Probably some one get luck to fix this.
if(NOT BUILD_TARGET_BSD)
    set(HEADERS ${HEADERS}
        tif/tiio_tif.h
        tzp/tiio_plt.h
        tzp/tiio_tzp.h
        tzp/toonztags.h
    )
    set(SOURCES ${SOURCES}
        tif/tiio_tif.cpp
        tzp/tiio_plt.cpp
        tzp/tiio_tzp.cpp
        tzp/toonzrle.cpp
        tzp/avl.c
    )
endif()


if(BUILD_TARGET_WIN)
    set(HEADERS ${HEADERS}
        avi/tiio_avi.h
        mov/tiio_mov.h
        3gp/tiio_3gp.h
    )
    set(SOURCES ${SOURCES}
        avi/tiio_avi.cpp
        mov/tiio_movW.cpp
        3gp/tiio_3gpW.cpp
    )
elseif(BUILD_TARGET_APPLE)
    set(HEADERS ${HEADERS}
        mov/tiio_movM.h
        3gp/tiio_3gpM.h
    )
    set(SOURCES ${SOURCES}
        mov/tiio_movM.cpp
        3gp/tiio_3gpM.cpp
    )
elseif(BUILD_TARGET_UNIX)
    set(HEADERS ${HEADERS}
        3gp/tiio_3gp_proxy.h
        mov/tiio_mov_proxy.h
    )
    set(SOURCES ${SOURCES}
        mov/tiio_mov_proxy.cpp
        3gp/tiio_3gp_proxy.cpp
    )
endif()

add_library(image SHARED ${HEADERS} ${SOURCES})

if(WITH_TRANSLATION)
    add_translation(image ${HEADERS} ${SOURCES})
    add_compile_translations_command(image image)
endif()

target_compile_definitions(image PRIVATE
    TNZIMAGE_DLL
    _USRDLL
    IMAGE_EXPORTS
)

if(BUILD_ENV_APPLE)
    set(CMAKE_SHARED_LINKER_FLAGS "${CMAKE_SHARED_LINKER_FLAGS} -Wl,-install_name,@executable_path/libimage.dylib")
    add_dependencies(image tnzcore tnzbase toonzlib)
endif()

message("subdir: image")
message("Bin: " ${CMAKE_CURRENT_BINARY_DIR})

include_directories(
    SYSTEM
    ${TIFF_INCLUDE_DIR}
)

if(NOT BUILD_TARGET_BSD)
    include_directories(
        ${SDKROOT}/LibJPEG/jpeg-9
    )
endif()


if(BUILD_ENV_MSVC)
    include_directories(
        SYSTEM
        ${SDKROOT}/libpng-1.6.21
    )
endif()
if(BUILD_TARGET_WIN AND PLATFORM EQUAL 32)
    include_directories(
        SYSTEM
        ${SDKROOT}/quicktime/QT73SDK/CIncludes
    )
endif()

_find_toonz_library(TNZLIBS "tnzcore;tnzbase;toonzlib")


if(BUILD_ENV_MSVC)
    set(EXTRA_LIBS
        ${TNZLIBS}
        vfw32.lib
    )
elseif(BUILD_ENV_APPLE)
    if(PLATFORM EQUAL 32)
        find_library(CORE_SERVICES_LIB CoreServices)
        set(OSX_10_6_SDK_PATH "")
        if(NOT OSX_10_6_SDK_PATH)
            message(FATAL_ERROR "Set variable 'OSX_10_6_SDK_PATH'")
        endif()
        find_library(QD_LIB
            NAMES QD
            PATHS OSX10_6_SDK_PATH
        )
        set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -F ${OSX_10_6_SDK_PATH}")
    endif()
    set(EXTRA_LIBS
        Qt${QT_VERSION_MAJOR}::Widgets
        ${TNZLIBS}
        ${QT_LIB}
        ${CARBON_LIB}
        ${CORE_SERVICES_LIB}
        ${QD_LIB}
    )
elseif(BUILD_ENV_UNIXLIKE)
    # Generic Unix
    set(EXTRA_LIBS
        ${TNZLIBS}
    )

    if(BUILD_TARGET_WIN)
        set(EXTRA_LIBS ${EXTRA_LIBS} -lvfw32)
    endif()
endif()

target_link_libraries(image
    PRIVATE
    OpenEXR::OpenEXR
    PUBLIC
    Qt${QT_VERSION_MAJOR}::Core
    Qt${QT_VERSION_MAJOR}::Gui
    Qt${QT_VERSION_MAJOR}::Network
    ${OT_QT_CORE5COMPAT_LIB}
    ${Z_LIB}
    ${GLUT_LIB}
    ${GL_LIB}
    ${JPEG_LIB}
    ${TIFF_LIB}
    ${PNG_LIB}
    ${EXTRA_LIBS}
)

if(BUILD_RELIABILITY_TESTS)
    add_executable(tiio_jxl_test tests/tiio_jxl_test.cpp)
    target_link_libraries(tiio_jxl_test PRIVATE image toonzlib tnzbase tnzcore)
    add_test(NAME tiio_jxl COMMAND tiio_jxl_test)
    set_tests_properties(tiio_jxl PROPERTIES TIMEOUT 60 LABELS regression)
    if(JXL_TEST_TOOLS_DIR)
        add_test(NAME tiio_jxl_roundtrip COMMAND tiio_jxl_test "${JXL_TEST_TOOLS_DIR}")
        set_tests_properties(tiio_jxl_roundtrip PROPERTIES TIMEOUT 180 LABELS regression)
    endif()
endif()

if(BUILD_EXR_TESTS)
    add_executable(tiio_exr_test tests/tiio_exr_test.cpp)
    target_link_libraries(tiio_exr_test PRIVATE image OpenEXR::OpenEXR)
    add_test(NAME tiio_exr COMMAND tiio_exr_test)

    add_executable(tiio_exr_level_test tests/tiio_exr_level_test.cpp)
    target_link_libraries(tiio_exr_level_test PRIVATE toonzlib OpenEXR::OpenEXR)
    add_test(NAME tiio_exr_level COMMAND tiio_exr_level_test)
    set_tests_properties(tiio_exr_level PROPERTIES LABELS regression)
endif()

# The public factory smoke test also covers Windows DLL builds. The larger
# direct-class suite remains non-MSVC because those classes are not exported.
if(BUILD_FFMPEG_TESTS)
    find_program(FFMPEG_TEST_EXECUTABLE ffmpeg)
    if(FFMPEG_TEST_EXECUTABLE)
        get_filename_component(FFMPEG_TEST_DIR "${FFMPEG_TEST_EXECUTABLE}" DIRECTORY)
        add_executable(ffmpeg_public_test tests/ffmpeg_public_test.cpp)
        target_link_libraries(ffmpeg_public_test PRIVATE image toonzlib)
        add_test(NAME ffmpeg_public
                 COMMAND ffmpeg_public_test "${FFMPEG_TEST_EXECUTABLE}")
        set_tests_properties(ffmpeg_public PROPERTIES TIMEOUT 180 LABELS regression)
        if(NOT BUILD_ENV_MSVC)
            find_package(Threads REQUIRED)
            add_executable(tiio_ffmpeg_test tests/tiio_ffmpeg_test.cpp)
            target_link_libraries(tiio_ffmpeg_test PRIVATE image toonzlib Threads::Threads)
            target_compile_definitions(tiio_ffmpeg_test PRIVATE
                TIIO_FFMPEG_TEST_DIR="${FFMPEG_TEST_DIR}")
            add_test(NAME tiio_ffmpeg COMMAND tiio_ffmpeg_test)
            set_tests_properties(tiio_ffmpeg PROPERTIES LABELS regression)
        endif()
    else()
        message(STATUS "No ffmpeg executable found: FFmpeg tests not registered")
    endif()
endif()

# The test initializes the public I/O factories and uses exported PSD APIs.
if(BUILD_PSD_TESTS)
    add_executable(tiio_psd_test tests/tiio_psd_test.cpp)
    target_link_libraries(tiio_psd_test PRIVATE image)
    add_test(NAME tiio_psd COMMAND tiio_psd_test)
    set_tests_properties(tiio_psd PROPERTIES LABELS regression)
endif()

if(BUILD_UI_PORT_TESTS)
    add_executable(pli_opacityprofile_test tests/pli_opacityprofile_test.cpp)
    target_link_libraries(pli_opacityprofile_test PRIVATE image tnzcore Qt${QT_VERSION_MAJOR}::Core)
    add_test(NAME ui_vector_pliprofile COMMAND pli_opacityprofile_test)
    add_executable(svg_opacity_test tests/svg_opacity_test.cpp)
    target_link_libraries(svg_opacity_test PRIVATE image Qt${QT_VERSION_MAJOR}::Widgets Qt${QT_VERSION_MAJOR}::Svg)
    add_test(NAME ui_vector_svgopacity COMMAND svg_opacity_test)
    set_tests_properties(ui_vector_svgopacity PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    # Stroke points just inside a grid line are stored on it, not a step away
    add_executable(pli_stroke_grid_test tests/pli_stroke_grid_test.cpp)
    target_link_libraries(pli_stroke_grid_test PRIVATE image tnzcore Qt${QT_VERSION_MAJOR}::Core)
    add_test(NAME pli_stroke_grid COMMAND pli_stroke_grid_test)
    set_tests_properties(pli_stroke_grid PROPERTIES TIMEOUT 60 LABELS regression)
    add_executable(svg_bounds_test tests/svg_bounds_test.cpp)
    target_link_libraries(svg_bounds_test PRIVATE image tnzcore Qt${QT_VERSION_MAJOR}::Core)
    add_test(NAME svg_bounds COMMAND svg_bounds_test)
endif()
