#include "check.hpp"
#include "client.hpp"

using namespace dm;

static std::string form_text(const Request &r) { return encode_form(r.form); }

static HttpResponse answer(int status, const std::string &body) {
	HttpResponse r;
	r.status = status;
	r.body = body;
	r.connected = true;
	return r;
}

// ---------- the requests: each is what the 1.x web UI sent ----------

TEST(api_reads) {
	CHECK_EQ(api::status().path, std::string("status"));
	CHECK(!api::status().post);
	CHECK_EQ(api::health().path, std::string("health"));
	CHECK_EQ(api::jobs().path, std::string("jobs"));
	CHECK_EQ(api::streams().path, std::string("streams"));
	CHECK_EQ(api::settings().path, std::string("settings"));
	CHECK_EQ(api::update_check(false).path, std::string("update"));
	CHECK_EQ(api::update_check(true).path, std::string("update?fresh=1"));
	CHECK_EQ(api::list("torrents", 50, 100, false).path, std::string("list?kind=torrents&limit=50&offset=100"));
	CHECK_EQ(api::list("webdl", 1000, 0, true).path, std::string("list?kind=webdl&limit=1000&offset=0&fresh=1"));
	CHECK_EQ(api::rd_torrents(2, 100).path, std::string("rd/torrents?limit=100&page=2"));
	CHECK_EQ(api::rd_downloads(1, 50).path, std::string("rd/downloads?limit=50&page=1"));
	CHECK_EQ(api::rd_info("AB/12 c").path, std::string("rd/info?id=AB%2F12%20c"));
	CHECK_EQ(api::ad_magnets(2, 200).path, std::string("ad/magnets?limit=200&page=2"));
	CHECK_EQ(api::ad_links(1, 50).path, std::string("ad/links?limit=50&page=1"));
	CHECK_EQ(api::ad_files("56 789").path, std::string("ad/files?id=56%20789"));
	CHECK_EQ(api::ad_magnets(1, 200).total_ms, api::rd_torrents(1, 200).total_ms);
	CHECK_EQ(api::pm_folder().path, std::string("pm/folder"));
	CHECK_EQ(api::pm_folder("abc DEF").path, std::string("pm/folder?id=abc%20DEF"));
	CHECK_EQ(api::pm_transfers().path, std::string("pm/transfers"));
	CHECK_EQ(api::pm_search("a&b c").path, std::string("pm/search?q=a%26b%20c"));
	CHECK_EQ(api::pm_unlock("https://h/x?y=1&z=2").path, std::string("pm/unlock?url=https%3A%2F%2Fh%2Fx%3Fy%3D1%26z%3D2"));
	CHECK_EQ(api::signin_status("torbox").path, std::string("signin?provider=torbox"));
	CHECK_EQ(api::space("/data/my downloads", 1234, 56).path, std::string("space?folder=%2Fdata%2Fmy%20downloads&need=1234&archive=56"));
	CHECK_EQ(api::dirs("/mnt/usb0/a b").path, std::string("dirs?path=%2Fmnt%2Fusb0%2Fa%20b"));
	for (const Request &r : {api::status(), api::jobs(), api::list("torrents", 1, 0, false), api::space("/data", 0, 0)})
		CHECK(r.form.empty());
}

