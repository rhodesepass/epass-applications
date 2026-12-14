set(APPLICATION_NAME video_player)

add_executable(${APPLICATION_NAME}
    src/main.c
    src/utils/misc.c
    src/player/mediaplayer.c
    src/player/media_compat.c
    src/port/platform.c
    src/ui/ui.c
)

target_include_directories(${APPLICATION_NAME} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${LIBDRM_INCLUDE_DIRS}
)

# 移植的 driver/vdec 代码过不了 -Wpedantic，与上游保持 -Wall -Wextra
target_compile_options(${APPLICATION_NAME} PRIVATE
    -Wall -Wextra
    ${LIBDRM_CFLAGS_OTHER}
)

target_compile_definitions(${APPLICATION_NAME} PRIVATE
    EPASS_PLATFORM_F1C=${EPASS_PLATFORM_F1C}
)

target_link_libraries(${APPLICATION_NAME} PRIVATE
    epass_app
    hal_display
    media_ui
    lvgl
    epass_fonts
    srgnvdec::srgnvdec
    ${LIBDRM_LIBRARIES}
    pthread
    m
)

install(TARGETS ${APPLICATION_NAME}
    DESTINATION ${APPLICATION_NAME}
    COMPONENT applications)
install(FILES appconfig.json icon.png
    DESTINATION ${APPLICATION_NAME}
    COMPONENT applications)

if(BUILD_TESTING)
  add_executable(video_player_media_test
    tests/test_media_compat.c
    src/player/media_compat.c
  )
  target_compile_features(video_player_media_test PRIVATE c_std_11)
  target_compile_options(video_player_media_test PRIVATE -UNDEBUG -Wall -Wextra -Wpedantic)
  target_include_directories(video_player_media_test PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src)
  get_target_property(_vp_srgnvdec_defs srgnvdec::srgnvdec INTERFACE_COMPILE_DEFINITIONS)
  if(_vp_srgnvdec_defs)
    target_compile_definitions(video_player_media_test PRIVATE ${_vp_srgnvdec_defs})
  endif()
  add_test(NAME video_player_media COMMAND video_player_media_test)
endif()
