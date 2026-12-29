#ifndef MENU_H
#define MENU_H
#include "messages.h"
/* Keep the existing section numbers used by menu_section_text. */
typedef enum {
    MENU_SECTION_BOARD,
    MENU_SECTION_READER,
    MENU_SECTION_SETTINGS,
    MENU_SECTION_PROFILE,
    MENU_SECTION_ADMIN,
    MENU_SECTION_SIGOP
} MenuSection;

/* Startup-only immutable UTF-8 menus. Missing default files use built-in text. */
int menu_load(const char *directory, int required);
const char *menu_text(Language language);
const char *menu_section_text(Language, unsigned);
int help_load(const char *directory, int required);
int help_explicit(void);
const char *help_text(Language, const char *topic);
/* Legacy station text: NULL selects the stock resource, "" suppresses output. */
int banner_load(const char *path);
const char *banner_text(void);
int login_text_load(const char *);
const char *login_text(unsigned);
const char *hourly_greeting(unsigned hour);
int site_load(const char *, const char *);
const char *site_text(unsigned);
#endif
