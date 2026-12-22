/*
 * Native unit tests for the drDRO line protocol (transport-independent logic).
 * HAL/CMSIS are mocked (test/mocks); UART TX is captured for assertions.
 * Run: pio test -e native
 */
#include <unity.h>
#include <string.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include "Protocol.h"
#include "SettingsStore.h"
#include "Spindle.h"
#include "Settings.h"
#include "FollowError.h"
#include "FollowMonitor.h"

#include "ServoCadence.h"
#include <float.h>

int mockKernelLockDepth;
#include "ServoLimits.h"

/* ---- SettingsStore stubs (real impl is HW-only; no flash here) ----------- */
void    SettingsApply(rampsSharedData_t *s)      { (void)s; }
int     SettingsSave(const rampsSharedData_t *s) { (void)s; return 0; }
int     SettingsLoad(rampsSharedData_t *s)       { (void)s; return 1; }
int     SettingsBankSet(uint8_t bank)            { (void)bank; return 0; }
uint8_t SettingsActiveBank(void)                 { return 0; }
static int bootLevel = -1;                                /* spindle output at the jump */
void    EnterBootloader(void) { bootLevel = SpindleOutputLevel(); }  /* HW jump; stubbed */

static uint32_t tick;                                     /* mock millisecond clock */
uint32_t HAL_GetTick(void) { return tick; }

/* ---- Scales stub (encoder filter reprogram; captured for assertions) ----- */
static TIM_HandleTypeDef *filtHandle; static uint16_t filtValue; static int filtCalls;
void setScaleFilter(TIM_HandleTypeDef *t, uint16_t f) { filtHandle = t; filtValue = f; filtCalls++; }

/* ---- TX capture (called by the mock HAL_UART_Transmit) ------------------- */
static char   cap[2048];
static size_t capLen;
void MockUartCapture(const uint8_t *d, uint16_t n) {
  if (capLen + n < sizeof(cap)) { memcpy(cap + capLen, d, n); capLen += n; cap[capLen] = 0; }
}
static void capReset(void) { capLen = 0; cap[0] = 0; }

/* ---- fixtures ------------------------------------------------------------ */
static rampsSharedData_t shared;
static UART_HandleTypeDef huart;

void setUp(void)    { memset(&shared, 0, sizeof(shared)); ProtocolStart(&huart, &shared); capReset();
                      filtHandle = NULL; filtValue = 0; filtCalls = 0; bootLevel = -1; tick = 0; }
void tearDown(void) {}

/* run a (mutable) command line through the parser */
static void run(const char *line) {
  char buf[160];
  strncpy(buf, line, sizeof(buf) - 1); buf[sizeof(buf) - 1] = 0;
  ProtocolProcessLine(buf);
}
static uint8_t xor8(const char *s) { uint8_t c = 0; while (*s) c ^= (uint8_t)*s++; return c; }

/* ---- tests --------------------------------------------------------------- */
static void test_version(void) {
  run("version");
  TEST_ASSERT_NOT_NULL(strstr(cap, "version="));
  TEST_ASSERT_NOT_NULL(strstr(cap, "crc="));
}

static void test_help_lists_commands(void) {
  run("help");
  TEST_ASSERT_NOT_NULL(strstr(cap, "sta="));
  TEST_ASSERT_NOT_NULL(strstr(cap, "set="));
  TEST_ASSERT_NOT_NULL(strstr(cap, "settings="));
}

static void test_framing_ends_with_blank_line(void) {
  run("version");
  size_t L = strlen(cap);
  TEST_ASSERT_TRUE(L >= 2);
  TEST_ASSERT_EQUAL_STRING("\n\n", cap + L - 2);   /* crc line \n + terminator \n */
}

static void test_get_float_scalar(void) {
  shared.servo.maxSpeed = 720.0f;
  run("get servo.max");
  TEST_ASSERT_NOT_NULL(strstr(cap, "servo.max=720"));
}

static void test_set_float_scalar(void) {
  run("set servo.max 1000");
  TEST_ASSERT_EQUAL_FLOAT(1000.0f, shared.servo.maxSpeed);
}

static void test_servo_period_limits(void) {
  const float clock = 100000;
  TEST_ASSERT_EQUAL_UINT16(138, servoPeriod(clock, 720));
  TEST_ASSERT_EQUAL_UINT16(100, servoPeriod(clock, 1000));
  TEST_ASSERT_EQUAL_UINT16(1, servoPeriod(clock, clock));
  TEST_ASSERT_EQUAL_UINT16(1, servoPeriod(clock, FLT_MAX));
  TEST_ASSERT_EQUAL_UINT16(UINT16_MAX, servoPeriod(clock, 1));
  TEST_ASSERT_EQUAL_UINT16(UINT16_MAX, servoPeriod(clock, FLT_MIN));
  TEST_ASSERT_EQUAL_UINT16(UINT16_MAX, servoPeriod(clock, 0));
  TEST_ASSERT_EQUAL_UINT16(UINT16_MAX, servoPeriod(clock, -1));
}

static void test_set_get_index_speed(void) {
  run("set servo.idx 200");
  TEST_ASSERT_EQUAL_FLOAT(200.0f, shared.servo.indexSpeed);
  run("get servo.idx");
  TEST_ASSERT_NOT_NULL(strstr(cap, "servo.idx=200"));
}

static void test_set_array_element(void) {
  run("set scales.num 2 7");
  TEST_ASSERT_EQUAL_INT32(7, shared.scales[2].syncRatioNum);
  TEST_ASSERT_EQUAL_INT32(0, shared.scales[0].syncRatioNum);   /* others untouched */
}

static void test_set_zero_divisor_rejected(void) {
  shared.scales[1].syncRatioDen = 100;
  run("set scales.den 1 0");
  TEST_ASSERT_NOT_NULL(strstr(cap, "error=value out of range"));
  TEST_ASSERT_EQUAL_INT32(100, shared.scales[1].syncRatioDen);
  capReset();
  run("set scales.den 1 -5");                         /* negative stays legal */
  TEST_ASSERT_EQUAL_INT32(-5, shared.scales[1].syncRatioDen);
}

static void test_get_array_grouped(void) {
  shared.scales[0].syncRatioNum = 1; shared.scales[1].syncRatioNum = 2;
  shared.scales[2].syncRatioNum = 3; shared.scales[3].syncRatioNum = 4;
  run("get scales.num");
  TEST_ASSERT_NOT_NULL(strstr(cap, "scales.num=1,2,3,4"));
}

