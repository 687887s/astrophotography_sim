add_library(star_core STATIC
    src/astro_math.cpp
    src/dem_horizon.cpp
    src/star_catalog.cpp
    src/weather_types.cpp
    src/photo_planner.cpp
)

add_library(star_core::star_core ALIAS star_core)

target_compile_features(star_core PUBLIC cxx_std_17)

target_include_directories(star_core
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)

if(MSVC)
    target_compile_options(star_core PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(star_core PRIVATE -Wall -Wextra -Wpedantic)
endif()
