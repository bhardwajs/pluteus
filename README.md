# pluteus

A personal media catalog and metadata tracker for books, CDs, and DVDs.

## Agent development

[`AGENTS.md`](AGENTS.md) defines the cross-agent development contract.
[`docs/agent-development.md`](docs/agent-development.md) describes reproducible
setup, platform check profiles, Copilot integration, and human-reviewed PRs.

## Layers

| Layer | Package | Boundary |
| --- | --- | --- |
| Core | [`core/`](core/) | C++23 catalog storage (SQLite and media files) and isolated C++ tests. No UI, JNI, or C ABI dependencies. |
| C ABI | [`capi/`](capi/) | Static and shared library. Only this library wraps core; clients use [`pluteus/c_api.h`](capi/include/pluteus/c_api.h). |
| Bindings | [`bindings/jni/`](bindings/jni/) | Android arm64 bridge. Links the C ABI statically into `libpluteus_jni.so`. |
| Front ends | [`cli/`](cli/), [`ui/`](ui/) | CLI, Qt and WinUI use the C ABI; Compose calls the JNI bridge. |

Buck2 owns the C/C++ build, Qt code generation and native staging. Gradle
packages the staged Android library; the .NET SDK's MSBuild handles the WinUI
project and produces the MSIX package. Neither builds the catalog code.

Build Qt and Android from Linux (including WSL). Build the complete WinUI
stack, including the C ABI DLL and core library, from a native Windows x64
developer shell. The platform-specific commands below do not build the other
host's front ends.

[`third_party/`](third_party/) declares the system Qt 6 dependency and the
SQLite amalgamation ([`third_party/sqlite/`](third_party/sqlite/)). Buck2
downloads SQLite from sqlite.org on first use and checks its SHA-256 before
building it.

## Catalog library

A catalog is a self-contained library folder:

```text
<library>/
  catalog.db                    SQLite database (WAL mode) with items and image records
  media/<ab>/<sha256>.<ext>     Image copies, named by content hash and never modified
```

- Adding an image copies a regular JPEG, PNG, GIF, WebP or BMP file into `media/`.
  Before committing its record, Pluteus flushes and atomically publishes the
  copy. It syncs the directory chain on POSIX and renames the open staging file
  on Windows. Re-importing identical content replaces the copy at the same path;
  it does not add another file. Moving or deleting the original afterwards has
  no effect.
- The database stores only each image's hash and extension; paths are derived
  from the library folder. Close all applications using the catalog before
  moving or copying it. Move or copy the entire library folder, including
  `catalog.db` and `media/`, together.
- Removing an item or image deletes only database records. Media files stay in
  place; there is no cleanup of unreferenced files yet.
- If a file in `media/` is deleted or damaged, its record stays. Image views
  flag missing files. `pluteus check` is a quick probe: it opens each file and
  reads only its first byte, so it reports missing or unreadable files but not
  read errors later in a file. `--rehash` reads every file completely and also
  detects content changes and later read errors. Re-importing the original repairs a
  missing or damaged file. For unreadable files, move any obstruction out of
  the managed path or correct its permissions before trying to re-import.
- `check` opens an existing, current-version catalog read-only; it does not
  create a library or apply schema migrations. To migrate an older catalog,
  close all older Pluteus processes using it, then run `pluteus --library DIR list`
  with `DIR` set to the same library directory you checked. SQLite may still
  need to create rollback journal or WAL sidecar files. If an open fails because
  the storage or `catalog.db` is read-only, close all applications using the
  catalog and copy the whole library to a writable directory. Make sure the
  copied `catalog.db` is writable before retrying.
- The schema version is stored in `PRAGMA user_version` and is upgraded with
  migrations on open. Before opening a v1 catalog in v2 for the first time,
  close all v1 processes using that catalog. Using both versions on the same
  catalog during the upgrade is not supported. A catalog from a newer version
  is refused with `PLUTEUS_UNSUPPORTED_VERSION`; the CLI then asks you to
  upgrade Pluteus.
  Core accepts only the shipped catalog tables and indexes, and rejects other
  schema objects before enabling WAL.

