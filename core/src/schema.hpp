#pragma once

namespace pluteus::sql {

class Db;

// Brings a new or older catalog to the current schema version.
void migrate(Db& db);

} // namespace pluteus::sql
