#ifndef LINER_BOARD_JOURNAL_H
#define LINER_BOARD_JOURNAL_H

/** @file
 * @brief Article stream I/O for the single board worker. The caller owns the
 * descriptor and the record index. RTBOARD5 uses version 4 records.
 */
#include "board_record.h"

typedef struct {
    int fd;
    int version;
    int format5;
    int failed;
} BoardJournal;

typedef enum { BOARD_JOURNAL_ERROR = -1, BOARD_JOURNAL_END, BOARD_JOURNAL_RECORD } BoardJournalRead;

/** Check required RTBOARD5 files before any missing journal can be created. */
int board_journal_sidecars_ready(const char *path);

/** Acquire the writer lock. Call board_journal_close even on failure. */
int board_journal_lock(BoardJournal *journal, const char *path);

/** Read the header on replay. Initialize only a completely empty stream. */
int board_journal_header(BoardJournal *journal);

/** Persist the sidecar requirement before publishing a policy change. */
int board_journal_require_v5(BoardJournal *journal);

/** Read the next sequential record. Only BOARD_JOURNAL_RECORD produces an
 * offset and a view borrowed from buffer until its next use. */
BoardJournalRead board_journal_next(BoardJournal *journal, uint32_t expected_id,
                                    BoardRecordBuffer *buffer, BoardRecord *record,
                                    uint64_t *offset);

/** Return the starting offset only after the entire append has synced. */
int board_journal_append(BoardJournal *journal, const BoardRecord *record, uint64_t *offset);

/** Release any open descriptor and invalidate it. */
void board_journal_close(BoardJournal *journal);

#endif
