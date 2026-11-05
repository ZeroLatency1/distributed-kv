# Raft Consensus Protocol — Architectural Specification & Formal Invariants

## 1. Overview & Motivation

In Stages 1–8, we progressed from an in-memory single-node key-value store to an append-only WAL, single-node client/server protocols, cluster topology, node-to-node binary RPC, and primary-backup semi-synchronous replication.

While semi-synchronous replication guarantees durability across a quorum if the primary remains healthy, it **cannot** solve the fundamental distributed systems problems:
1. **Dynamic Leader Election**: Who becomes primary when the leader crashes or is partitioned?
2. **Split-Brain Prevention**: How do we ensure two nodes never simultaneously accept writes in the same logical term?
3. **Log Inconsistency Reconciliation**: How do we safely repair divergent logs across followers after leader crashes?

Raft solves these problems by decomposing consensus into three independent subproblems:
1. **Leader Election**
2. **Log Replication**
3. **Safety Enforcement**

---

## 2. Raft Roles and State Transitions

At any time, each cluster node is in one of three roles:

`
                  ┌───────────────────────────────┐
                  │                               │
                  ▼                               │
          ┌───────────────┐  Times out,           │
          │               │  starts election      │
          │   FOLLOWER    ├─────────────────┐     │
          │               │                 │     │
          └───────┬───────┘                 ▼     │
                  ▲                 ┌───────────────┐
                  │  Discovers      │               │
                  │  higher term    │   CANDIDATE   │
                  │  or leader      │               │
                  ├─────────────────┴───────┬───────┘
                  │                         │
                  │                         │ Receives votes
                  │                         │ from majority
                  │                         ▼
                  │                 ┌───────────────┐
                  │  Discovers      │               │
                  │  higher term    │    LEADER     │
                  └─────────────────┤               │
                                    └───────────────┘
`

### 2.1 Follower
- **Behavior**: Completely passive. Responds to incoming RPCs from Candidates and Leaders. Never initiates RPCs independently.
- **Heartbeat & Election Timer**: Every Follower maintains a randomized election timer ({election} \in [150\,\text{ms}, 300\,\text{ms}]$). If no AppendEntries (heartbeat) or valid RequestVote is received before the timer fires, the Follower assumes the leader is dead and transitions to **Candidate**.

### 2.2 Candidate
- **Behavior**: Increments currentTerm, votes for itself, resets election timer, and broadcasts RequestVote RPCs in parallel to all peers.
- **Outcomes**:
  1. **Wins election**: Receives votes from a majority ($\lfloor N/2 \rfloor + 1$) of nodes $\rightarrow$ transitions to **Leader** and immediately broadcasts heartbeats.
  2. **Discovers existing leader or higher term**: Receives AppendEntries with $\text{term} \ge \text{currentTerm}$ or an RPC with higher term $\rightarrow$ reverts to **Follower**.
  3. **Election timeout elapses**: A split-vote occurred $\rightarrow$ increments currentTerm again, starts a new election with a freshly randomized timeout.

### 2.3 Leader
- **Behavior**: Handles all client read/write proposals. Replicates log entries to followers via AppendEntries. Sends periodic empty AppendEntries (heartbeats every 50ms) to suppress peer elections.
- **Step-down**: If the Leader receives any RPC request or reply with $\text{term} > \text{currentTerm}$, it immediately steps down to **Follower** and updates its term.

---

## 3. Logical Time: The Term Concept

Distributed systems have no shared clock (physical clocks drift under NTP and skew unpredictably). Raft replaces physical time with **Terms**:
- Terms act as logical clocks (Lamport timestamps).
- Terms are arbitrary integers incremented monotonically: , 2, 3, \dots$.
- Each term begins with an election. If a split-vote occurs, the term ends with no leader; a new term begins immediately.
- **Invariant**: At most one leader can be elected in any single term.
- **Term Exchange Rule**: Every RPC request and reply carries the sender's currentTerm. If either party discovers a higher term, it updates its own currentTerm and steps down to Follower. If an incoming RPC has a stale term ($\text{term} < \text{currentTerm}$), the recipient rejects the RPC outright.

---

## 4. Heartbeats and Randomized Election Timeouts

To prevent **split votes** (where two candidates start elections simultaneously, each get 1 peer vote in a 3-node cluster, and neither reaches a majority), Raft uses **randomized election timeouts**:
- If nodes timed out deterministically at  = 200\,\text{ms}$, all followers would convert to Candidate at the exact same millisecond and split votes indefinitely.
- By randomizing  \in [150\,\text{ms}, 300\,\text{ms}]$, one node's timer expires first (e.g. at 162ms), broadcasts RequestVote, and collects votes before competitors time out.
- **Heartbeat interval** ({heartbeat} \approx 50\,\text{ms}$) is kept significantly shorter than {election}$ to ensure reliable leader suppression under normal network conditions ({broadcast} \ll T_{heartbeat} \ll T_{election} \ll \text{MTBF}$).

---

## 5. Log Matching Property & Commit Index vs. Applied Index

### 5.1 Log Structure
Each log entry contains:
- index: 1-based monotonically increasing integer position in the log.
- 	erm: the leader's term when the entry was created.
- command: the state machine command (e.g. SET:key:val).

