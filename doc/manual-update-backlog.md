# Manual update backlog

Manual work through MAN-114 is complete. The next entry is MAN-123.

Owner direction: accumulate the next manual changes here while application work
continues, then update and verify the manual in a later owner-authorized pass.
Logging an item does not authorize editing `manual/` or recapturing pictures.

## How to maintain this log

- After a user-visible change, add an entry with its date, the contract, the
  affected chapters and pictures, and the specific work remaining.
- Distinguish text already updated from outstanding text, screenshots, captions,
  examples, and cross-references. Merge overlapping work so pictures are
  recaptured once against the final UI.
- Keep stable entry IDs. The next entry is MAN-123. Remove an entry from this
  log once the affected content and pictures are in bundled Help.
- Follow [Help contract](help.md). Use synthetic examples.
  Preserve topic and section identifiers. Never use private records.

## Open items

### MAN-115 — Ledger search examples and hint

2026-11-22 · [Ledger search contract](search-ledger.md#search-contract)

The ledger search hint now displays `period:may..june` and `source:`. In
[Search examples](../manual/search-examples.md), use `period:may..june` for
the named-month example and `source:` followed by a space for original-record
examples. Mention that `QIF:` still works and that the search covers QIF, OFX,
QFX, QBO, and ASO. In [Find transactions](../manual/find-transactions.md),
refresh the ledger picture (`transactions-ledger.png`) to show the updated hint.

### MAN-116 — Ledger duplicate comparison

2026-11-22 · [Ledger duplicate resolution](review-sheet.md#ledger-duplicate-resolution)

In [Find transactions](../manual/find-transactions.md), explain the rose edge,
the outlined **Selected** and **Match** rows, and the balance shown for each
candidate. Show the comparison on a synthetic ledger with several candidates
and one chosen match.

### MAN-117 — Startup currency type-ahead

2026-11-23 · [File creation contract](documents.md#creation-and-welcome)

In [Create or open your file](../manual/create-open-file.md), explain that typing
a currency code such as `ZAR` jumps to the match in the open list. Mention that
a short pause starts a fresh search and Enter chooses the highlighted currency.
The existing pictures still apply.

### MAN-118 — Repeated payee warning clears

2026-11-23 · [QIF contract](qif-profile.md)

In [Look at import problems](../manual/review-duplicates-transfers.md#look-at-import-problems),
explain that saving a payee correction or accepting the transaction clears the
warning from Review, the ledger, and the transaction editor. The original QIF
remains available. The existing Review picture still shows the warning before
either action.

### MAN-119 — Rules list selection outline

2026-11-23 · [Rules workspace contract](rules.md#workspace)

In [Rules](../manual/rules.md), refresh `rules-editor.png` and
`rules-preview.png` to show the rule-name, Up, and Down buttons inset within
the selected row. The existing instructions still apply.

### MAN-120 — Account name shows transactions not yet accepted

2026-12-04 · [Ledger and navigation](ledger.md)

In [Accounts](../manual/accounts.md), under “Read and switch accounts,” say
that an account name uses the same yellow as a new transaction when that
account has saved transactions not yet accepted. The open ledger keeps the
selected color. The balance color does not change. Resting on the name tells
how many. Accept transactions still covers the whole file. Recapture sidebar
pictures that show an account with transactions not yet accepted, including
`transactions-ledger.png` and `transactions-search.png` when those accounts
are still new. `accounts-new.png` stays as it is unless a shown account name
should be yellow.

### MAN-121 — Check for updates

2026-12-04 · [Update checks](updates.md)

In [Look after your work](../manual/backup-recovery.md#adjust-how-you-read-and-enter-amounts),
add the **Updates** section: **Check for updates** starts on, **Check for
updates now** always checks, and the line that SpentIt asks GitHub and does
not send the file. Describe **Install**, **Skip this version**, and **Stop
checking**, including that Install closes the file the same way Quit does and
then opens the new version. Say that a skipped version stays quiet until a
newer one is published, and that Stop checking turns the setting off. Mention
that an app opened from the macOS disk image has to be copied to the
Applications folder before it can install an update.

Recapture `settings.png` from a packaged build, or a build configured with
`SPENTIT_UPDATES`. The ordinary help-test build hides this section. The
picture should show the Updates choices above the current-file settings.

### MAN-122 — Settings shortcut

2026-12-05 · [Look after your work](../manual/backup-recovery.md#adjust-how-you-read-and-enter-amounts)

In [Where to find things](../manual/where-to-find.md) and
[Keyboard and mouse](../manual/keyboard-mouse.md), say that **Settings** opens
with **Command-comma** on a Mac and **Ctrl-comma** on Windows and Linux. On a
Mac it is in the SpentIt application menu. On Windows and Linux it is in the
File menu. It is available while a file is open, the same as the sidebar
button. The existing Settings picture still applies.

## Recapturing pictures

An owner-authorized pass that changes pictures uses
[tools/capture_manual_images.py](../tools/capture_manual_images.py). Do not
write captures straight into `manual/images`. Do not point
`SPENTIT_GUIDE_CAPTURE` at `manual/images`.

1. Rebuild the help UI test so the pictures show the current interface:
   `cmake --build build/import-ui-rules-release --target spentit_help_ui_tests -j 2`
2. Run `python3 tools/capture_manual_images.py`. It runs the eleven chapter
   walkthroughs in `tests/ui/help_ui_tests.cpp`, writes pictures to a staging
   directory, and fails if a picture linked from `manual/` is missing or
   unexpected. It also refuses a test binary older than `src/ui` QML or the
   walkthrough source.
3. If a walkthrough fails, update that walkthrough so it still reaches the
   pictured screen, rebuild, and rerun. Leave the other chapters alone.
4. Look at the staged pictures. Update the chapter text, captions, and alt
   text where the screen or the example changed. The script does not edit
   those words.
5. After the staging run has passed and the pictures are the ones to publish,
   run `python3 tools/capture_manual_images.py --install`. That copies the
   linked pictures into `manual/images`.
6. Check the changed topics in bundled Help before removing the backlog entry.
