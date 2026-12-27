// The calls the service answers, as the 1.x web UI used them (and src/api.c answers them), as typed requests.
// api::* builds a Request (no network); call() runs one over a Transport and returns the parsed JSON plus
// an error text in plain language. The worker thread is the only caller.
#pragma once

#include "http.hpp"
#include "json.hpp"

#include <cstdint>
#include <memory>
#include <string>

namespace dm {

struct Request {
	bool post = false;
	std::string path; // after /api/, with the query for a GET: "list?kind=torrents&limit=50"
	FormFields form;  // a POST's fields
	int total_ms = kDefaultTotalMs;
	// debrid-manager: Task 10b. The answer is a file (an icon, a picture), not JSON: Reply::body holds its bytes
	bool binary = false;
	bool own_lane = false;   // a sign-in: sent at once, not behind the slow requests that ask a provider (see Worker::lane_loop)
};

struct Reply {
	bool ok = false;        // the call worked: a 2xx answer whose JSON does not say ok:false or success:false
	int status = 0;         // the HTTP status, 0 when nothing answered
	json::Value json;       // the answer's JSON (null when it was not JSON)
	std::string error;      // plain language, empty when ok
	bool nospace = false;   // download: the folder cannot hold it (json has need and free)
	bool unreachable = false; // no answer at all (as opposed to an answer that says no)
	bool too_large = false;   // the answer was bigger than the title reads (a picture over 16 MiB); it was answered, not lost
	std::string body;       // debrid-manager: Task 10b. A binary request's bytes (ok: a 2xx answer); empty otherwise
};

// What goes over the wire. LoopbackTransport talks to 127.0.0.1:port; the tests bring their own.
class Transport {
public:
	virtual ~Transport() = default;
	virtual HttpResponse get(const std::string &path, int total_ms) = 0;
	virtual HttpResponse post_form(const std::string &path, const FormFields &form, int total_ms) = 0;
};

class LoopbackTransport : public Transport {
public:
	explicit LoopbackTransport(int port) : port_(port) {}
	HttpResponse get(const std::string &path, int total_ms) override;
	HttpResponse post_form(const std::string &path, const FormFields &form, int total_ms) override;
	int port() const { return port_; }

private:
	int port_;
};

// Reads an answer the way the web page did: errors come from error (when ok is false) or detail, else "HTTP n".
Reply interpret(const HttpResponse &response);
// debrid-manager: Task 10b. A file answer (Request::binary): ok for a non-empty 2xx, the bytes in Reply::body
Reply interpret_file(const HttpResponse &response);
Reply call(Transport &transport, const Request &request);

class Client {
public:
	explicit Client(Transport &transport) : transport_(transport) {}
	Reply call(const Request &request) { return dm::call(transport_, request); }

private:
	Transport &transport_;
};

// ---------- the request builders ----------

struct DownloadSpec {
	std::string kind;     // torrents, webdl, usenet (TorBox), rd, pm, url ...
	std::string id;       // TorBox item id
	std::string file_id;  // TorBox file id, empty for the whole item
	std::string folder;   // where it goes (always sent)
	std::string subdir;
	std::string name;
	std::string url;      // a direct link (Real-Debrid, Premiumize, AllDebrid, any URL)
	int64_t size = 0;     // bytes, when known (the space check uses it)
};

// A TorBox item installs by id and file_id; the others by url. name is shown in the queue.
struct InstallSpec {
	std::string kind;
	std::string url;
	std::string id;
	std::string file_id;
	std::string name;
	std::string accept;   // the codes of the questions the player said yes to, "older,space"
};

// A setting left at -1 (or an empty folder) is not sent and stays as it is.
struct SettingsChange {
	std::string folder;
	int unpack = -1;
	int delete_archives = -1;  // the "delete" field
	int parallel = -1;
	int connections = -1;
	int auto_remove_completed = -1;
	int date_order = -1;
	// debrid-manager: Task 10b. Installing finished downloads (the service's auto_install and delete_after_install)
	int auto_install = -1;
	int delete_after_install = -1;
};

namespace api {

Request health();
Request status();
Request update_check(bool fresh);  // GET update[?fresh=1]
Request update_install();          // POST update
// The title's own update (Task 9): GET title/update[?fresh=1 asks GitLab again | ?cached=1 never does], POST title/update starts it
Request title_update_info(bool fresh, bool cached);
Request title_update_start();
Request list(const std::string &kind, int limit, int offset, bool fresh);  // TorBox: torrents, webdl, usenet
Request rd_torrents(int page, int limit);
Request rd_downloads(int page, int limit);
Request rd_info(const std::string &id);
Request ad_magnets(int page, int limit);
Request ad_links(int page, int limit);
Request ad_info(const std::string &id);
Request ad_files(const std::string &id);
Request pm_folder(const std::string &id = std::string());  // empty: the cloud's root
Request pm_transfers();
Request pm_search(const std::string &query);
// Live search: GET search?q=&platform=&provider=&fresh=[0|1] (parse the answer with search::parse_reply)
Request search(const std::string &query, const std::string &platform, const std::string &provider, bool fresh);
// POST search/add: provider, hash, magnet, name, cached, action: add, or open to get the item itself back (also download and install)
Request search_add(const std::string &provider, const std::string &hash, const std::string &magnet, const std::string &name, bool cached,
                   const std::string &action);
Request browse_hoster(const std::string &provider, const std::string &url, bool cache = false);
Request web_status(const std::string &id);
Request pm_unlock(const std::string &url);
Request jobs();
Request job_action(const std::string &action, int id);     // pause, resume, cancel, remove, clear
Request job_password(int id, const std::string &password);
Request job_move(int id, const std::string &folder);
Request download(const DownloadSpec &spec);
Request install_image(const DownloadSpec &spec);
Request install(const InstallSpec &spec);
Request install_check(const InstallSpec &spec);   // POST install/check: what the package is, what to ask, why not. Installs nothing
Request install_answer(const std::string &id, bool go);   // to the questions of an install that asks at its turn: install it, or take it off the list
Request stream(const std::string &kind, const std::string &url);
Request streams();
Request stream_remove(const std::string &id, bool force);
Request streams_clear();   // POST stream/clear: the installed ones leave the list
Request signin_status(const std::string &provider);
Request signin_start(const std::string &provider);
Request signin_cancel(const std::string &provider);
Request logout(const std::string &provider);
Request settings();
Request settings_change(const SettingsChange &change);
// Room for downloads about to be queued. need: their bytes, archive: how many of those are archives (unpacked too, so they
// need room twice), files: how many files (each takes part of a cluster more), largest: the biggest one (FAT32 holds under 4 GiB),
// drives: also say which other drives hold them (the same accounting). Fields that are 0 are not sent.
Request space(const std::string &folder, int64_t need, int64_t archive, int64_t files = 0, int64_t largest = 0, bool drives = false);
Request dirs(const std::string &path);
Request mkdir(const std::string &path);

// debrid-manager: Task 10b. Installing finished downloads (src/smp.c, docs/TECHNICAL.md "Installs")
Request installs();                                  // GET installs: the items, the queue, what ShadowMountPlus can do
Request installs_rescan();                           // POST installs/rescan: list the downloads again
Request installs_destinations(bool images = false);                     // GET installs/destinations: the drives and their free space
Request installs_add(const std::string &path, const std::string &destination, bool confirm, bool base_first);
Request installs_cancel(const std::string &path);    // empty path: everything
Request installs_dismiss(const std::string &path);   // POST installs/dismiss: take it off the list (its files are never touched)
// POST installs/delete, in two steps (the service's contract, docs/TECHNICAL.md): first ask what deleting the downloaded files of one
// Install item (its package, game folder or image) would take (preview=1: the paths, the number of files, the bytes on disk, the downloads
// that go with it, and a token that fingerprints exactly that); then, once the user said yes, ask for it with the token. The service
// refuses when what it would take has changed since (409 changed), and otherwise queues the deletion at once (202 with an id): the result
// comes in the list the title polls anyway ("deletes" in GET installs). Nothing is uninstalled.
Request installs_delete_preview(const std::string &path);
Request installs_delete(const std::string &path, const std::string &token);
// The same for everything one finished download left (its files, archives included, and the downloads that share its folder)
Request installs_delete_job_preview(int job_id);
Request installs_delete_job(int job_id, const std::string &token);
Request installs_icon(const std::string &path);      // binary: the icon0 picture
Request installs_art(const std::string &path, const std::string &kind);  // binary: pic0 or pic1 of a game folder

} // namespace api
} // namespace dm
