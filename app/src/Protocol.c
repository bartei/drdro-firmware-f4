/**
 * Copyright © 2026 <Stefano Bertelli>
 * GPL-3.0-or-later. See LICENSE.
 *
 * drDRO line protocol (replaces Modbus). Command in (text, \r/\n/both terminated)
 * → key=value lines out, terminated by an empty line; errors carry `error=<reason>`.
 * See protocol_design.md.
 *
 * ProtocolStart() owns USART1: byte-IT RX feeds ProtocolFeedByte() (ISR), which
 * wakes a FreeRTOS service task on a complete line; the task parses, dispatches,
 * and writes the response with blocking TX (auto-direction RS485, no DE pin).
 */
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <stddef.h>
#include "cmsis_os2.h"
#include "Protocol.h"
#include "Bootloader.h"
#include "SettingsStore.h"
#include "FollowMonitor.h"
#include "Spindle.h"
#include "ServoLimits.h"

/* ---- bound UART + shared data ------------------------------------------- */
static UART_HandleTypeDef *sUart = NULL;
static rampsSharedData_t  *sShared = NULL;

/* ---- RX task + activity ------------------------------------------------- */
static uint8_t           sRxByte;
static volatile uint8_t  sTxActive = 0;   /* drop self-echo while transmitting   */
static volatile uint32_t sRxLines  = 0;   /* processed-command counter (LED blink) */
static osThreadId_t      sTask = NULL;
static const osThreadAttr_t kProtoTaskAttr = {
  .name = "protocol", .stack_size = 512 * 4, .priority = (osPriority_t) osPriorityNormal,
};
static void protocolTask(void *arg);

/* ---- RX line assembly (CRLF-safe; preserves the deliberate empty-line repeat) */
static char    sLine[PROTOCOL_LINE_MAX + 1];   /* in-progress line                */
static uint16_t sLen   = 0;
static char    sPendEOL = 0;                   /* last terminator, for \r\n pairs */
static char    sReady[PROTOCOL_LINE_MAX + 1];  /* last completed line             */
static volatile uint8_t sReadyFlag = 0;
static char    sLast[PROTOCOL_LINE_MAX + 1];   /* previous command (for repeat)   */

/* Staleness of the buffered line, consulted only by `spindle start`. Tick
 * differences are unsigned, so they survive HAL_GetTick() wrapping. */
static uint32_t sByteTick;                     /* arrival of the last byte        */
static uint8_t  sLineStale;                    /* in-progress line had a long gap */
static uint8_t  sReadyStale;                   /* ...same, for sReady             */
static uint8_t  sStale;                        /* ...same, for the line running   */

/* ---- checksum (XOR-8, hex) — isolated so it can become CRC-8/16 later ---- */
static uint8_t protoCksum(const char *buf, int len) {
  uint8_t c = 0;
  for (int i = 0; i < len; i++) c ^= (uint8_t)buf[i];
  return c;
}
static char hexDigit(uint8_t v) { return "0123456789ABCDEF"[v & 0xF]; }
static void toHex2(uint8_t b, char *out) { out[0] = hexDigit(b >> 4); out[1] = hexDigit(b); out[2] = '\0'; }
static int  fromHex(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  return -1;
}
static int     isHex2(const char *s) { return s[0] && s[1] && !s[2] && fromHex(s[0]) >= 0 && fromHex(s[1]) >= 0; }
static uint8_t parseHex2(const char *s) { return (uint8_t)((fromHex(s[0]) << 4) | fromHex(s[1])); }

