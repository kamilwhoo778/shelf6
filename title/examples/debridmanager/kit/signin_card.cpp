// Debrid Manager - the sign-in card. See signin_card.hpp.
//
// Layout: a 1160 x 620 glass card centred on the content area's screen position.
//   left    the QR plate, 400 x 400, light with the code in dark modules and a quiet zone of at least four modules
//   right   the heading, one line of what to do, the address, "and enter this code", the code in mono on a plate,
//           the waiting line with its dots, the buttons
// On success the card turns into a still page: a check mark in an amber disc, "Signed in", the account, Done.
#include "signin_card.hpp"

#include "light_draw.hpp"
#include "theme.hpp"
#include "ui_util.hpp"

#include <algorithm>
#include <cmath>

namespace dm::ui {

using hui::gfx::Align;
using hui::gfx::Color;
using hui::gfx::DrawList;
using hui::gfx::mix;
using hui::gfx::Rect;
using hui::ui::ButtonKind;
using hui::ui::Look;
using hui::ui::Painter;
using namespace util;

namespace {

constexpr float kCardW = 1160.0f, kCardH = 620.0f;
constexpr float kPlate = 400.0f;
constexpr float kPi = 3.14159265f;
constexpr float kScanPeriod = 3.4f;   // seconds for the amber line to cross the code

const Color kPaper{0.965f, 0.953f, 0.925f, 1.0f};
const Color kInk{0.063f, 0.067f, 0.082f, 1.0f};

} // namespace

Rect SigninCard::card_rect() { return {(kScreenW - kCardW) / 2.0f, 190.0f, kCardW, kCardH}; }
Rect SigninCard::plate_rect() {
	const Rect c = card_rect();
	return {c.x + 64.0f, c.y + (c.h - kPlate) / 2.0f, kPlate, kPlate};
}
Rect SigninCard::button_rect(int index, int) {
	const Rect c = card_rect();
	const float w = 230.0f, h = 64.0f, gap = 20.0f, y = c.y + c.h - 52.0f - h;
	return {c.x + 548.0f + static_cast<float>(index) * (w + gap), y, w, h};
}

int SigninCard::button_count(SigninPhase phase) {
	switch (phase) {
	case SigninPhase::Failed: return 2;
	default: return 1;
	}
}

const char *SigninCard::button_label(SigninPhase phase, int index) {
	switch (phase) {
	case SigninPhase::Success: return "Done";
	case SigninPhase::Failed: return index == 0 ? "Try again" : "Close";
	default: return "Cancel";
	}
}

void SigninCard::open(SectionId provider) {
	open_ = true;
	provider_ = provider;
	phase_ = SigninPhase::Idle;
	scan_ = 0.0f;
	success_t_ = 0.0f;
	phase_age_ = 0.0f;
	burst_ = AmberBurst();
	qr_text_.clear();
	qr_ = QrCode();
}

void SigninCard::celebrate() {
	success_t_ = context_.reduced_motion ? 1.0f : 0.0f;
	const Rect c = card_rect();
	burst_.fire(c.cx(), c.y + 190.0f, ++seeds_ * 2654435761u + 17u, context_.reduced_motion);
}

void SigninCard::update(float dt, const SigninView &view) {
	const bool reduced = context_.reduced_motion;
	amount_.step(open_, dt, reduced);   // debrid-manager: Polish P2 (core/motion.hpp)
	if (view.phase != phase_) {
		phase_ = view.phase;
		phase_age_ = 0.0f;
		if (phase_ == SigninPhase::Success && success_t_ <= 0.0f)
			success_t_ = reduced ? 1.0f : 0.0f;
	}
	phase_age_ += dt;
	if (!reduced)
		scan_ += dt;
	if (phase_ == SigninPhase::Success)
		success_t_ = reduced ? 1.0f : std::min(1.0f, success_t_ + dt / 0.7f);
	burst_.update(dt);
	// the code for the address, once per address
	std::string text = view.address;
	if (!text.empty() && text.compare(0, 4, "http") != 0)
		text = "https://" + text;
	if (text.empty())
		text = "https://" + device_site(provider_);
	if (open_ && (phase_ == SigninPhase::Waiting) && text != qr_text_) {
		qr_text_ = text;
		qr_ = make_qr(qr_text_);
	}
}

void SigninCard::draw_qr(DrawList &list, const Rect &plate) const {
	list.shadow({plate.x, plate.y + 6.0f, plate.w, plate.h}, 26.0f, 26.0f, Color{0.0f, 0.0f, 0.0f, 0.32f});
	list.rounded_rect(plate, 26.0f, kPaper);
	if (!qr_.ok())
		return;
	const int modules = qr_.size + 2 * kQuietModules;
	const int px = std::max(1, static_cast<int>(plate.w) / modules);   // whole pixels: crisp edges
	const float side = static_cast<float>(px * qr_.size);
	const float ox = std::floor(plate.cx() - side / 2.0f), oy = std::floor(plate.cy() - side / 2.0f);
	for (int y = 0; y < qr_.size; y++) {
		int x = 0;
		while (x < qr_.size) {
			if (!qr_.dark(x, y)) {
				x++;
				continue;
			}
			int run = 1;
			while (x + run < qr_.size && qr_.dark(x + run, y))
				run++;
			list.rounded_rect({ox + static_cast<float>(x * px), oy + static_cast<float>(y * px), static_cast<float>(run * px), static_cast<float>(px)}, 0.0f, kInk);
			x += run;
		}
	}
	// four amber corners, outside the code
	const Tokens &k = tokens();
	const float o = 16.0f, len = 40.0f, t = 4.0f;
	const Color amber = k.accent;
	const float l = plate.x - o, r = plate.x + plate.w + o, tp = plate.y - o, b = plate.y + plate.h + o;
	list.line(l, tp, l + len, tp, t, amber);
	list.line(l, tp, l, tp + len, t, amber);
	list.line(r, tp, r - len, tp, t, amber);
	list.line(r, tp, r, tp + len, t, amber);
	list.line(l, b, l + len, b, t, amber);
	list.line(l, b, l, b - len, t, amber);
	list.line(r, b, r - len, b, t, amber);
	list.line(r, b, r, b - len, t, amber);
	// the scan line: slow, thin and soft, so the code stays readable under it. None under Reduce motion.
	if (!context_.reduced_motion) {
		const float u = std::fmod(scan_, kScanPeriod) / kScanPeriod;
		const float y = plate.y + 8.0f + (plate.h - 16.0f) * u;
		const float fade = std::sin(u * kPi);
		list.push_clip(plate);
		list.gradient_rect({plate.x, y - 46.0f, plate.w, 46.0f}, 0.0f, amber.with_alpha(0.0f), amber.with_alpha(0.20f * fade));
		list.rounded_rect({plate.x, y - 1.5f, plate.w, 3.0f}, 1.5f, amber.with_alpha(0.62f * fade));
		list.pop_clip();
	}
}

void SigninCard::draw_dots(DrawList &list, float x, float cy, float time) const {
	const Tokens &k = tokens();
	for (int i = 0; i < 3; i++) {
		float pulse = 0.8f;
		if (!context_.reduced_motion)
			pulse = 0.5f + 0.5f * std::sin(time * 4.2f - static_cast<float>(i) * 0.95f);
		const float r = 5.0f + 2.5f * pulse;
		list.circle(x + static_cast<float>(i) * 26.0f, cy, r, k.accent.with_alpha(0.35f + 0.65f * pulse));
	}
}

void SigninCard::draw_check(DrawList &list, float cx, float cy, float radius, float t) const {
	const Tokens &k = tokens();
	list.circle(cx, cy, radius, k.accent.with_alpha(0.14f));
	list.shadow({cx - radius, cy - radius + 6.0f, radius * 2.0f, radius * 2.0f}, radius, 34.0f, k.accent.with_alpha(0.22f));
	const float ring = std::clamp(t * 1.7f, 0.0f, 1.0f);
	if (ring >= 0.999f)
		list.ring(cx, cy, radius, 6.0f, k.accent);
	else if (ring > 0.0f)
		list.arc(cx, cy, radius, 6.0f, 0.0f, 2.0f * kPi * ring, k.accent);
	const float s = radius / 84.0f;
	const float ax = cx - 34.0f * s, ay = cy + 2.0f * s, bx = cx - 10.0f * s, by = cy + 28.0f * s, ex = cx + 38.0f * s, ey = cy - 26.0f * s;
	const float p = std::clamp((t - 0.35f) / 0.65f, 0.0f, 1.0f);
	const float first = std::min(1.0f, p / 0.4f), second = std::clamp((p - 0.4f) / 0.6f, 0.0f, 1.0f);
	const float th = 12.0f * s;
	if (first > 0.0f) {
		list.line(ax, ay, ax + (bx - ax) * first, ay + (by - ay) * first, th, k.accent);
		list.circle(ax, ay, th / 2.0f, k.accent);
	}
	if (second > 0.0f) {
		list.line(bx, by, bx + (ex - bx) * second, by + (ey - by) * second, th, k.accent);
		list.circle(bx, by, th / 2.0f, k.accent);
		list.circle(bx + (ex - bx) * second, by + (ey - by) * second, th / 2.0f, k.accent);
	}
}

void SigninCard::draw_burst(DrawList &list) const {
	// The words and the button keep their own space: a piece fades out as it nears the text block (a 270 px half width and the
	// height from the headline to the button, plus an 90 px skirt), so the burst frames the moment without covering anything.
	const Rect C = card_rect();
	const float keep_x = C.cx(), keep_hw = 270.0f, keep_top = C.y + 296.0f, keep_bottom = C.y + C.h - 36.0f, skirt = 90.0f;
	for (const AmberBurst::Piece &p : burst_.pieces()) {
		const AmberRgb c = amber_shade(p.heat);
		const float dx = std::max(std::fabs(p.x - keep_x) - keep_hw, 0.0f);
		const float dy = std::max(std::max(keep_top - p.y, p.y - keep_bottom), 0.0f);
		const float away = smooth01(std::sqrt(dx * dx + dy * dy) / skirt);
		const float alpha = AmberBurst::alpha_of(p) * away;
		if (alpha < 0.01f)
			continue;
		const Color color{c.r, c.g, c.b, alpha};
		switch (p.shape) {
		case AmberBurst::Shape::Strip: {
			const float w = std::max(1.5f, p.size * 0.5f * std::fabs(std::cos(p.flip)));
			const float h = p.size * 1.7f;
			list.rotated_rect({p.x - w / 2.0f, p.y - h / 2.0f, w, h}, std::min(2.0f, w / 2.0f), p.angle, color);
			break;
		}
		case AmberBurst::Shape::Dot: list.circle(p.x, p.y, p.size * 0.36f, color); break;
		case AmberBurst::Shape::Star: list.star(p.x, p.y, p.size * 0.7f, color); break;
		}
	}
}

void SigninCard::draw(const SectionDraw &d, const SigninView &view, const Account &account, int focus) const {
	if (!visible())
		return;
	const Tokens &k = tokens();
	const float a = util::shown(amount_);
	DrawList &list = d.overlay;
	veil(list, a);
	const Rect C = card_rect();
	util::push_panel(list, C, a, context_.reduced_motion);
	Painter paint(list, context_.fonts, context_.glass_theme, d.glass_texture);
	glass_panel(list, paint, context_.glass_theme, C, kGlassCover);
	util::panel_content(list, a);   // the backing leads, the content follows

	const std::string title = account.title.empty() ? std::string(section_label(provider_)) : account.title;
	const SigninPhase phase = view.phase;
	const int count = button_count(phase);

	if (phase == SigninPhase::Success) {
		draw_burst(d.overlay); // behind the words, so the confetti never covers them
		draw_check(list, C.cx(), C.y + 190.0f, 84.0f, success_t_);
		hui::ui::text(list, context_.fonts.display, "Signed in to " + title, C.cx(), C.y + 340.0f, 44.0f, k.text, Align::center);
		std::string line = account.name.empty() ? std::string("Your ") + title + " account is ready." : "Signed in as " + account.name;
		hui::ui::text(list, context_.fonts.regular, fitted(context_.fonts.regular, line, 28.0f, C.w - 160.0f), C.cx(), C.y + 394.0f, 28.0f, k.muted, Align::center);
		if (!account.detail.empty() && account.signed_in)
			hui::ui::text(list, context_.fonts.regular, fitted(context_.fonts.regular, account.detail, 26.0f, C.w - 160.0f), C.cx(), C.y + 436.0f, 26.0f, k.muted,
			              Align::center);
		const Rect b{C.cx() - 115.0f, C.y + C.h - 52.0f - 64.0f, 230.0f, 64.0f};
		lit_button(list, paint, b, "Done", ButtonKind::primary, Look{focus == 0 ? 1.0f : 0.0f, 0.0f, false});
		list.pop_transform();
		list.pop_opacity();
		return;
	}

	// ---- the code, on its light plate ----
	const Rect plate = plate_rect();
	if (phase == SigninPhase::Waiting) {
		draw_qr(list, plate);
	} else {
		list.rounded_rect(plate, 26.0f, kPaper.with_alpha(phase == SigninPhase::Failed ? 0.10f : 0.16f));
		list.bordered_rect(plate, 26.0f, Color{0, 0, 0, 0}, 2.0f, k.line);
		if (phase == SigninPhase::Starting)
			draw_dots(list, plate.cx() - 26.0f, plate.cy(), scan_);
	}

	// ---- the right column ----
	const float x = C.x + 548.0f, w = C.w - 548.0f - 64.0f;
	if (phase == SigninPhase::Failed) {
		hui::ui::text(list, context_.fonts.display, "Could not sign in", x, C.y + 92.0f, 40.0f, k.danger);
		const std::string why = view.message.empty() ? std::string("The service could not finish signing in. Try again in a moment.") : view.message;
		hui::ui::paragraph(list, context_.fonts.regular, why, x, C.y + 150.0f, 28.0f, w, 40.0f, k.muted, 5);
	} else {
		hui::ui::text(list, context_.fonts.display, fitted(context_.fonts.display, "Sign in to " + title, 40.0f, w), x, C.y + 92.0f, 40.0f, k.text);
		if (phase == SigninPhase::Waiting) {
			hui::ui::text(list, context_.fonts.regular, "Scan the code with your phone, or open", x, C.y + 150.0f, 26.0f, k.muted);
			const std::string address = view.address.empty() ? device_site(provider_) : display_address(view.address);
			hui::ui::text(list, context_.fonts.semibold, fitted(context_.fonts.semibold, address, 30.0f, w), x, C.y + 196.0f, 30.0f, k.text);
			hui::ui::text(list, context_.fonts.regular, "and enter this code:", x, C.y + 244.0f, 26.0f, k.muted);
			const Rect box{x, C.y + 268.0f, w, 112.0f};
			list.rounded_rect(box, 22.0f, k.raised);
			list.bordered_rect(box, 22.0f, Color{0, 0, 0, 0}, 1.5f, k.accent.with_alpha(0.55f));
			const std::string code = view.user_code;
			float size = 70.0f;
			while (size > 40.0f && context_.fonts.mono.measure(code, size, 5.0f) > box.w - 40.0f)
				size -= 4.0f;
			hui::ui::text(list, context_.fonts.mono, code, box.cx(), baseline(box.cy(), size), size, k.accent, Align::center, 5.0f);
			hui::ui::text(list, context_.fonts.semibold, "Waiting for you to approve it", x, C.y + 440.0f, 26.0f, k.muted);
			draw_dots(list, x + context_.fonts.semibold.measure("Waiting for you to approve it", 26.0f) + 30.0f, C.y + 432.0f, scan_);
		} else {
			hui::ui::text(list, context_.fonts.regular, "Asking " + title + " for a code", x, C.y + 150.0f, 26.0f, k.muted);
			draw_dots(list, x + 4.0f, C.y + 206.0f, scan_);
		}
	}
	for (int i = 0; i < count; i++) {
		const bool primary = phase == SigninPhase::Failed && i == 0;
		lit_button(list, paint, button_rect(i, count), button_label(phase, i), primary ? ButtonKind::primary : ButtonKind::secondary, Look{focus == i ? 1.0f : 0.0f, 0.0f, false});
	}
	list.pop_transform();
	list.pop_opacity();
	draw_burst(d.overlay);
}

} // namespace dm::ui
