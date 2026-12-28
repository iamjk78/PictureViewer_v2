# Jednotkové testy (Qt Test). Spuštění: ctest --test-dir build  nebo přímo
# ./build/tests/picture_viewer_tests

find_package(Qt6 REQUIRED COMPONENTS Test Sql Multimedia MultimediaWidgets)

qt_add_executable(picture_viewer_tests
    test_core.cpp
    $<TARGET_OBJECTS:picture_viewer_app>
    $<TARGET_OBJECTS:picture_viewer_workers>
)

target_include_directories(picture_viewer_tests
    PRIVATE
        ${CMAKE_SOURCE_DIR}/src
)

target_link_libraries(picture_viewer_tests
    PRIVATE
        picture_viewer_core
        Qt6::Test
        Qt6::Core
        Qt6::Gui
        Qt6::Widgets
        Qt6::Concurrent
        Qt6::Network
        Qt6::Pdf
        Qt6::Sql
        Qt6::Multimedia
        Qt6::MultimediaWidgets
)

add_test(NAME core_tests COMMAND picture_viewer_tests)
# Bez oken na obrazovce, stejně jako u testů okna níže.
set_tests_properties(core_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# ── Testy okna ───────────────────────────────────────────────────────────────
# Staví skutečné MainWindow. Každý soubor gui_*.cpp je samostatný program s
# vlastní testovací konfigurací (viz GuiTestSupport.hpp), takže smí běžet
# souběžně: ctest --parallel 5
function(add_gui_test target source)
    qt_add_executable(${target}
        ${source}
        $<TARGET_OBJECTS:picture_viewer_app>
        $<TARGET_OBJECTS:picture_viewer_workers>
    )
    target_include_directories(${target} PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(${target}
        PRIVATE
            picture_viewer_core
            Qt6::Test
            Qt6::Core
            Qt6::Gui
            Qt6::Widgets
            Qt6::Concurrent
            Qt6::Network
            Qt6::Pdf
            Qt6::Sql
            Qt6::Multimedia
            Qt6::MultimediaWidgets
    )
    if(APPLE)
        target_link_libraries(${target} PRIVATE "-framework Quartz" "-framework WebKit" "-framework UniformTypeIdentifiers")
    endif()
endfunction()

# Bez displeje (CI) — offscreen platforma je součástí Qt, netřeba nic doinstalovat.
add_gui_test(picture_viewer_gui_tests test_gui_startup.cpp)
foreach(shard RANGE 1 4)
    add_test(NAME gui_startup_tests_${shard} COMMAND picture_viewer_gui_tests)
    set_tests_properties(gui_startup_tests_${shard} PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;PV_TEST_SHARD=${shard}/4"
    )
endforeach()

file(GLOB gui_test_sources CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/gui_*.cpp)
foreach(source ${gui_test_sources})
    get_filename_component(name ${source} NAME_WE)
    add_gui_test(${name}_tests ${source})
    add_test(NAME ${name} COMMAND ${name}_tests)
    set_tests_properties(${name} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endforeach()

if(APPLE)
    # Testy linkují objekty aplikace napřímo, frameworky si musí přidat samy.
    target_link_libraries(picture_viewer_tests PRIVATE "-framework Quartz" "-framework WebKit" "-framework UniformTypeIdentifiers")
endif()
