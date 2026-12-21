---
id: look-after-your-work
title: Look after your work and resolve remaining problems
order: 12
keywords: backup, copy, restore, recovery, settings, password, updates, install, interrupted, failed write, older file, troubleshooting
---

# Look after your work and resolve remaining problems

Once you’ve brought your accounts together, keep a backup copy of the file you
can return to.

## Keep a copy of the file {#keep-a-copy}

Quit iSpentIt after the file has closed successfully. Then copy the file
while iSpentIt is not running. A copy made after a crash, or while iSpentIt
is still open, can leave out the last saved work.

1. Finish any edit with **Save** or **Enter**.
2. Choose **File → Close file**. Wait until iSpentIt has closed the file,
   then quit.
3. Copy the file in its folder. Give the copy its own name, such as
   `Household-backup-2026-02-28.ispentit`.

The copy uses the same password as the file you copied. A copy of a file
made without password protection can be read by anyone who has it.

Keep a copy on another drive if you want protection against losing the
drive that holds the working file. Make these backup copies regularly to
avoid losing work.

To look at a copy, start iSpentIt and use **Browse…** on the welcome
screen. Select the copy and enter its password if asked. Check the
accounts, balances and recent transactions.

## Adjust how you read and enter dates and amounts {#adjust-how-you-read-and-enter-amounts}

### Choose how dates look {#choose-how-dates-look}

Open **Settings** and find **Date format** under **Current file settings**.
Pick a format from the list, or choose **Custom…** and type one such as
`DD.MM.YYYY`. Use `YYYY`, `MM` and `DD` once each, with a dash, slash,
dot or no separator. Check the example, then choose **Save date format**.

Dates use the new format as soon as you save, including dates you type
in the ledger or in reports. Existing period searches still cover the
same days. Saving clears any changes waiting to be redone.

![Settings with Check for updates above Current file settings, a custom date format, and Holiday and Household Savings beside Add account.](images/settings.png)
*Check the date example before saving. The account picker is for accounts where you don’t import bank transactions.*

### Choose how amounts look

With **Use amount formatting** checked, choose `1,234.56`, `1.234,56`, or
`1 234,56`. The choice is saved for this file and applies to amounts and
calculations you type as well as amounts you read. Thousands separators are
optional, but any you use must be grouped correctly.

