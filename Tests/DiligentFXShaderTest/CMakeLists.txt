# DEPFILE support for Visual Studio and Xcode requires CMake 3.21.
cmake_minimum_required(VERSION 3.21)

project(DiligentFXShaderTest CXX)

find_program(SLANGC_EXECUTABLE NAMES slangc HINTS "$ENV{VULKAN_SDK}/bin" REQUIRED)
get_filename_component(SLANG_BIN_DIR "${SLANGC_EXECUTABLE}" DIRECTORY)
find_path(SLANG_PRELUDE_DIR slang-cpp-prelude.h
    HINTS "${SLANG_BIN_DIR}/../include"
    PATH_SUFFIXES slang
    REQUIRED
)

set(TEST_SOURCES
    src/PBRCommonTest.cpp
    src/PBRCompositionTest.cpp
    src/PBRExtensionsTest.cpp
    src/PBRGGXTest.cpp
    src/PBRLightingTest.cpp
    src/PBRMaterialTest.cpp
    src/PBRShadingTest.cpp
    src/PBRTexturesTest.cpp
    src/PostFXCommonTest.cpp
    src/SSAOTest.cpp
    src/SSRTest.cpp
    src/TAATest.cpp
    include/ShaderTest.hpp
    shaders/RenderPBR/LightingContext.fxh
    shaders/RenderPBR/VertexContext.fxh
    shaders/RenderPBR/VSInputStruct.generated
    shaders/RenderPBR/VSOutputStruct.generated
    shaders/RenderPBR/PSOutputStruct.generated
    shaders/RenderPBR/PSMainFooter.generated
)
add_executable(DiligentFXShaderTest ${TEST_SOURCES})
source_group(TREE "${CMAKE_CURRENT_SOURCE_DIR}" FILES ${TEST_SOURCES})
set_common_target_properties(DiligentFXShaderTest)
target_link_libraries(DiligentFXShaderTest PRIVATE gtest_main Diligent-BuildSettings)
target_include_directories(DiligentFXShaderTest PRIVATE include)
target_include_directories(DiligentFXShaderTest SYSTEM PRIVATE
    "${DILIGENT_CORE_SOURCE_DIR}/Common/interface"
    "${SLANG_PRELUDE_DIR}"
    "${CMAKE_CURRENT_BINARY_DIR}"
)
set_target_properties(DiligentFXShaderTest PROPERTIES FOLDER "DiligentFX/Tests")

