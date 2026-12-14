/* the keys, enrollment over the cable and signed commands. On the host: an unsigned, expired, replayed or wrongly signed
 * capture, format_card or confirm is refused, and a phone's key can sign a download and its own removal and nothing else. */
#include <string.h>

#include "fixture.h"
#include "mf_auth.h"
#include "mf_json.h"
#include "mf_b64u.h"
#include "mf_proto.h"
#include "mf_sec.h"
#include "mf_sha256.h"
#include "rig.h"

#define DEV "tz-0001"

typedef struct {
    tb_t tb;
    ramkv_t kv;
    mf_sec_t sec;
    uint8_t srv_sk[32], srv_pk[65], view_sk[32], view_pk[65];
} rig_t;

static rig_t R;

void setUp(void) {}
void tearDown(void)
{
    tb_free(&R.tb);
}

static void rig(bool enrolled, bool viewer)
{
    tb_free(&R.tb);
    memset(&R, 0, sizeof(R));
    tb_init(&R.tb);
    ramkv_init(&R.kv);
    TEST_ASSERT_EQUAL_INT(0, tb_new_pair(R.srv_sk, R.srv_pk));
    TEST_ASSERT_EQUAL_INT(0, tb_new_pair(R.view_sk, R.view_pk));
    mf_sec_init(&R.sec, tb_crypto(&R.tb), &R.kv.kv, DEV);
    TEST_ASSERT_EQUAL_INT(0, mf_sec_start(&R.sec));
    if (enrolled) {
        TEST_ASSERT_EQUAL_INT(0, mf_sec_set_server(&R.sec, R.srv_pk, viewer ? R.view_pk : NULL));
    }
}

/* A new mf_sec_t on the same key store and the same key, as after a reboot. */
static void reboot(void)
{
    mf_sec_init(&R.sec, tb_crypto(&R.tb), &R.kv.kv, DEV);
    TEST_ASSERT_EQUAL_INT(0, mf_sec_start(&R.sec));
}

/* ---- an envelope, made here from the document, not from core/mf_auth.c */
static int envelope(char role, const uint8_t *sk, const char *device, uint64_t ctr, uint64_t iat, uint64_t exp, const char *m, char *out, size_t cap)
{
    uint8_t pre[1700], sig[64], hash[32];
    char b64[100];
    size_t n = 0, dl = strlen(device);
    mf_sha256_t h;

    memcpy(pre, "cmd-sig-v1", 10);
    n = 10;
    pre[n++] = 0;
    pre[n++] = (uint8_t)role;
    pre[n++] = (uint8_t)dl;
    memcpy(pre + n, device, dl);
    n += dl;
    for (int i = 0; i < 8; i++) {
        pre[n + i] = (uint8_t)(ctr >> (56 - 8 * i));
        pre[n + 8 + i] = (uint8_t)(iat >> (56 - 8 * i));
        pre[n + 16 + i] = (uint8_t)(exp >> (56 - 8 * i));
    }
    n += 24;
    memcpy(pre + n, m, strlen(m));
    n += strlen(m);
    mf_sha256_init(&h);
    mf_sha256_update(&h, pre, n);
    mf_sha256_final(&h, hash);
    TEST_ASSERT_EQUAL_INT(0, tb_sign(sk, hash, sig));
    mf_b64u_encode(sig, 64, b64, sizeof(b64));
    if (role == 's') {
        return snprintf(out, cap, "{\"cmd\":\"signed\",\"ctr\":%llu,\"exp\":%llu,\"iat\":%llu,\"kid\":\"s\",\"m\":%s,\"sig\":\"%s\"}", (unsigned long long)ctr,
                        (unsigned long long)exp, (unsigned long long)iat, m, b64);
    }
    return snprintf(out, cap, "{\"cmd\":\"signed\",\"ctr\":%llu,\"kid\":\"v\",\"m\":%s,\"sig\":\"%s\"}", (unsigned long long)ctr, m, b64);
}

#define CAPTURE "{\"cmd\":\"capture\",\"max_s\":3600,\"on\":true,\"recording_id\":\"r9\"}"
#define FORMAT "{\"cmd\":\"format_card\",\"confirmed\":true}"
#define READ "{\"cmd\":\"read_segment\",\"chunk\":240,\"length\":4096,\"offset\":0,\"recording_id\":\"r7\",\"seq\":3,\"tag\":1}"
#define FORGET "{\"cmd\":\"forget_phone\"}"
static char E[1536];

static int open_as(char role, const uint8_t *sk, uint64_t ctr, uint64_t iat, uint64_t exp, const char *m, uint64_t mono, mf_auth_t *a)
{
    int n = envelope(role, sk, DEV, ctr, iat, exp, m, E, sizeof(E));

    return mf_auth_open(&R.sec, E, n, mono, a);
}

static mf_auth_err_t may(const mf_auth_t *a, const char *m)
{
    mf_cmd_t c;

    TEST_ASSERT_EQUAL_INT(0, mf_cmd_parse(m, (int)strlen(m), &c));
    return mf_auth_allow(&R.sec, a, c.kind);
}

/* ---------------------------------------------------------------- the vectors of the Python reference */

