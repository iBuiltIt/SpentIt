#pragma once
#include <ispentit/import_review.hpp>
#include <optional>
#include <map>

namespace ispentit::app {
struct LinkExclusion {
    std::string identity, field="payee", expression;
    std::int64_t account=0; // zero means dataset-wide
    bool regex=false, removed=false;
    bool operator==(const LinkExclusion&) const = default;
};
struct LinkExclusionPreview {
    std::int64_t generation=0;
    std::vector<std::string> comparisons;
};
enum class ReviewKind { same, link, correction, notice };
enum class ReviewIssueAction { none, inspect, repair, decide_duplicate, view_source, resume, choose_categories };
struct ReviewTransaction {
    imports::Occurrence identity;
    std::int64_t account;
    std::string account_name;
    imports::DraftRow draft;
    bool committed=false;
    std::string note;
    // Presentation defaults relative to the question’s source; never confirm a link.
    std::string suggested_left_allocation={}, suggested_right_allocation={};
    bool transfer_linked=false;
    std::int64_t import_order=0;
    std::vector<imports::Occurrence> duplicate_candidates={};
};
struct ReviewQuestion {
    std::string key;
    ReviewKind kind=ReviewKind::correction;
    std::int64_t account=0;
    std::string account_name, reason, batch;
    std::optional<std::size_t> ordinal;
    std::vector<ReviewTransaction> rows;
    std::string waiting_link={};
    std::int64_t waiting_account=0;
    ReviewIssueAction issue_action=ReviewIssueAction::none;
    std::int64_t import_revision=0;
    std::string category_source={};
};
struct ReviewSheet {
    std::int64_t generation=0;
    std::vector<ReviewQuestion> questions;
    bool can_undo=false;
};
enum class ReviewAction { separate, merge, link, not_linked, accept_missing };
inline constexpr auto rejected_transfer_merge_question = "merge-rejected-transfer";
struct ReviewAnswer {
    std::int64_t generation=0;
    std::string question;
    ReviewAction action=ReviewAction::separate;
    // Separate: empty means the whole group; two means only that pair; one
    // means the origin and its direct candidates (not candidate-to-candidate).
    std::vector<imports::Occurrence> selected;
    std::optional<imports::Occurrence> survivor;
    std::string left_allocation,right_allocation,remainder_category;
    bool split_difference=false;
    // Retained in the request so accepted automatic results can stay marked.
    bool automatic=false;
};
struct UnmergePreview { bool available=false; std::string notice; };
// Only an original successful save can supply the single changed New row
// in the selected account. Rules may also edit other accounts. Posting order,
// amounts, membership, counts and links must be unchanged across all accounts.
struct LedgerDraftUpdate {
    imports::Occurrence identity;
    imports::DraftRow draft;
};
struct ReviewReceipt {
    std::string operation;
    std::size_t linked_pairs=0;
    std::string confirmation={};
    std::int64_t generation=-1;
    std::optional<LedgerDraftUpdate> ledger_update={};
};
struct AutomaticImportReview {
    std::size_t merged=0, linked=0, reopened=0;
};
struct ManualTransferEdit {
    std::map<std::size_t,std::int64_t> destinations;
    std::optional<std::int64_t> confirmed_generation;
};
}
