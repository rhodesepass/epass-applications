add_executable(network_settings main.c ../ebook_reader/src/port/platform.c)
target_include_directories(network_settings PRIVATE ../ebook_reader/src/port ${LIBDRM_INCLUDE_DIRS})
target_compile_options(network_settings PRIVATE -Wall -Wextra)
target_link_libraries(network_settings PRIVATE epnetwork_ui hal_display)

install(TARGETS network_settings DESTINATION network_settings COMPONENT applications)
install(FILES appconfig.json icon.png
  DESTINATION network_settings COMPONENT applications)
