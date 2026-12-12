#include "check.hpp"
#include "http.hpp"
#include "json.hpp"
#include "listener.hpp"
#include "logcapture.hpp"
#include "version.hpp"

#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <sys/time.h>
#include <thread>

using namespace dm;

static int env_port(const char *name) {
	const char *v = std::getenv(name);
	if (!v) {
		std::printf("  %s is not set: run these tests through run.sh\n", name);
		std::exit(2);
	}
	return std::atoi(v);
}

static int fake() { static int port = env_port("FAKE_DAEMON_PORT"); return port; }

TEST(http_encoding) {
	CHECK_EQ(url_encode("a b&c=d/é~-_."), std::string("a+b%26c%3Dd%2F%C3%A9~-_."));
	CHECK_EQ(encode_component("a b&c"), std::string("a%20b%26c"));
	CHECK_EQ(encode_form({{"id", "7"}, {"name", "x y"}}), std::string("id=7&name=x+y"));
	CHECK_EQ(encode_form({}), std::string());
}

TEST(http_get_sends_both_headers) {
	HttpResponse r = get(fake(), "/api/echo?x=1");
	CHECK(r.ok());
	CHECK(r.connected);
	json::ParseResult doc = json::parse(r.body);
	CHECK(doc.ok);
	CHECK_EQ(doc.value.str("method"), std::string("GET"));
	CHECK_EQ(doc.value.str("target"), std::string("/api/echo?x=1"));
	CHECK_EQ(doc.value["headers"].str("x-debrid-manager"), std::string("1"));
	CHECK_EQ(doc.value["headers"].str("x-debrid-manager-title"), std::string(kAppVersion));
	CHECK_EQ(doc.value["headers"].str("host"), "127.0.0.1:" + std::to_string(fake()));
	CHECK_EQ(doc.value["headers"].str("connection"), std::string("close"));
}

TEST(http_post_form_body_and_headers) {
	HttpResponse r = post_form(fake(), "/api/echo", {{"id", "5"}, {"name", "a b&c"}, {"folder", "/data/x"}});
	CHECK(r.ok());
	json::ParseResult doc = json::parse(r.body);
	CHECK(doc.ok);
	CHECK_EQ(doc.value.str("method"), std::string("POST"));
	CHECK_EQ(doc.value.str("body"), std::string("id=5&name=a+b%26c&folder=%2Fdata%2Fx"));
	CHECK_EQ(doc.value["headers"].str("content-type"), std::string("application/x-www-form-urlencoded"));
	CHECK_EQ(doc.value["headers"].str("content-length"), std::to_string(doc.value.str("body").size()));
	CHECK_EQ(doc.value["headers"].str("x-debrid-manager"), std::string("1")); // a POST is refused without it
	CHECK_EQ(doc.value["headers"].str("x-debrid-manager-title"), std::string(kAppVersion));
	// an empty form is still a POST with a zero length
	r = post_form(fake(), "/api/echo", {});
	CHECK(r.ok());
	CHECK_EQ(json::parse(r.body).value["headers"].str("content-length"), std::string("0"));
}

TEST(http_content_length_body) {
	HttpResponse r = get(fake(), "/length");
	CHECK(r.ok());
	CHECK_EQ(r.status, 200);
	CHECK_EQ(r.body, std::string("hello world"));
}

TEST(http_chunked_bodies) {
	HttpResponse r = get(fake(), "/chunked"); // three chunks, arriving apart
	CHECK(r.ok());
	CHECK_EQ(r.body, std::string("hello world"));
	r = get(fake(), "/chunked-ext"); // chunk extension, a trailer, a mixed-case header value
	CHECK(r.ok());
	CHECK_EQ(r.body, std::string("hello world"));
}

TEST(http_chunked_decoder_directly) {
	std::string out, err;
	bool complete = false;
	CHECK(decode_chunked("5\r\nhello\r\n0\r\n\r\n", out, complete, 100, err));
	CHECK(complete);
	CHECK_EQ(out, std::string("hello"));
	CHECK(decode_chunked("5\r\nhel", out, complete, 100, err)); // not all here: no error, not complete
	CHECK(!complete);
	CHECK(decode_chunked("A\r\n0123456789\r\n0\r\n\r\n", out, complete, 100, err)); // hex sizes
	CHECK_EQ(out, std::string("0123456789"));
	CHECK(!decode_chunked("5\r\nhelloXX0\r\n\r\n", out, complete, 100, err)); // no CRLF after the data
	CHECK(!decode_chunked("zz\r\n", out, complete, 100, err));
	CHECK(!decode_chunked("\r\n", out, complete, 100, err));
	CHECK(!decode_chunked("64\r\n", out, complete, 10, err)); // bigger than the cap
	CHECK(err.find("too large") != std::string::npos);
	CHECK(!decode_chunked("FFFFFFFFFFFFFFFF\r\n", out, complete, 100, err));
}

