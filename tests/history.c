#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../src/history.h"

int main(void) {
    char tmpl[] = "/tmp/greed-history-XXXXXX";
    char *dir = mkdtemp(tmpl);
    assert(dir);
    assert(setenv("XDG_CONFIG_HOME", dir, 1) == 0);

    history_load();
    assert(history_added("t:abc", 1000) == 1000);
    assert(history_added("t:abc", 2000) == 1000);
    assert(history_added("p:/tmp/a", 1500) == 1500);
    history_flush();

    /* Reload from disk: both timestamps survive, first-seen does not change. */
    history_load();
    assert(history_added("t:abc", 3000) == 1000);
    assert(history_added("p:/tmp/a", 3000) == 1500);
    /* Timestamp-only entries have no row to show after a restart. */
    Download rows[4];
    assert(history_finished(NULL, 0, rows, 4) == 0);

    char key[HISTORY_KEY_MAX];
    Download torrent = {0};
    snprintf(torrent.info_hash, sizeof torrent.info_hash, "abc");
    history_key(&torrent, key, sizeof key);
    assert(!strcmp(key, "t:abc"));
    history_key(&(Download){.dir = "/tmp", .name = "a.iso"}, key, sizeof key);
    assert(!strcmp(key, "p:/tmp/a.iso"));

    history_forget("t:abc");
    history_flush();
    history_load();
    assert(history_added("t:abc", 4000) == 4000);

    /* A finished snapshot survives the reload and is exposed as a history row. */
    Download done = {0};
    snprintf(done.name, sizeof done.name, "a.iso");
    snprintf(done.dir, sizeof done.dir, "/tmp");
    snprintf(done.status, sizeof done.status, "complete");
    done.total = done.completed = 42;
    done.added = history_added("p:/tmp/a.iso", 5000);
    history_store("p:/tmp/a.iso", &done);
    Download active = done;
    snprintf(active.status, sizeof active.status, "active");
    history_added("p:/tmp/b.iso", 6000);
    history_store("p:/tmp/b.iso", &active);
    history_flush();

    history_load();
    assert(history_finished(NULL, 0, rows, 4) == 1);
    assert(rows[0].restored);
    assert(!strcmp(rows[0].name, "a.iso") && rows[0].added == 5000);
    Download live = done;
    assert(history_finished(&live, 1, rows, 4) == 0);

    /* Removing a row drops its snapshot too. */
    history_forget("p:/tmp/a.iso");
    history_flush();
    history_load();
    assert(history_finished(NULL, 0, rows, 4) == 0);

    char path[512];
    snprintf(path, sizeof path, "%s/greed/history.json", dir);
    struct stat sb;
    assert(stat(path, &sb) == 0);
    assert((sb.st_mode & 0777) == 0600);
    snprintf(path, sizeof path, "%s/greed/history.json.tmp", dir);
    assert(access(path, F_OK) != 0);
    snprintf(path, sizeof path, "%s/greed/history.json", dir);
    unlink(path);
    snprintf(path, sizeof path, "%s/greed", dir);
    rmdir(path);
    rmdir(dir);
    puts("history ok");
    return 0;
}
