cmake_minimum_required(VERSION 3.10)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  project(epniccc C)
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(LIBDRM REQUIRED libdrm)
  add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../../hal
                   ${CMAKE_CURRENT_BINARY_DIR}/hal)
  add_library(epass_app STATIC ../common/app/runtime.c)
  target_include_directories(epass_app PUBLIC ../common/app)
  include(CTest)
endif()

pkg_check_modules(TINYALSA tinyalsa)
find_package(ZLIB REQUIRED)

add_executable(epniccc
  main.c
  scene.c
  intro.c
  vector_flight.c
  reel.c
  modplay.c
  audio_out.c
  scanout.c
  hud.c
)
target_compile_features(epniccc PRIVATE c_std_11)
target_compile_options(epniccc PRIVATE -Wall -Wextra -Wpedantic)
target_include_directories(epniccc PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}
  ${LIBDRM_INCLUDE_DIRS}
)
target_link_libraries(epniccc PRIVATE epass_app hal_display hal_input
                      ${LIBDRM_LIBRARIES} ZLIB::ZLIB pthread m)
if(TINYALSA_FOUND)
  target_compile_definitions(epniccc PRIVATE EPNICCC_HAVE_TINYALSA=1)
  target_include_directories(epniccc PRIVATE ${TINYALSA_INCLUDE_DIRS})
  target_link_libraries(epniccc PRIVATE ${TINYALSA_LIBRARIES})
else()
  message(STATUS "epniccc: tinyalsa not found, module player will stay silent")
endif()

install(TARGETS epniccc
        DESTINATION epniccc
        COMPONENT applications)
install(FILES appconfig.json icon.png scene1.bin
        checknobankh.mod logo.rgb565 sides.rgb565
        DESTINATION epniccc
        COMPONENT applications)

if(BUILD_TESTING)
  add_executable(epniccc_renderer_test tests/test_renderer.c niccc.c)
  target_link_libraries(epniccc_renderer_test PRIVATE m)
  target_compile_features(epniccc_renderer_test PRIVATE c_std_11)
  target_compile_options(epniccc_renderer_test PRIVATE -Wall -Wextra -Wpedantic)
  target_include_directories(epniccc_renderer_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  target_compile_definitions(epniccc_renderer_test PRIVATE
    NICCC_TEST_SCENE_PATH="${CMAKE_CURRENT_SOURCE_DIR}/tools/scene-atari.bin")
  add_test(NAME epniccc_renderer COMMAND epniccc_renderer_test)

  add_executable(epniccc_intro_test tests/test_intro.c intro.c scene.c reel.c niccc.c vector_flight.c)
  target_compile_features(epniccc_intro_test PRIVATE c_std_11)
  target_include_directories(epniccc_intro_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  target_link_libraries(epniccc_intro_test PRIVATE ZLIB::ZLIB m)
  add_test(NAME epniccc_intro COMMAND epniccc_intro_test)
  set_tests_properties(epniccc_intro PROPERTIES WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

  add_executable(epniccc_mod_test tests/test_mod.c modplay.c)
  target_compile_features(epniccc_mod_test PRIVATE c_std_11)
  target_compile_options(epniccc_mod_test PRIVATE -Wall -Wextra -Wpedantic)
  target_include_directories(epniccc_mod_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  target_compile_definitions(epniccc_mod_test PRIVATE
    NICCC_MOD_PATH="${CMAKE_CURRENT_SOURCE_DIR}/checknobankh.mod")
  add_test(NAME epniccc_mod COMMAND epniccc_mod_test)
endif()
