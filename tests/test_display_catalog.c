#include "display_resources.h"
#include "display_stock.h"
#include "display_fields.h"
#include "net_cock_input.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

/* A missing or reused slot must not silently change macro lookup. */
static void check_schema(void) {
    DisplayValue schema[DISPLAY_FIELD_COUNT] = {0};
    display_fields(&(DisplayContext){0}, schema);
    for (size_t i = 0; i < DISPLAY_FIELD_COUNT; i++) {
        assert(schema[i].name && *schema[i].name);
        assert(schema[i].type == DISPLAY_TEXT || schema[i].type == DISPLAY_NUMBER ||
               schema[i].type == DISPLAY_FLAG);
        for (size_t j = 0; j < i; j++) {
            assert(strcmp(schema[i].name, schema[j].name) != 0);
        }
    }
}

static void check_stock(void) {
    static const struct {
        const char *ui;
        DisplayScreen screen;
    } menus[] = {
        {"rtbbs", DISPLAY_RTBBS_HELP_UNKNOWN}, {"mmm", DISPLAY_PANEL_MAIN},
        {"mash", DISPLAY_MAIN_MENU},           {"ktbbs", DISPLAY_PANEL_KT_MAIN},
        {"big-model", DISPLAY_PANEL_BIG_MAIN}, {"wani-bbs", DISPLAY_MAIN_MENU},
        {"net-cock", DISPLAY_MAIN_MENU},       {"vs", DISPLAY_MAIN_MENU},
        {"wwiv", DISPLAY_MAIN_MENU},           {"erika-k", DISPLAY_MAIN_MENU},
    };
    const size_t count = sizeof(menus) / sizeof(menus[0]);
    const char *profiles[sizeof(menus) / sizeof(menus[0])] = {0};
    assert(!display_stock_uis(profiles, count - 1));
    assert(!profiles[0]);
    assert(display_stock_uis(profiles, count) == count);
    for (size_t i = 0; i < count; i++) {
        size_t found = 0;
        for (size_t j = 0; j < count; j++) {
            found += !strcmp(profiles[j], menus[i].ui);
        }
        assert(found == 1);
    }
    const char *languages[] = {"ja", "en"};
    DisplayResources *catalog = NULL;
    assert(display_resources_load_stock(&catalog, "./runtime"));
    for (size_t i = 0; i < sizeof(menus) / sizeof(*menus); i++) {
        for (size_t j = 0; j < sizeof(languages) / sizeof(*languages); j++) {
            DisplayContext view = {.ui = menus[i].ui, .language = languages[j], .member = 1};
            char out[DISPLAY_OUTPUT_MAX + 1];
            assert(display_resources_render(catalog, menus[i].screen, &view, out, sizeof(out)));
            assert(*out);
            /* A shared stock file is only a default for participating UIs. */
            int personal = !strcmp(view.ui, "mmm") || !strcmp(view.ui, "mash");
            assert(!!display_resources_render(catalog, DISPLAY_PERSONAL_FILE_USAGE, &view, out,
                                              sizeof(out)) == personal);
            int batch = !strcmp(view.ui, "net-cock");
            assert(!!display_resources_render(catalog, DISPLAY_TRANSFER_BATCH_COMPLETE, &view, out,
                                              sizeof(out)) == batch);
            int transfer = strcmp(view.ui, "rtbbs") != 0;
            assert(!!display_resources_render(catalog, DISPLAY_TRANSFER_COMPLETE, &view, out,
                                              sizeof(out)) == transfer);
            if (strcmp(view.ui, "rtbbs") != 0) {
                assert(!display_resources_render(catalog, DISPLAY_RTBBS_HELP_UNKNOWN, &view, out,
                                                 sizeof(out)));
            }
        }
    }
    display_resources_free(catalog);
}

static void check_banner(const DisplayResources *catalog, const DisplayContext *view,
                         const char *expected) {
    char out[512];
    assert(display_resources_render(catalog, DISPLAY_BANNER, view, out, sizeof(out)));
    if (strcmp(out, expected) != 0) {
        fprintf(stderr, "expected [%s], got [%s]\n", expected, out);
    }
    assert(strcmp(out, expected) == 0);
}

/* A resource parent is not necessarily a selectable login language. */
static void check_language_parents(void) {
    const char *uis[] = {"net-cock"};
    DisplayResources *catalog = NULL;
    assert(display_resources_load(&catalog, NULL, "tests/fixtures/display-languages", uis, 1));
    char code[DISPLAY_LANGUAGE_SIZE] = "ja";
    assert(!display_language_select(catalog, "zh-Hant", code));
    assert(!display_language_select(catalog, "zh", code));
    assert(!strcmp(code, "ja"));
    assert(display_language_select(catalog, "ZH-hant-tw", code));
    assert(!strcmp(code, "zh-Hant-TW"));
    DisplayContext view = {.ui = "net-cock", .language = code};
    check_banner(catalog, &view, "from script\r\n");
    view.language = "zh-Hans";
    check_banner(catalog, &view, "from English\r\n");
    view.language = "zh-Hant";
    check_banner(catalog, &view, "from English\r\n");
    display_resources_free(catalog);
}

static void check_fields(void) {
    const char *uis[] = {"net-cock"};
    DisplayResources *catalog = NULL;
    assert(display_resources_load(&catalog, NULL, "tests/fixtures/display", uis, 1));
    DisplayContext view = {.ui = "net-cock", .language = "ja"};
    check_banner(catalog, &view, "0||0||||0|0|\r\n");

    const ConnectionSummary connection = {.id = 45,
                                          .mode = CONNECTION_CHAT,
                                          .telnet = 2,
                                          .peer = "example",
                                          .rx = UINT64_C(4294967297)};
    const unsigned char numbers[NC_MESEDIT + 1] = {[NC_MODE] = 21};
    const ArticleSummary article = {.id = 42, .title = "article"};
    const ArticleBoardRow board = {.id = 11, .title = "board"};
    DisplayListRow row = {.article = &article};
    view.menu.admin_connection = &connection;
    view.menu.row = &row;
    view.menu.net_numbers = numbers;
    view.menu.issued_id = "ln00042";
    view.automatic_id = 1;
    check_banner(catalog, &view, "42|article|0||||0|21|ln00042\r\n");
    view.admin = 1;
    row.board = &board;
    check_banner(catalog, &view, "11|board|45|CHAT|SSH|example|4294967297|21|ln00042\r\n");
    ConnectionSummary unknown = {.id = 9, .mode = (ConnectionMode)-1};
    view.menu.admin_connection = &unknown;
    check_banner(catalog, &view, "11|board|9||RAW|unknown|0|21|ln00042\r\n");
    view.menu.admin_connection = &connection;
    /* An invalid replacement must leave the complete previous catalog usable. */
    assert(!display_resources_load(&catalog, NULL, "tests/fixtures/display-invalid", uis, 1));
    row.title = "@RESET@${USER_NAME}";
    view.admin = 0;
    check_banner(catalog, &view, "11|@RESET@${USER_NAME}|0||||0|21|ln00042\r\n");
    display_resources_free(catalog);
}

int main(void) {
    check_schema();
    check_stock();
    check_language_parents();
    check_fields();
    return 0;
}