static void test_the_signed_commands_of_the_python_reference_are_accepted(void)
{
    uint8_t srv_pk[65], view_pk[65], dev_sk[32];
    char did[16] = {0};
    char env[1500], m[400];
    uint8_t raw[1500];
    size_t n;
    mf_auth_t a;
    mf_cmd_t c;

    tb_free(&R.tb);
    memset(&R, 0, sizeof(R));
    tb_init(&R.tb);
    ramkv_init(&R.kv);
    vec_hex("dev_sk", dev_sk, 32);
    vec_hex("srv_pk", srv_pk, 65);
    vec_hex("view_pk", view_pk, 65);
    vec_hex("device_id", (uint8_t *)did, 15);
    tb_set_device_key(&R.tb, dev_sk);
    mf_sec_init(&R.sec, tb_crypto(&R.tb), &R.kv.kv, did);
    TEST_ASSERT_EQUAL_INT(0, mf_sec_start(&R.sec));
    TEST_ASSERT_EQUAL_INT(0, mf_sec_set_server(&R.sec, srv_pk, view_pk));

    n = vec_hex("cmd1", raw, sizeof(raw));
    memcpy(env, raw, n);
    TEST_ASSERT_EQUAL_INT(MF_AUTH_OK, mf_auth_open(&R.sec, env, (int)n, 0, &a));
    TEST_ASSERT_EQUAL_UINT8('s', a.role);
    TEST_ASSERT_EQUAL_UINT64(5, a.ctr);
    n = vec_hex("cmd1_m", raw, sizeof(raw));
    memcpy(m, raw, n);
    TEST_ASSERT_EQUAL_INT((int)n, a.inner_len);
    TEST_ASSERT_EQUAL_MEMORY(m, a.inner, n);
    TEST_ASSERT_EQUAL_INT(0, mf_cmd_parse(a.inner, a.inner_len, &c));
    TEST_ASSERT_EQUAL_UINT8(MF_CMD_CAPTURE, c.kind);
    TEST_ASSERT_EQUAL_INT(MF_AUTH_OK, mf_auth_allow(&R.sec, &a, c.kind));

    n = vec_hex("cmd2", raw, sizeof(raw));
    memcpy(env, raw, n);
    TEST_ASSERT_EQUAL_INT(MF_AUTH_OK, mf_auth_open(&R.sec, env, (int)n, 0, &a));
    TEST_ASSERT_EQUAL_UINT8('v', a.role);
    TEST_ASSERT_EQUAL_INT(0, mf_cmd_parse(a.inner, a.inner_len, &c));
    TEST_ASSERT_EQUAL_UINT8(MF_CMD_READ_SEGMENT, c.kind);
    TEST_ASSERT_EQUAL_INT(MF_AUTH_OK, mf_auth_allow(&R.sec, &a, c.kind));
}

/* ---------------------------------------------------------------- which commands need what */

static void test_an_enrolled_recorder_wants_a_signature_for_what_changes_data_or_starts_the_microphone(void)
{
    static const char *const NEED[] = {
        "{\"cmd\":\"capture\",\"on\":false}", FORMAT, "{\"cmd\":\"power_off\",\"confirmed\":true}", "{\"cmd\":\"unpair\",\"confirmed\":true}",
        "{\"cmd\":\"confirm\",\"segments\":[{\"recording_id\":\"r1\",\"seqs\":[0]}]}", "{\"cmd\":\"handover\",\"relay_id\":\"a\"}", READ, FORGET,
        "{\"cmd\":\"set_order\",\"relays\":[\"a\"],\"version\":1}", "{\"cmd\":\"update_mode\",\"target\":\"usb\",\"confirmed\":true}",
        "{\"cmd\":\"cue\",\"kind\":\"done\"}", "{\"cmd\":\"listen\",\"thread_id\":\"t1\",\"wait_s\":8}",
    };
    static const char *const FREE[] = {
        "{\"cmd\":\"offer\",\"reason\":\"connect\",\"start\":0,\"tag\":1}", "{\"cmd\":\"set_time\",\"wall_ms\":1}", "{\"cmd\":\"release\"}",
        "{\"cmd\":\"mark_sent\",\"segments\":[{\"recording_id\":\"r1\",\"seqs\":[0]}]}", "{\"cmd\":\"ack_priority\",\"recording_ids\":[\"r1\"]}",
    };
    mf_auth_t plain = {.role = 0};

    rig(true, true);
    for (unsigned i = 0; i < sizeof(NEED) / sizeof(NEED[0]); i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(MF_AUTH_NO_SIG, may(&plain, NEED[i]), NEED[i]);
    }
    for (unsigned i = 0; i < sizeof(FREE) / sizeof(FREE[0]); i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(MF_AUTH_OK, may(&plain, FREE[i]), FREE[i]);
    }
    {
        const char *set = "{\"cmd\":\"set_viewer\",\"pub\":\"";
        char m[200];

        mf_b64u_encode(R.view_pk, 65, m, sizeof(m));
        char cmd[300];

        snprintf(cmd, sizeof(cmd), "%s%s\"}", set, m);
        TEST_ASSERT_EQUAL_INT(MF_AUTH_NO_SIG, may(&plain, cmd));
    }
}

static void test_a_recorder_that_is_not_enrolled_takes_every_command_as_before(void)
{
    mf_auth_t plain = {.role = 0};

    rig(false, false);
    TEST_ASSERT_FALSE(mf_sec_enrolled(&R.sec));
    TEST_ASSERT_EQUAL_INT(MF_AUTH_OK, may(&plain, FORMAT));
    TEST_ASSERT_EQUAL_INT(MF_AUTH_OK, may(&plain, CAPTURE));
    /* an envelope has nothing to be checked against */
    TEST_ASSERT_EQUAL_INT(MF_AUTH_NO_KEY, open_as('s', R.srv_sk, 1, 1000, 1100, CAPTURE, 0, &(mf_auth_t){0}));
}

