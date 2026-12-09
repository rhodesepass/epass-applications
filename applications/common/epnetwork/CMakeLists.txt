add_library(epnetwork STATIC epnetwork.c)
target_include_directories(epnetwork PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_features(epnetwork PUBLIC c_std_11)
target_compile_options(epnetwork PRIVATE -Wall -Wextra)

add_library(epnetwork_ui STATIC epnetwork_ui.c)
target_link_libraries(epnetwork_ui PUBLIC epnetwork media_ui pthread)
target_compile_options(epnetwork_ui PRIVATE -Wall -Wextra)

install(TARGETS epnetwork epnetwork_ui ARCHIVE DESTINATION lib COMPONENT app_common)
install(FILES epnetwork.h epnetwork_ui.h DESTINATION include/epnetwork COMPONENT app_common)
install(FILES epnetwork.pc epnetwork-ui.pc DESTINATION lib/pkgconfig COMPONENT app_common)
