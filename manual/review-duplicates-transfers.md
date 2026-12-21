---
id: review-duplicates-transfers
title: Review duplicates and link transfers
order: 6
keywords: duplicate, merge, unmerge, link, transfer, matching, automatic, payment, fee, survivor, undo, unlink
---

# Review duplicates and link transfers

Two entries can mean two very different things. Two imports of your
Market purchase may describe one purchase. A payment from Chequing
to Credit card belongs in both accounts.

For a duplicate purchase, **Merge** keeps one transaction in the account.
**Link** connects the two sides of a transfer between accounts.

Open **Review** in the sidebar. Read the question above each group
before you answer it. **Accept transactions** is at the bottom and
covers every account.

Tab to the list of questions. Press **Up** or **Down** to move to a
question, then press **Enter** to open its first transaction.

A recognized repeat of an accepted import does not need another Review
answer, even after you edit the transaction. If the matched entry was
removed or its original details no longer agree, answer the question about
whether it is already imported or a separate transaction. **Accept anyway**
does not add that unresolved entry again.

## Is it the same purchase? {#is-it-the-same-purchase}

Under **Possible duplicates**, compare the date, amount and payee
with your statement. Each row is marked **New** or **Accepted**.
Expand the category’s split count to see its parts and memos. Two
purchases with the same date and amount can still be separate purchases.

A later download can date the same purchase one day earlier or later.
If that date is earlier than the newest accepted transaction in the
account, Review may ask **Are these the same? Dates differ.** You may
see both dates in one group, with the day between them. Compare the
dates. Two purchases on neighboring days can still be separate.
**Select all merges** skips a group whose dates differ.

- **Merge 2 rows** keeps one transaction for a pair that describes
  the same event.
- **Keep separate** remembers that they are different.
- For more than two entries, there is no **Include match**. Check the
  two rows that belong together. Until two are checked, the button says
  **Select rows to merge**. With two checked, it says **Merge 2 selected
  rows** when one of them is kept for you, or **Merge 2 selected rows…**
  when you still need to choose which one to keep. Three or more checks
  in that group are left as they are.
- **Show in ledger** opens one of the entries in its account.
- **Inspect** opens the entry in its account ledger, among the
  surrounding transactions. Use **Back** to return to the same question
  with your choices still in place.

If asked **Choose the transaction to keep**, choose the entry whose
current details you want to retain. Its payee, memo, categories and
splits stay; Merge does not combine everyone’s edited fields.

![Choose the transaction to keep dialog offering the Market groceries and Market entries for the same 42.18 purchase.](images/review-keep.png)
*Choose the Market entry with the details you want to keep.*

With one accepted entry, iSpentIt normally keeps that entry without
asking. A manually entered transaction takes priority when matching
it to an import: the manual entry stays and gains its imported original.
Without automatic Merge enabled, you still choose whether to merge the pair.

When one entry is kept, a manual or automatic merge gives it an indigo
**Merged** mark, even if it was already accepted. The mark stays when
you reopen the file. When you’ve checked the result, choose **Accept
transactions** at the bottom right of Review to clear the mark, even
if there are no new transactions.

![Review with Accept transactions at the bottom right and no questions left.](images/review-accept-marks.png)
*Use Accept transactions to clear the mark after checking the merge.*

### Merge several matches

**Select all merges** marks every ready pair that shares a date.
Check **Include match** beside a pair you have compared. Choose the
entry to keep if asked. The label changes to **Selected match** with
a number. A group of more than two has no **Include match**; check
its rows instead, as described above.

**Apply decisions** at the top saves your selected merges along with
any transfer decisions you’ve checked. For a larger group, it includes
the two checked rows if iSpentIt already knows which one to keep. Use
the group’s own button if you still need to choose.

Two rows left afterwards come back as an ordinary pair, with **Include
match**. A single remaining row stays in the account and leaves Review.

## Is it a payment between accounts? {#is-it-a-payment-between-accounts}

Our card payment is **-36.18 in Chequing** and **+36.18 in Credit card**.
The bank might date it January 28 and the card provider January 29.
These are two postings of one transfer, not a duplicate purchase.

When that payment is in both imported files, Review asks once. The
question appears on the withdrawal’s card when both sides offer the
same choice. The number in **Review (n)** includes it once. If only
the deposit offers a choice, it stays on the deposit’s card. For
example, a card payment received may point back to Chequing even
when the withdrawal has no transfer destination.

