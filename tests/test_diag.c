/* the dump writer, the statistics, the logging mode's log and its privacy rules (core/mf_diag.h), and the benchmark's audio
 * measurements and metric table (bench/core). */
#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "fixture.h"
#include "mf_crc32.h"
#include "mf_diag.h"
#include "mfb_audio.h"
#include "mfb_metrics.h"
#include "simcard.h"
#include "unity.h"

extern const mf_capability_t mf_cap_dk2;

void setUp(void) {}
void tearDown(void) {}

static char text[65536];
static size_t tlen;

static void to_text(void *ctx, const char *s, size_t n)
{
    (void)ctx;
    TEST_ASSERT_TRUE(tlen + n < sizeof(text));
    memcpy(text + tlen, s, n);
    tlen += n;
    text[tlen] = '\0';
}

static void reset_text(void)
{
    tlen = 0;
    text[0] = '\0';
}

static void test_numbers_are_written_as_the_format_says(void)
{
    char buf[256];
    mf_dl_t d;

    mf_dl_init(&d, buf, sizeof(buf), "metric");
    mf_dl_fix(&d, "a", -70762);
    mf_dl_fix(&d, "b", 0);
    mf_dl_fix(&d, "c", 1800000);
    mf_dl_fix(&d, "d", -50);
    mf_dl_fix(&d, "e", 19989);
    mf_dl_int(&d, "f", -12);
    mf_dl_int(&d, "g", 4294967295u);
    mf_dl_bool(&d, "h", true);
    mf_dl_null(&d, "i");
    mf_dl_str(&d, "j", "quote\" back\\slash");
    TEST_ASSERT_GREATER_THAN(0, mf_dl_done(&d));
    TEST_ASSERT_EQUAL_STRING("{\"k\":\"metric\",\"a\":-70.762,\"b\":0,\"c\":1800,\"d\":-0.05,\"e\":19.989,\"f\":-12,\"g\":4294967295,"
                             "\"h\":true,\"i\":null,\"j\":\"quote\\\" back\\\\slash\"}\n", buf);
}

static void test_a_record_that_does_not_fit_is_an_error_not_a_truncation(void)
{
    char buf[40];
    mf_dl_t d;

    mf_dl_init(&d, buf, sizeof(buf), "note");
    mf_dl_str(&d, "text", "this is much longer than the buffer allows for");
    TEST_ASSERT_EQUAL_INT(-1, mf_dl_done(&d));
}

static void test_the_dump_has_a_crc_over_its_lines(void)
{
    mf_diag_out_t o;
    mf_diag_hdr_t h = {.mode = "bench", .fw = "t", .model = "m", .board = "b", .mcu = "x", .encoder = "opus", .reset = "power", .scale = 100,
                       .caps_json = "{}"};
    mf_stat_t s;
    uint32_t v[] = {5, 1, 9, 3, 7};
    char *end, *body;
    uint32_t crc;

    mf_stat_calc(v, 5, &s);
    reset_text();
    mf_diag_out_init(&o, to_text, NULL);
    mf_diag_begin(&o);
    mf_diag_hdr(&o, &h);
    mf_diag_metric(&o, "mic.noise_dbfs", "dBFS", -70762, 75);
    mf_diag_stat(&o, "opus.encode_us", "us", &s);
    mf_diag_skip(&o, "ble.mtu", "no central connected");
    mf_diag_phase(&o, "idle", 120000, 4012, 4009, 84, 84, -1);
    mf_diag_phase(&o, "rec", 1000, 4000, -1, 80, -1, 12345);
    mf_diag_done(&o, 905000, 2, 1);
    mf_diag_end(&o);

    TEST_ASSERT_EQUAL_MEMORY("MFDIAG-BEGIN 1\n", text, 15);
    TEST_ASSERT_NOT_NULL(strstr(text, "\"min\":1,\"med\":5,\"p95\":9,\"max\":9,\"mean\":5"));
    TEST_ASSERT_NOT_NULL(strstr(text, "\"mv0\":4012,\"mv1\":4009,\"pct0\":84,\"pct1\":84,\"ma\":null"));
    TEST_ASSERT_NOT_NULL(strstr(text, "\"mv1\":null"));
    TEST_ASSERT_NOT_NULL(strstr(text, "\"ma\":12.345"));
    body = text + 15;
    end = strstr(body, "MFDIAG-END ");
    TEST_ASSERT_NOT_NULL(end);
    crc = mf_crc32(0, body, (size_t)(end - body));
    TEST_ASSERT_EQUAL_UINT32(crc, (uint32_t)strtoul(end + strlen("MFDIAG-END crc="), NULL, 16));
    TEST_ASSERT_NOT_NULL(strstr(end, "lines=7\n"));
    TEST_ASSERT_EQUAL_UINT32(0xcbf43926u, mf_crc32(0, "123456789", 9));
}

