cmake_minimum_required (VERSION 3.10)

set(SOURCE
    "${CMAKE_CURRENT_SOURCE_DIR}/src/PostFXRenderTechnique.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/PostFXContext.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/PostFXDepthPyramidBuilder.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/PostFXMipChain.cpp"
)

set(INCLUDE
    "${CMAKE_CURRENT_SOURCE_DIR}/include/PostFXMipGenerator.hpp"
)

set(INTERFACE
    "${CMAKE_CURRENT_SOURCE_DIR}/interface/PostFXRenderTechnique.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/interface/PostFXContext.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/interface/PostFXDepthPyramidBuilder.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/interface/PostFXMipChain.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/interface/PostFXQualityProfile.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/interface/PostFXTextureCache.hpp"
)

target_sources(DiligentFX PRIVATE ${SOURCE} ${INTERFACE} ${INCLUDE})

target_include_directories(DiligentFX
PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/interface"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../Shaders/PostProcess/Common/public"
)
