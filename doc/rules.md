# Rules and explanations

Rules assign an explicit ordinary category. They do not create transfers,
change amounts, dates, or split structure, or force a category that is already
set. Only Uncategorized allocations are eligible. There is no parent-category
inheritance.

The evaluator is in [rules engine](rules-engine.md). A rules-off
file has no rule commands.

## Matching and application

- Source-split rules run first, then transaction rules, in list order inside
  each phase. The first categorizing match wins. Transaction rules fill only
  the remaining Uncategorized allocations.
- Matching searches immutable imported fields. Explicit anchors select a whole
  field. Case-insensitive UTF-8 is the default. Invalid patterns and resource
  failures are visible errors.
- A manual field, including a blank, stays until the user replaces it.
  Restore imported values returns eligible text to source ownership when it
  matches the original. A memo written by Set memo is manual.
- Disabled or deleted rules do not reverse earlier assignments.
- Account scope is **All accounts** (default) or one account. All accounts
  means every active account. Archived accounts stay unchanged. Inside those
  accounts, transaction scope is **All transactions** (default) or **New
  transactions only**. Preview is optional and shows one row per eligible
  match, naming that row’s account. Apply, Save and apply, and Save, apply
  and back use both choices. One pass is one commit. A failure writes nothing.
  Save and apply saves the selected definition and applies it together. Undo
  restores the transactions and keeps the saved rule. Rules has no Undo
  button. Cmd+Z, and Ctrl+Z on Windows and Linux, undoes that whole pass when
  it is the newest saved action.
- One Apply is one Undo action, including new and accepted rows in every
  chosen account. Unchanged rows add no Undo members. Rules that run during
  an import stay inside that Import action.
- Accepted-account reapply of a saved rule still has its own preview limit.
  Account and pending previews do not use the old 4,096-row ceiling.
- A live transfer category is left unchanged and named as a skip. A payee
  change on that row can still be written.

## Missing imported categories

Before automatic rules or acceptance, a missing imported category needs an
import-wide choice: create it or use Uncategorized. The choice is durable for
that import.

## Workspace

A file can hold up to 4,096 saved rules, including disabled rules. Removed
rules free a slot. Rules and the ledger menu explain when the file has
reached the limit. See [Rules storage](durable-rules.md) for compatibility.

One searchable list and one expanded editor. One new draft at a time. Save rule
and Discard changes affect the selected definition. Leaving with outstanding
edits offers Save all changes, Discard all changes, or Cancel. Save validates
every outstanding edit and does not apply transactions.

The Rules heading shows the total in the working list, including disabled
rules and the new draft. Removed rules are separate. Positions start at 1.
Search keeps the full list's numbers and total. **Up** and **Down** move one
position in that list. **Move…** takes the desired final position, including
the first or last. Enter moves the row into place and scrolls it into view.
Cancel or Escape leaves the order unchanged. The same rule stays open in
the editor even if another rule moves past it.

Moves are unsaved edits. Select the moved rule and choose **Save rule** to
keep its position, or **Discard changes** to undo the edit. Preview uses
the position that saving the selected rule would give it among the other
saved rules. Neither operation includes unrelated drafts.

Delete rule… is a named confirmation. It removes that definition and does not
reverse transactions. Afterward, select the existing new draft first.

The Apply section has the account box and the Transactions control. It opens
on All accounts. Choosing All accounts does not change the ledger account.
Choosing one account selects it, stays in Rules, keeps drafts, and clears the
preview. Each visit to Rules opens on All accounts. A narrowed choice stays
until it is changed or Rules is left. The match list scrolls independently
from the Rules page. A hidden scrollbar leaves the full Preview and Apply
buttons clickable.

The ledger **Create rule…** command needs exactly one eligible selection. It
does not open the transaction editor. An open transaction does not list which
rule assigned its payee, memo, or category. **Edit rule…** still opens one.
Several targets use the existing chooser.
The ledger draft opens with keyboard focus in **Category**. When forward Tab
selects a different category, focus moves to **Save, apply and back** if the
button is available. Tab with the same category or no matching choice follows
the usual order. Shift+Tab from Category goes back to Memo.
Press Enter or Space with **Save, apply and back** focused to activate it.
Successful activation saves the rule, applies it to every active account
unless the Apply section was limited to one account, and returns through
**Back** to the page that was open before Rules. The transaction list regains
keyboard focus so Up and Down can move the selection. A missing category or a
failed save stays in Rules. **New
rule** and **Copy into new rule** keep **Save and apply rule** and stay in
Rules. An existing rule keeps **Apply rule**, or **Save and apply rule** when
it has unsaved edits, and stays in Rules.

## Retention

Successful close drops full rule-save requests and superseded ruleset
snapshots. It keeps one current baseline, including deleted identities, and any
older definition still referenced by a retained draft, entry, or allocation.
Compact request fingerprints still reject an exact retry and a conflicting
operation id. A failed close keeps the session. Verification checks the
baseline and later saves. It does not replay expired requests.
