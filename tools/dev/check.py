#!/usr/bin/env python3
"""Run explicit platform checks without replacing Buck2's build graph."""

import argparse
import configparser
import os
from pathlib import Path
import platform
import shlex
import shutil
import subprocess
import sys
import zipfile


ROOT = Path(__file__).resolve().parents[2]
WINDOWS = ["--target-platforms", "platforms//:windows_x86_64"]
ANDROID = ["--target-platforms", "platforms//:android_arm64"]


class CheckError(Exception):
    pass


def run(*args, capture=False):
    print("+ " + shlex.join(str(arg) for arg in args), flush=True)
    return subprocess.run(
        [str(arg) for arg in args],
        cwd=ROOT,
        check=True,
        stdout=subprocess.PIPE if capture else None,
        text=True,
    ).stdout


def require_tools(*names):
    for name in names:
        if shutil.which(name) is None:
            raise CheckError(f"Missing {name}; install the prerequisites in README.md.")


def require_host(profile):
    expected = "Windows" if profile == "windows" else "Linux"
    if platform.system() != expected:
        raise CheckError(f"{profile} requires native {expected}; this host cannot validate it.")
    if platform.machine().lower() not in ("x86_64", "amd64"):
        raise CheckError(f"{profile} requires an x64 development host.")


def core():
    require_tools("buck2", "clang", "clang++", "ld.lld", "unzip")
    run("buck2", "test", "//core:media_test", "//core/tests:repository_test",
        "//capi/...", "//cli:output_test")
    run("buck2", "build", "//capi:pluteus_c[static]", "//capi:pluteus_c[shared]")


def qt():
    require_tools("pkg-config", "readelf")
    include = run("pkg-config", "--variable=includedir", "Qt6Core", capture=True).strip()
    tools = run("pkg-config", "--variable=libexecdir", "Qt6Core", capture=True).strip()
    if not include or not (Path(include) / "QtWidgets").is_dir():
        raise CheckError("Qt Widgets headers are missing; install Qt 6 development packages.")
    for name in ("moc", "uic", "rcc"):
        path = Path(tools) / name
        if not tools or not path.is_file() or not os.access(path, os.X_OK):
            raise CheckError(f"Qt tool {name} is missing or not executable in {tools!r}.")
    core()
    qt_config = ["--config", f"qt.include_dir={include}", "--config", f"qt.tool_dir={tools}"]
    run("buck2", "test", *qt_config, "//ui/qt:catalog_window_test")
    run(
        "buck2", "build", *qt_config, "//ui/qt:pluteus", "--show-output",
    )
    library = run(
        "buck2", "build", "//capi:pluteus_c[shared]",
        "--show-full-simple-output", capture=True,
    ).strip()
    dynamic = run("readelf", "-d", library, capture=True)
    if "Library soname: [libpluteus_c.so.2]" not in dynamic:
        raise CheckError("Shared C ABI library does not have the ABI v2 SONAME.")


def check_msix(path):
    with zipfile.ZipFile(path) as archive:
        names = archive.namelist()
    if "pluteus_c_v2.dll" not in names or "pluteus_c.dll" in names:
        raise CheckError("MSIX must contain pluteus_c_v2.dll, not the old ABI DLL.")


def windows(output_dir):
    require_tools("buck2", "clang-cl.exe", "dotnet.exe")
    if not os.environ.get("VCINSTALLDIR"):
        raise CheckError("Run from an x64 Visual Studio developer shell.")
    if os.environ.get("VSCMD_ARG_TGT_ARCH", "").lower() not in ("x64", "amd64"):
        raise CheckError("Initialize the Visual Studio developer shell for the x64 target.")
    output_dir.mkdir(parents=True, exist_ok=True)
    output = output_dir / "Pluteus.WinUI.msix"
    run("buck2", "build", "//third_party/sqlite:sqlite", *WINDOWS)
    run("buck2", "test", "//cli:output_test", *WINDOWS)
    run("buck2", "build", "//ui/winui:pluteus", *WINDOWS, "--out", output)
    run("buck2", "test", "//core:media_test", "//core/tests:repository_test",
        "//capi:c_api_test", *WINDOWS)
    check_msix(output)
    print(f"Unsigned package: {output}")


