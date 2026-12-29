#pragma once

namespace pluteus::sql {

class Db;

// Brings a new or older catalog to the current schema version.
void migrate(Db& db);

// Validates an existing current-version catalog without changing it.
void validate_existing(Db& db);

} // namespace pluteus::sql