/* ---- TX helpers (blocking; auto-direction transceiver, no DE pin) -------- */
static uint8_t sTxCrc = 0;                          /* running XOR over the response body */
static void txRaw(const char *s) {                  /* send, not counted toward crc       */
  if (sUart) HAL_UART_Transmit(sUart, (uint8_t *)s, (uint16_t)strlen(s), HAL_MAX_DELAY);
}
static void txStr(const char *s) {                  /* send + accumulate crc              */
  for (const char *p = s; *p; ++p) sTxCrc ^= (uint8_t)*p;
  txRaw(s);
}
/* RS485 is half-duplex with an auto-direction transceiver (no DE pin): after we finish
 * receiving the command we must let the line settle before driving TX, or the opening
 * bytes of the response are swallowed by the RX->TX turnaround. Runs in protocolTask
 * context, so osDelay() (yields) is safe. Tune PROTOCOL_TX_SETTLE_MS on the bench. */
#define PROTOCOL_TX_SETTLE_MS 2   /* verified clean on the bench (25/25, CRC-checked) */
static void respBegin(void) { osDelay(PROTOCOL_TX_SETTLE_MS); sTxCrc = 0; }
static void respKV(const char *key, const char *val) { txStr(key); txStr("="); txStr(val); txStr("\n"); }
static void respError(const char *reason)            { txStr("error="); txStr(reason); txStr("\n"); }
static void respEnd(void) {                          /* crc=HH then the terminating empty line */
  char h[3]; toHex2(sTxCrc, h);
  txRaw("crc="); txRaw(h); txRaw("\n");
  txRaw("\n");
}

/* ---- command handlers ---------------------------------------------------- */
typedef void (*cmd_fn)(int argc, char **argv);
typedef struct { const char *name; cmd_fn fn; const char *help; } cmd_t;
static const cmd_t kCommands[];   /* fwd decl */

static void cmdVersion(int argc, char **argv) {
  (void)argc; (void)argv;
  respKV("version", FW_VERSION);
}

static void cmdHelp(int argc, char **argv) {
  (void)argc; (void)argv;
  for (const cmd_t *c = kCommands; c->name; c++) respKV(c->name, c->help);
}

/* ---- variable registry (array-aware) ------------------------------------ */
typedef enum { VT_I32, VT_U32, VT_F32, VT_U16 } var_type_t;
#define V_RO 1
#define V_NZ 2 /* zero is rejected (the step ISR divides by it) */
typedef struct {
  const char *name;
  size_t      offset;   /* byte offset of element [0] within rampsSharedData_t */
  var_type_t  type;
  uint8_t     count;    /* 1 = scalar, N = array */
  uint16_t    stride;   /* bytes between array elements */
  uint8_t     flags;    /* V_RO */
  uint32_t    umax;     /* write bound for unsigned types (0 = no bound) */
  float       fmin, fmax; /* write bounds for VT_F32 */
} var_entry_t;

