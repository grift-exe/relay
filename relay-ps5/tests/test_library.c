/* The Library's delete, on a pretend /user: what it takes, and above all what it leaves. */
#include "fs.h"
#include "library.h"
#include "pkg.h"
#include "platform.h"
#include "util.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int g_checks, g_failures, g_runs, g_refuse;
static char g_dir[200], g_uninstalled[64];

int platform_title_running(const char *id) { (void)id; return g_runs; }
int pkg_uninstall(const char *id)
{
    char p[300];
    if (g_refuse) return 0;
    snprintf(g_uninstalled, sizeof(g_uninstalled), "%s", id);
    snprintf(p, sizeof(p), "%s/user/app/%s/app.pkg", g_dir, id);
    unlink(p);
    return 1;
}
int pkg_read_dir(const char *dir, pkg_info_t *info)
{
    char p[FS_PATH_MAX + 32];
    memset(info, 0, sizeof(*info));
    snprintf(p, sizeof(p), "%s/sce_sys/param.json", dir);
    FILE *f = fopen(p, "r");
    int ok = f && fscanf(f, "%9s", info->title_id) == 1;
    if (f) fclose(f);
    return ok;
}

static void check(int ok, const char *what) { g_checks++; if (!ok) { g_failures++; printf("FAIL: %s\n", what); } }
static int sh(const char *fmt, ...)
{
    char c[2000], l[2300];
    va_list a;
    va_start(a, fmt); vsnprintf(c, sizeof(c), fmt, a); va_end(a);
    snprintf(l, sizeof(l), "cd '%s' && %s", g_dir, c);
    return system(l) == 0;
}
static int is(const char *text)
{
    jb_t b;
    jb_init(&b); library_json(&b);
    int ok = b.buf && strstr(b.buf, text);
    if (!ok) printf("  %s\n", b.buf ? b.buf : "");
    jb_free(&b);
    return ok;
}
static char g_err[200];
static int removes(const char *id)
{
    g_uninstalled[0] = g_err[0] = 0;
    if (!library_remove(id, g_err, sizeof(g_err))) return 0;
    for (int i = 0; i < 400 && library_busy(); i++) sleep_ms(20);
    return !library_busy();
}
static lib_kind_t look(const char *id) { char p[FS_PATH_MAX]; long long s; return library_look(id, p, sizeof(p), &s); }

int main(void)
{
    char tmp[] = "/tmp/relay_library_XXXXXX", user[260], root[260];
    if (!mkdtemp(tmp)) return 2;
    snprintf(g_dir, sizeof(g_dir), "%s", tmp);
    snprintf(user, sizeof(user), "%s/user", tmp); snprintf(root, sizeof(root), "%s/data", tmp);
    const char *roots[] = { root };
    fs_set_roots(roots, 1);
    library_set_user(user);
    sh("mkdir -p data/homebrew other user/app user/appmeta");
    for (int i = 1; i <= 7; i++) sh("mkdir -p user/app/PPSA0000%d/sce_sys user/appmeta/PPSA0000%d && touch user/app/PPSA0000%d/icon0.png user/appmeta/PPSA0000%d/pic", i, i, i, i);
    sh("for n in 1 5; do mkdir -p data/homebrew/PPSA0000$n/sce_sys; echo PPSA0000$n > data/homebrew/PPSA0000$n/sce_sys/param.json; head -c 5000 /dev/zero > data/homebrew/PPSA0000$n/eboot.bin; printf '%%s' $PWD/data/homebrew/PPSA0000$n > user/app/PPSA0000$n/mount.lnk; done");
    sh("head -c 7000 /dev/zero > data/homebrew/two.exfat; printf '%%s' $PWD/data/homebrew/two.exfat > user/app/PPSA00002/mount_img.lnk; printf /mnt/x > user/app/PPSA00002/mount.lnk");
    sh("echo x > user/app/PPSA00003/app.pkg; echo '{\"fake\":true}' > user/app/PPSA00003/app.json; echo x > user/app/PPSA00004/app.pkg; echo '{\"pieces\":[]}' > user/app/PPSA00004/app.json");
    sh("echo x > user/app/PPSA00005/app.pkg; echo '{\"pieces\":[]}' > user/app/PPSA00005/app.json; mkdir -p user/app/PPSA00008; echo x > user/app/PPSA00008/app.pkg");
    sh("mkdir -p other/sce_sys && echo PPSA00006 > other/sce_sys/param.json && printf '%%s' $PWD/other > user/app/PPSA00006/mount.lnk; printf '%%s' $PWD/data/homebrew/PPSA00001 > user/app/PPSA00007/mount.lnk");

    check(look("PPSA00001") == LIB_FOLDER && look("PPSA00002") == LIB_IMAGE && look("PPSA00003") == LIB_PACKAGE && look("PPSA00004") == LIB_STORE, "tells the kinds apart");
    check(library_size("PPSA00001") == 5010 && library_size("PPSA00002") == 7000, "sizes");
    check(look("../../etc") == LIB_NONE && look("") == LIB_NONE && look("PPSA0000/") == LIB_NONE, "only title IDs");
    check(!removes("PPSA00004") && strstr(g_err, "Store") && sh("test -e user/app/PPSA00004/app.pkg"), "a store game is left alone");
    check(!removes("PPSA00005") && sh("test -e data/homebrew/PPSA00005/eboot.bin && test -e user/app/PPSA00005/app.pkg"), "a store game with a mounted copy too");
    check(look("PPSA00008") == LIB_NONE && !removes("PPSA00008") && sh("test -e user/app/PPSA00008/app.pkg"), "a package that does not say how it came is left alone");
    check(!removes("PPSA00006") && sh("test -e other/sce_sys/param.json"), "a folder outside the drives is left alone");
    check(!removes("PPSA00007") && sh("test -e data/homebrew/PPSA00001/eboot.bin"), "a link to another game's folder deletes nothing");
    g_runs = 1; check(!removes("PPSA00001") && strstr(g_err, "Close"), "an open game is left alone");
    g_runs = -1; check(!removes("PPSA00001") && sh("test -e data/homebrew/PPSA00001/eboot.bin"), "and when that is not known"); g_runs = 0;
    g_refuse = 1; check(removes("PPSA00001") && is("\"failed\"") && sh("test -e data/homebrew/PPSA00001/sce_sys/param.json"), "a refused uninstall loses nothing"); g_refuse = 0;
    check(removes("PPSA00001") && is("\"done\"") && !strcmp(g_uninstalled, "PPSA00001") && sh("test ! -e data/homebrew/PPSA00001 && test ! -e user/app/PPSA00001 && test ! -e user/appmeta/PPSA00001"), "a folder game goes, with its pictures");
    check(removes("PPSA00002") && is("\"done\"") && sh("test ! -e data/homebrew/two.exfat && test ! -e data/homebrew/two.exfat.removing && test ! -e user/app/PPSA00002"), "an image game goes");
    check(removes("PPSA00003") && is("\"done\"") && sh("test ! -e user/app/PPSA00003"), "a sideloaded package goes");
    check(sh("test -e data/homebrew/PPSA00005/eboot.bin && test -e user/app/PPSA00004/app.pkg && test -e user/appmeta/PPSA00004/pic"), "the others are still there");
    library_clear(); check(is("null"), "and it is cleared");
    library_stop();
    char c[300]; snprintf(c, sizeof(c), "rm -rf '%s'", tmp); if (system(c)) {}
    printf("test_library: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures != 0;
}
