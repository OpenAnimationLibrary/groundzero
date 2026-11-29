add_executable(tcomposer
    tcomposer.cpp
    batch_process.cpp
)

if(APPLE)
    set_source_files_properties(batch_process.cpp PROPERTIES
        COMPILE_FLAGS "-x objective-c++")
endif()

target_link_libraries(tcomposer
    Qt${QT_VERSION_MAJOR}::Core
    Qt${QT_VERSION_MAJOR}::Gui
    Qt${QT_VERSION_MAJOR}::Widgets
    toonzlib
    tfarm
    tnzstdfx
    sound
    image
    colorfx
    toonzqt
)

if(APPLE AND BUILD_RELIABILITY_TESTS)
    # tcomposer registers that no window state is restored, so a batch render
    # never waits for the window system's reopen-windows dialog
    add_executable(windowstate_test tests/windowstate_test.cpp batch_process.cpp)
    set_source_files_properties(tests/windowstate_test.cpp PROPERTIES
        COMPILE_FLAGS "-x objective-c++")
    target_link_libraries(windowstate_test PRIVATE "-framework Foundation")
    add_test(NAME tcomposer_windowstate COMMAND windowstate_test)
    set_tests_properties(tcomposer_windowstate PROPERTIES TIMEOUT 30 LABELS regression)
endif()

if(BUILD_SEEXPR_TESTS)
    add_executable(seexpr_batch_fixture tests/seexpr_batch_fixture.cpp)
    target_link_libraries(seexpr_batch_fixture PRIVATE
        toonzlib tnzbase tnzcore tnzstdfx
        Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui)
    add_dependencies(seexpr_batch_fixture tcomposer)
    add_test(NAME seexpr_native_batch
        COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/../../ci-scripts/seexpr/native_batch_test.py"
            --builder "$<TARGET_FILE:seexpr_batch_fixture>"
            --composer "$<TARGET_FILE:tcomposer>"
            --stuff "${CMAKE_SOURCE_DIR}/../../stuff"
            --report "${CMAKE_BINARY_DIR}/seexpr-native-batch-output.txt")
    set_tests_properties(seexpr_native_batch PROPERTIES TIMEOUT 720)
endif()