#define OFF(f) offsetof(rampsSharedData_t, f)
static const var_entry_t kVars[] = {
  { "scales.pos",    OFF(scales[0].position),         VT_I32, 4, sizeof(input_t), 0    },
  { "scales.speed",  OFF(scales[0].speed),            VT_I32, 4, sizeof(input_t), V_RO },
  { "scales.num",    OFF(scales[0].syncRatioNum),     VT_I32, 4, sizeof(input_t), 0    },
  { "scales.den",    OFF(scales[0].syncRatioDen),     VT_I32, 4, sizeof(input_t), V_NZ },
  { "scales.sync",   OFF(scales[0].syncEnable),       VT_U16, 4, sizeof(input_t), 0    },
  { "scales.filt",   OFF(scales[0].filterValue),      VT_U16, 4, sizeof(input_t), 0, SCALES_FILTER_MAX },
  { "servo.max",     OFF(servo.maxSpeed),             VT_F32, 1, 0, 0, 0, 0.0f, SERVO_SPEED_MAX },
  { "servo.acc",     OFF(servo.acceleration),         VT_F32, 1, 0, 0, 0, SERVO_ACC_MIN, SERVO_ACC_MAX },
  { "servo.jog",     OFF(servo.jogSpeed),             VT_F32, 1, 0, 0, 0, -SERVO_SPEED_MAX, SERVO_SPEED_MAX },
  { "servo.idx",     OFF(servo.indexSpeed),           VT_F32, 1, 0, 0, 0, 0.0f, SERVO_SPEED_MAX },
  { "servo.mode",    OFF(fastData.servoMode),         VT_U16, 1, 0, 0    },
  { "servo.pos",     OFF(servo.currentSteps),         VT_U32, 1, 0, V_RO },
  { "servo.desired", OFF(servo.desiredSteps),         VT_U32, 1, 0, V_RO },
  { "servo.speed",   OFF(servo.currentSpeed),         VT_F32, 1, 0, V_RO },
  { "servo.tgt",     OFF(servo.stepsToGo),            VT_I32, 1, 0, 0    },
  { "diag.cycles",   OFF(fastData.cycles),            VT_U32, 1, 0, V_RO },
  { "diag.interval", OFF(fastData.executionInterval), VT_U32, 1, 0, V_RO },
  /* following error: read-only here; configured as a whole by the `link` command */
  { "link.valid",    OFF(follow.valid),     VT_U16, 1, 0, V_RO },
  { "link.alarm",    OFF(follow.alarm),     VT_U16, 1, 0, V_RO },
  { "link.error",    OFF(follow.error),     VT_I32, 1, 0, V_RO },
  { "link.scale",    OFF(follow.scale),     VT_U16, 1, 0, V_RO },
  { "link.num",      OFF(follow.num),       VT_I32, 1, 0, V_RO },
  { "link.den",      OFF(follow.den),       VT_I32, 1, 0, V_RO },
  { "link.tol",      OFF(follow.tolerance), VT_U32, 1, 0, V_RO },
  { "link.refsteps", OFF(follow.refSteps),  VT_U32, 1, 0, V_RO },
  { "link.refpos",   OFF(follow.refPos),    VT_I32, 1, 0, V_RO },
  { "link.steps",    OFF(follow.steps),     VT_U32, 1, 0, V_RO },
  { "link.pos",      OFF(follow.pos),       VT_I32, 1, 0, V_RO },
  { NULL, 0, 0, 0, 0, 0 },
};

static const var_entry_t *findVar(const char *name) {
  for (const var_entry_t *v = kVars; v->name; v++)
    if (strcmp(name, v->name) == 0) return v;
  return NULL;
}
static void *fieldPtr(const var_entry_t *v, int idx) {
  return (uint8_t *)sShared + v->offset + (size_t)idx * v->stride;
}
static void formatField(const var_entry_t *v, int idx, char *out, size_t n) {
  void *p = fieldPtr(v, idx);
  switch (v->type) {
    case VT_I32: snprintf(out, n, "%ld", (long)*(int32_t *)p); break;
    case VT_U32: snprintf(out, n, "%lu", (unsigned long)*(uint32_t *)p); break;
    case VT_U16: snprintf(out, n, "%u", (unsigned)*(uint16_t *)p); break;
    case VT_F32: snprintf(out, n, "%g", (double)*(float *)p); break;
  }
}
/* parse+store; returns 0 ok, -1 on parse/range error. 32-bit/16-bit aligned
 * stores are atomic on M4 vs the TIM9 ISR, so no lock is needed (design A.5). */
static int writeField(const var_entry_t *v, int idx, const char *s) {
  void *p = fieldPtr(v, idx);
  char *end = NULL;
  switch (v->type) {
    case VT_I32: { long  x = strtol(s, &end, 0);  if (*end || ((v->flags & V_NZ) && (int32_t)x == 0)) return -1; *(int32_t  *)p = (int32_t)x;  break; }
    case VT_U32: { unsigned long x = strtoul(s, &end, 0); if (*end || (v->umax && x > v->umax)) return -1; *(uint32_t *)p = (uint32_t)x; break; }
    case VT_U16: { unsigned long x = strtoul(s, &end, 0); if (*end || x > 0xFFFF || (v->umax && x > v->umax)) return -1; *(uint16_t *)p = (uint16_t)x; break; }
    case VT_F32: { float x = strtof(s, &end);     if (*end || !servoValueOk(&x, v->fmin, v->fmax)) return -1; *(float *)p = x; break; }
  }
  return 0;
}
static void emitVar(const var_entry_t *v) {
  char val[24];
  txStr(v->name); txStr("=");
  for (int i = 0; i < v->count; i++) {
    if (i) txStr(",");
    formatField(v, i, val, sizeof(val));
    txStr(val);
  }
  txStr("\n");
}

