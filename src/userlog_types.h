#ifndef LINER_USERLOG_TYPES_H
#define LINER_USERLOG_TYPES_H
#include <stdint.h>
typedef struct {
    uint32_t id, connection, user;
    char kind;
    uint64_t at, seconds;
} UserlogRow;
typedef struct {
    uint32_t user, next;
    unsigned count;
    UserlogRow rows[8];
    uint64_t logins, seconds, last;
} UserlogReport;
typedef struct {
    uint32_t connection, user;
    uint64_t login_at, logout_at, seconds, ordinal;
    char transport[8];
} UserlogSessionRow;
typedef struct {
    unsigned count;
    uint32_t next;
    UserlogSessionRow rows[8];
} UserlogSessionPage;
#endif