static void test_statistics(void)
{
    uint32_t v[] = {10, 20, 30, 40, 50, 60, 70, 80, 90, 100};
    uint32_t one[] = {42};
    mf_stat_t s;

    mf_stat_calc(v, 10, &s);
    TEST_ASSERT_EQUAL_UINT32(10, s.n);
    TEST_ASSERT_EQUAL_UINT32(10, s.min);
    TEST_ASSERT_EQUAL_UINT32(100, s.max);
    TEST_ASSERT_EQUAL_UINT32(55, s.med);
    TEST_ASSERT_EQUAL_UINT32(100, s.p95);
    TEST_ASSERT_EQUAL_UINT64(55000, s.mean_milli);
    mf_stat_calc(one, 1, &s);
    TEST_ASSERT_EQUAL_UINT32(42, s.p95);
    mf_stat_calc(v, 0, &s);
    TEST_ASSERT_EQUAL_UINT32(0, s.n);
}

static void test_the_capability_record_carries_no_device_id(void)
{
    mf_capability_t c = mf_cap_dk2;
    char buf[1024];

    strcpy(c.device_id, "dk2-0123456789abcdef");
    TEST_ASSERT_GREATER_THAN(0, mf_diag_caps_json(&c, buf, sizeof(buf)));
    TEST_ASSERT_NULL(strstr(buf, "device_id"));
    TEST_ASSERT_NULL(strstr(buf, "0123456789abcdef"));
    TEST_ASSERT_NOT_NULL(strstr(buf, "\"model\":\"Omi DK2\""));
    TEST_ASSERT_EQUAL_CHAR('}', buf[strlen(buf) - 1]);
}

/* The firmware's table and the shared metrics file (which the tools check dumps against) must be the same list. */
static void test_the_metric_table_matches_the_shared_file(void)
{
    char *copy = strdup(fixture_text("fielddiag/metrics.tsv"));
    char *line = strtok(copy, "\n");
    int row = 0;

    TEST_ASSERT_NOT_NULL(line);                             /* the header */
    while ((line = strtok(NULL, "\n")) != NULL) {
        char name[64], kind[16], unit[16];

        TEST_ASSERT_TRUE_MESSAGE(row < (int)M_COUNT, "the file has more metrics than the table");
        TEST_ASSERT_EQUAL_INT(3, sscanf(line, "%63s %15s %15s", name, kind, unit));
        TEST_ASSERT_EQUAL_STRING(mfb_metrics[row].name, name);
        TEST_ASSERT_EQUAL_STRING(mfb_metrics[row].stat ? "stat" : "metric", kind);
        TEST_ASSERT_EQUAL_STRING(mfb_metrics[row].unit, unit);
        row++;
    }
    TEST_ASSERT_EQUAL_INT(M_COUNT, row);
    free(copy);
}

/* ---------------------------------------------------------------- the logging mode */

static mf_diag_log_t log_;
static const mf_diag_hdr_t log_hdr = {.mode = "log", .fw = "t", .model = "m", .board = "b", .mcu = "x", .encoder = "opus", .reset = "power",
                                      .scale = 100, .caps_json = "{}"};

static void feed_minute(void)
{
    for (int i = 0; i < 3000; i++) {
        mf_diag_log_frame(&log_, i % 10 == 0, i > 1000 && i < 1900, i % 50 == 0, 0, -62.4f);
    }
    mf_diag_log_minute(&log_, 60, 3987, 81, false, 38, "normal");
}

static void test_the_minute_record_counts_the_microphones_sleep_when_the_board_has_one(void)
{
    mf_diag_out_t o;

    mf_diag_log_init(&log_);
    mf_diag_log_enable(&log_, true, false);
    mf_diag_log_sleep(&log_, 41500, 1, 2, 3, "wake_stuck");
    feed_minute();
    mf_diag_log_sleep(&log_, 41500 + 59400, 1, 2, 3, "");
    feed_minute();                                                      /* the second minute: the changes, and the half second carried over */
    reset_text();
    mf_diag_out_init(&o, to_text, NULL);
    mf_diag_log_dump(&log_, &o, &log_hdr);
    TEST_ASSERT_NOT_NULL(strstr(text, "\"sleep_s\":41,\"wk_sp\":1,\"wk_no\":2,\"wk_fast\":3,\"ms_off\":\"wake_stuck\""));
    TEST_ASSERT_NOT_NULL(strstr(text, "\"sleep_s\":59,\"wk_sp\":0,\"wk_no\":0,\"wk_fast\":0}"));
    mf_diag_log_init(&log_);
    mf_diag_log_enable(&log_, true, false);
    feed_minute();                                                      /* a board without the feature has none of the keys */
    reset_text();
    mf_diag_out_init(&o, to_text, NULL);
    mf_diag_log_dump(&log_, &o, &log_hdr);
    TEST_ASSERT_NULL(strstr(text, "sleep_s"));
}