TEST(http_body_until_close_and_no_content) {
	HttpResponse r = get(fake(), "/close-delimited");
	CHECK(r.ok());
	CHECK_EQ(r.body, std::string("until the end"));
	r = get(fake(), "/no-content");
	CHECK(r.ok());
	CHECK_EQ(r.status, 204);
	CHECK(r.body.empty());
}

TEST(http_error_status_is_an_answer) {
	HttpResponse r = get(fake(), "/api/nope");
	CHECK_EQ(r.status, 409);
	CHECK(r.error.empty()); // an answer, not a transport failure
	CHECK(!r.ok());
	CHECK(r.body.find("nope") != std::string::npos);
	r = get(fake(), "/missing-route");
	CHECK_EQ(r.status, 404);
}

TEST(http_total_timeout_while_waiting) {
	HttpOptions o;
	o.total_timeout_ms = 400;
	int64_t t0 = steady_ms();
	HttpResponse r = http_request(fake(), "GET", "/slow", "", o);
	int64_t took = steady_ms() - t0;
	CHECK(!r.ok());
	CHECK_EQ(r.status, 0);
	CHECK(r.error.find("did not answer in time") != std::string::npos);
	CHECK(took >= 350 && took < 1500);
	CHECK(r.connected);
}

TEST(http_timeout_mid_header_and_mid_body) {
	HttpOptions o;
	o.total_timeout_ms = 300;
	HttpResponse r = http_request(fake(), "GET", "/stall-headers", "", o);
	CHECK(r.error.find("in time") != std::string::npos);
	r = http_request(fake(), "GET", "/stall-body", "", o);
	CHECK(r.error.find("in time") != std::string::npos);
	CHECK_EQ(r.status, 0); // a cut answer gives no status
}

TEST(http_default_total_is_three_seconds) {
	// /slow answers after 2 s: inside the default 3 s
	int64_t t0 = steady_ms();
	HttpResponse r = get(fake(), "/slow");
	CHECK(r.ok());
	CHECK_EQ(r.body, std::string("late"));
	CHECK(steady_ms() - t0 >= 1900);
	// a longer total can be passed; a shorter one cuts the same call off
	r = get(fake(), "/slow", 500);
	CHECK(!r.ok());
}

TEST(http_connection_refused) {
	int64_t t0 = steady_ms();
	HttpResponse r = get(unused_port(), "/api/health");
	CHECK(!r.connected);
	CHECK_EQ(r.status, 0);
	CHECK(r.error.find("Could not connect") != std::string::npos);
	CHECK(steady_ms() - t0 < 600);
}

TEST(http_truncated_and_malformed_answers) {
	HttpResponse r = get(fake(), "/short");
	CHECK_EQ(r.status, 0);
	CHECK(r.error.find("closed before its answer was complete") != std::string::npos);
	r = get(fake(), "/chunked-cut");
	CHECK(r.error.find("closed before its answer was complete") != std::string::npos);
	r = get(fake(), "/garbage");
	CHECK(r.error.find("could not be read") != std::string::npos);
	r = get(fake(), "/bad-length");
	CHECK(r.error.find("could not be read") != std::string::npos);
	r = get(fake(), "/chunked-bad");
	CHECK(r.error.find("could not be read") != std::string::npos);
}

