#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace mv
{
struct HttpRequest
{
    std::string method;
    std::string path;
    std::string query;
    std::string body;
    std::map<std::string, std::string> headers;
};

struct HttpResponse
{
    int status = 200;
    std::string contentType = "text/plain";
    std::string body;
    bool websocket = false;
    // Extra response headers (CSP of the widget routes, CORS of /widgets).
    std::vector<std::pair<std::string, std::string>> headers{};
};

using HttpHandler = std::function<HttpResponse(HttpRequest const&)>;

// One WebSocket text frame (unmasked, server to client) holding `text`, any length.
std::string websocketFrame(std::string const& text);

class HttpServer
{
public:
    HttpServer();
    ~HttpServer();
    HttpServer(HttpServer const&) = delete;
    HttpServer& operator=(HttpServer const&) = delete;

    void start(int port, HttpHandler handler);
    void stop();
    [[nodiscard]] int port() const;
    // Queues `text` for every WebSocket client and returns at once; never waits for a client.
    void broadcast(std::string const& text);
    // WebSocket clients closed because they fell more than 1 MiB behind (since start).
    [[nodiscard]] std::uint64_t droppedClients() const;

private:
    struct Impl;
    Impl* impl_;
};
} // namespace mv
