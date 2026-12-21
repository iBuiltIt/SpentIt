---
id: bring-in-transactions
title: Bring in transactions
order: 4
keywords: import, statement, QIF, OFX, QFX, QBO, ASO, download, mapping, date order, failed, duplicate, undo import, discard
---

# Bring in transactions

An export from your bank or credit-card provider saves you typing
purchases one by one. Start with a period you can easily check,
such as one month.

## Choose an export

Download your transactions in QIF, OFX, QFX, QBO, or ASO format.
These files include the account type (such as bank, cash, or credit
card). iSpentIt can import bank, cash, and credit-card accounts from
QIF files. From the other formats iSpentIt can import bank and
credit-card accounts. PDF, CSV, and investment exports are not supported.

Choose **Import…** in the sidebar, then select the downloaded file.
If you know which account it belongs to, you can instead right-click
that account and choose **Import…**.

On a Mac, you can also double-click a statement set to open with iSpentIt,
choose **Open With → iSpentIt**, or drop it on iSpentIt in the Dock. Those routes work like the
sidebar’s **Import…**. Drop a statement on an account in the sidebar
or on its open ledger to import through that account. A drop on a
report or another page works like the sidebar’s **Import…**.

Open or drop one statement at a time. If no iSpentIt file is open, the
statement waits until you open one. If the destination is archived,
iSpentIt asks you to reactivate it. Files in other formats are refused.

iSpentIt uses a recognized account when it can. If the file does not
identify an account, the sidebar route asks you to choose a destination.
Select it and choose **OK**. Importing from an account’s right-click
menu supplies that account as destination for an unnamed file.

![Choose import destination dialog with Chequing selected.](images/import-destination.png)
*Choose the account whose transactions you downloaded.*

### If the dates could mean two things {#if-the-dates-could-mean-two-things}

A QIF date such as 01/02/2026 could mean January 2 or February 1.
When asked, compare the examples with your statement, choose
**Day / Month / Year** or **Month / Day / Year**, then **Continue**.
Use **Cancel import** if you cannot establish the order.

## Match the accounts {#match-the-accounts}

An unfamiliar account name, a different account from the one you
chose, or a file containing several accounts opens **Choose accounts
for this import**.

For each listed account, choose its existing iSpentIt account or
**Create a new account**. Scroll to check them all. You cannot combine
different source accounts into one destination in this dialog.

For a new account, check:

- **Currency:** the currency of its transactions. Importing does not
  convert money, and a statement’s currency must match its destination.
- **Opening date:** the suggestion is the day before the earliest
  transaction iSpentIt could read in that account, so the opening comes
  before that day’s purchases. You can change the date. An account with
  no readable dates may show 1900-01-01.
- **Opening balance:** leave **0.00**, or choose **Use reported balance
  as opening** when offered and appropriate. This uses the reported
  amount exactly. It does not work backward from a closing balance.

