#include "mark_geometry.hpp"

#include <algorithm>
#include <cmath>

namespace dm::mark {

namespace {

constexpr float kPi = 3.14159265358979f;

struct P2 {
	float x, y;
};

// The emblem's pixels (title/art/emblem.png is 1254 square) to model units: the D's centre is the origin
// and 400 pixels are one unit; y points up.
constexpr float kCx = 652.0f, kCy = 594.5f, kPx = 400.0f;
P2 unit(float px, float py) { return {(px - kCx) / kPx, -(py - kCy) / kPx}; }

// ---------- profile: a rounded rectangle, counter-clockwise in (u, v) ----------

struct Profile {
	std::vector<float> pu, pv, nu, nv;
	size_t size() const { return pu.size(); }
	float perimeter = 0.0f;
};

Profile rounded_rect(float hw, float hd, float rc, int segs) {
	Profile p;
	// corner centres counter-clockwise from the upper right, with the angle each arc starts at
	const float cu[4] = {hw - rc, -(hw - rc), -(hw - rc), hw - rc};
	const float cv[4] = {hd - rc, hd - rc, -(hd - rc), -(hd - rc)};
	for (int c = 0; c < 4; c++) {
		for (int s = 0; s <= segs; s++) {
			const float a = (static_cast<float>(c) + static_cast<float>(s) / segs) * kPi * 0.5f;
			const float ca = std::cos(a), sa = std::sin(a);
			p.pu.push_back(cu[c] + rc * ca);
			p.pv.push_back(cv[c] + rc * sa);
			p.nu.push_back(ca);
			p.nv.push_back(sa);
		}
	}
	const size_t n = p.size();
	for (size_t i = 0; i < n; i++) {
		const size_t j = (i + 1) % n;
		p.perimeter += std::hypot(p.pu[j] - p.pu[i], p.pv[j] - p.pv[i]);
	}
	return p;
}

// ---------- paths ----------

void line_to(std::vector<P2> &path, P2 to, float step) {
	const P2 from = path.back();
	const float len = std::hypot(to.x - from.x, to.y - from.y);
	const int n = std::max(1, static_cast<int>(std::ceil(len / step)));
	for (int i = 1; i <= n; i++) {
		const float t = static_cast<float>(i) / n;
		path.push_back({from.x + (to.x - from.x) * t, from.y + (to.y - from.y) * t});
	}
}

// A polyline whose corners are rounded: each inner point is replaced by a quadratic curve that starts
// `fillet` units before it and ends `fillet` units after it
std::vector<P2> rounded_polyline(const std::vector<P2> &pts, float fillet, float step) {
	std::vector<P2> out;
	out.push_back(pts.front());
	for (size_t i = 1; i + 1 < pts.size(); i++) {
		const P2 a = pts[i - 1], b = pts[i], c = pts[i + 1];
		const float la = std::hypot(b.x - a.x, b.y - a.y), lc = std::hypot(c.x - b.x, c.y - b.y);
		const float d = std::min({fillet, la * 0.5f, lc * 0.5f});
		const P2 in = {b.x + (a.x - b.x) / la * d, b.y + (a.y - b.y) / la * d};
		const P2 off = {b.x + (c.x - b.x) / lc * d, b.y + (c.y - b.y) / lc * d};
		line_to(out, in, step);
		const int n = 10;
		for (int k = 1; k <= n; k++) {
			const float t = static_cast<float>(k) / n, u = 1.0f - t;
			out.push_back({u * u * in.x + 2 * u * t * b.x + t * t * off.x, u * u * in.y + 2 * u * t * b.y + t * t * off.y});
		}
	}
	line_to(out, pts.back(), step);
	return out;
}

// ---------- the sweep ----------

void sweep(Mesh &mesh, const std::vector<P2> &path, const Profile &prof, float kind, bool cap_start, bool cap_end) {
	const size_t K = path.size(), N = prof.size();
	const uint32_t base = static_cast<uint32_t>(mesh.vertices.size());
	std::vector<float> length(K, 0.0f);
	for (size_t k = 1; k < K; k++)
		length[k] = length[k - 1] + std::hypot(path[k].x - path[k - 1].x, path[k].y - path[k - 1].y);
	const float total = std::max(length.back(), 1e-6f);

	auto tangent = [&](size_t k) {
		const P2 a = path[k == 0 ? 0 : k - 1], b = path[k + 1 < K ? k + 1 : k];
		const float l = std::max(std::hypot(b.x - a.x, b.y - a.y), 1e-9f);
		return P2{(b.x - a.x) / l, (b.y - a.y) / l};
	};

	for (size_t k = 0; k < K; k++) {
		const P2 t = tangent(k);
		const P2 un = {-t.y, t.x}; // the profile's u axis: to the left of the path
		for (size_t j = 0; j < N; j++) {
			Vertex v{};
			v.px = path[k].x + prof.pu[j] * un.x;
			v.py = path[k].y + prof.pu[j] * un.y;
			v.pz = prof.pv[j];
			v.nx = prof.nu[j] * un.x;
			v.ny = prof.nu[j] * un.y;
			v.nz = prof.nv[j];
			v.u = length[k];
			v.v = prof.perimeter * static_cast<float>(j) / static_cast<float>(N);
			v.kind = kind;
			v.along = length[k] / total;
			mesh.vertices.push_back(v);
			mesh.centre_x.push_back(path[k].x);
			mesh.centre_y.push_back(path[k].y);
		}
	}
	for (size_t k = 0; k + 1 < K; k++) {
		for (size_t j = 0; j < N; j++) {
			const uint32_t a = base + static_cast<uint32_t>(k * N + j), b = base + static_cast<uint32_t>(k * N + (j + 1) % N);
			const uint32_t c = base + static_cast<uint32_t>((k + 1) * N + j), d = base + static_cast<uint32_t>((k + 1) * N + (j + 1) % N);
			mesh.indices.insert(mesh.indices.end(), {a, c, b, b, c, d});
		}
	}

	auto cap = [&](size_t k, float sign) {
		const P2 t = tangent(k);
		const P2 un = {-t.y, t.x};
		const uint32_t first = static_cast<uint32_t>(mesh.vertices.size());
		for (size_t j = 0; j < N; j++) {
			Vertex v{};
			v.px = path[k].x + prof.pu[j] * un.x;
			v.py = path[k].y + prof.pu[j] * un.y;
			v.pz = prof.pv[j];
			v.nx = sign * t.x;
			v.ny = sign * t.y;
			v.nz = 0.0f;
			v.u = length[k];
			v.v = prof.pu[j] + 4.0f;
			v.kind = kind;
			v.along = length[k] / total;
			mesh.vertices.push_back(v);
			mesh.centre_x.push_back(path[k].x);
			mesh.centre_y.push_back(path[k].y);
		}
		Vertex centre{};
		centre.px = path[k].x;
		centre.py = path[k].y;
		centre.nx = sign * t.x;
		centre.ny = sign * t.y;
		centre.u = length[k];
		centre.v = 4.0f;
		centre.kind = kind;
		centre.along = length[k] / total;
		const uint32_t c = static_cast<uint32_t>(mesh.vertices.size());
		mesh.vertices.push_back(centre);
		mesh.centre_x.push_back(path[k].x);
		mesh.centre_y.push_back(path[k].y);
		for (size_t j = 0; j < N; j++)
			mesh.indices.insert(mesh.indices.end(), {c, first + static_cast<uint32_t>(j), first + static_cast<uint32_t>((j + 1) % N)});
	};
	if (cap_start)
		cap(0, -1.0f);
	if (cap_end)
		cap(K - 1, 1.0f);
}

float smooth(float a, float b, float x) {
	const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
	return t * t * (3.0f - 2.0f * t);
}

} // namespace

float wrap_angle(float a) {
	a = std::fmod(a + kPi, 2.0f * kPi);
	if (a < 0.0f)
		a += 2.0f * kPi;
	return a - kPi;
}

Model build_model() {
	Model m;
	const float step = 0.02f;

	// The D: a stroke 111 px wide along the top bar, a half ellipse and the bottom bar, open to the left
	{
		const P2 left_top = unit(290, 267.5f), right_top = unit(680, 267.5f), right_bot = unit(680, 921.5f), left_bot = unit(290, 921.5f);
		const float rx = 275.0f / kPx, ry = 327.0f / kPx;
		const P2 centre = unit(680, 594.5f);
		std::vector<P2> path{left_top};
		line_to(path, right_top, step);
		const int n = 90;
		for (int i = 1; i < n; i++) {
			const float a = kPi * 0.5f - kPi * static_cast<float>(i) / n; // from the top, clockwise through the right
			path.push_back({centre.x + rx * std::cos(a), centre.y + ry * std::sin(a)});
		}
		path.push_back(right_bot);
		line_to(path, left_bot, step);
		const Profile prof = rounded_rect(111.0f / kPx * 0.5f, 0.095f, 0.042f, 5);
		sweep(m.body, path, prof, 0.0f, true, true);
	}

	// The strands: 86 px wide, a little shallower than the D
	const float half = 86.0f / kPx * 0.5f;
	const Profile strand = rounded_rect(half, 0.074f, 0.036f, 5);
	const P2 bar_start = unit(290, 594.5f);
	const P2 bar_end = unit(900, 594.5f);
	m.strand_start_x = bar_start.x;
	m.merge_start_x = unit(448.5f, 0).x;
	m.merge_end_x = unit(590, 0).x;
	m.bar_end_x = bar_end.x;
	m.bar_y = bar_start.y;
	const float fillet = 62.0f / kPx;
	// upper strand
	{
		std::vector<P2> pts{unit(290, 453), unit(448.5f, 453), unit(590, 594.5f), unit(700, 594.5f)};
		sweep(m.strands[0], rounded_polyline(pts, fillet, step), strand, 1.0f, true, false);
	}
	// the middle strand, which goes on as the merged bar into the D's inner wall
	{
		std::vector<P2> pts{bar_start, bar_end};
		sweep(m.strands[1], rounded_polyline(pts, fillet, step), strand, 1.0f, true, false);
	}
	// lower strand
	{
		std::vector<P2> pts{unit(290, 736), unit(448.5f, 736), unit(590, 594.5f), unit(700, 594.5f)};
		sweep(m.strands[2], rounded_polyline(pts, fillet, step), strand, 1.0f, true, false);
	}
	return m;
}

const Model &model() {
	static const Model instance = build_model();
	return instance;
}

void pose_strand(const Model &m, int index, const Pose &pose, Vertex *out) {
	const Mesh &flat = m.strands[static_cast<size_t>(index)];
	const float spread = pose.spread;
	constexpr float kTwist = 1.9f;  // radians a strand turns per unit of length before it merges
	constexpr float kHalfPi = 1.57079633f;
	for (size_t i = 0; i < flat.vertices.size(); i++) {
		Vertex v = flat.vertices[i];
		if (spread > 0.0f) {
			const float cx = flat.centre_x[i], cy = flat.centre_y[i];
			const float apart = 1.0f - smooth(m.merge_start_x, m.merge_end_x, cx); // 1 while the strands are apart
			const float w = spread * apart;                                       // how far this ring has left the emblem
			// the ring's centre swings out to the orbit's radius and round the bar's axis; the ribbon turns with it,
			// its wide face along the circle, so the three strands wrap the axis like a braid
			const float r = cy * (1.0f - w) + pose.radius * w;
			const float alpha = pose.angle[index] * w + kTwist * (m.merge_start_x - cx) * w;
			const float beta = alpha + kHalfPi * w;
			const float dy = v.py - cy, dz = v.pz;
			const float cb = std::cos(beta), sb = std::sin(beta);
			v.py = r * std::cos(alpha) + dy * cb - dz * sb;
			v.pz = r * std::sin(alpha) + dy * sb + dz * cb;
			const float ny = v.ny * cb - v.nz * sb, nz = v.ny * sb + v.nz * cb;
			v.ny = ny;
			v.nz = nz;
		}
		out[i] = v;
	}
}

// ---------- the animation ----------

namespace {
float approach(float value, float target, float rate, float dt) {
	return target + (value - target) * std::exp(-rate * dt);
}
float smoother(float t) {
	t = std::clamp(t, 0.0f, 1.0f);
	return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);
}
} // namespace

