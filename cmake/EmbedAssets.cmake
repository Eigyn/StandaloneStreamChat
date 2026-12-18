# Compiles the PNGs in `asset_dir` into `target`: each becomes
# <build>/embedded/<file name>.inc, its bytes as a comma-separated list to
# #include inside an array initializer. This stands in for C23 #embed, which
# the NDK 27 compiler used by the 1.40.8 build doesn't have.
function(embed_assets target asset_dir)
    set(out_dir ${CMAKE_CURRENT_BINARY_DIR}/embedded)
    file(GLOB assets ${asset_dir}/*.png)
    foreach(asset ${assets})
        get_filename_component(name ${asset} NAME)
        file(READ ${asset} hex HEX)
        string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," bytes "${hex}")
        # Only touches the .inc when the bytes changed, so a re-configure
        # doesn't rebuild everything that includes it.
        file(WRITE ${out_dir}/${name}.inc.tmp "${bytes}\n")
        configure_file(${out_dir}/${name}.inc.tmp ${out_dir}/${name}.inc COPYONLY)
        # Re-run CMake when an asset changes.
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${asset})
    endforeach()
    target_include_directories(${target} PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
endfunction()

# Compiles the PNGs in `texture_dir` into `target` as the built-in panel
# textures. Each one's bytes go in <build>/embedded/textures/<name>.inc, and
# <build>/embedded/textures.inc lists them all for TextureLibrary.cpp, so a
# PNG added to the folder needs no code change.
function(embed_textures target texture_dir)
    set(out_dir ${CMAKE_CURRENT_BINARY_DIR}/embedded)
    file(GLOB textures CONFIGURE_DEPENDS ${texture_dir}/*.png)
    list(SORT textures)
    set(arrays "")
    set(entries "")
    set(index 0)
    foreach(texture ${textures})
        get_filename_component(name ${texture} NAME)
        get_filename_component(stem ${texture} NAME_WE)
        file(READ ${texture} hex HEX)
        string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," bytes "${hex}")
        file(WRITE ${out_dir}/textures/${name}.inc.tmp "${bytes}\n")
        configure_file(${out_dir}/textures/${name}.inc.tmp ${out_dir}/textures/${name}.inc COPYONLY)
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${texture})
        string(APPEND arrays "constexpr unsigned char BuiltInPng${index}[] = {\n#include \"embedded/textures/${name}.inc\"\n};\n")
        string(APPEND entries "    BuiltInTexture{\"${stem}\", BuiltInPng${index}},\n")
        math(EXPR index "${index} + 1")
    endforeach()
    file(WRITE ${out_dir}/textures.inc.tmp "${arrays}constexpr std::array<BuiltInTexture, ${index}> BuiltInTextures = {\n${entries}};\n")
    configure_file(${out_dir}/textures.inc.tmp ${out_dir}/textures.inc COPYONLY)
    target_include_directories(${target} PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
endfunction()
