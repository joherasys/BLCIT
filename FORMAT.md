# The vault on disk

There are two kinds: a single file (version 2 of the app) and a folder (version 1). Keys and sealed pieces are the same in both. Numbers are little-endian. Times are Windows FILETIMEs. "Seal" means AES-256-GCM with a 12-byte nonce and a 16-byte tag after the data.

## Keys

- **Master key**: 32 random bytes made with the vault. It never changes.
- **Password key**: scrypt(password as UTF-8, salt, N = 2^17, r = 8, p = 1), 32 bytes.
- **Recovery key**: 20 random bytes, shown as base32. Its wrapping key is HMAC-SHA256(key = salt, recovery key).
- **Sub-keys**: HMAC-SHA256(master key, label), with the labels `BLCIT index`, `BLCIT files` and `BLCIT codes`.
- **File key**: 32 random bytes for each stored file.

# Folder vaults

    vault.key, vault2.key    two copies of the header
    index.blc, index.old     the list of files, and the one before it
    files\<32 hex>.blc       one stored file each
    in-use.lock              exists only while the vault is open

A backup folder holds the same files, so it is a complete vault.

## vault.key (272 bytes)

| Bytes | Holds |
|---|---|
| 8 | `BLCITVLT` |
| 4 x 4 | version (1), log2 N, r, p |
| 16 | vault id |
| 32, 12, 48 | password salt, nonce, sealed master key |
| 32, 12, 48 | recovery salt, nonce, sealed master key |
| 12, 36 | nonce, authenticator secret (20 bytes) sealed with the `BLCIT codes` key |

Every seal here also authenticates the first 40 bytes.

The authenticator secret is sealed with a key made from the master key. The code is therefore a check made by the app after the password is right, not part of the encryption.

## index.blc

`BLCITIDX`, a nonce, then the list sealed with the `BLCIT index` key, authenticating the vault id. The list is: version (4), count (4), save counter (8), then for each file:

id (16), file key (32), SHA-256 (32), size (8), added (8), modified (8), name length (4), name (UTF-16, `/` between folders).

## files\\*.blc

| Part | Holds |
|---|---|
| Header, 128 bytes | `BLCITOBJ`, id (16), nonce (12), file key sealed with the `BLCIT files` key, authenticating the first 24 bytes. The rest is zeros |
| Pieces | 65,536 bytes each (the last may be shorter), sealed with the file key. The nonce is the piece number |
| Footer | size, added, modified, SHA-256, id of the version it replaced (16), name length, name. Sealed with the file key, authenticating the id. The nonce is 8 bytes of FF, then zeros |
| End, 12 bytes | footer length (4), `BLCITOBJ` |

A file key is used for one version of one file only: an edit is stored as a new file with a new id and key. The footer lets BLCIT rebuild the list from the files if both index files are lost.

# Single-file vaults (.blcit)

    0        header, twice, 4 KB each
    8192     root, twice, 4 KB each
    16384    pieces, records and lists, each starting on a 4 KB boundary, in any order

**Header**: `BLCITBOX`, version 1 (4), zero (4), save counter (8), vault name (160, UTF-8, readable without the password), the 272 bytes of `vault.key`, SHA-256 of all of that. The two copies are written one after the other. The one with the higher counter counts.

**Wrong passwords**, 2,048 bytes into each header page: `BLCITTRY`, count (4), zero (4), save counter (8), seven times (8 each), SHA-256 of all of that. It is not secret. For a folder vault the same 112 bytes are kept in the app's settings folder.

**Sealed block**: an 8-byte mark, nonce (12), sealed content, tag. The key is `BLCIT index`. The mark and the vault id are authenticated.

**Root** (`BLCITROT`): save counter, place and length of the list (8 each). Save number n goes to root n mod 2, after the list has reached the disk. BLCIT opens the newest root whose list is whole.

**List** (`BLCITLST`): version (4), number of files (4), number of deleted files (4), save counter (8), the files, then the deleted files.

A file entry holds: id of this version (16), id of the file (16), file key (32), SHA-256 (32), size, added, modified, renamed, last kept (8 each), name length (4) and name, device name length (4) and device name, number of older versions (4) and the first 8 bytes of each id, number of stretches (4), then place and length of each stretch (16), and place and length of the record (16). All stretches but the last hold whole pieces.

A deleted-file entry holds: id of the file (16), id of its last version (16), when (8), number of older versions (4) and the first 8 bytes of each id.

**Record** (`BLCITREC`): the file's own entry, with the record's length (4) after the mark. BLCIT finds these by searching the file if both lists are lost.

**File name**: vault name, `-`, 10 characters, `.blcit`. The characters are the first 50 bits of the vault id, 5 at a time, in the alphabet `23456789ABCDEFGHJKLMNPQRSTUVWXYZ`.

Nothing that either root can reach is overwritten. Space given up becomes free only when both roots have moved on. Old lists and records, which held keys, are then overwritten with zeros.

## Merging

Copies share a vault id and master key. For each file id:

| Situation | Result |
|---|---|
| Only in one copy, never deleted in the other | Kept |
| One version is among the older versions of the other | The newer version |
| Neither is | Both are kept. The one modified last keeps the name and id. The other gets a new id, SHA-256(file id, version id) cut to 16 bytes, and its device in its name |
| Deleted in one copy, unchanged in the other | Asked. Keeping it sets "last kept" to now |
| Deleted in one copy, edited or kept later in the other | Kept |
| Renamed | The later name |
