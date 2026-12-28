#define _POSIX_C_SOURCE 200809L
#include "storage_sqlite.h"
#include "vault_descriptor.h"
#include "vault_files.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <windows.h>
#include <io.h>
#include <direct.h>
#define MKDIR(p) _mkdir(p)
#define DIRECTORY(m) (((m) & _S_IFMT) == _S_IFDIR)
#define STAT _stat64
#define FSTAT _fstat64
#define REGULAR(m) (((m) & _S_IFMT) == _S_IFREG)
#else
#include <unistd.h>
#define MKDIR(p) mkdir(p, 0700)
#define DIRECTORY(m) S_ISDIR(m)
#define STAT stat
#define FSTAT storage_fstat
#define REGULAR(m) S_ISREG(m)
#endif

int vault_sync_root(const char *path) {
#ifdef _WIN32
    (void)path;
    return 1;
#else
    int fd = open(path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (fd < 0) {
        return 0;
    }
    int ok = vault_sync_fd(fd) == 0;
    vault_close_fd(fd);
    return ok;
#endif
}

static int is_root_directory(const char *p) {
#ifdef _WIN32
    DWORD a = GetFileAttributesA(p);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) &&
           !(a & FILE_ATTRIBUTE_REPARSE_POINT);
#else
    struct stat st;
    return !lstat(p, &st) && S_ISDIR(st.st_mode);
#endif
}

VaultResult vault_prepare_root(const char *path, VaultRootMode mode) {
    if (!path || strlen(path) >= VAULT_ROOT_CAPACITY) {
        return VAULT_INVALID;
    }
    if (mode == VAULT_ROOT_INITIALIZE) {
        if (MKDIR(path) && errno != EEXIST) {
            return VAULT_STORAGE;
        }
    } else {
        struct STAT st;
        if (STAT(path, &st) || !DIRECTORY(st.st_mode)) {
            return VAULT_INVALID;
        }
    }
    return is_root_directory(path) ? VAULT_OK : VAULT_INVALID;
}

int vault_open_regular(const char *path, int flags) {
#ifdef _WIN32
    DWORD attr = GetFileAttributesA(path);
    if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_REPARSE_POINT)) {
        errno = EINVAL;
        return -1;
    }
    int fd = _open(path, flags | _O_BINARY, _S_IREAD | _S_IWRITE);
#else
    size_t plen = strlen(path);
    size_t len = sizeof(VAULT_INDEX_NAME) - 1;
    int fd = plen >= len && !strcmp(path + plen - len, VAULT_INDEX_NAME)
                 ? storage_open(path, flags | O_NOFOLLOW | O_NONBLOCK, 0600)
                 : open(path, flags | O_NOFOLLOW | O_NONBLOCK, 0600);
#endif
    struct STAT st;
    if (fd >= 0 && (FSTAT(fd, &st) || !REGULAR(st.st_mode))) {
        vault_close_fd(fd);
        errno = EINVAL;
        return -1;
    }
    return fd;
}

VaultResult vault_measure_payload(int fd, uint64_t *size) {
    struct STAT st;
    if (FSTAT(fd, &st)) {
        return VAULT_STORAGE;
    }
    if (st.st_size < 0) {
        return VAULT_INVALID;
    }
    *size = (uint64_t)st.st_size;
    return VAULT_OK;
}

VaultResult vault_check_payload_length(int fd, uint32_t expected) {
    uint64_t size;
    VaultResult result = vault_measure_payload(fd, &size);
    if (result != VAULT_OK) {
        return result;
    }
    return size == expected ? VAULT_OK : VAULT_INVALID;
}

static int open_numbered_file(const char *root, uint32_t id, int flags) {
    char name[VAULT_PATH_CAPACITY];
    if (!vault_payload_path(root, id, VAULT_BIN, name)) {
        return -1;
    }
    return vault_open_regular(name, flags);
}

int vault_create_payload(const char *root, uint32_t id) {
    return open_numbered_file(root, id, O_WRONLY | O_CREAT | O_EXCL);
}

int vault_open_payload(const char *root, uint32_t id, const uint32_t *expected_size) {
    int fd = open_numbered_file(root, id, O_RDONLY);
    if (fd >= 0 && expected_size && vault_check_payload_length(fd, *expected_size) != VAULT_OK) {
        vault_close_fd(fd);
        return -1;
    }
    return fd;
}

VaultPayloadStatus vault_file_size(const char *name, uint64_t *size) {
    int fd = vault_open_regular(name, O_RDONLY);
    if (fd < 0) {
        return errno == ENOENT ? PAYLOAD_ABSENT : PAYLOAD_ERROR;
    }
    VaultResult result = vault_measure_payload(fd, size);
    vault_close_fd(fd);
    return result == VAULT_OK ? PAYLOAD_PRESENT : PAYLOAD_ERROR;
}

