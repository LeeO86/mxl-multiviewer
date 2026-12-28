#include <doctest/doctest.h>

#include "ops/httpserver.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <chrono>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

using namespace mv;

namespace
{
std::uint64_t lengthField(std::string const& frame, int bytes, int offset)
{
    std::uint64_t value = 0;
    for (int i = 0; i < bytes; ++i)
    {
        value = (value << 8) | static_cast<unsigned char>(frame[static_cast<std::size_t>(offset + i)]);
    }
    return value;
}

int connectTo(int port)
{
    int const fd = ::socket(AF_INET, SOCK_STREAM, 0);
    timeval const limit{2, 0};
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof(limit));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<std::uint16_t>(port));
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    REQUIRE(::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0);
    return fd;
}

void sendText(int fd, std::string const& text)
{
    CHECK(::send(fd, text.data(), text.size(), MSG_NOSIGNAL) == static_cast<ssize_t>(text.size()));
}

// What arrives next, "" after 2 s or when the server closed the connection.
std::string receive(int fd)
{
    char buf[4096];
    auto const n = ::recv(fd, buf, sizeof(buf), 0);
    return n > 0 ? std::string(buf, static_cast<std::size_t>(n)) : std::string{};
}
} // namespace

TEST_CASE("websocketFrame: 7-bit, 16-bit and 64-bit lengths")
{
    // A text frame, final fragment, not masked.
    auto const small = websocketFrame(std::string(125, 'a'));
    CHECK(static_cast<unsigned char>(small[0]) == 0x81);
    CHECK(static_cast<unsigned char>(small[1]) == 125);
    CHECK(small.size() == 2 + 125);

    auto const medium = websocketFrame(std::string(65535, 'b'));
    CHECK(static_cast<unsigned char>(medium[1]) == 126);
    CHECK(lengthField(medium, 2, 2) == 65535);
    CHECK(medium.size() == 4 + 65535);

    // Before 1.4.7 a status above 64 KiB (many inputs and alarms) got a broken 16-bit length.
    auto const large = websocketFrame(std::string(70000, 'c'));
    CHECK(static_cast<unsigned char>(large[1]) == 127);
    CHECK(lengthField(large, 8, 2) == 70000);
    CHECK(large.size() == 10 + 70000);
    CHECK(large.substr(10, 3) == "ccc");
}

TEST_CASE("many idle connections keep neither the probes out nor cut a client in use")
{
    HttpServer server;
    server.start(0, [](HttpRequest const& request) {
        HttpResponse response;
        response.websocket = request.path == "/ws";
        response.body = request.body;
        return response;
    });
    int const socket = connectTo(server.port());
    sendText(socket, "GET /ws HTTP/1.1\r\nHost: x\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n");
    CHECK(receive(socket).rfind("HTTP/1.1 101", 0) == 0);
    int const upload = connectTo(server.port());
    sendText(upload, "POST /up HTTP/1.1\r\nHost: x\r\nContent-Length: 10\r\n\r\nfirst");
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    std::vector<int> idle;
    for (int i = 0; i < 600; ++i)
    {
        idle.push_back(connectTo(server.port()));
    }
    int const probe = connectTo(server.port());
    sendText(probe, "GET /livez HTTP/1.1\r\nHost: x\r\n\r\n");
    CHECK(receive(probe).rfind("HTTP/1.1 200", 0) == 0);
    server.broadcast("still here");
    CHECK(receive(socket).find("still here") != std::string::npos);
    sendText(upload, "later");
    CHECK(receive(upload).find("firstlater") != std::string::npos);
    // The oldest idle one is gone.
    char byte = 0;
    CHECK(::recv(idle.front(), &byte, 1, MSG_DONTWAIT) == 0);
    for (int const fd : idle)
    {
        ::close(fd);
    }
    ::close(probe);
    ::close(upload);
    ::close(socket);
    server.stop();
}
