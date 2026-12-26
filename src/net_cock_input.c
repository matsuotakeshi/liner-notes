#include "net_cock_input.h"
#include "command_word.h"

typedef struct {
    const char *name;
    NetCommand command;
} CommandName;
/* Exact names win; historic shortcuts win over ordered prefix fallback. */
static const CommandName commands[] = {
    {"OFF", NC_OFF},         {"BREAD", NC_BREAD},     {"BWRITE", NC_BWRITE}, {"BATCH", NC_BATCH},
    {"BSET", NC_BSET},       {"RALL", NC_RALL},       {"RNALL", NC_RNALL},   {"IDLIST", NC_IDLIST},
    {"UREAD", NC_UREAD},     {"UWRITE", NC_UWRITE},   {"USTAT", NC_USTAT},   {"LOG", NC_LOG},
    {"LLIST", NC_LLIST},     {"MODE", NC_MODE},       {"MREAD", NC_MREAD},   {"MWRITE", NC_MWRITE},
    {"MCHECK", NC_MCHECK},   {"MBSET", NC_MBSET},     {"PASS", NC_PASS},     {"PMOVE", NC_PMOVE},
    {"CHAT", NC_CHAT},       {"COFF", NC_COFF},       {"CON", NC_CON},       {"CLS", NC_CLS},
    {"VERSION", NC_VERSION}, {"ACCESS", NC_ACCESS},   {"JOIN", NC_JOIN},     {"NEWMEM", NC_NEWMEM},
    {"EXCOM", NC_EXCOM},     {"TSET", NC_TSET},       {"CSET", NC_CSET},     {"PDS", NC_PDS},
    {"GAMES", NC_GAMES},     {"UI", NC_UI},           {"TOPIC", NC_TOPIC},   {"TALK", NC_TALK},
    {"DRAFT", NC_DRAFT},     {"FIND", NC_FIND},       {"ADMIN", NC_ADMIN},   {"HELP", NC_HELP},
    {"BMAKE", NC_BMAKE},     {"BCHANGE", NC_BCHANGE}, {"BKILL", NC_BKILL},   {"BTITLE", NC_BTITLE},
    {"BUSER", NC_BUSER},     {"MAKEID", NC_MAKEID},   {"GULV", NC_GULV},     {"ULEVEL", NC_ULEVEL},
    {"UTIME", NC_UTIME},     {"UPASS", NC_UPASS},     {"UDLIST", NC_UDLIST}, {"UDEDIT", NC_UDEDIT},
    {"SIGNUP", NC_SIGNUP},   {"AOFF", NC_AOFF},       {"AON", NC_AON},       {"SDTIME", NC_SDTIME},
    {"REPORT", NC_REPORT},   {"MESEDIT", NC_MESEDIT}};
static const CommandName shortcuts[] = {
    {"B", NC_BREAD},  {"BW", NC_BWRITE}, {"BA", NC_BATCH},  {"BS", NC_BSET},   {"RA", NC_RALL},
    {"RN", NC_RNALL}, {"P", NC_PMOVE},   {"E", NC_EXCOM},   {"#", NC_EXCOM},   {"L", NC_LOG},
    {"LL", NC_LLIST}, {"*", NC_LLIST},   {"M", NC_MODE},    {"MW", NC_MWRITE}, {"MC", NC_MCHECK},
    {"MB", NC_MBSET}, {"U", NC_UREAD},   {"UW", NC_UWRITE}, {"I", NC_IDLIST},  {"US", NC_USTAT},
    {"PA", NC_PASS},  {"CL", NC_CLS},    {"C", NC_CHAT},    {"CS", NC_CSET},   {"T", NC_TSET},
    {"A", NC_ACCESS}, {"V", NC_VERSION}, {"O", NC_OFF},     {"?", NC_HELP}};

typedef enum { NAME_DIFFERENT, NAME_PREFIX, NAME_EXACT } NameMatch;

/* Fold ASCII only. Stop at the first difference or the end of the input. */
static NameMatch match_name(const char *input, const char *name) {
    while (*input) {
        if (command_ascii_upper((unsigned char)*input) !=
            command_ascii_upper((unsigned char)*name)) {
            return NAME_DIFFERENT;
        }
        input++;
        name++;
    }
    return *name ? NAME_PREFIX : NAME_EXACT;
}

