# Moving your vault from Windows to Linux

The vault is one file whose name ends in `.blcit`. The same file opens on both systems, with the same password, the same phone code and the same recovery key. Nothing is converted, and the file stays encrypted the whole way.

## 1. On Windows: make a copy

1. Open BLCIT and unlock your vault.
2. Choose **File, Save a copy of the vault to...** and save it on a USB stick.

If the vault is 4 GB or bigger, the stick must be formatted as exFAT or NTFS, because FAT32 cannot hold such a file.

You can also send the file another way, such as a network folder or cloud storage. If you copy the `.blcit` file yourself instead of using the menu, **lock the vault first**.

**Is your vault a folder with `vault.key` in it?** That is the older version 1 kind. Unlock it, choose **File, Make a single-file copy of this vault...**, and move the new `.blcit` file.

## 2. On Linux: install BLCIT

Ubuntu 22.04 or newer, Debian 12 or newer, Linux Mint 21 or newer, on a 64-bit Intel or AMD computer. Download the `.deb` from the releases page, then run this in the folder it was saved to:

    sudo apt install ./blcit_1.0.0_amd64.deb

## 3. On Linux: open the vault

1. Plug in the USB stick and start BLCIT.
2. Choose **Open an existing vault**, then **A vault file**, and pick the file on the stick.
3. Choose **Copy it to this computer and use that**. It goes into the folder `BLCIT Vaults` in your home folder.
4. Type your usual password and the code that your phone shows.
5. Open a few files to check them. Then set a backup: menu, **Backup folder...**

Keep the Windows vault until you have checked the Linux one.

## If you use both computers

They are two separate copies, and changes do not travel by themselves. To bring them together:

1. On one computer, save a copy of the vault to the USB stick.
2. On the other, unlock the vault and choose **Merge another copy of this vault...**. BLCIT shows what would change before it does anything. If a file was edited on both, you get both versions.
3. Save a copy of the merged vault and take it back to the first computer.

Never work in the same vault file from two computers at the same time, for example through a shared or cloud folder.

## If something goes wrong

- **The phone code is refused.** Codes depend on the time. Check that the clock and the time zone are right on the computer and the phone.
- **The file could not be read.** It was probably not copied completely. Eject the stick properly on Windows and copy it again.
- **Wrong password.** After 7 wrong passwords, only the recovery key opens that copy. Nothing is deleted.
