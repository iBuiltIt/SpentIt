# Search, selection, and bulk ledger changes

Last updated: 2026-11-21

This is the bounded durable QIF experiment; search and bulk actions operate within the selected [account workspace](accounts.md). Requirements and owner decisions are in [ledger contract](ledger.md). See [release schema](release-schema.md) for the file format.

## Selection size

Current ledger range/toggle selection and selection restoration have no fixed row
count ceiling. Rename, Set memo, Restore imported values, Delete, category/account assignment,
and Review decisions/batch Merge likewise have no fixed selection count ceiling.
Batch Merge's former 2,048-group ceiling and matching Undo-reader limit are removed.
Nonempty/unique selections, account ownership, stale-generation checks, relationship
protections, atomic commit, cancellation before the commit seal, retry receipts and
group Undo remain enforced. Preparation loops check cancellation too.

This changes command validation only; formats remain 58/57. The inactive legacy
`preview_bulk`/`apply_bulk` API (gated to format 52, which opening rejects) and its
schema/preview bounds remain unchanged. Historical bulk descriptions below describe
that earlier API. Unrelated parser, regex and duplicate/transfer candidate-search
resource limits are unchanged. Removing a row ceiling is not a claim of constant
memory use or responsiveness at arbitrary sizes.

## Selection shortcuts

With the transaction list or a transaction row focused, the platform Select All
shortcut selects every transaction in the current filtered view, including rows
outside the viewport, and excludes Opening Balance. This is Command+A on macOS
and Ctrl+A on Windows/Linux. Deselect uses the platform binding when available,
with Command+Shift+A on macOS / Ctrl+Shift+A elsewhere as an explicit fallback.
Both are explicit search-result choices: clearing search keeps the resulting
selection, including an intentionally empty one. Empty views are valid no-ops.
Select All retains a selected focus identity where possible, otherwise the first
displayed transaction; Deselect clears the range anchor and selection focus.

These commands only change selection. They retain the open editor and unsaved
text, and do not end session Undo. Text fields keep their own shortcuts; modal
controls retain keyboard ownership. No financial commands or schema changes.
The manual already describes selection shortcuts. Later user-visible changes go in [the backlog](manual-update-backlog.md).

## Search contract

**Option+F** on macOS or **Alt+F** on Windows and Linux moves focus between
Search and the transaction list in an account ledger or report. Press Enter
in Search to apply the query, then use the shortcut again to move to the
results. The search text, applied filter, and selection stay in place while
moving focus. If the list has no rows, focus stays in Search.

**Option+Shift+F** on macOS or **Alt+Shift+F** on Windows and Linux clears
both the search text and the applied filter from Search or the transaction
list. Focus stays where it was. The shortcut uses the same selection
restoration and Save / Discard / Stay guard as the Clear button. Clearing a
report search restores its transaction list within the same report.

- Space-separated terms are case-insensitive Unicode literals combined with AND. A term can match a different field from another term. Double quotes form a phrase within one field. Quoting an entire operator-looking term makes it literal, for example `"regex:word"`.
- `regex:"pattern"` explicitly uses the existing bounded PCRE2 adapter. Inline pattern flags can override case matching. In quoted text, `\"` and `\\` escape a quote and a backslash; other backslashes are preserved for regex syntax. There is no OR/NOT grammar or implicit regex interpretation.
- `period:2026-05-01..2026-06-30` includes both endpoint dates. Full dates accept `YYYYMMDD`, `YYYY-MM-DD`, and `YYYY/MM/DD`; a four-digit year means that whole year. English full month names and three-letter abbreviations use the local current year. `period:may-june` means May 1 through June 30 of that year. Reversed/cross-year month ranges, impossible dates, ambiguous numeric dates, and multiple period clauses are rejected. An ambiguous-date preference has not been added.
- Ordinary matching includes the effective date, payee, transaction memo, allocation category display names and memos, exact formatted total/allocation amounts, chronological balance, and currency code. The bounded record model does not yet have a separate note field.
- Start a search with `source:` followed by a space, as in `source: E-TFR`, to match complete original imported records, including field codes and line breaks. `QIF:` is an alias. Literal terms and `regex:` match the original record, and `period:` filters by the effective ledger date. Entries without an original imported record, including Opening Balance, are excluded. The worker reads retained source bytes and parses them once per batch per query.
- A split-field match includes the complete transaction in filtered totals. Each row shows the account balance immediately after its posting, including when a search hides other postings. Date sort displays the posting sequence forward or backward, including rows on the same day. Payee, Category, Withdrawal, Deposit, and Balance break ties by ledger sequence.
- Running balances accumulate from oldest to newest. A QIF or OFX-family statement is newest first if its original occurrence dates decrease or stay equal throughout and decrease at least once. Its same-day rows use reverse file order in the chronological sequence, so Date newest first displays them in file order. Use file order as chronological within each day for other statements, including one-day and mixed-date exports. The retained dates and positions supply this order for both New and accepted rows in existing documents. Effective dates determine the ledger day. Across statements and other entries, ledger sequence determines the slots within each day. A bank balance may differ where a day spans several imports or includes other entries.
- Invalid syntax, regex execution limits, and cancellation are errors, not successful empty results. An unsuccessful query retains the previously successful filter, rows, totals, and selection and keeps the document open. Query publication happens after successful evaluation.