/* ---- registry-backed commands ------------------------------------------- */
static void cmdGet(int argc, char **argv) {
  if (argc < 2) { respError("usage: get <name>"); return; }
  const var_entry_t *v = findVar(argv[1]);
  if (!v) { respError("unknown variable"); return; }
  emitVar(v);
}
static void cmdSettings(int argc, char **argv) {
  (void)argc; (void)argv;
  for (const var_entry_t *v = kVars; v->name; v++) emitVar(v);
}
static void cmdSet(int argc, char **argv) {
  if (argc < 2) { respError("usage: set <name> [idx] <value>"); return; }
  const var_entry_t *v = findVar(argv[1]);
  if (!v) { respError("unknown variable"); return; }
  if (v->flags & V_RO) { respError("read-only"); return; }

  int idx = 0;
  const char *valStr;
  if (v->count > 1) {                        /* array: need <idx> <value> */
    if (argc < 4) { respError("usage: set <name> <idx> <value>"); return; }
    char *end = NULL;
    long i = strtol(argv[2], &end, 10);
    if (*end || i < 0 || i >= v->count) { respError("bad index"); return; }
    idx = (int)i; valStr = argv[3];
  } else {                                    /* scalar: <value> */
    if (argc < 3) { respError("usage: set <name> <value>"); return; }
    valStr = argv[2];
  }
  if (writeField(v, idx, valStr) != 0) { respError("value out of range"); return; }
  /* the encoder filter is live hardware state, not just a variable — reprogram it */
  if (strcmp(v->name, "scales.filt") == 0)
    setScaleFilter(sShared->scales[idx].timerHandle, sShared->scales[idx].filterValue);
  /* a rewritten position is not travel: the following-error reference is void */
  if (strcmp(v->name, "scales.pos") == 0)
    FollowMonitorPositionRewritten(sShared, idx);
  /* success: no body line; respEnd() emits crc + empty line */
}
static void cmdSta(int argc, char **argv) {
  (void)argc; (void)argv;
  static const char *kStaVars[] = {
    "scales.pos", "scales.speed", "servo.pos", "servo.speed", "servo.tgt", "servo.mode",
    "scales.sync"
  };
  for (unsigned i = 0; i < sizeof(kStaVars) / sizeof(kStaVars[0]); i++) {
    const var_entry_t *v = findVar(kStaVars[i]);
    if (v) emitVar(v);
  }
}

/* Whole-token integer within [lo, hi]; 0 ok. */
static int parseBounded(const char *s, long long lo, long long hi, long long *out) {
  char *end = NULL;
  long long x = strtoll(s, &end, 0);
  if (end == s || *end || x < lo || x > hi) return -1;
  *out = x;
  return 0;
}

/* link                                                    report
 * link off                                                stop, clear
 * link <scale> <num> <den> <tol> [<refsteps> <refpos>]    validate all, then apply
 * One command carries the whole configuration so that no partial one is ever live. */