static void test_a_good_server_signature_runs_any_command(void)
{
    mf_auth_t a;

    rig(true, true);
    TEST_ASSERT_EQUAL_INT(MF_AUTH_OK, open_as('s', R.srv_sk, 1, 1000, 1100, CAPTURE, 0, &a));
    TEST_ASSERT_EQUAL_UINT8('s', a.role);
    TEST_ASSERT_EQUAL_INT(MF_AUTH_OK, may(&a, CAPTURE));
    TEST_ASSERT_EQUAL_INT(MF_AUTH_OK, open_as('s', R.srv_sk, 2, 1001, 1101, FORMAT, 1000, &a));
    TEST_ASSERT_EQUAL_INT(MF_AUTH_OK, may(&a, FORMAT));
    TEST_ASSERT_EQUAL_INT(MF_AUTH_OK, may(&a, READ));
}

/* a set_policy with all four patterns on is the largest message the link carries. It must fit one message (MF_PORT_MSG_MAX, 1536), one parse of the envelope (256 tokens)
 * and the test's own buffers, and a server signature on it must open. */
static void test_a_signed_policy_with_every_button_pattern_on_fits_the_message_and_the_token_budget(void)
{
    static char m[1400], pol[1200];
    const char *fx = fixture_text("voice_ask/policy_buttons_custom.json");
    const char *off = "\"triple\":{\"action\":\"off\"}";
    const char *at = strstr(fx, off);
    mf_jtok_t tok[256];
    mf_jdoc_t d;
    mf_auth_t a;
    mf_cmd_t c;
    int n;

    TEST_ASSERT_NOT_NULL(at);
    snprintf(pol, sizeof(pol), "%.*s\"triple\":{\"action\":\"ask\",\"cue\":\"ask\",\"listen_after_reply\":true,\"silence_end_ms\":1000}%s", (int)(at - fx), fx, at + strlen(off));
    snprintf(m, sizeof(m), "{\"cmd\":\"set_policy\",\"policy\":%s}", pol);
    rig(true, true);
    n = envelope('s', R.srv_sk, DEV, 1, 1000, 1100, m, E, sizeof(E));
    TEST_ASSERT_LESS_THAN_INT(1536, n);
    TEST_ASSERT_GREATER_THAN_INT_MESSAGE(1000, n, "the test is about the large case");
    TEST_ASSERT_GREATER_THAN_INT_MESSAGE(0, mf_json_parse(&d, E, (size_t)n, tok, 256), "the envelope must parse inside the token budget");
    TEST_ASSERT_EQUAL_INT(MF_AUTH_OK, mf_auth_open(&R.sec, E, n, 0, &a));
    TEST_ASSERT_EQUAL_UINT8('s', a.role);
    TEST_ASSERT_EQUAL_INT(0, mf_cmd_parse(a.inner, a.inner_len, &c));
    TEST_ASSERT_EQUAL_UINT8(MF_CMD_SET_POLICY, c.kind);
    TEST_ASSERT_EQUAL_INT(MF_AUTH_OK, mf_auth_allow(&R.sec, &a, c.kind));
    TEST_ASSERT_TRUE(c.policy.buttons.present);
    TEST_ASSERT_EQUAL_STRING("ask", c.policy.buttons.press[MF_PRESS_TRIPLE - 1].action);
    TEST_ASSERT_EQUAL_UINT16(1000, c.policy.buttons.press[MF_PRESS_TRIPLE - 1].silence_end_ms);
}

static void test_the_voice_commands_are_signed_by_the_server_and_a_phone_key_cannot_sign_them(void)
{
    mf_auth_t a;
    static const char *const CUE = "{\"cmd\":\"cue\",\"kind\":\"done\"}";
    static const char *const LISTEN = "{\"cmd\":\"listen\",\"thread_id\":\"t1\",\"wait_s\":8}";

    rig(true, true);
    TEST_ASSERT_EQUAL_INT(MF_AUTH_OK, open_as('s', R.srv_sk, 1, 1000, 1100, LISTEN, 0, &a));
    TEST_ASSERT_EQUAL_INT(MF_AUTH_OK, may(&a, LISTEN));
    TEST_ASSERT_EQUAL_INT(MF_AUTH_OK, open_as('s', R.srv_sk, 2, 1000, 1100, CUE, 0, &a));
    TEST_ASSERT_EQUAL_INT(MF_AUTH_OK, may(&a, CUE));
    TEST_ASSERT_EQUAL_INT(MF_AUTH_OK, open_as('v', R.view_sk, 1, 0, 0, LISTEN, 0, &a));
    TEST_ASSERT_EQUAL_INT(MF_AUTH_ROLE, may(&a, LISTEN));
    TEST_ASSERT_EQUAL_INT(MF_AUTH_OK, open_as('v', R.view_sk, 2, 0, 0, CUE, 0, &a));
    TEST_ASSERT_EQUAL_INT(MF_AUTH_ROLE, may(&a, CUE));
}

/* ---------------------------------------------------------------- refusals */

static void test_a_wrong_signature_is_refused_whatever_was_changed(void)
{
    mf_auth_t a;
    int n;

    rig(true, true);
    n = envelope('s', R.srv_sk, DEV, 1, 1000, 1100, CAPTURE, E, sizeof(E));
    TEST_ASSERT_EQUAL_INT(MF_AUTH_OK, mf_auth_open(&R.sec, E, n, 0, &a));
    rig(true, true);
    n = envelope('s', R.srv_sk, DEV, 1, 1000, 1100, CAPTURE, E, sizeof(E));
    for (int i = 0; i < n; i++) {                               /* one changed character, anywhere in the message */
        char keep = E[i];
        int rc;

        E[i] = keep == 'a' ? 'b' : 'a';
        rc = mf_auth_open(&R.sec, E, n, 0, &a);
        E[i] = keep;
        /* a message that is no longer an envelope is a plain command with no signature: the command table then refuses it (role 0) */
        TEST_ASSERT_TRUE_MESSAGE(rc != MF_AUTH_OK || a.role == 0, "a changed message was accepted");
        TEST_ASSERT_EQUAL_UINT64_MESSAGE(0, R.sec.ctr_s, "a refused command spent the counter");
    }
    TEST_ASSERT_EQUAL_INT(MF_AUTH_OK, mf_auth_open(&R.sec, E, n, 0, &a));       /* the untouched one is still good */
}

