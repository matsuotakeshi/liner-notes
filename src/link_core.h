#ifndef LINK_CORE_H
#define LINK_CORE_H
#include <stdint.h>
#include <stddef.h>

/**
 * @file
 * @brief Trusted operations on the serialized board worker.
 * The caller authenticates peers and verifies signatures separately. Keep
 * borrowed strings and grants alive through the call. Output storage must
 * be separate from inputs. Only LINK_OK publishes a result.
 */

/** @brief Credentials supplied by the authenticated session. */
typedef struct {
    uint32_t user;          /**< Local link account. */
    uint32_t epoch;         /**< Session generation for revocation checks. */
    const uint32_t *grants; /**< Borrowed board grants for the policy context. */
} LinkActor;

/** @brief Admission, mapping and article journal outcomes. */
typedef enum {
    LINK_OK,
    LINK_DENIED,
    LINK_REVOKED,
    LINK_BOARD_STORAGE,
    LINK_EXTRAS_STORAGE,
    LINK_MEMBER_STORAGE,
    LINK_STORAGE,
    LINK_IDENTITY,
    LINK_POSTING_DENIED,
    LINK_REVISION,
    LINK_PREDECESSOR,
    LINK_ACTION,
    LINK_UNAVAILABLE,
    LINK_TITLE,
    LINK_CONFLICT,
    LINK_PARENT,
    LINK_POST_LOGIN,
    LINK_POST_VERSION,
    LINK_POST_STORAGE,
    LINK_POST_PARENT,
    LINK_POST_BODY,
    LINK_POST_FULL,
    LINK_POST_DRAFT,
    LINK_POST_CAPACITY,
    LINK_POST_UNCERTAIN
} LinkOutcome;

/** @brief Visibility of a local article in synchronization results. */
typedef enum { LINK_LIVE, LINK_HIDDEN, LINK_WITHDRAWN } LinkState;

/** @brief An owned synchronization record. Use the title as a C string. */
typedef struct {
    uint32_t id;       /**< Local article number. */
    uint32_t parent;   /**< Local parent or zero for a root. */
    uint32_t revision; /**< Zero without a completed mapping. */
    uint64_t created;  /**< Article creation time in seconds. */
    LinkState state;   /**< Determines whether a title and body may be returned. */
    char author[33];   /**< Author stored on the local board. */
    char title[81];    /**< Empty string for hidden and withdrawn articles. */
    char origin[65];   /**< Remote origin or a single dash without a mapping. */
    char key[65];      /**< Remote article key or a single dash without a mapping. */
} LinkItem;

/** @brief One metadata row, one snapshot, or up to 32 metadata rows. */
typedef enum { LINK_METADATA, LINK_SNAPSHOT, LINK_BATCH } LinkQuery;

/** @brief A full page requires a further scan to establish end of input. */
typedef struct {
    unsigned count;     /**< Number of initialized items. */
    int end;            /**< Set only when the scan encountered the end. */
    size_t body_size;   /**< Snapshot bytes excluding NUL, zero for metadata. */
    LinkItem items[32]; /**< Local IDs in increasing order. */
} LinkPage;

/** @brief Local identity and revision for one remote article. */
typedef struct {
    uint32_t id;       /**< Zero when no mapping exists. */
    uint32_t revision; /**< Last mapped revision. */
} LinkReference;

/** @brief Borrowed event with the parent already translated to a local ID. */
typedef struct {
    uint32_t board;     /**< Destination board. */
    uint32_t revision;  /**< Positive revision within the content ID limit. */
    uint32_t parent;    /**< Zero for a root. */
    uint64_t created;   /**< Origin creation time in seconds. */
    char kind;          /**< P post, T title, D withdraw, C checkpoint, W tombstone. */
    const char *origin; /**< Origin identifier, 64 lowercase hexadecimal digits. */
    const char *key;    /**< Article identifier, 64 lowercase hexadecimal digits. */
    const char *author; /**< Source name used to form the local alias. */
    const char *title;  /**< Nonempty for a new post, title change or checkpoint. */
    const char *body;   /**< NUL-terminated content, including any line breaks. */
} LinkEvent;

/** @brief Published only on successful application or replay. */
typedef struct {
    LinkReference reference; /**< Current mapping, possibly newer than the input. */
    int created;             /**< Nonzero only for a new local article. */
} LinkApplied;

/**
 * @brief Scan local IDs, retaining synchronization metadata for unavailable articles.
 * @param[in] actor Session identity and board grants.
 * @param[in] board Local board enabled for this account.
 * @param[in] query Metadata, snapshot or batch selection.
 * @param[in] start Inclusive local ID, with zero starting at one.
 * @param[out] out Required page, cleared on failure.
 * @param[out] body Separate buffer required for a live snapshot. Cleared on entry
 *                  and on failure. Hidden and withdrawn items never fetch a body.
 * @param[in] capacity Writable body bytes including space for the terminator.
 * @return LINK_OK even for an empty final page. A failed read or insufficient
 *         live snapshot buffer marks storage failed and returns LINK_STORAGE.
 */
LinkOutcome link_core_scan(const LinkActor *actor, uint32_t board, LinkQuery query, uint32_t start,
                           LinkPage *out, char *body, size_t capacity);

/**
 * @brief Resolve a remote identity after checking board access.
 * @param[in] actor Session identity and board grants.
 * @param[in] board Local synchronization board.
 * @param[in] origin Origin identifier, 64 lowercase hexadecimal digits.
 * @param[in] key Article identifier, 64 lowercase hexadecimal digits.
 * @param[out] out Required reference, zero on failure or when absent.
 * @return LINK_OK for a completed or absent mapping. A pending mapping or
 *         failed read returns LINK_STORAGE.
 */
LinkOutcome link_core_lookup(const LinkActor *actor, uint32_t board, const char *origin,
                             const char *key, LinkReference *out);

/**
 * @brief Apply a successor or return the current mapping for an older or equal revision.
 * @param[in] actor Session identity. Replays still require posting permission.
 * @param[in] input Event with borrowed strings valid until return.
 * @param[out] out Required result, cleared on failure.
 * @return LINK_OK on replay or after intent recovery. LINK_STORAGE can follow
 *         a durable write. An empty result does not imply rollback.
 */
LinkOutcome link_core_apply(const LinkActor *actor, const LinkEvent *input, LinkApplied *out);
#endif
