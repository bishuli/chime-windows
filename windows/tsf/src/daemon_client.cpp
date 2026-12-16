// `SHGetKnownFolderPath` is Vista+: mingw-w64 gates it on _WIN32_WINNT, and the default target is
// still XP. Must be defined before any Windows header is pulled in.
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif

#include "daemon_client.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <shlobj.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "chime_ids.h"

#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")

namespace {

constexpr unsigned long long kInvalidSocket = ~0ull;

bool InitWinsockOnce() {
    static bool initialized = false;
    static bool ok = false;
    if (initialized) {
        return ok;
    }
    WSADATA data{};
    ok = WSAStartup(MAKEWORD(2, 2), &data) == 0;
    initialized = true;
    return ok;
}

// Reads %LOCALAPPDATA%\Chime\daemon.json.
bool ReadEndpointFile(std::string* content) {
    wchar_t* local_app_data = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local_app_data))) {
        return false;
    }
    std::wstring path(local_app_data);
    CoTaskMemFree(local_app_data);
    path += L"\\";
    path += CHIME_DATA_DIR;
    path += L"\\";
    path += CHIME_ENDPOINT_FILE;

    FILE* file = nullptr;
    if (_wfopen_s(&file, path.c_str(), L"rb") != 0 || file == nullptr) {
        return false;
    }
    char chunk[512];
    size_t read = 0;
    content->clear();
    while ((read = fread(chunk, 1, sizeof(chunk), file)) > 0) {
        content->append(chunk, read);
    }
    fclose(file);
    return true;
}

// Minimal JSON string lookup: returns the value of `"key": "value"` (string values only).
bool JsonString(const std::string& json, const std::string& key, std::string* out) {
    const std::string needle = "\"" + key + "\"";
    size_t pos = json.find(needle);
    if (pos == std::string::npos) {
        return false;
    }
    pos = json.find(':', pos + needle.size());
    if (pos == std::string::npos) {
        return false;
    }
    pos = json.find('"', pos);
    if (pos == std::string::npos) {
        return false;
    }
    const size_t end = json.find('"', pos + 1);
    if (end == std::string::npos) {
        return false;
    }
    *out = json.substr(pos + 1, end - pos - 1);
    return true;
}

std::string JsonEscape(const std::string& in) {
    std::string out;
    out.reserve(in.size() + 8);
    for (char c : in) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (static_cast<unsigned char>(c) < 0x20) {
                char buf[8];
                snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned char>(c));
                out += buf;
            } else {
                out += c;
            }
        }
    }
    return out;
}

// Extracts the `candidates` array of a response line. Every entry is a flat object, so scanning for
// `"text":"…"` and then the neighbouring `"score":` / `"kind":"…"` is enough and keeps this client
// dependency-free (no JSON library inside explorer.exe).
void ParseCandidates(const std::string& json, ChimeResponse* out) {
    const size_t array = json.find("\"candidates\"");
    if (array == std::string::npos) {
        return;
    }
    const size_t array_end = json.find(']', array);
    if (array_end == std::string::npos) {
        return;
    }
    size_t pos = json.find("\"text\"", array);
    while (pos != std::string::npos && pos < array_end) {
        std::string text;
        if (!JsonString(json.substr(pos), "text", &text)) {
            return;
        }
        // The object ends at the next `}`; stay inside it so a missing field cannot borrow the
        // value of the following candidate.
        const size_t object_end = json.find('}', pos);
        const size_t limit = object_end == std::string::npos ? array_end : object_end;
        const std::string object = json.substr(pos, limit - pos);

        ChimeCandidate candidate;
        candidate.text = text;
        const size_t score_pos = object.find("\"score\"");
        if (score_pos != std::string::npos) {
            const size_t colon = object.find(':', score_pos);
            if (colon != std::string::npos) {
                candidate.score = static_cast<float>(atof(object.c_str() + colon + 1));
            }
        }
        const size_t kind_pos = object.find("\"kind\"");
        if (kind_pos != std::string::npos) {
            const size_t quote = object.find('"', object.find(':', kind_pos));
            const size_t quote_end =
                quote == std::string::npos ? quote : object.find('"', quote + 1);
            if (quote != std::string::npos && quote_end != std::string::npos) {
                candidate.kind = object.substr(quote + 1, quote_end - quote - 1);
            }
        }
        out->candidates.push_back(candidate);
        if (out->candidates.size() >= CHIME_MAX_CANDIDATES) {
            return;
        }
        pos = json.find("\"text\"", limit);
    }
}

}  // namespace

ChimeDaemonClient::~ChimeDaemonClient() {
    CloseLocked();
}

void ChimeDaemonClient::CloseLocked() {
    if (socket_ != kInvalidSocket) {
        closesocket(static_cast<SOCKET>(socket_));
        socket_ = kInvalidSocket;
    }
    buffer_.clear();
}

