/* The download code hands packages to the streaming code. These tests never stream, so nothing here does anything. */
#include "stream.h"

int stream_is_pkg_name(const char *name) { (void)name; return 0; }
int stream_is_active(void) { return 0; }
int stream_start_opts(const char *url, const char *dir, const char *name, long long size, int conns, const http_opts_t *opts, char *err, size_t errn)
{ (void)opts; return stream_start(url, dir, name, size, conns, err, errn); }
int stream_start(const char *url, const char *dir, const char *name, long long size, int conns, char *err, size_t errn)
{
    (void)url; (void)dir; (void)name; (void)size; (void)conns; (void)err; (void)errn;
    return 0;
}
void stream_set_torrent_meta(int is_torrent, int seeds, int peers) { (void)is_torrent; (void)seeds; (void)peers; }
void stream_remember_last_link(const char *raw_link, const char *password) { (void)raw_link; (void)password; }
