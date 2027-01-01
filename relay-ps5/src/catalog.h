#ifndef CATALOG_H
#define CATALOG_H

#include "json.h"
#include <stddef.h>

/* The game catalogs, for browsing on the PS5. Together they are too big for the console's browser, so they
 * are kept as files and the page gets a short index of them. */

/* Where the files are kept. Returns 1 when the folder is there. */
int catalog_init(const char *state_dir);

/* Fetches the catalogs again in the background when they are older than a few hours, or now when force. */
void catalog_refresh(int force);

/* {"busy":...,"done":n,"total":n,"updated":unix,"error":...} */
void catalog_status(jb_t *b);

/* The index as it was last made, to be freed, or NULL when there is none yet:
 * {"sources":["name",...],"games":[[source,offset,title,id,poster,version,score,votes,release,genre,size,added],...]} */
char *catalog_index(size_t *len);

/* The whole listing that starts at offset in a source, to be freed, or NULL. */
char *catalog_item(int source, long long offset, size_t *len);

void catalog_stop(void);

#endif /* CATALOG_H */
