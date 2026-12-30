/* SPDX-License-Identifier: APSL-2.0 */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "sm8750_pm_policy.h"
#include "sm8750_s2idle_policy.h"

static void
test_pon_known(void)
{
	struct sm8750_pm_wake b;

	/* 1. Missing PON observer (pon_present=false): power and volume-down disarmed. */
	sm8750_pm_wake_arm(&b, SM8750_SRC_POWER | SM8750_SRC_VOLUME_DOWN, false, false, 0u,
	    true, 1u, true, 0u, false, 0u);
	assert(b.src == 0u);

	/* 2. Present PON with failed baseline read (pon_ok=false): stays armed, first good sample sets baseline without waking. */
	sm8750_pm_wake_arm(&b, SM8750_SRC_POWER | SM8750_SRC_VOLUME_DOWN, true, false, 0u,
	    true, 1u, true, 0u, false, 0u);
	assert(!b.pon_known && b.src == (SM8750_SRC_POWER | SM8750_SRC_VOLUME_DOWN));
	assert(sm8750_pm_wake_check(&b, false, 0xc0u, 0u, false, 0u) == 0 && !b.pon_known);
	assert(sm8750_pm_wake_check(&b, true, 0xc0u, 0u, false, 0u) == 0 && b.pon_known);
	assert(sm8750_pm_wake_check(&b, true, 0xc0u, 0u, false, 0u) == 0);
	assert(sm8750_pm_wake_check(&b, true, 0u, 0u, false, 0u) == 0);
	assert(sm8750_pm_wake_check(&b, true, 0x80u, 0u, false, 0u) == SM8750_PM_WAKE_POWER_KEY);
}

/* What one report of the cover does to its line, in ms after its first frame: each frame is an edge, and so may be the release. */
static const uint16_t battery_edges[] = { 0u, SM8750_KBD_RELEASE_MS };
static const uint16_t key_edges[] = { 0u, SM8750_KBD_REPEAT_MS, SM8750_KBD_REPEAT_MS + SM8750_KBD_RELEASE_MS };

static bool
report_wakes(struct sm8750_pm_wake *b, const uint16_t *edges, unsigned count, uint64_t at)
{
	bool woke = false;
	for (unsigned i = 0; i < count && !woke; i++) {
		woke = sm8750_pm_wake_key(b, 1u, at + edges[i]);
	}
	return woke;
}

static void
test_keyboard_wake(void)
{
	struct sm8750_pm_wake b;
	const uint32_t ready = SM8750_TLMM_RAW_STATUS;
	const uint64_t start = 100000u;

	/* A cover that charges reports each percent; its firmware looks once a second. None of the reports wakes. */
	sm8750_pm_wake_arm(&b, SM8750_SRC_KEYBOARD, true, true, 0u, true, 1u, true, ready, false, 0u);
	assert((b.src & SM8750_SRC_KEYBOARD) != 0u);
	for (unsigned i = 0; i < 20; i++) {
		assert(!report_wakes(&b, battery_edges, 2u, start + 1000u * i));
	}
	/* A key does: with its second frame, a few ms late as the SoC leaves its idle state, or early as it was late for the first. */
	for (int late = -10; late <= 10; late++) {
		sm8750_pm_wake_arm(&b, SM8750_SRC_KEYBOARD, true, true, 0u, true, 1u, true, ready, false, 0u);
		assert(!sm8750_pm_wake_key(&b, 1u, start));
		assert(sm8750_pm_wake_key(&b, 1u, start + (uint64_t)(SM8750_KBD_REPEAT_MS + late)));
	}
	/* A key at any moment around a battery report. */
	for (unsigned after = 1; after < 300; after++) {
		sm8750_pm_wake_arm(&b, SM8750_SRC_KEYBOARD, true, true, 0u, true, 1u, true, ready, false, 0u);
		assert(!sm8750_pm_wake_key(&b, 1u, start));
		assert(report_wakes(&b, key_edges, 2u, start + after));
	}
	/* The cover closed during the sleep: its keys touch the screen. */
	sm8750_pm_wake_arm(&b, SM8750_SRC_KEYBOARD, true, true, 0u, true, 1u, true, ready, false, 0u);
	assert(!sm8750_pm_wake_key(&b, 0u, start));
	assert(!sm8750_pm_wake_key(&b, 0u, start + SM8750_KBD_REPEAT_MS));
	/* No source: the driver refused (no cover, or one that did not go to sleep), or the line has no wake interrupt. */
	sm8750_pm_wake_arm(&b, SM8750_SRC_KEYBOARD, true, true, 0u, true, 1u, true, 0u, false, 0u);
	assert(b.src == 0u && !report_wakes(&b, key_edges, 3u, start));
	sm8750_pm_wake_arm(&b, SM8750_SRC_KEYBOARD, true, true, 0u, true, 1u, false, ready, false, 0u);
	assert(b.src == 0u && !report_wakes(&b, key_edges, 3u, start));
}

