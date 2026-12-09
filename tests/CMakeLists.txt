find_package(Catch2 3 CONFIG QUIET)

add_executable(star_core_tests
    test_astro_and_horizon.cpp
)

target_compile_features(star_core_tests PRIVATE cxx_std_17)

if(MSVC)
    target_compile_options(star_core_tests PRIVATE /W4 /permissive- /utf-8)
endif()

if(Catch2_FOUND)
    target_link_libraries(star_core_tests
        PRIVATE
            star_core::star_core
            Catch2::Catch2WithMain
    )
    include(CTest)
    include(Catch)
    catch_discover_tests(star_core_tests)

    if(STAR_BUILD_DESKTOP)
        find_package(imgui CONFIG REQUIRED)
        find_package(nlohmann_json CONFIG REQUIRED)
        find_package(ZLIB REQUIRED)
        find_package(Stb REQUIRED)
        add_executable(desktop_module_tests
            test_desktop_modules.cpp
            ${CMAKE_SOURCE_DIR}/desktop/app_state.cpp
            ${CMAKE_SOURCE_DIR}/desktop/catalog_ephemeris.cpp
            ${CMAKE_SOURCE_DIR}/desktop/math_gl.cpp
            ${CMAKE_SOURCE_DIR}/desktop/terrain_surface.cpp
            ${CMAKE_SOURCE_DIR}/desktop/native_sync.cpp
            ${CMAKE_SOURCE_DIR}/desktop/native_surface_sync.cpp
        )
        target_compile_features(desktop_module_tests PRIVATE cxx_std_17)
        target_include_directories(desktop_module_tests PRIVATE ${CMAKE_SOURCE_DIR}/desktop ${Stb_INCLUDE_DIR})
        target_link_libraries(desktop_module_tests
            PRIVATE
                star_core::star_core
                imgui::imgui
                nlohmann_json::nlohmann_json
                ZLIB::ZLIB
                Catch2::Catch2WithMain
        )
        if(WIN32)
            target_link_libraries(desktop_module_tests PRIVATE winhttp)
        endif()
        if(MSVC)
            target_compile_options(desktop_module_tests PRIVATE /W4 /permissive- /utf-8)
        endif()
        catch_discover_tests(desktop_module_tests)
    endif()
else()
    message(STATUS "Catch2 not found; building star_core_tests with built-in C++17 assert runner.")
    target_compile_definitions(star_core_tests PRIVATE STAR_USE_SIMPLE_TEST)
    target_link_libraries(star_core_tests PRIVATE star_core::star_core)
    include(CTest)
    add_test(NAME star_core_tests COMMAND star_core_tests)
endif()
