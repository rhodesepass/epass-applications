# 各应用在此登记。不写 PLATFORMS 则 f1c 和 d1s 都编。
# 例:
#   epass_add_application(my_app)
#   epass_add_application(my_app PLATFORMS f1c)

function(epass_add_application name)
    cmake_parse_arguments(ARG "" "" "PLATFORMS" ${ARGN})
    foreach(platform ${ARG_PLATFORMS})
        if(NOT platform MATCHES "^(f1c|d1s)$")
            message(FATAL_ERROR
                "${name}: unknown platform '${platform}' (want f1c or d1s)")
        endif()
    endforeach()
    if(ARG_PLATFORMS AND NOT EPASS_PLATFORM IN_LIST ARG_PLATFORMS)
        message(STATUS
            "Skip ${name}: EPASS_PLATFORM=${EPASS_PLATFORM}, "
            "built for ${ARG_PLATFORMS}")
        return()
    endif()
    add_subdirectory(${name})
endfunction()

add_subdirectory(common)
epass_add_application(ebook_reader)
epass_add_application(image_viewer)
epass_add_application(music_player)
epass_add_application(classic_games)
epass_add_application(epniccc PLATFORMS d1s)
epass_add_application(quick_start)
epass_add_application(terminal PLATFORMS d1s)
epass_add_application(usb_ble PLATFORMS d1s)
if(EPASS_REMOTE_DISPLAY_ENTRY)
    epass_add_application(wifi_display PLATFORMS d1s)
endif()
epass_add_application(video_player)

if(BUILD_TESTING AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_executable(saved_state_test tests/test_saved_state.c ebook_reader/src/reader/reader.c)
    target_compile_options(saved_state_test PRIVATE -UNDEBUG -Wall -Wextra -ffunction-sections -fdata-sections)
    target_link_libraries(saved_state_test PRIVATE epass_game "-Wl,--gc-sections,--wrap=fsync,--wrap=rename")
    add_test(NAME saved_state COMMAND saved_state_test)
endif()
