// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The ui_svc.h calls for text messages, call alert and radio check, on the DMR data service's API
// (core/dmr/dmr_data_api.h, safe from any task). Its events are polled (dmr_data_serial) and handed to the UI as
// ui_notify events, which become banners. Built only with the data core; otherwise the weak stubs stay.
#include "config.h"

#if CONFIG_DMR_DATA_CORE
#include <string.h>
#include "ui_svc.h"
#include "dmr/dmr_data_api.h"
#include "codeplug/codeplug.h"
#include "hal_time.h"
#include "board.h"
#include "storage/storage.h"

static dmrDataMessage_t inbox_message;	// shared by the UI task; too big for its stack

uint32_t ui_svc_feat_data(void)
{
	return (CONFIG_DMR_SMS ? UI_FEAT_SMS : 0) | (CONFIG_DMR_SIGNALING ? UI_FEAT_SIGNALING : 0) |
	       (CONFIG_ZONE_SHARE ? UI_FEAT_ZONE_SHARE : 0);
}

static void contact_name(uint32_t id, bool group, char *out, size_t len)
{
	contact_t c;
	out[0] = 0;
	if (codeplug_contact_find(id, group, &c)) {
		strncpy(out, c.name, len - 1);
		out[len - 1] = 0;
	}
}

// DM-36 builds set CAPSULE_MSGLOG=0: no RAM to spare for the history's index
#ifndef CAPSULE_MSGLOG
#define CAPSULE_MSGLOG 1
#endif
#if CAPSULE_MSGLOG
// ======================= Capsule message history =======================
// The DMR messages received and sent, in the board's flash (hal_flash_map_t.msglog_*): a ring of 256-byte records,
// written once each, the oldest sector erased when the ring comes round. A record:
//   0 magic "CMSG"  4 sequence  8 flags  9 text length  10 minutes since 2000 (UTC from the GPS, 0 unknown, 4 bytes
//   at 10..13)  14..15 0  16 the other station's ID  20 text (UI_MSG_TEXT_MAX)  252 CRC-32 of the rest but the flags
// The flags byte is outside the CRC: its bits only ever go from 1 to 0 in place (read, deleted). A RAM index, newest
// first, is built from the flash at the first use
#define LOG_SLOT	256u
#define LOG_MAGIC	0x47534D43u
#define LOG_F_RECEIVED	0x01u	// clear: one we sent
#define LOG_F_PRIVATE	0x02u	// clear: to or from a talkgroup
#define LOG_F_UNREAD	0x04u
#define LOG_F_PRESENT	0x08u	// clear: deleted
#define LOG_MAX		48u

static struct {
	uint32_t seq, ms;	// ms: hal_millis() when it came this power-up, 0 earlier
	uint8_t slot, flags;
} lx[LOG_MAX];			// the present records, newest first
static uint8_t lx_n, lx_slots, lx_next;	// how many; the ring's size in records; the slot written next
static uint32_t lx_seq;
static int8_t lx_state;		// 0 not read yet, 1 ready, -1 no area

static const hal_flash_map_t *log_map(void)
{
	const hal_flash_map_t *m = storage_map();
	if (!storage_ready() || m == NULL || m->msglog_size < 2u * STORAGE_SECTOR || (m->msglog_addr % STORAGE_SECTOR) ||
	    (m->msglog_size % STORAGE_SECTOR) || board.flash == NULL || board.flash->read == NULL ||
	    board.flash->write == NULL || board.flash->erase == NULL || board.flash->erase_size != STORAGE_SECTOR)
		return NULL;
	return m;
}

static uint32_t log_crc(const uint8_t *r)
{
	uint32_t c = 0xFFFFFFFFu;
	for (uint16_t i = 0; i < 252u; i++) {
		if (i == 8u)
			continue;
		c ^= r[i];
		for (int k = 0; k < 8; k++)
			c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
	}
	return ~c;
}

static uint32_t get32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }

static uint8_t lx_rec[LOG_SLOT];	// one record at a time (the UI task's stack is small)

