if(MSVC AND SOURCE_RELEASE_ROOT)
    add_compile_options("/experimental:deterministic" "/pathmap:${SOURCE_RELEASE_ROOT}=.")
endif()
