# EditInterface

A MUI 3.8 GUI application for editing [Roadshow](http://roadshow.apc-tcp.de/index-en.php) network interface configuration files on AmigaOS 3.x.

![AmigaOS](https://img.shields.io/badge/AmigaOS-3.x-blue) ![MUI](https://img.shields.io/badge/MUI-3.8-green) ![GCC](https://img.shields.io/badge/GCC-6.5_m68k--amigaos-orange) ![License](https://img.shields.io/badge/License-Public%20Domain-brightgreen)

## Overview

EditInterface provides a user-friendly graphical interface to configure Roadshow TCP/IP stack network interfaces, replacing the need to manually edit text configuration files. It handles three configuration files from a single window:

- **Interface settings** — `DEVS:NetInterfaces/<interface>` (device, IP, configure mode)
- **Default gateway** — `DEVS:Internet/routes`
- **DNS servers & domain** — `DEVS:Internet/name_resolution`

## Features

- Tabbed interface with **General** and **Advanced** settings
- Supports all Roadshow interface parameters: device, unit, address, netmask, configure mode (Static IP / DHCP / Auto / Fast Auto), debug, IP and write request buffers, traffic capture filter, and init delay
- Gateway, up to 3 DNS servers, and default domain name
- Live DHCP parameter display: when DHCP is active and the connection is established, the current IP address, gateway and DNS servers are retrieved by parsing `ShowNetStatus` output
- Warning on save when the interface is currently active
- Input validation (numeric-only fields, IP address format filtering)
- Bubble help on all fields
- Accepts both interface name or full file path as argument
- Menu with About, About MUI, and Quit

## Screenshots

<img width="286" height="357" alt="editinterface" src="https://github.com/user-attachments/assets/0ad917a0-8d99-4d99-a47d-76ba5da3c291" />

## Requirements

- AmigaOS 3.x (68k)
- MUI 3.8+
- [Roadshow TCP/IP stack](http://roadshow.apc-tcp.de/index-en.php)
- [OpenURL](http://aminet.net/package/comm/www/OpenURL) (optional, for the GitHub link in About)

## Usage

```
EditInterface <interface_name>
```

or with a full path:

```
EditInterface <path/to/interface_file>
```

### Examples

```
EditInterface V4Net
EditInterface DEVS:NetInterfaces/V4Net
EditInterface Work:MyConfigs/Ethernet
```

## Building

EditInterface is built with GCC 6.5 (`m68k-amigaos-gcc`, [amiga-gcc](https://github.com/bebbo/amiga-gcc)) as a cross-compiler, with libnix, the NDK, the MUI headers and `libmui`:

```
make
```

If the compiler is not in your `PATH`: `make CC=/path/to/m68k-amigaos-gcc`. `make clean` removes the built program.

EditInterface is also built into [NetIfManager](https://github.com/TuKo1982/NetIfManager) (its Edit button) and into the NetIfManager module of UniPrefs: the three share the same editor code and are kept in sync.

## Configuration Files

EditInterface reads and writes the following Roadshow configuration files:

| File | Description |
|------|-------------|
| `DEVS:NetInterfaces/<n>` | Interface device and IP configuration |
| `DEVS:Internet/routes` | Default gateway route |
| `DEVS:Internet/name_resolution` | DNS servers and domain name |

## Changelog

### 1.3 (17.12.2026)
- Same editor code as NetIfManager 1.5 and the UniPrefs NetIfManager module 0.8 (kept in sync)
- Save keeps the lines it does not know: other keywords of the interface file, other routes, other `name_resolution` lines (search, a fourth nameserver) are written back under `# Other settings` (1.2 dropped them)
- Long lines (over 511 characters) are read whole
- A failed write is reported ("Failed to write configuration file!")
- No output window when an interface is not online: `ShowNetStatus` and `OpenURL` run with their input and output on NIL:
- Built with GCC 6.5 (SAS/C dropped)

### 1.2 (09.02.2026)
- Live DHCP parameters now retrieved by parsing `ShowNetStatus` output instead of using `bsdsocket.library` directly
- Gateway and DNS servers are now also displayed when DHCP is active
- Removed dependency on `bsdsocket.library`

### 1.1 (09.02.2026)
- Live DHCP parameter display via `bsdsocket.library` (IP address and netmask)
- Warning requester when saving while the interface is active
- Full file path support as CLI argument
- About menu with author info and GitHub link
- Tabbed interface (General / Advanced)

### 1.0 (07.02.2026)
- Initial release
- Interface configuration editing (device, unit, IP, netmask, configure mode)
- Gateway, DNS and domain editing
- Performance, diagnostics and compatibility settings

## Author

**Renaud Schweingruber**

- Email: renaud.schweingruber@protonmail.com
- GitHub: [TuKo1982](https://github.com/TuKo1982)

## License

This project is released into the Public Domain.
