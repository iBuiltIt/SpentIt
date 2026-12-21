#include <tuple>
#pragma once
#include <ispentit/import_repository.hpp>
#include <ispentit/operation_context.hpp>
#include <filesystem>
#include <memory>
#include <set>

namespace ispentit::diagnostics { enum class Code; }

namespace ispentit::storage {
class ImportError : public std::runtime_error {
public:
    ImportError(int code,const char* message):std::runtime_error(message),code_(code){}
    int code() const noexcept { return code_; }
private: int code_;
};
class ImportAuthenticationError final : public ImportError {
public:
    explicit ImportAuthenticationError(int code):ImportError(code,"Unable to authenticate encrypted dataset"){}
};
enum class ImportPhase { before_commit, after_commit, materialize_row, review_row, validate_row };
// Fault-test seam: no UI durability acknowledgement is sent through this hook.
using ImportObserver=std::function<void(ImportPhase)>;
enum class BackupPhase { before_publish, before_publish_sync, before_cleanup,
                         before_cleanup_sync, complete };
// Test seam around non-SQLite publication I/O. Throwing simulates a failed
// boundary; exiting simulates interruption. Never used to acknowledge success.
using BackupObserver=std::function<void(BackupPhase)>;
class ImportStore final : public app::ImportRepository {
public:
    static ImportStore create(const std::filesystem::path&,std::string_view password,
                              std::string_view name,const Currency&,std::string_view today,bool overwrite=false,const app::DatasetOptions& options={});
    // Existing opening verification; an unfinished session always requires recovery verification.
    static ImportStore open_cached(const std::filesystem::path&,std::string_view,
                                   const std::filesystem::path& cache,const app::OperationContext* = nullptr);
    static void probe(const std::filesystem::path&,std::string_view,const app::OperationContext* = nullptr);
    void certify(const std::filesystem::path& cache,const app::OperationContext* = nullptr);
    static ImportStore open(const std::filesystem::path&,std::string_view password, const app::OperationContext* = nullptr);
    ~ImportStore();
    ImportStore(ImportStore&&) noexcept;
    ImportStore& operator=(ImportStore&&) noexcept;
    bool action_preparing() const override;
    app::ActionToken action_token() const override;
    std::optional<app::ActionSummary> action_head() const override;
    std::vector<app::ActionSummary> action_history(std::int64_t, std::size_t) const override;
    app::AccountHistoryPage account_change_history(std::int64_t, std::int64_t, std::size_t, const std::optional<imports::Occurrence>&) const override;
    std::string action_display_label(const app::ActionSummary&) const override;
    std::vector<app::HistoryFieldChange> action_field_changes(const app::ActionSummary&) const override;
    app::UndoPreview preview_undo(std::string_view,const app::ActionToken&) const override;
    std::optional<app::ActionReceipt> undo_action_outcome(std::string_view,const app::UndoPreview&) const override;
    app::ActionReceipt undo_action(std::string_view,const app::UndoPreview&) override;
    std::vector<app::ActionSummary> redo_history() const override;
    app::ActionReceipt redo_action(std::string_view,const app::UndoPreview&) override;
    std::optional<app::ActionReceipt> redo_action_outcome(std::string_view,const app::UndoPreview&) const override;
    app::ConnectedUndoPreview preview_connected_undo(std::string_view,const app::ActionToken&) const override;
    app::ActionReceipt undo_connected(std::string_view,const app::ConnectedUndoPreview&) override;
    std::optional<app::ActionReceipt> undo_connected_outcome(std::string_view,const app::ConnectedUndoPreview&) const override;
    reports::Catalog report_catalog() const override;
    bool definition_import_completed(std::string_view,const app::DefinitionImport&) const override;
    void import_definitions(std::string_view,const app::DefinitionImport&,const app::OperationContext&) override;
    void save_reports(const reports::Catalog&) override;
    std::vector<reports::Entry> report_entries(const std::vector<std::int64_t>&,const app::OperationContext&) const override;
    std::string date_format() const override;
    void set_date_format(std::string_view) override;
    AmountFormat amount_format() const override;
    void set_amount_format(const AmountFormat&) override;
    imports::Occurrence create_manual(std::string_view,const imports::DraftRow&,
        const std::map<std::size_t,std::int64_t>& = {}) override;
    bool manual_outcome(std::string_view) const override;
    void undo_manual(std::string_view,std::int64_t) override;
    std::optional<imports::Occurrence> imported_original(const imports::Occurrence&) const override;
    app::Account account() const override;
    bool transfers_supported() const override { return true; }
    std::int64_t transfer_sequence() const override;
    std::vector<app::TransferView> transfers() const override;
    app::TransferReceipt apply_transfer(std::string_view,const app::TransferRequest&) override;
    app::TransferPreview preview_transfer(const app::TransferRequest&) const override;
    std::optional<app::TransferReceipt> transfer_outcome(std::string_view) const override;
    std::vector<app::TransferJournalEntry> transfer_journal() const override;
    std::vector<app::Account> accounts() const override;
    std::int64_t next_account_identity() const override;
    void select_account(std::int64_t) override;
    std::optional<app::AccountCreation> account_creation_outcome(std::int64_t) const override;
    app::Account create_account(std::int64_t,std::string_view,const Currency&,std::string_view) override;
    void opening(std::int64_t,std::string_view,const Money&) override;
    bool account_selected() const override;
    void release_account_selection() override;
    std::vector<app::Account> archived_accounts() const override;
    app::AccountCommandReceipt rename_account(std::string_view,std::string_view) override;
    app::AccountCommandReceipt archive_account(std::string_view) override;
    app::AccountCommandReceipt reactivate_account(std::string_view) override;
    bool preview_account_deletion() const override;
    app::AccountCommandReceipt delete_account(std::string_view,std::optional<app::ActionToken> = {}) override;
    app::AccountCommandReceipt correct_opening(std::string_view,std::string_view,const Money&) override;
    app::AccountCommandReceipt reassign_currency(std::string_view,const Currency&) override;
    app::AccountCommandReceipt undo_account_operation(std::string_view,std::string_view) override;
    std::optional<app::AccountCommandReceipt> account_command_outcome(std::string_view) const override;
    std::optional<std::string> undoable_account_operation() const override;
    bool account_currency_warning() const override;
    std::vector<app::BatchInfo> batches() const override;
    std::vector<app::ImportGroup> import_groups() const override;
    std::optional<app::ImportGroup> import_group_outcome(std::string_view) const override;
    app::ImportGroup prepare_import_group(std::string_view,std::string_view,qif::DateOrder,const std::vector<app::ImportAccountMapping>&,app::OperationContext&,std::string_view ="qif") override;
    std::vector<app::MissingImportCategories> missing_import_categories() const override;
    void resolve_import_categories(std::string_view,const std::vector<std::string>&,app::OperationContext&) override;
    app::ImportGroup resume_import_group(std::string_view,app::OperationContext&) override;
    bool cleanup_incomplete_imports(std::string_view source = {}) override;
    bool startup_import_cleanup() const override;
    void abort_import_group(std::string_view) override;
    void resolve_import_transfers(std::string_view,app::OperationContext&) override;
    void review_import_balance(std::string_view,std::size_t,std::int64_t,app::ReportedBalanceChoice,std::string_view) override;
    app::BatchInfo ingest(std::string_view,std::string_view,qif::DateOrder) override;
    app::BatchInfo ingest_controlled(std::string_view,std::string_view,qif::DateOrder,app::OperationContext&) override;
    app::BatchInfo resume(std::string_view,std::int64_t,app::OperationContext&) override;
    std::string evidence(std::string_view) const override;
    qif::Result parsed_source(std::string_view,const std::function<void()>& = {}) const override;
    app::ImportRepairProgress repair_progress(std::string_view) const override;
    std::string record_evidence(const imports::Occurrence&) const override;
    app::RowView row(const imports::Occurrence&) const override;
    void save(const imports::Occurrence&,std::int64_t,const imports::DraftRow&) override;
    void decide(const imports::Occurrence&,std::int64_t,const imports::Decision&) override;
    void discard(std::string_view,std::int64_t) override;
    app::Receipt commit(std::string_view,std::int64_t,std::string_view) override;
    std::optional<app::Receipt> outcome(std::string_view) const override;
    std::optional<app::Receipt> durable_outcome(std::string_view) const override;
    std::vector<app::LedgerRow> ledger(bool) const override;
    std::vector<app::LedgerRow> current_ledger() const override;
    Money balance() const override;
    std::vector<std::pair<std::int64_t,Money>> balances() const override;
    std::map<std::int64_t,std::size_t> unaccepted_counts() const override;
    bool categories_supported() const override;
    std::vector<app::AccountAlias> account_aliases() const override;
    std::optional<std::int64_t> resolve_account_name(std::string_view) const override;
    app::CategoryCatalog category_catalog() const override;
    app::CategoryPreview preview_category_change(const app::CategoryRequest&) const override;
    app::CategoryReceipt apply_category_change(std::string_view,const app::CategoryRequest&,std::int64_t,std::optional<app::ActionToken> = {}) override;
    std::optional<app::CategoryReceipt> category_change_outcome(std::string_view) const override;
    std::vector<app::CategoryReceipt> category_history(std::string_view) const override;
    app::CategoryDisplay resolve_category(std::string_view) const override;
    app::ChangeReceipt apply_committed_change_with_catalog(std::string_view,const app::ChangeRequest&,const app::EntryToken&,std::int64_t,std::int64_t) override;
    bool committed_changes_supported() const override;
    app::CommittedEntry committed_entry(const imports::Occurrence&) const override;
    std::vector<app::CommittedHistoryItem> committed_history(const imports::Occurrence&) const override;
    std::vector<app::CommittedChangeSummary> committed_changes(std::int64_t before_sequence=0,std::size_t limit=50) const override;
    app::ChangePreview preview_committed_change(const app::ChangeRequest&) const override;
    app::ChangeReceipt apply_committed_change(std::string_view,const app::ChangeRequest&,const app::EntryToken&,std::int64_t) override;
    std::optional<app::ChangeReceipt> committed_change_outcome(std::string_view) const override;
    Money committed_balance() const override;
    std::vector<app::AccountBalance> account_balances() const override;
    bool bulk_supported() const override;
    std::string bulk_group(std::string_view) const override;
    app::BulkPreview preview_bulk(const app::BulkRequest&) const override;
    app::BulkReceipt apply_bulk(std::string_view,const app::BulkPreview&) override;
    std::optional<app::BulkReceipt> bulk_outcome(std::string_view) const override;
    std::optional<Money> projected_balance() const override;
    bool rules_supported() const override;
    app::RuleImage rule_image() const override;
    std::vector<app::RuleTombstone> rule_tombstones() const override;
    app::RuleSaveReceipt save_rules(std::string_view,const app::RuleSaveRequest&,std::int64_t,const app::OperationContext&) override;
    std::optional<app::RuleSaveReceipt> rule_save_outcome(std::string_view) const override;
    app::ReviewReceipt save_and_apply_rules(std::string_view,const app::RuleSaveRequest&,std::int64_t,const app::AccountRuleRequest&,const app::OperationContext&) override;
    app::ReviewReceipt apply_account_rules(std::string_view,const app::AccountRuleRequest&,const app::OperationContext&) override;
    bool can_undo_account_rules() const override;
    app::ReviewReceipt undo_account_rules(std::string_view) override;
    app::RulePreviewResult preview_pending_rules(const app::RulePreviewRequest&,const app::OperationContext&) const override;
    app::RuleApplyReceipt apply_pending_rules(std::string_view,const app::RuleApplyRequest&,const app::OperationContext&) override;
    std::optional<app::RuleApplyReceipt> rule_apply_outcome(std::string_view) const override;
    app::RuleMatch match_saved_rules(const imports::Occurrence&,const app::OperationContext&) const override;
    app::RuleReapplyPreview preview_rule_reapply(bool,std::string_view,const app::OperationContext&) const override;
    app::RuleReapplyReceipt apply_rule_reapply(std::string_view,const app::RuleReapplyRequest&,const app::OperationContext&) override;
    std::optional<app::RuleReapplyReceipt> rule_reapply_outcome(std::string_view) const override;
    std::string rule_reapply_group(std::string_view) const override;
    void verify(const app::OperationContext* = nullptr) const;
    void backup_to(const std::filesystem::path&,std::string_view password,
                   const BackupObserver& observer = {}, const app::OperationContext* context = nullptr) const;
    // Rewrites every page under a new key. Failure leaves the previous key in place.
    enum class RekeyResult { committed, committed_unconfirmed };
    RekeyResult rekey(std::string_view key);
    void observer(ImportObserver);
    bool transaction_accepted(const imports::Occurrence&) const override;
    app::ImportResult import_result(std::string_view) const override;
    std::vector<app::UndoableImport> undoable_imports() const override;
    app::RollbackReview review_import_undo(std::string_view) const override;
    app::RollbackReceipt undo_import(std::string_view,std::string_view,std::int64_t) override;
    std::optional<app::RollbackReceipt> import_undo_outcome(std::string_view,std::string_view) const override;
    app::RollbackReview rollback_review() const override;
    app::RollbackReceipt rollback_account(std::string_view,std::int64_t) override;
    std::optional<app::RollbackReceipt> rollback_outcome(std::string_view) const override;
    std::vector<app::LinkExclusion> link_exclusions() const override;
    app::LinkExclusionPreview preview_link_exclusion(const app::LinkExclusion&) const override;
    app::ReviewReceipt save_link_exclusion(std::string_view,const app::LinkExclusion&,std::int64_t) override;
    app::ReviewSheet review_sheet() const override;
    app::ReviewSheet preview_rejected_transfer_merge(const std::vector<imports::Occurrence>&) const override;
    std::vector<app::ReviewAnswer> automatic_review_plan(const std::vector<std::string>&,bool,bool) const override;
    app::ReviewReceipt link_review_group(std::string_view,const app::ReviewAnswer&,const app::OperationContext&) override;
    app::ReviewReceipt answer_automatic_review(std::string_view,const app::ReviewAnswer&) override;
    void save_automatic_import_review(std::string_view,const std::vector<app::ReviewAnswer>&,const app::OperationContext&) override;
    app::AutomaticImportReview review_completed_import(std::string_view,const std::vector<std::string>&,bool,bool,const app::OperationContext&) override;
    void local_preferences_changed() override;
    std::string local_preferences_identity() const override;
    std::vector<std::string> pending_review_links() const override;
    std::vector<imports::Occurrence> merge_survivors() const override;
    app::UnmergePreview preview_unmerge(const std::vector<imports::Occurrence>&) const override;
    bool can_unmerge(const std::vector<imports::Occurrence>&) const override;
    std::string unmerge_notice(const std::vector<imports::Occurrence>&) const override;
    app::ReviewReceipt unmerge(std::string_view,const std::vector<imports::Occurrence>&) override;
    app::ReviewReceipt merge_review_batch(std::string_view,const std::vector<app::ReviewAnswer>&,const app::OperationContext&) override;
    app::ReviewReceipt answer_review(std::string_view,const app::ReviewAnswer&) override;
    app::ReviewReceipt assign_categories(std::string_view,const app::CategorySelection&,const app::OperationContext&) override;
    app::ReviewReceipt assign_transfer_batch(std::string_view,const std::vector<app::TransferRequest>&,const app::OperationContext&) override;
    bool can_undo_transfer_assignment() const override;
    std::int64_t ledger_edit_generation() const override;
    app::DeletionPreview preview_deletion(const app::LedgerSelectionEdit&,const app::OperationContext&) override;
    app::ReviewReceipt edit_transactions(std::string_view,const app::LedgerSelectionEdit&,const app::OperationContext&) override;
    app::ReviewReceipt edit_transaction(std::string_view,const imports::Occurrence&,std::int64_t,const std::optional<app::EntryToken>&,const imports::DraftRow&) override;
    app::ReviewReceipt edit_manual_transfer(std::string_view,const imports::Occurrence&,std::int64_t,const imports::DraftRow&,const app::ManualTransferEdit&) override;
    bool can_undo_transaction_edit(std::string_view) const override;
    app::ReviewReceipt undo_transaction_edit(std::string_view,std::string_view) override;
    app::ReviewReceipt undo_review(std::string_view) override;
    std::optional<app::ReviewReceipt> review_outcome(std::string_view) const override;
    app::AcceptanceReview acceptance_review(const std::set<std::int64_t>& = {}) const override;
    app::AcceptanceReceipt accept_all(std::string_view,bool=false,const std::set<std::int64_t>& = {}) override;
    std::optional<app::AcceptanceReceipt> acceptance_outcome(std::string_view) const override;
private:
    std::vector<app::TransferView> manual_creation_links(std::string_view) const;
    std::set<std::string> action_categories(const app::ActionSummary&,bool) const;
    bool deletion_affects_action(const app::ActionSummary&,std::int64_t,std::string_view,bool) const;
    bool deletion_clears_history(std::int64_t,std::string_view) const;
    void expire_deletion_history();
    void require_unused_category(std::string_view) const;
    struct RedoFrame;
    RedoFrame capture_redo(const app::ActionSummary&) const;
    imports::Occurrence redo_occurrence(imports::Occurrence) const;
    app::TransferRequest redo_transfer(app::TransferRequest,std::string_view);
    app::ReviewAnswer redo_review_answer(app::ReviewAnswer) const;

