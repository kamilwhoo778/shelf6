// A blocking HTTP/1.1 client for the service on this console: loopback only, plain POSIX sockets.
// Only the worker thread calls it; the screens never touch a socket.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace dm {

inline constexpr int kConnectTimeoutMs = 500;
inline constexpr int kDefaultTotalMs = 3000;  // connect, send and the whole answer
inline constexpr int kLongTotalMs = 20000;    // for searches and lists that ask a provider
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

// The title is closing: every request in flight (and every one that starts) ends within a few tens of milliseconds with the
// error "The app is closing", instead of waiting out its timeout (20 s for a provider, 5 minutes for a service update).
// Process wide; Worker::start() clears it, Worker::stop() sets it.
void abort_requests(bool on);
bool requests_aborted();

// Sends the request's bytes the way a socket does it: used by the ELF loader's client too.
// Waits for the socket to become writable; false on timeout or a closed connection. deadline_ms: steady-clock milliseconds.
int64_t steady_ms();
bool send_all(int fd, const char *data, size_t size, int64_t deadline_ms);

// A non-blocking connect to 127.0.0.1:port within timeout_ms. Returns the socket, or -1 with a plain-language error.
int connect_loopback(int port, int timeout_ms, std::string &error);
void close_socket(int fd);

// Parses a response's header block and body (the parts after reading); exposed for tests.
// "chunked" and "content-length" framing; returns false and an error for a malformed answer.
bool decode_chunked(const std::string &raw, std::string &out, bool &complete, size_t max_body, std::string &error);

} // namespace dm
