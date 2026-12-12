// The startup mark's geometry and animation: finite, closed, shaped like the emblem, and deterministic.
#include "check.hpp"
#include "mark_geometry.hpp"

#include <cmath>

using namespace dm::mark;

static bool finite_unit(const Vertex &v) {
	const float n = std::sqrt(v.nx * v.nx + v.ny * v.ny + v.nz * v.nz);
	return std::isfinite(v.px) && std::isfinite(v.py) && std::isfinite(v.pz) && std::fabs(n - 1.0f) < 1e-3f;
}

TEST(model_is_sound) {
	const Model &m = model();
	CHECK(!m.body.vertices.empty());
	CHECK_EQ(m.body.indices.size() % 3, size_t(0));
	CHECK_EQ(m.body.centre_x.size(), m.body.vertices.size());
	for (const Mesh *mesh : {&m.body, &m.strands[0], &m.strands[1], &m.strands[2]}) {
		CHECK(!mesh->vertices.empty());
		CHECK_EQ(mesh->indices.size() % 3, size_t(0));
		bool unit = true, inside = true;
		for (const Vertex &v : mesh->vertices)
			if (!finite_unit(v))
				unit = false;
		for (uint32_t i : mesh->indices)
			if (i >= mesh->vertices.size())
				inside = false;
		CHECK(unit);
		CHECK(inside);
		CHECK_EQ(mesh->centre_y.size(), mesh->vertices.size());
	}
}

TEST(emblem_proportions) {
	const Model &m = model();
	float minx = 1e9f, maxx = -1e9f, miny = 1e9f, maxy = -1e9f;
	for (const Vertex &v : m.body.vertices) {
		minx = std::min(minx, v.px);
		maxx = std::max(maxx, v.px);
		miny = std::min(miny, v.py);
		maxy = std::max(maxy, v.py);
	}
	// the D is 725 px wide and 765 px tall in the emblem; 400 px are a unit
	CHECK(std::fabs((maxx - minx) - 725.0f / 400.0f) < 0.03f);
	CHECK(std::fabs((maxy - miny) - 765.0f / 400.0f) < 0.03f);
	CHECK(std::fabs((maxx + minx)) < 0.03f); // centred
	// the strands start at the D's left edge and the bar ends inside its wall
	float sminx = 1e9f, bar_max = -1e9f;
	for (const Mesh &s : m.strands)
		for (const Vertex &v : s.vertices)
			sminx = std::min(sminx, v.px);
	for (const Vertex &v : m.strands[1].vertices)
		bar_max = std::max(bar_max, v.px);
	CHECK(std::fabs(sminx - minx) < 0.02f);
	CHECK(bar_max < maxx && bar_max > maxx - 0.6f);
	// the upper strand sits above the axis, the lower one below, at their left ends
	float up = -1e9f, down = 1e9f;
	for (const Vertex &v : m.strands[0].vertices)
		if (v.px < m.merge_start_x)
			up = std::max(up, v.py);
	for (const Vertex &v : m.strands[2].vertices)
		if (v.px < m.merge_start_x)
			down = std::min(down, v.py);
	CHECK(up > 0.2f && down < -0.2f);
}

TEST(flat_pose_equals_the_model) {
	const Model &m = model();
	Pose flat;
	flat.spread = 0.0f;
	for (int i = 0; i < 3; i++) {
		std::vector<Vertex> out(m.strands[i].vertices.size());
		pose_strand(m, i, flat, out.data());
		bool same = true;
		for (size_t k = 0; k < out.size(); k++)
			if (out[k].px != m.strands[i].vertices[k].px || out[k].py != m.strands[i].vertices[k].py || out[k].pz != m.strands[i].vertices[k].pz)
				same = false;
		CHECK(same);
	}
}

TEST(orbit_pose_leaves_the_axis_and_stays_finite) {
	const Model &m = model();
	Pose orbit;
	orbit.spread = 1.0f;
	orbit.angle[0] = 0.3f;
	orbit.angle[1] = 2.4f;
	orbit.angle[2] = -1.8f;
	float depth = 0.0f;
	for (int i = 0; i < 3; i++) {
		std::vector<Vertex> out(m.strands[i].vertices.size());
		pose_strand(m, i, orbit, out.data());
		bool ok = true;
		for (const Vertex &v : out) {
			if (!finite_unit(v))
				ok = false;
			depth = std::max(depth, std::fabs(v.pz));
		}
		CHECK(ok);
		// the merged end (x past the merge) has not moved
		for (size_t k = 0; k < out.size(); k++)
			if (m.strands[i].centre_x[k] > m.merge_end_x + 1e-4f) {
				CHECK(std::fabs(out[k].py - m.strands[i].vertices[k].py) < 1e-4f);
				CHECK(std::fabs(out[k].pz - m.strands[i].vertices[k].pz) < 1e-4f);
				break;
			}
	}
	CHECK(depth > 0.3f); // they swing well out of the plane
}

