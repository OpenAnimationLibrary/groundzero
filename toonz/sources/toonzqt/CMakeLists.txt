set(MOC_HEADERS
    palettesscanpopup.h
    pluginhost.h
    ../include/toonzqt/pluginmanager.h
    stageobjectselection.h
    tdockwindows.h
    docktabstrip.h
    ../include/toonzqt/addfxcontextmenu.h
    ../include/toonzqt/camerasettingswidget.h
    ../include/toonzqt/checkbox.h
    ../include/toonzqt/cleanupcamerasettingswidget.h
    ../include/toonzqt/colorfield.h
    ../include/toonzqt/combohistogram.h
    ../include/toonzqt/doublefield.h
    ../include/toonzqt/doublepairfield.h
    ../include/toonzqt/dvdialog.h
    ../include/toonzqt/dvscrollwidget.h
    ../include/toonzqt/dvtextedit.h
    ../include/toonzqt/expressionfield.h
    ../include/toonzqt/filefield.h
    ../include/toonzqt/flipconsole.h
    ../include/toonzqt/framenavigator.h
    ../include/toonzqt/functionkeyframenavigator.h
    ../include/toonzqt/functionpanel.h
    ../include/toonzqt/functionsegmentviewer.h
    ../include/toonzqt/functionselection.h
    ../include/toonzqt/functionsheet.h
    ../include/toonzqt/functiontoolbar.h
    ../include/toonzqt/functiontreeviewer.h
    ../include/toonzqt/functionviewer.h
    ../include/toonzqt/fxhistogramrender.h
    ../include/toonzqt/fxiconmanager.h
    ../include/toonzqt/fxschematicnode.h
    ../include/toonzqt/fxschematicscene.h
    ../include/toonzqt/fxselection.h
    ../include/toonzqt/fxsettings.h
    ../include/toonzqt/gutil.h
    ../include/toonzqt/hexcolornames.h
    ../include/toonzqt/histogram.h
    ../include/toonzqt/icongenerator.h
    ../include/toonzqt/imageutils.h
    ../include/toonzqt/infoviewer.h
    ../include/toonzqt/insertfxpopup.h
    ../include/toonzqt/intfield.h
    ../include/toonzqt/intpairfield.h
    ../include/toonzqt/keyframenavigator.h
    ../include/toonzqt/lineedit.h
    ../include/toonzqt/marksbar.h
    ../include/toonzqt/menubarcommand.h
    ../include/toonzqt/paletteviewer.h
    ../include/toonzqt/paletteviewergui.h
    ../include/toonzqt/paramfield.h
    ../include/toonzqt/planeviewer.h
    ../include/toonzqt/popupbutton.h
    ../include/toonzqt/schematicgroupeditor.h
    ../include/toonzqt/schematicnode.h
    ../include/toonzqt/schematicviewer.h
    ../include/toonzqt/screenboard.h
    ../include/toonzqt/scriptconsole.h
    ../include/toonzqt/seexpreditor.h
    ../include/toonzqt/seexprrangeviewer.h
    ../include/toonzqt/seethroughwindow.h
    ../include/toonzqt/spectrumfield.h
    ../include/toonzqt/spreadsheetviewer.h
    ../include/toonzqt/stageschematicnode.h
    ../include/toonzqt/stageschematicscene.h
    ../include/toonzqt/studiopaletteviewer.h
    ../include/toonzqt/styleeditor.h
    ../include/toonzqt/styleindexlineedit.h
    ../include/toonzqt/stylenameeditor.h
    ../include/toonzqt/swatchviewer.h
    ../include/toonzqt/tabbar.h
    ../include/toonzqt/tmessageviewer.h
    ../include/toonzqt/tonecurvefield.h
    ../include/toonzqt/treemodel.h
    ../include/toonzqt/tselectionhandle.h
    ../include/toonzqt/updatechecker.h
    ../include/toonzqt/validatedchoicedialog.h
)

