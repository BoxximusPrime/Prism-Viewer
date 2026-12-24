cmake_minimum_required(VERSION 3.25)
# Visual Studio builds the shader commands in parallel, which the viewer's shader hot reload relies on to stay quick.
if(POLICY CMP0147)
    cmake_policy(SET CMP0147 NEW)
endif()
project(Prism VERSION 0.3.0 LANGUAGES C CXX)

if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "The M0 graphics proof requires 64-bit Windows.")
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Release code generation, set before dependencies so they are built the same way.
# AVX2 needs a 2013+ CPU (Haswell / Excavator); turn PRISM_AVX2 off for a baseline build.
option(PRISM_AVX2 "Compile for AVX2 CPUs" ON)
if(MSVC AND PRISM_AVX2)
    add_compile_options(/arch:AVX2)
endif()
# Link-time code generation (/GL + /LTCG) for Release, including dependencies
# that declare an older CMake version.
set(CMAKE_POLICY_DEFAULT_CMP0069 NEW)
set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
set(CMAKE_CXX_EXTENSIONS OFF)
option(PRISM_GRAPHICS_VALIDATION "Enable D3D12 and NVRHI validation" OFF)

include(FetchContent)
block()
    set(LIBTYPE SHARED)
    set(ALSOFT_UTILS OFF CACHE BOOL "" FORCE)
    set(ALSOFT_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(ALSOFT_TESTS OFF CACHE BOOL "" FORCE)
    set(ALSOFT_INSTALL OFF CACHE BOOL "" FORCE)
    set(ALSOFT_INSTALL_CONFIG OFF CACHE BOOL "" FORCE)
    set(ALSOFT_INSTALL_HRTF_DATA OFF CACHE BOOL "" FORCE)
    set(ALSOFT_INSTALL_AMBDEC_PRESETS OFF CACHE BOOL "" FORCE)
    set(ALSOFT_ENABLE_MODULES OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(openal_soft
        GIT_REPOSITORY https://github.com/kcat/openal-soft.git
        GIT_TAG b2c48f7718ef3fcf67921a8b6534c4914e328970) # 1.25.2
    FetchContent_MakeAvailable(openal_soft)
endblock()

block()
    set(BUILD_SHARED_LIBS OFF)
    set(BUILD_STATIC_LIBS ON)
    set(BUILD_CURL_EXE OFF)
    set(BUILD_LIBCURL_DOCS OFF)
    set(BUILD_MISC_DOCS OFF)
    set(BUILD_TESTING OFF)
    set(BUILD_EXAMPLES OFF)
    set(CURL_DISABLE_INSTALL ON)
    set(HTTP_ONLY ON)
    set(CURL_USE_SCHANNEL ON)
    set(CURL_USE_OPENSSL OFF)
    set(CURL_USE_LIBPSL OFF)
    set(CURL_ZLIB OFF)
    set(CURL_BROTLI OFF)
    set(CURL_ZSTD OFF)
    FetchContent_Declare(curl
        URL https://curl.se/download/curl-8.22.0.tar.xz
        URL_HASH SHA256=f7ef3ae8a22e521f289803fe93543eb64c329b58aa73a9e224dfd915a2a5f4f7
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
    FetchContent_MakeAvailable(curl)
endblock()
block()
    set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
    set(BUILD_SHARED_LIBS ON)
    set(BUILD_LIBOUT123 OFF)
    set(BUILD_PROGRAMS OFF)
    FetchContent_Declare(mpg123
        URL https://www.mpg123.de/download/mpg123-1.33.7.tar.bz2
        URL_HASH SHA256=31d0e35a4ca567ec9b5ebda6c3062bb4435d6d3eacd6ef0d95cadd7854dc03ee
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        SOURCE_SUBDIR ports/cmake)
    FetchContent_MakeAvailable(mpg123)
    target_include_directories(libmpg123 INTERFACE "$<BUILD_INTERFACE:${mpg123_SOURCE_DIR}/src/include>")
    target_compile_definitions(libmpg123 PRIVATE BUILD_MPG123_DLL INTERFACE LINK_MPG123_DLL)
endblock()

# Ogg Vorbis decoding for Second Life sound assets: stb_vorbis, one file pinned by commit and hash.
set(STB_VORBIS_DIR "${CMAKE_BINARY_DIR}/_deps/stb_vorbis")
if(NOT EXISTS "${STB_VORBIS_DIR}/stb_vorbis.c")
    file(DOWNLOAD https://raw.githubusercontent.com/nothings/stb/9600522de53973336fa033a289858a4354cbb04c/stb_vorbis.c
        "${STB_VORBIS_DIR}/stb_vorbis.c"
        EXPECTED_HASH SHA256=b52cf518355f7b2d181f18b97b812f361ffeb26299d935c8cf29e842401d60a6 STATUS stb_vorbis_status)
    list(GET stb_vorbis_status 0 stb_vorbis_code)
    if(NOT stb_vorbis_code EQUAL 0)
        file(REMOVE "${STB_VORBIS_DIR}/stb_vorbis.c")
        message(FATAL_ERROR "stb_vorbis download failed: ${stb_vorbis_status}")
    endif()
endif()
add_library(stb_vorbis STATIC "${STB_VORBIS_DIR}/stb_vorbis.c")
target_include_directories(stb_vorbis PUBLIC "${STB_VORBIS_DIR}")
target_compile_definitions(stb_vorbis PUBLIC STB_VORBIS_NO_STDIO STB_VORBIS_NO_PUSHDATA_API)
target_compile_options(stb_vorbis PRIVATE $<$<C_COMPILER_ID:MSVC>:/w>)

set(JSON_BuildTests OFF CACHE BOOL "" FORCE)
set(JSON_Install OFF CACHE BOOL "" FORCE)
FetchContent_Declare(nlohmann_json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG 55f93686c01528224f448c19128836e7df245f72)
FetchContent_MakeAvailable(nlohmann_json)
# Simplifies worn rigged meshes into the lower-detail copies their shadows are drawn from (avatar_frame.cpp).
FetchContent_Declare(meshoptimizer
    GIT_REPOSITORY https://github.com/zeux/meshoptimizer.git
    GIT_TAG v0.22)
FetchContent_MakeAvailable(meshoptimizer)
set(ZLIB_BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(ZLIB_BUILD_SHARED OFF CACHE BOOL "" FORCE)
set(ZLIB_BUILD_STATIC ON CACHE BOOL "" FORCE)
set(ZLIB_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_Declare(zlib
    URL https://zlib.net/zlib132.zip
    URL_HASH SHA256=e8bf55f3017aa181690990cb58a994e77885da140609fc8f94abe9b65d2cae28
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(zlib)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(BUILD_CODEC OFF CACHE BOOL "" FORCE)
set(BUILD_JPIP OFF CACHE BOOL "" FORCE)
# Seven commits past v2.5.4 (which is in no release): 91d08b11 bounds the tile-part index write in
# opj_j2k_read_sod, a heap overflow on a crafted codestream. Every texture from the grid is decoded with this.
FetchContent_Declare(openjpeg
    GIT_REPOSITORY https://github.com/uclouvain/openjpeg.git
    GIT_TAG d33cbecc148d3affcdf403211fddc2cc5d442379)
# Keep the dependency's legacy output-path cache entries from moving Prism's binaries.
set(EXECUTABLE_OUTPUT_PATH "" CACHE PATH "" FORCE)
set(LIBRARY_OUTPUT_PATH "" CACHE PATH "" FORCE)
set(BUILD_TESTING OFF)
FetchContent_MakeAvailable(openjpeg)
unset(BUILD_TESTING)
get_target_property(PRISM_OPENJPEG_SOURCES openjp2 SOURCES)
list(FILTER PRISM_OPENJPEG_SOURCES EXCLUDE REGEX "/opj_malloc\\.c$")
set_property(TARGET openjp2 PROPERTY SOURCES ${PRISM_OPENJPEG_SOURCES})
target_sources(openjp2 PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src/texture_codec_memory.cpp")
FetchContent_Declare(directx_headers
    GIT_REPOSITORY https://github.com/microsoft/DirectX-Headers.git
    GIT_TAG d873b344dc540898868697245f100c2a67fe68d9)
FetchContent_MakeAvailable(directx_headers)

set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
foreach(dep ZLIB BZIP2 PNG HARFBUZZ BROTLI)
    set(FT_DISABLE_${dep} ON CACHE BOOL "" FORCE)
endforeach()
FetchContent_Declare(freetype
    GIT_REPOSITORY https://github.com/freetype/freetype.git
    GIT_TAG 0a0221a1347e2f1e07c395263540026e9a0aa7c7
    OVERRIDE_FIND_PACKAGE)
FetchContent_MakeAvailable(freetype)
add_library(Freetype::Freetype ALIAS freetype)

set(RMLUI_SAMPLES OFF CACHE BOOL "" FORCE)
set(RMLUI_PRECOMPILED_HEADERS OFF CACHE BOOL "" FORCE)
set(RMLUI_THIRDPARTY_CONTAINERS OFF CACHE BOOL "" FORCE)
FetchContent_Declare(rmlui
    GIT_REPOSITORY https://github.com/mikke89/RmlUi.git
    GIT_TAG ba95ffe8bfb6370efb2cdcca927eaad4710c5413)
FetchContent_MakeAvailable(rmlui)
# Prism's changes to RmlUi (third_party/rmlui/README.md) are a patch on the fetched source. PATCH is applied to the git
# checkout at SOURCE once; the copy left there (.prism-patch) is what is applied, so a changed patch takes the old one out
# first and only the files the patch names are touched.
function(prism_apply_patch SOURCE PATCH)
    find_package(Git REQUIRED)
    set(applied "${SOURCE}/.prism-patch")
    if(EXISTS "${applied}")
        file(SHA256 "${applied}" old)
        file(SHA256 "${PATCH}" new)
        if(old STREQUAL new)
            return()
        endif()
        execute_process(COMMAND "${GIT_EXECUTABLE}" apply --reverse --whitespace=nowarn .prism-patch WORKING_DIRECTORY "${SOURCE}" RESULT_VARIABLE result)
        if(NOT result EQUAL 0)
            message(FATAL_ERROR "Could not take the old patch out of ${SOURCE}. Delete that folder and configure again.")
        endif()
        file(REMOVE "${applied}")
    endif()
    execute_process(COMMAND "${GIT_EXECUTABLE}" apply --whitespace=nowarn "${PATCH}" WORKING_DIRECTORY "${SOURCE}" RESULT_VARIABLE result)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "Could not apply ${PATCH} to ${SOURCE}. Delete that folder and configure again.")
    endif()
    configure_file("${PATCH}" "${applied}" COPYONLY)
endfunction()
prism_apply_patch("${rmlui_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/third_party/rmlui/layout-reuse.patch")

set(NVRHI_WITH_DX12 ON CACHE BOOL "" FORCE)
set(NVRHI_WITH_DX11 OFF CACHE BOOL "" FORCE)
set(NVRHI_WITH_VULKAN OFF CACHE BOOL "" FORCE)
set(NVRHI_WITH_NVAPI OFF CACHE BOOL "" FORCE)
set(NVRHI_WITH_RTXMU OFF CACHE BOOL "" FORCE)
set(NVRHI_WITH_AFTERMATH OFF CACHE BOOL "" FORCE)
set(NVRHI_WITH_VALIDATION ON CACHE BOOL "" FORCE)
set(NVRHI_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(NVRHI_INSTALL OFF CACHE BOOL "" FORCE)
set(NVRHI_FETCH_DIRECTX_HEADERS OFF CACHE BOOL "" FORCE)
FetchContent_Declare(nvrhi
    GIT_REPOSITORY https://github.com/NVIDIA-RTX/NVRHI.git
    GIT_TAG bf0bbd9b666a7297492beb1999a4ddc0dfded143)
FetchContent_MakeAvailable(nvrhi)

FetchContent_Declare(dxc
    URL https://github.com/microsoft/DirectXShaderCompiler/releases/download/v1.9.2609/dxc_2026_09_29.zip
    URL_HASH SHA256=ad31b1fc8443175d204f77a611fdb3ef2ec42759bdc2f1167368de24a4a7e7f1
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(dxc)
set(PRISM_VS "${CMAKE_CURRENT_BINARY_DIR}/scene_vs.dxil")
set(PRISM_PS "${CMAKE_CURRENT_BINARY_DIR}/scene_ps.dxil")
set(PRISM_IMPOSTOR_PS "${CMAKE_CURRENT_BINARY_DIR}/impostor_opaque_ps.dxil")
# Avatar pictures (renderer_pictures.cpp): impostor shading without sun shadows or the fog volume.
set(PRISM_PICTURE_PS "${CMAKE_CURRENT_BINARY_DIR}/picture_opaque_ps.dxil")
set(PRISM_PICTURE_BLEND_PS "${CMAKE_CURRENT_BINARY_DIR}/picture_blend_ps.dxil")
set(PRISM_CAMERA_PICK "${CMAKE_CURRENT_BINARY_DIR}/camera_pick.dxil")
add_custom_command(OUTPUT "${PRISM_CAMERA_PICK}"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T cs_6_0 -E main -Fo "${PRISM_CAMERA_PICK}" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/camera_pick.hlsl"
    DEPENDS shaders/camera_pick.hlsl VERBATIM)
set(PRISM_INDIRECT_VS "${CMAKE_CURRENT_BINARY_DIR}/scene_indirect_vs.dxil")
set(PRISM_INDIRECT_PS "${CMAKE_CURRENT_BINARY_DIR}/scene_indirect_ps.dxil")
set(PRISM_INDIRECT_CULL "${CMAKE_CURRENT_BINARY_DIR}/scene_indirect_cull.dxil")
set(PRISM_TONE_VS "${CMAKE_CURRENT_BINARY_DIR}/tone_vs.dxil")
set(PRISM_TONE_PS "${CMAKE_CURRENT_BINARY_DIR}/tone_ps.dxil")
set(PRISM_EXPOSURE_METER "${CMAKE_CURRENT_BINARY_DIR}/exposure_meter.dxil")
set(PRISM_EXPOSURE_ADAPT "${CMAKE_CURRENT_BINARY_DIR}/exposure_adapt.dxil")
add_custom_command(OUTPUT "${PRISM_EXPOSURE_METER}" "${PRISM_EXPOSURE_ADAPT}"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T cs_6_0 -E meter -Fo "${PRISM_EXPOSURE_METER}" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/exposure.hlsl"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T cs_6_0 -E adapt -Fo "${PRISM_EXPOSURE_ADAPT}" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/exposure.hlsl"
    DEPENDS shaders/exposure.hlsl VERBATIM)
set(PRISM_UI_VS "${CMAKE_CURRENT_BINARY_DIR}/ui_vs.dxil")
set(PRISM_UI_PS "${CMAKE_CURRENT_BINARY_DIR}/ui_ps.dxil")
set(PRISM_UI_WORLD_PS "${CMAKE_CURRENT_BINARY_DIR}/ui_world_ps.dxil")
set(PRISM_GLASS_DOWN "${CMAKE_CURRENT_BINARY_DIR}/glass_down.dxil")
set(PRISM_GLASS_H "${CMAKE_CURRENT_BINARY_DIR}/glass_h.dxil")
set(PRISM_GLASS_V "${CMAKE_CURRENT_BINARY_DIR}/glass_v.dxil")
set(PRISM_GLASS_VS "${CMAKE_CURRENT_BINARY_DIR}/glass_vs.dxil")
set(PRISM_GLASS_PS "${CMAKE_CURRENT_BINARY_DIR}/glass_ps.dxil")
# prism_dxc(<output> <source> <dxc arguments...> [DEPENDS <files...>]): one shader per custom command, so the
# scene.hlsl variants compile side by side (CMP0147) instead of in sequence.
function(prism_dxc output source)
    cmake_parse_arguments(PARSE_ARGV 2 arg "" "" "DEPENDS")
    add_custom_command(OUTPUT "${output}"
        COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" ${arg_UNPARSED_ARGUMENTS} -Fo "${output}" "${CMAKE_CURRENT_SOURCE_DIR}/${source}"
        DEPENDS ${source} ${arg_DEPENDS} VERBATIM)
endfunction()
set(PRISM_SCENE_DEPENDS shaders/shadows.hlsli shaders/projector_shadows.hlsli shaders/atmosphere.hlsli shaders/physical_sky.hlsli shaders/reflection_probes.hlsli shaders/cloud_panorama.hlsli shaders/terrain_pbr.hlsli shaders/indirect_abi.hlsli shaders/avatar_skinning.hlsli shaders/oit.hlsli)
prism_dxc("${PRISM_VS}" shaders/scene.hlsl -T vs_6_0 -E vs_main DEPENDS ${PRISM_SCENE_DEPENDS})
prism_dxc("${PRISM_PS}" shaders/scene.hlsl -T ps_6_0 -E ps_main DEPENDS ${PRISM_SCENE_DEPENDS})
prism_dxc("${PRISM_IMPOSTOR_PS}" shaders/scene.hlsl -T ps_6_0 -E ps_impostor_opaque DEPENDS ${PRISM_SCENE_DEPENDS})
prism_dxc("${PRISM_PICTURE_PS}" shaders/scene.hlsl -D PRISM_PICTURE=1 -T ps_6_0 -E ps_impostor_opaque DEPENDS ${PRISM_SCENE_DEPENDS})
prism_dxc("${PRISM_PICTURE_BLEND_PS}" shaders/scene.hlsl -D PRISM_PICTURE=1 -T ps_6_0 -E ps_main DEPENDS ${PRISM_SCENE_DEPENDS})
prism_dxc("${PRISM_INDIRECT_VS}" shaders/scene.hlsl -D PRISM_INDIRECT=1 -T vs_6_0 -E vs_main DEPENDS ${PRISM_SCENE_DEPENDS})
prism_dxc("${PRISM_INDIRECT_PS}" shaders/scene.hlsl -D PRISM_INDIRECT=1 -T ps_6_0 -E ps_main DEPENDS ${PRISM_SCENE_DEPENDS})
prism_dxc("${PRISM_INDIRECT_CULL}" shaders/indirect_cull.hlsl -T cs_6_0 -E main DEPENDS shaders/indirect_abi.hlsli)
set(PRISM_TAA_RESOLVE "${CMAKE_CURRENT_BINARY_DIR}/taa_resolve.dxil")
add_custom_command(OUTPUT "${PRISM_TAA_RESOLVE}"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T cs_6_0 -E main -Fo "${PRISM_TAA_RESOLVE}" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/temporal_aa.hlsl"
    DEPENDS shaders/temporal_aa.hlsl shaders/oit.hlsli VERBATIM)
set(PRISM_TAA_SHARPEN "${CMAKE_CURRENT_BINARY_DIR}/taa_sharpen.dxil")
add_custom_command(OUTPUT "${PRISM_TAA_SHARPEN}"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T ps_6_0 -E ps_sharp -Fo "${PRISM_TAA_SHARPEN}" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/tonemap.hlsl"
    DEPENDS shaders/tonemap.hlsl third_party/aces-hill/ACES.hlsl VERBATIM)
# HDR output (Renderer::set_hdr): the light past white, and the scRGB picture.
prism_dxc("${CMAKE_CURRENT_BINARY_DIR}/tone_excess.dxil" shaders/tonemap.hlsl -T ps_6_0 -E ps_excess DEPENDS third_party/aces-hill/ACES.hlsl)
prism_dxc("${CMAKE_CURRENT_BINARY_DIR}/hdr_output_vs.dxil" shaders/hdr_output.hlsl -T vs_6_0 -E vs_main)
prism_dxc("${CMAKE_CURRENT_BINARY_DIR}/hdr_output_ps.dxil" shaders/hdr_output.hlsl -T ps_6_0 -E ps_main)
set(PRISM_TAA_SHADERS "${PRISM_TAA_RESOLVE}" "${PRISM_TAA_SHARPEN}" "${CMAKE_CURRENT_BINARY_DIR}/tone_excess.dxil"
    "${CMAKE_CURRENT_BINARY_DIR}/hdr_output_vs.dxil" "${CMAKE_CURRENT_BINARY_DIR}/hdr_output_ps.dxil" "${CMAKE_CURRENT_BINARY_DIR}/taa_depth_vs.dxil" "${CMAKE_CURRENT_BINARY_DIR}/taa_depth_ps.dxil"
    "${CMAKE_CURRENT_BINARY_DIR}/taa_canvas_vs.dxil" "${CMAKE_CURRENT_BINARY_DIR}/taa_canvas_ps.dxil")
# RLV's vision spheres and overlay (src/renderer_rlv.cpp).
prism_dxc("${CMAKE_CURRENT_BINARY_DIR}/rlv_vision_vs.dxil" shaders/rlv_vision.hlsl -T vs_6_0 -E vs_main DEPENDS shaders/oit.hlsli)
prism_dxc("${CMAKE_CURRENT_BINARY_DIR}/rlv_vision_ps.dxil" shaders/rlv_vision.hlsl -T ps_6_0 -E ps_main DEPENDS shaders/oit.hlsli)
prism_dxc("${CMAKE_CURRENT_BINARY_DIR}/rlv_overlay_ps.dxil" shaders/rlv_vision.hlsl -T ps_6_0 -E overlay_ps DEPENDS shaders/oit.hlsli)
list(APPEND PRISM_TAA_SHADERS "${CMAKE_CURRENT_BINARY_DIR}/rlv_vision_vs.dxil" "${CMAKE_CURRENT_BINARY_DIR}/rlv_vision_ps.dxil" "${CMAKE_CURRENT_BINARY_DIR}/rlv_overlay_ps.dxil")
prism_dxc("${CMAKE_CURRENT_BINARY_DIR}/taa_depth_vs.dxil" shaders/depth_upscale.hlsl -T vs_6_0 -E vs_main)
prism_dxc("${CMAKE_CURRENT_BINARY_DIR}/taa_depth_ps.dxil" shaders/depth_upscale.hlsl -T ps_6_0 -E ps_main)
prism_dxc("${CMAKE_CURRENT_BINARY_DIR}/taa_canvas_vs.dxil" shaders/particle_canvas.hlsl -T vs_6_0 -E vs_main)
prism_dxc("${CMAKE_CURRENT_BINARY_DIR}/taa_canvas_ps.dxil" shaders/particle_canvas.hlsl -T ps_6_0 -E ps_main)
# Photo mode's depth of field (Renderer::DepthOfField), on the scene before the antialiasing resolve.
prism_dxc("${CMAKE_CURRENT_BINARY_DIR}/taa_dof_setup.dxil" shaders/depth_of_field.hlsl -D SETUP=1 -T cs_6_0 -E setup DEPENDS shaders/oit.hlsli)
prism_dxc("${CMAKE_CURRENT_BINARY_DIR}/taa_dof_spread.dxil" shaders/depth_of_field.hlsl -D SPREAD=1 -T cs_6_0 -E spread)
prism_dxc("${CMAKE_CURRENT_BINARY_DIR}/taa_dof_gather.dxil" shaders/depth_of_field.hlsl -D GATHER=1 -T ps_6_0 -E ps_gather)
list(APPEND PRISM_TAA_SHADERS "${CMAKE_CURRENT_BINARY_DIR}/taa_dof_setup.dxil" "${CMAKE_CURRENT_BINARY_DIR}/taa_dof_spread.dxil" "${CMAKE_CURRENT_BINARY_DIR}/taa_dof_gather.dxil")
# Motion blur (Renderer::MotionBlur), on the resolved image before bloom and tone mapping.
prism_dxc("${CMAKE_CURRENT_BINARY_DIR}/taa_blur_prepare.dxil" shaders/motion_blur.hlsl -D PREPARE=1 -T cs_6_0 -E prepare)
prism_dxc("${CMAKE_CURRENT_BINARY_DIR}/taa_blur_rows.dxil" shaders/motion_blur.hlsl -D ROWS=1 -T cs_6_0 -E rows_max)
prism_dxc("${CMAKE_CURRENT_BINARY_DIR}/taa_blur_columns.dxil" shaders/motion_blur.hlsl -D COLUMNS=1 -T cs_6_0 -E columns_max)
prism_dxc("${CMAKE_CURRENT_BINARY_DIR}/taa_blur_spread.dxil" shaders/motion_blur.hlsl -D SPREAD=1 -T cs_6_0 -E spread)
prism_dxc("${CMAKE_CURRENT_BINARY_DIR}/taa_blur_vs.dxil" shaders/motion_blur.hlsl -D GATHER=1 -T vs_6_0 -E vs_main)
prism_dxc("${CMAKE_CURRENT_BINARY_DIR}/taa_blur_gather.dxil" shaders/motion_blur.hlsl -D GATHER=1 -T ps_6_0 -E ps_gather)
list(APPEND PRISM_TAA_SHADERS "${CMAKE_CURRENT_BINARY_DIR}/taa_blur_prepare.dxil" "${CMAKE_CURRENT_BINARY_DIR}/taa_blur_rows.dxil" "${CMAKE_CURRENT_BINARY_DIR}/taa_blur_columns.dxil"
    "${CMAKE_CURRENT_BINARY_DIR}/taa_blur_spread.dxil" "${CMAKE_CURRENT_BINARY_DIR}/taa_blur_vs.dxil" "${CMAKE_CURRENT_BINARY_DIR}/taa_blur_gather.dxil")
foreach(mode direct indirect)
    set(defines -D PRISM_TAA=1)
    if(mode STREQUAL "indirect")
        list(APPEND defines -D PRISM_INDIRECT=1)
    endif()
    set(prefix "${CMAKE_CURRENT_BINARY_DIR}/taa_${mode}")
    prism_dxc("${prefix}_vs.dxil" shaders/scene.hlsl ${defines} -T vs_6_0 -E vs_main DEPENDS ${PRISM_SCENE_DEPENDS})
    prism_dxc("${prefix}_ps.dxil" shaders/scene.hlsl ${defines} -T ps_6_0 -E ps_temporal DEPENDS ${PRISM_SCENE_DEPENDS})
    prism_dxc("${prefix}_blend.dxil" shaders/scene.hlsl ${defines} -T ps_6_0 -E ps_temporal_blend DEPENDS ${PRISM_SCENE_DEPENDS})
    list(APPEND PRISM_TAA_SHADERS "${prefix}_vs.dxil" "${prefix}_ps.dxil" "${prefix}_blend.dxil")
endforeach()
# Skin: the main view's opaque pixel shaders with the two extra targets the diffusion pass reads, and that pass.
set(PRISM_SKIN_SHADERS "${CMAKE_CURRENT_BINARY_DIR}/skin_direct_ps.dxil" "${CMAKE_CURRENT_BINARY_DIR}/skin_indirect_ps.dxil"
    "${CMAKE_CURRENT_BINARY_DIR}/skin_taa_direct_ps.dxil" "${CMAKE_CURRENT_BINARY_DIR}/skin_taa_indirect_ps.dxil")
prism_dxc("${CMAKE_CURRENT_BINARY_DIR}/skin_direct_ps.dxil" shaders/scene.hlsl -T ps_6_0 -E ps_opaque_skin DEPENDS ${PRISM_SCENE_DEPENDS})
prism_dxc("${CMAKE_CURRENT_BINARY_DIR}/skin_indirect_ps.dxil" shaders/scene.hlsl -D PRISM_INDIRECT=1 -T ps_6_0 -E ps_opaque_skin DEPENDS ${PRISM_SCENE_DEPENDS})
prism_dxc("${CMAKE_CURRENT_BINARY_DIR}/skin_taa_direct_ps.dxil" shaders/scene.hlsl -D PRISM_TAA=1 -T ps_6_0 -E ps_temporal_skin DEPENDS ${PRISM_SCENE_DEPENDS})
prism_dxc("${CMAKE_CURRENT_BINARY_DIR}/skin_taa_indirect_ps.dxil" shaders/scene.hlsl -D PRISM_TAA=1 -D PRISM_INDIRECT=1 -T ps_6_0 -E ps_temporal_skin DEPENDS ${PRISM_SCENE_DEPENDS})
set(PRISM_SKIN_DIFFUSION_SHADERS "${CMAKE_CURRENT_BINARY_DIR}/skin_diffusion_vs.dxil" "${CMAKE_CURRENT_BINARY_DIR}/skin_diffusion_across.dxil" "${CMAKE_CURRENT_BINARY_DIR}/skin_diffusion_down.dxil")
add_custom_command(OUTPUT ${PRISM_SKIN_DIFFUSION_SHADERS}
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T vs_6_0 -E vs_main -Fo "${CMAKE_CURRENT_BINARY_DIR}/skin_diffusion_vs.dxil" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/skin_diffusion.hlsl"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T ps_6_0 -E ps_across -Fo "${CMAKE_CURRENT_BINARY_DIR}/skin_diffusion_across.dxil" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/skin_diffusion.hlsl"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T ps_6_0 -E ps_down -Fo "${CMAKE_CURRENT_BINARY_DIR}/skin_diffusion_down.dxil" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/skin_diffusion.hlsl"
    DEPENDS shaders/skin_diffusion.hlsl VERBATIM)
set(PRISM_OIT_SHADERS "${CMAKE_CURRENT_BINARY_DIR}/oit_resolve_vs.dxil" "${CMAKE_CURRENT_BINARY_DIR}/oit_resolve_ps.dxil" "${CMAKE_CURRENT_BINARY_DIR}/oit_resolve_far_ps.dxil")
add_custom_command(OUTPUT ${PRISM_OIT_SHADERS}
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T vs_6_0 -E vs_main -Fo "${CMAKE_CURRENT_BINARY_DIR}/oit_resolve_vs.dxil" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/oit.hlsl"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T ps_6_0 -E ps_main -Fo "${CMAKE_CURRENT_BINARY_DIR}/oit_resolve_ps.dxil" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/oit.hlsl"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T ps_6_0 -E ps_main -D OIT_FAR=1 -Fo "${CMAKE_CURRENT_BINARY_DIR}/oit_resolve_far_ps.dxil" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/oit.hlsl"
    DEPENDS shaders/oit.hlsl shaders/oit.hlsli VERBATIM)
prism_dxc("${CMAKE_CURRENT_BINARY_DIR}/oit_rate_cs.dxil" shaders/oit_rate.hlsl -T cs_6_0 -E main)
list(APPEND PRISM_OIT_SHADERS "${CMAKE_CURRENT_BINARY_DIR}/oit_rate_cs.dxil")
prism_dxc("${CMAKE_CURRENT_BINARY_DIR}/opaque_rate_cs.dxil" shaders/opaque_rate.hlsl -T cs_6_0 -E main)
list(APPEND PRISM_OIT_SHADERS "${CMAKE_CURRENT_BINARY_DIR}/opaque_rate_cs.dxil")
prism_dxc("${CMAKE_CURRENT_BINARY_DIR}/dlss_cs.dxil" shaders/dlss.hlsl -T cs_6_0 -E main DEPENDS shaders/oit.hlsli)
list(APPEND PRISM_OIT_SHADERS "${CMAKE_CURRENT_BINARY_DIR}/dlss_cs.dxil")
foreach(mode direct indirect taa_direct taa_indirect)
    set(defines -D PRISM_OIT=1)
    if(mode MATCHES "indirect")
        list(APPEND defines -D PRISM_INDIRECT=1)
    endif()
    if(mode MATCHES "taa")
        list(APPEND defines -D PRISM_TAA=1)
    endif()
    set(output "${CMAKE_CURRENT_BINARY_DIR}/oit_${mode}_ps.dxil")
    set(depth_output "${CMAKE_CURRENT_BINARY_DIR}/oit_${mode}_depth.dxil")
    prism_dxc("${output}" shaders/scene.hlsl ${defines} -T ps_6_0 -E ps_oit DEPENDS ${PRISM_SCENE_DEPENDS})
    prism_dxc("${depth_output}" shaders/scene.hlsl ${defines} -T ps_6_0 -E ps_oit_depth DEPENDS ${PRISM_SCENE_DEPENDS})
    list(APPEND PRISM_OIT_SHADERS "${output}" "${depth_output}")
endforeach()
set(PRISM_BLOOM_SHADERS "${CMAKE_CURRENT_BINARY_DIR}/bloom_vs.dxil" "${CMAKE_CURRENT_BINARY_DIR}/bloom_prefilter.dxil" "${CMAKE_CURRENT_BINARY_DIR}/bloom_down.dxil" "${CMAKE_CURRENT_BINARY_DIR}/bloom_up.dxil")
add_custom_command(OUTPUT ${PRISM_BLOOM_SHADERS}
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T vs_6_0 -E vs_main -Fo "${CMAKE_CURRENT_BINARY_DIR}/bloom_vs.dxil" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/bloom.hlsl"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T ps_6_0 -E ps_prefilter -Fo "${CMAKE_CURRENT_BINARY_DIR}/bloom_prefilter.dxil" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/bloom.hlsl"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T ps_6_0 -E ps_down -Fo "${CMAKE_CURRENT_BINARY_DIR}/bloom_down.dxil" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/bloom.hlsl"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T ps_6_0 -E ps_up -Fo "${CMAKE_CURRENT_BINARY_DIR}/bloom_up.dxil" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/bloom.hlsl"
    DEPENDS shaders/bloom.hlsl VERBATIM)
# The sun's lens flare (Renderer::draw_sun_flare), over the finished bloom.
prism_dxc("${CMAKE_CURRENT_BINARY_DIR}/bloom_flare_vs.dxil" shaders/sun_flare.hlsl -T vs_6_0 -E vs_main)
prism_dxc("${CMAKE_CURRENT_BINARY_DIR}/bloom_flare_ps.dxil" shaders/sun_flare.hlsl -T ps_6_0 -E ps_main)
list(APPEND PRISM_BLOOM_SHADERS "${CMAKE_CURRENT_BINARY_DIR}/bloom_flare_vs.dxil" "${CMAKE_CURRENT_BINARY_DIR}/bloom_flare_ps.dxil")
set(PRISM_OVERLAY_SHADERS "${CMAKE_CURRENT_BINARY_DIR}/overlay_vs.dxil" "${CMAKE_CURRENT_BINARY_DIR}/overlay_ps.dxil")
add_custom_command(OUTPUT ${PRISM_OVERLAY_SHADERS}
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T vs_6_0 -E vs_main -Fo "${CMAKE_CURRENT_BINARY_DIR}/overlay_vs.dxil" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/overlay.hlsl"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T ps_6_0 -E ps_main -Fo "${CMAKE_CURRENT_BINARY_DIR}/overlay_ps.dxil" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/overlay.hlsl"
    DEPENDS shaders/overlay.hlsl VERBATIM)
set(PRISM_AMBIENT_OCCLUSION_SHADERS "${CMAKE_CURRENT_BINARY_DIR}/ambient_occlusion_prefilter.dxil" "${CMAKE_CURRENT_BINARY_DIR}/ambient_occlusion_occlusion.dxil" "${CMAKE_CURRENT_BINARY_DIR}/ambient_occlusion_denoise.dxil" "${CMAKE_CURRENT_BINARY_DIR}/ambient_occlusion_denoise_final.dxil")
add_custom_command(OUTPUT ${PRISM_AMBIENT_OCCLUSION_SHADERS}
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -D PREFILTER=1 -T cs_6_0 -E prefilter -Fo "${CMAKE_CURRENT_BINARY_DIR}/ambient_occlusion_prefilter.dxil" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/ambient_occlusion.hlsl"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -D OCCLUSION=1 -T cs_6_0 -E occlusion -Fo "${CMAKE_CURRENT_BINARY_DIR}/ambient_occlusion_occlusion.dxil" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/ambient_occlusion.hlsl"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -D DENOISE=1 -T cs_6_0 -E denoise -Fo "${CMAKE_CURRENT_BINARY_DIR}/ambient_occlusion_denoise.dxil" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/ambient_occlusion.hlsl"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -D DENOISE=1 -D FINAL=1 -T cs_6_0 -E denoise -Fo "${CMAKE_CURRENT_BINARY_DIR}/ambient_occlusion_denoise_final.dxil" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/ambient_occlusion.hlsl"
    DEPENDS shaders/ambient_occlusion.hlsl VERBATIM)
set(PRISM_CONTACT_SHADOW_SHADER "${CMAKE_CURRENT_BINARY_DIR}/contact_shadows.dxil")
add_custom_command(OUTPUT "${PRISM_CONTACT_SHADOW_SHADER}"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T cs_6_0 -E contact -Fo "${PRISM_CONTACT_SHADOW_SHADER}" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/contact_shadows.hlsl"
    DEPENDS shaders/contact_shadows.hlsl VERBATIM)
set(PRISM_FRAME_GENERATION_SHADER "${CMAKE_CURRENT_BINARY_DIR}/frame_generation.dxil")
add_custom_command(OUTPUT "${PRISM_FRAME_GENERATION_SHADER}"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T cs_6_0 -E main -Fo "${PRISM_FRAME_GENERATION_SHADER}" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/frame_generation.hlsl"
    DEPENDS shaders/frame_generation.hlsl VERBATIM)
# Light found on screen (shaders/screen_space.hlsl): the half-size depth and colour both read, bounced light
# (trace, history, two blurs) and reflections (trace, history, blurred levels).
set(PRISM_SCREEN_SPACE_SHADERS "${CMAKE_CURRENT_BINARY_DIR}/screen_space_prepare.dxil" "${CMAKE_CURRENT_BINARY_DIR}/screen_space_bounce.dxil" "${CMAKE_CURRENT_BINARY_DIR}/screen_space_gather.dxil" "${CMAKE_CURRENT_BINARY_DIR}/screen_space_smooth.dxil" "${CMAKE_CURRENT_BINARY_DIR}/screen_space_smooth_wide.dxil" "${CMAKE_CURRENT_BINARY_DIR}/screen_space_reflect.dxil" "${CMAKE_CURRENT_BINARY_DIR}/screen_space_steady.dxil" "${CMAKE_CURRENT_BINARY_DIR}/screen_space_spread.dxil")
add_custom_command(OUTPUT ${PRISM_SCREEN_SPACE_SHADERS}
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -D PREPARE=1 -T cs_6_0 -E prepare -Fo "${CMAKE_CURRENT_BINARY_DIR}/screen_space_prepare.dxil" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/screen_space.hlsl"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -D BOUNCE=1 -T cs_6_0 -E bounce -Fo "${CMAKE_CURRENT_BINARY_DIR}/screen_space_bounce.dxil" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/screen_space.hlsl"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -D GATHER=1 -T cs_6_0 -E gather -Fo "${CMAKE_CURRENT_BINARY_DIR}/screen_space_gather.dxil" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/screen_space.hlsl"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -D SMOOTH=1 -D STRIDE=1 -T cs_6_0 -E smooth -Fo "${CMAKE_CURRENT_BINARY_DIR}/screen_space_smooth.dxil" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/screen_space.hlsl"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -D SMOOTH=1 -D STRIDE=2 -T cs_6_0 -E smooth -Fo "${CMAKE_CURRENT_BINARY_DIR}/screen_space_smooth_wide.dxil" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/screen_space.hlsl"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -D MIRROR=1 -T cs_6_0 -E mirror -Fo "${CMAKE_CURRENT_BINARY_DIR}/screen_space_reflect.dxil" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/screen_space.hlsl"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -D STEADY=1 -T cs_6_0 -E steady -Fo "${CMAKE_CURRENT_BINARY_DIR}/screen_space_steady.dxil" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/screen_space.hlsl"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -D SPREAD=1 -T cs_6_0 -E spread -Fo "${CMAKE_CURRENT_BINARY_DIR}/screen_space_spread.dxil" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/screen_space.hlsl"
    DEPENDS shaders/screen_space.hlsl VERBATIM)
set(PRISM_FOG_VOLUME_SHADER "${CMAKE_CURRENT_BINARY_DIR}/fog_volume.dxil")
set(PRISM_SKY_BODY_SHADERS "${CMAKE_CURRENT_BINARY_DIR}/sky_bodies_vs.dxil" "${CMAKE_CURRENT_BINARY_DIR}/sky_bodies_ps.dxil")
add_custom_command(OUTPUT ${PRISM_SKY_BODY_SHADERS}
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T vs_6_0 -E bodies_vs -Fo "${CMAKE_CURRENT_BINARY_DIR}/sky_bodies_vs.dxil" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/sky_bodies.hlsl"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T ps_6_0 -E bodies_ps -Fo "${CMAKE_CURRENT_BINARY_DIR}/sky_bodies_ps.dxil" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/sky_bodies.hlsl"
    DEPENDS shaders/sky_bodies.hlsl shaders/scene.hlsl ${PRISM_SCENE_DEPENDS} VERBATIM)
# Clouds (shaders/clouds.hlsl): a full-screen vertex shader, the volumetric march and its resolve, and the composite.
set(PRISM_CLOUD_SHADERS "${CMAKE_CURRENT_BINARY_DIR}/clouds_vs.dxil" "${CMAKE_CURRENT_BINARY_DIR}/clouds_march_ps.dxil" "${CMAKE_CURRENT_BINARY_DIR}/clouds_panorama_ps.dxil" "${CMAKE_CURRENT_BINARY_DIR}/clouds_mips.dxil" "${CMAKE_CURRENT_BINARY_DIR}/clouds_resolve_ps.dxil" "${CMAKE_CURRENT_BINARY_DIR}/clouds_composite_ps.dxil" "${CMAKE_CURRENT_BINARY_DIR}/clouds_eye_light_ps.dxil")
add_custom_command(OUTPUT ${PRISM_CLOUD_SHADERS}
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T vs_6_0 -E cloud_vs -Fo "${CMAKE_CURRENT_BINARY_DIR}/clouds_vs.dxil" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/clouds.hlsl"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T ps_6_0 -E cloud_march_ps -Fo "${CMAKE_CURRENT_BINARY_DIR}/clouds_march_ps.dxil" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/clouds.hlsl"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T ps_6_0 -E cloud_resolve_ps -Fo "${CMAKE_CURRENT_BINARY_DIR}/clouds_resolve_ps.dxil" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/clouds.hlsl"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T ps_6_0 -E cloud_composite_ps -Fo "${CMAKE_CURRENT_BINARY_DIR}/clouds_composite_ps.dxil" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/clouds.hlsl"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T ps_6_0 -E cloud_eye_light_ps -Fo "${CMAKE_CURRENT_BINARY_DIR}/clouds_eye_light_ps.dxil" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/clouds.hlsl"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T ps_6_0 -E cloud_panorama_ps -Fo "${CMAKE_CURRENT_BINARY_DIR}/clouds_panorama_ps.dxil" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/clouds.hlsl"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T cs_6_0 -E mips -Fo "${CMAKE_CURRENT_BINARY_DIR}/clouds_mips.dxil" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/cloud_panorama.hlsl"
    DEPENDS shaders/clouds.hlsl shaders/cloud_panorama.hlsl shaders/scene.hlsl ${PRISM_SCENE_DEPENDS} VERBATIM)
add_custom_command(OUTPUT "${PRISM_FOG_VOLUME_SHADER}"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T cs_6_0 -E build -Fo "${PRISM_FOG_VOLUME_SHADER}" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/fog_volume.hlsl"
    DEPENDS shaders/fog_volume.hlsl shaders/atmosphere.hlsli shaders/physical_sky.hlsli shaders/shadows.hlsli VERBATIM)
# The experimental physical sky's tables (shaders/physical_sky.hlsl), one compute shader per table.
set(PRISM_PHYSICAL_SKY_SHADERS)
foreach(entry transmittance multiple_scattering sky_view summary haze)
    set(output "${CMAKE_CURRENT_BINARY_DIR}/physical_sky_${entry}.dxil")
    add_custom_command(OUTPUT "${output}"
        COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T cs_6_0 -E ${entry} -Fo "${output}" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/physical_sky.hlsl"
        DEPENDS shaders/physical_sky.hlsl shaders/physical_sky.hlsli shaders/atmosphere.hlsli VERBATIM)
    list(APPEND PRISM_PHYSICAL_SKY_SHADERS "${output}")
endforeach()
# The main view's opaque pixel shaders, which leave face glow in the scene target's alpha for the bloom.
set(PRISM_GLOW_SHADERS "${CMAKE_CURRENT_BINARY_DIR}/glow_direct_ps.dxil" "${CMAKE_CURRENT_BINARY_DIR}/glow_indirect_ps.dxil")
prism_dxc("${CMAKE_CURRENT_BINARY_DIR}/glow_direct_ps.dxil" shaders/scene.hlsl -T ps_6_0 -E ps_opaque DEPENDS ${PRISM_SCENE_DEPENDS})
prism_dxc("${CMAKE_CURRENT_BINARY_DIR}/glow_indirect_ps.dxil" shaders/scene.hlsl -D PRISM_INDIRECT=1 -T ps_6_0 -E ps_opaque DEPENDS ${PRISM_SCENE_DEPENDS})
# The same, also writing the normal each face was lit with, for the screen-space reflections (without temporal antialiasing).
list(APPEND PRISM_GLOW_SHADERS "${CMAKE_CURRENT_BINARY_DIR}/normal_direct_ps.dxil" "${CMAKE_CURRENT_BINARY_DIR}/normal_indirect_ps.dxil")
prism_dxc("${CMAKE_CURRENT_BINARY_DIR}/normal_direct_ps.dxil" shaders/scene.hlsl -T ps_6_0 -E ps_opaque_normal DEPENDS ${PRISM_SCENE_DEPENDS})
prism_dxc("${CMAKE_CURRENT_BINARY_DIR}/normal_indirect_ps.dxil" shaders/scene.hlsl -D PRISM_INDIRECT=1 -T ps_6_0 -E ps_opaque_normal DEPENDS ${PRISM_SCENE_DEPENDS})
set(PRISM_PROBE_VS "${CMAKE_CURRENT_BINARY_DIR}/probe_sky_vs.dxil")
set(PRISM_PROBE_PS "${CMAKE_CURRENT_BINARY_DIR}/probe_sky_ps.dxil")
set(PRISM_PROBE_CS "${CMAKE_CURRENT_BINARY_DIR}/probe_filter.dxil")
set(PRISM_LIGHTING_LUT "${CMAKE_CURRENT_BINARY_DIR}/lighting_lut.dxil")
set(PRISM_LIGHT_GRID "${CMAKE_CURRENT_BINARY_DIR}/light_grid.dxil")
add_custom_command(OUTPUT "${PRISM_LIGHT_GRID}"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T cs_6_0 -E main -Fo "${PRISM_LIGHT_GRID}" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/light_grid.hlsl"
    DEPENDS shaders/light_grid.hlsl VERBATIM)
add_custom_command(OUTPUT "${PRISM_LIGHTING_LUT}"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T cs_6_0 -E main -Fo "${PRISM_LIGHTING_LUT}" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/lighting_lut.hlsl"
    DEPENDS shaders/lighting_lut.hlsl VERBATIM)
add_custom_command(OUTPUT "${PRISM_PROBE_VS}" "${PRISM_PROBE_PS}" "${PRISM_PROBE_CS}"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T vs_6_0 -E vs_sky -Fo "${PRISM_PROBE_VS}" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/probe_filter.hlsl"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T ps_6_0 -E ps_sky -Fo "${PRISM_PROBE_PS}" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/probe_filter.hlsl"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T cs_6_0 -E cs_filter -Fo "${PRISM_PROBE_CS}" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/probe_filter.hlsl"
    DEPENDS shaders/probe_filter.hlsl shaders/atmosphere.hlsli shaders/physical_sky.hlsli VERBATIM)
add_custom_command(OUTPUT "${PRISM_TONE_VS}" "${PRISM_TONE_PS}"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T vs_6_0 -E vs_main -Fo "${PRISM_TONE_VS}" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/tonemap.hlsl"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T ps_6_0 -E ps_main -Fo "${PRISM_TONE_PS}" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/tonemap.hlsl"
    DEPENDS shaders/tonemap.hlsl third_party/aces-hill/ACES.hlsl VERBATIM)
add_custom_command(OUTPUT "${PRISM_UI_VS}" "${PRISM_UI_PS}" "${PRISM_UI_WORLD_PS}"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T vs_6_0 -E vs_main -Fo "${PRISM_UI_VS}" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/ui.hlsl"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T ps_6_0 -E ps_main -Fo "${PRISM_UI_PS}" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/ui.hlsl"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T ps_6_0 -E ps_world -Fo "${PRISM_UI_WORLD_PS}" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/ui.hlsl"
    DEPENDS shaders/ui.hlsl shaders/oit.hlsli VERBATIM)
add_custom_command(OUTPUT "${PRISM_GLASS_DOWN}" "${PRISM_GLASS_H}" "${PRISM_GLASS_V}" "${PRISM_GLASS_VS}" "${PRISM_GLASS_PS}"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T cs_6_0 -E cs_downsample -Fo "${PRISM_GLASS_DOWN}" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/glass.hlsl"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T cs_6_0 -E cs_horizontal -Fo "${PRISM_GLASS_H}" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/glass.hlsl"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T cs_6_0 -E cs_vertical -Fo "${PRISM_GLASS_V}" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/glass.hlsl"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T vs_6_0 -E vs_glass -Fo "${PRISM_GLASS_VS}" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/glass.hlsl"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T ps_6_0 -E ps_glass -Fo "${PRISM_GLASS_PS}" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/glass.hlsl"
    DEPENDS shaders/glass.hlsl VERBATIM)
set(PRISM_VISIBILITY_SHADERS)
set(PRISM_SKIN_PALETTE "${CMAKE_CURRENT_BINARY_DIR}/skin_palette.dxil")
add_custom_command(OUTPUT "${PRISM_SKIN_PALETTE}"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T cs_6_0 -E main -Fo "${PRISM_SKIN_PALETTE}" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/skin_palette.hlsl"
    DEPENDS shaders/skin_palette.hlsl VERBATIM)
list(APPEND PRISM_VISIBILITY_SHADERS "${PRISM_SKIN_PALETTE}")
foreach(entry select sort_global sort_local compact prefix emit)
    set(output "${CMAKE_CURRENT_BINARY_DIR}/visibility_${entry}.dxil")
    add_custom_command(OUTPUT "${output}"
        COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T cs_6_0 -E ${entry} -Fo "${output}" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/visibility.hlsl"
        DEPENDS shaders/visibility.hlsl shaders/indirect_abi.hlsli VERBATIM)
    list(APPEND PRISM_VISIBILITY_SHADERS "${output}")
endforeach()
add_custom_target(prism_shader DEPENDS "${PRISM_EXPOSURE_METER}" "${PRISM_EXPOSURE_ADAPT}" ${PRISM_VISIBILITY_SHADERS} "${PRISM_PROBE_VS}" "${PRISM_PROBE_PS}" "${PRISM_PROBE_CS}" "${PRISM_VS}" "${PRISM_PS}" "${PRISM_IMPOSTOR_PS}" "${PRISM_PICTURE_PS}" "${PRISM_PICTURE_BLEND_PS}" "${PRISM_INDIRECT_VS}" "${PRISM_INDIRECT_PS}" "${PRISM_INDIRECT_CULL}" "${PRISM_TONE_VS}" "${PRISM_TONE_PS}" "${PRISM_UI_VS}" "${PRISM_UI_PS}" "${PRISM_UI_WORLD_PS}"
    ${PRISM_TAA_SHADERS} ${PRISM_OIT_SHADERS} ${PRISM_BLOOM_SHADERS} ${PRISM_OVERLAY_SHADERS} ${PRISM_AMBIENT_OCCLUSION_SHADERS} ${PRISM_CONTACT_SHADOW_SHADER} "${PRISM_FRAME_GENERATION_SHADER}" ${PRISM_SCREEN_SPACE_SHADERS} ${PRISM_FOG_VOLUME_SHADER} ${PRISM_PHYSICAL_SKY_SHADERS} ${PRISM_SKY_BODY_SHADERS} ${PRISM_GLOW_SHADERS} ${PRISM_CLOUD_SHADERS}
    ${PRISM_SKIN_SHADERS} ${PRISM_SKIN_DIFFUSION_SHADERS}
    "${PRISM_GLASS_DOWN}" "${PRISM_GLASS_H}" "${PRISM_GLASS_V}" "${PRISM_GLASS_VS}" "${PRISM_GLASS_PS}"
    "${PRISM_LIGHTING_LUT}" "${PRISM_LIGHT_GRID}")

add_library(prism_replay STATIC src/replay.cpp)
target_include_directories(prism_replay PUBLIC src)

set(PRISM_SHADOW_OUTPUTS)
foreach(variant IN ITEMS DIRECT_OPAQUE DIRECT_MASK INDIRECT_OPAQUE INDIRECT_MASK)
    set(defines -D PRISM_SHADOW=1)
    if(variant MATCHES "INDIRECT")
        list(APPEND defines -D PRISM_INDIRECT=1)
    endif()
    if(variant MATCHES "OPAQUE")
        list(APPEND defines -D PRISM_SHADOW_OPAQUE=1)
    endif()
    set(PRISM_SHADOW_${variant}_VS "${CMAKE_CURRENT_BINARY_DIR}/shadow_${variant}_vs.dxil")
    add_custom_command(OUTPUT "${PRISM_SHADOW_${variant}_VS}"
        COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" ${defines} -T vs_6_0 -E vs_main -Fo "${PRISM_SHADOW_${variant}_VS}" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/scene.hlsl"
        DEPENDS shaders/scene.hlsl shaders/atmosphere.hlsli shaders/physical_sky.hlsli shaders/shadows.hlsli shaders/terrain_pbr.hlsli shaders/reflection_probes.hlsli shaders/indirect_abi.hlsli shaders/avatar_skinning.hlsli VERBATIM)
    list(APPEND PRISM_SHADOW_OUTPUTS "${PRISM_SHADOW_${variant}_VS}")
    if(variant MATCHES "MASK")
        set(PRISM_SHADOW_${variant}_PS "${CMAKE_CURRENT_BINARY_DIR}/shadow_${variant}_ps.dxil")
        add_custom_command(OUTPUT "${PRISM_SHADOW_${variant}_PS}"
            COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" ${defines} -T ps_6_0 -E ps_shadow -Fo "${PRISM_SHADOW_${variant}_PS}" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/scene.hlsl"
            DEPENDS shaders/scene.hlsl shaders/atmosphere.hlsli shaders/physical_sky.hlsli shaders/shadows.hlsli shaders/terrain_pbr.hlsli shaders/reflection_probes.hlsli shaders/indirect_abi.hlsli shaders/avatar_skinning.hlsli VERBATIM)
        list(APPEND PRISM_SHADOW_OUTPUTS "${PRISM_SHADOW_${variant}_PS}")
    endif()
    # Hair depth tiles' second pass (src/hair_depth.h): the same casters, adding how opaque they are.
    set(PRISM_HAIR_DENSITY_${variant}_PS "${CMAKE_CURRENT_BINARY_DIR}/hair_density_${variant}_ps.dxil")
    add_custom_command(OUTPUT "${PRISM_HAIR_DENSITY_${variant}_PS}"
        COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" ${defines} -D PRISM_HAIR_DENSITY=1 -T ps_6_0 -E ps_hair_density -Fo "${PRISM_HAIR_DENSITY_${variant}_PS}" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/scene.hlsl"
        DEPENDS shaders/scene.hlsl shaders/atmosphere.hlsli shaders/physical_sky.hlsli shaders/shadows.hlsli shaders/terrain_pbr.hlsli shaders/reflection_probes.hlsli shaders/indirect_abi.hlsli shaders/avatar_skinning.hlsli VERBATIM)
    list(APPEND PRISM_SHADOW_OUTPUTS "${PRISM_HAIR_DENSITY_${variant}_PS}")
endforeach()
add_custom_target(prism_shadow_shaders DEPENDS ${PRISM_SHADOW_OUTPUTS})

add_library(prism_memory STATIC src/memory_budget.cpp)
target_include_directories(prism_memory PUBLIC src)
target_link_libraries(openjp2 PRIVATE $<BUILD_INTERFACE:prism_memory>)
add_library(prism_streaming STATIC src/asset_pipeline.cpp src/asset_disk_cache.cpp)
target_include_directories(prism_streaming PUBLIC src)
target_link_libraries(prism_streaming PUBLIC prism_memory PRIVATE prism_session_xml bcrypt shell32 ole32)

add_library(prism_material STATIC src/material.cpp src/surface_material.cpp src/material_gltf.cpp src/llsd_binary.cpp src/llsd_notation.cpp src/llsd_format.cpp src/material_override.cpp)
target_include_directories(prism_material PUBLIC src)
target_link_libraries(prism_material PRIVATE nlohmann_json::nlohmann_json)
add_library(prism_material_assets STATIC src/material_assets.cpp)
target_include_directories(prism_material_assets PUBLIC src)
target_link_libraries(prism_material_assets PRIVATE prism_material prism_session_xml prism_streaming)

add_library(prism_asset_bundle STATIC src/asset_bundle.cpp)
target_include_directories(prism_asset_bundle PUBLIC src)
target_link_libraries(prism_asset_bundle PRIVATE bcrypt prism_avatar prism_mesh_decode)

add_library(prism_mesh_decode STATIC src/mesh_decode.cpp src/mesh_assets.cpp src/mesh_capture.cpp)
target_include_directories(prism_mesh_decode PUBLIC src)
target_link_libraries(prism_mesh_decode PRIVATE zlibstatic prism_session_xml prism_streaming)

add_library(prism_texture_decode STATIC src/texture_decode.cpp src/texture_bc7.cpp src/texture_bc1.cpp src/texture_assets.cpp src/texture_upload.cpp)
target_include_directories(prism_texture_decode PUBLIC src)
target_include_directories(prism_texture_decode PRIVATE "${openjpeg_SOURCE_DIR}/src/lib/openjp2" "${openjpeg_BINARY_DIR}/src/lib/openjp2")
target_link_libraries(prism_texture_decode PRIVATE openjp2 prism_session_xml prism_streaming)

add_library(prism_world_geometry STATIC src/geometry_workers.cpp src/prim_geometry.cpp src/flexible.cpp src/sculpt_geometry.cpp src/terrain_geometry.cpp src/world_worker.cpp src/world_replay.cpp src/avatar_snapshot.cpp)
target_sources(prism_world_geometry PRIVATE src/avatar_frame.cpp src/avatar_previews.cpp src/avatar_motion.cpp src/character_controller.cpp src/avatar_outfit_depth.cpp src/skin_thickness.cpp)
target_include_directories(prism_world_geometry PUBLIC src)
target_link_libraries(prism_world_geometry PRIVATE prism_session_xml prism_mesh_decode prism_asset_bundle meshoptimizer)

add_library(prism_session_xml STATIC src/string_utils.cpp src/session_xml.cpp src/session_packet.cpp src/session_http.cpp src/baked_texture.cpp src/inventory_keywords.cpp src/session_messages.cpp src/session_profile.cpp src/session_directory.cpp src/session_teleport.cpp src/session_login.cpp src/session_circuit.cpp src/session_capabilities.cpp src/session_terrain.cpp src/session.cpp src/world_protocol.cpp src/texture_entry.cpp src/world.cpp src/hover_text.cpp src/avatar_protocol.cpp src/appearance_bootstrap.cpp src/inventory.cpp src/inventory_edits.cpp src/ao_inventory.cpp src/ao_notecard.cpp src/animation_overrider.cpp)
target_sources(prism_session_xml PRIVATE src/session_touch.cpp)
# A prim's inventory and scripts (the Build window's Contents tab and the script editor).
target_sources(prism_session_xml PRIVATE src/task_inventory.cpp src/block_list.cpp)
target_sources(prism_session_xml PRIVATE src/avatar_names.cpp src/group_chat.cpp)
target_sources(prism_session_xml PRIVATE src/outfit_sync.cpp)
# Saving the worn shape or physics: the wearable asset's text form and the save itself.
target_sources(prism_session_xml PRIVATE src/wearable_asset.cpp src/wearable_save.cpp)
target_sources(prism_session_xml PRIVATE src/environment.cpp src/session_environment.cpp)
target_sources(prism_session_xml PRIVATE src/particle_system.cpp)
# RLV and RLVa (doc/rlv.md): the engine, its script runner, and the rules that need nothing of the viewer.
target_sources(prism_session_xml PRIVATE src/rlv.cpp src/rlv_script.cpp src/rlv_chat.cpp src/rlv_shared.cpp)
target_include_directories(prism_session_xml PUBLIC src)
target_link_libraries(prism_session_xml PRIVATE prism_replay prism_material nlohmann_json::nlohmann_json xmllite ole32 winhttp ws2_32 bcrypt iphlpapi shell32)

add_library(prism_legacy_material STATIC src/legacy_material.cpp src/legacy_assets.cpp)
target_include_directories(prism_legacy_material PUBLIC src)
target_link_libraries(prism_legacy_material PRIVATE prism_material prism_session_xml prism_streaming zlibstatic)
target_link_libraries(prism_asset_bundle PRIVATE prism_legacy_material)

add_library(prism_login_storage STATIC src/login_storage.cpp)
target_include_directories(prism_login_storage PUBLIC src)
target_link_libraries(prism_login_storage PRIVATE advapi32)

add_library(prism_asset_streamer STATIC src/asset_streamer.cpp src/scene_streaming.cpp)
target_include_directories(prism_asset_streamer PUBLIC src)
target_link_libraries(prism_asset_streamer PUBLIC prism_mesh_decode prism_texture_decode prism_material_assets prism_animation_assets prism_legacy_material prism_asset_bundle prism_streaming)
target_link_libraries(prism_world_geometry PUBLIC prism_asset_streamer)
target_sources(prism_world_geometry PRIVATE src/avatar_assets.cpp)

add_executable(prism src/performance_capture.cpp src/test_scenes.cpp src/ui_test_scenes.cpp src/script_camera.cpp src/agent_control.cpp src/local_websocket.cpp src/script_link.cpp src/script_definitions.cpp src/agent_settings.cpp src/graphics_presets.cpp src/main.cpp src/sky_lighting.cpp src/sky_textures.cpp src/layer_composites.cpp src/camera.cpp src/gpu_uploads.cpp src/gpu_visibility.cpp src/renderer.cpp src/renderer_impostors.cpp src/renderer_pictures.cpp src/reflection_probes.cpp src/scene_lighting.cpp src/image.cpp src/ui.cpp src/keymap.cpp src/ui_keybindings.cpp src/ui_profile.cpp src/ui_landmark_info.cpp src/ui_texture_viewer.cpp src/ui_hover_height.cpp src/ui_camera_controls.cpp src/ui_shape_editor.cpp src/ui_physics_editor.cpp src/ui_script_dialog.cpp src/ui_color_picker.cpp src/color_model.cpp src/ui_build.cpp src/ui_build_general.cpp src/ui_build_object.cpp src/ui_build_land.cpp src/land_tool.cpp src/build_editor.cpp src/build_general.cpp src/build_object.cpp src/build_shape.cpp src/texture_picker.cpp src/local_textures.cpp src/ui_texture_picker.cpp src/matball.cpp src/manipulator.cpp src/ui_ao.cpp src/ui_poses.cpp src/ui_pose_studio.cpp src/pose_studio.cpp src/posebox_link.cpp src/ui_photo.cpp src/picture_file.cpp src/ui_login.cpp src/login_cards.cpp src/grid_status.cpp src/web_get.cpp src/release_check.cpp src/ui_agent.cpp src/ui_elements.cpp src/ui_renderer.cpp src/frame_stats.cpp src/world_scene.cpp src/world_terrain.cpp src/camera_cursors.rc src/application.rc src/prism.manifest
    third_party/rmlui/RmlUi_Platform_Win32.cpp)
# prism.map beside prism.exe names every function by address: what tools/sample_threads.py and
# tools/crash_report.py read offsets with. prism.pdb beside it is the full debug information, for opening a crash's
# minidump in Visual Studio; it is kept with the build's map when staged (stage.bat), never shipped. The optimized
# code is unchanged. A compiler PDB (/Zi), not debug information in the objects (/Z7): with /Z7 incremental link-time
# code generation failed on the next build of a changed object (LNK1103, "debugging information corrupt").
target_link_options(prism PRIVATE /MAP /DEBUG /OPT:REF /OPT:ICF)
# A windowed program: no console opens beside it. main() stays the entry point; what it prints goes to the pipe or file
# it was started with, else to prism.log in the logs folder (open_output_log in src/main.cpp).
set_target_properties(prism PROPERTIES WIN32_EXECUTABLE ON)
target_link_options(prism PRIVATE /ENTRY:mainCRTStartup)
set_property(TARGET prism PROPERTY MSVC_DEBUG_INFORMATION_FORMAT ProgramDatabase)
add_library(prism_user_prefs STATIC src/user_prefs.cpp)
target_include_directories(prism_user_prefs PUBLIC src)
target_link_libraries(prism_user_prefs PUBLIC nlohmann_json::nlohmann_json PRIVATE shell32 ole32)
target_link_libraries(prism_session_xml PRIVATE prism_user_prefs)
target_link_libraries(prism PRIVATE prism_user_prefs)
target_sources(prism PRIVATE src/ui_look_targets.cpp src/spell_check.cpp)
target_sources(prism PRIVATE src/lsl_syntax.cpp src/ui_code_editor.cpp src/ui_script_editor.cpp src/ui_wearable_editor.cpp src/ui_object_contents.cpp src/ui_teleport_history.cpp src/ui_money_history.cpp src/ui_search.cpp src/ui_area_search.cpp src/ui_parcel_info.cpp src/teleport_history.cpp src/ui_world_map.cpp src/world_map_tiles.cpp src/link_previews.cpp src/ui_link_previews.cpp src/ui_friend_toasts.cpp src/ui_delivery_toasts.cpp src/ui_friends.cpp src/ui_groups.cpp src/ui_dm_history.cpp src/inventory_manager.cpp src/ui_profile_edit.cpp src/ui_texture_upload.cpp src/ui_animation_upload.cpp src/ui_give_pay.cpp src/ui_compare_items.cpp src/ui_item_properties.cpp src/ui_inventory_keywords.cpp src/ui_inventory_filter.cpp src/ui_worn_attachments.cpp src/ui_chat_selection.cpp src/ui_chat_colors.cpp src/ui_region_restart.cpp src/notecard_text.cpp src/ui_notecard_editor.cpp src/ui_build_contents.cpp src/build_contents.cpp src/build_contents_controller.cpp src/build_ghost.cpp)
# Script particles: the simulation (CPU only) and its placing, images and drawing.
add_library(prism_particles STATIC src/particle_simulation.cpp)
target_include_directories(prism_particles PUBLIC src)
target_link_libraries(prism PRIVATE prism_particles)
target_sources(prism PRIVATE src/particle_scene.cpp src/particle_textures.cpp src/renderer_particles.cpp)
target_sources(prism PRIVATE src/cloud_field.cpp src/renderer_clouds.cpp)
set(PRISM_PARTICLE_SHADERS "${CMAKE_CURRENT_BINARY_DIR}/particles_vs.dxil" "${CMAKE_CURRENT_BINARY_DIR}/particles_ps.dxil" "${CMAKE_CURRENT_BINARY_DIR}/particles_depth_ps.dxil")
add_custom_command(OUTPUT ${PRISM_PARTICLE_SHADERS}
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T vs_6_0 -E particles_vs -Fo "${CMAKE_CURRENT_BINARY_DIR}/particles_vs.dxil" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/particles.hlsl"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T ps_6_0 -E particles_ps -Fo "${CMAKE_CURRENT_BINARY_DIR}/particles_ps.dxil" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/particles.hlsl"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T ps_6_0 -E particles_depth_ps -Fo "${CMAKE_CURRENT_BINARY_DIR}/particles_depth_ps.dxil" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/particles.hlsl"
    DEPENDS shaders/particles.hlsl shaders/scene.hlsl ${PRISM_SCENE_DEPENDS} VERBATIM)
add_custom_target(prism_particle_shaders DEPENDS ${PRISM_PARTICLE_SHADERS})
add_dependencies(prism prism_particle_shaders)
add_dependencies(prism prism_shader prism_shadow_shaders)
target_sources(prism PRIVATE src/shadows.cpp src/projector_shadows.cpp src/hair_depth.cpp src/renderer_benchmark.cpp)
foreach(variant IN ITEMS DIRECT_OPAQUE DIRECT_MASK INDIRECT_OPAQUE INDIRECT_MASK)
    target_compile_definitions(prism PRIVATE "PRISM_SHADOW_${variant}_VS_PATH=PRISM_RUNTIME_PATH(\"${PRISM_SHADOW_${variant}_VS}\")")
    if(variant MATCHES "MASK")
        target_compile_definitions(prism PRIVATE "PRISM_SHADOW_${variant}_PS_PATH=PRISM_RUNTIME_PATH(\"${PRISM_SHADOW_${variant}_PS}\")")
    endif()
    target_compile_definitions(prism PRIVATE "PRISM_HAIR_DENSITY_${variant}_PS_PATH=PRISM_RUNTIME_PATH(\"${PRISM_HAIR_DENSITY_${variant}_PS}\")")
endforeach()
add_custom_target(prism_camera_shader DEPENDS "${PRISM_CAMERA_PICK}")
add_dependencies(prism prism_camera_shader)
set(PRISM_SELECTION_PS "${CMAKE_CURRENT_BINARY_DIR}/selection_ps.dxil")
set(PRISM_WORLD_POINTER_PS "${CMAKE_CURRENT_BINARY_DIR}/world_pointer_ps.dxil")
set(PRISM_SELECTION_SHAPE_PS "${CMAKE_CURRENT_BINARY_DIR}/selection_shape_ps.dxil")
set(PRISM_OUTLINE_VS "${CMAKE_CURRENT_BINARY_DIR}/selection_outline_vs.dxil")
set(PRISM_OUTLINE_PS "${CMAKE_CURRENT_BINARY_DIR}/selection_outline_ps.dxil")
add_custom_command(OUTPUT "${PRISM_SELECTION_PS}" "${PRISM_OUTLINE_VS}" "${PRISM_OUTLINE_PS}" "${PRISM_WORLD_POINTER_PS}" "${PRISM_SELECTION_SHAPE_PS}"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T ps_6_0 -E ps_selection_shape -Fo "${PRISM_SELECTION_SHAPE_PS}" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/selection.hlsl"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T ps_6_0 -E ps_selection -Fo "${PRISM_SELECTION_PS}" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/selection.hlsl"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T ps_6_0 -E ps_world_pointer -Fo "${PRISM_WORLD_POINTER_PS}" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/selection.hlsl"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T vs_6_0 -E vs_main -Fo "${PRISM_OUTLINE_VS}" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/selection_outline.hlsl"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T ps_6_0 -E ps_main -Fo "${PRISM_OUTLINE_PS}" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/selection_outline.hlsl"
    DEPENDS shaders/selection.hlsl shaders/selection_outline.hlsl shaders/scene.hlsl shaders/atmosphere.hlsli shaders/physical_sky.hlsli shaders/shadows.hlsli shaders/reflection_probes.hlsli shaders/cloud_panorama.hlsli shaders/terrain_pbr.hlsli shaders/indirect_abi.hlsli shaders/avatar_skinning.hlsli VERBATIM)
add_custom_target(prism_selection_shaders DEPENDS "${PRISM_SELECTION_PS}" "${PRISM_OUTLINE_VS}" "${PRISM_OUTLINE_PS}" "${PRISM_WORLD_POINTER_PS}" "${PRISM_SELECTION_SHAPE_PS}")
add_dependencies(prism prism_selection_shaders)
target_compile_definitions(prism PRIVATE "PRISM_SELECTION_PS_PATH=PRISM_RUNTIME_PATH(\"${PRISM_SELECTION_PS}\")" "PRISM_OUTLINE_VS_PATH=PRISM_RUNTIME_PATH(\"${PRISM_OUTLINE_VS}\")" "PRISM_OUTLINE_PS_PATH=PRISM_RUNTIME_PATH(\"${PRISM_OUTLINE_PS}\")")
set(PRISM_HUD_PS "${CMAKE_CURRENT_BINARY_DIR}/avatar_hud_ps.dxil")
set(PRISM_HUD_INDIRECT_PS "${CMAKE_CURRENT_BINARY_DIR}/avatar_hud_indirect_ps.dxil")
set(PRISM_HUD_PICK "${CMAKE_CURRENT_BINARY_DIR}/avatar_hud_pick.dxil")
add_custom_command(OUTPUT "${PRISM_HUD_PS}" "${PRISM_HUD_INDIRECT_PS}" "${PRISM_HUD_PICK}"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T ps_6_0 -E ps_hud -Fo "${PRISM_HUD_PS}" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/avatar_hud.hlsl"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -D PRISM_INDIRECT=1 -T ps_6_0 -E ps_hud -Fo "${PRISM_HUD_INDIRECT_PS}" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/avatar_hud.hlsl"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T cs_6_0 -E main -Fo "${PRISM_HUD_PICK}" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/avatar_hud_pick.hlsl"
    DEPENDS shaders/avatar_hud.hlsl shaders/avatar_hud_pick.hlsl shaders/scene.hlsl shaders/atmosphere.hlsli shaders/physical_sky.hlsli shaders/shadows.hlsli shaders/reflection_probes.hlsli shaders/cloud_panorama.hlsli shaders/terrain_pbr.hlsli shaders/indirect_abi.hlsli shaders/avatar_skinning.hlsli VERBATIM)
add_custom_target(prism_hud_shaders DEPENDS "${PRISM_HUD_PS}" "${PRISM_HUD_INDIRECT_PS}" "${PRISM_HUD_PICK}")
add_dependencies(prism prism_hud_shaders)
target_sources(prism PRIVATE src/renderer_hud.cpp src/world_hud.cpp src/world_edit.cpp)
target_sources(prism PRIVATE src/hud_controller.cpp)
target_sources(prism PRIVATE src/ui_object_commerce.cpp)
target_sources(prism PRIVATE src/translate.cpp src/ui_translate.cpp src/radar.cpp src/ui_radar.cpp src/ui_minimap.cpp src/ui_window_tray.cpp src/ui_now_playing.cpp src/ui_people_list.cpp src/ui_group_chat.cpp)
target_sources(prism PRIVATE src/resource_monitor.cpp src/ui_resource_monitor.cpp src/feature_costs.cpp src/ui_feature_costs.cpp)
# RLV's hold on the viewer (doc/rlv.md): what each part does is in its header.
target_sources(prism PRIVATE src/rlv_parts.cpp src/rlv_wardrobe.cpp src/rlv_world.cpp src/rlv_names.cpp src/rlv_view.cpp src/rlv_vision.cpp src/renderer_rlv.cpp src/ui_rlv.cpp src/ui_rlv_chat.cpp src/ui_rlv_names.cpp src/ui_rlv_view.cpp)
# The Environment window and editor (doc/environment-ui.md).
target_sources(prism PRIVATE src/environment_fields.cpp src/environment_control.cpp src/ui_environment.cpp src/ui_environment_editor.cpp src/ui_day_timeline.cpp src/ui_environment_glue.cpp)
# AMD FSR frame generation (src/frame_generation.cpp): AMD's API headers, and its signed loader and frame generation
# libraries, loaded at run time from beside prism.exe (third_party/fidelityfx/docs/license.md).
target_sources(prism PRIVATE src/frame_generation.cpp)
target_include_directories(prism PRIVATE third_party/fidelityfx)
add_custom_command(TARGET prism POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/third_party/fidelityfx/bin/amd_fidelityfx_loader_dx12.dll"
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party/fidelityfx/bin/amd_fidelityfx_framegeneration_dx12.dll" $<TARGET_FILE_DIR:prism>)
# NVIDIA DLSS super resolution (src/dlss.cpp, doc/dlss.md): NGX's headers and loader library from NVIDIA's DLSS SDK
# v310.9.16, and its signed runtime, which NGX loads from beside prism.exe (third_party/dlss/LICENSE.txt).
target_sources(prism PRIVATE src/dlss.cpp)
target_include_directories(prism PRIVATE third_party/dlss)
target_link_libraries(prism PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/third_party/dlss/lib/nvsdk_ngx_d.lib")
add_custom_command(TARGET prism POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/third_party/dlss/bin/nvngx_dlss.dll" $<TARGET_FILE_DIR:prism>)
# NVIDIA DLSS frame generation and Reflex through Streamline 2.14.16 (src/streamline.cpp): headers only; its signed
# libraries are loaded at run time from beside prism.exe, after their signature is checked (third_party/streamline/license.txt).
target_sources(prism PRIVATE src/streamline.cpp)
target_include_directories(prism PRIVATE third_party/streamline/include)
target_link_libraries(prism PRIVATE wintrust crypt32)
set(PRISM_STREAMLINE_FILES sl.interposer.dll sl.common.dll sl.dlss_g.dll sl.reflex.dll sl.pcl.dll nvngx_dlssg.dll)
list(TRANSFORM PRISM_STREAMLINE_FILES PREPEND "${CMAKE_CURRENT_SOURCE_DIR}/third_party/streamline/bin/")
add_custom_command(TARGET prism POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${PRISM_STREAMLINE_FILES} $<TARGET_FILE_DIR:prism>)
target_link_libraries(prism PRIVATE zlibstatic)
target_compile_definitions(prism PRIVATE "PRISM_HUD_PS_PATH=PRISM_RUNTIME_PATH(\"${PRISM_HUD_PS}\")" "PRISM_HUD_PICK_PATH=PRISM_RUNTIME_PATH(\"${PRISM_HUD_PICK}\")")
set_source_files_properties(src/renderer.cpp src/main.cpp PROPERTIES COMPILE_DEFINITIONS "PRISM_HUD_INDIRECT_PS_PATH=PRISM_RUNTIME_PATH(\"${PRISM_HUD_INDIRECT_PS}\")")
set_property(SOURCE src/renderer.cpp APPEND PROPERTY COMPILE_DEFINITIONS "PRISM_WORLD_POINTER_PS_PATH=PRISM_RUNTIME_PATH(\"${PRISM_WORLD_POINTER_PS}\")")
set_property(SOURCE src/renderer.cpp APPEND PROPERTY COMPILE_DEFINITIONS "PRISM_SELECTION_SHAPE_PS_PATH=PRISM_RUNTIME_PATH(\"${PRISM_SELECTION_SHAPE_PS}\")")
set_property(SOURCE src/renderer.cpp APPEND PROPERTY COMPILE_DEFINITIONS "PRISM_IMPOSTOR_PS_PATH=PRISM_RUNTIME_PATH(\"${PRISM_IMPOSTOR_PS}\")" "PRISM_PICTURE_PS_PATH=PRISM_RUNTIME_PATH(\"${PRISM_PICTURE_PS}\")" "PRISM_PICTURE_BLEND_PS_PATH=PRISM_RUNTIME_PATH(\"${PRISM_PICTURE_BLEND_PS}\")")
target_sources(prism PRIVATE src/occlusion.cpp)
target_sources(prism PRIVATE src/gpu_skin_palette.cpp)
target_compile_definitions(prism PRIVATE "PRISM_SKIN_PALETTE_PATH=PRISM_RUNTIME_PATH(\"${PRISM_SKIN_PALETTE}\")")
target_include_directories(prism PRIVATE third_party/rmlui)
target_compile_options(prism PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
target_link_libraries(prism PRIVATE prism_replay prism_session_xml prism_world_geometry prism_texture_decode prism_material_assets prism_material prism_asset_bundle prism_login_storage nvrhi nvrhi_d3d12 RmlUi::Core dxgi d3d12 imm32 ole32 windowscodecs dwmapi)
target_link_libraries(prism PRIVATE prism_asset_streamer nlohmann_json::nlohmann_json bcrypt shell32)
target_sources(prism PRIVATE src/audio.cpp src/parcel_music.cpp src/world_sounds.cpp src/gestures.cpp)
target_link_libraries(prism PRIVATE OpenAL::OpenAL CURL::libcurl libmpg123 winmm ws2_32 stb_vorbis)
target_compile_definitions(prism PRIVATE "PRISM_UI_CLICK=PRISM_RUNTIME_PATH(\"${CMAKE_CURRENT_SOURCE_DIR}/data/ui-sounds/soft-click.wav\")")
target_compile_definitions(prism PRIVATE "PRISM_DEFAULT_DAY=PRISM_RUNTIME_PATH(\"${CMAKE_CURRENT_SOURCE_DIR}/data/environment/default-day.llsd\")")
# Test scenes (src/test_scenes.h): tools/test_scenes.py writes them; packaged with data/.
target_compile_definitions(prism PRIVATE "PRISM_TEST_SCENES=PRISM_RUNTIME_PATH(\"${CMAKE_CURRENT_SOURCE_DIR}/data/scenes\")")
target_compile_definitions(prism PRIVATE "PRISM_TYPING_SOUND=PRISM_RUNTIME_PATH(\"${CMAKE_CURRENT_SOURCE_DIR}/data/sounds/typing-mono.wav\")")
target_compile_definitions(prism PRIVATE "PRISM_FLYING_SOUND=PRISM_RUNTIME_PATH(\"${CMAKE_CURRENT_SOURCE_DIR}/data/sounds/flying-wind.wav\")")
add_custom_command(TARGET prism POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:OpenAL> $<TARGET_FILE:libmpg123> $<TARGET_FILE_DIR:prism>)
# Voice (doc/voice.md): Linden's prebuilt libwebrtc, the one the Second Life viewer ships, downloaded once and
# never compiled here. It is a clang release build against the static C runtime, so only prism_voice.dll links
# it, built the same way (/MT, no debug runtime, no link-time code generation), behind the C interface in
# src/voice/prism_voice.h.
FetchContent_Declare(webrtc
    URL https://github.com/secondlife/3p-webrtc-build/releases/download/m144.7559.06.22/webrtc-m144.7559.06.22.38629291819-windows64-38629291819.tar.zst
    URL_HASH SHA256=19699cd199cd69cf2dcad33fabce3eaf5dd53d43ad21386268020a545f9b5a19
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(webrtc)
add_library(prism_voice SHARED src/voice/prism_voice.cpp)
target_include_directories(prism_voice PRIVATE "${webrtc_SOURCE_DIR}/include/webrtc" "${webrtc_SOURCE_DIR}/include/webrtc/third_party/abseil-cpp")
target_include_directories(prism_voice INTERFACE src/voice)
target_compile_definitions(prism_voice PRIVATE WEBRTC_WIN NOMINMAX WIN32_LEAN_AND_MEAN _ITERATOR_DEBUG_LEVEL=0)
target_compile_options(prism_voice PRIVATE /Zc:wchar_t /utf-8 /w44996)
set_target_properties(prism_voice PROPERTIES MSVC_RUNTIME_LIBRARY MultiThreaded INTERPROCEDURAL_OPTIMIZATION OFF)
target_link_libraries(prism_voice PRIVATE "${webrtc_SOURCE_DIR}/lib/release/webrtc.lib"
    secur32 winmm dmoguids wmcodecdspuuid msdmo strmiids iphlpapi crypt32 ws2_32 ole32)
# Delay-loaded: voice starts on its own thread (src/voice.cpp), so loading the DLL never holds up the viewer.
target_link_libraries(prism PRIVATE prism_voice delayimp)
target_link_options(prism PRIVATE /DELAYLOAD:prism_voice.dll)
target_sources(prism PRIVATE src/voice.cpp src/voice_protocol.cpp src/ui_voice.cpp)
add_custom_command(TARGET prism POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:prism_voice> $<TARGET_FILE_DIR:prism>)
target_compile_definitions(prism PRIVATE UNICODE _UNICODE _WIN32_WINNT=0x0A00 WINVER=0x0A00 PRISM_GRAPHICS_VALIDATION=$<BOOL:${PRISM_GRAPHICS_VALIDATION}>
    "PRISM_AVATAR_CONTENT=PRISM_RUNTIME_PATH(\"${CMAKE_CURRENT_SOURCE_DIR}/data/avatar\")"
    "PRISM_VS_PATH=PRISM_RUNTIME_PATH(\"${PRISM_VS}\")" "PRISM_PS_PATH=PRISM_RUNTIME_PATH(\"${PRISM_PS}\")"
    "PRISM_CAMERA_PICK_PATH=PRISM_RUNTIME_PATH(\"${PRISM_CAMERA_PICK}\")"
    "PRISM_INDIRECT_VS_PATH=PRISM_RUNTIME_PATH(\"${PRISM_INDIRECT_VS}\")" "PRISM_INDIRECT_PS_PATH=PRISM_RUNTIME_PATH(\"${PRISM_INDIRECT_PS}\")"
    "PRISM_VISIBILITY_SHADER_DIR=PRISM_RUNTIME_PATH(\"${CMAKE_CURRENT_BINARY_DIR}\")"
    "PRISM_INDIRECT_CULL_PATH=PRISM_RUNTIME_PATH(\"${PRISM_INDIRECT_CULL}\")"
    "PRISM_PROBE_VS_PATH=PRISM_RUNTIME_PATH(\"${PRISM_PROBE_VS}\")" "PRISM_PROBE_PS_PATH=PRISM_RUNTIME_PATH(\"${PRISM_PROBE_PS}\")" "PRISM_PROBE_CS_PATH=PRISM_RUNTIME_PATH(\"${PRISM_PROBE_CS}\")"
    "PRISM_LIGHTING_LUT_PATH=PRISM_RUNTIME_PATH(\"${PRISM_LIGHTING_LUT}\")"
    "PRISM_LIGHT_GRID_PATH=PRISM_RUNTIME_PATH(\"${PRISM_LIGHT_GRID}\")"
    "PRISM_EXPOSURE_METER_PATH=PRISM_RUNTIME_PATH(\"${PRISM_EXPOSURE_METER}\")" "PRISM_EXPOSURE_ADAPT_PATH=PRISM_RUNTIME_PATH(\"${PRISM_EXPOSURE_ADAPT}\")"
    "PRISM_TONE_VS_PATH=PRISM_RUNTIME_PATH(\"${PRISM_TONE_VS}\")" "PRISM_TONE_PS_PATH=PRISM_RUNTIME_PATH(\"${PRISM_TONE_PS}\")"
    "PRISM_TAA_SHADER_DIR=PRISM_RUNTIME_PATH(\"${CMAKE_CURRENT_BINARY_DIR}\")"
    "PRISM_UI_VS_PATH=PRISM_RUNTIME_PATH(\"${PRISM_UI_VS}\")" "PRISM_UI_PS_PATH=PRISM_RUNTIME_PATH(\"${PRISM_UI_PS}\")" "PRISM_UI_WORLD_PS_PATH=PRISM_RUNTIME_PATH(\"${PRISM_UI_WORLD_PS}\")"
    "PRISM_GLASS_DOWN_PATH=PRISM_RUNTIME_PATH(\"${PRISM_GLASS_DOWN}\")" "PRISM_GLASS_H_PATH=PRISM_RUNTIME_PATH(\"${PRISM_GLASS_H}\")" "PRISM_GLASS_V_PATH=PRISM_RUNTIME_PATH(\"${PRISM_GLASS_V}\")"
    "PRISM_GLASS_VS_PATH=PRISM_RUNTIME_PATH(\"${PRISM_GLASS_VS}\")" "PRISM_GLASS_PS_PATH=PRISM_RUNTIME_PATH(\"${PRISM_GLASS_PS}\")"
    "PRISM_UI_DOCUMENT=PRISM_RUNTIME_PATH(\"${CMAKE_CURRENT_SOURCE_DIR}/ui/app.rml\")"
    PRISM_ANIMATION_SAMPLE="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/wave.bvh"
    PRISM_SESSION_EVIDENCE="${CMAKE_CURRENT_SOURCE_DIR}/build/session-evidence.jsonl"
    PRISM_PERFORMANCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/build/performance")

add_library(prism_avatar STATIC src/avatar.cpp src/animation_decode.cpp src/animation_file.cpp src/animation_capture.cpp src/avatar_definition.cpp src/avatar_skin.cpp src/avatar_mesh.cpp src/avatar_system.cpp src/avatar_animation.cpp src/texture_compositor.cpp)
target_sources(prism_avatar PRIVATE src/avatar_pose.cpp src/avatar_physics.cpp src/avatar_hand.cpp src/avatar_face.cpp src/avatar_quality.cpp src/avatar_schedule.cpp)
target_sources(prism_avatar PRIVATE src/avatar_placement.cpp src/shoe_height.cpp src/shape_editor.cpp src/physics_editor.cpp src/wearable_editor.cpp)
target_sources(prism_avatar PRIVATE src/avatar_constraints.cpp)
target_sources(prism_avatar PRIVATE src/avatar_look.cpp)
target_sources(prism_avatar PRIVATE src/avatar_hud.cpp)
target_sources(prism_avatar PRIVATE src/avatar_content.cpp)
target_include_directories(prism_avatar PUBLIC src)
target_link_libraries(prism_avatar PRIVATE xmllite shlwapi)
add_library(prism_animation_assets STATIC src/animation_assets.cpp)
target_include_directories(prism_animation_assets PUBLIC src)
target_link_libraries(prism_animation_assets PRIVATE prism_avatar prism_streaming)

# Water is independent of the main submission path.
set(PRISM_WATER_SHADERS)
foreach(entry spectrum transform resolve downsample caustics)
    set(output "${CMAKE_CURRENT_BINARY_DIR}/water_${entry}.dxil")
    add_custom_command(OUTPUT "${output}"
        COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T cs_6_0 -E ${entry} -Fo "${output}" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/water_fft.hlsl"
        DEPENDS shaders/water_fft.hlsl VERBATIM)
    list(APPEND PRISM_WATER_SHADERS "${output}")
endforeach()
add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/water_wake.dxil"
    COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T cs_6_0 -E wake -Fo "${CMAKE_CURRENT_BINARY_DIR}/water_wake.dxil" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/water_wake.hlsl"
    DEPENDS shaders/water_wake.hlsl VERBATIM)
list(APPEND PRISM_WATER_SHADERS "${CMAKE_CURRENT_BINARY_DIR}/water_wake.dxil")
foreach(entry vs sky ps temporal mask showing)
    if(entry STREQUAL "vs")
        set(profile vs_6_0)
        set(function water_vs)
    elseif(entry STREQUAL "showing")
        set(profile ps_6_0)
        set(function water_showing)
    elseif(entry STREQUAL "mask")
        set(profile ps_6_0)
        set(function water_mask)
    elseif(entry STREQUAL "sky")
        set(profile ps_6_0)
        set(function sky_ps)
    elseif(entry STREQUAL "temporal")
        set(profile ps_6_0)
        set(function water_temporal)
    else()
        set(profile ps_6_0)
        set(function water_ps)
    endif()
    set(output "${CMAKE_CURRENT_BINARY_DIR}/water_${entry}.dxil")
    add_custom_command(OUTPUT "${output}"
        COMMAND "${dxc_SOURCE_DIR}/bin/x64/dxc.exe" -T ${profile} -E ${function} -Fo "${output}" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/water.hlsl"
        DEPENDS shaders/water.hlsl shaders/scene.hlsl ${PRISM_SCENE_DEPENDS} VERBATIM)
    list(APPEND PRISM_WATER_SHADERS "${output}")
endforeach()
add_custom_target(prism_water_shaders DEPENDS ${PRISM_WATER_SHADERS})
add_dependencies(prism prism_water_shaders)
# Shader hot reload (src/shader_reload.cpp) rebuilds this target from the running viewer when a file in shaders/ changes.
add_custom_target(prism_all_shaders)
add_dependencies(prism_all_shaders prism_shader prism_shadow_shaders prism_camera_shader prism_selection_shaders prism_hud_shaders prism_water_shaders prism_particle_shaders)
target_compile_definitions(prism PRIVATE PRISM_SHADER_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}" PRISM_SHADER_BUILD_DIR="${CMAKE_CURRENT_BINARY_DIR}"
    PRISM_CMAKE_COMMAND="${CMAKE_COMMAND}" PRISM_SHADER_CONFIG="$<CONFIG>")
target_sources(prism PRIVATE src/shader_reload.cpp)
# It reaches into NVRHI's D3D12 objects, so it compiles against the backend's private header and settings.
set_source_files_properties(src/shader_reload.cpp PROPERTIES INCLUDE_DIRECTORIES "${nvrhi_SOURCE_DIR}/src"
    COMPILE_DEFINITIONS "$<TARGET_PROPERTY:nvrhi_d3d12,COMPILE_DEFINITIONS>")
target_sources(prism PRIVATE src/water.cpp)
target_compile_definitions(prism PRIVATE "PRISM_WATER_SHADER_DIR=PRISM_RUNTIME_PATH(\"${CMAKE_CURRENT_BINARY_DIR}\")")
# Where the viewer finds its files (src/runtime_paths.cpp): the paths above while it runs from the build, and the
# same files beside prism.exe once packaged. The install rules below lay out that packaged folder (stage.bat).
target_sources(prism PRIVATE src/runtime_paths.cpp src/slurl_handoff.cpp src/system_info.cpp src/ui_about.cpp src/crash_report.cpp)
target_compile_definitions(prism PRIVATE PRISM_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}" PRISM_BUILD_ROOT="${CMAKE_CURRENT_BINARY_DIR}")
install(TARGETS prism prism_voice RUNTIME DESTINATION . COMPONENT viewer)
install(FILES $<TARGET_FILE:OpenAL> $<TARGET_FILE:libmpg123> ${PRISM_STREAMLINE_FILES}
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/fidelityfx/bin/amd_fidelityfx_loader_dx12.dll"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/fidelityfx/bin/amd_fidelityfx_framegeneration_dx12.dll"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/dlss/bin/nvngx_dlss.dll" DESTINATION . COMPONENT viewer)
install(CODE "file(GLOB prism_shaders \"${CMAKE_CURRENT_BINARY_DIR}/*.dxil\")
    file(INSTALL \${prism_shaders} DESTINATION \"\${CMAKE_INSTALL_PREFIX}/shaders\")" COMPONENT viewer)
install(DIRECTORY ui/ DESTINATION ui COMPONENT viewer)
install(DIRECTORY data/ DESTINATION data COMPONENT viewer)
install(DIRECTORY third_party/licenses/ DESTINATION licenses COMPONENT viewer)
install(FILES third_party/dlss/LICENSE.txt DESTINATION licenses RENAME NVIDIA-DLSS-SDK-LICENSE.txt COMPONENT viewer)
# The C++ runtime beside prism.exe, from the toolset that built it, so no Visual C++ redistributable is needed.
set(CMAKE_INSTALL_SYSTEM_RUNTIME_DESTINATION .)
set(CMAKE_INSTALL_SYSTEM_RUNTIME_COMPONENT viewer)
include(InstallRequiredSystemLibraries)
# The version and commit (tools/cmake/version.cmake), written before each build of the viewer.
set(PRISM_VERSION_HEADER "${CMAKE_CURRENT_BINARY_DIR}/generated/prism_version.h")
add_custom_target(prism_version
    COMMAND ${CMAKE_COMMAND} -DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR} -DOUTPUT=${PRISM_VERSION_HEADER}
        -DPROJECT_VERSION_MAJOR=${PROJECT_VERSION_MAJOR} -DPROJECT_VERSION_MINOR=${PROJECT_VERSION_MINOR}
        -DPROJECT_VERSION_PATCH=${PROJECT_VERSION_PATCH} -P ${CMAKE_CURRENT_SOURCE_DIR}/tools/cmake/version.cmake
    BYPRODUCTS ${PRISM_VERSION_HEADER} VERBATIM)
add_dependencies(prism_session_xml prism_version)
add_dependencies(prism prism_version)
target_sources(prism_session_xml PRIVATE src/version.cpp) # the login sends the version; the viewer links it from there
target_include_directories(prism_session_xml PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_include_directories(prism PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
set_property(SOURCE src/version.cpp src/application.rc APPEND PROPERTY OBJECT_DEPENDS ${PRISM_VERSION_HEADER})
