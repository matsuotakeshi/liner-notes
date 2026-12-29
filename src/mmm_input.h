#ifndef LINER_MMM_INPUT_H
#define LINER_MMM_INPUT_H
#include <stddef.h>
#include <stdint.h>
#include "app_limits.h"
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

/** The same key can select an index row or start a response number. */
typedef enum {
    MMM_READ_IGNORE,
    MMM_READ_QUIT,
    MMM_READ_HELP,
    MMM_READ_POST,
    MMM_READ_NOTE,
    MMM_READ_UNREAD,
    MMM_READ_UNREAD_ALL,
    MMM_READ_REFRESH,
    MMM_READ_BASE,
    MMM_READ_NEXT,
    MMM_READ_PREVIOUS,
    MMM_READ_LAST,
    MMM_READ_NUMBER,
    MMM_READ_FIND,
    MMM_READ_REPEAT,
    MMM_READ_FIND_RESPONSE,
    MMM_READ_REPEAT_RESPONSE,
    MMM_READ_PARENT,
    MMM_READ_SAVE,
    MMM_READ_INDEX,
    MMM_READ_NEXT_NOTE,
    MMM_READ_PREVIOUS_NOTE,
    MMM_READ_TITLES
} MmmReadAction;

typedef struct {
    MmmReadAction action;
    unsigned digit; /**< One-based digit for MMM_READ_NUMBER, otherwise zero. */
} MmmReadKey;

/**
 * @brief Decode an index or article key without changing the reader state.
 * @param ch One byte delivered by the terminal key handler.
 * @param index Nonzero for an index, zero for an open article.
 * @return The requested action. The adapter checks row availability and MASH-only actions.
 */
MmmReadKey mmm_read_key(unsigned char ch, int index);

typedef enum {
    MMM_STREAM_IGNORE,
    MMM_STREAM_PAUSE,
    MMM_STREAM_RESUME,
    MMM_STREAM_QUIT
} MmmStreamAction;

/**
 * @brief Decode one continuous reading key without changing the session.
 * @param ch One byte from the terminal.
 * @param ktbbs Nonzero for the KTBBS continuation question, zero for MMM or MASH.
 * @param continuous Nonzero while playback is running.
 * @param paused Nonzero while awaiting a continuation command.
 * @return A playback action. A pause takes precedence over a continuation command.
 */
MmmStreamAction mmm_stream_key(unsigned char ch, int ktbbs, int continuous, int paused);

/** The shared LN prefix has a separate vocabulary in each service. */
typedef enum { MMM_LN_NONE, MMM_LN_MAIN, MMM_LN_MAIL, MMM_LN_FILES } MmmExtensionArea;
typedef enum {
    MMM_LN_UNMATCHED,
    MMM_LN_INVALID,
    MMM_LN_MENU,
    MMM_LN_MAIL_COMMAND,
    MMM_LN_FILE_COMMAND,
    MMM_LN_SIGNATURE,
    MMM_LN_PROFILE,
    MMM_LN_TALK,
    MMM_LN_GAMES,
    MMM_LN_MANAGE,
    MMM_LN_ONLINE,
    MMM_LN_CALL,
    MMM_LN_RECEIVE_ON,
    MMM_LN_RECEIVE_OFF
} MmmExtensionAction;
typedef struct {
    MmmExtensionAction action;
    char *verb, *argument;
} MmmExtension;

/**
 * @brief Recognize LN syntax only. The session still enforces roles and feature switches.
 * @param line Writable NUL-terminated input. Only ASCII spaces separate fields.
 * @param area Active grammar, or MMM_LN_NONE to leave the line untouched.
 * @return UNMATCHED preserves the input for the adapter. Other results consume the
 *         line and borrow the lowercase verb and case-preserving argument from it.
 */
MmmExtension mmm_extension_parse(char *line, MmmExtensionArea area);

/**
 * @brief Split at the first space or tab and lowercase only the verb in ASCII.
 * @param line Writable NUL-terminated line. Leading separators mean an empty verb.
 * @return Borrowed remainder after the separators, possibly the final NUL.
 */
