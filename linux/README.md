# BLCIT for Linux

The same vault as BLCIT 2 for Windows, in a GTK window. It uses the same engine source files (`../src/vault.c`, `crypto.c`, `core.c`, `xlsx.c`, `qr.c`), so a `.blcit` file made on one opens on the other. See [MOVING.md](MOVING.md) to bring a vault over.

## What it does

Creates and opens vaults with a password and a phone code, resets them with the recovery key, adds files and folders (and can scramble the originals), shows and edits text, shows pictures, CSV, TSV and Excel tables with filter, sort and totals, exports, renames, deletes, backs up, merges, and saves copies. It locks after 5 minutes without use, when the screen locks, and before sleep.

## What only the Windows version has

- The Black Box.
- Looking inside, extracting and making archives.
- JSON as a table. Here it opens as text.
- Hiding the window from screenshots. Linux has no way for a program to ask for that.

What you copy out of a vault is cleared when it locks, but a clipboard history program may have kept its own copy.

"Scramble and delete" overwrites the original file in place. On an SSD, or on Btrfs and ZFS, old data may still remain on the drive, as with any such tool.

## Build it

    sudo apt install gcc make pkg-config libgtk-3-dev libssl-dev python3
    cd linux
    make
    make test
    make deb
