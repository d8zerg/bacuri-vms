# ![Bacuri mark](design/bacuri/brand/icon-48.png) Bacuri VMS

[Русская версия](README.ru.md)

**An open video management system that runs autonomously on site.**

Bacuri VMS records cameras on the site's own servers, shows live video and the archive in a browser and on the Linux workstation and keeps working without internet access or a cloud service. An operator finds a camera on a floor plan, goes from an alarm to the exact frame and keeps an episode as signed evidence. An administrator connects cameras, assigns recording and grants access to exactly the points a person needs.

The project is free software under the [MIT license](LICENSE): no per-camera licenses, no cloud dependency and no lock-in to a camera vendor.

![Browser monitoring with live video, recording status and the alarm queue on a demonstration site](docs/images/monitor-en.webp)

## Start here

| Task | Where to start |
| --- | --- |
| Install a site and enroll the first administrator | [Installation and first sign-in](docs/install.md) |
| Find a recording, handle an alarm or release evidence | Open `/help` on the site. The repository includes the [interface guide](docs/ui.md) and [Linux workstation guide](docs/desktop-ui.md) |
| Verify a recording away from the site | [Package format, trusted keys and signature verification](docs/archive-format.md) |
| Build a stand, change the API or investigate storage | [Local development](docs/local-development.md) and the [documentation index](docs/index.md) |

## Principles

| Principle | What it means in practice |
| --- | --- |
| Openness | Public REST, WebSocket and gRPC contracts, a documented archive and export format, an error catalog with stable codes, no vendor lock-in |
| Operator speed | Live video, the alarm feed and the archive are one click apart, the interface works from the keyboard, every state has a visible cause |
| Archive truth | The archive timeline separates recordings, gaps, estimated time and cataloging. Exports are signed and verifiable on a machine without the system |
| Autonomy | The site owns its cameras, data, permissions and recovery. Local sign-in and recording keep working when external services are unavailable |

[Product principles](docs/product-principles.md)

## Features

- **Cameras.** ONVIF discovery, including unicast discovery behind a router, RTSP connection, batch configuration of channels against a site template with revisions and rollback, camera replacement that keeps the archive of the point.
- **Live video and control.** WebRTC live video with the actual profile, codec and resolution of each cell. Pan, tilt, zoom, focus, presets, patrols, illuminator, wiper, relays and the camera inputs within the ONVIF capabilities. Separate permissions for listening, recording sound and speech.
- **Recording and storage.** Continuous, scheduled, event and manual recording with pre-event and post-event intervals for cameras and groups. H.264 and HEVC Main are recorded without re-encoding. Retention, a volume reserve, a verifiable second copy of the archive and recovery of gaps from the camera's own storage.
- **Alarms.** A live feed with resume after a break, handling with one owner per alarm, limited delegation, a journal, video rules with zones, lines and schedules tested on a recording before they are enabled.
- **Investigations.** Search by motion in an area of the frame and by events, synchronized playback of four cameras, bookmarks, cases with holds that protect intervals from cleanup, export of the original or a masked derivative with an offline signature check.
- **Maps and plans.** Offline region maps, floor plans with georeference, camera placement and calibrated view sectors.
- **Access.** Local accounts, administrator sign-in with a WebAuthn key, optional corporate sign-in through OpenID Connect, point groups, privacy masks and an access audit.
- **Linux workstation.** Multiple windows and layouts, a video wall, missed-event review and shift handover. Operators can review up to four cameras on a shared archive timeline and play verified packages offline.

## Architecture

An autonomous site runs a modular control core and separate processes for recording, media delivery and observation intake. They communicate through versioned contracts.

| Component | Technology | Responsibility |
| --- | --- | --- |
| Control core | C++23, Boost.Asio and Boost.Beast, PostgreSQL | Resource catalog, permissions, policies, alarms, REST API and WebSocket feed |
| Recorder | C++23, GStreamer, SQLite journal | Stream ingest and the archive on the local volume, independent of the core |
| Media delivery | C++23, GStreamer WebRTC | Live video and archive playback within a permission granted by the core |
| Observation source | C++23, gRPC | Motion and camera events to the core |
| Web client | TypeScript, React, Vite, MapLibre GL JS | Operator and administrator workspace |
| Linux desktop client | C++23, Qt Quick, GStreamer, MapLibre Native | Monitoring, archive investigations, site administration and offline playback |

Services talk over gRPC inside the site. Clients use the public HTTPS API. [Architecture](docs/architecture.md) · [Domain model](docs/domain-model.md) · [Archive and export format](docs/archive-format.md) · [Architecture decisions](docs/adr/)

## Installation

A signed offline kit installs the system on Debian Bookworm or Trixie on amd64. The node needs no network repository: PostgreSQL and all components are part of the kit.

[Installation and first sign-in](docs/install.md) · [Maintenance and upgrade](docs/maintenance.md) · [Recovery](docs/recovery.md) · [Web interface guide](docs/ui.md)

### Open a signed recording offline

The recipient needs the Linux workstation, the issued TAR and the site's public key obtained through a trusted channel. This command opens the offline viewer. For a multi-camera case, select the material and interval on the UTC timeline after verification.

```sh
bacuri-vms-client --export episode.tar --export-key trusted-key.json
```

A command-line verifier is also available for unpacked packages. [Format and signature verification](docs/archive-format.md)

## Development

The development environment needs Linux x86-64, the native Docker Engine with the Compose plugin and [Go Task](https://taskfile.dev/docs/installation/). All builds and checks run in containers.

```sh
task stand:up       # PostgreSQL and a synthetic RTSP camera
task control:up     # core, recorder and media delivery with the migrations applied
task desktop:run    # open the workstation on the Linux display
task test           # build and run the C++ tests
task check          # the full quality gate: builds, sanitizers, static analysis, contracts and stand scenarios
```

The quality checks require at least 75% line coverage per product module and validate the contracts, documentation and error catalog. [Local stand and commands](docs/local-development.md) · [Code quality](docs/quality.md) · [Test profile](docs/test-profile.md)

### Contracts

| Contract | Source |
| --- | --- |
| REST API | [openapi.yaml](contracts/v1/openapi.yaml) |
| Alarm feed over WebSocket | [alerts.schema.yaml](contracts/v1/alerts.schema.yaml) |
| Service gRPC | [control.proto](contracts/v1/control.proto) |
| Error codes | [errors.yaml](contracts/v1/errors.yaml) · [Error reference](docs/errors.md) |

## Analytics and multiple sites

The recorder detects motion. The site applies published video rules and can test a draft against the archive index. The separate advanced analytics service, model execution and Bacuri Manager federation are architectural designs. The site's API, session capabilities and user permissions determine which operations are available. [Video analytics](docs/adr/021-video-analytics.md) · [Site and federation architecture](docs/architecture.md)

## Contributing and security

Contributions are welcome. Read the [contribution guide](CONTRIBUTING.md) before opening a pull request. Report vulnerabilities as described in the [security policy](SECURITY.md).

[Changelog](CHANGELOG.md) · [MIT license](LICENSE)
