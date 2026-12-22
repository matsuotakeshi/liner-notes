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
/** @brief Grammar for the current screen, selected by the session adapter. */
typedef enum {
    MMM_INPUT_GUEST,  /**< No member commands or numbered shortcuts. */
    MMM_INPUT_MEMBER, /**< Numbers select rows or use the MASH menu. */
    MMM_INPUT_MAIN    /**< Member main screen using the MMM numbering. */
} MmmInputMode;

/**
 * @brief Split at the first space or tab and lowercase only the verb in ASCII.
 * @param line Writable NUL-terminated line. Leading separators mean an empty verb.
 * @return Borrowed remainder after the separators, possibly the final NUL.
 */
char *mmm_split_verb(char *line);

/**
 * @brief Parse a shared MMM command without executing it.
 * @param line Writable NUL-terminated text, trimmed and split in place.
 * @param mode Current grammar. Only MMM_INPUT_MAIN maps numbers 1 through 7.
 * @return Command with a borrowed argument, or a selection for the current screen.
 */
MmmInput mmm_parse(char *line, MmmInputMode mode);
/**
 * @brief Check whether the entire input is a positive 32-bit decimal.
 * @param text Borrowed NUL-terminated input.
 * @param[out] out Receives any valid positive prefix even if trailing text is rejected.
 * @return 1 for a complete number, 0 otherwise.
 */
int mmm_number(const char *text, uint32_t *out);

typedef enum {
    MMM_FIELD_NUMBER,    /**< Plain positive decimal. */
    MMM_FIELD_BOARD,     /**< Board number with an optional leading #. */
    MMM_FIELD_MASH_WIRE  /**< MASH destination, at most ten digits including leading zeroes. */
} MmmNumberField;

/**
 * @brief Read a numeric command field without modifying the input.
 * @param text Borrowed NUL-terminated text starting at the field.
 * @param field Number syntax of this command.
 * @param[out] number Receives the positive value only after the whole field is accepted.
 * @return Remaining input after spaces and tabs (possibly empty), or NULL on error.
 */
const char *mmm_number_tail(const char *text, MmmNumberField field, uint32_t *number);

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