The CLI uses `--library DIR`, then a non-empty `$PLUTEUS_LIBRARY`, then the
platform default. On Linux it uses `$XDG_DATA_HOME/pluteus` if
`XDG_DATA_HOME` is absolute, or `$HOME/.local/share/pluteus` otherwise. On
Windows it uses `%LOCALAPPDATA%\pluteus`. The Qt app uses `--library DIR`, then
`$PLUTEUS_LIBRARY`, then the XDG data folder. Help and CLI usage errors do not
open or create a library. For `add`, use `--option=VALUE` for literal values
that look like a recognized option or help flag (for example, `--title=--help`).
An `image add` path cannot start with `-`; prefix a literal filename such as
`--cover` with `./` (for example, `./--cover`). Image paths must end in a
filename, not a trailing separator, `.` or `..`.
WinUI still uses the in-memory catalog from `pluteus_repo_create`. Android
opens its persistent app-private catalog through the C ABI.

## Linux development checks

Install Buck2 with its bundled prelude, Clang with C++23 support, LLD,
Python 3, `unzip`, and standard build tools. Buck2 uses Python 3 for build
tooling; the CLI test itself is C++. Keep platform-specific settings in an
untracked `.buckconfig.local`. System toolchains and SDKs are local prerequisites;
use a clean build after replacing them in place.

GitHub Actions builds the Qt application and runs the core, C ABI, CLI, and Qt tests on
pull requests and `v*` tags using Ubuntu 26.04.

To run the native C/C++ tests with AddressSanitizer (including LeakSanitizer)
and UndefinedBehaviorSanitizer on Linux, use Clang with its matching
compiler-rt runtime and run:

```sh
buck2 test -c pluteus.sanitizers=true \
  //core:media_test //core/tests:repository_test //capi/... //cli:output_test \
  -- --env ASAN_OPTIONS=detect_leaks=1:exitcode=86 \
  --env LSAN_OPTIONS=exitcode=86 --env UBSAN_OPTIONS=exitcode=86
```

The sanitizer configuration instruments the native test dependencies,
including SQLite. This command matches the CI run: it explicitly enables leak
detection and uses exit code `86` for sanitizer findings so they can't be
mistaken for expected CLI errors (exit code `1`). It does not add runtime tests
for the Qt, WinUI, or Android/JNI applications.

The **Native coverage** workflow reports overall coverage and coverage of
changed executable lines in the pull request's Actions run summary. It measures
the Linux core, C ABI, and CLI, not the UI, JNI, tests, or bundled SQLite. Coverage
is informational; there is no minimum threshold.

To reproduce the report on Linux, install `llvm-profdata` and `llvm-cov` from
the same LLVM release as Clang, plus `diff-cover`, then run
`bash tools/coverage.sh <base-commit>` from the PR branch.

```sh
buck2 run //cli:pluteus -- help
buck2 test //core:media_test //core/tests:repository_test //capi/... //cli:output_test
buck2 build '//capi:pluteus_c[static]' '//capi:pluteus_c[shared]'
ln -sf "$(buck2 bxl //tools/bxl/compdb.bxl:generate -- --targets //core:pluteus_core //capi:pluteus_c //cli:pluteus)" compile_commands.json
```

The ABI uses opaque handles and status codes. Open a library with
`pluteus_repo_open`, or use `pluteus_repo_open_read_only` for an existing
current-version catalog without creating, migrating, or allowing writes to it.
A read-only open returns `PLUTEUS_IO_ERROR` if `catalog.db` is missing and
`PLUTEUS_UNSUPPORTED_VERSION` if a valid older catalog needs migration or the
catalog requires a newer Pluteus. Create an in-memory catalog with
`pluteus_repo_create`.
Destroy handles with `pluteus_repo_destroy`. The catalog assigns item IDs.
Views return non-null strings, using empty strings for omitted `external_id`
and `notes`. Do not free these borrowed strings. They expire on the next
successful change through the handle (add, update, remove, image add or remove)
or on handle destruction. Every successful image add counts, even one that
returns an existing image and leaves the catalog unchanged. Problem views
also expire on the next successful `pluteus_repo_check`. A successful change
through the same handle discards all cached check results, not just the
borrowed strings. Run `pluteus_repo_check` again before resuming problem
enumeration.