// Two ribbons collide when their centre lines come within a ribbon's width (0.215) in y and its depth (0.15) in z
// of each other. Wherever the strands are apart in the emblem, they must stay clear of each other at every phase of
// the circling and every stage of the convergence.
TEST(circling_strands_never_cross_each_others_bodies) {
	const Model &m = model();
	int checked = 0;
	for (int step = 0; step < 72; step++) {
		for (float spread : {1.0f, 0.75f, 0.5f, 0.25f, 0.1f}) {
			Pose pose;
			pose.spread = spread;
			const float theta = 6.2831853f * static_cast<float>(step) / 72.0f;
			for (int i = 0; i < 3; i++)
				pose.angle[i] = wrap_angle(theta + static_cast<float>(i) * 2.0943951f);
			for (float x = m.strand_start_x; x < m.merge_end_x + 0.1f; x += 0.01f) {
				float y[3], z[3], flat_y[3];
				Pose flat;
				for (int i = 0; i < 3; i++) {
					strand_centre(m, i, pose, x, y[i], z[i]);
					float fz;
					strand_centre(m, i, flat, x, flat_y[i], fz);
				}
				for (int a = 0; a < 3; a++)
					for (int b = a + 1; b < 3; b++) {
						if (std::fabs(flat_y[a] - flat_y[b]) < 0.23f)
							continue; // already touching in the emblem: the circling is faded out there
						checked++;
						const bool crossing = std::fabs(y[a] - y[b]) < 0.215f && std::fabs(z[a] - z[b]) < 0.15f;
						CHECK(!crossing);
					}
			}
		}
	}
	CHECK(checked > 1000);
}

TEST(a_converged_mark_is_exactly_the_emblem) {
	const Model &m = model();
	Pose done; // spread 0, whatever the phase
	done.angle[0] = 1.1f;
	done.angle[1] = -2.0f;
	done.angle[2] = 0.4f;
	for (int i = 0; i < 3; i++) {
		std::vector<Vertex> out(m.strands[i].vertices.size());
		pose_strand(m, i, done, out.data());
		bool same = true;
		for (size_t k = 0; k < out.size(); k++)
			if (out[k].py != m.strands[i].vertices[k].py || out[k].pz != m.strands[i].vertices[k].pz)
				same = false;
		CHECK(same);
		// every strand is flat in the D's plane
		for (const Vertex &v : m.strands[i].vertices)
			CHECK(std::fabs(v.pz) < 0.08f);
	}
}

TEST(wrap_angle_stays_in_range) {
	for (float a = -30.0f; a < 30.0f; a += 0.37f) {
		const float w = wrap_angle(a);
		CHECK(w > -3.1416f && w <= 3.1416f);
		CHECK(std::fabs(std::sin(w) - std::sin(a)) < 1e-3f);
	}
}

TEST(animation_orbits_converges_and_is_deterministic) {
	MarkAnim a, b;
	for (int i = 0; i < 120; i++) {
		a.update(1.0f / 60.0f, false, false, false);
		b.update(1.0f / 60.0f, false, false, false);
	}
	CHECK(a.state() == MarkState::Orbiting);
	CHECK(a.pose().spread == 1.0f);
	CHECK(a.pose().angle[0] == b.pose().angle[0]);
	CHECK(a.converged() == 0.0f);
	const float before = a.pose().angle[0];
	a.update(1.0f / 60.0f, false, false, false);
	CHECK(a.pose().angle[0] != before); // it moves
	// the service answers: the strands converge over about a second, from the angle they had
	const float start_angle = a.pose().angle[1];
	a.update(1.0f / 60.0f, true, false, false);
	CHECK(a.state() == MarkState::Converging);
	CHECK(std::fabs(a.pose().angle[1] - start_angle) < 0.2f); // no jump
	for (int i = 0; i < 30; i++)
		a.update(1.0f / 60.0f, true, false, false);
	CHECK(a.state() == MarkState::Converging);
	const float mid = a.pose().spread;
	CHECK(mid > 0.0f && mid < 1.0f);
	for (int i = 0; i < 60; i++)
		a.update(1.0f / 60.0f, true, false, false);
	CHECK(a.state() == MarkState::Done);
	CHECK(a.pose().spread == 0.0f);
	CHECK(a.glow() > 0.95f);
	// once converged it stays so even if the answer drops
	a.update(1.0f / 60.0f, false, true, false);
	CHECK(a.state() == MarkState::Done);
}

TEST(animation_stalls_on_failure_and_recovers) {
	MarkAnim a;
	for (int i = 0; i < 60; i++)
		a.update(1.0f / 60.0f, false, false, false);
	for (int i = 0; i < 300; i++)
		a.update(1.0f / 60.0f, false, true, false);
	CHECK(a.state() == MarkState::Stalled);
	CHECK(a.glow() < 0.4f);
	const float rest = a.pose().angle[0];
	a.update(1.0f / 60.0f, false, true, false);
	CHECK(std::fabs(a.pose().angle[0] - rest) < 0.01f); // it has stopped
	a.update(1.0f / 60.0f, false, false, false);
	CHECK(a.state() == MarkState::Orbiting); // Try again
}

TEST(reduced_motion_holds_still) {
	MarkAnim a;
	for (int i = 0; i < 100; i++)
		a.update(1.0f / 60.0f, false, false, true);
	const Pose p0 = a.pose();
	for (int i = 0; i < 100; i++)
		a.update(1.0f / 60.0f, false, false, true);
	CHECK(a.pose().angle[0] == p0.angle[0]);
	CHECK(a.yaw() == 0.26f);
	// a connection snaps to the emblem
	a.update(1.0f / 60.0f, true, false, true);
	CHECK(a.state() == MarkState::Done);
	CHECK(a.pose().spread == 0.0f);
}

TEST_MAIN()
