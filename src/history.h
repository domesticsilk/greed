#ifndef GREED_HISTORY_H
#define GREED_HISTORY_H

#include "model.h"

#include <stdbool.h>
#include <stddef.h>

/* Longest download key: "p:" + dir + "/" + name. */
#define HISTORY_KEY_MAX 1600

/* Stable identity for a download: torrent info hash, or save path. */
void history_key(const Download *d, char *out, size_t cap);

/* Replace the in-memory map with the one on disk. Called lazily. */
void history_load(void);

/* First-seen time for key; records now when the key is new. */
long long history_added(const char *key, long long now);

/* Keep a snapshot of a finished download so it survives an aria2 restart. */
void history_store(const char *key, const Download *d);

/* Fill out with finished downloads that aria2 no longer knows about.
 * Call with out NULL to count them; returns the total found. */
int history_finished(const Download *live, int live_n, Download *out, int cap);

/* Drop a key once its download is gone. */
void history_forget(const char *key);

/* Write pending changes to history.json. */
void history_flush(void);

#endif
