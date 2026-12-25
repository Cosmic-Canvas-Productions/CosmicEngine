# Only the WebP decoder and the Basis Universal transcoder are needed by
# deployment. Fetch individual Basis inputs instead of distributing its
# sample assets, encoder, executables or command-line tools.
cosmic_archive(cosmic_webp libwebp-1.6.0.zip SOURCE_SUBDIR cosmic-manual-build)
FetchContent_MakeAvailable(cosmic_webp)
set(basis_dir "${CMAKE_CURRENT_BINARY_DIR}/basisu-2.50")
cosmic_sources(basisu-2.50 LICENSE)
cosmic_sources(basisu-2.50/zstd LICENSE zstd.h zstd_errors.h zstddeclib.c)
cosmic_sources(basisu-2.50/transcoder
    basisu.h basisu_astc_cfgs.inl basisu_astc_hdr_core.h basisu_astc_helpers.h
    basisu_dds_transcoder.inl basisu_etc1_mods.inl basisu_file_headers.h basisu_idct.h
    basisu_transcoder.cpp basisu_transcoder.h basisu_transcoder_internal.h
    basisu_transcoder_tables_astc.inc basisu_transcoder_tables_astc_0_255.inc
    basisu_transcoder_tables_atc_55.inc basisu_transcoder_tables_atc_56.inc
    basisu_transcoder_tables_bc7_m5_alpha.inc basisu_transcoder_tables_bc7_m5_color.inc
    basisu_transcoder_tables_dxt1_5.inc basisu_transcoder_tables_dxt1_6.inc
    basisu_transcoder_tables_pvrtc2_45.inc basisu_transcoder_tables_pvrtc2_alpha_33.inc
    basisu_transcoder_uastc.h basisu_xbc7_decoder.h basisu_xbc7_decoder.inl)

# This pinned upstream vector implementation calls terminate() if it
# cannot allocate. Route vector storage into the loader's tracked workspace
# and propagate allocation failure to the enclosing import transaction.
foreach(name IN ITEMS basisu_containers.h basisu_containers_impl.h)
    cosmic_input("basisu-2.50/transcoder/${name}" header)
    file(READ "${header}" body)
    string(REPLACE "free(m_p);" "cosmic_image_free(m_p);" body "${body}")
    string(REPLACE "realloc(m_p, desired_size)" "cosmic_image_resize(m_p, desired_size)" body "${body}")
    string(REPLACE "malloc(desired_size)" "cosmic_image_allocate(desired_size)" body "${body}")
    string(REPLACE "std::terminate();" "throw std::bad_alloc();" body "${body}")
    file(CONFIGURE OUTPUT "${basis_dir}/transcoder/${name}" CONTENT [=[
        // Cosmic adaptation. Tracked, recoverable image allocations.
        #include <Content/ImageMemory.h>
        #include <new>
@body@
]=] @ONLY)
endforeach()
include("${CMAKE_CURRENT_LIST_DIR}/TextureSymbols.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/Jpeg.cmake")

# These definitions replace or undefine their public macro names inside
# the implementation. Prefix the definitions in private build copies.
file(READ "${cosmic_webp_SOURCE_DIR}/src/utils/bit_reader_utils.h" reader)
foreach(name IN ITEMS VP8GetValue VP8GetSignedValue)
    string(REPLACE ") ${name}(BR, N)" ") cosmic_private_${name}(BR, N)" reader "${reader}")
endforeach()
file(CONFIGURE OUTPUT "${import_dir}/src/utils/bit_reader_utils.h" CONTENT "@reader@" @ONLY)
file(READ "${basis_dir}/zstd/zstddeclib.c" zstd)
string(REPLACE "#undef ZSTD_isError" "#undef ZSTD_isError\n#define ZSTD_isError cosmic_private_ZSTD_isError"
    zstd "${zstd}")
foreach(name IN ITEMS FSE_isError HUF_isError ZSTD_isError)
    string(REPLACE "#define ${name} " "#undef ${name}\n#define ${name} " zstd "${zstd}")
endforeach()
file(CONFIGURE OUTPUT "${import_dir}/CosmicZstd.c" CONTENT "@zstd@" @ONLY)

