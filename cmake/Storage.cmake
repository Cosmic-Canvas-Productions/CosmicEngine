cosmic_dependency(cosmic_blake3 BLAKE3-team/BLAKE3 1.8.9 blake3-1.8.9
    ec0a7958a1b3cff84a1b70bde9e013c89a52ad0985c0c50471cd2d9255e402dc)
FetchContent_MakeAvailable(cosmic_blake3)
set(blake "${cosmic_blake3_SOURCE_DIR}/c")
add_library(CosmicHash OBJECT
    "${blake}/blake3.c" "${blake}/blake3_dispatch.c" "${blake}/blake3_portable.c")
target_compile_features(CosmicHash PRIVATE c_std_17)
# BLAKE3 dispatches at run time. Never compile the whole engine for AVX.
if((MSVC AND CMAKE_C_COMPILER_ARCHITECTURE_ID MATCHES "^[Xx](64|86)$") OR
   (NOT MSVC AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(AMD64|amd64|x86_64|i.86)$"))
    target_sources(CosmicHash PRIVATE "${blake}/blake3_sse2.c" "${blake}/blake3_sse41.c"
        "${blake}/blake3_avx2.c" "${blake}/blake3_avx512.c")
    if(MSVC AND CMAKE_C_COMPILER_ID STREQUAL "MSVC")
        set_source_files_properties("${blake}/blake3_avx2.c" PROPERTIES COMPILE_OPTIONS "/arch:AVX2")
        set_source_files_properties("${blake}/blake3_avx512.c" PROPERTIES COMPILE_OPTIONS "/arch:AVX512")
    else()
        set_source_files_properties("${blake}/blake3_sse2.c" PROPERTIES COMPILE_OPTIONS "-msse2")
        set_source_files_properties("${blake}/blake3_sse41.c" PROPERTIES COMPILE_OPTIONS "-msse4.1")
        set_source_files_properties("${blake}/blake3_avx2.c" PROPERTIES COMPILE_OPTIONS "-mavx2")
        set_source_files_properties("${blake}/blake3_avx512.c" PROPERTIES COMPILE_OPTIONS "-mavx512f;-mavx512vl")
    endif()
elseif(CMAKE_C_COMPILER_ARCHITECTURE_ID MATCHES "ARM64" OR CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64|ARM64)$")
    target_sources(CosmicHash PRIVATE "${blake}/blake3_neon.c")
    target_compile_definitions(CosmicHash PRIVATE BLAKE3_USE_NEON=1)
else()
    target_compile_definitions(CosmicHash PRIVATE BLAKE3_NO_AVX512 BLAKE3_NO_AVX2 BLAKE3_NO_SSE41 BLAKE3_NO_SSE2 BLAKE3_USE_NEON=0)
endif()

# One private copy for asset cooking and gameplay saves. Keep the CPU core
# independent, and do not claim the application's public BLAKE3 symbols.
function(cosmic_hash_symbols target)
    set(names
        version hasher_init hasher_init_derive_key hasher_init_derive_key_raw hasher_init_keyed hasher_reset
        hasher_update hasher_finalize hasher_finalize_seek compress_subtree_wide compress_in_place compress_xof
        hash_many simd_degree xof_many xof_many_avx512 hash_many_avx2 hash_many_neon)
    foreach(backend IN ITEMS portable sse2 sse41 avx512)
        list(APPEND names compress_in_place_${backend} compress_xof_${backend} hash_many_${backend})
    endforeach()
    foreach(name IN LISTS names)
        target_compile_definitions(${target} PRIVATE "blake3_${name}=cosmic_blake3_${name}")
    endforeach()
    target_include_directories(${target} SYSTEM PRIVATE "${blake}")
endfunction()
cosmic_hash_symbols(CosmicHash)

add_library(CosmicStorage STATIC Engine/Storage/SaveArchive.hpp Engine/Storage/SaveArchive.cpp
    Engine/Storage/Binary.hpp Engine/Storage/ArchiveCheck.h Engine/Storage/SaveSlot.hpp
    Engine/Storage/SaveSlot.cpp Engine/Storage/LocalFiles.h Engine/Storage/LocalFiles.cpp
    $<TARGET_OBJECTS:CosmicHash>)
add_library(Cosmic::Storage ALIAS CosmicStorage)
target_link_libraries(CosmicStorage PUBLIC Cosmic::Core)
set_target_properties(CosmicHash CosmicStorage PROPERTIES POSITION_INDEPENDENT_CODE ON)
cosmic_hash_symbols(CosmicStorage)
cosmic_warnings(CosmicStorage)
if(COSMIC_BUILD_SAMPLES)
    add_executable(CosmicSaveTests Tests/SaveArchive.cpp)
    target_link_libraries(CosmicSaveTests PRIVATE Cosmic::Storage)
    cosmic_hash_symbols(CosmicSaveTests)
    cosmic_warnings(CosmicSaveTests)
    add_test(NAME storage.archive COMMAND CosmicSaveTests)
    add_executable(CosmicSlotTests Tests/SaveSlot.cpp)
    target_link_libraries(CosmicSlotTests PRIVATE Cosmic::Storage)
    cosmic_warnings(CosmicSlotTests)
    add_test(NAME storage.slots COMMAND CosmicSlotTests)
    add_test(NAME storage.recovery COMMAND ${CMAKE_COMMAND} "-DAPP=$<TARGET_FILE:CosmicSlotTests>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/RestartSave.cmake")
    set_tests_properties(storage.archive storage.slots storage.recovery PROPERTIES LABELS "cpu;headless" TIMEOUT 120)
endif()