static void test_servo_desired_is_read_only(void) {
  shared.servo.currentSteps = 1234;
  shared.servo.desiredSteps = UINT32_MAX;
  shared.servo.stepsToGo = -42;
  run("get servo.desired");
  TEST_ASSERT_NOT_NULL(strstr(cap, "servo.desired=4294967295\n"));
  capReset();
  run("set servo.desired 42");
  TEST_ASSERT_NOT_NULL(strstr(cap, "error=read-only"));
  TEST_ASSERT_EQUAL_UINT32(UINT32_MAX, shared.servo.desiredSteps);
  capReset();
  run("sta");
  TEST_ASSERT_NULL(strstr(cap, "servo.desired="));
}

static void test_sta(void) {
  shared.scales[0].position = 10; shared.scales[1].position = 20;
  shared.scales[0].speed = 5;
  shared.servo.currentSteps = 1234; shared.servo.currentSpeed = 7.5f;
  shared.servo.stepsToGo = -42; shared.fastData.servoMode = 2;
  run("sta");
  TEST_ASSERT_NOT_NULL(strstr(cap, "scales.pos=10,20,0,0"));
  TEST_ASSERT_NOT_NULL(strstr(cap, "scales.speed=5,0,0,0"));
  TEST_ASSERT_NOT_NULL(strstr(cap, "servo.pos=1234"));
  TEST_ASSERT_NOT_NULL(strstr(cap, "servo.speed=7.5"));
  TEST_ASSERT_NOT_NULL(strstr(cap, "servo.tgt=-42"));
  TEST_ASSERT_NOT_NULL(strstr(cap, "servo.mode=2"));
}

static void test_sta_reports_live_sync_flags(void) {
  shared.scales[0].syncEnable = 1;
  shared.scales[3].syncEnable = 1;
  run("sta");
  TEST_ASSERT_NOT_NULL(strstr(cap, "scales.sync=1,0,0,1\n"));

  capReset();
  shared.scales[0].syncEnable = 0;
  shared.scales[1].syncEnable = 1;
  run("sta");
  TEST_ASSERT_NOT_NULL(strstr(cap, "scales.sync=0,1,0,1\n"));
  TEST_ASSERT_EQUAL_UINT16(0, shared.fastData.servoMode);
}

static void test_settings_dumps_all(void) {
  run("settings");
  TEST_ASSERT_NOT_NULL(strstr(cap, "scales.pos="));
  TEST_ASSERT_NOT_NULL(strstr(cap, "servo.max="));
  TEST_ASSERT_NOT_NULL(strstr(cap, "diag.cycles="));
  TEST_ASSERT_NOT_NULL(strstr(cap, "servo.desired="));
}

static void test_error_unknown_command(void) {
  run("frobnicate");
  TEST_ASSERT_NOT_NULL(strstr(cap, "error=unknown command"));
}

static void test_error_unknown_variable(void) {
  run("get nope.var");
  TEST_ASSERT_NOT_NULL(strstr(cap, "error=unknown variable"));
}

static void test_error_readonly(void) {
  run("set scales.speed 0 5");
  TEST_ASSERT_NOT_NULL(strstr(cap, "error=read-only"));
  TEST_ASSERT_EQUAL_INT32(0, shared.scales[0].speed);
}

static void test_error_bad_index(void) {
  run("set scales.num 9 1");
  TEST_ASSERT_NOT_NULL(strstr(cap, "error=bad index"));
}

static void test_error_out_of_range_u16(void) {
  run("set servo.mode 99999");
  TEST_ASSERT_NOT_NULL(strstr(cap, "error=value out of range"));
}

/* ---- servo float settings: range checks ----------------------------------- */
/* Compare bit patterns: under -Ofast a float compare cannot be trusted with NaN. */
static uint32_t bitsOf(float f) { uint32_t u; memcpy(&u, &f, sizeof(u)); return u; }

static void expectSet(const char *name, const char *value, int ok) {
  float *field[] = { &shared.servo.maxSpeed, &shared.servo.acceleration,
                     &shared.servo.jogSpeed, &shared.servo.indexSpeed };
  const char *names[] = { "servo.max", "servo.acc", "servo.jog", "servo.idx" };
  int i = 0;
  while (strcmp(name, names[i]) != 0) i++;
  char line[64];
  snprintf(line, sizeof(line), "set %s %s", name, value);
  *field[i] = 123.0f;
  capReset();
  run(line);
  if (ok) {
    TEST_ASSERT_NULL_MESSAGE(strstr(cap, "error="), line);
    TEST_ASSERT_EQUAL_HEX32_MESSAGE(bitsOf(strtof(value, NULL)), bitsOf(*field[i]), line);
  } else {
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(cap, "error=value out of range"), line);
    TEST_ASSERT_EQUAL_HEX32_MESSAGE(bitsOf(123.0f), bitsOf(*field[i]), line);
  }
}

static void test_servo_floats_reject_unusable(void) {
  const char *names[] = { "servo.max", "servo.acc", "servo.jog", "servo.idx" };
  const char *bad[] = { "nan", "-nan", "inf", "-inf", "1e39", "1e30", "-1e30", "abc" };
  for (unsigned n = 0; n < 4; n++)
    for (unsigned b = 0; b < sizeof(bad) / sizeof(bad[0]); b++) expectSet(names[n], bad[b], 0);
  expectSet("servo.max", "-1", 0);
  expectSet("servo.max", "100001", 0);
  expectSet("servo.acc", "-1", 0);
  expectSet("servo.acc", "0", 0);
  expectSet("servo.acc", "0.5", 0);
  expectSet("servo.acc", "10000001", 0);
  expectSet("servo.jog", "100001", 0);
  expectSet("servo.jog", "-100001", 0);
  expectSet("servo.idx", "-1", 0);
  expectSet("servo.idx", "100001", 0);
}

static void test_servo_floats_accept_bounds(void) {
  expectSet("servo.max", "0", 1);
  expectSet("servo.max", "100000", 1);
  expectSet("servo.acc", "1", 1);
  expectSet("servo.acc", "10000000", 1);
  expectSet("servo.jog", "-100000", 1);
  expectSet("servo.jog", "-250.5", 1);
  expectSet("servo.jog", "100000", 1);
  expectSet("servo.idx", "0", 1);
  expectSet("servo.idx", "100000", 1);
}

/* -0 would make updateSpeedTask compute clock / -0 = -inf, hence a zero step divider. */
static void test_servo_negative_zero_stored_positive(void) {
  run("set servo.max -0");
  TEST_ASSERT_EQUAL_HEX32(0, bitsOf(shared.servo.maxSpeed));
}