TEST(api_posts) {
	Request r = api::job_action("pause", 12);
	CHECK(r.post);
	CHECK_EQ(r.path, std::string("jobs/pause"));
	CHECK_EQ(form_text(r), std::string("id=12"));
	CHECK_EQ(api::job_action("resume", 3).path, std::string("jobs/resume"));
	CHECK_EQ(api::job_action("cancel", 3).path, std::string("jobs/cancel"));
	CHECK_EQ(api::job_action("remove", 3).path, std::string("jobs/remove"));
	CHECK_EQ(api::job_action("clear", 0).path, std::string("jobs/clear"));
	r = api::job_password(4, "p w&d");
	CHECK_EQ(r.path, std::string("jobs/password"));
	CHECK_EQ(form_text(r), std::string("id=4&password=p+w%26d"));
	r = api::job_move(5, "/data/other");
	CHECK_EQ(r.path, std::string("jobs/move"));
	CHECK_EQ(form_text(r), std::string("id=5&folder=%2Fdata%2Fother"));
	r = api::stream("rd", "https://x/y.pkg");
	CHECK(r.post);
	CHECK_EQ(r.path, std::string("stream"));
	CHECK_EQ(form_text(r), std::string("kind=rd&url=https%3A%2F%2Fx%2Fy.pkg"));
	CHECK_EQ(form_text(api::stream_remove("s1", false)), std::string("id=s1"));
	CHECK_EQ(form_text(api::stream_remove("s1", true)), std::string("id=s1&force=1"));
	CHECK_EQ(api::stream_remove("s1", true).path, std::string("stream/remove"));
	CHECK(api::streams_clear().post);
	CHECK_EQ(api::streams_clear().path, std::string("stream/clear"));
	for (const char *p : {"torbox", "rd", "pm"}) {
		CHECK(api::signin_start(p).post);
		CHECK_EQ(api::signin_start(p).path, std::string("signin"));
		CHECK_EQ(form_text(api::signin_start(p)), std::string("provider=") + p);
		CHECK_EQ(api::signin_cancel(p).path, std::string("signin/cancel"));
		CHECK_EQ(api::logout(p).path, std::string("logout"));
		CHECK_EQ(form_text(api::logout(p)), std::string("provider=") + p);
	}
	r = api::mkdir("/data/new folder");
	CHECK(r.post);
	CHECK_EQ(r.path, std::string("mkdir"));
	CHECK_EQ(form_text(r), std::string("path=%2Fdata%2Fnew+folder"));
	r = api::update_install();
	CHECK(r.post);
	CHECK_EQ(r.path, std::string("update"));
	CHECK(r.form.empty());
	CHECK(r.total_ms > 60000); // the service downloads and checks the release before it answers
}

TEST(api_title_update) {
	Request r = api::title_update_info(false, false);
	CHECK(!r.post);
	CHECK_EQ(r.path, std::string("title/update"));
	CHECK_EQ(api::title_update_info(true, false).path, std::string("title/update?fresh=1"));
	r = api::title_update_info(true, true);   // a progress poll never asks GitLab, whatever else is set
	CHECK_EQ(r.path, std::string("title/update?cached=1"));
	CHECK(r.total_ms <= 5000);
	r = api::title_update_start();
	CHECK(r.post);
	CHECK_EQ(r.path, std::string("title/update"));
	CHECK(r.form.empty());
}

TEST(api_download) {
	DownloadSpec d;
	d.kind = "torrents";
	d.id = "77";
	d.file_id = "3";
	d.folder = "/data/downloads";
	d.subdir = "My Show";
	d.name = "ep 1.mkv";
	d.size = 123456;
	Request r = api::download(d);
	CHECK(r.post);
	CHECK_EQ(r.path, std::string("download"));
	CHECK_EQ(form_text(r), std::string("kind=torrents&id=77&file_id=3&folder=%2Fdata%2Fdownloads&subdir=My+Show&name=ep+1.mkv&size=123456"));
	DownloadSpec u;
	u.kind = "url";
	u.url = "https://host/f.zip";
	u.folder = "/data/d";
	CHECK_EQ(form_text(api::download(u)), std::string("kind=url&folder=%2Fdata%2Fd&url=https%3A%2F%2Fhost%2Ff.zip"));
	DownloadSpec nofolder;
	nofolder.kind = "rd";
	CHECK_EQ(form_text(api::download(nofolder)), std::string("kind=rd&folder=")); // folder is always sent
}

