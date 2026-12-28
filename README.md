# TinyDNS

[![Arduino Library](https://img.shields.io/badge/Arduino-Library-blue.svg)](https://www.arduino.cc/reference/en/libraries/)
[![Build: CMake](https://img.shields.io/badge/Build-CMake-064F8C.svg?logo=cmake)](CMakeLists.txt)
[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](LICENSE)

TinyDNS is a header-only C++ DNS library for Arduino. It sends DNS queries over any Arduino `UDP` or `Client` object, so it works with DNS over UDP (port 53), DNS over TCP (port 53) and DNS over TLS (port 853).

It provides:

- **[`TinyDNSClient`](https://pschatzmann.github.io/TinyDNS/class_tiny_d_n_s_client.html)**: resolves A and AAAA records
  over [UDP](https://github.com/pschatzmann/TinyDNS/wiki/TinyDNSClient#using-udp), TCP or TLS.
- **[`TinyDNSServer`](https://pschatzmann.github.io/TinyDNS/class_tiny_d_n_s_server.html)**: a caching DNS server with a static host table and an
  LRU cache. It [answers over UDP and TCP](https://github.com/pschatzmann/TinyDNS/wiki/TinyDNSServer#basic-setup) and forwards cache misses to an
  upstream [`TinyDNSClient`](https://pschatzmann.github.io/TinyDNS/class_tiny_d_n_s_client.html).
- **[Ad blocking](https://github.com/pschatzmann/TinyDNS/wiki/AdBlocking)**: the server can block ads and trackers, using rules in RAM
  or a large compressed list in flash.
- **[Query callback](https://github.com/pschatzmann/TinyDNS/wiki/TinyDNSServer#query-callback)** (optional): log, answer or block queries from
  your own code.

## Installation

### Arduino IDE

Download the library as a ZIP file and add it with *Sketch → Include Library →
Add .ZIP Library…*, or clone it into your Arduino libraries folder:

```bash
cd ~/Documents/Arduino/libraries
git clone https://github.com/pschatzmann/TinyDNS.git
```

### PlatformIO

```ini
lib_deps = https://github.com/pschatzmann/TinyDNS.git
```

## Documentation

- [Wiki](https://github.com/pschatzmann/TinyDNS/wiki): usage guides for
  the client, server, ad blocking, configuration (including PSRAM), and testing.
- [Doxygen API reference](https://pschatzmann.github.io/TinyDNS/annotated.html).
- [`examples/`](examples/): `DNSClient`, `DNSServer` and `AdBlocker` sketches.

## License

Released under the MIT License. See [LICENSE](LICENSE).