static void test_stored_servo_settings_sanitized(void) {
  servo_t s = {0};
  s.maxSpeed = strtof("nan", NULL);
  s.acceleration = 0.0f;
  s.jogSpeed = strtof("-inf", NULL);
  s.indexSpeed = -5.0f;
  servoSettingsSanitize(&s);
  TEST_ASSERT_EQUAL_FLOAT(720.0f, s.maxSpeed);
  TEST_ASSERT_EQUAL_FLOAT(120.0f, s.acceleration);
  TEST_ASSERT_EQUAL_HEX32(0, bitsOf(s.jogSpeed));
  TEST_ASSERT_EQUAL_HEX32(0, bitsOf(s.indexSpeed));

  s.maxSpeed = 5000.0f; s.acceleration = 800.0f; s.jogSpeed = -300.0f; s.indexSpeed = 200.0f;
  servoSettingsSanitize(&s);
  TEST_ASSERT_EQUAL_FLOAT(5000.0f, s.maxSpeed);
  TEST_ASSERT_EQUAL_FLOAT(800.0f, s.acceleration);
  TEST_ASSERT_EQUAL_FLOAT(-300.0f, s.jogSpeed);
  TEST_ASSERT_EQUAL_FLOAT(200.0f, s.indexSpeed);
}

/* ---- encoder input filter (scales.filt) ----------------------------------- */
static void test_set_filter_applies_live(void) {
  static TIM_HandleTypeDef tim2;
  shared.scales[1].timerHandle = &tim2;
  run("set scales.filt 1 9");
  TEST_ASSERT_NULL(strstr(cap, "error="));
  TEST_ASSERT_EQUAL_UINT16(9, shared.scales[1].filterValue);
  TEST_ASSERT_EQUAL_INT(1, filtCalls);                  /* reprogrammed the hardware... */
  TEST_ASSERT_EQUAL_PTR(&tim2, filtHandle);             /* ...on the right timer         */
  TEST_ASSERT_EQUAL_UINT16(9, filtValue);
}

static void test_filter_out_of_range_rejected(void) {
  run("set scales.filt 0 16");                          /* ICxF is 4-bit: 0..15 */
  TEST_ASSERT_NOT_NULL(strstr(cap, "error=value out of range"));
  TEST_ASSERT_EQUAL_UINT16(0, shared.scales[0].filterValue);
  TEST_ASSERT_EQUAL_INT(0, filtCalls);
}

static void test_filter_get_grouped(void) {
  for (int i = 0; i < SCALES_COUNT; i++) shared.scales[i].filterValue = (uint16_t)(i + 2);
  run("get scales.filt");
  TEST_ASSERT_NOT_NULL(strstr(cap, "scales.filt=2,3,4,5"));
}

static void test_load_reapplies_filters(void) {
  run("load");
  TEST_ASSERT_EQUAL_INT(SCALES_COUNT, filtCalls);       /* one reprogram per scale */
}

static void test_checksum_valid_accepted(void) {
  char line[64]; const char *body = "set servo.max 50";
  sprintf(line, "%s*%02X", body, xor8(body));
  run(line);
  TEST_ASSERT_NULL(strstr(cap, "error="));
  TEST_ASSERT_EQUAL_FLOAT(50.0f, shared.servo.maxSpeed);
}

static void test_checksum_invalid_rejected(void) {
  char line[64]; const char *body = "set servo.max 50";
  sprintf(line, "%s*%02X", body, (uint8_t)(xor8(body) ^ 0xFF));   /* deliberately wrong */
  run(line);
  TEST_ASSERT_NOT_NULL(strstr(cap, "error=bad checksum"));
  TEST_ASSERT_EQUAL_FLOAT(0.0f, shared.servo.maxSpeed);           /* not applied */
}

static void test_checksum_bad_hex_rejected(void) {
  run("version*ZZ");
  TEST_ASSERT_NOT_NULL(strstr(cap, "error=bad checksum"));
}

static void test_empty_repeats_last(void) {
  shared.scales[0].position = 42;
  run("sta");
  capReset();
  run("");                                   /* empty line → repeat */
  TEST_ASSERT_NOT_NULL(strstr(cap, "scales.pos=42"));
}

static void test_empty_with_no_history(void) {
  run("");
  TEST_ASSERT_NOT_NULL(strstr(cap, "error=no previous command"));
}

static void test_feed_bytes_crlf_single_line(void) {
  const char *cmd = "version\r\n";
  for (const char *p = cmd; *p; ++p) ProtocolFeedByte((uint8_t)*p);
  TEST_ASSERT_TRUE(ProtocolLineReady());
  ProtocolService();
  TEST_ASSERT_NOT_NULL(strstr(cap, "version="));
  TEST_ASSERT_FALSE(ProtocolLineReady());    /* \n after \r must not re-trigger */
}

static void test_activity_increments(void) {
  uint32_t before = ProtocolActivity();
  ProtocolFeedByte('s'); ProtocolFeedByte('t'); ProtocolFeedByte('a'); ProtocolFeedByte('\n');
  ProtocolService();
  TEST_ASSERT_EQUAL_UINT32(before + 1, ProtocolActivity());
}

/* ---- dual-bank / settings commands -------------------------------------- */
static void test_reset_acks(void) {
  run("reset");
  TEST_ASSERT_NOT_NULL(strstr(cap, "reset=ok"));
}
static void test_save_ok_when_idle(void) {
  shared.fastData.servoMode = 0;          /* motion stopped */
  run("save");
  TEST_ASSERT_NOT_NULL(strstr(cap, "save=ok"));
}
static void test_save_ok_during_motion(void) {
  shared.fastData.servoMode = 2;          /* jog: motion active — still allowed */
  run("save");                            /* RAM-resident ISR keeps stepping during the write */
  TEST_ASSERT_NOT_NULL(strstr(cap, "save=ok"));
}
static void test_bank_reports_active(void) {
  run("bank");
  TEST_ASSERT_NOT_NULL(strstr(cap, "bank.active="));
}
static void test_bank_select_ok(void) {
  shared.fastData.servoMode = 0;
  run("bank 1");
  TEST_ASSERT_NOT_NULL(strstr(cap, "bank.active=1"));
}
static void test_rollback_acks(void) {
  run("rollback");                          /* stub SettingsActiveBank()==0 -> other=1 */
  TEST_ASSERT_NOT_NULL(strstr(cap, "rollback=1"));
}

/* ---- following error: calculation ---------------------------------------- */
static followError_t fe;
static void follow(int32_t num, int32_t den, uint32_t tol, uint32_t refSteps, int32_t refPos) {
  followConfig_t c = { .scale = 0, .num = num, .den = den, .tolerance = tol };
  TEST_ASSERT_EQUAL_INT(0, FollowErrorStart(&fe, &c, refSteps, refPos, refSteps, refPos));
}
static void expectFollow(int32_t error, int alarm) {
  TEST_ASSERT_EQUAL_UINT16(1, fe.valid);
  TEST_ASSERT_EQUAL_INT32(error, fe.error);
  TEST_ASSERT_EQUAL_UINT16(alarm, fe.alarm);
}

