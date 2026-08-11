set(APPLICATION_NAME logo_changer)

add_library(logo_changer_core STATIC
    src/logo_patch.c
)
target_compile_features(logo_changer_core PUBLIC c_std_11)
target_include_directories(logo_changer_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_options(logo_changer_core PRIVATE
    -Wall -Wextra)

add_executable(${APPLICATION_NAME}
    src/main.c
    src/port/platform.c
    src/ui/ui.c
)
target_compile_features(${APPLICATION_NAME} PRIVATE c_std_11)
target_include_directories(${APPLICATION_NAME} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/src/port
    ${CMAKE_CURRENT_SOURCE_DIR}/src/ui
    ${LIBDRM_INCLUDE_DIRS}
    ${FREETYPE_INCLUDE_DIRS}
)
target_compile_options(${APPLICATION_NAME} PRIVATE
    -Wall -Wextra
    ${LIBDRM_CFLAGS_OTHER}
    ${FREETYPE_CFLAGS_OTHER}
)
target_link_libraries(${APPLICATION_NAME} PRIVATE
    hal_display
    logo_changer_core
    hal_input
    lvgl
    epass_fonts
    PNG::PNG
    ${LIBDRM_LIBRARIES}
    ${FREETYPE_LIBRARIES}
    pthread
    m
)

install(TARGETS ${APPLICATION_NAME}
    DESTINATION ${APPLICATION_NAME}
    COMPONENT applications)
install(FILES appconfig.json icon.png
    DESTINATION ${APPLICATION_NAME}
    COMPONENT applications)