char *mmm_split_verb(char *line);

/** Same split and borrowing rules as mmm_split_verb. Uppercase the profile
 * key in place, preserving the case and whitespace of the value. */
char *mmm_split_profile_field(char *line);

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
/** Parse a positive board ID with at most one leading '#'. The same
 * prefix and output rules as mmm_number apply after removing that marker. */
int mmm_board_number(const char *text, uint32_t *out);
/** Accept an omitted number with the caller's default. Nonempty input must
 * satisfy mmm_number, including its output contract on a trailing suffix. */
int mmm_number_or(const char *text, uint32_t fallback, uint32_t *out);

enum { MMM_PFILE_MAX = 10240 };

typedef enum {
    MMM_PFILE_INVALID,
    MMM_PFILE_USAGE,
    MMM_PFILE_RECEIVE_TEXT,
    MMM_PFILE_RECEIVE_BINARY,
    MMM_PFILE_SEND_BINARY,
    MMM_PFILE_CLEAR,
    MMM_PFILE_SHOW,
    MMM_PFILE_EDIT
} MmmPfileAction;

typedef struct {
    MmmPfileAction action;
    const char *bytes;
} MmmPfileInput;

/** Parse an MMM or MASH option exactly. Only text receipt borrows a size argument
 * from arg (empty if omitted). Its validation depends on the selected protocol. */
MmmPfileInput mmm_pfile_parse(const char *arg);

typedef enum {
    MMM_PFILE_SIZE_OK,
    MMM_PFILE_SIZE_REQUIRED, /**< Missing size or a final digit beyond the limit. */
    MMM_PFILE_SIZE_INVALID   /**< Bad syntax or more digits after an oversized value. */
} MmmPfileSize;

/**
 * @brief Parse the exact byte count for a personal XMODEM transfer.
 * @param text Borrowed NUL-terminated argument, empty if omitted.
 * @param[out] out Receives the count only on success. Zero is valid.
 * @return Parse result distinguishing the size hint from a command error.
 */
MmmPfileSize mmm_pfile_size(const char *text, uint32_t *out);

typedef enum {
    MMM_FIELD_NUMBER,   /**< Plain positive decimal. */
    MMM_FIELD_BOARD,    /**< Board number with an optional leading #. */
    MMM_FIELD_MASH_WIRE /**< MASH destination, at most ten digits including leading zeroes. */
} MmmNumberField;

/**
 * @brief Read a numeric command field without modifying the input.
 * @param text Borrowed NUL-terminated text starting at the field.
 * @param field Number syntax of this command.
 * @param[out] number Receives the positive value only after the whole field is accepted.
 * @return Remaining input after spaces and tabs (possibly empty), or NULL on error.
 */
const char *mmm_number_tail(const char *text, MmmNumberField field, uint32_t *number);

typedef enum {
    MMM_MAIL_UNMATCHED, /**< The calling UI may handle this line. */
    MMM_MAIL_INVALID,   /**< Recognized command requiring an argument error. */
    MMM_MAIL_FILES,
    MMM_MAIL_READ,
    MMM_MAIL_REPLY,
    MMM_MAIL_SAVE,
    MMM_MAIL_GET,
    MMM_MAIL_GET_ALL,
    MMM_MAIL_DELETE,
    MMM_MAIL_KILL
} MmmMailAction;

typedef struct {
    MmmMailAction action;
    uint32_t number; /**< Mail or attachment ID, or optional files cursor. */
} MmmMailNumber;

/**
 * @brief Decode the numbered mail commands shared by the MMM family.
 * @param verb Borrowed command token or decimal shortcut from the active UI.
 * @param argument Borrowed remainder, including any confirmation, without case folding.
 * @return A numbered action or an error disposition with no usable number.
 */
MmmMailNumber mmm_mail_number(const char *verb, const char *argument);

/** Check the byte limit and reject ASCII control characters in a borrowed string. */
int mmm_ui_text_valid(const char *text, size_t limit);

