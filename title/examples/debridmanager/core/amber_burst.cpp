#include "amber_burst.hpp"

#include <algorithm>
#include <cmath>

namespace dm {

namespace {
constexpr float kPi = 3.14159265f;
constexpr float kGravity = 760.0f;
constexpr float kDrag = 2.2f;

float lerp(float a, float b, float t) { return a + (b - a) * t; }
} // namespace

AmberRgb amber_shade(float heat) {
	heat = std::clamp(heat, 0.0f, 1.0f);
	// #b27a2e -> #e8b86d -> #ffdf9e
	const AmberRgb deep{0xb2 / 255.0f, 0x7a / 255.0f, 0x2e / 255.0f};
	const AmberRgb mid{0xe8 / 255.0f, 0xb8 / 255.0f, 0x6d / 255.0f};
	const AmberRgb hot{0xff / 255.0f, 0xdf / 255.0f, 0x9e / 255.0f};
	if (heat < 0.5f) {
		const float t = heat / 0.5f;
		return {lerp(deep.r, mid.r, t), lerp(deep.g, mid.g, t), lerp(deep.b, mid.b, t)};
	}
	const float t = (heat - 0.5f) / 0.5f;
	return {lerp(mid.r, hot.r, t), lerp(mid.g, hot.g, t), lerp(mid.b, hot.b, t)};
}

float AmberBurst::random(float low, float high) {
	// xorshift32, as the kit's confetti does: cheap and deterministic
	state_ ^= state_ << 13;
	state_ ^= state_ >> 17;
	state_ ^= state_ << 5;
	return low + (high - low) * static_cast<float>(state_ & 0xffffff) / 16777215.0f;
}

void AmberBurst::fire(float x, float y, uint32_t seed, bool reduced) {
	if (reduced)
		return;
	state_ = seed == 0 ? 0x9e3779b9u : seed;
	for (int i = 0; i < kPieces; i++) {
		Piece p;
		p.x = x + random(-30.0f, 30.0f);
		p.y = y + random(-30.0f, 30.0f);
		// out of the centre in every direction, a little more upward
		const float angle = random(0.0f, 2.0f * kPi);
		const float speed = random(420.0f, 1250.0f);
		p.vx = std::cos(angle) * speed;
		p.vy = std::sin(angle) * speed - 260.0f;
		p.angle = random(0.0f, 2.0f * kPi);
		p.spin = random(-10.0f, 10.0f);
		p.flip = random(0.0f, 2.0f * kPi);
		p.flip_speed = random(5.0f, 13.0f);
		p.size = random(9.0f, 17.0f);
		p.life = random(1.2f, kLongest);
		const float pick = random(0.0f, 1.0f);
		p.shape = pick < 0.62f ? Shape::Strip : (pick < 0.86f ? Shape::Dot : Shape::Star);
		p.heat = random(0.0f, 1.0f);
		pieces_.push_back(p);
	}
}

void AmberBurst::update(float dt) {
	const float damping = std::exp(-kDrag * dt);
	for (Piece &p : pieces_) {
		p.vy += kGravity * dt;
		p.vx *= damping;
		p.vy *= damping;
		p.x += (p.vx + std::sin(p.flip) * 30.0f) * dt;
		p.y += p.vy * dt;
		p.angle += p.spin * dt;
		p.flip += p.flip_speed * dt;
		p.age += dt;
	}
	pieces_.erase(std::remove_if(pieces_.begin(), pieces_.end(), [](const Piece &p) { return p.age >= p.life; }), pieces_.end());
}

float AmberBurst::alpha_of(const Piece &p) { return std::clamp((p.life - p.age) / 0.5f, 0.0f, 1.0f); }

} // namespace dm