set(HEADERS
    ../include/toonzqt/lutgenerator.h
    lutgeneratorwait.h
    ../include/toonzqt/processprogress.h
    ${MOC_HEADERS}
    ../include/tools/cursormanager.h
    docklayout.h
    functionpaneltools.h
    fxdata.h
    lutfileparamfield.h
    palettedata.h
    plugin_parameter_storage.h
    plugin_fxnode_interface.h
    plugin_port_interface.h
    plugin_tile_interface.h
    styledata.h
    toonz_hostif.h
    toonz_plugin.h
    ../include/historytypes.h
    ../include/toonzqt/dvmimedata.h
    ../include/toonzqt/flipconsoleowner.h
    ../include/toonzqt/freelayout.h
    ../include/toonzqt/fxtypes.h
    ../include/toonzqt/glwidget_for_highdpi.h
    ../include/toonzqt/lutcalibrator.h
    ../include/toonzqt/multipleselection.h
    ../include/toonzqt/pickrgbutils.h
    ../include/toonzqt/qtcompat.h
    ../include/toonzqt/rasterimagedata.h
    ../include/toonzqt/selection.h
    ../include/toonzqt/selectioncommandids.h
    ../include/toonzqt/stageobjectsdata.h
    ../include/toonzqt/strokesdata.h
    ../include/toonzqt/styleselection.h
    ../include/toonzqt/trepetitionguard.h
    ../include/toonzqt/viewcommandids.h
    ../include/toonzqt/fontstyletranslation.h
    ../include/toonzqt/seexprcontrols.h
)

set(SOURCES
    lutgenerator.cpp
    colormatcheditor.cpp
    neuralstyleeditor.cpp

    uitranslations.cpp
    ../tnztools/cursormanager.cpp
    checkbox.cpp
    colorfield.cpp
    docklayout.cpp
    docktabstrip.cpp
    dockwidget.cpp
    doublefield.cpp
    doublepairfield.cpp
    dvdialog.cpp
    dvscrollwidget.cpp
    dvtextedit.cpp
    expressionfield.cpp
    seexpreditor.cpp
    seexprrangeviewer.cpp
    seexprcontrols.cpp
    filefield.cpp
    flipconsole.cpp
    framenavigator.cpp
    freelayout.cpp
    fxhistogramrender.cpp
    fxsettings.cpp
    gutil.cpp
    glwidget_for_highdpi.cpp
    hexcolornames.cpp
    histogram.cpp
    icongenerator.cpp
    imageutils.cpp
    infoviewer.cpp
    intfield.cpp
    intpairfield.cpp
    keyframenavigator.cpp
    lineedit.cpp
    menubarcommand.cpp
    brushpresetbridge.cpp
    palettesscanpopup.cpp
    paletteviewer.cpp
    paletteviewergui.cpp
    paramfield.cpp
    lutfileparamfield.cpp
    fontstyletranslation.cpp
    amcageeditor.cpp amcageeditor.h
    planeviewer.cpp
    popupbutton.cpp
    rasterimagedata.cpp
    scriptconsole.cpp
    seethroughwindow.cpp
    selection.cpp
    stageobjectsdata.cpp
    spectrumfield.cpp
    spreadsheetviewer.cpp
    strokesdata.cpp
    studiopaletteviewer.cpp
    styleeditor.cpp
    styleindexlineedit.cpp
    swatchviewer.cpp
    tabbar.cpp
    tdockwindows.cpp
    tonecurvefield.cpp
    treemodel.cpp
    tselectionhandle.cpp
    addfxcontextmenu.cpp
    fxschematicnode.cpp
    fxschematicscene.cpp
    schematicnode.cpp
    schematicviewer.cpp
    schematicgroupeditor.cpp
    stageschematicnode.cpp
    stageschematicscene.cpp
    functionselection.cpp
    fxselection.cpp
    stageobjectselection.cpp
    styleselection.cpp
    dvmimedata.cpp
    fxdata.cpp
    palettedata.cpp
    styledata.cpp
    functionkeyframenavigator.cpp
    functionpanel.cpp
    functionpaneltools.cpp
    functionsegmentviewer.cpp
    functionsheet.cpp
    functiontoolbar.cpp
    functiontreeviewer.cpp
    functionviewer.cpp
    updatechecker.cpp
    validatedchoicedialog.cpp
    trepetitionguard.cpp
    camerasettingswidget.cpp
    cleanupcamerasettingswidget.cpp
    pickrgbutils.cpp
    screenboard.cpp
    marksbar.cpp
    tmessageviewer.cpp
    stylenameeditor.cpp
    combohistogram.cpp
    fxiconmanager.cpp
    insertfxpopup.cpp
    pluginhost.cpp
    plugin_parameter_storage.cpp
    pluginmanager.cpp
    pluginmanagerinstance.cpp
    plugin_tile_interface.cpp
    plugin_port_interface.cpp
    plugin_fxnode_interface.cpp
    plugin_param_interface.cpp
    toonz_params.cpp
	lutcalibrator.cpp
)

