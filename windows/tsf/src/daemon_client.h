// Line-delimited JSON client for the `chime-headless` engine daemon.
//
// Wire format (see `apps/headless/src/proto.rs`):
//   request  : {"op":"type","input":"jintian","commit":false,"wait_ms":30}
//   response : {"ok":true,"preedit":"jin'tian","committed":"","total":149,
//               "candidates":[{"text":"今天","score":-8.87,"kind":"Exact","tone":1}],
//               "pending":false,"elapsed_ms":12.3}
//
// The daemon is discovered through `%LOCALAPPDATA%\Chime\daemon.json`, which the daemon writes with
// `{"kind":"tcp","value":"127.0.0.1:51234","pid":1234}` on Windows (Unix sockets are used on
// macOS/Linux; a Windows shell can only talk to the `tcp` form).
#pragma once

#include <string>
#include <vector>

struct ChimeCandidate {
    std::string text;
    float score = 0.0f;
    std::string kind;
};

struct ChimeResponse {
    bool ok = false;
    std::string error;
    std::string preedit;
    std::string committed;
    int total = 0;
    bool pending = false;
    double elapsed_ms = 0.0;
    std::vector<ChimeCandidate> candidates;
};

class ChimeDaemonClient {
public:
    ChimeDaemonClient() = default;
    ~ChimeDaemonClient();

    ChimeDaemonClient(const ChimeDaemonClient&) = delete;
    ChimeDaemonClient& operator=(const ChimeDaemonClient&) = delete;

    // Resolves the daemon endpoint (re-reading `daemon.json` when the cached connection is dead).
    bool EnsureConnected();

    // Sends one request line and reads one response line. Reconnects once on a broken pipe.
    bool Call(const std::string& request_line, ChimeResponse* out);

    // Convenience wrapper for the keystroke path.
    bool Type(const std::string& input, bool commit, unsigned wait_ms, ChimeResponse* out);

    // Drops the composition on the engine side.
    bool Reset();

    // Last transport error, for the TSF debug log.
    const std::string& last_error() const { return last_error_; }

private:
    bool ConnectLocked();
    void CloseLocked();
    bool ExchangeLocked(const std::string& request_line, ChimeResponse* out);
    static bool ParseEndpoint(std::string* host, std::string* port);

    // Not a real lock: the TSF service serializes calls on the thread manager's main thread, and a
    // second composition session would still be isolated by the daemon. Kept implicit on purpose.
    std::string host_;
    std::string port_;
    unsigned long long socket_ = ~0ull;
    std::string buffer_;
    std::string last_error_;
};
