// The startup mark as geometry: a D of graphite and three amber strands that merge into one bar inside it
// (the shape of title/art/emblem.png), each swept along a path with a rounded-rectangle profile, so every
// edge is bevelled and every normal is smooth. The strands can be posed in an orbit around the bar's axis
// and eased back into the flat emblem. No GPU and no kit: the renderer (kit/mark3d.cpp) uploads the
// vertices; title/tests/test_mark.cpp checks the shapes and the animation.
#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace dm::mark {

// What the vertex shader reads (kit/mark3d.cpp declares the same layout)
struct Vertex {
	float px, py, pz;  // position, in emblem units (the D is about 1.8 wide and 1.9 tall, centred)
	float nx, ny, nz;  // unit normal
	float u, v;        // u: distance along the path, v: distance around the profile (both in units)
	float kind;        // 0 the graphite D, 1 an amber strand
	float along;       // 0..1 along the path, from its left end
};
static_assert(sizeof(Vertex) == 10 * sizeof(float), "the pipeline's vertex input assumes ten floats");

struct Mesh {
	std::vector<Vertex> vertices;
	std::vector<uint32_t> indices;
	// Per vertex, for posing: where its ring's centre line sits (x, y) in the flat emblem
	std::vector<float> centre_x;
	std::vector<float> centre_y;
};

struct Model {
	Mesh body;                    // the D
	std::array<Mesh, 3> strands;  // upper, middle, lower (the middle one continues as the merged bar)
	float strand_start_x = 0.0f;  // where the strands' left ends are
	float merge_start_x = 0.0f;   // where the outer strands begin to bend toward the bar
	float merge_end_x = 0.0f;     // where all three have become one
	float bar_end_x = 0.0f;       // where the bar ends, a little inside the D's inner wall
	float orbit_fade_start_x = 0.0f; // the circling dies out between these two (before the strands touch)
	float orbit_fade_end_x = 0.0f;
	float bar_y = 0.0f;
};

// One model for the whole process (building it takes a few milliseconds)
const Model &model();
Model build_model();

// How the strands sit this frame
struct Pose {
	float angle[3] = {0, 0, 0};  // where each strand is on its circle (radians); a third of a turn apart
	float spread = 0.0f;         // 0 flat (the emblem) .. 1 fully circling; scales the circle
};

// The circle's size (model units) and how fast its phase lags along a strand (radians per unit of length)
constexpr float kOrbitAmpY = 0.05f;
constexpr float kOrbitAmpZ = 0.45f;
constexpr float kOrbitWave = 4.5f;

// Where strand `index`'s centre line is at x in `pose` (y up, z toward the viewer); for the tests and the checks
// that two strands never cross each other's bodies
void strand_centre(const Model &m, int index, const Pose &pose, float cx, float &y, float &z);

// Writes the vertices of strand `index` (0..2) in `pose` to out (flat.vertices.size() of them, where flat is
// m.strands[index]). With spread 0 they equal the flat model exactly.
void pose_strand(const Model &m, int index, const Pose &pose, Vertex *out);

// ---------- the startup animation ----------

enum class MarkState { Orbiting, Converging, Done, Stalled };

// Drives the pose from the service's state. Time moves only through update().
class MarkAnim {
public:
	// Called once a frame. `connected`: the service answers; `failed`: it will not start; `reduced`: no motion.
	void update(float dt, bool connected, bool failed, bool reduced);

	MarkState state() const { return state_; }
	Pose pose() const;
	// 0..1: how bright the strands burn (dim while stalled, full once connected)
	float glow() const { return glow_; }
	// 0..1: how far the strands have converged (1 = the emblem)
	float converged() const { return converge_; }
	// Seconds since the first update
	float time() const { return time_; }
	// A slow turn of the whole mark so its depth reads; 0 when reduced
	float yaw() const { return yaw_; }

	static constexpr float kConvergeSeconds = 1.1f;
	static constexpr float kOrbitSpeed = 1.7f; // radians per second

private:
	MarkState state_ = MarkState::Orbiting;
	float time_ = 0.0f;
	float theta_ = 0.0f;
	float speed_ = 1.0f;     // 0..1 of kOrbitSpeed
	float converge_ = 0.0f;  // 0..1
	float glow_ = 0.55f;
	float yaw_ = 0.0f;
	float droop_ = 0.0f;     // 0..1: how far the circling has settled while stalled
	float frozen_[3] = {0, 0, 0};
	bool froze_ = false;
};

// Wraps an angle into (-pi, pi]
float wrap_angle(float a);

} // namespace dm::mark
