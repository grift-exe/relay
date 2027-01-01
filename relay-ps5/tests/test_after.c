/* Finished downloads, with the real unpacker and archives made here. Packages and settings are stand-ins.
 * Usage: test_after <7zz> */
#include "after.h"
#include "fs.h"
#include "log.h"
#include "pkg.h"
#include "platform.h"
#include "util.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static int g_checks, g_failures, g_extract = 1, g_install = 1, g_delete;
static char g_installed[1024], g_dir[128];
static int g_running;
int platform_title_running(const char *id) { return g_running && !strcmp(id, "PPSA00001"); }
int settings_pkg_auto_delete(void) { return 1; }
int settings_pkg_auto_install(void) { return g_install; }
int settings_arc_auto_extract(void) { return g_extract; }
int settings_arc_auto_delete(void) { return g_delete; }
int pkg_install(const char *path, int del, char *err, size_t n) { (void)del; (void)err; (void)n; strcat(g_installed, strrchr(path, '/') + 1); strcat(g_installed, " "); return 1; }
int pkg_read(const char *path, pkg_info_t *i, char *err, size_t n)
{
    (void)err; (void)n;
    memset(i, 0, sizeof(*i));
    strcpy(i->kind, strstr(path, "dlc") ? "dlc" : strstr(path, "patch") ? "update" : "game");
    return 1;
}
int pkg_read_dir(const char *dir, pkg_info_t *i)
{
    char p[1200];
    snprintf(p, sizeof(p), "%s/sce_sys/param.json", dir);
    memset(i, 0, sizeof(*i));
    strcpy(i->title_id, "PPSA00001"); strcpy(i->name, "Night Ferry");
    return access(p, F_OK) == 0;
}
void pkg_record_installed_link(const char *a, const char *b, long long c, const char *d, const char *e, const char *f, const char g[][49], int h) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; }

static void check(int ok, const char *what)
{
    g_checks++;
    if (ok) return;
    jb_t b; jb_init(&b); after_json(&b);
    g_failures++;
    printf("FAIL: %s   %s\n", what, b.buf);
    jb_free(&b);
}
static int sh(const char *f, ...)
{
    char c[4000]; int n = snprintf(c, sizeof(c), "cd '%s' && ", g_dir);
    va_list a; va_start(a, f); vsnprintf(c + n, sizeof(c) - (size_t)n, f, a); va_end(a);
    return system(c) == 0;
}
static const char *at(const char *name) { static char p[300]; snprintf(p, sizeof(p), "%s/%s", g_dir, name); return p; }
static int is(const char *text) { jb_t b; jb_init(&b); after_json(&b); int ok = strstr(b.buf, text) != NULL; jb_free(&b); return ok; }
static void settle(void) { sleep_ms(500); for (int i = 0; i < 200 && after_active(); i++) sleep_ms(50); sleep_ms(400); }
static int expect(const char *name, const char *folder)
{
    char sum[80] = "", to[300], c[400];
    snprintf(c, sizeof(c), "sha256sum '%s' | cut -c1-64", at(name));
    FILE *p = popen(c, "r");
    if (!p || !fgets(sum, sizeof(sum), p)) return 0;
    pclose(p);
    sum[strcspn(sum, "\n")] = 0;
    snprintf(to, sizeof(to), "%s/%s", g_dir, folder);
    return after_expect(at(name), to, "PPSA00001", sum);
}
static void finished(const char *name) { after_clear(); after_finished(at(name)); settle(); }