static void test_follow_nonzero_start_forward_reverse(void) {
  follow(1, 1, 0, 50000, -1234);
  expectFollow(0, 0);
  FollowErrorUpdate(&fe, 50400, -834);  expectFollow(0, 0);    /* +400 / +400 */
  FollowErrorUpdate(&fe, 49000, -2234); expectFollow(0, 0);    /* reversed past the start */
}
static void test_follow_signed_fraction(void) {
  follow(-5, 2, 0, 100, 1000);                /* reversed encoder, 2.5 counts per step */
  FollowErrorUpdate(&fe, 104, 990);  expectFollow(0, 0);
  FollowErrorUpdate(&fe, 96, 1010);  expectFollow(0, 0);
}
static void test_follow_rounds_half_away_from_zero(void) {
  follow(1, 2, 0, 100, 0);
  FollowErrorUpdate(&fe, 101, 1);  expectFollow(0, 0);        /* +0.5 predicts +1 */
  FollowErrorUpdate(&fe, 99, -1);  expectFollow(0, 0);        /* -0.5 predicts -1 */
  follow(1, 3, 0, 100, 0);
  FollowErrorUpdate(&fe, 101, 0);  expectFollow(0, 0);        /* 0.33 predicts 0 */
  FollowErrorUpdate(&fe, 102, 1);  expectFollow(0, 0);        /* 0.67 predicts 1 */
}
static void test_follow_fraction_does_not_accumulate_rounding(void) {
  follow(1, 3, 0, 0, 0);
  for (int i = 1; i <= 3000; i++) FollowErrorUpdate(&fe, (uint32_t)i, (i + 1) / 3);
  expectFollow(0, 0);
}
static void test_follow_tolerance_edge_and_recovery(void) {
  follow(1, 1, 10, 0, 0);
  FollowErrorUpdate(&fe, 100, 110); expectFollow(10, 0);
  FollowErrorUpdate(&fe, 100, 111); expectFollow(11, 1);
  FollowErrorUpdate(&fe, 100, 90);  expectFollow(-10, 0);     /* recovers: not latched */
  FollowErrorUpdate(&fe, 100, 89);  expectFollow(-11, 1);
  FollowErrorUpdate(&fe, 100, 100); expectFollow(0, 0);
}
static void test_follow_counter_wrap(void) {
  follow(1, 1, 0, 0xFFFFFFF0U, INT32_MAX - 15);
  FollowErrorUpdate(&fe, 0x10U, INT32_MIN + 16);  expectFollow(0, 0);   /* +32 across both */
  FollowErrorUpdate(&fe, 0xFFFFFFF0U, INT32_MAX - 15);  expectFollow(0, 0);
}
static void test_follow_travel_beyond_32_bits(void) {
  uint32_t steps = 0; uint32_t pos = 0;
  follow(2, 1, 0, 0, 0);
  for (int i = 0; i < 12; i++) {                               /* 6e9 steps in total */
    steps += 500000000U; pos += 1000000000U;
    FollowErrorUpdate(&fe, steps, (int32_t)pos);
    expectFollow(0, 0);
  }
}
static void test_follow_error_saturates(void) {
  follow(FOLLOW_RATIO_MAX, 1, INT32_MAX, 0, 0);
  FollowErrorUpdate(&fe, 1000000, 0);  expectFollow(INT32_MIN, 1);
  FollowErrorUpdate(&fe, (uint32_t)-1000000, 0);  expectFollow(INT32_MAX, 1);
}
static void test_follow_invalid_config_changes_nothing(void) {
  follow(3, 4, 5, 10, 20);
  followError_t before = fe;
  const followConfig_t bad[] = {
    { 0, 0, 1, 1 }, { 0, 1, 0, 1 }, { 0, 1, -1, 1 },
    { 0, FOLLOW_RATIO_MAX + 1, 1, 1 }, { 0, -FOLLOW_RATIO_MAX - 1, 1, 1 },
    { 0, 1, FOLLOW_RATIO_MAX + 1, 1 }, { 0, 1, 1, 0x80000000U },
  };
  for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
    TEST_ASSERT_EQUAL_INT(-1, FollowErrorStart(&fe, &bad[i], 0, 0, 0, 0));
    TEST_ASSERT_EQUAL_MEMORY(&before, &fe, sizeof(fe));
  }
}
static void test_follow_explicit_reference_offset(void) {
  followConfig_t c = { .scale = 0, .num = 1, .den = 1, .tolerance = 2 };
  FollowErrorStart(&fe, &c, 1000, 500, 1100, 597);
  expectFollow(-3, 1);
}
static void test_follow_invalidate(void) {
  follow(1, 1, 0, 0, 0);
  FollowErrorUpdate(&fe, 0, 7);
  FollowErrorInvalidate(&fe);
  FollowErrorUpdate(&fe, 0, 99);              /* ignored */
  TEST_ASSERT_EQUAL_UINT16(0, fe.valid);
  TEST_ASSERT_EQUAL_UINT16(0, fe.alarm);
  TEST_ASSERT_EQUAL_INT32(0, fe.error);
  TEST_ASSERT_EQUAL_INT32(1, fe.num);         /* config still readable */
}
/* A repeatable discrepancy: 4 encoder counts per step, and from step 1000 the
 * motor stalls for 30 pulses. Tolerance 40 counts = 10 lost steps. */
static void test_follow_simulated_lost_steps(void) {
  int32_t shaft = 8000, alarmAt = -1;
  follow(4, 1, 40, 200, shaft);
  for (int step = 1; step <= 2000; step++) {
    if (step <= 1000 || step > 1030) shaft += 4;
    FollowErrorUpdate(&fe, 200U + (uint32_t)step, shaft);
    if (fe.alarm && alarmAt < 0) alarmAt = step;
  }
  TEST_ASSERT_EQUAL_INT(1011, alarmAt);       /* the 11th lost step */
  expectFollow(-120, 1);
}

/* ---- following error: protocol + sampling -------------------------------- */
static void expectReply(const char *line) {
  char want[64]; snprintf(want, sizeof(want), "%s\n", line);
  TEST_ASSERT_NOT_NULL_MESSAGE(strstr(cap, want), line);
}
static void send(const char *line) { capReset(); run(line); }
static void poll(void) { FollowMonitorPoll(&shared); TEST_ASSERT_EQUAL_INT(0, mockKernelLockDepth); }

