#ifndef PLATFORM_H
#define PLATFORM_H

#include "json.h"
#include <stddef.h>
#include <sys/types.h>

/* Returns the target console label (e.g. "PS5"). */
const char *platform_target(void);

/* Returns the payload state folder path on the target console. */
const char *platform_state_dir(void);

/* Writes the console firmware string (e.g. "14.42"), or "" off the console. */
void platform_firmware(char *out, size_t n);

/* Reads the process name for pid into out. Returns 1 if read. */
int platform_process_name(pid_t pid, char *out, size_t n);

/* {"ok":true,"known":1 when the whole list was read,"names":["kstuff.elf",...]}: the running payloads. */
void platform_payloads(jb_t *b);

/* 1 when a process of this title is running, 0 when none is, -1 when that is not known. */
int platform_title_running(const char *title_id);

/* 1 when a game or an app from the store is open, this one apart, 0 when none is, -1 when that is not known. */
int platform_game_open(void);

/* Raises process credentials and logs firmware, pid, and privilege result. */
void platform_elevate_rights(void);

/* Prevents the console from entering rest mode while work is active. */
void platform_keep_awake(void);

/* Puts the console in rest mode. Returns 0, or what the console said. */
int platform_rest(void);

#endif /* PLATFORM_H */
