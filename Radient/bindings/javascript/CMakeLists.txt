cmake_minimum_required(VERSION 3.20)

# Configured through the Radient target in an Emscripten build.
set(MODEL "${CMAKE_CURRENT_BINARY_DIR}/generated/Radient.json")
set(GENERATED "${CMAKE_CURRENT_BINARY_DIR}/generated")

add_custom_target(Radient-GenerateJavaScript
    COMMAND ${BINDING_COMMAND} "${BINDING_TOOLS}/generate.py"
        --source-root "${FX_SOURCE_ROOT}" --config "${CMAKE_CURRENT_SOURCE_DIR}/Model.json"
        --output "${MODEL}" ${BINDING_ARGUMENTS}
    COMMAND ${BINDING_COMMAND} "${BINDING_TOOLS}/javascript/generate.py"
        --model "${MODEL}" --module Radient --header Radient.h --header RadientMeshPrimitives.h --header NativeAdapters.hpp --header BrowserNative.h
        --adapters "${CMAKE_CURRENT_SOURCE_DIR}/API.json" --output "${GENERATED}"
        --surface "${GENERATED}/api_surface.json"
    # A normal build validates the reviewed contract; only the explicit Python
    # update command may accept changes to the source snapshot.
    COMMAND ${BINDING_COMMAND} "${BINDING_TOOLS}/api_surface.py"
        --actual "${GENERATED}/api_surface.json"
        --baseline "${CMAKE_CURRENT_SOURCE_DIR}/api_surface.json"
    BYPRODUCTS "${MODEL}" "${GENERATED}/Radient.cpp" "${GENERATED}/Radient.mjs"
        "${GENERATED}/Radient.d.mts" "${GENERATED}/runtime.mjs" "${GENERATED}/byte_access.mjs"
        "${GENERATED}/api_surface.json"
    COMMENT "Generating Radient JavaScript bindings"
    VERBATIM)

add_executable(RadientWasm EXCLUDE_FROM_ALL "${GENERATED}/Radient.cpp" BrowserNative.cpp)
add_dependencies(RadientWasm Radient-GenerateJavaScript)

set(RADIENT_JAVASCRIPT_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
# The browser adapter supplies the combined size of both pools before Wasm starts.
set(RADIENT_BINDINGS_PTHREAD_POOL_SIZE "1" CACHE STRING "Default preloaded worker count for standalone Radient Wasm modules")

# Both Wasm modules link Radient and its shader translation libraries. Limit
# Ninja to one of these memory-intensive links at a time, while allowing
# compilation to use the requested build parallelism.
set_property(GLOBAL APPEND PROPERTY JOB_POOLS radient_wasm_link=1)

# Production bindings and the render-test executable share the same native
# library and module settings. Test-only image helpers stay out of RadientWasm.
function(configure_radient_wasm_target Target OutputDirectory)
    set_common_target_properties(${Target})
    set_property(TARGET ${Target} PROPERTY JOB_POOL_LINK radient_wasm_link)
    target_include_directories(${Target} PRIVATE "${RADIENT_JAVASCRIPT_SOURCE_DIR}" "${RADIENT_JAVASCRIPT_SOURCE_DIR}/..")
    target_link_libraries(${Target} PRIVATE Radient Diligent-Common Diligent-BuildSettings)
    set(RuntimeMethods "HEAPU8,FS,PThread")
    if(WEBGPU_SUPPORTED)
        target_link_libraries(${Target} PRIVATE Diligent-GraphicsEngineWebGPU-static Diligent-GraphicsTools)
        if(RENDER_STATE_CACHE_SUPPORTED)
            target_link_libraries(${Target} PRIVATE Diligent-Archiver-static)
        endif()
        string(APPEND RuntimeMethods ",specialHTMLTargets")
    endif()
    foreach(File RadientBrowser.mjs RadientBrowser.d.mts)
        configure_file("${RADIENT_JAVASCRIPT_SOURCE_DIR}/${File}" "${OutputDirectory}/${File}" COPYONLY)
    endforeach()
    # Enable the public ModuleOptions fields and the initialization hooks used
    # by the bindings. The shared response file documents each option.
    set_property(TARGET ${Target} APPEND PROPERTY LINK_DEPENDS
        "${BINDING_TOOLS}/javascript/IncomingModuleAPI.txt"
        "${BINDING_TOOLS}/javascript/initialization.js")
    # Standalone callers can bypass RadientBrowser's validation. Emscripten
    # decrements this value to zero, so a fraction or negative count would
    # keep allocating workers. Each of the two browser pools allows up to 128.
    set(WorkerCount "(n=>Number.isInteger(n)&&n>0&&n<=256?n:(${RADIENT_BINDINGS_PTHREAD_POOL_SIZE}))(Module['radientWorkerCount'])")
    target_link_options(${Target} PRIVATE
        "SHELL:--pre-js \"${BINDING_TOOLS}/javascript/initialization.js\""
        "-sINCOMING_MODULE_JS_API=@${BINDING_TOOLS}/javascript/IncomingModuleAPI.txt"
        -pthread --no-entry -sMODULARIZE=1 -sEXPORT_ES6=1 -sENVIRONMENT=web,node
        # Shader translation (glslang/Tint) needs more than the default 64 KiB stack.
        -sSTACK_SIZE=2097152
        "$<$<CONFIG:Debug>:-sSTACK_OVERFLOW_CHECK=2>"
        -sALLOW_MEMORY_GROWTH=1 -sASSERTIONS=1
        "-sPTHREAD_POOL_SIZE=${WorkerCount}"
        "-sEXPORTED_FUNCTIONS=['_malloc','_free']"
        "-sEXPORTED_RUNTIME_METHODS=${RuntimeMethods}")
    set_target_properties(${Target} PROPERTIES SUFFIX ".mjs" RUNTIME_OUTPUT_DIRECTORY "${OutputDirectory}")
endfunction()
configure_radient_wasm_target(RadientWasm "${GENERATED}")

add_subdirectory(tests)

set_target_properties(Radient-GenerateJavaScript RadientWasm PROPERTIES FOLDER "DiligentFX/Bindings")
