#include "history.h"

#include "config.h"

#include <json-c/json.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define HISTORY_MAX 2000
/* A full map of finished rows with long paths still fits well under this. */
#define HISTORY_FILE_MAX (32 * 1024 * 1024)

typedef struct {
    char key[HISTORY_KEY_MAX];
    long long added;
    Download dl;               /* snapshot, so finished rows outlive aria2 */
    bool snapshot;
} HistoryEntry;

static HistoryEntry *entries;
static int entry_count, entry_cap;
static bool loaded, dirty;

static const char *history_path(void) {
    static char path[PATH_MAX];
    snprintf(path, sizeof path, "%s/history.json", config_dir());
    return path;
}

static HistoryEntry *entry_find(const char *key) {
    for (int i = 0; i < entry_count; i++)
        if (!strcmp(entries[i].key, key)) return &entries[i];
    return NULL;
}

static bool entry_push(const char *key, long long added) {
    if (entry_count == entry_cap) {
        int cap = entry_cap ? entry_cap * 2 : 64;
        if (cap > HISTORY_MAX) cap = HISTORY_MAX;
        if (cap == entry_cap) return false;
        HistoryEntry *p = realloc(entries, (size_t)cap * sizeof *entries);
        if (!p) return false;
        entries = p;
        entry_cap = cap;
    }
    HistoryEntry *e = &entries[entry_count++];
    snprintf(e->key, sizeof e->key, "%s", key);
    e->added = added;
    e->snapshot = false;
    return true;
}

/* A full map drops the oldest timestamp; the download is long gone anyway. */
static void entry_evict(void) {
    int oldest = 0;
    for (int i = 1; i < entry_count; i++)
        if (entries[i].added < entries[oldest].added) oldest = i;
    entries[oldest] = entries[entry_count - 1];
    entry_count--;
}

/* "removed" is not history: the user already deleted that row. */
static bool finished_status(const char *status) {
    return !strcmp(status, "complete") || !strcmp(status, "error");
}

static unsigned key_hash(const char *s) {
    unsigned h = 2166136261u;
    for (; *s; s++) {
        h ^= (unsigned char)*s;
        h *= 16777619u;
    }
    return h;
}

void history_key(const Download *d, char *out, size_t cap) {
    if (d->info_hash[0]) snprintf(out, cap, "t:%s", d->info_hash);
    else snprintf(out, cap, "p:%s/%s", d->dir, d->name);
}

static long long json_int(struct json_object *v, const char *key) {
    struct json_object *o;
    if (!v || !json_object_object_get_ex(v, key, &o)) return 0;
    return json_object_get_int64(o);
}

static void json_str(struct json_object *v, const char *key, char *out, size_t cap) {
    struct json_object *o;
    out[0] = 0;
    if (!v || !json_object_object_get_ex(v, key, &o)) return;
    const char *s = json_object_get_string(o);
    if (s) snprintf(out, cap, "%s", s);
}

void history_load(void) {
    loaded = true;
    dirty = false;
    entry_count = 0;
    FILE *f = fopen(history_path(), "r");
    if (!f) return;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size < 0 || size > HISTORY_FILE_MAX) {
        fclose(f);
        return;
    }
    char *text = malloc((size_t)size + 1);
    if (!text) {
        fclose(f);
        return;
    }
    size_t got = fread(text, 1, (size_t)size, f);
    text[got] = 0;
    fclose(f);
    struct json_object *v = json_tokener_parse(text);
    free(text);
    if (!v) return;
    json_object_object_foreach(v, key, val) {
        /* Older files hold only the first-seen timestamp. */
        if (!json_object_is_type(val, json_type_object)) {
            long long added = json_object_get_int64(val);
            if (added > 0) entry_push(key, added);
            continue;
        }
        long long added = json_int(val, "added");
        if (added <= 0 || !entry_push(key, added)) continue;
        HistoryEntry *e = &entries[entry_count - 1];
        memset(&e->dl, 0, sizeof e->dl);
        e->dl.added = added;
        json_str(val, "name", e->dl.name, sizeof e->dl.name);
        json_str(val, "dir", e->dl.dir, sizeof e->dl.dir);
        json_str(val, "status", e->dl.status, sizeof e->dl.status);
        json_str(val, "info_hash", e->dl.info_hash, sizeof e->dl.info_hash);
        json_str(val, "url", e->dl.url, sizeof e->dl.url);
        json_str(val, "error", e->dl.error, sizeof e->dl.error);
        e->dl.total = (unsigned long long)json_int(val, "total");
        e->dl.completed = (unsigned long long)json_int(val, "completed");
        e->dl.file_count = (int)json_int(val, "file_count");
        e->dl.is_torrent = json_int(val, "torrent") != 0;
        e->dl.external = json_int(val, "external") != 0;
        e->snapshot = true;
    }
    json_object_put(v);
}