static void cmdLink(int argc, char **argv) {
  /* A bare newline must not re-reference or stop the monitor: after any form
   * with arguments, "repeat" means the read-only report. */
  if (argc > 1) strcpy(sLast, "link");
  if (argc == 2 && strcmp(argv[1], "off") == 0) {
    FollowMonitorStop(sShared);
  } else if (argc == 5 || argc == 7) {
    long long scale, num, den, tol, refSteps = 0, refPos = 0;
    if (parseBounded(argv[1], 0, SCALES_COUNT - 1, &scale) ||
        parseBounded(argv[2], INT32_MIN, INT32_MAX, &num) ||
        parseBounded(argv[3], INT32_MIN, INT32_MAX, &den) ||
        parseBounded(argv[4], 0, INT32_MAX, &tol) ||
        (argc == 7 && (parseBounded(argv[5], 0, UINT32_MAX, &refSteps) ||
                       parseBounded(argv[6], INT32_MIN, INT32_MAX, &refPos)))) {
      respError("value out of range"); return;
    }
    followConfig_t cfg = { (uint16_t)scale, (int32_t)num, (int32_t)den, (uint32_t)tol };
    uint32_t rs = (uint32_t)refSteps;
    int32_t  rp = (int32_t)refPos;
    int rc = FollowMonitorStart(sShared, &cfg, argc == 7 ? &rs : NULL, argc == 7 ? &rp : NULL);
    if (rc != 0) { respError(rc == -2 ? "busy" : "value out of range"); return; }
  } else if (argc != 1) {
    respError("usage: link [off | <scale> <num> <den> <tol> [<refsteps> <refpos>]]"); return;
  }
  /* The monitor task has lower priority than this one and updates under a
   * scheduler lock, so these fields all come from the same sample. */
  for (const var_entry_t *v = kVars; v->name; v++)
    if (strncmp(v->name, "link.", 5) == 0) emitVar(v);
}

/* ---- spindle run request ------------------------------------------------ */
/* Bare `spindle` reports; start/stop/release act, then report. The state is kept
 * out of the variable registry and the settings image on purpose. */
static void cmdSpindle(int argc, char **argv) {
  if (argc > 1) {
    unsigned ev = 0;
    if (argc == 2) {
      if      (strcmp(argv[1], "start")   == 0) ev = SPINDLE_EV_START;
      else if (strcmp(argv[1], "stop")    == 0) ev = SPINDLE_EV_STOP;
      else if (strcmp(argv[1], "release") == 0) ev = SPINDLE_EV_RELEASE;
    }
    if (!ev) { respError("usage: spindle [start|stop|release]"); return; }
    /* An empty line repeats the last command. A start must never be repeated:
     * a stray newline after a reconnect would replay it. */
    if (ev == SPINDLE_EV_START) sLast[0] = '\0';
    if (ev == SPINDLE_EV_START && sStale) { respError("stale line"); return; }
    if (!SpindleRequest(ev)) { respError("stop held"); return; }
  }
  respKV("spindle.run",    SpindleState()->run      ? "1" : "0");
  respKV("spindle.stop",   SpindleState()->stopHeld ? "1" : "0");
  respKV("spindle.output", SpindleOutputName());
}

/* Enter the IAP bootloader: arm the handshake word, ack, then reset (done in
 * ProtocolService once the ack has fully left the wire). See include/Bootloader.h. */
static volatile uint8_t sResetPending = 0;
static void cmdUpdate(int argc, char **argv) {
  (void)argc; (void)argv;
  BOOT_FLAG = BOOT_MAGIC;
  sResetPending = 1;
  respKV("update", "ready");
}

/* Plain system reset (no bootloader request) — lets the client drive the boot cycle.
 * NOTE: a reset re-samples the board's floating BOOT0 (can land in the ST ROM); the
 * robust app->bootloader path (jump, not reset) is the D2/B5 follow-up. */
static void cmdReset(int argc, char **argv) {
  (void)argc; (void)argv;
  sResetPending = 1;
  respKV("reset", "ok");
}

