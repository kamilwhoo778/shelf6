// The Install section's pictures: the icon0 of a package or game folder and the pic1/pic0 art of a game folder, fetched through the
// service (installs/icon, installs/art), decoded off the UI thread, made smaller for the screen and uploaded as textures. No GPU
// here: the uploading goes through a TextureHost the program provides (the kit's renderer on the console and in the Mac preview, a
// fake in the host tests).
//
// Pictures are cached by path and revision (the item's icon_revision): a new revision fetches again, and the old picture is freed.
// At most two requests are in flight (the worker answers the screens' requests one at a time, so more would only queue
// behind each other), and the cache keeps a bounded number of textures.
//
// A picture that cannot be had is not asked for again every few seconds: one that is too large to fetch (over 16 MiB), too
// large to decode (art over 4096 x 4096, an icon over 1024 x 1024) or not a PNG stays absent for good (until its revision
// changes); one the service refused is asked for again after 5 minutes; only a service that did not answer at all is asked
// again after 20 seconds.
#pragma once

#include "pngdecode.hpp"
#include "results.hpp"

#include <cstdint>
#include <future>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace dm {

// What the cache needs from the GPU
class TextureHost {
public:
	virtual ~TextureHost() = default;
	virtual std::uint32_t create(int width, int height, const std::uint8_t *rgba) = 0;
	virtual void destroy(std::uint32_t texture) = 0;
};

struct Picture {
	std::uint32_t texture = 0;  // 0: nothing to draw (yet, or ever)
	int width = 0, height = 0;
	bool loading = false;       // on its way
};

// Box-filters `image` down by the smallest whole factor that makes it fit max_width x max_height (a picture that fits is kept)
Image downscale_box(const Image &image, int max_width, int max_height);

class ImageCache {
public:
	static constexpr int kMaxInFlight = 2;
	static constexpr int kMaxTextures = 72;
	static constexpr int kMaxArt = 3;
	static constexpr int kMaxUploadsPerFrame = 2;
	static constexpr int kIconMax = 256;                 // icons are drawn at about 140 px
	static constexpr int kArtMaxWidth = 960, kArtMaxHeight = 540;
	static constexpr int kArtMaxDecode = 4096;          // a bigger picture is refused from its header, not decoded
	static constexpr int kIconMaxDecode = 1024;
	static constexpr float kRetryUnreachableS = 20.0f;  // the service did not answer
	static constexpr float kRetryRefusedS = 300.0f;     // it answered with an error

	ImageCache(ResultRouter &router, TextureHost *host) : router_(router), host_(host) {}
	~ImageCache();
	ImageCache(const ImageCache &) = delete;
	ImageCache &operator=(const ImageCache &) = delete;

	// The icon of a package or game folder; `revision` is the item's icon_revision (a change fetches it again)
	Picture icon(const std::string &path, const std::string &revision);
	// The art of a game folder: pic1, else pic0
	Picture art(const std::string &path);
	// A Browse poster shares the texture budget. The loader reads and decodes it off the UI thread.
	Picture poster(const std::string &id, std::function<Image()> load, bool large = false);

	// Once a frame: finishes decodes, uploads (a couple a frame), frees what has not been asked for in a while, retries failures
	void update(float dt);

	size_t textures() const;
	int in_flight() const;

private:
	struct Decoded {
		bool ok = false;
		bool retry = false;
		Image image;
	};
	struct Entry {
		enum class St { Fetching, Decoding, Ready, Absent, Failed } state = St::Fetching;
		std::string path, revision;
		bool art = false;
		int attempt = 0;                 // art: 0 pic1, 1 pic0
		std::future<Decoded> decode;
		std::uint32_t texture = 0;
		int width = 0, height = 0;
		std::uint64_t used = 0;
		float retry_in = 0.0f;
	};

	Picture get(bool art, const std::string &path, const std::string &revision);
	void fetch(const std::string &key, Entry &entry);
	void release(Entry &entry);
	static std::string key_of(bool art, const std::string &path);

	ResultRouter &router_;
	TextureHost *host_;
	std::map<std::string, Entry> entries_;
	std::uint64_t frame_ = 1;
};

} // namespace dm
