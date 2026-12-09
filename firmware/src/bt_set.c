/* SPDX-License-Identifier: GPL-3.0-only
 * BLE MIDI: 2026 DEADACTIVE
 * Drum machine fork: 2026 DEADACTIVE */
/* FELUCCA_BLE (felucca.c includes it first of the Bluetooth files, after ble/ble_core.h and storage.c): what the
 * Bluetooth page keeps over power-off (after felucca-ble's bt_set.c; docs/ble/PORTING.md rule 5).
 *   In the settings record, as before (both builds read and write them, project.c persist_boot / settings_save: the
 * btset bits, panel.c): MODE AUTO / SMC DAW / MIDI, AUTOSTART, and the one device the first Bluetooth page remembered.
 * Saved when the menu closes (menu_close), as the other menu settings. The record has no room for more (its spare
 * bits are taken) and is never grown: an older Hortator would refuse a longer one and lose every setting.
 *   In the Bluetooth store, a storage object of its own (bt_st): ROLE, RECONNECT, MODE FM-LINK (a flag over btset's
 * MODE, so an older firmware reads the MODE it last had), the saved devices (bt_devs.c), this FM-1's Bluetooth address
 * and the radio calibration's copy (bt_devs.c bt_mac, bt_rf_io). Two copies, flash 0x9F000 (the sector after the four
 * projects' 0x97000..0x9EFFF) and 0xFE000 (after the settings' 0xFC000..0xFDFFF), both inside the store's flash window
 * (fm1_flash.h FL_STORE_OK) and used by nothing else: user samples 0xA0000..0xD3FFF but the projects' variations
 * 0xC0000..0xC7FFF, the lock banks 0xD4000..0xDBFFF (0.24.0), MIDI LEARN and the user presets 0xDC000..0xDFFFF, the
 * update staging 0xE0000.., the stock config store
 * 0xE5000..0xFBFFF (never written; the radio calibration lives there); the loader's update-record sweep only erases
 * sectors whose last 256 bytes hold a record (an erased tail here). A write goes to the copy that is not the newest:
 * erase, the record without its magic, then the magic word last, then read back; a torn write leaves the other copy
 * in charge (the newer valid sequence wins).
 * Its own magic and version; older firmware never reads it. No store yet (a first start of this build): the device the
 * settings record remembers becomes the first saved device (a controller; its name is filled in when a scan sees it,
 * bt_devs_frame), MODE and AUTOSTART are the record's. Written only from the main loop, never while the transport
 * runs (an erase holds the audio off): a change waits for the stop (bt_st_poll). */
#define BT_ST_MAGIC 0x31544248u                       /* "HBT1" */
#define BT_ST_VER 1u
#define BT_ST_A 0x9F000u
#define BT_ST_B 0xFE000u
#define BT_NDEV 8u
typedef struct { uint8_t addr[6], flags, rsv; char name[16]; } bt_st_dev_t;   /* flags: bit 0 a random address, bit
                                                                               * 1 an FM-1, bit 7 used */
typedef struct {
    uint32_t magic;
    uint16_t ver, len;                               /* BT_ST_VER, sizeof the record */
    uint32_t seq;                                    /* the newer valid copy wins (wrapping) */
    uint8_t set;                                     /* bit 0 ROLE DEVICE, bits 1-2 RECONNECT (0 AUTO 1 FAST 2 SLOW),
                                                      * bit 3 MODE FM-LINK, bits 4-5 host layout, bit 6 time sync */
    uint8_t rsv[3]; /* headphone builds: saved session role, pending host request, local speaker mode */
    bt_st_dev_t dev[BT_NDEV];                        /* the saved devices in the user's pick order (bt_devs.c) */
    uint8_t mac[8];                                  /* this FM-1's address, [6] 0xA5 when made (bt_mac) */
    uint8_t rf[72];                                  /* the radio calibration's 68 bytes, [68] 0xA5 when kept */
    uint32_t crc;                                    /* st_crc32 of everything before it */
} bt_st_rec_t;
_Static_assert(sizeof(bt_st_rec_t) == 292u, "the Bluetooth store's record");
static struct {
    uint8_t loaded, dirty, cur;                      /* cur: the copy now in charge (0 A, 1 B, 2 none) */
    uint8_t fails;                                   /* writes that did not read back (`ble` has the console) */
    bt_st_rec_t r;
} bt_st;

