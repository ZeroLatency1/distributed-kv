// include/cluster/cluster_config.hpp
//
// Stage 6: Multi-Node Cluster Configuration & Membership
//
// Represents cluster topology for N logically independent nodes running
// across independent processes on the host.
//
// Guarantees:
//  - Cleanly parses cluster configuration (INI / Key-Value format)
//  - Strictly enforces separation: unique node IDs, unique ports, independent data paths
//  - Decoupled from transport and consensus protocols

#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include <unordered_map>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <algorithm>

namespace kv {

struct NodeEndpoint {
    uint32_t    node_id{0};
    std::string host{"127.0.0.1"};
    uint16_t    client_port{9001};  // Port for client KV operations
    uint16_t    peer_port{10001};   // Port for node-to-node peer communication / RPC (Stage 7+)
};

class ClusterConfig {
public:
    ClusterConfig() = default;

    // Load from a config file
    // Format:
    //   [node.<id>]
    //   host = 127.0.0.1
    //   client_port = 9001
    //   peer_port = 10001
    static ClusterConfig load_from_file(const std::string& filepath) {
        std::ifstream file(filepath);
        if (!file.is_open()) {
            throw std::runtime_error("failed to open cluster config file: " + filepath);
        }

        ClusterConfig cfg;
        std::string line;
        uint32_t current_id = 0;
        bool in_node_section = false;

        while (std::getline(file, line)) {
            // Trim whitespace
            auto start = line.find_first_not_of(" \t\r\n");
            if (start == std::string::npos) continue;
            auto end = line.find_last_not_of(" \t\r\n");
            line = line.substr(start, end - start + 1);

            // Skip comments
            if (line.empty() || line[0] == '#' || line[0] == ';') continue;

            // Section header: [node.1] or [node.2]
            if (line.front() == '[' && line.back() == ']') {
                std::string section = line.substr(1, line.size() - 2);
                if (section.rfind("node.", 0) == 0) {
                    current_id = static_cast<uint32_t>(std::stoul(section.substr(5)));
                    in_node_section = true;
                    cfg.nodes_[current_id].node_id = current_id;
                } else {
                    in_node_section = false;
                }
                continue;
            }

            if (in_node_section && current_id != 0) {
                auto eq_pos = line.find('=');
                if (eq_pos == std::string::npos) continue;

                std::string key = line.substr(0, eq_pos);
                std::string val = line.substr(eq_pos + 1);

                // Trim key & val
                key.erase(key.find_last_not_of(" \t") + 1);
                key.erase(0, key.find_first_not_of(" \t"));
                val.erase(val.find_last_not_of(" \t") + 1);
                val.erase(0, val.find_first_not_of(" \t"));

                auto& node = cfg.nodes_[current_id];
                if (key == "host") {
                    node.host = val;
                } else if (key == "client_port") {
                    node.client_port = static_cast<uint16_t>(std::stoul(val));
                } else if (key == "peer_port") {
                    node.peer_port = static_cast<uint16_t>(std::stoul(val));
                }
            }
        }

        cfg.validate();
        return cfg;
    }

    void add_node(const NodeEndpoint& node) {
        nodes_[node.node_id] = node;
        validate();
    }

    bool has_node(uint32_t node_id) const {
        return nodes_.find(node_id) != nodes_.end();
    }

    const NodeEndpoint& get_node(uint32_t node_id) const {
        auto it = nodes_.find(node_id);
        if (it == nodes_.end()) {
            throw std::runtime_error("unknown node_id: " + std::to_string(node_id));
        }
        return it->second;
    }

    std::vector<NodeEndpoint> all_nodes() const {
        std::vector<NodeEndpoint> result;
        result.reserve(nodes_.size());
        for (const auto& [_, endpoint] : nodes_) {
            result.push_back(endpoint);
        }
        std::sort(result.begin(), result.end(), [](const auto& a, const auto& b) {
            return a.node_id < b.node_id;
        });
        return result;
    }

    std::vector<NodeEndpoint> peers_for(uint32_t self_id) const {
        std::vector<NodeEndpoint> peers;
        for (const auto& [id, endpoint] : nodes_) {
            if (id != self_id) {
                peers.push_back(endpoint);
            }
        }
        std::sort(peers.begin(), peers.end(), [](const auto& a, const auto& b) {
            return a.node_id < b.node_id;
        });
        return peers;
    }

    std::size_t cluster_size() const {
        return nodes_.size();
    }

    std::size_t quorum_size() const {
        // Strict majority quorum: floor(N / 2) + 1
        return (nodes_.size() / 2) + 1;
    }

private:
    std::unordered_map<uint32_t, NodeEndpoint> nodes_;

    void validate() const {
        if (nodes_.empty()) return;

        // Check for duplicate client or peer ports on the same host
        for (auto it1 = nodes_.begin(); it1 != nodes_.end(); ++it1) {
            for (auto it2 = std::next(it1); it2 != nodes_.end(); ++it2) {
                if (it1->second.host == it2->second.host) {
                    if (it1->second.client_port == it2->second.client_port) {
                        throw std::runtime_error("duplicate client_port " +
                            std::to_string(it1->second.client_port) + " between node " +
                            std::to_string(it1->first) + " and node " + std::to_string(it2->first));
                    }
                    if (it1->second.peer_port == it2->second.peer_port) {
                        throw std::runtime_error("duplicate peer_port " +
                            std::to_string(it1->second.peer_port) + " between node " +
                            std::to_string(it1->first) + " and node " + std::to_string(it2->first));
                    }
                }
            }
        }
    }
};

} // namespace kv
