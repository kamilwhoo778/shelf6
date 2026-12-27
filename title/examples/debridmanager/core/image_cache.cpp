#include "image_cache.hpp"

#include "client.hpp"

#include <algorithm>
#include <chrono>

namespace dm {

Image downscale_box(const Image &image, int max_width, int max_height) {
	if (image.width <= 0 || image.height <= 0 || max_width <= 0 || max_height <= 0)
		return image;
	const int fw = (image.width + max_width - 1) / max_width;
	const int fh = (image.height + max_height - 1) / max_height;
	const int f = std::max(fw, fh);
	if (f <= 1)
		return image;
	Image out;
	out.width = std::max(1, image.width / f);
	out.height = std::max(1, image.height / f);
	out.rgba.assign(static_cast<size_t>(out.width) * static_cast<size_t>(out.height) * 4, 0);
	for (int y = 0; y < out.height; y++) {
		for (int x = 0; x < out.width; x++) {
			uint64_t r = 0, g = 0, b = 0, a = 0;
			int n = 0;
			for (int dy = 0; dy < f; dy++) {
				const int sy = y * f + dy;
				if (sy >= image.height)
					break;
				for (int dx = 0; dx < f; dx++) {
					const int sx = x * f + dx;
					if (sx >= image.width)
						break;
					const uint8_t *p = &image.rgba[(static_cast<size_t>(sy) * static_cast<size_t>(image.width) + static_cast<size_t>(sx)) * 4];
					// premultiplied, so a transparent edge does not bleed its colour in
					r += static_cast<uint64_t>(p[0]) * p[3];
					g += static_cast<uint64_t>(p[1]) * p[3];
					b += static_cast<uint64_t>(p[2]) * p[3];
					a += p[3];
					n++;
				}
			}
			uint8_t *q = &out.rgba[(static_cast<size_t>(y) * static_cast<size_t>(out.width) + static_cast<size_t>(x)) * 4];
			if (a > 0) {
				q[0] = static_cast<uint8_t>(r / a);
				q[1] = static_cast<uint8_t>(g / a);
				q[2] = static_cast<uint8_t>(b / a);
			}
			q[3] = n > 0 ? static_cast<uint8_t>(a / static_cast<uint64_t>(n)) : 0;
		}
	}
	return out;
}

ImageCache::~ImageCache() {
	for (auto &e : entries_)
		release(e.second);
}

std::string ImageCache::key_of(bool art, const std::string &path) { return (art ? "art|" : "icon|") + path; }

void ImageCache::release(Entry &entry) {
	if (entry.state == Entry::St::Decoding && entry.decode.valid())
		entry.decode.wait();   // the thread owns the bytes it decodes: let it finish
	if (entry.texture && host_)
		host_->destroy(entry.texture);
	entry.texture = 0;
}

void ImageCache::fetch(const std::string &key, Entry &entry) {
	entry.state = Entry::St::Fetching;
	const bool art = entry.art;
	const std::string path = entry.path, revision = entry.revision;
	const int attempt = entry.attempt;
	const Request request = art ? api::installs_art(path, attempt == 0 ? "pic1" : "pic0") : api::installs_icon(path);
	router_.submit(request, [this, key, art, path, revision, attempt](const ActionResult &result) {
		auto it = entries_.find(key);
		if (it == entries_.end() || it->second.revision != revision || it->second.attempt != attempt)
			return;   // freed, or asked for again with another revision, meanwhile
		Entry &e = it->second;
		if (!result.reply.ok) {
			if (result.reply.status == 404) {
				if (art && attempt == 0) {   // no pic1: try pic0
					e.attempt = 1;
					fetch(key, e);
					return;
				}
				e.state = Entry::St::Absent;
			} else if (result.reply.too_large) {
				// pic0 and pic1 of a 4K title are often over 16 MiB: asking again would only read the file again
				if (art && attempt == 0) {
					e.attempt = 1;
					fetch(key, e);   // the other picture may be smaller
					return;
				}
				e.state = Entry::St::Absent;
			} else if (result.reply.unreachable) {
				e.state = Entry::St::Failed;
				e.retry_in = kRetryUnreachableS;
			} else {
				e.state = Entry::St::Failed;   // the service answered with an error: not every few seconds
				e.retry_in = kRetryRefusedS;
			}
			return;
		}
		e.state = Entry::St::Decoding;
		const int max_w = art ? kArtMaxWidth : kIconMax, max_h = art ? kArtMaxHeight : kIconMax;
		const int max_decode = art ? kArtMaxDecode : kIconMaxDecode;
		e.decode = std::async(std::launch::async, [body = result.reply.body, max_w, max_h, max_decode]() {
			Decoded d;
			Image image;
			if (decode_png(reinterpret_cast<const uint8_t *>(body.data()), body.size(), image, nullptr, max_decode)) {
				d.image = downscale_box(image, max_w, max_h);
				d.ok = true;
			}
			return d;
		});
	});
}

Picture ImageCache::get(bool art, const std::string &path, const std::string &revision) {
	Picture p;
	if (path.empty())
		return p;
	const std::string key = key_of(art, path);
	auto it = entries_.find(key);
	if (it != entries_.end() && it->second.revision != revision) {
		release(it->second);
		entries_.erase(it);
		it = entries_.end();
	}
	if (it == entries_.end()) {
		if (in_flight() >= kMaxInFlight) {
			p.loading = true;
			return p;
		}
		Entry fresh;
		fresh.path = path;
		fresh.revision = revision;
		fresh.art = art;
		fresh.used = frame_;
		it = entries_.emplace(key, std::move(fresh)).first;
		fetch(key, it->second);
	}
	Entry &e = it->second;
	e.used = frame_;
	p.texture = e.texture;
	p.width = e.width;
	p.height = e.height;
	p.loading = e.state == Entry::St::Fetching || e.state == Entry::St::Decoding;
	return p;
}

Picture ImageCache::icon(const std::string &path, const std::string &revision) { return get(false, path, revision); }
Picture ImageCache::art(const std::string &path) { return get(true, path, std::string()); }

Picture ImageCache::poster(const std::string &id, std::function<Image()> load, bool large) {
	if (id.empty()) return {};
	const auto key = "poster|" + id;
	auto it = entries_.find(key);
	if (it == entries_.end()) {
		if (in_flight() >= kMaxInFlight) return {0, 0, 0, true};
		it = entries_.try_emplace(key).first;
		auto &e = it->second;
		e.art = large;
		e.state = Entry::St::Decoding;
		e.decode = std::async(std::launch::async, [load = std::move(load)] {
			Decoded d;
			d.image = load();
			d.ok = !d.image.rgba.empty();
			d.retry = !d.ok;
			return d;
		});
	}
	auto &e = it->second;
	e.used = frame_;
	return {e.texture, e.width, e.height, e.state == Entry::St::Decoding};
}

int ImageCache::in_flight() const {
	int n = 0;
	for (const auto &e : entries_)
		if (e.second.state == Entry::St::Fetching || e.second.state == Entry::St::Decoding)
			n++;
	return n;
}

size_t ImageCache::textures() const {
	size_t n = 0;
	for (const auto &e : entries_)
		if (e.second.texture)
			n++;
	return n;
}

void ImageCache::update(float dt) {
	frame_++;
	int uploads = 0;
	for (auto it = entries_.begin(); it != entries_.end();) {
		Entry &e = it->second;
		if (e.state == Entry::St::Decoding && e.decode.valid() && uploads < kMaxUploadsPerFrame &&
		    e.decode.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
			Decoded d = e.decode.get();
			if (d.ok && host_) {
				e.texture = host_->create(d.image.width, d.image.height, d.image.rgba.data());
				e.width = d.image.width;
				e.height = d.image.height;
				e.state = e.texture ? Entry::St::Ready : Entry::St::Absent;
				uploads++;
			} else if (d.retry) {
				e.state = Entry::St::Failed;
				e.retry_in = kRetryRefusedS;
			} else {
				e.state = Entry::St::Absent;   // not a PNG we can read: the card keeps its glyph
			}
		}
		if (e.state == Entry::St::Failed) {
			e.retry_in -= dt;
			if (e.retry_in <= 0.0f) {
				it = entries_.erase(it);   // asked for again the next time it is on screen
				continue;
			}
		}
		++it;
	}
	// A bounded number of textures: the ones asked for longest ago go first. Art is big (about 2 MB each): only a few stay.
	const auto evict_oldest = [&](bool art_only) {
		auto oldest = entries_.end();
		for (auto it = entries_.begin(); it != entries_.end(); ++it)
			if (it->second.texture && (!art_only || it->second.art) && it->second.used + 1 < frame_ && (oldest == entries_.end() || it->second.used < oldest->second.used))
				oldest = it;
		if (oldest == entries_.end())
			return false;
		release(oldest->second);
		entries_.erase(oldest);
		return true;
	};
	const auto art_textures = [&]() {
		size_t n = 0;
		for (const auto &e : entries_)
			if (e.second.texture && e.second.art)
				n++;
		return n;
	};
	while (art_textures() > static_cast<size_t>(kMaxArt) && evict_oldest(true)) {
	}
	while (textures() > static_cast<size_t>(kMaxTextures) && evict_oldest(false)) {
	}
}

} // namespace dm
