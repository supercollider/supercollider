# here we choose who provides us with the FFT lib
# this is done independently for scsynth and supernova
# for historical reasons, as the vDSP implementation
# wasn't thread-safe in the past
# and couldn't be used in supernova

if (APPLE)
    message(STATUS "FFT library (supernova): vDSP")
else()
    find_package(FFTW3f 3.3)

    if (NOT FFTW3F_FOUND OR FFT_GREEN)
        message(STATUS "FFT library (supernova): Green")
        set(FFT_GREEN 1)
    else()
        message(STATUS "Found fftw3f: ${FFTW3F_LIBRARY}")
        message(STATUS "FFT library (supernova): FFTW")
    endif()
endif()

set(libsupernova_src
    sc/sc_synth_definition.cpp
    sc/sc_osc_handler.cpp
    sc/sc_plugin_interface.cpp
    sc/sc_synth.cpp
    sc/sc_synthdef.cpp
    sc/sc_ugen_factory.cpp

    ${CMAKE_SOURCE_DIR}/common/SC_Filesystem_macos.cpp
    ${CMAKE_SOURCE_DIR}/common/SC_Filesystem_win.cpp
    ${CMAKE_SOURCE_DIR}/common/SC_Filesystem_unix.cpp
    ${CMAKE_SOURCE_DIR}/common/SC_Filesystem_iphone.cpp

    ${CMAKE_SOURCE_DIR}/common/Samp.cpp
    ${CMAKE_SOURCE_DIR}/common/SC_fftlib.cpp
    ${CMAKE_SOURCE_DIR}/common/SC_StringParser.cpp
    ${CMAKE_SOURCE_DIR}/common/SC_Codecvt.cpp

    server/node_graph.cpp
    server/server.cpp

    utilities/hardware_topology.cpp
)

if(NOT STATIC_PLUGINS)
    list(APPEND libsupernova_src
        ${CMAKE_SOURCE_DIR}/common/SC_ServerPluginModule.cpp
    )
endif()

if(APPLE)
    list( APPEND libsupernova_src ${CMAKE_SOURCE_DIR}/common/SC_Apple.mm )

    set_property(SOURCE ${CMAKE_SOURCE_DIR}/common/SC_Filesystem_macos.cpp PROPERTY COMPILE_FLAGS -xobjective-c++)
endif()


if (FFT_GREEN)
    list(APPEND libsupernova_src ../../common/fftlib.c)
endif()

if(WIN32)
    list(APPEND libsupernova_src ${CMAKE_SOURCE_DIR}/common/SC_Win32Utils.cpp)
endif()

file(GLOB_RECURSE supernova_headers *hpp)

if(COMPACT_BUILD)
    CREATE_FINAL_FILE(libsupernova_final.cpp ${libsupernova_src})
    add_library (libsupernova STATIC libsupernova_final.cpp)
else()
    add_library (libsupernova STATIC ${libsupernova_src})
endif()

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU" OR (LINUX AND CMAKE_CXX_COMPILER_ID MATCHES "Clang"))
    target_link_libraries(libsupernova PRIVATE atomic)
endif()

if(NOT WIN32)
    set_property(TARGET libsupernova
        PROPERTY OUTPUT_NAME supernova)
endif()

# propagate to supernova
target_link_libraries(libsupernova PUBLIC
    oscpack tlsf ${PTHREADS_LIBRARIES} Boost::thread Boost::sync
)

target_compile_definitions(libsupernova PUBLIC SUPERNOVA)
target_include_directories(libsupernova PUBLIC
    ${CMAKE_SOURCE_DIR}/include/plugin_interface
    ${CMAKE_SOURCE_DIR}/include/common
    ${CMAKE_SOURCE_DIR}/common
    ${CMAKE_SOURCE_DIR}/include/server
    ${CMAKE_SOURCE_DIR}/server/scsynth
    ${CMAKE_SOURCE_DIR}/external_libraries/nova-tt
    .
)

# BUILDING_SCSYNTH is used in SC_Unit.h.
# NOTE: supernova.exe also needs to see this definition, that's why it's PUBLIC.
# (libsupernova is only an internal library and never included by third-party code.)
target_compile_definitions(libsupernova PUBLIC BUILDING_SCSYNTH)

if(STATIC_PLUGINS)
    # propagate to supernova!
    target_compile_definitions(libsupernova PUBLIC "-DSTATIC_PLUGINS")
    # add plugin archives
    target_link_libraries(libsupernova PRIVATE ${static_supernova_plugins})
endif()

