// http_server.cpp - Socket-level HTTP server implementation.
#include "http_server.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iostream>
#include <sstream>

#ifdef _WIN32
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #include <winsock2.h>
  #include <ws2tcpip.h>
  using native_socket = SOCKET;
  static const native_socket kInvalidSocket = INVALID_SOCKET;
#else
  #include <arpa/inet.h>
  #include <netinet/in.h>
  #include <signal.h>
  #include <sys/socket.h>
  #include <sys/time.h>
  #include <unistd.h>
  using native_socket = int;
  static const native_socket kInvalidSocket = -1;
#endif

namespace {

const std::size_t kMaxHeaderBytes = 64 * 1024;

std::string toLower(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

std::string trim(const std::string& s) {
    std::size_t b = s.find_first_not_of(" \t");
    if (b == std::string::npos) return "";
    std::size_t e = s.find_last_not_of(" \t\r");
    return s.substr(b, e - b + 1);
}

std::string timestamp() {
    std::time_t now = std::time(nullptr);
    char buf[32];
    std::strftime(buf, sizeof buf, "%Y-%m-%d %H:%M:%S", std::localtime(&now));
    return buf;
}

}  // namespace

// ------------------------------------------------------------ responses

HttpResponse HttpResponse::json(std::string body, int status) {
    HttpResponse r;
    r.status = status;
    r.body = std::move(body);
    return r;
}

HttpResponse HttpResponse::text(std::string body, const std::string& type, int status) {
    HttpResponse r;
    r.status = status;
    r.contentType = type;
    r.body = std::move(body);
    return r;
}

HttpResponse HttpResponse::error(int status, const std::string& message) {
    std::string escaped;
    for (char c : message) {
        if (c == '"' || c == '\\') escaped += '\\';
        escaped += c;
    }
    return json("{\"error\":\"" + escaped + "\"}", status);
}

// --------------------------------------------------------------- server

HttpServer::HttpServer(int port, std::size_t threads) : port_(port), threadCount_(threads) {}

HttpServer::~HttpServer() {
    for (auto& t : workers_) {
        if (t.joinable()) t.detach();
    }
}

void HttpServer::get(const std::string& path, HttpHandler handler) {
    routes_[path] = std::move(handler);
}

void HttpServer::log(const std::string& line) {
    std::lock_guard<std::mutex> lock(logMutex_);
    std::cout << "[" << timestamp() << "] " << line << std::endl;
}

void HttpServer::closeSocket(SocketHandle s) {
#ifdef _WIN32
    shutdown(static_cast<native_socket>(s), SD_SEND);
    closesocket(static_cast<native_socket>(s));
#else
    shutdown(static_cast<native_socket>(s), SHUT_WR);
    close(static_cast<native_socket>(s));
#endif
}

void HttpServer::sendAll(SocketHandle client, const std::string& data) {
    std::size_t sent = 0;
    while (sent < data.size()) {
        std::size_t chunk = std::min<std::size_t>(data.size() - sent, 1 << 20);
#ifdef _WIN32
        int n = send(static_cast<native_socket>(client), data.data() + sent, static_cast<int>(chunk), 0);
#else
        ssize_t n = send(static_cast<native_socket>(client), data.data() + sent, chunk, MSG_NOSIGNAL);
#endif
        if (n <= 0) return;  // client went away
        sent += static_cast<std::size_t>(n);
    }
}

int HttpServer::run() {
#ifdef _WIN32
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        std::cerr << "WSAStartup failed" << std::endl;
        return 1;
    }
#else
    signal(SIGPIPE, SIG_IGN);
#endif

    native_socket listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listener == kInvalidSocket) {
        std::cerr << "socket() failed" << std::endl;
        return 1;
    }