In a transfer question, check both account names, the signs and the dates.
Straightforward pairs with equal amounts start checked at the top.
Other cards start undecided. Check the partner that belongs with the
payment. If another pending link already uses that entry, its checkbox
is dimmed. You can still read the details or use **Inspect**. Release
the other choice to make the entry available again.

![Review with a checked transfer partner and Apply decisions and Clear selection in the header.](images/review-link.png)
*Check the pending decisions before saving them.*

- Uncheck the selected partner to set **Not this transfer**. Use
  **Mark not a transfer** to set that answer for every partner on the card.
- Choose **Decide later** to leave the card out. Unchecking, rejecting,
  or setting a card aside can clear checks that depended on that choice.
  Choosing a partner can suggest new checks on related cards. Review
  those changes before saving. Your own rejections and deferrals stay
  in place.
- To save just one card, use its **Link** or **Not this transfer** button.
  Your other pending choices stay. If a choice is flagged after a change,
  check the card and choose again.

![Two withdrawal cards. Deposit one is checked for Withdrawal one and Deposit two is checked for Withdrawal two.](images/review-choices.png)
*When two same-day withdrawals could each match either deposit, checking one pair can check the only remaining exact pair. Verify both before saving.*

If either transaction has several splits, use **Split to link** where
shown. Check the parts before linking. A rejected pair stays in its two
accounts, with neither line treated as ordinary spending.

Suggestions use the same currency, opposite signs, and dates no more
than seven calendar days apart. Ordinary spending categories can
prevent a transfer suggestion. Don’t remove a valid category merely
to make a suggestion appear.

If an edit breaks a link, Review can offer the pair again if it still
matches. If you saved **Not this transfer** for that pair, it stays
out of Review unless you undo that decision.

After linking, the category names the other account. Click its arrow
to visit the related posting, then use **Back** to return.

![Credit card ledger after linking the payment, showing Chequing as the payment category with a navigation arrow and a zero balance.](images/review-linked.png)
*In this example, the card holds just the Market purchase and refund. Linking the 36.18 payment clears that debt.*

### If iSpentIt created the other side {#if-ispentit-created-the-other-side}