if(SN_MEMORY_DEBUGGING)
    target_compile_definitions(libsupernova PUBLIC NOVA_MEMORY_DEBUGGING)
endif()

if(SC_RTSAN)
    target_compile_options(libsupernova PUBLIC -fsanitize=realtime)
endif()

if(NOVA_SIMD)
    target_compile_definitions(libsupernova PUBLIC NOVA_SIMD)
    target_include_directories(libsupernova PUBLIC ${CMAKE_SOURCE_DIR}/external_libraries)
endif()

if(CMAKE_SYSTEM_NAME MATCHES "FreeBSD|DragonFly|OpenBSD|NetBSD")
    target_compile_definitions(libsupernova PUBLIC DLOPEN)
else()
    find_library(DL NAMES dl)
    if(DL)
        target_compile_definitions(libsupernova PUBLIC DLOPEN)
        target_link_libraries(libsupernova PRIVATE ${DL})
    endif()
endif()

if (APPLE)
    target_compile_definitions(libsupernova PRIVATE SC_FFT_VDSP)
else()
    if(FFT_GREEN)
        target_compile_definitions(libsupernova PRIVATE SC_FFT_GREEN)
    else()
        target_compile_definitions(libsupernova PRIVATE SC_FFT_FFTW)
    endif()
endif()

if(AUDIOAPI STREQUAL "default")
    if(APPLE)
        set(AUDIOAPI portaudio)
    elseif(WIN32)
        set(AUDIOAPI portaudio)
    else()
        set(AUDIOAPI jack)
    endif(APPLE)
elseif(AUDIOAPI STREQUAL bela)
    message(FATAL_ERROR "supernova is not supported on Bela")
endif()

if(NOT AUDIOAPI MATCHES "^(jack|coreaudio|portaudio)$")
    message(FATAL_ERROR "Unrecognized audio API: ${AUDIOAPI}")
endif()
message(STATUS "Audio API (supernova): ${AUDIOAPI}")

if(AUDIOAPI STREQUAL "coreaudio")
    set(AUDIOAPI portaudio)
    message(FATAL_ERROR "supernova: coreaudio API not implemented yet, use 'default' or 'portaudio' instead")
endif()

if(AUDIOAPI STREQUAL jack)
    # NOTE: this is a workaround for Windows if pkgconfig is not available
    if(WIN32 AND _JACK_LINK_LIBRARIES AND _JACK_INCLUDE_DIRS)
        set(JACK_LINK_LIBRARIES ${_JACK_LINK_LIBRARIES})
        set(JACK_INCLUDE_DIRS ${_JACK_INCLUDE_DIRS})
    else()
        include(FindPkgConfig)
        pkg_check_modules(JACK REQUIRED jack)
    endif()
    message(STATUS "Using JACK_LINK_LIBRARIES: ${JACK_LINK_LIBRARIES}")
    message(STATUS "Using JACK_INCLUDE_DIRS: ${JACK_INCLUDE_DIRS}")
    target_compile_definitions(libsupernova PUBLIC JACK_BACKEND)
    target_link_libraries(libsupernova PRIVATE ${JACK_LINK_LIBRARIES})
    target_include_directories(libsupernova PUBLIC ${JACK_INCLUDE_DIRS})
endif()

if(AUDIOAPI STREQUAL portaudio)
    if(SYSTEM_PORTAUDIO)
        find_package(Portaudio REQUIRED)
    endif()
    target_sources(libsupernova PUBLIC ${CMAKE_SOURCE_DIR}/common/SC_PaUtils.cpp)
    target_compile_definitions(libsupernova PUBLIC PORTAUDIO_BACKEND)
    target_link_libraries(libsupernova PUBLIC PortAudio::PortAudio)
endif()

if(NOT NO_LIBSNDFILE)
    find_package(Sndfile)
    if(SNDFILE_FOUND)
        if(SNDFILE_HAS_VORBIS)
            target_compile_definitions(libsupernova PRIVATE SNDFILE_HAS_VORBIS)
        endif()
        if(SNDFILE_HAS_OPUS)
            target_compile_definitions(libsupernova PRIVATE SNDFILE_HAS_OPUS)
        endif()
        if(SNDFILE_HAS_MPEG)
            target_compile_definitions(libsupernova PRIVATE SNDFILE_HAS_MPEG)
        endif()
        target_link_libraries(libsupernova PRIVATE ${SNDFILE_LIBRARIES})
        target_include_directories(libsupernova SYSTEM PRIVATE ${SNDFILE_INCLUDE_DIR})
    else()
        message(SEND_ERROR "Cannot find libsndfile")
    endif()