The first item or image read starts a snapshot shared by count, lookup,
enumeration and image lists. The next read after a successful change
through that handle or after reopening starts a fresh snapshot that can see
changes from other handles.
File-backed reads fetch items on demand, but an open read snapshot can delay
WAL checkpoints. Writes release their own read snapshot
before attempting a passive checkpoint; other readers can still delay
recycling. Close idle handles to avoid holding the WAL open. File-backed
enumeration orders rows by ASCII case-insensitive title, then ID. In-memory
enumeration fetches rows on demand in insertion (ID) order, even after a title
update. Use `pluteus_repo_summary_at` for list displays that do not need
external IDs or notes. It shares the same ordering, snapshot, and borrowed
string lifetime as full-item enumeration. Each item's image list is cached per
handle; like item reads, changes made through another handle or process appear
after a new snapshot or reopening. Image lists put the cover first, then photos in the
order they became photos; a cover demoted by a newer cover goes last.
`pluteus_image_at` reports each library copy's `file_state` as present,
missing or unavailable. Unlike catalog records, it checks the file on every
call, so deleting or restoring a media file is visible without a new
snapshot. An absent media folder, shard or file is missing;
a symlink, reparse point, wrong entry type or unreadable path is unavailable.
Pass `path` to an image loader only when the copy is present.
The CLI and Qt targets depend on `//capi:pluteus_c` with `link_style = "static"`
so Buck2 links the C ABI and core archives into each executable. For native
consumers outside Buck2, use the self-contained ABI v2 shared library
(`libpluteus_c.so.2` or `pluteus_c_v2.dll`) and the public C header. Rebuild
clients compiled against the old ABI; do not alias the old library name to v2.

## Qt 6 (Linux and WSLg)

Install the system Qt 6 Widgets development libraries and Qt tools (`moc`,
`uic`, `rcc`). The defaults are `/usr/include/qt6` and
`/usr/lib64/qt6/libexec`. On other distributions, check the installed paths
with `pkg-config --variable=includedir Qt6Core` and
`pkg-config --variable=libexecdir Qt6Core`, then set the paths if needed:

```ini
[qt]
include_dir = /path/to/qt6/include
tool_dir = /path/to/qt6/libexec
# Optional: set this when Qt libraries are outside the default linker paths.
# lib_dir = /path/to/qt6/lib
# An absolute lib_dir is used at link time and for direct and indirect Qt
# dependencies at runtime. It does not configure Qt's plugin discovery.
```

```sh
buck2 build //ui/qt:pluteus --show-output
```

Start the app with the library folder you want to use:

```sh
buck2 run //ui/qt:pluteus -- --library /path/to/library
```

Use **Add** to choose Book, CD, or DVD and enter its fields. Select a row to
inspect its details; use **Edit** to change the saved fields. **Delete** asks
for confirmation before removing the selected item and its image records; the
media files remain on disk.

**Search titles** filters the loaded list by a case-insensitive title substring
without changing its order. Clear the search to show all items. If a selected
title stops matching, its details are cleared. Select **Refresh** to reload
changes made outside the Qt app and reapply the current search.

Select **Set Cover…** or **Add Photo…** to attach an image to the selected item;
canceling the file picker leaves the catalog unchanged. A new cover turns the
previous cover into a photo. Qt displays the library's managed copies, so the
originals can be moved or deleted. **Remove Cover** and **Remove Selected
Photo** remove only the corresponding records, even if a copy is missing or
cannot be displayed. Close and reopen Qt with the same library folder to check
that item data and managed images persist.

The CLI can inspect and manage the same library. Use the item ID from `list`
and the image ID from `image list`:

```sh
buck2 run //cli:pluteus -- --library /path/to/library list
buck2 run //cli:pluteus -- --library /path/to/library image list ITEM_ID
buck2 run //cli:pluteus -- --library /path/to/library image add ITEM_ID /path/to/cover.png --cover
buck2 run //cli:pluteus -- --library /path/to/library image add ITEM_ID /path/to/photo.png
buck2 run //cli:pluteus -- --library /path/to/library image remove IMAGE_ID
```

CLI image additions copy files into the library; removing an image or item
removes its records but keeps managed files. Use Qt **Refresh** to reload CLI
changes without reopening the app.

Run `python3 tools/dev/check.py qt` to build the app and run the offscreen Qt
widget regression test and native checks.

## WinUI 3 (native Windows x64)

