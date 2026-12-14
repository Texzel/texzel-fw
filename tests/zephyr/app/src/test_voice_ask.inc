/* press patterns, cues, the listen and cue commands (docs/voice-ask-protocol.md). Included at the end of test_app.c, so it shares capture_rig, segments_of and the
 * message helpers. The simulated board counts every cue (ports/zephyr/sim/mf_sim_board.c) and the simulated microphone plays speech, as in test_05. The recorder of these tests is
 * enrolled (enroll_rig), so the voice commands are signed by the server key as on a recorder in use; the other roles are in the host tests (tests/test_sec.c). */

#include "mf_cue.h"

static void press_ms(uint32_t down_ms, uint32_t up_ms)
{
	mf_sim_button_set(true);
	run_ms(down_ms);
	mf_sim_button_set(false);
	run_ms(up_ms);
}


/* The memo lane segment of this test: the one whose action is `action` and whose thread is `thread` ("" for none). */
static bool memo_with(const char *action, const char *thread, mf_seg_t *out)
{
	static mf_seg_t all[256];
	int n = mf_store_list(mf_app_store(app), all, 256);
	bool found = false;

	for (int i = 0; i < n; i++) {
		if (all[i].klass == MF_CLASS_INSTRUCTION && !(all[i].flags & MF_SEGF_DROPPED) && strcmp(all[i].voice.action, action) == 0 && strcmp(all[i].voice.thread_id, thread) == 0) {
			*out = all[i];
			found = true;
		}
	}
	if (!found) {
		for (int i = 0; i < n; i++) {
			TC_PRINT("seg rec %u seq %u lane %u class %u flags %x press %u action [%s] thread [%s]\n", all[i].rec, all[i].seq, all[i].lane, all[i].klass, all[i].flags, all[i].voice.press, all[i].voice.action, all[i].voice.thread_id);
		}
	}
	return found;
}

ZTEST(mf_app, test_35_a_double_press_is_an_ask_and_the_advertisement_says_a_capture_runs)
{
	unsigned int ask = mf_sim_cues(MF_CUE_ASK_START), memo = mf_sim_cues(MF_CUE_MEMO_START), end = mf_sim_cues(MF_CUE_END_OF_TURN);
	uint8_t mfg[MF_ADV_MFG_LEN];
	mf_seg_t m;

	enroll_rig();
	mf_sim_audio_quiet(false);                                /* test_23 left the microphone quiet */
	mf_sim_ble_set_bonded(true);                              /* a bonded recorder advertises what it holds; an unbonded one says nothing */
	run_ms(1500);                                             /* the detector learns the room (the clip is already playing) */
	mf_app_events(app);
	press_ms(100, 150);                                       /* two presses 250 ms apart: inside the 400 ms tap window */
	press_ms(100, 400);
	zassert_equal(mf_sim_cues(MF_CUE_ASK_START), ask + 1, "the Ask start cue played once");
	zassert_equal(mf_sim_cues(MF_CUE_MEMO_START), memo, "and the Memo start cue did not");
	zassert_true(mf_app_dev(app)->capturing, "the recorder says a capture runs");
	zassert_equal(mf_sim_ble_mfg(mfg, sizeof(mfg)), MF_ADV_MFG_LEN);
	zassert_equal(mfg[6], MF_ADV_RANK_CAPTURING, "the rank byte of the advertisement says so, got %02x %02x %02x %02x %02x %02x %02x", mfg[0], mfg[1], mfg[2], mfg[3], mfg[4], mfg[5], mfg[6]);
	run_ms(2500);                                             /* the owner speaks */
	press_ms(100, 300);                                       /* a press after the pattern ends the turn */
	{
		uint32_t evs = mf_app_events(app);

		zassert_true(evs & MF_EV_MEMO_KEPT, "the Ask is kept, events %x", evs);
	}
	zassert_false(mf_app_dev(app)->capturing);
	zassert_equal(mf_sim_cues(MF_CUE_END_OF_TURN), end + 1, "a relay holds the device, so the turn ends with the End of turn cue");
	zassert_true(memo_with("ask", "", &m));
	zassert_equal(m.voice.press, MF_PRESS_DOUBLE);
	zassert_str_equal(m.voice.action, "ask");
	zassert_equal(m.voice.nmarks, 1, "the cue is marked in the segment, for the server to cut");
	drain();
	send_cmd("{\"cmd\":\"offer\",\"reason\":\"manual\",\"start\":0,\"tag\":35}");
	drain();
	zassert_true(any_msg_has("\"action\":\"ask\"") && any_msg_has("\"press\":\"double\"") && any_msg_has("\"cue_marks\":[{\"at_ms\":"), "the offer carries the fields");
}

