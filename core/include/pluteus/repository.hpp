#pragma once

#include "pluteus/model.hpp"

#include <optional>
#include <vector>

namespace pluteus {

class CatalogRepository {
public:
    // Ignores item.id and returns the assigned ID.
    std::uint64_t add(CatalogItem item);
    const std::vector<CatalogItem>& list() const noexcept;
    std::optional<CatalogItem> find_by_id(std::uint64_t id) const;

private:
    std::vector<CatalogItem> items_;
};

} // namespace pluteus
