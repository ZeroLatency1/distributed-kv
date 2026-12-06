// include/raft/raft_log.hpp
//
// Stage 9: Raft In-Memory & Append-Only Log Abstraction
//
// Invariants:
// - 1-based indexing: index 0 is a dummy sentinel entry (term=0, index=0).
// - Contiguous: every entry at position i has index == i.
// - Truncation: on uncommitted conflict, truncates conflicting suffix.

#pragma once

#include "rpc/rpc_message.hpp"
#include <vector>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <optional>

namespace kv::raft {

class RaftLog {
public:
    RaftLog() {
        // Sentinel entry at index 0
        entries_.push_back(rpc::LogEntry{
            .term = 0,
            .index = 0,
            .command = ""
        });
    }

    // Append a new entry created by this node (as Leader).
    uint64_t append(uint64_t term, std::string command) {
        uint64_t new_index = snapshot_index_ + static_cast<uint64_t>(entries_.size());
        entries_.push_back(rpc::LogEntry{
            .term = term,
            .index = new_index,
            .command = std::move(command)
        });
        return new_index;
    }

    [[nodiscard]] uint64_t snapshot_index() const noexcept { return snapshot_index_; }
    [[nodiscard]] uint64_t snapshot_term() const noexcept { return snapshot_term_; }

    [[nodiscard]] uint64_t last_index() const noexcept {
        return snapshot_index_ + static_cast<uint64_t>(entries_.size() - 1);
    }

    [[nodiscard]] uint64_t last_term() const noexcept {
        return entries_.empty() ? snapshot_term_ : entries_.back().term;
    }

    [[nodiscard]] bool has_index(uint64_t index) const noexcept {
        return index >= snapshot_index_ && (index - snapshot_index_) < entries_.size();
    }

    [[nodiscard]] uint64_t term_at(uint64_t index) const noexcept {
        if (!has_index(index)) return 0;
        return entries_[static_cast<size_t>(index - snapshot_index_)].term;
    }

    [[nodiscard]] const rpc::LogEntry& entry_at(uint64_t index) const {
        if (!has_index(index)) {
            throw std::out_of_range("RaftLog::entry_at: index out of bounds: " + std::to_string(index));
        }
        return entries_[static_cast<size_t>(index - snapshot_index_)];
    }

    // Returns a slice of entries in [start_index, last_index()]
    [[nodiscard]] std::vector<rpc::LogEntry> slice_from(uint64_t start_index) const {
        std::vector<rpc::LogEntry> slice;
        if (start_index <= snapshot_index_) start_index = snapshot_index_ + 1;
        if (!has_index(start_index)) return slice;
        size_t offset = static_cast<size_t>(start_index - snapshot_index_);
        slice.reserve(entries_.size() - offset);
        for (size_t i = offset; i < entries_.size(); ++i) {
            slice.push_back(entries_[i]);
        }
        return slice;
    }

    // Truncates log so that the highest valid index is 'index'.
    // If index >= last_index(), does nothing.
    void truncate_after(uint64_t index) {
        if (index < snapshot_index_) return;
        size_t keep = static_cast<size_t>(index - snapshot_index_ + 1);
        if (keep < entries_.size()) {
            entries_.resize(keep);
        }
    }

    // Compact log entries up to and including 'index' (which must be <= last_index()).
    void compact_up_to(uint64_t index, uint64_t term) {
        if (index <= snapshot_index_ || !has_index(index)) return;
        size_t offset = static_cast<size_t>(index - snapshot_index_);
        std::vector<rpc::LogEntry> compacted;
        compacted.reserve(entries_.size() - offset);
        compacted.push_back(rpc::LogEntry{.term = term, .index = index, .command = ""});
        for (size_t i = offset + 1; i < entries_.size(); ++i) {
            compacted.push_back(std::move(entries_[i]));
        }
        entries_ = std::move(compacted);
        snapshot_index_ = index;
        snapshot_term_  = term;
    }

    // Reconcile and append entries received from leader via AppendEntries.
    // Handles conflict detection, truncation of conflicting suffixes, and appending new entries.
    void append_entries_from_leader(const std::vector<rpc::LogEntry>& new_entries) {
        for (const auto& entry : new_entries) {
            if (entry.index <= snapshot_index_) {
                continue; // Already compacted in snapshot
            }
            size_t offset = static_cast<size_t>(entry.index - snapshot_index_);
            if (offset < entries_.size()) {
                if (entries_[offset].term != entry.term) {
                    // Conflict found: truncate everything from offset onward
                    entries_.resize(offset);
                    entries_.push_back(entry);
                }
            } else if (offset == entries_.size()) {
                entries_.push_back(entry);
            } else {
                throw std::runtime_error("RaftLog: gap detected in log append! Expected index " +
                                         std::to_string(snapshot_index_ + entries_.size()) + ", got " + std::to_string(entry.index));
            }
        }
    }

    [[nodiscard]] size_t size() const noexcept {
        return entries_.size();
    }

    void load_from_vector(std::vector<rpc::LogEntry> loaded) {
        if (loaded.empty()) {
            entries_.clear();
            entries_.push_back(rpc::LogEntry{.term = 0, .index = 0, .command = ""});
        } else {
            entries_ = std::move(loaded);
        }
    }

    [[nodiscard]] const std::vector<rpc::LogEntry>& all_entries() const noexcept {
        return entries_;
    }

private:
    uint64_t                   snapshot_index_{0};
    uint64_t                   snapshot_term_{0};
    std::vector<rpc::LogEntry> entries_;
};

} // namespace kv::raft