#ifndef _WIN32
    int yes = 1;
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
#endif

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(static_cast<unsigned short>(port_));
    if (bind(listener, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0) {
        std::cerr << "bind() failed on port " << port_ << " (is it already in use?)" << std::endl;
        return 1;
    }
    if (listen(listener, SOMAXCONN) != 0) {
        std::cerr << "listen() failed" << std::endl;
        return 1;
    }

    for (std::size_t i = 0; i < threadCount_; ++i) {
        workers_.emplace_back(&HttpServer::workerLoop, this);
    }
    log("Listening on http://0.0.0.0:" + std::to_string(port_) + " with " +
        std::to_string(threadCount_) + " worker threads");

    while (true) {
        sockaddr_in peer{};
#ifdef _WIN32
        int peerLen = sizeof peer;
#else
        socklen_t peerLen = sizeof peer;
#endif
        native_socket client = accept(listener, reinterpret_cast<sockaddr*>(&peer), &peerLen);
        if (client == kInvalidSocket) continue;

        char ip[INET_ADDRSTRLEN] = "?";
        inet_ntop(AF_INET, &peer.sin_addr, ip, sizeof ip);
        {
            std::lock_guard<std::mutex> lock(queueMutex_);
            pending_.emplace(static_cast<SocketHandle>(client), ip);
        }
        queueReady_.notify_one();
    }
}

void HttpServer::workerLoop() {
    while (true) {
        std::pair<SocketHandle, std::string> job;
        {
            std::unique_lock<std::mutex> lock(queueMutex_);
            queueReady_.wait(lock, [this] { return !pending_.empty(); });
            job = pending_.front();
            pending_.pop();
        }
        handleConnection(job.first, job.second);
    }
}

void HttpServer::handleConnection(SocketHandle client, const std::string& address) {
    auto started = std::chrono::steady_clock::now();
    native_socket s = static_cast<native_socket>(client);

#ifdef _WIN32
    DWORD timeoutMs = 15000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeoutMs), sizeof timeoutMs);
#else
    timeval tv{15, 0};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
#endif

    // Read until the end of the request headers.
    std::string raw;
    char buffer[8192];
    while (raw.find("\r\n\r\n") == std::string::npos && raw.size() < kMaxHeaderBytes) {
        int n = static_cast<int>(recv(s, buffer, static_cast<int>(sizeof buffer), 0));
        if (n <= 0) break;
        raw.append(buffer, static_cast<std::size_t>(n));
    }
    if (raw.empty()) {
        closeSocket(client);
        return;
    }

    HttpRequest request;
    request.clientAddress = address;
    HttpResponse response;
    if (!parseRequest(raw, request)) {
        response = HttpResponse::error(400, "Bad request");
    } else if (request.method != "GET" && request.method != "HEAD") {
        response = HttpResponse::error(405, "Only GET and HEAD are supported");
    } else {
        try {
            response = dispatch(request);
        } catch (const std::exception& e) {
            response = HttpResponse::error(500, std::string("Internal error: ") + e.what());
        }
    }

    std::ostringstream head;
    head << "HTTP/1.1 " << response.status << ' ' << statusText(response.status) << "\r\n"
         << "Content-Type: " << response.contentType << "\r\n"
         << "Content-Length: " << response.body.size() << "\r\n"
         << "Connection: close\r\n"
         << "Server: OpenFlights-CPP/1.0\r\n";
    bool hasCache = false;
    for (const auto& h : response.headers) {
        head << h.first << ": " << h.second << "\r\n";
        if (toLower(h.first) == "cache-control") hasCache = true;
    }
    if (!hasCache) head << "Cache-Control: no-cache\r\n";
    head << "\r\n";

    sendAll(client, head.str());
    if (request.method != "HEAD") sendAll(client, response.body);
    closeSocket(client);

    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    std::ostringstream line;
    line << address << ' ' << request.method << ' ' << request.path
         << (request.query.empty() ? "" : "?" + request.query) << " -> " << response.status << " ("
         << response.body.size() << " bytes, " << static_cast<int>(ms) << " ms)";
    log(line.str());
}