#if FELUCCA_HEADPHONE_AUDIO
/* SDK remote database: two sets of ten 32-byte records and one global
 * record. The original settings record and its CRC keep their exact layout.
 * The extension fits in each settings sector and shares its magic-last commit. */
#if WZ_WIFI_SESSION
/* Separate CRC and offset preserve existing headphone bonds and settings. */
static struct { uint8_t code[8]; uint32_t crc; } wifi_bond;
#include "ble/headphone_radio.h"
static struct { hp_device_t peer; uint32_t crc; } phone_card;
_Static_assert(320 + sizeof wifi_bond <= 352 && 352 + sizeof phone_card <= 408, "headset name offset");
/* Personal controls share the stopped, alternating magic-last transaction.
 * Older records and an interrupted extension retain the Classic detector. */
static struct {
    uint8_t version, guard, manual, name;
    uint8_t left, dim, motion, no_resume;
    struct { uint8_t id[6], mode, ticks; } delay[3];
    uint8_t page, track, home, has_view;
    char label[16];
    uint32_t crc;
} wz_pref;
_Static_assert(408 + sizeof wz_pref <= 512, "local controls overlap headphone data");
_Static_assert(sizeof(bt_st_rec_t) <= 320 && 320 + sizeof wifi_bond <= 512, "Wi-Fi bond offset");
#endif
#define PHONE_DB_OFFSET 512u
static struct {
    uint8_t record[21][32];
    uint8_t last[6], has_last, reserved;
    uint32_t crc;
} phone_db __attribute__((section(".pool")));
_Static_assert(PHONE_DB_OFFSET + sizeof phone_db <= 4096u, "Bluetooth settings sector");
#if FELUCCA_FLASH
static void phone_db_load(uint32_t base)
{
#if WZ_WIFI_SESSION
    if (st_read(base + 320, &wifi_bond, sizeof wifi_bond) ||
        wifi_bond.crc != st_crc32(wifi_bond.code, sizeof wifi_bond.code))
        memset(&wifi_bond, 0, sizeof wifi_bond);
    if (st_read(base + 352, &phone_card, sizeof phone_card) ||
        phone_card.crc != st_crc32(&phone_card.peer, sizeof phone_card.peer))
        memset(&phone_card, 0, sizeof phone_card);
    phone_card.peer.label[sizeof phone_card.peer.label - 1] = 0;
    if (st_read(base + 408, &wz_pref, sizeof wz_pref) || wz_pref.version != 1 ||
        wz_pref.crc != st_crc32(&wz_pref, sizeof wz_pref - 4u))
        memset(&wz_pref, 0, sizeof wz_pref);
    master_guard_set(wz_pref.guard == 1);
    wz_dim = wz_pref.dim <= 2 ? wz_pref.dim : 0;
    wz_motion = wz_pref.motion <= 2 ? wz_pref.motion : 0;
    wz_pref.label[NAME_LEN] = 0;
#endif
    if (st_read(base + PHONE_DB_OFFSET, &phone_db, sizeof phone_db) ||
        phone_db.crc != st_crc32(&phone_db, sizeof phone_db - sizeof phone_db.crc))
        memset(&phone_db, 0, sizeof phone_db);
}
static int phone_db_save(uint32_t base)
{
    uint8_t check[256];
    const uint8_t *p = (const uint8_t *)&phone_db;
#if WZ_WIFI_SESSION
    wz_pref.version = 1;
    wz_pref.crc = st_crc32(&wz_pref, sizeof wz_pref - 4u);
    if (st_prog(base + 408, &wz_pref, sizeof wz_pref) ||
        st_read(base + 408, check, sizeof wz_pref) || memcmp(check, &wz_pref, sizeof wz_pref))
        return -1;
    wifi_bond.crc = st_crc32(wifi_bond.code, sizeof wifi_bond.code);
    phone_card.crc = st_crc32(&phone_card.peer, sizeof phone_card.peer);
    if (st_prog(base + 352, &phone_card, sizeof phone_card) ||
        st_read(base + 352, check, sizeof phone_card) || memcmp(check, &phone_card, sizeof phone_card))
        return -1;
    if (st_prog(base + 320, &wifi_bond, sizeof wifi_bond) ||
        st_read(base + 320, check, sizeof wifi_bond) || memcmp(check, &wifi_bond, sizeof wifi_bond))
        return -1;
#endif
    phone_db.crc = st_crc32(&phone_db, sizeof phone_db - sizeof phone_db.crc);
    for (unsigned i = 0; i < sizeof phone_db; i += sizeof check) {
        unsigned n = sizeof phone_db - i < sizeof check ? sizeof phone_db - i : sizeof check;
        if (st_prog(base + PHONE_DB_OFFSET + i, p + i, n) || st_read(base + PHONE_DB_OFFSET + i, check, n)
            || memcmp(check, p + i, n))
            return -1;
    }
    return 0;
}
#endif
#endif