Uncheck it for ungrouped numbers with a decimal point, such as `1234.56`.
Changing presentation does not change the amounts or convert currencies.
See [Enter an amount or a calculation](add-correct-transactions.md#enter-an-amount-or-a-calculation)
for examples.

Turn on **Remember window size and position** to reopen iSpentIt with the
same window size and position.

### Check for updates {#check-for-updates}

**Install iSpentIt 1.0.7 manually on Mac, Windows, and Linux.** Quit
SpentIt and download the installer for your computer from GitHub Releases.
In iSpentIt, choose **Browse…** and select your existing `.spentit` file.
Use the same password if prompted. Settings and saved credentials do
not carry over.

For later versions, **Check for updates** starts checked.
iSpentIt asks GitHub whether a newer version is available.

Choose **Check for updates now** when you want to check manually.
When a newer version is available, iSpentIt offers **Install**,
**Skip this version**, and **Stop checking**.

**Install** closes iSpentIt, then replaces the current version
of iSpentIt with the new version, and opens it. If you cancel, the
update stops.

**Skip this version** stays quiet until a newer one is published.
**Check for updates now** still shows the new version. **Stop checking**
turns **Check for updates** off.

For the automatic matching options in Settings, see
[Let iSpentIt handle straightforward matches](review-duplicates-transfers.md#let-ispentit-handle-straightforward-matches).

### Change or remove the password {#change-or-remove-the-password}

If you want a copy of your file that still opens with the password you
use today, copy the file before you change the password, while iSpentIt
is **not** running. A copy keeps the password it had when you made it.
There is no way to open a file whose password you have forgotten.

Open **Settings** while the file is open. To change the password, enter
the current password. Type the new password twice, using 1 to 64
characters, and choose **Change password**. The next time you open
this file, use the new password.

A file with no password says **This file has no password.** Type your
new password twice and choose **Change password** to start protecting it.

To remove password protection, leave both new-password fields empty and
choose **Change password**. Confirm **Remove password protection**.
After that, anyone who has the file can open it.

The status line tells you what happened. **Password changed** means the
next time you open this file, use the new password. **Password protection
removed** means the file no longer asks for one. If iSpentIt could not
confirm the change, close the file and open it with the new password
before you do anything else. If it says the password was not changed,
the file still uses the password it had.

## Copy transactions or saved definitions {#copy-transactions-or-saved-definitions}

The File menu Export commands write ordinary text. If you have an
unfinished edit, iSpentIt asks you to save or discard it first before
using these commands.

**QIF Export…** copies transactions. The accounts start checked, including
archived ones. Set **From** and **To** for each account you want. Both
dates are included. Leave **Include categories** checked to keep ordinary
categories. Leave **Include opening balance** checked to include an opening.
A range that covers the whole account uses the stored opening. A range that
starts later adds the earlier transactions into the opening, so the balance
still matches. Uncheck it for no opening line. Transfers are included either
way. Choose **Export…**, then a new filename. Line breaks in the export
become spaces. Your transactions in iSpentIt stay as they are. The file is
plain text. Anyone who has it can read it. When you import it again, each
account still needs its currency. iSpentIt does not convert amounts.

**iSpentIt Export…** copies saved **Rules**, **Reports** and **Categories**.
They start checked. It does not copy transactions, or edits you have not
saved. Choose **Export…** and a new filename. The file is unencrypted text.
If the export fails or you cancel it, an existing file is left as it was.

**iSpentIt Import…** reads that file into the open iSpentIt file. Each section
starts with its items selected. **All** selects or clears that section.
Rules and reports are added as new items, even when a name matches one you
already have. The imported rules are not applied. Categories merge by name.
If the Income setting differs, choose **Keep existing** or **Use imported**.
A missing category must be selected so iSpentIt can create it, or mapped to
a category you already have. A missing account must be mapped to an account
with the same currency.

The file you’re importing into can hold **4,096 saved rules**, including
disabled ones. If your selection would exceed that limit, select fewer
rules or delete rules from this file to make room. Choose **Import** when
you’re ready. **Cancel** stops the step while that is still possible.

## When a file or change needs attention

### The file will not open

First check the [opening checks](create-open-file.md#if-it-won-t-open): the
selected file, password, drive and whether another iSpentIt window has it open.
Do not delete lock files to get around an “already open” message.

iSpentIt upgrades supported older files when you open them. Keep a copy
made after a successful close if you want to open the file with your
previous version. If iSpentIt says the format is unsupported, keep the
original and use the version that last opened it.

If the message says the file failed verification or is damaged, do not keep
trying to change it. Open a separate copy made after a successful close, as
described in [Keep a copy of the file](#keep-a-copy). iSpentIt has no general
repair button.

### A change failed, or its result is unclear

Read the message before trying again. Choose **Status** if the bottom line
cuts it short.

- **The change was saved, but the screen could not update:** reopen the file
  and inspect the affected transactions, account or rule. Do not repeat the
  change just to refresh the screen.
- **iSpentIt could not confirm whether the change was saved:** reopen and check
  the result before retrying. It may already have completed.
- **A write failed:** check available space, drive connection and permission
  to write. Reopen and inspect the affected work before deciding what to repeat.

After an interruption, reopen the file and check Review. If iSpentIt says an
incomplete import was removed, you can import that export again. For a
completed import, [check which records still need attention](import-transactions.md#check-the-result).

### Checking could not finish on quit {#checking-could-not-finish-on-quit}

While iSpentIt is closing, wait for **Closing iSpentIt…** to finish.

If you see **Couldn’t finish checking the file** or **Couldn’t close the
file**, choose **Return** to go back and try again. **Quit anyway** closes
iSpentIt and defers the check until you next open the file. If the file
fails verification then, [open a backup copy](#the-file-will-not-open).
For Undo after a failed close, see [When Undo is no longer
offered](add-correct-transactions.md#when-undo-is-no-longer-offered).

### If you still need help

For help with the screen you’re on, press **F1** on Windows and Linux or
**Command+?** on a Mac.

Note the exact message, the action you took, and your operating system.
On a Mac, choose **About iSpentIt** in the application menu. On Windows and
Linux, choose **Help → About iSpentIt**. **Copy version information** copies
the version and build so you can include them in your report.
**License and terms…** explains that iSpentIt is released under the Unlicense.
Under **Third-party software…**, choose a component to read its notice. Press
**Escape** to go back to the version information, then **Escape** again to
close About.

A small made-up example can help explain the problem. Remove names, account details and amounts from screenshots you
share; do not send passwords, your financial file or bank exports.

## Find a particular problem

For an error or status message, see [Messages and problems](messages-problems.md).

- [Missing transaction or unexpected balance](find-transactions.md#if-something-looks-missing-or-wrong)
- [Unreadable imported dates or amounts](import-transactions.md#when-something-needs-attention)
- [Undo a mistaken import](import-transactions.md#undo-a-mistaken-import)
- [Duplicate purchase or transfer question](review-duplicates-transfers.md#is-it-the-same-purchase)
- [Splits do not add up](add-correct-transactions.md#divide-a-purchase-into-splits)
- [Undo an edit or deletion](add-correct-transactions.md#undo-a-saved-change)
- [Category name refused](categories.md#if-a-name-is-refused)
- [Rule matches are not what you expected](rules.md#if-the-matches-aren-t-what-you-expected)
- [Transactions cannot all be accepted](accept-transactions.md#when-review-still-has-questions)
- [Empty, unexpected or out-of-date report](reports.md#if-the-result-needs-attention)
