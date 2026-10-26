// include/state_machine/kv_store.hpp
//
// Stage 1: In-memory KV store — the state machine.
//
// Design notes:
//   - Thread-safe: concurrent GET ops share the read lock;
//     SET/DELETE/EXISTS take the write lock.
//   - std::shared_mutex gives read/write semantics.
//     Many readers can proceed simultaneously; a writer gets exclusive access.
//   - The KVStore is intentionally decoupled from networking and from Raft.
//     In later stages the Raft state machine will call apply() here.
//   - RAII locking throughout: no manual lock/unlock calls.
//
// Why std::shared_mutex instead of std::mutex?
//   A plain mutex serialises every operation including concurrent reads.
//   GET operations do not mutate state, so multiple GETs running in parallel
//   is safe. std::shared_mutex (readers-writer lock) exploits this: multiple
//   threads hold shared (read) locks simultaneously; a writer waits for all
//   readers to finish, then holds an exclusive lock.

#pragma once

#include <string>
#include <string_view>
#include <optional>
#include <unordered_map>
#include <mutex>
#include <shared_mutex>

namespace kv {

class KVStore {
public:
    // SET key = value. Returns true always (idempotent overwrite).
    bool set(std::string_view key, std::string_view value) {
        std::unique_lock lk{mu_};
        store_[std::string{key}] = std::string{value};
        return true;
    }

    // GET key. Returns the value if it exists, std::nullopt otherwise.
    std::optional<std::string> get(std::string_view key) const {
        std::shared_lock lk{mu_};
        auto it = store_.find(std::string{key});
        if (it == store_.end()) return std::nullopt;
        return it->second;
    }

    // DELETE key. Returns true if the key existed and was removed.
    bool del(std::string_view key) {
        std::unique_lock lk{mu_};
        return store_.erase(std::string{key}) > 0;
    }

    // EXISTS key. Returns true if the key is present.
    bool exists(std::string_view key) const {
        std::shared_lock lk{mu_};
        return store_.count(std::string{key}) > 0;
    }

    // Size — useful for testing and metrics.
    std::size_t size() const {
        std::shared_lock lk{mu_};
        return store_.size();
    }

    // Clear all keys — useful for tests.
    void clear() {
        std::unique_lock lk{mu_};
        store_.clear();
    }

private:
    mutable std::shared_mutex                           mu_;
    std::unordered_map<std::string, std::string>        store_;
};

} // namespace kv
