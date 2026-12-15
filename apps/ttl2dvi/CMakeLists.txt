# data/cards.ini as a C array (tools/embed.cmake), rebuilt when the file changes.
set(cards_in  ${CMAKE_SOURCE_DIR}/data/cards.ini)
set(cards_out ${CMAKE_CURRENT_BINARY_DIR}/data_cards_ini.c)
add_custom_command(OUTPUT ${cards_out}
    COMMAND ${CMAKE_COMMAND} -DIN=${cards_in} -DOUT=${cards_out} -DNAME=data_cards_ini -P ${CMAKE_SOURCE_DIR}/tools/embed.cmake
    DEPENDS ${cards_in} ${CMAKE_SOURCE_DIR}/tools/embed.cmake VERBATIM)

add_executable(ttl2dvi main.c commands.c detect.c osd.c buttons.c menu.c remote.c learn.c tune.c report.c ${cards_out})
target_link_libraries(ttl2dvi ttl2dvi_core)
pico_enable_stdio_usb(ttl2dvi 1)
pico_enable_stdio_uart(ttl2dvi 0)
pico_add_extra_outputs(ttl2dvi)
