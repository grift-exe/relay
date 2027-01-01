#include "library.h"
#include "fs.h"
#include "log.h"
#include "pkg.h"
#include "platform.h"
#include "util.h"

#include <dirent.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define SELF "PPSA98135"
#define DEEP 24

static char g_user[128] = "/user";
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static struct { int state; char id[12], path[FS_PATH_MAX], error[256]; lib_kind_t kind; } g_now;  /* 0 none, 1 removing, 2 done, 3 failed */
static pthread_t g_thread;
static int g_joinable;

void library_set_user(const char *dir) { snprintf(g_user, sizeof(g_user), "%s", dir); }

static int id_ok(const char *id)
{
    return id && strlen(id) == 9 && strspn(id, "ABCDEFGHIJKLMNOPQRSTUVWXYZ") == 4 && strspn(id + 4, "0123456789") == 5;
}

/* A small text file, whole, without the line end. */
static int read_small(const char *path, char *out, size_t n)
{
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    size_t got = fread(out, 1, n - 1, f);
    fclose(f);
    out[got] = 0;
    while (got && (out[got - 1] == '\n' || out[got - 1] == '\r')) out[--got] = 0;
    return got > 0;
}

const char *library_kind_name(lib_kind_t kind)
{
    static const char *const names[] = { "", "folder", "image", "package", "store" };
    return names[kind];
}

static const char *const g_drives[] = { "", "/mnt/ext0", "/mnt/ext1" };
#define DRIVES (int)(sizeof(g_drives) / sizeof(g_drives[0]))

/* The PS5's own copy of a title: its package on one of the drives. */
static int package_of(const char *title_id, char *at, size_t n, struct stat *st)
{
    for (int i = 0; i < DRIVES; i++) {
        snprintf(at, n, "%s%s/app/%s/app.pkg", g_drives[i], g_user, title_id);
        if (stat(at, st) == 0 && S_ISREG(st->st_mode)) return 1;
    }
    return 0;
}

lib_kind_t library_look(const char *title_id, char *path, size_t n, long long *size)
{
    char at[FS_PATH_MAX], text[4096];
    struct stat st;
    if (n) path[0] = 0;
    *size = -1;
    if (!id_ok(title_id)) return LIB_NONE;
    /* First: an uninstall by ID would take the PS5's own copy along with a mounted one. */
    if (package_of(title_id, at, sizeof(at), &st)) {
        *size = (long long)st.st_size;
        snprintf(path, n, "%s", at);
        /* The PS5 writes down how it was installed: "fake" is its own word for a sideloaded package. */
        strcpy(at + strlen(at) - 3, "json");
        if (!read_small(at, text, sizeof(text))) return LIB_NONE;
        return json_bool(text, "fake", 0) ? LIB_PACKAGE : LIB_STORE;
    }
    snprintf(at, sizeof(at), "%s/app/%s/mount_img.lnk", g_user, title_id);
    if (read_small(at, text, sizeof(text))) {
        snprintf(path, n, "%s", text);
        if (stat(text, &st) != 0 || !S_ISREG(st.st_mode)) return LIB_NONE;
        *size = (long long)st.st_size;
        return LIB_IMAGE;
    }
    snprintf(at, sizeof(at), "%s/app/%s/mount.lnk", g_user, title_id);
    if (read_small(at, text, sizeof(text))) {
        snprintf(path, n, "%s", text);
        return stat(text, &st) == 0 && S_ISDIR(st.st_mode) ? LIB_FOLDER : LIB_NONE;
    }
    return LIB_NONE;
}

static long long tree_size(const char *dir, int deep)
{
    long long sum = 0;
    struct dirent *e;
    struct stat st;
    DIR *d = deep > 0 ? opendir(dir) : NULL;
    char *path = d ? malloc(FS_PATH_MAX) : NULL;
    while (path && (e = readdir(d)) != NULL) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        int k = snprintf(path, FS_PATH_MAX, "%s/%s", dir, e->d_name);
        if (k <= 0 || k >= FS_PATH_MAX || lstat(path, &st) != 0) continue;
        sum += S_ISDIR(st.st_mode) ? tree_size(path, deep - 1) : S_ISREG(st.st_mode) ? (long long)st.st_size : 0;
    }
    free(path);
    if (d) closedir(d);
    return sum;
}

