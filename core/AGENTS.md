# Core invariants

Follow the root development contract. Keep core independent of every client.

- Preserve `PRAGMA user_version` migrations and refusal of newer schemas.
  Changes to schema compatibility need maintainer approval.
- Preserve documented ordering, read-snapshot visibility, and WAL checkpoint
  behavior. A snapshot can retain a read transaction; do not accidentally extend
  its lifetime or make reads observe inconsistent catalog states.
- IDs are assigned by the catalog. Preserve validation and error distinctions
  in `include/pluteus/error.hpp` and `include/pluteus/repository.hpp`.
- Use isolated temporary library directories and existing test helpers. Extend
  `tests/repository_test.cpp` for behavior changes; do not introduce a framework
  just to add tests.
- Extend `media_test.cpp` for managed media storage changes.

Run the `core` check profile. Changes to behavior exposed through the C ABI also
need its static/shared tests and review of affected consumers.
