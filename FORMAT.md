# The vault on disk

A vault is a folder. Numbers are little-endian. Times are Windows FILETIMEs. "Seal" means AES-256-GCM with a 12-byte nonce and a 16-byte tag after the data.

    vault.key, vault2.key    two copies of the header
    index.blc, index.old     the list of files, and the one before it
    files\<32 hex>.blc       one stored file each
    in-use.lock              exists only while the vault is open

A backup folder holds the same files, so it is a complete vault.

## Keys

- **Master key**: 32 random bytes made with the vault. It never changes.
- **Password key**: scrypt(password as UTF-8, salt, N = 2^17, r = 8, p = 1), 32 bytes.
- **Recovery key**: 20 random bytes, shown as base32. Its wrapping key is HMAC-SHA256(key = salt, recovery key).
- **Sub-keys**: HMAC-SHA256(master key, label), with the labels `BLCIT index`, `BLCIT files` and `BLCIT codes`.
- **File key**: 32 random bytes for each stored file.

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
