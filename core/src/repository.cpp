#include "pluteus/repository.hpp"

#include <algorithm>
#include <utility>

namespace pluteus {

bool CatalogRepository::add(CatalogItem item) {
    if (std::ranges::any_of(items_, [&](const auto& existing) { return existing.id == item.id; })) {
        return false;
    }
    items_.push_back(std::move(item));
    return true;
}

const std::vector<CatalogItem>& CatalogRepository::list() const noexcept {
    return items_;
}

std::optional<CatalogItem> CatalogRepository::find_by_id(std::uint64_t id) const {
    const auto it = std::ranges::find(items_, id, &CatalogItem::id);
    return it == items_.end() ? std::nullopt : std::optional<CatalogItem>(*it);
}

} // namespace pluteus
