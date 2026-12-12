#include "http.hpp"

#include "version.hpp"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <unistd.h>

namespace dm {

namespace {

// Set while the title closes: every wait below ends at once (see abort_requests)
std::atomic<bool> g_aborting{false};

// A write on a closed connection must give EPIPE, not the signal. This process must not call signal().
#ifdef MSG_NOSIGNAL
constexpr int kSendFlags = MSG_NOSIGNAL;
#else
constexpr int kSendFlags = 0;
#endif

constexpr size_t kMaxHeaderBytes = 64 * 1024;

std::string lower(std::string s) {
	for (char &c : s)
		if (c >= 'A' && c <= 'Z')
			c = static_cast<char>(c - 'A' + 'a');
	return s;
}

std::string trim(const std::string &s) {
	size_t a = 0, b = s.size();
	while (a < b && (s[a] == ' ' || s[a] == '\t'))
		a++;
	while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r'))
		b--;
	return s.substr(a, b - a);
}

int remaining_ms(int64_t deadline_ms) {
	int64_t left = deadline_ms - steady_ms();
	return left < 0 ? 0 : left > 1000000 ? 1000000 : static_cast<int>(left);
}

// Every socket here is blocking, as the other titles' sockets that reach 127.0.0.1 from inside the app sandbox are. A send or a
// receive waits at most this long for one call, then the loop around it looks at the deadline and at abort_requests(): so a
// request that is cut short (the title closing, a total timeout) ends within one slice, whatever its timeout was.
constexpr int kSliceMs = 100;

void set_slice(int fd) {
	struct timeval tv;
	tv.tv_sec = kSliceMs / 1000;
	tv.tv_usec = (kSliceMs % 1000) * 1000;
	setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
}

bool would_block(int err) { return err == EAGAIN || err == EWOULDBLOCK; }

// ---------- diagnostics ----------

constexpr int64_t kLogEveryMs = 30000;

std::mutex g_log_mutex;
LogSink g_log_sink; // empty: standard error
std::map<std::string, int64_t> g_last_logged;

std::string errno_text(int err) { return "error " + std::to_string(err) + ", " + std::strerror(err); }

} // namespace

void abort_requests(bool on) { g_aborting.store(on, std::memory_order_relaxed); }
bool requests_aborted() { return g_aborting.load(std::memory_order_relaxed); }

int64_t steady_ms() {
	using namespace std::chrono;
	return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

void set_log_sink(LogSink sink) {
	std::lock_guard<std::mutex> lock(g_log_mutex);
	g_log_sink = std::move(sink);
	g_last_logged.clear();
}

void log_line(const std::string &text) {
	const std::string line = "[Debrid Manager] " + text;
	LogSink sink;
	{
		std::lock_guard<std::mutex> lock(g_log_mutex);
		sink = g_log_sink;
	}
	if (sink)
		sink(line);
	else
		std::fprintf(stderr, "%s\n", line.c_str());
}

void log_failure(const char *step, int port, int err, bool timed_out) {
	if (requests_aborted())
		return; // the title is closing: every wait ends in an error then, and none of them is news
	const std::string key = std::string(step) + ":" + std::to_string(port) + ":" + std::to_string(err);
	const int64_t now = steady_ms();
	{
		std::lock_guard<std::mutex> lock(g_log_mutex);
		auto at = g_last_logged.find(key);
		if (at != g_last_logged.end() && now - at->second < kLogEveryMs)
			return;
		if (g_last_logged.size() > 256)
			g_last_logged.clear(); // a bound, not a policy: the ports and errors that occur are few
		g_last_logged[key] = now;
	}
	log_line(std::string(step) + " 127.0.0.1:" + std::to_string(port) + (timed_out ? " timed out: " : " failed: ") + errno_text(err));
}

void close_socket(int fd) {
	if (fd >= 0)
		close(fd);
}

int connect_loopback(int port, int timeout_ms, std::string &error) {
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	if (fd < 0) {
		const int err = errno;
		log_failure("socket", port, err);
		error = "The network is not available (" + errno_text(err) + ")";
		errno = err;
		return -1;
	}
#ifdef SO_NOSIGPIPE
	int one = 1;
	setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#endif
	int nodelay = 1;
	setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof nodelay);
	set_slice(fd);

	struct sockaddr_in addr;
	std::memset(&addr, 0, sizeof addr);
#if defined(__FreeBSD__) || defined(__APPLE__) || defined(__OpenBSD__) || defined(__NetBSD__)
	addr.sin_len = sizeof addr;
#endif
	addr.sin_family = AF_INET;
	addr.sin_port = htons(static_cast<uint16_t>(port));
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

	// A blocking connect: on this console's loopback it ends at once, accepted or refused. Only an interrupted call is
	// repeated (the connection goes on in the background: the second call says EISCONN when it is made, EALREADY while not).
	const int64_t deadline = steady_ms() + timeout_ms;
	int err = 0;
	while (true) {
		if (connect(fd, reinterpret_cast<struct sockaddr *>(&addr), sizeof addr) == 0) {
			err = 0;
			break;
		}
		err = errno;
		if (err == EISCONN) {
			err = 0;
			break;
		}
		if ((err == EINTR || err == EALREADY) && !requests_aborted() && remaining_ms(deadline) > 0) {
			if (err == EALREADY)
				usleep(2000);
			continue;
		}
		break;
	}
	if (err != 0) {
		close(fd);
		const bool timed_out = would_block(err) || err == ETIMEDOUT || err == EINPROGRESS || err == EINTR || err == EALREADY;
		log_failure("connect", port, err, timed_out);
		error = (timed_out ? "The service on port " + std::to_string(port) + " did not accept the connection"
		                   : "Could not connect to the service on port " + std::to_string(port)) +
		        " (" + errno_text(err) + ")";
		errno = err;
		return -1;
	}
	return fd;
}

bool send_all(int fd, const char *data, size_t size, int64_t deadline_ms, int port) {
	size_t sent = 0;
	while (sent < size) {
		if (requests_aborted()) {
			errno = ECANCELED;
			return false;
		}
		ssize_t n = send(fd, data + sent, size - sent, kSendFlags);
		if (n > 0) {
			sent += static_cast<size_t>(n);
			continue;
		}
		const int err = n < 0 ? errno : EPIPE;
		if (n < 0 && (err == EINTR || would_block(err))) {
			if (remaining_ms(deadline_ms) > 0)
				continue; // one slice passed: the deadline and the closing are looked at above
			log_failure("send", port, err, true);
			errno = ETIMEDOUT;
			return false;
		}
		log_failure("send", port, err);
		errno = err;
		return false;
	}
	return true;
}

std::string url_encode(const std::string &text) {
	static const char hex[] = "0123456789ABCDEF";
	std::string out;
	for (unsigned char c : text) {
		if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
		    c == '.' || c == '~') {
			out += static_cast<char>(c);
		} else if (c == ' ') {
			out += '+';
		} else {
			out += '%';
			out += hex[c >> 4];
			out += hex[c & 15];
		}
	}
	return out;
}

