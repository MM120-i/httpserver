#include "http/response.hpp"
#include "routing/router.hpp"
#include "server/server.hpp"

#include <csignal>

namespace {
    constexpr unsigned short k_port = 8000;

    HttpResponse home_handler(const HttpRequest &){
        return make_response(200, "Hello, world!");
    }

    HttpResponse status_handler(const HttpRequest &){
        return make_response(200, R"({"status":"ok"})", "application/json");
    }

    HttpResponse list_users_handler(const HttpRequest &){
        return make_response(200, R"([{"id":1,"name":"ada"}])", "application/json");
    }

    HttpResponse create_user_handler(const HttpRequest &req){
        return make_response(201, req.body, "application/json");
    }

    Router make_router(){
        Router router;

        router.get("/", home_handler);
        router.get("/status", status_handler);
        router.get("/users", list_users_handler);
        router.post("/users", create_user_handler);

        return router;
    }
}

int main(){
    std::signal(SIGPIPE, SIG_IGN);

    Server server(k_port, make_router());
    return server.run();
}
