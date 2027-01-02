/* Exercise the worker's attachment adapter without a filesystem or a real mailbox. */
#include "mail_files.h"
#include "mailbox.h"
#include "vault.h"
#include <assert.h>
#include <string.h>

struct Vault {
    int open;
};

static Vault store;
static unsigned init_calls, open_calls, close_calls, transfers;
static uint32_t history, status_error, entry_error;
static int broken, fail_open;
static unsigned attempts[4];

int mailbox_broken(void) {
    return broken;
}

uint32_t mailbox_attachment_last(void) {
    return history;
}

int mailbox_attachment_used(uint32_t id) {
    return id >= 1 && id <= 3;
}

int mailbox_attachment_referenced(uint32_t id) {
    return id == 2;
}

int mailbox_attachment_readable(uint32_t id, uint32_t user) {
    return (id == 2 && user == 8) || (id == 3 && user == 7);
}

VaultResult vault_init(const char *directory) {
    assert(!strcmp(directory, "case.mailfiles"));
    init_calls++;
    return VAULT_OK;
}

VaultResult vault_open(const char *directory, Vault **out) {
    assert(!strcmp(directory, "case.mailfiles") && !store.open);
    open_calls++;
    *out = NULL;
    if (fail_open) {
        return VAULT_STORAGE;
    }
    store.open = 1;
    *out = &store;
    return VAULT_OK;
}

void vault_close(Vault *vault) {
    if (vault) {
        assert(vault == &store && store.open);
        store.open = 0;
        close_calls++;
    }
}

uint32_t vault_last_id(Vault *vault) {
    assert(vault == &store && store.open);
    return 12;
}

VaultResult vault_reclaim(Vault *vault, const Principal *actor, uint32_t id) {
    assert(vault == &store && store.open);
    if (actor->capabilities == CAP_VAULT_MANAGE) {
        assert(id == 1 || id == 3);
        attempts[id]++;
        if (id == 1) {
            return attempts[id] == 1 ? VAULT_STORAGE : VAULT_OK;
        }
        return VAULT_NOT_FOUND;
    }
    assert(id == 4 && !strcmp(actor->subject, "mail-member:7"));
    return VAULT_NOT_FOUND;
}

VaultResult vault_upload_cancel(Vault *vault, const Principal *actor, uint32_t id) {
    assert(vault == &store && store.open && id == 4);
    assert(!strcmp(actor->subject, "mail-member:7"));
    return VAULT_OK;
}

VaultResult vault_upload_status(Vault *vault, const Principal *actor, uint32_t id,
                                VaultUpload *out) {
    assert(vault == &store && store.open && !strcmp(actor->subject, "mail-member:7"));
    if (id == status_error) {
        return VAULT_STORAGE;
    }
    int state = id == 1 ? VAULT_UPLOAD_CANCELLED : VAULT_UPLOAD_COMMITTED;
    *out = (VaultUpload){.id = id, .size = id * 10, .state = id == 4 ? VAULT_UPLOAD_ACTIVE : state};
    return VAULT_OK;
}

VaultResult vault_info(Vault *vault, const Principal *actor, uint32_t id, VaultEntry *out) {
    assert(vault == &store && store.open);
    assert(actor->capabilities == (CAP_VAULT_READ | CAP_VAULT_UPLOAD));
    if (id == entry_error) {
        return VAULT_STORAGE;
    }
    *out = (VaultEntry){.id = id, .size = id * 10, .name = "note", .publisher = "mail-member:7"};
    if (id == 3) {
        strcpy(out->publisher, "mail-member:9");
    }
    return VAULT_OK;
}

static VaultResult transfer(void *context, const Principal *actor, const TransferRequest *request,
                            TransferReply *reply) {
    assert(context == &store && store.open && request->id == 2);
    assert(!strcmp(actor->subject, "mail-member:8"));
    transfers++;
    reply->bytes[0] = 'x';
    reply->count = 1;
    return transfers == 1 ? VAULT_STORAGE : VAULT_OK;
}

TransferBackend vault_transfer_backend(Vault *vault) {
    return (TransferBackend){.context = vault, .execute = transfer};
}

static void check_store_lifetime(void) {
    MailFileInfo info = {.id = 99};
    mail_files_config(NULL);
    assert(!mail_files_info(7, 2, &info) && !info.id);
    mail_files_config("case");
    fail_open = 1;
    assert(!mail_files_owned(7, 2) && init_calls == 1 && open_calls == 1);
    fail_open = 0;
    assert(mail_files_owned(7, 2) && mail_files_owned(7, 2));
    assert(init_calls == 2 && open_calls == 2);
    mail_files_close();
    mail_files_close();
    assert(close_calls == 1);
}

static void check_visibility(void) {
    static TransferRequest request = {.operation = TRANSFER_READ, .id = 2};
    static TransferReply reply;
    MailFileInfo info;
    assert(!mail_files_owned(8, 2));
    assert(mail_files_info(8, 2, &info) && info.id == 2 && !strcmp(info.name, "note"));
    assert(!mail_files_info(9, 2, &info) && !info.id && !info.name[0]);
    assert(mail_files_execute(9, &request, &reply) == VAULT_NOT_FOUND && !transfers);
    assert(mail_files_execute(8, &request, &reply) == VAULT_STORAGE);
    assert(!reply.count && !reply.bytes[0]);
    assert(mail_files_execute(8, &request, &reply) == VAULT_OK && reply.count == 1);
    assert(mail_files_execute(0, &request, &reply) == VAULT_DENIED && !reply.count);
    assert(!mail_files_drop(7, 2) && mail_files_drop(7, 4));
}

static void check_pages(void) {
    MailFilePage page;
    MailFileInfo shared;
    assert(mail_files_info(7, 3, &shared) && !mail_files_owned(7, 3));
    assert(mail_files_page(7, 0, &page) && page.count == 8 && page.next == 11);
    assert(page.rows[0].id == 2 && !page.rows[0].active && !strcmp(page.rows[0].name, "note"));
    assert(page.rows[1].id == 4 && page.rows[1].active && !strcmp(page.rows[1].name, "-"));
    assert(mail_files_page(7, page.next, &page) && page.count == 2 && !page.next);
    status_error = 6;
    assert(!mail_files_page(7, 0, &page) && !page.count && !page.rows[0].id);
    status_error = 0;
    entry_error = 6;
    assert(!mail_files_page(7, 0, &page) && !page.count && !page.rows[0].id);
    entry_error = 0;
}

static void check_reclaim_retry(void) {
    mail_files_config("case");
    history = 4;
    unsigned before = init_calls;
    fail_open = 1;
    assert(!mail_files_owned(7, 2) && !attempts[1]);
    fail_open = 0;
    assert(mail_files_owned(7, 2) && init_calls == before);
    assert(attempts[1] == 1 && attempts[3] == 1);
    broken = 1;
    mail_files_cleanup();
    assert(!mail_files_owned(7, 2) && attempts[1] == 1);
    broken = 0;
    mail_files_cleanup();
    mail_files_cleanup();
    assert(attempts[1] == 2 && attempts[3] == 1);
    mail_files_close();
    assert(mail_files_owned(7, 2) && init_calls == before);
    assert(attempts[1] == 3 && attempts[3] == 2);
    mail_files_close();
    assert(!store.open && close_calls == 4);
}

int main(void) {
    check_store_lifetime();
    check_visibility();
    check_pages();
    check_reclaim_retry();
    return 0;
}