static bool log_read(uint8_t slot)
{
	const hal_flash_map_t *m = log_map();
	if (m == NULL)
		return false;
	storage_lock();
	bool ok = board.flash->read(m->msglog_addr + (uint32_t)slot * LOG_SLOT, lx_rec, LOG_SLOT);
	storage_unlock();
	return ok && get32(lx_rec) == LOG_MAGIC && get32(lx_rec + 252) == log_crc(lx_rec);
}

static void log_flags(uint8_t slot, uint8_t flags)
{
	const hal_flash_map_t *m = log_map();
	if (m == NULL)
		return;
	storage_lock();
	(void)board.flash->write(m->msglog_addr + (uint32_t)slot * LOG_SLOT + 8u, &flags, 1);
	storage_unlock();
}

// Minutes since 2000-01-01 UTC from the GPS's clock, 0 without one
static uint32_t log_minutes(void)
{
	ui_position_t pos;
	if (!ui_svc_position(&pos) || !pos.fix || pos.utc_date == 0u || pos.utc_hms == 0xFFFFFFFFu)
		return 0;
	uint32_t date = pos.utc_date, hms = pos.utc_hms;
	int d = (int)(date / 10000u), mo = (int)(date / 100u % 100u), y = 2000 + (int)(date % 100u);
	// days from 2000-01-01 (the civil-from-days inverse, March-based years)
	int yy = mo <= 2 ? y - 1 : y;
	int era = yy / 400, yoe = yy - era * 400;
	int doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1;
	int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
	long days = (long)era * 146097 + doe - 730425;
	if (days < 0)
		return 0;
	return (uint32_t)days * 1440u + hms / 10000u * 60u + hms / 100u % 100u + 1u;
}

static void lx_insert(uint32_t seq, uint32_t ms, uint8_t slot, uint8_t flags)
{
	uint8_t at = 0;
	while (at < lx_n && lx[at].seq > seq)
		at++;
	if (lx_n == LOG_MAX) {
		if (at >= LOG_MAX)
			return;
		lx_n--;
	}
	memmove(&lx[at + 1], &lx[at], (size_t)(lx_n - at) * sizeof lx[0]);
	lx[at].seq = seq;
	lx[at].ms = ms;
	lx[at].slot = slot;
	lx[at].flags = flags;
	lx_n++;
}

static bool log_ready(void)
{
	if (lx_state != 0)
		return lx_state > 0;
	const hal_flash_map_t *m = log_map();
	if (m == NULL) {
		lx_state = -1;
		return false;
	}
	uint32_t n = m->msglog_size / LOG_SLOT;
	lx_slots = (uint8_t)(n > LOG_MAX ? LOG_MAX : n);
	lx_n = 0;
	uint32_t newest = 0;
	int newest_slot = -1;
	for (uint8_t s = 0; s < lx_slots; s++) {
		if (!log_read(s))
			continue;
		uint32_t seq = get32(lx_rec + 4);
		if (newest_slot < 0 || seq > newest) {
			newest = seq;
			newest_slot = s;
		}
		if (lx_rec[8] & LOG_F_PRESENT)
			lx_insert(seq, 0, s, lx_rec[8]);
	}
	lx_seq = newest_slot < 0 ? 1u : newest + 1u;
	lx_next = (uint8_t)(newest_slot < 0 ? 0 : (newest_slot + 1) % lx_slots);
	lx_state = 1;
	return true;
}