static void test_link_boots_off(void) {
  shared.scales[0].position = 999; poll();
  send("link");
  expectReply("link.valid=0"); expectReply("link.alarm=0"); expectReply("link.error=0");
}
static void test_link_start_captures_reference(void) {
  shared.servo.currentSteps = 700; shared.scales[2].position = -300;
  send("link 2 -4 1 8");
  TEST_ASSERT_NULL(strstr(cap, "error=v"));
  expectReply("link.valid=1"); expectReply("link.error=0"); expectReply("link.scale=2");
  expectReply("link.num=-4"); expectReply("link.den=1"); expectReply("link.tol=8");
  expectReply("link.refsteps=700"); expectReply("link.refpos=-300");
  TEST_ASSERT_EQUAL_INT(0, mockKernelLockDepth);
  shared.servo.currentSteps = 710; shared.scales[2].position = -349;
  poll();
  send("get link.error"); expectReply("link.error=-9");
  send("get link.alarm"); expectReply("link.alarm=1");
}
static void test_link_explicit_reference(void) {
  shared.servo.currentSteps = 110; shared.scales[1].position = 60;
  send("link 1 1 1 2 100 45");
  expectReply("link.error=5"); expectReply("link.alarm=1");
  expectReply("link.refsteps=100"); expectReply("link.refpos=45");
  expectReply("link.steps=110"); expectReply("link.pos=60");
}
static void test_link_uses_emitted_not_requested_steps(void) {
  send("link 0 1 1 0");
  shared.servo.desiredSteps = 100000;           /* requested far ahead of pulses */
  poll();
  send("link"); expectReply("link.error=0"); expectReply("link.alarm=0");
  shared.servo.currentSteps = 3; shared.scales[0].position = 3;
  poll();
  send("link"); expectReply("link.error=0"); expectReply("link.steps=3");
}
static void test_link_rejects_without_changing_active(void) {
  send("link 1 3 4 25");
  followError_t before = shared.follow;
  const char *bad[] = {
    "link 4 1 1 1", "link -1 1 1 1", "link 0 0 1 1", "link 0 1 0 1", "link 0 1 -1 1",
    "link 0 1000001 1 1", "link 0 1 1000001 1", "link 0 1 1 -1", "link 0 1 1 2147483648",
    "link 0 1x 1 1", "link 0 99999999999999999999 1 1", "link 0 1 1 1 -1 0",
    "link 0 1 1 1 0 2147483648",
  };
  for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
    send(bad[i]);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(cap, "error=value out of range"), bad[i]);
    TEST_ASSERT_EQUAL_MEMORY_MESSAGE(&before, &shared.follow, sizeof(before), bad[i]);
  }
  const char *usage[] = { "link 0", "link 0 1 1", "link 0 1 1 1 5", "link 0 1 1 1 5 5 5", "link on" };
  for (unsigned i = 0; i < sizeof(usage) / sizeof(usage[0]); i++) {
    send(usage[i]);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(cap, "error=usage: link"), usage[i]);
    TEST_ASSERT_EQUAL_MEMORY_MESSAGE(&before, &shared.follow, sizeof(before), usage[i]);
  }
  send("set link.tol 1"); expectReply("error=read-only");
  send("set link.num 1"); expectReply("error=read-only");
}
static void test_link_off(void) {
  send("link 1 3 4 25");
  send("link off");
  expectReply("link.valid=0"); expectReply("link.num=0"); expectReply("link.tol=0");
}
static void test_link_rewritten_feedback_position_invalidates(void) {
  send("link 1 1 1 0");
  shared.scales[1].position = 9; poll();
  send("set scales.pos 0 0");                   /* another scale: reference stands */
  send("link"); expectReply("link.valid=1"); expectReply("link.error=9");
  send("set scales.pos 1 junk");                /* rejected write: reference stands */
  send("link"); expectReply("link.valid=1");
  send("set scales.pos 1 0");
  poll();
  send("link");
  expectReply("link.valid=0"); expectReply("link.alarm=0"); expectReply("link.error=0");
  expectReply("link.scale=1");
  send("link 1 1 1 0");                         /* a new start recovers */
  expectReply("link.valid=1"); expectReply("link.error=0");
}
static void test_link_monitor_leaves_motion_alone(void) {
  send("link 0 1 1 0");
  shared.fastData.servoMode = 1; shared.servo.desiredSteps = 40; shared.servo.stepsToGo = 5;
  shared.servo.currentSpeed = 12.0f; shared.scales[0].syncEnable = 1;
  shared.scales[0].position = 500;              /* large discrepancy */
  rampsSharedData_t before = shared;
  poll();
  TEST_ASSERT_EQUAL_UINT16(1, shared.follow.alarm);
  before.follow = shared.follow;
  TEST_ASSERT_EQUAL_MEMORY(&before, &shared, sizeof(shared));
}
static void test_link_empty_line_never_replays_a_change(void) {
  send("link 0 1 1 5");
  shared.scales[0].position = 50; poll();
  send("");                                     /* reconnect flush, stray Enter */
  expectReply("link.error=50"); expectReply("link.alarm=1"); expectReply("link.refpos=0");

  send("  link 0 1 1 5*7F");                    /* rejected (bad checksum) */
  send("");
  expectReply("link.error=50"); expectReply("link.refpos=0");

  send("link off");
  FollowMonitorStart(&shared, &(followConfig_t){ 0, 1, 1, 5 }, NULL, NULL);
  send("");                                     /* must not turn it off again */
  expectReply("link.valid=1");

  send("link 0 0 1 5");                         /* rejected values */
  send("");
  TEST_ASSERT_NULL(strstr(cap, "error=value"));
  expectReply("link.valid=1");

  send("link");                                 /* the read-only form repeats */
  shared.scales[0].position = 58; poll();
  send("");
  expectReply("link.error=8");
}
static void test_link_in_settings_not_in_sta(void) {
  send("settings"); expectReply("link.valid=0"); expectReply("link.pos=0");
  send("sta"); TEST_ASSERT_NULL(strstr(cap, "link."));
}

