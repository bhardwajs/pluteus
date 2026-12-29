# C ABI invariants

Follow the root development contract. This is the only wrapper around core.

- Preserve opaque handles, status values, UTF-8 strings/paths, and the public
  layout in `include/pluteus/c_api.h`. A handle is not concurrently usable.
- Output parameters remain unchanged on failure. Returned strings are borrowed,
  non-null, and expire on the next successful mutation or handle destruction.
  Problem-view strings also expire on the next successful `pluteus_repo_check`
  on the same handle, even if the catalog did not change.
- Preserve snapshot behavior across count, lookup, and enumeration. In-memory
  enumeration uses ID order; file-backed enumeration uses title then ID.
- Keep exported declarations and `src/exports.map` consistent. Do not alias
  ABI v2 library names (`libpluteus_c.so.2`, `pluteus_c_v2.dll`) to older names.
- Review CLI, Qt, WinUI interop, and JNI consumers for contract changes.
  ABI compatibility changes require maintainer approval.

Extend `tests/c_api_test.c` and run the `core` profile, which exercises static
and shared consumers on Linux. Use native Windows checks for affected Windows
interop/packaging and Android checks for affected JNI packaging.
