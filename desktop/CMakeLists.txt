find_package(Vulkan REQUIRED)
find_package(glfw3 CONFIG REQUIRED)
find_package(unofficial-shaderc CONFIG REQUIRED)
find_package(imgui CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)
find_package(ZLIB REQUIRED)
find_package(Stb REQUIRED)

add_executable(desktop_app
    main.cpp
    app_state.cpp
    ui_panels.cpp
    math_gl.cpp
    vulkan_renderer.cpp
    catalog_ephemeris.cpp
    sky_imagery.cpp
    terrain_surface.cpp
    native_sync.cpp
    native_surface_sync.cpp
)

target_compile_features(desktop_app PRIVATE cxx_std_17)

target_include_directories(desktop_app PRIVATE ${Stb_INCLUDE_DIR})

target_link_libraries(desktop_app
    PRIVATE
        star_core::star_core
        Vulkan::Vulkan
        glfw
        unofficial::shaderc::shaderc
        imgui::imgui
        nlohmann_json::nlohmann_json
        ZLIB::ZLIB
)

if(WIN32)
    target_link_libraries(desktop_app PRIVATE winhttp)
endif()

if(MSVC)
    target_compile_options(desktop_app PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(desktop_app PRIVATE -Wall -Wextra -Wpedantic)
endif()