static void
test_lid_reopen_cancel_and_consume(void)
{
	struct sm8750_cancel c;
	memset(&c, 0, sizeof(c));

	/* 1. Lid sleep reopened while window open cancels EVEN when optional driver veto is off. */
	sm8750_cancel_open(&c, 1u, true, true);
	sm8750_cancel_lid_opened(&c);
	assert(sm8750_cancel_pending(&c));
	assert(strcmp(c.who, "lid") == 0);
	assert(sm8750_cancel_consume(&c, false) && c.window == SM8750_WINDOW_SHUT && c.total == 1u);
	assert(!sm8750_cancel_consume(&c, true) && c.total == 1u);
	sm8750_cancel_close(&c);

	/* 2. Non-lid sleep is NOT cancelled by lid reopen. */
	sm8750_cancel_open(&c, 2u, true, false);
	sm8750_cancel_lid_opened(&c);
	assert(!sm8750_cancel_pending(&c));
	assert(!sm8750_cancel_consume(&c, false) && c.window == SM8750_WINDOW_OPEN);
	assert(!sm8750_cancel_consume(&c, true) && c.window == SM8750_WINDOW_SHUT && c.total == 1u);
	sm8750_cancel_close(&c);

	/* 3. Driver veto during park is consumed only at freeze boundary. */
	sm8750_cancel_open(&c, 3u, true, false);
	assert(!sm8750_cancel_consume(&c, false) && c.window == SM8750_WINDOW_OPEN);
	assert(sm8750_cancel_request(&c, true, "Sm8750Gpu", "busy") == SM8750_CANCEL_TAKEN);
	assert(sm8750_cancel_pending(&c));
	assert(sm8750_cancel_consume(&c, true) && c.window == SM8750_WINDOW_SHUT && c.total == 2u);
	assert(!sm8750_cancel_consume(&c, true) && c.total == 2u);
	sm8750_cancel_close(&c);
}

/* The suspend's RTC alarm: the 10 s feed while the watchdog is on, the final wake of sm8750-sleep-max first if sooner. */
static void
test_rtc_feed_and_final_wake(void)
{
	/* sm8750-sleep-max=60 from second 1000, the watchdog on: feeds at 1010..1050, then the final wake at 1060. */
	assert(sm8750_s2idle_rtc_target(1000u, 1060u, true, 10u) == 1010u);
	assert(sm8750_s2idle_rtc_target(1055u, 1060u, true, 10u) == 1060u);
	assert(sm8750_s2idle_rtc_is_feed(1010u, 1060u, true));
	assert(!sm8750_s2idle_rtc_is_feed(1060u, 1060u, true));
	assert(!sm8750_s2idle_rtc_is_feed(1061u, 1060u, true));
	/* No sm8750-sleep-max (the installed system): feeds only, never a final wake. */
	assert(sm8750_s2idle_rtc_target(1000u, 0u, true, 10u) == 1010u);
	assert(sm8750_s2idle_rtc_is_feed(5000u, 0u, true));
	/* The watchdog off: the final wake only, or nothing to arm. */
	assert(sm8750_s2idle_rtc_target(1000u, 1060u, false, 10u) == 1060u);
	assert(sm8750_s2idle_rtc_target(1000u, 0u, false, 10u) == 0u);
	assert(!sm8750_s2idle_rtc_is_feed(1010u, 1060u, false));
}

