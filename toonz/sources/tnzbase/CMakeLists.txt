set(MOC_HEADERS
    ../include/tcacheresourcepool.h
    ../common/tfx/trendererP.h
)

set(HEADERS ${MOC_HEADERS}
    ../common/twain/ttwain.h
    ../common/twain/ttwain_capability.h
    ../common/twain/ttwain_conversion.h
    ../common/twain/ttwain_error.h
    ../common/twain/ttwain_global_def.h
    ../common/twain/ttwain_state.h
    ../common/twain/ttwain_statePD.h
    ../common/twain/ttwain_util.h
    ../common/twain/ttwain_utilP.h
    ../common/twain/ttwain_utilPD.h
    ../common/twain/ttwain_win.h
    ../common/twain/ttwain_winPD.h
    ../common/twain/ttwainP.h
    ../common/twain/twain.h
    ../include/permissionsmanager.h
    ../include/tscanner.h
    tscanner/tscannerutil.h
    tscanner/tscannerepson.h
    tscanner/tscannertwain.h
    tscanner/TScannerIO/TScannerIO.h
    tscanner/TScannerIO/TUSBScannerIO.h
    ../include/tcubicbezier.h
    ../include/tdoublekeyframe.h
    ../include/tdoubleparam.h
    ../common/tparam/tdoubleparamfile.h
    ../include/tdoubleparamrelayproperty.h
    ../include/tfxparam.h
    ../include/tnotanimatableparam.h
    ../include/tparam.h
    ../include/tparamchange.h
    ../include/tparamcontainer.h
    ../include/tparamset.h
    ../include/tspectrumparam.h
    ../include/ttonecurveparam.h
    ../include/tcolumnset.h
    ../include/tbasefx.h
    ../include/texternfx.h
    ../include/tfx.h
    ../include/tfxattributes.h
    ../include/tcacheresource.h
    ../include/tpassivecachemanager.h
    ../include/tpredictivecachemanager.h
    ../include/tfxcachemanager.h
    ../include/tfxutil.h
    ../include/tmacrofx.h
    ../include/trenderer.h
    ../include/trenderresourcemanager.h
    ../include/ttzpimagefx.h
    ../include/tcli.h
    ../include/tcolorutils.h
    ../include/tparamundo.h
    ../include/ttest.h
    ../include/texpression.h
    ../include/tseexpr.h
    ../include/tseexpranimcurve.h
    ../include/tgrammar.h
    ../include/tparser.h
    ../include/ttokenizer.h
    ../include/tunit.h
    ../include/tzeraryfx.h
)

set(SOURCES
    permissionsmanager.cpp
    stringtable.cpp
    ../common/tparam/tcubicbezier.cpp
    ../common/tparam/tdoublekeyframe.cpp
    ../common/tparam/tdoubleparam.cpp
    ../common/tparam/tdoubleparamfile.cpp
    ../common/tparam/tdoubleparamrelayproperty.cpp
    ../common/tparam/tnotanimatableparam.cpp
    ../common/tparam/tparam.cpp
    ../common/tparam/tparamcontainer.cpp
    ../common/tparam/tparamset.cpp
    ../common/tparam/tpixelparam.cpp
    ../common/tparam/tpointparam.cpp
    ../common/tparam/trangeparam.cpp
    ../common/tparam/tspectrumparam.cpp
    ../common/tparam/ttonecurveparam.cpp
    ../common/txsheet/tcolumnset.cpp
    ../common/tfx/binaryFx.cpp
    texternfx.cpp
    ../common/tfx/tfx.cpp
    ../common/tfx/tfxcachemanager.cpp
    ../common/tfx/tcacheresource.cpp
    ../common/tfx/tcacheresourcepool.cpp
    ../common/tfx/tpassivecachemanager.cpp
    ../common/tfx/tpredictivecachemanager.cpp
    tfxattributes.cpp
    tfxutil.cpp
    ../common/tfx/tmacrofx.cpp
    trasterfx.cpp
    ../common/tfx/trenderer.cpp
    ../common/tfx/trenderresourcemanager.cpp
    ../common/tfx/ttzpimagefx.cpp
    ../common/tfx/unaryFx.cpp
    ../common/tfx/zeraryFx.cpp
    ../common/tapptools/tcli.cpp
    ../common/tapptools/tcolorutils.cpp
    ../common/tapptools/tparamundo.cpp
    ../common/ttest/ttest.cpp
    ../common/expressions/texpression.cpp
    ../common/expressions/tseexpr.cpp
    ../common/expressions/tgrammar.cpp
    ../common/expressions/tparser.cpp
    ../common/expressions/ttokenizer.cpp
    ../common/tunit/tunit.cpp
    tscanner/tscannerutil.cpp
    tscanner/tscannerepson.cpp
)

if(BUILD_TARGET_WIN)
    set(HEADERS ${HEADERS}
        tscanner/tscannerwia.h
    )
    set(SOURCES ${SOURCES}
        tscanner/TScannerIO/TUSBScannerIO_W.cpp
        tscanner/tscannerwia.cpp
    )
else()
    set(SOURCES ${SOURCES}
        tscanner/TScannerIO/TUSBScannerIO_M.cpp
    )
endif()

set(OBJCSOURCES
    ../common/twain/ttwain_capability.c
    ../common/twain/ttwain_conversion.c
    ../common/twain/ttwain_error.c
    ../common/twain/ttwain_state.c
    ../common/twain/ttwain_util.c
    ../common/twain/ttwain_win.c
    tscanner/tscanner.cpp
    tscanner/tscannertwain.cpp
)

