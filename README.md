# pluteus

A personal media catalog and metadata tracker for books, CDs, and DVDs.

## Layout

- `core/`: UI-independent C++ catalog and its opaque C API.
- `apps/cli/`: sample command-line client.
- `apps/desktop/`: placeholder for a Windows or Linux (WSLg) GUI.
- `apps/android/`: Kotlin and JNI scaffold, not yet an Android application.
- `platforms/`, `toolchains/`: target constraints and local system toolchains.
- `tools/compdb.bxl`: clangd compilation database generator.

## Prerequisites

Install Buck2 with its bundled prelude, Clang with C++23 support, LLD,
Python 3, and standard C++ build tools on `PATH`. The system toolchain is
for local builds; the platform definitions do not configure cross-compilation.
Windows and Android builds will require appropriate platform toolchains.
For future Android development, set `sdk_path` (and the NDK path when needed)
in an untracked `.buckconfig.local`:

```ini
[android]
sdk_path = /path/to/android/sdk
ndk_path = /path/to/android/ndk
```

## Build and run

```sh
buck2 build //core:pluteus_core //core:capi //apps/cli:pluteus
buck2 run //apps/cli:pluteus
buck2 test //core:repository_test
buck2 build //apps/desktop:pluteus
ln -sf "$(buck2 bxl //tools/compdb.bxl:generate -- --targets //core/... //apps/cli/...)" compile_commands.json
```

The repository smoke test checks the C++ repository and C API even when
`NDEBUG` is defined.

The JNI target is a scaffold and needs an Android NDK toolchain and JNI headers
before it can be built for Android. When packaging it, keep the filename
`libpluteus_jni.so` so it matches Kotlin's `System.loadLibrary("pluteus_jni")`.
The in-memory repository is intended to be replaceable by persistent storage
such as SQLite with FTS5.