VaultPayloadStatus vault_payload_size(const char *root, uint32_t id, VaultPayloadKind kind,
                                      char file[VAULT_PATH_CAPACITY], uint64_t *size) {
    if (!vault_payload_path(root, id, kind, file)) {
        return PAYLOAD_ERROR;
    }
    return vault_file_size(file, size);
}

int vault_link_upload(const char *root, uint32_t id) {
    char part[VAULT_PATH_CAPACITY], file[VAULT_PATH_CAPACITY];
    if (!vault_payload_path(root, id, VAULT_PART, part) ||
        !vault_payload_path(root, id, VAULT_BIN, file)) {
        return 0;
    }
#ifdef _WIN32
    return CreateHardLinkA(file, part, NULL) != 0;
#else
    return link(part, file) == 0;
#endif
}

int vault_remove_payload(const char *root, uint32_t id, VaultPayloadKind kind) {
    char file[VAULT_PATH_CAPACITY];
    uint64_t size;
    VaultPayloadStatus status = vault_payload_size(root, id, kind, file, &size);
    return status == PAYLOAD_ABSENT || (status == PAYLOAD_PRESENT && !remove(file));
}

typedef struct {
    char name[VAULT_PATH_CAPACITY];
    uint64_t size; /**< Measured only for a staged file, zero for a partial source. */
    int staged;    /**< The numbered file already exists. */
} UploadLocation;

/* Under the index lock, prefer the numbered payload even if the partial
 * file still exists. Only absence permits falling back to the partial file. */
static int locate_upload(const char *root, uint32_t id, UploadLocation *source) {
    source->size = 0;
    VaultPayloadStatus status =
        vault_payload_size(root, id, VAULT_BIN, source->name, &source->size);
    if (status == PAYLOAD_ERROR) {
        return 0;
    }
    source->staged = status == PAYLOAD_PRESENT;
    return source->staged || vault_payload_path(root, id, VAULT_PART, source->name);
}

typedef enum { UPLOAD_RESUME, UPLOAD_FINALIZE } UploadIntent;

/* Resolve and open under the index lock. Resume may create a missing part,
 * finalization may do so only for an empty reservation. Never recreate a
 * staged payload or open it for resume. Only success transfers the descriptor. */
static VaultResult open_upload_source(const char *root, uint32_t id, uint32_t reserved,
                                      UploadIntent intent, VaultUploadSource *source) {
    UploadLocation location;
    if (!locate_upload(root, id, &location)) {
        return VAULT_STORAGE;
    }
    if (location.staged && intent == UPLOAD_RESUME) {
        return VAULT_INVALID;
    }
    int create_part = !location.staged && (intent == UPLOAD_RESUME || !reserved);
    int blob = vault_open_regular(location.name, O_RDWR);
    if (blob < 0 && errno == ENOENT && create_part) {
        blob = vault_open_regular(location.name, O_RDWR | O_CREAT | O_EXCL);
    }
    if (blob < 0) {
        return VAULT_STORAGE;
    }
    source->fd = blob;
    source->staged = location.staged;
    return VAULT_OK;
}

/* Status and resume must agree on the next offset. Check the full on-disk
 * length before narrowing it to the reservation's 32-bit byte count. */
static VaultResult upload_progress(uint64_t size, uint32_t reserved, uint32_t *offset) {
    if (size > reserved) {
        return VAULT_STORAGE;
    }
    *offset = (uint32_t)size;
    return VAULT_OK;
}

VaultResult vault_upload_received(const char *root, uint32_t id, uint32_t reserved,
                                  uint32_t *size) {
    UploadLocation source;
    if (!locate_upload(root, id, &source)) {
        return VAULT_STORAGE;
    }
    if (!source.staged && vault_file_size(source.name, &source.size) == PAYLOAD_ERROR) {
        return VAULT_STORAGE;
    }
    return upload_progress(source.size, reserved, size);
}

/* Once staged for publication, a payload may only be verified again or
 * cancelled. Only success transfers an open descriptor to the caller. */
VaultResult vault_open_upload_part(const char *root, uint32_t id, uint32_t reserved,
                                   VaultUploadPart *part) {
    VaultUploadSource source;
    VaultResult result = open_upload_source(root, id, reserved, UPLOAD_RESUME, &source);
    if (result != VAULT_OK) {
        return result;
    }
    uint64_t size;
    if (vault_measure_payload(source.fd, &size) != VAULT_OK ||
        upload_progress(size, reserved, &part->size) != VAULT_OK) {
        vault_close_fd(source.fd);
        return VAULT_STORAGE;
    }
    part->fd = source.fd;
    return VAULT_OK;
}

VaultResult vault_open_upload_finish(const char *root, uint32_t id, uint32_t reserved,
                                     VaultUploadSource *source) {
    return open_upload_source(root, id, reserved, UPLOAD_FINALIZE, source);
}
