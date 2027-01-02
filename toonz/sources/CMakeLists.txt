cmake_minimum_required(VERSION 3.14)
# Apple's linker searches every archive on the command line, so a static
# library never needs to be repeated; with CMP0156 (CMake 3.29+) CMake stops
# repeating them. Without it the pinned OpenEXR archive appears twice on
# the FX library's link line (Homebrew's opencv_imgcodecs names
# OpenEXR::OpenEXR as a dependency) and ld warns about the duplicate.
if(APPLE AND POLICY CMP0156)
    cmake_policy(SET CMP0156 NEW)
endif()

set(CMAKE_BUILD_TYPE_INIT Release)

# Set C++17 globally 
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
message(STATUS "C++ standard: ${CMAKE_CXX_STANDARD}")

project(OpenToonz LANGUAGES C CXX)

#-----------------------------------------------------------------------------
# Platform Specific Defaults

# list of var-names
set(_init_vars)

#-----------------------------------------------------------------------------
# Select build target
set(BUILD_TARGET_WIN       OFF)
set(BUILD_TARGET_APPLE     OFF)
set(BUILD_TARGET_UNIX      OFF)
if(WIN32)
    set(BUILD_TARGET_WIN    ON)
    message(STATUS "Target system is WIN")
elseif(APPLE)
    set(BUILD_TARGET_APPLE  ON)
    message(STATUS "Target system is APPLE")
elseif(UNIX)
    set(BUILD_TARGET_UNIX   ON)
    message(STATUS "Target system is UNIX")
else()
    set(BUILD_TARGET_UNIX   ON)
    message(WARNING "Target system unknown, set UNIX by default")
    message(STATUS "Target system is UNIX (actually unknown)")
endif()

#-----------------------------------------------------------------------------
# Select build environment

set(BUILD_ENV_MSVC     OFF)
set(BUILD_ENV_APPLE    OFF)
set(BUILD_ENV_UNIXLIKE OFF)
if(MSVC)
    set(BUILD_ENV_MSVC ON)
    if(NOT BUILD_TARGET_WIN)
        message(WARNING "Build environment is MSVC, but target system is not WIN")
    endif()
    message(STATUS "Build environment is MSVC")
elseif(CMAKE_HOST_APPLE)
    set(BUILD_ENV_APPLE ON)
    if(NOT BUILD_TARGET_APPLE)
        message(WARNING "Build environment is APPLE, but target system is not APPLE")
    endif()
    message(STATUS "Build environment is APPLE")
elseif(CMAKE_HOST_UNIX OR CMAKE_COMPILER_IS_GNUCC)
    set(BUILD_ENV_UNIXLIKE ON)
    if(NOT BUILD_TARGET_UNIX AND NOT BUILD_TARGET_WIN)
        message(WARNING "Build environment is UNIXLIKE, but target system is not UNIX or WIN")
    endif()
    message(STATUS "Build environment is UNIXLIKE")
else()
    message(ERROR "Unsupported build environment, only MSVC, APPLE and UNIXLIKE are supported")
endif()


# initialize to ON
macro(option_defaults_init)
    foreach(_var ${ARGV})
        set(${_var} ON)
        list(APPEND _init_vars "${_var}")
    endforeach()
    unset(_var)
endmacro()

# remove from namespace
macro(option_defaults_clear)
    foreach(_var ${_init_vars})
        unset(${_var})
    endforeach()
    unset(_var)
    unset(_init_vars)
endmacro()

# values to initialize WITH_****
option_defaults_init(
    _init_SYSTEM_LZO
  )

# customize...
if(BUILD_ENV_MSVC)
    set(_init_SYSTEM_LZO                     OFF)
    set(_init_SYSTEM_SUPERLU                 OFF)
elseif(BUILD_ENV_APPLE)
    set(_init_SYSTEM_LZO                     OFF)
    set(_init_SYSTEM_SUPERLU                 OFF)
elseif(BUILD_ENV_UNIXLIKE)
    set(_init_SYSTEM_LZO                     ON)
    set(_init_SYSTEM_SUPERLU                 ON)
endif()


#-----------------------------------------------------------------------------
# Build Options

option(WITH_SYSTEM_LZO "Use the system LZO library instead of 'thirdparty'" ${_init_SYSTEM_LZO})
option(WITH_SYSTEM_SUPERLU "Use the system SuperLU library instead of 'thirdparty'" ${_init_SYSTEM_SUPERLU})
option(WITH_CANON "Build with Canon DSLR support - Requires Canon SDK" OFF)
option(WITH_TRANSLATION "Generate translation projects as well" ON)
option(WITH_WINTAB "(Windows only, Qt 5 only) Build with customized Qt with WinTab support. https://github.com/shun-iwasawa/qt5/releases/tag/v5.15.2_wintab" OFF)
option(ENABLE_CRASH_REPORTER_TEST
       "Include the intentional crash reporter test command" OFF)
option(WITH_PYTHON
       "Build the Python scripting (Python Console, Run Python Script) - Requires Python 3 and pybind11" OFF)

if(ENABLE_CRASH_REPORTER_TEST)
    add_definitions(-DENABLE_CRASH_REPORTER_TEST)
endif()

# Qt 5 is the supported default. Qt 6 only configures for now (the sources do
# not build with it yet, see the qt6 job of .github/workflows/nightly.yml).
set(OT_QT_MAJOR_VERSION 5 CACHE STRING "Qt major version to build against: 5, or 6 (experimental)")
set_property(CACHE OT_QT_MAJOR_VERSION PROPERTY STRINGS 5 6)
if(NOT OT_QT_MAJOR_VERSION STREQUAL "5" AND NOT OT_QT_MAJOR_VERSION STREQUAL "6")
    message(FATAL_ERROR "OT_QT_MAJOR_VERSION must be 5 or 6, not '${OT_QT_MAJOR_VERSION}'")
endif()

# avoid using again
option_defaults_clear()

# end option(...)

#-----------------------------------------------------------------------------
# Platform Architecture

if(BUILD_ENV_APPLE)
    if(NOT PLATFORM)
        set(PLATFORM 64)
    endif()
else() # Windows and Linux case
    if(CMAKE_SIZEOF_VOID_P EQUAL 8)
        set(PLATFORM 64)
        set(PLATFORM2 _64)
    elseif(CMAKE_SIZEOF_VOID_P EQUAL 4)
        set(PLATFORM 32)
        set(PLATFORM2)
    else()
        message("Warning : CMAKE_SIZEOF_VOID_P = ${CMAKE_SIZEOF_VOID_P}")
        set(PLATFORM 64)
        set(PLATFORM2 _64)
    endif()
endif()
message("PLATFORM:" ${PLATFORM})

#-----------------------------------------------------------------------------
# Third Party & System Libs

include(${CMAKE_SOURCE_DIR}/../cmake/util_compiler.cmake)

get_filename_component(SDKROOT ../../thirdparty/ ABSOLUTE)
message(STATUS "SDK Root:" ${SDKROOT})
list(APPEND CMAKE_MODULE_PATH "${CMAKE_SOURCE_DIR}/../cmake")
if(BUILD_ENV_APPLE)
    set(THIRDPARTY_LIBS_HINTS "/usr/local/Cellar/" "/opt/include" ${SDKROOT})
elseif(BUILD_ENV_MSVC OR BUILD_ENV_UNIXLIKE)
    set(THIRDPARTY_LIBS_HINTS ${SDKROOT})
endif()

if(BUILD_ENV_MSVC)
    # configure the third party libs (only once) to avoid manual copies
    message(STATUS "configure the third party libs")
    if(NOT EXISTS "${SDKROOT}/libpng-1.6.21/pnglibconf.h")
        configure_file("${SDKROOT}/libpng-1.6.21/scripts/pnglibconf.h.prebuilt"
                       "${SDKROOT}/libpng-1.6.21/pnglibconf.h" COPYONLY)
    endif()
    if(NOT EXISTS "${SDKROOT}/tiff-4.0.3/libtiff/tif_config.h")
        configure_file("${SDKROOT}/tiff-4.0.3/libtiff/tif_config.vc.h"
                       "${SDKROOT}/tiff-4.0.3/libtiff/tif_config.h" COPYONLY)
    endif()
    if(NOT EXISTS "${SDKROOT}/tiff-4.0.3/libtiff/tiffconf.h")
        configure_file("${SDKROOT}/tiff-4.0.3/libtiff/tiffconf.vc.h"
                       "${SDKROOT}/tiff-4.0.3/libtiff/tiffconf.h" COPYONLY)
    endif()
endif()

message(STATUS "Thirdparty Library Search path:" ${THIRDPARTY_LIBS_HINTS})

if(BUILD_ENV_MSVC)
    if(NOT DEFINED QT_PATH OR NOT EXISTS ${QT_PATH})
        set(QT_PATH "C:/Qt/5.15.2/msvc2019${PLATFORM2}" CACHE PATH "Qt installation directory")
        if(NOT EXISTS ${QT_PATH})
            message(FATAL_ERROR "QT_PATH not found: ${QT_PATH}. Specify QT_PATH properly.")
        endif()
    endif()
    set(QT_LIB_PATH ${QT_PATH})
    set(CMAKE_PREFIX_PATH "${CMAKE_PREFIX_PATH};${QT_PATH}/lib/cmake/")
    set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} /std:c++17 /wd4251")
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} /std:c++17 /wd4251")
    add_definitions(
        -DVC_EXTRALEAN
        -DNOMINMAX
        -D_USE_MATH_DEFINES
      )