list(APPEND SOURCES functioncurveoperations.cpp functionworkflow.cpp)

set(RESOURCES toonzqt.qrc)

get_target_property(QW_LOC Qt${QT_VERSION_MAJOR}::Widgets INTERFACE_INCLUDE_DIRECTORIES)

set(CMAKE_INCLUDE_CURRENT_DIR ON)

set(incs)
foreach(dir ${Qt${QT_VERSION_MAJOR}Widgets_INCLUDE_DIRS})
    set(incs ${incs} -I${dir})
endforeach()

ot_qt_add_resources(SOURCES ${RESOURCES})

ot_qt_wrap_cpp(SOURCES ${MOC_HEADERS} OPTIONS ${incs})

add_library(toonzqt SHARED ${HEADERS} ${SOURCES} ${RESOURCES})

if(WITH_TRANSLATION)
    add_translation(toonzqt ${HEADERS} ${SOURCES})
    add_compile_translations_command(toonzqt toonzqt)
endif()

if(BUILD_ENV_APPLE)
    set(CMAKE_SHARED_LINKER_FLAGS "${CMAKE_SHARED_LINKER_FLAGS} -Wl,-install_name,@executable_path/libtoonzqt.dylib")
    add_dependencies(toonzqt tnzcore tnzbase tnzext toonzlib sound)
endif()

add_definitions(
    -DQT_WIDGETS_LIB
)
target_compile_definitions(toonzqt PRIVATE TOONZQT_EXPORTS)

message("subdir: toonzqt")
message("type:" ${CMAKE_SHARED_LIBRARY_SUFFIX})
message("Bin: " ${CMAKE_CURRENT_BINARY_DIR})

_find_toonz_library(EXTRA_LIBS "tnzcore;tnzbase;tnzext;toonzlib;sound")

if(BUILD_ENV_MSVC)
    set(EXTRA_LIBS ${EXTRA_LIBS}
        advapi32.lib
    )
elseif(BUILD_ENV_UNIXLIKE)
    if(BUILD_TARGET_WIN)
        set(EXTRA_LIBS ${EXTRA_LIBS}
            -ladvapi32
        )
    endif()
endif()

target_link_libraries(toonzqt otam otglb otlut_core Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui Qt${QT_VERSION_MAJOR}::Widgets Qt${QT_VERSION_MAJOR}::Network Qt${QT_VERSION_MAJOR}::OpenGL ${OT_QT_OPENGLWIDGETS_LIB} Qt${QT_VERSION_MAJOR}::Svg ${EXTRA_LIBS} ${GL_LIB})