# Compile one set of shader defines. Slang's depfile tracks transitive shader includes.
function(add_cpu_shader NAME SOURCE)
    cmake_parse_arguments(SHADER "" "" "DEFINES;INCLUDE_DIRS" ${ARGN})
    set(ARGS
        "-I${DILIGENT_CORE_SOURCE_DIR}/Graphics/ShaderTools/include"
        "-I${CMAKE_CURRENT_SOURCE_DIR}/../../Shaders/Common/public"
    )
    foreach(DIR IN LISTS SHADER_INCLUDE_DIRS)
        list(APPEND ARGS "-I${DIR}")
    endforeach()
    foreach(DEFINE IN LISTS SHADER_DEFINES)
        list(APPEND ARGS "-D${DEFINE}")
    endforeach()

    set(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/${NAME}.inc")
    add_custom_command(
        OUTPUT "${OUTPUT}"
        COMMAND "${SLANGC_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/${SOURCE}"
                -target cpp ${ARGS} -o "${OUTPUT}" -depfile "${OUTPUT}.d"
        DEPENDS "${SOURCE}" "${SLANGC_EXECUTABLE}"
        DEPFILE "${OUTPUT}.d"
        VERBATIM
    )
    target_sources(DiligentFXShaderTest PRIVATE "${OUTPUT}" "${SOURCE}")
    source_group(TREE "${CMAKE_CURRENT_SOURCE_DIR}" FILES "${SOURCE}")
    source_group("generated" FILES "${OUTPUT}")
endfunction()

add_cpu_shader(PostFXCommon shaders/PostFXCommon.slang)

set(SSAO_INCLUDE_DIRS
    "${CMAKE_CURRENT_SOURCE_DIR}/../../Shaders/Common/private"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../Shaders/PostProcess/ScreenSpaceAmbientOcclusion/public"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../Shaders/PostProcess/ScreenSpaceAmbientOcclusion/private"
)
add_cpu_shader(SSAODepth shaders/SSAODepth.slang
    INCLUDE_DIRS ${SSAO_INCLUDE_DIRS}
    DEFINES SSAO_OPTION_HALF_RESOLUTION=1 SSAO_OPTION_INVERTED_DEPTH=0 SSAO_OPTION_HALF_PRECISION_DEPTH=0
)
add_cpu_shader(SSAODepthUNorm16 shaders/SSAODepth.slang
    INCLUDE_DIRS ${SSAO_INCLUDE_DIRS}
    DEFINES SSAO_OPTION_HALF_RESOLUTION=1 SSAO_OPTION_INVERTED_DEPTH=0 SSAO_OPTION_HALF_PRECISION_DEPTH=1
)
foreach(ALGORITHM IN ITEMS GTAO HBAO VBAO)
    add_cpu_shader(${ALGORITHM} shaders/SSAOVisibility.slang
        INCLUDE_DIRS ${SSAO_INCLUDE_DIRS}
        DEFINES SSAO_ALGORITHM=SSAO_ALGORITHM_${ALGORITHM}
                SSAO_OPTION_HALF_RESOLUTION=1 SSAO_OPTION_INVERTED_DEPTH=0 SSAO_OPTION_HALF_PRECISION_DEPTH=0
    )
    add_cpu_shader(${ALGORITHM}FullResReversedDepth shaders/SSAOVisibility.slang
        INCLUDE_DIRS ${SSAO_INCLUDE_DIRS}
        DEFINES SSAO_ALGORITHM=SSAO_ALGORITHM_${ALGORITHM}
                SSAO_OPTION_HALF_RESOLUTION=0 SSAO_OPTION_INVERTED_DEPTH=1 SSAO_OPTION_HALF_PRECISION_DEPTH=0
    )
endforeach()
add_cpu_shader(VBAOUNorm16 shaders/SSAOVisibility.slang
    INCLUDE_DIRS ${SSAO_INCLUDE_DIRS}
    DEFINES SSAO_ALGORITHM=SSAO_ALGORITHM_VBAO
            SSAO_OPTION_HALF_RESOLUTION=1 SSAO_OPTION_INVERTED_DEPTH=0 SSAO_OPTION_HALF_PRECISION_DEPTH=1
)
foreach(SLICES RANGE 2 4)
    foreach(SAMPLES RANGE 2 4)
        add_cpu_shader(GTAO${SLICES}x${SAMPLES} shaders/SSAOSampling.slang
            INCLUDE_DIRS ${SSAO_INCLUDE_DIRS}
            DEFINES SSAO_ALGORITHM=SSAO_ALGORITHM_GTAO
                    SSAO_OPTION_HALF_RESOLUTION=0 SSAO_OPTION_INVERTED_DEPTH=0 SSAO_OPTION_HALF_PRECISION_DEPTH=0
                    SSAO_SLICE_COUNT=${SLICES} SSAO_SAMPLES_PER_SLICE=${SAMPLES}
        )
    endforeach()
endforeach()

set(SSR_INCLUDE_DIRS
    "${CMAKE_CURRENT_SOURCE_DIR}/../../Shaders/Common/private"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../Shaders/PostProcess/ScreenSpaceReflection/public"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../Shaders/PostProcess/ScreenSpaceReflection/private"
)
add_cpu_shader(SSRIntersection shaders/SSRIntersection.slang
    INCLUDE_DIRS ${SSR_INCLUDE_DIRS}
    DEFINES SSR_OPTION_INVERTED_DEPTH=0 SSR_OPTION_HALF_RESOLUTION=0 SSR_OPTION_PREVIOUS_FRAME=0
)
add_cpu_shader(SSRIntersectionReversedDepth shaders/SSRIntersection.slang
    INCLUDE_DIRS ${SSR_INCLUDE_DIRS}
    DEFINES SSR_OPTION_INVERTED_DEPTH=1 SSR_OPTION_HALF_RESOLUTION=0 SSR_OPTION_PREVIOUS_FRAME=0
)
add_cpu_shader(SSRReprojection shaders/SSRReprojection.slang
    INCLUDE_DIRS ${SSR_INCLUDE_DIRS}
    DEFINES SSR_OPTION_INVERTED_DEPTH=0 SSR_OPTION_HALF_RESOLUTION=0
)
add_cpu_shader(SSRReprojectionReversedDepth shaders/SSRReprojection.slang
    INCLUDE_DIRS ${SSR_INCLUDE_DIRS}
    DEFINES SSR_OPTION_INVERTED_DEPTH=1 SSR_OPTION_HALF_RESOLUTION=0
)
add_cpu_shader(SSRHalfResolution shaders/SSRHalfResolution.slang
    INCLUDE_DIRS ${SSR_INCLUDE_DIRS}
    DEFINES SSR_OPTION_INVERTED_DEPTH=0 SSR_OPTION_HALF_RESOLUTION=1
)

set(TAA_INCLUDE_DIRS
    "${CMAKE_CURRENT_SOURCE_DIR}/../../Shaders/Common/private"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../Shaders/PostProcess/TemporalAntiAliasing/public"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../Shaders/PostProcess/TemporalAntiAliasing/private"
)
set(TAA_DEFINES TAA_OPTION_GAUSSIAN_WEIGHTING=0 TAA_OPTION_YCOCG_COLOR_SPACE=0)
add_cpu_shader(TAA shaders/TAA.slang
    INCLUDE_DIRS ${TAA_INCLUDE_DIRS}
    DEFINES ${TAA_DEFINES} TAA_OPTION_BICUBIC_FILTER=1 TAA_OPTION_FIVE_TAP_NEIGHBORHOOD=0
)
add_cpu_shader(TAABalanced shaders/TAA.slang
    INCLUDE_DIRS ${TAA_INCLUDE_DIRS}
    DEFINES ${TAA_DEFINES} TAA_OPTION_BICUBIC_FILTER=1 TAA_OPTION_FIVE_TAP_NEIGHBORHOOD=1
)
add_cpu_shader(TAAPerformance shaders/TAA.slang
    INCLUDE_DIRS ${TAA_INCLUDE_DIRS}
    DEFINES ${TAA_DEFINES} TAA_OPTION_BICUBIC_FILTER=0 TAA_OPTION_FIVE_TAP_NEIGHBORHOOD=1
)

set(PBR_SHADER_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../Shaders/PBR/public")
set(PBR_SHADER_PRIVATE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../Shaders/PBR/private")
add_cpu_shader(PBRCommon shaders/PBRCommon.slang
    INCLUDE_DIRS "${PBR_SHADER_INCLUDE_DIR}"
)
add_cpu_shader(PBRGGX shaders/PBRGGX.slang)
add_cpu_shader(PBRLighting shaders/PBRLighting.slang
    INCLUDE_DIRS
        "${PBR_SHADER_INCLUDE_DIR}"
        "${PBR_SHADER_PRIVATE_DIR}"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../Shaders/Common/private"
)
add_cpu_shader(PBRMaterial shaders/PBRMaterial.slang
    INCLUDE_DIRS "${PBR_SHADER_INCLUDE_DIR}"
    DEFINES ENABLE_IRIDESCENCE=1
)
add_cpu_shader(PBRSingleScattering shaders/PBRShading.slang
    INCLUDE_DIRS "${PBR_SHADER_INCLUDE_DIR}"
    DEFINES USE_IBL_MULTIPLE_SCATTERING=0
)
add_cpu_shader(PBRMultipleScattering shaders/PBRShading.slang
    INCLUDE_DIRS "${PBR_SHADER_INCLUDE_DIR}"
    DEFINES USE_IBL_MULTIPLE_SCATTERING=1
)
add_cpu_shader(PBRTextures shaders/PBRTextures.slang
    INCLUDE_DIRS "${PBR_SHADER_INCLUDE_DIR}" "${PBR_SHADER_PRIVATE_DIR}"
)

set(PBR_EXTENSION_DEFINES
    ENABLE_ANISOTROPY=1
    ENABLE_SHEEN=1
    ENABLE_CLEAR_COAT=1
    ENABLE_IRIDESCENCE=1
    ENABLE_TRANSMISSION=1
    ENABLE_VOLUME=1
)
add_cpu_shader(PBRExtensionsIBL shaders/PBRExtensions.slang
    INCLUDE_DIRS "${PBR_SHADER_INCLUDE_DIR}" "${PBR_SHADER_PRIVATE_DIR}"
    DEFINES ${PBR_EXTENSION_DEFINES} USE_IBL=1
)
add_cpu_shader(PBRExtensionsNoIBL shaders/PBRExtensions.slang
    INCLUDE_DIRS "${PBR_SHADER_INCLUDE_DIR}" "${PBR_SHADER_PRIVATE_DIR}"
    DEFINES ${PBR_EXTENSION_DEFINES} USE_IBL=0
)

set(PBR_COMPOSITION_INCLUDE_DIRS
    "${PBR_SHADER_INCLUDE_DIR}"
    "${PBR_SHADER_PRIVATE_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/shaders/RenderPBR"
)
add_cpu_shader(PBRPackedNormals shaders/PBRPackedNormals.slang
    INCLUDE_DIRS ${PBR_COMPOSITION_INCLUDE_DIRS}
    DEFINES USE_VERTEX_NORMALS=1 PACK_VERTEX_NORMALS=1
)
add_cpu_shader(PBRPackedNormalsMorph shaders/PBRPackedNormals.slang
    INCLUDE_DIRS ${PBR_COMPOSITION_INCLUDE_DIRS}
    DEFINES USE_VERTEX_NORMALS=1 PACK_VERTEX_NORMALS=1 USE_MORPH_TARGETS=1 MAX_ACTIVE_MORPH_TARGET_COUNT=1
)
add_cpu_shader(PBROcclusion shaders/PBROcclusion.slang
    INCLUDE_DIRS ${PBR_COMPOSITION_INCLUDE_DIRS}
    DEFINES PBR_MAX_LIGHTS=0 USE_IBL=0 USE_TEXCOORD0=1 USE_AO_MAP=1
            PBR_NUM_TEXTURE_ATTRIBUTES=1 OcclusionTextureAttribId=0
)
add_cpu_shader(PBRNormalMaps shaders/PBRNormalMaps.slang
    INCLUDE_DIRS ${PBR_COMPOSITION_INCLUDE_DIRS}
    DEFINES PBR_MAX_LIGHTS=0 USE_IBL=0 USE_TEXCOORD0=1 USE_NORMAL_MAP=1
            ENABLE_CLEAR_COAT=1 USE_CLEAR_COAT_NORMAL_MAP=1
            PBR_NUM_TEXTURE_ATTRIBUTES=2 NormalTextureAttribId=0 ClearCoatNormalTextureAttribId=1
)
set(PBR_COMPOSITION_DEFINES
    PBR_MAX_LIGHTS=2
    ENABLE_SHEEN=1
    ENABLE_CLEAR_COAT=1
    ENABLE_TRANSMISSION=1
    ENABLE_VOLUME=1
)
add_cpu_shader(PBRCompositionIBL shaders/PBRComposition.slang
    INCLUDE_DIRS ${PBR_COMPOSITION_INCLUDE_DIRS}
    DEFINES ${PBR_COMPOSITION_DEFINES} USE_IBL=1
)
add_cpu_shader(PBRCompositionNoIBL shaders/PBRComposition.slang
    INCLUDE_DIRS ${PBR_COMPOSITION_INCLUDE_DIRS}
    DEFINES ${PBR_COMPOSITION_DEFINES} USE_IBL=0
)
add_cpu_shader(PBRAnisotropyUV shaders/PBRAnisotropyUV.slang
    INCLUDE_DIRS ${PBR_COMPOSITION_INCLUDE_DIRS}
    DEFINES PBR_MAX_LIGHTS=0 USE_IBL=0 ENABLE_ANISOTROPY=1 USE_TEXCOORD0=1 USE_TEXCOORD1=1
)
set(PBR_ANISOTROPY_DEFINES
    PBR_MAX_LIGHTS=1 USE_IBL=0 ENABLE_ANISOTROPY=1
    USE_NORMAL_MAP=1 USE_TEXCOORD0=1 PBR_NUM_TEXTURE_ATTRIBUTES=1 NormalTextureAttribId=0
)
add_cpu_shader(PBRNormalMappedAnisotropy shaders/PBRAnisotropy.slang
    INCLUDE_DIRS ${PBR_COMPOSITION_INCLUDE_DIRS}
    DEFINES ${PBR_ANISOTROPY_DEFINES} USE_VERTEX_TANGENTS=0
)
foreach(COMPONENTS 3 4)
    add_cpu_shader(PBRAnisotropyFloat${COMPONENTS}Tangent shaders/PBRAnisotropy.slang
        INCLUDE_DIRS ${PBR_COMPOSITION_INCLUDE_DIRS}
        DEFINES ${PBR_ANISOTROPY_DEFINES} USE_VERTEX_TANGENTS=1 TANGENT_COMPONENTS=${COMPONENTS}
    )
endforeach()
