/* Extracts every archive listed in <folder>/list.txt. Each line:
 * <file> <password or -> <expected: ok, or an error code> <max free-space check ignored>
 * A good one must give the same files as <folder>/plain. */

#include "extract.h"
#include "fs.h"
#include "json.h"
#include "log.h"
#include "util.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int g_checks, g_failures;

static void check(int ok, const char *what)
{
    g_checks++;
    if (!ok) {
        g_failures++;
        printf("FAIL: %s\n", what);
    }
}

/* Runs one extraction and returns "ok" or its error code; *err gets the message */
static void extract(const char *path, const char *to, const char *pw, int sub, int del, char *code, char *err)
{
    char state[16] = "";
    err[0] = 0;
    strcpy(code, "start");
    if (!extract_start(path, to, pw, sub, del, err, 190)) return;
    for (int i = 0; i < 6000; i++) {
        jb_t b;
        jb_init(&b);
        jb_printf(&b, "{");
        fs_job_json(&b);
        jb_printf(&b, "}");
        const char *j = json_get(b.buf, "job");
        json_str(j, "state", state, sizeof(state));
        json_str(j, "code", code, 24);
        json_str(j, "error", err, 190);
        jb_free(&b);
        if (strcmp(state, "running")) break;
        sleep_ms(10);
    }
    if (!strcmp(state, "done")) strcpy(code, "ok");
}

static int run(const char *cmd)
{
    return system(cmd) == 0;
}

static void test_extract_list_each_archive_gives_expected(const char *dir, const char *tmp)
{
    char list[600], line[600], cmd[2000], path[700], out[700], code[32], err[200], what[900];
    snprintf(list, sizeof(list), "%s/list.txt", dir);
    FILE *f = fopen(list, "r");
    check(f != NULL, "the list of test archives is there");
    while (f && fgets(line, sizeof(line), f)) {
        char file[300], pw[200], want[40], inner[100] = "";
        if (line[0] == '#' || sscanf(line, "%299s %199s %39s %99s", file, pw, want, inner) < 3) continue;
        /* arrange */
        snprintf(path, sizeof(path), "%s/%s", dir, file);
        snprintf(out, sizeof(out), "%s/out", tmp);
        snprintf(cmd, sizeof(cmd), "rm -rf '%s' && mkdir '%s'", out, out);
        run(cmd);
        /* act */
        extract(path, out, strcmp(pw, "-") ? pw : "", 1, 0, code, err);
        /* assert */
        snprintf(what, sizeof(what), "%s password=%s: wanted %s, got %s (%s)", file, pw, want, code, err);
        check(!strcmp(code, want), what);
        if (!strcmp(code, "ok") && strcmp(inner, "-")) {
            snprintf(cmd, sizeof(cmd), "diff -rq '%s/plain' \"$(dirname \"$(find '%s' -name big.bin | head -1)\")\" > /dev/null", dir, out);
            snprintf(what, sizeof(what), "%s: files are the same", file);
            check(run(cmd), what);
        }
        snprintf(cmd, sizeof(cmd), "test -z \"$(find '%s' -name '*.extracting')\"", out);
        snprintf(what, sizeof(what), "%s: nothing half done is left", file);
        check(run(cmd), what);
        if (strcmp(code, "ok")) {
            snprintf(cmd, sizeof(cmd), "test -z \"$(ls -A '%s')\"", out);
            check(run(cmd), "a failed extraction leaves nothing");
        }
    }
    if (f) fclose(f);
}

static void test_extract_without_subfolder_fills_the_folder(const char *dir, const char *tmp)
{
    /* arrange */
    char cmd[2600], path[700], out[700], code[32], err[200], what[300];
    static const char *const files[] = { "r5-vol-p.part01.rar", "z.7z", "k.zip", "t.tar.gz" };
    snprintf(out, sizeof(out), "%s/out", tmp);
    for (int i = 0; i < 4; i++) {
        snprintf(path, sizeof(path), "%s/%s", dir, files[i]);
        snprintf(cmd, sizeof(cmd), "rm -rf '%s' && mkdir '%s' && echo mine > '%s/mine.txt'", out, out, out);
        run(cmd);
        /* act */
        extract(path, out, i == 0 ? "Senha123" : "", 0, 0, code, err);
        /* assert */
        snprintf(cmd, sizeof(cmd), "grep -q mine '%s/mine.txt' && rm '%s/mine.txt' && diff -rq '%s/plain' '%s' > /dev/null", out, out, dir, out);
        snprintf(what, sizeof(what), "%s without a new folder: %s (%s)", files[i], code, err);
        check(!strcmp(code, "ok") && run(cmd), what);
    }
    /* what exists is never replaced: the second time, every name is taken */
    snprintf(cmd, sizeof(cmd), "rm -rf '%s' && mkdir -p '%s/sub' && echo mine > '%s/text.txt'", out, out, out);
    run(cmd);
    for (int i = 0; i < 4; i++) {
        snprintf(path, sizeof(path), "%s/%s", dir, files[i]);
        extract(path, out, i == 0 ? "Senha123" : "", 0, 0, code, err);
        snprintf(cmd, sizeof(cmd), "grep -q mine '%s/text.txt' && test \"$(ls -A '%s' | wc -l)\" = 2 && test -z \"$(ls -A '%s/sub')\"", out, out, out);
        snprintf(what, sizeof(what), "%s over existing files is refused: %s (%s)", files[i], code, err);
        check(!strcmp(code, "exists") && run(cmd), what);
    }
}