bool ChimeDaemonClient::ParseEndpoint(std::string* host, std::string* port) {
    std::string json;
    if (!ReadEndpointFile(&json)) {
        return false;
    }
    std::string kind;
    std::string value;
    if (!JsonString(json, "kind", &kind) || !JsonString(json, "value", &value)) {
        return false;
    }
    if (kind != "tcp") {
        return false;  // Windows shells cannot reach a Unix socket endpoint.
    }
    const size_t colon = value.rfind(':');
    if (colon == std::string::npos) {
        return false;
    }
    *host = value.substr(0, colon);
    *port = value.substr(colon + 1);
    return !host->empty() && !port->empty();
}

bool ChimeDaemonClient::ConnectLocked() {
    CloseLocked();
    if (!InitWinsockOnce()) {
        last_error_ = "WSAStartup failed";
        return false;
    }
    if (!ParseEndpoint(&host_, &port_)) {
        last_error_ = "%LOCALAPPDATA%\\Chime\\daemon.json missing or not a tcp endpoint";
        return false;
    }
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    addrinfo* result = nullptr;
    if (getaddrinfo(host_.c_str(), port_.c_str(), &hints, &result) != 0 || result == nullptr) {
        last_error_ = "getaddrinfo failed for " + host_ + ":" + port_;
        return false;
    }
    SOCKET sock = socket(result->ai_family, result->ai_socktype, result->ai_protocol);
    if (sock == INVALID_SOCKET) {
        freeaddrinfo(result);
        last_error_ = "socket() failed";
        return false;
    }
    // Keep the interactive path short: a dead daemon must not stall the keyboard.
    DWORD timeout_ms = 250;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout_ms),
               sizeof(timeout_ms));
    setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeout_ms),
               sizeof(timeout_ms));
    if (connect(sock, result->ai_addr, static_cast<int>(result->ai_addrlen)) != 0) {
        freeaddrinfo(result);
        closesocket(sock);
        last_error_ = "connect failed (is `chime-headless --serve --ipc tcp` running?)";
        return false;
    }
    freeaddrinfo(result);
    socket_ = static_cast<unsigned long long>(sock);
    return true;
}

bool ChimeDaemonClient::EnsureConnected() {
    if (socket_ != kInvalidSocket) {
        return true;
    }
    return ConnectLocked();
}

bool ChimeDaemonClient::ExchangeLocked(const std::string& request_line, ChimeResponse* out) {
    const std::string line = request_line + "\n";
    int sent = 0;
    while (sent < static_cast<int>(line.size())) {
        const int n = send(static_cast<SOCKET>(socket_), line.c_str() + sent,
                           static_cast<int>(line.size()) - sent, 0);
        if (n <= 0) {
            last_error_ = "send failed";
            return false;
        }
        sent += n;
    }
    while (buffer_.find('\n') == std::string::npos) {
        char chunk[1024];
        const int n = recv(static_cast<SOCKET>(socket_), chunk, sizeof(chunk), 0);
        if (n <= 0) {
            last_error_ = "recv failed or timed out";
            return false;
        }
        buffer_.append(chunk, static_cast<size_t>(n));
        if (buffer_.size() > (1u << 20)) {
            last_error_ = "response too large";
            return false;
        }
    }
    const size_t end = buffer_.find('\n');
    const std::string json = buffer_.substr(0, end);
    buffer_.erase(0, end + 1);

    out->ok = json.find("\"ok\":true") != std::string::npos;
    JsonString(json, "error", &out->error);
    JsonString(json, "preedit", &out->preedit);
    JsonString(json, "committed", &out->committed);
    out->pending = json.find("\"pending\":true") != std::string::npos;
    const size_t total = json.find("\"total\":");
    if (total != std::string::npos) {
        out->total = atoi(json.c_str() + total + 8);
    }
    const size_t elapsed = json.find("\"elapsed_ms\":");
    if (elapsed != std::string::npos) {
        out->elapsed_ms = atof(json.c_str() + elapsed + 13);
    }
    out->candidates.clear();
    ParseCandidates(json, out);
    return true;
}

bool ChimeDaemonClient::Call(const std::string& request_line, ChimeResponse* out) {
    for (int attempt = 0; attempt < 2; ++attempt) {
        if (!EnsureConnected()) {
            continue;
        }
        if (ExchangeLocked(request_line, out)) {
            return true;
        }
        // One reconnect: the daemon restarts (crash, upgrade) close idle sockets.
        CloseLocked();
    }
    return false;
}

bool ChimeDaemonClient::Type(const std::string& input, bool commit, unsigned wait_ms,
                             ChimeResponse* out) {
    std::string line = "{\"op\":\"type\",\"input\":\"" + JsonEscape(input) + "\",\"commit\":";
    line += commit ? "true" : "false";
    line += ",\"wait_ms\":" + std::to_string(wait_ms) + "}";
    return Call(line, out);
}

bool ChimeDaemonClient::Reset() {
    ChimeResponse response;
    return Call("{\"op\":\"reset\"}", &response);
}
