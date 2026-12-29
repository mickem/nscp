# Building NSClient++ on Windows

This is a sample instruction for building NSClient++ on Windows.
I always recommend to use the Pipelines in GitHub Actions to build the project.
But if you want to run locally this is a good starting place.
This will setup all libraries and tools required to build x64 version and only release artifacts.
If you want to produce debug builds and/or w32 some adjustments will be required.

## TOC

* [Prerequisites](#prerequisites)
* [Dependencies](#dependencies)
* [Build options](#build-options)
* [x64 version (dynamic runtime)](#x64-version-dynamic-runtime)
* [Win32 version (static link)](#win32-version-static-link)
* [Linux version](#linux-version)
* [macOS version](#macos-version)
* [Running tests](#running-tests)

## Prerequisites

You need the following tools installed on your machine and in your path:

* Visual Studio 2022 (Community Edition is fine)
    * In addition, you need to enable the following components in the installer:
        * Microsoft.VisualStudio.Component.VC.v141.x86.x64 (the v141 toolset)
        * Microsoft.VisualStudio.Component.VC.v141.ATL
        * Microsoft.VisualStudio.Component.WinXP (only for the XP-compatible
          [Win32 static build](#win32-version-static-link))
* CMake
* 7zip
* Perl (I use strawberry perl)

### Compiler and toolset

The code is C++17. What matters is the MSVC **toolset**, not the Visual Studio
version: Visual Studio installs older toolsets as optional components, so the
v141 (Visual Studio 2017) compiler can be installed into Visual Studio 2017,
2019 or 2022. CI is pinned to the `windows-2022` runner image because the
newer Visual Studio 2026 image ships none of v141, v141_xp or the Windows 8.1
SDK. These are the toolsets the pipelines use:

| Build                                    | Toolset                        | `vcvarsall` version | Workflow                     |
|------------------------------------------|--------------------------------|---------------------|------------------------------|
| x64 / x86                                | `v141`                         | `14.1`              | `build-windows.yml`          |
| ARM64                                    | `v143` (v141 cannot target it) | `14.4`              | `build-windows.yml`          |
| Legacy XP (x86 / x64, static runtime)    | `v141_xp` + Windows 8.1 SDK    | `14.1`              | `build-windows-legacy.yml`   |

All of them use the `"Visual Studio 17"` (Visual Studio 2022) CMake generator.
Every dependency is built with the same toolset as the code that links it:
static libraries built with a newer toolset than the one linking them are not
supported. The instructions below cover x64 with `v141` and the XP-compatible
Win32 build with `v141_xp`; for ARM64 see `build-windows.yml`.

## Dependencies

NSClient++ links against a handful of third-party libraries. A few are
**required** — the build aborts at configure time without them — and the rest
are **optional**: when they are not found the build still succeeds and the
feature or module that needs them is silently disabled (see
[Build options](#build-options) for the toggles, and
[`build/docker/`](build/docker/README.md) for the images that validate each
"missing library" case).

On Linux almost everything comes from the distribution packages (see
[Linux version](#linux-version)); on Windows each library is downloaded and
built individually (see the per-library subsections under the Windows builds)
and its location is pointed to from `build.cmake`.

### Required

| Dependency                                                                                     | Used for                                     | Debian/Ubuntu package                           | Windows                                                      |
|------------------------------------------------------------------------------------------------|----------------------------------------------|-------------------------------------------------|--------------------------------------------------------------|
| C++17 toolchain                                                                                | compiling                                    | `build-essential`                               | Visual Studio 2022 (v141 toolset, see [Compiler and toolset](#compiler-and-toolset)) |
| CMake ≥ 3.10                                                                                   | build system                                 | `cmake`                                         | CMake                                                        |
| Boost (system, filesystem, thread, regex, date_time, program_options, chrono, json, container) | core runtime, filtering, JSON, threading     | `libboost-all-dev`                              | built from source                                            |
| Protocol Buffers (library + `protoc`)                                                          | every cross-module message                   | `libprotobuf-dev`, `protobuf-compiler`          | built from source                                            |
| Python 3 **interpreter** + Jinja2                                                              | build-time protobuf / module code generation | `python3`, `python3-protobuf`, `python3-jinja2` | on `PATH` (+ `pip install -r build/python/requirements.txt`) |

The Python *interpreter* is a build tool (it generates each module's glue code
during the build, via a Jinja2 template), so it is always required even though
the Python *runtime libraries* are optional (see below). The full Python tool
set is pinned in `build/python/requirements.txt`.

### Optional

| Dependency                             | Enables                                                   | Debian/Ubuntu package                            | Disabled when absent                                                                         |
|----------------------------------------|-----------------------------------------------------------|--------------------------------------------------|----------------------------------------------------------------------------------------------|
| OpenSSL                                | TLS for NRPE/NSCA/check_mk/native protocol + HTTPS client | `libssl-dev`                                     | TLS features; `SMTPClient` + `NSCANgClient` modules. **Required for the Beast web backend.** |
| Crypto++                               | NSCA payload encryption                                   | `libcrypto++-dev`                                | NSCA encryption                                                                              |
| libzip (Linux/macOS) / miniz (Windows) | reading `.zip` plugin archives                            | `libzip-dev`                                     | ZIP support (`NSCP_ZIP_BACKEND=none`); `.zip` plugins won't load                             |
| Lua (system or bundled source)         | scripting                                                 | `liblua5.4-dev`                                  | `LUAScript`, `CheckMKClient`, `CheckMKServer` modules                                        |
| TinyXML2                               | NRDP XML payloads                                         | `libtinyxml2-dev`                                | `NRDPClient` module                                                                          |
| SQLite ≥ 3.24 (system, or the amalgamation on Windows via `SQLITE_SOURCE_DIR`) | the database behind the core's stored state | `libsqlite3-dev` | Not dropped automatically: the build stops unless `-DNSCP_WITH_SQLITE=OFF` is passed. The core then keeps its state in a file, as it did before, without the features that need a database (see [Building without SQLite](#building-without-sqlite)). |
| Python 3 dev libs + Boost.Python       | embedding CPython                                         | `python3.12-dev` (+ Boost built `--with-python`) | `PythonScript` module                                                                        |
| Google Test                            | unit tests                                                | bundled via FetchContent (or `libgmock-dev`)     | unit tests (also toggled by `NSCP_BUILD_TESTS`)                                              |
| Mongoose                               | web / REST server (mongoose backend)                      | vendored source (`MONGOOSE_SOURCE_DIR`)          | only needed when `NSCP_WEB_BACKEND=mongoose` (the default); not needed with `beast`          |
| MariaDB Connector/C                    | MySQL / MariaDB / Percona checks                          | `libmariadb-dev` (RHEL: `mariadb-connector-c-devel`) | `CheckMySQL` module                                                                      |
| `check_nsclient`                       | stand-alone check plugin bundled with the packages        | prebuilt binary from [mickem/check_nsclient](https://github.com/mickem/check_nsclient/releases) (version pinned in `.check_nsclient_version`) | bundled `check_nsclient` (skip with `-DCHECK_NSCLIENT_MISSING=TRUE`) |
| .NET SDK (8.0+)                        | managed .NET plugin API (`NSCP.Core.dll`) + C# sample     | `dotnet-sdk-8.0`                                 | `modules/dotnet` (the native `DotnetPlugins` module still builds; skip with `-DNSCP_DOTNET=OFF`). The managed build restores `Google.Protobuf` from nuget.org; offline builds point it at a local package folder with `-DNSCP_DOTNET_PACKAGE_SOURCE=<dir>` or skip the restore with `-DNSCP_DOTNET_NO_RESTORE=ON` (packages already in `$NUGET_PACKAGES`), or pass `-DNSCP_DOTNET=OFF`. `-DNSCP_DOTNET_PROTOBUF_VERSION=` picks the runtime version. The C# sample is built into `modules/dotnet` for the tests but is not installed or packaged. |

#### Building without SQLite

SQLite is on by default and, unlike the other optional libraries, is not dropped
when it is missing: it decides how the agent keeps what modules store (log and
event log bookmarks, disk trends, web sessions), so a build has to choose.
`-DNSCP_WITH_SQLITE=OFF` builds without it, for a platform that has no SQLite or
a package that must not depend on one. The store is then `nsclient.db`, a file
read at start and written at shutdown, as in versions before the SQLite store:
state stored since the last start is lost when the agent is killed, stored
entries never expire and no times are recorded, and `nscp storage` works on it
only with the service stopped. See
[The file store](docs/docs/concepts/storage.md#the-file-store). Code tells the two apart with `NSCP_HAVE_SQLITE`, which linking the
`nscp_sqlite` target defines; in an `OFF` build the target exists and is empty.

A few additional Linux packages are pulled in for packaging and supporting
libraries: `pkg-config`, `libffi-dev`, `libdbus-1-dev` and `rpm` (the last one
only for building `.rpm` packages).

## Build options

These are passed on the `cmake` command line (`-DNAME=VALUE`) or set in a
`build.cmake` file. On Linux they go on the command line; on Windows they go in
`build.cmake` (auto-included when found at the repository root, or point at it
with `-DNSCP_CMAKE_CONFIG=<file>`).

### General

| Option                      | Default          | Description                                                                                                                                                              |
|-----------------------------|------------------|--------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| `BUILD_VERSION`             | —                | Version string baked into the binaries and installer (normally derived from git).                                                                                        |
| `CMAKE_BUILD_TYPE`          | `RelWithDebInfo` | `Release` / `Debug` / `RelWithDebInfo` / `MinSizeRel`.                                                                                                                   |
| `NSCP_BUILD_TESTS`          | `ON`             | Build the C++ unit tests. `OFF` skips the tests, the `tests/` subdirectory and the bundled googletest download — use it to build the daemon without a test toolchain.    |
| `NSCP_WITH_SQLITE`          | `ON`             | Keep the core's stored state in an SQLite database (needs SQLite ≥ 3.24). `OFF` keeps it in the older `nsclient.db` file; see [Building without SQLite](#building-without-sqlite). |
| `NSCP_WEB_BACKEND`          | `mongoose`       | HTTP/REST backend for `WEBServer`: `mongoose` (needs the vendored Mongoose source) or `beast` (header-only, **requires OpenSSL**). The Linux package builds use `beast`. |
| `NSCP_BOOST_PYTHON_VERSION` | —                | Boost.Python component matching your Python, e.g. `python311`, `python312`, `python313`. Only relevant when building `PythonScript`.                                     |
| `NSCP_SANITIZE`             | `off`            | Comma-separated sanitizer list for gcc/clang on Linux: `address`, `undefined`, `address,undefined`, `thread`. See `tools/sanitizers/run.sh`.                             |
| `NSCP_COVERAGE`             | `OFF`            | Instrument every target with gcov counters (gcc/clang on Linux) so ctest and the `tests/` suite can be turned into a coverage report. See `tools/coverage/run.sh`.      |
| `NSCP_BUILD_DOCS_HTML`      | `ON` on Windows, `OFF` elsewhere | Build the mkdocs HTML site as part of the default target. Only the Windows installer ships the site; elsewhere build it on demand with `cmake --build . --target build_docs_html`. |
| `USE_STATIC_RUNTIME`        | `OFF`            | Link the C/C++ runtime statically (used by the Win32 static build).                                                                                                      |
| `USE_SYSTEMD`               | `ON` (Linux)     | Install systemd service files in the package.                                                                                                                            |
| `USE_INITD`                 | `OFF` (Linux)    | Install legacy init.d scripts in the package.                                                                                                                            |
| `CHECK_NSCLIENT_LOCATION`   | —                | Directory holding the prebuilt `check_nsclient` binary to bundle (see [Download the check_nsclient plugin](#download-the-check_nsclient-plugin)).                       |
| `CHECK_NSCLIENT_MISSING`    | unset            | Set `TRUE` to skip bundling `check_nsclient` (no download required).                                                                                                     |
| `NSCP_CMAKE_CONFIG`         | —                | Path (relative to the source or binary dir) to a custom `build.cmake`-style config to include.                                                                           |

The reference documentation (`docs/docs/reference/`) is generated, in three
steps, from the modules themselves: `extract_doc_sources` runs
`build/python/docs_extract.py` inside the freshly built `nscp` and rewrites
the current platform's slice of `docs/reference/*.yaml` (Windows, Linux and
macOS each have one, and only the platform that built the modules can refresh
its own); `build/python/docs_merge.py` folds the slices of several such runs
into one tree; and `generate_doc_sources` runs `build/python/docs_generate.py`
to render the Markdown from the YAML, which needs no `nscp` at all. Neither
target is part of the default build. The *Update reference docs* workflow
(`.github/workflows/update-docs.yml`, run it from the Actions tab) does all of
this on a Windows, a Linux and a macOS runner and opens a pull request with
the result.

### Dependency locations

Mainly needed on Windows (and any time a library is not in a default search
path); on Linux the system packages are found automatically.

| Variable                                       | Points at                                         |
|------------------------------------------------|---------------------------------------------------|
| `BOOST_ROOT` / `BOOST_LIBRARYDIR`              | Boost headers / compiled libraries                |
| `Boost_USE_STATIC_RUNTIME`                     | link Boost against the static runtime             |
| `OPENSSL_ROOT_DIR` / `OPENSSL_USE_STATIC_LIBS` | OpenSSL install / static linking (see below)      |
| `PROTOBUF_LIBRARYDIR`                          | compiled Protocol Buffers libraries               |
| `CRYPTOPP_ROOT`                                | Crypto++ build directory                          |
| `LUA_SOURCE_DIR`                               | unpacked Lua source (built from source)           |
| `TINY_XML2_SOURCE_DIR`                         | unpacked TinyXML2 source                          |
| `MONGOOSE_SOURCE_DIR`                          | unpacked Mongoose source (mongoose backend)       |
| `MINIZ_INCLUDE_DIR`                            | unpacked miniz source (Windows ZIP backend)       |
| `SQLITE_SOURCE_DIR`                            | unpacked SQLite amalgamation (Windows)            |
| `MARIADB_ROOT_DIR`                             | MariaDB Connector/C install tree (`CheckMySQL`)   |
| `DEPENDENCIES_FOLDER`                          | base folder several of the above are derived from |

### Selecting individual modules

Each module under `modules/`, `clients/` and (on Windows) `tools/` is exposed
as a `BUILD_MODULE_<Name>` CMake option that defaults to `ON`. Pass
`-DBUILD_MODULE_<Name>=OFF` to exclude a module from the build, for example:

```bash
cmake $SOURCE_ROOT \
    -DBUILD_MODULE_WEBServer=OFF \
    -DBUILD_MODULE_NSClientServer=OFF
```

The module is still discovered (the build uses globbing) but its
`add_subdirectory()` is skipped, so it produces no binary and links nothing in.
The configure log marks it with the reason, alongside modules that are skipped
for platform reasons:

```
-- Adding all: Modules
--  - CheckDisk: Disabled (-DBUILD_MODULE_CheckDisk=OFF)
--  - NSClientServer: Skipped
--  - WEBServer: Disabled (-DBUILD_MODULE_WEBServer=OFF)
```

The flag can only opt out: setting `BUILD_MODULE_<Name>=ON` does **not**
override a module that is unsupported on the current platform (e.g.
`NSClientServer` on Linux). The exact module names are the directory names
under `modules/` / `clients/` / `tools/`. Options are cached, so they persist
across reconfigures until explicitly flipped back to `ON`.

## x64 version (dynamic runtime)

### Environment

To make things smooth we will define a few environment variables we can use:

```commandline
set SOURCE_ROOT=FOLDER WHERE YOU CLONED THE GIT REPO
set BUILD_FOLDER=WHERE TO BUILD EVERYTHING, NORMALLY AN EMPTY FOLDER
set NSCP_VERSION=NORMALLY READ FROM GIT
# Set up the v141 (14.1) toolset environment, the one the x64 release build uses
"C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvarsall.bat" x64 -vcvars_ver=14.1
mkdir %BUILD_FOLDER%
mkdir %BUILD_FOLDER%\nscp
```

### Libraries

#### Open SSL

Run the following commands in the command prompt set up under Environment above (x64, v141):

```commandline
SET OPENSSL_VERSION=3.5.10
cd %BUILD_FOLDER%
curl -L https://github.com/openssl/openssl/releases/download/openssl-%OPENSSL_VERSION%/openssl-%OPENSSL_VERSION%.tar.gz --output openssl-%OPENSSL_VERSION%.tar.gz
7z x openssl-%OPENSSL_VERSION%.tar.gz
7z x openssl-%OPENSSL_VERSION%.tar

cd %BUILD_FOLDER%\openssl-%OPENSSL_VERSION%
perl Configure VC-WIN64A no-asm shared
nmake
```

`shared` builds OpenSSL as DLLs: `libcrypto-3-x64.dll` and `libssl-3-x64.dll`
with the import libraries `libcrypto.lib` / `libssl.lib`. NSClient++ links
the import libraries and ships the two DLLs next to `nscp.exe`, the same way
it ships `nscp_net.dll` and the Boost DLLs, instead of linking a private
OpenSSL into every module.

The installer library needs a second, static build. It runs inside `msiexec`
before anything is installed, so it links OpenSSL and the C runtime
statically, and the `libcrypto_static.lib` / `libssl_static.lib` a shared
build leaves behind are compiled against the DLL runtime and do not link into
it. Unpack the same tarball a second time into its own folder:

```commandline
cd %BUILD_FOLDER%
7z x openssl-%OPENSSL_VERSION%.tar -oopenssl-static-tmp
move openssl-static-tmp\openssl-%OPENSSL_VERSION% openssl-%OPENSSL_VERSION%-static
rmdir openssl-static-tmp
cd openssl-%OPENSSL_VERSION%-static
perl Configure VC-WIN64A no-asm no-shared -MT
nmake
```

#### Boost

Run the following commands in the command prompt set up under Environment above (x64, v141):

```commandline
SET BOOST_VERSION=1.86.0
SET BOOST_VERSION_=%BOOST_VERSION:.=_%
cd %BUILD_FOLDER%
curl -L https://archives.boost.io/release/%BOOST_VERSION%/source/boost_%BOOST_VERSION_%.tar.gz --output boost.tar.gz
7z x -y boost.tar.gz
7z x -y boost.tar
xcopy boost_%BOOST_VERSION_% boost_%BOOST_VERSION_%_static /E /I

cd %BUILD_FOLDER%\boost_%BOOST_VERSION_%
call bootstrap.bat vc141
b2.exe --layout=system address-model=64 toolset=msvc-14.1 variant=release link=shared runtime-link=shared warnings=off -d0 --with-system --with-filesystem --with-thread --with-regex --with-date_time --with-program_options --with-python --with-chrono --with-json --with-container

cd %BUILD_FOLDER%\boost_%BOOST_VERSION_%_static
call bootstrap.bat vc141
b2.exe --layout=system address-model=64 toolset=msvc-14.1 variant=release link=static runtime-link=static warnings=off define=BOOST_NO_CXX17_HDR_SHARED_MUTEX -d0 --with-system --with-filesystem
```

#### Build Proto-buf

```commandline
SET PROTOBUF_VERSION=21.12
cd %BUILD_FOLDER%
curl -L https://github.com/protocolbuffers/protobuf/releases/download/v%PROTOBUF_VERSION%/protobuf-all-%PROTOBUF_VERSION%.zip --output protobuf.zip
7z x protobuf.zip
cd %BUILD_FOLDER%\protobuf-%PROTOBUF_VERSION%
mkdir build
cd %BUILD_FOLDER%\protobuf-%PROTOBUF_VERSION%\build
cmake -DBUILD_SHARED_LIBS=TRUE -G "Visual Studio 17" -T v141 -A x64 ..

msbuild libprotobuf.vcxproj /p:Configuration=Release /p:Platform=x64
msbuild libprotobuf.vcxproj /p:Configuration=Debug /p:Platform=x64
msbuild libprotoc.vcxproj /p:Configuration=Release /p:Platform=x64
msbuild protoc.vcxproj /p:Configuration=Release /p:Platform=x64
msbuild libprotobuf-lite.vcxproj /p:Configuration=Release /p:Platform=x64
msbuild libprotobuf-lite.vcxproj /p:Configuration=Debug /p:Platform=x64
msbuild libprotobuf.vcxproj /p:Configuration=Debug /p:Platform=x64
```

#### Build Crypto++

```commandline
set CRYPTOPP_VERSION=890
set CRYPTOPP_VERSION_=8_9_0
cd %BUILD_FOLDER%
set SOURCE_ROOT=<where you cloned the repository>
curl -L https://github.com/weidai11/cryptopp/releases/download/CRYPTOPP_%CRYPTOPP_VERSION_%/cryptopp%CRYPTOPP_VERSION%.zip --output cryptopp.zip
mkdir CRYPTOPP_%CRYPTOPP_VERSION_%
cd %BUILD_FOLDER%\CRYPTOPP_%CRYPTOPP_VERSION_%
7z x ..\cryptopp.zip

python %SOURCE_ROOT%/build/python/msdev-to-dynamic.py cryptlib.vcxproj
msbuild cryptlib.vcxproj /p:Configuration=Release /p:Platform=x64 /p:PlatformToolset=v141
msbuild cryptdll.vcxproj /p:Configuration=Release /p:Platform=x64 /p:PlatformToolset=v141
msbuild cryptlib.vcxproj /p:Configuration=Debug /p:Platform=x64 /p:PlatformToolset=v141
msbuild cryptdll.vcxproj /p:Configuration=Debug /p:Platform=x64 /p:PlatformToolset=v141
```

#### Download Lua

Lua does not require building instead we need to download and configure where the build system can find it.

```commandline
SET LUA_VERSION=5.4.7
cd %BUILD_FOLDER%
curl -L https://www.lua.org/ftp/lua-%LUA_VERSION%.tar.gz --output lua.tar.gz
7z x lua.tar.gz
7z x lua.tar
del lua.tar
del lua.tar.gz
```

#### Download TinyXML-2

TinyXML2 does not require building instead we need to download and configure where the build system can find it.

```commandline
SET TINY_XML2_VERSION=10.1.0
cd %BUILD_FOLDER%
curl -L https://github.com/leethomason/tinyxml2/archive/refs/tags/%TINY_XML2_VERSION%.zip --output tinyxml.zip
7z x tinyxml.zip
del tinyxml.zip
```

#### Download Mongoose

Mongoose does not require building instead we need to download and configure where the build system can find it.

```commandline
SET MONGOOSE_VERSION=7.24
cd %BUILD_FOLDER%
curl -L https://github.com/cesanta/mongoose/archive/refs/tags/%MONGOOSE_VERSION%.zip --output mongoose-%MONGOOSE_VERSION%.zip
7z x mongoose-%MONGOOSE_VERSION%.zip
del mongoose-%MONGOOSE_VERSION%.zip
```

#### Download Miniz

Miniz does not require building instead we need to download and configure where the build system can find it.

```commandline
SET MINIZ_VERSION=3.1.1
cd %BUILD_FOLDER%
curl -L https://github.com/richgel999/miniz/releases/download/%MINIZ_VERSION%/miniz-%MINIZ_VERSION%.zip --output miniz.zip
mkdir miniz-%MINIZ_VERSION%
7z x miniz.zip -ominiz-%MINIZ_VERSION%
del miniz.zip
```

#### Download SQLite

SQLite does not require building either: the build compiles the amalgamation, the whole library as one `sqlite3.c`.
sqlite.org names the archive by a number rather than the version (3.55.0 is `3550000`) and files it under the year it
was released in.

```commandline
SET SQLITE_NUMBER=3550000
SET SQLITE_YEAR=2026
cd %BUILD_FOLDER%
curl -L https://www.sqlite.org/%SQLITE_YEAR%/sqlite-amalgamation-%SQLITE_NUMBER%.zip --output sqlite.zip
7z x sqlite.zip
del sqlite.zip
```


#### Build MariaDB Connector/C

The client library the `CheckMySQL` module links against. It is optional: without
it the module is skipped (with a reason) at configure time and everything else
builds as usual.

There are prebuilt Windows installers on mariadb.com, but building from source is
what CI does and what these instructions cover - it is the only way to get an
ARM64 build, and it lets us fold the authentication plugins into the library:

```commandline
SET MARIADB_CONNECTOR_VERSION=3.4.9
cd %BUILD_FOLDER%
curl -L https://github.com/mariadb-corporation/mariadb-connector-c/archive/refs/tags/v%MARIADB_CONNECTOR_VERSION%.tar.gz --output connector-c.tar.gz
7z x connector-c.tar.gz
7z x connector-c.tar
del connector-c.tar connector-c.tar.gz

cd %BUILD_FOLDER%\mariadb-connector-c-%MARIADB_CONNECTOR_VERSION%
cmake -S . -B build -G "Visual Studio 17" -A x64 -T v141 ^
  -DCMAKE_INSTALL_PREFIX=%BUILD_FOLDER%\mariadb-connector-c-%MARIADB_CONNECTOR_VERSION%\install ^
  -DWITH_UNIT_TESTS=OFF -DWITH_SSL=SCHANNEL -DWITH_EXTERNAL_ZLIB=OFF ^
  -DCLIENT_PLUGIN_CACHING_SHA2_PASSWORD=STATIC -DCLIENT_PLUGIN_SHA256_PASSWORD=STATIC ^
  -DCLIENT_PLUGIN_DIALOG=STATIC -DCLIENT_PLUGIN_CLIENT_ED25519=STATIC ^
  -DCLIENT_PLUGIN_MYSQL_CLEAR_PASSWORD=STATIC -DCLIENT_PLUGIN_AUTH_GSSAPI_CLIENT=OFF
cmake --build build --config Release
cmake --install build --config Release
```

`MARIADB_ROOT_DIR` then points at the `install` folder, which holds
`include/mariadb`, `lib/mariadb/libmariadb.lib` and `lib/mariadb/libmariadb.dll`.

Two of those options matter more than they look:

- **`WITH_SSL=SCHANNEL`** puts the connector on the platform TLS stack. The
  alternative (`OPENSSL`) links a second OpenSSL beside the one NSClient++
  already ships.
- **The `..._STATIC` plugin options** compile the authentication plugins into
  `libmariadb.dll`. By default they are separate DLLs loaded from a plugin
  directory baked in at compile time - a path that does not exist on a target
  machine. MySQL 8 accounts default to `caching_sha2_password`, which is one of
  those plugins, so a stock MySQL 8 server would be unreachable without either
  this or an explicit `plugin-dir=` on every check.

`libmariadb.dll` is a runtime dependency of `CheckMySQL.dll`, and the build copies
it next to `nscp.exe` for you. It has to live there rather than in `modules\`:
the plugin loader calls `LoadLibrary` with a full path, and Windows resolves that
module's own imports against the *application* directory - never against the
folder the module itself was loaded from.

In the MSI the two travel together as their own feature, `MySQLPlugin` ("MySQL
Support"), installed by default and removable with `REMOVE=MySQLPlugin` on a
silent install. It is separate from `CheckPlugins` because it is the one check
module that pulls in a third-party runtime library. The feature only exists in
the dynamic-runtime builds; the static XP installer below has no connector and
leaves `CheckMySQL` out entirely.

### Build installer library

```commandline
cd %BUILD_FOLDER%
mkdir installer_lib
cd installer_lib 
cmake %SOURCE_ROOT%/installer_lib -T v141 -G "Visual Studio 17" -A x64 -DBOOST_ROOT=%BUILD_FOLDER%\boost_%BOOST_VERSION_%_static -DBOOST_LIBRARYDIR=%BUILD_FOLDER%\boost_%BOOST_VERSION_%_static/stage/lib -DOPENSSL_ROOT_DIR=%BUILD_FOLDER%\openssl-%OPENSSL_VERSION%-static -DBUILD_VERSION=%NSCP_VERSION% 
msbuild installer_lib.sln /p:Configuration=Release /p:Platform=x64
```

### Build google test

```commandline
cd %BUILD_FOLDER%
git clone --depth 1 --branch release-1.12.1 https://github.com/google/googletest.git
cd googletest
cmake -S . -B build -DCMAKE_INSTALL_PREFIX="C:/src/build/googletest/install" -DBUILD_SHARED_LIBS=ON -T v141
cmake --build build --config Release --target install
copy install\bin\*.dll %BUILD_FOLDER%\nscp
```

### Configure CMake

Create a file called `build.cmake` adding the paths to the above tools and libraries.

```cmake
SET(USE_STATIC_RUNTIME FALSE)
set(Boost_USE_STATIC_RUNTIME ON)
SET(BOOST_ROOT "BUILD_FOLDER/boost_VERSION")
SET(NSCP_BOOST_PYTHON_VERSION "python311")
SET(BOOST_LIBRARYDIR "BUILD_FOLDER/boost_VERSION/stage/lib")
SET(PROTOBUF_LIBRARYDIR "BUILD_FOLDER/protobuf-VERSION/build/Release")
SET(OPENSSL_USE_STATIC_LIBS FALSE)
SET(OPENSSL_ROOT_DIR "BUILD_FOLDER/openssl-VERSION")
SET(LUA_SOURCE_DIR "BUILD_FOLDER/lua-VERSION/src")
SET(CRYPTOPP_ROOT "BUILD_FOLDER/CRYPTOPP_VERSION")
SET(TINY_XML2_SOURCE_DIR "BUILD_FOLDER/tinyxml2-VERSION")
SET(MONGOOSE_SOURCE_DIR "BUILD_FOLDER/mongoose-VERSION")
SET(MINIZ_INCLUDE_DIR "BUILD_FOLDER/miniz-VERSION")
SET(SQLITE_SOURCE_DIR "BUILD_FOLDER/sqlite-amalgamation-NUMBER")
SET(MARIADB_ROOT_DIR "BUILD_FOLDER/mariadb-connector-c-VERSION/install")
```

> `OPENSSL_USE_STATIC_LIBS FALSE` links the OpenSSL import libraries; cmake
> then copies `libcrypto-3-x64.dll` and `libssl-3-x64.dll` into the build
> folder (it reports `OpenSSL is shipped as ...`), and the zip and the MSI pick
> them up from there. `TRUE` with a `no-shared` OpenSSL tree links it into
> every module instead and ships no DLL; that is how the Win32 static build
> below works.

> `FindMariaDB` caches what it resolves, so pointing `MARIADB_ROOT_DIR` at a
> different tree later has no effect until the stale entries are dropped:
> `cmake <build-dir> -U MARIADB_INCLUDE_DIR -U MARIADB_LIBRARY -U MARIADB_DLL`.

### Build NSClient++

```commandline
cd %BUILD_FOLDER%
mkdir nscp
cd nscp
cmake %SOURCE_ROOT% -T v141 -G "Visual Studio 17" -A x64 -DBUILD_VERSION=%NSCP_VERSION%
msbuild nscp.sln /p:Configuration=Release /p:Platform=x64
```

## Win32 version (static link)

This is the XP-compatible build the legacy packages are made with
(`build-windows-legacy.yml`): the `v141_xp` toolset, the Windows 8.1 SDK and a
statically linked runtime. The regular x86 release package is built like the
x64 one above, with `v141` and `-A Win32`.

### Environment

To make things smooth we will define a few environment variables we can use:

```commandline
set SOURCE_ROOT=FOLDER WHERE YOU CLONED THE GIT REPO
set BUILD_FOLDER=WHERE TO BUILD EVERYTHING, NORMALLY AN EMPTY FOLDER
set NSCP_VERSION=NORMALLY READ FROM GIT
# Set up the v141 (14.1) toolset environment; the build itself targets v141_xp, the XP-compatible variant
"C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvarsall.bat" x86 -vcvars_ver=14.1
```

### Libraries

#### Open SSL

Run the following commands in the command prompt set up under Environment above (x86, v141_xp):

```commandline
SET OPENSSL_VERSION=3.5.10
cd %BUILD_FOLDER%
curl -L https://github.com/openssl/openssl/releases/download/openssl-%OPENSSL_VERSION%/openssl-%OPENSSL_VERSION%.tar.gz --output openssl-%OPENSSL_VERSION%.tar.gz
7z x openssl-%OPENSSL_VERSION%.tar.gz
7z x openssl-%OPENSSL_VERSION%.tar

cd %BUILD_FOLDER%\openssl-%OPENSSL_VERSION%
perl Configure VC-WIN32 no-asm no-shared -D_WIN32_WINNT=0x0501
nmake
cd ..
```

#### Boost

Run the following commands in the command prompt set up under Environment above (x86, v141_xp):

```commandline
SET BOOST_VERSION=1.83.0
SET BOOST_VERSION_=%BOOST_VERSION:.=_%
cd %BUILD_FOLDER%
curl -L https://archives.boost.io/release/%BOOST_VERSION%/source/boost_%BOOST_VERSION_%.tar.gz --output boost.tar.gz
7z x -y boost.tar.gz
7z x -y boost.tar
xcopy boost_%BOOST_VERSION_% boost_%BOOST_VERSION_%_static /E /I

cd %BUILD_FOLDER%\boost_%BOOST_VERSION_%_static
call bootstrap.bat
b2.exe --layout=system address-model=32 toolset=msvc-14.1 variant=release link=static runtime-link=static warnings=off define=BOOST_USE_WINAPI_VERSION=0x501 define=BOOST_NO_CXX17_HDR_SHARED_MUTEX -d0 --with-system --with-filesystem --with-thread --with-regex --with-date_time --with-program_options --with-python --with-chrono --with-json --with-container
cd ..
```

#### Build Proto-buf

```commandline
SET PROTOBUF_VERSION=21.12
cd %BUILD_FOLDER%
curl -L https://github.com/protocolbuffers/protobuf/releases/download/v%PROTOBUF_VERSION%/protobuf-all-%PROTOBUF_VERSION%.zip --output protobuf.zip
7z x protobuf.zip
cd protobuf-%PROTOBUF_VERSION%
mkdir build
cd %BUILD_FOLDER%\protobuf-%PROTOBUF_VERSION%\build
cmake -DBUILD_SHARED_LIBS=FALSE -G "Visual Studio 17" -T v141_xp -A Win32 ..

msbuild libprotobuf.vcxproj /p:Configuration=Release /p:Platform=Win32 /p:PlatformToolset=v141_xp /p:AdditionalOptions="/DGOOGLE_PROTOBUF_SUPPORT_WINDOWS_XP %(AdditionalOptions)"
msbuild libprotoc.vcxproj /p:Configuration=Release /p:Platform=Win32 /p:PlatformToolset=v141_xp
msbuild protoc.vcxproj /p:Configuration=Release /p:Platform=Win32 /p:PlatformToolset=v141_xp
msbuild libprotobuf-lite.vcxproj /p:Configuration=Release /p:Platform=Win32 /p:PlatformToolset=v141_xp
msbuild libprotobuf-lite.vcxproj /p:Configuration=Debug /p:Platform=Win32 /p:PlatformToolset=v141_xp
msbuild libprotobuf.vcxproj /p:Configuration=Debug /p:Platform=Win32 /p:PlatformToolset=v141_xp
```

#### Build Crypto++

```commandline
set CRYPTOPP_VERSION=890
set CRYPTOPP_VERSION_=8_9_0
cd %BUILD_FOLDER%
curl -L https://github.com/weidai11/cryptopp/releases/download/CRYPTOPP_%CRYPTOPP_VERSION_%/cryptopp%CRYPTOPP_VERSION%.zip --output cryptopp.zip
mkdir CRYPTOPP_%CRYPTOPP_VERSION_%
cd CRYPTOPP_%CRYPTOPP_VERSION_%
7z x ..\cryptopp.zip

msbuild cryptlib.vcxproj /p:Configuration=Release /p:Platform=Win32 /p:PlatformToolset=v141_xp
msbuild cryptdll.vcxproj /p:Configuration=Release /p:Platform=Win32 /p:PlatformToolset=v141_xp
```

#### Download Lua

Lua does not require building instead we need to download and configure where the build system can find it.

```commandline
SET LUA_VERSION=5.4.7
cd %BUILD_FOLDER%
curl -L https://www.lua.org/ftp/lua-%LUA_VERSION%.tar.gz --output lua.tar.gz
7z x lua.tar.gz
7z x lua.tar
del lua.tar
del lua.tar.gz
```

#### Download TinyXML-2

TinyXML2 does not require building instead we need to download and configure where the build system can find it.

```commandline
SET TINY_XML2_VERSION=10.1.0
cd %BUILD_FOLDER%
curl -L https://github.com/leethomason/tinyxml2/archive/refs/tags/%TINY_XML2_VERSION%.zip --output tinyxml.zip
7z x tinyxml.zip
del tinyxml.zip
```

#### Download Miniz

Miniz does not require building instead we need to download and configure where the build system can find it.

```commandline
SET MINIZ_VERSION=3.1.1
cd %BUILD_FOLDER%
curl -L https://github.com/richgel999/miniz/releases/download/%MINIZ_VERSION%/miniz-%MINIZ_VERSION%.zip --output miniz.zip
mkdir miniz-%MINIZ_VERSION%
7z x miniz.zip -ominiz-%MINIZ_VERSION%
del miniz.zip
```

#### SQLite

The XP build does not use SQLite: pass `-DNSCP_WITH_SQLITE=OFF` (see [Building without SQLite](#building-without-sqlite)).
From 3.54.0 SQLite calls `GetTickCount64` and the SRW lock functions, which Windows XP does not have, and there is no
option to turn that off.

### Build installer library

```commandline
cd %BUILD_FOLDER%
mkdir installer_lib
cd installer_lib 
cmake %SOURCE_ROOT%/installer_lib -T v141_xp -G "Visual Studio 17" -A Win32 -DBOOST_ROOT=%BUILD_FOLDER%\boost_%BOOST_VERSION_%_static -DBOOST_LIBRARYDIR=%BUILD_FOLDER%\boost_%BOOST_VERSION_%_static/stage/lib -DOPENSSL_ROOT_DIR=%BUILD_FOLDER%\openssl-%OPENSSL_VERSION% -DBUILD_VERSION=%NSCP_VERSION% 
msbuild installer_lib.sln /p:Configuration=Release /p:Platform=Win32
```

### Build google test

```commandline
cd %BUILD_FOLDER%
git clone --depth 1 --branch release-1.12.1 https://github.com/google/googletest.git
cd googletest
cmake -S . -B build -DCMAKE_INSTALL_PREFIX="C:/src/build/googletest/install" -T v141_xp -A Win32
cmake --build build --config Release --target install
copy install\bin\*.dll %BUILD_FOLDER%\nscp
```

### Configure CMake

Create a file called `build.cmake` adding the paths to the above tools and libraries.

```cmake
SET(USE_STATIC_RUNTIME FALSE)
set(Boost_USE_STATIC_RUNTIME ON)
SET(NSCP_BOOST_PYTHON_VERSION "python311")
SET(BOOST_ROOT "BUILD_FOLDER/boost_VERSION_static")
SET(BOOST_LIBRARYDIR "BUILD_FOLDER/boost_VERSION_static/stage/lib")
SET(PROTOBUF_LIBRARYDIR "BUILD_FOLDER/protobuf-VERSION_static/build/Release")
SET(OPENSSL_USE_STATIC_LIBS TRUE)
SET(OPENSSL_ROOT_DIR "BUILD_FOLDER/openssl-VERSION")
SET(LUA_SOURCE_DIR "BUILD_FOLDER/lua-VERSION/src")
SET(CRYPTOPP_ROOT "BUILD_FOLDER/CRYPTOPP_VERSION")
SET(TINY_XML2_SOURCE_DIR "BUILD_FOLDER/tinyxml2-VERSION")
SET(MINIZ_INCLUDE_DIR "BUILD_FOLDER/miniz-VERSION")
```

### Build NSClient++

```commandline
cd %BUILD_FOLDER%
mkdir nscp
cd nscp
cmake %SOURCE_ROOT% -T v141_xp -G "Visual Studio 17" -A Win32 -DBUILD_VERSION=%NSCP_VERSION% -DNSCP_WITH_SQLITE=OFF
msbuild nscp.sln /p:Configuration=Release /p:Platform=Win32
```

## Linux version

### Install dependencies

```bash
sudo apt-get update
sudo apt-get install -y build-essential cmake libssl-dev libboost-all-dev libprotobuf-dev protobuf-compiler liblua5.4-dev libtinyxml2-dev libzip-dev libsqlite3-dev libmariadb-dev libffi-dev python3.12-dev python3-protobuf python3-jinja2 libdbus-1-dev pkg-config rpm libgmock-dev
```

`libmariadb-dev` (RHEL/Fedora: `mariadb-connector-c-devel`) is what the
`CheckMySQL` module builds against; it is found through the system prefixes, so
no `MARIADB_ROOT_DIR` is needed. Leave it out and the module is skipped with a
reason at configure time.

The build generates each module's glue code at build time with a Python script
that uses **Jinja2** (`python3-jinja2` above). The full set of Python build
tools — Jinja2 plus the optional docs (MkDocs) and Lua/Markdown protobuf
generators — is pinned in `build/python/requirements.txt`; install it with pip
if you also want those optional pieces (this is what CI does):

```bash
pip3 install -r build/python/requirements.txt
```

The `check_nsclient` plugin that the packages bundle is not built from this
tree; it is a prebuilt binary downloaded from its own repository (see
[Download the check_nsclient plugin](#download-the-check_nsclient-plugin)
below), so no Rust toolchain is needed.

### Download dependencies

To build NSClient++ we need to download a few dependencies which are linked to NSClient.
These can be placed anywhere but for this example we will place them in `~/dependencies`.

```bash
export DEPENDENCIES_FOLDER="${HOME}/dependencies"
mkdir -p $DEPENDENCIES_FOLDER
```

TinyXML2, the zip backend (libzip) and SQLite are installed via the apt step above
(`libtinyxml2-dev`, `libzip-dev`, `libsqlite3-dev`). No download required on Linux.

Mongoose is not needed on Linux **when building with the Beast backend**
(`NSCP_WEB_BACKEND=beast`, which `build-debian.yml` / `build-redhat.yml` set
in their generated `build.cmake`). Beast is header-only and already covered by
`libboost-all-dev`. Note the default backend is still `mongoose`, so a plain
configure that doesn't set `NSCP_WEB_BACKEND=beast` would require the vendored
Mongoose source — the Linux package builds opt into Beast for exactly this
reason.

#### Download the check_nsclient plugin

The stand-alone `check_nsclient` plugin lives in its own repository,
[mickem/check_nsclient](https://github.com/mickem/check_nsclient), and the
packages bundle a prebuilt release binary of it. The version to bundle is
pinned in `.check_nsclient_version` at the repository root; fetch the matching
release asset for your architecture (the assets are named
`check_nsclient-<version>-linux-x64` and `check_nsclient-<version>-linux-arm64`)
into a directory that `CHECK_NSCLIENT_LOCATION` will point at (this is what
`build-debian.yml` / `build-redhat.yml` do):

```bash
arch=x64   # or arm64
mkdir -p $DEPENDENCIES_FOLDER/check_nsclient
ver=$(tr -d '[:space:]' < $SOURCE_ROOT/.check_nsclient_version)
curl -sSfL -o $DEPENDENCIES_FOLDER/check_nsclient/check_nsclient \
    "https://github.com/mickem/check_nsclient/releases/download/${ver}/check_nsclient-${ver}-linux-${arch}"
chmod +x $DEPENDENCIES_FOLDER/check_nsclient/check_nsclient
```

Each release publishes a `SHA256SUMS` next to the binaries and attests them
from its release workflow. The digests the release builds pin for the version
in `.check_nsclient_version` are in `.github/dependency-checksums.txt`; to
check a download against them, or against the release's own attestation:

```bash
.github/scripts/verify-checksum.sh "check_nsclient-linux-${arch}" "${ver}" \
    $DEPENDENCIES_FOLDER/check_nsclient/check_nsclient
gh attestation verify $DEPENDENCIES_FOLDER/check_nsclient/check_nsclient --repo mickem/check_nsclient
```

To build without it, pass `-DCHECK_NSCLIENT_MISSING=TRUE` to `cmake` instead
of `CHECK_NSCLIENT_LOCATION`.

#### Build the web UI bundle (optional)

The React/Vite web frontend is **not** built as part of the CMake build:
`web/CMakeLists.txt` only copies files out of `web/dist/` and is a no-op when
`dist/` is empty. The CI `build-debian.yml` / `build-redhat.yml` workflows
deliberately leave `dist/` empty so the resulting `.deb` / `.rpm` do not
contain the UI — operators install the matching `NSCP-Web-<version>.zip` at
runtime via `sudo nscp web install-ui` (see
[Installing on Linux](docs/docs/setup/installing.md#installing-the-web-ui-bundle)).

For a local source build you have two options:

1. **Bundle the UI in-tree** — run the npm build once before configuring
   CMake. The resulting `web/dist/` is picked up automatically; the
   built daemon serves the UI without any further step.

    ```bash
    cd $SOURCE_ROOT/web
    npm install
    npm run build
    cd -
    ```

2. **Install the UI at runtime** — skip the npm step entirely. The daemon
   boots fine without the bundle and serves a built-in placeholder on `/`
   until `nscp web install-ui` (or `--from /path/to/NSCP-Web-X.Y.Z.zip` for
   air-gapped hosts) drops the real UI into `${web-path}`.

Either way, `WEBServer` and its REST API don't depend on the bundle.

### Build NSClient++

Linux passes its configuration on the `cmake` command line — no `build.cmake`
file is needed (Windows still uses one, see the sections above). The cache
remembers everything so subsequent `cmake $SOURCE_ROOT` calls in the same
build directory don't need to repeat the flags.

```bash
cd $BUILD_FOLDER/nscp
cmake $SOURCE_ROOT \
    -DBUILD_VERSION=$NSCP_VERSION \
    -DCMAKE_BUILD_TYPE=Release \
    -DNSCP_WEB_BACKEND=beast \
    -DNSCP_BOOST_PYTHON_VERSION=python312 \
    -DCHECK_NSCLIENT_LOCATION="$DEPENDENCIES_FOLDER/check_nsclient"
make -j$(nproc)
```

### Choosing an install prefix (Linux)

The Linux build honours `CMAKE_INSTALL_PREFIX` like any other CMake project, so
the same source tree can target `/usr`, `/usr/local`, `/opt/nsclient`, or a
throwaway staging tree without recompiling per destination. Everything — the
daemon, its private libraries and modules, config, state, logs and the systemd
unit — is derived from the prefix through **GNUInstallDirs**, and the *same*
values are baked into the runtime path defaults, so `install(...)` and the
running daemon always agree.

```bash
# Distribution package layout (what the .deb/.rpm CI builds pass):
cmake $SOURCE_ROOT -DCMAKE_INSTALL_PREFIX=/usr ...
#   binary    -> /usr/sbin/nscp
#   modules   -> /usr/lib/nsclient/modules
#   libs      -> /usr/lib/nsclient          (package-private, $ORIGIN RPATH)
#   data      -> /usr/lib/nsclient/{web,scripts,security}
#   config    -> /etc/nsclient              (FHS: prefix=/usr redirects to /etc)
#   state     -> /var/lib/nsclient
#   logs      -> /var/log/nsclient

# A self-contained tree under /opt:
cmake $SOURCE_ROOT -DCMAKE_INSTALL_PREFIX=/opt/nsclient ...
```

The default prefix when you pass nothing is CMake's standard `/usr/local` (this
changed — older trees forced a bare `usr/` subdirectory in the build dir).

Standard GNUInstallDirs knobs work and need no NSCP-specific names:
`-DCMAKE_INSTALL_SBINDIR=...`, `-DCMAKE_INSTALL_SYSCONFDIR=...`,
`-DCMAKE_INSTALL_LOCALSTATEDIR=...`, etc. The systemd unit directory is
`-DNSCP_SYSTEMD_UNITDIR=...` (defaults to `/lib/systemd/system`; pass
`$(pkg-config systemd --variable=systemdsystemunitdir)` to follow the distro).

`DESTDIR=/tmp/stage cmake --install build/` stages a relocatable tree at any
prefix, exactly as the package builds rely on.

> **Upgrade note for packagers patching old hardcoded paths.** The runtime
> defaults used to be compile-time constants (`/usr/lib/nsclient`,
> `/etc/nsclient`, …). They are now prefix-derived, so a patch that rewrote
> those constants is no longer needed — pass `-DCMAKE_INSTALL_PREFIX` (and any
> `CMAKE_INSTALL_*DIR` overrides) instead. To relocate just `boot.ini` at
> runtime there is now a path token: `--path-override boot-conf=/path/boot.ini`
> (highest precedence, applied before `boot.ini` is read).

### Trimming the build

The [Dependencies](#dependencies) and [Build options](#build-options) sections
list which libraries are optional and the flags that control them. To build on
a host that is missing some of them, drop the matching `-dev` packages from the
`apt-get install` line above and add the relevant options, for example:

```bash
# A lean build: no unit tests and no embedded Python (drop libgmock-dev,
# python3.12-dev and Boost.Python from the apt line). OpenSSL is kept so the
# Beast web backend still works.
cmake $SOURCE_ROOT \
    -DBUILD_VERSION=$NSCP_VERSION \
    -DCMAKE_BUILD_TYPE=Release \
    -DNSCP_WEB_BACKEND=beast \
    -DNSCP_BUILD_TESTS=OFF \
    -DCHECK_NSCLIENT_MISSING=TRUE
```

Dropping **OpenSSL** is a special case: the Beast web backend needs it, so an
OpenSSL-less build must also switch to `-DNSCP_WEB_BACKEND=mongoose`, which in
turn needs the vendored Mongoose source (`-DMONGOOSE_SOURCE_DIR=...`) since
there is no Linux package for it.

Each missing-dependency combination is validated by the Docker images under
[`build/docker/`](build/docker/README.md).

Individual modules can also be dropped without touching dependencies — see
[Selecting individual modules](#selecting-individual-modules) for the
`-DBUILD_MODULE_<Name>=OFF` flag.

## macOS version

macOS builds are Apple silicon (arm64) only, and the CI job that produces the
release package is
[`.github/workflows/build-macos.yml`](.github/workflows/build-macos.yml) — read
that first if something here disagrees with it, since it is what actually runs.

### Install dependencies

```bash
brew install boost openssl@3 protobuf lua libzip tinyxml2 cryptopp pkgconf ccache
pip3 install --break-system-packages -r build/python/requirements.txt
```

`openssl@3` is keg-only, so its location has to be handed to CMake explicitly
(`-DOPENSSL_ROOT_DIR`, below). `boost-python3` and `mariadb-connector-c` are
deliberately not in that list: `PythonScript` and `CheckMySQL` disable
themselves when they are absent, and pinning Homebrew's Boost.Python to the
matching CPython is the most fragile part of a macOS build. Install them if you
want those two modules. SQLite is not in the list either, because it does not
need to be: the macOS SDK ships the header and the library.

### Configure and build

```bash
mkdir -p build-macos && cd build-macos
cmake .. \
    -DBUILD_VERSION=0.0.0 \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX=/usr/local \
    -DCMAKE_OSX_ARCHITECTURES=arm64 \
    -DOPENSSL_ROOT_DIR="$(brew --prefix openssl@3)" \
    -DPROTOBUF_ROOT="$(brew --prefix protobuf)" \
    -DCRYPTOPP_ROOT="$(brew --prefix cryptopp)" \
    -DNSCP_WEB_BACKEND=beast \
    -DCHECK_NSCLIENT_MISSING=ON
make -j"$(sysctl -n hw.ncpu)"
ctest --output-on-failure
```

The three `*_ROOT` flags are not optional on macOS. `openssl@3` is keg-only, so
nothing finds it by default; protobuf and crypto++ are found by the project's
own `Find*` modules, which search a hand-maintained list of paths rather than
the system prefixes — `FindProtoBuf`'s library lookup is `NO_DEFAULT_PATH`
outright. Neither list can name the Homebrew prefix, because it differs by
architecture (`/opt/homebrew` on Apple silicon, `/usr/local` on Intel). Leave
`PROTOBUF_ROOT` out and configure fails with `missing: PROTOBUF_LIBRARY` even
though the headers and `protoc` were found; leave `CRYPTOPP_ROOT` out and the
build quietly continues without NSCA encryption.

`/usr/local`, not `/usr`: macOS mounts the system volume read-only and reserves
`/usr` for the OS, so `/usr/local` is both the conventional prefix and the only
one an installer package may write to. Everything else (`etc`, `var`,
`lib/nsclient`) derives from it through GNUInstallDirs exactly as on Linux — see
[Choosing an install prefix](#choosing-an-install-prefix-linux).

`-DCHECK_NSCLIENT_MISSING=ON` is needed because
[mickem/check_nsclient](https://github.com/mickem/check_nsclient) publishes
Linux and Windows binaries only; without it the configure step fails looking for
a file that does not exist for darwin.

### What is missing on macOS

`check_smart`'s reader (`smart_source_darwin.cpp`) only meets virtual disks in
CI: the runner has no drive with SMART, so what is tested there is the no-data
answer and that the system's plug-ins have the interfaces it asks for. Its NVMe
half has been compared with `smartctl` by hand on one physical Mac, and its ATA
half has read one Apple SSD, whose pages are a unit test now
(`SmartAta.AnAppleSsd*`). Changes to it want a run on a physical Mac.
`tools/macos-smart-probe.sh` does that without building the agent: it downloads
the reader and the decoders, compiles them with a program that prints every
field, and writes a report to compare with `smartctl` - also on an Intel Mac or
an older macOS, which the package does not run on.

The source split is three-way. A file named `_win.cpp` is Windows, `_unix.cpp`
is POSIX and compiles on both Linux and macOS (`file_finder_unix.cpp`,
`check_users_unix.cpp`), `_linux.cpp` reads procfs, sysfs or `mntent` and is
Linux only (`mount_source_linux.cpp`, `check_disk_io_linux.cpp`,
`network_facts_linux.cpp`), and a Darwin reader is `_darwin.cpp`. Porting a
module means writing the `_darwin.cpp` behind the header the `_linux.cpp`
already implements, selecting it in an `elseif(APPLE)` branch of the module's
`CMakeLists.txt`, and dropping the skip from `module.cmake`. The checks above
the fetch are not touched. CheckSystemUnix is the worked example: each
`*_source_linux.cpp` there has a `*_source_darwin.cpp` twin defining the same
functions, and the pure halves both call are unit-tested on every platform.
CheckDisk's mount table is the same shape one level down
(`mount_source.hpp`): `check_drivesize`, `check_mount`, `check_uncpath` and
the free-space collector all read it there, from `mount_source_linux.cpp`
(`mntent`, `statvfs`) or `mount_source_darwin.cpp` (`getfsstat(2)`, `statfs`).
Its disk statistics are `check_disk_io_linux.cpp` (`/proc/diskstats`) and
`check_disk_io_darwin.cpp` (the IOKit block storage drivers), each beside the
`backing_disk()` that names the disk under a mounted device in that reader's
own keys. A reader a platform does not have yet answers with a reason instead
of an empty set - an exception from `smart_check::read_drives()` - so the
check is UNKNOWN rather than a quiet OK.

### Running the integration tests on a Mac

The jest scenario suite ([Scenario / integration
tests](#scenario--integration-tests) below) runs on macOS the way it does on
Linux, against the binary in the build tree, and CI runs it against the package
on the macOS runner ([`.github/workflows/integration-tests-macos.yml`](.github/workflows/integration-tests-macos.yml)):

```bash
cd tests
npm install                                    # one-time
export NSCP_BIN=/path/to/nscp/build-macos/nscp
NSCP_SKIP_DOCKER=1 npx jest --runInBand checknet-commands   # one suite
NSCP_SKIP_DOCKER=1 npm test                                 # everything docker-free
```

Drop `NSCP_SKIP_DOCKER` if Docker Desktop is running and you want the
container-backed scenarios too. A suite that loads one of the modules above
skips itself on macOS through `describeWithModules` in `tests/src/gates.ts`
until that module is ported; `tests/src/platform.ts` next to it is where every
suite decides which platform it is on, so a new case that reads procfs or
expects `dpkg` says `onLinux`, not `onUnix`.

### Building the installer package

The `.pkg` is not a CMake target — it is assembled from a staged install tree by
`pkgbuild` and `productbuild`, because the dylib bundling pass has to run in
between. [`packaging/macos/README.md`](packaging/macos/README.md) explains why
and what each piece does. To reproduce it locally:

```bash
# from build-macos/
make install DESTDIR="$PWD/stage"
../packaging/macos/bundle_dylibs.sh "$PWD/stage" usr/local/lib/nsclient
. files/macos/pkg.env
pkgbuild --root stage --scripts files/macos/scripts \
    --identifier "$NSCP_PKG_IDENTIFIER" --version "$NSCP_VERSION" \
    --install-location / --ownership recommended \
    "NSCP-${NSCP_VERSION}-macos-arm64-component.pkg"
```

`cpack -G TGZ` also works, but note what it gives you: CPack re-runs the install
rules into its own staging directory, so its tarball is the *unbundled* tree and
still needs the Homebrew formulas above. The tarball the release ships is rolled
from the staged tree after `bundle_dylibs.sh` has run, which is why the workflow
uses `tar` rather than CPack for it.

## Running tests

There are three kinds of tests in this repo:

1. **Unit tests** — C++ Google Test binaries, registered with CTest via
   `NSCP_CREATE_TEST()` in `tests/CMakeLists.txt`. They run against
   library code and don't need a built daemon. The in-process Lua scripts
   (`scripts/lua/test_*.lua`) are CTest targets too (`NSCP_ADD_LUA_TEST()`),
   run through `nscp unit --language lua` from the build tree.
2. **Scenario / integration tests** — cross-platform Jest + TypeScript
   suites that spin up per-protocol Docker containers (NRDP, NSCA,
   NSCA-NG, SMTP, Icinga, HTTP proxy, etc.) and drive `nscp` against
   them. These replace the old `tests/<proto>/run-test.bat` scripts and
   run on both Linux and Windows.
   The in-process Python scripts (`scripts/python/test_*.py`) run from
   here as well, through `nscp unit` (`scripting-unit-python.test.ts`), and
   an opt-in **stress harness** (`tests/stress/`, `npm run test:stress`)
   shares the runner but never the default run; see
   [Stress tests](#stress-tests).
3. **Live / remote acceptance tests** — the same Jest harness, but pointed
   at an nscp that is **already installed and running** (a provisioned
   Azure VM, a package install, or a dev build you started by hand) rather
   than one it spawns itself. They talk to the running server over REST and
   assert the standard checks are healthy. See
   [Live / remote acceptance tests](#live--remote-acceptance-tests) below.

### Unit tests (CTest)

```bash
# Linux / WSL
ctest --test-dir cmake-build-debug-wsl --output-on-failure

# Run a single test target by name (regex)
ctest --test-dir cmake-build-debug-wsl -R str_test --output-on-failure

# Run a gtest binary directly with a filter
./cmake-build-debug-wsl/bin/str_test --gtest_filter='FormatTest.*'
```

### In-process script tests (`nscp unit`)

`nscp unit` boots PythonScript or LUAScript, runs a test script's
`__main__` / `main` to write the module configuration, reloads and queries
`py_unittest` / `lua_unittest`. `--case <text>` runs only the suites whose
title contains `<text>`; `--show-all` logs passing results too.

```bash
# One Lua script, as CTest runs it
ctest --test-dir cmake-build-debug-wsl -R lua_nsca_test --output-on-failure

# The Python scripts, from jest (see below for NSCP_BIN)
cd tests && npx jest --runInBand scripting-unit

# Or by hand against a build
nscp unit --language python --script test_python --case perfdata --show-all
```

### Scenario / integration tests

These live under `tests/integration/` and a per-protocol `*.test.ts` file in each `tests/<proto>/` directory. They
use [testcontainers-node](https://node.testcontainers.org/) to build and manage the per-test Docker
images, [execa](https://github.com/sindresorhus/execa) to drive the `nscp` CLI, and Jest as the runner.

#### Requirements

* Node.js 20+ and npm (matches the existing `tests/rest/` Jest suite)
* Docker Desktop (Windows) or a working Docker daemon (Linux)
* A built `nscp` (or `nscp.exe`) binary

#### Install and run

```bash
cd tests/integration
npm install                                # one-time

# Point at your built binary. The harness also auto-detects
# cmake-build-debug-wsl/nscp and cmake-build-debug/nscp at the repo root.
export NSCP_BIN=/abs/path/to/nscp           # Linux/macOS
# set NSCP_BIN=C:\path\to\nscp.exe          # Windows (cmd)

npm test                                                            # all
npx jest --runInBand --testPathPattern nrdp                         # one suite
RUN_CMK_SITE_TEST=1 npx jest --testPathPattern cmk-site             # heavy opt-in suite
```

The Checkmk site end-to-end test pulls a ~500MB image and is skipped unless `RUN_CMK_SITE_TEST=1` is set. The MSI
installer tests (`tests/msi/`) stay Windows-only and are not part of this harness.

#### Running under sanitizers

The integration harness understands a sanitizer-instrumented `nscp`: on every
`NscpInstance.stop()` it scans the daemon's captured stderr for AddressSanitizer
/ LeakSanitizer / UndefinedBehaviorSanitizer reports and fails the test (printing
the full report) if it finds one. This surfaces a leak or UB hit even when the
test's own assertions all passed — without it, a report on a passing test would
be swallowed by the capture buffer and never shown.

Build a sanitizer-instrumented tree with `tools/sanitizers/run.sh`. It
configures `build-<sanitizers>/` with `-DNSCP_SANITIZE` and
`-DCMAKE_BUILD_TYPE=RelWithDebInfo`, builds the whole daemon **and all its
modules** (not just the `*_test` binaries), then runs every `*_test` ctest
target under the sanitizer. That includes the C++ unit tests **and** a set of
Lua acceptance tests (`lua_*_test`) that drive the built `nscp` over the Lua
scripting API — exercising real module code paths (check dispatch, the NRPE
client/server round-trip, etc.) so leaks/UB in those paths are caught too. They
get the same baked-in sanitizer `ENVIRONMENT` as the C++ tests:

> Note: the Python acceptance tests are intentionally **not** part of this run.
> The embedded `boost::python` build SEGVs under AddressSanitizer (a
> toolchain-level incompatibility, not a real NSClient++ bug), so the Lua
> acceptance tests cover the scripting-driven paths instead.

```bash
# From the repo root. ASan + UBSan by default -> build-address+undefined/
tools/sanitizers/run.sh

# Or pick a different sanitizer (each gets its own build dir):
SANITIZE=thread tools/sanitizers/run.sh
```

Positional arguments are forwarded to **ctest**, not cmake — use them to scope
the run (e.g. `tools/sanitizers/run.sh -R collectd`). To pass extra cmake `-D`
flags at configure time, set **`CMAKE_ARGS`** (space-separated, forwarded to the
`cmake` configure step). This is how you select a web backend or drop a module
whose dependencies aren't installed — e.g. if the configure aborts with
`WEBServer requires the nscp_mongoose library` because the vendored Mongoose
source isn't present, switch to the Beast backend (which reuses the OpenSSL the
build already found) or disable the module:

```bash
# Use the Beast web backend instead of the (missing) Mongoose source:
CMAKE_ARGS="-DNSCP_WEB_BACKEND=beast" SANITIZE=thread tools/sanitizers/run.sh

# …or just drop a module you don't need for this run (multiple flags are fine):
CMAKE_ARGS="-DBUILD_MODULE_WEBServer=OFF" SANITIZE=thread tools/sanitizers/run.sh

# Combine with a ctest filter to skip the full build/test sweep:
CMAKE_ARGS="-DNSCP_WEB_BACKEND=beast" SANITIZE=thread tools/sanitizers/run.sh -R collectd
```

CMake caches these, so `CMAKE_ARGS` is only needed the first time a given
`build-<sanitizers>/` dir is configured; later runs reuse the cached values.

That leaves a fully instrumented daemon at `build-address+undefined/nscp` (the
directory is `build-${SANITIZE//,/+}`). Point the harness at it and run the
suites as usual:

```bash
cd tests
export NSCP_BIN=$PWD/../build-address+undefined/nscp
npm test
```

Unlike the ctest unit tests — where `run.sh` / CMake bake the sanitizer runtime
options into each test's `ENVIRONMENT` — the harness only forwards your shell
environment to the spawned daemon. Set the options yourself if you need to tune
behaviour or apply the repo's suppression lists:

```bash
export LSAN_OPTIONS=suppressions=$PWD/../tools/sanitizers/lsan-suppressions.txt
export UBSAN_OPTIONS=suppressions=$PWD/../tools/sanitizers/ubsan-suppressions.txt:print_stacktrace=1
```

See the header of `tools/sanitizers/run.sh` and
`.github/workflows/tests-sanitizers.yml` for more variations.

In CI the sanitizers run on **`main` only**, not on every pull request: the job
is close to half of a PR run's machine time and it very rarely fails on a single
change. If a branch touches memory handling and you want it checked before it
merges, run `tools/sanitizers/run.sh` locally, or start
`.github/workflows/tests-sanitizers.yml` from the Actions tab ("Run workflow",
then pick the branch).

#### Coverage reports

`-DNSCP_COVERAGE=ON` instruments every target with gcov counters. Because the
integration harness spawns the built `nscp` and lets it `dlopen` the built
modules, the *same* instrumented tree yields coverage for both the C++ unit
tests and the scenario suites — the latter is the more interesting half, since
it covers real command dispatch and REST argument parsing rather than pure
logic in isolation.

`tools/coverage/run.sh` does the whole cycle — configure, build, run, report:

```bash
# From the repo root. Builds build-coverage/, runs both suites, writes coverage/
tools/coverage/run.sh

# One suite at a time (each starts from a clean counter set):
SUITES=unit tools/coverage/run.sh
SUITES=integration tools/coverage/run.sh

# Re-run tests in an existing tree without rebuilding:
SKIP_BUILD=1 SUITES=integration JEST_ARGS=checkdisk tools/coverage/run.sh
```

It needs **gcovr** (`apt-get install gcovr`) and leaves this in `coverage/`:
`html/index.html` (both suites merged, with annotated per-file source),
one-page summaries `unit.html` and `integration.html`, and `cobertura.xml`
for CI coverage services. Only the merged report carries per-file detail
pages — one full set is ~80MB. Extra cmake
`-D` flags go in `CMAKE_ARGS`, exactly as for the sanitizer runner — e.g.
`CMAKE_ARGS="-DNSCP_WEB_BACKEND=beast"` when the vendored Mongoose source is
absent.

Generated code is excluded from the reports: the protobuf `*.pb.cc`, and the
per-module `module.cpp` / `module.hpp` dispatch glue that CMake generates from
each `module.json` (66 files, ~4600 lines — leaving them in cost 2.6 points of
line coverage, and a gap in generated code isn't something you can write a test
for). The `.json` tracefiles still contain them, though, because they carry one
signal worth having: **a `module.cpp` at 0% means no test ever loaded that
module**, even when its own sources are well covered by a unit test that links
them directly — which is exactly the gap the "every new check command needs a
`tests/` test" rule exists to close. To see that view:

```bash
gcovr --add-tracefile coverage/unit.json \
      --filter '.*/module\.cpp$' --txt glue.txt --print-summary
```

`CauseCrashes` is not built at all for coverage: nothing exercises a module
whose only job is to crash the daemon, and if anything did, the crash would
take the unflushed gcov counters with it. It is off in every build now - it is
a diagnostic module gated behind `-DBUILD_TESTING_MODULES=ON`, so no package
contains it - and the coverage script keeps passing
`-DBUILD_MODULE_CauseCrashes=OFF` so a caller who turns the testing modules on
still gets a coverage build without it.

Four things are worth knowing before trusting the numbers:

- **Stale `.gcda` are poison.** Once the sources move on, gcov rejects the old
  data with `stamp mismatch with notes file` and silently under-reports. The
  script deletes every `.gcda` before each suite; if you drive gcov by hand, do
  the same.
- **Orphaned `.gcno` are worse.** gcovr reads every `.gcno` in the tree, so a
  build directory reused across a `CMakeLists.txt` change accumulates objects
  no target compiles any more and no rebuild will ever refresh. Edit such a
  source and the same function is recorded at two different lines — the live
  objects at the new one, the orphan at the old — which gcov reports as
  `source file is newer than notes file` plus a whole file at
  `Lines executed:0.00%`, and which makes gcovr's default strict function merge
  abort the entire run (`AssertionError: Got function … on multiple lines: 89,
  97`) after the build and the tests have already been paid for. An interrupted
  build leaves the same mix. The script drops both kinds before building — an
  object missing from its target's `build.make`, or one whose own source (from
  the compiler depfile beside it) is newer than its notes — and with
  `SKIP_BUILD=1` warns instead. It also passes
  `--merge-mode-functions=merge-use-line-min` so any residual mismatch degrades
  to a lowest-line report rather than losing the run.
- **The daemon must shut down cleanly.** gcov flushes its counters in an
  `atexit` handler, so a SIGKILLed `nscp` contributes nothing. On Linux the
  harness stops it with SIGTERM and `CommandClient` turns that into a graceful
  shutdown, which is exactly what makes this work — the same property
  LeakSanitizer depends on. On Windows the harness uses SIGKILL, and MSVC has
  no gcov anyway; use OpenCppCoverage there.
- **`-fprofile-update=atomic` is not optional** (the CMake option sets it).
  nscp is heavily threaded, and non-atomic counter updates race into wrong
  numbers and the occasional corrupt `.gcda`.

The Lua acceptance tests (`lua_*_test`) are part of `ctest -R '_test$'`, so the
unit-suite report already includes the module code paths they drive.

`.github/workflows/tests-coverage.yml` runs the same two suites in CI and
uploads `coverage/` as a build artifact. It is informational and does not gate
the build; add `--fail-under-line N` to the final `gcovr` call in the script if
you want it to.

See `tests/README.md` for the full layout, fixture documentation and the
per-suite table.

### Stress tests

An opt-in Jest harness under `tests/stress/` (`*.stress.ts`, its own
`jest.stress.config.js`) replaces the old `scripts/python/test_stress.py` and
the scheduler-throughput half of `test_python.py`, neither of which ran
anywhere. Each scenario loads one agent for a configurable window and **passes
or fails on invariants, not on a throughput bar**: zero failed requests and zero
lost submissions, `check_ok` answered within 2 s after the load stops, the RSS
peak over the last 5 s of the load within 20 % of the peak over the first 5 s
after warm-up and a flat thread count (the leak canary), and a log with no
`terminated by an uncaught exception` and no `Failed to` lines. Throughput,
latency percentiles and the RSS/thread samples are recorded to
`tests/stress/results/<scenario>.json` for a baseline to grow from.

The harness needs Python 3.8+ on the `PATH` besides Node: the NRPE and NSCA
floods have their connections made by a small standard-library helper
(`tests/stress/lib/socket_pump.py`), because Node's own loopback `connect()`
crashes now and then on Windows (libuv #5106; see `tests/README.md`).

```bash
cd tests
export NSCP_BIN=/abs/path/to/nscp
npm run test:stress                                              # every scenario, 60 s each
NSCP_STRESS_DURATION=300 npx jest --config jest.stress.config.js rest-flood
NSCP_STRESS_DURATION=1800 npm run test:stress                    # a soak
```

| Variable                    | Default | Effect                                                      |
| --------------------------- | ------- | ----------------------------------------------------------- |
| `NSCP_STRESS_DURATION`      | `60`    | Seconds of load per scenario                                |
| `NSCP_STRESS_CONCURRENCY`   | `32`    | Parallel workers, one connection each                       |
| `NSCP_STRESS_RPS`           | `0`     | Requests per second across all workers; `0` is unbounded    |
| `NSCP_STRESS_RSS_TOLERANCE` | `20`    | Percent the RSS peak may grow from warm-up to end before failing |
| `NSCP_STRESS_SCHEDULES`     | `1000`  | Schedules the scheduler scenarios install (200 for scheduler-slow-neighbour) |
| `NSCP_STRESS_SLOW_MS`       | `8000`  | How long each slow check in the engine scenarios runs       |
| `NSCP_STRESS_NRPE_PORT`     | `15666` | NRPE port of the engine scenarios                           |
| `NSCP_STRESS_WEB_PORT`      | `8443`  | REST port of the engine scenarios; move it off 8443 where an installed agent holds that |
| `NSCP_STRESS_NSCA_PORT`     | `15667` | NSCA port of `passive-flood`                                |
| `NSCP_STRESS_NSCA_CIPHER`   | `aes256`| Cipher `passive-flood` submits with: none, xor, aes128, aes192 or aes256 |
| `NSCP_STRESS_RELOAD_EVERY`  | `5`     | Seconds between two reload rounds of `reload-soak`          |
| `NSCP_STRESS_SOCKETS`       | `python`| Who makes the NRPE/NSCA flood connections: the Python socket pump, or `node` (crashes now and then on Windows, libuv #5106) |
| `NSCP_STRESS_PUMPS`         | `4`     | Socket pump processes the requests are spread over          |
| `NSCP_STRESS_PYTHON`        | `python`/`python3` | Interpreter for the socket pump (`python` on Windows, `python3` elsewhere) |

Besides the REST flood and the scheduler load, three scenarios drive every
check engine at once - C++ modules, an external process, Python, Lua, and the
calls from one script engine into another through the core - over NRPE, whose
socket server runs a worker pool: `slow-check-isolation` (a slow check in every
engine at once, every other path probed meanwhile), `mixed-flood` (a flood with
slow checks running behind it) and `scheduler-slow-neighbour` (quick schedules
next to slow ones). They pass when no check ever waits for another engine's
slow one, over REST as well: the web server serves requests on its `threads`
pool.

Two more drive the wire protocols from TypeScript clients, so a request costs
the runner no process spawn: `nrpe-flood` (NRPE v2 in the clear and over
mutual TLS against the server's cert mode, every answer checked against its
own request's token) and `passive-flood` (NSCA submissions into NSCAServer,
every one read back from the result cache under its own key with its own
status and message). `reload-soak` runs the REST flood and a scheduler load
while CheckHelpers, the Scheduler and LUAScript are reloaded in turn every
few seconds, each round preceded by a settings write over REST and complete
only once the reload is seen to apply - the loadModuleEx re-entry rule under
load. It runs for three minutes by default; `NSCP_STRESS_DURATION=1800` makes
it a soak.

The scenarios are never part of `npm test` or a pull request build; what they
found is pinned in the regular `engine-concurrency.test.ts`. The sanitizer job
(`tests-sanitizers.yml`) runs `rest-flood`, `scheduler-load`,
`slow-check-isolation` and `mixed-flood` for a minute each against the
ASan/UBSan build after ctest, which is where leaks and races actually show.
`stress-tests.yml` runs every scenario against a fresh Ubuntu package once a
week and on demand, with the window, the scenario subset and a Windows run as
its inputs, and uploads `tests/stress/results/` as an artifact. See
`tests/README.md` for the scenario list.

### Live / remote acceptance tests

Unlike the scenario suites — which spawn a throwaway `nscp`, configure it per
test and force WARNING/CRITICAL threshold cases — the **live** suite spawns
nothing. It connects to an nscp that is already installed, configured and
running, logs in over REST, and asserts the standard checks return a valid
status with the performance data they should expose ("shape + healthy", not
forced thresholds). It's aimed at a freshly provisioned Azure VM, a package /
MSI install, or a dev build you started by hand.

The suite lives in `tests/live/`, has its own Jest config
(`tests/jest.live.config.js`) and its own npm script (`test:live`). It needs
**no Docker and no `NSCP_BIN`** — only a reachable server and its WEB password.

#### Configuration

Everything is driven by environment so the identical suite runs from a pipeline
against a VM and locally against localhost:

| Variable               | Default                  | Meaning                                             |
| ---------------------- | ------------------------ | --------------------------------------------------- |
| `NSCP_TARGET_URL`      | `https://127.0.0.1:8443` | Base URL of the REST API.                           |
| `NSCP_TARGET_USER`     | `admin`                  | REST user to log in as.                             |
| `NSCP_TARGET_PASSWORD` | _(required)_             | Password for that user (the `nscp web install` pw); use a random one, see below. |
| `NSCP_TARGET_INSECURE` | `1`                      | Skip TLS cert verification (VMs are self-signed).   |
| `NSCP_TARGET_OS`       | _(auto)_                 | `windows` / `linux`; else derived from the server.  |

#### Run it locally

First, get a running server with the WEB (REST) API enabled on 8443. Any of:

* a **dev build** you start by hand (recommended for local testing), or
* a locally installed service (`.deb` / `.rpm` / MSI).

**Dev build — keep everything in the build dir (no root).** A source build
defaults its settings and cert paths to the *install* locations
(`/etc/nsclient/nsclient.ini`, `/etc/nsclient/security/`), which need root
to write and are easy to get out of sync between install and run. Do what the
test harness does instead: point both `web install` and `test` at a writable
settings file and cert dir in your build tree with `--settings` /
`--path-override`, so no `sudo` is involved and both commands read the same
config:

```bash
cd <build-dir>          # e.g. cmake-build-debug-wsl, holds the nscp binary
echo > nsclient.ini     # a local, writable settings file
mkdir -p security       # writable dir for the generated server cert

# Generate a RANDOM web password instead of a weak hardcoded one, and keep it
# in the environment (the live suite reads NSCP_TARGET_PASSWORD). It's also
# saved to .web-pw so the separate test shell / a browser can reuse it.
export NSCP_TARGET_PASSWORD="$(openssl rand -hex 24)"   # any random source is fine
echo "$NSCP_TARGET_PASSWORD" | tee .web-pw

# Enable the standard check modules.
./nscp settings --settings "$PWD/nsclient.ini" \
    --activate-module CheckHelpers CheckSystem CheckDisk

# Enable HTTPS on 8443 with the random password, writing to the LOCAL ini.
# Use a CIDR allow-list, NOT '*': the WEB server can't resolve '*' and leaves
# the allow-list empty, which makes every REST call (login included) 403.
./nscp web --settings "$PWD/nsclient.ini" \
    --path-override certificate-path="$PWD/security" \
    install --https --allowed-hosts '0.0.0.0/0,::/0' --password "$NSCP_TARGET_PASSWORD"

# Start the daemon against the SAME local settings (Ctrl-C to stop).
./nscp test --settings "$PWD/nsclient.ini" \
    --path-override certificate-path="$PWD/security"
```

Then point the suite at it. `nscp test` runs in the foreground, so run this in a
second shell and pull the password back out of the `.web-pw` file written above
(or, if you started the server in the same shell, `NSCP_TARGET_PASSWORD` is
already exported and you can drop that line):

```bash
cd tests
npm install        # first time only

NSCP_TARGET_URL=https://127.0.0.1:8443 \
NSCP_TARGET_PASSWORD="$(cat ../<build-dir>/.web-pw)" \
NSCP_TARGET_OS=linux \
  npm run test:live
```

On Windows / PowerShell, generate the password the same way and reuse it:

```powershell
# In the server shell — random password, saved for the test shell:
$env:NSCP_TARGET_PASSWORD = -join ((65..90) + (97..122) + (48..57) | Get-Random -Count 32 | ForEach-Object { [char]$_ })
$env:NSCP_TARGET_PASSWORD | Set-Content .web-pw
# ...run `nscp web ... install --password $env:NSCP_TARGET_PASSWORD` and `nscp test` as above...

# In the test shell:
$env:NSCP_TARGET_URL = "https://127.0.0.1:8443"
$env:NSCP_TARGET_PASSWORD = Get-Content <build-dir>\.web-pw
$env:NSCP_TARGET_OS = "windows"
npm run test:live
```

The live suite is **not** part of the default `npm test` run — its config only
matches `tests/live/**` and its global-setup validates `NSCP_TARGET_*` instead
of resolving `NSCP_BIN`. If `NSCP_TARGET_PASSWORD` is missing it fails fast with
an actionable message.

> `.web-pw` holds a live password — like `build/powershell/.vm.pwd` it should
> not be committed (add it to your local ignore if your build dir is tracked).
> If you re-run `web install` with a fresh random password, restart `nscp test`
> so it loads the new value — an already-running daemon keeps serving the old one.

#### Against an Azure VM

The `build/powershell/*/setup-*-machine.ps1` scripts write the VM's address and
random web password to `build/powershell/.vm.pwd`. With no
`NSCP_TARGET_PASSWORD` set, the live suite reads that file itself
(`NSCP_TARGET_PWD_FILE` picks another one):

```powershell
# provision + install (writes build/powershell/.vm.pwd), then test it:
./build/powershell/linux/setup-ubuntu-machine.ps1 -VmName NSCP-Ubuntu-Test -Version 0.14.0
npm --prefix tests run test:live -- live-checks
```

See [`tests/live/README.md`](tests/live/README.md) and
[`build/powershell/README.md`](build/powershell/README.md) for the full VM flow
(provision → install → test → teardown).
