add_library(plugin_t41_display INTERFACE)

target_sources(plugin_t41_display INTERFACE
 ${CMAKE_CURRENT_LIST_DIR}/plugin_t41_display.c
 ${CMAKE_CURRENT_LIST_DIR}/plugin_t41_display_wire.cpp
)

target_include_directories(plugin_t41_display INTERFACE ${CMAKE_CURRENT_LIST_DIR})
