# CertiFried Studio

CertiFried Studio is a free streaming and recording app for CertiFried streamers. It is based on the open-source code of OBS Studio, with CertiFried Studio's own tools built in.

- How to install and use it: [docs/user-guide.md](docs/user-guide.md).
- Downloads: the [releases page](https://github.com/xXDeath420Xx/certifried-studio-app/releases). Each release has a Setup (`CertiFried-Studio-<version>-Setup.exe`), a portable zip and `SHA256SUMS.txt`.

## Licence

- The combined work is licensed under AGPL-3.0-or-later.
- The parts derived from OBS Studio are licensed under GPL-2.0-or-later.
- CertiFried Studio is not part of OBS Studio and is not made or endorsed by the OBS Project.
- The full source code is at https://github.com/xXDeath420Xx/certifried-studio-app. The licence text follows (`COPYING`).

## Build

The app is built by `.github/workflows/certifried-build.yaml`: it applies the build-time changes listed in `certifried/PATCHES.md` to the OBS Studio source, builds the app and its plugins, runs the tests, and makes the Setup and the portable zip. Branding rules are in `certifried/BRANDING.md`.
