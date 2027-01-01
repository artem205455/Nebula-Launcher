# Third-party components

Nebula Launcher itself is under the Nebula Source-Available License (see
`LICENSE`): proprietary, source-available, view-and-review only.
The components below are used by the build or shipped beside the launcher, and
remain under their own licences.

| Component | Version | Licence | How it is used |
| --- | --- | --- | --- |
| Qt 6 (Qt Core, Gui, Widgets, Network, platform and TLS plugins) | 6.7.3, `win64_mingw` | LGPL-3.0 / GPL-3.0 / commercial (Qt Company) | The shipped `Qt6*.dll` files and `platforms/qwindows.dll` are dynamically linked Qt libraries, copied from the official `aqtinstall` tree by the build. They are not modified. Qt's licence texts and the LGPL relinking terms apply to those files; see https://www.qt.io/licensing/open-source-lgpl-obligations |
| puff (zlib) | vendored in `cpp/Nebula/third_party/puff.c`, `puff.h` | zlib licence (Mark Adler) | A small inflation implementation for the ZIP reader in `Nebula.Network.dll`; the original notice is in the vendored files |
| GCC runtime for mingw-w64 (`libstdc++-6.dll`, `libgcc_s_seh-1.dll`, `libwinpthread-1.dll`) | the cross compiler package built by the CI image | GPL-3.0 with the GCC Runtime Library Exception | Copied beside `Nebula.exe` by the build; the exception permits distributing binaries compiled with GCC |
| Microsoft Windows components (WinHTTP, WebView2 on the installer's side) | the player's Windows | Microsoft software licence | Used from the operating system, not redistributed by this repository |

`puff` is the only third-party source vendored into this repository. Qt and the
GCC runtime are downloaded by CI at build time and are not committed here.
No other third-party library is bundled.
