#ifndef LINER_RUNTIME_PRESENTATION_H
#define LINER_RUNTIME_PRESENTATION_H

/** @file
 * @brief One-time configuration shared by startup and resource validation.
 */
#include "runtime_options.h"
#include "session_ui.h"

/** @brief Apply the UI policy and select the default language before opening services.
 * Only normal startup may recover from a failed explicit catalog load and
 * allow a substitute language. Validation requires an explicit directory.
 * @param[in,out] options Borrowed startup settings. On success the session
 *                        language holds the legacy Japanese or English mapping
 *                        of the selected tag, not necessarily the tag itself.
 * @param[in,out] ui Initialized registry. The policy can change even on error.
 * @param[in] program Borrowed executable path used to locate stock menus.
 * @param[in] argc Remaining argument count including the program slot.
 * @return Zero on success, 2 on failure. Exit after validation or failure.
 *         Do not retry with partially configured process-wide resources.
 */
int runtime_configure_presentation(RuntimeOptions *options, SessionUiConfig *ui,
                                   const char *program, int argc);

/** @brief Load legacy menus then help, before member ID and storage setup.
 * @param[in] options Borrowed directories and flags. Missing default files
 *                    are optional. Explicit paths require files except for
 *                    the optional LINECONF topic. Only use at normal startup.
 * @return Zero on success, exit status 2 on failure. Do not retry in process.
 */
int runtime_load_legacy_menus(const RuntimeOptions *options);

/** @brief Load site messages, login text and banner after setting the time zone.
 * @param[in] options Borrowed paths for process-wide display buffers.
 *                    A failed load does not roll back earlier loaders.
 * @return Zero on success, exit status 2 on failure. Do not retry in process.
 */
int runtime_load_site_text(const RuntimeOptions *options);

#endif
