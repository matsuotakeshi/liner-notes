#ifndef LINER_DOOR_CORE_H
#define LINER_DOOR_CORE_H
#include <stddef.h>
#include <stdint.h>

/**
 * @file
 * @brief Door catalog validation, filtered listings and admission checks.
 *
 * Only the startup loader may change a catalog. Readers must stop using
 * borrowed entries before it is cleared or replaced. Never expose launch
 * paths to UI clients. Use DoorListing for transport and display.
 */

/** Maximum number of games in one catalog. */
#define DOOR_CATALOG_LIMIT 32
/** Input buffer capacity in bytes, including the terminating NUL. */
#define DOOR_CONFIG_LINE_SIZE 4096
/** A dedicated route requires the explicit route option, even for game 26. */
typedef enum { DOOR_ROUTE_LEGACY, DOOR_ROUTE_AREAPC88 } DoorRoute;
/** Only this game number may request the dedicated AREA-PC88 route. */
#define DOOR_AREAPC88_ID 26u

/** @brief Administrator-owned launch specification. */
typedef struct {
    unsigned id;      /**< Unique catalog number. */
    unsigned level;   /**< Minimum member level. */
    unsigned seconds; /**< Session time limit in seconds. */
    unsigned slots;   /**< Maximum simultaneous sessions, zero for unmanaged entries. */
    unsigned drop;    /**< Nonzero to request DORINFO1.DEF. */
    DoorRoute route;  /**< Catalog route, independent of general Door isolation settings. */
    char exe[1024];   /**< Executable path or the dedicated route marker. */
    char dir[1024];   /**< Working directory or the dedicated route marker. */
    char title[161];  /**< Display title. */
} DoorSpec;

/** @brief Startup configuration in registration order. */
typedef struct {
    DoorSpec games[DOOR_CATALOG_LIMIT]; /**< Owned entries. */
    unsigned count;                     /**< Number of accepted games. */
} DoorCatalog;

/** @brief Public metadata for one visible game. */
typedef struct {
    unsigned id;      /**< Catalog number. */
    unsigned seconds; /**< Time limit in seconds. */
    char title[161];  /**< Copy of the display title. */
} DoorSummary;

/** @brief Filtered copy independent of catalog storage. */
typedef struct {
    DoorSummary games[DOOR_CATALOG_LIMIT]; /**< Visible entries in catalog order. */
    unsigned count;                        /**< Number of populated summaries. */
} DoorListing;

/** @brief Internal outcome used by launch adapters. */
typedef enum {
    DOOR_REQUEST_NONE,
    DOOR_REQUEST_UNKNOWN,
    DOOR_REQUEST_DENIED,
    DOOR_REQUEST_FULL,
    DOOR_REQUEST_START_FAILED
} DoorRequestError;

/**
 * @brief Platform check called with a borrowed candidate and caller context.
 * Return nonzero to accept. Local launches require executable and directory
 * checks. For isolated launches the privileged service checks its private paths.
 */
typedef int (*DoorPathCheck)(void *, const DoorSpec *);

/**
 * @brief Reset all entries, invalidating earlier lookups.
 * @param[out] catalog Exclusive catalog storage.
 */
void door_core_clear(DoorCatalog *catalog);

/**
 * @brief Add one configuration line or discard the entire catalog on failure.
 * @param[in,out] catalog Initialized catalog with no concurrent readers.
 * @param[in] source NUL-terminated line with the line ending removed.
 * @param[in] check Required for a game, after parsing and duplicate ID checks.
 * @param[in,out] context Opaque callback context, possibly NULL.
 * @retval 1 A game was added or a blank line or leading '#' comment was skipped.
 * @retval 0 Invalid input, full catalog or failed validation. No games remain.
 */
int door_core_add(DoorCatalog *catalog, const char *source, DoorPathCheck check, void *context);

/**
 * @brief Copy visible metadata without paths or launch settings.
 * @param[in] catalog Validated station catalog.
 * @param[in] level Current level from the authenticated worker, never client input.
 * @param[out] listing Replaced with a filtered snapshot, possibly empty.
 */
void door_core_list(const DoorCatalog *catalog, unsigned level, DoorListing *listing);

/**
 * @brief Look up a game by catalog number without checking access.
 * @param[in] catalog Validated station catalog.
 * @param[in] id Game number, independent of its position in a listing.
 * @return Borrowed immutable entry until catalog reset or reload, or NULL if absent.
 */
const DoorSpec *door_core_find(const DoorCatalog *catalog, unsigned id);

/**
 * @brief Check basic admission without reserving a slot or starting a process.
 * The launch adapter must enforce route, identity, PTY and slot requirements.
 * @param[in] catalog Validated station catalog.
 * @param[in] id Requested game number.
 * @param[in] level Current level from the authenticated worker.
 * @param[in] user Authenticated member ID, zero if absent.
 * @param[in] is_root Nonzero for an effective root identity on the launching host.
 * @return Borrowed entry until catalog reset or reload. NULL for an unknown game,
 *         absent member, insufficient level or root identity.
 */
const DoorSpec *door_core_launch(const DoorCatalog *catalog, unsigned id, unsigned level,
                                 uint32_t user, int is_root);
#endif
