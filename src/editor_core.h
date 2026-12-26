/**
 * @file
 * @brief Synchronous operations on one session's in-memory draft.
 *
 * No persistence or authorization is performed here. Publication must pass
 * through the authenticated Core. Keep exclusive access throughout each call.
 */
#ifndef EDITOR_CORE_H
#define EDITOR_CORE_H
#include <stddef.h>
#include <stdint.h>
#include "content_limits.h"

/** Maximum title bytes excluding the terminating NUL. */
#define EDITOR_TITLE 80

/**
 * @brief Borrowed session storage, never freed or retained by the editor.
 *
 * Supply five disjoint regions of the indicated capacities. Input strings
 * are NUL-terminated, valid throughout the call and must not alias the document.
 * Output parameters and iterators must not overlap inputs or each other.
 */
typedef struct {
    char *title;         /**< EDITOR_TITLE + 1 bytes. */
    char *body;          /**< CONTENT_BODY + 1 bytes, with each line ending in CRLF. */
    char *undo_title;    /**< Snapshot with the same capacity as title. */
    char *undo_body;     /**< Snapshot with the same capacity as body. */
    int *undo_available; /**< Nonzero if a single snapshot is available. */
} EditorDocument;

/** @brief Edit and inspection outcomes. No error commits a partial change. */
typedef enum {
    EDITOR_OK,            /**< Success, possibly without a change. */
    EDITOR_INVALID,       /**< Invalid storage, argument, framing, snapshot or operation. */
    EDITOR_LINE,          /**< Invalid line number or inclusive range. */
    EDITOR_TITLE_INVALID, /**< Missing, empty, overlong or multiline/control title. */
    EDITOR_CONTROL,       /**< Missing or invalid single-line text or search term. */
    EDITOR_LIMIT,         /**< Body capacity or temporary allocation limit. */
    EDITOR_NO_UNDO        /**< No saved edit to restore. */
} EditorOutcome;

/** @brief Operation selectors for editor_apply(). Line numbers start at one. */
typedef enum {
    EDITOR_SET_TITLE,    /**< Set a nonempty title without ASCII controls or DEL. */
    EDITOR_INSERT,       /**< Insert text before first, including one past the last line. */
    EDITOR_REPLACE,      /**< Replace first with text, ignoring last. */
    EDITOR_DELETE,       /**< Remove first through last. */
    EDITOR_QUOTE,        /**< Prefix each line from first through last with "> ". */
    EDITOR_CLEAR,        /**< Erase the entire body, preserving the title. */
    EDITOR_APPEND_LINE,  /**< Add text and a CRLF, ignoring both line numbers. */
    EDITOR_APPEND_BLOCK, /**< Append a complete CRLF block, possibly empty. */
    EDITOR_UNDO          /**< Restore and cleanse the saved snapshot. */
} EditorOperation;

/** @brief Dimensions of an inspected draft. */
typedef struct {
    size_t bytes;   /**< Body bytes including CRLF, excluding NUL. */
    uint32_t lines; /**< Complete lines, zero for an empty body. */
} EditorInfo;

/** @brief Borrowed view, invalidated by mutation or release of the source. */
typedef struct {
    const char *text; /**< Start of the view, not necessarily NUL-terminated. */
    size_t size;      /**< Bytes excluding CRLF for a line, including CRLF for a range. */
    size_t offset;    /**< Zero-based byte position in the source. */
} EditorSpan;

/** @brief Literal match within an EditorSpan. */
typedef struct {
    size_t offset; /**< Zero-based byte position relative to the span. */
    size_t size;   /**< Matched bytes. */
} EditorMatch;

/**
 * @brief Check the text of a draft or snapshot without borrowing mutable edit state.
 * @param[in] title Borrowed buffer of at least EDITOR_TITLE + 1 bytes.
 * @param[in] body Borrowed buffer of at least CONTENT_BODY + 1 bytes.
 * @param[out] out Dimensions, zeroed on failure if supplied.
 * @return EDITOR_OK for terminated text with CRLF framing, otherwise EDITOR_INVALID.
 */
EditorOutcome editor_inspect_text(const char *title, const char *body, EditorInfo *out);