static void test_a_signature_made_for_another_recorder_is_refused(void)
{
    mf_auth_t a;
    int n;

    rig(true, true);
    n = envelope('s', R.srv_sk, "tz-0002", 1, 1000, 1100, CAPTURE, E, sizeof(E));
    TEST_ASSERT_EQUAL_INT(MF_AUTH_BAD_SIG, mf_auth_open(&R.sec, E, n, 0, &a));
}

static void test_a_command_signed_by_the_wrong_key_is_refused(void)
{
    mf_auth_t a;
    uint8_t stranger_sk[32], stranger_pk[65];

    rig(true, true);
    TEST_ASSERT_EQUAL_INT(0, tb_new_pair(stranger_sk, stranger_pk));
    TEST_ASSERT_EQUAL_INT(MF_AUTH_BAD_SIG, open_as('s', stranger_sk, 1, 1000, 1100, CAPTURE, 0, &a));
    /* the phone signing as the server */
    TEST_ASSERT_EQUAL_INT(MF_AUTH_BAD_SIG, open_as('s', R.view_sk, 1, 1000, 1100, CAPTURE, 0, &a));
    /* the server signing as the phone */
    TEST_ASSERT_EQUAL_INT(MF_AUTH_BAD_SIG, open_as('v', R.srv_sk, 1, 0, 0, READ, 0, &a));
}

static void test_a_replay_and_an_old_counter_are_refused(void)
{
    mf_auth_t a;
    int n;

    rig(true, true);
    n = envelope('s', R.srv_sk, DEV, 5, 1000, 1100, CAPTURE, E, sizeof(E));
    TEST_ASSERT_EQUAL_INT(MF_AUTH_OK, mf_auth_open(&R.sec, E, n, 0, &a));
    TEST_ASSERT_EQUAL_INT(MF_AUTH_REPLAY, mf_auth_open(&R.sec, E, n, 1, &a));               /* the same bytes again */
    TEST_ASSERT_EQUAL_INT(MF_AUTH_REPLAY, open_as('s', R.srv_sk, 4, 1000, 1100, FORMAT, 2, &a));
    TEST_ASSERT_EQUAL_INT(MF_AUTH_REPLAY, open_as('s', R.srv_sk, 5, 1000, 1100, FORMAT, 2, &a));
    TEST_ASSERT_EQUAL_INT(MF_AUTH_OK, open_as('s', R.srv_sk, 6, 1000, 1100, FORMAT, 2, &a));
    /* the counter of the phone's key is its own */
    TEST_ASSERT_EQUAL_INT(MF_AUTH_OK, open_as('v', R.view_sk, 1, 0, 0, READ, 3, &a));
    TEST_ASSERT_EQUAL_INT(MF_AUTH_REPLAY, open_as('v', R.view_sk, 1, 0, 0, READ, 3, &a));
}

static void test_a_replay_is_refused_after_a_reboot(void)
{
    mf_auth_t a;
    int n;

    rig(true, true);
    n = envelope('s', R.srv_sk, DEV, 5, 1000, 1100, CAPTURE, E, sizeof(E));
    TEST_ASSERT_EQUAL_INT(MF_AUTH_OK, mf_auth_open(&R.sec, E, n, 0, &a));
    reboot();
    TEST_ASSERT_TRUE(mf_sec_enrolled(&R.sec));
    TEST_ASSERT_EQUAL_UINT64(5, R.sec.ctr_s);
    TEST_ASSERT_EQUAL_INT(MF_AUTH_REPLAY, mf_auth_open(&R.sec, E, n, 0, &a));
}

static void test_an_expired_command_is_refused_and_time_comes_only_from_signed_commands(void)
{
    mf_auth_t a;

    rig(true, true);
    TEST_ASSERT_EQUAL_INT(MF_AUTH_OK, open_as('s', R.srv_sk, 1, 1000, 1100, CAPTURE, 0, &a));
    /* 200 s later by the recorder's own clock: a command valid until 1100 has run out */
    TEST_ASSERT_EQUAL_INT(MF_AUTH_EXPIRED, open_as('s', R.srv_sk, 2, 1000, 1100, FORMAT, 200000, &a));
    TEST_ASSERT_EQUAL_UINT64_MESSAGE(1, R.sec.ctr_s, "an expired command spent the counter");
    /* a fresh one is taken, and moves the recorder's time on */
    TEST_ASSERT_EQUAL_INT(MF_AUTH_OK, open_as('s', R.srv_sk, 3, 1250, 1300, FORMAT, 200000, &a));
    TEST_ASSERT_EQUAL_UINT64(1250, R.sec.trust_s);
    /* a command signed for the past that the attacker held back: refused at once after a reboot too, because the floor of the time was saved */
    reboot();
    TEST_ASSERT_EQUAL_UINT64(1250, R.sec.trust_s);
    TEST_ASSERT_EQUAL_INT(MF_AUTH_EXPIRED, open_as('s', R.srv_sk, 4, 1100, 1200, FORMAT, 5000, &a));
    /* the recorder did not trust a wall clock a relay set: set_time moves nothing here */
    TEST_ASSERT_EQUAL_INT(MF_AUTH_OK, open_as('s', R.srv_sk, 5, 1260, 1400, FORMAT, 5000, &a));
}