#if FELUCCA_FLASH
static uint32_t bt_st_sector(uint32_t copy) { return copy ? BT_ST_B : BT_ST_A; }
static int bt_st_valid(const bt_st_rec_t *r)
{
    return r->magic == BT_ST_MAGIC && r->ver == BT_ST_VER && r->len == sizeof *r &&
           r->crc == st_crc32(r, sizeof *r - 4u);
}
#endif

/* the store into RAM, once (the main loop: the page, the BLE unit's hooks); none valid: the first-generation
 * settings carried over */
static void bt_st_load(void)
{
    uint32_t i;
    if (bt_st.loaded)
        return;
    bt_st.loaded = 1;
    bt_st.cur = 2;
#if FELUCCA_FLASH
    if (flash_ok) {
        bt_st_rec_t c;
        int va, vb;
        va = !st_read(bt_st_sector(0), &bt_st.r, sizeof bt_st.r) && bt_st_valid(&bt_st.r);
        vb = !st_read(bt_st_sector(1), &c, sizeof c) && bt_st_valid(&c);
        if (vb && (!va || (c.seq != bt_st.r.seq && c.seq - bt_st.r.seq < 0x80000000u))) {
            bt_st.r = c;
            bt_st.cur = 1;
#if FELUCCA_HEADPHONE_AUDIO
            phone_db_load(bt_st_sector(1));
#endif
            return;
        }
        if (va) {
            bt_st.cur = 0;
#if FELUCCA_HEADPHONE_AUDIO
            phone_db_load(bt_st_sector(0));
#endif
            return;
        }
    }
#endif
    memset(&bt_st.r, 0, sizeof bt_st.r);
#if WZ_WIFI_SESSION
    bt_st.r.set = 1u << 4;                           /* new settings: the SHARED session (bits 4..5: layout + 1) */
#endif
    if (btset.bt_lo | btset.bt_hi) {                 /* the remembered device: the first saved one (a controller) */
        bt_st_dev_t *d = &bt_st.r.dev[0];
        for (i = 0; i < 3u; i++) {
            d->addr[i] = (uint8_t)(btset.bt_lo >> (8u * i));
            d->addr[3u + i] = (uint8_t)(btset.bt_hi >> (8u * i));
        }
        d->flags = (uint8_t)(0x80u | (btset.bt_type & 1u));
    }
}

static void bt_st_save(void) { bt_st.dirty = 1; }   /* written by bt_st_poll (main loop, stopped) */

#if FELUCCA_HEADPHONE_AUDIO
enum { BT_SESSION_NONE, BT_SESSION_HOST_PENDING, BT_SESSION_REMEMBERED };
/* The seven reserved device bytes belong to the store, independent of the
 * list order. They are covered by its existing CRC and magic-last commit. */
static void bt_session_peer(uint8_t id[7], int save)
{
    for (unsigned i = 0; i < 7; ++i) {
        if (save) bt_st.r.dev[i].rsv = id[i];
        else id[i] = bt_st.r.dev[i].rsv;
    }
}
static int bt_session_matches(const uint8_t addr[6], unsigned type)
{
    uint8_t saved[7];
    bt_session_peer(saved, 0);
    return type == saved[6] && !memcmp(addr, saved, 6);
}