/* ---- settings: CRC / validate / defaults / ping-pong pick (pure logic) ---- */
static void test_settings_crc32_vector(void) {
  TEST_ASSERT_EQUAL_HEX32(0xCBF43926, settings_crc32("123456789", 9));  /* CRC-32/ISO-HDLC */
}
static void test_settings_seal_validate(void) {
  settings_t s; settings_defaults(&s);
  TEST_ASSERT_TRUE(settings_valid(&s));
  ((uint8_t *)&s)[12] ^= 0xFF;                /* corrupt a byte inside the CRC-covered range */
  TEST_ASSERT_FALSE(settings_valid(&s));
}
static void test_settings_crc_is_first_field(void) {
  /* The forward-compat contract: crc at offset 0, then magic/version/used_size. */
  TEST_ASSERT_EQUAL_UINT(0, offsetof(settings_t, crc));
  TEST_ASSERT_EQUAL_UINT(4, offsetof(settings_t, magic));
  TEST_ASSERT_EQUAL_UINT(10, offsetof(settings_t, used_size));
}
static void test_settings_forward_compat_shorter_image(void) {
  /* Image written by an OLDER firmware predating servo_index: used_size stops before it
   * and the CRC covers only that prefix. We must still validate, preserve known fields,
   * and DEFAULT the appended field (never read the stale tail). */
  settings_t older, out;
  settings_defaults(&older);
  older.servo_max   = 999.0f;
  older.servo_index = 12345.0f;               /* garbage in the not-yet-existing tail */
  older.used_size   = (uint16_t)offsetof(settings_t, servo_index);
  older.crc = settings_crc32((const uint8_t *)&older + 4U, (uint32_t)older.used_size - 4U);

  TEST_ASSERT_TRUE(settings_valid(&older));
  settings_load_one(&older, &out);
  TEST_ASSERT_EQUAL_FLOAT(999.0f, out.servo_max);    /* known field preserved */
  TEST_ASSERT_EQUAL_FLOAT(0.0f, out.servo_index);    /* appended field defaulted, not garbage */
  TEST_ASSERT_EQUAL_UINT16(sizeof(settings_t), out.used_size);
}
static void test_settings_forward_compat_longer_image(void) {
  /* Image from a NEWER firmware with extra trailing bytes our struct doesn't know: still
   * validate (length-based CRC over the stored bytes) and read our known fields. */
  uint8_t buf[sizeof(settings_t) + 8];
  settings_t *newer = (settings_t *)buf;
  settings_defaults(newer);
  newer->servo_index = 42.0f;
  for (unsigned i = 0; i < 8; i++) buf[sizeof(settings_t) + i] = (uint8_t)(0xA0 + i);
  newer->used_size = (uint16_t)(sizeof(settings_t) + 8U);
  newer->crc = settings_crc32(buf + 4U, (uint32_t)newer->used_size - 4U);

  TEST_ASSERT_TRUE(settings_valid(newer));
  settings_t out;
  settings_load_one(newer, &out);
  TEST_ASSERT_EQUAL_FLOAT(42.0f, out.servo_index);   /* known field read; unknown tail ignored */
  TEST_ASSERT_EQUAL_UINT16(sizeof(settings_t), out.used_size);
}
static void test_settings_defaults(void) {
  settings_t s; settings_defaults(&s);
  TEST_ASSERT_EQUAL_INT32(100, s.scale_den[0]);
  TEST_ASSERT_EQUAL_FLOAT(720.0f, s.servo_max);
  TEST_ASSERT_EQUAL_FLOAT(0.0f, s.servo_index);
  TEST_ASSERT_EQUAL_UINT8(0xFF, s.loaded_bank);
  TEST_ASSERT_EQUAL_UINT32(0, s.seq);
  for (unsigned i = 0; i < SETTINGS_SCALES; i++)
    TEST_ASSERT_EQUAL_UINT16(5, s.scale_filter[i]);
}
static void test_settings_forward_compat_pre_filter_image(void) {
  /* Image written by a v3 firmware predating scale_filter: the appended array must
   * come back as the default (5), not whatever the stale tail bytes contain. */
  settings_t older, out;
  settings_defaults(&older);
  for (unsigned i = 0; i < SETTINGS_SCALES; i++) older.scale_filter[i] = 0xEEEE;
  older.used_size = (uint16_t)offsetof(settings_t, scale_filter);
  older.crc = settings_crc32((const uint8_t *)&older + 4U, (uint32_t)older.used_size - 4U);

  TEST_ASSERT_TRUE(settings_valid(&older));
  settings_load_one(&older, &out);
  for (unsigned i = 0; i < SETTINGS_SCALES; i++)
    TEST_ASSERT_EQUAL_UINT16(5, out.scale_filter[i]);
}
static void test_settings_pick_newest_seq(void) {
  settings_t a, b, out;
  settings_defaults(&a); a.active_bank = 0; a.seq = 5; settings_seal(&a);
  settings_defaults(&b); b.active_bank = 1; b.seq = 7; settings_seal(&b);
  TEST_ASSERT_EQUAL_INT(1, settings_pick(&a, &b, &out));
  TEST_ASSERT_EQUAL_UINT8(1, out.active_bank);            /* b has the newer seq */
  a.seq = 9; settings_seal(&a);
  TEST_ASSERT_EQUAL_INT(1, settings_pick(&a, &b, &out));
  TEST_ASSERT_EQUAL_UINT8(0, out.active_bank);            /* now a is newer */
}
static void test_settings_pick_validity_fallback(void) {
  settings_t a, b, out;
  settings_defaults(&a); a.active_bank = 0; settings_seal(&a);
  settings_defaults(&b); b.magic = 0;                     /* b invalid */
  TEST_ASSERT_EQUAL_INT(1, settings_pick(&a, &b, &out));
  TEST_ASSERT_EQUAL_UINT8(0, out.active_bank);            /* picks the only valid one */
  a.magic = 0;                                            /* now neither valid */
  TEST_ASSERT_EQUAL_INT(0, settings_pick(&a, &b, &out));
  TEST_ASSERT_TRUE(settings_valid(&out));                 /* defaults are returned, sealed */
}

/* ---- spindle run request: state machine ---------------------------------- */
static void assertSpindle(const spindleState_t *s, bool run, bool held) {
  TEST_ASSERT_EQUAL(run, s->run);
  TEST_ASSERT_EQUAL(held, s->stopHeld);
}
static void test_spindle_step_start_stop_clear_start(void) {
  spindleState_t s = {0};
  TEST_ASSERT_TRUE(SpindleStep(&s, SPINDLE_EV_START));    assertSpindle(&s, true,  false);
  TEST_ASSERT_TRUE(SpindleStep(&s, SPINDLE_EV_START));    assertSpindle(&s, true,  false);
  TEST_ASSERT_TRUE(SpindleStep(&s, SPINDLE_EV_STOP));     assertSpindle(&s, false, true);
  TEST_ASSERT_FALSE(SpindleStep(&s, SPINDLE_EV_START));   assertSpindle(&s, false, true);
  TEST_ASSERT_TRUE(SpindleStep(&s, SPINDLE_EV_RELEASE));  assertSpindle(&s, false, false);
  TEST_ASSERT_TRUE(SpindleStep(&s, 0));                   assertSpindle(&s, false, false);
  TEST_ASSERT_TRUE(SpindleStep(&s, SPINDLE_EV_START));    assertSpindle(&s, true,  false);
}
static void test_spindle_step_simultaneous_events(void) {
  spindleState_t s = {0};
  TEST_ASSERT_FALSE(SpindleStep(&s, SPINDLE_EV_START | SPINDLE_EV_STOP));
  assertSpindle(&s, false, true);
  TEST_ASSERT_TRUE(SpindleStep(&s, SPINDLE_EV_RELEASE));  assertSpindle(&s, false, false);

  s.run = true;                                           /* stop while running */
  TEST_ASSERT_FALSE(SpindleStep(&s, SPINDLE_EV_START | SPINDLE_EV_STOP));
  assertSpindle(&s, false, true);
  TEST_ASSERT_FALSE(SpindleStep(&s, SPINDLE_EV_START | SPINDLE_EV_RELEASE));
  assertSpindle(&s, false, false);                        /* released, start discarded */
  s.stopHeld = true;
  SpindleStep(&s, SPINDLE_EV_STOP | SPINDLE_EV_RELEASE);  assertSpindle(&s, false, true);
}