static void test_a_lifetime_that_is_negative_or_longer_than_a_week_is_refused(void)
{
    mf_auth_t a;

    rig(true, true);
    TEST_ASSERT_EQUAL_INT(MF_AUTH_BAD_FORMAT, open_as('s', R.srv_sk, 1, 1000, 999, CAPTURE, 0, &a));
    TEST_ASSERT_EQUAL_INT(MF_AUTH_BAD_FORMAT, open_as('s', R.srv_sk, 1, 1000, 1000 + MF_AUTH_MAX_TTL_S + 1, CAPTURE, 0, &a));
    TEST_ASSERT_EQUAL_INT(MF_AUTH_BAD_FORMAT, open_as('s', R.srv_sk, 1, 0, 0, CAPTURE, 0, &a));            /* the server's commands carry a time */
    {
        char text[300];

        snprintf(text, sizeof(text), "{\"cmd\":\"signed\",\"ctr\":1,\"exp\":9,\"iat\":5,\"kid\":\"v\",\"m\":%s,\"sig\":\"%s\"}", READ,
                 "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA");
        TEST_ASSERT_EQUAL_INT(MF_AUTH_BAD_FORMAT, mf_auth_open(&R.sec, text, (int)strlen(text), 0, &a));      /* the phone's carry no time */
    }
    TEST_ASSERT_EQUAL_INT(MF_AUTH_OK, open_as('s', R.srv_sk, 1, 1000, 1000 + MF_AUTH_MAX_TTL_S, CAPTURE, 0, &a));
}

static void test_a_damaged_envelope_is_refused_not_guessed_at(void)
{
    mf_auth_t a;
    static const char *const BAD[] = {
        "{\"cmd\":\"signed\"}",
        "{\"cmd\":\"signed\",\"ctr\":1,\"kid\":\"s\",\"m\":\"capture\",\"sig\":\"AA\"}",
        "{\"cmd\":\"signed\",\"ctr\":1,\"kid\":\"x\",\"m\":{\"cmd\":\"release\"},\"sig\":\"AA\"}",
        "{\"cmd\":\"signed\",\"ctr\":-1,\"kid\":\"s\",\"m\":{\"cmd\":\"release\"},\"sig\":\"AA\"}",
        "{\"cmd\":\"signed\",\"ctr\":1,\"exp\":2,\"iat\":1,\"kid\":\"s\",\"m\":{\"cmd\":\"release\"},\"sig\":\"AAAA\"}",
    };

    rig(true, true);
    for (unsigned i = 0; i < sizeof(BAD) / sizeof(BAD[0]); i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(MF_AUTH_BAD_FORMAT, mf_auth_open(&R.sec, BAD[i], (int)strlen(BAD[i]), 0, &a), BAD[i]);
    }
}

/* ---------------------------------------------------------------- what the phone's key may do */

static void test_the_phones_key_signs_a_download_and_its_own_removal_and_nothing_else(void)
{
    mf_auth_t a;

    rig(true, true);
    TEST_ASSERT_EQUAL_INT(MF_AUTH_OK, open_as('v', R.view_sk, 1, 0, 0, READ, 0, &a));
    TEST_ASSERT_EQUAL_INT(MF_AUTH_OK, may(&a, READ));
    TEST_ASSERT_EQUAL_INT(MF_AUTH_OK, open_as('v', R.view_sk, 2, 0, 0, FORGET, 0, &a));
    TEST_ASSERT_EQUAL_INT(MF_AUTH_OK, may(&a, FORGET));
    /* a good phone signature on any other command is refused for the key's role */
    TEST_ASSERT_EQUAL_INT(MF_AUTH_OK, open_as('v', R.view_sk, 3, 0, 0, CAPTURE, 0, &a));
    TEST_ASSERT_EQUAL_INT(MF_AUTH_ROLE, may(&a, CAPTURE));
    TEST_ASSERT_EQUAL_INT(MF_AUTH_ROLE, may(&a, FORMAT));
    TEST_ASSERT_EQUAL_INT(MF_AUTH_ROLE, may(&a, "{\"cmd\":\"unpair\",\"confirmed\":true}"));
    TEST_ASSERT_EQUAL_INT(MF_AUTH_ROLE, may(&a, "{\"cmd\":\"confirm\",\"segments\":[{\"recording_id\":\"r1\",\"seqs\":[0]}]}"));
    TEST_ASSERT_EQUAL_INT(MF_AUTH_ROLE, may(&a, "{\"cmd\":\"power_off\",\"confirmed\":true}"));
    TEST_ASSERT_EQUAL_INT(MF_AUTH_ROLE, may(&a, "{\"cmd\":\"update_mode\",\"target\":\"ble\",\"confirmed\":true}"));    /* the phone key can not open an update door */
    TEST_ASSERT_EQUAL_INT(MF_AUTH_ROLE, may(&a, "{\"cmd\":\"set_order\",\"relays\":[\"a\"],\"version\":1}"));
    TEST_ASSERT_EQUAL_INT(MF_AUTH_ROLE, may(&a, "{\"cmd\":\"cue\",\"kind\":\"error\"}"));                                  /* nor can it make the device beep, or open its microphone */
    TEST_ASSERT_EQUAL_INT(MF_AUTH_ROLE, may(&a, "{\"cmd\":\"listen\",\"thread_id\":\"t1\",\"wait_s\":8}"));
}

static void test_without_a_phone_key_the_phone_envelope_has_no_key(void)
{
    mf_auth_t a;

    rig(true, false);
    TEST_ASSERT_EQUAL_INT(MF_AUTH_NO_KEY, open_as('v', R.view_sk, 1, 0, 0, READ, 0, &a));
}

