# Wire Protocol Specification

## Overview

TCP is a **byte stream protocol**, not a message protocol.

A single `recv()` call may return:
- **Fewer bytes** than one message (partial read — extremely common)
- **Exactly one message** (lucky case, not guaranteed)
- **Multiple messages** (coalesced reads — common on loopback)

The OS kernel is free to deliver data in any chunk sizes it chooses. Relying on `recv()` to return a complete message is one of the most common networking bugs in beginner TCP code.

We solve this with **explicit message framing**.

---

## Frame Format

Every message — request or response — is wrapped in a frame:

```
Byte offset   Width   Field
──────────────────────────────────────────────────────────────
0             2       magic   = 0x4B56 ("KV")
2             4       length  = uint32, big-endian
                               number of payload bytes
6             length  payload = serialised Request or Response
```

**Total frame size:** `6 + length` bytes.

### Magic Bytes

`0x4B 0x56` — ASCII `KV`.

Purpose: quickly detect misaligned streams, wrong client connections, or protocol version mismatches. If the first two bytes of a connection are not `0x4B56`, the server closes the connection immediately.

### Length Field

Big-endian unsigned 32-bit integer. Maximum value: `1,048,576` (1 MiB).

A message with a `length` field greater than 1 MiB is rejected and the connection is closed. This prevents memory exhaustion from malformed or malicious clients.

### Why Big-Endian?

Network byte order is big-endian (RFC 1700). All multi-byte integers in network protocols are conventionally big-endian.

---

## Payload Format

The payload is a newline-delimited (`\n`) sequence of fields encoded as UTF-8 text.

**Keys and values must not contain `\n`** (newline is the field separator).

### Request Payload

```
request_id\n
operation\n
key\n
[value\n]      ← only present for SET
```

**Fields:**

| Field | Type | Description |
|---|---|---|
| `request_id` | uint64, decimal | Unique per-request ID. Used for response correlation and deduplication. |
| `operation` | string | One of: `SET`, `GET`, `DELETE`, `EXISTS` |
| `key` | string | Non-empty, no newline |
| `value` | string | Only present for SET. May be empty. |

### Response Payload

```
request_id\n
status\n
[value\n]        ← present when status=OK and op=GET or EXISTS
[leader_hint\n]  ← present when status=NOT_LEADER
```

**Status codes:**

| Status | Meaning |
|---|---|
| `OK` | Operation succeeded |
| `NOT_FOUND` | Key does not exist (GET, DELETE) |
| `ERROR` | Server-side error (value field contains message) |
| `NOT_LEADER` | This node is not the Raft leader (future stages) |

---

## Example Exchange

**Client sends `SET name alice`:**
```
Frame header: 0x4B 0x56 | 0x00 0x00 0x00 0x11 (17 bytes)
Payload:      "1\nSET\nname\nalice\n"
```

**Server responds `OK`:**
```
Frame header: 0x4B 0x56 | 0x00 0x00 0x00 0x04 (4 bytes)
Payload:      "1\nOK\n"
```

**Client sends `GET name`:**
```
Frame header: 0x4B 0x56 | 0x00 0x00 0x00 0x0B (11 bytes)
Payload:      "2\nGET\nname\n"
```

**Server responds with value:**
```
Frame header: 0x4B 0x56 | 0x00 0x00 0x00 0x0D (13 bytes)
Payload:      "2\nOK\nalice\n"
```

---

## Partial Read Handling

The receiver uses `recv_exact(fd, buf, n)`:

```
loop:
    got = recv(fd, buf + offset, remaining)
    if got == 0: connection closed (EOF)
    if got <  0: error (check errno, retry on EINTR)
    offset    += got
    remaining -= got
    if remaining == 0: done
```

This is implemented in `include/network/socket_utils.hpp`.

---

## Error Handling

| Condition | Behaviour |
|---|---|
| Wrong magic bytes | Server closes connection immediately |
| Length > 1 MiB | Server closes connection |
| Incomplete frame (EOF mid-header or mid-payload) | `PeerClosedError` thrown, connection closed |
| Unknown operation in payload | Server sends `ERROR` response |
| Malformed field count | Server sends `ERROR` response |
| `EINTR` during recv/send | Retry the call |

---

## Design Decisions

**Why text payload instead of binary?**

For Stage 1/2, text fields are easier to debug (hexdump, nc, wireshark). The framing is binary (magic + length prefix). If performance becomes a bottleneck in Stage 25, we can switch the payload to a more compact binary encoding — the frame header is compatible with any payload encoding.

**Why not the Redis RESP protocol?**

This project designs its own protocol deliberately. Understanding RESP is useful, but designing and implementing a protocol yourself demonstrates deeper understanding. The protocol here differs from RESP in several intentional ways (e.g., request_id for correlation, response matching).

**Why 1 MiB maximum?**

Protects against memory exhaustion. A production KV store would tune this limit based on expected value sizes.