/**
 * @brief Check storage, bounded string termination and CRLF framing.
 * @param[in] document Borrowed draft. Snapshot contents are not inspected.
 * @param[out] out Dimensions, zeroed on failure if supplied.
 * @return EDITOR_OK or EDITOR_INVALID. This does not validate UTF-8.
 */
EditorOutcome editor_inspect(const EditorDocument *document, EditorInfo *out);

/**
 * @brief Locate complete lines in a draft without copying them.
 * @param[in] document Borrowed draft kept unchanged for the lifetime of the view.
 * @param[in] first First line, starting at one.
 * @param[in] last Last line, inclusive.
 * @param[out] out Borrowed span including final CRLF, zeroed on failure if supplied.
 * @return EDITOR_OK, EDITOR_INVALID for invalid draft or output, or EDITOR_LINE.
 */
EditorOutcome editor_range(const EditorDocument *document, uint32_t first, uint32_t last,
                           EditorSpan *out);

/**
 * @brief Iterate a stable body without repeated full scans.
 * @param[in] body Borrowed block with CRLF line endings.
 * @param[in] bytes Block length at most CONTENT_BODY, excluding NUL.
 * @param[in,out] cursor Byte offset starting at zero. Advances past CRLF on success only.
 * @param[out] out Borrowed line excluding CRLF. Zeroed when supplied but no line returned.
 * @retval 1 Complete line.
 * @retval 0 End of block.
 * @retval -1 Invalid argument or incomplete line.
 */
int editor_next_line(const char *body, size_t bytes, size_t *cursor, EditorSpan *out);

/**
 * @brief Find nonoverlapping, case-sensitive byte matches within one line.
 * @param[in] line Borrowed view.
 * @param[in] query Nonempty literal string.
 * @param[in,out] cursor Relative byte offset. Advances past the match or to the end on a miss.
 * @param[out] out Match coordinates, zeroed on miss or error if supplied.
 * @retval 1 Match found.
 * @retval 0 No further match.
 * @retval -1 Invalid argument, cursor unchanged.
 */
int editor_find_next(const EditorSpan *line, const char *query, size_t *cursor, EditorMatch *out);

/**
 * @brief Apply one operation or restore the previous saved draft.
 * @param[in,out] document Borrowed draft and one undo slot, both unchanged on failure.
 * @param[in] operation Determines which arguments are used, see EditorOperation.
 * @param[in] first One-based target line when used.
 * @param[in] last Inclusive end for deletion and quotation.
 * @param[in] text Title, single line without ASCII controls or DEL, or complete block.
 * Pass NULL when unused.
 * @return EDITOR_OK, otherwise the specific EditorOutcome rejection.
 * @note Identical titles and replacements keep the previous snapshot. Clear and
 * block import always save. Undo checks the saved text independently of the live text.
 */
EditorOutcome editor_apply(EditorDocument *document, EditorOperation operation, uint32_t first,
                           uint32_t last, const char *text);

/**
 * @brief Stage literal replacements or whole-line deletion as one undoable edit.
 * @param[in,out] document Borrowed draft. No change to either copy on failure or identical output.
 * @param[in] first First line, starting at one.
 * @param[in] last Last line, inclusive.
 * @param[in] complement Nonzero selects lines outside the range.
 * @param[in] needle Nonempty single-line search term or NULL to delete selected lines.
 * @param[in] replacement Single-line replacement, possibly empty. Ignored for deletion.
 * @return EDITOR_OK, EDITOR_INVALID, EDITOR_LINE, EDITOR_CONTROL or EDITOR_LIMIT.
 * @note The editor cleanses used temporary bytes and frees staging storage before returning.
 */
EditorOutcome editor_transform(EditorDocument *document, uint32_t first, uint32_t last,
                               int complement, const char *needle, const char *replacement);

/**
 * @brief Remove zero-length lines, retaining whitespace-only lines.
 * @param[in,out] document Borrowed draft. Saves undo only if lines are removed.
 * @return EDITOR_OK or EDITOR_INVALID with no changes on failure.
 */
EditorOutcome editor_remove_blank_lines(EditorDocument *document);

/**
 * @brief Invalidate and cleanse the full snapshot without releasing storage.
 * @param[in,out] document Borrowed draft. Missing storage makes this a no-op.
 */
void editor_discard_undo(EditorDocument *document);
#endif