static void test_a_log_that_is_off_keeps_nothing(void)
{
    mf_diag_log_init(&log_);
    mf_diag_log_boot(&log_, 0, "power");
    feed_minute();
    mf_diag_log_conn(&log_, 5, true, 0);
    TEST_ASSERT_EQUAL_UINT32(0, log_.len);
    TEST_ASSERT_EQUAL_INT(-EPERM, mf_diag_log_clip(&log_, 5, "onset", 1000, (const uint8_t *)"abc", 3));
}

static void test_the_minute_record_counts_what_the_detector_saw(void)
{
    mf_diag_out_t o;

    mf_diag_log_init(&log_);
    mf_diag_log_enable(&log_, true, false);
    mf_diag_log_boot(&log_, 0, "watchdog");
    feed_minute();
    mf_diag_log_conn(&log_, 70, true, 0);
    mf_diag_log_conn(&log_, 160, false, 90);
    mf_diag_log_xfer(&log_, 160, 524288, 9100, 12);
    reset_text();
    mf_diag_out_init(&o, to_text, NULL);
    mf_diag_log_dump(&log_, &o, &log_hdr);
    TEST_ASSERT_NOT_NULL(strstr(text, "{\"k\":\"boot\",\"b\":1,\"t\":0,\"reset\":\"watchdog\"}"));
    TEST_ASSERT_NOT_NULL(strstr(text, "\"k\":\"min\",\"b\":1,\"t\":60,\"mv\":3987,\"pct\":81,\"chg\":0,\"floor\":-62.4,\"frames\":3000,"
                                      "\"voiced\":300,\"trig\":1,\"hang\":"));
    TEST_ASSERT_NOT_NULL(strstr(text, "\"rej_band\":60,"));
    TEST_ASSERT_NOT_NULL(strstr(text, "\"stall_ms\":38,\"adv\":\"normal\""));
    TEST_ASSERT_NOT_NULL(strstr(text, "\"ev\":\"down\",\"dur_s\":90}"));
    TEST_ASSERT_NOT_NULL(strstr(text, "\"k\":\"xfer\",\"b\":1,\"t\":160,\"bytes\":524288,\"ms\":9100,\"retries\":12}"));
    TEST_ASSERT_NOT_NULL(strstr(text, "MFDIAG-END crc="));
}

/* PRIVACY: nothing in a log names a unit, a peer or a position, and audio exists only after the owner opts in. */
static void test_no_audio_and_no_identifiers_without_opt_in(void)
{
    static const uint8_t audio[2000] = {0x4d, 0x46};
    mf_diag_out_t o;
    mf_capability_t c = mf_cap_dk2;
    char caps[1024];
    mf_diag_hdr_t h = log_hdr;

    strcpy(c.device_id, "dk2-aabbccddeeff0011");
    mf_diag_caps_json(&c, caps, sizeof(caps));
    h.caps_json = caps;
    mf_diag_log_init(&log_);
    mf_diag_log_enable(&log_, true, false);
    mf_diag_log_boot(&log_, 0, "power");
    feed_minute();
    mf_diag_log_conn(&log_, 70, true, 0);
    TEST_ASSERT_EQUAL_INT(-EPERM, mf_diag_log_clip(&log_, 71, "onset", 1500, audio, sizeof(audio)));
    reset_text();
    mf_diag_out_init(&o, to_text, NULL);
    mf_diag_log_dump(&log_, &o, &h);
    TEST_ASSERT_NULL(strstr(text, "\"k\":\"clip\""));
    TEST_ASSERT_NULL(strstr(text, "b64"));
    TEST_ASSERT_NULL(strstr(text, "device_id"));
    TEST_ASSERT_NULL(strstr(text, "aabbccddeeff0011"));
    TEST_ASSERT_NULL(strstr(text, "dk2-"));
    TEST_ASSERT_TRUE(strstr(text, "\"clips\":false") != NULL);
    /* no address shaped text anywhere: two hex digits, a colon, two hex digits */
    for (size_t i = 0; i + 4 < tlen; i++) {
        TEST_ASSERT_FALSE_MESSAGE(isxdigit((unsigned char)text[i]) && isxdigit((unsigned char)text[i + 1]) && text[i + 2] == ':' &&
                                      isxdigit((unsigned char)text[i + 3]) && isxdigit((unsigned char)text[i + 4]),
                                  "address shaped text");
    }
    /* clips switched on without logging do nothing, and logging off clears them */
    mf_diag_log_enable(&log_, false, true);
    TEST_ASSERT_FALSE(log_.clips);
}