elseif(BUILD_ENV_APPLE)
    # Try to find Qt from Homebrew if not explicitly set
    if(NOT DEFINED QT_PATH)
        if(OT_QT_MAJOR_VERSION EQUAL 6)
            set(HOMEBREW_QT_FORMULA qt)
        else()
            set(HOMEBREW_QT_FORMULA qt@5)
        endif()
        execute_process(
            COMMAND brew --prefix ${HOMEBREW_QT_FORMULA}
            OUTPUT_VARIABLE HOMEBREW_QT_PREFIX
            OUTPUT_STRIP_TRAILING_WHITESPACE
            RESULT_VARIABLE BREW_RESULT
          )
        if(NOT BREW_RESULT EQUAL 0)
            message(FATAL_ERROR "Homebrew '${HOMEBREW_QT_FORMULA}' not found. Install with 'brew install ${HOMEBREW_QT_FORMULA}' or set QT_PATH manually.")
        endif()
        set(QT_PATH "${HOMEBREW_QT_PREFIX}/lib" CACHE PATH "Qt installation directory (from Homebrew)")
        message(STATUS "Auto-detected Qt path: ${QT_PATH}")
        set(QT_LIB_PATH "${QT_PATH}")
        list(APPEND CMAKE_PREFIX_PATH "${HOMEBREW_QT_PREFIX}/lib/cmake/Qt${OT_QT_MAJOR_VERSION}")  # More precise for find_package(Qt5)
        # Conventional usage: if the QT_PATH is explicitly set
    else()
        set(QT_LIB_PATH "${QT_PATH}/")
        list(APPEND CMAKE_PREFIX_PATH "${QT_LIB_PATH}cmake/")
    endif()


    foreach(path ${CMAKE_PREFIX_PATH})
        message(STATUS "CMAKE_PREFIX_PATH: ${path}")
    endforeach()

    add_definitions(
        -DMACOSX
        -D__MACOS__
      )
    if(PLATFORM EQUAL 64)
        set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -m64 -stdlib=libc++ -fno-implicit-templates")
        set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -m64")
    elseif(PLATFORM EQUAL 32)
        set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -m32 -std=c++17 -stdlib=libc++ -fno-implicit-templates -D HAS_QUICKDRAW")
        set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -m32")
        set(CMAKE_LINKER_FLAGS "${CMAKE_LINKER_FLAGS} -m32")
    else()
        message(FATAL_ERROR "Invalid PLATFORM:" ${PLATFORM} ". 'PLATFORM' must be 32 or 64.")
    endif()
elseif(BUILD_ENV_UNIXLIKE)
    # Needed for correct Qt detection (handled by top-level 3.5+)
    # cmake_minimum_required(VERSION 2.8.12)  # Redundant and triggers <3.5 error
    set(PRELOAD_VARIABLE "LD_LIBRARY_PATH")
    if(CMAKE_SYSTEM_NAME MATCHES "Linux")
        add_definitions(-DLINUX)
    elseif(CMAKE_SYSTEM_NAME MATCHES "Haiku")
        add_definitions(-DHAIKU)
        set(PRELOAD_VARIABLE "LIBRARY_PATH")
    elseif(CMAKE_SYSTEM_NAME MATCHES "^.*BSD$|DragonFly")
        set(BUILD_TARGET_BSD ON)
        add_definitions(-D_BSD_SOURCE -DFREEBSD)
        include_directories("/usr/local/include/")
        message(STATUS "Configuring for BSD system")
    elseif(NOT BUILD_TARGET_WIN)
        message(WARNING "Support for generic Unix (Not Apple or Linux) isn't yet working!")
    endif()

    set(CMAKE_CXX_STANDARD 17)

    find_package(Qt${OT_QT_MAJOR_VERSION}Widgets)

    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
    if (NOT (CMAKE_CXX_COMPILER_ID STREQUAL "Clang"))
        set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -lstdc++")
    endif()
endif()

add_definitions(
    -DQT_GUI_LIB
    -DQT_NETWORK_LIB
    -DQT_CORE_LIB
    -DQT_SHARED
  )

# Find includes in corresponding build directories
set(CMAKE_INCLUDE_CURRENT_DIR ON)

if(BUILD_ENV_APPLE)
    set(CMAKE_MACOSX_RPATH ON)
    set(CMAKE_SKIP_BUILD_RPATH FALSE)
    set(CMAKE_BUILD_WITH_INSTALL_RPATH FALSE)
    set(CMAKE_INSTALL_RPATH ${QT_LIB_PATH})
    set(CMAKE_INSTALL_RPATH_USE_LINK_PATH TRUE)
    set(CMAKE_FIND_FRAMEWORK LAST)
    list(FIND CMAKE_PLATFORM_IMPLICIT_LINK_DIRECTORIES "${QT_LIB_PATH}" isSystemDir)
    if("${isSystemDir}" STREQUAL "-1")
        set(CMAKE_INSTALL_RPATH "${QT_LIB_PATH}")
    endif()
endif()

include_directories(
    include
  )

# QT_VERSION_MAJOR names the Qt${QT_VERSION_MAJOR}::Foo targets used by all
# the CMakeLists. It is set directly rather than with find_package(QT NAMES
# ...), which ignores Qt5_DIR / Qt6_DIR.
set(QT_VERSION_MAJOR ${OT_QT_MAJOR_VERSION})

set(OT_QT_EXTRA_COMPONENTS)
if(QT_VERSION_MAJOR EQUAL 6)
    # Qt 6 moved QOpenGLWidget to OpenGLWidgets, and QTextCodec to Core5Compat
    set(OT_QT_EXTRA_COMPONENTS OpenGLWidgets Core5Compat)
endif()

# Find the QtWidgets library
find_package(Qt${QT_VERSION_MAJOR} REQUIRED
    Core
    Gui
    Network
    OpenGL
    Svg
    Xml
    Qml
    Widgets
    PrintSupport
    LinguistTools
    Multimedia
    MultimediaWidgets
    SerialPort
    UiTools
    ${OT_QT_EXTRA_COMPONENTS}
  )
unset(OT_QT_EXTRA_COMPONENTS)

if(NOT Qt${QT_VERSION_MAJOR}Core_FOUND)
    message(FATAL_ERROR "Qt${QT_VERSION_MAJOR}Core not found check paths")
endif()
message(STATUS "Qt${QT_VERSION_MAJOR} Modules: ${Qt${QT_VERSION_MAJOR}Core_VERSION}")

