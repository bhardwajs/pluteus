# Front-end invariants

Follow the root development contract. UI code must not directly use core.

- Qt uses the C ABI and Buck2-generated `moc`, `uic`, and `rcc` outputs. Build on
  Linux/WSL with the `qt` check profile.
- WinUI uses the C ABI DLL. Build in a native Windows x64 developer shell with
  `clang-cl.exe` and `dotnet.exe` available, using the `windows` profile.
  MSBuild packages the already staged native library; it does not build core.
- Android Compose calls `bindings/jni/`. On Linux, Buck2 stages
  `arm64-v8a/libpluteus_jni.so` before Gradle packages it. Use the `android`
  profile with the documented SDK, NDK, JDK, and Gradle prerequisites.
- Treat borrowed C ABI views as borrowed; copy strings before their lifetime
  expires. Preserve error reporting and handle destruction.

A successful package build is not runtime validation. For interaction, visual,
or device-specific changes, report separate manual evidence and any untested
platforms. Unsigned MSIX output is not a signed or installed application.
