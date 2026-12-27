#include "client.hpp"

namespace dm {

HttpResponse LoopbackTransport::get(const std::string &path, int total_ms) { return dm::get(port_, "/api/" + path, total_ms); }

HttpResponse LoopbackTransport::post_form(const std::string &path, const FormFields &form, int total_ms) {
	return dm::post_form(port_, "/api/" + path, form, total_ms);
}

namespace {

// JavaScript's "truthy" for the one case that matters here: a message that is there
bool has_text(const json::Value &v) { return v.is_string() && !v.as_string().empty(); }

bool is_false(const json::Value &v) { return v.is_bool() && !v.as_bool(); }

} // namespace

Reply interpret(const HttpResponse &response) {
	Reply r;
	r.status = response.status;
	if (!response.error.empty()) {
		r.error = response.error;
		r.too_large = response.too_large;      // answered, but bigger than the title reads: a caller may ask for less
		r.unreachable = !response.too_large;
		return r;
	}
	json::ParseResult doc = json::parse(response.body);
	if (doc.ok)
		r.json = std::move(doc.value);
	const json::Value &d = r.json;
	bool http_ok = response.status >= 200 && response.status < 300;
	if (http_ok && doc.ok && !d.is_null() && !is_false(d["ok"]) && !is_false(d["success"])) {
		r.ok = true;
		return r;
	}
	r.nospace = d["nospace"].as_bool();
	if (d.is_object() && has_text(d["error"]) && is_false(d["ok"]))
		r.error = d["error"].as_string();
	else if (d.is_object() && has_text(d["detail"]))
		r.error = d["detail"].as_string();
	else if (d.is_object() && has_text(d["error"]))
		r.error = d["error"].as_string();
	else if (http_ok)
		r.error = "The service sent an answer that could not be read";
	else
		r.error = "The service answered with an error (HTTP " + std::to_string(response.status) + ")";
	return r;
}

// debrid-manager: Task 10b. A file answer: ok for a 2xx, the bytes in body; a 404 says so in words
Reply interpret_file(const HttpResponse &response) {
	Reply r;
	r.status = response.status;
	if (!response.error.empty()) {
		r.error = response.error;
		r.too_large = response.too_large;
		r.unreachable = !response.too_large;
		return r;
	}
	if (response.status >= 200 && response.status < 300 && !response.body.empty()) {
		r.ok = true;
		r.body = response.body;
		return r;
	}
	r.error = response.status == 404 ? "There is no picture for it" : "The service answered with an error (HTTP " + std::to_string(response.status) + ")";
	return r;
}

Reply call(Transport &transport, const Request &request) {
	HttpResponse response = request.post ? transport.post_form(request.path, request.form, request.total_ms)
	                                     : transport.get(request.path, request.total_ms);
	return request.binary ? interpret_file(response) : interpret(response);
}

namespace api {

namespace {

Request get_request(std::string path, int total_ms = kDefaultTotalMs) {
	Request r;
	r.path = std::move(path);
	r.total_ms = total_ms;
	return r;
}

Request post_request(std::string path, FormFields form, int total_ms = kDefaultTotalMs) {
	Request r;
	r.post = true;
	r.path = std::move(path);
	r.form = std::move(form);
	r.total_ms = total_ms;
	return r;
}

void add(FormFields &form, const char *name, const std::string &value, bool always = false) {
	if (always || !value.empty())
		form.emplace_back(name, value);
}

std::string number(int64_t v) { return std::to_string(v); }

void add_int(FormFields &form, const char *name, int value) {
	if (value >= 0)
		form.emplace_back(name, std::to_string(value));
}

} // namespace

Request health() { return get_request("health"); }
Request status() { return get_request("status", kLongTotalMs); } // the first call asks each provider who the user is

Request update_check(bool fresh) { return get_request(fresh ? "update?fresh=1" : "update", kLongTotalMs); }
Request update_install() { return post_request("update", {}, 5 * 60 * 1000); }

Request title_update_info(bool fresh, bool cached) {
	return get_request(cached ? "title/update?cached=1" : fresh ? "title/update?fresh=1" : "title/update", cached ? kDefaultTotalMs : kLongTotalMs);
}
Request title_update_start() { return post_request("title/update", {}, kLongTotalMs); }

Request list(const std::string &kind, int limit, int offset, bool fresh) {
	return get_request("list?kind=" + encode_component(kind) + "&limit=" + number(limit) + "&offset=" + number(offset) +
	                       (fresh ? "&fresh=1" : ""),
	                   kLongTotalMs);
}

Request rd_torrents(int page, int limit) { return get_request("rd/torrents?limit=" + number(limit) + "&page=" + number(page), kLongTotalMs); }
Request rd_downloads(int page, int limit) { return get_request("rd/downloads?limit=" + number(limit) + "&page=" + number(page), kLongTotalMs); }
Request rd_info(const std::string &id) { return get_request("rd/info?id=" + encode_component(id), kLongTotalMs); }

Request ad_magnets(int page, int limit) { return get_request("ad/magnets?limit=" + number(limit) + "&page=" + number(page), kLongTotalMs); }
Request ad_links(int page, int limit) { return get_request("ad/links?limit=" + number(limit) + "&page=" + number(page), kLongTotalMs); }
Request ad_info(const std::string &id) { return get_request("ad/info?id=" + encode_component(id), kLongTotalMs); }
Request ad_files(const std::string &id) { return get_request("ad/files?id=" + encode_component(id), kLongTotalMs); }

Request pm_folder(const std::string &id) { return get_request(id.empty() ? "pm/folder" : "pm/folder?id=" + encode_component(id), kLongTotalMs); }
Request pm_transfers() { return get_request("pm/transfers", kLongTotalMs); }
Request pm_search(const std::string &query) { return get_request("pm/search?q=" + encode_component(query), kLongTotalMs); }
// Keep slow hoster requests off the polling thread.
static Request in_own_lane(Request r) {
	r.own_lane = true;
	return r;
}
Request web_status(const std::string &id) { return in_own_lane(post_request("browse/web-status", {{"id", id}}, kLongTotalMs)); }
Request browse_hoster(const std::string &provider, const std::string &url, bool cache) {
	return in_own_lane(post_request(cache ? "browse/web-cache" : "browse/hoster", {{"provider", provider}, {"url", url}}, kSearchAddTotalMs));
}
Request pm_unlock(const std::string &url) { return get_request("pm/unlock?url=" + encode_component(url), kLongTotalMs); }

Request search(const std::string &query, const std::string &platform, const std::string &provider, bool fresh) {
	std::string path = "search?q=" + encode_component(query);
	if (!platform.empty())
		path += "&platform=" + encode_component(platform);
	if (!provider.empty())
		path += "&provider=" + encode_component(provider);
	if (fresh)
		path += "&fresh=1";
	return get_request(std::move(path), kSearchTotalMs);
}

Request search_add(const std::string &provider, const std::string &hash, const std::string &magnet, const std::string &name, bool cached,
                   const std::string &action) {
	FormFields form;
	add(form, "provider", provider);
	add(form, "hash", hash);
	add(form, "magnet", magnet);
	add(form, "name", name);
	form.emplace_back("cached", cached ? "true" : "false");
	add(form, "action", action, true);
	return post_request("search/add", std::move(form), kSearchAddTotalMs);
}

Request jobs() { return get_request("jobs"); }

Request job_action(const std::string &action, int id) { return post_request("jobs/" + action, {{"id", number(id)}}); }

Request job_password(int id, const std::string &password) { return post_request("jobs/password", {{"id", number(id)}, {"password", password}}); }

Request job_move(int id, const std::string &folder) { return post_request("jobs/move", {{"id", number(id)}, {"folder", folder}}, 30000); }

Request download(const DownloadSpec &spec) {
	FormFields form;
	add(form, "kind", spec.kind);
	add(form, "id", spec.id);
	add(form, "file_id", spec.file_id);
	add(form, "folder", spec.folder, true);
	add(form, "subdir", spec.subdir);
	add(form, "name", spec.name);
	add(form, "url", spec.url);
	if (spec.size > 0)
		form.emplace_back("size", number(spec.size));
	return post_request("download", std::move(form), 10000);
}

Request install_image(const DownloadSpec &spec) {
	Request r = download(spec);
	r.path = "installs/image";
	r.total_ms = kLongTotalMs;
	return r;
}

static FormFields package_form(const InstallSpec &spec) {
	FormFields form;
	add(form, "kind", spec.kind);
	add(form, "url", spec.url);
	add(form, "id", spec.id);
	add(form, "file_id", spec.file_id);
	add(form, "name", spec.name);
	return form;
}

Request install(const InstallSpec &spec) {
	FormFields form = package_form(spec);
	add(form, "accept", spec.accept);
	return post_request("install", std::move(form), kLongTotalMs);
}

Request install_check(const InstallSpec &spec) { return post_request("install/check", package_form(spec), kLongTotalMs); }

Request install_answer(const std::string &id, bool go) { return post_request("install/answer", {{"id", id}, {"go", go ? "1" : "0"}}, kLongTotalMs); }

Request stream(const std::string &kind, const std::string &url) { return post_request("stream", {{"kind", kind}, {"url", url}}, kLongTotalMs); }
Request streams() { return get_request("streams"); }

Request stream_remove(const std::string &id, bool force) {
	FormFields form{{"id", id}};
	if (force)
		form.emplace_back("force", "1");
	return post_request("stream/remove", std::move(form));
}

Request streams_clear() { return post_request("stream/clear", {}); }

// Signing in: what the card waits for must not wait behind a list that a provider is slow to give
Request signin_status(const std::string &provider) { return in_own_lane(get_request("signin?provider=" + encode_component(provider))); }
Request signin_start(const std::string &provider) { return in_own_lane(post_request("signin", {{"provider", provider}}, kLongTotalMs)); }
Request signin_cancel(const std::string &provider) { return in_own_lane(post_request("signin/cancel", {{"provider", provider}})); }
Request logout(const std::string &provider) { return post_request("logout", {{"provider", provider}}); }

Request settings() { return get_request("settings"); }

Request settings_change(const SettingsChange &change) {
	FormFields form;
	add(form, "folder", change.folder);
	add_int(form, "unpack", change.unpack);
	add_int(form, "delete", change.delete_archives);
	add_int(form, "parallel", change.parallel);
	add_int(form, "connections", change.connections);
	add_int(form, "auto_remove_completed", change.auto_remove_completed);
	add_int(form, "date_order", change.date_order);
	add_int(form, "auto_install", change.auto_install);
	add_int(form, "delete_after_install", change.delete_after_install);
	return post_request("settings", std::move(form));
}

Request space(const std::string &folder, int64_t need, int64_t archive, int64_t files, int64_t largest, bool drives) {
	std::string path = "space?folder=" + encode_component(folder) + "&need=" + number(need) + "&archive=" + number(archive);
	if (files > 0)
		path += "&files=" + number(files);
	if (largest > 0)
		path += "&largest=" + number(largest);
	if (drives)
		path += "&drives=1";
	return get_request(path);
}

Request dirs(const std::string &path) { return get_request("dirs?path=" + encode_component(path), 10000); }
Request mkdir(const std::string &path) { return post_request("mkdir", {{"path", path}}); }

Request installs() { return get_request("installs"); }
Request installs_rescan() { return post_request("installs/rescan", {}, kLongTotalMs); }
Request installs_destinations(bool images) {
	return get_request(images ? "installs/destinations?images=1" : "installs/destinations", kLongTotalMs);
}

Request installs_add(const std::string &path, const std::string &destination, bool confirm, bool base_first) {
	FormFields form{{"path", path}};
	add(form, "destination", destination);
	if (confirm)
		form.emplace_back("confirm", "1");
	if (base_first)
		form.emplace_back("base_first", "1");
	return post_request("installs/add", std::move(form), kLongTotalMs);
}

Request installs_cancel(const std::string &path) {
	FormFields form;
	add(form, "path", path);
	return post_request("installs/cancel", std::move(form), kLongTotalMs);
}

Request installs_dismiss(const std::string &path) { return post_request("installs/dismiss", {{"path", path}}, kLongTotalMs); }

// Deleting is asked in two steps and the service does the deleting in the background. The first answer measures the files (and asks
// ShadowMountPlus what it runs), which takes a while on a big game on a USB drive, so it has a time of its own; the second only
// queues the deletion and answers at once.
Request installs_delete_preview(const std::string &path) { return post_request("installs/delete", {{"path", path}, {"preview", "1"}}, kPreviewTotalMs); }
Request installs_delete(const std::string &path, const std::string &token) { return post_request("installs/delete", {{"path", path}, {"token", token}}, kLongTotalMs); }
Request installs_delete_job_preview(int job_id) { return post_request("installs/delete", {{"job", number(job_id)}, {"preview", "1"}}, kPreviewTotalMs); }
Request installs_delete_job(int job_id, const std::string &token) { return post_request("installs/delete", {{"job", number(job_id)}, {"token", token}}, kLongTotalMs); }

Request installs_icon(const std::string &path) {
	Request r = get_request("installs/icon?path=" + encode_component(path), kLongTotalMs);
	r.binary = true;
	return r;
}

Request installs_art(const std::string &path, const std::string &kind) {
	Request r = get_request("installs/art?path=" + encode_component(path) + "&kind=" + encode_component(kind), kLongTotalMs);
	r.binary = true;
	return r;
}

} // namespace api
} // namespace dm
