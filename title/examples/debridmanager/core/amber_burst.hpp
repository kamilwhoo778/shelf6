// The short burst of amber sparks when a provider account is signed in. It is the kit's confetti reduced to one
// palette: strips, dots and stars thrown out of a point, tumbling under gravity and drag, but every colour is a shade
// of amber (the kit's own Confetti has a fixed multi-colour palette and no way to change it). Deterministic for a
// seed, so the preview and the tests see the same burst. With Reduce motion there is none.
#pragma once

#include <cstdint>
#include <vector>

namespace dm {

struct AmberRgb {
	float r, g, b;
};

// heat 0..1: deep amber (#b27a2e) through the accent (#e8b86d) to a hot highlight (#ffdf9e)
AmberRgb amber_shade(float heat);

class AmberBurst {
public:
	enum class Shape : uint8_t { Strip, Dot, Star };

	struct Piece {
		float x = 0, y = 0, vx = 0, vy = 0;
		float angle = 0, spin = 0;     // radians, radians per second
		float flip = 0, flip_speed = 0; // the tumble that fakes the paper turning over
		float size = 0;
		float age = 0, life = 0;
		float heat = 0.5f;
		Shape shape = Shape::Strip;
	};

	static constexpr float kLongest = 2.1f;   // seconds: no piece lives longer
	static constexpr int kPieces = 96;

	// Throws kPieces pieces out of (x, y). reduced: nothing happens.
	void fire(float x, float y, uint32_t seed, bool reduced);
	void update(float dt);
	bool active() const { return !pieces_.empty(); }
	const std::vector<Piece> &pieces() const { return pieces_; }
	// 0..1: how visible a piece is (fades in the last half second)
	static float alpha_of(const Piece &p);

private:
	float random(float low, float high);
	std::vector<Piece> pieces_;
	uint32_t state_ = 1;
};

} // namespace dm
