#include "download_core.h"
#include "download_repository.h"
#include "download.h"
#include "hex_lower.h"
#include <openssl/rand.h>
#include <string.h>
#include <time.h>

#define TICKET_CAPACITY 1024
#define SUBJECT_TICKET_LIMIT 16
#define TICKET_LIFETIME_SECONDS 3600
#define HISTORY_SCAN_LIMIT 256

typedef struct {
    char token[33];
    char subject[80];
    char protocol[12];
    uint32_t file;
    uint32_t size;
    uint32_t received;
    uint64_t opened_at;
    unsigned char hash[32];
    int recorded;
} Ticket;

static Ticket tickets[TICKET_CAPACITY];
static int (*current_guard)(void *);
static void *guard_context;

void downloads_guard(int (*guard)(void *), void *context) {
    current_guard = guard;
    guard_context = context;
}

int downloads_open(const char *directory) {
    memset(tickets, 0, sizeof(tickets));
    return download_repository_open(directory);
}

void downloads_close(void) {
    download_repository_close();
    memset(tickets, 0, sizeof(tickets));
}

static DownloadOutcome vault_outcome(VaultResult result) {
    switch (result) {
    case VAULT_OK:
        return DOWNLOAD_OK;
    case VAULT_DENIED:
        return DOWNLOAD_DENIED;
    case VAULT_BUSY:
        return DOWNLOAD_BUSY;
    case VAULT_STORAGE:
        return DOWNLOAD_STORAGE;
    case VAULT_INVALID:
        return DOWNLOAD_INVALID;
    default:
        return DOWNLOAD_NOT_FOUND;
    }
}

static int principal_valid(const Principal *principal) {
    return principal && *principal->subject &&
           memchr(principal->subject, 0, sizeof(principal->subject));
}

DownloadOutcome download_core_access(const Principal *principal) {
    if (!download_repository_ready()) {
        return DOWNLOAD_STORAGE;
    }
    return principal_valid(principal) && (principal->capabilities & CAP_VAULT_READ)
               ? DOWNLOAD_OK
               : DOWNLOAD_DENIED;
}

/** Keep tickets at exactly one hour and when the wall clock moves backwards. */
static void expire_tickets(void) {
    uint64_t now = (uint64_t)time(NULL);
    for (size_t i = 0; i < TICKET_CAPACITY; i++) {
        Ticket *ticket = &tickets[i];
        if (ticket->file && now >= ticket->opened_at &&
            now - ticket->opened_at > TICKET_LIFETIME_SECONDS) {
            memset(ticket, 0, sizeof(*ticket));
        }
    }
}

/** Borrow a live slot for this serialized request only, after expiring all owners' tickets. */
static Ticket *find_ticket(const Principal *principal, const char *token) {
    expire_tickets();
    for (size_t i = 0; i < TICKET_CAPACITY; i++) {
        Ticket *ticket = &tickets[i];
        if (ticket->file && !strcmp(ticket->token, token) &&
            !strcmp(ticket->subject, principal->subject)) {
            return ticket;
        }
    }
    return NULL;
}

/** Return an unclaimed slot without consuming quota. A failed RNG call must leave it free. */
static Ticket *available_ticket(const Principal *principal) {
    expire_tickets();
    Ticket *available = NULL;
    unsigned owned = 0;
    for (size_t i = 0; i < TICKET_CAPACITY; i++) {
        if (!tickets[i].file) {
            if (!available) {
                available = &tickets[i];
            }
        } else if (!strcmp(tickets[i].subject, principal->subject)) {
            owned++;
        }
    }
    return owned < SUBJECT_TICKET_LIMIT ? available : NULL;
}

DownloadOutcome download_core_open(Vault *vault, const Principal *principal, uint32_t id,
                                   DownloadProtocol protocol, DownloadOpened *out) {
    if (!out) {
        return DOWNLOAD_INVALID;
    }
    memset(out, 0, sizeof(*out));
    DownloadOutcome status = download_core_access(principal);
    if (status != DOWNLOAD_OK) {
        return status;
    }
    const char *name = download_protocol_name((unsigned)protocol);
    if (!id || id > VAULT_ID_MAX || !name) {
        return DOWNLOAD_INVALID;
    }
    VaultEntry entry;
    status = vault_outcome(vault_info(vault, principal, id, &entry));
    if (status != DOWNLOAD_OK) {
        return status;
    }
    Ticket *ticket = available_ticket(principal);
    if (!ticket) {
        return DOWNLOAD_BUSY;
    }
    unsigned char random[16];
    if (RAND_bytes(random, sizeof(random)) != 1) {
        return DOWNLOAD_STORAGE;
    }
    memset(ticket, 0, sizeof(*ticket));
    hex_lower_encode(ticket->token, random, sizeof(random));
    strcpy(ticket->protocol, name);
    strcpy(ticket->subject, principal->subject);
    ticket->file = id;
    ticket->size = entry.size;
    ticket->opened_at = (uint64_t)time(NULL);
    memcpy(ticket->hash, entry.sha256, sizeof(ticket->hash));
    strcpy(out->token, ticket->token);
    out->size = entry.size;
    memcpy(out->sha256, entry.sha256, sizeof(out->sha256));
    return DOWNLOAD_OK;
}

