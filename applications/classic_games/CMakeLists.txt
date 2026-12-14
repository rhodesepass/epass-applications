set(APPLICATION_NAME classic_games)

add_library(classic_games_logic STATIC
    src/tetris_logic.c
    src/game_2048_logic.c
    src/snake_logic.c
)
target_compile_features(classic_games_logic PUBLIC c_std_11)
target_include_directories(classic_games_logic PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_options(classic_games_logic PRIVATE -Wall -Wextra -Wpedantic)

add_executable(${APPLICATION_NAME}
    src/main.c
    src/cg_ui.c
    src/game_tetris.c
    src/game_2048.c
    src/game_snake.c
    src/game_flappy.c
)
target_compile_features(${APPLICATION_NAME} PRIVATE c_std_11)
target_include_directories(${APPLICATION_NAME} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${FREETYPE_INCLUDE_DIRS}
)
target_compile_options(${APPLICATION_NAME} PRIVATE
    -Wall -Wextra -Wpedantic
    ${FREETYPE_CFLAGS_OTHER}
)
target_link_libraries(${APPLICATION_NAME} PRIVATE
    epass_app
    classic_games_logic
    epass_game
    epass_fonts
    ${FREETYPE_LIBRARIES}
)

if(BUILD_TESTING)
    foreach(suite tetris 2048 snake)
        add_executable(classic_games_${suite}_tests tests/test_${suite}_logic.c)
        target_compile_features(classic_games_${suite}_tests PRIVATE c_std_11)
        target_compile_options(classic_games_${suite}_tests PRIVATE
            -UNDEBUG -Wall -Wextra -Wpedantic -Werror)
        target_link_libraries(classic_games_${suite}_tests PRIVATE
            classic_games_logic)
        add_test(NAME classic_games_${suite}_logic
            COMMAND classic_games_${suite}_tests)
    endforeach()
endif()

install(TARGETS ${APPLICATION_NAME}
    DESTINATION ${APPLICATION_NAME}
    COMPONENT applications)
install(FILES appconfig.json icon.png
    DESTINATION ${APPLICATION_NAME}
    COMPONENT applications)
