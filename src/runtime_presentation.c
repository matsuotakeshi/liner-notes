/** @file
 * @brief Validate terminal profiles and configure the display catalog before startup.
 */
#include "runtime_presentation.h"
#include "session_display.h"
#include "menu.h"
#include <stdio.h>

typedef enum { CATALOG_REJECTED, CATALOG_READY, CATALOG_ALLOW_LANGUAGE_FALLBACK } CatalogStatus;

/* A strict check must validate the requested catalogs without loading stock
 * menus or trying the standard directory on its own. Only startup can recover. */
static CatalogStatus prepare_catalog(const RuntimeOptions *options, const SessionUiConfig *ui,
                                     const char *program, int argc) {
    const char *standard = options->display_standard;
    const char *local = options->display_local;
    int ready = 1;
    if (options->check_display || standard || local) {
        ready = session_display_configure(ui, standard, local);
    }
    if (options->check_display) {
        if (argc != 1 || (!standard && !local)) {
            fprintf(
                stderr,
                "usage: runtime --check-display-resources [--display-dir DIR] [--display-local-dir DIR]\n");
            return CATALOG_REJECTED;
        }
        return ready ? CATALOG_READY : CATALOG_REJECTED;
    }
    if (!ready) {
        if (standard && local && session_display_configure(ui, standard, NULL)) {
            fprintf(stderr, "display resources: using standard display without local overrides\n");
        } else {
            fprintf(stderr, "display resources: using existing display and legacy text files\n");
        }
    }
    session_display_configure_stock(program, options->display_ansi);
    return ready ? CATALOG_READY : CATALOG_ALLOW_LANGUAGE_FALLBACK;
}

/* Return an exit status. Checking stops before Door, storage or network setup. */
int runtime_configure_presentation(RuntimeOptions *options, SessionUiConfig *ui,
                                   const char *program, int argc) {
    if (!session_ui_configure(ui, options->ui_policy, options->ui_default, options->ui_allowed)) {
        fprintf(stderr, "invalid UI policy/default/allowlist\n");
        return 2;
    }
    char canonical_tag[DISPLAY_LANGUAGE_SIZE];
    if (!display_language_tag(options->language_tag, canonical_tag)) {
        fprintf(stderr, "invalid option: invalid --lang (malformed language tag)\n");
        return 2;
    }
    CatalogStatus catalog = prepare_catalog(options, ui, program, argc);
    if (catalog == CATALOG_REJECTED) {
        return 2;
    }
    int lang_ready = session_display_default_language(canonical_tag, &options->session.language,
                                                      catalog == CATALOG_ALLOW_LANGUAGE_FALLBACK);
    if (!lang_ready) {
        fprintf(stderr,
                "invalid option: invalid --lang (language is unsupported or not registered)\n");
        return 2;
    }
    if (options->check_display) {
        puts("display resources: OK");
    } else if (lang_ready == DISPLAY_LANGUAGE_FALLBACK) {
        fprintf(stderr,
                "display resources: using an available language until the catalog is fixed\n");
    }
    return 0;
}

int runtime_load_legacy_menus(const RuntimeOptions *options) {
    if (!menu_load(options->menu_directory, options->menu_required) ||
        !help_load(options->help_directory, options->help_required)) {
        return 2;
    }
    return 0;
}

int runtime_load_site_text(const RuntimeOptions *options) {
    if (!site_load(options->site_info, options->site_bye)) {
        fprintf(stderr, "site messages: invalid UTF-8 or unreadable file\n");
        return 2;
    }
    if (!login_text_load(options->login_directory)) {
        fprintf(stderr, "invalid login text files\n");
        return 2;
    }
    if (!banner_load(options->banner_path)) {
        fprintf(stderr, "banner: invalid UTF-8 or unreadable file\n");
        return 2;
    }
    return 0;
}