# 5.14: QJSEngine::setInterrupted() (script console interruption)
set(QT_MINIMUM_VERSION 5.14.0)
if(Qt${QT_VERSION_MAJOR}Core_VERSION VERSION_LESS QT_MINIMUM_VERSION)
    MESSAGE(FATAL_ERROR "Minimum supported Qt version: ${QT_MINIMUM_VERSION}.
    Installed version: ${Qt${QT_VERSION_MAJOR}Core_VERSION}")
endif()
unset(QT_MINIMUM_VERSION)

# Qt 5's headers use stdext array iterators removed by current MSVC STL.
# Apply the portable Qt fallback before any container header, consistently in
# libraries, the application, and tests. Qt 6 and C translation units are
# unaffected. The imported Core target propagates this to every Qt consumer.
if(BUILD_ENV_MSVC AND QT_VERSION_MAJOR EQUAL 5)
    target_compile_options(Qt5::Core INTERFACE
        "$<$<COMPILE_LANGUAGE:CXX>:/FI${CMAKE_CURRENT_SOURCE_DIR}/include/qt5msvccompat.h>")
endif()

# Libraries that only Qt 6 needs, empty with Qt 5. Qt 6's OpenGL module no
# longer has QOpenGLWidget nor depends on Widgets as Qt 5's does, so every
# target linking Qt${QT_VERSION_MAJOR}::OpenGL also links
# ${OT_QT_OPENGLWIDGETS_LIB}. ${OT_QT_CORE5COMPAT_LIB} is for the QTextCodec
# users. Qt 6 links the Windows entry point itself, so it has no WinMain.
set(OT_QT_OPENGLWIDGETS_LIB)
set(OT_QT_CORE5COMPAT_LIB)
if(QT_VERSION_MAJOR EQUAL 6)
    set(OT_QT_OPENGLWIDGETS_LIB Qt6::OpenGLWidgets)
    set(OT_QT_CORE5COMPAT_LIB Qt6::Core5Compat)
    set(OT_QT_WINMAIN_LIB)
else()
    set(OT_QT_WINMAIN_LIB Qt${QT_VERSION_MAJOR}::WinMain)
endif()

# Qt-version-independent names for the Qt CMake commands: the versionless
# qt_wrap_cpp() etc. need Qt 5.15, the minimum is 5.14.
macro(ot_qt_wrap_cpp)
    if(QT_VERSION_MAJOR EQUAL 6)
        qt6_wrap_cpp(${ARGV})
    else()
        qt5_wrap_cpp(${ARGV})
    endif()
endmacro()

macro(ot_qt_add_resources)
    if(QT_VERSION_MAJOR EQUAL 6)
        qt6_add_resources(${ARGV})
    else()
        qt5_add_resources(${ARGV})
    endif()
endmacro()

macro(ot_qt_create_translation)
    if(QT_VERSION_MAJOR EQUAL 6)
        qt6_create_translation(${ARGV})
    else()
        qt5_create_translation(${ARGV})
    endif()
endmacro()

if(BUILD_ENV_MSVC)
    include_directories(
        SYSTEM
        ${SDKROOT}/glut/3.7.6/include
        ${SDKROOT}/zlib-1.2.8
        #${SDKROOT}/LibJPEG/jpeg-9
        ${SDKROOT}/libjpeg-turbo/include
      )
    add_definitions(
        -DGLUT_NO_LIB_PRAGMA
      )
endif()


if(PLATFORM EQUAL 64)
    if(BUILD_ENV_APPLE)
        # Request the modules used by image processing, camera capture and
        # calibration. Linking every installed module also pulls in unused
        # visualization libraries and their external renderer dependencies.
        find_package(OpenCV 4.1 REQUIRED COMPONENTS core imgproc imgcodecs video videoio calib3d)
        message(STATUS "OpenCV application components: ${OpenCV_LIBS}")
    elseif(BUILD_ENV_UNIXLIKE)
        find_package(OpenCV REQUIRED)
    else() # Windows case
        find_package(OpenCV 4.1 REQUIRED)
    endif()
    #include_directories(
    #    ${SDKROOT}/libjpeg-turbo64/include
    #)
    if(WITH_CANON)
        include_directories(
            ${SDKROOT}/canon/Header
          )
    endif()
endif()

get_target_property(QtCore_location Qt${QT_VERSION_MAJOR}::Core LOCATION)
get_target_property(QtWidget_location Qt${QT_VERSION_MAJOR}::Widgets LOCATION)
message(STATUS "Qt Core Location:" ${QtCore_location})

macro(_find_toonz_library OUT_LIB_LIST IN_LIB_LIST)
    set(OUTLIST "")
    foreach(arg ${IN_LIB_LIST})
        unset(COREPATH CACHE)
        # Even if you try to find, CMake might not work properly, so we just generate and return the full path
        if(BUILD_ENV_APPLE)
            set(LIBPATH "\$<TARGET_FILE:${arg}>")
        else()
            set(LIBPATH ${arg})
        endif()
        set(OUTLIST ${OUTLIST} ${LIBPATH})
    endforeach()
    set(${OUT_LIB_LIST} ${OUTLIST})
endmacro()

set(TNZSTDFX_Location)
set(TFARM_Location)

set(QT_LIB)  # avoid warning

if(BUILD_ENV_MSVC)
    set(MSVC_LIB_VERSION 2015)

    set(GLUT_LIB ${SDKROOT}/glut/3.7.6/lib/glut${PLATFORM}.lib)
    set(GL_LIB opengl32.lib)
    set(Z_LIB
    optimized ${SDKROOT}/zlib-1.2.8/lib/zlib-1.2.8_${MSVC_LIB_VERSION}${PLATFORM2}.lib
    debug ${SDKROOT}/zlib-1.2.8/lib/zlib-1.2.8_${MSVC_LIB_VERSION}${PLATFORM2}d.lib
      )
    #set(JPEG_LIB ${SDKROOT}/LibJPEG/jpeg-9/lib/LibJPEG-9_${MSVC_LIB_VERSION}${PLATFORM2}.lib)
    set(JPEG_LIB ${SDKROOT}/libjpeg-turbo/lib/jpeg-static_${MSVC_LIB_VERSION}${PLATFORM2}.lib)
    set(TURBOJPEG_LIB ${SDKROOT}/libjpeg-turbo/lib/turbojpeg-static_${MSVC_LIB_VERSION}${PLATFORM2}.lib)
    set(TIFF_INCLUDE_DIR ${SDKROOT}/tiff-4.0.3/libtiff)
    set(TIFF_LIB
    optimized ${SDKROOT}/tiff-4.0.3/lib/LibTIFF-4.0.3_${MSVC_LIB_VERSION}${PLATFORM2}.lib
    debug  ${SDKROOT}/tiff-4.0.3/lib/LibTIFF-4.0.3_${MSVC_LIB_VERSION}${PLATFORM2}d.lib
      )
    set(PNG_LIB
    optimized ${SDKROOT}/libpng-1.6.21/lib/libpng16_${MSVC_LIB_VERSION}${PLATFORM2}.lib
    debug  ${SDKROOT}/libpng-1.6.21/lib/libpng16_${MSVC_LIB_VERSION}${PLATFORM2}d.lib
      )
    set(GLEW_LIB ${SDKROOT}/glew/glew-1.9.0/lib/glew${PLATFORM}.lib)
    set(LZ4_LIB ${SDKROOT}/Lz4/Lz4_131/lz4_${PLATFORM}.lib)
    set(SUPERLU_LIB ${SDKROOT}/superlu/SuperLU_${MSVC_LIB_VERSION}_${PLATFORM}.lib)
    set(OPENBLAS_LIB ${SDKROOT}/openblas/libopenblas_${PLATFORM}.lib)
    set(USB_LIB)  # unused

    if(PLATFORM EQUAL 32)
        set(QT_LIB ${SDKROOT}/quicktime/QT73SDK/Libraries/QTMLClient.lib)
    endif()
    set(MYPAINT_LIB_INCLUDE_DIRS ${SDKROOT}/libmypaint/dist/${PLATFORM}/include/libmypaint)
    set(MYPAINT_LIB_LDFLAGS ${SDKROOT}/libmypaint/dist/${PLATFORM}/libmypaint.lib)

    if(PLATFORM EQUAL 64)
        if (WITH_CANON)
            set(CANON_LIB ${SDKROOT}/canon/library/EDSDK.lib)
        endif()
    endif()
elseif(BUILD_ENV_APPLE)
    find_library(GLUT_LIB GLUT)
    find_library(GL_LIB OpenGL)
    find_library(Z_LIB z)

    find_package(TIFF REQUIRED)
    set(TIFF_LIB ${TIFF_LIBRARY})
    # the libraries have not .pc nor preferred Find*.cmake. use custom modules.
    find_package(PNG REQUIRED)
    message("******* libpng:" ${PNG_LIBRARY})
    set(PNG_LIB ${PNG_LIBRARY})
    find_package(GLEW)

    find_package(SuperLU REQUIRED)
    set(SUPERLU_INCLUDE_DIR ${SUPERLU_INCLUDE_DIR}/superlu)
    set(SUPERLU_LIB ${SUPERLU_LIBRARY})
    message("SuperLU:" ${SUPERLU_INCLUDE_DIR})

    find_package(JPEG REQUIRED)

    # the libraries have .pc
    find_package(PkgConfig)
    if(GLEW-NOTFOUND)
        pkg_check_modules(GLEW REQUIRED glew)
    endif()
    if (TARGET GLEW::GLEW)
        set(GLEW_LIB GLEW::GLEW)
    else()
        set(GLEW_LIB ${GLEW_LIBRARIES})
    endif()

    pkg_check_modules(LZ4_LIB REQUIRED liblz4)

    message("**************** lz4 lib:" ${LZ4_LIB_INCLUDE_DIRS})
    find_path(LZ4_STATIC lz4frame_static.h PATH ${LZ4_LIB_INCLUDE_DIRS})
    if(LZ4_STATIC-FOUND)
        add_definitions(-DLZ4_STATIC)
    endif()

    pkg_check_modules(USB_LIB REQUIRED libusb-1.0)
    set(OPENBLAS_LIB) # unused?
    if(PLATFORM EQUAL 32)
        find_library(QT_LIB QuickTime)
    endif()

    set(JPEG_LIB ${JPEG_LIBRARY})
    set(LZ4_LIB ${LZ4_LIB_LDFLAGS})

    find_package(LZO REQUIRED)
    message("LZO:" ${LZO_INCLUDE_DIR})

    pkg_check_modules(MYPAINT_LIB REQUIRED libmypaint)

    set(MYPAINT_LIB_LIBRARIES ${MYPAINT_LIB_LIBRARIES} CACHE INTERNAL "")
    set(MYPAINT_LIB_INCLUDE_DIRS ${MYPAINT_LIB_INCLUDE_DIRS} CACHE INTERNAL "")

    if(PLATFORM EQUAL 64)
        pkg_check_modules(TURBOJPEG REQUIRED libturbojpeg)
        find_library(TURBOJPEG_LIB turbojpeg ${TURBOJPEG_LIBRARY_DIRS})
        message("**************** turbojpeg lib:" ${TURBOJPEG_LIB})

        if (WITH_CANON)
            set(CANON_LIB ${SDKROOT}/canon/Framework/EDSDK.framework)
        endif()
    endif()

elseif(BUILD_ENV_UNIXLIKE)
    if(BUILD_TARGET_WIN)
        find_library(GL_LIB opengl32)
        find_library(GLU_LIB glu32)
        find_library(GLUT_LIB NAMES glut freeglut)
    else()
        find_library(GL_LIB GL)
        find_library(GLU_LIB GLU)
        find_library(GLUT_LIB glut)
    endif()
    find_library(Z_LIB z)

    if(NOT BUILD_TARGET_BSD)
        find_package(TIFF REQUIRED)
    endif()
    find_package(PNG REQUIRED)
    set(PNG_LIB ${PNG_LIBRARY})
    message("******* libpng:" ${PNG_LIB})
    find_package(GLEW)

    find_package(SuperLU REQUIRED)
    set(SUPERLU_LIB ${SUPERLU_LIBRARY})

    find_package(JPEG REQUIRED)

    # the libraries have .pc
    find_package(PkgConfig)

    # This is not required for OpenToonz itself, but libtiff will pick it up if
    # present and libimage won't be aware causing linker to fail
    pkg_check_modules(LZMA liblzma)
    set(TIFF_LIB ${TIFF_LIBRARY} ${LZMA_LIBRARIES})

    if(TARGET GLEW::GLEW)
        set(GLEW_LIB GLEW::GLEW)
    elseif(GLEW_FOUND)
        set(GLEW_LIB ${GLEW_LIBRARIES})
    else()
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(GLEW REQUIRED glew)
        set(GLEW_LIB ${GLEW_LIBRARIES})
    endif()

    pkg_check_modules(LZ4_LIB REQUIRED liblz4)

    message("**************** lz4 lib:" ${LZ4_LIB_INCLUDE_DIRS})
    find_path(LZ4_STATIC lz4frame_static.h PATH ${LZ4_LIB_INCLUDE_DIRS})
    if(LZ4_STATIC-FOUND)
        add_definitions(-DLZ4_STATIC)
    endif()

    # TODO: check for them properly in some sane order with pkg-config
    find_library(OPENBLAS_LIB NAMES cblas gslcblas openblas blas)
    message("OpenBLAS:" ${OPENBLAS_LIB})

    set(JPEG_LIB ${JPEG_LIBRARY})
    set(LZ4_LIB ${LZ4_LIB_LDFLAGS})

    find_package(LZO REQUIRED)
    message("LZO:" ${LZO_INCLUDE_DIR})

    if(BUILD_TARGET_BSD OR HAIKU)
        find_library(EXECINFO_LIBRARY execinfo)
    endif()
    find_library(PTHREAD_LIBRARY pthread)

    if(NOT BUILD_TARGET_WIN)
        pkg_check_modules(USB_LIB REQUIRED libusb-1.0)
        pkg_check_modules(FREETYPE REQUIRED freetype2)
    endif()
    # Can be 'libmypaint' or 'libmypaint-1.x'
    pkg_search_module(MYPAINT_LIB REQUIRED libmypaint libmypaint-1.3>=1.3)

    if(PLATFORM EQUAL 64)
        find_library(TURBOJPEG_LIB turbojpeg)
        message("**************** turbojpeg lib:" ${TURBOJPEG_LIB})
    endif()
endif()


include(TestBigEndian)
test_big_endian(_SYSTEM_BIG_ENDIAN)
if(_SYSTEM_BIG_ENDIAN)
    add_definitions(-DTNZ_LITTLE_ENDIAN=0)
else()
    add_definitions(-DTNZ_LITTLE_ENDIAN=1)
endif()
unset(_SYSTEM_BIG_ENDIAN)


set(C_WARNINGS)
set(CXX_WARNINGS)

if(CMAKE_COMPILER_IS_GNUCC)
    ADD_CHECK_C_COMPILER_FLAG(C_WARNINGS C_WARN_WRITE_STRINGS -Wwrite-strings)
    ADD_CHECK_C_COMPILER_FLAG(C_WARNINGS C_WARN_UNDEF -Wundef)
    ADD_CHECK_C_COMPILER_FLAG(C_WARNINGS C_WARN_MISSING_DECLARATIONS -Wmissing-declarations)

    ADD_CHECK_CXX_COMPILER_FLAG(CXX_WARNINGS CXX_WARN_WRITE_STRINGS -Wwrite-strings)
    ADD_CHECK_CXX_COMPILER_FLAG(CXX_WARNINGS CXX_WARN_UNDEF -Wundef)
    ADD_CHECK_CXX_COMPILER_FLAG(CXX_WARNINGS CXX_WARN_MISSING_DECLARATIONS -Wmissing-declarations)
endif()

# Extra compiler warnings, off by default. They are only reported: no warning
# is turned into an error. Qt 5.15 already warns about deprecated Qt APIs.
option(WITH_EXTRA_WARNINGS "Report extra compiler warnings (-Wall -Wextra, /W4)" OFF)
if(WITH_EXTRA_WARNINGS)
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        ADD_CHECK_C_COMPILER_FLAG(C_WARNINGS C_WARN_ALL -Wall)
        ADD_CHECK_C_COMPILER_FLAG(C_WARNINGS C_WARN_EXTRA -Wextra)
        ADD_CHECK_CXX_COMPILER_FLAG(CXX_WARNINGS CXX_WARN_ALL -Wall)
        ADD_CHECK_CXX_COMPILER_FLAG(CXX_WARNINGS CXX_WARN_EXTRA -Wextra)
        ADD_CHECK_CXX_COMPILER_FLAG(CXX_WARNINGS CXX_WARN_NO_UNUSED_PARAMETER -Wno-unused-parameter)
    elseif(BUILD_ENV_MSVC)
        # CMAKE_CXX_FLAGS already holds /W3 and comes later on the command
        # line, so replace it instead of adding /W4
        if(CMAKE_CXX_FLAGS MATCHES "/W[0-4]")
            string(REGEX REPLACE "/W[0-4]" "/W4" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
        else()
            set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} /W4")
        endif()
    endif()
endif()


include_directories(
    SYSTEM
    BEFORE
    ${TIFF_INCLUDE_DIR}
    ${PNG_INCLUDE_DIRS}
  )

if(BUILD_ENV_MSVC OR BUILD_ENV_APPLE)
    # Handle CMake 3.30+/4.x: Force legacy module for prebuilt Boost (no config files)
    if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.30)
        cmake_policy(SET CMP0167 OLD)  # Use FindBoost module, not config
    endif()
    # Set hints/ROOT for both branches
    set(Boost_NO_BOOST_CMAKE ON)  # Explicitly disable config search
    find_path(
        BOOST_ROOT
        include/boost
        boost
        HINTS
            ${BOOST_ROOT}  # From -D or env
            ${THIRDPARTY_LIBS_HINTS}
            PATH_SUFFIXES
                boost/boost_1_89_0/  # Added recent versions (e.g., Homebrew 1.89)
                boost/boost_1_87_0/
                boost/boost_1_86_0/
                boost/boost_1_85_0/
                boost/boost_1_75_0/
                boost/boost_1_74_0/
                boost/boost_1_73_0/
                boost/boost_1_72_0/
      )
    find_package(Boost 1.55 REQUIRED)
