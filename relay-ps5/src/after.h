#ifndef AFTER_H
#define AFTER_H

#include "json.h"
#include <stddef.h>

/* What happens to a finished download: an archive is unpacked, a package is handed to the PS5's installer, and a
 * game folder or image goes where ShadowMountPlus looks for it. */

/* Passwords that opened an archive are kept in state_dir, never shown, and tried on later ones. */
int after_init(const char *state_dir);
void after_stop(void);

/* A download finished. Follows the settings, and does nothing for files it does not know. */
void after_finished(const char *path);

/* Unpacks an archive because someone asked, whatever the settings say. password may be "". Returns 0 with err set. */
int after_unpack(const char *path, const char *password, char *err, size_t errn);

/* An archive password a listing gave, tried on what is unpacked later. Never shown, and saved only once it has opened something. */
void after_password(const char *password);

/* An app of the homebrew catalog is on its way to path: once there it must have this SHA-256 (hex), and its folder goes to
 * `to`, over an older copy of the same app. Kept across restarts. Returns 0 when it could not be written down. */
int after_expect(const char *path, const char *to, const char *title_id, const char *sha256);

/* 1 when an app is on its way to the folder `to`, with the archive it comes in. */
int after_expected(const char *to, char *path, size_t n);

/* Forgets the last result. */
void after_clear(void);

/* 1 while something is unpacked, or waits for it. */
int after_active(void);

/* "after":null or {"name","path","state":"unpacking|done|failed","kind":"game|image|packages|files","code","error"} */
void after_json(jb_t *b);

#endif /* AFTER_H */
