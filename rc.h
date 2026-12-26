/*
 * rc.h — the controller's channels from the ELRS Joy mod (run/guerradr_elrs_joy/stream.sock, its wire
 * format version 1: 84 bytes, "ELRJ", version, flags bit 0 the link, 16 little-endian floats at 20).
 *
 * ELRS Joy serves one client at a time. StickTime and ELRS Sticks stay connected while they are open, so
 * we never do: connect, take the snapshot it greets with, leave. While one of them is open we wait in
 * line, with one connection, and the channels are not known.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef TRIGGERS_RC_H
#define TRIGGERS_RC_H

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "tgc.h"
#include "tg_contract.h"
#include "rules.h"

#define RC_BUSY_MS 1000         /* no answer for so long: another mod has the stream */
#define RC_RECORD 84
#define RC_BUSY_TEXT "Controller in use: turn StickTime off"

typedef struct {
    int fd, got;
    int link;                   /* 1, 0 no ELRS Joy or no controller, -1 not known */
    int busy;
    int pos[RC_CHANNELS];       /* RC_LOW.., -1 not known */
    int64_t since;
    unsigned char buf[RC_RECORD];
} rc_t;

static inline void rc_init(rc_t *r) {
    memset(r, 0, sizeof *r);
    r->fd = r->link = -1;
    for (int i = 0; i < RC_CHANNELS; i++) r->pos[i] = -1;
}

static inline void rc_drop(rc_t *r) {
    if (r->fd >= 0) close(r->fd);
    r->fd = -1;
    r->got = 0;
}

static inline void rc_unknown(rc_t *r, int link) {
    r->link = link;
    for (int i = 0; i < RC_CHANNELS; i++) r->pos[i] = -1;
}

/* a third of the way each, with some play: a stick at rest between two does not flutter */
static inline int rc_position(int ch, float v, int was) {
    const float edge = 1.f / 3, play = 0.08f;
    if (ch == 2) v = v * 2 - 1;         /* the throttle is 0 to 1 */
    if (!(v >= -4 && v <= 4)) return -1;
    if (was == RC_LOW && v < -edge + play) return was;
    if (was == RC_HIGH && v > edge - play) return was;
    if (was == RC_MID && v > -edge - play && v < edge + play) return was;
    return v < -edge ? RC_LOW : v > edge ? RC_HIGH : RC_MID;
}

static inline void rc_take(rc_t *r) {
    const unsigned char *b = r->buf;
    if (memcmp(b, "ELRJ", 4) || b[4] != 1) { rc_unknown(r, -1); return; }
    if (!(b[5] & 1)) { rc_unknown(r, 0); return; }
    r->link = 1;
    for (int i = 0; i < RC_CHANNELS; i++) {
        float v;
        memcpy(&v, b + 20 + 4 * i, sizeof v);           /* both ends are the goggles */
        r->pos[i] = rc_position(i, v, r->pos[i]);
    }
}

/* One look, at most wait_ms long. */
static inline void rc_poll(rc_t *r, int64_t now, int wait_ms) {
    if (r->fd < 0) {
        char p[TGC_PATH_MAX];
        struct sockaddr_un a = { .sun_family = AF_UNIX };
        tgc_join(p, sizeof p, TG_PATH_RUN, RC_MOD "/" TG_FILE_STREAM_SOCKET);
        if (strlen(p) >= sizeof a.sun_path) return;
        strcpy(a.sun_path, p);
        r->fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
        if (r->fd < 0) return;
        r->since = now;
        if (connect(r->fd, (struct sockaddr *)&a, sizeof a) < 0) {
            r->busy = errno == EAGAIN;                  /* its line is full */
            rc_unknown(r, r->busy ? -1 : 0);
            rc_drop(r);
            return;
        }
    }
    struct pollfd pf = { r->fd, POLLIN, 0 };
    while (poll(&pf, 1, wait_ms) > 0) {        /* it may come in parts */
        ssize_t n = recv(r->fd, r->buf + r->got, (size_t)(RC_RECORD - r->got), 0);
        if (n > 0) r->got += (int)n;
        if (r->got == RC_RECORD) { r->busy = 0; rc_take(r); rc_drop(r); return; }
        if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) { r->busy = 0; rc_unknown(r, 0); rc_drop(r); return; }
    }
    if (now - r->since >= RC_BUSY_MS) { r->busy = 1; rc_unknown(r, -1); }
}

#endif
