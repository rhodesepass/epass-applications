add_subdirectory(epass_game)

add_library(media_files STATIC media_files/media_files.c)
target_include_directories(media_files PUBLIC media_files)
if(BUILD_TESTING)
  add_executable(media_files_test media_files/test_media_files.c)
  target_link_libraries(media_files_test PRIVATE media_files)
  target_compile_options(media_files_test PRIVATE -UNDEBUG -Wall -Wextra)
  add_test(NAME media_files COMMAND media_files_test)
endif()

add_library(media_platform STATIC media_platform/media_platform.c)
target_include_directories(media_platform PUBLIC media_platform ${LIBDRM_INCLUDE_DIRS})
target_link_libraries(media_platform PUBLIC hal_display hal_input lvgl)

add_library(media_ui STATIC media_ui/media_ui.c)
target_include_directories(media_ui PUBLIC media_ui)
target_link_libraries(media_ui PUBLIC hal_input lvgl epass_fonts)

install(TARGETS media_ui hal_input hal_display
  ARCHIVE DESTINATION lib COMPONENT app_common)
install(FILES media_ui/media_ui.h ../../hal/include/hal_input.h
  ../../hal/include/hal_display.h ../../hal/include/spsc_queue.h
  DESTINATION include/epass-app-common COMPONENT app_common)
install(FILES epass-app-common.pc DESTINATION lib/pkgconfig COMPONENT app_common)

if(EPASS_PLATFORM STREQUAL "d1s")
  add_subdirectory(epnetwork)
endif()
