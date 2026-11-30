#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ha_fields.h"

/*
 * What the device and Home Assistant say to each other over MQTT (spec §12.2-§12.5, D32): the topics,
 * the discovery configs, the state, the commands and the mapped fields' values. Pure C on cJSON,
 * host-buildable.
 */

#define HA_TOPIC_MAX 128   /* the longest topic the device builds: a discovery config's */
#define HA_PAYLOAD_MAX 3072 /* the largest payload it builds: the select's config, 16 names of control characters */
#define HA_TEXT_LEN 48     /* a text value, up to 47 bytes */
#define HA_MESSAGE_LEN 97  /* the message, up to 96 bytes (spec §12.7) */
#define HA_STATE_MAX 1280  /* the state's JSON at its largest, 998 bytes with D47's 16 presets (test_the_largest_state_fits) */

/* "reflbo/<id>/<leaf>": the state, the action, the commands. */
void ha_topic(char *out, size_t size, const char *id, const char *leaf);

typedef enum {
    HA_CMD_NONE,
    HA_CMD_PRESET,  /* cmd/preset: a preset's id or name */
    HA_CMD_NEXT,    /* cmd/next: PRESS */
    HA_CMD_SYNC,    /* cmd/sync: PRESS */
    HA_CMD_MESSAGE, /* cmd/message: the text; "" clears it */
    /* D47: the settings HA changes (spec §12.4) */
    HA_CMD_CYCLE,         /* cmd/cycle: ON or OFF */
    HA_CMD_CYCLE_S,       /* cmd/cycle_s: seconds */
    HA_CMD_SYNC_MODE,     /* cmd/sync_mode: an option of ha_sync_modes */
    HA_CMD_SYNC_INTERVAL, /* cmd/sync_interval: minutes */
    HA_CMD_QUIET,         /* cmd/quiet: ON or OFF */
    HA_CMD_SCHEDULE,      /* cmd/schedule: ON or OFF */
    HA_CMD_DISPLAY_MIN,   /* cmd/display_min: minutes */
    HA_CMD_IN_CYCLE,      /* cmd/in_cycle/<preset id>: ON or OFF */
} ha_cmd_t;

#define HA_PRESETS_MAX 16    /* the presets HA sees: UI_PRESET_MAX */
#define HA_PRESET_ID_LEN 16  /* a preset's id, with its terminator: UI_PRESET_ID_LEN */
#define HA_CYCLE_MIN_S 10    /* D47's ranges, the page's (spec §5.4, §9.3, §5.1) */
#define HA_CYCLE_MAX_S 3600
#define HA_SYNC_INTERVAL_MIN 15
#define HA_SYNC_INTERVAL_MAX 1440
#define HA_DISPLAY_MIN 1
#define HA_DISPLAY_MAX 15
#define HA_SYNC_MODES 4
extern const char *const ha_sync_modes[HA_SYNC_MODES]; /* sync.mode's names, in settings_sync_mode_t's order */

/* The command reflbo/<id>/cmd/<name> carries (its first `len` bytes; esp-mqtt's aren't terminated). */
ha_cmd_t ha_cmd_parse(const char *id, const char *topic, size_t len);
/* cmd/in_cycle/<preset id>'s id into `out`: 1 to 15 bytes without a '/'. False for any other topic. */
bool ha_cmd_preset_id(const char *id, const char *topic, size_t len, char *out, size_t size);
/* A button's payload, as discovery sets it: "PRESS". */
bool ha_cmd_press(const char *payload, size_t len);
/* D47: a switch's "ON" or "OFF"; false for anything else. */
bool ha_cmd_switch(const char *payload, size_t len, bool *on);
/* D47: a number entity's value, "60" or "60.0", rounded half away from zero and clamped to [min, max]; false for one
 * that isn't a plain decimal number. */
bool ha_cmd_number(const char *payload, size_t len, int min, int max, int *out);
/* D47: an option's index by its exact name; -1 for none. */
int ha_cmd_option(const char *payload, size_t len, const char *const options[], int count);
/* The message's text: control characters as spaces, cut at a character to 96 bytes. */
void ha_message_text(const char *payload, size_t len, char *out, size_t size);

typedef enum {
    HA_PRESS_SHORT,
    HA_PRESS_DOUBLE,
    HA_PRESS_LONG,
} ha_press_t;

/* A dashboard gesture's payload on reflbo/<id>/action (spec §12.8): "key_short" ... "boot_long"; NULL for
 * no such press. */
const char *ha_action_payload(bool boot, ha_press_t press);

typedef struct {
    uint8_t kind;     /* ha_kind_t */
    bool none;        /* HA says there is none: unknown, unavailable, null or empty (D40); the field clears */
    uint8_t decimals; /* a number's: `number` is the value times 10^decimals */
    bool date_only;   /* a time's that came as a date alone, at its local midnight (D40): it shows as a date */
    int32_t number;
    uint32_t time;    /* a time's: UTC seconds (D40) */
    char text[HA_TEXT_LEN];
} ha_value_t;