static int bt_headphone_db(unsigned slot, void *data, unsigned len, int write)
{
    if (!data || slot >= sizeof phone_db.record / sizeof phone_db.record[0] || len > sizeof phone_db.record[0])
        return 0;
    bt_st_load();
    if (!write) {
        memcpy(data, phone_db.record[slot], len);
    } else if (memcmp(data, phone_db.record[slot], len)) {
        memcpy(phone_db.record[slot], data, len);
        bt_st_save();
    }
    return (int)len;
}
#endif

/* the main loop (core_ble_api.c bt_service): a change written once the transport is stopped */
static void bt_st_poll(void)
{
#if FELUCCA_FLASH
    uint32_t base, copy;
    bt_st_rec_t chk;
    if (bt_st.dirty != 1 || !flash_ok || transport_busy())
        return;
    bt_st.dirty = 0;
    copy = bt_st.cur == 0u ? 1u : 0u;                /* the other copy (none yet: A) */
    base = bt_st_sector(copy);
    bt_st.r.magic = BT_ST_MAGIC;
    bt_st.r.ver = BT_ST_VER;
    bt_st.r.len = sizeof bt_st.r;
    bt_st.r.seq++;
    bt_st.r.crc = st_crc32(&bt_st.r, sizeof bt_st.r - 4u);
    if (st_erase(base) || st_prog(base + 4u, (const uint8_t *)&bt_st.r + 4u, 256u - 4u) ||
        st_prog(base + 256u, (const uint8_t *)&bt_st.r + 256u, sizeof bt_st.r - 256u) ||
#if FELUCCA_HEADPHONE_AUDIO
        phone_db_save(base) ||
#endif
        st_prog(base, &bt_st.r, 4u) ||               /* the magic last: the commit */
        st_read(base, &chk, sizeof chk) || memcmp(&chk, &bt_st.r, sizeof chk)) {
        bt_st.fails++;
#if FELUCCA_HEADPHONE_AUDIO
        bt_st.dirty = 2;                             /* retry on an explicit save or the next change */
#endif
        return;                                      /* (the other copy stays in charge) */
    }
    bt_st.cur = (uint8_t)copy;
#endif
}

enum { BT_MODE_AUTO, BT_MODE_SMC, BT_MODE_MIDI, BT_MODE_LINK };   /* LINK: FM-Link only, no MIDI either way */
enum { BT_RATE_AUTO, BT_RATE_FAST, BT_RATE_SLOW };   /* RECONNECT: a host link's rest after a drop (bt_set_slow) */
#if FELUCCA_HEADPHONE_AUDIO
#include "ble/headphone_audio.h"
#include "ble/headphone_radio.h"
static void mute_local_dac(void);

/* Bytes after the RF calibration and its marker were zero-filled on WZ23.
 * Local preferences stay out of project and session snapshots. */
#define ALIGN_MODE bt_st.r.rf[69]
#define ALIGN_TICKS bt_st.r.rf[70]
enum { ALIGN_OFF, ALIGN_MANUAL, ALIGN_AUTO, ALIGN_MAX = 60 };
#if WZ_WIFI_SESSION
static struct { uint8_t mode, ticks, compare, active, id[6], local; } calibration;
static void wz_load_delay(const uint8_t *addr)
{
    calibration.active = align_click = 0;
    ALIGN_MODE = ALIGN_TICKS = 0;
    for (unsigned i = 0; i < 3; i++) {
        if (memcmp(wz_pref.delay[i].id, addr, 6)) continue;
        if (wz_pref.delay[i].mode <= ALIGN_AUTO && wz_pref.delay[i].ticks <= ALIGN_MAX) {
            ALIGN_MODE = wz_pref.delay[i].mode;
            ALIGN_TICKS = wz_pref.delay[i].ticks;
        }
        break;
    }
}
#endif
static unsigned output_delay(void)
{
#if WZ_WIFI_SESSION
    if (calibration.active && !calibration.compare) {
        if (calibration.mode == ALIGN_MANUAL || (calibration.mode == ALIGN_AUTO &&
            ((align_peer & 1u) || headphone_radio_has_media())))
            return (calibration.ticks * FS + 100u) / 200u;
        return 0;
    }
#endif
    if (ALIGN_MODE == ALIGN_MANUAL ||
        (ALIGN_MODE == ALIGN_AUTO && ((align_peer & 1u) || headphone_radio_has_media())))
        return ALIGN_TICKS <= ALIGN_MAX ? (ALIGN_TICKS * FS + 100u) / 200u : 0;
    return 0;
}

