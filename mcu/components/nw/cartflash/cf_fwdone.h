/* cf_fwdone.h: the unit says by itself that an update over Wi-Fi completed (lane fwdone1, owner 2026-11-17).
 *
 * Before (1.1.0 .. 1.1.13) the server learned a unit's new version only at its next SYSTEM > UPDATE check. Now:
 *   INSTALL   (cf_dev.c oh_install, before the boot slot or the FPGA header changes) keeps "from" in NVS
 *             (ota/"dfrom", cf_fwd_from_t): the version and FPGA this unit ran, the ones it installs, its app slot.
 *   confirm   the new app confirms itself (CF_OTA_CONFIRM_MS with the FPGA link up): ONE report "ok" is queued
 *             (ota/"done", cf_fwd_rec_t): the version and FPGA it runs now, the ones it came from. A unit whose
 *             previous release did not keep "dfrom" (1.1.13 and older) reports from_fpga "unknown" and the version
 *             from that release's own rollback record (ota/"from", which 1.1.0 on keep), else "unknown".
 *   rollback  the boot loader started the old app again (the new one never confirmed): the old app queues
 *             "rolled_back" with the version that failed (from "dfrom"; "unknown" when it was not kept).
 *   FPGA      an FPGA update runs (from the next power-on: cf_dev.c fota_boot_check finds "fnext" running): a report
 *             with part "fpga". An app + FPGA update whose FPGA already runs at the confirm is one report.
 * The report goes when a Wi-Fi network is saved and nothing else holds the device API (the call itself wakes the radio,
 * which sleeps a little after the boot):
 *   POST /link_device/fw/done {"id","result","part","version","fpga","from","from_fpga"[,"failed"]}
 *   (TLS, the unit's REGISTRATION token, as fw/check; "/link_device/register" first when there is none)
 * 2xx: the record is erased, never sent again. 401: the token is dropped, registered again once. 400 / 422: the
 * server will never take it: dropped. Anything else (no connection, 404, 429, 5xx): again after a backoff (15 s,
 * doubling, at most 30 min), CF_FWD_TRIES tries a start; the record stays in NVS for the next start. The id (random,
 * per record) makes a redelivery harmless: the server keeps one event per id.
 * A start that is not an update (no record) sends nothing. Portable C, driven by cf_fwdone_tick() from the nw task;
 * nothing here blocks. */
#ifndef CF_FWDONE_H
#define CF_FWDONE_H
#include <stdint.h>

#define CF_FWD_FIRST_MS  (5u * 1000u)          /* after a report is queued (the boot settles first) */
#define CF_FWD_BACKOFF_MS (15u * 1000u)
#define CF_FWD_BACKOFF_MAX (30u * 60u * 1000u)
#define CF_FWD_TRIES     12                     /* calls a start (then the next start goes on) */
#define CF_FWD_API_MS    (60u * 1000u)          /* one call, at most */
#define CF_FWD_ANS       128

enum { CF_FWD_OK = 1, CF_FWD_ROLLED_BACK = 2 };   /* result */
enum { CF_FWD_APP = 1, CF_FWD_FPGA = 2 };          /* parts (bits) */
#define CF_FWD_V 1                                  /* the NVS records' layout */

/* ota/"done": the report that waits to be sent */
typedef struct {
    uint8_t  v, result, parts, pad;
    uint32_t id;
    char     ver[16], fpga[8];          /* what runs now */
    char     from[16], from_fpga[8];    /* what ran before ("unknown" not known) */
    char     failed[16];                /* rolled_back: the version that did not start */
} cf_fwd_rec_t;

/* ota/"dfrom": kept at INSTALL */
typedef struct {
    uint8_t  v, parts;                  /* the parts of the update still to complete (CF_FWD_APP | CF_FWD_FPGA) */
    uint16_t pad;
    uint32_t from_addr;                 /* the app slot that ran (a rollback starts it again) */
    char     from[16], from_fpga[8];
    char     to[16], to_fpga[8];        /* "" = that part is not in the update */
} cf_fwd_from_t;

/* ---- the decisions (pure; host-tested). f: the "dfrom" record or NULL; it is updated (its parts), and the caller
   erases it when cf_fwd_from_left() says 0. */
void cf_fwd_confirmed(cf_fwd_from_t *f, const char *legacy_from, const char *ver, const char *fpga, uint32_t id, cf_fwd_rec_t *out);
void cf_fwd_rolled_back(cf_fwd_from_t *f, uint32_t run_addr, const char *ver, const char *fpga, uint32_t id, cf_fwd_rec_t *out);
void cf_fwd_fpga_runs(cf_fwd_from_t *f, const char *ver, const char *fpga, uint32_t id, cf_fwd_rec_t *out);
int  cf_fwd_from_left(const cf_fwd_from_t *f);    /* 1 = keep "dfrom" */
/* a new report while one still waits: one report for both (the earliest "from", the latest "now", a new id) */
void cf_fwd_merge(const cf_fwd_rec_t *pending, cf_fwd_rec_t *nw);
int  cf_fwd_body(const cf_fwd_rec_t *r, char *out, int cap);   /* the JSON body; its length, -1 does not fit */

typedef struct {
    void *user;
    /* the device API, as cf_ota's (registration token; "/link_device/register" without one) */
    int  (*api_start)(void *u, const char *path, const char *body, char *out, int cap);
    int  (*api_result)(void *u);
    int  (*registered)(void *u);
    void (*reg_forget)(void *u);
    int  (*wifi)(void *u);                         /* 0 no network saved, 1 connecting, 2 connected */
    int  (*busy)(void *u);                         /* 1 = something else uses the device API / TLS now: later */
    int  (*load)(void *u, cf_fwd_rec_t *r);        /* 0 = a record waits (in *r) */
    void (*save)(void *u, const cf_fwd_rec_t *r);  /* NULL erases it */
    void (*log)(void *u, const char *m);
} cf_fwd_host_t;

enum { FD_IDLE, FD_WAIT, FD_REG, FD_CALL, FD_PARKED };
typedef struct {
    cf_fwd_host_t h;
    int      st;
    uint32_t now, t0, next_at, backoff;
    int      tries, reg_tries;
    cf_fwd_rec_t rec;
    cf_fwd_rec_t next;                  /* queued while a call was on its way: alone (if that call goes through) */
    int      again;
    char     ans[CF_FWD_ANS];
    int      last_code;
    unsigned n_sent, n_calls, n_dropped;
} cf_fwdone_t;

/* init loads a record left by an earlier start (its report goes on) */
void cf_fwdone_init(cf_fwdone_t *c, const cf_fwd_host_t *h, uint32_t now);
void cf_fwdone_queue(cf_fwdone_t *c, const cf_fwd_rec_t *r);   /* merged with one that waits; saved; sent soon */
void cf_fwdone_tick(cf_fwdone_t *c, uint32_t now);
int  cf_fwdone_pending(const cf_fwdone_t *c);                  /* 1 = a report waits (or is on its way) */
#endif