static void test_clips_exist_only_when_the_owner_opted_in(void)
{
    static const uint8_t audio[2000] = {0x4d, 0x46, 0x01};
    mf_diag_out_t o;

    mf_diag_log_init(&log_);
    mf_diag_log_enable(&log_, true, true);
    mf_diag_log_boot(&log_, 0, "power");
    TEST_ASSERT_EQUAL_INT(0, mf_diag_log_clip(&log_, 71, "onset", 1500, audio, sizeof(audio)));
    TEST_ASSERT_EQUAL_INT(-E2BIG, mf_diag_log_clip(&log_, 72, "onset", 1500, audio, MF_DIAG_CLIP_MAX + 1));
    reset_text();
    mf_diag_out_init(&o, to_text, NULL);
    mf_diag_log_dump(&log_, &o, &log_hdr);
    TEST_ASSERT_NOT_NULL(strstr(text, "\"k\":\"clip\",\"b\":1,\"t\":71,\"why\":\"onset\",\"fmt\":\"opus16\",\"ms\":1500,\"b64\":\"TUYB"));
}

static void test_the_ring_drops_the_oldest_whole_records(void)
{
    mf_diag_out_t o;
    char *first;

    mf_diag_log_init(&log_);
    mf_diag_log_enable(&log_, true, false);
    for (uint32_t i = 0; i < 400; i++) {
        mf_diag_log_xfer(&log_, i, 1000 + i, 50, 0);
    }
    TEST_ASSERT_LESS_OR_EQUAL_UINT32(MF_DIAG_RING, log_.len);
    TEST_ASSERT_LESS_THAN_UINT32(400, log_.lines);
    reset_text();
    mf_diag_out_init(&o, to_text, NULL);
    mf_diag_log_dump(&log_, &o, &log_hdr);
    first = strstr(text, "\"k\":\"xfer\"");
    TEST_ASSERT_NOT_NULL(first);
    TEST_ASSERT_EQUAL_CHAR('{', first[-1]);                  /* a whole record at the start, never half of one */
    TEST_ASSERT_NOT_NULL(strstr(text, "\"t\":399,"));        /* and the newest is there */
}

static void test_the_log_survives_a_reboot_and_a_torn_write(void)
{
    simcard_t c;
    static mf_diag_log_t again;
    const uint64_t base = 1000;
    uint8_t sec[MF_SECTOR];

    sim_init(&c, 4096);
    mf_diag_log_init(&log_);
    mf_diag_log_enable(&log_, true, false);
    mf_diag_log_boot(&log_, 0, "power");
    feed_minute();
    TEST_ASSERT_EQUAL_INT(0, mf_diag_log_save(&log_, &c.hw, base));
    mf_diag_log_init(&again);
    TEST_ASSERT_EQUAL_INT(0, mf_diag_log_load(&again, &c.hw, base));
    TEST_ASSERT_TRUE(again.enabled);
    TEST_ASSERT_FALSE(again.clips);
    TEST_ASSERT_EQUAL_UINT32(1, again.boot);
    TEST_ASSERT_EQUAL_UINT32(log_.len, again.len);
    TEST_ASSERT_EQUAL_MEMORY(log_.ring, again.ring, log_.len);

    /* the next boot adds to it, and a second save goes to the other slot */
    mf_diag_log_boot(&again, 0, "watchdog");
    TEST_ASSERT_EQUAL_UINT32(2, again.boot);
    TEST_ASSERT_EQUAL_INT(0, mf_diag_log_save(&again, &c.hw, base));
    /* damage the newer slot: the older one is read, not nothing and not garbage */
    c.hw.read(c.hw.ctx, base + MF_DIAG_SNAP_SECTORS, sec, 1);
    sec[200] ^= 0x40;
    c.hw.write(c.hw.ctx, base + MF_DIAG_SNAP_SECTORS, sec, 1);
    mf_diag_log_init(&log_);
    TEST_ASSERT_EQUAL_INT(0, mf_diag_log_load(&log_, &c.hw, base));
    TEST_ASSERT_TRUE(log_.boot == 1 || log_.boot == 2);
    sim_free(&c);

    sim_init(&c, 4096);
    mf_diag_log_init(&log_);
    TEST_ASSERT_EQUAL_INT(-ENOENT, mf_diag_log_load(&log_, &c.hw, base));
    sim_free(&c);
}