if(BUILD_UI_PORT_TESTS)
    # Preserve Style Editor and theme/icon source lines in native crash
    # diagnostics, including optimized CI builds. Production flags are unchanged.
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        set_property(SOURCE styleeditor.cpp gutil.cpp APPEND PROPERTY COMPILE_OPTIONS -g)
    endif()
    add_executable(ui_functioncurveoperations_test tests/functioncurveoperations_test.cpp)
    target_link_libraries(ui_functioncurveoperations_test PRIVATE toonzqt toonzlib tnzbase tnzcore Qt${QT_VERSION_MAJOR}::Widgets)
    add_test(NAME ui_functioncurveoperations COMMAND ui_functioncurveoperations_test)
    add_executable(ui_functionworkflow_test tests/functionworkflow_test.cpp)
    target_link_libraries(ui_functionworkflow_test PRIVATE toonzqt toonzlib tnzbase tnzcore Qt${QT_VERSION_MAJOR}::Widgets)
    add_test(NAME ui_functionworkflow COMMAND ui_functionworkflow_test)
    set_tests_properties(ui_functioncurveoperations ui_functionworkflow PROPERTIES TIMEOUT 180 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    if(WIN32)
        # Qt 5.15's Windows QMessageBox requires a native platform interface;
        # its offscreen plugin does not provide one. Exercise real Windows UI.
        set_tests_properties(ui_functionworkflow PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=windows")
    endif()
endif()

if(BUILD_SEEXPR_TESTS)
    add_executable(seexpr_editor_test
        tests/seexpreditor_test.cpp)
    target_link_libraries(seexpr_editor_test PRIVATE toonzqt tnzbase
        Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui
        Qt${QT_VERSION_MAJOR}::Widgets)
    add_test(NAME seexpr_editor COMMAND seexpr_editor_test)
    add_executable(seexpr_controls_test
        tests/seexprcontrols_test.cpp)
    target_link_libraries(seexpr_controls_test PRIVATE toonzqt tnzbase
        Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui
        Qt${QT_VERSION_MAJOR}::Widgets)
    add_test(NAME seexpr_controls COMMAND seexpr_controls_test)
    add_executable(seexpr_range_test tests/seexprrangeviewer_test.cpp)
    target_link_libraries(seexpr_range_test PRIVATE toonzqt toonzlib tnzbase
        Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui
        Qt${QT_VERSION_MAJOR}::Widgets)
    add_test(NAME seexpr_range COMMAND seexpr_range_test)
    set_tests_properties(seexpr_editor seexpr_controls seexpr_range PROPERTIES TIMEOUT 30)
endif()

if(BUILD_RELIABILITY_TESTS)
    target_compile_definitions(toonzqt PRIVATE BUILD_RELIABILITY_TESTS)
    target_sources(toonzqt PRIVATE tests/plugin_controller_lifetime.cpp
        tests/plugin_storage_lifetime.cpp)
    add_executable(stageobjectspaste_test tests/stageobjectspaste_test.cpp)
    target_link_libraries(stageobjectspaste_test PRIVATE toonzqt toonzlib tnzbase
        tnzcore Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui
        Qt${QT_VERSION_MAJOR}::Widgets)
    add_test(NAME stageobjectspaste COMMAND stageobjectspaste_test)
    set_tests_properties(stageobjectspaste PROPERTIES TIMEOUT 60)

    # FxsData is not exported from the library, so the test builds its source.
    add_executable(fxsdata_test tests/fxsdata_test.cpp fxdata.cpp)
    target_include_directories(fxsdata_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(fxsdata_test PRIVATE toonzqt toonzlib tnzbase
        tnzcore Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui
        Qt${QT_VERSION_MAJOR}::Widgets)
    add_test(NAME fxsdata COMMAND fxsdata_test)
    set_tests_properties(fxsdata PROPERTIES TIMEOUT 60 LABELS regression)

    add_library(plugin_probe_fixture MODULE tests/plugin_probe_fixture.cpp)
    target_include_directories(plugin_probe_fixture PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    set_target_properties(plugin_probe_fixture PROPERTIES PREFIX "" SUFFIX ".plugin"
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/plugin-fixtures/$<CONFIG>/plugins"
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/plugin-fixtures/$<CONFIG>/plugins")
    add_executable(plugin_probe_test tests/plugin_probe_test.cpp)
    target_link_libraries(plugin_probe_test PRIVATE toonzqt tnzbase tnzcore
        Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui Qt${QT_VERSION_MAJOR}::Widgets)
    add_dependencies(plugin_probe_test plugin_probe_fixture)
    foreach(mode single empty)
        add_test(NAME plugin_probe_${mode}
            COMMAND plugin_probe_test $<TARGET_FILE:plugin_probe_fixture> ${mode})
        set_tests_properties(plugin_probe_${mode} PROPERTIES
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 30
            LABELS regression)
    endforeach()
endif()

if(BUILD_LUT3D_TESTS)
    add_executable(ui_lutfileparamfield_test tests/lutfileparamfield_test.cpp)
    target_link_libraries(ui_lutfileparamfield_test PRIVATE toonzqt toonzlib tnzbase tnzcore
        Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui Qt${QT_VERSION_MAJOR}::Widgets)
    add_test(NAME ui_lutfileparamfield COMMAND ui_lutfileparamfield_test)
    set_tests_properties(ui_lutfileparamfield PROPERTIES TIMEOUT 30 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    add_executable(neuralstyle_editor_test tests/neuralstyle_editor_test.cpp)
    target_link_libraries(neuralstyle_editor_test PRIVATE toonzqt toonzlib tnzbase tnzcore
        Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui Qt${QT_VERSION_MAJOR}::Widgets)
endif()
