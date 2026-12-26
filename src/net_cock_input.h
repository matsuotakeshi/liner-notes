#ifndef LINER_NET_COCK_INPUT_H
#define LINER_NET_COCK_INPUT_H
#include <stdint.h>

typedef enum {
    NC_UNKNOWN,
    NC_OFF,
    NC_BREAD,
    NC_BWRITE,
    NC_BATCH,
    NC_BSET,
    NC_RALL,
    NC_RNALL,
    NC_IDLIST,
    NC_UREAD,
    NC_UWRITE,
    NC_USTAT,
    NC_LOG,
    NC_LLIST,
    NC_MODE,
    NC_MREAD,
    NC_MWRITE,
    NC_MCHECK,
    NC_MBSET,
    NC_PASS,
    NC_PMOVE,
    NC_CHAT,
    NC_COFF,
    NC_CON,
    NC_CLS,
    NC_VERSION,
    NC_ACCESS,
    NC_JOIN,
    NC_NEWMEM,
    NC_EXCOM,
    NC_TSET,
    NC_CSET,
    NC_PDS,
    NC_GAMES,
    NC_UI,
    NC_TOPIC,
    NC_TALK,
    NC_DRAFT,
    NC_FIND,
    NC_ADMIN,
    NC_HELP,
    NC_BMAKE,
    NC_BCHANGE,
    NC_BKILL,
    NC_BTITLE,
    NC_BUSER,
    NC_MAKEID,
    NC_GULV,
    NC_ULEVEL,
    NC_UTIME,
    NC_UPASS,
    NC_UDLIST,
    NC_UDEDIT,
    NC_SIGNUP,
    NC_AOFF,
    NC_AON,
    NC_SDTIME,
    NC_REPORT,
    NC_MESEDIT
} NetCommand;
typedef struct {
    char *word, *argument;
} NetInput;
typedef enum {
    NC_MAIN_MENU,
    NC_USER_MENU,
    NC_BOARD_MENU,
    NC_MAIL_MENU,
    NC_CHAT_MENU,
    NC_REGISTER_MENU
} NetMenu;

/** One-based menu numbers correspond to zero-based offsets in this view. */
typedef struct {
    const NetCommand *commands;
    unsigned count;
} NetMenuItems;

/**
 * @brief Select one immutable command order for input and display.
 * @param menu Current numbered menu.
 * @param authenticated Select the member main menu instead of guest numbering.
 * @param administrator Select administrator numbering before the member check.
 * @return Borrowed static commands, or an empty view for an unknown menu.
 *         These numbers grant no permissions.
 */
NetMenuItems net_cock_menu_items(NetMenu menu, int authenticated, int administrator);
/** Look up a one-based selection. Zero and out-of-range numbers return NC_UNKNOWN. */
NetCommand net_cock_menu_command(NetMenu menu, unsigned number, int authenticated,
                                 int administrator);
/** Resolve a numbered command only. Stay on the same menu for direct actions. */
NetMenu net_cock_submenu(NetMenu menu, NetCommand command);

/** Split in place. Both fields borrow the caller's writable line. */
NetInput net_cock_split(char *line);
/** Prefer a full name, then an exact shortcut, then the first allowed prefix. */
NetCommand net_cock_command(const char *word);
/** Compare complete NUL-terminated words with ASCII case folding. */
int net_cock_equal(const char *a, const char *b);
#endif