/* Loaded before DMA starts. The audio IRQ only reads the local mode. */
static unsigned speaker_mode(void)
{
    unsigned mode = bt_st.r.rsv[2];
    return mode <= SPEAKER_DIGITAL_ONLY ? mode : SPEAKER_MUTE_WITH_BT;
}

static void speaker_set_mode(unsigned mode)
{
    if (mode == speaker_mode()) return;
    bt_st.r.rsv[2] = (uint8_t)mode;
    if (mode == SPEAKER_DIGITAL_ONLY)
        mute_local_dac();
    bt_st_save();
}

static int speaker_save_digital_only(void)
{
#if FELUCCA_FLASH
    if (transport_busy() || !flash_ok) return 0;
    bt_st_load();
    speaker_set_mode(SPEAKER_DIGITAL_ONLY);
    /* A failed background save leaves the selected mode in RAM. An explicit
     * save retries it, including when the same mode is already selected. */
    if (bt_st.dirty == 2) bt_st_save();
    bt_st_poll();
    return !bt_st.dirty && bt_st.cur < 2;
#else
    return 0;
#endif
}
#endif

typedef struct { uint8_t mode, autostart, role, rate; } bt_set_t;   /* role: 1 DEVICE */

static void bt_set_get(bt_set_t *s)
{
    uint32_t set;
    bt_st_load();
    set = bt_st.r.set;
    s->mode = (uint8_t)(set & 8u ? BT_MODE_LINK : btset.btmode <= BT_MODE_MIDI ? btset.btmode : BT_MODE_AUTO);
    s->autostart = (uint8_t)(btset.bt_auto & 1u);
    s->role = (uint8_t)(set & 1u);
#if FELUCCA_HEADPHONE_AUDIO
    s->mode = BT_MODE_LINK;
    /* The project host advertises. Join discovers and connects to it. */
    s->role = song.g[G_CLOCK] != CLK_LINK;
#endif
    s->rate = (uint8_t)(((set >> 1) & 3u) <= BT_RATE_SLOW ? (set >> 1) & 3u : BT_RATE_AUTO);
}

/* MODE (but FM-LINK) and AUTOSTART into btset (saved when the menu closes), the rest into the store (saved at once) */
static void bt_set_put(const bt_set_t *s)
{
    uint32_t set;
    bt_st_load();
    if (s->mode <= BT_MODE_MIDI)
        btset.btmode = s->mode;
    btset.bt_auto = s->autostart & 1u;
    set = (s->role & 1u) | (uint32_t)(s->rate <= BT_RATE_SLOW ? s->rate : 0u) << 1 | (s->mode == BT_MODE_LINK ? 8u : 0u);
#if FELUCCA_HEADPHONE_AUDIO
    set = (set & 6u) | (bt_st.r.set & ~6u); /* keep the regular firmware's saved role and mode */
#endif
    if (set != bt_st.r.set) {
        bt_st.r.set = (uint8_t)set;
        bt_st_save();
    }
}

/* RECONNECT: a host link rests longer after a drop or a failed connect (ble_fail_rest: 8 s, then 16 s): SLOW, or AUTO
 * while the transport plays (a mixer that dropped refuses for ~8 s, each refused try holds the audio off ~12 ms);
 * FAST, or AUTO stopped: 2 s doubling to 16 s */
static int bt_set_slow(int playing)
{
    bt_set_t s;
    bt_set_get(&s);
    return s.rate == BT_RATE_SLOW || (s.rate == BT_RATE_AUTO && playing);
}
