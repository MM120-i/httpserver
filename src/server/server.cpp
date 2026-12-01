#include "server/server.hpp"

#include "net/socket.h"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <utility>

namespace {
    constexpr int k_accept_batch = 32;
}

Server::Server(unsigned short port, Router router, int backlog)
    : port_(port),
      backlog_(backlog),
      router_(std::move(router)) {
}

bool Server::start_listening(){
    listener_.reset(tcp_create());

    if(!listener_.valid()){
        std::perror("socket");
        return false;
    }

    if(tcp_set_reuseaddr(listener_.get()) == -1 ||
       tcp_bind(listener_.get(), port_) == -1){
        std::perror("bind");
        return false;
    }

    if(tcp_listen(listener_.get(), backlog_) == -1){
        std::perror("listen");
        return false;
    }

    if(tcp_set_nonblocking(listener_.get()) == -1){
        std::perror("fcntl");
        return false;
    }

    if(!poller_.valid()){
        std::perror("poller");
        return false;
    }

    if(!poller_.add(listener_.get(), PollEvent::Read)){
        std::perror("poller add");
        return false;
    }

    int snd_buf = 0;
    int rcv_buf = 0;

    if(tcp_buffer_sizes(listener_.get(), &snd_buf, &rcv_buf) == 0)
        std::printf("socket buffers: send = %d recv = %d bytes\n", snd_buf, rcv_buf);

    std::printf("Listening on 0.0.0.0:%d (Ctrl + C to stop)\n", port_);

    return true;
}

int Server::run(){
    if(!start_listening())
        return EXIT_FAILURE;

    std::printf("Event loop: single thread\n");

    while(true){
        if(poller_.wait(ready_, -1) == -1){
            std::perror("poller wait");
            return EXIT_FAILURE;
        }

        for(const ReadyEvent &event : ready_)
            handle_ready(event);
    }
}

void Server::accept_connections(){
    for(int accepted = 0; accepted < k_accept_batch; accepted++){
        const int client_fd = tcp_accept(listener_.get());

        if(client_fd == -1){
            if(errno == EAGAIN || errno == EWOULDBLOCK)
                break;

            std::perror("accept");
            break;
        }

        if(tcp_set_nonblocking(client_fd) == -1){
            std::perror("fcntl");
            tcp_close(client_fd);
            continue;
        }

        auto connection = std::make_unique<Connection>(Socket(client_fd));
        const int connection_fd = connection->fd();

        if(!poller_.add(connection_fd, PollEvent::Read)){
            std::perror("poller add");
            continue;
        }

        connections_.emplace(connection_fd, std::move(connection));
    }
}

void Server::handle_ready(const ReadyEvent &event){
    if(event.fd == listener_.get()){
        accept_connections();
        return;
    }

    const auto it = connections_.find(event.fd);

    if(it == connections_.end())
        return;

    Connection &connection = *it->second;

    if(has_event(event.events, PollEvent::Error)){
        connection.mark_closing();
    }
    else{
        const bool readable = has_event(event.events, PollEvent::Read);
        const bool writable = has_event(event.events, PollEvent::Write);

        if(readable)
            connection.on_readable(router_);

        if(writable && !connection.closing())
            connection.on_writable();

        if(has_event(event.events, PollEvent::Hangup) && !readable && !writable)
            connection.mark_closing();
    }

    if(connection.closing()){
        close_connection(event.fd);
        return;
    }

    update_interest(event.fd, connection);
}

void Server::update_interest(int fd, Connection &connection){
    const PollEvent wanted = connection.wants_write()
        ? PollEvent::Write
        : PollEvent::Read;

    if(!poller_.modify(fd, wanted)){
        std::perror("poller modify");
        close_connection(fd);
    }
}

void Server::close_connection(int fd){
    (void)poller_.remove(fd);
    connections_.erase(fd);
}