static void test_extract_delete_after_only_when_complete(const char *dir, const char *tmp)
{
    /* arrange */
    char cmd[2600], path[700], out[700], code[32], err[200];
    snprintf(out, sizeof(out), "%s/out", tmp);
    snprintf(cmd, sizeof(cmd), "rm -rf '%s' && mkdir '%s' && cp '%s'/r5-vol.part*.rar '%s'/bad-t.tar.gz '%s'", out, out, dir, dir, out);
    run(cmd);
    /* act + assert: all parts go when it worked */
    snprintf(path, sizeof(path), "%s/r5-vol.part01.rar", out);
    extract(path, out, "", 1, 1, code, err);
    snprintf(cmd, sizeof(cmd), "test -z \"$(find '%s' -name '*.rar')\" && diff -rq '%s/plain' '%s/r5-vol' > /dev/null", out, dir, out);
    check(!strcmp(code, "ok") && run(cmd), "the parts are deleted after a complete extraction");
    /* a damaged one stays */
    snprintf(path, sizeof(path), "%s/bad-t.tar.gz", out);
    extract(path, out, "", 1, 1, code, err);
    check(!strcmp(code, "damaged") && access(path, F_OK) == 0, "a damaged archive is not deleted");
}

static void test_extract_cancel_leaves_nothing(const char *dir, const char *tmp)
{
    /* arrange */
    char cmd[2600], path[700], out[700], err[200] = "", state[16] = "";
    static const char *const files[] = { "r5.rar", "t.tar.xz" };
    snprintf(out, sizeof(out), "%s/out", tmp);
    for (int i = 0; i < 2; i++) {
        snprintf(cmd, sizeof(cmd), "rm -rf '%s' && mkdir '%s'", out, out);
        run(cmd);
        snprintf(path, sizeof(path), "%s/%s", dir, files[i]);
        /* act */
        check(extract_start(path, out, "", 1, 1, err, sizeof(err)), "extraction to cancel starts");
        fs_job_cancel();
        for (int k = 0; k < 1000; k++) {
            jb_t b;
            jb_init(&b);
            jb_printf(&b, "{");
            fs_job_json(&b);
            jb_printf(&b, "}");
            json_str(json_get(b.buf, "job"), "state", state, sizeof(state));
            jb_free(&b);
            if (strcmp(state, "running")) break;
            sleep_ms(10);
        }
        /* assert */
        snprintf(cmd, sizeof(cmd), "test -z \"$(ls -A '%s')\"", out);
        check(!strcmp(state, "cancelled") && run(cmd) && access(path, F_OK) == 0, "a cancelled extraction leaves nothing and keeps the archive");
    }
}

static uint32_t test_crc32(const uint8_t *b, size_t n)
{
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) {
        c ^= b[i];
        for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (uint32_t)-(int32_t)(c & 1u));
    }
    return ~c;
}

static void put_le(uint8_t *p, uint32_t v, int n)
{
    for (int i = 0; i < n; i++) p[i] = (uint8_t)(v >> (8 * i));
}

/* Builds a minimal stored 1-file ZIP (with PK\5\6 footer) into buf; returns its length */
static size_t build_inner_zip(uint8_t *buf, const char *name, const char *body)
{
    size_t nl = strlen(name), bl = strlen(body);
    uint32_t crc = test_crc32((const uint8_t *)body, bl);
    size_t o = 0;
    memcpy(buf + o, "PK\x03\x04", 4);
    put_le(buf + o + 4, 20, 2);
    put_le(buf + o + 14, crc, 4);
    put_le(buf + o + 18, (uint32_t)bl, 4);
    put_le(buf + o + 22, (uint32_t)bl, 4);
    put_le(buf + o + 26, (uint32_t)nl, 2);
    o += 30;
    memcpy(buf + o, name, nl);
    o += nl;
    memcpy(buf + o, body, bl);
    o += bl;
    size_t cd_off = o;
    memcpy(buf + o, "PK\x01\x02", 4);
    put_le(buf + o + 4, 20, 2);
    put_le(buf + o + 6, 20, 2);
    put_le(buf + o + 16, crc, 4);
    put_le(buf + o + 20, (uint32_t)bl, 4);
    put_le(buf + o + 24, (uint32_t)bl, 4);
    put_le(buf + o + 28, (uint32_t)nl, 2);
    o += 46;
    memcpy(buf + o, name, nl);
    o += nl;
    size_t cd_sz = o - cd_off;
    memcpy(buf + o, "PK\x05\x06", 4);
    put_le(buf + o + 8, 1, 2);
    put_le(buf + o + 10, 1, 2);
    put_le(buf + o + 12, (uint32_t)cd_sz, 4);
    put_le(buf + o + 16, (uint32_t)cd_off, 4);
    return o + 22;
}

