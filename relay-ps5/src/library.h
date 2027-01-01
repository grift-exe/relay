#ifndef LIBRARY_H
#define LIBRARY_H

#include "json.h"
#include <stddef.h>

/* The installed games: where each one plays from, and deleting one for good. */

typedef enum { LIB_NONE, LIB_FOLDER, LIB_IMAGE, LIB_PACKAGE, LIB_STORE } lib_kind_t;

/* Where a title plays from. path gets its folder, image or package, and size its bytes (-1 for a folder: that takes
 * a walk). LIB_STORE is a package the PS5 does not mark as sideloaded: bought or downloaded from the store. */
lib_kind_t library_look(const char *title_id, char *path, size_t n, long long *size);
const char *library_kind_name(lib_kind_t kind);

/* Bytes in a game's folder, or -1. */
long long library_size(const char *title_id);

/* Uninstalls a title and deletes its files, on a thread. Only for folders, images and sideloaded packages, and not
 * while it runs. Returns 0 with err set when it does not start. */
int library_remove(const char *title_id, char *err, size_t errn);

/* 1 while something is being deleted. */
int library_busy(void);
void library_stop(void);

/* "library":null or {"title_id","state":"removing|done|failed","error"} */
void library_json(jb_t *b);
void library_clear(void);

/* For tests: a folder that stands for the console's /user. */
void library_set_user(const char *dir);

#endif /* LIBRARY_H */
