#ifndef LINER_RUNTIME_PRESENTATION_H
#define LINER_RUNTIME_PRESENTATION_H

/** @file
 * @brief One-time configuration shared by startup and resource validation.
 */
#include "runtime_options.h"
#include "session_ui.h"

/** Apply the UI policy and select the default language before opening services.
 * argc includes the program slot after removal of leading options. Validation
 * mode requires an explicit catalog and never falls back to the stock display.
 * ui holds the caller's initial registry. On success legacy receives the
 * Japanese or English default passed to new sessions. A failure may leave
 * the registry and display services partially configured, so do not retry.
 * @return Exit status. Stop on error or after a validation-only invocation.
 */
int runtime_configure_presentation(const RuntimeOptions *options, SessionUiConfig *ui,
                                    Language *legacy, const char *program, int argc);

#endif