/* The USB-C port's status byte: a PC or charger reads 0x29, a dock we supply 0x69, an empty port 0. */
static void
test_usb_power_wake(void)
{
	struct sm8750_pm_wake b;
	const uint32_t src = SM8750_SRC_USB;

	/* A charger comes to an empty port. */
	sm8750_pm_wake_arm(&b, src, true, true, 0u, true, 1u, true, 0u, true, 0u);
	assert(sm8750_pm_wake_check(&b, true, 0u, 0u, true, 0u) == 0);
	assert(sm8750_pm_wake_check(&b, true, 0u, 0u, false, 0x29u) == 0);
	assert(sm8750_pm_wake_check(&b, true, 0u, 0u, true, 0x29u) == SM8750_PM_WAKE_USB);
	/* It was there before: it leaves without a word, and comes back. */
	sm8750_pm_wake_arm(&b, src, true, true, 0u, true, 1u, true, 0u, true, 0x29u);
	assert(sm8750_pm_wake_check(&b, true, 0u, 0u, true, 0x29u) == 0);
	assert(sm8750_pm_wake_check(&b, true, 0u, 0u, true, 0u) == 0);
	assert(sm8750_pm_wake_check(&b, true, 0u, 0u, true, 0x29u) == SM8750_PM_WAKE_USB);
	/* A dock we supply: it is pulled, or a charger on it takes over. */
	sm8750_pm_wake_arm(&b, src, true, true, 0u, true, 1u, true, 0u, true, 0x69u);
	assert(sm8750_pm_wake_check(&b, true, 0u, 0u, true, 0x69u) == 0);
	assert(sm8750_pm_wake_check(&b, true, 0u, 0u, true, 0x60u) == SM8750_PM_WAKE_USB);
	sm8750_pm_wake_arm(&b, src, true, true, 0u, true, 1u, true, 0u, true, 0x69u);
	assert(sm8750_pm_wake_check(&b, true, 0u, 0u, true, 0x29u) == SM8750_PM_WAKE_USB);
	/* No reading before the suspend: not a source. */
	sm8750_pm_wake_arm(&b, src, true, true, 0u, true, 1u, true, 0u, false, 0u);
	assert(sm8750_pm_wake_check(&b, true, 0u, 0u, true, 0x29u) == 0);

	/* A port with nothing in it takes one role after the other, some with the attached bit for a moment: that is no power. */
	static const uint8_t open_port[] = { 0x41u, 0x01u, 0x60u, 0x20u, 0x21u, 0x40u, 0x61u, 0x00u };
	sm8750_pm_wake_arm(&b, src, true, true, 0u, true, 0u, false, 0u, true, open_port[0]);
	for (unsigned i = 0; i < 16; i++) {
		assert(sm8750_pm_wake_check(&b, true, 0u, 0u, true, open_port[i % 8]) == 0);
	}
	assert(sm8750_pm_wake_check(&b, true, 0u, 0u, true, 0x29u) == SM8750_PM_WAKE_USB);
}

/* The hall line: 0 closed, 1 open. */
static void
test_cover_wake(void)
{
	struct sm8750_pm_wake b;

	/* Closed at the start: two open readings in a row. */
	sm8750_pm_wake_arm(&b, SM8750_SRC_LID, true, true, 0u, true, 0u, false, 0u, false, 0u);
	assert(sm8750_pm_wake_check(&b, true, 0u, 1u, false, 0u) == 0);
	assert(sm8750_pm_wake_check(&b, true, 0u, 1u, false, 0u) == SM8750_PM_WAKE_LID);
	/* Open at the start: it stays asleep until the cover has closed and opens again. */
	sm8750_pm_wake_arm(&b, SM8750_SRC_LID, true, true, 0u, true, 1u, false, 0u, false, 0u);
	assert(b.src == SM8750_SRC_LID && !b.closed);
	for (int i = 0; i < 4; i++) {
		assert(sm8750_pm_wake_check(&b, true, 0u, 1u, false, 0u) == 0);
	}
	assert(sm8750_pm_wake_check(&b, true, 0u, 0u, false, 0u) == 0);
	assert(sm8750_pm_wake_check(&b, true, 0u, 1u, false, 0u) == 0);
	assert(sm8750_pm_wake_check(&b, true, 0u, 1u, false, 0u) == SM8750_PM_WAKE_LID);
	/* With the interrupt armed: one that comes as it is armed wakes nothing, closing neither, opening does. */
	sm8750_pm_wake_arm(&b, SM8750_SRC_LID, true, true, 0u, true, 1u, false, 0u, false, 0u);
	assert(!sm8750_pm_wake_cover(&b, 1u));
	assert(!sm8750_pm_wake_cover(&b, 0u));
	assert(sm8750_pm_wake_check(&b, true, 0u, !b.closed, false, 0u) == 0);
	assert(sm8750_pm_wake_cover(&b, 1u));
	/* No hall line: not a source. */
	sm8750_pm_wake_arm(&b, SM8750_SRC_LID, true, true, 0u, false, 0u, false, 0u, false, 0u);
	assert(b.src == 0u);
}

/* A wake scheduled for second 1060 of the calendar, with and without sm8750-sleep-max. */
static void
test_scheduled_wake(void)
{
	assert(sm8750_pm_timer(0u, 1060u, 1000u) == 60u);
	assert(sm8750_pm_timer(30u, 1060u, 1000u) == 30u);
	assert(sm8750_pm_timer(90u, 1060u, 1000u) == 60u);
	/* It has rung, or there is none. */
	assert(sm8750_pm_timer(0u, 1060u, 1060u) == 0u);
	assert(sm8750_pm_timer(30u, 1060u, 2000u) == 30u);
	assert(sm8750_pm_timer(0u, 0u, 1000u) == 0u);
}

int
main(void)
{
	test_scheduled_wake();
	test_cover_wake();
	test_pon_known();
	test_keyboard_wake();
	test_usb_power_wake();
	test_lid_reopen_cancel_and_consume();
	test_rtc_feed_and_final_wake();
	puts("test_pm_wake_and_cancel: OK");
	return 0;
}