static void append_rar4_stored(FILE *f, const char *name, const uint8_t *data, size_t len)
{
    size_t nl = strlen(name);
    uint8_t h[256];
    memset(h, 0, sizeof(h));
    size_t hsz = 32 + nl;
    uint32_t fcrc = test_crc32(data, len);
    h[2] = 0x74;
    put_le(h + 3, 0x8000, 2);
    put_le(h + 5, (uint32_t)hsz, 2);
    put_le(h + 7, (uint32_t)len, 4);
    put_le(h + 11, (uint32_t)len, 4);
    h[15] = 0x03;
    put_le(h + 16, fcrc, 4);
    h[24] = 20;
    h[25] = 0x30;
    put_le(h + 26, (uint32_t)nl, 2);
    put_le(h + 28, 0x81A4, 4);
    memcpy(h + 32, name, nl);
    put_le(h, test_crc32(h + 2, hsz - 2) & 0xFFFFu, 2);
    fwrite(h, 1, hsz, f);
    fwrite(data, 1, len, f);
}

static __attribute__((noinline)) void test_extract_stored_rar4_with_inner_zip_extracts_rar4(const char *tmp)
{
    /* arrange: stored RAR4 whose last entry contains a valid ZIP footer (like a PS5 PKG PlayGo trailer) */
    char rar[700], out[700], cmd[2000], code[32], err[200], pkg[760], dlc[760], trap[760];
    uint8_t payload[512];
    memset(payload, 0, sizeof(payload));
    size_t zlen = build_inner_zip(payload, "common/etc/playgo.dat", "INNER_PLAYGO_ZIP");
    snprintf(rar, sizeof(rar), "%s/game_pack.rar", tmp);
    snprintf(out, sizeof(out), "%s/out_rar_zip", tmp);
    snprintf(cmd, sizeof(cmd), "rm -rf '%s' && mkdir '%s'", out, out);
    run(cmd);
    FILE *f = fopen(rar, "wb");
    check(f != NULL, "stored RAR4 test file created");
    if (!f) return;
    static const uint8_t mark[7] = { 'R', 'a', 'r', '!', 0x1a, 7, 0 };
    static const uint8_t main_h[13] = { 0xcf, 0x90, 0x73, 0, 0, 0x0d, 0, 0, 0, 0, 0, 0, 0 };
    static const uint8_t end_h[7] = { 0xc4, 0x3d, 0x7b, 0, 0x40, 0x07, 0 };
    fwrite(mark, 1, sizeof(mark), f);
    fwrite(main_h, 1, sizeof(main_h), f);
    append_rar4_stored(f, "DLC/bonus.pkg", (const uint8_t *)"DLC_OK", 6);
    append_rar4_stored(f, "game.pkg", payload, zlen);
    fwrite(end_h, 1, sizeof(end_h), f);
    fclose(f);
    /* act */
    extract(rar, out, "", 1, 0, code, err);
    /* assert */
    snprintf(dlc, sizeof(dlc), "%s/game_pack/DLC/bonus.pkg", out);
    snprintf(pkg, sizeof(pkg), "%s/game_pack/game.pkg", out);
    snprintf(trap, sizeof(trap), "%s/game_pack/common/etc/playgo.dat", out);
    check(!strcmp(code, "ok"), "stored RAR4 with trailing ZIP footer extracts cleanly");
    check(access(dlc, F_OK) == 0 && access(pkg, F_OK) == 0, "RAR4 entries extracted (not hijacked by seekable ZIP bidder)");
    check(access(trap, F_OK) != 0, "inner ZIP footer entries were not extracted instead of outer RAR4");
}

int main(int argc, char **argv)
{
    char tmp[] = "/tmp/relay-ps5_ex_XXXXXX", dir[600];
    if (argc < 2 || !mkdtemp(tmp)) return 1;
    int samples = realpath(argv[1], dir) != NULL;
    if (!samples) snprintf(dir, sizeof(dir), "%s", tmp);
    const char *roots[] = { dir, tmp };
    fs_set_roots(roots, 2);
    test_extract_stored_rar4_with_inner_zip_extracts_rar4(tmp);
    if (!samples) {
        fs_stop();
        printf("test_extract: no sample archives in %s, %d checks, %d failures\n", argv[1], g_checks, g_failures);
        return g_failures != 0;
    }
    test_extract_list_each_archive_gives_expected(dir, tmp);
    test_extract_without_subfolder_fills_the_folder(dir, tmp);
    test_extract_delete_after_only_when_complete(dir, tmp);
    test_extract_cancel_leaves_nothing(dir, tmp);
    fs_stop();
    printf("test_extract: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures != 0;
}