/* ---- spindle run request: wire contract ---------------------------------- */
static void expectSpindle(const char *line, const char *run_, const char *held) {
  char want[64];
  capReset(); run(line);
  snprintf(want, sizeof(want), "spindle.run=%s\nspindle.stop=%s\nspindle.output=mock\ncrc=", run_, held);
  TEST_ASSERT_EQUAL_STRING_LEN(want, cap, strlen(want));
  TEST_ASSERT_EQUAL(run_[0] == '1', SpindleOutputLevel());
}
static void expectError(const char *line, const char *reason) {
  char want[64];
  capReset(); run(line);
  snprintf(want, sizeof(want), "error=%s\ncrc=", reason);
  TEST_ASSERT_EQUAL_STRING_LEN(want, cap, strlen(want));
}
static void test_spindle_boot_off_and_restart_off(void) {
  expectSpindle("spindle", "0", "0");
  expectSpindle("spindle start", "1", "0");
  ProtocolStart(&huart, &shared);                         /* reboot: RAM state is rebuilt */
  TEST_ASSERT_FALSE(SpindleOutputLevel());
  expectError("", "no previous command");                 /* a reconnect newline */
  expectSpindle("spindle", "0", "0");
}
static void test_spindle_stop_release_start_sequence(void) {
  expectSpindle("spindle start", "1", "0");
  expectSpindle("spindle stop", "0", "1");
  expectError("spindle start", "stop held");
  expectSpindle("spindle release", "0", "0");
  expectSpindle("spindle", "0", "0");                     /* idle: nothing queued */
  expectSpindle("spindle release", "0", "0");
  expectSpindle("spindle start", "1", "0");
}
static void test_spindle_empty_line_never_replays_start(void) {
  run("version");
  expectSpindle("spindle start", "1", "0");
  expectError("", "no previous command");
  expectSpindle("spindle stop", "0", "1");
  expectSpindle("", "0", "1");                            /* repeating a stop is harmless */
  expectError("spindle start", "stop held");
  expectError("", "no previous command");                 /* a refused start isn't kept */
  expectSpindle("spindle release", "0", "0");
  expectError("spindle stop*00", "bad checksum");         /* leaves `release` as last */
  expectSpindle("", "0", "0");
}
static void test_spindle_rejected_commands(void) {
  static const char *bad[] = { "spindle go", "spindle 1", "spindle START",
                               "spindle start stop", "spindle stop now" };
  for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
    expectError(bad[i], "usage: spindle [start|stop|release]");
    expectSpindle("spindle", "0", "0");
  }
  expectError("set spindle.run 1", "unknown variable");
  expectError("get spindle.run", "unknown variable");
  expectError("spindle start*00", "bad checksum");
  expectSpindle("spindle", "0", "0");
  expectSpindle("spindle start", "1", "0");               /* a rejected line leaves it running */
  expectError("spindle stop now", "usage: spindle [start|stop|release]");
  expectSpindle("spindle", "1", "0");
}
static void test_spindle_persistence_commands_leave_it_alone(void) {
  const char *cmds[] = { "save", "load", "sta", "settings", "bank 1", "version" };
  for (unsigned i = 0; i < sizeof(cmds) / sizeof(cmds[0]); i++) { run(cmds[i]); capReset(); }
  expectSpindle("spindle", "0", "0");
  expectSpindle("spindle start", "1", "0");
  for (unsigned i = 0; i < sizeof(cmds) / sizeof(cmds[0]); i++) { run(cmds[i]); capReset(); }
  expectSpindle("spindle", "1", "0");
}
static void test_spindle_off_before_bootloader_jump(void) {
  /* `update` shares this jump path but writes BOOT_FLAG, an MCU address. */
  static const char *cmds[] = { "reset\n", "rollback\n" };
  for (unsigned i = 0; i < 2; i++) {
    expectSpindle("spindle start", "1", "0");
    bootLevel = -1;
    for (const char *p = cmds[i]; *p; ++p) ProtocolFeedByte((uint8_t)*p);
    ProtocolService();
    TEST_ASSERT_EQUAL_INT(0, bootLevel);
    ProtocolStart(&huart, &shared);
  }
}