enum {
    MMM_FILE_PATH_MAX = VAULT_CATEGORY_BYTES,
    MMM_FILE_FILTER_MAX = 80,
    /* A single-file put may include name and size in this same argument. */
    MMM_FILE_UPLOAD_MAX = 240
};

/** Validate one borrowed filer field before joining it with '|'.
 * The caller decides whether an empty value is allowed at this prompt. */
int mmm_filer_field_valid(const char *value, size_t limit);

typedef enum {
    MMM_FILE_UNMATCHED,
    MMM_FILE_CD,
    MMM_FILE_LIST,
    MMM_FILE_DIRS,
    MMM_FILE_MORE,
    MMM_FILE_FIND,
    MMM_FILE_TEXT,
    MMM_FILE_INFO,
    MMM_FILE_ADD,
    MMM_FILE_GET,
    MMM_FILE_UNLOCK,
    MMM_FILE_PUT,
    MMM_FILE_RESUME,
    MMM_FILE_PUT_BATCH,
    MMM_FILE_BATCH,
    MMM_FILE_CLEAR
} MmmFileAction;

typedef struct {
    MmmFileAction action;
    uint32_t id; /**< Positive for text, info, add and get. Zero otherwise. */
} MmmFileInput;

/**
 * @brief Decode shared filer syntax without changing the selection or starting a transfer.
 * @param verb Borrowed command token supplied by the active UI.
 * @param argument Borrowed remainder with the original case.
 * @param single_file Nonzero when put accepts name, byte count and description separated by '|'.
 * @return An action or UNMATCHED for the calling UI. Directory entry checks its own path
 *         so even an invalid cd is consumed there. The session checks for a next page.
 */
MmmFileInput mmm_filer_parse(const char *verb, const char *argument, int single_file);

/* range defaults to every line. An empty left/right endpoint also means
 * the beginning/end. The caller decides whether complement is permitted. */
int mmm_range(const char *text, uint32_t lines, uint32_t *first, uint32_t *last, int *complement,
              const char **tail);

typedef enum {
    MMM_EDIT_HELP,
    MMM_EDIT_INPUT,
    MMM_EDIT_LIST,
    MMM_EDIT_DELETE,
    MMM_EDIT_REPLACE
} MmmEditAction;

typedef struct {
    MmmEditAction action;
    int numbered;
    uint32_t first, last;
    int complement;
    const char *needle, *replacement;
} MmmEditInput;

/**
 * @brief Decode one MMM line editing command after document inspection.
 * @param text Writable command. A valid replacement splits its two arguments in place.
 * @param lines Current document line count, bounded by the editor body limit.
 * @param[in,out] insert_at Append or insertion position. A positive insertion prefix is
 *        retained even if a suffix or the document bound makes the command invalid.
 * @return Action and borrowed text valid until text changes. HELP never requests an edit.
 */
MmmEditInput mmm_edit_parse(char *text, uint32_t lines, uint32_t *insert_at);

typedef enum { MMM_OPEN_INDEX, MMM_OPEN_ARTICLE, MMM_OPEN_NEW, MMM_OPEN_NEW_OR_INDEX } MmmOpenMode;
typedef struct {
    MmmOpenMode mode;
    uint32_t article;
    const char *board;
    int continuous, all;
} MmmOpen;
int mmm_open_parse(char *, MmmOpen *);
/* Accept only the exact MASH news options. The board label has static lifetime. */
int mash_news_open(const char *argument, MmmOpen *out);

enum { MASH_SEQUENCE_BYTES = 10 };
/* Copy the bounded sets argument, trimming trailing spaces only after the size check. */
int mash_sequence_argument(const char *argument, char out[MASH_SEQUENCE_BYTES + 1]);
int mmm_scanlist_parse(char *, MmmScanTargets *);
/** Parse the trimmed MMM scanlist argument in place. A successful empty
 * selection means reset. Ignore output on failure.
 */
int mmm_scanlist_update(char *argument, MmmScanTargets *out);
#endif