    void publish_review_action(std::string_view);
    void verify_action_restorations() const;
    void undo_acceptance(std::string_view,std::string_view);
    void record_acceptance_action(std::string_view,std::string_view,const std::vector<app::TransferView>&,std::string_view,std::size_t);
    void record_transaction_action(std::string_view,std::string_view,std::string_view,const std::vector<std::string>&);
    app::HistoryActionView history_view(const app::ActionSummary&, std::int64_t account, bool with_balance, bool named_only) const;
    bool history_touches(const app::ActionSummary&, std::int64_t account) const;
    bool history_includes(const app::ActionSummary&, const imports::Occurrence&) const;
    std::set<imports::Occurrence> history_occurrences(const app::ActionSummary&) const;
    std::vector<app::ActionSummary> connected_actions(std::string_view) const;
    std::vector<std::string> connected_undo_blockers(const std::vector<app::ActionSummary>&) const;
    bool connected_undo_blocked(const std::vector<app::ActionSummary>&) const;
    bool history_offer(const app::ActionSummary&, std::int64_t account, bool& undoable, std::string& wait) const;
    app::ConnectedUndoLine connected_line(const app::ActionSummary&) const;
    // Sources that still associate their occurrences with this source's ledger
    // rows, and only when those rows still have financial revisions. Empty when
    // Undo can retire or delete this source.
    std::vector<std::string> import_undo_holders(std::string_view) const;
    bool import_undo_held(std::string_view) const;
    std::vector<app::HistoryFieldChange> history_named_fields(const app::ActionSummary&) const;
    void begin_import_action(std::string_view,std::string_view);
    void complete_import_action(std::string_view,bool awaiting_decision=false);
    struct LinkUnmergeStep {
        app::TransferView current,next;
        int mode=1;
    };
    struct LinkUnmergePlan {
        std::vector<LinkUnmergeStep> steps;
        bool restores_generated=false;
        std::string restored_where;
        std::string source_answer;
        std::string selection_request;
    };
    struct ImportUndoPlan {
        app::RollbackReview review;
        std::vector<std::string> link_answers;
        std::map<std::string,LinkUnmergePlan> baseline_unmerges;
        bool has_financial_history=false;
        std::vector<std::pair<std::string,std::int64_t>> batches;
        std::set<std::string> retiring;
    };
    std::vector<app::UndoableImport> import_candidates(std::string_view source) const;
    ImportUndoPlan plan_import_undo(std::string_view) const;
    void plan_import_links(std::string_view,ImportUndoPlan&,std::vector<app::TransferView>&) const;
    app::RollbackReceipt undo_linked_import(std::string_view,std::string_view,const ImportUndoPlan&);
    app::RollbackReceipt rollback_scope(std::string_view,std::int64_t,std::string_view,bool collecting=false,const ImportUndoPlan* plan=nullptr);
    std::vector<imports::Occurrence> duplicate_candidates(const qif::Record&,std::string_view,bool first_only) const;
    app::Receipt publish_review(std::string_view,std::int64_t,std::string_view);
    void accept_local(std::string_view,const app::TransferRequest&);
    void prepare_review(bool clean_open=false,const std::set<imports::Occurrence>* duplicate_endpoints=nullptr);
    struct RetainedRowReads {
        std::int64_t epoch;
        std::set<imports::Occurrence> changed;
        bool account_rules=false;
    };
    bool refresh_draft_readiness(const RetainedRowReads&,std::optional<app::LedgerDraftUpdate>&);
    std::optional<app::RowView> readiness_replacement(const imports::Occurrence&,std::int64_t) const;
    void retain_draft_sheet(const RetainedRowReads&);
    void read_review_header(app::ReviewSheet&) const;
    std::optional<app::LedgerDraftUpdate> finish(const std::function<void()>&,bool compatible=false,bool import_state_unchanged=false,
                                                 const RetainedRowReads* retained=nullptr,const RetainedRowReads* duplicate=nullptr);
    void require_account_name(std::string_view,std::int64_t) const;
    std::optional<std::string> transfer_name(std::string_view) const;
    std::optional<std::pair<std::string,std::string>> automatic_link_allocations(const app::ReviewTransaction&,const app::ReviewTransaction&,const std::vector<app::TransferView>&,bool unique=true) const;
    bool review_link_category(std::string_view,std::int64_t counterpart_account) const;
    void require_qif_transfers(const imports::Occurrence&,const imports::DraftRow&,const std::set<std::tuple<std::string,std::size_t,std::string>>&) const;
    void resolve_group_transfers(std::string_view,const app::OperationContext&);
    app::ImportGroup import_group(std::string_view,bool stream_sources=false) const;
    void require_group_ready(std::string_view) const;
    std::set<std::string> financial_group_batches(std::int64_t) const;
    const std::vector<qif::CategoryDefinition>& source_categories(std::string_view batch) const;
    imports::DraftRow resolve_repaired_categories(std::string_view,const imports::DraftRow&) const;
    void stage_import_categories(std::string_view,const app::OperationContext&);
    void finish_import_categories(std::string_view,const app::OperationContext&);
    void publish_import_categories(std::string_view batch);
    imports::DraftRow bind_import_categories(std::string_view batch,const imports::DraftRow&) const;
    void start_import_groups(const std::set<std::string>&,std::string_view);
    void prune_session(const app::OperationContext*);
    void require_session_history(std::string_view) const;
    void verify_import_groups(const app::OperationContext*) const;
    std::vector<app::TransferView> all_transfers() const;
    Money local_transfer_total(std::int64_t,bool projected) const;
    std::vector<app::LedgerRow> local_transfer_ledger(bool) const;
    void verify_transfers(const app::OperationContext*) const;
    void require_unlinked(const imports::Occurrence&) const;
    bool transfer_linked(const imports::Occurrence&) const;
    std::optional<std::string> active_unmerge(const std::vector<imports::Occurrence>&) const;
    std::optional<LinkUnmergePlan> link_unmerge_plan(const std::vector<imports::Occurrence>&,std::string_view identity={}) const;
    std::set<imports::Occurrence> write_unmerge_links(std::string_view,const LinkUnmergePlan&,std::string_view source={});
    app::ReviewReceipt unmerge_link(std::string_view,const LinkUnmergePlan&);
    struct DeletionPlan;
    DeletionPlan plan_deletion(const app::LedgerSelectionEdit&,const app::OperationContext&) const;
    app::ReviewReceipt delete_transactions(std::string_view,const app::LedgerSelectionEdit&,const app::OperationContext&);
    app::ChangePreview preview_change(const app::ChangeRequest&,bool links,std::optional<Money> balance={}) const;
    struct EntryLinkPlan {
        std::vector<app::TransferView> changed;
        std::string relationship;
        std::string stamp;
    };
    EntryLinkPlan plan_entry_links(const std::vector<app::TransferView>&,const imports::Occurrence&,const imports::DraftRow&,const imports::DraftRow&,bool remove) const;
    app::ReviewReceipt edit_transaction_impl(std::string_view,const imports::Occurrence&,std::int64_t,const std::optional<app::EntryToken>&,const imports::DraftRow&,const app::ManualTransferEdit*);
    EntryLinkPlan plan_restore(std::string_view) const;
    bool later_relationship_blocks(const imports::Occurrence&,std::string_view) const;
    void write_entry_links(std::string_view,std::int64_t,app::TransferAction,std::int64_t,const std::vector<app::TransferView>&,const std::optional<imports::Occurrence>& = {},const std::map<std::size_t,std::int64_t>& = {});
    Money transfer_import_transition(std::string_view,std::string_view,bool,const std::set<std::string>& retiring_batches={});
    Money transfer_import_adjustment(std::string_view) const;
    std::set<std::size_t> protected_import_rows(std::string_view) const;
    app::Account account_by_id(std::int64_t) const;
    std::vector<app::BatchInfo> batches_for(std::int64_t) const;
    Money committed_for(std::int64_t) const;
    Money balance_for(std::int64_t) const;
    enum class LedgerRead { display, review };
    std::vector<app::LedgerRow> ledger_rows(bool,bool,LedgerRead=LedgerRead::display) const;
    std::optional<Money> projected_for(std::int64_t) const;
    app::Account account_for_batch(std::string_view) const;
    void require_account(std::string_view) const;
    std::vector<app::ReviewAnswer> automatic_review_plan(const app::ReviewSheet&,const std::vector<std::string>&,bool,bool,const std::set<imports::Occurrence>&) const;
    app::ReviewReceipt write_automatic_review(std::string_view,const app::ReviewAnswer&,std::string_view parent);
    app::ReviewReceipt write_review_batch(std::string_view,const std::vector<app::ReviewAnswer>&,const app::OperationContext&);
    app::ReviewReceipt write_review_answer(std::string_view,const app::ReviewAnswer&,const app::ReviewSheet&,std::string_view parent={});
    void restore_review_answer(std::string_view operation,std::string_view answer);
    struct ReviewRestore {std::int64_t prior,result;std::string child;};
    void write_review_row(std::string_view,std::string_view,const imports::Occurrence&,const imports::DraftRow&,const imports::Decision&,bool,bool=false,bool=true,std::optional<std::int64_t> = {},std::optional<Money> = {},Money* = nullptr,const app::CommittedEntry* = nullptr,const ReviewRestore* = nullptr);
    bool review_draft_undo(const imports::Occurrence&,std::int64_t,const imports::DraftRow&) const;
    imports::DraftRow review_draft(const imports::Occurrence&,std::int64_t,bool historical_currency=false) const;
    void generate_explicit_transfers(app::OperationContext* context=nullptr);
    app::ReviewSheet build_review_sheet(const std::vector<app::LinkExclusion>&,
                                       const std::set<imports::Occurrence>& rejected_pair={},
                                       const std::vector<app::TransferView>* projected_links=nullptr) const;
    struct ImportLinkReopen {
        LinkUnmergePlan unmerge;
        std::set<imports::Occurrence> participants;
    };
    std::vector<ImportLinkReopen> import_links_to_reopen(const std::vector<std::string>&,const app::OperationContext&) const;
    std::set<imports::Occurrence> reopened_link_participants() const;
    app::AutomaticImportReview write_automatic_import_review(std::string_view,const std::vector<app::ReviewAnswer>&,const app::OperationContext&);
    app::ReviewSheet rejected_transfer_merge(const std::set<imports::Occurrence>&,
                                            const imports::Occurrence* extra=nullptr) const;
    void verify_link_exclusions() const;
    struct Impl;
    std::unique_ptr<Impl> impl_;
    explicit ImportStore(std::unique_ptr<Impl>);
    imports::DraftRow canonical_draft(const imports::Occurrence&,const imports::DraftRow&,const std::optional<imports::DraftRow>&,std::int64_t,bool entry,bool check_assignment=true) const;
    void initialize_categories();
    void write_category_change(std::string_view,const app::CategoryPreview&);
    void verify_categories(const app::OperationContext* context) const;
    app::EntrySnapshot entry_snapshot(const imports::Occurrence&,std::int64_t,const qif::Record* = nullptr) const;
    std::vector<app::DependencyStamp> dependencies(const imports::Occurrence&,std::int64_t history_before=0) const;
    void verify_committed(const app::OperationContext* = nullptr) const;
    void verify_rules(const app::OperationContext*, diagnostics::Code& check) const;
    void verify_bulk(const app::OperationContext* = nullptr) const;
    void verify_rule_reapply(const app::OperationContext* = nullptr) const;
    void verify_account_commands(const app::OperationContext* = nullptr) const;
    app::Account command_account(bool money_edit) const;
    void populate(std::string_view,std::string_view,const qif::Result&,std::int64_t,const app::OperationContext*);
    // A saved revision change still names the same import when the original
    // date, amount, payee and bank id match and the transaction was not removed.
    bool duplicate_source_still_matches(const app::RowView&,std::int64_t revision) const;
    struct GroupedRowReads;
    app::RowView load_row(const imports::Occurrence&, bool candidates, GroupedRowReads* = nullptr) const;
    static ImportStore connect(const std::filesystem::path&,std::string_view,bool,const app::OperationContext* = nullptr,bool overwrite=false,const std::filesystem::path& cache={},bool activate=true);
};
} // namespace ispentit::storage