def ndk_tools():
    ndk = os.environ.get("ANDROID_NDK_HOME")
    if ndk:
        tools = Path(ndk) / "toolchains/llvm/prebuilt/linux-x86_64/bin"
    else:
        config = configparser.ConfigParser(interpolation=None)
        config.read(ROOT / ".buckconfig.local")
        value = config.get("pluteus", "android_ndk_bin", fallback="")
        if not value:
            raise CheckError("Set ANDROID_NDK_HOME or pluteus.android_ndk_bin in .buckconfig.local.")
        tools = Path(value).expanduser().resolve()
    for name in ("aarch64-linux-android24-clang++", "llvm-ar", "llvm-readelf"):
        path = tools / name
        if not path.is_file() or not os.access(path, os.X_OK):
            raise CheckError(f"Missing NDK tool {tools / name}; install the documented NDK.")
    return tools


def check_alignment(program_headers):
    loads = [line.split() for line in program_headers.splitlines()
             if line.lstrip().startswith("LOAD ")]
    if not loads:
        raise CheckError("JNI library has no ELF LOAD segments.")
    for fields in loads:
        try:
            alignment = int(fields[-1], 16)
            offset = int(fields[1], 16)
            address = int(fields[2], 16)
        except (ValueError, IndexError) as error:
            raise CheckError("Could not read ELF LOAD segment alignment.") from error
        if alignment < 16384 or alignment & (alignment - 1) or (address - offset) % 16384:
            raise CheckError("JNI ELF LOAD segments must support 16 KB page alignment.")


def check_apk(path):
    with zipfile.ZipFile(path) as archive:
        libraries = [name for name in archive.namelist()
                     if name.startswith("lib/") and name.endswith(".so")]
    jni = "lib/arm64-v8a/libpluteus_jni.so"
    allowed = {jni, "lib/arm64-v8a/libandroidx.graphics.path.so"}
    packaged = set(libraries)
    if jni not in packaged or packaged - allowed or len(packaged) != len(libraries):
        raise CheckError(f"Unexpected APK native libraries: {libraries}")


def android(output_dir):
    require_tools("buck2", "java", "gradle", "unzip")
    tools = ndk_tools()
    sdk = os.environ.get("ANDROID_HOME") or os.environ.get("ANDROID_SDK_ROOT")
    if not sdk:
        raise CheckError("Set ANDROID_HOME to the SDK with Platform 35 and Build Tools 35.0.0.")
    if not (Path(sdk) / "platforms/android-35/android.jar").is_file():
        raise CheckError("Android SDK Platform 35 is missing.")
    zipalign = Path(sdk) / "build-tools/35.0.0/zipalign"
    if not zipalign.is_file():
        raise CheckError("Android SDK Build Tools 35.0.0 are missing.")
    stage = output_dir / "jniLibs"
    output_dir.mkdir(parents=True, exist_ok=True)
    run(
        "buck2", "build", "//ui/android:jni_libs", *ANDROID,
        "--config", f"pluteus.android_ndk_bin={tools}", "--out", stage,
    )
    library = stage / "arm64-v8a/libpluteus_jni.so"
    check_alignment(run(tools / "llvm-readelf", "-lW", library, capture=True))
    run("gradle", "-p", "ui/android", f"-PpluteusJniLibs={stage}", ":app:assembleDebug")
    apk = ROOT / "ui/android/app/build/outputs/apk/debug/app-debug.apk"
    check_apk(apk)
    run(zipalign, "-c", "-P", "16", "-v", "4", apk)
    print(f"Debug package: {apk}")


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("profile", choices=("core", "qt", "windows", "android"))
    parser.add_argument("--output-dir", type=Path, help="Windows/Android staging directory")
    args = parser.parse_args(argv)
    try:
        require_host(args.profile)
        output_dir = (args.output_dir or ROOT / "buck-out/dev" / args.profile).resolve()
        if args.profile == "core":
            core()
        elif args.profile == "qt":
            qt()
        elif args.profile == "windows":
            windows(output_dir)
        else:
            android(output_dir)
    except subprocess.CalledProcessError as error:
        print(f"Check failed: command exited with {error.returncode}.", file=sys.stderr)
        return error.returncode if error.returncode > 0 else 1
    except (CheckError, OSError, configparser.Error, zipfile.BadZipFile) as error:
        print(f"Check failed: {error}", file=sys.stderr)
        return 1
    print(f"{args.profile} build/package checks passed; runtime UI/device checks are separate.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