static DownloadOutcome check_current_file(Vault *vault, const Principal *principal,
                                          const Ticket *ticket) {
    VaultEntry entry;
    DownloadOutcome status = vault_outcome(vault_info(vault, principal, ticket->file, &entry));
    if (status != DOWNLOAD_OK) {
        return status;
    }
    return entry.size == ticket->size && !memcmp(entry.sha256, ticket->hash, sizeof(ticket->hash))
               ? DOWNLOAD_OK
               : DOWNLOAD_NOT_FOUND;
}

DownloadOutcome download_core_fetch(Vault *vault, const Principal *principal, const char *token,
                                    uint32_t offset, size_t capacity, DownloadBlock *out) {
    if (!out) {
        return DOWNLOAD_INVALID;
    }
    memset(out, 0, sizeof(*out));
    DownloadOutcome status = download_core_access(principal);
    if (status != DOWNLOAD_OK) {
        return status;
    }
    if (!download_token_valid(token) || (capacity != VAULT_CHUNK && capacity != VAULT_BLOCK)) {
        return DOWNLOAD_INVALID;
    }
    Ticket *ticket = find_ticket(principal, token);
    if (!ticket) {
        return DOWNLOAD_TICKET;
    }
    status = check_current_file(vault, principal, ticket);
    if (status != DOWNLOAD_OK) {
        return status;
    }
    if (offset > ticket->received) {
        return DOWNLOAD_INVALID;
    }
    size_t bytes_read = 0;
    status = vault_outcome(vault_read_block(vault, principal, ticket->file, offset, out->bytes,
                                            capacity, &bytes_read));
    if (status != DOWNLOAD_OK) {
        memset(out, 0, sizeof(*out));
        return status;
    }
    if (offset + bytes_read > ticket->received) {
        ticket->received = offset + (uint32_t)bytes_read;
    }
    out->offset = offset;
    out->size = bytes_read;
    return DOWNLOAD_OK;
}

/**
 * A receipt can confirm a retry even after restart. Stop at the newest matching receipt.
 * A journal read failure is a storage error. A file that cannot be verified is indistinguishable
 * from an unknown ticket on this compatibility path.
 */
static DownloadOutcome replay_receipt(Vault *vault, const Principal *principal, const char *token,
                                      const DownloadDigest *digest, DownloadCompleted *out) {
    for (size_t i = download_repository_count(); i > 0; i--) {
        DownloadReceipt receipt;
        if (!download_repository_get(i - 1, &receipt)) {
            return DOWNLOAD_STORAGE;
        }
        if (strcmp(receipt.token, token) || strcmp(receipt.subject, principal->subject)) {
            continue;
        }
        VaultEntry entry;
        if (!digest->valid || vault_info(vault, principal, receipt.file, &entry) != VAULT_OK ||
            memcmp(digest->bytes, entry.sha256, sizeof(digest->bytes))) {
            return DOWNLOAD_TICKET;
        }
        out->file = receipt.file;
        return DOWNLOAD_OK;
    }
    return DOWNLOAD_TICKET;
}

/**
 * @pre The worker checked the live ticket, full digest and guard on this attempt.
 * @post Once append succeeds, even failed retention leaves the ticket marked recorded.
 *       On retry the live ticket remains authoritative even if history has rotated.
 */
static DownloadOutcome record_completion(Vault *vault, const Principal *principal, Ticket *ticket) {
    if (!ticket->recorded) {
        DownloadReceipt receipt = {.file = ticket->file, .size = ticket->size};
        strcpy(receipt.subject, principal->subject);
        strcpy(receipt.token, ticket->token);
        strcpy(receipt.protocol, ticket->protocol);
        if (!download_repository_append(&receipt)) {
            return DOWNLOAD_STORAGE;
        }
        ticket->recorded = 1;
    }
    return downloads_prune(vault) ? DOWNLOAD_OK : DOWNLOAD_STORAGE;
}

DownloadOutcome download_core_finish(Vault *vault, const Principal *principal, const char *token,
                                     const DownloadDigest *digest, DownloadCompleted *out) {
    if (!out) {
        return DOWNLOAD_INVALID;
    }
    memset(out, 0, sizeof(*out));
    DownloadOutcome status = download_core_access(principal);
    if (status != DOWNLOAD_OK) {
        return status;
    }
    if (!download_token_valid(token) || !digest) {
        return DOWNLOAD_INVALID;
    }
    Ticket *ticket = find_ticket(principal, token);
    if (!ticket) {
        return replay_receipt(vault, principal, token, digest, out);
    }
    status = check_current_file(vault, principal, ticket);
    if (status != DOWNLOAD_OK) {
        return status;
    }
    if (!digest->valid || memcmp(digest->bytes, ticket->hash, sizeof(ticket->hash)) ||
        ticket->received != ticket->size) {
        return DOWNLOAD_INVALID;
    }
    if (current_guard && !current_guard(guard_context)) {
        return DOWNLOAD_DENIED;
    }
    status = record_completion(vault, principal, ticket);
    if (status != DOWNLOAD_OK) {
        return status;
    }
    out->file = ticket->file;
    memset(ticket, 0, sizeof(*ticket));
    return DOWNLOAD_OK;
}

