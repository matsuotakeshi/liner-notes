#ifndef LINER_SESSION_VAULT_INPUT_H
#define LINER_SESSION_VAULT_INPUT_H

/* Keep service, extended and ordinary vault handlers in dispatch order. */
typedef enum {
    RT_VAULT_SERVICE,
    RT_VAULT_NAVIGATION,
    RT_VAULT_PASSWORD,
    RT_VAULT_OPTIONS,
    RT_VAULT_METADATA,
    RT_VAULT_COMMAND
} RtbbsVaultRoute;

typedef enum {
    VAULT_OPTIONAL_PATH,
    VAULT_OPTIONAL_NUMBER,
    VAULT_OPTIONAL_REPORT,
    VAULT_NUMBER,
    VAULT_CONFIRM,
    VAULT_DESCRIPTION,
    VAULT_TEXT,
    VAULT_NUMBER_TEXT,
    VAULT_OPTION_FIELDS,
    VAULT_METADATA_FIELDS,
    VAULT_EXTENDED_ARGUMENT
} VaultArguments;

typedef struct {
    int action;
    VaultArguments arguments;
    int display;
    const char *argument;
} RtbbsVaultInput;

/**
 * @brief Recognize an exact RTBBS vault verb without parsing the payload.
 * @param route Current dispatch position.
 * @param line Borrowed command line, unchanged on return.
 * @param input Receives the action, syntax, reply mode and borrowed suffix.
 *              Paths, cursors and report filters may allow omission.
 *              An omitted separator gives NULL, a trailing space an empty string.
 * @return 1 on match at this position, 0 with input unchanged otherwise.
 */
int session_vault_input(RtbbsVaultRoute route, const char *line, RtbbsVaultInput *input);

#endif
