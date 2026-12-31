#ifndef LN_STORAGE_SQLITE_H
#define LN_STORAGE_SQLITE_H

/** @file
 * @brief Portable record streams backed by SQLite or ordinary files.
 * Binary vault payloads stay outside the database. Initialize before workers
 * start and shut down after they stop. Serialize each handle's use and close.
 */
#include <sys/types.h>
#include <sys/stat.h>
#include <stddef.h>
#include <stdint.h>
#include <fcntl.h>

/** @brief Acquire the process owner lock and open or create a record database.
 * @param[in] path Nonempty database filename, copied during initialization.
 * @return One on success, zero on failure or if already initialized.
 */
int storage_init(const char *path);

/** @brief Require structured storage, creating a structured schema for a new file.
 * @param[in] path Database filename subject to the same checks as storage_init.
 * @return One on success, zero on failure including an existing version 1 database.
 */
int storage_init_structured(const char *path);

/** @brief Query the active storage location.
 * @return Borrowed absolute path until shutdown, or NULL without an active owner.
 */
const char *storage_database(void);

/** @brief Close registered streams, attempt a WAL checkpoint and release ownership.
 * @warning Unsynced stream writes are rolled back. Close ordinary files separately.
 */
void storage_shutdown(void);

/** @brief Open a record stream, or a physical file for snapshots and flat storage.
 * @param[in] path Logical stream name or physical filename.
 * @param[in] flags Access and creation flags. O_APPEND starts a stream at its end.
 * @param[in] mode Creation mode passed to the physical file backend.
 * @return Owned descriptor for the storage API, or -1 on failure.
 * @warning Use storage_close even if a later operation fails.
 */
int storage_open(const char *path, int flags, mode_t mode);

/** @brief Read at the current position and advance over the bytes consumed.
 * @param[in] fd Borrowed open descriptor.
 * @param[out] data Destination buffer sized for the requested read.
 * @param[in] bytes Maximum read size.
 * @return Count read, zero at EOF or for an empty request, or -1 on failure.
 * @warning A failed stream read may already have copied and advanced past blocks.
 */
ssize_t storage_read(int fd, void *data, size_t bytes);

/** @brief Write at the current position, staging SQLite changes until storage_sync.
 * @param[in] fd Borrowed writable descriptor.
 * @param[in] data Source buffer valid for this call.
 * @param[in] bytes Length of the source in bytes.
 * @return Count written or -1 on failure. Physical writes can be short.
 * @warning A stream write cannot start beyond the current length.
 */
ssize_t storage_write(int fd, const void *data, size_t bytes);

/** @brief Move a stream or file cursor without changing the length.
 * @param[in] fd Borrowed open descriptor.
 * @param[in] offset Signed byte displacement.
 * @param[in] whence SEEK_SET, SEEK_CUR or SEEK_END.
 * @return New absolute position or -1 on failure.
 */
off_t storage_seek(int fd, off_t offset, int whence);

/** @brief Commit staged records and stream metadata, or fsync a physical file.
 * @param[in] fd Borrowed open descriptor.
 * @return Zero on success including a clean stream, -1 on failure.
 * @warning After a failed SQLite commit, close the failed stream before reopening.
 */
int storage_sync(int fd);

/** @brief Consume a descriptor and discard any pending SQLite transaction.
 * @param[in] fd Owned descriptor. Do not use it again after this call.
 * @return Result of closing the underlying descriptor, zero or -1.
 * @warning Closing a stream does not commit it. Check storage_sync first.
 */
int storage_close(int fd);

/** @brief Inspect an open file or the logical length and synthetic mode of a stream.
 * @param[in] fd Borrowed open descriptor.
 * @param[out] st Metadata on success. SQLite fields do not describe the database file.
 * @return Zero on success, -1 on failure.
 */
int storage_fstat(int fd, struct stat *st);

/** @brief Inspect a named stream or file without retaining an open descriptor.
 * @param[in] path Logical stream name or physical filename.
 * @param[out] st Metadata on success, as for storage_fstat on a stream.
 * @return Zero on success, -1 if lookup or inspection fails.
 */
int storage_stat(const char *path, struct stat *st);

/** @brief Publish a journal snapshot. Without SQLite this delegates to rename.
 * @param[in] from Physical snapshot owned by the caller.
 * @param[in] to Live journal path. SQLite rejects reserved snapshot paths.
 * @return Zero after replacement, -1 on failure. SQLite attempts to remove
 * the source only after commit. Removal failure does not undo the commit.
 */
int storage_rename(const char *from, const char *to);

/** @brief Derive a checkpoint key from committed SQLite stream metadata.
 * @param[in] fd Borrowed open descriptor.
 * @param[out] digest Space for 32 bytes, usable only on a return value of one.
 * @retval 1 The digest covers database identity, stream name, length and revision.
 * @retval 0 Physical file or pending writes. The caller must hash the contents.
 * @retval -1 Metadata lookup or digest calculation failed.
 */
int storage_signature(int fd, unsigned char digest[32]);

/** @brief Read an exact prefix using a temporary descriptor.
 * @param[in] path Logical stream name or physical filename.
 * @param[out] out Destination for n bytes. Ignore partial data on failure.
 * @param[in] n Required prefix length in bytes, representable as ssize_t.
 * @return One if the full prefix was read, zero on open error, read error or short read.
 */
int storage_probe(const char *path, void *out, size_t n);

/** @brief Apply a nonblocking record lock only for physical files.
 * @param[in] fd Borrowed open descriptor.
 * @param[in] lock Lock or unlock request passed to F_SETLK for physical files.
 * @return Zero for a registered stream or a successful fcntl call, -1 on failure.
 * @warning The stream case acquires no new lock. The database has a process owner.
 */
int storage_lock(int fd, struct flock *lock);

#endif
