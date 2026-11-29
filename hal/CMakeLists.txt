# HAL 中间件 —— epass 后端(sunxi DRM / evdev)。
# 收编原先散落在各应用 src/port 下的拷贝为单一实现。
add_library(hal_display STATIC
  src/hal_display.c
  src/hal_run.c
  src/spsc_queue.c
  src/log.c
)

target_compile_features(hal_display PUBLIC c_std_11)
target_include_directories(hal_display
  PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include
  PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src ${LIBDRM_INCLUDE_DIRS}
)
target_compile_options(hal_display PRIVATE ${LIBDRM_CFLAGS_OTHER})
target_compile_definitions(hal_display PRIVATE
  EPASS_PLATFORM_F1C=${EPASS_PLATFORM_F1C})
target_link_libraries(hal_display PUBLIC ${LIBDRM_LIBRARIES} pthread)

if(BUILD_TESTING)
  add_executable(test_display_props
    tests/test_display_props.c
    src/spsc_queue.c
    src/log.c
  )
  target_compile_features(test_display_props PRIVATE c_std_11)
  target_include_directories(test_display_props PRIVATE include ${LIBDRM_INCLUDE_DIRS})
  target_compile_options(test_display_props PRIVATE -UNDEBUG ${LIBDRM_CFLAGS_OTHER})
  target_compile_definitions(test_display_props PRIVATE EPASS_PLATFORM_F1C=${EPASS_PLATFORM_F1C})
  target_link_libraries(test_display_props PRIVATE ${LIBDRM_LIBRARIES} pthread)
  add_test(NAME display_props COMMAND test_display_props)
endif()

# 四按键和 slider 共用的导航输入。
add_library(hal_input STATIC
  src/hal_input.c
  src/hal_input_gestures.c
)
target_compile_features(hal_input PUBLIC c_std_11)
target_include_directories(hal_input PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_options(hal_input PRIVATE -Wall -Wextra -Wpedantic)

add_executable(input_monitor EXCLUDE_FROM_ALL tests/input_monitor.c)
target_link_libraries(input_monitor PRIVATE hal_input)

if(BUILD_TESTING)
  add_executable(test_input_gestures tests/test_input_gestures.c src/hal_input_gestures.c)
  target_include_directories(test_input_gestures PRIVATE src)
  target_compile_options(test_input_gestures PRIVATE -UNDEBUG -Wall -Wextra -Wpedantic)
  add_test(NAME input_gestures COMMAND test_input_gestures)
  add_executable(test_input_evdev tests/test_input_evdev.c src/hal_input_gestures.c)
  target_include_directories(test_input_evdev PRIVATE include)
  target_compile_options(test_input_evdev PRIVATE -UNDEBUG -Wall -Wextra -Wpedantic)
  add_test(NAME input_evdev COMMAND test_input_evdev)
endif()
