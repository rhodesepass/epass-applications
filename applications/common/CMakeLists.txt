add_library(media_files STATIC media_files/media_files.c)
target_include_directories(media_files PUBLIC media_files)
if(BUILD_TESTING)
  add_executable(media_files_test media_files/test_media_files.c)
  target_link_libraries(media_files_test PRIVATE media_files)
  target_compile_options(media_files_test PRIVATE -UNDEBUG -Wall -Wextra)
  add_test(NAME media_files COMMAND media_files_test)
endif()

add_library(media_ui STATIC media_ui/media_ui.c)
target_include_directories(media_ui PUBLIC media_ui)
target_link_libraries(media_ui PUBLIC hal_input lvgl epass_fonts)

pkg_check_modules(JANSSON REQUIRED IMPORTED_TARGET jansson)
add_library(epass_app STATIC app/runtime.c app/storage.c app/ui.c media_platform/media_platform.c)
set_target_properties(epass_app PROPERTIES OUTPUT_NAME epass-app)
target_compile_features(epass_app PUBLIC c_std_11)
target_compile_options(epass_app PRIVATE -Wall -Wextra -Wpedantic)
target_include_directories(epass_app PUBLIC app media_platform ${LIBDRM_INCLUDE_DIRS})
target_link_libraries(epass_app PUBLIC media_ui hal_display PkgConfig::JANSSON m)
add_subdirectory(epass_game)
install(FILES app/epass/app.h app/epass/stream.h DESTINATION include/epass COMPONENT app_common)
install(FILES app/epass-app.pc DESTINATION lib/pkgconfig COMPONENT app_common)
install(FILES media_platform/media_platform.h ../../hal/include/hal_run.h
  DESTINATION include/epass-app-common COMPONENT app_common)
install(TARGETS epass_app media_ui hal_input hal_display
  ARCHIVE DESTINATION lib COMPONENT app_common)
install(FILES media_ui/media_ui.h ../../hal/include/hal_input.h
  ../../hal/include/hal_display.h ../../hal/include/spsc_queue.h
  DESTINATION include/epass-app-common COMPONENT app_common)
install(FILES epass-app-common.pc DESTINATION lib/pkgconfig COMPONENT app_common)

if(EPASS_PLATFORM STREQUAL "d1s")
  add_subdirectory(epnetwork)
endif()

if(BUILD_TESTING)
  add_executable(app_runtime_test app/tests/test_runtime.c app/runtime.c app/storage.c)
  target_compile_options(app_runtime_test PRIVATE -UNDEBUG -Wall -Wextra -Wpedantic)
  target_include_directories(app_runtime_test PRIVATE app)
  target_link_libraries(app_runtime_test PRIVATE PkgConfig::JANSSON)
  target_compile_definitions(app_runtime_test PRIVATE
    EPASS_DATA_ROOT="${CMAKE_CURRENT_BINARY_DIR}/test-data"
    EPASS_CACHE_ROOT="${CMAKE_CURRENT_BINARY_DIR}/test-cache")
  configure_file(app/tests/appconfig.json appconfig.json COPYONLY)
  add_test(NAME app_runtime COMMAND app_runtime_test)

  add_executable(app_ui_test app/tests/test_ui.c)
  target_compile_options(app_ui_test PRIVATE -UNDEBUG -Wall -Wextra -Wpedantic)
  target_link_libraries(app_ui_test PRIVATE epass_app)
  add_test(NAME app_ui COMMAND app_ui_test)
endif()