/* ---- spindle run request: stale start ------------------------------------ */
/* Receive `bytes` in one burst, `gap` ms after whatever came before. */
static void rx(uint32_t gap, const char *bytes) {
  tick += gap;
  for (const char *p = bytes; *p; ++p) { ProtocolFeedByte((uint8_t)*p); ProtocolService(); }
}
#define GAP SPINDLE_START_MAX_GAP_MS
static void expectStale(void) {
  TEST_ASSERT_EQUAL_STRING_LEN("error=stale line\ncrc=", cap, 21);
  TEST_ASSERT_FALSE(SpindleState()->run);
  TEST_ASSERT_FALSE(SpindleOutputLevel());
  capReset();
}
static void test_spindle_late_newline_never_starts(void) {
  rx(0, "spindle start");
  rx(GAP + 1, "\n");
  expectStale();
  rx(0, "\n");                                            /* nor on a repeat */
  TEST_ASSERT_EQUAL_STRING_LEN("error=no previous command\n", cap, 26);
  capReset();
  rx(0, "spindle start\n");                               /* a fresh one works */
  TEST_ASSERT_TRUE(SpindleOutputLevel());
}
static void test_spindle_gap_inside_line_never_starts(void) {
  rx(0, "spindle sta");           rx(GAP + 1, "rt\n");    expectStale();
  rx(0, "  ");                    rx(GAP + 1, "spindle start\r\n"); expectStale();
  rx(0, "spindle start");         rx(GAP + 1, " ");       rx(0, "\r"); expectStale();
  rx(0, "spindle start*");        rx(3600000, "\n");
  TEST_ASSERT_FALSE(SpindleOutputLevel());
}
static void test_spindle_prompt_start_accepted(void) {
  for (const char *p = "spindle start\n"; *p; ++p) { char c[2] = { *p, 0 }; rx(GAP, c); }
  TEST_ASSERT_NULL(strstr(cap, "error="));                /* typed, at the limit */
  TEST_ASSERT_TRUE(SpindleOutputLevel());
  rx(0, "spindle stop\n"); rx(0, "spindle release\n");
  rx(10 * GAP, "spindle start\n");                        /* idle before a line is fine */
  TEST_ASSERT_TRUE(SpindleOutputLevel());
}
static void test_spindle_stale_check_survives_tick_wrap(void) {
  tick = UINT32_MAX - 5;
  rx(0, "spindle st");  rx(20, "art\n");                  /* wraps, 20 ms gap */
  TEST_ASSERT_TRUE(SpindleOutputLevel());
  rx(0, "spindle stop\n"); rx(0, "spindle release\n");
  capReset();
  tick = UINT32_MAX - 5;
  rx(0, "spindle start");  rx(GAP + 1, "\n");             /* wraps, stale */
  expectStale();
}
static void test_spindle_staleness_applies_only_to_start(void) {
  rx(0, "spindle start\n");
  rx(0, "spindle stop");  rx(3600000, "\n");              /* a stale stop still stops */
  TEST_ASSERT_FALSE(SpindleOutputLevel());
  TEST_ASSERT_TRUE(SpindleState()->stopHeld);
  rx(0, "spindle rel");   rx(GAP + 1, "ease\n");
  TEST_ASSERT_FALSE(SpindleState()->stopHeld);
  rx(0, "set servo.max 50"); rx(GAP + 1, "\n");
  TEST_ASSERT_EQUAL_FLOAT(50.0f, shared.servo.maxSpeed);
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_version);
  RUN_TEST(test_help_lists_commands);
  RUN_TEST(test_framing_ends_with_blank_line);
  RUN_TEST(test_get_float_scalar);
  RUN_TEST(test_set_float_scalar);
  RUN_TEST(test_servo_period_limits);
  RUN_TEST(test_set_get_index_speed);
  RUN_TEST(test_set_array_element);
  RUN_TEST(test_set_zero_divisor_rejected);
  RUN_TEST(test_get_array_grouped);
  RUN_TEST(test_servo_desired_is_read_only);
  RUN_TEST(test_sta);
  RUN_TEST(test_sta_reports_live_sync_flags);
  RUN_TEST(test_settings_dumps_all);
  RUN_TEST(test_error_unknown_command);
  RUN_TEST(test_error_unknown_variable);
  RUN_TEST(test_error_readonly);
  RUN_TEST(test_error_bad_index);
  RUN_TEST(test_error_out_of_range_u16);
  RUN_TEST(test_servo_floats_reject_unusable);
  RUN_TEST(test_servo_floats_accept_bounds);
  RUN_TEST(test_servo_negative_zero_stored_positive);
  RUN_TEST(test_stored_servo_settings_sanitized);
  RUN_TEST(test_set_filter_applies_live);
  RUN_TEST(test_filter_out_of_range_rejected);
  RUN_TEST(test_filter_get_grouped);
  RUN_TEST(test_load_reapplies_filters);
  RUN_TEST(test_checksum_valid_accepted);
  RUN_TEST(test_checksum_invalid_rejected);
  RUN_TEST(test_checksum_bad_hex_rejected);
  RUN_TEST(test_empty_repeats_last);
  RUN_TEST(test_empty_with_no_history);
  RUN_TEST(test_feed_bytes_crlf_single_line);
  RUN_TEST(test_activity_increments);
  RUN_TEST(test_reset_acks);
  RUN_TEST(test_save_ok_when_idle);
  RUN_TEST(test_save_ok_during_motion);
  RUN_TEST(test_bank_reports_active);
  RUN_TEST(test_bank_select_ok);
  RUN_TEST(test_rollback_acks);
  RUN_TEST(test_settings_crc32_vector);
  RUN_TEST(test_settings_seal_validate);
  RUN_TEST(test_settings_crc_is_first_field);
  RUN_TEST(test_settings_forward_compat_shorter_image);
  RUN_TEST(test_settings_forward_compat_longer_image);
  RUN_TEST(test_settings_defaults);
  RUN_TEST(test_settings_forward_compat_pre_filter_image);
  RUN_TEST(test_settings_pick_newest_seq);
  RUN_TEST(test_settings_pick_validity_fallback);
  RUN_TEST(test_follow_nonzero_start_forward_reverse);
  RUN_TEST(test_follow_signed_fraction);
  RUN_TEST(test_follow_rounds_half_away_from_zero);
  RUN_TEST(test_follow_fraction_does_not_accumulate_rounding);
  RUN_TEST(test_follow_tolerance_edge_and_recovery);
  RUN_TEST(test_follow_counter_wrap);
  RUN_TEST(test_follow_travel_beyond_32_bits);
  RUN_TEST(test_follow_error_saturates);
  RUN_TEST(test_follow_invalid_config_changes_nothing);
  RUN_TEST(test_follow_explicit_reference_offset);
  RUN_TEST(test_follow_invalidate);
  RUN_TEST(test_follow_simulated_lost_steps);
  RUN_TEST(test_link_boots_off);
  RUN_TEST(test_link_start_captures_reference);
  RUN_TEST(test_link_explicit_reference);
  RUN_TEST(test_link_uses_emitted_not_requested_steps);
  RUN_TEST(test_link_rejects_without_changing_active);
  RUN_TEST(test_link_off);
  RUN_TEST(test_link_rewritten_feedback_position_invalidates);
  RUN_TEST(test_link_monitor_leaves_motion_alone);
  RUN_TEST(test_link_empty_line_never_replays_a_change);
  RUN_TEST(test_link_in_settings_not_in_sta);
  RUN_TEST(test_spindle_step_start_stop_clear_start);
  RUN_TEST(test_spindle_step_simultaneous_events);
  RUN_TEST(test_spindle_boot_off_and_restart_off);
  RUN_TEST(test_spindle_stop_release_start_sequence);
  RUN_TEST(test_spindle_empty_line_never_replays_start);
  RUN_TEST(test_spindle_rejected_commands);
  RUN_TEST(test_spindle_persistence_commands_leave_it_alone);
  RUN_TEST(test_spindle_off_before_bootloader_jump);
  RUN_TEST(test_spindle_late_newline_never_starts);
  RUN_TEST(test_spindle_gap_inside_line_never_starts);
  RUN_TEST(test_spindle_prompt_start_accepted);
  RUN_TEST(test_spindle_stale_check_survives_tick_wrap);
  RUN_TEST(test_spindle_staleness_applies_only_to_start);
  return UNITY_END();
}
