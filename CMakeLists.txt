cmake_minimum_required(VERSION 3.21) # PROJECT_IS_TOP_LEVEL

project(abo_message_channel
        VERSION 0.1.0
        DESCRIPTION "msgc: the message channel library of the Anybus ONE"
        LANGUAGES C)

# A project adds the library with add_subdirectory() and links msgc. The port
# settings come from the header MSGC_PORT_CONFIG_FILE names, defined for msgc
# and for every file that includes msgc's headers:
#
#   add_subdirectory(lib/abo-message-channel)
#   target_compile_definitions(msgc PUBLIC MSGC_PORT_CONFIG_FILE="my_msgc_port.h")
#   target_include_directories(msgc PUBLIC <folder of my_msgc_port.h>)
#   target_link_libraries(my_app PRIVATE msgc)
#
# Without MSGC_PORT_CONFIG_FILE every port macro keeps its default.

option(MSGC_WITH_UART_LINK "Build the UART link as well as the SPI link" OFF)

add_library(msgc STATIC
    src/msgc_arithmetic.c
    src/msgc_littleendian.c
    src/msgc_messagelayer.c
    src/msgc_parameterservice.c
    src/msgc_port.c
    src/msgc_spilink.c
    src/msgc_streamblock.c
    src/msgc_streamlayer.c
    src/msgc_transportlayer.c)
if(MSGC_WITH_UART_LINK)
    target_sources(msgc PRIVATE
        src/msgc_uartframe.c
        src/msgc_uartlink.c)
endif()
target_include_directories(msgc PUBLIC inc PRIVATE src)
set_target_properties(msgc PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF)

if(PROJECT_IS_TOP_LEVEL)
    if(MSVC)
        target_compile_options(msgc PRIVATE /W4)
    else()
        target_compile_options(msgc PRIVATE -Wall -Wextra -pedantic)
    endif()
endif()