std::string encode_component(const std::string &text) {
	static const char hex[] = "0123456789ABCDEF";
	std::string out;
	for (unsigned char c : text) {
		if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
		    c == '.' || c == '~') {
			out += static_cast<char>(c);
		} else {
			out += '%';
			out += hex[c >> 4];
			out += hex[c & 15];
		}
	}
	return out;
}

std::string encode_form(const FormFields &fields) {
	std::string out;
	for (const auto &field : fields) {
		if (!out.empty())
			out += '&';
		out += url_encode(field.first) + "=" + url_encode(field.second);
	}
	return out;
}

// Decodes as much of a chunked body as `raw` holds. complete: the last chunk (and its trailer) was seen.
bool decode_chunked(const std::string &raw, std::string &out, bool &complete, size_t max_body, std::string &error) {
	out.clear();
	complete = false;
	size_t pos = 0;
	while (true) {
		size_t eol = raw.find("\r\n", pos);
		if (eol == std::string::npos)
			return true; // the size line is not all here yet
		std::string line = raw.substr(pos, eol - pos);
		size_t semi = line.find(';'); // chunk extensions are ignored
		if (semi != std::string::npos)
			line.resize(semi);
		line = trim(line);
		if (line.empty() || line.size() > 16 || line.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos) {
			error = "The service sent an answer that could not be read";
			return false;
		}
		unsigned long long size = std::strtoull(line.c_str(), nullptr, 16);
		pos = eol + 2;
		if (size == 0) {
			// Trailer lines end with an empty line
			while (true) {
				size_t e = raw.find("\r\n", pos);
				if (e == std::string::npos)
					return true;
				bool empty_line = e == pos;
				pos = e + 2;
				if (empty_line) {
					complete = true;
					return true;
				}
			}
		}
		if (size > max_body || out.size() + size > max_body) {
			error = "The service's answer is too large";
			return false;
		}
		if (raw.size() < pos + size + 2)
			return true; // the chunk is not all here yet
		out.append(raw, pos, static_cast<size_t>(size));
		pos += static_cast<size_t>(size);
		if (raw.compare(pos, 2, "\r\n") != 0) {
			error = "The service sent an answer that could not be read";
			return false;
		}
		pos += 2;
	}
}

