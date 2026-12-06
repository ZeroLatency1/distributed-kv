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
        uint64_t new_index = static_cast<uint64_t>(entries_.size());
        entries_.push_back(rpc::LogEntry{
            .term = term,
            .index = new_index,
            .command = std::move(command)
        });
        return new_index;
    }

    [[nodiscard]] uint64_t last_index() const noexcept {
        return static_cast<uint64_t>(entries_.size() - 1);
    }

    [[nodiscard]] uint64_t last_term() const noexcept {
        return entries_.empty() ? 0 : entries_.back().term;
    }

    [[nodiscard]] bool has_index(uint64_t index) const noexcept {
        return index < entries_.size();
    }

    [[nodiscard]] uint64_t term_at(uint64_t index) const noexcept {
        if (index >= entries_.size()) return 0;
        return entries_[index].term;
    }

    [[nodiscard]] const rpc::LogEntry& entry_at(uint64_t index) const {
        if (index >= entries_.size()) {
            throw std::out_of_range("RaftLog::entry_at: index out of bounds: " + std::to_string(index));
        }
        return entries_[index];
    }

    // Returns a slice of entries in [start_index, last_index()]
    [[nodiscard]] std::vector<rpc::LogEntry> slice_from(uint64_t start_index) const {
        std::vector<rpc::LogEntry> slice;
        if (start_index >= entries_.size()) return slice;
        slice.reserve(entries_.size() - start_index);
        for (size_t i = static_cast<size_t>(start_index); i < entries_.size(); ++i) {
            slice.push_back(entries_[i]);
        }
        return slice;
    }

    // Truncates log so that the highest valid index is 'index'.
    // If index >= last_index(), does nothing.
    void truncate_after(uint64_t index) {
        if (index + 1 < entries_.size()) {
            entries_.resize(static_cast<size_t>(index + 1));
        }
    }

    // Reconcile and append entries received from leader via AppendEntries.
    // Handles conflict detection, truncation of conflicting suffixes, and appending new entries.
    void append_entries_from_leader(const std::vector<rpc::LogEntry>& new_entries) {
        for (const auto& entry : new_entries) {
            if (entry.index < entries_.size()) {
                if (entries_[entry.index].term != entry.term) {
                    // Conflict found: truncate everything from entry.index onward
                    entries_.resize(static_cast<size_t>(entry.index));
                    entries_.push_back(entry);
                }
                // If term matches, entry is already present and matches
            } else if (entry.index == entries_.size()) {
                entries_.push_back(entry);
            } else {
                throw std::runtime_error("RaftLog: gap detected in log append! Expected index " +
                                         std::to_string(entries_.size()) + ", got " + std::to_string(entry.index));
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
    std::vector<rpc::LogEntry> entries_;
};

} // namespace kv::raft