int net_cock_equal(const char *a, const char *b) {
    return match_name(a, b) == NAME_EXACT;
}

NetInput net_cock_split(char *line) {
    CommandWord token = command_word_split(line);
    return (NetInput){token.word, token.argument};
}

NetCommand net_cock_command(const char *word) {
    if (!*word) {
        return NC_UNKNOWN;
    }
    /* Keep the first ordinary prefix only as a fallback. Later exact names
     * and historic shortcuts still win. Management requires an exact name. */
    NetCommand fallback = NC_UNKNOWN;
    for (unsigned i = 0; i < sizeof(commands) / sizeof(commands[0]); i++) {
        const CommandName *entry = &commands[i];
        NameMatch match = match_name(word, entry->name);
        if (match == NAME_EXACT) {
            return entry->command;
        }
        if (match == NAME_PREFIX && fallback == NC_UNKNOWN && entry->command < NC_BMAKE) {
            fallback = entry->command;
        }
    }
    for (unsigned i = 0; i < sizeof(shortcuts) / sizeof(shortcuts[0]); i++) {
        if (net_cock_equal(word, shortcuts[i].name)) {
            return shortcuts[i].command;
        }
    }
    return fallback;
}

/* Bind each static command array to its own length, with no control flow. */
#define NET_MENU_ITEMS(table) ((NetMenuItems){(table), sizeof(table) / sizeof((table)[0])})

NetMenuItems net_cock_menu_items(NetMenu menu, int authenticated, int administrator) {
    static const NetCommand guest[] = {NC_UREAD, NC_BREAD, NC_CHAT, NC_JOIN, NC_OFF};
    static const NetCommand member[] = {NC_UREAD, NC_BREAD, NC_MREAD, NC_CHAT, NC_JOIN, NC_OFF};
    static const NetCommand admin[] = {NC_UREAD, NC_BREAD, NC_MREAD,  NC_MODE, NC_ADMIN,
                                       NC_CHAT,  NC_JOIN,  NC_REPORT, NC_OFF};
    static const NetCommand user[] = {NC_UREAD, NC_UWRITE, NC_IDLIST, NC_USTAT, NC_MODE, NC_PASS};
    static const NetCommand board[] = {NC_BREAD, NC_BWRITE, NC_BATCH, NC_BSET,
                                       NC_RALL,  NC_RNALL,  NC_PMOVE, NC_EXCOM};
    static const NetCommand mail[] = {NC_MREAD, NC_MWRITE, NC_MCHECK, NC_MBSET};
    static const NetCommand chat[] = {NC_CHAT, NC_LLIST, NC_TSET, NC_CSET, NC_ACCESS};
    static const NetCommand join[] = {NC_JOIN, NC_NEWMEM};

    switch (menu) {
    case NC_MAIN_MENU:
        if (administrator) {
            return NET_MENU_ITEMS(admin);
        }
        if (authenticated) {
            return NET_MENU_ITEMS(member);
        }
        return NET_MENU_ITEMS(guest);
    case NC_USER_MENU:
        return NET_MENU_ITEMS(user);
    case NC_BOARD_MENU:
        return NET_MENU_ITEMS(board);
    case NC_MAIL_MENU:
        return NET_MENU_ITEMS(mail);
    case NC_CHAT_MENU:
        return NET_MENU_ITEMS(chat);
    case NC_REGISTER_MENU:
        return NET_MENU_ITEMS(join);
    default:
        return (NetMenuItems){0};
    }
}

#undef NET_MENU_ITEMS

NetCommand net_cock_menu_command(NetMenu menu, unsigned number, int authenticated,
                                 int administrator) {
    NetMenuItems items = net_cock_menu_items(menu, authenticated, administrator);
    if (!number || number > items.count) {
        return NC_UNKNOWN;
    }
    return items.commands[number - 1];
}

NetMenu net_cock_submenu(NetMenu menu, NetCommand command) {
    if (menu != NC_MAIN_MENU) {
        return menu;
    }
    switch (command) {
    case NC_UREAD:
        return NC_USER_MENU;
    case NC_BREAD:
        return NC_BOARD_MENU;
    case NC_MREAD:
        return NC_MAIL_MENU;
    case NC_CHAT:
        return NC_CHAT_MENU;
    case NC_JOIN:
        return NC_REGISTER_MENU;
    default:
        return menu;
    }
}
