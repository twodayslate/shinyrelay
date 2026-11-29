/* cf_fwdone.c: see cf_fwdone.h (lane fwdone1: the unit reports a completed update by itself). */
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "cf_fwdone.h"

#define UNKNOWN "unknown"

static void logf_(cf_fwdone_t *c, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void logf_(cf_fwdone_t *c, const char *fmt, ...)
{
    if (!c->h.log) return;
    char b[200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    c->h.log(c->h.user, b);
}

/* a version as the server's field() takes it: letters, digits, '.' and '-' (anything else: "unknown") */
static void put(char *dst, size_t cap, const char *s)
{
    if (!s || !s[0]) { snprintf(dst, cap, UNKNOWN); return; }
    for (const char *p = s; *p; p++)
        if (!(isalnum((unsigned char)*p) || *p == '.' || *p == '-')) { snprintf(dst, cap, UNKNOWN); return; }
    snprintf(dst, cap, "%s", s);
}
static int known(const char *s) { return s && s[0] && strcmp(s, UNKNOWN); }
static int from_ok(const cf_fwd_from_t *f) { return f && f->v == CF_FWD_V; }

static void base(cf_fwd_rec_t *o, int result, int parts, uint32_t id, const char *ver, const char *fpga)
{
    memset(o, 0, sizeof *o);
    o->v = CF_FWD_V;
    o->result = (uint8_t)result;
    o->parts = (uint8_t)parts;
    o->id = id;
    put(o->ver, sizeof o->ver, ver);
    put(o->fpga, sizeof o->fpga, fpga);
}

void cf_fwd_confirmed(cf_fwd_from_t *f, const char *legacy_from, const char *ver, const char *fpga, uint32_t id, cf_fwd_rec_t *out)
{
    int parts = CF_FWD_APP;
    const int have = from_ok(f);
    /* an app + FPGA update whose FPGA already runs (a power-on before the confirm): both in this one report */
    if (have && (f->parts & CF_FWD_FPGA) && f->to_fpga[0] && fpga && !strcmp(f->to_fpga, fpga)) parts |= CF_FWD_FPGA;
    base(out, CF_FWD_OK, parts, id, ver, fpga);
    put(out->from, sizeof out->from, have ? f->from : legacy_from);
    put(out->from_fpga, sizeof out->from_fpga, have ? f->from_fpga : NULL);
    if (have) f->parts &= (uint8_t)~parts;
}

void cf_fwd_rolled_back(cf_fwd_from_t *f, uint32_t run_addr, const char *ver, const char *fpga, uint32_t id, cf_fwd_rec_t *out)
{
    const int have = from_ok(f) && f->from_addr == run_addr;
    base(out, CF_FWD_ROLLED_BACK, CF_FWD_APP, id, ver, fpga);
    put(out->failed, sizeof out->failed, have && f->to[0] ? f->to : NULL);
    /* "from" is what runs again: the version it came back to */
    put(out->from, sizeof out->from, ver);
    put(out->from_fpga, sizeof out->from_fpga, have ? f->from_fpga : fpga);
    if (have) f->parts &= (uint8_t)~CF_FWD_APP;      /* (an FPGA that came with it stays: it is reported when it runs) */
}

void cf_fwd_fpga_runs(cf_fwd_from_t *f, const char *ver, const char *fpga, uint32_t id, cf_fwd_rec_t *out)
{
    const int have = from_ok(f);
    base(out, CF_FWD_OK, CF_FWD_FPGA, id, ver, fpga);
    /* the app did not change for this report (an FPGA-only update, or the app part was reported at its confirm) */
    put(out->from, sizeof out->from, ver);
    put(out->from_fpga, sizeof out->from_fpga, have ? f->from_fpga : NULL);
    if (have) f->parts &= (uint8_t)~CF_FWD_FPGA;
}

int cf_fwd_from_left(const cf_fwd_from_t *f) { return from_ok(f) && (f->parts & (CF_FWD_APP | CF_FWD_FPGA)) != 0; }

void cf_fwd_merge(const cf_fwd_rec_t *p, cf_fwd_rec_t *n)
{
    if (!p || p->v != CF_FWD_V || !p->result) return;
    /* what it ran before is the older report's; what it runs now is the newer one's */
    if (known(p->from)) memcpy(n->from, p->from, sizeof n->from);
    if (known(p->from_fpga)) memcpy(n->from_fpga, p->from_fpga, sizeof n->from_fpga);
    if (p->result == CF_FWD_ROLLED_BACK && n->result != CF_FWD_ROLLED_BACK) {
        n->result = CF_FWD_ROLLED_BACK;
        memcpy(n->failed, p->failed, sizeof n->failed);
    }
    n->parts |= p->parts;
}

int cf_fwd_body(const cf_fwd_rec_t *r, char *out, int cap)
{
    const int rb = r->result == CF_FWD_ROLLED_BACK;
    const char *part = (r->parts & CF_FWD_APP) && (r->parts & CF_FWD_FPGA) ? "app+fpga" : (r->parts & CF_FWD_FPGA) ? "fpga" : "app";
    char failed[40] = "";
    if (rb) snprintf(failed, sizeof failed, ",\"failed\":\"%.15s\"", r->failed);
    const int n = snprintf(out, (size_t)cap, "{\"id\":\"%08lx\",\"result\":\"%s\",\"part\":\"%s\",\"version\":\"%.15s\",\"fpga\":\"%.7s\",\"from\":\"%.15s\",\"from_fpga\":\"%.7s\"%s}",
                           (unsigned long)r->id, rb ? "rolled_back" : "ok", part, r->ver, r->fpga, r->from, r->from_fpga, failed);
    return n < 0 || n >= cap ? -1 : n;
}

/* ---- the machine */
static int due(uint32_t now, uint32_t t) { return (int32_t)(now - t) >= 0; }

void cf_fwdone_init(cf_fwdone_t *c, const cf_fwd_host_t *h, uint32_t now)
{
    memset(c, 0, sizeof *c);
    c->h = *h;
    c->now = now;
    c->backoff = CF_FWD_BACKOFF_MS;
    if (c->h.load && !c->h.load(c->h.user, &c->rec) && c->rec.v == CF_FWD_V && c->rec.result) {
        c->st = FD_WAIT;
        c->next_at = now + CF_FWD_FIRST_MS;
        logf_(c, "cf: update report: one waits from an earlier start (%s %s), it goes once Wi-Fi is up",
              c->rec.result == CF_FWD_ROLLED_BACK ? "rolled_back" : "ok", c->rec.ver);
    } else memset(&c->rec, 0, sizeof c->rec);
}

int cf_fwdone_pending(const cf_fwdone_t *c) { return c->st != FD_IDLE; }

void cf_fwdone_queue(cf_fwdone_t *c, const cf_fwd_rec_t *r)
{
    cf_fwd_rec_t n = *r;
    const int on_way = c->st == FD_REG || c->st == FD_CALL;
    /* a call on its way: if it goes through, this one goes alone after it (c->next); if not, the merged one */
    if (on_way) { c->next = *r; c->again = 1; }
    if (c->st != FD_IDLE) cf_fwd_merge(&c->rec, &n);
    c->rec = n;
    if (c->h.save) c->h.save(c->h.user, &c->rec);
    if (c->st != FD_REG && c->st != FD_CALL) c->st = FD_WAIT;
    c->next_at = c->now + CF_FWD_FIRST_MS;
    c->tries = 0;
    c->reg_tries = 0;
    c->backoff = CF_FWD_BACKOFF_MS;
    logf_(c, "cf: update report queued: %s, %s %s / FPGA %s (from %s / %s)%s%s", n.result == CF_FWD_ROLLED_BACK ? "rolled_back" : "ok",
          (n.parts & CF_FWD_APP) && (n.parts & CF_FWD_FPGA) ? "app+fpga" : (n.parts & CF_FWD_FPGA) ? "fpga" : "app",
          n.ver, n.fpga, n.from, n.from_fpga, n.result == CF_FWD_ROLLED_BACK ? ", failed " : "", n.result == CF_FWD_ROLLED_BACK ? n.failed : "");
}

static void later(cf_fwdone_t *c, int code)
{
    c->again = 0;                       /* (the merged record holds what was queued meanwhile) */
    c->tries++;
    if (c->tries >= CF_FWD_TRIES) {
        c->st = FD_PARKED;
        logf_(c, "cf: update report: not through (%d) after %d tries: again at the next start", code, c->tries);
        return;
    }
    c->st = FD_WAIT;
    c->next_at = c->now + c->backoff;
    logf_(c, "cf: update report: not through (%d): again in %lu s", code, (unsigned long)(c->backoff / 1000u));
    c->backoff = c->backoff >= CF_FWD_BACKOFF_MAX / 2u ? CF_FWD_BACKOFF_MAX : c->backoff * 2u;
}
static void finished(cf_fwdone_t *c, int sent)
{
    if (c->again) {                     /* one was queued meanwhile: it goes next, alone */
        c->again = 0;
        c->rec = c->next;
        if (c->h.save) c->h.save(c->h.user, &c->rec);
        c->st = FD_WAIT;
        c->next_at = c->now + 1000u;
        if (sent) c->n_sent++; else c->n_dropped++;
        return;
    }
    if (c->h.save) c->h.save(c->h.user, NULL);
    memset(&c->rec, 0, sizeof c->rec);
    c->st = FD_IDLE;
    if (sent) c->n_sent++; else c->n_dropped++;
}
static int call_done(cf_fwdone_t *c, int *code)
{
    const int r = c->h.api_result(c->h.user);
    if (r == 0 && !due(c->now, c->t0 + CF_FWD_API_MS)) return 0;
    *code = r == 0 ? -1 : r;
    return 1;
}

static void send(cf_fwdone_t *c)
{
    char body[240];
    if (cf_fwd_body(&c->rec, body, sizeof body) < 0) { logf_(c, "cf: update report: does not fit: dropped"); finished(c, 0); return; }
    c->ans[0] = 0;
    if (!c->h.api_start(c->h.user, "/link_device/fw/done", body, c->ans, sizeof c->ans)) { c->st = FD_WAIT; c->next_at = c->now + 1000u; return; }
    c->n_calls++;
    c->t0 = c->now;
    c->st = FD_CALL;
}

void cf_fwdone_tick(cf_fwdone_t *c, uint32_t now)
{
    c->now = now;
    int code;
    switch (c->st) {
    case FD_WAIT:
        if (!due(now, c->next_at)) return;
        /* no Wi-Fi network saved: nothing can go (no try counted). Saved but the radio not up (the link sleeps after the
           boot): the call goes anyway, it brings the radio up itself (cwl_online.c CwlOnline_NeedsRadio) and is answered
           once it is online, or counts as a try after CF_FWD_API_MS */
        if (c->h.wifi && c->h.wifi(c->h.user) == 0) return;
        if (c->h.busy && c->h.busy(c->h.user)) { c->next_at = now + 1000u; return; }
        if (c->h.registered && !c->h.registered(c->h.user)) {
            c->ans[0] = 0;
            if (!c->h.api_start(c->h.user, "/link_device/register", "{}", c->ans, sizeof c->ans)) { c->next_at = now + 1000u; return; }
            c->t0 = now;
            c->st = FD_REG;
            return;
        }
        send(c);
        return;
    case FD_REG:
        if (!call_done(c, &code)) return;
        c->last_code = code;
        if (code == 200 && (!c->h.registered || c->h.registered(c->h.user))) { send(c); return; }
        later(c, code);
        return;
    case FD_CALL:
        if (!call_done(c, &code)) return;
        c->last_code = code;
        if (code >= 200 && code < 300) {
            logf_(c, "cf: update report sent (%d): %s %s", code, c->rec.result == CF_FWD_ROLLED_BACK ? "rolled_back" : "ok", c->rec.ver);
            finished(c, 1);
            return;
        }
        if (code == 401 && c->reg_tries == 0 && c->h.reg_forget) {          /* the registration token was refused: a new one */
            c->reg_tries = 1;
            c->h.reg_forget(c->h.user);
            c->st = FD_WAIT;
            c->next_at = now;
            return;
        }
        if (code == 400 || code == 422) { logf_(c, "cf: update report refused (%d): dropped", code); finished(c, 0); return; }
        later(c, code);
        return;
    default:
        return;
    }
}
