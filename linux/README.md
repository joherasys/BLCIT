# BLCIT for Linux

The same vault as BLCIT 2 for Windows, in a GTK window. It uses the same engine source files (those in `../src` that do not draw a window), so a `.blcit` file made on one opens on the other. See [MOVING.md](MOVING.md) to bring a vault over.

It has the same features, menus and shortcuts as the Windows app: compressed files that open like folders, the Black Box, Compress and Extract, and CSV, TSV, JSON and Excel tables. The [main page](../README.md) describes them. It locks after 5 minutes without use, when the screen locks, and before sleep.

## What differs from Windows

- **Screenshots.** The window is not hidden from screenshots and recordings. Linux has no way for a program to ask for that.
- **The Black Box's helper** is the program `blcit-box`. Instead of an AppContainer it uses the kernel's own limits (seccomp): once it has started it cannot open files, use the network, start programs or look at other programs, and its memory is limited. libarchive does the unpacking.
- **Virus check.** **Keep in vault** uses ClamAV if its service is running (`sudo apt install clamav-daemon`). If it is not, BLCIT says that the files will not be checked and lets you decide.
- **Pictures.** PNG, JPG, GIF, BMP, TIFF and ICO always work. WebP needs the package `webp-pixbuf-loader`, and HEIC and AVIF need `heif-gdk-pixbuf`. On systems with gdk-pixbuf 2.43 or newer, pictures are decoded by that library, with its own protection, instead of by `blcit-box`.

What you copy out of a vault is cleared when it locks, but a clipboard history program may have kept its own copy.

"Scramble and delete" overwrites the original file in place. On an SSD, or on Btrfs and ZFS, old data may still remain on the drive, as with any such tool.

## Build it

    sudo apt install gcc make pkg-config libgtk-3-dev libssl-dev libarchive13 python3
    cd linux
    make
    make test
    make deb
