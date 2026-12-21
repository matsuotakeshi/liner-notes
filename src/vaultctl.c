#include "vault.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <openssl/evp.h>
static int decimal(const char *s, uint32_t maximum, uint32_t *out) {
    uint32_t n = 0;
    if (!*s) {
        return 0;
    }
    for (; *s; s++) {
        if (*s < '0' || *s > '9' || n > (maximum - (unsigned)(*s - '0')) / 10) {
            return 0;
        }
        n = n * 10 + (unsigned)(*s - '0');
        if (n > maximum) {
            return 0;
        }
    }
    *out = n;
    return 1;
}
static int number(const char *s, uint32_t *id) {
    return decimal(s, VAULT_ID_MAX, id) && *id != 0;
}
static int hash_arg(const char *s, unsigned char out[32]) {
    if (strlen(s) != 64) {
        return 0;
    }
    for (int i = 0; i < 32; i++) {
        unsigned n = 0;
        for (int j = 0; j < 2; j++) {
            unsigned c = (unsigned char)s[2 * i + j];
            if (c >= '0' && c <= '9') {
                c -= '0';
            } else if (c >= 'a' && c <= 'f') {
                c = c - 'a' + 10;
            } else {
                return 0;
            }
            n = n * 16 + c;
        }
        out[i] = (unsigned char)n;
    }
    return 1;
}
static void show(VaultEntry *e) {
    char hash[65];
    vault_hex(e->sha256, hash);
    printf("%u %u %s %s\n", e->id, e->size, hash, e->name);
}
static VaultResult print_boards(Vault *v, const Principal *p) {
    VaultResult r;
    uint32_t cursor = 0;
    do {
        VaultBoard rows[8];
        size_t count;
        r = vault_boards(v, p, cursor, rows, &count, &cursor);
        if (r != VAULT_OK) {
            break;
        }
        for (size_t i = 0; i < count; i++) {
            printf("%s|%s|%s\n", *rows[i].name ? rows[i].name : "-", rows[i].read, rows[i].upload);
        }
    } while (cursor);
    return r;
}
static VaultResult print_audit(Vault *v, const Principal *p) {
    VaultResult r;
    uint32_t cursor = 0;
    do {
        VaultEvent events[4];
        size_t count;
        r = vault_audit(v, p, cursor, events, &count, &cursor);
        if (r != VAULT_OK) {
            break;
        }
        for (size_t i = 0; i < count; i++) {
            printf("%u file=%u time=%llu action=%c actor=%s category=%s -> %s\n",
                   events[i].sequence, events[i].file, (unsigned long long)events[i].at,
                   events[i].action, events[i].actor, *events[i].before ? events[i].before : "-",
                   *events[i].after ? events[i].after : "-");
        }
    } while (cursor);
    return r;
}
static VaultResult print_categories(Vault *v, const Principal *p) {
    VaultResult r;
    uint32_t cursor = 0;
    do {
        VaultCategory rows[8];
        size_t count;
        r = vault_categories(v, p, cursor, rows, &count, &cursor);
        if (r != VAULT_OK) {
            break;
        }
        for (size_t i = 0; i < count; i++) {
            printf("%u %s\n", rows[i].count, *rows[i].name ? rows[i].name : "-");
        }
    } while (cursor);
    return r;
}
static const char *category_name(const char *arg) {
    return !strcmp(arg, "-") ? "" : arg;
}
static VaultResult print_files(Vault *v, const Principal *p, const char *query,
                               const char *category) {
    uint32_t cursor = 0;
    do {
        VaultEntry rows[8];
        size_t count;
        VaultResult r = query ? vault_search(v, p, cursor, query, category, rows, &count, &cursor)
                              : vault_list(v, p, cursor, rows, &count, &cursor);
        if (r != VAULT_OK) {
            return r;
        }
        for (size_t i = 0; i < count; i++) {
            show(&rows[i]);
        }
    } while (cursor);
    return VAULT_OK;
}
static VaultResult start_upload(Vault *v, const Principal *p, char **args) {
    uint32_t size, id = 0;
    unsigned char hash[32];
    if (!decimal(args[0], VAULT_MAX_BYTES, &size) || !hash_arg(args[1], hash)) {
        return VAULT_INVALID;
    }
    VaultResult r = vault_upload_start(v, p, size, hash, args[2], args[3], &id);
    if (r == VAULT_OK) {
        printf("UPLOAD %u\n", id);
    }
    return r;
}
static VaultResult write_upload(Vault *v, const Principal *p, uint32_t id, const char *position,
                                const char *path) {
    uint32_t offset, next;
    if (!decimal(position, VAULT_MAX_BYTES, &offset)) {
        return VAULT_INVALID;
    }
    FILE *in = fopen(path, "rb");
    if (!in) {
        return VAULT_STORAGE;
    }
    unsigned char bytes[VAULT_CHUNK + 1];
    size_t n = fread(bytes, 1, sizeof(bytes), in);
    int error = ferror(in);
    fclose(in);
    if (error) {
        return VAULT_STORAGE;
    }
    VaultResult r = vault_upload_write(v, p, id, offset, bytes, n, &next);
    if (r == VAULT_OK) {
        printf("RECEIVED %u\n", next);
    }
    return r;
}
static VaultResult print_upload(Vault *v, const Principal *p, uint32_t id) {
    VaultUpload state;
    VaultResult r = vault_upload_status(v, p, id, &state);
    if (r == VAULT_OK) {
        printf("UPLOAD %u %s %u %u\n", id,
               state.state == VAULT_UPLOAD_ACTIVE      ? "ACTIVE"
               : state.state == VAULT_UPLOAD_COMMITTED ? "COMMITTED"
                                                       : "CANCELLED",
               state.received, state.size);
    }
    return r;
}
static VaultResult copy_verified(Vault *v, const Principal *p, uint32_t id, const VaultEntry *e,
                                 FILE *out) {
    EVP_MD_CTX *hash = EVP_MD_CTX_new();
    unsigned char bytes[VAULT_CHUNK], digest[32];
    unsigned len = 0;
    VaultResult r = VAULT_OK;
    if (!hash || EVP_DigestInit_ex(hash, EVP_sha256(), NULL) != 1) {
        r = VAULT_STORAGE;
    }
    for (uint32_t offset = 0; r == VAULT_OK && offset < e->size;) {
        size_t count;
        r = vault_read(v, p, id, offset, bytes, &count);
        if (r != VAULT_OK) {
            break;
        }
        if (!count || fwrite(bytes, 1, count, out) != count ||
            EVP_DigestUpdate(hash, bytes, count) != 1) {
            r = VAULT_STORAGE;
        }
        offset += (uint32_t)count;
    }
    if (r == VAULT_OK && (EVP_DigestFinal_ex(hash, digest, &len) != 1 || len != 32 ||
                          memcmp(digest, e->sha256, 32))) {
        r = VAULT_STORAGE;
    }
    EVP_MD_CTX_free(hash);
    return r;
}
static VaultResult export_file(Vault *v, const Principal *p, uint32_t id, const char *path) {
    VaultEntry e;
    VaultResult r = vault_info(v, p, id, &e);
    if (r != VAULT_OK) {
        return r;
    }
    FILE *out = fopen(path, "wbx");
    if (!out) {
        return VAULT_STORAGE;
    }
    r = copy_verified(v, p, id, &e, out);
    if (fclose(out)) {
        r = VAULT_STORAGE;
    }
    if (r != VAULT_OK) {
        remove(path);
    }
    return r;
}
static VaultResult report_entry(VaultResult r, VaultEntry *e) {
    if (r == VAULT_OK) {
        show(e);
    }
    return r;
}
static int dispatch_by_id(Vault *v, const Principal *p, int argc, char **argv,
                          VaultResult *result) {
    const char *cmd = argv[1];
    uint32_t id;
    VaultEntry e;
    if (argc < 4 || !number(argv[3], &id)) {
        return 0;
    }
    if (!strcmp(cmd, "upload-write") && argc == 6) {
        *result = write_upload(v, p, id, argv[4], argv[5]);
    } else if (!strcmp(cmd, "upload-status") && argc == 4) {
        *result = print_upload(v, p, id);
    } else if (!strcmp(cmd, "upload-finish") && argc == 4) {
        *result = report_entry(vault_upload_finish(v, p, id, &e), &e);
    } else if (!strcmp(cmd, "upload-cancel") && argc == 4) {
        *result = vault_upload_cancel(v, p, id);
    } else if (!strcmp(cmd, "category") && argc == 5) {
        *result = vault_category(v, p, id, category_name(argv[4]));
    } else if (!strcmp(cmd, "describe") && argc == 5) {
        *result = vault_description(v, p, id, argv[4]);
    } else if (!strcmp(cmd, "delete") && argc == 5 && !strcmp(argv[4], "CONFIRM")) {
        *result = vault_reclaim(v, p, id);
    } else if (!strcmp(cmd, "restore") && argc == 4) {
        *result = vault_restore(v, p, id);
    } else if (!strcmp(cmd, "info") && argc == 4) {
        *result = report_entry(vault_info(v, p, id, &e), &e);
        if (*result == VAULT_OK) {
            printf("%s\nCATEGORY %s\n", e.description, *e.category ? e.category : "-");
        }
    } else if (!strcmp(cmd, "hide") && argc == 4) {
        *result = vault_hide(v, p, id);
    } else if (!strcmp(cmd, "export") && argc == 5) {
        *result = export_file(v, p, id, argv[4]);
    } else {
        return 0;
    }
    return 1;
}
/* A syntax error exits with 2. A recognized operation, including one
 * rejected by the vault, returns its own result to the caller. */
