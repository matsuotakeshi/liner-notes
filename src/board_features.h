#ifndef LINER_BOARD_FEATURES_H
#define LINER_BOARD_FEATURES_H
#include <stdint.h>
/* Immutable station settings; domain operations still authorize each request. */
int board_feature_enabled(const char *name);
int board_link_enabled(uint32_t board, uint32_t user);
#endif
