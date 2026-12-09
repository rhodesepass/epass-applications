get_target_property(cast_features srgnvdec::srgnvdec INTERFACE_COMPILE_DEFINITIONS)
if(NOT "SRGNVDEC_HAVE_H265=1" IN_LIST cast_features)
  message(STATUS "Skip USB display: libsrgnvdec was built without HEVC")
  return()
endif()
add_executable(usb_display_rx receiver.c waiting.c)
target_compile_options(usb_display_rx PRIVATE -Wall -Wextra)
target_include_directories(usb_display_rx PRIVATE ${LIBDRM_INCLUDE_DIRS})
target_link_libraries(usb_display_rx PRIVATE hal_display media_ui srgnvdec::srgnvdec)
install(TARGETS usb_display_rx DESTINATION usb_display COMPONENT applications)
install(PROGRAMS start.sh DESTINATION usb_display COMPONENT applications)
install(FILES appconfig.json ../video_player/icon.png DESTINATION usb_display COMPONENT applications)
find_program(CAST_MKISO NAMES genisoimage mkisofs)
if(CAST_MKISO)
  set(cast_host ${CMAKE_CURRENT_BINARY_DIR}/epass-cast)
  add_custom_command(OUTPUT ${cast_host}
    COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/linux/build.sh ${cast_host}
    DEPENDS linux/build.sh linux/main.c linux/portal.c linux/cast.h linux/kde-mode.sh
    VERBATIM)
  add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/drivers.iso
    COMMAND ${CAST_MKISO} -quiet -R -J -V EPASS_DISPLAY -graft-points
      -o ${CMAKE_CURRENT_BINARY_DIR}/drivers.iso epass-cast=${cast_host} README.md 70-epass-display.rules
    # mass_storage 的 CD-ROM LUN 要求介质至少有 300 个 2048 字节扇区。
    COMMAND truncate -s ">1M" ${CMAKE_CURRENT_BINARY_DIR}/drivers.iso
    DEPENDS ${cast_host} README.md 70-epass-display.rules CMakeLists.txt
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR} VERBATIM)
  add_custom_target(usb_display_disk ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/drivers.iso)
  add_dependencies(usb_display_rx usb_display_disk)
  install(FILES ${CMAKE_CURRENT_BINARY_DIR}/drivers.iso DESTINATION usb_display COMPONENT applications)
endif()
