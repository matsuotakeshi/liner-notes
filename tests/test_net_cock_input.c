#include "net_cock_input.h"
#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>

static void check_menu(NetMenu menu, int authenticated, int admin, const NetCommand *expected,
                       unsigned count) {
    NetMenuItems items = net_cock_menu_items(menu, authenticated, admin);
    assert(items.count == count);
    assert(net_cock_menu_command(menu, 0, authenticated, admin) == NC_UNKNOWN);
    for (unsigned n = 1; n <= count; n++) {
        assert(items.commands[n - 1] == expected[n - 1]);
        assert(net_cock_menu_command(menu, n, authenticated, admin) == expected[n - 1]);
        if (menu != NC_MAIN_MENU) {
            assert(net_cock_submenu(menu, expected[n - 1]) == menu);
        }
    }
    assert(net_cock_menu_command(menu, count + 1, authenticated, admin) == NC_UNKNOWN);
    assert(net_cock_menu_command(menu, UINT_MAX, authenticated, admin) == NC_UNKNOWN);
}

static void numbered_menus(void) {
    static const NetCommand guest[] = {NC_UREAD, NC_BREAD, NC_CHAT, NC_JOIN, NC_OFF};
    static const NetCommand member[] = {NC_UREAD, NC_BREAD, NC_MREAD, NC_CHAT, NC_JOIN, NC_OFF};
    static const NetCommand admin[] = {NC_UREAD, NC_BREAD, NC_MREAD,  NC_MODE, NC_ADMIN,
                                       NC_CHAT,  NC_JOIN,  NC_REPORT, NC_OFF};
    check_menu(NC_MAIN_MENU, 0, 0, guest, 5);
    check_menu(NC_MAIN_MENU, 1, 0, member, 6);
    check_menu(NC_MAIN_MENU, 1, 1, admin, 9);
    check_menu(NC_MAIN_MENU, 0, 1, admin, 9);
    for (unsigned flags = 0; flags < 4; flags++) {
        int logged_in = flags & 1;
        int manager = !!(flags & 2);
        check_menu(NC_USER_MENU, logged_in, manager,
                   (NetCommand[]){NC_UREAD, NC_UWRITE, NC_IDLIST, NC_USTAT, NC_MODE, NC_PASS}, 6);
        check_menu(NC_BOARD_MENU, logged_in, manager,
                   (NetCommand[]){NC_BREAD, NC_BWRITE, NC_BATCH, NC_BSET, NC_RALL, NC_RNALL,
                                  NC_PMOVE, NC_EXCOM},
                   8);
        check_menu(NC_MAIL_MENU, logged_in, manager,
                   (NetCommand[]){NC_MREAD, NC_MWRITE, NC_MCHECK, NC_MBSET}, 4);
        check_menu(NC_CHAT_MENU, logged_in, manager,
                   (NetCommand[]){NC_CHAT, NC_LLIST, NC_TSET, NC_CSET, NC_ACCESS}, 5);
        check_menu(NC_REGISTER_MENU, logged_in, manager, (NetCommand[]){NC_JOIN, NC_NEWMEM}, 2);
        check_menu((NetMenu)99, logged_in, manager, NULL, 0);
    }
}

/* Exact aliases override a possible prefix. A shared prefix uses the first
 * ordinary command. Never abbreviate a management command. */
static void command_order(void) {
    assert(net_cock_command("p") == NC_PMOVE);
    assert(net_cock_command("Pa") == NC_PASS);
    assert(net_cock_command("CO") == NC_COFF);
    assert(net_cock_command("cOn") == NC_CON);
    assert(net_cock_command("T") == NC_TSET);
    assert(net_cock_command("A") == NC_ACCESS);
    assert(net_cock_command("CL") == NC_CLS);
    assert(net_cock_command("repor") == NC_UNKNOWN);
    assert(net_cock_command("RePoRt") == NC_REPORT);
    assert(net_cock_command("bk") == NC_UNKNOWN);
    assert(net_cock_command("BREAD ") == NC_UNKNOWN);
    assert(net_cock_equal("", ""));
    assert(!net_cock_equal("A", "") && !net_cock_equal("", "A"));
    assert(net_cock_equal("AbC", "aBc"));
    assert(!net_cock_equal("ab", "abc") && !net_cock_equal("abc", "ab"));
    assert(net_cock_equal("\x81X", "\x81x"));
    assert(!net_cock_equal("\x81", "\x82"));
}

int main(void) {
    command_order();
    numbered_menus();
    assert(net_cock_submenu(NC_MAIN_MENU, NC_UREAD) == NC_USER_MENU);
    assert(net_cock_submenu(NC_MAIN_MENU, NC_BREAD) == NC_BOARD_MENU);
    assert(net_cock_submenu(NC_MAIN_MENU, NC_MREAD) == NC_MAIL_MENU);
    assert(net_cock_submenu(NC_MAIN_MENU, NC_CHAT) == NC_CHAT_MENU);
    assert(net_cock_submenu(NC_MAIN_MENU, NC_JOIN) == NC_REGISTER_MENU);
    assert(net_cock_submenu(NC_MAIN_MENU, NC_ADMIN) == NC_MAIN_MENU);
    assert(net_cock_submenu(NC_MAIN_MENU, NC_UNKNOWN) == NC_MAIN_MENU);
    char text[] = " \tBW  Free Board";
    NetInput input = net_cock_split(text);
    assert(!strcmp(input.word, "BW") && !strcmp(input.argument, "Free Board"));
    assert(input.word == text + 2 && input.argument == text + 6);
    assert(!memcmp(text, " \tBW\0 Free Board", sizeof(text)));
    char single[] = "bReAd";
    input = net_cock_split(single);
    assert(input.word == single && input.argument == single + 5 && !*input.argument);
    assert(!strcmp(single, "bReAd"));
    assert(net_cock_command("b") == NC_BREAD && net_cock_command("Bw") == NC_BWRITE);
    assert(net_cock_command("BA") == NC_BATCH && net_cock_command("bs") == NC_BSET);
    assert(net_cock_command("ra") == NC_RALL && net_cock_command("rn") == NC_RNALL);
    assert(net_cock_command("m") == NC_MODE && net_cock_command("MREAD") == NC_MREAD);
    assert(net_cock_command("ll") == NC_LLIST && net_cock_command("*") == NC_LLIST);
    assert(net_cock_command("BKI") == NC_UNKNOWN && net_cock_command("BKILL") == NC_BKILL);
    assert(net_cock_command("") == NC_UNKNOWN && net_cock_command("BREADOVER") == NC_UNKNOWN);
    assert(net_cock_menu_command(NC_MAIN_MENU, 3, 0, 0) == NC_CHAT);
    assert(net_cock_menu_command(NC_MAIN_MENU, 3, 1, 0) == NC_MREAD);
    assert(net_cock_menu_command(NC_MAIN_MENU, 6, 1, 1) == NC_CHAT);
    assert(net_cock_menu_command(NC_MAIN_MENU, 9, 1, 1) == NC_OFF);
    assert(net_cock_menu_command(NC_BOARD_MENU, 7, 1, 0) == NC_PMOVE);
    assert(net_cock_menu_command(NC_BOARD_MENU, 9, 1, 0) == NC_UNKNOWN);
    puts("PASS NET-COCK command priority, input boundaries and menu numbering");
    return 0;
}
