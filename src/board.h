#ifndef BOARD_H
#define BOARD_H
#include "operation.h"
#include "board_features.h"
/* Worker lifecycle and queue implementation; UI-free contracts are in operation.h. */
int board_start(const char *path, const char *members, const char *catalog);
int board_link_config(const char *path);
int board_start_config(const char *path, const char *members, const char *catalog,
                       const char *admins);
int board_save_disconnect(const BoardRequest *);
int board_submit(const BoardRequest *request);
void board_conference_session(int slot, unsigned long session, uint32_t user, uint32_t epoch);
int board_poll(BoardResult *result);
int board_completion_fd(void);
void board_completion_drain(void);
void board_completion_notify(void);
void board_stop(void);
int board_disable_feature(const char *name);
#endif