New accounts take their names from the export. Existing accounts
keep their openings. To change an opening later, use
[Correct opening](accounts.md#set-the-starting-balance).
The calendar beside **Opening date** fills that date.

![Account mapping for Credit card and Cash, creating both in CAD. The suggested opening dates are the day before each account’s first transaction.](images/import-mapping.png)
*Our Cash example uses a known opening of 50.00. Credit card starts at zero. You can change either date.*

Choose **Import** after every account has a destination. **Cancel**
leaves the mapping without importing.

While the import runs, **Importing transactions…** replaces the mapping.
**Applying imported categories…** does the same for a category choice.
**Cancel** is there only while the step can still be cancelled. If you
cancel or the step fails, choices that are still pending come back.
Cancelling the category step leaves the imported transactions available
for you to review. To remove them, see [Undo a mistaken import](#undo-a-mistaken-import).

## Choose which categories to keep {#choose-which-categories-to-keep}

A category describes what a transaction was for: Groceries, for
example. If the export uses categories your file does not yet have,
iSpentIt asks which to create.

![Missing imported categories dialog with Groceries selected and Apply Selected and Use Uncategorized buttons.](images/import-categories.png)
*Keep Groceries checked to create it and use it for these purchases and refunds.*

- **Apply Selected** creates the checked categories. Transactions
  using unchecked missing categories become **Uncategorized**.
- **Use Uncategorized** creates none of the missing categories and
  leaves their transactions Uncategorized.
- **Close** leaves this choice for later. When there are categories
  available to import, **Import categories…** appears in the sidebar
  (below **Import…**). You can use it then, even after reopening your
  file.

Existing categories keep their assignments. Acceptance and automatic
rules for these imported rows wait until you finish the category choice.

### Transfers - a name means another account

When an imported transaction refers to another account, such as
Chequing making a payment to Credit card, it is a transfer, not an
ordinary spending category.

When a transfer names an account that is not in your file, open
**Review**. Beside **Accept transactions** you will see
**Warnings [n]**. Look for the warning that names your account and the
missing destination. Choose it to open the transaction.

If the money did move between your accounts, create or reactivate
the destination, then choose it in the category field for the transfer.
Choose an active account in the same currency. iSpentIt records the other
side there.

If the export called something a transfer by mistake, choose an ordinary
category or **Uncategorized** for that split. Either way, resolve the
destination before accepting. See [how to edit a split](add-correct-transactions.md#divide-a-purchase-into-splits).

For mapped imports, **Set up imported transfers?** can use the account
names you confirmed. **Set up transfers** links matching postings and
can create the other side of an explicit transfer. It can change
balances in those accounts. It is not a search for similar payments.
**Cancel** leaves them for Review. Matching the two sides of a payment
is covered later in the guide.

## Check the result

The bottom status line reports how many records were **added**,
**already present**, or **failed**. Select each affected account and
check its transactions and balance. A category choice may replace
the completion message with “Imported categories applied.” The summary
also reports any pairs resolved by [automatic Merge or Link](review-duplicates-transfers.md#let-ispentit-handle-straightforward-matches). Check their marks in the ledger
and any questions left in Review.

![Credit card ledger with the 42.18 Market purchase, the 6.00 refund, and an opening dated the day before the purchase. The balance is -36.18.](images/import-results.png)
*The purchase and refund leave the card balance at -36.18.*

To compare running balances, click **Date** until the ledger runs in
the same direction as your statement. Each balance stays beside its
transaction when you reverse the list. iSpentIt uses the saved statement
order for earlier imports too. For a statement that covers just one
day, sort oldest first. If other entries share a statement date, check
those entries as well when comparing balances.

You can [review and accept the new entries later](accept-transactions.md#leave-them-new-and-return-later).

### When something needs attention

For a missing or invalid value that you can fix, choose **Repair record**
and check the entry against the statement before saving. **View source**
lets you read an excluded record that needs a corrected export. It
stays out of your balance. [See the other Review actions](review-duplicates-transfers.md#look-at-import-problems).

A completed import can contain both successful rows and failures.
Do not import it again just because some rows need attention.

If the whole export is unsupported, obtain a supported transaction
export. If its currency differs from the account, choose the correct
account; changing a currency label does not convert the money.

If an OFX, QFX, QBO or ASO statement repeats a field with conflicting
values, iSpentIt says **Statement contains conflicting fields; no import
was saved. Obtain a corrected export and try again.** If the statement’s
balance cannot be read, it says **The statement balance could not be
read; no import was saved. Obtain a corrected export and try again.**
Get a corrected export. A statement that simply has no balance can
still be imported. A new account then starts at zero unless a reported
opening is offered.

After an interrupted import, iSpentIt may report that the incomplete
import was removed and can be imported again.

If a message says iSpentIt could not confirm whether the import was
saved, reopen the file and check the transactions before trying again.

## Import another period

Use **Import…** again for the next export. iSpentIt recognizes transactions
that are already in the same account.
A repeat that still matches the original date, amount, payee and bank ID is
recognized even if you have since changed its category, memo, payee or amount.
It is already imported, rather than a new transaction to accept.

If the matched transaction was removed, or its original facts no longer
match, Review asks whether the incoming entry is already imported or is a
separate transaction. **Accept anyway** does not add that unresolved entry
again; answer its Review question first.

Possible duplicates appear in **Review** and are highlighted in rose in
the account’s ledger. Two purchases with the same date and amount are not
necessarily duplicates; they are left for you to review.
If a download has a purchase one day earlier or later than it appeared
before, iSpentIt still flags it if the payee and amount match a
transaction already in the account.

## Undo a mistaken import {#undo-a-mistaken-import}

For an import into the wrong account, undo it first, then import the
file into the correct account.

If that import is the newest saved action in the file, press
**Command+Z** on a Mac, or **Ctrl+Z** on Windows and Linux. iSpentIt
asks before it undoes. Undo works across the whole file, so you can
use it from any account.

To remove an eligible older import, first empty the Undo stack by undoing
the newer actions or closing and reopening the file. Open **Review**,
choose **Undo import…**, then choose the account and import. The list is
newest first and shows file type, dates, and record counts.

Undo applies to the **whole selected file import**, including its other
accounts, transfer matches, and any rules that ran while it was
importing. Earlier imports remain. Transactions also kept by another
import may remain. Accounts, categories and opening balances created
for the import stay, including a new account’s chosen opening.

Suppose you imported the Chequing withdrawal for your card payment first.
iSpentIt created a matching entry in Credit card. When you imported the
Credit card statement, iSpentIt linked the bank deposit to the Chequing
withdrawal and removed the extra entry. After a successful close and reopen,
choose **Review → Undo import…** and pick the Credit card import. Undo
removes the bank deposit, brings back the earlier entry iSpentIt created in
Credit card, and keeps the Chequing withdrawal.

![Undo this import confirmation showing one new transaction to remove and Chequing and Credit card as affected accounts.](images/import-undo.png)
*The Credit card import added one transaction. Undoing its transfer match also affects Chequing.*

Check the preview, then choose **Undo import**, or **Cancel** to keep the
import. Open the affected accounts to check the result.

If you just accepted the import by mistake, undo **Accept transactions**
first. When the import is next in Change history, undo it to remove the
whole import in one step, including links between entries in that import.
If you see **Undo the later transfer change before undoing this import**,
open **Change history** in the sidebar. Undo the later change first if it’s
still available. An import held by another import is left out of the list
until that other import is undone.
Import Undo clears Redo and cannot itself be redone; import the original
file again if you want to bring those transactions back.

**Discard new transactions…** is broader: it removes eligible new
work across imports in the selected account, not just one file import.
Its confirmation lists affected accounts, including generated matching
transactions that may also be removed. Accepted transactions remain.
It also waits until Undo is empty.
Use it only when you intend that wider removal. There is no Undo for
the removal itself.

To copy transactions out of iSpentIt, or to copy rules, reports and
categories without the transactions, see
[Copy transactions or saved definitions](backup-recovery.md#copy-transactions-or-saved-definitions).

Next, get familiar with the transaction list and find the entries
you want to check.
