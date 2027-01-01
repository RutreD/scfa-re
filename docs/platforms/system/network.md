# Network

> A packet or an answer arrives when it arrives. The simulation sees only the commands of a tick.

## Standard

- **Use:** [`platform::net`](../../../src/platform/Net.h) for a socket, and [`platform::http`](../../../src/platform/Http.h) for a web server.
- **Never:** a socket of the system, or a decision by the time at which something came.
- **Why:** the systems number their errors differently and tell in another order that a socket is ready.
- **Check:** [`platforms.py check`](../../../tools/docs/platforms.py) refuses a new socket of the system without a mark.

<!-- Below: made by tools/docs/platforms.py from the marks in the code. Change a mark and run `render`, don't edit. -->

## Places

### Sockets

A socket sends, receives and tells that it can.

| | |
|---|---|
| **Place** | [`Net.h`](../../../src/platform/Net.h) |
| **Simulation** | it cannot reach it |
| **Differs** | Windows has Winsock with numbers of its own for errors, elsewhere there are the sockets of BSD. |
| **Right** | the numbers and the order of events of Winsock. |
| **Use** | platform::net. |
| **Never** | a socket of the system in the code of the engine. |
| **Test** | [`PlatformNet.UdpReadEventSignalsWhenADatagramArrives`](../../../tests/net/PlatformNetTests.cpp), [`PlatformNet.UdpWriteEventSignalsOnceUntilASendWouldBlock`](../../../tests/net/PlatformNetTests.cpp). GitHub runs each on Linux x64, Windows x64 |

### Web request

A request to a web server.

| | |
|---|---|
| **Place** | [`Http.h`](../../../src/platform/Http.h), [`DesyncTelemetry.cpp`](../../../src/moho/sim/DesyncTelemetry.cpp) |
| **Simulation** | it cannot reach it |
| **Differs** | Windows has WinHTTP with its proxies and certificates, elsewhere it is code of this repository. |
| **Right** | the same request, over TLS where the program has it. The headless program and the server have none on Linux. |
| **Use** | platform::http. |
| **Never** | a wait for an answer on the thread of the frame or of the simulation. |
| **Test** | [`ResumableDownload.AConnectionThatBreaksOffGoesOnFromWhereItStopped`](../../../tests/online/ResumableDownloadTests.cpp). GitHub runs it on Linux x64, Windows x64, macOS ARM64 |

## Gaps

None known.
