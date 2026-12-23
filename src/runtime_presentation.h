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

/** Load legacy menus then help, before member ID and storage setup.
 * Explicit directories are required. Only call during normal startup.
 * @return Zero on success, exit status 2 on failure. Do not retry in process.
 */
int runtime_load_legacy_menus(const RuntimeOptions *options);

/** Load site messages, login text and banner after setting the time zone.
 * Both loaders borrow options and populate process-wide display buffers.
 * @return Zero on success, exit status 2 on failure. Do not retry in process.
 */
int runtime_load_site_text(const RuntimeOptions *options);

#endif
