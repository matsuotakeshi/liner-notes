#ifndef LINER_BOARD_JOURNAL_H
#define LINER_BOARD_JOURNAL_H

/** @file
 * @brief Serialized article stream I/O. The caller owns the descriptor and index.
 */
#include "board_record.h"

/** @brief State for one writer. Initialize with fd set to -1 before opening. */
typedef struct {
    int fd;      /**< Owned descriptor or -1 when closed. */
    int version; /**< Record layout, one through four even for RTBOARD5. */
    int format5; /**< Nonzero when policy, move and access sidecars are mandatory. */
    int failed;  /**< Sticky storage failure checked by the store before further writes. */
} BoardJournal;

/** @brief Outcome of one replay step. Only a complete record can be indexed. */
typedef enum {
    BOARD_JOURNAL_ERROR = -1, /**< Invalid, incomplete or unreadable record. */
    BOARD_JOURNAL_END,        /**< End of stream before a new prefix. */
    BOARD_JOURNAL_RECORD      /**< One record and its offset are available. */
} BoardJournalRead;

/** @brief Check for required sidecars before startup can create missing journals.
 * @param[in] path Borrowed article stream path used as the sidecar base.
 * @return Zero if RTBOARD5 is detected and a required file fails the size or kind check.
 * Nonzero otherwise, including when the marker could not be read.
 * @note Full header and record validation belongs to the journal readers.
 */
int board_journal_sidecars_ready(const char *path);

/** @brief Open or create the journal and acquire the exclusive writer lock.
 * @param[in,out] journal Unopened caller-owned state. Close even after failure.
 * @param[in] path Borrowed stream path.
 * @return Nonzero after locking and any required parent sync. Zero on failure.
 */
int board_journal_lock(BoardJournal *journal, const char *path);

/** @brief Read the header, initializing an empty stream as RTBOARD4.
 * @param[in,out] journal Locked stream positioned at byte zero.
 * @return Nonzero when the layout and sidecar flag can be used for replay.
 */
int board_journal_header(BoardJournal *journal);

/** @brief Persist the sidecar requirement before publishing a policy change.
 * @param[in,out] journal Locked journal. Rewriting the header changes the cursor.
 * @return Nonzero for an existing or newly synced RTBOARD5 marker. Zero for an
 * incompatible layout or a storage failure.
 */
int board_journal_require_v5(BoardJournal *journal);

/** @brief Read one sequential record at the current cursor.
 * @param[in,out] journal Locked replay stream. Failure may advance the cursor.
 * @param[in] expected_id Next sequential article number.
 * @param[out] buffer Caller-owned scratch space, possibly modified even on error.
 * @param[out] record Decoded view borrowing buffer until its next use.
 * @param[out] offset Start of the record in bytes from the beginning of the journal.
 * @return Only BOARD_JOURNAL_RECORD publishes both outputs. BOARD_JOURNAL_END
 * signals clean EOF. Stop replay on BOARD_JOURNAL_ERROR and ignore the view.
 */
BoardJournalRead board_journal_next(BoardJournal *journal, uint32_t expected_id,
                                    BoardRecordBuffer *buffer, BoardRecord *record,
                                    uint64_t *offset);

/** @brief Append and sync one record before publishing its offset.
 * @param[in,out] journal Healthy locked stream. Seek, write or sync failure latches failed.
 * @param[in] record Borrowed validated post. No spans are retained.
 * @param[out] offset Starting byte offset, unchanged on failure.
 * @return Nonzero after sync. Zero on encoding or I/O failure.
 */
int board_journal_append(BoardJournal *journal, const BoardRecord *record, uint64_t *offset);

/** @brief Release the descriptor without clearing the failure latch.
 * @param[in,out] journal Caller-owned state. Safe to close again.
 */
void board_journal_close(BoardJournal *journal);

#endif
