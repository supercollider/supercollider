if(UNIX AND NOT APPLE)
    set(LIB_SUFFIX "" CACHE STRING "Install plugins to suffixed lib directory: eg. `64` for `lib64`")
endif()

include_directories(${CMAKE_SOURCE_DIR}/external_libraries
    ${CMAKE_SOURCE_DIR}/external_libraries/nova-simd
    ${CMAKE_SOURCE_DIR}/external_libraries/nova-tt
)

# build plugins before Server (required for STATIC_PLUGINS)
add_subdirectory(plugins)

add_subdirectory(scsynth)

if (SUPERNOVA)
    add_subdirectory(supernova)
endif()