TEST(api_install) {
	InstallSpec s;
	s.kind = "torrents";
	s.id = "9";
	s.file_id = "2";
	s.name = "Game.pkg";
	Request r = api::install(s);
	CHECK(r.post);
	CHECK_EQ(r.path, std::string("install"));
	CHECK_EQ(form_text(r), std::string("kind=torrents&id=9&file_id=2&name=Game.pkg"));
	InstallSpec u;
	u.kind = "rd";
	u.url = "https://x/g.pkg";
	u.name = "g.pkg";
	CHECK_EQ(form_text(api::install(u)), std::string("kind=rd&url=https%3A%2F%2Fx%2Fg.pkg&name=g.pkg"));
	// the check asks about the same file; what the player accepted goes with the install only
	Request c = api::install_check(u);
	CHECK(c.post);
	CHECK_EQ(c.path, std::string("install/check"));
	CHECK_EQ(form_text(c), std::string("kind=rd&url=https%3A%2F%2Fx%2Fg.pkg&name=g.pkg"));
	u.accept = "older,space";
	CHECK_EQ(form_text(api::install(u)), std::string("kind=rd&url=https%3A%2F%2Fx%2Fg.pkg&name=g.pkg&accept=older%2Cspace"));
	CHECK_EQ(form_text(api::install_check(u)), std::string("kind=rd&url=https%3A%2F%2Fx%2Fg.pkg&name=g.pkg"));
}

TEST(api_settings_change_sends_only_what_changed) {
	SettingsChange c;
	CHECK_EQ(form_text(api::settings_change(c)), std::string());
	c.folder = "/data/x";
	c.unpack = 1;
	c.delete_archives = 0;
	c.parallel = 3;
	c.connections = 8;
	c.auto_remove_completed = 1;
	c.date_order = 0;
	Request r = api::settings_change(c);
	CHECK(r.post);
	CHECK_EQ(r.path, std::string("settings"));
	CHECK_EQ(form_text(r), std::string("folder=%2Fdata%2Fx&unpack=1&delete=0&parallel=3&connections=8&auto_remove_completed=1&date_order=0"));
	SettingsChange one;
	one.parallel = 2;
	CHECK_EQ(form_text(api::settings_change(one)), std::string("parallel=2"));
}

TEST(api_long_calls_get_a_longer_total) {
	CHECK_EQ(api::jobs().total_ms, kDefaultTotalMs);
	CHECK(api::list("torrents", 10, 0, false).total_ms > kDefaultTotalMs);
	CHECK(api::pm_search("x").total_ms > kDefaultTotalMs);
	CHECK(api::status().total_ms > kDefaultTotalMs);
}

// ---------- reading the answers ----------

TEST(interpret_success) {
	Reply r = interpret(answer(200, "{\"ok\":true,\"free\":5}"));
	CHECK(r.ok);
	CHECK(r.error.empty());
	CHECK_EQ(r.json.integer("free"), (int64_t)5);
	// answers without an ok field work too: the jobs list and the TorBox pass-through
	r = interpret(answer(200, "{\"parallel\":2,\"jobs\":[]}"));
	CHECK(r.ok);
	r = interpret(answer(200, "{\"success\":true,\"data\":[1]}"));
	CHECK(r.ok);
	r = interpret(answer(200, "[1,2]"));
	CHECK(r.ok);
}

TEST(interpret_errors_say_what_the_page_said) {
	Reply r = interpret(answer(409, "{\"ok\":false,\"error\":\"not possible in the job's current state\"}"));
	CHECK(!r.ok);
	CHECK_EQ(r.error, std::string("not possible in the job's current state"));
	CHECK_EQ(r.status, 409);
	CHECK(!r.unreachable);
	// 200 with ok:false is still a refusal
	r = interpret(answer(200, "{\"ok\":false,\"error\":\"nope\"}"));
	CHECK(!r.ok);
	CHECK_EQ(r.error, std::string("nope"));
	// a TorBox error: detail first
	r = interpret(answer(401, "{\"success\":false,\"detail\":\"bad token\",\"error\":\"AUTH\"}"));
	CHECK_EQ(r.error, std::string("bad token"));
	r = interpret(answer(200, "{\"success\":false,\"error\":\"AUTH\"}"));
	CHECK(!r.ok);
	CHECK_EQ(r.error, std::string("AUTH"));
	// not enough room: the daemon's 507
	r = interpret(answer(507, "{\"ok\":false,\"nospace\":true,\"error\":\"not enough space\",\"need\":10,\"free\":3}"));
	CHECK(!r.ok);
	CHECK(r.nospace);
	CHECK_EQ(r.json.integer("need"), (int64_t)10);
	CHECK_EQ(r.json.integer("free"), (int64_t)3);
	CHECK(!interpret(answer(409, "{\"ok\":false,\"error\":\"x\"}")).nospace);
}

