add_subdirectory(epass_game)

add_library(media_ui STATIC media_ui/media_ui.c)
target_include_directories(media_ui PUBLIC media_ui)
target_link_libraries(media_ui PUBLIC hal_input lvgl epass_fonts)
