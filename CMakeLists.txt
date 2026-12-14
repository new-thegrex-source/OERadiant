cmake_minimum_required(VERSION 3.15)
project(OERadiant LANGUAGES CXX C)

include(FetchContent)
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
set(OE_FLATS_PATCHER_DIR "" CACHE PATH "Optional local checkout of oe12_j2me_flatPatcher")
if(OE_FLATS_PATCHER_DIR)
    get_filename_component(flats_patcher_dir "${OE_FLATS_PATCHER_DIR}" ABSOLUTE)
else()
    FetchContent_Declare(oe_flats
        URL https://codeload.github.com/new-thegrex-source/oe12_j2me_flatPatcher/tar.gz/044de3e20225a458fbe7e6d7af35637ce71a25eb
        URL_HASH SHA256=c38ea1300c3fe5499b3cc10231e35a6f1436fa607df2708fd177d19d8922048c)
    FetchContent_MakeAvailable(oe_flats)
    set(flats_patcher_dir "${oe_flats_SOURCE_DIR}")
endif()

set(ZLIB_BUILD_TESTING OFF)
set(ZLIB_BUILD_SHARED OFF)
set(ZLIB_INSTALL OFF)
FetchContent_Declare(oe_zlib
    URL https://github.com/madler/zlib/releases/download/v1.4/zlib-1.4.tar.gz
    URL_HASH SHA256=02dd159783677a749c04adbdd02b55b8a2bcc7e054f51b76b549199a916ad584)
FetchContent_MakeAvailable(oe_zlib)
set(minizip_dir "${oe_zlib_SOURCE_DIR}/contrib/minizip")

configure_file(src/EditorFlats.rc.in EditorFlats.rc @ONLY)
set_property(SOURCE "${CMAKE_CURRENT_BINARY_DIR}/EditorFlats.rc" APPEND PROPERTY OBJECT_DEPENDS
    "${flats_patcher_dir}/renderer/OE1/OeTexturedFlats.class"
    "${flats_patcher_dir}/renderer/OE2/OeTexturedFlats.class")
set(OE_EXTENDED_WALL_HELPER "${CMAKE_CURRENT_SOURCE_DIR}/mods/j2me-walls/OEWallTextures.class")
configure_file(src/EditorWallPatch.rc.in EditorWallPatch.rc @ONLY)
set_property(SOURCE "${CMAKE_CURRENT_BINARY_DIR}/EditorWallPatch.rc" APPEND PROPERTY OBJECT_DEPENDS
    "${OE_EXTENDED_WALL_HELPER}")

if(MSVC)
    add_compile_options(/W3 /WX- /EHsc /GS- /GR- /Gy /Oi $<$<COMPILE_LANGUAGE:CXX>:/utf-8>)
    add_compile_definitions(NOMINMAX _CRT_SECURE_NO_WARNINGS)
    add_link_options(/NODEFAULTLIB:libcmt)
endif()

# ---------- Source files: современный редактор (OE SDK) ----------
set(EDITOR_SRCS
    src/Editor.cpp
    src/EditorCompile.cpp
    src/EditorEdit.cpp
    src/EditorFlats.cpp
    src/EditorGrid.cpp
    src/EditorJarResources.cpp
    src/EditorModel.cpp
    src/EditorNative.cpp
    src/EditorRayPreview.cpp
    src/EditorScene.cpp
    src/EditorViewport.cpp
    src/EditorWeapons.cpp
    src/J2meBsp.cpp
    src/J2meMod.cpp
    src/J2meScripts.cpp
    src/J2meSprites.cpp
    src/J2meTextures.cpp
    src/J2meWeaponExpansion.cpp
    src/J2meWeapons.cpp
    src/NativeSprites.cpp
    src/WolfAssets.cpp
    src/WolfBsp.cpp
    src/WolfText.cpp
    src/bsp_compile.cpp

    # resource compiler
    src/Editor.rc
    src/EditorJarResources.rc
    src/EditorWeapons.rc
    "${CMAKE_CURRENT_BINARY_DIR}/EditorFlats.rc"
    "${CMAKE_CURRENT_BINARY_DIR}/EditorWallPatch.rc"
)