static void test_forgetting_the_phone_stops_its_commands(void)
{
    mf_auth_t a;

    rig(true, true);
    TEST_ASSERT_EQUAL_INT(MF_AUTH_OK, open_as('v', R.view_sk, 1, 0, 0, READ, 0, &a));
    TEST_ASSERT_EQUAL_INT(0, mf_sec_set_viewer(&R.sec, NULL));
    TEST_ASSERT_EQUAL_INT(MF_AUTH_NO_KEY, open_as('v', R.view_sk, 2, 0, 0, READ, 0, &a));
    reboot();
    TEST_ASSERT_FALSE(R.sec.has_viewer);
    TEST_ASSERT_TRUE(R.sec.has_server);
    /* a new phone's key starts its counter again */
    TEST_ASSERT_EQUAL_INT(0, mf_sec_set_viewer(&R.sec, R.view_pk));
    TEST_ASSERT_EQUAL_INT(MF_AUTH_OK, open_as('v', R.view_sk, 1, 0, 0, READ, 0, &a));
}

/* ---------------------------------------------------------------- what is saved */

static void test_a_counter_that_cannot_be_saved_does_not_run_its_command(void)
{
    mf_auth_t a;

    rig(true, true);
    R.kv.fail = -5;
    TEST_ASSERT_EQUAL_INT(MF_AUTH_STORE, open_as('s', R.srv_sk, 1, 1000, 1100, CAPTURE, 0, &a));
    TEST_ASSERT_EQUAL_UINT64(0, R.sec.ctr_s);
    TEST_ASSERT_EQUAL_UINT64(0, R.sec.trust_s);
    R.kv.fail = 0;
    TEST_ASSERT_EQUAL_INT(MF_AUTH_OK, open_as('s', R.srv_sk, 1, 1000, 1100, CAPTURE, 0, &a));
}

static void test_a_damaged_blob_means_not_enrolled_never_half_a_key(void)
{
    rig(true, true);
    R.kv.blob[10] ^= 0x40;
    reboot();
    TEST_ASSERT_FALSE(mf_sec_enrolled(&R.sec));
    TEST_ASSERT_FALSE(R.sec.has_viewer);
    R.kv.len = 100;                                      /* a short blob too */
    reboot();
    TEST_ASSERT_FALSE(mf_sec_enrolled(&R.sec));
}

static void test_a_recorder_with_no_store_cannot_be_enrolled(void)
{
    tb_free(&R.tb);
    memset(&R, 0, sizeof(R));
    tb_init(&R.tb);
    TEST_ASSERT_EQUAL_INT(0, tb_new_pair(R.srv_sk, R.srv_pk));
    mf_sec_init(&R.sec, tb_crypto(&R.tb), NULL, DEV);
    TEST_ASSERT_EQUAL_INT(0, mf_sec_start(&R.sec));
    TEST_ASSERT_EQUAL_INT(-ENOTSUP, mf_sec_set_server(&R.sec, R.srv_pk, NULL));
    TEST_ASSERT_FALSE(mf_sec_enrolled(&R.sec));       /* it never claims a key that a reboot would forget */
}

static void test_a_new_server_key_starts_the_counters_again(void)
{
    mf_auth_t a;
    uint8_t sk2[32], pk2[65];

    rig(true, true);
    TEST_ASSERT_EQUAL_INT(MF_AUTH_OK, open_as('s', R.srv_sk, 9, 1000, 1100, CAPTURE, 0, &a));
    TEST_ASSERT_EQUAL_INT(0, mf_sec_set_server(&R.sec, R.srv_pk, R.view_pk));          /* the same key again: nothing resets */
    TEST_ASSERT_EQUAL_UINT64(9, R.sec.ctr_s);
    TEST_ASSERT_EQUAL_INT(0, tb_new_pair(sk2, pk2));
    TEST_ASSERT_EQUAL_INT(0, mf_sec_set_server(&R.sec, pk2, NULL));
    TEST_ASSERT_EQUAL_UINT64(0, R.sec.ctr_s);
    TEST_ASSERT_EQUAL_INT(MF_AUTH_OK, open_as('s', sk2, 1, 1000, 1100, CAPTURE, 0, &a));
    TEST_ASSERT_EQUAL_INT(MF_AUTH_BAD_SIG, open_as('s', R.srv_sk, 10, 1000, 1100, CAPTURE, 0, &a));        /* the old server has no say any more */
}

/* ---------------------------------------------------------------- enrollment over the cable */

static void test_enrollment_over_the_cable(void)
{
    char reply[400], line[400], b64[100], pub[100];
    int n;

    rig(false, false);
    n = mf_enroll_line(&R.sec, "{\"enroll\":\"hello\"}", 18, false, reply, sizeof(reply));
    TEST_ASSERT_GREATER_THAN_INT(0, n);
    TEST_ASSERT_NOT_NULL(strstr(reply, "\"enrolled\":false"));
    TEST_ASSERT_NOT_NULL(strstr(reply, "\"id\":\"tz-0001\""));
    mf_b64u_encode(R.sec.dev_pub, 65, b64, sizeof(b64));
    TEST_ASSERT_NOT_NULL(strstr(reply, b64));                               /* the server learns the device's public key */

    mf_b64u_encode(R.srv_pk, 65, pub, sizeof(pub));
    snprintf(line, sizeof(line), "{\"enroll\":\"set\",\"server\":\"%s\"}", pub);
    n = mf_enroll_line(&R.sec, line, (int)strlen(line), false, reply, sizeof(reply));
    TEST_ASSERT_GREATER_THAN_INT(0, n);
    TEST_ASSERT_NOT_NULL(strstr(reply, "\"ok\":true"));
    TEST_ASSERT_TRUE(mf_sec_enrolled(&R.sec));
    TEST_ASSERT_FALSE(R.sec.has_viewer);
    reboot();
    TEST_ASSERT_TRUE(mf_sec_enrolled(&R.sec));
}