if(BUILD_TARGET_WIN)
    set(OBJCSOURCES ${OBJCSOURCES}
        ../common/twain/ttwain_stateW.c
        ../common/twain/ttwain_utilW.c
        ../common/twain/ttwain_winW.c
    )
elseif(BUILD_TARGET_APPLE)
    set(OBJCSOURCES ${OBJCSOURCES}
        ../common/twain/ttwain_stateM.c
        ../common/twain/ttwain_utilM.c
        ../common/twain/ttwain_winM.c
    )
elseif(BUILD_TARGET_UNIX)
    set(OBJCSOURCES ${OBJCSOURCES}
        ../common/twain/ttwain_stateX.c
        ../common/twain/ttwain_utilX.c
        ../common/twain/ttwain_winX.c
    )
endif()

if(BUILD_ENV_APPLE)
    #set_source_files_properties(${OBJCSOURCES} PROPERTIES LANGUAGE OBJCXX)
    set_source_files_properties(${OBJCSOURCES} PROPERTIES COMPILE_FLAGS "-x objective-c++")
endif()

ot_qt_wrap_cpp(SOURCES ${MOC_HEADERS})

add_library(tnzbase SHARED ${HEADERS} ${SOURCES} ${OBJCSOURCES})
add_dependencies(tnzbase groundzero_seexpr_generated)

if(BUILD_ENV_APPLE)
    set(CMAKE_SHARED_LINKER_FLAGS "${CMAKE_SHARED_LINKER_FLAGS} -Wl,-install_name,@executable_path/libtnzbase.dylib")
    add_dependencies(tnzbase tnzcore)
endif()

target_compile_definitions(tnzbase PRIVATE
    TNZBASE_EXPORTS
    TPARAM_EXPORTS
    TXSHEET_EXPORTS
    TFX_EXPORTS
    TAPPTOOLS_EXPORTS
    TTEST_EXPORTS
)

message("subdir: tnzbase")
message("Bin: " ${CMAKE_CURRENT_BINARY_DIR})
#message("Lib: " ${LIBRARY_OUTPUT_PATH})
#message("Exe: " ${EXECUTABLE_OUTPUT_PATH})
#message("Sources:" ${SOURCES})

include_directories(
    SYSTEM
    ../common/flash
    ${SDKROOT}/libusb/libusb-1.0.9/include
)

if(BUILD_ENV_MSVC)
    set(EXTRA_LIBS
        tnzcore
        wiaguid
        ole32
        oleaut32
    )
elseif(BUILD_ENV_APPLE)
    find_library(TWAIN_LIB TWAIN)
    find_library(IOKIT_LIB IOKit)
    find_library(COCOA_LIB Cocoa)

    set(EXTRA_LIBS
        "$<TARGET_FILE:tnzcore>"
        ${USB_LIB}
        ${TWAIN_LIB}
        ${IOKIT_LIB}
        ${COCOA_LIB}
    )
elseif(BUILD_ENV_UNIXLIKE)
    _find_toonz_library(EXTRA_LIBS "tnzcore")
endif()

target_link_libraries(tnzbase
    PUBLIC Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui ${EXTRA_LIBS}
    PRIVATE groundzero_seexpr_core)

if(BUILD_SEEXPR_TESTS)
    add_executable(seexpr_native_animcurve_test
        ../../../ci-scripts/seexpr/animcurve_test.cpp)
    target_link_libraries(seexpr_native_animcurve_test tnzbase)
    add_test(NAME seexpr_native_animcurve COMMAND seexpr_native_animcurve_test)
    set_tests_properties(seexpr_native_animcurve PROPERTIES TIMEOUT 120)
endif()

option(BUILD_EXTERNAL_FX_TESTS "Build external FX process and image tests" OFF)
if(BUILD_RELIABILITY_TESTS OR BUILD_EXTERNAL_FX_TESTS)
    add_executable(external_image_test tests/external_image_test.cpp)
    target_link_libraries(external_image_test PRIVATE tnzbase tnzcore image
        Qt${QT_VERSION_MAJOR}::Gui)
    find_program(EXTERNAL_FX_MAGICK NAMES magick)
    if(UNIX AND NOT EXTERNAL_FX_MAGICK)
        find_program(EXTERNAL_FX_MAGICK NAMES convert)
    endif()
    find_program(EXTERNAL_FX_GMIC NAMES gmic)
    foreach(tool IN ITEMS MAGICK GMIC)
        if(EXTERNAL_FX_${tool})
            if(tool STREQUAL "MAGICK")
                set(recipe imagemagick)
            else()
                set(recipe gmic)
            endif()
            add_test(NAME external_image_${recipe}
                COMMAND external_image_test ${recipe} "${EXTERNAL_FX_${tool}}")
            set_tests_properties(external_image_${recipe} PROPERTIES
                TIMEOUT 90 LABELS "regression;integration")
            if(UNIX AND NOT APPLE)
                set_tests_properties(external_image_${recipe} PROPERTIES
                    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
            endif()
        endif()
    endforeach()

    add_executable(externfx_process_test tests/externfx_process_test.cpp)
    target_link_libraries(externfx_process_test PRIVATE tnzbase tnzcore image
        Qt${QT_VERSION_MAJOR}::Gui)
    add_test(NAME externfx_process COMMAND externfx_process_test)
    set_tests_properties(externfx_process PROPERTIES TIMEOUT 30 LABELS regression)
    if(APPLE)
        set_tests_properties(externfx_process PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=cocoa")
    elseif(WIN32)
        set_tests_properties(externfx_process PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=windows")
    endif()
endif()