else()
    find_package(Boost)
endif()

include_directories(
    SYSTEM
    ${Boost_INCLUDE_DIR}
    ${LZ4_LIB_INCLUDE_DIRS}
    ${USB_LIB_INCLUDE_DIRS}
    ${SUPERLU_INCLUDE_DIR}
    ${JPEG_INCLUDE_DIR}
    ${MYPAINT_LIB_INCLUDE_DIRS}
  )

if(PLATFORM EQUAL 64)
    add_definitions(-Dx64)
endif()

if(BUILD_ENV_MSVC)
    # place Toonz.exe and dlls in the same directory
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} /MP")
    # use secure functions by defaualt
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} /D _CRT_SECURE_CPP_OVERLOAD_STANDARD_NAMES=1")
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} /D _CRT_SECURE_CPP_OVERLOAD_STANDARD_NAMES_COUNT=1")
elseif(BUILD_ENV_APPLE)
    # pass
elseif(BUILD_ENV_UNIXLIKE)
    set(EXECUTABLE_OUTPUT_PATH ${CMAKE_BINARY_DIR}/bin)

    # build tree mirrors the installed bin/lib layout
    set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib/opentoonz)
    set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib/opentoonz)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

    if(CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT)
        set(CMAKE_INSTALL_PREFIX "/opt/opentoonz" CACHE PATH "OpenToonz install prefix" FORCE)
    endif()

    # $ORIGIN RPATH: bin/<exe> finds ../lib/opentoonz, libraries find
    # siblings. The build tree mirrors that layout, so no relink on install.
    set(CMAKE_INSTALL_RPATH "$ORIGIN/../lib/opentoonz:$ORIGIN")
    set(CMAKE_BUILD_WITH_INSTALL_RPATH TRUE)
endif()

if(BUILD_ENV_MSVC AND MSVC_VERSION EQUAL 1800)
    # Visual C++ 2013 cannot handle UTF-8 without BOM
    # Non-ascii characters in comments would not be a problem
    add_compile_options("/wd4819")
endif()

# =============================================================================
# Translation compilation (.ts -> .qm) and folder renaming
# =============================================================================
if(WITH_TRANSLATION)

    # ---------------------------------------------------------------------
    # Language data and display names
    # ---------------------------------------------------------------------
    set(LANG_CODES
    japanese italian french spanish chinese german russian korean czech portuguese_brazil
      )

    set(LANG_DISPLAY_NAMES
    "日本語" "Italiano" "Français" "Español" "中文" "Deutsch" "Русский" "한국어" "Čeština" "Portuguese"
      )

    # Qt 6's LinguistTools has no Qt6_LRELEASE_EXECUTABLE, only the target
    if(QT_VERSION_MAJOR EQUAL 6)
        set(OT_QT_LRELEASE_EXECUTABLE Qt6::lrelease)
    else()
        set(OT_QT_LRELEASE_EXECUTABLE ${Qt5_LRELEASE_EXECUTABLE})
    endif()

    # Ship Qt's standard dialog captions alongside the native catalogs. A
    # packaged app must not depend on a developer SDK's translation directory.
    set(QT_LANGUAGE_LOCALES ja it fr es zh_CN de ru ko cs pt_BR)
    if(TARGET Qt${QT_VERSION_MAJOR}::qmake)
        get_target_property(OT_QMAKE_FOR_TRANSLATIONS Qt${QT_VERSION_MAJOR}::qmake IMPORTED_LOCATION)
    else()
        find_program(OT_QMAKE_FOR_TRANSLATIONS NAMES qmake6 qmake REQUIRED)
    endif()
    execute_process(COMMAND "${OT_QMAKE_FOR_TRANSLATIONS}" -query QT_INSTALL_TRANSLATIONS
        OUTPUT_VARIABLE OT_QT_TRANSLATION_DIR OUTPUT_STRIP_TRAILING_WHITESPACE
        RESULT_VARIABLE OT_QT_TRANSLATION_QUERY)
    if(NOT OT_QT_TRANSLATION_QUERY EQUAL 0)
        message(FATAL_ERROR "Unable to locate Qt translation catalogs")
    endif()
    set(need_qt_catalog_sources FALSE)
    foreach(locale ${QT_LANGUAGE_LOCALES})
        if(NOT EXISTS "${OT_QT_TRANSLATION_DIR}/qtbase_${locale}.qm")
            set(need_qt_catalog_sources TRUE)
        endif()
    endforeach()
    if(need_qt_catalog_sources)
        # Some custom Qt distributions omit catalogs. Compile the missing
        # translations from a pinned release of the corresponding major line.
        include(FetchContent)
        if(QT_VERSION_MAJOR EQUAL 6)
            set(qt_translation_revision abe01d7de31d311db8bc485d4e7e8d0c30493425)
        else()
            set(qt_translation_revision 388e4f32ed4b28d92bd61b917ba0e6b910e2784d)
        endif()
        FetchContent_Declare(ui_qt_translations
            GIT_REPOSITORY https://github.com/qt/qttranslations.git
            GIT_TAG ${qt_translation_revision}
            SOURCE_SUBDIR translation-data-only)
        FetchContent_MakeAvailable(ui_qt_translations)
        if(EXISTS "${ui_qt_translations_SOURCE_DIR}/LICENSE.GPL3-EXCEPT")
            configure_file("${ui_qt_translations_SOURCE_DIR}/LICENSE.GPL3-EXCEPT"
                "${CMAKE_SOURCE_DIR}/../../stuff/doc/LICENSE-Qt-translations.txt" COPYONLY)
        else()
            file(COPY "${ui_qt_translations_SOURCE_DIR}/LICENSES/"
                DESTINATION "${CMAKE_SOURCE_DIR}/../../stuff/doc/qt-translations-licenses")
        endif()
    endif()
    set(ui_qt_catalog_outputs)
    foreach(index RANGE 0 9)
        list(GET QT_LANGUAGE_LOCALES ${index} locale)
        list(GET LANG_DISPLAY_NAMES ${index} display)
        set(qt_catalog "${OT_QT_TRANSLATION_DIR}/qtbase_${locale}.qm")
        set(qt_destination "${CMAKE_SOURCE_DIR}/../../stuff/config/loc/${display}/qtbase.qm")
        if(EXISTS "${qt_catalog}")
            configure_file("${qt_catalog}" "${qt_destination}" COPYONLY)
        else()
            set(qt_source "${ui_qt_translations_SOURCE_DIR}/translations/qtbase_${locale}.ts")
            if(NOT EXISTS "${qt_source}")
                message(FATAL_ERROR "Missing Qt translation source for ${locale}")
            endif()
            add_custom_command(OUTPUT "${qt_destination}"
                COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_SOURCE_DIR}/../../stuff/config/loc/${display}"
                # Qt 5's Windows command-line parser loses non-ASCII output
                # arguments. Compile to an ASCII filename, then let CMake's
                # Unicode-aware file operation install the display-name path.
                COMMAND ${OT_QT_LRELEASE_EXECUTABLE} "${qt_source}"
                    -qm "${CMAKE_CURRENT_BINARY_DIR}/qtbase_${locale}.qm"
                COMMAND ${CMAKE_COMMAND} -E rename
                    "${CMAKE_CURRENT_BINARY_DIR}/qtbase_${locale}.qm" "${qt_destination}"
                DEPENDS "${qt_source}" VERBATIM)
            list(APPEND ui_qt_catalog_outputs "${qt_destination}")
        endif()
    endforeach()
    add_custom_target(ui_qt_catalogs ALL DEPENDS ${ui_qt_catalog_outputs})

    list(LENGTH LANG_CODES CODE_COUNT)
    list(LENGTH LANG_DISPLAY_NAMES DISPLAY_COUNT)
    if(NOT CODE_COUNT EQUAL DISPLAY_COUNT)
        message(FATAL_ERROR "LANG_CODES and LANG_DISPLAY_NAMES must have the same length!")
    endif()
    
    # -------------------------------------------------------------------------
    # translate_update_** projects for lupdate (update .ts files)
    # -------------------------------------------------------------------------
    function(add_translation module)
        # One call per language: Qt 5.15.13 and later name the lupdate stamp
        # and list files after the .ts file alone, and every language's file
        # has the same name, so a single call made duplicate custom rules and
        # configuring with WITH_TRANSLATION failed. Each language gets its own
        # binary directory for them (the macro reads CMAKE_CURRENT_BINARY_DIR).
        set(message)
        set(binary_dir "${CMAKE_CURRENT_BINARY_DIR}")
        foreach(lang ${LANG_CODES})
            set(name "${CMAKE_SOURCE_DIR}/translations/${lang}/${module}.ts")
            set_source_files_properties(${name} PROPERTIES
                OUTPUT_LOCATION "${CMAKE_BINARY_DIR}/loc/${lang}"
            )
            set(CMAKE_CURRENT_BINARY_DIR "${binary_dir}/translations/${lang}")
            file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}${CMAKE_FILES_DIRECTORY}")
            ot_qt_create_translation(language_message ${name} ${ARGN})
            list(APPEND message ${language_message})
        endforeach()
        set(CMAKE_CURRENT_BINARY_DIR "${binary_dir}")

        add_custom_target("translate_update_${module}" DEPENDS ${message})
        set_target_properties("translate_update_${module}" PROPERTIES
            EXCLUDE_FROM_DEFAULT_BUILD TRUE
        )
    endfunction()

    # ---------------------------------------------------------------------
    # add lrelease command (compiling .ts -> .qm) to each project
    # ---------------------------------------------------------------------
    function(add_compile_translations_command module ts_name)
        set(qm_files "")
        list(LENGTH LANG_CODES NUM_LANGS)
        math(EXPR LAST_INDEX "${NUM_LANGS}-1")
        foreach(idx RANGE 0 ${LAST_INDEX})
            list(GET LANG_CODES ${idx} lang)
            list(GET LANG_DISPLAY_NAMES ${idx} lang_disp_name)
            set(ts_file "${CMAKE_SOURCE_DIR}/translations/${lang}/${ts_name}.ts")
            set(qm_dir  "${CMAKE_BINARY_DIR}/../../stuff/config/loc/${lang_disp_name}")
            set(qm_file "${qm_dir}/${ts_name}.qm")
            # Temporarily generate qm files directly under loc, then rename them to respective language folders
            set(qm_tmp_dir  "${CMAKE_BINARY_DIR}/../../stuff/config/loc")
            set(qm_tmp_file "${qm_tmp_dir}/${lang}_${ts_name}.qm")

            # Ensure output directory exists at configure time (safe for parallel builds)
            file(MAKE_DIRECTORY "${qm_dir}")

            if(EXISTS "${ts_file}")
                add_custom_command(
                    TARGET "${module}" POST_BUILD 
                    COMMAND ${OT_QT_LRELEASE_EXECUTABLE} "${ts_file}" -qm "${qm_tmp_file}"
                    COMMAND ${CMAKE_COMMAND} -E rename ${qm_tmp_file} ${qm_file}
                    DEPENDS "${ts_file}"
                    BYPRODUCTS "${qm_file}"
                    COMMENT "lrelease ${lang_disp_name}/${ts_name}.qm"
                    VERBATIM
                  )
            endif()
        endforeach()
    endfunction()
