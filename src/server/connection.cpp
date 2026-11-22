#include "server/connection.hpp"
#include "http/parser.h"
#include "http/response.hpp"
#include "http/request.hpp"
#include "net/socket.h"
#include "routing/router.hpp"

#include <cctype>
#include <cerrno>
#include <cstddef>
#include <cstring>
#include <cwctype>
#include <string_view>

namespace {
    bool ascii_equal_ci(std::string_view a, std::string_view b){
        if(a.size() != b.size())
            return false;

        for(size_t i = 0; i < a.size(); i++){
            const auto ca = static_cast<unsigned char>(a[i]);
            const auto cb = static_cast<unsigned char>(b[i]);

            if(std::tolower(ca) != std::towlower(cb))
                return false;
        }

        return true;
    }

    bool header_has_token(std::string_view value, std::string_view token){
        size_t pos = 0;

        while(pos <= value.size()){
            const size_t comma = value.find(',', pos);
            const size_t end = (comma == std::string_view::npos)
                                ? value.size()
                                : comma;

            size_t begin = pos;

            while(begin < end && (value[begin] == ' ' || value[begin] == '\t'))
                begin++;

            size_t last = end;

            while(last > begin && (value[last - 1] == ' ' || value[last - 1] == '\t'))
                last--;

            if(ascii_equal_ci(value.substr(begin, last - begin), token))
                return true;

            if(comma == std::string_view::npos)
                break;

            pos = comma + 1;
        }

        return false;
    }

    bool should_keep_alive(const HttpRequest &request){
        if(request.version != "HTTP/1.1")
            return false;

        const auto it = request.headers.find("connection");

        if(it == request.headers.end())
            return true;

        return !header_has_token(it->second, "close");
    }
}

Connection::Connection(Socket socket): socket_(std::move(socket)) {}

void Connection::compact_input() noexcept {
    if(input_pos_ == 0)
        return;

    const size_t remaining = input_len_ - input_pos_;

    if(remaining > 0)
        std::memmove(input_.data(), input_.data() + input_pos_, remaining);

    input_len_ = remaining;
    input_pos_ = 0;
}

void Connection::queue_error(int status){
    const HttpResponse response = make_response(status, reason_phrase(status) + "\n");
    output_.push_back(serialize_response(response));
    close_after_write_ = true;
    state_ = ConnectionState::Writing;
}

void Connection::process_input(const Router &router){
    state_ = ConnectionState::Processing;

    while(input_pos_ < input_len_){
        http_parse_error_t parse_error = HTTP_PARSE_OK;
        size_t consumed = 0;

        const std::string_view raw(
            input_.data() + input_pos_,
            input_len_ - input_pos_
        );

        const auto request = parse_http(raw, &parse_error, &consumed);

        if(!request){
            if(parse_error == HTTP_PARSE_INCOMPLETE){
                if(input_len_ - input_pos_ >= input_.size()){
                    queue_error(413);
                    return;
                }

                break;
            }

            queue_error(http_status_for_error(parse_error));
            return;
        }

        if(consumed == 0){
            queue_error(500);
            return;
        }

        const bool keep_alive = should_keep_alive(*request);
        output_.push_back(serialize_response(router.route(*request), keep_alive));
        input_pos_ += consumed;

        if(!keep_alive){
            close_after_write_ = true;
            break;
        }
    }

    compact_input();

    if(!output_.empty())
        state_ = ConnectionState::Writing;
    else if(close_after_write_)
        state_ = ConnectionState::Closing;
    else
        state_ = ConnectionState::Reading;
}

void Connection::on_readable(const Router &router){
    if(state_ != ConnectionState::Reading)
        return;

    while(state_ == ConnectionState::Reading){
        compact_input();
        const size_t space = input_.size() - input_len_;

        if(space == 0){
            queue_error(413);
            return;
        }

        const ssize_t received = tcp_recv(
            socket_.get(), 
            input_.data() + input_len_,
        space
        );

        if(received > 0){
            input_len_ += static_cast<size_t>(received);
            process_input(router);
            continue;
        }

        if(received == 0){
            peer_closed_ = true;

            state_ = output_.empty()
                ? ConnectionState::Closing
                : ConnectionState::Writing;

            return;
        }

        if(errno == EAGAIN || errno == EWOULDBLOCK)
            return;

        state_ = ConnectionState::Closing;
        return;
    }
}

void Connection::on_writable(){
    if(state_ != ConnectionState::Writing)
        return;

    while (!output_.empty()) {
        std::string &front = output_.front();

        const ssize_t sent = tcp_send(
            socket_.get(), 
            front.data() + output_offset_, 
            front.size() - output_offset_
        );

        if(sent > 0){
            output_offset_ += static_cast<size_t>(sent);

            if(output_offset_ == front.size()){
                output_.pop_front();
                output_offset_ = 0;
            }

            continue;
        }

        if(sent == -1 && (errno == EAGAIN || errno == EWOULDBLOCK))
            return;

        state_ = ConnectionState::Closing;
        return;
    }

    if(close_after_write_ || peer_closed_)
        state_ = ConnectionState::Closing;
    else
        state_ = ConnectionState::Reading;
}