#ifndef LINER_DISPLAY_THEME_H
#define LINER_DISPLAY_THEME_H

/* Stored values are stable; zero means use the station's configured theme. */
typedef enum {
    DISPLAY_THEME_UNSET,
    DISPLAY_THEME_DEFAULT,
    DISPLAY_THEME_CONTRAST,
    DISPLAY_THEME_MONOCHROME,
    DISPLAY_THEME_COUNT
} DisplayTheme;

static inline int display_theme_valid(DisplayTheme theme) {
    return theme >= DISPLAY_THEME_DEFAULT && theme < DISPLAY_THEME_COUNT;
}

#endif