TEST(interpret_odd_answers) {
	Reply r = interpret(answer(500, "<html>oops</html>"));
	CHECK(!r.ok);
	CHECK(r.error.find("HTTP 500") != std::string::npos);
	r = interpret(answer(404, "{}"));
	CHECK(!r.ok);
	CHECK(r.error.find("HTTP 404") != std::string::npos);
	r = interpret(answer(200, "not json"));
	CHECK(!r.ok);
	CHECK(r.error.find("could not be read") != std::string::npos);
	r = interpret(answer(200, "null"));
	CHECK(!r.ok);
	r = interpret(answer(200, ""));
	CHECK(!r.ok);
	CHECK(!r.unreachable);
}

TEST(interpret_transport_failure) {
	HttpResponse h;
	h.error = "The service did not answer in time";
	Reply r = interpret(h);
	CHECK(!r.ok);
	CHECK(r.unreachable);
	CHECK_EQ(r.error, std::string("The service did not answer in time"));
	CHECK_EQ(r.status, 0);
}

// ---------- over a transport ----------

struct ScriptedTransport : Transport {
	std::vector<std::string> seen;
	HttpResponse reply = answer(200, "{\"ok\":true}");
	HttpResponse get(const std::string &path, int) override { seen.push_back("GET " + path); return reply; }
	HttpResponse post_form(const std::string &path, const FormFields &form, int) override {
		seen.push_back("POST " + path + " " + encode_form(form));
		return reply;
	}
};

TEST(client_calls_through_the_transport) {
	ScriptedTransport t;
	Client c(t);
	CHECK(c.call(api::jobs()).ok);
	CHECK(c.call(api::job_action("cancel", 8)).ok);
	CHECK_EQ(t.seen.size(), (size_t)2);
	CHECK_EQ(t.seen[0], std::string("GET jobs"));
	CHECK_EQ(t.seen[1], std::string("POST jobs/cancel id=8"));
}

static int env_port(const char *name) {
	const char *v = std::getenv(name);
	if (!v) {
		std::printf("  %s is not set: run these tests through run.sh\n", name);
		std::exit(2);
	}
	return std::atoi(v);
}

TEST(client_against_the_fake_service) {
	LoopbackTransport t(env_port("FAKE_DAEMON_PORT"));
	Client c(t);
	Reply jobs = c.call(api::jobs());
	CHECK(jobs.ok);
	CHECK_EQ(jobs.json["jobs"].size(), (size_t)2);
	CHECK_EQ(jobs.json["jobs"].at(0).str("state"), std::string("downloading"));
	Reply status = c.call(api::status());
	CHECK(status.ok);
	CHECK_EQ(status.json.str("default_folder"), std::string("/data/downloads"));
	Reply space = c.call(api::space("/data/downloads", 10, 0));
	CHECK(space.ok);
	CHECK(space.json.flag("fits"));
	Reply bad = c.call(Request{false, "nope", {}, kDefaultTotalMs});
	CHECK(!bad.ok);
	CHECK_EQ(bad.error, std::string("nope"));
	Reply tb = c.call(Request{false, "torbox-error", {}, kDefaultTotalMs});
	CHECK_EQ(tb.error, std::string("bad token"));
	// a POST goes with its header and form
	Reply echo = c.call(Request{true, "echo", {{"a", "b c"}}, kDefaultTotalMs});
	CHECK(echo.ok);
	CHECK_EQ(echo.json.str("body"), std::string("a=b+c"));
	// nothing there at all
	LoopbackTransport dead(1);
	Reply none = Client(dead).call(api::jobs());
	CHECK(!none.ok);
	CHECK(none.unreachable);
}

TEST_MAIN()
