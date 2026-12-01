#pragma once

#include "http/parser.h"
#include "net/socket.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>

class Router;

enum class ConnectionState: std::uint8_t {
    Reading,
    Processing,
    Writing,
    Closing,
};

class Connection {
private:
    void process_input(const Router &router);
    void compact_input() noexcept;
    void queue_error(int status);

    Socket socket_;
    ConnectionState state_ = ConnectionState::Reading;

    std::array<char, HTTP_MAX_REQUEST_SIZE> input_{};
    size_t input_len_ = 0;
    size_t input_pos_ = 0;

    std::deque<std::string> output_;
    size_t output_offset_ = 0;

    bool close_after_write_ = false;
    bool peer_closed_ = false;

public:
    explicit Connection(Socket socket);

    Connection(const Connection &) = delete;
    Connection &operator = (const Connection &) = delete;

    [[nodiscard]] int fd() const noexcept {
        return socket_.get();
    }

    [[nodiscard]] ConnectionState state() const noexcept {
        return state_;
    }

    [[nodiscard]] bool wants_read() const noexcept {
        return state_ == ConnectionState::Reading;
    }

    [[nodiscard]] bool wants_write() const noexcept {
        return state_ == ConnectionState::Writing;
    } 

    [[nodiscard]] bool closing() const noexcept {
        return state_ == ConnectionState::Closing;
    }

    void mark_closing() noexcept {
        state_ = ConnectionState::Closing;
    }

    void on_readable(const Router &router);
    void on_writable();
};