static void cmdSave(int argc, char **argv) {
  (void)argc; (void)argv;
  if (SettingsSave(sShared) != 0)    { respError("flash write"); return; }
  respKV("save", "ok");
}
static void cmdLoad(int argc, char **argv) {
  (void)argc; (void)argv;
  int ok = SettingsLoad(sShared);
  for (int i = 0; i < SCALES_COUNT; i++)   /* reloaded filters are hardware state — reapply */
    setScaleFilter(sShared->scales[i].timerHandle, sShared->scales[i].filterValue);
  respKV("load", ok ? "ok" : "default");
}
static void cmdBank(int argc, char **argv) {
  char buf[4];
  if (argc < 2) {                    /* report the persisted active bank */
    snprintf(buf, sizeof(buf), "%u", (unsigned)SettingsActiveBank());
    respKV("bank.active", buf);
    return;
  }
  if ((argv[1][0] != '0' && argv[1][0] != '1') || argv[1][1]) { respError("usage: bank <0|1>"); return; }
  if (SettingsBankSet((uint8_t)(argv[1][0] - '0')) != 0) { respError("flash write"); return; }
  respKV("bank.active", argv[1]);
}

/* Switch to the other bank and hand off to the bootloader (which copies it into Exec
 * and runs it). Convenience over `bank <other>` + `reset`. */
static void cmdRollback(int argc, char **argv) {
  (void)argc; (void)argv;
  uint8_t other = SettingsActiveBank() ? 0u : 1u;
  if (SettingsBankSet(other) != 0) { respError("flash write"); return; }
  char b[2] = { (char)('0' + other), '\0' };
  respKV("rollback", b);
  sResetPending = 1;                   /* ProtocolService jumps to the bootloader */
}

static const cmd_t kCommands[] = {
  { "sta",      cmdSta,      "fast read: scale pos/speed/sync + servo pos/speed/tgt/mode" },
  { "set",      cmdSet,      "set <name> [idx] <value>" },
  { "get",      cmdGet,      "get <name>" },
  { "link",     cmdLink,     "link [off|<scale> <num> <den> <tol> [<refsteps> <refpos>]] - following error" },
  { "settings", cmdSettings, "dump all variables" },
  { "save",     cmdSave,     "persist settings to flash (motion stopped)" },
  { "load",     cmdLoad,     "reload settings from flash" },
  { "spindle",  cmdSpindle,  "spindle [start|stop|release] — run request; bare reports" },
  { "bank",     cmdBank,     "bank [<0|1>] — active bank: report, or select for next boot" },
  { "rollback", cmdRollback, "switch to the other bank and reboot into it" },
  { "version",  cmdVersion,  "firmware version" },
  { "help",     cmdHelp,     "list commands" },
  { "update",   cmdUpdate,   "reboot into the firmware-update bootloader" },
  { "reset",    cmdReset,    "system reset" },
  { NULL, NULL, NULL },
};

/* ---- line processing ----------------------------------------------------- */
void ProtocolProcessLine(char *line) {
  char work[PROTOCOL_LINE_MAX + 1];
  respBegin();

  if (line[0] == '\0') {                      /* empty line → repeat last command */
    if (sLast[0] == '\0') { respError("no previous command"); respEnd(); return; }
    strncpy(work, sLast, sizeof(work) - 1); work[sizeof(work) - 1] = '\0';
  } else {
    strncpy(work, line, sizeof(work) - 1); work[sizeof(work) - 1] = '\0';

    /* Optional `*HH` checksum: validate if present, then strip it. */
    char *star = strrchr(work, '*');
    if (star) {
      if (!isHex2(star + 1)) { respError("bad checksum"); respEnd(); return; }
      uint8_t want = parseHex2(star + 1);
      *star = '\0';
      if (protoCksum(work, (int)strlen(work)) != want) { respError("bad checksum"); respEnd(); return; }
    }
    strncpy(sLast, work, sizeof(sLast) - 1); sLast[sizeof(sLast) - 1] = '\0';  /* stripped body */
  }

  char *argv[8];
  int   argc = 0;
  for (char *tok = strtok(work, " "); tok && argc < 8; tok = strtok(NULL, " ")) argv[argc++] = tok;

  if (argc == 0) { respError("empty command"); respEnd(); return; }

  for (const cmd_t *c = kCommands; c->name; c++) {
    if (strcmp(argv[0], c->name) == 0) { c->fn(argc, argv); respEnd(); return; }
  }
  respError("unknown command");
  respEnd();
}