### 5.2 Log Matching Property
If two entries in different logs have the same index and term:
1. They store the same command.
2. Their logs are identical in all entries up through the given index.

*Why this holds*:
- A leader creates at most one entry with a given index in a given term, and entries never change position.
- AppendEntries performs an inductive consistency check: the leader includes prevLogIndex and prevLogTerm. If the follower does not find a matching entry at prevLogIndex with prevLogTerm, it rejects the append! By induction, whenever AppendEntries returns success, the follower's log is verified identical to the leader's up to that point.

### 5.3 Commit Index vs. Applied Index
- commitIndex: The highest log index known to be committed (durable on a majority of nodes). Monotonically increasing.
- lastApplied: The highest log index applied to the local finite state machine (KVStore). Monotonically increasing.
- **Safety guarantee**:  \le \text{lastApplied} \le \text{commitIndex} \le \text{log.lastIndex()}$.
- Only committed entries may be applied to the state machine. Once applied, an entry is permanent and will never be overwritten or rolled back.

---

## 6. The Five Core Raft Safety Invariants

| Safety Invariant | Formal Statement | How Raft Enforces It |
|---|---|---|
| **Election Safety** | At most one leader can be elected in a given term. | A candidate requires votes from a majority ($\lfloor N/2 \rfloor + 1$). Each voter can cast at most **one** vote per term on a first-come, first-served basis. Two majorities in cluster size $ must overlap by at least one node. |
| **Leader Append-Only** | A leader never overwrites or truncates its own log entries; it only appends new entries. | The leader implementation never modifies existing log indices or shrinks its log. |
| **Log Matching** | If two logs contain an entry with the same index and term, then the logs are identical in all entries through that index. | Enforced by the prevLogIndex / prevLogTerm check in AppendEntries. Followers reject mismatches until the leader backtracks to the common prefix. |
| **Leader Completeness** | If a log entry is committed in a given term, then that entry will be present in the logs of the leaders for all higher-numbered terms. | Enforced during election by the **Election Restriction**: voter $ denies vote to candidate $ unless $'s log is **at least as up-to-date** as $'s log (.\text{lastTerm} > V.\text{lastTerm}$, or (.\text{lastTerm} == V.\text{lastTerm} \land C.\text{lastIndex} \ge V.\text{lastIndex}$)). |
| **State Machine Safety** | If a server has applied a log entry at a given index to its state machine, no other server will ever apply a different log entry for the same index. | Follows directly from Leader Completeness and Log Matching: once committed and applied, all future leaders contain the entry and will replicate it. |

---

## 7. Leader Election Algorithm Line-by-Line

### RequestVoteArgs:
`cpp
struct RequestVoteArgs {
    uint64_t term;           // candidate's term
    uint32_t candidate_id;   // candidate requesting vote
    uint64_t last_log_index; // index of candidate's last log entry
    uint64_t last_log_term;  // term of candidate's last log entry
};
`

### RequestVote Receiver Logic:
1. If rgs.term < currentTerm: return oteGranted = false, 	erm = currentTerm.
2. If rgs.term > currentTerm: set currentTerm = args.term, transition to FOLLOWER, otedFor = 0.
3. Check election restriction:
   - Candidate is up-to-date if:
     - rgs.last_log_term > my_last_log_term, OR
     - rgs.last_log_term == my_last_log_term && args.last_log_index >= my_last_log_index.
4. If (otedFor == 0 || votedFor == args.candidate_id) AND candidate is up-to-date:
   - otedFor = args.candidate_id
   - Reset election timer!
   - Return oteGranted = true, 	erm = currentTerm.
5. Else:
   - Return oteGranted = false, 	erm = currentTerm.

---

## 8. Log Replication & Quorum Commitment

### AppendEntriesArgs:
`cpp
struct AppendEntriesArgs {
    uint64_t term;             // leader's term
    uint32_t leader_id;        // so follower can redirect clients
    uint64_t prev_log_index;   // index of log entry immediately preceding new ones
    uint64_t prev_log_term;    // term of prev_log_index entry
    std::vector<LogEntry> entries; // empty for heartbeat
    uint64_t leader_commit;    // leader's commitIndex
};
`

### AppendEntries Receiver Logic:
1. If rgs.term < currentTerm: return success = false, 	erm = currentTerm.
2. Reset election timer (valid leader is alive).
3. If rgs.term > currentTerm: set currentTerm = args.term, transition to FOLLOWER, otedFor = 0.
4. Check if log contains an entry at prev_log_index with term matching prev_log_term:
   - If not (log too short or term mismatch): return success = false, match_index = my_log_size.
5. If an existing entry conflicts with a new one (same index but different terms):
   - Delete the existing entry and all that follow it (log truncation).
6. Append any new entries not already in the log.
7. If rgs.leader_commit > commitIndex:
   - commitIndex = min(args.leader_commit, last_index_of_new_entries).
   - Wake up apply worker thread to apply entries up to commitIndex to KVStore.
8. Return success = true, match_index = last_log_index.

### Leader Quorum Commitment Rule (Section 5.4.2 in Raft paper):
The leader counts matchIndex[peer]:
- If there exists an  > \text{commitIndex}$ such that a majority of matchIndex[i] >= N, AND log[N].term == currentTerm:
  - commitIndex = N
  - Leader applies committed entries to KVStore and replies to client!
