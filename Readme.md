[![Release Build](https://github.com/hofi171/AcomAlpacaMultiSwitchHub/actions/workflows/release.yml/badge.svg)](https://github.com/hofi171/AcomAlpacaMultiSwitchHub/actions/workflows/release.yml)  [![Nightly Build](https://github.com/hofi171/AcomAlpacaMultiSwitchHub/actions/workflows/nightly.yml/badge.svg)](https://github.com/hofi171/AcomAlpacaMultiSwitchHub/actions/workflows/nightly.yml)
# AlpacaMultiSwitchHub

AlpacaMultiSwitchHub is a Windows C++20 application that discovers and combines remote ASCOM Alpaca Switch devices into one virtual Alpaca Switch device. It includes a browser-based configuration UI, JSON profiles, Alpaca HTTP endpoints, and UDP discovery.

- [ASCOM Alpaca API Reference](https://ascom-standards.org/AlpacaDeveloper/ASCOMAlpacaAPIReference.html)
- [ASCOM Initiative](https://ascom-standards.org/)

## Features

- Discover Alpaca servers using UDP `alpacadiscovery1` on port `32227`. Scans directed broadcasts on active IPv4 interfaces.
- Filter discovered Management API devices to `Switch`; manually probe a host/IP and Alpaca port as well.
- Configure multiple profiles and add, remove, reorder, and monitor remote Switch devices in the web UI.
- Set an optional short name for each remote device. Virtual channel names then use `Short name - Channel name`; status channels use `Short name Connected`.
- Control remote Switches through a single virtual Alpaca Switch device.
- Run interactively or as a Windows Service.

## Requirements

- Windows 10 or later.
- CMake 3.20 or later. This machine's CMake can be invoked with `C:\Program Files\CMake\bin\cmake.exe`.
- Visual Studio 2022 or another C++20 compiler and a Windows SDK.
- Network access on first CMake configure if dependencies are not already cached. CMake fetches `nlohmann/json`, `cpp-httplib`, and standalone Asio.

## Build and Test

From the repository root in PowerShell:

```powershell
$cmake = 'C:\Program Files\CMake\bin\cmake.exe'
& $cmake -S . -B build
& $cmake --build build --config Debug
& $cmake --build build --config Debug --target RUN_TESTS
& $cmake --build build --config Release
```

The Debug executable is `build\Debug\AlpacaMultiSwitchHub.exe`; the Release executable is `build\Release\AlpacaMultiSwitchHub.exe`. The test suite covers profile persistence and migration, Alpaca discovery/probing, and virtual Switch control and configuration behavior.

## Run Interactively

```powershell
& '.\build\Debug\AlpacaMultiSwitchHub.exe' --config '.\profiles.json'
```

Defaults:

| Purpose | Address |
| --- | --- |
| Configuration UI (open on the hub computer) | `http://127.0.0.1:11111/setup/v1/switch/0/setup` |
| Local configuration API | `http://127.0.0.1:8080` (loopback only) |
| Alpaca Device and Management APIs | `http://<computer-ip>:11111` |
| Alpaca UDP discovery | UDP port `32227` |

The process prints the actual URLs at startup. The configuration UI is intended to be used in a browser on the hub computer: its management API is deliberately bound to loopback on port `8080`. The Alpaca device API and setup page are reachable over the LAN, but remote browsers cannot use the configuration controls with the current loopback-only configuration API.

### Command-Line Options

| Option | Default | Description |
| --- | --- | --- |
| `--config <path>` | `profiles.json` in the current directory | Profile JSON file. Use an absolute path for Windows Service deployments. |
| `--web-root <directory>` | `web` beside the executable | Directory containing `index.html`. CMake copies it beside the executable. |
| `--ui-port <port>` | `8080` | Loopback-only configuration API port. |
| `--alpaca-port <port>` | `11111` | LAN-facing Alpaca HTTP and setup-page port. |
| `--service` | Off | Run under the Windows Service Control Manager. |
| `--service-config <path>` | `service.json` beside the executable | JSON file used when starting in Windows Service mode. |
| `--help` | | Display available options. |

## Configure Remote Switches

1. Open the Configuration UI.
2. Select **Discover network** to scan IPv4 subnets, or enter a device's IP/host and Alpaca port (commonly `11111`) and choose **Probe address**.
3. Add the desired `Switch` device to the active profile.
4. Optionally enter a short name in that device's row and select **Save**.

Each profile stores its ordered device list and cached Switch channel metadata in the configured JSON file. The optional `shortName` is saved per remote device. Existing profile files that lack `shortName`, `uniqueID`, or channel `step` remain loadable.

Reordering devices changes virtual channel IDs. Alpaca clients should reconnect or re-query `MaxSwitch` and channel names after changing profiles, adding/removing devices, or reordering.

## Virtual Switch Layout

The hub puts one read-only connection-status switch per enabled remote device first, in profile order. It then appends all remote channels in profile/device/channel order, followed by one read-only aggregate status switch.

`MaxSwitch` is:

```text
enabled remote device count + remote channel count + 1 aggregate status switch
```

Each per-device status switch reports that device's Alpaca `Connected` state. The final aggregate switch is on only when at least one remote device is enabled and every enabled remote device is connected. These status switches cannot be written or renamed.

The hub lazily connects remote devices before channel operations. It supports the standard Alpaca `Connect`/`Disconnect` calls and accepts a `PUT Connected` compatibility request for clients that use the property setter.

## API Endpoints

The virtual device is Switch device number `0`; Switch endpoints are under `/api/v1/switch/0/`:

- Management: `/management/apiversions`, `/management/v1/description`, `/management/v1/configureddevices`
- Common device properties: `GET name`, `GET description`, `GET interfaceversion`, `GET connected`
- Connection: `PUT connect`, `PUT disconnect`; compatibility `PUT connected`
- Switch properties and methods: `GET maxswitch`, `GET canwrite?Id=...`, `GET getswitch?Id=...`, `GET getswitchvalue?Id=...`, `GET getswitchname?Id=...`, `GET getswitchdescription?Id=...`, `GET minswitchvalue?Id=...`, `GET maxswitchvalue?Id=...`, `GET switchstep?Id=...`, `PUT setswitch`, `PUT setswitchvalue`, `PUT setswitchname`
- Setup pages: `/setup` and `/setup/v1/switch/0/setup`

Alpaca GET properties return the standard JSON response envelope. Alpaca PUT operations accept `application/x-www-form-urlencoded` request bodies. The Windows Service and interactive modes expose the same APIs.

## Network and Firewall

Discovery sends `alpacadiscovery1` to UDP port `32227` on each active IPv4 subnet. Remote Alpaca servers must return their `AlpacaPort` and be reachable over HTTP for device probing.

If Windows Firewall blocks the hub, create inbound rules from an elevated PowerShell prompt:

```powershell
New-NetFirewallRule -DisplayName 'AlpacaMultiSwitchHub HTTP' -Direction Inbound -Protocol TCP -LocalPort 11111 -Action Allow
New-NetFirewallRule -DisplayName 'AlpacaMultiSwitchHub Discovery' -Direction Inbound -Protocol UDP -LocalPort 32227 -Action Allow
```

The configuration API on port `8080` is bound to loopback and should not be exposed to the LAN.

## Windows Service

Run installation from an elevated PowerShell prompt. The script copies the Release executable and web assets to `%ProgramFiles%\AlpacaMultiSwitchHub` and creates a service settings file at `%ProgramData%\AlpacaMultiSwitchHub\service.json`.

```powershell
.\scripts\install-service.ps1 -Start
```

The service settings file supports the following keys:

| Key | Default | Description |
| --- | --- | --- |
| `configPath` | `profiles.json` | JSON profile file used for remote switch configuration. |
| `webRoot` | `web` beside the executable | Directory containing `index.html`. |
| `uiPort` | `8080` | Loopback-only configuration API port. |
| `alpacaPort` | `11111` | LAN-facing Alpaca HTTP and discovery port. |

Relative `configPath` and `webRoot` values are resolved relative to the service JSON file. Command-line options override matching JSON values. Restart the service after editing `service.json`:

```powershell
sc.exe stop AlpacaMultiSwitchHub
sc.exe start AlpacaMultiSwitchHub
```

To build and install from another executable location:

```powershell
.\scripts\install-service.ps1 -ExecutablePath 'D:\Deploy\AlpacaMultiSwitchHub.exe' -Start
```

Remove only the Windows Service registration with:

```powershell
.\scripts\uninstall-service.ps1
```

Optionally remove the installed files or saved profiles as well:

```powershell
.\scripts\uninstall-service.ps1 -RemoveInstallDirectory -RemoveConfigDirectory
```

Manage the service with:

```powershell
sc.exe query AlpacaMultiSwitchHub
sc.exe stop AlpacaMultiSwitchHub
sc.exe start AlpacaMultiSwitchHub
```

The service process handles SCM stop and shutdown requests and stops both HTTP servers and the UDP discovery responder. Ensure the configured service account can read/write the profile directory and read the executable's `web` directory. Add the firewall rules above if the Alpaca API or discovery must be reachable from other LAN devices.

## Project References

- [ASCOM Alpaca API Reference](https://ascom-standards.org/AlpacaDeveloper/ASCOMAlpacaAPIReference.html)
- [ASCOM Initiative](https://ascom-standards.org/)

- [Discovery protocol notes](docs/ALPACA_DISCOVERY.md)
- [Alpaca Device API v1 schema](docs/AlpacaDeviceAPI_v1.json)
- [Alpaca Management API v1 schema](docs/AlpacaManagementAPI_v1.json)