static void log_add(bool received, uint32_t peer, bool group, const char *text)
{
	const hal_flash_map_t *m = log_map();
	if (!log_ready() || m == NULL)
		return;
	uint32_t per = STORAGE_SECTOR / LOG_SLOT;
	uint32_t addr = m->msglog_addr + (uint32_t)lx_next * LOG_SLOT;
	if (lx_next % per == 0u) {
		// a new sector: erase it, and with it the oldest records
		for (uint8_t i = 0; i < lx_n;)
			if (lx[i].slot / per == lx_next / per) {
				memmove(&lx[i], &lx[i + 1], (size_t)(lx_n - i - 1u) * sizeof lx[0]);
				lx_n--;
			} else {
				i++;
			}
		storage_lock();
		bool ok = board.flash->erase(addr);
		storage_unlock();
		if (!ok)
			return;
	}
	memset(lx_rec, 0, sizeof lx_rec);
	put32(lx_rec, LOG_MAGIC);
	put32(lx_rec + 4, lx_seq);
	uint8_t flags = (uint8_t)(0xF0u | LOG_F_PRESENT | (received ? LOG_F_RECEIVED | LOG_F_UNREAD : 0) |
				  (group ? 0 : LOG_F_PRIVATE));
	lx_rec[8] = flags;
	size_t len = strnlen(text, UI_MSG_TEXT_MAX);
	lx_rec[9] = (uint8_t)len;
	put32(lx_rec + 10, log_minutes());
	put32(lx_rec + 16, peer);
	memcpy(lx_rec + 20, text, len);
	put32(lx_rec + 252, log_crc(lx_rec));
	storage_lock();
	bool ok = board.flash->write(addr, lx_rec, LOG_SLOT);
	storage_unlock();
	if (ok)
		lx_insert(lx_seq, hal_millis() | 1u, lx_next, flags);
	lx_seq++;
	lx_next = (uint8_t)((lx_next + 1u) % lx_slots);
}

bool ui_svc_msglog_on(void) { return log_ready(); }
bool ui_svc_msg_sent(uint16_t i) { return log_ready() && i < lx_n && !(lx[i].flags & LOG_F_RECEIVED); }

// A record's ID for the screens (the message screen keeps it in its arg, under the flag bits): 1 .. 0x3FFF
static uint16_t log_id(uint8_t k) { return (uint16_t)(lx[k].seq % 0x3FFFu + 1u); }

static int log_find(uint16_t id)
{
	for (uint8_t k = 0; k < lx_n; k++)
		if (log_id(k) == id)
			return k;
	return -1;
}

static bool log_get(uint8_t i, ui_msg_t *out)
{
	if (i >= lx_n || !log_read(lx[i].slot))
		return false;
	memset(out, 0, sizeof *out);
	uint8_t f = lx[i].flags;
	out->src = get32(lx_rec + 16);
	out->group = !(f & LOG_F_PRIVATE);
	out->sent = !(f & LOG_F_RECEIVED);
	out->unread = (f & (LOG_F_RECEIVED | LOG_F_UNREAD)) == (LOG_F_RECEIVED | LOG_F_UNREAD);
	uint32_t then = get32(lx_rec + 10), now = lx[i].ms ? 0 : log_minutes();
	if (lx[i].ms)
		out->age_ms = hal_millis() - lx[i].ms;
	else if (then && now >= then)
		out->age_ms = (now - then) * 60000u;
	else
		out->earlier = true;
	contact_name(out->src, out->group && out->sent, out->name, sizeof out->name);
	uint8_t len = lx_rec[9] > UI_MSG_TEXT_MAX ? UI_MSG_TEXT_MAX : lx_rec[9];
	memcpy(out->text, lx_rec + 20, len);
	out->text[len] = 0;
	return true;
}

static void log_mark_read(uint8_t i)
{
	if (i < lx_n && (lx[i].flags & LOG_F_UNREAD)) {
		lx[i].flags &= (uint8_t)~LOG_F_UNREAD;
		log_flags(lx[i].slot, lx[i].flags);
	}
}

#else
#define log_ready() false
bool ui_svc_msglog_on(void) { return false; }
bool ui_svc_msg_sent(uint16_t i) { (void)i; return false; }
#endif

uint16_t ui_svc_msg_count(void)
{
#if CAPSULE_MSGLOG
	if (log_ready())
		return lx_n;
#endif
	int n = sms_inbox_count();
	return (uint16_t)(n < 0 ? 0 : n);
}