An imported transfer can name another account before that account’s
bank posting arrives. iSpentIt creates the corresponding entry there.
Review may ask you to find its bank match. When you
[enter a transfer yourself](add-correct-transactions.md#record-money-moved-between-your-accounts),
you can choose the other account before saving. Both entries appear
when you save, and one **Undo** removes them together.

When the real posting arrives, linking it replaces the extra generated
entry where eligible. Read the question’s explanation before confirming;
this is why an account balance may change when a generated duplicate
is removed.

When the card shows only the transfer, **Accept without bank match**
starts unchecked. Check it to mark that transfer. To check all waiting
transfers in an account, use **Unmatched transfers in** to pick the
account that holds the entries iSpentIt created, then choose **Select
all**. Use **Deselect all** to uncheck that account’s waiting transfers.

![Review showing Savings selected under Unmatched transfers in, Deselect all, and the header count of one merge and two without a bank match.](images/review-waiting.png)
*Deselect all clears the waiting transfers for Savings. Clear selection at the top clears every pending choice.*

After applying these decisions, use **Accept transactions** when you’re
ready to accept New transactions. You can still match the transfers to
a later bank import.

Cards with possible bank matches offer **Link**, **Not this transfer**,
and **Hide suggestions…**. If the split’s imported destination is wrong,
[edit its category](add-correct-transactions.md#divide-a-purchase-into-splits) in the ledger
or report transaction list.

For an account where you don’t import bank transactions, open
**Settings → Accounts that don’t need bank matches**. Choose the account
that holds the entries iSpentIt creates and select **Add account**. Use
**Remove** beside an account to bring its waiting transfers back to Review.
[Accept transactions](accept-transactions.md#when-review-still-has-questions)
handles waiting transfers in listed accounts. Possible bank matches still
appear in Review. This setting applies to the file at its current location
on this computer. See the [Settings picture](backup-recovery.md#choose-how-dates-look).

## Save your decisions together

The Review header shows how many merges, links, **Not this transfer**
answers, and decisions to accept without a bank match are ready to save.
Choose **Apply decisions** to save them together. One **Undo** reverses
the batch. Cards you’ve left unanswered or that still need a split or
amount choice stay open.

Choose **Clear selection** beside **Apply decisions** to start over with
your checks. **Inspect** and **Back** keep your choices. Leaving Review by
another route clears them.

## When the amounts differ {#when-the-amounts-differ}

Suppose Chequing shows **37.18 paid** but Credit card received **36.18**.
If the extra **1.00** is a real fee, it belongs in an ordinary category,
not in the amount transferred.

The partner starts unchecked and may say **Amounts differ — review before
linking**.

![Review shows an unchecked 36.18 deposit as a possible match for a 37.18 withdrawal, with the differing-amount message.](images/review-differing-amounts.png)
*Check the partner you want to review before choosing Link.*

Check it and choose the card’s **Link** button.
In **Link the matching amount**, choose a category for the difference,
then choose **Link** to save. **Cancel** leaves the question open.

![Link the matching amount dialog offering to link 36.18 and categorise the 1.00 difference, with Link and Cancel buttons.](images/review-difference.png)
*Choose a suitable fee category if the statement confirms a fee. Uncategorized leaves it to categorize later.*

iSpentIt splits the larger amount: 36.18 becomes the transfer and 1.00
gets your chosen category. The two imported transaction totals stay unchanged.
Check the statement before treating a difference as a fee.

These suggestions require an explicit outgoing transfer destination,
an outgoing amount larger than the incoming amount, and a difference
no greater than 4% of the outgoing amount. They do not convert currencies.
If no suitable suggestion appears, check the accounts, dates, amounts
and categories rather than changing accurate values to force a match.

## If there is no suitable question

For a duplicate you have identified yourself, select the entries in
one account’s ledger, then right-click and choose **Merge**, or press
**Alt+M** on Windows and Linux or **Option+M** on a Mac. You can also use
the duplicate line above the ledger, described in
[Find your way around transactions](find-transactions.md#see-what-needs-attention).
Check which entry will be kept, just as in Review.

For a transfer whose two entries each have just one split, select
the first entry. Right-click and choose **Link to other account…**, or
press **Alt+L** on Windows and Linux or **Option+L** on a Mac. Switch
to the other account, select the other entry, and choose **Link to other
account…** or press the same keys again.
The same steps work when the accounts use different currencies. One
amount should be money going out and the other money coming in.
iSpentIt keeps the amount from each account. For a payment with several
splits, use **Split to link** when Review offers it. If the two bank
amounts differ because of a fee, see [When the amounts differ](#when-the-amounts-differ).

Read the confirmation before applying the link.

With automatic linking on, confirming **Merge this payment?** in the
ledger can also link remaining pairs that have just one clear match
in the same group. Check the summary for any additional pairs.
The links save together and one Undo reverses them. Cancelling while
the links are being prepared leaves the whole group as it was.
Redo puts back the same pairs. Any ambiguous pairs still need your
attention, and you still choose when to accept transactions.

For suggestions you do not want to see again, choose **Hide suggestions…**
on a transfer row. **Don’t suggest links** asks for payee or memo text.
By default that text must match the whole field, ignoring capitalization
but keeping spaces and punctuation. You can limit it to that account.
Choose **Preview** before **Save**. It affects later suggestions.
The matches you have hidden are listed in **Settings → Hidden transfer
matches…**.

### Change a saved Not this transfer decision

Open the account ledger that shows both the bank transaction and the extra
entry iSpentIt made for the payment. Select one row, then **Command-click**
on a Mac or **Ctrl-click** on Windows and Linux to select the other.
Right-click the selection and choose **Merge**.

![Merge this payment? lists the Credit card payment from Chequing and Payment received in Credit card.](images/review-merge-rejected.png)
*Check both bank transactions before choosing Merge.*

If these are the two sides of the same payment, choose **Merge**.
iSpentIt links the two bank transactions shown and removes the extra
entries it created for this payment. One **Undo** brings those entries back
and restores your **Not this transfer** decision. An extra entry you
already accepted without a bank match can’t be merged this way.

## Look at import problems {#look-at-import-problems}

Open **Review** to see what needs attention. The action beside each
message tells you what you can do.

![Review showing Inspect for repeated payee text, Repair record for an invalid date, and View source for an excluded record.](images/review-import-problems.png)
*Garden shop is already in the balance. The other two records need attention before they can count.*

- **Inspect** opens a transaction with repeated payee lines in its
  ledger editor. The transaction already counts in your balance.
  Save a payee correction, or accept the transaction, to clear that
  warning in Review, the ledger, and the editor. **Undo** brings
  it back. You can still read the original QIF from the ledger.
- **Repair record** opens a record you can fix, such as one with an
  invalid date. Check the statement, enter the correct value, and
  press **Enter** to save. The record stays out of the balance while it
  needs repair.
- **View source** shows the original text of an excluded record that
  needs a corrected export. That record stays out of your balance.
- **Review duplicate** opens the record so you can decide whether it’s
  already imported or belongs in the account as a separate entry.
  **Choose categories…** opens the import’s category choices.
  **Resume import** continues an interrupted import when available.

## Let iSpentIt handle straightforward matches

iSpentIt checks for straightforward matches after an import finishes
its category choices and rules. Both settings start checked. In
**Settings**, above **Hidden transfer matches…**, you can turn off either
one for later imports:

- **Automatically merge one-to-one duplicate suggestions**
- **Automatically link one-to-one transfer suggestions**

iSpentIt remembers these choices for this file’s location. A copy opened
from another location starts with both checked.

iSpentIt looks for clear same-day pairs involving the new import
first. Then it checks the remaining pairs. A duplicate can be a day apart if each entry has
only the other as a match, their amounts agree, and iSpentIt can
tell which entry to keep. Transfers can be up to seven calendar days
apart. One pair of equal and opposite splits in the same currency can
link while other splits stay as they are. When more than one pair of
splits fits, or the amounts differ, choose what to do in Review.

While this runs you’ll see **Checking duplicate and transfer
suggestions**, followed by counts as iSpentIt merges or links them.

Check the import summary for how many pairs were merged or linked, then
look over the marked transactions. An indigo edge means **Merged**.
A green edge means the entry is linked to another account. The marks
can appear on accepted entries and stay when you reopen the file.

![Accepted Market purchase marked Merged after an automatic duplicate merge.](images/review-automatic.png)
*The accepted purchase stays, with a mark to help you check the automatic result.*

If you’ve already accepted a transfer, iSpentIt can automatically merge
a duplicate bank posting into the transfer’s entry in that account.
The new posting must have no link of its own. Each posting must be
the other’s only match, and both original payees must be present and
match exactly. The usual date and amount checks apply. The accepted posting keeps its date, splits and link.
Choose **Unmerge** to bring back the extra bank posting as **New**
while keeping the transfer linked.

**Accept transactions** clears the marks. If automatic matching is
cancelled or fails, the import stays and the summary asks you to
review the remaining matches.

### When a later import brings back a transfer question

A later import can reopen an automatic link while both transactions are
still **New**. Say a **25.00** withdrawal from Chequing links to the
only **25.00** deposit in Savings. If another eligible **25.00** deposit
comes in, Review can offer both deposits. Compare them with your
statement before choosing which one belongs with the withdrawal.

If the later import was a mistake, [undo that import](import-transactions.md#undo-a-mistaken-import)
to remove the extra deposit and restore the earlier link, provided the
import is still eligible for Undo.

## Undo a mistaken answer

If Merge or Link was your latest saved action, choose **Edit → Undo**.
A batch of decisions is one step. Matches made during an import are undone
[with that import](import-transactions.md#undo-a-mistaken-import). For
example, undoing the Credit card import removes its bank deposit and brings
back the earlier Credit card entry iSpentIt made for the Chequing withdrawal.
If a later transfer change blocks Undo, undo that change first if you can.
For an earlier answer, see [Undo a saved change](add-correct-transactions.md#undo-a-saved-change).

For a joined transaction, you can also select its row in the account ledger,
right-click and choose **Unmerge**. This can remain available after acceptance
and after closing the file. It is unavailable on an ordinary transaction or
one that belongs to more than one join.

For a duplicate merge, **Unmerge** brings the removed transaction back
as **New**, with its original bank record if it was imported. Any edits
you made to the kept entry are still there. If it was accepted, it
stays accepted. The balance includes both amounts right away. Check the
restored entry, then accept it when you’re ready. One **Undo** rejoins
the entries, and **Redo** brings the removed entry back again.

For a linked payment, read the confirmation to see where extra entries
will return. If the link kept both transactions, **Unmerge** separates
them and leaves both in their accounts.

Accepted payments stay accepted. Restored extra transfer entries return as
new transactions, with blue marks where the payment is shown twice again.
You can use Merge to join the payment again, or answer its Link question in
Review. If the imported destination was wrong, open the original
transaction and choose a category or **Uncategorized**. Choose
**Inspect** in Review to find the transaction in its ledger, then
open its editor. An independent posting in the other
account stays. After cleanup, you can [delete an empty account](accounts.md#delete-an-unused-account)
if it meets the deletion requirements.

If a later transfer correction, including a date change, prevents
Unmerge, undo that correction first.

A refused Merge or Link leaves a message explaining what needs attention.
Different current totals or existing transfer relationships can prevent
a merge. Refresh your comparison and correct only values you know are
wrong. If the message says the result is uncertain, [check before
retrying](backup-recovery.md#a-change-failed-or-its-result-is-unclear).
