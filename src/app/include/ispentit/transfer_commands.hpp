#pragma once
#include <ispentit/transfer.hpp>
#include <map>

namespace ispentit::app {
enum class TransferAction { manual, from_draft, accept, commit_local, propose_match, discard_match, clear_local, import_commit, import_discard, merge, retarget, relink, restore, review_undo, resize_generated, release_generated, delete_selection, unmerge };
struct TransferRequest {
    TransferAction action;
    std::string link;
    std::int64_t expected_sequence=0;
    std::optional<imports::Occurrence> origin;
    std::string allocation;
    std::int64_t batch_revision=0;
    std::int64_t destination=0;
    std::optional<Money> amount;
    std::string date,payee,memo;
    std::optional<transfers::BankEvidence> evidence;
    // For Review Undo, mode 0 is a single step; 1/2 restore two account sides.
    // For Unmerge, mode 0 separates two kept transactions; mode 1 restores the recorded link.
    // For merge and retarget, mode 0 releases to a category; mode 1
    // generates or replaces a destination. Facts are the caller's complete request.
    std::string kept;
    int mode=0;
    std::string category_id,category_path,generated_currency;
    std::optional<transfers::Endpoint> generated;
    std::optional<transfers::AllocationFact> left,right;
    std::int64_t right_revision=0;
    // Identity-based category commands retain their selection revision for retry.
    std::int64_t category_generation=-1;
    // Relink events with an origin retain the account choices from the editor.
    std::map<std::size_t,std::int64_t> editor_destinations;
};
struct TransferJournalEntry {
    std::string operation,action,link;
    std::int64_t sequence=0,origin_account=0,destination_account=0;
    Money origin_amount,destination_amount;
    std::string origin_date,destination_date;
    bool unresolved=false;
};
struct TransferView {
    transfers::Link link;
    std::string payee,memo;
    std::int64_t created_sequence;
    // Derived source ownership for the selected account; not part of link history.
    bool source_matched=false;
    // Current persisted relationship revision; excluded from the financial payload.
    std::int64_t sequence=0;
    // Derived bank-source ownership on either account, outside the payload.
    bool link_has_bank_match=false;
};
struct TransferReceipt {
    std::string operation;
    std::int64_t account,sequence;
    Money before,change,after;
};
struct TransferPreview {
    Money before,change,after;
    std::string note;
};
} // namespace ispentit::app