/* A mapped topic's payload as field `f` reads it (spec §12.5): its json_path's value if it has one, else
 * the payload itself, which may also be a JSON number, string or boolean. A number field takes a number,
 * a boolean (1 or 0) or a string holding a number, rounded half away from zero to its precision, or to its
 * own decimals up to 3 (fewer if it is too large for them); a text field takes anything but an object or
 * a list (a boolean reads "on" or "off"), cut at a character; a time field an ISO 8601 time with its zone, or
 * seconds or ms since 1970 from 2001 on (D40); a text's state with a label reads as the label (D40). HA's unknown
 * and unavailable, null and an empty payload are no value: true with `none` (D40). False for a value that doesn't
 * read: the field keeps what it had. */
bool ha_value_parse(const ha_field_t *f, const char *payload, size_t len, ha_value_t *out);

/* The device's state (spec §12.2): what reflbo/<id>/state carries, retained. */
typedef struct {
    bool has_temp, has_hum, has_battery, has_rssi;
    int32_t temp_c100;    /* 0.01 °C */
    int32_t hum_pct100;   /* 0.01 % */
    int bat_pct, bat_mv;
    const char *charging; /* "unknown", "discharging", "charging", "full" */
    int rssi;             /* dBm, on the network */
    const char *preset_id, *preset_name;
    uint32_t last_sync; /* UTC of the last sync, whatever came of it; 0 for none */
    bool sync_problem;      /* the sync's status (D41): a step before the MQTT step failed */
    const char *sync_error; /* the failed steps and why; NULL or "" says "none" */
    uint32_t last_ok_sync;  /* UTC of the last sync that didn't fail; 0 for none */
    uint32_t next_sync;     /* UTC of the next planned one; 0 for none (manual mode) */
    bool has_settings;      /* D47: the settings HA changes, below; left out of the JSON without them */
    bool cycle;             /* auto-cycle on */
    uint16_t cycle_s;
    const char *const *cycle_presets; /* the ids of the presets in the auto-cycle */
    int cycle_count;
    const char *sync_mode; /* an option of ha_sync_modes */
    uint16_t sync_interval_min;
    bool quiet, schedule;
    uint8_t display_min;
    const char *fw;
    uint32_t uptime_s;
} ha_state_t;

size_t ha_state_json(const ha_state_t *s, char *out, size_t size); /* 0 if `size` is too small */

#define HA_SYNC_ERROR_LEN 96 /* the state's sync_error (D41) */
/* The state's sync_error (D41): each failed step of `count`, in order, as "name: detail" (the name alone without a
 * detail), joined by "; "; "none" with none. A step that doesn't fit ends it with an ellipsis. True if any failed. */
bool ha_sync_error(const char *const names[], const char *const details[], const bool failed[], int count, char *out,
                   size_t size);

/* spec §12.3: twice the expected interval plus 10 min; 0 (none) without one. */
uint32_t ha_expire_after_s(uint32_t expected_s);

/* Discovery (spec §12.3): the sensors, the sync's problem (D41), the preset's select, two buttons, the message's
 * notify entity, six device triggers, the settings (D47) and a switch for each preset's place in the cycle, under one
 * device. */
typedef struct {
    const char *id;     /* "reflbo-bb94": the device, its client id and its topics' node */
    const char *prefix; /* "homeassistant" */
    const char *fw;
    uint32_t expire_after_s; /* the sensors'; 0 leaves it out (manual mode) */
    const char *const *presets; /* the select's options: the presets' names */
    const char *const *preset_ids; /* D47: their ids, for their switches; NULL: none */
    int preset_count;
    const char *broker; /* "host:port": in no config, but in the hash, as another broker hasn't seen them */
} ha_disc_t;

#define HA_DISC_FIXED 28 /* the configs every device has; a preset's switch follows each (D47) */
#define HA_DISC_MAX (HA_DISC_FIXED + HA_PRESETS_MAX)
/* How many configs `d` makes: HA_DISC_FIXED and one a preset. */
int ha_disc_count(const ha_disc_t *d);
/* Config `i` of ha_disc_count(): its topic and its payload, retained. False past the last, or if one doesn't fit. */
bool ha_disc_message(const ha_disc_t *d, int i, char *topic, size_t topic_size, char *payload,
                     size_t payload_size);
/* CRC-32 of the broker and every config's topic and payload: what NVS sys/mqtt_disc keeps once they went out. */
uint32_t ha_disc_hash(const ha_disc_t *d);
/* D47: the config topic of preset `preset_id`'s switch, where an empty retained message removes it from HA. */
bool ha_disc_cycle_topic(const ha_disc_t *d, const char *preset_id, char *topic, size_t size);
