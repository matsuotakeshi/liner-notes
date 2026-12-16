#ifndef VAULT_BRIDGE_H
#define VAULT_BRIDGE_H
#include "principal.h"
#include "board.h"
#include <stddef.h>
#include "vault_commands.h"
int vault_bridge_open(const char *directory);
void vault_bridge_close(void);
/* Thin application adapter. The current board worker supplies its identity
 * provider; the vault library never reads an account or article store. */
void vault_bridge_execute(IdentityProvider identity, uint32_t user, uint32_t epoch, int operation,
                          uint32_t id, const char *argument, BoardResult *);
void vault_bridge_transfer(IdentityProvider, uint32_t user, uint32_t epoch, const char *line,
                           unsigned protocol, BoardResult *);
void vault_bridge_guard(int (*guard)(void *), void *context);
void vault_bridge_binary(IdentityProvider, const BoardRequest *, BoardResult *);
#endif