endif()

set(CMAKE_C_FLAGS "${C_WARNINGS} ${CMAKE_C_FLAGS}")
set(CMAKE_CXX_FLAGS "${CXX_WARNINGS} ${CMAKE_CXX_FLAGS}")

include("${CMAKE_CURRENT_SOURCE_DIR}/../cmake/OpenEXR.cmake")
include("${CMAKE_CURRENT_SOURCE_DIR}/../cmake/Partio.cmake")

# BUILD_TESTS turns on every regression test below and in the subdirectories,
# except the standalone GLB library suite, which builds on its own from
# glb/. Each suite keeps its own option and can still be set alone.
option(BUILD_TESTS "Build all regression tests and register them with ctest" OFF)
option(BUILD_SEEXPR_TESTS "Build native SeExpr language, rendering and authoring regression tests" ${BUILD_TESTS})
option(BUILD_SEEXPR_PYTHON "Build the optional SeExpr Python AST bindings" OFF)
option(BUILD_RELIABILITY_TESTS "Build raster, cache, save and selection regression tests" ${BUILD_TESTS})
option(BUILD_OTLUT_TESTS "Build OTLUT generator and reader regression tests" ${BUILD_TESTS})
option(BUILD_CADMIUM_TESTS "Build Cadmium native adapter and workflow tests" ${BUILD_TESTS})
option(BUILD_UI_PORT_TESTS "Build native UI behavior regression tests" ${BUILD_TESTS})
option(BUILD_CELFX_TESTS "Build cel effect rendering and UI regression tests" ${BUILD_TESTS})
option(BUILD_EXR_TESTS "Build the OpenEXR image I/O and level source regression tests" ${BUILD_TESTS})
option(BUILD_EXR_AOV_FX_TESTS "Build the OpenEXR AOV FX regression test" ${BUILD_TESTS})
option(BUILD_FRAME_STRIPS_TESTS "Build the parallel frame strips render regression test" ${BUILD_TESTS})
option(BUILD_FFMPEG_TESTS "Build the FFmpeg export regression test (needs an ffmpeg executable at configure time)" ${BUILD_TESTS})
option(BUILD_SCRIPT_TESTS "Build the script engine (QJSEngine bindings) regression test" ${BUILD_TESTS})
option(BUILD_PSD_TESTS "Build the PSD image writer regression test" ${BUILD_TESTS})
option(BUILD_TGL_BATCH_TESTS "Build the tgl::Batch vertex generation test" ${BUILD_TESTS})
option(BUILD_TNZTOOLS_TESTS "Build the tnztools helper regression tests" ${BUILD_TESTS})
option(BUILD_FUZZ_TESTS "Build the file loader robustness tests (corrupt TIStream, PLI and PSD files)" ${BUILD_TESTS})
# libFuzzer binaries of the same harnesses, run by hand (see fuzz/CMakeLists.txt)
option(WITH_LIBFUZZER "Also build libFuzzer binaries of the file loader robustness tests (Clang only, not run by ctest)" OFF)
if(WITH_LIBFUZZER AND NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR "WITH_LIBFUZZER needs Clang (found ${CMAKE_CXX_COMPILER_ID})")
endif()

# Python scripting: only with WITH_PYTHON, the default build needs neither
# Python nor pybind11
if(WITH_PYTHON)
    find_package(Python3 3.10 REQUIRED COMPONENTS Interpreter Development)
    # found after Python3, pybind11 uses its targets. With Python >= 3.10
    # and pybind11 >= 2.11 a failed interpreter start throws an exception
    # instead of aborting the application.
    find_package(pybind11 2.11 CONFIG QUIET)
    if(NOT pybind11_FOUND)
        message(STATUS "pybind11 not found: using pybind11 v2.13.6 from GitHub")
        include(FetchContent)
        FetchContent_Declare(pybind11
            GIT_REPOSITORY https://github.com/pybind/pybind11.git
            GIT_TAG v2.13.6
            GIT_SHALLOW TRUE
        )
        FetchContent_MakeAvailable(pybind11)
    endif()
    message(STATUS "Python scripting: Python ${Python3_VERSION}")
endif()
option(BUILD_AM_LEVEL_TESTS "Build native A:M level and stage regression tests" OFF)
if(BUILD_EXR_TESTS OR BUILD_EXR_AOV_FX_TESTS OR BUILD_AM_LEVEL_TESTS)
    enable_testing()