long long history_added(const char *key, long long now) {
    if (!loaded) history_load();
    HistoryEntry *e = entry_find(key);
    if (e) return e->added;
    if (entry_count >= HISTORY_MAX) entry_evict();
    if (!entry_push(key, now)) return now;
    dirty = true;
    return now;
}

void history_store(const char *key, const Download *d) {
    if (!loaded) history_load();
    if (!finished_status(d->status)) return;
    HistoryEntry *e = entry_find(key);
    if (!e) return;            /* history_added runs first and creates it */
    Download snap = *d;
    snap.gid[0] = 0;
    snap.down_speed = snap.up_speed = 0;
    snap.connections = snap.seeders = 0;
    snap.restored = false;
    if (e->snapshot && !memcmp(&e->dl, &snap, sizeof snap)) return;
    e->dl = snap;
    e->snapshot = true;
    dirty = true;
}

int history_finished(const Download *live, int live_n, Download *out, int cap) {
    if (!loaded) history_load();
    char (*keys)[HISTORY_KEY_MAX] = NULL;
    if (live_n > 0) {
        keys = malloc((size_t)live_n * sizeof *keys);
        if (keys)
            for (int i = 0; i < live_n; i++) history_key(&live[i], keys[i], sizeof keys[i]);
    }
    int found = 0;
    for (int i = 0; i < entry_count; i++) {
        HistoryEntry *e = &entries[i];
        if (!e->snapshot || !finished_status(e->dl.status)) continue;
        bool present = false;
        for (int k = 0; keys && k < live_n; k++)
            if (!strcmp(keys[k], e->key)) {
                present = true;
                break;
            }
        if (present) continue;
        if (out && found < cap) {
            out[found] = e->dl;
            out[found].restored = true;
            snprintf(out[found].gid, sizeof out[found].gid, "h%08x", key_hash(e->key));
        }
        found++;
    }
    free(keys);
    return found;
}

void history_forget(const char *key) {
    if (!loaded) history_load();
    for (int i = 0; i < entry_count; i++) {
        if (strcmp(entries[i].key, key)) continue;
        entries[i] = entries[entry_count - 1];
        entry_count--;
        dirty = true;
        return;
    }
}

void history_flush(void) {
    if (!loaded || !dirty) return;
    mkdir(config_dir(), 0755);
    struct json_object *v = json_object_new_object();
    if (!v) return;
    for (int i = 0; i < entry_count; i++) {
        HistoryEntry *e = &entries[i];
        if (!e->snapshot) {
            json_object_object_add(v, e->key, json_object_new_int64(e->added));
            continue;
        }
        struct json_object *o = json_object_new_object();
        if (!o) continue;
        json_object_object_add(o, "added", json_object_new_int64(e->added));
        json_object_object_add(o, "name", json_object_new_string(e->dl.name));
        json_object_object_add(o, "dir", json_object_new_string(e->dl.dir));
        json_object_object_add(o, "status", json_object_new_string(e->dl.status));
        json_object_object_add(o, "info_hash", json_object_new_string(e->dl.info_hash));
        json_object_object_add(o, "url", json_object_new_string(e->dl.url));
        json_object_object_add(o, "error", json_object_new_string(e->dl.error));
        json_object_object_add(o, "total", json_object_new_int64((int64_t)e->dl.total));
        json_object_object_add(o, "completed",
                               json_object_new_int64((int64_t)e->dl.completed));
        json_object_object_add(o, "file_count", json_object_new_int(e->dl.file_count));
        json_object_object_add(o, "torrent", json_object_new_int(e->dl.is_torrent ? 1 : 0));
        json_object_object_add(o, "external", json_object_new_int(e->dl.external ? 1 : 0));
        json_object_object_add(v, e->key, o);
    }
    const char *text = json_object_to_json_string_ext(v, JSON_C_TO_STRING_PRETTY);
    bool ok = file_write_atomic(history_path(), text);
    json_object_put(v);
    if (ok) dirty = false;
}
