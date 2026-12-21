---
id: find-transactions
title: Find your way around transactions
order: 5
keywords: ledger, search, filter, select, sort, balance, memo, splits, navigation, missing, review
---

# Find your way around transactions

You’ve brought in your transactions. Now you want to find a purchase,
check a balance, or see what needs attention.

Choose an account in the sidebar. Its name and currency appear above
the transaction list, also called the **ledger**.

## Read a transaction

The columns show **Date**, **Payee**, **Category**, **Withdrawal**,
**Deposit**, and **Balance**. A withdrawal takes money out; a deposit
puts money in. To show or hide a transaction’s details, double-click
its row.

On Credit card, our Market purchase appears as a **42.18 withdrawal**.
The **6.00 deposit** is the refund. Starting from zero, the balance
is then **-36.18**: that is what we owe. In the editor, the purchase’s
total has a minus sign; the Withdrawal column shows its size without
that sign.

**Balance** is the account balance after that transaction in date
order. Sorting or searching does not recalculate it from the rows
currently on screen. The sidebar shows the account’s current balance,
including saved transactions you haven’t accepted yet.

![Credit card ledger showing Market, its refund, and a Corner shop purchase expanded into Groceries and Household splits.](images/transactions-ledger.png)
*Another purchase, 20.00 at Corner shop, is split between Groceries and Household. The card balance is now -56.18.*

### Look inside a row

A category marked **2 splits**, or another count, means the transaction
is divided into parts. Click that label to show their categories,
memos and amounts; click it again to hide them. Close the row’s editor
first if the split label is unavailable. Double-click **Saved splits**
or one of its lines to open the editor. A single click selects the
transaction, and a right-click opens its menu. Double-click the top
line to close the editor.

An arrow beside a transfer category takes you to its transaction in
the other account. For a split transfer, expand the splits to find
the arrow for the part you want.

### Is it accepted?