set(OE_WEAPON_PATCH "${CMAKE_CURRENT_SOURCE_DIR}/mods/j2me-weapons/oe2-v481.owd" CACHE FILEPATH
    "Preverified Java ME delta for OE2 v481")
if(EXISTS "${OE_WEAPON_PATCH}")
    configure_file(src/EditorWeaponPatch.rc.in EditorWeaponPatch.rc @ONLY)
    list(APPEND EDITOR_SRCS "${CMAKE_CURRENT_BINARY_DIR}/EditorWeaponPatch.rc")
    set_property(SOURCE "${CMAKE_CURRENT_BINARY_DIR}/EditorWeaponPatch.rc" APPEND PROPERTY OBJECT_DEPENDS
        "${OE_WEAPON_PATCH}")
endif()

set(FLATS_PATCHER_SRCS
    "${flats_patcher_dir}/src/Archive.cpp"
    "${flats_patcher_dir}/src/ClassHook.cpp"
    "${flats_patcher_dir}/src/Core.cpp"
    "${flats_patcher_dir}/src/Textures.cpp"
)
set_source_files_properties(src/EditorFlats.cpp PROPERTIES INCLUDE_DIRECTORIES "${flats_patcher_dir}/src")
set_source_files_properties(src/J2meMod.cpp PROPERTIES INCLUDE_DIRECTORIES "${flats_patcher_dir}/src")
set_source_files_properties("${flats_patcher_dir}/src/Archive.cpp" PROPERTIES
    INCLUDE_DIRECTORIES "${flats_patcher_dir}/third_party")
# The editor's ZIP host and the standalone patcher each compile their own miniz implementation.
foreach(symbol IN ITEMS miniz_def_alloc_func miniz_def_free_func miniz_def_realloc_func
    mz_adler32 mz_crc32 mz_free mz_version tdefl_compress
    tdefl_compress_buffer tdefl_compress_mem_to_heap tdefl_compress_mem_to_mem
    tdefl_compress_mem_to_output tdefl_create_comp_flags_from_zip_params tdefl_get_adler32
    tdefl_get_prev_return_status tdefl_init tdefl_write_image_to_png_file_in_memory
    tdefl_write_image_to_png_file_in_memory_ex tinfl_decompress tinfl_decompress_mem_to_callback
    tinfl_decompress_mem_to_heap tinfl_decompress_mem_to_mem)
    set_property(SOURCE "${flats_patcher_dir}/src/Archive.cpp" APPEND PROPERTY
        COMPILE_DEFINITIONS "${symbol}=oe_flats_${symbol}")
endforeach()

# ---------- unzip source (для чтения .jar / .zip) ----------
set(UNZIP_SRCS
    "${minizip_dir}/unzip.c"
    "${minizip_dir}/ioapi.c"
)

# ---------- Хост, .bar, .jar, точка входа ----------
set(HOST_SRCS
    src/host.cpp
    src/bar.cpp
    src/j2me_host.cpp
    src/winmain.cpp
)

# Use the standalone ZIP implementation so the editor builds without PC port headers.
set_source_files_properties(src/j2me_host.cpp PROPERTIES
    INCLUDE_DIRECTORIES "${flats_patcher_dir}/third_party")

add_executable(OERadiant
    ${EDITOR_SRCS}
    ${FLATS_PATCHER_SRCS}
    ${HOST_SRCS}
    ${UNZIP_SRCS}
)
target_include_directories(OERadiant PRIVATE src "${minizip_dir}")

# ---------- Windows SDK + D3D12 libraries ----------
target_link_libraries(OERadiant PRIVATE
    ZLIB::ZLIBSTATIC
    opengl32.lib
    d3d12.lib
    bcrypt.lib
    dxgi.lib
    windowscodecs.lib
    user32.lib
    gdi32.lib
    comctl32.lib
    ole32.lib
    shell32.lib
    advapi32.lib
    uuid.lib
    ws2_32.lib
    version.lib
    comdlg32.lib
)

set_target_properties(OERadiant PROPERTIES
    RC_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    WIN32_EXECUTABLE ON
    OUTPUT_NAME "OERadiant"
)