namespace {

HttpResponse request_once(int port, const std::string &method, const std::string &path, const std::string &body,
                          const HttpOptions &options) {
	HttpResponse res;
	const int64_t deadline = steady_ms() + options.total_timeout_ms;
	const int connect_ms = std::min(options.connect_timeout_ms, options.total_timeout_ms);

	int fd = connect_loopback(port, connect_ms, res.error);
	if (fd < 0)
		return res;
	res.connected = true;

	std::string request = method + " " + path + " HTTP/1.1\r\n";
	request += "Host: 127.0.0.1:" + std::to_string(port) + "\r\n";
	request += std::string("X-Debrid-Manager: 1\r\nX-Debrid-Manager-Title: ") + kAppVersion + "\r\n";
	request += "Accept: application/json\r\nConnection: close\r\n";
	if (method == "POST") {
		request += "Content-Type: application/x-www-form-urlencoded\r\n";
		request += "Content-Length: " + std::to_string(body.size()) + "\r\n";
	}
	request += "\r\n";
	if (method == "POST")
		request += body;

	if (!send_all(fd, request.data(), request.size(), deadline, port)) {
		close_socket(fd);
		res.error = requests_aborted() ? "The app is closing"
		            : remaining_ms(deadline) == 0 ? "The service did not answer in time"
		                                          : "The connection to the service closed";
		return res;
	}

	std::string raw;
	size_t header_end = std::string::npos;
	bool chunked = false, has_length = false, no_body = false, closed = false;
	size_t content_length = 0;
	char buf[16384];

	// Reads until the whole body is in: a Content-Length, the last chunk, or the end of the connection
	while (true) {
		if (header_end != std::string::npos) {
			if (no_body) break;
			// A chunked body always ends with an empty line; decoding only then keeps a long body linear
			if (chunked && raw.size() - header_end >= 5 && raw.compare(raw.size() - 4, 4, "\r\n\r\n") == 0) {
				std::string decoded, err;
				bool complete = false;
				if (!decode_chunked(raw.substr(header_end), decoded, complete, options.max_body, err)) {
					close_socket(fd);
					res.error = err;
					return res;
				}
				if (complete) {
					res.body = std::move(decoded);
					break;
				}
			} else if (has_length) {
				if (raw.size() - header_end >= content_length)
					break;
			}
			if (raw.size() - header_end > options.max_body + options.max_body / 8 + 64) {
				close_socket(fd);
				res.error = "The service's answer is too large";
				res.too_large = true;
				return res;
			}
		} else if (raw.size() > kMaxHeaderBytes) {
			close_socket(fd);
			res.error = "The service sent an answer that could not be read";
			return res;
		}
		if (closed)
			break;

		if (requests_aborted()) {
			close_socket(fd);
			res.error = "The app is closing";
			return res;
		}
		ssize_t n = recv(fd, buf, sizeof buf, 0);
		if (n < 0) {
			const int err = errno;
			if (err == EINTR || would_block(err)) {
				// One slice passed without data: the deadline decides whether to wait on (the closing is looked at before the next call)
				if (remaining_ms(deadline) > 0)
					continue;
				close_socket(fd);
				log_failure("receive", port, err, true);
				res.error = "The service did not answer in time";
				return res;
			}
			close_socket(fd);
			log_failure("receive", port, err);
			res.error = "The connection to the service failed (" + errno_text(err) + ")";
			return res;
		}
		if (n == 0) {
			closed = true;
		} else {
			raw.append(buf, static_cast<size_t>(n));
		}

		if (header_end == std::string::npos) {
			size_t at = raw.find("\r\n\r\n");
			if (at == std::string::npos)
				continue;
			header_end = at + 4;
			std::string head = raw.substr(0, at);
			size_t eol = head.find("\r\n");
			std::string status_line = head.substr(0, eol);
			// "HTTP/1.1 200 OK"
			if (status_line.compare(0, 5, "HTTP/") != 0 || status_line.size() < 12 || status_line[8] != ' ') {
				close_socket(fd);
				res.error = "The service sent an answer that could not be read";
				return res;
			}
			res.status = std::atoi(status_line.c_str() + 9);
			if (res.status < 100 || res.status > 599) {
				close_socket(fd);
				res.status = 0;
				res.error = "The service sent an answer that could not be read";
				return res;
			}
			size_t line = eol;
			while (line != std::string::npos && line < head.size()) {
				size_t next = head.find("\r\n", line + 2);
				std::string h = head.substr(line + 2, next == std::string::npos ? std::string::npos : next - line - 2);
				line = next;
				size_t colon = h.find(':');
				if (colon == std::string::npos)
					continue;
				std::string name = lower(trim(h.substr(0, colon)));
				std::string value = trim(h.substr(colon + 1));
				if (name == "content-length") {
					if (value.empty() || value.find_first_not_of("0123456789") != std::string::npos || value.size() > 15) {
						close_socket(fd);
						res.status = 0;
						res.error = "The service sent an answer that could not be read";
						return res;
					}
					content_length = static_cast<size_t>(std::strtoull(value.c_str(), nullptr, 10));
					has_length = true;
				} else if (name == "transfer-encoding" && lower(value).find("chunked") != std::string::npos) {
					chunked = true;
				}
			}
			if (res.status == 204 || res.status == 304 || (res.status >= 100 && res.status < 200))
				no_body = true;
			if (chunked)
				has_length = false;
			if (has_length && content_length > options.max_body) {
				close_socket(fd);
				res.status = 0;
				res.error = "The service's answer is too large";
				res.too_large = true;
				return res;
			}
		}
	}
	close_socket(fd);

	if (header_end == std::string::npos) {
		res.status = 0;
		res.error = "The connection to the service closed before it answered";
		return res;
	}
	if (!chunked && !no_body) {
		size_t have = raw.size() - header_end;
		if (has_length) {
			if (have < content_length) {
				res.status = 0;
				res.error = "The connection to the service closed before its answer was complete";
				return res;
			}
			res.body = raw.substr(header_end, content_length);
		} else {
			res.body = raw.substr(header_end);
		}
	} else if (chunked && res.body.empty()) {
		// The loop ends on a closed connection without the last chunk: the answer is cut short
		std::string decoded, err;
		bool complete = false;
		if (!decode_chunked(raw.substr(header_end), decoded, complete, options.max_body, err)) {
			res.status = 0;
			res.error = err;
			return res;
		}
		if (!complete) {
			res.status = 0;
			res.error = "The connection to the service closed before its answer was complete";
			return res;
		}
		res.body = std::move(decoded);
	}
	return res;
}

} // namespace

HttpResponse http_request(int port, const std::string &method, const std::string &path, const std::string &body,
                          const HttpOptions &options) {
	HttpResponse res = request_once(port, method, path, body, options);
	if (!res.error.empty())
		res.status = 0; // a status without the whole answer means nothing
	return res;
}

HttpResponse get(int port, const std::string &path, int total_ms) {
	HttpOptions options;
	options.total_timeout_ms = total_ms;
	return http_request(port, "GET", path, std::string(), options);
}

HttpResponse post_form(int port, const std::string &path, const FormFields &form, int total_ms) {
	HttpOptions options;
	options.total_timeout_ms = total_ms;
	return http_request(port, "POST", path, encode_form(form), options);
}

} // namespace dm
