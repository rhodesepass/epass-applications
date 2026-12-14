add_library(epnetwork STATIC epnetwork.c)
target_include_directories(epnetwork PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_features(epnetwork PUBLIC c_std_11)
target_compile_options(epnetwork PRIVATE -Wall -Wextra)

install(TARGETS epnetwork ARCHIVE DESTINATION lib COMPONENT app_common)
install(FILES epnetwork.h DESTINATION include/epnetwork COMPONENT app_common)
install(FILES epnetwork.pc DESTINATION lib/pkgconfig COMPONENT app_common)
