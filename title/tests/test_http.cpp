#include "check.hpp"
#include "http.hpp"
#include "json.hpp"
#include "listener.hpp"
#include "version.hpp"

#include <chrono>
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

TEST_MAIN()