Use an x64 Visual Studio Developer PowerShell and a checkout on the Windows
filesystem. Install Windows Buck2 with its bundled prelude, Python 3, Visual
Studio 2022 or Build Tools with the C++ workload and Windows SDK, LLVM
`clang-cl` with C++23 support, and the .NET 10 SDK or newer. Ensure `buck2`,
`clang-cl.exe`, and `dotnet.exe` are on `PATH`. The `clang-cl` must be new
enough for the installed MSVC STL; with Visual Studio 2026 (Clang 22 or newer),
put Visual Studio's `VC\Tools\Llvm\x64\bin` first on `PATH`, as CI does.
Buck2 uses the built-in Windows `tar.exe` to extract ZIP dependencies such as
SQLite; no separate `unzip` is needed with the Buck2 version pinned in CI.

```powershell
buck2 build //ui/winui:pluteus --target-platforms platforms//:windows_x86_64 --show-output
```

Buck2 compiles the core library and C ABI with `clang-cl`, links and stages
`pluteus_c_v2.dll`, then invokes `dotnet build` for WinUI on the same host.
The output is `Pluteus.WinUI.msix`, an x64 package containing the app,
`pluteus_c_v2.dll`, and the Windows App SDK runtime. Running the application
requires the x64 .NET 10 runtime. The package is unsigned by default; sign it with
a trusted code-signing certificate whose subject matches the manifest
publisher (`CN=Pluteus`) before installing it.
Buck2 does not cache the WinUI build action because the .NET SDK and NuGet
packages are outside its build graph.

To build the project directly with `dotnet build`, build `//ui/winui:capi_stage`
with the same platform and pass the staged DLL's absolute path as the
`PluteusNativeDll` property.

The [WinUI workflow](.github/workflows/winui.yml) runs this x64 build and tests CLI
console and redirected output on GitHub's Windows runner for pull requests and `v*` tags.
The CLI writes Unicode to the Windows console without changing its shared code
page, and redirected output is UTF-8. The workflow uploads the unsigned MSIX
as a workflow artifact; it does not sign, publish, or install the package.

## Android (arm64-v8a, API 24+)

On Linux x64, install a C++23-capable Android NDK (r29 works). The toolchain
links with 16 KB ELF alignment for Android 15+ devices that use 16 KB pages.
Point Buck2 at the NDK's LLVM tool directory in `.buckconfig.local`:

```ini
[pluteus]
android_ndk_bin = /path/to/ndk/toolchains/llvm/prebuilt/linux-x86_64/bin
```

Use JDK 17, Gradle 8.11.1, Android SDK Platform 35, and Build Tools 35.0.0
(set `ANDROID_HOME` or use the Gradle project's `local.properties`). Build the
native stage first, then pass it to Gradle for APK packaging:

```sh
jni_dir="$PWD/buck-out/android-jni"
buck2 build //ui/android:jni_libs --target-platforms platforms//:android_arm64 --out "$jni_dir"
gradle -p ui/android "-PpluteusJniLibs=$jni_dir" :app:assembleDebug
```

The Buck2 stage contains `arm64-v8a/libpluteus_jni.so`; there is no separate C++
runtime or C ABI shared object to package. Gradle only requires this stage
when building a variant's native libraries, not for IDE sync, `tasks`, or
`clean`. The APK can also contain Compose's arm64
`libandroidx.graphics.path.so`, which is not part of the Buck2 stage.

The Compose app opens the persistent catalog in its app-private
`files/catalog` directory through JNI and `pluteus_repo_open`. It lists stored
item summaries, opens item details on selection, shows an empty state for a
new catalog, and displays explicit open/read failures. Native handles are
closed with the activity, and JNI copies borrowed C ABI strings before
returning them to Kotlin. Browsing is read-only; editing and search are tracked
separately.

The JNI reopen and error regression test can be run on a connected arm64
device/emulator after staging the native library:

```sh
gradle -p ui/android "-PpluteusJniLibs=$jni_dir" :app:connectedDebugAndroidTest
```

For a populated UI check, create a synthetic catalog with the CLI, including
non-ASCII item text, then copy its closed `catalog.db` to the debug app's
`files/catalog/catalog.db` using `adb shell run-as pluteus.catalog`. Launch the
app and verify the item summary and details, force-stop and relaunch to check
reopening, and use a fresh app data directory to verify the empty state. Test
an unreadable/corrupt catalog separately for the visible open error. Do not use
a personal catalog for these checks. APK build evidence and arm64 runtime
evidence are separate.

## License

Pluteus is licensed under the [MIT License](./LICENSE).
