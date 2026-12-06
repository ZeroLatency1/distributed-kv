// include/network/request_handler.hpp
//
// RequestHandler sits between the network layer and the KV state machine.
//
// It receives a parsed Request, dispatches to the KVStore, and returns
// a Response.  By isolating this logic:
//   - The TcpServer only handles I/O (reading/writing frames).
//   - The KVStore only handles state.
//   - The RequestHandler contains the dispatch logic.
//
// In later stages, when Raft is added, the RequestHandler will forward
// mutating operations (SET, DELETE) to the Raft leader instead of applying
// them directly to the local KVStore.

#pragma once

#include "common/protocol.hpp"
#include "common/logger.hpp"
#include "state_machine/kv_store.hpp"
#include "storage/wal.hpp"
#include "raft/raft_node.hpp"

#include <memory>

namespace kv {

class RequestHandler {
public:
    explicit RequestHandler(std::shared_ptr<KVStore> store,
                           std::shared_ptr<WriteAheadLog> wal = nullptr,
                           std::shared_ptr<raft::RaftNode> raft = nullptr)
        : store_{std::move(store)},
          wal_{std::move(wal)},
          raft_{std::move(raft)},
          log_{"handler"} {}

    proto::Response handle(const proto::Request& req) {
        proto::Response resp;
        resp.request_id = req.request_id;

        try {
            switch (req.op) {
                case proto::Op::SET: {
                    if (raft_) {
                        auto res = raft_->propose("SET:" + req.key + ":" + req.value);
                        if (res.status == raft::ProposeStatus::SUCCESS) {
                            resp.status = proto::Status::OK;
                        } else if (res.status == raft::ProposeStatus::NOT_LEADER ||
                                   res.status == raft::ProposeStatus::LEADER_TRANSITIONED) {
                            resp.status = proto::Status::NOT_LEADER;
                            resp.value  = "leader_id=" + std::to_string(res.leader_id);
                        } else {
                            resp.status = proto::Status::ERROR;
                            resp.value  = "raft propose failed";
                        }
                        break;
                    }
                    // Durability step: WAL append + sync must happen BEFORE in-memory apply
                    if (wal_) {
                        wal_->append_set(req.key, req.value);
                    }
                    store_->set(req.key, req.value);
                    resp.status = proto::Status::OK;
                    log_.debug("SET key={} value_len={}", req.key, req.value.size());
                    break;
                }
                case proto::Op::GET: {
                    if (raft_ && raft_->role() != raft::Role::LEADER) {
                        resp.status = proto::Status::NOT_LEADER;
                        resp.value  = "leader_id=" + std::to_string(raft_->leader_id());
                        break;
                    }
                    auto val = store_->get(req.key);
                    if (val) {
                        resp.status = proto::Status::OK;
                        resp.value  = *val;
                    } else {
                        resp.status = proto::Status::NOT_FOUND;
                    }
                    log_.debug("GET key={} found={}", req.key, val.has_value());
                    break;
                }
                case proto::Op::DELETE: {
                    if (raft_) {
                        auto res = raft_->propose("DEL:" + req.key);
                        if (res.status == raft::ProposeStatus::SUCCESS) {
                            resp.status = proto::Status::OK;
                        } else if (res.status == raft::ProposeStatus::NOT_LEADER ||
                                   res.status == raft::ProposeStatus::LEADER_TRANSITIONED) {
                            resp.status = proto::Status::NOT_LEADER;
                            resp.value  = "leader_id=" + std::to_string(res.leader_id);
                        } else {
                            resp.status = proto::Status::ERROR;
                            resp.value  = "raft propose failed";
                        }
                        break;
                    }
                    // Durability step: WAL append + sync before in-memory removal
                    if (wal_) {
                        wal_->append_delete(req.key);
                    }
                    bool removed = store_->del(req.key);
                    resp.status  = removed ? proto::Status::OK : proto::Status::NOT_FOUND;
                    log_.debug("DELETE key={} removed={}", req.key, removed);
                    break;
                }
                case proto::Op::EXISTS: {
                    if (raft_ && raft_->role() != raft::Role::LEADER) {
                        resp.status = proto::Status::NOT_LEADER;
                        resp.value  = "leader_id=" + std::to_string(raft_->leader_id());
                        break;
                    }
                    bool found  = store_->exists(req.key);
                    resp.status = proto::Status::OK;
                    resp.value  = found ? "1" : "0";
                    log_.debug("EXISTS key={} found={}", req.key, found);
                    break;
                }
            }
        } catch (const std::exception& ex) {
            log_.error("handler exception: {}", ex.what());
            resp.status = proto::Status::ERROR;
            resp.value  = ex.what();
        }

        return resp;
    }

private:
    std::shared_ptr<KVStore>        store_;
    std::shared_ptr<WriteAheadLog>  wal_;
    std::shared_ptr<raft::RaftNode> raft_;
    Logger                          log_;
};

} // namespace kv
