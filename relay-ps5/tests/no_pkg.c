/* Unpacking looks inside the packages it finds. These tests have none it could read. */
#include "pkg.h"

int pkg_read(const char *path, pkg_info_t *info, char *err, size_t errn) { (void)path; (void)info; (void)err; (void)errn; return 0; }
void pkg_record_installed_link(const char *orig_url, const char *filename, long long size, const char *title_id, const char *kind, const char *version, const char cids[][49], int ncids)
{
    (void)orig_url; (void)filename; (void)size; (void)title_id; (void)kind; (void)version; (void)cids; (void)ncids;
}
