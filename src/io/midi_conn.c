#include "io/midi_conn.h"

#include <stdio.h>
#include <string.h>

static void copy(char* dst, const char* src) { snprintf(dst, FW_MIDI_CONN_NAME, "%s", src ? src : ""); }

void fw_midi_conn_rescan(FwMidiConn* c) {
    int n = c->api.count(c->api.ctx);
    if (n < 0) n = 0;
    if (n > FW_MIDI_CONN_MAX_PORTS) n = FW_MIDI_CONN_MAX_PORTS;
    c->n_ports = n;
    for (int i = 0; i < n; ++i)
        if (c->api.name(c->api.ctx, i, c->ports[i], FW_MIDI_CONN_NAME) != 0) snprintf(c->ports[i], FW_MIDI_CONN_NAME, "(port %d)", i);
}

int fw_midi_conn_find(const FwMidiConn* c, const char* name) {
    if (!name || !name[0]) return -1;
    for (int i = 0; i < c->n_ports; ++i)
        if (strcmp(c->ports[i], name) == 0) return i;
    return -1;
}

static void close_open(FwMidiConn* c) {
    if (c->open[0]) c->api.close(c->api.ctx);
    c->open[0] = '\0';
}

// Try to open the wanted device in the current list; sets the state.
static int try_open(FwMidiConn* c) {
    if (!c->want[0]) {
        c->state = FW_MIDI_CONN_NONE;
        return FW_MIDI_OPEN_OK;
    }
    const int i = fw_midi_conn_find(c, c->want);
    if (i < 0) {
        c->state = FW_MIDI_CONN_MISSING;
        c->last_error = FW_MIDI_OPEN_NO_PORT;
        return FW_MIDI_OPEN_NO_PORT;
    }
    const int r = c->api.open(c->api.ctx, i);
    if (r == FW_MIDI_OPEN_OK) {
        copy(c->open, c->want);
        c->state = FW_MIDI_CONN_CONNECTED;
        c->last_error = FW_MIDI_OPEN_OK;
        return r;
    }
    c->last_error = r;
    c->state = r == FW_MIDI_OPEN_BUSY ? FW_MIDI_CONN_BUSY : r == FW_MIDI_OPEN_NO_PORT ? FW_MIDI_CONN_MISSING : FW_MIDI_CONN_FAILED;
    return r;
}

void fw_midi_conn_init(FwMidiConn* c, FwMidiPortApi api, const char* saved) {
    memset(c, 0, sizeof *c);
    c->api = api;
    copy(c->want, saved);
    fw_midi_conn_rescan(c);
    try_open(c);
}

int fw_midi_conn_connect(FwMidiConn* c, const char* name) {
    close_open(c);
    if (strcmp(c->want, name ? name : "") != 0) ++c->changes;
    copy(c->want, name);
    fw_midi_conn_rescan(c); // fresh indices: the list may be stale
    return try_open(c);
}

void fw_midi_conn_disconnect(FwMidiConn* c) {
    close_open(c);
    if (c->want[0]) ++c->changes;
    c->want[0] = '\0';
    c->state = FW_MIDI_CONN_NONE;
}

void fw_midi_conn_shutdown(FwMidiConn* c) { close_open(c); }

int fw_midi_conn_poll(FwMidiConn* c, double now) {
    const FwMidiConnState before = c->state;
    // A device that reported its own removal is closed at once.
    if (c->open[0] && c->api.lost && c->api.lost(c->api.ctx)) {
        close_open(c);
        c->state = FW_MIDI_CONN_MISSING;
    }
    if (now < c->next_poll) return c->state != before;
    c->next_poll = now + FW_MIDI_CONN_POLL_S;
    fw_midi_conn_rescan(c);
    if (c->open[0]) {
        if (fw_midi_conn_find(c, c->open) < 0) { // unplugged
            close_open(c);
            c->state = FW_MIDI_CONN_MISSING;
        }
    } else if (c->want[0]) {
        try_open(c);
    }
    return c->state != before;
}

int fw_midi_conn_is_open(const FwMidiConn* c) { return c->open[0] != '\0'; }

void fw_midi_conn_label(const FwMidiConn* c, char* buf, int len) {
    if (len <= 0) return;
    switch (c->open[0] ? FW_MIDI_CONN_CONNECTED : c->state) {
    case FW_MIDI_CONN_CONNECTED: snprintf(buf, (size_t)len, "%.40s", c->open); break;
    case FW_MIDI_CONN_MISSING: snprintf(buf, (size_t)len, "%.24s: not plugged in", c->want); break;
    case FW_MIDI_CONN_BUSY: snprintf(buf, (size_t)len, "%.24s: in use elsewhere", c->want); break;
    case FW_MIDI_CONN_FAILED: snprintf(buf, (size_t)len, "%.24s: can't open", c->want); break;
    default: snprintf(buf, (size_t)len, "no MIDI input"); break;
    }
}
