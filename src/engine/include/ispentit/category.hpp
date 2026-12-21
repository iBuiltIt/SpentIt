#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
namespace ispentit {
enum class CategoryKind { group, leaf };
enum class FieldOwnership { untracked, source, manual, rule };
struct RuleMark {
    std::string identity;
    std::int64_t version = 0;
    bool operator==(const RuleMark&) const = default;
};
struct CategoryBinding {
    std::string identity;
    std::int64_t catalog_revision;
    bool operator==(const CategoryBinding&) const = default;
};
struct CategoryDefinition {
    std::string identity,name,parent;
    CategoryKind kind;
    std::int64_t revision;
    bool archived,deleted;
    bool income = false;
    bool operator==(const CategoryDefinition&) const = default;
};
// One optional colon; normalize separator spacing without changing capitalization.
std::string canonical_category_name(std::string_view);
void validate_category_name(std::string_view);
}
