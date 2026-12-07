// SPDX-License-Identifier: BSD-2-Clause-Patent
// asteroids (iOS 27): drop iconservicesagent's rendered icon store once per generation (the job's argument), then stop the agent so it
// starts again with an empty store. iOS has no shell, so this replaces the macOS desktop's clear_stale_icon_caches (UniXNU
// scripts/build-boot-runtime.py). The store keeps failed renders: until NativeMetal claimed MTLGPUFamilyApple2 to CoreImage (ba9eb3f,
// 2026-12-07) CoreImage had no GPU context and CoreUI could not draw some SF Symbol graphic icons ("_CUIGraphicVariantVectorGlyph: failed to produce foreground
// layer"), and the empty or placeholder results stayed in the store, so Settings showed Wi-Fi, Bluetooth, Battery, Camera, Control
// Center, Home Screen and StandBy without icons on every later boot. The store is only rebuilt when the OS build or language changes.
//
//     unixnu-icon-cache-reset GENERATION
#include <errno.h>
#include <fcntl.h>
#include <fts.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <syslog.h>
#include <unistd.h>

static const char kStore[] =
    "/private/var/containers/Shared/SystemGroup/systemgroup.com.apple.lsd.iconscache/Library/Caches/com.apple.IconsCache";
static const char kStateDir[] = "/private/var/db/unixnu";
static const char kMarker[] = "/private/var/db/unixnu/icon-cache-generation";

// Removes everything below the store directory; the directory itself stays (the agent creates its store inside it).
static int clear_store(unsigned *removed) {
    char *paths[] = {(char *)kStore, NULL};
    FTS *fts = fts_open(paths, FTS_PHYSICAL | FTS_NOCHDIR | FTS_XDEV, NULL);
    if (!fts) return errno == ENOENT ? 0 : -1;
    int failures = 0;
    for (FTSENT *e; (e = fts_read(fts));) {
        if (e->fts_level == 0) continue;
        switch (e->fts_info) {
        case FTS_DP:
            if (rmdir(e->fts_accpath) == 0) ++*removed; else ++failures;
            break;
        case FTS_D:
            break;
        case FTS_DNR: case FTS_ERR: case FTS_NS:
            ++failures;
            break;
        default:
            if (unlink(e->fts_accpath) == 0) ++*removed; else ++failures;
        }
    }
    fts_close(fts);
    return failures ? -1 : 0;
}

static unsigned stop_agent(void) {
    int mib[3] = {CTL_KERN, KERN_PROC, KERN_PROC_ALL};
    size_t size = 0;
    if (sysctl(mib, 3, NULL, &size, NULL, 0) != 0) return 0;
    size += size / 4;
    struct kinfo_proc *procs = malloc(size);
    if (!procs || sysctl(mib, 3, procs, &size, NULL, 0) != 0) {free(procs); return 0;}
    unsigned stopped = 0;
    for (size_t i = 0; i < size / sizeof *procs; ++i)
        if (!strcmp(procs[i].kp_proc.p_comm, "iconservicesagent") && kill(procs[i].kp_proc.p_pid, SIGTERM) == 0) ++stopped;
    free(procs);
    return stopped;
}

int main(int argc, char **argv) {
    if (argc != 2 || !argv[1][0] || strlen(argv[1]) > 64) return 64;
    const char *generation = argv[1];
    char current[80] = {0};
    int fd = open(kMarker, O_RDONLY);
    if (fd >= 0) {
        ssize_t n = read(fd, current, sizeof current - 1);
        close(fd);
        if (n > 0 && current[n - 1] == '\n') current[n - 1] = 0;
        if (!strcmp(current, generation)) return 0;
    }
    unsigned removed = 0;
    const int cleared = clear_store(&removed);
    const unsigned stopped = stop_agent();
    syslog(LOG_NOTICE, "unixnu icon cache: generation %s (was %s): removed %u entries%s, stopped %u agent(s)", generation,
           current[0] ? current : "none", removed, cleared ? " with failures" : "", stopped);
    if (cleared) return 1;
    mkdir(kStateDir, 0755);
    char temp[sizeof kMarker + 8];
    snprintf(temp, sizeof temp, "%s.new", kMarker);
    fd = open(temp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return 1;
    dprintf(fd, "%s\n", generation);
    close(fd);
    return rename(temp, kMarker) == 0 ? 0 : 1;
}
