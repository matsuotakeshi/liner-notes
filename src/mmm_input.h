#ifndef LINER_MMM_INPUT_H
#define LINER_MMM_INPUT_H
#include <stdint.h>
#include "mmm_notes.h"

typedef enum {
    MMM_UNKNOWN,
    MMM_AMBIGUOUS,
    MMM_MENU,
    MMM_NUMBER,
    MMM_HOME,
    MMM_UP,
    MMM_HELP,
    MMM_LOGIN,
    MMM_REGISTER,
    MMM_LOGOUT,
    MMM_OFF,
    MMM_NOTES,
    MMM_GO,
    MMM_OPEN,
    MMM_POST,
    MMM_UI,
    MMM_MAIL,
    MMM_FILER,
    MMM_CHAT,
    MMM_TERM,
    MMM_PROFILE,
    MMM_GAMES,
    MMM_NEW,
    MMM_SEQUENCER,
    MMM_SCANLIST,
    MMM_BOARDLABEL,
    MMM_DRAFT,
    MMM_RETITLE,
    MMM_WITHDRAW,
    MMM_MANAGE,
    MMM_PFILE,
    MMM_SIGNATURE,
    MMM_TALK
} MmmCommand;
typedef struct {
    MmmCommand command;
    char *argument;
    uint32_t number;
    int usage;
} MmmInput;

typedef enum {
    MASH_UNKNOWN,
    MASH_BBS,
    MASH_SETUP,
    MASH_PROFILES,
    MASH_MY_PROFILE,
    MASH_WHO,
    MASH_MAP,
    MASH_MANUAL,
    MASH_COMMANDS,
    MASH_OTHERS,
    MASH_NEWS,
    MASH_SEQUENCER,
    MASH_BYE,
    MASH_WIRE,
    MASH_SYSOP,
    MASH_VERSION,
    MASH_CHAT
} MashCommand;
typedef struct {
    MashCommand command;
    const char *argument;
} MashInput;

MashInput mash_parse(const char *);
const char *mash_menu_command(int others, uint32_t number);
MmmInput mmm_parse(char *line, int authenticated);
/**
 * @brief Check whether the entire input is a positive 32-bit decimal.
 * @param text Borrowed NUL-terminated input.
 * @param[out] out Receives any valid positive prefix even if trailing text is rejected.
 * @return 1 for a complete number, 0 otherwise.
 */
int mmm_number(const char *text, uint32_t *out);
/* range defaults to every line. An empty left/right endpoint also means
 * the beginning/end. The caller decides whether complement is permitted. */
int mmm_range(const char *text, uint32_t lines, uint32_t *first, uint32_t *last, int *complement,
              const char **tail);
typedef enum { MMM_OPEN_INDEX, MMM_OPEN_ARTICLE, MMM_OPEN_NEW, MMM_OPEN_NEW_OR_INDEX } MmmOpenMode;
typedef struct {
    MmmOpenMode mode;
    uint32_t article;
    const char *board;
    int continuous, all;
} MmmOpen;
int mmm_open_parse(char *, MmmOpen *);
int mmm_scanlist_parse(char *, MmmScanTargets *);
#endif