static void test_an_enrolled_recorder_is_moved_only_while_the_pairing_window_is_open(void)
{
    char reply[400], line[400], pub[100], pub2[100];
    uint8_t sk2[32], pk2[65];

    rig(true, false);
    TEST_ASSERT_EQUAL_INT(0, tb_new_pair(sk2, pk2));
    mf_b64u_encode(pk2, 65, pub2, sizeof(pub2));
    snprintf(line, sizeof(line), "{\"enroll\":\"set\",\"server\":\"%s\"}", pub2);
    TEST_ASSERT_GREATER_THAN_INT(0, mf_enroll_line(&R.sec, line, (int)strlen(line), false, reply, sizeof(reply)));
    TEST_ASSERT_NOT_NULL(strstr(reply, "\"why\":\"locked\""));
    TEST_ASSERT_EQUAL_MEMORY(R.srv_pk, R.sec.server_pub, 65);                /* nothing changed */
    TEST_ASSERT_GREATER_THAN_INT(0, mf_enroll_line(&R.sec, line, (int)strlen(line), true, reply, sizeof(reply)));
    TEST_ASSERT_NOT_NULL(strstr(reply, "\"ok\":true"));
    TEST_ASSERT_EQUAL_MEMORY(pk2, R.sec.server_pub, 65);
    (void)pub;
}

/* P6: every enrolment makes a new Kd, once. The hello of the window carries it, a second hello keeps it, and the next window makes another. */
static void test_every_enrolment_makes_a_new_device_key_once(void)
{
    char reply[400], b64[100];
    uint8_t first[65];
    const char *hello = "{\"enroll\":\"hello\"}";

    rig(true, false);
    memcpy(first, R.sec.dev_pub, 65);
    TEST_ASSERT_GREATER_THAN_INT(0, mf_enroll_line(&R.sec, hello, 18, false, reply, sizeof(reply)));    /* enrolled, window closed: only a check, no new key */
    TEST_ASSERT_EQUAL_MEMORY(first, R.sec.dev_pub, 65);
    TEST_ASSERT_EQUAL_UINT64(0, R.tb.renews);

    TEST_ASSERT_GREATER_THAN_INT(0, mf_enroll_line(&R.sec, hello, 18, true, reply, sizeof(reply)));     /* the pairing window is open: a new key */
    TEST_ASSERT_NOT_EQUAL(0, memcmp(first, R.sec.dev_pub, 65));
    TEST_ASSERT_EQUAL_UINT64(1, R.tb.renews);
    mf_b64u_encode(R.sec.dev_pub, 65, b64, sizeof(b64));
    TEST_ASSERT_NOT_NULL(strstr(reply, b64));                                                          /* the answer names the new key */
    mf_sec_kid(R.sec.dev_pub, R.sec.kid_d);

    TEST_ASSERT_GREATER_THAN_INT(0, mf_enroll_line(&R.sec, hello, 18, true, reply, sizeof(reply)));     /* a second hello in the same window keeps it */
    TEST_ASSERT_EQUAL_UINT64(1, R.tb.renews);

    TEST_ASSERT_GREATER_THAN_INT(0, mf_enroll_line(&R.sec, hello, 18, false, reply, sizeof(reply)));    /* the window closed: the session ends */
    TEST_ASSERT_GREATER_THAN_INT(0, mf_enroll_line(&R.sec, hello, 18, true, reply, sizeof(reply)));     /* the next window: another new key */
    TEST_ASSERT_EQUAL_UINT64(2, R.tb.renews);
}

static void test_enrollment_takes_the_phone_key_with_the_server_key_and_refuses_bad_keys(void)
{
    char reply[400], line[600], s[100], v[100];
    uint8_t bad[65];

    rig(false, false);
    mf_b64u_encode(R.srv_pk, 65, s, sizeof(s));
    mf_b64u_encode(R.view_pk, 65, v, sizeof(v));
    snprintf(line, sizeof(line), "{\"enroll\":\"set\",\"server\":\"%s\",\"viewer\":\"%s\"}", s, v);
    TEST_ASSERT_GREATER_THAN_INT(0, mf_enroll_line(&R.sec, line, (int)strlen(line), false, reply, sizeof(reply)));
    TEST_ASSERT_NOT_NULL(strstr(reply, "\"ok\":true"));
    TEST_ASSERT_TRUE(R.sec.has_viewer);

    rig(false, false);
    memcpy(bad, R.srv_pk, 65);
    bad[40] ^= 1;                                                           /* off the curve */
    mf_b64u_encode(bad, 65, s, sizeof(s));
    snprintf(line, sizeof(line), "{\"enroll\":\"set\",\"server\":\"%s\"}", s);
    TEST_ASSERT_GREATER_THAN_INT(0, mf_enroll_line(&R.sec, line, (int)strlen(line), false, reply, sizeof(reply)));
    TEST_ASSERT_NOT_NULL(strstr(reply, "\"why\":\"key\""));
    TEST_ASSERT_FALSE(mf_sec_enrolled(&R.sec));

    snprintf(line, sizeof(line), "{\"enroll\":\"set\",\"server\":\"AAAA\"}");
    TEST_ASSERT_GREATER_THAN_INT(0, mf_enroll_line(&R.sec, line, (int)strlen(line), false, reply, sizeof(reply)));
    TEST_ASSERT_NOT_NULL(strstr(reply, "\"why\":\"key\""));

    mf_b64u_encode(R.srv_pk, 65, s, sizeof(s));
    snprintf(line, sizeof(line), "{\"enroll\":\"set\",\"server\":\"%s\"}", s);
    R.kv.fail = -5;
    TEST_ASSERT_GREATER_THAN_INT(0, mf_enroll_line(&R.sec, line, (int)strlen(line), false, reply, sizeof(reply)));
    TEST_ASSERT_NOT_NULL(strstr(reply, "\"why\":\"save\""));
    TEST_ASSERT_FALSE(mf_sec_enrolled(&R.sec));                             /* not saved is not enrolled */

    TEST_ASSERT_EQUAL_INT(-1, mf_enroll_line(&R.sec, "{\"cmd\":\"capture\",\"on\":false}", 27, false, reply, sizeof(reply)));
    TEST_ASSERT_EQUAL_INT(-1, mf_enroll_line(&R.sec, "not json", 8, false, reply, sizeof(reply)));
}