static int dispatch(Vault *v, const Principal *p, int argc, char **argv, VaultResult *result) {
    const char *cmd = argv[1];
    VaultEntry e;
    if (!strcmp(cmd, "compact-index") && argc == 4) {
        *result = vault_compact_index(v, argv[3]);
    } else if (!strcmp(cmd, "board-set") && argc == 6) {
        *result = vault_board_set(v, p, category_name(argv[3]), argv[4], argv[5]);
    } else if (!strcmp(cmd, "import-in") && argc == 7) {
        *result = report_entry(
            vault_import_in(v, p, argv[4], argv[5], argv[6], category_name(argv[3]), &e), &e);
    } else if (!strcmp(cmd, "import") && argc == 6) {
        *result = report_entry(vault_import(v, p, argv[3], argv[4], argv[5], &e), &e);
    } else if (!strcmp(cmd, "boards") && argc == 3) {
        *result = print_boards(v, p);
    } else if (!strcmp(cmd, "audit") && argc == 3) {
        *result = print_audit(v, p);
    } else if (!strcmp(cmd, "categories") && argc == 3) {
        *result = print_categories(v, p);
    } else if (!strcmp(cmd, "search") && argc == 4) {
        *result = print_files(v, p, argv[3], NULL);
    } else if (!strcmp(cmd, "in") && argc == 4) {
        *result = print_files(v, p, "", category_name(argv[3]));
    } else if (!strcmp(cmd, "list") && argc == 3) {
        *result = print_files(v, p, NULL, NULL);
    } else if (!strcmp(cmd, "upload-start") && argc == 7) {
        *result = start_upload(v, p, argv + 3);
    } else {
        return dispatch_by_id(v, p, argc, argv, result);
    }
    return 1;
}
static int vaultctl_main(int argc, char **argv) {
    if (argc < 3) {
        goto usage;
    }
    if (!strcmp(argv[1], "init") && argc == 3) {
        VaultResult r = vault_init(argv[2]);
        printf("%s\n", vault_result_name(r));
        return r != VAULT_OK;
    }
    Vault *v = NULL;
    VaultResult r = vault_open(argv[2], &v);
    if (r != VAULT_OK) {
        fprintf(stderr, "%s\n", vault_result_name(r));
        return 1;
    }
    Principal p = {
        "local-operator", CAP_VAULT_READ | CAP_VAULT_MANAGE | CAP_VAULT_UPLOAD, 0, 0, {0}, {0}};
    int recognized = dispatch(v, &p, argc, argv, &r);
    vault_close(v);
    if (!recognized) {
        goto usage;
    }
    if (r != VAULT_OK) {
        fprintf(stderr, "%s\n", vault_result_name(r));
    }
    return r != VAULT_OK;
usage:
    fprintf(
        stderr,
        "usage: vaultctl board-set ROOT PATH_OR_MINUS READ_ACL UPLOAD_ACL | boards ROOT | import-in ROOT CATEGORY_OR_MINUS SOURCE NAME DESCRIPTION | init ROOT | import ROOT SOURCE NAME DESCRIPTION | list ROOT | info ROOT ID | hide ROOT ID | export ROOT ID NEW_DESTINATION | category ROOT ID NAME_OR_MINUS | categories ROOT | search ROOT QUERY | in ROOT CATEGORY_OR_MINUS | describe ROOT ID TEXT | restore ROOT ID | audit ROOT | upload-start ROOT SIZE SHA256 NAME DESCRIPTION | upload-write ROOT ID OFFSET CHUNK_FILE | upload-status ROOT ID | upload-finish ROOT ID | upload-cancel ROOT ID\n");
    return 2;
}

#ifdef _WIN32
#include <windows.h>
int wmain(int argc, wchar_t **wide) {
    char **args = calloc((size_t)argc + 1, sizeof(*args));
    if (!args) {
        return 1;
    }
    int ok = 1;
    for (int i = 0; i < argc; i++) {
        int n = WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, NULL, 0, NULL, NULL);
        if (n <= 0 || !(args[i] = malloc((size_t)n))) {
            ok = 0;
            break;
        }
        if (!WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, args[i], n, NULL, NULL)) {
            ok = 0;
            break;
        }
    }
    int result = ok ? vaultctl_main(argc, args) : 1;
    for (int i = 0; i < argc; i++) {
        free(args[i]);
    }
    free(args);
    return result;
}
#else
int main(int argc, char **argv) {
    return vaultctl_main(argc, argv);
}
#endif
