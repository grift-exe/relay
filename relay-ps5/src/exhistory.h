#ifndef EXHISTORY_H
#define EXHISTORY_H

#include "json.h"

#define EXHIST_PKGS 16
#define EXHIST_NAME 512

typedef struct {
    const char *archive;                /* its path */
    const char *out;                    /* the folder the files went to */
    const char *state;                  /* done, failed or cancelled */
    const char *code, *error;           /* why it failed, as the file job tells it */
    char (*pkg)[EXHIST_NAME];           /* packages that came out, inside out */
    int npkg;
    int managed;                        /* 1 when orchestrated by Easy Setup */
} exhist_t;

/* Loads state_dir/extractions.json. */
void exhist_init(const char *state_dir);

/* Records an extraction that ended. */
void exhist_add(const exhist_t *e);

/* A file or folder was moved to `to`, or deleted when to is NULL: the records follow. */
void exhist_path_changed(const char *from, const char *to);

/* Drops records older than max_days (0 disables auto-clean). Returns how many were removed. */
int exhist_prune(int max_days);

/* Drops a record; the files stay. Returns 1 if it existed. */
int exhist_remove(int id);

/* {"extractions":[{id,name,out,time,state,code,error,pkgs:[paths]}]}, newest first. A folder that is
 * no longer there is "missing", and only the packages still there are listed. */
void exhist_json(jb_t *b);

/* Looks up the most recent extraction record for archive_path (matches basename).
 * Sets ok_out=1 when done, copies output folder to out_dir and all extracted PKG paths (up to max_pkgs) to pkgs.
 * Returns 1 if found. */
int exhist_last_pkgs(const char *archive_path, int *ok_out, char *out_dir, size_t out_n,
                     char pkgs[][1024], int max_pkgs, int *npkgs_out, char *err_out, size_t en);

#endif /* EXHISTORY_H */
