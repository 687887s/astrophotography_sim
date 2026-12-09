add_executable(star_core_wasm
    bindings.cpp
)

target_link_libraries(star_core_wasm PRIVATE star_core::star_core)

target_compile_features(star_core_wasm PRIVATE cxx_std_17)

set_target_properties(star_core_wasm PROPERTIES
    OUTPUT_NAME "star_core"
    SUFFIX ".mjs"
)

target_link_options(star_core_wasm PRIVATE
    "--bind"
    "-sMODULARIZE=1"
    "-sEXPORT_ES6=1"
    "-sALLOW_MEMORY_GROWTH=1"
    "-sFILESYSTEM=1"
    "-sEXPORTED_RUNTIME_METHODS=['FS']"
    "-sENVIRONMENT=web,worker,node"
)