long long library_size(const char *title_id)
{
    char path[FS_PATH_MAX];
    long long size;
    lib_kind_t kind = library_look(title_id, path, sizeof(path), &size);
    return kind == LIB_FOLDER ? tree_size(path, DEEP) : size;
}

/* The pictures and details ShadowMountPlus and the PS5 keep for a title: small files in two known folders. */
static void clear_left(const char *title_id)
{
    static const char *const left[] = { "app", "appmeta" };
    char dir[FS_PATH_MAX], path[FS_PATH_MAX + 300];
    struct dirent *e;
    struct stat st;
    for (size_t i = 0; i < sizeof(left) / sizeof(left[0]); i++) {
        if (package_of(title_id, dir, sizeof(dir), &st)) return;  /* still installed */
        for (int sub = 1; sub >= 0; sub--) {
            snprintf(dir, sizeof(dir), "%s/%s/%s%s", g_user, left[i], title_id, sub ? "/sce_sys" : "");
            DIR *d = opendir(dir);
            while (d && (e = readdir(d)) != NULL) {
                snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
                if (lstat(path, &st) == 0 && !S_ISDIR(st.st_mode)) unlink(path);
            }
            if (d) closedir(d);
            rmdir(dir);
        }
    }
}

static void ended(int ok, const char *error)
{
    pthread_mutex_lock(&g_lock);
    g_now.state = ok ? 2 : 3;
    snprintf(g_now.error, sizeof(g_now.error), "%s", error);
    pthread_mutex_unlock(&g_lock);
    log_line("library: %s %s%s%s", g_now.id, ok ? "deleted" : "not deleted", error[0] ? ": " : "", error);
}

/* Deletes with the file jobs, which know what is in use. */
static int delete_path(const char *path, char *err, size_t errn)
{
    const char *list[] = { path };
    char code[24] = "";
    struct stat st;
    for (int i = 0; i < 600 && fs_job_running(); i++) sleep_ms(100);
    if (!fs_delete(list, 1, err, errn)) return 0;
    while (fs_job_running()) sleep_ms(200);
    fs_job_failure(code, sizeof(code), err, errn);
    if (lstat(path, &st) != 0) return 1;
    if (!err[0]) snprintf(err, errn, "Some of its files could not be deleted");
    return 0;
}

static void *remover(void *arg)
{
    char *path = calloc(1, FS_PATH_MAX + 32), err[256] = "";
    struct stat st;
    (void)arg;
    if (!path) {
        ended(0, "Out of memory");
        return NULL;
    }
    snprintf(path, FS_PATH_MAX, "%s", g_now.path);
    /* The uninstall goes first: when the PS5 refuses, nothing is lost. */
    if (!pkg_uninstall(g_now.id)) {
        snprintf(err, sizeof(err), "The PS5 did not uninstall it. Delete it from its home screen instead");
    } else if (g_now.kind == LIB_PACKAGE) {
        for (int i = 0; i < 60 && stat(path, &st) == 0; i++) sleep_ms(500);
        if (stat(path, &st) == 0) snprintf(err, sizeof(err), "The PS5 uninstalled it but its files are still there");
    } else {
        /* ShadowMountPlus adds a game it still finds, so this one stops looking like a game before the long part. */
        if (g_now.kind == LIB_IMAGE) {
            strcat(path, ".removing");
            if (rename(g_now.path, path) != 0) snprintf(path, FS_PATH_MAX, "%s", g_now.path);
        } else {
            strcat(path, "/sce_sys/param.json");
            unlink(path);
            snprintf(path, FS_PATH_MAX, "%s", g_now.path);
        }
        delete_path(path, err, sizeof(err));
        fs_tell_changed(g_now.path, NULL);
    }
    if (!err[0]) clear_left(g_now.id);
    ended(!err[0], err);
    free(path);
    return NULL;
}