uint16_t ui_svc_msg_unread(void)
{
#if CAPSULE_MSGLOG
	if (log_ready()) {
		uint16_t u = 0;
		for (uint8_t i = 0; i < lx_n; i++)
			u += (lx[i].flags & (LOG_F_RECEIVED | LOG_F_UNREAD)) == (LOG_F_RECEIVED | LOG_F_UNREAD);
		return u;
	}
#endif
	int n = sms_inbox_unread();
	return (uint16_t)(n < 0 ? 0 : n);
}

static void message_copy(ui_msg_t *out)
{
	memset(out, 0, sizeof *out);
	out->src = inbox_message.src;
	out->group = inbox_message.group;
	out->unread = inbox_message.unread;
	out->age_ms = hal_millis() - inbox_message.receivedAt;
	contact_name(inbox_message.src, false, out->name, sizeof out->name);
	strncpy(out->text, inbox_message.text, UI_MSG_TEXT_MAX);
	out->text[UI_MSG_TEXT_MAX] = 0;
}

uint16_t ui_svc_msg_get(uint16_t i, ui_msg_t *out)
{
#if CAPSULE_MSGLOG
	if (log_ready()) {
		if (i >= lx_n || (out != NULL && !log_get((uint8_t)i, out)))
			return 0;
		return log_id((uint8_t)i);
	}
#endif
	if (!sms_inbox_get(i, &inbox_message))
		return 0;
	if (out != NULL)
		message_copy(out);
	return inbox_message.inboxId;
}

int ui_svc_msg_find(uint16_t id, ui_msg_t *out, bool mark_read)
{
#if CAPSULE_MSGLOG
	if (log_ready()) {
		int k = log_find(id);
		if (k < 0 || (out != NULL && !log_get((uint8_t)k, out)))
			return -1;
		if (mark_read)
			log_mark_read((uint8_t)k);
		return k;
	}
#endif
	int i = sms_inbox_find(id, out != NULL ? &inbox_message : NULL, mark_read);
	if (i >= 0 && out != NULL)
		message_copy(out);
	return i;
}

bool ui_svc_msg_delete(uint16_t id)
{
#if CAPSULE_MSGLOG
	if (log_ready()) {
		int k = log_find(id);
		if (k < 0)
			return false;
		log_flags(lx[k].slot, (uint8_t)(lx[k].flags & ~LOG_F_PRESENT));
		memmove(&lx[k], &lx[k + 1], (size_t)(lx_n - k - 1) * sizeof lx[0]);
		lx_n--;
		return true;
	}
#endif
	return sms_inbox_delete_id(id);
}

bool ui_svc_msg_send(uint32_t dst, bool group, const char *text)
{
	// A message to a person asks for the acknowledgment ("Delivered") where its format has one; a group message
	// can't. The format (ETSI IP text, ETSI short data or TMS) is the radio's setting (dmrDataSettings_t smsFormat)
	bool ok = sms_send(dst, group, text, !group, DMR_SMS_FORMAT_DEFAULT);
#if CAPSULE_MSGLOG
	if (ok)
		log_add(false, dst, group, text);	// Capsule: Sent keeps it
#endif
	return ok;
}

bool ui_svc_msg_reply(uint16_t id, const char *text)
{
#if CAPSULE_MSGLOG
	if (log_ready()) {
		int k = log_find(id);
		ui_msg_t m;
		if (k < 0 || !log_get((uint8_t)k, &m))
			return false;
		// to the sender, privately (one we sent: where it went)
		return ui_svc_msg_send(m.src, m.sent && m.group, text);
	}
#endif
	return sms_inbox_find(id, &inbox_message, false) >= 0 &&
	       sms_send(inbox_message.src, false, text, true, (dmr_sms_format_t)inbox_message.format);
}

static uint32_t check_sent_ms;