set(webp_sources
    dec/alpha_dec.c dec/buffer_dec.c dec/frame_dec.c dec/idec_dec.c dec/io_dec.c
    dec/quant_dec.c dec/tree_dec.c dec/vp8_dec.c dec/vp8l_dec.c dec/webp_dec.c
    dsp/alpha_processing.c dsp/cpu.c dsp/dec.c dsp/dec_clip_tables.c dsp/filters.c
    dsp/lossless.c dsp/rescaler.c dsp/upsampling.c dsp/yuv.c
    dsp/lossless_avx2.c dsp/alpha_processing_sse41.c dsp/dec_sse41.c dsp/lossless_sse41.c
    dsp/upsampling_sse41.c dsp/yuv_sse41.c
    utils/bit_reader_utils.c utils/color_cache_utils.c utils/filters_utils.c utils/huffman_utils.c
    utils/palette.c utils/quant_levels_dec_utils.c utils/rescaler_utils.c utils/random_utils.c
    utils/thread_utils.c)
foreach(unit IN ITEMS alpha_processing dec filters lossless rescaler upsampling yuv)
    list(APPEND webp_sources "dsp/${unit}_sse2.c" "dsp/${unit}_neon.c")
endforeach()
list(TRANSFORM webp_sources PREPEND "${cosmic_webp_SOURCE_DIR}/src/")
add_library(CosmicTextureDecoders OBJECT ${webp_sources}
    Engine/Content/TextureWebP.c Engine/Content/TextureZstd.c
    "${basis_dir}/transcoder/basisu_transcoder.cpp")
target_compile_features(CosmicTextureDecoders PRIVATE c_std_17 cxx_std_17)
set_target_properties(CosmicTextureDecoders PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(CosmicTextureDecoders SYSTEM PRIVATE
    "${cosmic_webp_SOURCE_DIR}" "${basis_dir}/transcoder" "${basis_dir}/zstd")
set(basis_symbols basist=cosmic_private_basist basisu=cosmic_private_basisu
    basisu_astc=cosmic_private_basisu_astc astc_helpers=cosmic_private_astc_helpers
    bcu=cosmic_private_bcu astc_ldr_t=cosmic_private_astc_ldr_t
    bc7u=cosmic_private_bc7u bc7f=cosmic_private_bc7f etc1f=cosmic_private_etc1f
    xbc7=cosmic_private_xbc7)
set(basis_options BASISD_SUPPORT_KTX2=1 BASISD_SUPPORT_KTX2_ZSTD=1)
target_compile_definitions(CosmicTextureDecoders PRIVATE ${basis_symbols} ${basis_options} NDEBUG)
target_include_directories(CosmicTextureDecoders BEFORE PRIVATE "${import_dir}" "${CMAKE_CURRENT_SOURCE_DIR}/Engine")
target_compile_options(CosmicTextureDecoders PRIVATE "${image_prefix}")
target_sources(CosmicContent PRIVATE $<TARGET_OBJECTS:CosmicTextureDecoders>)
target_include_directories(CosmicCodecs SYSTEM PRIVATE "${cosmic_webp_SOURCE_DIR}" "${basis_dir}/transcoder")
set_property(SOURCE Engine/Content/CompressedImages.cpp APPEND PROPERTY COMPILE_OPTIONS "${image_prefix}")
set_property(SOURCE Engine/Content/CompressedImages.cpp APPEND PROPERTY COMPILE_DEFINITIONS
    ${basis_symbols} ${basis_options} NDEBUG)

file(READ "${cosmic_jpeg_SOURCE_DIR}/LICENSE.md" jpeg_license)
file(READ "${cosmic_jpeg_SOURCE_DIR}/README.ijg" jpeg_readme)
file(READ "${basis_dir}/LICENSE" basis_license)
file(READ "${basis_dir}/zstd/LICENSE" zstd_license)
file(READ "${cosmic_webp_SOURCE_DIR}/COPYING" webp_license)
file(READ "${cosmic_webp_SOURCE_DIR}/PATENTS" webp_patents)
file(READ "${cosmic_webp_SOURCE_DIR}/AUTHORS" webp_authors)
file(CONFIGURE OUTPUT "${import_dir}/TextureCodecs.txt" CONTENT [=[
Basis Universal 2.50 transcoder, Binomial
Cosmic adapts the private vector allocator for memory tracking and recovery.
@basis_license@

Zstandard 1.5.7 decompressor
@zstd_license@

WebP 1.6.0 decoder
@webp_license@
@webp_patents@
@webp_authors@

libjpeg-turbo 3.2.1 decoder
This software is based in part on the work of the Independent JPEG Group.
@jpeg_license@
@jpeg_readme@
]=] @ONLY)
set_property(TARGET CosmicContent APPEND PROPERTY COSMIC_IMPORT_LICENSES "${import_dir}/TextureCodecs.txt")