int library_remove(const char *title_id, char *err, size_t errn)
{
    char path[FS_PATH_MAX], real[FS_PATH_MAX];
    long long size;
    pkg_info_t info;
    lib_kind_t kind = library_look(title_id, path, sizeof(path), &size);
    memset(&info, 0, sizeof(info));
    if (kind == LIB_STORE) {
        snprintf(err, errn, "This one is from the PlayStation Store. Delete it from the PS5's home screen");
        return 0;
    }
    if (kind == LIB_NONE) {
        snprintf(err, errn, "Relay does not know where this game's files are");
        return 0;
    }
    if (!strcmp(title_id, SELF)) {
        snprintf(err, errn, "Relay cannot delete itself");
        return 0;
    }
    if (kind != LIB_PACKAGE) {
        /* On a drive Relay works on, inside a folder there, and really this game */
        if (!fs_resolve(path, real, sizeof(real)) || fs_is_root(real)) {
            snprintf(err, errn, "This game's files are outside the folders Relay works in");
            return 0;
        }
        if (kind == LIB_FOLDER && (!pkg_read_dir(real, &info) || strcmp(info.title_id, title_id))) {
            snprintf(err, errn, "The folder this game plays from holds something else");
            return 0;
        }
        if (fs_path_busy(real)) {
            snprintf(err, errn, "Relay is still working on this game's files");
            return 0;
        }
        snprintf(path, sizeof(path), "%s", real);
    }
    int runs = platform_title_running(title_id);
    if (runs) {
        snprintf(err, errn, runs > 0 ? "Close this game first" : "Relay could not check whether this game is open. Try again");
        return 0;
    }
    pthread_mutex_lock(&g_lock);
    if (g_now.state == 1) {
        pthread_mutex_unlock(&g_lock);
        snprintf(err, errn, "Another game is being deleted");
        return 0;
    }
    int join = g_joinable;
    g_joinable = 0;
    pthread_mutex_unlock(&g_lock);
    if (join) pthread_join(g_thread, NULL);
    pthread_mutex_lock(&g_lock);
    memset(&g_now, 0, sizeof(g_now));
    g_now.state = 1;
    g_now.kind = kind;
    snprintf(g_now.id, sizeof(g_now.id), "%s", title_id);
    snprintf(g_now.path, sizeof(g_now.path), "%s", path);
    pthread_mutex_unlock(&g_lock);
    log_line("library: deleting %s, %s", title_id, library_kind_name(kind));
    if (!thread_start(&g_thread, remover, NULL, "library")) {
        ended(0, "It could not be started");
        snprintf(err, errn, "It could not be started");
        return 0;
    }
    g_joinable = 1;
    return 1;
}

int library_busy(void)
{
    pthread_mutex_lock(&g_lock);
    int on = g_now.state == 1;
    pthread_mutex_unlock(&g_lock);
    return on;
}

void library_stop(void)
{
    if (g_joinable) pthread_join(g_thread, NULL);
    g_joinable = 0;
}

void library_clear(void)
{
    pthread_mutex_lock(&g_lock);
    if (g_now.state != 1) g_now.state = 0;
    pthread_mutex_unlock(&g_lock);
}

void library_json(jb_t *b)
{
    static const char *const names[] = { "", "removing", "done", "failed" };
    pthread_mutex_lock(&g_lock);
    if (!g_now.state) {
        jb_printf(b, "\"library\":null");
    } else {
        jb_printf(b, "\"library\":{\"title_id\":\"%s\",\"state\":\"%s\",\"error\":", g_now.id, names[g_now.state]);
        jb_str(b, g_now.error);
        jb_printf(b, "}");
    }
    pthread_mutex_unlock(&g_lock);
}