void MarkAnim::update(float dt, bool connected, bool failed, bool reduced) {
	time_ += dt;
	yaw_ = reduced ? 0.26f : 0.30f * std::sin(time_ * 0.55f + 0.6f);
	if (reduced) {
		// No motion: the strands rest where they are, and a connection snaps to the emblem
		if (connected) {
			converge_ = 1.0f;
			state_ = MarkState::Done;
			glow_ = 1.0f;
		} else {
			glow_ = failed ? 0.3f : 0.7f;
			state_ = failed ? MarkState::Stalled : MarkState::Orbiting;
		}
		return;
	}
	if (connected || froze_) {
		if (!froze_) {
			for (int i = 0; i < 3; i++)
				frozen_[i] = wrap_angle(static_cast<float>(i) * 2.0943951f + theta_);
			froze_ = true;
			state_ = MarkState::Converging;
		}
		converge_ = std::min(1.0f, converge_ + dt / kConvergeSeconds);
		glow_ = approach(glow_, 1.0f, 3.0f, dt);
		if (converge_ >= 1.0f)
			state_ = MarkState::Done;
		return;
	}
	if (failed) {
		speed_ = approach(speed_, 0.0f, 2.2f, dt);
		glow_ = approach(glow_, 0.3f, 2.0f, dt);
		state_ = MarkState::Stalled;
	} else {
		speed_ = approach(speed_, 1.0f, 2.0f, dt);
		glow_ = approach(glow_, 0.72f, 2.0f, dt);
		state_ = MarkState::Orbiting;
	}
	theta_ += kOrbitSpeed * speed_ * dt;
}

Pose MarkAnim::pose() const {
	Pose p;
	for (int i = 0; i < 3; i++)
		p.angle[i] = froze_ ? frozen_[i] : wrap_angle(static_cast<float>(i) * 2.0943951f + theta_);
	p.spread = froze_ || state_ == MarkState::Done ? 1.0f - smoother(converge_) : 1.0f;
	return p;
}

} // namespace dm::mark
