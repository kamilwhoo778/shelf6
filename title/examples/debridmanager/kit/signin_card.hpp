// Debrid Manager - the sign-in card (debrid-manager: Task 8): a frosted glass card with the QR code of the verification
// address, the code to type in a large mono face, the address, a slow amber scan line over the code and a waiting
// animation; on success an amber-only burst of sparks and a check mark. Under Reduce motion the scan line stays away, the
// dots rest and the success shows as a still check mark with no sparks.
//
// The card only draws. The Settings section starts and cancels the sign-in (core/signin.hpp), takes the pad, and tells the
// card when the account came in.
#pragma once

#include "../core/accounts.hpp"
#include "../core/amber_burst.hpp"
#include "../core/qr.hpp"
#include "../core/signin.hpp"
#include "section.hpp"

#include <string>

namespace dm::ui {

class SigninCard {
public:
	explicit SigninCard(SectionContext &context) : context_(context) {}

	void open(SectionId provider);
	// The card goes (it slides away over a moment)
	void close() { open_ = false; }
	bool is_open() const { return open_; }
	bool visible() const { return open_ || amount_ > 0.02f; }
	float shown() const { return amount_; }   // 0..1, for the section beneath to fade back while the glass is up
	SectionId provider() const { return provider_; }

	// Once a frame with what the flow says
	void update(float dt, const SigninView &view);
	// The account came in: the check mark draws itself and the sparks fly (none under Reduce motion)
	void celebrate();

	// The buttons the phase offers, left to right: Waiting and Starting: Cancel. Failed: Try again, Close. Success: Done.
	static int button_count(SigninPhase phase);
	static const char *button_label(SigninPhase phase, int index);

	void draw(const SectionDraw &draw, const SigninView &view, const Account &account, int focus) const;

	static hui::gfx::Rect card_rect();
	// The QR plate and the largest square of modules it can hold: the tests and the preview read these
	static hui::gfx::Rect plate_rect();

private:
	static hui::gfx::Rect button_rect(int index, int count);   // (count is for a layout that centres a lone button)
	void draw_qr(hui::gfx::DrawList &list, const hui::gfx::Rect &plate) const;
	void draw_check(hui::gfx::DrawList &list, float cx, float cy, float radius, float t) const;
	void draw_dots(hui::gfx::DrawList &list, float x, float cy, float time) const;
	void draw_burst(hui::gfx::DrawList &list) const;

	SectionContext &context_;
	bool open_ = false;
	float amount_ = 0.0f;
	SectionId provider_ = SectionId::TorBox;
	SigninPhase phase_ = SigninPhase::Idle;
	float scan_ = 0.0f;       // seconds the scan line has run
	float success_t_ = 0.0f;  // 0..1: the check mark drawn
	float phase_age_ = 0.0f;  // seconds in the current phase
	AmberBurst burst_;
	uint32_t seeds_ = 0;
	std::string qr_text_;
	QrCode qr_;
};

} // namespace dm::ui