int main(int argc, char **argv)
{
    char err[200] = "", tmp[] = "/tmp/relay_after_XXXXXX";
    const char *z = argc > 1 ? argv[1] : "7zz";
    const char *root = "/tmp";
    if (argc > 2 && !strcmp(argv[1], "--twice")) {
        snprintf(g_dir, sizeof(g_dir), "%s", argv[2]); fs_set_roots(&root, 1);
        sh("printf '{\"todo\":[{\"asked\":0,\"turns\":2,\"path\":\"%s/bad.zip\",\"password\":\"\"}],\"words\":[]}' > unpack.json", g_dir);
        after_init(g_dir); settle(); int ok = is("\"failed\"") && is("cut off twice") && sh("test ! -e bad && test ! -e unpack.json"); after_stop(); return !ok;
    }
    if (argc > 2 && !strcmp(argv[1], "--app")) {
        char where[300] = "", to[300];
        snprintf(g_dir, sizeof(g_dir), "%s", argv[2]); fs_set_roots(&root, 1); snprintf(to, sizeof(to), "%s/PPSA00001", g_dir);
        after_init(g_dir); int ok = after_expected(to, where, sizeof(where)) && strstr(where, "/e.zip"); g_extract = 0;
        finished("e.zip"); ok = ok && is("\"done\"") && is("\"app\"") && sh("grep -qx two PPSA00001/eboot.bin && test ! -e apps.json"); after_stop(); return !ok;
    }
    if (!mkdtemp(tmp)) return 2;
    snprintf(g_dir, sizeof(g_dir), "%s", tmp);
    fs_set_roots(&root, 1);
    if (!sh("mkdir -p s/Night/game/sce_sys s/p && echo hi > s/Night/game/sce_sys/param.json && head -c 700000 /dev/urandom > s/Night/game/eboot.bin && touch s/p/b-dlc.pkg s/p/c-patch.pkg s/p/a-base.pkg && echo x > s/N.exfat && echo t > s/readme.txt"
            " && mkdir n && cp -r s/Night n/Night && echo site > n/Note.txt && echo site > n/Night/more.URL && cp -r n o && echo x > o/patch.bin && (cd n && %s a -bd ../n.zip .) > /dev/null && (cd o && %s a -bd ../o.zip .) > /dev/null && (cd s && %s a -bd ../g.zip Night && %s a -bd -v200k ../m.7z Night && %s a -bd -pharbour ../l.zip Night && %s a -bd -pDLPSGAME.COM -mhe ../u.7z Night && %s a -bd '-p(SITE.TEST)' -mhe '../(SITE.TEST)-t.7z' Night && %s a -bd -pPPSA00077 -mhe ../PPSA00077-app.7z Night && %s a -bd -p00077 -mhe ../PPSA00077-num.7z Night && %s a -bd -ptyped -mhe ../k1.7z Night && %s a -bd -ptyped -mhe ../k2.7z Night && %s a -bd -pcarry ../r.zip Night && cp ../r.zip ../bad.zip && %s a -bd ../p.zip p && %s a -bd ../i.zip N.exfat && %s a -bd ../t.zip readme.txt) > /dev/null", z, z, z, z, z, z, z, z, z, z, z, z, z, z, z)) {
        printf("test_after: no 7zz, skipped\n");
        return 0;
    }
    sh("printf '{\"todo\":[{\"asked\":0,\"turns\":1,\"path\":\"%s/r.zip\",\"password\":\"\"},{\"asked\":0,\"turns\":0,\"path\":\"%s/gone.zip\",\"password\":\"\"}],\"words\":[\"carry\"]}' > unpack.json", g_dir, g_dir);
    check(after_init(g_dir), "starts"); settle();
    check(is("\"done\"") && is("r.zip") && sh("test -e PPSA00001/eboot.bin && test ! -e unpack.json"), "carries on what a restart cut off, with the listing's password");
    sh("rm -rf PPSA00001 r");
    g_extract = 0; finished("g.zip"); check(is("null") && sh("test ! -e g"), "off means off");
    g_extract = 1; finished("g.zip");
    check(is("\"done\"") && is("\"game\"") && is("Night Ferry") && sh("cmp s/Night/game/eboot.bin PPSA00001/eboot.bin && test ! -e g && test -e g.zip"), "a game goes beside the others, whole");
    finished("g.zip"); check(is("\"failed\"") && is("\"place\"") && sh("test -e g/Night/game/eboot.bin"), "one that is there already is left alone");
    sh("rm -rf PPSA00001 g"); g_delete = 1; sh("mkdir g.extracting && touch g.extracting/old"); finished("g.zip");
    check(is("\"done\"") && sh("test ! -e g.zip && test -e PPSA00001 && test ! -e g.extracting"), "what a cut off unpacking left does not block it, and the archive goes");
    sh("rm -rf PPSA00001 && mv m.7z.004 late"); finished("m.7z.001"); check(is("null"), "waits for its last part");
    sh("mv late m.7z.004"); after_clear(); after_finished(at("m.7z.003")); after_finished(at("m.7z.004")); settle();
    check(is("\"done\"") && sh("test -e PPSA00001/eboot.bin && test ! -e m.7z.001 && test ! -e m && ls -d PPSA*/ | wc -l | grep -qx 1"), "the last part starts it, once");
    sh("rm -rf PPSA00001"); finished("u.7z"); check(is("\"done\"") && sh("test -e PPSA00001/eboot.bin"), "the usual password is tried");
    sh("rm -rf PPSA00001"); finished("(SITE.TEST)-t.7z"); check(is("\"done\"") && sh("test -e PPSA00001/eboot.bin"), "the tag before the name is tried as the password");
    sh("rm -rf PPSA00001"); finished("PPSA00077-app.7z"); check(is("\"done\""), "the game's ID is tried");
    sh("rm -rf PPSA00001"); finished("PPSA00077-num.7z"); check(is("\"done\""), "and its digits alone");
    finished("k2.7z"); check(is("\"password\""), "a password nobody gave is asked for");
    sh("rm -rf PPSA00001"); check(after_unpack(at("k1.7z"), "typed", err, sizeof(err)), "takes the typed one"); settle(); check(is("\"done\""), "a typed one opens it");
    sh("rm -rf PPSA00001"); finished("k2.7z"); check(is("\"done\"") && !is("typed"), "and opens the next archive by itself");
    check(sh("grep -q '\"typed\"' passwords.json && ! grep -q DLPSGAME passwords.json && stat -c %%a passwords.json | grep -qx 600"), "it is kept, for this user only");
    sh("rm -rf PPSA00001"); finished("l.zip"); check(is("\"password\"") && sh("test -e l.zip && test ! -e PPSA00001"), "an unknown one is asked for");
    check(after_unpack(at("l.zip"), "wrong", err, sizeof(err)), "takes a try"); settle(); check(is("did not work") && sh("test -e l.zip"), "a wrong one says so");
    after_password("other"); after_password("harbour"); finished("l.zip"); check(is("\"done\"") && !is("harbour") && sh("test -e PPSA00001/eboot.bin"), "a listing's password opens it");
    sh("rm -rf PPSA00001 n o"); finished("n.zip"); check(is("\"done\"") && sh("test -e PPSA00001/Note.txt && test -e PPSA00001/more.URL && test ! -e n"), "a site's notes go along, and no folder stays");
    sh("rm -rf PPSA00001"); finished("o.zip"); check(is("\"done\"") && sh("test -e PPSA00001/Note.txt && test -e o/patch.bin"), "anything else beside the game stays where it was");
    finished("p.zip"); check(is("\"packages\"") && !strcmp(g_installed, "a-base.pkg c-patch.pkg b-dlc.pkg "), "packages install in order");
    finished("i.zip"); check(is("\"image\"") && sh("test -e N.exfat && test ! -e i"), "an image goes beside the others");
    finished("t.zip"); check(is("\"files\"") && sh("test -e t/readme.txt"), "other files stay in their folder");
    /* Homebrew: a.zip has the app's folder in it, b.zip a newer one without the folder around it */
    sh("rm -rf PPSA00001; mkdir -p h/Tide/sce_sys h/Tide/data j/sce_sys j/data/more && echo one | tee h/Tide/sce_sys/param.json h/Tide/eboot.bin h/Tide/data/a h/Tide/gone > /dev/null && echo two | tee j/sce_sys/param.json j/eboot.bin j/data/a j/data/more/b > /dev/null");
    check(sh("(cd h && %s a -bd '../Tide PPSA00001.zip' Tide) > /dev/null && (cd j && %s a -bd ../b.zip .) > /dev/null && cp b.zip c.zip && cp b.zip d.zip && cp b.zip e.zip && (cd s && %s a -bd ../f.zip readme.txt) > /dev/null", z, z, z), "makes the apps");
    g_extract = g_delete = 0; check(expect("Tide PPSA00001.zip", "PPSA00001"), "waits for an app"); finished("Tide PPSA00001.zip");
    check(is("\"done\"") && is("\"app\"") && is("Night Ferry") && sh("grep -qx one PPSA00001/eboot.bin && test ! -e 'Tide PPSA00001' && test ! -e 'Tide PPSA00001.zip' && test ! -e apps.json"), "an app is put in place whatever the settings say, and leaves nothing");
    sh("echo mine > PPSA00001/data/saved"); g_running = 1; expect("b.zip", "PPSA00001"); finished("b.zip");
    check(is("\"open\"") && sh("grep -qx one PPSA00001/eboot.bin && test -e b.zip"), "an open one is not touched");
    g_running = 0; check(after_unpack(at("b.zip"), "", err, sizeof(err)), "takes another try"); settle();
    check(is("\"done\"") && sh("grep -qx two PPSA00001/eboot.bin && grep -qx two PPSA00001/sce_sys/param.json && grep -qx two PPSA00001/data/more/b && grep -qx mine PPSA00001/data/saved && test ! -e b && test ! -e b.zip"), "a newer one goes over it, and the app's own files stay");
    expect("c.zip", "PPSA00001"); sh("echo x >> c.zip"); finished("c.zip"); check(is("\"sum\"") && sh("test ! -e c.zip && test ! -e c && test ! -e apps.json"), "a file that is not the listed one is deleted, unopened");
    sh("mkdir other && echo x > other/keep"); expect("d.zip", "other"); finished("d.zip"); check(is("\"place\"") && sh("test -e other/keep && test ! -e other/eboot.bin && test ! -e d"), "nothing else is ever replaced");
    sh("rm -rf PPSA00001"); expect("f.zip", "PPSA00001"); finished("f.zip"); check(is("\"place\"") && sh("test ! -e PPSA00001 && test ! -e f"), "an archive without the app is refused");
    expect("e.zip", "PPSA00001"); g_extract = g_delete = 1;
    g_installed[0] = 0; sh("touch x.pkg y.txt"); finished("x.pkg"); after_finished(at("y.txt")); settle(); check(!strcmp(g_installed, "x.pkg "), "a package is installed, a text is not");
    g_install = 0; finished("x.pkg"); check(!strcmp(g_installed, "x.pkg "), "unless that is off");
    check(!after_unpack("/etc/passwd", "", err, sizeof(err)) && !after_unpack(at("none.rar"), "", err, sizeof(err)) && !after_unpack(at("y.txt"), "", err, sizeof(err)), "only archives in the allowed folders");
    after_stop();
    sh("rm -rf PPSA00001"); pid_t again = fork();
    if (again == 0) {
        execl("/proc/self/exe", "test_after", "--app", g_dir, (char *)NULL);
        _exit(9);
    }
    int how = 0; waitpid(again, &how, 0); check(WIFEXITED(how) && WEXITSTATUS(how) == 0, "after a restart it still waits for an app, checks it and puts it in place");
    check(after_unpack(at("bad.zip"), "", err, sizeof(err)) && sh("grep -q bad.zip unpack.json && stat -c %%a unpack.json | grep -qx 600"), "what waits is kept on the drive");
    pid_t pid = fork();
    if (pid == 0) {
        execl("/proc/self/exe", "test_after", "--twice", g_dir, (char *)NULL);
        _exit(9);
    }
    int st = 0; waitpid(pid, &st, 0); check(WIFEXITED(st) && WEXITSTATUS(st) == 0, "cut off twice, it is left alone and says so");
    g_dir[0] = '/'; char c[200]; snprintf(c, sizeof(c), "rm -rf '%s'", tmp); if (system(c)) {}
    printf("test_after: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures != 0;
}
