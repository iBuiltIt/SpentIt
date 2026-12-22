#pragma once
#include <ispentit/committed_changes.hpp>
#include <ispentit/rule_preview.hpp>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ispentit::app {
struct RuleFieldDiff {
    RuleField field;
    std::string allocation; // Empty for transaction payee and memo.
    std::string before_text;
    std::string after_text;
    FieldOwnership before_owner;
    FieldOwnership after_owner;
    std::optional<RuleMark> before_mark;
    std::optional<RuleMark> after_mark;
    bool removed = false;  // Before mark present, after mark absent or different.
    bool assigned = false; // After owner is rule and the mark, owner, or text differs.
};
std::vector<RuleFieldDiff> rule_field_diffs(const imports::DraftRow& before,const RuleProposal& proposal);

struct RuleDefinitionImage {
    std::string identity;
    std::string label;
    bool enabled = true;
    rules::Scope scope = rules::Scope::transaction;
    rules::InputField input = rules::InputField::payee;
    std::string expression;
    rules::Actions actions;
};
struct AccountRuleRequest {
    std::int64_t account=0, generation=0, ruleset_revision=0, catalog_revision=0;
    bool new_only=false, replace_manual=false;
    std::string rule; // Empty selects all enabled rules.
    bool all_accounts=false; // Active accounts. The account field is unused.
};
struct RulePreviewRequest {
    std::string batch;
    std::int64_t batch_revision = -1;
    std::optional<std::vector<RuleDefinitionImage>> editor;
    bool replace_manual = false;
    bool single_rule = false; // Test one definition on the current account.
    bool matches_only = false; // Compact UI results; no retained before/after snapshots.
    bool account_scope = false, new_only = false, changed_only = false;
    std::string saved_rule{};
    bool all_accounts = false; // Active accounts. Ignores the selected account.
    std::optional<std::size_t> editor_position{}; // Zero-based position after removing the selected rule.
};
struct RulePreviewRecord {
    imports::Occurrence identity;
    imports::DraftRow before;
    RuleProposal proposal;
    std::vector<RuleFieldDiff> diffs;
};
struct RulePreviewMatch {
    imports::Occurrence identity;
    std::string date, payee;
    Money amount;
    std::string account;
};
struct RulePreviewResult {
    std::string batch;
    std::int64_t batch_revision = 0;
    std::int64_t ruleset_revision = 0;
    std::int64_t catalog_revision = 0;
    bool replace_manual = false;
    bool unsaved_rules = false;
    std::size_t evaluated = 0;
    std::size_t changed = 0;
    std::size_t raw_matches=0, categorized_matches=0, earlier_matches=0, eligible_matches=0;
    std::vector<RulePreviewRecord> records;
    std::vector<RulePreviewMatch> matches;
    AccountRuleRequest account_request{};
};
struct RuleApplyRequest {
    std::string batch;
    std::int64_t batch_revision = 0;
    std::int64_t ruleset_revision = 0;
    std::int64_t catalog_revision = 0;
    bool replace_manual = false;
};
struct RuleApplyReceipt {
    std::string operation;
    std::string batch;
    std::int64_t batch_before = 0;
    std::int64_t batch_after = 0;
    std::int64_t ruleset_revision = 0;
    std::int64_t catalog_revision = 0;
    bool replace_manual = false;
    std::size_t evaluated = 0;
    std::size_t changed = 0;
};
struct RuleSaveRequest {
    std::vector<RuleDefinitionImage> ordered;
};
struct RuleSaveReceipt {
    std::string operation;
    std::int64_t ruleset_before = 0;
    std::int64_t ruleset_after = 0;
    bool unchanged = false;
    std::vector<std::pair<std::string, std::int64_t>> versions;
};
struct RuleImage {
    std::int64_t revision = 0;
    std::vector<RuleDefinitionImage> ordered;
};
struct RuleTombstone {
    std::string identity;
    std::int64_t version = 0;
    std::string label;
    rules::Scope scope = rules::Scope::transaction;
    rules::InputField input = rules::InputField::payee;
    std::string expression;
    rules::Actions actions;
};
struct RuleAssignment {
    RuleMark mark;
    std::string field;
    std::optional<std::size_t> allocation;
    rules::Scope scope = rules::Scope::transaction;
};
struct RuleMatch {
    std::vector<RuleAssignment> assignments;
    std::vector<rules::Explanation> explanations;
    std::vector<std::string> winner_lines;
    std::string error;
};
struct RuleReapplySkip {
    imports::Occurrence identity;
    std::string allocation;
    std::string payee;
    std::string category;
    std::string note;
};
struct RuleReapplyRecord {
    imports::Occurrence identity;
    imports::DraftRow before;
    imports::DraftRow after;
    std::vector<RuleFieldDiff> diffs;
    std::vector<rules::Explanation> explanations;
    EntryToken expected;
    // Undo restores this ledger operation. Empty on a forward reapply.
    std::string prior_operation;
};
struct RuleReapplyRequest {
    std::int64_t ruleset_revision = 0;
    std::int64_t catalog_revision = 0;
    bool replace_manual = false;
    std::string undo_of;
    std::int64_t preview_sequence = 0;
    std::size_t evaluated = 0;
    std::size_t changed = 0;
    bool operator==(const RuleReapplyRequest&) const = default;
};
struct RuleReapplyPreview {
    RuleReapplyRequest request;
    Money before, change, after;
    std::vector<RuleReapplyRecord> records;
    std::vector<RuleReapplySkip> skips;
    // In-memory live-link stamp. The client request does not carry it.
    std::string protection;
};
struct RuleReapplyReceipt {
    std::string operation;
    RuleReapplyRequest request;
    std::vector<ChangeReceipt> entries;
    Money before, change, after;
};
// Anchor a literal source field, quoting only regex metacharacters. A source
// that contains \E closes the
// quote, emits \\E, and reopens it. Empty source is an empty whole field.
inline std::string quoted_field_pattern(std::string_view text) {
    if(text.find_first_of("\\.^$|?*+()[]{}") == std::string_view::npos)
        return "^"+std::string(text)+"$";
    std::string pattern="^";
    std::size_t index=0;
    while(index<text.size()) {
        pattern+="\\Q";
        const auto end=text.find("\\E",index);
        if(end==std::string_view::npos) {pattern.append(text.substr(index));pattern+="\\E";break;}
        pattern.append(text.substr(index,end-index));
        pattern+="\\E\\\\E";
        index=end+2;
    }
    pattern+="$";
    return pattern;
}
}
