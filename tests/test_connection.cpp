#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <string>
#include <string_view>
#include <sys/socket.h>
#include <utility>

#include "../src/server/connection.hpp"
#include "../src/net/socket.hpp"
#include "../src/net/socket.h"
#include "../src/routing/router.hpp"
#include "http/request.hpp"
#include "http/response.hpp"

namespace {
    Router make_router(){
        Router router;

        router.get("/", [](const HttpRequest &){
            return make_response(200, "Hello, world!");
        });

        router.get("/status", [](const HttpRequest &){
            return make_response(200, R"({"status":"ok"})", "application/json");
        });

        return router;
    }

    std::string read_available(int fd){
        std::string out;
        char buf[4096];

        while(true){
            const ssize_t n = recv(fd, buf, sizeof(buf), MSG_DONTWAIT);

            if(n > 0){
                out.append(buf, static_cast<size_t>(n));
                continue;
            }

            break;
        }

        return out;
    }

    size_t count_occurrences(const std::string &text, std::string_view needle){
        size_t count = 0;
        size_t position = 0;

        while((position = text.find(needle, position)) != std::string::npos){
            count++;
            position += needle.size();
        }

        return count;
    }

    struct SocketPair {
        Socket server;
        Socket client;

        SocketPair(){
            int fds[2] = {-1, -1};

            REQUIRE(socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == 0);

            server.reset(fds[0]);
            client.reset(fds[1]);
        }
    };
}

TEST_CASE("connection pipelines keep-alive responses in order", "[connection]"){
    SocketPair pair;
    REQUIRE(tcp_set_nonblocking(pair.server.get()) == 0);

    Router router = make_router();
    Connection connection(std::move(pair.server));

    const std::string requests =
        "GET / HTTP/1.1\r\nHost: localhost\r\n\r\n"
        "GET /status HTTP/1.1\r\nHost: localhost\r\n"
        "Connection: close\r\n\r\n";

    REQUIRE(tcp_send_all(
        pair.client.get(),
        requests.data(),
        requests.size()
    ) == 0);

    connection.on_readable(router);
    CHECK(connection.state() == ConnectionState::Writing);

    connection.on_writable();
    CHECK(connection.state() == ConnectionState::Closing);

    const std::string raw = read_available(pair.client.get());

    CHECK(count_occurrences(raw, "HTTP/1.1 200 OK") == 2);
    CHECK(raw.find("Hello, world!") != std::string::npos);
    CHECK(raw.find("\"status\":\"ok\"") != std::string::npos);

    const std::size_t keep_alive = raw.find("Connection: keep-alive\r\n");
    const std::size_t close = raw.find("Connection: close\r\n");

    REQUIRE(keep_alive != std::string::npos);
    REQUIRE(close != std::string::npos);
    CHECK(keep_alive < close);
}

TEST_CASE("connection returns to reading after keep alive", "[connection]"){
    SocketPair pair;
    REQUIRE(tcp_set_nonblocking(pair.server.get()) == 0);

    Router router = make_router();
    Connection connection(std::move(pair.server));

    const std::string first = "GET / HTTP/1.1\r\nHost: localhost\r\n\r\n";

    REQUIRE(tcp_send_all(
        pair.client.get(),
        first.data(),
        first.size()
    ) == 0);

    connection.on_readable(router);
    CHECK(connection.state() == ConnectionState::Writing);

    connection.on_writable();
    CHECK(connection.state() == ConnectionState::Reading);

    const std::string first_response = read_available(pair.client.get());

    CHECK(first_response.find("Connection: keep-alive\r\n") != std::string::npos);

    const std::string second =
        "GET /status HTTP/1.1\r\nHost: localhost\r\n"
        "Connection: close\r\n\r\n";

    REQUIRE(tcp_send_all(
        pair.client.get(),
        second.data(),
        second.size()
    ) == 0);

    connection.on_readable(router);
    CHECK(connection.state() == ConnectionState::Writing);

    connection.on_writable();
    CHECK(connection.state() == ConnectionState::Closing);

    const std::string second_response = read_available(pair.client.get());

    CHECK(second_response.find("Connection: close\r\n") != std::string::npos);
    CHECK(second_response.find("\"status\":\"ok\"") != std::string::npos);
}