DownloadOutcome download_core_abort(const Principal *principal, const char *token) {
    DownloadOutcome status = download_core_access(principal);
    if (status != DOWNLOAD_OK) {
        return status;
    }
    if (!download_token_valid(token)) {
        return DOWNLOAD_INVALID;
    }
    Ticket *ticket = find_ticket(principal, token);
    if (ticket) {
        memset(ticket, 0, sizeof(*ticket));
    }
    return DOWNLOAD_OK;
}

/** Validate the report subject and file filter. History still needs management rights,
 * while statistics check each file independently, including the continuation row. */
static DownloadOutcome check_report_request(const Principal *principal, uint32_t file) {
    if (!download_repository_ready()) {
        return DOWNLOAD_STORAGE;
    }
    if (file > VAULT_ID_MAX) {
        return DOWNLOAD_INVALID;
    }
    return principal_valid(principal) ? DOWNLOAD_OK : DOWNLOAD_DENIED;
}

DownloadOutcome download_core_history(const Principal *principal, uint32_t file, uint32_t cursor,
                                      DownloadHistory *out) {
    if (!out) {
        return DOWNLOAD_INVALID;
    }
    memset(out, 0, sizeof(*out));
    DownloadOutcome status = check_report_request(principal, file);
    if (status != DOWNLOAD_OK) {
        return status;
    }
    if (!(principal->capabilities & CAP_VAULT_MANAGE)) {
        return DOWNLOAD_DENIED;
    }
    size_t count = download_repository_count();
    size_t index = cursor ? cursor - 1 : count;
    if (index > count) {
        return DOWNLOAD_INVALID;
    }
    DownloadHistory page = {0};
    unsigned scanned = 0;
    while (index && page.count < sizeof(page.rows) / sizeof(page.rows[0]) &&
           scanned < HISTORY_SCAN_LIMIT) {
        scanned++;
        DownloadReceipt receipt;
        if (!download_repository_get(--index, &receipt)) {
            return DOWNLOAD_STORAGE;
        }
        if (file && receipt.file != file) {
            continue;
        }
        DownloadHistoryRow *row = &page.rows[page.count++];
        row->sequence = index + 1;
        row->file = receipt.file;
        row->size = receipt.size;
        row->at = receipt.at;
        strcpy(row->subject, receipt.subject);
        strcpy(row->protocol, receipt.protocol);
    }
    page.next = index ? index + 1 : 0;
    *out = page;
    return DOWNLOAD_OK;
}

/* A zero file number means skip this candidate. For the continuation we
 * need only the ID, but an inaccessible file still requires a retained
 * count and management rights before its ID can be exposed. */
static DownloadOutcome stats_candidate(Vault *vault, const Principal *principal, uint32_t file,
                                       int need_count, DownloadCount *out) {
    *out = (DownloadCount){0};
    VaultEntry entry;
    VaultResult visibility = vault_info(vault, principal, file, &entry);
    if (visibility == VAULT_OK) {
        out->file = file;
        out->count = need_count ? downloads_count(file) : 0;
        return DOWNLOAD_OK;
    }
    if (visibility != VAULT_NOT_FOUND && visibility != VAULT_DENIED) {
        return vault_outcome(visibility);
    }
    if (principal->capabilities & CAP_VAULT_MANAGE) {
        out->count = downloads_count(file);
        if (out->count) {
            out->file = file;
        }
    }
    return DOWNLOAD_OK;
}

DownloadOutcome download_core_stats(Vault *vault, const Principal *principal, uint32_t file,
                                    uint32_t cursor, DownloadStats *out) {
    if (!out) {
        return DOWNLOAD_INVALID;
    }
    memset(out, 0, sizeof(*out));
    DownloadOutcome status = check_report_request(principal, file);
    if (status != DOWNLOAD_OK) {
        return status;
    }
    uint32_t first = file ? file : cursor;
    if (!first) {
        first = 1;
    }
    if (first > VAULT_ID_MAX) {
        return DOWNLOAD_INVALID;
    }
    DownloadStats page = {0};
    /* Look past the eighth row for the next visible file, including any lookup error. */
    uint32_t i = first;
    for (; i <= vault_last_id(vault) && (!file || i == file); i++) {
        int room = page.count < sizeof(page.rows) / sizeof(page.rows[0]);
        DownloadCount candidate;
        status = stats_candidate(vault, principal, i, room, &candidate);
        if (status != DOWNLOAD_OK) {
            return status;
        }
        if (!candidate.file) {
            continue;
        }
        if (!room) {
            break;
        }
        page.rows[page.count++] = candidate;
    }
    page.next = !file && i <= vault_last_id(vault) ? i : 0;
    *out = page;
    return DOWNLOAD_OK;
}
