#pragma once

#include "net/poller.hpp"
#include "net/socket.hpp"
#include "routing/router.hpp"
#include "server/connection.hpp"

#include <memory>
#include <unordered_map>
#include <vector>

class Server {
public:
    Server(unsigned short port, Router router, int backlog = 128);

    Server(const Server &) = delete;
    Server &operator=(const Server &) = delete;

    int run();

private:
    bool start_listening();
    void accept_connections();
    void handle_ready(const ReadyEvent &event);
    void update_interest(int fd, Connection &connection);
    void close_connection(int fd);

    unsigned short port_;
    int backlog_;
    Socket listener_;
    Poller poller_;
    Router router_;
    std::unordered_map<int, std::unique_ptr<Connection>> connections_;
    std::vector<ReadyEvent> ready_;
};
