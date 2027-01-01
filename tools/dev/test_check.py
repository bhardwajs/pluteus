import contextlib
import io
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch
import zipfile

import check


def ubuntu_x64():
    try:
        release = Path("/etc/os-release").read_text(encoding="utf-8").splitlines()
    except OSError:
        return False
    return ("ID=ubuntu" in release and check.platform.system() == "Linux"
            and check.platform.machine() == "x86_64")


class CheckTests(unittest.TestCase):
    def test_wrong_host_fails_before_running_commands(self):
        with patch.object(check.platform, "system", return_value="Linux"), \
                patch.object(check, "run") as run, \
                contextlib.redirect_stderr(io.StringIO()) as errors:
            self.assertEqual(check.main(["windows"]), 1)
        run.assert_not_called()
        self.assertIn("requires native Windows", errors.getvalue())

    def test_missing_prerequisite_is_not_success(self):
        with patch.object(check.platform, "system", return_value="Linux"), \
                patch.object(check.platform, "machine", return_value="x86_64"), \
                patch.object(check.shutil, "which", return_value=None), \
                patch.object(check, "run") as run, \
                contextlib.redirect_stderr(io.StringIO()) as errors:
            self.assertEqual(check.main(["core"]), 1)
        run.assert_not_called()
        self.assertIn("Missing buck2", errors.getvalue())

    def test_command_failure_preserves_exit_code(self):
        with patch.object(check, "require_host"), \
                patch.object(check, "core", side_effect=subprocess.CalledProcessError(7, ["buck2"])), \
                contextlib.redirect_stderr(io.StringIO()) as errors:
            self.assertEqual(check.main(["core"]), 7)
        self.assertIn("exited with 7", errors.getvalue())

    def test_core_failure_does_not_run_later_build(self):
        with patch.object(check, "require_tools"), \
                patch.object(check, "run", side_effect=subprocess.CalledProcessError(1, ["buck2"])) as run:
            with self.assertRaises(subprocess.CalledProcessError):
                check.core()
        self.assertEqual(run.call_count, 1)

    def test_qt_uses_discovered_paths_and_checks_soname(self):
        with tempfile.TemporaryDirectory() as directory:
            include = Path(directory) / "include"
            tools = Path(directory) / "tools"
            (include / "QtWidgets").mkdir(parents=True)
            tools.mkdir()
            for name in ("moc", "uic", "rcc"):
                path = tools / name
                path.touch()
                path.chmod(0o755)
            with patch.object(check, "require_tools"), patch.object(check, "core") as core, \
                    patch.object(check, "run", side_effect=[
                        str(include), str(tools), None, None, "/build/libpluteus_c.so.2",
                        "Library soname: [libpluteus_c.so.2]",
                    ]) as run:
                check.qt()
            core.assert_called_once()
            for index, command, target in [
                (2, "test", "//ui/qt:catalog_window_test"),
                (3, "build", "//ui/qt:pluteus"),
            ]:
                args = run.call_args_list[index].args
                self.assertEqual(args[:2], ("buck2", command))
                self.assertIn(target, args)
                self.assertIn(f"qt.include_dir={include}", args)
                self.assertIn(f"qt.tool_dir={tools}", args)

    def test_qt_missing_tools_fail_before_native_build(self):
        with tempfile.TemporaryDirectory() as directory:
            include = Path(directory) / "include"
            (include / "QtWidgets").mkdir(parents=True)
            with patch.object(check, "require_tools"), patch.object(check, "core") as core, \
                    patch.object(check, "run", side_effect=[str(include), directory]):
                with self.assertRaisesRegex(check.CheckError, "Qt tool moc"):
                    check.qt()
            core.assert_not_called()

    def test_windows_requires_developer_shell(self):
        with patch.object(check, "require_tools"), patch.dict(os.environ, {}, clear=True):
            with self.assertRaisesRegex(check.CheckError, "developer shell"):
                check.windows(Path("unused"))

    def test_windows_rejects_x86_developer_shell(self):
        with patch.object(check, "require_tools"), \
                patch.dict(os.environ, {"VCINSTALLDIR": "test", "VSCMD_ARG_TGT_ARCH": "x86"}):
            with self.assertRaisesRegex(check.CheckError, "x64 target"):
                check.windows(Path("unused"))

    def test_msix_rejects_missing_or_old_abi(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "app.msix"
            for names, valid in [
                (["pluteus_c_v2.dll"], True),
                ([], False),
                (["pluteus_c.dll"], False),
                (["pluteus_c_v2.dll", "pluteus_c.dll"], False),
            ]:
                with self.subTest(names=names):
                    with zipfile.ZipFile(path, "w") as archive:
                        for name in names:
                            archive.writestr(name, b"test")
                    if valid:
                        check.check_msix(path)
                    else:
                        with self.assertRaises(check.CheckError):
                            check.check_msix(path)

    def test_elf_alignment_threshold_and_congruence(self):
        for headers, valid in [
            ("LOAD 0x000000 0x000000 0x000000 0x100 0x100 R E 0x4000", True),
            ("LOAD 0x004000 0x008000 0x008000 0x100 0x100 RW 0x10000", True),
            ("LOAD 0x000000 0x000000 0x000000 0x100 0x100 R E 0x1000", False),
            ("LOAD 0x001000 0x002000 0x002000 0x100 0x100 RW 0x4000", False),
            ("LOAD 0x000000 0x000000 0x000000 0x100 0x100 RW 0x6000", False),
            ("LOAD invalid", False),
            ("", False),
            ("LOAD 0x0 0x0 0x0 0x100 0x100 R 0x4000\n"
             "LOAD 0x0 0x0 0x0 0x100 0x100 RW 0x1000", False),
        ]:
            with self.subTest(headers=headers):
                if valid:
                    check.check_alignment(headers)
                else:
                    with self.assertRaises(check.CheckError):
                        check.check_alignment(headers)

    def test_apk_requires_self_contained_arm64_jni(self):
        expected = "lib/arm64-v8a/libpluteus_jni.so"
        graphics = "lib/arm64-v8a/libandroidx.graphics.path.so"
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "app.apk"
            for libraries, valid in [
                ([expected], True),
                ([graphics, expected], True),
                ([graphics], False),
                ([], False),
                (["lib/x86_64/libpluteus_jni.so"], False),
                ([expected, "lib/x86_64/libandroidx.graphics.path.so"], False),
                ([expected, "lib/arm64-v8a/libc++_shared.so"], False),
            ]:
                with self.subTest(libraries=libraries):
                    with zipfile.ZipFile(path, "w") as archive:
                        archive.writestr("classes.dex", b"test")
                        for name in libraries:
                            archive.writestr(name, b"test")
                    if valid:
                        check.check_apk(path)
                    else:
                        with self.assertRaises(check.CheckError):
                            check.check_apk(path)

    def test_android_requires_explicit_sdk(self):
        with patch.object(check, "require_tools"), patch.object(check, "ndk_tools"), \
                patch.dict(os.environ, {}, clear=True):
            with self.assertRaisesRegex(check.CheckError, "ANDROID_HOME"):
                check.android(Path("unused"))

    def test_ndk_requires_executable_tools(self):
        with tempfile.TemporaryDirectory() as directory:
            with patch.dict(os.environ, {"ANDROID_NDK_HOME": directory}):
                with self.assertRaisesRegex(check.CheckError, "Missing NDK tool"):
                    check.ndk_tools()

    def test_android_packages_only_after_staging_and_alignment(self):
        with tempfile.TemporaryDirectory() as directory:
            sdk = Path(directory) / "sdk"
            (sdk / "platforms/android-35").mkdir(parents=True)
            (sdk / "platforms/android-35/android.jar").touch()
            (sdk / "build-tools/35.0.0").mkdir(parents=True)
            (sdk / "build-tools/35.0.0/zipalign").touch()
            stage = Path(directory) / "output"
            with patch.object(check, "require_tools"), \
                    patch.object(check, "ndk_tools", return_value=Path("/ndk/bin")), \
                    patch.dict(os.environ, {"ANDROID_HOME": str(sdk)}), \
                    patch.object(check, "check_apk"), \
                    patch.object(check, "run", side_effect=[
                        None, "LOAD 0x0 0x0 0x0 0x100 0x100 R E 0x4000", None, None,
                    ]) as run, contextlib.redirect_stdout(io.StringIO()):
                check.android(stage)
            self.assertEqual(run.call_args_list[0].args[0], "buck2")
            self.assertEqual(run.call_args_list[1].args[0], Path("/ndk/bin/llvm-readelf"))
            self.assertEqual(run.call_args_list[2].args[0], "gradle")
            self.assertIn(f"-PpluteusJniLibs={stage / 'jniLibs'}", run.call_args_list[2].args)
            self.assertIn("16", run.call_args_list[3].args)


class BootstrapTests(unittest.TestCase):
    script = check.ROOT / "tools/dev/bootstrap-linux.sh"

    def test_install_requires_explicit_flag(self):
        result = subprocess.run(
            ["bash", str(self.script)], capture_output=True, text=True, check=False,
        )
        self.assertEqual(result.returncode, 2)
        self.assertIn("explicit permission", result.stderr)

    @unittest.skipUnless(ubuntu_x64(), "bootstrap exits early on hosts other than Ubuntu x64")
    def test_corrupt_download_preserves_old_binary_and_cleans_temporary_files(self):
        with tempfile.TemporaryDirectory() as directory:
            home = Path(directory)
            fake = home / "commands"
            fake.mkdir()
            for name, body in {
                "sudo": "import sys\nsys.exit(0)\n",
                "curl": "import pathlib, sys\n"
                        "pathlib.Path(sys.argv[sys.argv.index('-o') + 1]).write_bytes(b'corrupt')\n",
            }.items():
                path = fake / name
                path.write_text(f"#!{sys.executable}\n{body}", encoding="utf-8")
                path.chmod(0o755)
            bin_dir = home / ".local/bin"
            bin_dir.mkdir(parents=True)
            old = bin_dir / "buck2"
            old.write_bytes(b"old binary")
            old.chmod(0o755)
            (bin_dir / "pluteus-buck2-version").write_text("old\n", encoding="utf-8")
            env = dict(os.environ, HOME=str(home), PATH=str(fake) + os.pathsep + os.environ["PATH"])
            result = subprocess.run(
                ["bash", str(self.script), "--install"], env=env,
                capture_output=True, text=True, check=False,
            )
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("FAILED", result.stdout)
            self.assertEqual(old.read_bytes(), b"old binary")
            self.assertEqual(list(bin_dir.glob("pluteus-buck2.*")), [])


if __name__ == "__main__":
    unittest.main()
