#include "pluteus/repository.hpp"

#include <algorithm>
#include <utility>

namespace pluteus {

std::uint64_t CatalogRepository::add(CatalogItem item) {
    item.id = items_.size() + 1;
    items_.push_back(std::move(item));
    return items_.back().id;
}

const std::vector<CatalogItem>& CatalogRepository::list() const noexcept {
    return items_;
}

std::optional<CatalogItem> CatalogRepository::find_by_id(std::uint64_t id) const {
    const auto it = std::ranges::find(items_, id, &CatalogItem::id);
    return it == items_.end() ? std::nullopt : std::optional<CatalogItem>(*it);
}

} // namespace pluteus