/* ---- RX byte feed (ISR-safe: no blocking, emits nothing) ----------------- */
void ProtocolFeedByte(uint8_t b) {
  uint32_t now = HAL_GetTick();
  if (sLen == 0)                                        sLineStale = 0;
  else if (now - sByteTick > SPINDLE_START_MAX_GAP_MS)  sLineStale = 1;
  sByteTick = now;

  if (b == '\r' || b == '\n') {
    if (sLen > 0) {                           /* finalize a content line          */
      sLine[sLen] = '\0';
      memcpy(sReady, sLine, sLen + 1);
      sReadyStale = sLineStale;
      sReadyFlag = 1;
      sLen = 0;
      sPendEOL = (char)b;
    } else if (sPendEOL && (char)b != sPendEOL) {
      sPendEOL = 0;                           /* swallow the 2nd half of \r\n      */
    } else {                                  /* deliberate empty line → repeat    */
      sReady[0] = '\0';
      sReadyStale = 0;
      sReadyFlag = 1;
      sPendEOL = 0;
    }
    return;
  }
  if (sLen < PROTOCOL_LINE_MAX) sLine[sLen++] = (char)b;  /* else: truncate to max */
  sPendEOL = 0;
}

uint8_t ProtocolLineReady(void) { return sReadyFlag; }

void ProtocolService(void) {
  if (!sReadyFlag) return;
  sReadyFlag = 0;
  sTxActive = 1;                       /* ignore self-echo during the response   */
  sStale = sReadyStale;
  ProtocolProcessLine(sReady);
  sStale = 0;                          /* direct ProtocolProcessLine() calls are fresh */
  sTxActive = 0;
  sRxLines++;                          /* command processed → blink the LED       */

  if (sResetPending) {                 /* `update`/`reset`: ack is sent (blocking TX waits */
    osDelay(5);                        /* for TC); let the line settle, then hand off.     */
    SpindleRequest(SPINDLE_EV_STOP);   /* the jump leaves GPIO levels as they are */
    EnterBootloader();                 /* JUMP to the bootloader (BOOT0-safe; no return).  */
  }                                    /* BOOT_FLAG (set by `update`) selects CLI vs boot. */
}

uint32_t ProtocolActivity(void) { return sRxLines; }

/* RX interrupt: one byte at a time → line buffer; wake the task on a full line. */
void HAL_UART_RxCpltCallback(UART_HandleTypeDef *huart) {
  if (huart != sUart) return;
  uint8_t b = sRxByte;
  HAL_UART_Receive_IT(sUart, &sRxByte, 1);    /* re-arm immediately               */
  if (sTxActive) return;                       /* drop our own transmitted echo    */
  ProtocolFeedByte(b);
  if (sReadyFlag) osThreadFlagsSet(sTask, 0x01U);
}

static void protocolTask(void *arg) {
  (void)arg;
  HAL_UART_Receive_IT(sUart, &sRxByte, 1);
  for (;;) {
    osThreadFlagsWait(0x01U, osFlagsWaitAny, osWaitForever);
    ProtocolService();
  }
}

void ProtocolStart(UART_HandleTypeDef *huart, rampsSharedData_t *shared) {
  sUart = huart;
  sShared = shared;
  sLen = 0; sPendEOL = 0; sReadyFlag = 0; sStale = 0; sResetPending = 0; sTxActive = 0; sRxLines = 0;
  sLine[0] = '\0'; sReady[0] = '\0'; sLast[0] = '\0';
  SpindleInit();                       /* boot: run request off */
  sTask = osThreadNew(protocolTask, NULL, &kProtoTaskAttr);
}