Engineering rejection boundaries: 4,096 query bytes, 16 text terms, the existing per-pattern PCRE2 limits (including a 64 KiB subject), 256 MiB of subject bytes visited, four million field comparisons, twenty million cancellation/callout checks, and 256 MiB of retained QIF bytes per source query. An oversized QIF record subject is rejected, never truncated. Empty queries use the ordinary ledger path. Work runs on the existing serial worker; these limits do not establish a general responsiveness guarantee.

The reusable PCRE2 adapter now has its own `ispentit_regex` target. Import-workflow builds use it for search even when rules persistence is disabled. `iSpentIt::engine` remains independent of PCRE2, Qt, and concrete storage. The ledger application target has no SQL or Qt dependency.

## Selection and interactions

Click selects a row; Shift selects a displayed range; Cmd/Ctrl toggles individual rows. Arrow, Page Up, Page Down, Home, and End move selection. Page Up and Page Down move one screen. Enter opens the focused record. A text field keeps Page Up and Page Down. Double-click still opens the inline editor. Identity-based selection survives sorting and delegate recycling. Searches remember pre-search multiselection; clearing without an explicit result choice restores it, while choosing results retains those choices. Removed identities drop from selection. Dataset changes clear it. Selection has no fixed row count ceiling under the 2026-11-06 follow-up above.

Returning to an account skips its remembered transaction if Undo removed it.
The account opens with its saved view settings and any surviving selection.

Delete and Change category are available from the ledger context menu; Change category opens a separate category-list dialog; Delete also has a keyboard action. Opening Balance and draft/mixed selections are refused by the repository, regardless of UI selection. Dirty-editor navigation retains Save / Discard / Stay guards.

## Atomic bulk operations

Immutable `bulk_operations` and `bulk_members` record account-scoped changes. The group receipt references the existing financial operation history; member revisions, financial history, dependency stamps, and group membership are written inside one SQLCipher transaction. A group is never implemented by invoking separately committing single-row commands.

A category command explicitly assigns the chosen category, including Uncategorized, to every allocation in every selected committed row. Amounts, split structure, memos, dates, payees, source associations, and original evidence remain unchanged. Category ownership becomes manual and its previous rule mark is cleared. Other field marks remain intact. Removal changes active balance effects while preserving evidence and history. The preview lists every affected allocation and exact before/change/after account totals. Previews are bounded at 4,096 rows, 16,384 allocations, and 16 MiB of text.

Apply recomputes the canonical proposal and checks member revision/dependency tokens, the financial sequence, and catalog revision before writing, then rechecks under the transaction. Stable operation identities and complete group receipts distinguish retries from conflicting reuse. Lost acknowledgements are resolved by durable outcome lookup; unknown outcomes close the session for explicit reopen. A known saved operation whose refresh fails is reported as durably saved, with instructions to inspect history rather than reapply.

Group Undo is an atomic operation over all original members. Any later member change or recorded dependency change blocks the complete group reversal. Restored rule provenance names its retained ruleset snapshot. Group membership is exposed from committed history after reopening. Individual committed-history semantics remain available; the group does not erase per-record history.

Existing experimental-format support remains where already implemented. It is not a compatibility commitment, and no upgrade or migration infrastructure was added.

## Verification

Exercise search and selection through the ledger and report lists. Cover exact
results, invalid queries, hidden selections, batch Undo and both sides of
durable commit. A clean offscreen run is separate from native focus and
accessibility evidence.

## Dataset dates and category selection

Ordinary date text is displayed/searched using the dataset's stored format. Full `period:` dates use that format; named months and four-digit years retain their existing meaning. For the default ISO format, existing unambiguous year-first compact/slash forms remain accepted. Ranges use `..`. Import parsing and text matching with `source:` remain independent of display formatting.

Saving a new file date format updates the explicit dates in active and
remembered per-account `period:` clauses to keep the same calendar bounds.
Other search terms retain their text and match against the new display format
in ordinary ledger search.

`category:Auto` selects rows with a bound category equal to Auto or beginning with Auto followed by the colon separator. `category-exact:Auto` selects only direct Auto assignments. `category:"Auto: Gas"` selects that independent category. Matching is Unicode caseless, names are literal, one category filter is allowed, and raw source mode cannot combine with category filters. Unmapped text does not become a catalog binding through a name match. These are row filters: the displayed withdrawal/deposit totals still sum complete matching transactions, including all splits. Future allocation reports remain separate.
