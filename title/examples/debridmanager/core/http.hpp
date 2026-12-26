// A blocking HTTP/1.1 client for the service on this console: loopback only, plain POSIX sockets.
// Only the worker thread calls it; the screens never touch a socket.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace dm {

inline constexpr int kConnectTimeoutMs = 500;
inline constexpr int kDefaultTotalMs = 3000;  // connect, send and the whole answer
inline constexpr int kLongTotalMs = 20000;    // for searches and lists that ask a provider
inline constexpr int kSearchAddTotalMs = 75000;  // adding a result: the service takes it, says what is in it, and each file is queued
inline constexpr int kSearchTotalMs = 45000;  // live search asks two indexes and may probe cache verdicts afterwards
inline constexpr int kPreviewTotalMs = 120000; // for the answer to "what would deleting these files take": it walks the whole folder, and a large game on a USB drive takes a while
inline constexpr size_t kMaxBodyBytes = 16u << 20;

struct HttpResponse {
	int status = 0;        // the HTTP status, 0 when there was no usable answer
	std::string body;
	std::string error;     // plain language; empty when an answer came in (whatever its status)
	bool connected = false; // the connection was made (an answer may still have failed)
	bool too_large = false; // the answer is bigger than the options allow (it was not read)
	bool ok() const { return error.empty() && status >= 200 && status < 300; }
};

using FormFields = std::vector<std::pair<std::string, std::string>>;

// application/x-www-form-urlencoded, as the web page's URLSearchParams wrote it
std::string url_encode(const std::string &text);
// encodeURIComponent for a query value or a path part (a space is %20)
std::string encode_component(const std::string &text);
std::string encode_form(const FormFields &fields);

struct HttpOptions {
	int connect_timeout_ms = kConnectTimeoutMs;
	int total_timeout_ms = kDefaultTotalMs;
	size_t max_body = kMaxBodyBytes;
};

// One request to 127.0.0.1:port. Both headers the service looks for go out on every request:
// X-Debrid-Manager (it refuses a POST without it) and X-Debrid-Manager-Title (it marks the title as open).
HttpResponse http_request(int port, const std::string &method, const std::string &path, const std::string &body,
                          const HttpOptions &options = HttpOptions());

HttpResponse get(int port, const std::string &path, int total_ms = kDefaultTotalMs);
HttpResponse post_form(int port, const std::string &path, const FormFields &form, int total_ms = kDefaultTotalMs);

// The title is closing: every request in flight (and every one that starts) ends within about a tenth of a second with the
// error "The app is closing", instead of waiting out its timeout (20 s for a provider, 5 minutes for a service update).
// Process wide; Worker::start() clears it, Worker::stop() sets it.
void abort_requests(bool on);
bool requests_aborted();

// ---------- sockets ----------
// Every socket is blocking, with a send and a receive timeout of a tenth of a second per call (the loops around the calls look at
// their deadline and at abort_requests() between calls). Nothing here polls or sets O_NONBLOCK: the titles that reach 127.0.0.1
// from inside the app sandbox on this console do it with plain blocking sockets.

// Sends the request's bytes. false on a closed connection, on the deadline (errno ETIMEDOUT) or when the title closes (ECANCELED);
// errno says why. deadline_ms: steady-clock milliseconds. port: only for the log line.
int64_t steady_ms();
bool send_all(int fd, const char *data, size_t size, int64_t deadline_ms, int port = 0);

// A blocking connect to 127.0.0.1:port; timeout_ms only bounds the repeats of an interrupted call (a loopback connect itself
// ends at once). Returns the socket, or -1 with a plain-language error that ends in the errno ("(error 61, Connection refused)").
int connect_loopback(int port, int timeout_ms, std::string &error);
void close_socket(int fd);

// ---------- diagnostics ----------
// One line to standard error, which reaches klog on the console as "[Debrid Manager] ...". Never give it a request body, a header,
// a token or anything from /api/accounts. Tests replace the sink (an empty one means standard error again; this also forgets what
// log_failure has said).
using LogSink = std::function<void(const std::string &line)>;
void set_log_sink(LogSink sink);
void log_line(const std::string &text);
// A connect, send or receive that failed: step, port and errno. The same step, port and errno is said once in 30 s, and not at all
// while the title closes. timed_out: the deadline ended it (errno is then the one of the last short wait).
void log_failure(const char *step, int port, int err, bool timed_out = false);

// Parses a response's header block and body (the parts after reading); exposed for tests.
// "chunked" and "content-length" framing; returns false and an error for a malformed answer.
bool decode_chunked(const std::string &raw, std::string &out, bool &complete, size_t max_body, std::string &error);

} // namespace dm
