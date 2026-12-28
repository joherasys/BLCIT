# BLCIT

An encrypted vault for Windows, written in plain C. Drop files in and they are encrypted. They open only inside the app, which has its own viewers for tables, text and pictures.

![The files in a vault](docs/files.png)

## Download

Get `BLCIT.exe` from the [latest release](https://github.com/joherasys/BLCIT/releases/latest) and run it. There is nothing to install. It needs 64-bit Windows 10 (version 2004 or later) or Windows 11.

The app is not code-signed, so Windows may show a warning the first time you run it.

## Getting started

1. Choose a password of at least 10 characters.
2. Scan the QR code with Google Authenticator or a similar app.
3. Print or write down the recovery key. It opens the vault if you lose the phone or forget the password.
4. Drag files or folders into the window.

**If you lose the password and the recovery key, nobody can open the vault.** There is no back door.

## What it does

| | |
|---|---|
| Unlocking | Needs the password and a fresh code. Each code works once |
| Adding files | You choose: scramble and delete the originals, or keep them |
| CSV, TSV, JSON, Excel | Shown as tables you can search, filter and sort, using the engines of [CSVIT](https://github.com/joherasys/CSVIT) and [JSNIT](https://github.com/joherasys/JSNIT). View-only |
| Text | Create, edit and save text files inside the vault (Ctrl+N, Ctrl+S). Files over 16 MB open view-only |
| Pictures | JPG, PNG, BMP, GIF and other types Windows can decode |
| Compressing | Makes `.zip`. Extracts `.zip`, `.gz`, `.tar` and `.tar.gz`. Everything stays in the vault |
| Other files | Kept safe. Export them to open them |
| Exporting | Makes a readable copy outside the vault, after a fresh code |
| Backup | Keeps a second encrypted copy in a folder you choose, such as OneDrive |
| Locking | After 5 minutes without use, when Windows locks or sleeps, and when you close the app. Unsaved text is saved first |
| Screenshots | The window and its dialogs are left out of screenshots, recordings and screen sharing |

![A CSV file open in the vault](docs/table.png)

## How safe is it?

Files are encrypted with AES-256-GCM. The key comes from your password through scrypt, using 128 MB of memory for each guess. Names, sizes and dates are encrypted too. [FORMAT.md](FORMAT.md) describes every byte. Nobody independent has reviewed the code.

What it does not protect against:

- **A weak password.** The authenticator code is a check made by the app. It is not part of the encryption key, so someone who copies the vault folder only has to guess the password.
- **A PC that is already infected.** While the vault is open, malware or an administrator can read what you see. Blocking screenshots does not stop such programs, or a camera pointed at the screen.
- **Older copies of the originals.** Scrambling ruins the file where it is. OneDrive's online recycle bin and version history, Windows restore points, other backups and spare areas of an SSD can still hold older copies. After adding files from OneDrive, empty its recycle bin at onedrive.com.
- **Seeing that a vault exists.** The number of files and their approximate sizes are visible.
- **Memory written to disk by Windows** in the page file or when hibernating. Turning on BitLocker covers this.

## Speed

Measured on a 2.31 GB CSV file (42.8 million rows) with an Intel i5-8350U and a SATA SSD.

| Task | Time |
|---|---|
| Add, encrypt and check | 20 s |
| Open | 3.5 s |
| Find text in the last row | 2.9 s |

Peak memory was 157 MB. Sorting needs more: 586 MB for 37 million rows.

Tables use scratch files in `%TEMP%\BLCIT`. They are encrypted with a key that is never saved, and Windows deletes them when they are closed.

## Restoring a backup

Start BLCIT, choose **Open an existing vault** and pick the backup folder. BLCIT copies it to this PC and keeps using that folder as the backup. If a file goes missing from the vault, BLCIT also brings it back from the backup by itself.

Deleting a file in the vault deletes it from the backup too.

## Build

You need [llvm-mingw](https://github.com/mstorsjo/llvm-mingw/releases). `build.bat` uses the compiler on your PATH, or one unpacked in `%USERPROFILE%\c-tools`.

    build.bat          builds BLCIT.exe
    build.bat test     builds and runs the tests (needs Python 3)
    build.bat shots    builds build\shots.exe, which can be screenshotted

`BLCIT.exe /data <folder>` keeps its settings in another folder.

## Files

- `src/crypto.c`: AES, scrypt, authenticator codes, over Windows' own CNG library
- `src/vault.c`, `src/view.c`: the vault on disk
- `src/qr.c`: the QR code
- `src/zip.c`: zip, gz and tar
- `src/core.c`, `src/json.c`, `src/xlsx.c`, `src/grid.c`: tables
- `src/text.c`, `src/image.c`, `src/main.c`: the window
- `tests/`: engine tests

MIT licence.
