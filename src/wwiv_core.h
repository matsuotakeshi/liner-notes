#ifndef LINER_WWIV_CORE_H
#define LINER_WWIV_CORE_H
#define BOARD_WWIV '\x17'
/* Internal operations used by the WWIV presentation. */
typedef enum {
    WWIV_SCANLIST_GET,
    WWIV_SCANLIST_SAVE,
    WWIV_MENU_GET,
    WWIV_MENU_SET,
    WWIV_FILE_DATE_GET,
    WWIV_FILE_DATE_SET,
    WWIV_TITLES
} WwivCoreAction;
#endif