/* ---------------------------------------------------------------- the benchmark's measurements */

static void fill_tone(int16_t *pcm, float amp, unsigned phase)
{
    for (unsigned i = 0; i < MF_FRAME_SAMPLES; i++) {
        pcm[i] = (int16_t)(amp * sinf(2.0f * 3.14159265f * 1000.0f * (float)(i + phase) / 16000.0f));
    }
}

static void test_the_analysis_finds_the_tone_and_the_level(void)
{
    int16_t pcm[MF_FRAME_SAMPLES];
    mfb_frame_t f;

    fill_tone(pcm, 8000.0f, 3);
    mfb_analyze(pcm, &f);
    TEST_ASSERT_FLOAT_WITHIN(60.0f, 5657.0f, f.rms);
    TEST_ASSERT_FLOAT_WITHIN(60.0f, 5657.0f, f.tone_rms);
    TEST_ASSERT_TRUE(f.tone_frac > 0.99f);
    TEST_ASSERT_INT_WITHIN(5, 8000, f.peak);
    TEST_ASSERT_INT_WITHIN(60, -15258, mfb_dbfs_milli(f.tone_rms));
    TEST_ASSERT_TRUE(mfb_tone_present(&f, 10.0f));
    TEST_ASSERT_FALSE(mfb_tone_present(&f, 3000.0f));             /* a loud room hides it */
}

static void test_noise_and_other_tones_are_not_the_reference(void)
{
    int16_t pcm[MF_FRAME_SAMPLES];
    mfb_frame_t f;
    uint32_t s = 7;

    for (unsigned i = 0; i < MF_FRAME_SAMPLES; i++) {
        s = s * 1664525u + 1013904223u;
        pcm[i] = (int16_t)((int32_t)(s >> 17) % 2001 - 1000);
    }
    mfb_analyze(pcm, &f);
    TEST_ASSERT_TRUE(f.tone_frac < 0.1f);
    TEST_ASSERT_FALSE(mfb_tone_present(&f, 5.0f));
    for (unsigned i = 0; i < MF_FRAME_SAMPLES; i++) {
        pcm[i] = (int16_t)(8000.0f * sinf(2.0f * 3.14159265f * 1300.0f * (float)i / 16000.0f));
    }
    mfb_analyze(pcm, &f);
    TEST_ASSERT_FALSE(mfb_tone_present(&f, 5.0f));
    TEST_ASSERT_EQUAL_INT32(-120000, mfb_dbfs_milli(0.0f));
}

static void test_the_test_signal_is_repeatable_and_speech_like(void)
{
    int16_t a[MF_FRAME_SAMPLES], b[MF_FRAME_SAMPLES];
    mfb_frame_t f;

    mfb_synth_frame(17, a);
    mfb_synth_frame(17, b);
    TEST_ASSERT_EQUAL_MEMORY(a, b, sizeof(a));
    mfb_analyze(a, &f);
    TEST_ASSERT_TRUE(f.rms > 300.0f);
    TEST_ASSERT_TRUE(f.peak < 32000);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_numbers_are_written_as_the_format_says);
    RUN_TEST(test_a_record_that_does_not_fit_is_an_error_not_a_truncation);
    RUN_TEST(test_the_dump_has_a_crc_over_its_lines);
    RUN_TEST(test_statistics);
    RUN_TEST(test_the_capability_record_carries_no_device_id);
    RUN_TEST(test_the_metric_table_matches_the_shared_file);
    RUN_TEST(test_the_minute_record_counts_the_microphones_sleep_when_the_board_has_one);
    RUN_TEST(test_a_log_that_is_off_keeps_nothing);
    RUN_TEST(test_the_minute_record_counts_what_the_detector_saw);
    RUN_TEST(test_no_audio_and_no_identifiers_without_opt_in);
    RUN_TEST(test_clips_exist_only_when_the_owner_opted_in);
    RUN_TEST(test_the_ring_drops_the_oldest_whole_records);
    RUN_TEST(test_the_log_survives_a_reboot_and_a_torn_write);
    RUN_TEST(test_the_analysis_finds_the_tone_and_the_level);
    RUN_TEST(test_noise_and_other_tones_are_not_the_reference);
    RUN_TEST(test_the_test_signal_is_repeatable_and_speech_like);
    return UNITY_END();
}