TEST(http_body_cap_of_16_mib) {
	const size_t cap = 16u << 20;
	HttpResponse r = get(fake(), "/big?n=" + std::to_string(cap), 10000);
	CHECK(r.ok());
	CHECK_EQ(r.body.size(), cap);
	r = get(fake(), "/big?n=" + std::to_string(cap + 1), 10000);
	CHECK(!r.ok());
	CHECK(r.error.find("too large") != std::string::npos);
	r = get(fake(), "/bigchunked?n=" + std::to_string(cap), 10000);
	CHECK(r.ok());
	CHECK_EQ(r.body.size(), cap);
	r = get(fake(), "/bigchunked?n=" + std::to_string(cap + 1), 10000);
	CHECK(!r.ok());
	CHECK(r.error.find("too large") != std::string::npos);
	// a smaller cap given in the options
	HttpOptions o;
	o.max_body = 1000;
	o.total_timeout_ms = 5000;
	r = http_request(fake(), "GET", "/big?n=2000", "", o);
	CHECK(r.error.find("too large") != std::string::npos);
}

TEST(http_a_closed_peer_does_not_kill_the_process) {
	Listener dropper(Listener::DropAtOnce);
	std::string big(8u << 20, 'x');
	HttpResponse r = post_form(dropper.port(), "/api/echo", {{"data", big}}, 2000);
	CHECK(!r.ok()); // reaching this line means no SIGPIPE ended the test
	CHECK(!r.error.empty());
}

TEST(http_a_request_in_flight_ends_at_once_when_the_title_closes) {
	HttpResponse r;
	auto t0 = std::chrono::steady_clock::now();
	std::thread caller([&] { r = get(fake(), "/slow", 10000); });   // the fake service holds it for 2 s
	std::this_thread::sleep_for(std::chrono::milliseconds(250));
	abort_requests(true);
	caller.join();
	const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
	CHECK(took < 1000);
	CHECK_EQ(r.error, std::string("The app is closing"));
	CHECK_EQ(r.status, 0);
	// while it is set nothing starts either, and a connect is not waited for
	HttpResponse again = get(fake(), "/length");
	CHECK(!again.ok());
	abort_requests(false);
	CHECK(get(fake(), "/length").ok());
}

TEST(http_an_answer_over_the_limit_says_so) {
	HttpOptions small;
	small.max_body = 1000;
	HttpResponse r = http_request(fake(), "GET", "/big?n=100000", std::string(), small);
	CHECK(!r.ok());
	CHECK(r.too_large);
	HttpResponse fine = http_request(fake(), "GET", "/length", std::string(), small);
	CHECK(fine.ok());
	CHECK(!fine.too_large);
}

// ---------- blocking sockets, and what is logged when one fails (the console fix for 127.0.0.1) ----------

static bool has(const std::string &text, const std::string &part) { return text.find(part) != std::string::npos; }

TEST(http_a_connect_to_a_closed_port_fails_fast_and_says_the_errno) {
	LogCapture log;
	const int port = unused_port();
	std::string error;
	int64_t t0 = steady_ms();
	int fd = connect_loopback(port, 500, error);
	CHECK(fd < 0);
	CHECK_EQ(errno, ECONNREFUSED);
	CHECK(steady_ms() - t0 < 300);
	CHECK(has(error, "Could not connect to the service on port " + std::to_string(port)));
	CHECK(has(error, "error " + std::to_string(ECONNREFUSED)));
	CHECK(has(error, std::strerror(ECONNREFUSED)));
	// the same through a request, and nothing was connected
	HttpResponse r = get(port, "/api/health");
	CHECK(!r.connected);
	CHECK(has(r.error, "error " + std::to_string(ECONNREFUSED)));
	// and the failure of the connect step is in the log, with the port and the errno
	std::vector<std::string> lines = log.all();
	CHECK_EQ(lines.size(), (size_t)1); // the second one is the same step, port and errno inside 30 s
	if (!lines.empty()) {
		CHECK(has(lines[0], "[Debrid Manager] "));
		CHECK(has(lines[0], "connect"));
		CHECK(has(lines[0], "127.0.0.1:" + std::to_string(port)));
		CHECK(has(lines[0], "error " + std::to_string(ECONNREFUSED)));
		CHECK(has(lines[0], std::strerror(ECONNREFUSED)));
	}
}

TEST(http_a_socket_is_blocking_with_a_short_timeout_on_each_call) {
	std::string error;
	int fd = connect_loopback(fake(), 500, error);
	CHECK(fd >= 0);
	if (fd < 0)
		return;
	CHECK((fcntl(fd, F_GETFL, 0) & O_NONBLOCK) == 0);
	struct timeval tv;
	socklen_t len = sizeof tv;
	CHECK_EQ(getsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, &len), 0);
	CHECK(tv.tv_sec == 0 && tv.tv_usec > 0 && tv.tv_usec <= 250000);
	len = sizeof tv;
	CHECK_EQ(getsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, &len), 0);
	CHECK(tv.tv_sec == 0 && tv.tv_usec > 0 && tv.tv_usec <= 250000);
	close_socket(fd);
}

