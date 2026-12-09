#ifndef LINER_DISPLAY_RESOURCES_H
#define LINER_DISPLAY_RESOURCES_H

#include "display_template.h"

typedef enum {
    DISPLAY_BANNER, DISPLAY_WELCOME, DISPLAY_SYSTEM_NEWS, DISPLAY_BIRTHDAY,
    DISPLAY_GOODBYE, DISPLAY_SYSINFO, DISPLAY_MAIN_MENU, DISPLAY_SCREEN_COUNT
} DisplayScreen;

typedef struct DisplayResources DisplayResources;

typedef struct {
    const char *ui, *language, *user;
    unsigned long connection;
    int member, admin, sigop, mail, chat, vault;
    DisplayCapabilities caps;
} DisplayContext;

/* Read both trees into a new catalog. Existing catalogs remain usable on error.
 * Only known UI/language/screen combinations are read. NULL means no tree. */
int display_resources_load(DisplayResources **,const char *standard,const char *local,
                           const char *const *uis,size_t ui_count);
void display_resources_free(DisplayResources *);

/* Return 1 for a complete render, 0 if the chosen resource is absent or cannot
 * be rendered. Callers can then use their existing in-program/legacy display. */
int display_resources_render(const DisplayResources *,DisplayScreen,const DisplayContext *,
                             char *,size_t);

#endif