New transactions are shaded. Selecting a row can hide that shading.
[When to accept new transactions](accept-transactions.md#leave-them-new-and-return-later).

## Select without editing

Click once to select a row. Double-click its top line to open or close
the editor. With the account ledger or report transaction list focused,
**Page Up** and **Page Down** move one screen. Hold **Shift** to extend
the selection. A text field keeps those keys while you type.
Selecting another row leaves an open editor where it is; check which
transaction you are editing before typing.

- **Shift-click** selects a range of rows in the displayed order.
- **Command-click** on macOS, or **Ctrl-click**, adds or removes an
  individual row from the selection.
- With the ledger focused, **Up/Down** moves the selection and
  **Home/End** moves to the first or last row. **Enter** opens the
  focused transaction.
- With the transaction list focused, **Command+A** on macOS, or
  **Ctrl+A**, selects every transaction in the current list, including
  rows that are off screen. The Opening Balance row is left out.
  **Command+Shift+A**, or **Ctrl+Shift+A**, clears the selection.
  In a text field those shortcuts act on the text.

The bottom status line shows **Selected: n**. Right-click a selection
to see its actions. One action covers the whole selection, and one
Undo reverses it. Check the rows before you continue.

## Find a purchase

Type `Market` into the search box and choose **Apply**, or press
**Enter**. The list shows matches in this account. Search includes
payees, memos and categories, including the parts of a split.

![Search for Market showing the purchase and refund while the Credit card sidebar balance remains -56.18.](images/transactions-search.png)
*Searching hides the Corner shop purchase; it does not remove it or change the account balance.*

Capitalization does not matter. Words separated by spaces must all
match, though they can match different fields. Put a phrase in double
quotes to find those words together.

For a more focused search, try:

- `category:Groceries` for transactions assigned to Groceries.
- `period:2026-01-01..2026-01-31 Market` for Market entries in January.
  Use your file’s date format when entering full dates.

A category search also includes names beginning with that category
and a colon. Use `category-exact:Groceries` for only that exact category.
A matching split brings in its whole transaction; the totals below
the list include the whole amount, not just that split.

Choose the search box’s **× (Clear search)** button to show all entries
again. On a Mac, **Option+F** moves between Search and the transaction
list, and **Option+Shift+F** clears Search from either place. On Windows
and Linux, use **Alt+F** and **Alt+Shift+F**. These keys also work in a
report’s transaction list.

If you did not select a search result, clearing restores the
selection from before the search. If you did, your result selection stays.

If a search reports an error, the previous results stay on screen.
Correct the search and apply it again; an error does not mean there
were no matches.

## Sort, scroll and come back

Click a column heading to sort by it. Click it again to reverse the
order. The heading’s arrow shows the direction. **Date** reverses the
full posting order, including transactions on the same day. Each row
keeps the balance the account had just after that transaction.

If a column feels too narrow, drag the right edge of its heading. The other
columns keep their widths; use the horizontal scrollbar if the list no
longer fits. Double-click that edge to fit the longest text in the current
list. A search can make that a smaller set of transactions.

Rest the pointer on cut-off text to read it in full, including category and
memo text in an expanded split. iSpentIt remembers your column widths on
this computer.

Use **Back** and **Forward** to return to an account or page you’ve visited.
On Windows and Linux, press **Alt+Left Arrow** or **Alt+Right Arrow**. On a
Mac, press **Command+[** or **Command+]**. **Command+Left Arrow** and
**Command+Right Arrow** also work.

You can also choose the account again in the sidebar. iSpentIt keeps
your place in each account during the session; if that row is no
longer visible, it returns nearby.

## See what needs attention

A rose edge on a row means this account has a possible duplicate.
Select that row. Above the list, **Possible duplicate** names the
entries, whether each is **New** or **Accepted**, and the balance
after that posting. When more than one match is offered, choose one
from the list or click its row. The row you selected and the match
you chose are outlined in rose, with the labels **Selected** and
**Match**. Then use **Merge**, **Keep this pair separate**, or
**None of these match**. **Show match** finds the other entry. If a
search is hiding it, the button says **Reveal hidden match (clear
filter)**. **Next possible duplicate** moves to another marked row.
Press **Command+Z** on a Mac, or **Ctrl+Z** on Windows and Linux, to
undo the newest saved answer. You can answer the same questions in Review.

A blue edge means a payment appears twice in this account. Select the two
rows and choose **Merge**, or press **Alt+M** on Windows and Linux or
**Option+M** on a Mac. After a merge, the entry iSpentIt kept has an indigo
edge. A green edge marks a linked transfer. Rest the
pointer on the green mark to see the other account. These result marks
remain until **Accept transactions**. Automatic Merge or Link can also
mark an already accepted entry, so you can check what happened.

Choose **Review** in the sidebar. It reads **Review (n)** for the
questions still open. That number is not the count of new transactions.
When a transfer names an account that is not in the file, it adds
**[w]** for those warnings. Questions can include possible duplicates,
transfer matches, and records that need correcting.

Here, another import added a possible repeat of the Market purchase.
Both entries currently count, making the card balance -98.36 while
both remain.

![Review (1) showing an accepted Market purchase and a new Market groceries entry as a possible duplicate in Credit card.](images/transactions-review.png)
*These entries might describe the same purchase. Review presents the question; opening a row does not answer it.*

Read the question and compare the entries before choosing **Merge** or
**Keep separate**. **Show in ledger** opens a duplicate in its account.
**Repair record** opens an entry that needs a correction.
[See what each Review action does](review-duplicates-transfers.md#look-at-import-problems).

The bottom status line reports activity and outcomes. When Review is
empty it says **Nothing needs review.** That means there are no
questions open. It does not mean the new transactions have been
accepted. Use **Back** or select an account to return to its ledger.

## If something looks missing or wrong

First check the selected account, clear the search, and sort by Date.
A filtered list can hide entries that still contribute to the balance.

For an unexpected balance, check the
[opening balance](accounts.md#set-the-starting-balance), then compare
the ledger with your statement for missing entries. Check Review for
possible duplicates. Don’t change
the opening just to cancel an unexplained difference.

If an action is unavailable, check the selection and wait for any
operation to finish. Some actions need a particular kind of transaction.
If you have an unfinished edit, answer its Save / Discard / Stay prompt
before leaving.
