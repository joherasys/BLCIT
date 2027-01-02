# BLCIT

An encrypted vault for Windows and Linux, written in plain C. Drop files in and they are encrypted. They open only inside the app, which has its own viewers for tables, text and pictures.

A vault is one file. Copy it to another computer that has BLCIT and it opens there.

![The files in a vault](docs/files.png)

## Download

Get `BLCIT2.exe` from the [latest release](https://github.com/joherasys/BLCIT/releases/latest) and run it. There is nothing to install. It needs 64-bit Windows 10 (version 2004 or later) or Windows 11.

**Linux:** get the `.deb` from [BLCIT for Linux 1.1.0](https://github.com/joherasys/BLCIT/releases/tag/linux-v1.1.0) and run `sudo apt install ./blcit_1.1.0_amd64.deb`. It needs Ubuntu 22.04, Debian 12, Linux Mint 21 or newer. [Moving your vault from Windows to Linux](linux/MOVING.md) has the steps. It does what the Windows app does. This page describes the Windows app; [linux/README.md](linux/README.md) says what differs.

The app is not code-signed, so Windows may show a warning the first time you run it.

## Getting started

1. Name the vault and choose a password of at least 10 characters.
2. Scan the QR code with Google Authenticator or a similar app.
3. Print or write down the recovery key. It opens the vault if you lose the phone or forget the password.
4. Drag files or folders into the window.

**If you lose the password and the recovery key, nobody can open the vault.** There is no back door.

## What it does

| | |
|---|---|
| Unlocking | Needs the password and a fresh code. Each code works once |
| Wrong passwords | From the third one you wait: 30 seconds, then 1, 2 and 5 minutes. After 7, only the recovery key opens the vault. Nothing is erased. The next unlock shows when they happened |
| Adding files | You choose: scramble and delete the originals, or keep them |
| CSV, TSV, JSON, Excel | Shown as tables you can search, filter and sort, using the engines of [CSVIT](https://github.com/joherasys/CSVIT) and [JSNIT](https://github.com/joherasys/JSNIT). View-only |
| Text | Create, edit and save text files inside the vault (Ctrl+N, Ctrl+S). Files over 16 MB open view-only |
| Pictures | JPG, PNG, BMP, GIF and other types Windows can decode |
| The Black Box | Opens locked `.bin` files and archives you do not trust, away from the rest of the PC. See below |
| Looking inside compressed files | Double-click a `.zip`, `.7z`, `.rar`, `.tar`, `.gz`, `.xz`, `.bz2`, `.zst` or `.cab` to open it like a folder. Files inside open in the same viewers, view-only. Nothing is added to the vault |
| Compressing | Makes `.zip`. Extracts all the types above. Everything stays in the vault |
| Other files | Kept safe. Export them to open them |
| Exporting | Makes a readable copy outside the vault, after a fresh code |
| Progress | Adding files, unpacking, opening big tables, filtering, sorting, searching, totals and saving rows show how far they are, about how long is left, and a **Stop** button |
| Several vaults | Each has its own password, authenticator entry and recovery key |
| Backup | Keeps a second complete vault file in a folder you choose, such as OneDrive, and copies only what changed |
| Locking | After 5 minutes without use, when Windows locks or sleeps, and when you close the app. Unsaved text is saved first |
| Screenshots | The window and its dialogs are left out of screenshots, recordings and screen sharing |

![A CSV file open in the vault](docs/table.png)

## The Black Box

**Black Box** opens a `.bin` or archive straight from your PC, without adding it to the vault. For a file that is already in the vault, right-click it and choose **Open in the Black Box**.

1. If the file is locked, type its password. It opens files made by [BNIT](https://github.com/joherasys/BNIT) or by `openssl enc` with AES-CBC and the usual settings.
2. Everything inside is unpacked, layer by layer, until only real files are left. Office documents, apps, programs and disk images stay whole.
3. Look through the files. **Keep in vault** moves the ones you want into the vault. Locking BLCIT empties the box.

![An unpacked backup in the Black Box](docs/blackbox.png)

Locked `.7z` and `.rar` files may not open, even with the right password.

How it protects you:

- **Separate helper.** The unpacking is done by a small helper program in a Windows AppContainer. It cannot open your files, use the network, start programs, or see BLCIT's memory. It gets the file's bytes and gives bytes back, and BLCIT checks every answer. The same helper opens compressed files in the vault, all pictures, and Excel and JSON files found inside archives.
- **Zip bombs.** BLCIT stops and asks when a file unpacks to over 20 GB, over 200,000 files, or over 100 times its size (once past 1 GB). It always leaves 5 GB of the disk free.
- **Virus check.** Files are checked by this PC's virus scanner before **Keep in vault** saves them. Whatever it reports, or cannot check, stays out. **Extract** does not do this check.
- **Nothing is run.** BLCIT never starts a file from the box. It warns you about types that can run programs.

It is not a separate computer. A serious flaw in Windows itself could still let something out, and no virus scanner finds everything.

## Moving a vault between devices

The file is named after the vault, plus 10 characters that every copy of it shares, for example `Work-K7M2QX9RTB.blcit`.

- **To take it with you:** use **File, Save a copy of the vault to...**, or lock the vault and copy the file yourself. BLCIT never uses the internet.
- **If both copies were changed:** use **File, Merge another copy of this vault...**. You see what would change before anything does.
  - Files added on either side are all kept.
  - A file edited on both sides is kept twice, one marked with the name of its device.
  - Before removing a file that was deleted in the other copy, BLCIT asks.
- Merging changes only the open vault. Save a copy back to the other device afterwards.
- Different vaults are never mixed, even if they have the same name.
- USB sticks that use FAT32 cannot hold files over 4 GB. Format them as exFAT for bigger vaults.

## Vaults from version 1

Version 1 kept a vault in a folder. This version still opens those. **File, Make a single-file copy of this vault...** makes the new kind from it, with the same password, phone code and recovery key. Every file is checked after copying. The old vault is only read, and stays until you delete it. After that the two are separate.

## How safe is it?

Files are encrypted with AES-256-GCM. The key comes from your password through scrypt, using 128 MB of memory for each guess. Names, sizes and dates are encrypted too. [FORMAT.md](FORMAT.md) describes every byte. Nobody independent has reviewed the code.

What it does not protect against:

- **A weak password.** The authenticator code is a check made by the app. It is not part of the encryption key, so someone who copies the vault file only has to guess the password. The limit of 7 wrong passwords is also a check made by the app, and does not slow down guessing on a copy.
- **A PC that is already infected.** While the vault is open, malware or an administrator can read what you see. Blocking screenshots does not stop such programs, or a camera pointed at the screen.
- **Older copies of the originals.** Scrambling ruins the file where it is. OneDrive's online recycle bin and version history, Windows restore points, other backups and spare areas of an SSD can still hold older copies. After adding files from OneDrive, empty its recycle bin at onedrive.com.
- **Seeing that a vault exists.** The vault's name and total size are visible.
- **Memory written to disk by Windows** in the page file or when hibernating. Turning on BitLocker covers this.

## Scratch files

Tables and files opened from inside compressed files use scratch files in `%TEMP%\BLCIT2`. They are encrypted with a key that is never saved, and Windows deletes them when they are closed.

## Restoring a backup

Choose **Open another vault** and pick the `.blcit` file in the backup folder. BLCIT offers to copy it to this PC. Deleting a file in the vault deletes it from the backup too.

Deleted files leave gaps that new files fill. **Settings, Give free space back...** makes the vault file smaller right away.

## Build

You need [llvm-mingw](https://github.com/mstorsjo/llvm-mingw/releases). `build.bat` uses the compiler on your PATH, or one unpacked in `%USERPROFILE%\c-tools`.

    build.bat          builds BLCIT2.exe
    build.bat test     builds and runs the tests (needs Python 3)
    build.bat shots    builds build\shots.exe, which can be screenshotted

`BLCIT2.exe /data <folder>` keeps its settings in another folder.

## Files

- `src/crypto.c`: AES, scrypt, authenticator codes, over Windows' own CNG library
- `src/vault.c`, `src/view.c`: the vault on disk
- `src/box.h`: single-file vaults, merging, copying
- `src/qr.c`: the QR code
- `src/zip.c`: making zips, and lists of what is in an archive
- `src/blackbox.c`: starts the Black Box's helper and checks what it says
- `src/kid.c`, `src/gz.c`: the helper itself. It is packed inside `BLCIT2.exe`
- `src/core.c`, `src/json.c`, `src/xlsx.c`, `src/grid.c`: tables
- `src/text.c`, `src/image.c`, `src/strip.c`, `src/main.c`: the window (`strip.c` is the progress bar)
- `linux/`: the Linux app: its window, and a thin layer that lets the same vault code run there
- `tests/`: engine tests, a helper that lies (`liar.c`) and one that tries to break out (`escape.c`)

MIT licence.