TEST(http_a_receive_timeout_ends_at_its_deadline_with_blocking_sockets) {
	LogCapture log;
	Listener mute; // accepts, reads, never answers
	HttpOptions o;
	o.total_timeout_ms = 450;
	int64_t t0 = steady_ms();
	HttpResponse r = http_request(mute.port(), "GET", "/never", "", o);
	int64_t took = steady_ms() - t0;
	CHECK(r.connected);
	CHECK_EQ(r.status, 0);
	CHECK_EQ(r.error, std::string("The service did not answer in time"));
	CHECK(took >= 400 && took < 800);
	// it is logged as a receive that timed out, on that port
	std::vector<std::string> lines = log.all();
	CHECK_EQ(lines.size(), (size_t)1);
	if (!lines.empty()) {
		CHECK(has(lines[0], "receive"));
		CHECK(has(lines[0], "timed out"));
		CHECK(has(lines[0], "127.0.0.1:" + std::to_string(mute.port())));
	}
	// a deadline shorter than one slice still ends in about one slice
	o.total_timeout_ms = 20;
	t0 = steady_ms();
	r = http_request(mute.port(), "GET", "/never", "", o);
	CHECK_EQ(r.error, std::string("The service did not answer in time"));
	CHECK(steady_ms() - t0 < 400);
}

TEST(http_the_same_failure_is_logged_once_in_thirty_seconds) {
	LogCapture log;
	const int a = unused_port();
	const int b = unused_port();
	for (int i = 0; i < 5; i++)
		get(a, "/api/health");
	CHECK_EQ(log.all().size(), (size_t)1);
	get(b == a ? a + 1 : b, "/api/health"); // another port is another line
	CHECK_EQ(log.all().size(), (size_t)2);
	log_failure("receive", a, ECONNRESET); // another step, another errno
	log_failure("connect", a, ETIMEDOUT, true);
	CHECK_EQ(log.all().size(), (size_t)4);
	log_failure("receive", a, ECONNRESET);
	CHECK_EQ(log.all().size(), (size_t)4);
	// a new sink forgets what was said
	set_log_sink([](const std::string &) {});
	set_log_sink(nullptr);
}

TEST(http_the_log_never_holds_a_request_body_or_a_header) {
	LogCapture log;
	Listener dropper(Listener::DropAtOnce); // closes at once: the send or the receive fails
	post_form(dropper.port(), "/api/accounts", {{"token", "secret-token-4711"}}, 600);
	post_form(unused_port(), "/api/accounts", {{"token", "secret-token-4711"}}, 600);
	HttpOptions o;
	o.total_timeout_ms = 300;
	Listener mute;
	http_request(mute.port(), "POST", "/api/accounts?key=secret-token-4711", "token=secret-token-4711", o);
	for (const std::string &line : log.all()) {
		CHECK(!has(line, "secret-token-4711"));
		CHECK(!has(line, "/api/accounts"));
		CHECK(!has(line, "X-Debrid-Manager"));
		CHECK(!has(line, "Content-"));
	}
	CHECK(!log.all().empty());
}

TEST(http_nothing_is_logged_while_the_title_closes) {
	LogCapture log;
	abort_requests(true);
	get(unused_port(), "/api/health");
	HttpResponse r = get(fake(), "/slow", 5000);
	abort_requests(false);
	CHECK_EQ(r.error, std::string("The app is closing"));
	CHECK(log.all().empty());
}

TEST(http_a_closing_title_ends_a_receive_within_a_slice) {
	Listener mute;
	HttpResponse r;
	std::thread caller([&] { r = get(mute.port(), "/never", 20000); });
	std::this_thread::sleep_for(std::chrono::milliseconds(300));
	int64_t t0 = steady_ms();
	abort_requests(true);
	caller.join();
	int64_t took = steady_ms() - t0;
	abort_requests(false);
	CHECK_EQ(r.error, std::string("The app is closing"));
	CHECK(took < 400);
}

TEST_MAIN()
