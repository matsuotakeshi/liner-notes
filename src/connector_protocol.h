#ifndef LINER_CONNECTOR_PROTOCOL_H
#define LINER_CONNECTOR_PROTOCOL_H
#include <stddef.h>
#include <stdint.h>
#include "registration_receipt.h"

/** @file
 * @brief Connector framing, linked-board request syntax and protocol 1 state replies.
 *
 * Recognizing a token grants no authority. The caller checks the session and
 * board access. These adapters do not verify signatures or update storage.
 */

/** Wire lengths exclude any C string terminator. */
enum { CONNECTOR_MARKER_BYTES = 64 /**< Negotiated marker length in bytes. */ };

/** Envelope recognized before dispatch to the session or a block reader. */
typedef enum {
    CONNECTOR_NONE,      /**< No matching envelope. */
    CONNECTOR_OPEN,      /**< Proposed marker. */
    CONNECTOR_SYNC,      /**< State request with a nonce. */
    CONNECTOR_LITERAL,   /**< Request to treat the following input as literal text. */
    CONNECTOR_BLOCK,     /**< File operation block header. */
    CONNECTOR_LINKBLOCK, /**< Linked-board operation block header. */
    CONNECTOR_DATA,      /**< Part of a pending block. */
    CONNECTOR_TRANSFER,  /**< Mail transfer request. */
    CONNECTOR_VIEW,      /**< Read-only Web request. */
    CONNECTOR_UPDATE     /**< Web update request. */
} ConnectorEnvelopeKind;

/** Borrowed slice of a connector line. */
typedef struct {
    ConnectorEnvelopeKind kind; /**< Recognized envelope type. */
    const char *payload;        /**< Slice within the input, or NULL for LITERAL and NONE. */
    size_t size;                /**< Payload bytes, possibly including embedded zero bytes. */
} ConnectorEnvelope;

/**
 * @brief Recognize one envelope without reading past the supplied bytes.
 * @param[in] line Readable input retained unchanged while using the result.
 * @param[in] size Input length in bytes. No terminator is required.
 * @param[in] token NUL-terminated 64-byte marker, or NULL or empty to recognize only OPEN.
 * @return Borrowed envelope or CONNECTOR_NONE on mismatch. The slice need not end in NUL.
 */
ConnectorEnvelope connector_envelope(const char *line, size_t size, const char *token);

/** Parsed fields for one linked-board request. The caller stores the body separately. */
typedef struct {
    char action;        /**< Operation code from the verb or LINKAPPLY action. */
    uint32_t cursor,    /**< Cursor supplied by the link command. */
        parent;         /**< Submitted parent number, zero if absent. */
    uint64_t timestamp; /**< Time supplied with LINKAPPLY. */
    char origin[65],    /**< Origin identifier for lookup or application. */
        article[65],    /**< Article identifier for lookup or application. */
        author[33],     /**< Decoded author name. */
        title[81];      /**< Decoded single-line title. */
} LinkWireRequest;

/**
 * @brief Recognize a link verb and its space separator without checking arguments.
 * @param[in] line NUL-terminated command line.
 * @return One for a recognized link prefix, zero otherwise.
 */
int link_wire_command(const char *line);

/**
 * @brief Identify the only link operation accepted inside a block.
 * @param[in] line NUL-terminated command line.
 * @return One for LINKAPPLY followed by a space, zero otherwise.
 */
int link_wire_block_command(const char *line);

/**
 * @brief Parse a link request without copying a large body onto the stack.
 * @param[in,out] line Writable NUL-terminated request. LINKAPPLY splits it in place.
 * @param[out] q Parsed metadata, cleared on failure.
 * @param[out] output Separate caller-owned body buffer. Empty on failure if capacity permits.
 * @param[in] capacity Body buffer bytes including space for the terminating NUL.
 * @return One on success, zero on invalid input, insufficient space or decode failure.
 */
int link_wire_parse(char *line, LinkWireRequest *q, char *output, size_t capacity);

/** Read-only session snapshot for one connection. Flags describe state and grant no access. */
typedef struct {
    unsigned long connection;                /**< Connection number. */
    unsigned user,                           /**< Current member number. */
        board,                               /**< Selected board. */
        article,                             /**< Current article. */
        level,                               /**< Member level. */
        editor_kind,                         /**< Pending editor operation. */
        mail_current,                        /**< Current mail number. */
        confirmation,                        /**< Pending mail deletion identifier. */
        input_limit;                         /**< Configured input limit. */
    const RegistrationReceipt *registration; /**< NULL omits registration fields. */
    int automatic_id,                        /**< Station assigns login IDs. */
        registration_closed,                 /**< Registration is closed. */
        detailed;                            /**< Detailed application form is enabled. */
    const char *username; /**< Borrowed validated BBS login name or an empty string. */
    int admin,            /**< Administrator status. */
        sigop,            /**< Board operator status. */
        editing,          /**< Editor active. */
        secret,           /**< Secret input expected. */
        password_mode,    /**< Current password prompt mode. */
        mail,             /**< Mail mode. */
        chat,             /**< Chat active. */
        talk,             /**< Private talk active. */
        pager,            /**< Page pending. */
        gather,           /**< Gather mode. */
        input,            /**< Active input prompt selected by the caller. */
        binary,           /**< Binary mode. */
        door,             /**< Door active. */
        members,          /**< Member mode. */
        feature_mail,     /**< Mail available at this station. */
        feature_chat,     /**< Chat available at this station. */
        feature_vault;    /**< Vault available at this station. */
} ConnectorState;

/**
 * @brief Format a complete protocol 1 STATE line without consuming the registration receipt.
 * @param[in] q Session snapshot with borrowed fields valid throughout the call.
 * @param[in] nonce Validated 32-byte lowercase hexadecimal SYNC nonce.
 * @param[out] out Caller-owned reply buffer, empty on failure if capacity is nonzero.
 * @param[in] capacity Buffer bytes including CRLF and the terminating NUL.
 * @return One on success, zero for an invalid receipt or insufficient space.
 */
int connector_state_format(const ConnectorState *q, const char *nonce, char *out, size_t capacity);
#endif
