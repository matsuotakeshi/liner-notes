#ifndef LINER_SESSION_VAULT_INPUT_H
#define LINER_SESSION_VAULT_INPUT_H

typedef enum {
    VAULT_OPTIONAL_NUMBER,
    VAULT_NUMBER,
    VAULT_CONFIRM,
    VAULT_DESCRIPTION,
    VAULT_TEXT,
    VAULT_NUMBER_TEXT,
    VAULT_METADATA
} VaultArguments;

typedef struct {
    int action;
    VaultArguments arguments;
    int display;
    const char *argument;
} RtbbsVaultInput;

/**
 * @brief Recognize an exact RTBBS vault verb without parsing the payload.
 * @param line Borrowed command line, unchanged on return.
 * @param input Receives the action, syntax, reply mode and borrowed suffix.
 *              Only optional cursors can omit the separator (NULL suffix).
 *              A trailing space gives an empty string.
 * @return 1 on match, 0 with input unchanged otherwise. VAULT_METADATA
 *         belongs to the earlier extended command handler.
 */
int session_vault_input(const char *line, RtbbsVaultInput *input);

#endif
