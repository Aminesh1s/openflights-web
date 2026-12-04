// http_server.hpp - A small multi-threaded HTTP/1.1 server written directly
// on top of sockets (Winsock on Windows, BSD sockets on Linux/macOS).
//
// It serves GET/HEAD requests: registered API handlers first, then static
// files from a public directory. Each connection is handled by a worker from
// a fixed thread pool, so many browsers can use the site at the same time.
#pragma once

#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <queue>
#include <string>
#include <thread>
#include <utility>
#include <vector>

struct HttpRequest {
    std::string method;
    std::string path;                               // decoded path, no query
    std::string query;                              // raw query string
    std::map<std::string, std::string> params;      // decoded query parameters
    std::map<std::string, std::string> headers;     // lower-case names
    std::string clientAddress;

    std::string param(const std::string& name, const std::string& fallback = "") const {
        auto it = params.find(name);
        return it == params.end() ? fallback : it->second;
    }
};

struct HttpResponse {
    int status = 200;
    std::string contentType = "application/json; charset=utf-8";
    std::string body;
    std::vector<std::pair<std::string, std::string>> headers;

    static HttpResponse json(std::string body, int status = 200);
    static HttpResponse text(std::string body, const std::string& type = "text/plain; charset=utf-8",
                             int status = 200);
    static HttpResponse error(int status, const std::string& message);
};

using HttpHandler = std::function<HttpResponse(const HttpRequest&)>;

class HttpServer {
public:
    HttpServer(int port, std::size_t threads);
    ~HttpServer();

    void get(const std::string& path, HttpHandler handler);
    void setStaticDirectory(const std::string& dir) { staticDir_ = dir; }

    // Binds, listens and serves forever. Returns non-zero on startup failure.
    int run();

    static std::string urlDecode(const std::string& s);
    static std::string statusText(int status);
    static std::string mimeType(const std::string& path);

private:
    using SocketHandle = std::uintptr_t;

    void workerLoop();
    void handleConnection(SocketHandle client, const std::string& address);
    HttpResponse dispatch(const HttpRequest& request) const;
    HttpResponse serveStatic(const std::string& path) const;
    static bool parseRequest(const std::string& raw, HttpRequest& request);
    static void sendAll(SocketHandle client, const std::string& data);
    static void closeSocket(SocketHandle s);
    void log(const std::string& line);

    int port_;
    std::size_t threadCount_;
    std::string staticDir_ = "public";
    std::map<std::string, HttpHandler> routes_;

    std::vector<std::thread> workers_;
    std::queue<std::pair<SocketHandle, std::string>> pending_;
    std::mutex queueMutex_;
    std::condition_variable queueReady_;
    std::mutex logMutex_;
};