endif()
# Diagnostics uses a pinned, header-only logging backend. Do not add the
# example applications, shared library, or upstream test dependencies.
include(FetchContent)
set(SPDLOG_BUILD_EXAMPLE OFF CACHE BOOL "" FORCE)
set(SPDLOG_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(SPDLOG_BUILD_BENCH OFF CACHE BOOL "" FORCE)
set(SPDLOG_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_Declare(spdlog
    GIT_REPOSITORY https://github.com/gabime/spdlog.git
    GIT_TAG 48bcf39a661a13be22666ac64db8a7f886f2637e
)
FetchContent_MakeAvailable(spdlog)
find_package(Threads REQUIRED)
# Keep the upstream license in the application data distributed by all three
# packaging workflows, including the header-only use.
configure_file("${spdlog_SOURCE_DIR}/LICENSE"
    "${CMAKE_SOURCE_DIR}/../../stuff/doc/LICENSE-spdlog.txt" COPYONLY)

# Always: each test has its own BUILD_*_TESTS option, and a test configured
# without BUILD_TESTS must still be found by ctest
enable_testing()

add_subdirectory(tnzcore)
include("${CMAKE_CURRENT_SOURCE_DIR}/../cmake/SeExpr.cmake")
if(BUILD_SEEXPR_PYTHON)
    find_package(Python3 3.10 REQUIRED COMPONENTS Interpreter Development.Module)
    add_subdirectory(seexprpython)
endif()
if(BUILD_RELIABILITY_TESTS)
    # A test with the LABELS regression property is run by the build workflows
    # through ci-scripts/run_regression_tests.py, on every platform where it is
    # registered. Give a new test that label in its set_tests_properties, or
    # list it with a reason in ci-scripts/regression_exempt.txt.
    # Declare consumers outside tnzcore's directory so they do not inherit
    # its DLL export definitions on Windows.
    if(BUILD_ENV_APPLE)
        add_executable(macoschannelorder_test tnzcore/tests/macoschannelorder_test.cpp)
        add_test(NAME macoschannelorder COMMAND macoschannelorder_test)
    endif()
    add_executable(rasterallocation_test tnzcore/tests/rasterallocation_test.cpp)
    target_link_libraries(rasterallocation_test PRIVATE tnzcore Qt${QT_VERSION_MAJOR}::Core)
    add_test(NAME rasterallocation COMMAND rasterallocation_test)
    set_tests_properties(rasterallocation PROPERTIES LABELS regression)
    add_executable(rasterrelease_test tnzcore/tests/rasterrelease_test.cpp)
    target_link_libraries(rasterrelease_test PRIVATE tnzcore Qt${QT_VERSION_MAJOR}::Core)
    add_test(NAME rasterrelease COMMAND rasterrelease_test)
    set_tests_properties(rasterrelease PROPERTIES LABELS regression)
    add_executable(tenvunicodepath_test tnzcore/tests/tenvunicodepath_test.cpp)
    target_link_libraries(tenvunicodepath_test PRIVATE tnzcore Qt${QT_VERSION_MAJOR}::Core)
    add_test(NAME tenvunicodepath COMMAND tenvunicodepath_test)
    set_tests_properties(tenvunicodepath PROPERTIES LABELS regression)
    add_executable(stuffsync_test tnzcore/tests/stuffsync_test.cpp)
    target_link_libraries(stuffsync_test PRIVATE tnzcore Qt${QT_VERSION_MAJOR}::Core)
    add_test(NAME stuffsync COMMAND stuffsync_test)
    set_tests_properties(stuffsync PROPERTIES LABELS regression)
    add_executable(ropmin_test tnzcore/tests/ropmin_test.cpp)
    target_link_libraries(ropmin_test PRIVATE tnzcore Qt${QT_VERSION_MAJOR}::Core)
    add_test(NAME ropmin COMMAND ropmin_test)
    set_tests_properties(ropmin PROPERTIES LABELS regression)
    add_executable(spectrum_test tnzcore/tests/spectrum_test.cpp)
    target_link_libraries(spectrum_test PRIVATE tnzcore Qt${QT_VERSION_MAJOR}::Core)
    add_test(NAME spectrum COMMAND spectrum_test)
    set_tests_properties(spectrum PROPERTIES LABELS regression)
    add_executable(angularsubdivision_test tnzcore/tests/angularsubdivision_test.cpp)
    target_include_directories(angularsubdivision_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/common/tvrender)
    target_link_libraries(angularsubdivision_test PRIVATE tnzcore Qt${QT_VERSION_MAJOR}::Core)
    add_test(NAME angularsubdivision COMMAND angularsubdivision_test)
    set_tests_properties(angularsubdivision PROPERTIES LABELS regression)
    add_executable(erodilate_test tnzcore/tests/erodilate_test.cpp)
    target_link_libraries(erodilate_test PRIVATE tnzcore Qt${QT_VERSION_MAJOR}::Core)
    add_test(NAME erodilate COMMAND erodilate_test)
    set_tests_properties(erodilate PROPERTIES LABELS regression)
    add_executable(drawutil_test tnzcore/tests/drawutil_test.cpp)
    target_link_libraries(drawutil_test PRIVATE tnzcore Qt${QT_VERSION_MAJOR}::Core)
    add_test(NAME drawutil COMMAND drawutil_test)
    add_executable(swap24_test sound/tests/swap24_test.cpp sound/tsioutils.cpp)
    target_link_libraries(swap24_test PRIVATE tnzcore Qt${QT_VERSION_MAJOR}::Core)
    add_test(NAME swap24 COMMAND swap24_test)
    set_tests_properties(swap24 PROPERTIES LABELS regression)
    add_executable(byteswap_test sound/tests/byteswap_test.cpp)
    target_link_libraries(byteswap_test PRIVATE tnzcore Qt${QT_VERSION_MAJOR}::Core)
    add_test(NAME byteswap COMMAND byteswap_test)
    set_tests_properties(byteswap PROPERTIES LABELS regression)
    add_executable(soundsample_conversion_test sound/tests/soundsample_conversion_test.cpp)
    target_link_libraries(soundsample_conversion_test PRIVATE tnzcore Qt${QT_VERSION_MAJOR}::Core)
    add_test(NAME soundsample_conversion COMMAND soundsample_conversion_test)
    set_tests_properties(soundsample_conversion PROPERTIES LABELS regression)
    add_executable(aiff_reader_test sound/tests/aiff_reader_test.cpp
        sound/aiff/tsio_aiff.cpp sound/tsioutils.cpp)
    target_include_directories(aiff_reader_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/sound)
    target_link_libraries(aiff_reader_test PRIVATE tnzcore Qt${QT_VERSION_MAJOR}::Core)
    add_test(NAME aiff_reader COMMAND aiff_reader_test)
    set_tests_properties(aiff_reader PROPERTIES LABELS regression)
    add_executable(wav_reader_test sound/tests/wav_reader_test.cpp
        sound/wav/tsio_wav.cpp sound/tsioutils.cpp)
    target_include_directories(wav_reader_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/sound)
    target_link_libraries(wav_reader_test PRIVATE tnzcore Qt${QT_VERSION_MAJOR}::Core)
    add_test(NAME wav_reader COMMAND wav_reader_test)
    set_tests_properties(wav_reader PROPERTIES LABELS regression)
    # A root folder named on the command line is registered under the root
    # variable, so an explicit -TOONZROOT is respected
    add_executable(tenv_argpath_test common/tapptools/tests/tenv_argpath_test.cpp)
    target_link_libraries(tenv_argpath_test PRIVATE tnzcore Qt${QT_VERSION_MAJOR}::Core)
    add_test(NAME tenv_argpath COMMAND tenv_argpath_test)
    set_tests_properties(tenv_argpath PROPERTIES TIMEOUT 60 LABELS regression)
    add_executable(timagecache_test common/tcache/tests/timagecache_test.cpp)
    target_include_directories(timagecache_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/common/tsystem)
    target_link_libraries(timagecache_test PRIVATE tnzcore Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CXX_COMPILER_ID MATCHES "^(GNU|Clang)$")
        # Standalone LSan intercepts allocations from tnzcore too; only this
        # test executable links the runtime. Shipping targets remain unchanged.
        target_link_options(timagecache_test PRIVATE -fsanitize=leak)
    endif()
    add_test(NAME timagecache COMMAND timagecache_test)
    set_tests_properties(timagecache PROPERTIES TIMEOUT 120 LABELS regression)
    add_executable(executor_submission_test common/tcore/tests/executor_submission_test.cpp)
    target_link_libraries(executor_submission_test PRIVATE tnzcore Qt${QT_VERSION_MAJOR}::Core)
    add_test(NAME executor_submission COMMAND executor_submission_test)
    set_tests_properties(executor_submission PROPERTIES TIMEOUT 60 LABELS regression)
    # Damaged palette files and texture styles read without a scene. The
    # texture style is in toonzlib.
    add_executable(malformed_palette_test toonzlib/tests/malformed_palette_test.cpp)
    target_link_libraries(malformed_palette_test PRIVATE
        toonzlib image tnzcore Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui)
    add_dependencies(malformed_palette_test lzocompress lzodecompress)
    if(BUILD_ENV_APPLE)
        # A TZL palette is compressed by helpers found beside the running
        # executable. macOS test binaries live outside the application bundle.
        add_custom_command(TARGET malformed_palette_test POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                $<TARGET_FILE:lzocompress> $<TARGET_FILE:lzodecompress>
                $<TARGET_FILE_DIR:malformed_palette_test>
            VERBATIM)
    endif()
    add_test(NAME malformed_palette COMMAND malformed_palette_test)
    set_tests_properties(malformed_palette PROPERTIES TIMEOUT 120 LABELS regression)
    # The LZO raster codec through its two programs: a tiny raster, one larger
    # than the pipes, and several at once
    add_executable(tcodec_lzo_test common/trasterimage/tests/tcodec_lzo_test.cpp)
    target_link_libraries(tcodec_lzo_test PRIVATE
        tnzcore Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui Threads::Threads)
    add_dependencies(tcodec_lzo_test lzocompress lzodecompress)
    if(BUILD_ENV_APPLE)
        # The programs are found beside the running executable.
        add_custom_command(TARGET tcodec_lzo_test POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                $<TARGET_FILE:lzocompress> $<TARGET_FILE:lzodecompress>
                $<TARGET_FILE_DIR:tcodec_lzo_test>
            VERBATIM)
    endif()
    add_test(NAME tcodec_lzo COMMAND tcodec_lzo_test)
    set_tests_properties(tcodec_lzo PROPERTIES TIMEOUT 120 LABELS regression)
    # A vector drawing keeps its stroke order and group tree through a PLI
    # save and load, also after a merge into an entered group
    add_executable(svg_parser_regression image/tests/svg_parser_regression.cpp)
    target_link_libraries(svg_parser_regression PRIVATE tnzcore Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui)
    foreach(svg_case normal id width height rgb-first rgb-second)
        add_test(NAME svg_parser_${svg_case} COMMAND svg_parser_regression ${svg_case})
        set_tests_properties(svg_parser_${svg_case} PROPERTIES TIMEOUT 30 LABELS regression)
    endforeach()

    add_executable(groupstrokeorder_test image/tests/groupstrokeorder_test.cpp)
    target_link_libraries(groupstrokeorder_test PRIVATE image tnzcore Qt${QT_VERSION_MAJOR}::Core)
    add_test(NAME groupstrokeorder COMMAND groupstrokeorder_test)
    set_tests_properties(groupstrokeorder PROPERTIES TIMEOUT 60 LABELS regression)
    # The native vector drawing operations (TVectorImage, TRegion) that the
    # tools and the worker rely on
    add_executable(vectorimage_test common/tvectorimage/tests/vectorimage_test.cpp)
    target_link_libraries(vectorimage_test PRIVATE tnzcore Qt${QT_VERSION_MAJOR}::Core)
    add_test(NAME vectorimage COMMAND vectorimage_test)
    set_tests_properties(vectorimage PROPERTIES TIMEOUT 60 LABELS regression)
    # removeStroke hands the stroke to its caller and frees the rest of its
    # slot; the leak sanitizer, linked into this executable alone on Linux,
    # finds a slot left behind
    add_executable(vectorimage_removestroke_test common/tvectorimage/tests/removestroke_test.cpp)
    target_link_libraries(vectorimage_removestroke_test PRIVATE tnzcore Qt${QT_VERSION_MAJOR}::Core)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CXX_COMPILER_ID MATCHES "^(GNU|Clang)$")
        target_link_options(vectorimage_removestroke_test PRIVATE -fsanitize=leak)
    endif()
    add_test(NAME vectorimage_removestroke COMMAND vectorimage_removestroke_test)
    set_tests_properties(vectorimage_removestroke PROPERTIES TIMEOUT 60 LABELS regression)
    # A scanned black-and-white image is written with the one-bit choice of the
    # writer's "Bits Per Pixel" property, where the format has one
    add_executable(bitsperpixel_test image/tests/bitsperpixel_test.cpp)
    target_link_libraries(bitsperpixel_test PRIVATE image tnzbase tnzcore Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui)
    add_test(NAME bitsperpixel COMMAND bitsperpixel_test)
    set_tests_properties(bitsperpixel PROPERTIES TIMEOUT 60 LABELS regression)
    # A palette BMP opens with the colours of its palette, not as a greymap
    # of the red channel
    add_executable(bmppalette_test image/tests/bmppalette_test.cpp)
    target_link_libraries(bmppalette_test PRIVATE image tnzbase tnzcore Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui)
    add_test(NAME bmppalette COMMAND bmppalette_test)
    set_tests_properties(bmppalette PROPERTIES TIMEOUT 60 LABELS regression)
    # A style parameter stays inside its declared range, by default and
    # through a PLI save
    add_executable(pli_style_range_test image/tests/pli_style_range_test.cpp)
    target_link_libraries(pli_style_range_test PRIVATE image colorfx tnzcore Qt${QT_VERSION_MAJOR}::Core)
    add_test(NAME pli_style_range COMMAND pli_style_range_test)
    set_tests_properties(pli_style_range PROPERTIES TIMEOUT 60 LABELS regression)
    # A PLI of a format version the reader does not read, older or newer, fails
    # with an error that names the version
    add_executable(pli_version_test image/tests/pli_version_test.cpp)
    target_link_libraries(pli_version_test PRIVATE image tnzcore Qt${QT_VERSION_MAJOR}::Core)
    add_test(NAME pli_version COMMAND pli_version_test)
    set_tests_properties(pli_version PROPERTIES TIMEOUT 60 LABELS regression)
endif()
if(BUILD_TGL_BATCH_TESTS)
    add_subdirectory(common/tgl/tests tglbatchtests)
endif()
add_subdirectory(tnzbase)
if(BUILD_RELIABILITY_TESTS)
    add_executable(trenderer_startup_test common/tfx/tests/trenderer_startup_test.cpp)
    target_link_libraries(trenderer_startup_test PRIVATE tnzbase tnzcore Qt${QT_VERSION_MAJOR}::Core)
    add_test(NAME trenderer_startup COMMAND trenderer_startup_test)
    set_tests_properties(trenderer_startup PROPERTIES TIMEOUT 60 LABELS regression)
    add_executable(rasterfx_bbox_test common/tfx/tests/rasterfx_bbox_test.cpp)
    target_link_libraries(rasterfx_bbox_test PRIVATE tnzbase tnzcore Qt${QT_VERSION_MAJOR}::Core)
    add_test(NAME rasterfx_bbox COMMAND rasterfx_bbox_test)
    set_tests_properties(rasterfx_bbox PROPERTIES TIMEOUT 60 LABELS regression)
    # Frame-to-parameter inversion of speed-in/speed-out curve segments
    add_executable(cubicbezier_test common/tparam/tests/cubicbezier_test.cpp)
    target_link_libraries(cubicbezier_test PRIVATE tnzbase tnzcore Qt${QT_VERSION_MAJOR}::Core)
    add_test(NAME cubicbezier COMMAND cubicbezier_test)
    set_tests_properties(cubicbezier PROPERTIES TIMEOUT 60 LABELS regression)
    # A cloned spectrum parameter holds its source's flags
    add_executable(spectrumparamclone_test common/tparam/tests/spectrumparamclone_test.cpp)
    target_link_libraries(spectrumparamclone_test PRIVATE tnzbase tnzcore Qt${QT_VERSION_MAJOR}::Core)
    add_test(NAME spectrumparamclone COMMAND spectrumparamclone_test)
    set_tests_properties(spectrumparamclone PROPERTIES TIMEOUT 60 LABELS regression)
    # External-program effects start a program only when allowed, and only an
    # installed declaration's program
    add_executable(externalprogramgate_test tnzbase/tests/externalprogramgate_test.cpp)
    target_link_libraries(externalprogramgate_test PRIVATE tnzbase tnzcore Qt${QT_VERSION_MAJOR}::Core)
    add_test(NAME externalprogramgate COMMAND externalprogramgate_test)
    set_tests_properties(externalprogramgate PROPERTIES TIMEOUT 60 LABELS regression)
    add_executable(renderoutputbudget_test common/tfx/tests/renderoutputbudget_test.cpp)
    target_include_directories(renderoutputbudget_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/common/tfx)
    add_test(NAME renderoutputbudget COMMAND renderoutputbudget_test)
    set_tests_properties(renderoutputbudget PROPERTIES LABELS regression)
endif()
add_subdirectory(tnzext)
add_subdirectory(toonzlib)
if(BUILD_RELIABILITY_TESTS)
    # Damaged scene files: rejected with a TException in bounded time, memory
    # and stack (see the test for the cases)
    add_executable(malformed_scene_test toonzlib/tests/malformed_scene_test.cpp)
    target_link_libraries(malformed_scene_test PRIVATE
        toonzlib tnzbase tnzcore Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui)
    if(WIN32)
        target_link_libraries(malformed_scene_test PRIVATE Psapi)
    endif()
    add_test(NAME malformed_scene COMMAND malformed_scene_test)
    set_tests_properties(malformed_scene PROPERTIES TIMEOUT 300 LABELS regression)

    # Unknown top-level scene data is kept and written back by a save; tags a
    # loader skips below the top level are recorded
    add_executable(opaque_scene_data_test toonzlib/tests/opaque_scene_data_test.cpp)
    target_link_libraries(opaque_scene_data_test PRIVATE
        toonzlib tnzbase tnzcore Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui)
    add_test(NAME opaque_scene_data COMMAND opaque_scene_data_test)
    set_tests_properties(opaque_scene_data PROPERTIES TIMEOUT 60 LABELS regression)

    # A sub-xsheet saved without an <output> entry loads with a default output
    # node and builds its FX tree instead of crashing
    add_executable(subxsheet_output_test toonzlib/tests/subxsheet_output_test.cpp)
    target_link_libraries(subxsheet_output_test PRIVATE
        toonzlib tnzbase tnzcore Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui)
    add_test(NAME subxsheet_output COMMAND subxsheet_output_test)
    set_tests_properties(subxsheet_output PROPERTIES TIMEOUT 60 LABELS regression)

    # Two saves of one scene write its effects in the same order, whatever
    # their addresses
    add_executable(scene_save_order_test toonzlib/tests/scene_save_order_test.cpp)
    target_link_libraries(scene_save_order_test PRIVATE
        toonzlib tnzbase tnzcore Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui)
    add_test(NAME scene_save_order COMMAND scene_save_order_test)
    set_tests_properties(scene_save_order PROPERTIES TIMEOUT 60 LABELS regression)

    # A scene save leaves out what it drops with the empty trailing columns
    add_executable(scene_save_content_test toonzlib/tests/scene_save_content_test.cpp)
    target_link_libraries(scene_save_content_test PRIVATE
        toonzlib tnzbase tnzcore Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui)
    add_test(NAME scene_save_content COMMAND scene_save_content_test)
    set_tests_properties(scene_save_content PROPERTIES TIMEOUT 60 LABELS regression)

    # Loading a level reports what it cannot load through the level and an
    # installed handler instead of opening a dialog. The timeout ends a run
    # that waits on a dialog.
    add_executable(level_load_report_test toonzlib/tests/level_load_report_test.cpp)
    target_link_libraries(level_load_report_test PRIVATE
        toonzlib image tnzbase tnzcore Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui)
    add_test(NAME level_load_report COMMAND level_load_report_test)
    set_tests_properties(level_load_report PROPERTIES TIMEOUT 30 LABELS regression)

    # A level moved with setPath(path, true) reloads its frames from the new
    # path
    add_executable(levelpathrebind_test toonzlib/tests/levelpathrebind_test.cpp)
    target_link_libraries(levelpathrebind_test PRIVATE
        toonzlib image tnzbase tnzcore Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui)
    add_test(NAME levelpathrebind COMMAND levelpathrebind_test)
    set_tests_properties(levelpathrebind PROPERTIES TIMEOUT 30 LABELS regression)

    # A generator column computes in float when its effect does
    add_executable(zerarycolumnfloat_test toonzlib/tests/zerarycolumnfloat_test.cpp)
    target_link_libraries(zerarycolumnfloat_test PRIVATE
        toonzlib tnzbase tnzcore Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui)
    add_test(NAME zerarycolumnfloat COMMAND zerarycolumnfloat_test)
    set_tests_properties(zerarycolumnfloat PROPERTIES TIMEOUT 60 LABELS regression)

    # A scene's cleanup palette and output format properties are held once
    # and freed with their owner
    add_executable(settingsownership_test toonzlib/tests/settingsownership_test.cpp)
    target_link_libraries(settingsownership_test PRIVATE
        toonzlib tnzbase tnzcore Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui)
    add_test(NAME settingsownership COMMAND settingsownership_test)
    set_tests_properties(settingsownership PROPERTIES TIMEOUT 60 LABELS regression)
endif()
add_subdirectory(toonzfarm/tfarm)
if(BUILD_RELIABILITY_TESTS)
    # A render farm server runs only tcomposer and tcleanup from its install
    # folder, with the arguments the controller builds, and refuses any other
    # command line
    add_executable(farmcommand_test toonzfarm/tests/farmcommand_test.cpp)
    target_link_libraries(farmcommand_test PRIVATE tfarm tnzbase tnzcore
        Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui)
    add_test(NAME farmcommand COMMAND farmcommand_test)
    set_tests_properties(farmcommand PROPERTIES TIMEOUT 60 LABELS regression)

    # Farm peers answer only a peer that proves it knows the farm secret:
    # proofs, the secret file, refusal of peers that do not (wrong, replayed
    # or no proof, the previous protocol, malformed frames), a server that
    # does not know the secret, and a render through the real proxies
    add_executable(farmauth_test toonzfarm/tests/farmauth_test.cpp)
    target_include_directories(farmauth_test PRIVATE toonzfarm/include)
    target_link_libraries(farmauth_test PRIVATE tfarm tnzbase tnzcore
        Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui
        Qt${QT_VERSION_MAJOR}::Network)
    add_test(NAME farmauth COMMAND farmauth_test)
    set_tests_properties(farmauth PROPERTIES TIMEOUT 120 LABELS regression)

    # The Windows controller's bounded connection test gives the attempt's own
    # answer within its time
    add_executable(farmprobe_test toonzfarm/tests/farmprobe_test.cpp)
    target_include_directories(farmprobe_test PRIVATE toonzfarm/include)
    target_link_libraries(farmprobe_test PRIVATE Qt${QT_VERSION_MAJOR}::Core)
    add_test(NAME farmprobe COMMAND farmprobe_test)
    set_tests_properties(farmprobe PROPERTIES TIMEOUT 60 LABELS regression)
endif()
add_subdirectory(glb)
include("${CMAKE_CURRENT_SOURCE_DIR}/../cmake/TestRuntime.cmake")
add_subdirectory(am)
add_subdirectory(stdfx)
add_subdirectory(sound)
add_subdirectory(colorfx)
option(WITH_GZ_FFMPEG "Enable integrated shared LGPL FFmpeg support" OFF)
if(WITH_GZ_FFMPEG)
  add_subdirectory(media)
endif()

add_subdirectory(image)
add_subdirectory(exr)
add_subdirectory(otlut)
add_subdirectory(toonzqt)
add_subdirectory(tnztools)
if(BUILD_RELIABILITY_TESTS)
    # Declared outside tnztools' directory so it does not inherit its DLL
    # export definitions on Windows.
    add_executable(rasterpaste_test tnztools/tests/rasterpaste_test.cpp)
    target_link_libraries(rasterpaste_test PRIVATE tnztools toonzqt toonzlib tnzext tnzbase tnzcore
        Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui Qt${QT_VERSION_MAJOR}::Widgets
        Qt${QT_VERSION_MAJOR}::Network Qt${QT_VERSION_MAJOR}::OpenGL ${OT_QT_OPENGLWIDGETS_LIB})
    add_test(NAME rasterpaste COMMAND rasterpaste_test)
    set_tests_properties(rasterpaste PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60 LABELS regression)
    # Bring to Front and the other order commands keep nested vector groups
    # whole
    add_executable(groupreorder_test tnztools/tests/groupreorder_test.cpp)
    target_link_libraries(groupreorder_test PRIVATE tnztools toonzqt toonzlib image tnzext tnzbase tnzcore
        Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui Qt${QT_VERSION_MAJOR}::Widgets
        Qt${QT_VERSION_MAJOR}::Network Qt${QT_VERSION_MAJOR}::OpenGL ${OT_QT_OPENGLWIDGETS_LIB})
    add_test(NAME groupreorder COMMAND groupreorder_test)
    set_tests_properties(groupreorder PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60 LABELS regression)
    # Runs the input modifiers' sub-track copy as compiled into tnztools
    add_executable(inputmodifier_test tnztools/tests/inputmodifier_test.cpp)
    target_link_libraries(inputmodifier_test PRIVATE tnztools tnzcore
        Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui)
    add_test(NAME inputmodifier COMMAND inputmodifier_test)
    set_tests_properties(inputmodifier PROPERTIES TIMEOUT 60 LABELS regression)
    # The raster Erasers keep the engine and options of the press until the
    # release and ignore events that arrive without a press
    add_executable(erasergesture_test tnztools/tests/erasergesture_test.cpp)
    target_link_libraries(erasergesture_test PRIVATE tnztools toonzlib tnzbase tnzcore
        Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui)
    add_test(NAME erasergesture COMMAND erasergesture_test)
    set_tests_properties(erasergesture PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60 LABELS regression)
    # Replays recorded pointer gestures through the brush and eraser tools the
    # editor registers and compares the drawings with golden data. Record the
    # golden data of a platform with:
    #   brushstroke_test <sources>/tnztools/tests/brushstroke/golden --update
    add_executable(brushstroke_test
        tnztools/tests/brushstroke/main.cpp
        tnztools/tests/brushstroke/harness.cpp
        tnztools/tests/brushstroke/golden.cpp
        tnztools/tests/brushstroke/cases_vector.cpp
        tnztools/tests/brushstroke/cases_raster.cpp
        tnztools/tests/brushstroke/cases_eraser.cpp)
    target_link_libraries(brushstroke_test PRIVATE tnztools toonzqt toonzlib tnzext tnzbase tnzcore
        Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui Qt${QT_VERSION_MAJOR}::Widgets
        Qt${QT_VERSION_MAJOR}::Network Qt${QT_VERSION_MAJOR}::OpenGL ${OT_QT_OPENGLWIDGETS_LIB})
    add_test(NAME brushstroke COMMAND brushstroke_test
        ${CMAKE_CURRENT_SOURCE_DIR}/tnztools/tests/brushstroke/golden)
    set_tests_properties(brushstroke PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 120 LABELS regression)
    # Reads, applies and rewrites the brush preset files through the Brush
    # tools. Record the expected files with:
    #   brushpreset_test <sources>/tnztools/tests/brushpreset --update
    add_executable(brushpreset_test
        tnztools/tests/brushpreset/main.cpp
        tnztools/tests/brushstroke/harness.cpp)
    target_link_libraries(brushpreset_test PRIVATE tnztools toonzqt toonzlib tnzext tnzbase tnzcore
        Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui Qt${QT_VERSION_MAJOR}::Widgets
        Qt${QT_VERSION_MAJOR}::Network Qt${QT_VERSION_MAJOR}::OpenGL ${OT_QT_OPENGLWIDGETS_LIB})
    add_test(NAME brushpreset COMMAND brushpreset_test
        ${CMAKE_CURRENT_SOURCE_DIR}/tnztools/tests/brushpreset)
    set_tests_properties(brushpreset PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60 LABELS regression)
    # Text and Time Code place their content the same on any tile
    add_executable(textplacement_test stdfx/tests/textplacement_test.cpp)
    target_link_libraries(textplacement_test PRIVATE tnzstdfx tnzbase tnzcore
        Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui)
    add_test(NAME textplacement COMMAND textplacement_test)
    set_tests_properties(textplacement PROPERTIES TIMEOUT 60 LABELS regression)
    # Group and Ungroup inside an entered group of a vector drawing act at
    # that group's level and keep it entered
    add_executable(enteredgroup_test tnztools/tests/enteredgroup_test.cpp)
    target_link_libraries(enteredgroup_test PRIVATE tnztools toonzqt toonzlib image tnzext tnzbase tnzcore
        Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui Qt${QT_VERSION_MAJOR}::Widgets
        Qt${QT_VERSION_MAJOR}::Network Qt${QT_VERSION_MAJOR}::OpenGL ${OT_QT_OPENGLWIDGETS_LIB})
    add_test(NAME enteredgroup COMMAND enteredgroup_test)
    set_tests_properties(enteredgroup PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60 LABELS regression)
    # Undo and redo of the Type and Geometric tools on a vector drawing remove
    # and restore exactly the strokes the tool added; those of the Control
    # Point Editor and Tape tool free the strokes they take out
    add_executable(enteredgroupundo_test tnztools/tests/enteredgroupundo_test.cpp)
    target_link_libraries(enteredgroupundo_test PRIVATE tnztools toonzqt toonzlib tnzext tnzbase tnzcore
        Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui Qt${QT_VERSION_MAJOR}::Widgets
        Qt${QT_VERSION_MAJOR}::Network Qt${QT_VERSION_MAJOR}::OpenGL ${OT_QT_OPENGLWIDGETS_LIB})
    add_test(NAME enteredgroupundo COMMAND enteredgroupundo_test)
    set_tests_properties(enteredgroupundo PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60 LABELS regression)
    # Create Colour Art copies each Line Art stroke on itself and keeps the
    # drawing's regions and the paint on them
    add_executable(colourart_test tnztools/tests/colourart_test.cpp)
    target_link_libraries(colourart_test PRIVATE tnztools toonzqt toonzlib tnzext tnzbase tnzcore
        Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui Qt${QT_VERSION_MAJOR}::Widgets
        Qt${QT_VERSION_MAJOR}::Network Qt${QT_VERSION_MAJOR}::OpenGL ${OT_QT_OPENGLWIDGETS_LIB})
    add_test(NAME colourart COMMAND colourart_test)
    set_tests_properties(colourart PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60 LABELS regression)
    # Spin Gradient gives the same pixels on any tiling of a frame
    add_executable(spingradient_test stdfx/tests/spingradient_test.cpp)
    target_link_libraries(spingradient_test PRIVATE tnzstdfx tnzbase tnzcore
        Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui)
    add_test(NAME spingradient COMMAND spingradient_test)
    set_tests_properties(spingradient PROPERTIES TIMEOUT 120 LABELS regression)
    # Spiral gives the same pixels on any tiling of a frame
    add_executable(spiral_test stdfx/tests/spiral_test.cpp)
    target_link_libraries(spiral_test PRIVATE tnzstdfx tnzbase tnzcore
        Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui)
    add_test(NAME spiral COMMAND spiral_test)
    set_tests_properties(spiral PROPERTIES TIMEOUT 120 LABELS regression)
    # Cast Shadow gives the same pixels on any tiling of a frame
    add_executable(castshadow_test stdfx/tests/castshadow_test.cpp)
    target_link_libraries(castshadow_test PRIVATE tnzstdfx toonzlib tnzbase tnzcore
        Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui)
    add_test(NAME castshadow COMMAND castshadow_test)
    set_tests_properties(castshadow PROPERTIES TIMEOUT 120 LABELS regression)
    # Free Distort and Cast Shadow give a transparent tile where no input lands
    add_executable(freedistortempty_test stdfx/tests/freedistortempty_test.cpp)
    target_link_libraries(freedistortempty_test PRIVATE tnzstdfx toonzlib tnzbase tnzcore
        Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui)
    add_test(NAME freedistortempty COMMAND freedistortempty_test)
    set_tests_properties(freedistortempty PROPERTIES TIMEOUT 120 LABELS regression)
    # Tile in Camera Box mode tiles from the camera box on any tiling of a frame
    add_executable(tilecamerabox_test stdfx/tests/tilecamerabox_test.cpp)
    target_link_libraries(tilecamerabox_test PRIVATE tnzstdfx tnzbase tnzcore
        Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui)
    add_test(NAME tilecamerabox COMMAND tilecamerabox_test)
    set_tests_properties(tilecamerabox PROPERTIES TIMEOUT 120 LABELS regression)
endif()

add_subdirectory(${SDKROOT}/lzo/driver lzodriver)

add_subdirectory(toonz)
add_subdirectory(tcleanupper)
add_subdirectory(tcomposer)
add_subdirectory(tconverter)
add_subdirectory(toonzfarm)

if(BUILD_FUZZ_TESTS OR WITH_LIBFUZZER)
    add_subdirectory(fuzz)
endif()

if(BUILD_TARGET_WIN)
    add_subdirectory(toonzpreview)
endif()

if(BUILD_ENV_APPLE)
    add_subdirectory(mousedragfilter)
endif()

if((PLATFORM EQUAL 32) AND ((BUILD_TARGET_WIN AND BUILD_ENV_MSVC) OR BUILD_TARGET_APPLE))
    add_subdirectory(t32bitsrv)
endif()

if(BUILD_ENV_UNIXLIKE AND NOT BUILD_TARGET_WIN)
    add_subdirectory(xdg-data)
endif()