ZTEST(mf_app, test_36_the_listen_command_opens_the_microphone_for_one_turn_with_no_cue_and_the_turn_carries_its_thread)
{
	unsigned int ask = mf_sim_cues(MF_CUE_ASK_START), memo = mf_sim_cues(MF_CUE_MEMO_START), end = mf_sim_cues(MF_CUE_END_OF_TURN);
	mf_seg_t m;

	enroll_rig();
	mf_sim_audio_quiet(false);
	run_ms(1500);                                             /* the detector learns the room */
	mf_app_events(app);
	send_signed("{\"cmd\":\"listen\",\"thread_id\":\"t1\",\"turn\":2,\"wait_s\":10}");
	drain();
	zassert_true(any_msg_has("\"cmd\":\"listen\"") && any_msg_has("\"note\":\"started\"") && any_msg_has("\"thread_id\":\"t1\""), "the answer is a started note");
	zassert_true(mf_app_dev(app)->capturing);
	zassert_equal(mf_sim_cues(MF_CUE_ASK_START), ask, "no cue at the start of a listen");
	zassert_equal(mf_sim_cues(MF_CUE_MEMO_START), memo);
	send_signed("{\"cmd\":\"listen\",\"thread_id\":\"t2\",\"wait_s\":10}");
	drain();
	zassert_true(any_msg_has("\"note\":\"refused\"") && any_msg_has("\"reason\":\"busy\""), "a second listen while one runs is refused");
	run_ms(3000);                                             /* the simulated microphone speaks */
	press_ms(100, 300);                                       /* a press ends the turn */
	zassert_true(mf_app_events(app) & MF_EV_MEMO_KEPT, "the turn is kept");
	zassert_equal(mf_sim_cues(MF_CUE_END_OF_TURN), end + 1);
	zassert_true(memo_with("ask", "t1", &m));
	zassert_str_equal(m.voice.thread_id, "t1", "rec %u press %u action %s thread [%s] turn %u state %u flags %x", m.rec, m.voice.press, m.voice.action, m.voice.thread_id, m.voice.turn, m.state, m.flags);
	zassert_equal(m.voice.turn, 2);
	zassert_str_equal(m.voice.action, "ask");
	zassert_equal(m.voice.press, 0, "a listen turn has no press");
}

ZTEST(mf_app, test_37_the_cue_command_plays_a_cue_of_the_relay_and_refuses_the_devices_own)
{
	unsigned int done = mf_sim_cues(MF_CUE_DONE), ask = mf_sim_cues(MF_CUE_ASK_START);

	enroll_rig();
	send_cmd("{\"cmd\":\"cue\",\"kind\":\"done\"}");
	drain();
	zassert_equal(mf_sim_cues(MF_CUE_DONE), done, "an unsigned cue plays nothing");
	zassert_true(any_msg_has("\"reason\":\"none\""));
	send_signed("{\"cmd\":\"cue\",\"kind\":\"done\"}");
	drain();
	zassert_equal(mf_sim_cues(MF_CUE_DONE), done + 1, "the Done cue played");
	zassert_true(any_msg_has("\"cmd\":\"cue\"") && any_msg_has("\"note\":\"ack\""), "and the relay is told");
	send_signed("{\"cmd\":\"cue\",\"kind\":\"ask\"}");
	zassert_equal(mf_sim_cues(MF_CUE_ASK_START), ask, "the Ask start cue is the device's own: no relay can play it");
}
