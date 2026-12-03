> **Where the Go file names below live.** This document was written for the Go
> and Wails implementation, which is now kept, unchanged, in
> [Nebula-Launcher-Legacy](https://github.com/artem205455/Nebula-Launcher-Legacy).
> Every `internal/...` path here refers to that repository, and so does the Go
> test named at the end: it proved the legacy launcher's behaviour, not this
> one's. The supported and tested Windows versions it states are the ones this
> C++ launcher targets too.


# Platform support

## Supported

* Windows 10 x64
* Windows 11 x64

## Tested

* Windows 11 x64 only

There is no test result for Windows 10 x64 or for any 32-bit system.

## Why Windows 10 x86 is not supported

The launcher is a Wails v2 application. Wails v2's documented Windows build
targets are `windows/amd64` and `windows/arm64`; there is no `windows/386`. This
is not a missing build flag in this repository, and supporting it would require
replacing the GUI stack.

Two more mandatory pieces are x64-only in this product:

* **Java 8.** `internal/config.AdoptiumAPI` asks Adoptium for
  `architecture=x64&image_type=jre&os=windows`. The launcher does not download
  an x86 JRE. `internal/java.Validate` records the JVM bitness from
  `java -version`, and `Discover` refuses a JVM that reports `32-Bit`.
* **Heap size.** `settings.DefaultMemoryMB` is 2048, and `internal/mc/build.go`
  passes `-Xmx2048M -Xms512M`. A 32-bit JVM has a much smaller native address
  space and typically fails with "Could not reserve enough space for object
  heap". The launcher refuses the 32-bit JVM before this happens.

Minecraft 1.8.9 and Forge 11.15.1.2318 do run on Java 8, and the game's LWJGL
2 natives are selected by `internal/mc/platform.go` using the process
architecture. The mod itself (`Nebula-Client`) is Java bytecode with no native
code of its own, but the launcher that installs and starts it cannot run on a
32-bit Windows system, so the product does not support one.

## Program Files and WOW64

The installer, not this launcher, chooses the install folder. On 64-bit Windows
a 32-bit process sees redirected paths under `Program Files (x86)` through
WOW64; the installer detects both `ProgramFiles` and `ProgramFiles(x86)`.
Those paths do not make an unsupported 32-bit build runnable.

The launcher keeps its settings in `%LOCALAPPDATA%\Nebula` and its managed Java
runtime under that same data folder (`%LOCALAPPDATA%\Nebula\runtime\<package>`),
never in the install folder, so per-user installs do not need `Program Files`
write access and a launcher update never touches a runtime.

## Guardrails

* `internal/platform` refuses a hand-built `windows/386` launcher at startup.
  The shipped build is `windows/amd64`, which Windows itself will not start on
  a 32-bit-only system.
* `internal/java` refuses a JVM that reports `32-Bit`, even if the launcher
  process itself is x64. A user-supplied `javaPath` cannot bypass this.
* Component updates keep the same constraints: the launcher downloads x64 Java
  and the verified client package, and the installer checks the launcher PE
  architecture before committing an update.

## Testing boundary

Only Windows 11 x64 was available for manual testing. The Go tests prove the
architecture policy and bitness predicate with fixtures; they cannot prove real
Windows GUI or game behaviour. Java 8 and Gradle 2.14.1 are required to build
the client that this launcher installs; a newer JDK cannot compile 1.8.9's
mappings.