/* ---------------------------------------------------------------- the new commands on the wire */

static void test_unpair_forget_phone_and_set_viewer_parse_and_the_acks_are_the_notes_the_server_expects(void)
{
    mf_cmd_t c;
    char text[300], pub[100], note[200];

    rig(true, true);
    TEST_ASSERT_EQUAL_INT(0, mf_cmd_parse("{\"cmd\":\"unpair\",\"confirmed\":true}", 33, &c));
    TEST_ASSERT_EQUAL_UINT8(MF_CMD_UNPAIR, c.kind);
    TEST_ASSERT_EQUAL_INT(-22, mf_cmd_parse("{\"cmd\":\"unpair\"}", 15, &c));                      /* only after the owner confirmed */
    TEST_ASSERT_EQUAL_INT(0, mf_cmd_parse(FORGET, (int)strlen(FORGET), &c));
    TEST_ASSERT_EQUAL_UINT8(MF_CMD_FORGET_PHONE, c.kind);
    mf_b64u_encode(R.view_pk, 65, pub, sizeof(pub));
    snprintf(text, sizeof(text), "{\"cmd\":\"set_viewer\",\"pub\":\"%s\"}", pub);
    TEST_ASSERT_EQUAL_INT(0, mf_cmd_parse(text, (int)strlen(text), &c));
    TEST_ASSERT_EQUAL_UINT8(MF_CMD_SET_VIEWER, c.kind);
    TEST_ASSERT_EQUAL_MEMORY(R.view_pk, c.viewer_pub, 65);
    snprintf(text, sizeof(text), "{\"cmd\":\"set_viewer\",\"pub\":\"AAAA\"}");
    TEST_ASSERT_EQUAL_INT(-22, mf_cmd_parse(text, (int)strlen(text), &c));

    TEST_ASSERT_GREATER_THAN_INT(0, mf_note_cmd_ack_json(MF_CMD_UNPAIR, note, sizeof(note)));
    TEST_ASSERT_EQUAL_STRING("{\"cmd\":\"unpair\",\"note\":\"ack\"}", note);
    TEST_ASSERT_GREATER_THAN_INT(0, mf_note_unsigned_json("capture", mf_auth_reason(MF_AUTH_NO_SIG), note, sizeof(note)));
    TEST_ASSERT_EQUAL_STRING("{\"cmd\":\"capture\",\"note\":\"unsigned\",\"reason\":\"none\"}", note);
    TEST_ASSERT_EQUAL_STRING("capture", mf_cmd_name(MF_CMD_CAPTURE));
    TEST_ASSERT_EQUAL_STRING("set_viewer", mf_cmd_name(MF_CMD_SET_VIEWER));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_the_signed_commands_of_the_python_reference_are_accepted);
    RUN_TEST(test_an_enrolled_recorder_wants_a_signature_for_what_changes_data_or_starts_the_microphone);
    RUN_TEST(test_a_recorder_that_is_not_enrolled_takes_every_command_as_before);
    RUN_TEST(test_a_good_server_signature_runs_any_command);
    RUN_TEST(test_a_signed_policy_with_every_button_pattern_on_fits_the_message_and_the_token_budget);
    RUN_TEST(test_the_voice_commands_are_signed_by_the_server_and_a_phone_key_cannot_sign_them);
    RUN_TEST(test_a_wrong_signature_is_refused_whatever_was_changed);
    RUN_TEST(test_a_signature_made_for_another_recorder_is_refused);
    RUN_TEST(test_a_command_signed_by_the_wrong_key_is_refused);
    RUN_TEST(test_a_replay_and_an_old_counter_are_refused);
    RUN_TEST(test_a_replay_is_refused_after_a_reboot);
    RUN_TEST(test_an_expired_command_is_refused_and_time_comes_only_from_signed_commands);
    RUN_TEST(test_a_lifetime_that_is_negative_or_longer_than_a_week_is_refused);
    RUN_TEST(test_a_damaged_envelope_is_refused_not_guessed_at);
    RUN_TEST(test_the_phones_key_signs_a_download_and_its_own_removal_and_nothing_else);
    RUN_TEST(test_without_a_phone_key_the_phone_envelope_has_no_key);
    RUN_TEST(test_forgetting_the_phone_stops_its_commands);
    RUN_TEST(test_a_counter_that_cannot_be_saved_does_not_run_its_command);
    RUN_TEST(test_a_damaged_blob_means_not_enrolled_never_half_a_key);
    RUN_TEST(test_a_recorder_with_no_store_cannot_be_enrolled);
    RUN_TEST(test_a_new_server_key_starts_the_counters_again);
    RUN_TEST(test_enrollment_over_the_cable);
    RUN_TEST(test_an_enrolled_recorder_is_moved_only_while_the_pairing_window_is_open);
    RUN_TEST(test_every_enrolment_makes_a_new_device_key_once);
    RUN_TEST(test_enrollment_takes_the_phone_key_with_the_server_key_and_refuses_bad_keys);
    RUN_TEST(test_unpair_forget_phone_and_set_viewer_parse_and_the_acks_are_the_notes_the_server_expects);
    return UNITY_END();
}
