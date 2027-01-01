# Agent development

Pluteus uses a tool-neutral development contract in [`AGENTS.md`](../AGENTS.md)
with scoped storage, ABI, and UI guidance. GitHub Copilot has a thin adapter in
`.github/copilot-instructions.md`. Verify instruction discovery on the client
you use; a link alone does not guarantee that another file is loaded.

## Working agreement

A maintainer approves a bounded task with observable acceptance criteria before
assignment. Agents implement it, add focused regression tests, run applicable
checks, and open a PR. Humans approve scope and merge. Use the agent task issue
template and the PR evidence template. Neither launches an automation.

Schema/ABI compatibility decisions, new dependencies, platform changes, and scope
expansion require maintainer input. Do not grant agents merge rights or release
credentials. Instructions and optional review agents are not security controls.

## Reproducible checks

On an isolated Ubuntu x64 environment, or with explicit permission to install
system packages:

```sh
bash tools/dev/bootstrap-linux.sh --install
export PATH="$HOME/.local/bin:$PATH"
python3 tools/dev/check.py qt
```

Bootstrap installs native/Qt prerequisites and the Buck2 release pinned in
`tools/dev/buck2-version`, verifying archive hashes in `tools/dev/buck2.sha256`.
It never overwrites `.buckconfig.local`. On other distributions or shared hosts,
install/use the prerequisites documented in [`README.md`](../README.md).

The native coverage workflow uses the same version pin for its download and
cache key. When updating Buck2, update both pin files from the official release
assets.

| Profile | Host and evidence |
| --- | --- |
| `core` | Linux x64: core/C ABI/CLI tests and static/shared C ABI builds. |
| `qt` | Linux x64: core checks, offscreen Qt widget test and Qt build with discovered tool paths, ABI v2 SONAME. |
| `windows` | Native Windows x64 developer shell: core/C ABI/CLI tests, native/WinUI build, MSIX DLL inspection. |
| `android` | Linux x64: JNI stage, 16 KB ELF alignment, APK build, native library and APK alignment checks. |

Run `python3 tools/dev/check.py PROFILE`; use `python` on Windows. The Windows
and Android profiles accept `--output-dir PATH` for staging. Missing tools,
unsupported hosts, and failing commands produce nonzero results, not skips.
Run helper regression tests with:

```sh
python3 -m unittest discover -s tools/dev -p 'test_*.py'
```

For Android, install the README's SDK Platform 35, Build Tools 35.0.0, NDK r29,
JDK 17, and Gradle 8.11.1. Export `ANDROID_HOME` and either `ANDROID_NDK_HOME`
or set `pluteus.android_ndk_bin` in `.buckconfig.local`. The check requires
`ANDROID_HOME` even if IDE sync uses `ui/android/local.properties`.

Use the existing README compilation database command for clangd. Buck2 remains
the native build owner; the dispatcher is not another build system.

## Copilot on GitHub

`.github/workflows/copilot-setup-steps.yml` prepares an isolated Linux environment
and runs real native/Qt checks. It must reach the default branch before Copilot
uses it, and applies only to sessions running on GitHub Actions, not every cloud
sandbox or local client. A setup failure can still allow the agent to start;
the agent must check prerequisites and report missing validation explicitly.

Default cloud work to core, C ABI, CLI, and Qt. Use native Windows interactive
sessions or Windows CI for WinUI evidence. Do not disable network controls to
enable Windows cloud execution. Android tasks require the separate Android CI
pipeline to be green before autonomous assignment.

Current support differs across clients. See the official
[customization matrix](https://docs.github.com/en/copilot/reference/customization-cheat-sheet)
and [Actions environment documentation](https://docs.github.com/en/copilot/how-tos/copilot-on-github/customize-copilot/customize-cloud-agent/customize-the-agent-environment).

## Review gates and pilot

Existing repository rules require PRs and linear history, but do not currently
require an approving review or passing status checks. Maintainers should require
the unique checks `Qt and native checks`, `Windows checks`, and `Android packaging`
after those workflows have successfully run on GitHub. Require `Development tooling`
as well to protect the helper behavior. Configure human approval according to
available reviewers; do not lock a solo-maintainer repository by requiring an
unavailable second reviewer. Keep human control of merges and do not add an
agent bypass. These are GitHub settings, not effects of adding Markdown files.

Pilot one approved core/C ABI task and one Qt/CLI task. Record setup failures,
scope/boundary corrections, CI reruns, review rework, and completeness of evidence.
Do not invent product tasks or count PR volume/lines of code as success measures.
Build/package evidence is distinct from manual UI/device behavior and signed
release readiness.

Only add reusable skills for repeated procedures demonstrated by the pilot
(for example, Buck2 validation or C ABI changes), and verify discovery on the
actual clients. Defer scheduled agents, autonomous merges, multi-agent
orchestration, hooks, broad MCP access, and prompt catalogs until they solve a
measured problem. An optional Dev Container can reuse the bootstrap later.