_Static_assert((int)UI_ARS_OFF == (int)DMR_ARS_STATE_OFF &&
	       (int)UI_ARS_REGISTERING == (int)DMR_ARS_STATE_REGISTERING &&
	       (int)UI_ARS_REGISTERED == (int)DMR_ARS_STATE_REGISTERED &&
	       (int)UI_ARS_REFUSED == (int)DMR_ARS_STATE_REFUSED &&
	       (int)UI_ARS_NO_ANSWER == (int)DMR_ARS_STATE_NO_ANSWER, "ui_svc.h UI_ARS_*");

uint8_t ui_svc_ars_state(void)
{
	return (uint8_t)dmr_data_ars_state();
}

bool ui_svc_radio_check(uint32_t id)
{
	check_sent_ms = hal_millis();
	return dmr_signal_radio_check(id);
}

bool ui_svc_call_alert(uint32_t id)
{
	return dmr_signal_call_alert(id);
}

void ui_svc_poll(void)
{
#if CONFIG_DMR_EMERGENCY
	ui_svc_emergency_poll();
#endif
#if CONFIG_APRS_RX
	ui_svc_aprs_msg_poll();
#endif
	// The event's own serial, not dmr_data_serial(): that one also moves when a message is read or deleted, and the
	// last event would come again ("Message from" over "Message deleted", with its tone)
	static uint32_t seen;
	dmrDataEvent_t d = dmr_data_last_event();
	if (d.serial == seen)
		return;
	seen = d.serial;
	ui_event_t ev;
	memset(&ev, 0, sizeof ev);
	ev.id = d.id;
	switch (d.kind) {
	case DMR_DATA_EV_SMS_RECEIVED: {
		ui_msg_t m;
		ev.kind = UI_EV_MESSAGE;
		ev.index = 0;	// the newest
#if CAPSULE_MSGLOG
		if (log_ready() && sms_inbox_get(0, &inbox_message))
			log_add(true, inbox_message.src, inbox_message.group, inbox_message.text);	// Capsule: the Inbox
#endif
		if (ui_svc_msg_get(0, &m)) {
			strncpy(ev.text, m.text, sizeof ev.text - 1);
		}
		break;
	}
	case DMR_DATA_EV_SMS_SENT:
	case DMR_DATA_EV_SMS_FAILED:
		ev.kind = UI_EV_MESSAGE_SENT;
		ev.ok = d.kind == DMR_DATA_EV_SMS_SENT;
		ev.index = (ev.ok && !sms_send_confirmed()) ? 1 : 0;	// on air, but nothing confirms delivery
		break;
	case DMR_DATA_EV_SMS_BLOCKED:
		ev.kind = UI_EV_MESSAGE_SENT;
		ev.index = 2;	// never on air: not "no answer"
		break;
	case DMR_DATA_EV_CALL_ALERT:
		ev.kind = UI_EV_CALL_ALERT;
		break;
	case DMR_DATA_EV_CALL_ALERT_ACKED:
	case DMR_DATA_EV_CALL_ALERT_FAILED:
		ev.kind = UI_EV_CALL_ALERT_RESULT;
		ev.ok = d.kind == DMR_DATA_EV_CALL_ALERT_ACKED;
		break;
	case DMR_DATA_EV_RADIO_CHECK_OK:
	case DMR_DATA_EV_RADIO_CHECK_FAILED:
		ev.kind = UI_EV_RADIO_CHECK;
		ev.ok = d.kind == DMR_DATA_EV_RADIO_CHECK_OK;
		ev.ms = d.atMs - check_sent_ms;
		break;
#if CONFIG_ZONE_SHARE
	case DMR_DATA_EV_ZONE_OFFER:
	case DMR_DATA_EV_ZONE_SENT:
	case DMR_DATA_EV_ZONE_FAILED:
		// ui_svc_zone.c fills these whole (the offer's text, a talkgroup's name)
		if (ui_svc_zone_event(d.kind, d.id, &ev))
			ui_notify(&ev);
		return;
#endif
	default:
		return;		// ARS changes and checks of us stay off the screen
	}
	contact_name(d.id, false, ev.name, sizeof ev.name);
	ui_notify(&ev);
}
#endif
