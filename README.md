# abo-message-channel

msgc, the message channel library of the **Anybus ONE**. It carries requests
and responses between services on your host and on the Anybus ONE, over a link
of the host interface that retransmits what is lost. The links today are the
message channel area of the Fast SPI frame and a UART.

Most hosts use it through
[abo-host](https://github.com/hms-networks/abo-host), which sets a channel up
from the headers Anybus Studio generates, connects it to the SPI driver, and
serves the host parameters. Its README describes that use.

| Path | What it is |
|---|---|
| `inc/msgc/msgc.h` | The channel: initialisation, processing, requests, responses and statistics. |
| `inc/msgc/msgc_spilink.h` | The link in the message channel area of an SPI frame. |
| `inc/msgc/msgc_uartlink.h` | The link over a UART. |
| `inc/msgc/msgc_parameterservice.h` | The payloads of the parameter service. |
| `inc/msgc/msgc_port.h` | What the library takes from the platform. |
| `src/` | The library. The headers there are internal. |

## Platform

msgc is C99 with no operating system, heap or vendor library. What it takes
from the platform are `MSGC_PORT_` macros with defaults in standard C: memory
copy, CRC, critical section, counters, and the sizes of its buffers.
`inc/msgc/msgc_port.h` gives each one's contract.

To replace one, define it in a header of yours and name that header in
`MSGC_PORT_CONFIG_FILE`, e.g. `-DMSGC_PORT_CONFIG_FILE=\"my_msgc_port.h\"`.
Define it for every file, msgc's own and every file that includes its headers:
some of the settings set the sizes of msgc's state.

## Build

With CMake, add the folder and link `msgc`:

```cmake
add_subdirectory(lib/abo-message-channel)
target_link_libraries(my_app PRIVATE msgc)
```

It builds the SPI link; set `MSGC_WITH_UART_LINK` to build the UART link as
well. Without CMake, add the `.c` files of `src/` to your project, leaving out
`msgc_uartframe.c` and `msgc_uartlink.c` when you have no UART link, and add
`inc` and `src` to the include path.

On its own, the library builds with every default, both links and warnings as
errors: `cmake --preset ci` and `cmake --build --preset ci`, with gcc, Ninja
and CMake 3.24.

## Licence

msgc is licensed under the **HMS INT 4-Clause License, Version 1.0**
(`LicenseRef-HMS-INT-4-Clause-1.0`). The full text is in the
[LICENSE.txt](LICENSE.txt) file. In short, you may use, modify and
redistribute it, in source or binary form, only with products from HMS
Networks AB or its subsidiaries, keeping the copyright notice. It is provided
"as is", without warranty. abo-host's README has a longer summary.
