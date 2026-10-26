# Write-Ahead Log (WAL) & Storage Architecture

## 1. Overview

The Write-Ahead Log (WAL) provides durability and crash recovery for the key-value store.

### The Durability Invariant
> **No mutation is applied to the in-memory state machine until its record has been flushed and fsynced to disk.**

```
Client Request
      │
      ▼
Parse & Validate
      │
      ▼
Write Record to WAL ────────► OS Page Cache
      │
      ▼
   fdatasync()     ────────► Non-Volatile Storage (SSD/Disk)
      │
      ▼
Apply to In-Memory KVStore
      │
      ▼
Send Client Response
```

If the node crashes at any point:
- **Before `fdatasync()` returns:** The mutation never committed. Upon restart, recovery will not see the complete record. The client receives an error/disconnect and knows the request failed.
- **After `fdatasync()` but before response:** The mutation is securely logged. Upon restart, the WAL replayer applies the record, ensuring state consistency.

---

## 2. WAL Record Format

Every record is binary encoded with a fixed header, variable-length payload, and an integrity checksum.

```
Bytes   Width   Field       Description
────────────────────────────────────────────────────────────────────────────
0       4       magic       0x57414C01 ("WAL\x01")
4       8       lsn         Log Sequence Number (uint64, big-endian)
12      1       type        0x01 = SET, 0x02 = DELETE
13      4       key_len     Length of key in bytes (uint32, big-endian)
17      key_len key         UTF-8 / byte string key
17+k    4       val_len     Length of value in bytes (uint32, big-endian)
21+k    val_len value       UTF-8 / byte string value (0 bytes for DELETE)
21+k+v  4       crc32       IEEE 802.3 CRC32 over bytes [0 .. 21+k+v-1]
```

**Fixed overhead per record:** 25 bytes.

### Why CRC32?
A process crash or kernel panic can occur mid-write. The storage device might persist only the first few bytes of a record (torn write / partial write). Without a checksum, a partially written record might appear to have valid field lengths that read garbage. The CRC32 checksum over the entire record header and payload guarantees that torn writes or single-bit corruptions are immediately detected.

---

## 3. Durability: `write()` vs `fsync()` vs `fdatasync()`

1. **`write()`:**
   - Transfers data from userspace buffers to kernel page cache.
   - Returns almost instantaneously (~microseconds).
   - **Does NOT guarantee durability.** If power is cut, dirty pages in RAM vanish.

2. **`fsync(fd)`:**
   - Flushes dirty pages to the physical storage device and blocks until the drive acknowledges persistence.
   - Also flushes filesystem metadata (file modification timestamp, inode changes).

3. **`fdatasync(fd)`:**
   - Flushes file data pages and only metadata necessary to read the data (like file size).
   - Avoids unnecessary disk writes for attributes like `st_atime` or `st_mtime`.
   - Used by high-performance databases (PostgreSQL, SQLite, MySQL) for log appends.

---

## 4. Crash Recovery Procedure

When the server starts:
1. Opens `wal.log` and acquires an exclusive recovery lock.
2. Reads records sequentially from offset 0:
   - Validates the 4-byte magic (`0x57414C01`).
   - Reads LSN, operation type, key, and value.
   - Verifies the trailing CRC32 checksum against freshly computed CRC32.
3. If a record is valid:
   - Calls the state machine transition (`store.set()` or `store.del()`).
   - Advances `valid_offset` to the end of this record.
4. If a partial record, bad magic, or CRC mismatch is found:
   - **Torn tail detected.**
   - Recovery stops reading.
   - The file is truncated at `valid_offset` (`ftruncate`), discarding incomplete torn bytes.
   - The file offset is seeked to `valid_offset`.
5. The `next_lsn` is initialized to `last_recovered_lsn + 1`.
6. Normal server operations resume, and new writes append cleanly.