bool HttpServer::parseRequest(const std::string& raw, HttpRequest& request) {
    std::istringstream in(raw);
    std::string requestLine;
    if (!std::getline(in, requestLine)) return false;
    std::istringstream rl(trim(requestLine));
    std::string target, version;
    if (!(rl >> request.method >> target >> version)) return false;
    if (target.empty() || target[0] != '/') return false;

    std::size_t q = target.find('?');
    request.path = urlDecode(target.substr(0, q));
    if (q != std::string::npos) {
        request.query = target.substr(q + 1);
        std::istringstream qs(request.query);
        std::string pair;
        while (std::getline(qs, pair, '&')) {
            if (pair.empty()) continue;
            std::size_t eq = pair.find('=');
            std::string k = urlDecode(pair.substr(0, eq));
            std::string v = eq == std::string::npos ? "" : urlDecode(pair.substr(eq + 1));
            request.params[k] = v;
        }
    }

    std::string line;
    while (std::getline(in, line)) {
        line = trim(line);
        if (line.empty()) break;
        std::size_t colon = line.find(':');
        if (colon == std::string::npos) continue;
        request.headers[toLower(trim(line.substr(0, colon)))] = trim(line.substr(colon + 1));
    }
    return true;
}

HttpResponse HttpServer::dispatch(const HttpRequest& request) const {
    auto it = routes_.find(request.path);
    if (it != routes_.end()) {
        HttpResponse r = it->second(request);
        r.headers.emplace_back("Access-Control-Allow-Origin", "*");
        return r;
    }
    if (request.path.rfind("/api/", 0) == 0) return HttpResponse::error(404, "Unknown API endpoint");
    return serveStatic(request.path);
}

HttpResponse HttpServer::serveStatic(const std::string& requestPath) const {
    std::string path = requestPath;
    if (path == "/" || path.empty()) path = "/index.html";
    // Refuse anything that tries to climb out of the public directory.
    if (path.find("..") != std::string::npos || path.find('\\') != std::string::npos) {
        return HttpResponse::error(403, "Forbidden");
    }
    std::ifstream file(staticDir_ + path, std::ios::binary);
    if (!file) {
        // Unknown paths fall back to the single-page app so deep links work.
        std::ifstream index(staticDir_ + "/index.html", std::ios::binary);
        if (!index || path.find('.') != std::string::npos) {
            return HttpResponse::text("404 Not Found", "text/plain; charset=utf-8", 404);
        }
        std::ostringstream ss;
        ss << index.rdbuf();
        return HttpResponse::text(ss.str(), "text/html; charset=utf-8");
    }
    std::ostringstream ss;
    ss << file.rdbuf();
    return HttpResponse::text(ss.str(), mimeType(path));
}

std::string HttpServer::urlDecode(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '+') {
            out += ' ';
        } else if (s[i] == '%' && i + 2 < s.size() && std::isxdigit(static_cast<unsigned char>(s[i + 1])) &&
                   std::isxdigit(static_cast<unsigned char>(s[i + 2]))) {
            out += static_cast<char>(std::stoi(s.substr(i + 1, 2), nullptr, 16));
            i += 2;
        } else {
            out += s[i];
        }
    }
    return out;
}

std::string HttpServer::statusText(int status) {
    switch (status) {
        case 200: return "OK";
        case 400: return "Bad Request";
        case 403: return "Forbidden";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 500: return "Internal Server Error";
        default:  return "Unknown";
    }
}

std::string HttpServer::mimeType(const std::string& path) {
    std::size_t dot = path.rfind('.');
    std::string ext = dot == std::string::npos ? "" : toLower(path.substr(dot + 1));
    if (ext == "html") return "text/html; charset=utf-8";
    if (ext == "css") return "text/css; charset=utf-8";
    if (ext == "js") return "application/javascript; charset=utf-8";
    if (ext == "json") return "application/json; charset=utf-8";
    if (ext == "svg") return "image/svg+xml";
    if (ext == "png") return "image/png";
    if (ext == "jpg" || ext == "jpeg") return "image/jpeg";
    if (ext == "ico") return "image/x-icon";
    if (ext == "webp") return "image/webp";
    if (ext == "txt" || ext == "cpp" || ext == "hpp" || ext == "h") return "text/plain; charset=utf-8";
    return "application/octet-stream";
}
