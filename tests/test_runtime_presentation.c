/* Exercise startup policy without reading site files or installing global catalogs. */
#include "runtime_presentation.h"
#include "session_display.h"
#include "menu.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static RuntimeOptions options;
static SessionUiConfig registry;
static const char *expected, *failure;
static int fallback;

static void begin(const char *calls, const char *reject) {
    expected = calls;
    failure = reject;
    fallback = -1;
}

/* Each test specifies the exact sequence, including where loading must stop. */
static int step(const char *call) {
    size_t n = strlen(call);
    assert(!strncmp(expected, call, n));
    expected += n;
    assert(!*expected || *expected == ' ');
    if (*expected) {
        expected++;
    }
    return !failure || strcmp(call, failure);
}

int session_ui_configure(SessionUiConfig *ui, const char *policy, const char *name,
                         const char *allow) {
    assert(ui == &registry && policy == options.ui_policy);
    assert(name == options.ui_default && allow == options.ui_allowed);
    return step("ui");
}

int display_language_tag(const char *tag, char code[DISPLAY_LANGUAGE_SIZE]) {
    assert(tag == options.language_tag);
    strcpy(code, "de-AT");
    return step("tag");
}

int session_display_configure(const SessionUiConfig *ui, const char *standard, const char *local) {
    assert(ui == &registry && standard == options.display_standard);
    assert(!local || local == options.display_local);
    return step(local ? "local" : "standard") && (!failure || strcmp(failure, "both"));
}

void session_display_configure_stock(const char *program, int ansi) {
    assert(!strcmp(program, "runtime") && ansi == options.display_ansi);
    step("stock");
}

int session_display_default_language(const char *tag, Language *language, int allow_fallback) {
    assert(!strcmp(tag, "de-AT") && language == &options.session.language);
    fallback = allow_fallback;
    if (!step("language")) {
        return DISPLAY_LANGUAGE_UNAVAILABLE;
    }
    *language = LANGUAGE_EN;
    return allow_fallback ? DISPLAY_LANGUAGE_FALLBACK : DISPLAY_LANGUAGE_EXACT;
}

int menu_load(const char *directory, int required) {
    assert(directory == options.menu_directory && required == options.menu_required);
    return step("menu");
}

int help_load(const char *directory, int required) {
    assert(directory == options.help_directory && required == options.help_required);
    return step("help");
}

int site_load(const char *info, const char *bye) {
    assert(info == options.site_info && bye == options.site_bye);
    return step("site");
}

int login_text_load(const char *directory) {
    assert(directory == options.login_directory);
    return step("login");
}

int banner_load(const char *path) {
    assert(path == options.banner_path);
    return step("banner");
}

static void presentation(int check, int argc, const char *calls, const char *reject, int status,
                         int allow_fallback) {
    begin(calls, reject);
    options.session.language = LANGUAGE_JA;
    options.check_display = check;
    assert(runtime_configure_presentation(&options, &registry, "runtime", argc) == status);
    assert(!*expected && fallback == allow_fallback);
    assert(options.session.language == (status ? LANGUAGE_JA : LANGUAGE_EN));
}

static void check_catalogs(void) {
    options.ui_policy = "MEMBERS";
    options.ui_default = "mmm";
    options.ui_allowed = "mmm,mash";
    options.language_tag = "de-at";
    options.display_ansi = 1;
    presentation(0, 1, "ui", "ui", 2, -1);
    presentation(1, 1, "ui tag", "tag", 2, -1);
    presentation(0, 3, "ui tag stock language", NULL, 0, 0);
    presentation(1, 1, "ui tag standard", NULL, 2, -1);
    options.display_standard = "base";
    presentation(0, 1, "ui tag standard stock language", "standard", 0, 1);
    options.display_local = "overrides";
    presentation(1, 2, "ui tag local", NULL, 2, -1);
    presentation(1, 1, "ui tag local", "local", 2, -1);
    presentation(1, 1, "ui tag local language", "language", 2, 0);
    presentation(1, 1, "ui tag local language", NULL, 0, 0);
    presentation(0, 1, "ui tag local stock language", NULL, 0, 0);
    presentation(0, 1, "ui tag local standard stock language", "local", 0, 1);
    presentation(0, 1, "ui tag local standard stock language", "both", 0, 1);
    options.display_standard = NULL;
    presentation(0, 1, "ui tag local stock language", "local", 0, 1);
}

static void load(int (*loader)(const RuntimeOptions *), const char *calls, const char *reject) {
    begin(calls, reject);
    assert(loader(&options) == (reject ? 2 : 0));
    assert(!*expected);
}

int main(void) {
    check_catalogs();
    options.menu_directory = "menus";
    options.menu_required = 1;
    options.help_directory = "help";
    load(runtime_load_legacy_menus, "menu", "menu");
    load(runtime_load_legacy_menus, "menu help", "help");
    load(runtime_load_legacy_menus, "menu help", NULL);
    options.site_info = "info";
    options.site_bye = "bye";
    options.login_directory = "login";
    options.banner_path = "banner";
    load(runtime_load_site_text, "site", "site");
    load(runtime_load_site_text, "site login", "login");
    load(runtime_load_site_text, "site login banner", "banner");
    load(runtime_load_site_text, "site login banner", NULL);
    puts("PASS: strict display validation, startup recovery and legacy loader ordering");
    return 0;
}