else()
    target_compile_definitions(libsupernova PRIVATE NO_LIBSNDFILE)
endif()

if (FFTW3F_FOUND)
    target_include_directories(libsupernova PUBLIC ${FFTW3F_INCLUDE_DIR})
    target_link_libraries(libsupernova PRIVATE ${FFTW3F_LIBRARY})
endif()

if(CMAKE_SYSTEM_NAME MATCHES "Linux")
    target_link_libraries(libsupernova PRIVATE rt)
endif()

target_link_libraries(libsupernova PRIVATE Boost::program_options)

if(WIN32)
    target_link_libraries(libsupernova PRIVATE ws2_32 mswsock winmm)
    target_compile_definitions(libsupernova PUBLIC UNICODE _UNICODE)
endif()

if (APPLE)
    target_link_libraries(libsupernova PRIVATE
        "-framework Accelerate" "-framework CoreAudio" "-framework CoreServices"
        "-framework Foundation" "-framework ApplicationServices"
    )
endif()

if(${JACK_USE_METADATA_API})
    target_compile_definitions(libsupernova PUBLIC "-DSC_JACK_USE_METADATA_API")
endif()

if(UNIX AND NOT APPLE)
    target_compile_definitions(libsupernova PUBLIC "SC_PLUGIN_DIR=\"${LINUX_SC_PLUGIN_DIR}\"")
endif()

set_property(TARGET libsupernova PROPERTY FOLDER Libs)

add_executable(supernova
    server/main.cpp
    ${supernova_headers}

    # these files contain code only used in main()
    ${CMAKE_SOURCE_DIR}/common/SC_ServerBootDelayWarning.cpp
    ${CMAKE_SOURCE_DIR}/common/SC_ServerProgramOptions.cpp
    $<$<BOOL:${APPLE}>: ${CMAKE_SOURCE_DIR}/common/SC_AppleEventLoop.mm >
)
target_link_libraries(supernova PRIVATE libsupernova)
if (WIN32 AND NOT MSVC)
    target_link_options(supernova PRIVATE -municode)
endif()
if (APPLE)
    target_link_libraries(supernova PRIVATE "-framework AppKit")
endif()

if(WIN32)
    if(NOT CMAKE_GENERATOR MATCHES "Visual Studio")
        set_target_properties(supernova libsupernova PROPERTIES RUNTIME_OUTPUT_DIRECTORY "$<CONFIG>")
    endif()

    if(FFTW3F_FOUND)
        file(GLOB FFTW3F_DLL "${FFTW3F_LIBRARY_DIR}/*fftw3f*.dll")
        add_custom_command(TARGET supernova
            POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${FFTW3F_DLL}" $<TARGET_FILE_DIR:supernova>
        )
    endif(FFTW3F_FOUND)

    if(SNDFILE_FOUND)
        file(GLOB SNDFILE_DLL "${SNDFILE_LIBRARY_DIR}/*sndfile*.dll")
        add_custom_command(TARGET supernova
            POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${SNDFILE_DLL}" $<TARGET_FILE_DIR:supernova>
        )
    endif(SNDFILE_FOUND)

    add_custom_command(TARGET supernova
        POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:supernova> $<TARGET_FILE_DIR:scsynth>
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:supernova> $<TARGET_FILE_DIR:sclang>
        COMMENT "Copying supernova to targets scsynth and sclang"
    )

    if(SC_IDE)
        add_custom_command(TARGET supernova
            POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:supernova> $<TARGET_FILE_DIR:SuperCollider>
            COMMENT "Copying supernova to target SuperCollider"
        )
    endif(SC_IDE)

    install(TARGETS supernova
        PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE
        DESTINATION ${SC_WIN_BUNDLE_NAME}
    )

elseif(APPLE)
    if(scappauxresourcesdir)
        add_custom_command(TARGET supernova POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_INSTALL_PREFIX}/${scappauxresourcesdir}
            COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:supernova> ${CMAKE_INSTALL_PREFIX}/${scappauxresourcesdir}
            )
    endif()
else()
    install(TARGETS supernova
        DESTINATION "bin"
        PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)
endif()

if(LTO)
    set_property(TARGET supernova libsupernova
        APPEND PROPERTY COMPILE_FLAGS "-flto -flto-report")

    set_property(TARGET supernova libsupernova
        APPEND PROPERTY LINK_FLAGS "-flto -flto-report -fwhole-program")
endif()
