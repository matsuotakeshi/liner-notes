TERMINAL_SOURCES=src/terminal.c src/terminal_charset.c
TERMINAL_HEADERS=src/terminal.h src/terminal_cells.h src/terminal_charset.h src/terminal_encoding.h src/command_word.h
ICONV_LIBS?=
BOARD_WORKER_SOURCES= src/board.c src/board_feature_store.c src/board_request.c src/board_mail.c src/board_mail_pages.c src/board_article.c src/board_article_pages.c src/board_traversal.c src/board_vs.c src/board_wani.c src/board_net_cock.c src/board_subscriptions.c src/board_member.c src/board_member_pages.c src/board_authentication.c src/board_chat.c src/board_vault.c src/board_conference.c src/board_worker.c src/board_completion.c src/board_dispatch.c src/storage_health.c src/member_display_name.c src/group_epoch.c src/board_record.c src/board_thread.c src/board_journal.c src/board_index.c src/board_store.c src/board_access.c src/board_moves.c src/board_management.c src/link_adapter.c src/board_link.c src/board_deletions.c src/catalog_group_store.c src/application_store.c src/member_settings_store.c src/mmm_notes_store.c src/board_job.c
ARTICLE_CORE_SOURCES= src/article_core.c src/article_post_core.c src/article_board_core.c src/article_moderation_core.c src/article_page_core.c
MEMBER_CORE_SOURCES= src/member_core.c src/member_profile_core.c src/member_settings_core.c
MEMBER_JOURNAL_HEADERS = src/member_id_format.h src/journal_retention.h src/member_index.h src/member_journal.h src/member_frame.h src/group_bits.h src/members.h src/member_startup.h src/preference_record.h src/record_bytes.h src/terminal_limits.h src/registration_policy.h src/chat_preferences.h src/db_index.h src/journal_lock.h src/journal_io.h src/member_record.h src/storage_sqlite.h src/member_login.h src/member_keys.h src/hex_lower.h
# The publication fault test directly includes the units it instruments.
VAULT_SOURCES= src/vault.c src/vault_index.c src/vault_snapshot.c src/vault_browse.c src/vault_upload.c src/vault_board_settings.c src/vault_file_edit.c src/vault_access.c src/vault_board_view.c src/vault_files.c src/vault_payload.c src/vault_staging.c src/vault_disk_usage.c src/vault_catalog.c src/vault_file_state.c src/vault_record.c src/vault_filter.c src/vault_policy.c
SESSION_SOURCES= src/session_display.c src/session_display_lists.c src/session_display_settings.c src/session.c src/session_ui.c src/session_menu_layout.c src/session_rtbbs.c src/session_mmm.c src/session_mmm_commands.c src/session_mash.c src/session_mmm_editor.c src/session_mmm_results.c src/session_mmm_menu.c src/session_mmm_extensions.c src/session_mmm_services.c src/session_mmm_filer.c src/session_mmm_notes.c src/session_mmm_reader.c src/session_mmm_scan.c src/session_mmm_mail.c src/session_mmm_transfer.c src/session_mmm_personal.c src/session_mmm_chat.c src/session_mmm_conference.c src/session_ktbbs.c src/session_ktbbs_reader.c src/session_ktbbs_display.c src/ktbbs_input.c src/session_big_model.c src/session_big_model_display.c src/big_model_input.c src/session_wani_bbs.c src/session_wani_bbs_reader.c src/session_wani_bbs_topic.c src/session_wani_bbs_editor.c src/session_wani_bbs_display.c src/wani_bbs_input.c src/session_net_cock.c src/session_net_cock_reader.c src/session_net_cock_mail.c src/session_net_cock_display.c src/net_cock_input.c src/session_vs.c src/session_vs_results.c src/session_vs_editor.c src/session_vs_telegram.c src/session_vs_display.c src/vs_input.c src/session_wwiv.c src/session_wwiv_reader.c src/session_wwiv_display.c src/session_wwiv_pds.c src/wwiv_input.c src/session_erika_k.c src/session_erika_k_board.c src/erika_k_input.c src/session_conference.c src/mmm_input.c src/session_auth.c src/session_board.c src/session_chat.c src/session_classic.c src/session_classic_files.c src/session_commands.c src/session_connector.c src/session_web_view.c src/session_web_request.c src/session_web_response.c src/session_web_frame.c src/session_web_update.c src/session_editor.c src/session_extended.c src/session_mail.c src/session_members.c src/session_menu.c src/session_output.c src/session_parse.c src/session_reading.c src/session_results.c src/session_services.c src/session_settings.c src/session_transfer.c src/session_transfer_request.c src/session_transfer_input.c src/session_batch_request.c src/session_check_request.c src/session_vault_input.c src/session_vault_request.c src/session_vault.c

CONNECTION_PROTOCOL_SOURCE= src/connection_protocol.c
UI_FORMAT_SOURCES= src/ui.c src/ui_lists.c src/ui_reports.c
DISPLAY_SOURCES= src/display_resources.c src/display_stock.c src/display_fields.c src/display_template.c
CC?=cc
PYTHON?=python3
PREFIX?=/usr/local
DESTDIR?=
CFLAGS?=-O2 -g
CPPFLAGS?=
LDFLAGS?=
SQLITE_CFLAGS?=-I/usr/local/include
SQLITE_LIBS?=-L/usr/local/lib -lsqlite3
LDLIBS?=
PTY_LIBS?=-lutil
# Standard builds include libssh. Listening still requires a port and host key.
# For a deliberate compatibility build, clean and set both variables empty.
SSH_CFLAGS?=-DLINER_SSH
SSH_LIBS?=-lssh


all: runtime vaultctl memberctl dbconvert liner-notes-door-lock

runtime test-adapters test-member-core test-member-settings-store: src/locale_tag.h src/display_theme.h
runtime test-adapters test-ui-format: src/ui_format_internal.h
runtime test-adapters test-session-ui-lifecycle test-display-catalog: src/display_resources.h src/display_stock.h src/display_fields.h src/display_registry.inc src/display_guides.def
runtime test-adapters test-session-ui-lifecycle test-display-catalog test-display-template: src/utf8_scalar.h
runtime test-adapters test-session-ui-lifecycle test-ui-format: src/display_line.h
runtime test-adapters: src/session_display.h src/display_template.h src/catalog_types.h

liner-notes-door-lock: src/door_lock_helper.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror src/door_lock_helper.c -o liner-notes-door-lock

# Explicit Solaris candidate target, excluded from ordinary builds.
liner-notes-solaris-door-child: solaris/door_solaris_child.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror solaris/door_solaris_child.c -o $@

runtime: liner-notes-door-lock

test-doctor:
	$(PYTHON) tests/test_doctor.py

check: test-doctor

test-doctor-runtime: runtime
	$(PYTHON) tests/test_doctor_runtime.py ./runtime

check: test-doctor-runtime test-package-menu

test-package-menu: runtime dbconvert
	$(PYTHON) tests/test_package_menu_flow.py ./runtime ./dbconvert

runtime test-adapters: src/board_feature_store.h src/link_schema.h

dbconvert: src/dbconvert.c src/storage_sqlite.c src/storage_sqlite.h src/storage_records.inc
	$(CC) $(CPPFLAGS) $(SQLITE_CFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror src/dbconvert.c src/storage_sqlite.c -pthread -lcrypto $(SQLITE_LIBS) -o dbconvert

runtime: Makefile src/ssh_transport.c src/ssh_transport.h src/member_keys.h src/session_internal.h src/session_web_response.h src/session_web_request.h src/session_web_frame.h src/doors.c src/door_core.c src/door_config.c src/door_protocol.c src/doors.h src/door_lock.c src/door_lock.h src/db_index.h src/board_feature_store.h src/mail_attachments.h src/profile_store.h src/download.h src/userlog.h src/userlog_read.h src/app_limits.h src/durable.h src/activity.h src/store_limits.h src/content_limits.h src/date_filter.h src/date_display.h src/zmodem_host.c src/zmodem_host.h src/runtime.c src/runtime_options.c src/runtime_presentation.c src/runtime_site.c src/runtime_limit_config.c src/runtime_socket.c src/runtime_io.c src/runtime_peers.c src/runtime_report.c src/runtime_services.c src/runtime_completion.c src/runtime_queue.c src/runtime_watch.c src/runtime_effects.c src/runtime_stream.c src/runtime_door.c src/runtime_zmodem.c src/runtime_deadlines.c src/runtime_records.c src/runtime_lifecycle.c src/runtime_interactive.c src/runtime_channel.c src/runtime_poll.c src/runtime_transfer.c src/runtime_display.c src/runtime_userlog.c src/runtime_userlog.h src/runtime_options.h src/runtime_presentation.h src/runtime_site.h src/runtime_limit_config.h src/runtime_socket.h src/runtime_io.h src/runtime_peers.h src/runtime_report.h src/runtime_services.h src/runtime_completion.h src/runtime_queue.h src/runtime_watch.h src/runtime_effects.h src/runtime_stream.h src/runtime_door.h src/runtime_zmodem.h src/runtime_deadlines.h src/runtime_records.h src/runtime_lifecycle.h src/runtime_interactive.h src/runtime_channel.h src/runtime_poll.h src/runtime_transfer.h src/runtime_display.h src/connection_core.c src/download.c src/download_core.c src/download_store.c src/userlog.c src/activity.c src/activity_core.c src/activity_store.c src/catalog_core.c src/catalog_group_core.c src/catalog_policy_core.c src/board_topology_core.c src/board_moves.h src/board_management.h src/board_request.h src/board_mail.h src/board_mail_pages.h src/board_article.h src/board_article_pages.h src/board_traversal.h src/board_member.h src/board_member_pages.h src/board_authentication.h src/board_chat.h src/board_vault.h src/board_conference.h src/board_worker.h src/board_dispatch.h src/board_record.h src/board_thread.h src/board_journal.h src/board_index.h src/board_store.h src/board_access.h $(BOARD_WORKER_SOURCES) $(ARTICLE_CORE_SOURCES) src/mmm_scan_cursor.c src/mmm_notes_core.c src/conference_core.c $(MEMBER_CORE_SOURCES) src/authentication_core.c src/authentication_form.c src/link_core.c src/mail_core.c src/board.h src/members.c src/member_startup.c src/member_index.c src/member_record.c src/member_snapshot.c $(MEMBER_JOURNAL_HEADERS) src/members.h src/member_startup.h src/profile_store.c src/member_fields.c src/board_policy.c src/board_policy.h src/catalog.c src/catalog.h $(UI_FORMAT_SOURCES) src/menu.c src/menu.h src/ui.h src/messages.c src/messages.h src/locales/ja.def src/locales/en.def $(SESSION_SOURCES) $(DISPLAY_SOURCES) $(CONNECTION_PROTOCOL_SOURCE) src/session_core.c src/session_policy_core.c src/form_flow_core.c src/message_flow_core.c src/list_navigation_core.c src/list_navigation_protocol.c src/mail_navigation_core.c src/preference_core.c src/traversal_core.c src/traversal_protocol.c src/batch_core.c src/batch_protocol.c src/editor_commands.c src/editor_view.c src/connector_protocol.c src/classic_input.c src/terminal_pager.c src/connector_core.c src/notification_core.c src/editor_core.c src/session.h $(TERMINAL_SOURCES) src/terminal.h $(TERMINAL_HEADERS) src/telnet.c src/telnet.h src/moderation.c src/extras.c $(VAULT_SOURCES) src/board_password.c src/vault_bridge.c src/vault_query_core.c src/vault_management_core.c src/identity_legacy.c src/vault_transfer.c src/transfer_line.c src/vault_worker.c src/chat.c src/chat_core.c src/moderation.h src/extras.h src/vault.h src/vault_bridge.h src/principal.h src/identity_legacy.h src/transfer.h src/transfer_line.h src/vault_worker.h src/vault_worker_session.h src/chat.h src/chat_preferences.h src/mail_files.c src/mail_files.h src/mailbox.c src/mailbox.h
	$(CC) $(CPPFLAGS) $(SQLITE_CFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -pthread $(SSH_CFLAGS) src/ssh_transport.c src/doors.c src/door_core.c src/door_config.c src/door_protocol.c src/door_lock.c src/zmodem_host.c src/runtime.c src/runtime_options.c src/runtime_presentation.c src/runtime_site.c src/runtime_limit_config.c src/runtime_socket.c src/runtime_io.c src/runtime_peers.c src/runtime_report.c src/runtime_services.c src/runtime_completion.c src/runtime_queue.c src/runtime_watch.c src/runtime_effects.c src/runtime_stream.c src/runtime_door.c src/runtime_zmodem.c src/runtime_deadlines.c src/runtime_records.c src/runtime_lifecycle.c src/runtime_interactive.c src/runtime_channel.c src/runtime_poll.c src/runtime_transfer.c src/runtime_display.c src/runtime_userlog.c src/connection_core.c src/download.c src/download_core.c src/download_store.c src/userlog.c src/activity.c src/activity_core.c src/activity_store.c src/catalog_core.c src/catalog_group_core.c src/catalog_policy_core.c src/board_topology_core.c $(BOARD_WORKER_SOURCES) $(ARTICLE_CORE_SOURCES) src/mmm_scan_cursor.c src/mmm_notes_core.c src/conference_core.c $(MEMBER_CORE_SOURCES) src/authentication_core.c src/authentication_form.c src/link_core.c src/mail_core.c src/members.c src/member_startup.c src/member_index.c src/member_record.c src/member_snapshot.c src/profile_store.c src/member_fields.c src/board_policy.c src/catalog.c $(UI_FORMAT_SOURCES) src/menu.c src/messages.c $(SESSION_SOURCES) $(DISPLAY_SOURCES) $(CONNECTION_PROTOCOL_SOURCE) src/session_core.c src/session_policy_core.c src/form_flow_core.c src/message_flow_core.c src/list_navigation_core.c src/list_navigation_protocol.c src/mail_navigation_core.c src/preference_core.c src/traversal_core.c src/traversal_protocol.c src/batch_core.c src/batch_protocol.c src/editor_commands.c src/editor_view.c src/connector_protocol.c src/classic_input.c src/terminal_pager.c src/connector_core.c src/notification_core.c src/editor_core.c $(TERMINAL_SOURCES) src/telnet.c src/moderation.c src/extras.c $(VAULT_SOURCES) src/board_password.c src/vault_bridge.c src/vault_query_core.c src/vault_management_core.c src/identity_legacy.c src/vault_transfer.c src/transfer_line.c src/vault_worker.c src/chat.c src/chat_core.c src/mail_files.c src/mailbox.c $(PTY_LIBS) -lcrypto $(SQLITE_LIBS) $(LDLIBS) src/storage_sqlite.c $(SQLITE_CFLAGS) -pthread -lcrypto $(SQLITE_LIBS) $(SSH_LIBS) $(ICONV_LIBS) -o runtime

test-adapters: src/session_internal.h src/session_web_response.h src/session_web_request.h src/session_web_frame.h src/db_index.h src/board_feature_store.h src/mail_attachments.h src/profile_store.h src/download.h src/userlog.h src/userlog_read.h src/app_limits.h src/durable.h src/activity.h src/store_limits.h src/content_limits.h src/date_filter.h src/date_display.h tests/test_adapters.c tests/test_session_operations.c tests/test_session_ui.c tests/test_web_view.c tests/test_web_request.c tests/test_web_update.c tests/test_session_connector.c tests/test_session_transfer.c tests/test_session_extended.c tests/test_session_menu.c tests/test_session_classic.c tests/test_session_editor.c tests/test_session_mail.c tests/test_session_reading.c tests/test_session_chat.c tests/test_session_services.c tests/test_session_vault.c tests/test_session_results.c $(SESSION_SOURCES) $(DISPLAY_SOURCES) $(CONNECTION_PROTOCOL_SOURCE) src/session_core.c src/session_policy_core.c src/form_flow_core.c src/message_flow_core.c src/list_navigation_core.c src/list_navigation_protocol.c src/mail_navigation_core.c src/preference_core.c src/traversal_core.c src/traversal_protocol.c src/batch_core.c src/batch_protocol.c src/editor_commands.c src/editor_view.c src/connector_protocol.c src/classic_input.c src/terminal_pager.c src/connector_core.c src/notification_core.c src/editor_core.c src/session.h $(TERMINAL_SOURCES) src/terminal.h $(TERMINAL_HEADERS) src/telnet.c src/telnet.h $(UI_FORMAT_SOURCES) src/menu.c src/menu.h src/messages.c src/messages.h src/locales/ja.def src/locales/en.def src/download.c src/download_core.c src/download_store.c src/userlog.c src/activity.c src/activity_core.c src/activity_store.c src/catalog_core.c src/catalog_group_core.c src/catalog_policy_core.c src/board_topology_core.c src/board_moves.h src/board_management.h src/board_request.h src/board_mail.h src/board_mail_pages.h src/board_article.h src/board_article_pages.h src/board_traversal.h src/board_member.h src/board_member_pages.h src/board_authentication.h src/board_chat.h src/board_vault.h src/board_conference.h src/board_worker.h src/board_dispatch.h src/board_record.h src/board_thread.h src/board_journal.h src/board_index.h src/board_store.h src/board_access.h $(BOARD_WORKER_SOURCES) $(ARTICLE_CORE_SOURCES) src/mmm_scan_cursor.c src/mmm_notes_core.c src/conference_core.c $(MEMBER_CORE_SOURCES) src/authentication_core.c src/authentication_form.c src/link_core.c src/mail_core.c src/members.c src/member_startup.c src/member_index.c src/member_record.c src/member_snapshot.c $(MEMBER_JOURNAL_HEADERS) src/profile_store.c src/member_fields.c src/board_policy.c src/board_policy.h src/catalog.c src/moderation.c src/extras.c $(VAULT_SOURCES) src/board_password.c src/vault_bridge.c src/vault_query_core.c src/vault_management_core.c src/identity_legacy.c src/vault_transfer.c src/transfer_line.c src/vault_worker.c src/chat.c src/chat_core.c src/moderation.h src/extras.h src/vault.h src/vault_bridge.h src/principal.h src/identity_legacy.h src/transfer.h src/transfer_line.h src/vault_worker.h src/vault_worker_session.h src/chat.h src/chat_preferences.h src/mail_files.c src/mail_files.h src/mailbox.c src/mailbox.h
	$(CC) $(CPPFLAGS) $(SQLITE_CFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -pthread -Isrc tests/test_adapters.c tests/test_session_operations.c tests/test_session_ui.c tests/test_web_view.c tests/test_web_request.c tests/test_web_update.c tests/test_session_connector.c tests/test_session_transfer.c tests/test_session_extended.c tests/test_session_menu.c tests/test_session_classic.c tests/test_session_editor.c tests/test_session_mail.c tests/test_session_reading.c tests/test_session_chat.c tests/test_session_services.c tests/test_session_vault.c tests/test_session_results.c $(SESSION_SOURCES) $(DISPLAY_SOURCES) $(CONNECTION_PROTOCOL_SOURCE) src/session_core.c src/session_policy_core.c src/form_flow_core.c src/message_flow_core.c src/list_navigation_core.c src/list_navigation_protocol.c src/mail_navigation_core.c src/preference_core.c src/traversal_core.c src/traversal_protocol.c src/batch_core.c src/batch_protocol.c src/editor_commands.c src/editor_view.c src/connector_protocol.c src/classic_input.c src/terminal_pager.c src/connector_core.c src/notification_core.c src/editor_core.c $(TERMINAL_SOURCES) src/telnet.c $(UI_FORMAT_SOURCES) src/menu.c src/messages.c src/download.c src/download_core.c src/download_store.c src/userlog.c src/activity.c src/activity_core.c src/activity_store.c src/catalog_core.c src/catalog_group_core.c src/catalog_policy_core.c src/board_topology_core.c $(BOARD_WORKER_SOURCES) $(ARTICLE_CORE_SOURCES) src/mmm_scan_cursor.c src/mmm_notes_core.c src/conference_core.c $(MEMBER_CORE_SOURCES) src/authentication_core.c src/authentication_form.c src/link_core.c src/mail_core.c src/members.c src/member_startup.c src/member_index.c src/member_record.c src/member_snapshot.c src/profile_store.c src/member_fields.c src/board_policy.c src/catalog.c src/moderation.c src/extras.c $(VAULT_SOURCES) src/board_password.c src/vault_bridge.c src/vault_query_core.c src/vault_management_core.c src/identity_legacy.c src/vault_transfer.c src/transfer_line.c src/vault_worker.c src/chat.c src/chat_core.c src/mail_files.c src/mailbox.c $(PTY_LIBS) -lcrypto $(SQLITE_LIBS) $(LDLIBS) src/storage_sqlite.c $(SQLITE_CFLAGS) -pthread -lcrypto $(SQLITE_LIBS) $(ICONV_LIBS) -o test-adapters

test: test-userlog test-chat runtime vaultctl test-adapters test-vault-core test-upload-core test-transfer-connector
	$(PYTHON) tests/test_userlog.py ./test-userlog
	./test-chat
	./test-adapters
	$(PYTHON) tests/test_session_operations.py ./test-adapters
	./test-transfer-connector
	$(PYTHON) tests/test_vault_core.py ./test-vault-core
	$(PYTHON) tests/test_vault_journal.py ./vaultctl
	$(PYTHON) tests/test_vault.py ./runtime ./vaultctl
	$(PYTHON) tests/test_vault_catalog.py ./runtime ./vaultctl
	$(PYTHON) tests/test_vault_manage.py ./runtime ./vaultctl
	$(PYTHON) tests/test_vault_boards.py ./runtime ./vaultctl
	$(PYTHON) tests/test_upload_core.py ./test-upload-core
	$(PYTHON) tests/test_upload.py ./runtime ./vaultctl
	$(PYTHON) tests/test_network_transfer.py ./runtime ./vaultctl
	$(PYTHON) tests/test_binary_transfer.py ./runtime ./vaultctl
	$(PYTHON) tests/test_vault_worker.py ./runtime ./vaultctl
	$(PYTHON) tests/test_transfer_workflows.py
	$(PYTHON) tests/test_zmodem_relay.py
	$(PYTHON) tests/test_zmodem_workflows.py
	$(PYTHON) tests/test_zmodem_recovery.py
	$(PYTHON) tests/test_chat.py ./runtime
	$(PYTHON) tests/test_chat_core.py ./runtime
	$(PYTHON) tests/test_talk.py ./runtime
	$(PYTHON) tests/test_chat_controls.py ./runtime
	$(PYTHON) tests/test_chat_preferences.py ./runtime
	$(PYTHON) tests/test_chat_kick.py ./runtime
	$(PYTHON) tests/test_outside_talk.py ./runtime
	$(PYTHON) tests/test_stage67.py ./runtime ./vaultctl
	$(PYTHON) tests/test_stage67_database.py ./runtime
	$(PYTHON) tests/test_stage67_ui.py ./runtime ./vaultctl
	$(PYTHON) tests/test_news_contact.py ./runtime
	$(PYTHON) tests/test_large_content.py ./runtime
	$(PYTHON) tests/test_stage60.py ./runtime
	$(PYTHON) tests/test_stage60_ui.py ./runtime
	$(PYTHON) tests/test_stage60_safety.py ./runtime
	$(PYTHON) tests/test_stage59.py ./runtime ./vaultctl
	$(PYTHON) tests/test_log_retention.py ./runtime ./vaultctl
	$(PYTHON) tests/test_stage58.py ./runtime ./vaultctl
	$(PYTHON) tests/test_stage58_ui.py ./runtime ./vaultctl
	$(PYTHON) tests/test_stage57.py ./runtime ./vaultctl
	$(PYTHON) tests/test_stage57_limits.py ./runtime ./vaultctl
	$(PYTHON) tests/test_limits.py ./runtime
	$(PYTHON) tests/test_stage56_ui.py ./runtime
	$(PYTHON) tests/test_mail.py ./runtime
	$(PYTHON) tests/test_mail_attachments.py ./runtime
	$(PYTHON) tests/test_mail_draft.py ./runtime
	$(PYTHON) tests/test_mail_service.py ./runtime
	$(PYTHON) tests/test_mail_reading.py ./runtime
	$(PYTHON) tests/test_mail_resources.py ./runtime
	$(PYTHON) tests/test_mail_delivery.py ./runtime
	$(PYTHON) tests/test_editor_documents.py ./runtime
	$(PYTHON) tests/test_editor_core.py ./runtime
	$(PYTHON) tests/test_reading_settings.py ./runtime ./vaultctl
	$(PYTHON) tests/test_mail_draft_notice.py ./runtime
	$(PYTHON) tests/test_mail_arrival.py ./runtime
	$(PYTHON) tests/test_mail_notify.py ./runtime
	$(PYTHON) tests/test_runtime.py ./runtime
	$(PYTHON) tests/test_listener_restart.py ./runtime
	$(PYTHON) tests/test_bind.py ./runtime
	$(PYTHON) tests/test_ssh_entry.py ./runtime
	$(PYTHON) tests/test_daemon.py ./runtime
	$(PYTHON) tests/test_board.py ./runtime
	$(PYTHON) tests/test_notes.py ./runtime
	$(PYTHON) tests/test_board_records.py ./runtime
	$(PYTHON) tests/test_members.py ./runtime
	$(PYTHON) tests/test_catalog.py ./runtime
	$(PYTHON) tests/test_rights.py ./runtime
	$(PYTHON) tests/test_ui.py ./runtime
	$(PYTHON) tests/test_i18n.py ./runtime
	$(PYTHON) tests/test_telnet.py ./runtime
	$(PYTHON) tests/test_telnet_client.py ./runtime
	$(PYTHON) tests/test_moderation.py ./runtime
	$(PYTHON) tests/test_visibility.py ./runtime
	$(PYTHON) tests/test_suspension.py ./runtime
	$(PYTHON) tests/test_audit.py ./runtime
	$(PYTHON) tests/test_content_audit.py ./runtime
	$(PYTHON) tests/test_audit_filters.py ./runtime
	$(PYTHON) tests/test_menu_files.py ./runtime
	$(PYTHON) tests/test_password.py ./runtime
	$(PYTHON) tests/test_search.py ./runtime
	$(PYTHON) tests/test_pager.py ./runtime
	$(PYTHON) tests/test_preferences.py ./runtime
	$(PYTHON) tests/test_list_pager.py ./runtime
	$(PYTHON) tests/test_preview.py ./runtime
	$(PYTHON) tests/test_draft_edit.py ./runtime
	$(PYTHON) tests/test_draft_undo.py ./runtime
	$(PYTHON) tests/test_saved_draft.py ./runtime
	$(PYTHON) tests/test_draft_notice.py ./runtime
	$(PYTHON) tests/test_board_unread.py ./runtime
	$(PYTHON) tests/test_next_board.py ./runtime
	$(PYTHON) tests/test_thread_unread.py ./runtime
	$(PYTHON) tests/test_unread_threads.py ./runtime
	$(PYTHON) tests/test_login_unread.py ./runtime
	$(PYTHON) tests/test_help.py ./runtime
	$(PYTHON) tests/test_help_release.py ./runtime
	$(PYTHON) tests/test_extended.py ./runtime
	$(PYTHON) tests/test_profile_service.py ./runtime
	$(PYTHON) tests/test_application_review.py ./runtime

vaultctl: src/vaultctl.c $(VAULT_SOURCES) src/board_password.c src/vault.h src/principal.h
	$(CC) $(CPPFLAGS) $(SQLITE_CFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror src/vaultctl.c $(VAULT_SOURCES) src/board_password.c -lcrypto $(SQLITE_LIBS) $(LDLIBS) src/storage_sqlite.c $(SQLITE_CFLAGS) -pthread -lcrypto $(SQLITE_LIBS) -o vaultctl

test-vault-core: tests/test_vault_core.c $(VAULT_SOURCES) src/board_password.c src/vault.h src/principal.h
	$(CC) $(CPPFLAGS) $(SQLITE_CFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_vault_core.c $(VAULT_SOURCES) src/board_password.c -lcrypto $(SQLITE_LIBS) $(LDLIBS) src/storage_sqlite.c $(SQLITE_CFLAGS) -pthread -lcrypto $(SQLITE_LIBS) -o test-vault-core

# Include the journal and payload stream together to inject I/O failures.
.PHONY: test-vault-scan
check: test-vault-scan
test-vault-scan: tests/test_vault_scan.c src/vault_disk_usage.c src/vault_disk_usage.h src/vault_files.h src/vault_paths.h src/vault_policy.h src/vault_policy.c src/vault_types.h src/app_limits.h src/decimal_input.h src/content_limits.h src/group_bits.h src/utf8_plain.h src/principal.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_vault_scan.c src/vault_policy.c -o test-vault-scan
	$(PYTHON) -c "import subprocess, tempfile; tmp = tempfile.TemporaryDirectory(); subprocess.run(['./test-vault-scan', tmp.name], check=True); tmp.cleanup()"

.PHONY: test-vault-publication
check: test-vault-publication
test-vault-publication: src/transfer.h src/vault_transfer.c src/upload_status.h
	$(CC) $(CPPFLAGS) $(SQLITE_CFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_vault_publication.c src/vault_transfer.c src/vault_access.c src/vault_board_view.c src/vault_files.c src/vault_disk_usage.c src/vault_catalog.c src/vault_file_state.c src/vault_record.c src/vault_filter.c src/vault_policy.c src/board_password.c -lcrypto $(SQLITE_LIBS) $(LDLIBS) src/storage_sqlite.c $(SQLITE_CFLAGS) -pthread -lcrypto $(SQLITE_LIBS) -o test-vault-publication
	$(PYTHON) -c "import subprocess, tempfile; tmp = tempfile.TemporaryDirectory(); subprocess.run(['./test-vault-publication', tmp.name], check=True); tmp.cleanup()"

test-upload-core: tests/test_upload_core.c $(VAULT_SOURCES) src/board_password.c src/vault.h src/principal.h
	$(CC) $(CPPFLAGS) $(SQLITE_CFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_upload_core.c $(VAULT_SOURCES) src/board_password.c -lcrypto $(SQLITE_LIBS) $(LDLIBS) src/storage_sqlite.c $(SQLITE_CFLAGS) -pthread -lcrypto $(SQLITE_LIBS) -o test-upload-core

test-transfer-connector: tests/test_transfer_connector.c src/transfer_line.c src/transfer_line.h src/transfer.h src/vault.h src/principal.h
	$(CC) $(CPPFLAGS) $(SQLITE_CFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_transfer_connector.c src/transfer_line.c -lcrypto $(SQLITE_LIBS) $(LDLIBS) src/storage_sqlite.c $(SQLITE_CFLAGS) -pthread -lcrypto $(SQLITE_LIBS) -o test-transfer-connector

# Optional interoperability checks: use explicit trusted lrzsz 0.13.1 paths.
LRZ?=lrz
LSZ?=lsz
test-zmodem: runtime vaultctl test-zhost
	$(PYTHON) tests/test_zmodem_cleanup_wait.py
	$(PYTHON) tests/test_transfer_fixture_cleanup.py
	$(PYTHON) tests/test_transfer_terminal.py
	./test-zhost
	$(PYTHON) tests/test_system_control.py ./runtime ./vaultctl
	$(PYTHON) tests/test_zmodem.py ./runtime ./vaultctl $(LRZ) $(LSZ)
	$(PYTHON) tests/test_zmodem_menu.py ./runtime ./vaultctl $(LRZ) $(LSZ)
	$(PYTHON) tests/test_wwiv_transfer.py ./runtime ./vaultctl $(LRZ) $(LSZ)
	$(PYTHON) tests/test_erika_k_transfer.py ./runtime ./vaultctl $(LRZ) $(LSZ)
	$(PYTHON) tests/test_zmodem_mail.py ./runtime ./vaultctl $(LRZ) $(LSZ)
	$(PYTHON) tests/test_zmodem_batch_resume.py ./runtime ./vaultctl $(LRZ) $(LSZ)
	$(PYTHON) tests/test_zupload_retry.py ./runtime ./vaultctl $(LRZ) $(LSZ)
	$(PYTHON) tests/test_zmodem_resume_defaults.py ./runtime ./vaultctl $(LRZ) $(LSZ)

test-chat: tests/test_chat.c src/chat.c src/chat_core.c src/chat.h src/chat_preferences.h
	$(CC) $(CPPFLAGS) $(SQLITE_CFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_chat.c src/chat.c src/chat_core.c src/storage_sqlite.c $(SQLITE_CFLAGS) -pthread -lcrypto $(SQLITE_LIBS) -o test-chat

test-zhost: tests/test_zhost.c src/zmodem_host.c src/zmodem_host.h src/download.h src/userlog.h src/userlog_read.h src/app_limits.h
	$(CC) $(CPPFLAGS) $(SQLITE_CFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_zhost.c src/storage_sqlite.c $(SQLITE_CFLAGS) -pthread -lcrypto $(SQLITE_LIBS) -o test-zhost

# Real-wire 1GiB/16-file tests plus sparse 16GiB staging boundary.
test-zmodem-limits: vaultctl
	$(PYTHON) tests/test_zmodem_limits.py $(LRZ) $(LSZ)
	$(PYTHON) tests/test_stage64_gib.py ./vaultctl

test-userlog: tests/test_userlog.c src/userlog.c src/userlog.h src/userlog_read.h src/durable.h src/app_limits.h src/runtime_userlog.c src/runtime_userlog.h src/operation.h src/operation_pages.h src/activity_core.h
	$(CC) $(CPPFLAGS) $(SQLITE_CFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_userlog.c src/userlog.c src/runtime_userlog.c -lcrypto $(SQLITE_LIBS) $(LDLIBS) src/storage_sqlite.c $(SQLITE_CFLAGS) -pthread -lcrypto $(SQLITE_LIBS) -o test-userlog

.PHONY: all test clean check test-stage61 test-legacy-transfers test-zmodem test-zmodem-limits
check: test test-stage61 test-maintenance test-stage63 test-stage64 test-posix-locks

.PHONY: test-posix-locks
test-posix-locks:
	$(PYTHON) tests/test_posix_locks.py

.PHONY: test-maintenance
MEMBER_JOURNAL_SUPPORT = src/member_startup.c src/member_index.c src/member_record.c src/member_snapshot.c src/storage_sqlite.c
MEMBER_JOURNAL_SOURCES = src/members.c $(MEMBER_JOURNAL_SUPPORT)

test-member-mutes: tests/test_member_mutes.c $(MEMBER_JOURNAL_SOURCES) $(MEMBER_JOURNAL_HEADERS)
	$(CC) $(CPPFLAGS) $(SQLITE_CFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_member_mutes.c $(MEMBER_JOURNAL_SOURCES) -pthread -lcrypto $(SQLITE_LIBS) $(LDLIBS) -o test-member-mutes

.PHONY: test-member-draft-position
test-member-draft-position: tests/test_member_draft_position.c $(MEMBER_JOURNAL_SOURCES) $(MEMBER_JOURNAL_HEADERS)
	$(CC) $(CPPFLAGS) $(SQLITE_CFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_member_draft_position.c $(MEMBER_JOURNAL_SUPPORT) -pthread -lcrypto $(SQLITE_LIBS) $(LDLIBS) -o test-member-draft-position
	$(PYTHON) -c "import os, subprocess, tempfile; tmp = tempfile.TemporaryDirectory(); subprocess.run([os.path.abspath('test-member-draft-position'), '--temporary-directory'], cwd=tmp.name, check=True); tmp.cleanup()"
check: test-member-draft-position

test-member-accounts: tests/test_member_accounts.c $(MEMBER_JOURNAL_SOURCES) $(MEMBER_JOURNAL_HEADERS)
	$(CC) $(CPPFLAGS) $(SQLITE_CFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_member_accounts.c $(MEMBER_JOURNAL_SOURCES) -pthread -lcrypto $(SQLITE_LIBS) $(LDLIBS) -o test-member-accounts

test-maintenance: runtime vaultctl memberctl test-member-mutes test-member-accounts
	$(PYTHON) tests/test_maintenance.py ./runtime ./vaultctl ./memberctl
	$(PYTHON) tests/test_member_journal.py ./memberctl ./test-member-mutes ./test-member-accounts

test-stage61-userlog: tests/test_stage61_userlog.c src/userlog.c src/userlog.h src/userlog_read.h src/durable.h src/app_limits.h
	$(CC) $(CPPFLAGS) $(SQLITE_CFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_stage61_userlog.c src/userlog.c -lcrypto $(SQLITE_LIBS) $(LDLIBS) src/storage_sqlite.c $(SQLITE_CFLAGS) -pthread -lcrypto $(SQLITE_LIBS) -o test-stage61-userlog

test-stage61: runtime vaultctl test-stage61-userlog
	$(PYTHON) tests/test_legacy_send.py
	$(PYTHON) tests/test_legacy_receive.py
	$(PYTHON) tests/test_userlog.py ./test-stage61-userlog
	$(PYTHON) tests/test_stage61.py ./runtime ./vaultctl
	$(PYTHON) tests/test_stage61_ui.py ./runtime
	$(PYTHON) tests/test_stage61_safety.py ./runtime ./vaultctl

test-legacy-transfers: runtime vaultctl
	$(PYTHON) tests/test_stage61_protocols.py $(LRZ) $(LSZ)
	$(PYTHON) tests/test_stage61_transfer_menu.py ./runtime ./vaultctl $(LRZ) $(LSZ)

clean:
	rm -f test-vault-publication test-vault-publication.exe
	rm -f test-vault-scan test-vault-scan.exe
	rm -f test-mailbox-journal test-mailbox-journal.exe
	rm -f test-member-draft-position test-member-draft-position.exe
	rm -f test-extras-journal test-extras-journal.exe
	rm -f test-profile-store test-profile-store.exe
	rm -f test-member-fields test-member-fields.exe test-member-mutes test-member-mutes.exe test-member-accounts test-member-accounts.exe
	rm -f test-board-mail-pages test-board-mail-pages.exe
	rm -f test-board-request test-board-request.exe
	rm -f test-board-member-pages test-board-member-pages.exe
	rm -f test-board-article-pages test-board-article-pages.exe
	rm -f test-board-feature-store test-board-feature-store.exe
	rm -f test-board-vs test-board-vs.exe
	rm -f test-board-wani test-board-wani.exe
	rm -f test-board-subscriptions test-board-subscriptions.exe
	rm -f test-record-bytes test-record-bytes.exe
	rm -f test-journal-text test-journal-text.exe
	rm -f test-bounded-text test-bounded-text.exe
	rm -f test-scanlist-core test-scanlist-core.exe
	rm -f test-db-search test-db-search.exe
	rm -f test-board-thread test-board-thread.exe
	rm -f test-board-job test-board-job.exe
	rm -f test-board-management test-board-management.exe
	rm -f test-chat-preference-protocol test-chat-preference-protocol.exe
	rm -f test-board-vault test-board-vault.exe
	rm -f test-vault-queue test-vault-queue.exe
	rm -f test-worker-lifecycle test-worker-lifecycle.exe
	rm -f test-worker-start test-worker-start.exe
	rm -f test-board-start test-board-start.exe
	rm -f test-mail-files test-mail-files.exe
	rm -f test-link-adapter test-link-adapter.exe
	rm -f test-vault-bridge test-vault-bridge.exe
	rm -f test-terminal-codec
	rm -f test-connector-block test-connector-block.exe
	rm -f test-ui-format test-ui-format.exe
	rm -f test-display-catalog test-display-catalog.exe
	rm -f test-display-template test-display-template.exe
	rm -f test-session-conference test-erika-k-input test-wwiv-input test-mmm-input test-mmm-numbers test-ktbbs-input test-big-model-input test-conference-core test-wani-bbs-input test-net-cock-input test-vs-input
	rm -f liner-notes-solaris-door-child
	rm -f test-session-ui-lifecycle test-session-core test-session-policy-core test-form-flow-core test-message-flow-core test-list-navigation-core test-mail-navigation-core test-preference-core test-traversal-core test-batch-core test-editor-interface test-connector-protocol test-terminal-policy test-connector-core test-notification-core test-connection-core test-runtime-poll test-runtime-transfer test-runtime-io test-runtime-peers test-runtime-report test-runtime-effects test-runtime-stream test-runtime-display test-runtime-options test-runtime-limits test-runtime-presentation test-runtime-door test-runtime-zmodem test-runtime-deadlines test-runtime-records test-runtime-watch test-runtime-queue test-runtime-lifecycle test-runtime-channel test-runtime-services test-chat-core test-door-core test-editor-core test-link-core test-authentication-core test-vault-management-core test-vault-query-core test-download-core test-download-store test-activity-core test-activity-store test-catalog-group-core test-catalog-group-store test-board-topology-core test-board-deletions test-catalog-policy-core test-catalog-core test-member-settings-store test-mail-core test-member-core test-article-core test-storage-init liner-notes-door-lock runtime vaultctl memberctl dbconvert generate-structured generate-scale generate-members test-adapters test-chat test-vault-core test-upload-core test-transfer-connector test-userlog test-stage61-userlog test-zhost

memberctl: src/db_index.h src/memberctl.c src/members.c src/member_startup.c src/member_index.c src/member_record.c src/member_snapshot.c $(MEMBER_JOURNAL_HEADERS) src/members.h src/member_startup.h src/app_limits.h src/store_limits.h
	$(CC) $(CPPFLAGS) $(SQLITE_CFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror src/memberctl.c src/members.c src/member_startup.c src/member_index.c src/member_record.c src/member_snapshot.c -lcrypto $(SQLITE_LIBS) $(LDLIBS) src/storage_sqlite.c $(SQLITE_CFLAGS) -pthread -lcrypto $(SQLITE_LIBS) -o memberctl

.PHONY: test-stage63
.PHONY: test-verification-entrypoints
test-verification-entrypoints:
	$(PYTHON) tests/test_verification_entrypoints.py
check: test-verification-entrypoints

.PHONY: test-server-diagnostics
test-server-diagnostics:
	$(PYTHON) tests/test_server_diagnostics.py
	$(PYTHON) tests/test_load_diagnostics.py

test-stage63: test-server-diagnostics runtime vaultctl memberctl generate-scale
	$(PYTHON) tests/test_state_compact.py
	$(PYTHON) tests/test_stage63_read_errors.py ./runtime
	$(PYTHON) tests/test_stage63.py ./runtime ./vaultctl ./memberctl
	$(PYTHON) tests/test_stage63_limits.py ./runtime ./vaultctl
	$(PYTHON) tests/test_stage63_memory.py ./runtime ./generate-scale

generate-scale: tests/generate_scale.c
	$(CC) $(CPPFLAGS) $(SQLITE_CFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror tests/generate_scale.c src/storage_sqlite.c $(SQLITE_CFLAGS) -pthread -lcrypto $(SQLITE_LIBS) -o generate-scale

.PHONY: test-stage64 test-stage64-scale test-stage64-zmodem
test-stage64: runtime vaultctl memberctl
	$(PYTHON) tests/test_index_fault.py ./runtime
	$(PYTHON) tests/test_stage64_batch_names.py
	$(PYTHON) tests/test_stage64.py ./runtime ./vaultctl
	$(PYTHON) tests/test_stage64_details.py ./runtime
	$(PYTHON) tests/test_stage64_vault.py ./runtime ./vaultctl
	$(PYTHON) tests/test_stage64_persistence.py ./runtime ./vaultctl
	$(PYTHON) tests/test_stage64_reclaim.py ./runtime

generate-members: tests/generate_members.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror tests/generate_members.c src/storage_sqlite.c $(SQLITE_CFLAGS) -pthread -lcrypto $(SQLITE_LIBS) -o generate-members

test-stage64-scale: runtime generate-scale generate-members
	env LINER_TEST_START_TIMEOUT=180 $(PYTHON) tests/test_stage63_memory.py ./runtime ./generate-scale
	$(PYTHON) tests/test_stage64_members.py ./runtime ./generate-members

test-stage64-zmodem: runtime vaultctl test-zhost
	./test-zhost
	$(PYTHON) tests/test_stage64_zmodem.py ./runtime ./vaultctl $(LRZ) $(LSZ)

# Native door and stage65 persistence/UI regression checks.
test-stage65: runtime vaultctl memberctl
	$(PYTHON) tests/test_stage65.py ./runtime
	$(PYTHON) tests/test_board_ownership.py ./runtime
	$(PYTHON) tests/test_catalog_management.py ./runtime
	$(PYTHON) tests/test_board_policy_core.py ./runtime
	$(PYTHON) tests/test_board_topology_core.py ./runtime
	$(PYTHON) tests/test_catalog_group_core.py ./runtime
	$(PYTHON) tests/test_activity_core.py ./runtime
	$(PYTHON) tests/test_download_core.py ./runtime ./vaultctl
	$(PYTHON) tests/test_vault_query_core.py ./runtime ./vaultctl
	$(PYTHON) tests/test_vault_management_core.py ./runtime ./vaultctl
	$(PYTHON) tests/test_authentication_core.py ./runtime
	$(PYTHON) tests/test_stage65_delete_recovery.py ./runtime
	$(PYTHON) tests/test_stage65_doors.py ./runtime
	$(PYTHON) tests/test_door_resize.py ./runtime
	$(PYTHON) tests/test_doors_generic.py ./runtime
	$(PYTHON) tests/test_doors_config.py ./runtime
	$(PYTHON) tests/test_stage65_terminal.py ./runtime
	$(PYTHON) tests/test_stage65_ui.py ./runtime
	$(PYTHON) tests/test_stage65_scan_telnet.py ./runtime
	$(PYTHON) tests/test_stage65_database.py ./runtime ./vaultctl

test-stage65-zmodem: runtime vaultctl
	$(PYTHON) tests/test_stage65_zmodem.py ./runtime ./vaultctl $(LRZ) $(LSZ)

check: test-stage65

runtime test-adapters vaultctl test-vault-core test-upload-core test-vault-publication: src/vault_index.h src/vault_descriptor.h src/vault_lookup.h src/vault_destination.h src/vault_live.h src/vault_paths.h src/vault_board_path.h src/vault_files.h src/vault_payload.h src/vault_staging.h src/vault_disk_usage.h
test-list-navigation-core test-vault-query-core: src/vault_board_path.h
test-list-navigation-core test-vault-query-core test-vault-bridge test-vault-core: src/app_limits.h
test-vault-query-core test-vault-bridge test-vault-core: src/vault_types.h
runtime test-adapters vaultctl test-vault-core test-upload-core test-vault-publication: src/vault_access.h src/vault_board_view.h src/vault_catalog.h src/vault_file_state.h src/vault_record.h src/vault_filter.h src/vault_policy.h src/board_password.h
vaultctl test-vault-core test-upload-core test-vault-publication: src/utf8_scalar.h src/utf8_plain.h src/bounded_text.h
vaultctl test-vault-core test-upload-core: src/db_index.h

# RTBBS-style menu contexts and safe write confirmation.
runtime test-adapters: src/session_internal.h
.PHONY: test-stage66
test-stage66: runtime vaultctl
	$(PYTHON) tests/test_stage66_commands.py ./runtime ./vaultctl
check: test-stage66

runtime test-adapters test-vault-management-core test-vault-query-core: src/vault_core_result.h
runtime test-adapters vaultctl test-vault-core test-upload-core: src/config_entry.h
runtime test-adapters vaultctl memberctl test-vault-core test-upload-core test-vault-publication: src/journal_lock.h src/journal_io.h
test-userlog test-stage61-userlog test-download-store: src/store_limits.h src/content_limits.h
runtime test-adapters: src/journal_text.h
runtime test-adapters test-userlog test-stage61-userlog test-download-store: src/journal_number.h
runtime test-adapters test-userlog test-stage61-userlog test-download-store: src/journal_retention.h src/hex_lower.h
test-chat test-userlog test-stage61-userlog test-activity-store test-download-store: src/journal_lock.h src/journal_io.h
runtime test-adapters vaultctl test-vault-core test-upload-core test-transfer-connector test-chat test-zhost test-userlog test-stage61-userlog memberctl generate-scale generate-members: src/storage_records.inc src/storage_sqlite.c src/storage_sqlite.h src/runtime_limits.h src/session_internal.h

.PHONY: test-stage67 test-stage67-mail-transfer
test-stage67-mail-transfer: runtime
	$(PYTHON) tests/test_stage67_mail_transfer.py ./runtime $(LRZ) $(LSZ)

test-stage67: all
	$(PYTHON) tests/test_stage67.py ./runtime ./vaultctl
	$(PYTHON) tests/test_stage67_db_vault.py ./runtime ./vaultctl
	$(PYTHON) tests/test_stage67_database.py ./runtime
	$(PYTHON) tests/test_stage67_ui.py ./runtime ./vaultctl
	$(PYTHON) tests/test_stage67_limits_checks.py ./runtime ./vaultctl

.PHONY: test-stage68 test-stage68-batch
test-stage68-batch: runtime vaultctl
	$(PYTHON) tests/test_stage68_batch.py ./runtime ./vaultctl $(LRZ) $(LSZ)

test-stage68: all
	$(PYTHON) tests/test_stage68.py ./runtime

.PHONY: test-stage69 test-stage69-transfer
test-stage69-transfer: runtime vaultctl
	$(PYTHON) tests/test_stage69_transfer.py ./runtime ./vaultctl $(LRZ) $(LSZ)

test-stage69: all
	$(PYTHON) tests/test_stage69.py ./runtime ./vaultctl
	$(PYTHON) tests/test_stage69_ui.py ./runtime ./vaultctl

.PHONY: test-stage70 test-stage70-scale
test-stage70: all
	$(PYTHON) tests/test_stage70.py ./runtime
	$(PYTHON) tests/test_stage70_gather.py ./runtime
	$(PYTHON) tests/test_transfer_timeouts.py
generate-structured: tests/generate_structured.c src/storage_sqlite.c src/storage_sqlite.h src/storage_records.inc
	$(CC) $(CPPFLAGS) $(SQLITE_CFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/generate_structured.c src/storage_sqlite.c -pthread -lcrypto $(SQLITE_LIBS) $(LDLIBS) -o generate-structured

test-stage70-scale: all generate-structured
	$(PYTHON) tests/test_stage70_scale.py ./runtime ./generate-structured

.PHONY: test-stage71 test-stage71-receipt
test-stage71-receipt:
	$(PYTHON) tests/test_stage71_receipt.py $(LRZ) $(LSZ)

test-stage71: all
	$(PYTHON) tests/test_resume_receipt.py
	$(PYTHON) tests/test_stage71.py ./runtime
	$(PYTHON) tests/test_stage71_reconcile.py ./runtime ./vaultctl
check: test-stage71

# The two ten-minute mixed workloads are separate from the ordinary regression run.
.PHONY: test-stage71-load
test-stage71-load: runtime vaultctl
	$(PYTHON) tests/test_stage71_load.py ./runtime ./vaultctl 600 blocks
	$(PYTHON) tests/test_stage71_load.py ./runtime ./vaultctl 600 structured

.PHONY: install-linux
install-linux: all
	$(PYTHON) scripts/install-linux.py --prefix "$(PREFIX)" --destdir "$(DESTDIR)"

# Optional Web connector tests; use a Python with webui/requirements.txt installed.
.PHONY: test-web
test-web: runtime vaultctl
	$(PYTHON) tests/test_web_connector.py ./runtime
	$(PYTHON) tests/test_web_blocks.py ./runtime ./vaultctl
	$(PYTHON) tests/test_web_http.py ./runtime ./vaultctl
	$(PYTHON) tests/test_web_conference.py ./runtime
	$(PYTHON) tests/test_web_transfers.py ./runtime ./vaultctl
	$(PYTHON) tests/test_web_install.py
	$(PYTHON) tests/test_web_errors.py
	$(PYTHON) tests/test_web_session_lifetime.py

.PHONY: test-doors test-stage72
test-doors: runtime
	$(PYTHON) tests/test_door_resize.py ./runtime
	$(PYTHON) tests/test_doors_config.py ./runtime
	$(PYTHON) tests/test_doors_generic.py ./runtime
test-stage72: test-doors test-web

# The optional link tests need link-requirements.txt; web tests need aiohttp.
.PHONY: test-stage73
test-stage73: all
	$(PYTHON) tests/test_db_backup_inventory.py
	$(PYTHON) tests/test_backup_snapshot.py
	$(PYTHON) tests/test_stage73_database.py ./runtime
	$(PYTHON) tests/test_serial_states.py
	$(PYTHON) tests/test_serial_fixture_cleanup.py
	$(PYTHON) tests/test_serial_connector.py ./runtime
	$(PYTHON) tests/test_web_reports.py
	$(PYTHON) tests/test_link_store.py
	$(PYTHON) tests/test_link_tls.py
	$(PYTHON) tests/test_link_bbs.py ./runtime
	$(PYTHON) tests/test_link_core.py ./runtime
	$(PYTHON) tests/test_link_service.py ./runtime

.PHONY: test-stage74 test-stage74-scale
test-stage74: all
	$(PYTHON) tests/test_stage74_links.py
	$(PYTHON) tests/test_stage74_link_bbs.py ./runtime

test-stage74-scale: runtime generate-scale
	$(PYTHON) tests/test_stage74_scale.py
	$(PYTHON) tests/test_stage74_scan.py ./runtime ./generate-scale

# Typed Core service tests run without a terminal, socket or live database.
.PHONY: test-bounded-text
test-bounded-text: tests/test_bounded_text.c src/bounded_text.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_bounded_text.c -o test-bounded-text
	./test-bounded-text
check: test-bounded-text

.PHONY: test-article-core
runtime test-adapters test-article-core: src/article_core_internal.h src/article_core.h src/article_repository.h
test-article-core: src/profile_store.h src/content_limits.h src/store_limits.h tests/test_article_core.c $(ARTICLE_CORE_SOURCES) src/members.h src/member_startup.h src/catalog.h src/moderation.h src/board_policy.h src/extras.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_article_core.c $(ARTICLE_CORE_SOURCES) -o test-article-core
	./test-article-core
check: test-article-core

# Account Core tests: no terminal, credentials or live database.
runtime test-adapters: src/utf8_plain.h
test-ui-format test-vault-bridge: src/utf8_plain.h src/utf8_scalar.h src/bounded_text.h
test-member-fields test-form-flow-core test-authentication-core: src/bounded_text.h
test-terminal-policy test-terminal-codec test-mmm-input: src/utf8_scalar.h
.PHONY: test-member-fields
test-member-fields: tests/test_member_fields.c src/member_fields.c src/member_fields.h src/content_limits.h src/date_filter.h src/utf8_scalar.h src/utf8_plain.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_member_fields.c src/member_fields.c -o test-member-fields
	./test-member-fields
check: test-member-fields

.PHONY: test-mailbox-journal
test-mailbox-journal: tests/test_mailbox_journal.c src/mailbox.c src/mailbox.h src/mail_attachments.h src/mail_record.h src/members.h src/db_index.h src/journal_lock.h src/journal_io.h src/storage_sqlite.h src/storage_sqlite.c src/content_limits.h src/store_limits.h src/vault.h src/record_bytes.h
	$(CC) $(CPPFLAGS) $(SQLITE_CFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_mailbox_journal.c src/storage_sqlite.c -pthread -lcrypto $(SQLITE_LIBS) -o test-mailbox-journal
	$(PYTHON) -c "import os, subprocess, tempfile; tmp = tempfile.TemporaryDirectory(); subprocess.run([os.path.abspath('test-mailbox-journal'), '--temporary-directory'], cwd=tmp.name, check=True); tmp.cleanup()"
check: test-mailbox-journal

.PHONY: test-extras-journal
test-extras-journal: tests/test_extras_journal.c src/extras.c src/extras.h src/moderation.h src/members.h src/event_frame.h src/durable.h src/db_index.h src/storage_sqlite.c src/storage_sqlite.h src/storage_records.inc src/journal_lock.h src/journal_io.h src/content_limits.h src/store_limits.h src/app_limits.h src/record_bytes.h
	$(CC) $(CPPFLAGS) $(SQLITE_CFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_extras_journal.c src/extras.c src/storage_sqlite.c -pthread -lcrypto $(SQLITE_LIBS) $(LDLIBS) -o test-extras-journal
	$(PYTHON) -c "import os, subprocess, tempfile; tmp = tempfile.TemporaryDirectory(); subprocess.run([os.path.abspath('test-extras-journal'), '--temporary-directory'], cwd=tmp.name, check=True); tmp.cleanup()"
check: test-extras-journal

.PHONY: test-profile-store
test-profile-store: tests/test_profile_store.c src/profile_store.c src/profile_store.h src/member_fields.c src/member_fields.h src/durable.h src/db_index.h src/storage_sqlite.c src/storage_sqlite.h src/storage_records.inc src/journal_number.h src/journal_text.h src/journal_lock.h src/journal_io.h src/members.h src/extras.h src/moderation.h src/app_limits.h src/utf8_plain.h src/date_filter.h src/group_bits.h
	$(CC) $(CPPFLAGS) $(SQLITE_CFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_profile_store.c src/profile_store.c src/member_fields.c src/storage_sqlite.c -pthread -lcrypto $(SQLITE_LIBS) -o test-profile-store
	$(PYTHON) -c "import os, subprocess, tempfile; tmp = tempfile.TemporaryDirectory(); subprocess.run([os.path.abspath('test-profile-store'), '--temporary-directory'], cwd=tmp.name, check=True); tmp.cleanup()"
check: test-profile-store

.PHONY: test-member-core
runtime test-adapters test-member-core test-catalog-group-core test-board-vault test-board-management: src/group_epoch.h
runtime test-adapters test-member-core test-catalog-group-core test-board-vault: src/group_epoch_internal.h
test-member-core test-catalog-group-core test-board-vault: src/group_epoch.c
runtime test-adapters test-member-core test-mail-core test-article-core: src/bounded_text.h
test-session-core test-session-ui-lifecycle test-runtime-effects: src/bounded_text.h
test-batch-core test-connector-protocol test-link-core: src/bounded_text.h
runtime test-adapters test-catalog-core: src/catalog_update_scope.h
test-catalog-core test-catalog-policy-core: src/bounded_text.h src/catalog_types.h
runtime test-adapters test-member-core: src/member_core_internal.h src/ui_profile.h src/member_fields.h src/app_limits.h
runtime test-adapters: src/member_settings_repository.h src/member_core.h src/application_repository.h
test-member-core: src/preference_record.h src/date_filter.h src/utf8_plain.h src/utf8_scalar.h src/terminal_encoding.h src/member_settings_repository.h tests/test_member_core.c src/member_fields.c $(MEMBER_CORE_SOURCES) src/member_core.h src/application_repository.h src/profile_store.h src/catalog.h src/members.h src/member_startup.h src/moderation.h src/extras.h src/app_limits.h src/content_limits.h src/chat_preferences.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_member_core.c src/member_fields.c $(MEMBER_CORE_SOURCES) src/group_epoch.c -o test-member-core
	./test-member-core
check: test-member-core

# Mail composition/draft Core contract, with stubbed persistence.
.PHONY: test-mail-core
runtime test-adapters: src/mail_core.h src/mail_repository.h src/transfer_line.h
test-mail-core: src/transfer.h src/vault.h src/principal.h src/store_limits.h tests/test_mail_core.c src/mail_core.c src/mail_core.h src/mail_repository.h src/mailbox.h src/mail_files.h src/mail_attachments.h src/members.h src/member_startup.h src/moderation.h src/app_limits.h src/content_limits.h src/runtime_limits.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_mail_core.c src/mail_core.c -o test-mail-core
	./test-mail-core
check: test-mail-core

.PHONY: test-mail-files
test-mail-files: tests/test_mail_files.c src/mail_files.c src/mail_files.h src/mailbox.h src/mail_attachments.h src/vault.h src/vault_types.h src/transfer.h src/store_limits.h src/content_limits.h src/app_limits.h src/principal.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_mail_files.c src/mail_files.c -o test-mail-files
	./test-mail-files
check: test-mail-files

.PHONY: test-scanlist-core
test-scanlist-core: tests/test_scanlist_core.c tests/board_feature_fixture.inc src/mmm_notes_core.c src/mmm_notes_store.c src/mmm_notes_repository.h src/mmm_notes.h src/article_core.h src/board_feature_store.h src/identity_legacy.h src/principal.h src/catalog.h src/moderation.h src/app_limits.h src/catalog_types.h
	$(CC) $(CPPFLAGS) $(SQLITE_CFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_scanlist_core.c src/mmm_notes_core.c src/mmm_notes_store.c $(SQLITE_LIBS) -o test-scanlist-core
	./test-scanlist-core
check: test-scanlist-core

.PHONY: test-member-settings-store
test-member-settings-store: src/member_settings_store.c src/mmm_notes_store.c src/board_feature_store.h src/member_core.h src/ui_profile.h tests/board_feature_fixture.inc src/terminal_encoding.h tests/test_member_settings_store.c src/member_settings_repository.h src/mmm_notes_repository.h src/mmm_notes.h
	$(CC) $(CPPFLAGS) $(SQLITE_CFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_member_settings_store.c src/member_settings_store.c src/mmm_notes_store.c $(SQLITE_LIBS) -o test-member-settings-store
	./test-member-settings-store
check: test-member-settings-store

# Catalog management Core: no terminal, session or live journal.
.PHONY: test-catalog-core
runtime test-adapters: src/catalog_core.h
test-catalog-core: tests/test_catalog_core.c src/catalog_core.c src/catalog_core.h src/catalog.h src/members.h src/member_startup.h src/moderation.h src/board_policy.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_catalog_core.c src/catalog_core.c -o test-catalog-core
	./test-catalog-core
check: test-catalog-core

.PHONY: test-catalog-policy-core
runtime test-adapters: src/catalog_policy_core.h src/board_policy_repository.h
test-catalog-policy-core: tests/test_catalog_policy_core.c src/catalog_policy_core.c src/catalog_policy_core.h src/catalog_core.h src/board_policy.h src/board_policy_repository.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_catalog_policy_core.c src/catalog_policy_core.c -o test-catalog-policy-core
	./test-catalog-policy-core
check: test-catalog-policy-core

.PHONY: test-board-mail-pages
test-board-mail-pages: tests/test_board_mail_pages.c src/board_mail_pages.c src/board_mail_pages.h src/operation.h src/operation_pages.h src/mail_core.h src/mail_attachments.h src/mail_files.h src/mail_query.h src/messages.c src/messages.h src/locales/ja.def src/locales/en.def
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_board_mail_pages.c src/board_mail_pages.c src/messages.c -o test-board-mail-pages
	./test-board-mail-pages
check: test-board-mail-pages

.PHONY: test-board-request
test-board-request: tests/test_board_request.c src/board_request.c src/board_request.h src/operation.h src/article_core.h src/runtime_limits.h src/content_limits.h src/mmm_notes.h src/date_filter.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_board_request.c src/board_request.c -o test-board-request
	./test-board-request
check: test-board-request

.PHONY: test-board-member-pages
test-board-member-pages: tests/test_board_member_pages.c src/board_member_pages.c src/board_member_pages.h src/board_request.c src/board_request.h src/operation.h src/operation_pages.h src/member_core.h src/member_fields.h src/mmm_notes.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_board_member_pages.c src/board_member_pages.c src/board_request.c -o test-board-member-pages
	./test-board-member-pages
check: test-board-member-pages

.PHONY: test-board-article-pages
test-board-article-pages: tests/test_board_article_pages.c src/board_article_pages.c src/board_article_pages.h src/board_request.c src/board_request.h src/operation.h src/operation_pages.h src/article_core.h src/date_filter.h src/mmm_notes.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_board_article_pages.c src/board_article_pages.c src/board_request.c -o test-board-article-pages
	./test-board-article-pages
check: test-board-article-pages

.PHONY: test-board-feature-store
test-board-feature-store: tests/test_board_feature_store.c src/board_feature_store.c src/board_conference.h src/board_dispatch.h src/board_store.h src/link_repository.h src/board_feature_store.h src/board_topology_repository.h src/catalog_group_repository.h src/link_schema.h src/storage_sqlite.h src/member_settings_repository.h src/ui_profile.h src/mmm_notes_repository.h src/board_subscriptions.h
	$(CC) $(CPPFLAGS) $(SQLITE_CFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_board_feature_store.c src/board_feature_store.c $(SQLITE_LIBS) -o test-board-feature-store
	$(PYTHON) -c "import os, subprocess, tempfile; tmp = tempfile.TemporaryDirectory(); subprocess.run([os.path.abspath('test-board-feature-store'), '--temporary-directory'], cwd=tmp.name, check=True); tmp.cleanup()"
check: test-board-feature-store

.PHONY: test-board-vs
test-board-vs: tests/test_board_vs.c tests/board_feature_fixture.inc src/board_vs.c src/board_traversal.h src/board_request.h src/board_feature_store.h src/vs_core.h src/catalog.h src/article_core.h src/operation.h src/operation_pages.h src/member_core.h src/member_settings_store.c src/member_settings_repository.h src/ui_profile.h src/terminal_encoding.h src/display_theme.h src/locale_tag.h
	$(CC) $(CPPFLAGS) $(SQLITE_CFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_board_vs.c src/board_vs.c src/member_settings_store.c $(SQLITE_LIBS) -o test-board-vs
	./test-board-vs
check: test-board-vs

.PHONY: test-board-wani
test-board-wani: tests/test_board_wani.c src/board_wani.c src/wani_bbs_input.c src/wani_bbs_input.h src/wani_core.h src/board_traversal.h src/board_subscriptions.h src/board_request.h src/catalog.h src/catalog_core.h src/members.h src/member_startup.h src/moderation.h src/article_core.h src/operation.h src/operation_pages.h src/mmm_notes.h src/member_core.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_board_wani.c src/board_wani.c src/wani_bbs_input.c -o test-board-wani
	./test-board-wani
check: test-board-wani

.PHONY: test-board-subscriptions
test-board-subscriptions: tests/test_board_subscriptions.c src/wani_core.h tests/board_feature_fixture.inc src/board_subscriptions.c src/board_subscriptions.h src/board_traversal.h src/board_feature_store.h src/operation.h src/operation_pages.h src/mmm_notes.h src/article_core.h
	$(CC) $(CPPFLAGS) $(SQLITE_CFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_board_subscriptions.c src/board_subscriptions.c $(SQLITE_LIBS) -o test-board-subscriptions
	./test-board-subscriptions
check: test-board-subscriptions

.PHONY: test-journal-text
test-journal-text: tests/test_journal_text.c src/journal_text.h src/utf8_scalar.h src/durable.h src/event_frame.h src/record_bytes.h src/journal_lock.h src/journal_io.h src/storage_sqlite.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_journal_text.c -o test-journal-text
	./test-journal-text
check: test-journal-text

.PHONY: test-record-bytes
test-record-bytes: tests/test_record_bytes.c src/decimal_input.h src/journal_number.h src/board_record.c src/member_record.c src/board_record.h src/content_limits.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_record_bytes.c src/board_record.c src/member_record.c -o test-record-bytes
	./test-record-bytes
check: test-record-bytes

.PHONY: test-db-search
test-db-search: tests/test_db_search.c src/db_index.h src/storage_sqlite.h
	$(CC) $(CPPFLAGS) $(SQLITE_CFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_db_search.c $(SQLITE_LIBS) -lcrypto -o test-db-search
	./test-db-search
check: test-db-search

.PHONY: test-board-thread
test-board-thread: tests/test_board_thread.c src/board_thread.c src/board_thread.h src/board_record.h src/content_limits.h src/store_limits.h src/extras.h src/moderation.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_board_thread.c src/board_thread.c -o test-board-thread
	./test-board-thread
check: test-board-thread

.PHONY: test-board-job
test-board-job: tests/test_board_job.c src/board_job.c src/board_worker.h src/board_access.h src/board_dispatch.h src/board_request.h src/board_store.h src/operation.h src/catalog.h src/members.h src/member_startup.h src/moderation.h src/vault_worker.h src/vault_worker_session.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_board_job.c src/board_job.c -lcrypto -o test-board-job
	./test-board-job
check: test-board-job

.PHONY: test-board-management
test-board-management: tests/test_board_management.c src/board_management.c src/board_management.h src/board_request.c src/board_request.h src/board_vault.h src/catalog_core.h src/catalog_group_core.h src/catalog_policy_core.h src/board_topology_core.h src/article_core.h src/operation.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_board_management.c src/board_management.c src/board_request.c -o test-board-management
	./test-board-management
check: test-board-management

.PHONY: test-board-vault
test-board-vault: tests/test_board_vault.c src/board_vault.c src/board_vault.h src/board_request.h src/identity_legacy.c src/identity_legacy.h src/principal.h src/operation.h src/members.h src/member_startup.h src/moderation.h src/vault_worker.h src/vault_worker_session.h src/vault_commands.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_board_vault.c src/board_vault.c src/identity_legacy.c src/group_epoch.c -o test-board-vault
	./test-board-vault
check: test-board-vault

.PHONY: test-vault-queue
test-vault-queue: tests/test_vault_queue.c src/vault_worker.c src/vault_worker.h src/vault_worker_session.h src/vault_bridge.h src/vault_commands.h src/principal.h src/board.h src/operation.h src/app_limits.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -pthread -Isrc tests/test_vault_queue.c -lcrypto -o test-vault-queue
	./test-vault-queue
check: test-vault-queue

runtime test-adapters test-vault-queue test-worker-lifecycle: src/worker_thread.h

.PHONY: test-worker-lifecycle
test-worker-lifecycle: tests/test_worker_lifecycle.c src/board_worker.c src/vault_worker.c src/board_worker.h src/board_conference.h src/vault_worker.h src/vault_worker_session.h src/vault_bridge.h src/vault_commands.h src/principal.h src/board.h src/operation.h src/app_limits.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -pthread -Isrc tests/test_worker_lifecycle.c src/board_worker.c src/vault_worker.c -lcrypto -o test-worker-lifecycle
	./test-worker-lifecycle
	./test-worker-lifecycle idle
check: test-worker-lifecycle

.PHONY: test-worker-start
test-worker-start: tests/test_worker_start.c src/worker_thread.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -pthread -Isrc tests/test_worker_start.c -o test-worker-start
	./test-worker-start
check: test-worker-start

.PHONY: test-board-start
test-board-start: tests/test_board_start.c src/board.c src/board.h src/board_worker.h src/board_index.h src/board_store.h
	$(CC) $(CPPFLAGS) $(SQLITE_CFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_board_start.c -o test-board-start
	./test-board-start
check: test-board-start

.PHONY: test-board-topology-core test-board-deletions
runtime test-adapters: src/board_topology_core.h src/board_topology_repository.h src/board_branch.h
test-board-topology-core: tests/test_board_topology_core.c src/board_topology_core.c src/board_topology_core.h src/board_topology_repository.h src/board_branch.h src/catalog_core.h src/board_policy_repository.h src/board_policy.h src/extras.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_board_topology_core.c src/board_topology_core.c -o test-board-topology-core
	./test-board-topology-core
test-board-deletions: tests/board_feature_fixture.inc tests/test_board_deletions.c src/board_deletions.c src/board_topology_repository.h src/article_repository.h src/board_feature_store.h src/board_access.h src/board_index.h src/board_policy.h src/catalog.h src/extras.h
	$(CC) $(CPPFLAGS) $(SQLITE_CFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_board_deletions.c src/board_deletions.c $(SQLITE_LIBS) -o test-board-deletions
	./test-board-deletions
check: test-board-topology-core test-board-deletions

.PHONY: test-catalog-group-core test-catalog-group-store
runtime test-adapters: src/catalog_group_core.h src/catalog_group_repository.h
test-catalog-group-core: tests/test_catalog_group_core.c src/catalog_group_core.c src/catalog_group_core.h src/catalog_group_repository.h src/catalog_core.h src/catalog.h src/members.h src/member_startup.h src/moderation.h src/app_limits.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_catalog_group_core.c src/catalog_group_core.c src/group_epoch.c -o test-catalog-group-core
	./test-catalog-group-core
test-catalog-group-store: tests/board_feature_fixture.inc tests/test_catalog_group_store.c src/catalog_group_store.c src/catalog_group_repository.h src/board_feature_store.h src/catalog.h src/members.h src/member_startup.h
	$(CC) $(CPPFLAGS) $(SQLITE_CFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_catalog_group_store.c src/catalog_group_store.c $(SQLITE_LIBS) -o test-catalog-group-store
	./test-catalog-group-store
check: test-catalog-group-core test-catalog-group-store

.PHONY: test-activity-core test-activity-store
runtime test-adapters: src/activity_core.h src/activity_repository.h
test-activity-core: tests/test_activity_core.c src/activity_core.c src/activity_core.h src/activity_repository.h src/moderation.h src/app_limits.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_activity_core.c src/activity_core.c -o test-activity-core
	./test-activity-core
test-activity-store: tests/test_activity_store.c src/activity_store.c src/activity_core.h src/activity_repository.h src/durable.h
	$(CC) $(CPPFLAGS) $(SQLITE_CFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_activity_store.c src/activity_store.c src/storage_sqlite.c -pthread -lcrypto $(SQLITE_LIBS) -o test-activity-store
	$(PYTHON) tests/test_activity_store.py ./test-activity-store
check: test-activity-core test-activity-store

runtime test-adapters: src/download_core.h src/download_repository.h
runtime test-adapters test-vault-bridge test-download-core: src/download_report.h
test-vault-bridge: src/download_core.h
runtime test-adapters test-download-core test-transfer-connector: src/download_line.h src/transfer_payload.h src/command_word.h
runtime test-adapters test-download-core test-download-store test-vault-bridge: src/download_protocol.h

.PHONY: test-download-core test-download-store
test-download-core: tests/test_download_core.c src/download_core.c src/download.c src/download_core.h src/download_repository.h src/download.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_download_core.c src/download_core.c src/download.c -lcrypto -o test-download-core
	./test-download-core
test-download-store: tests/test_download_store.c src/download_core.c src/download_core.h src/download_store.c src/download_repository.h src/download.h src/durable.h src/storage_sqlite.c
	$(CC) $(CPPFLAGS) $(SQLITE_CFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_download_store.c src/download_core.c src/download_store.c src/storage_sqlite.c -pthread -lcrypto $(SQLITE_LIBS) -o test-download-store
	$(PYTHON) tests/test_download_store.py ./test-download-store
check: test-download-core test-download-store

# Typed vault read/query services, called by the existing worker adapter.
runtime test-adapters: src/vault_query_core.h
.PHONY: test-vault-query-core
test-vault-query-core: tests/test_vault_query_core.c src/vault_query_core.c src/vault_query_core.h src/vault.h src/runtime_limits.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_vault_query_core.c src/vault_query_core.c -o test-vault-query-core
	./test-vault-query-core
check: test-vault-query-core

# Worker adapter contracts for both structured replies and the legacy wire format.
.PHONY: test-vault-bridge
test-vault-bridge: tests/test_vault_bridge.c src/vault_bridge.c src/vault_bridge.h src/vault_commands.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_vault_bridge.c src/vault_bridge.c -o test-vault-bridge
	./test-vault-bridge
check: test-vault-bridge

# Vault mutations and board-management services.
runtime test-adapters: src/vault_management_core.h
.PHONY: test-vault-management-core
test-vault-management-core: tests/test_vault_management_core.c src/vault_management_core.c src/vault_management_core.h src/vault.h src/download.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_vault_management_core.c src/vault_management_core.c -o test-vault-management-core
	./test-vault-management-core
check: test-vault-management-core

# Authentication/registration services and legacy form decoding.
runtime test-adapters: src/authentication_core.h src/authentication_form.h src/authentication_repository.h
.PHONY: test-authentication-core
runtime test-adapters test-authentication-core: src/storage_health.h src/member_display_name.h
test-authentication-core: tests/test_authentication_core.c src/storage_health.c src/member_display_name.c src/board_store.h src/board_policy.h src/board_policy_repository.h src/extras.h src/profile_store.h src/members.h src/member_startup.h src/authentication_core.c src/authentication_form.c src/authentication_core.h src/authentication_form.h src/authentication_repository.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_authentication_core.c src/authentication_core.c src/authentication_form.c src/storage_health.c src/member_display_name.c -lcrypto -o test-authentication-core
	./test-authentication-core
check: test-authentication-core

runtime test-adapters: src/link_core.h src/link_repository.h src/link_adapter.h
.PHONY: test-link-core
test-link-core: tests/test_link_core.c src/link_core.c src/link_core.h src/utf8_scalar.h src/link_repository.h src/moderation.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_link_core.c src/link_core.c -lcrypto -o test-link-core
	./test-link-core
check: test-link-core

.PHONY: test-link-adapter
test-link-adapter: tests/test_link_adapter.c src/link_adapter.c src/link_adapter.h src/link_core.h src/link_repository.h src/operation.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_link_adapter.c src/link_adapter.c -lcrypto -o test-link-adapter
	./test-link-adapter
check: test-link-adapter

runtime test-adapters: src/editor_core.h
.PHONY: test-editor-core
test-editor-core: tests/test_editor_core.c src/editor_core.c src/editor_core.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_editor_core.c src/editor_core.c -lcrypto -o test-editor-core
	./test-editor-core
check: test-editor-core

# Door configuration, access-filtered catalog and launch selection without PTY.
runtime: src/door_core.h src/door_config.h src/door_protocol.h
.PHONY: test-door-core
test-door-core: tests/test_door_core.c src/door_core.c src/door_config.c src/door_protocol.c src/door_core.h src/door_config.h src/door_protocol.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_door_core.c src/door_core.c src/door_config.c src/door_protocol.c -o test-door-core
	./test-door-core
check: test-door-core

# Explicit chat contexts and injectable public-log persistence.
runtime test-adapters: src/chat_preference_protocol.h src/chat_preferences.h
.PHONY: test-chat-preference-protocol
test-chat-preference-protocol: tests/test_chat_preference_protocol.c src/chat_preference_protocol.h src/chat_preferences.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_chat_preference_protocol.c -o test-chat-preference-protocol
	./test-chat-preference-protocol
check: test-chat-preference-protocol

runtime test-adapters test-chat test-conference-core test-big-model-input: src/chat_core.h src/chat_types.h
test-chat test-chat-core test-conference-core test-big-model-input: src/utf8_scalar.h src/utf8_plain.h src/bounded_text.h
.PHONY: test-chat-core
test-chat-core: tests/test_chat_core.c src/chat_core.c src/chat_core.h src/chat_types.h src/chat_preferences.h src/app_limits.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_chat_core.c src/chat_core.c -o test-chat-core
	./test-chat-core
check: test-chat-core

# Event-loop connection policy and legacy administrative report contract.
runtime test-adapters: src/connection_core.h src/connection_protocol.h
runtime test-adapters test-session-ui-lifecycle test-display-catalog: src/connection_labels.h
test-connection-core test-runtime-report test-runtime-deadlines test-runtime-services: src/connection_labels.h
.PHONY: test-connection-core
test-connection-core: tests/test_connection_core.c src/connection_core.c src/connection_protocol.c src/connection_core.h src/connection_protocol.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_connection_core.c src/connection_core.c src/connection_protocol.c -o test-connection-core
	./test-connection-core
check: test-connection-core

.PHONY: test-runtime-poll
test-runtime-poll: tests/test_runtime_poll.c src/runtime_poll.c src/runtime_poll.h src/runtime_socket.c src/runtime_socket.h src/app_limits.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_runtime_poll.c src/runtime_poll.c src/runtime_socket.c $(LDLIBS) -o test-runtime-poll
	./test-runtime-poll
check: test-runtime-poll

.PHONY: test-runtime-transfer
test-runtime-transfer: tests/test_runtime_transfer.c src/transfer_mode.h src/runtime_transfer.c src/runtime_transfer.h src/connection_core.c src/connection_core.h src/session.h src/terminal.h src/zmodem_host.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_runtime_transfer.c src/runtime_transfer.c src/connection_core.c -o test-runtime-transfer
	./test-runtime-transfer
check: test-runtime-transfer

.PHONY: test-runtime-io
test-runtime-io: tests/test_runtime_io.c src/runtime_io.c src/runtime_io.h src/connection_core.c src/connection_core.h src/runtime_socket.h src/ssh_transport.h src/app_limits.h src/content_limits.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_runtime_io.c src/runtime_io.c src/connection_core.c -lcrypto -o test-runtime-io
	./test-runtime-io
check: test-runtime-io

.PHONY: test-runtime-peers
test-runtime-peers: tests/test_runtime_peers.c src/runtime_peers.c src/runtime_peers.h src/runtime_io.h src/runtime_transfer.h src/runtime_socket.h src/session.h src/terminal.h src/doors.h src/connection_core.h src/app_limits.h src/content_limits.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_runtime_peers.c src/runtime_peers.c -lcrypto -o test-runtime-peers
	./test-runtime-peers
check: test-runtime-peers

.PHONY: test-runtime-report
test-runtime-report: tests/test_runtime_report.c src/runtime_report.c src/runtime_report.h src/runtime_peers.c src/runtime_peers.h src/runtime_io.h src/runtime_transfer.h src/runtime_socket.h src/session.h src/terminal.h src/doors.h src/connection_core.c src/connection_core.h src/connection_protocol.c src/connection_protocol.h src/app_limits.h src/content_limits.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_runtime_report.c src/runtime_report.c src/runtime_peers.c src/connection_core.c src/connection_protocol.c -lcrypto -o test-runtime-report
	./test-runtime-report
check: test-runtime-report

.PHONY: test-runtime-effects
test-runtime-effects: tests/test_runtime_effects.c src/runtime_services.h src/ssh_transport.h src/runtime_completion.c src/runtime_effects.c src/runtime_completion.h src/runtime_effects.h src/runtime_peers.c src/runtime_peers.h src/runtime_io.h src/runtime_transfer.h src/runtime_socket.h src/session.h src/terminal.h src/doors.h src/chat.h src/session_core.c src/session_core.h src/operation.h src/app_limits.h src/content_limits.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_runtime_effects.c src/runtime_completion.c src/runtime_effects.c src/runtime_peers.c src/session_core.c -lcrypto -o test-runtime-effects
	./test-runtime-effects
check: test-runtime-effects

.PHONY: test-runtime-limits
test-runtime-limits: tests/test_runtime_limits.c src/runtime_limit_config.c src/runtime_limit_config.h src/decimal_input.h src/runtime_limits.h src/app_limits.h src/content_limits.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_runtime_limits.c src/runtime_limit_config.c -o test-runtime-limits
	$(PYTHON) -c "import pathlib, subprocess, tempfile; temp = tempfile.TemporaryDirectory(); subprocess.run(['./test-runtime-limits', str(pathlib.Path(temp.name)/'limits')], check=True); temp.cleanup()"
check: test-runtime-limits

.PHONY: test-runtime-options
test-runtime-options: tests/test_runtime_options.c src/runtime_options.c src/runtime_options.h src/connection_core.c src/connection_core.h src/member_startup.c src/member_startup.h src/member_login.h src/member_id_format.h src/registration_policy.h src/terminal_charset.c $(TERMINAL_HEADERS) src/command_word.h src/decimal_input.h src/ssh_transport.h src/session_display.h src/board.h src/userlog.h src/store_limits.h src/doors.h src/activity.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_runtime_options.c src/runtime_options.c src/connection_core.c src/member_startup.c src/terminal_charset.c -lcrypto $(LDLIBS) $(ICONV_LIBS) -o test-runtime-options
	./test-runtime-options
check: test-runtime-options

.PHONY: test-runtime-presentation
test-runtime-presentation: tests/test_runtime_presentation.c src/runtime_presentation.c src/runtime_presentation.h src/runtime_options.h src/session_ui.h src/session_display.h src/display_resources.h src/menu.h src/messages.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_runtime_presentation.c src/runtime_presentation.c -o test-runtime-presentation
	./test-runtime-presentation
check: test-runtime-presentation

.PHONY: test-runtime-display
test-runtime-display: tests/test_runtime_display.c src/runtime_display.c src/runtime_display.h src/session_display_settings.c src/session_display.h src/session_io.h src/session.h src/session_core.h src/session_ui.h src/operation.h src/display_resources.h src/command_word.h $(TERMINAL_HEADERS)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_runtime_display.c src/runtime_display.c src/session_display_settings.c -o test-runtime-display
	./test-runtime-display
check: test-runtime-display

.PHONY: test-runtime-stream
test-runtime-stream: tests/test_runtime_stream.c tests/test_runtime_interactive.c src/runtime_interactive.c src/runtime_stream.c src/runtime_stream.h src/runtime_interactive.h src/runtime_display.h src/runtime_peers.h src/runtime_io.c src/runtime_io.h src/runtime_transfer.h src/runtime_socket.h src/session.h src/session_core.h src/doors.h src/zmodem_host.h src/connection_core.c src/connection_core.h src/app_limits.h src/terminal_pager.c $(TERMINAL_SOURCES) src/terminal_pager.h src/terminal_limits.h $(TERMINAL_HEADERS) src/telnet.c src/telnet.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_runtime_stream.c tests/test_runtime_interactive.c src/runtime_interactive.c src/runtime_stream.c src/runtime_io.c src/connection_core.c src/terminal_pager.c $(TERMINAL_SOURCES) src/telnet.c -lcrypto $(LDLIBS) $(ICONV_LIBS) -o test-runtime-stream
	./test-runtime-stream
check: test-runtime-stream

.PHONY: test-runtime-watch
test-runtime-watch: tests/test_runtime_watch.c src/runtime_watch.c src/runtime_watch.h src/runtime_channel.h src/runtime_interactive.h src/runtime_deadlines.h src/runtime_door.h src/runtime_queue.h src/runtime_records.h src/runtime_services.h src/runtime_zmodem.h src/runtime_peers.h src/runtime_poll.c src/runtime_poll.h src/runtime_socket.c src/runtime_socket.h src/runtime_io.h src/runtime_transfer.h src/zmodem_host.h src/session.h src/session_core.h src/terminal.h src/doors.h src/connection_core.c src/connection_core.h src/app_limits.h src/content_limits.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_runtime_watch.c src/runtime_watch.c src/connection_core.c src/runtime_poll.c src/runtime_socket.c $(LDLIBS) -o test-runtime-watch
	./test-runtime-watch
check: test-runtime-watch

.PHONY: test-runtime-queue
test-runtime-queue: tests/test_runtime_queue.c src/runtime_queue.c src/runtime_queue.h src/runtime_services.h src/runtime_completion.h src/runtime_zmodem.h src/runtime_peers.h src/runtime_poll.h src/runtime_socket.h src/runtime_io.h src/runtime_transfer.h src/session.h src/session_io.h src/session_core.h src/board.h src/operation.h src/terminal.h src/doors.h src/connection_core.h src/app_limits.h src/content_limits.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_runtime_queue.c src/runtime_queue.c -lcrypto -o test-runtime-queue
	./test-runtime-queue
check: test-runtime-queue

.PHONY: test-runtime-lifecycle
test-runtime-lifecycle: tests/test_runtime_lifecycle.c src/runtime_lifecycle.c src/runtime_lifecycle.h src/runtime_peers.c src/runtime_poll.c src/runtime_socket.c src/runtime_peers.h src/runtime_poll.h src/runtime_socket.h src/runtime_options.h src/runtime_io.h src/runtime_transfer.h src/runtime_channel.h src/runtime_door.h src/runtime_interactive.h src/runtime_records.h src/vault_worker_session.h src/ssh_transport.h src/session.h src/session_core.h src/terminal.h src/doors.h src/connection_core.h src/app_limits.h src/content_limits.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_runtime_lifecycle.c src/runtime_lifecycle.c src/runtime_peers.c src/runtime_poll.c src/runtime_socket.c -lcrypto $(LDLIBS) -o test-runtime-lifecycle
	./test-runtime-lifecycle
check: test-runtime-lifecycle

.PHONY: test-runtime-records
test-runtime-records: tests/test_runtime_records.c src/runtime_records.c src/runtime_records.h src/runtime_peers.h src/runtime_io.h src/runtime_transfer.h src/runtime_socket.h src/session.h src/session_core.h src/board.h src/operation.h src/userlog.h src/userlog_read.h src/userlog_types.h src/terminal.h src/doors.h src/connection_core.h src/app_limits.h src/content_limits.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_runtime_records.c src/runtime_records.c -o test-runtime-records
	./test-runtime-records
check: test-runtime-records

.PHONY: test-runtime-deadlines
test-runtime-deadlines: tests/test_runtime_deadlines.c src/runtime_deadlines.c src/runtime_deadlines.h src/runtime_report.c src/runtime_report.h src/runtime_interactive.h src/runtime_peers.c src/runtime_peers.h src/runtime_io.h src/runtime_transfer.h src/runtime_socket.h src/session.h src/session_core.h src/session_ui.h src/terminal.h src/doors.h src/connection_core.c src/connection_core.h src/connection_protocol.c src/connection_protocol.h src/app_limits.h src/content_limits.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_runtime_deadlines.c src/runtime_deadlines.c src/runtime_report.c src/runtime_peers.c src/connection_core.c src/connection_protocol.c -lcrypto -o test-runtime-deadlines
	./test-runtime-deadlines
check: test-runtime-deadlines

.PHONY: test-runtime-zmodem
test-runtime-zmodem: tests/test_runtime_zmodem.c src/runtime_zmodem.c src/runtime_zmodem.h src/runtime_stream.h src/runtime_peers.h src/runtime_io.h src/runtime_transfer.h src/runtime_socket.h src/session.h src/session_core.h src/terminal.h src/doors.h src/zmodem_host.h src/connection_core.h src/app_limits.h src/content_limits.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_runtime_zmodem.c src/runtime_zmodem.c -o test-runtime-zmodem
	./test-runtime-zmodem
check: test-runtime-zmodem

.PHONY: test-runtime-door
test-runtime-door: tests/test_runtime_door.c src/runtime_door.c src/runtime_door.h src/runtime_stream.h src/runtime_peers.c src/runtime_peers.h src/runtime_io.h src/runtime_transfer.h src/runtime_socket.h src/session.h src/terminal.h src/doors.h src/door_core.h src/door_protocol.c src/door_protocol.h src/door_diagnostics.h src/connection_core.h src/app_limits.h src/content_limits.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_runtime_door.c src/runtime_door.c src/runtime_peers.c src/door_protocol.c -lcrypto -o test-runtime-door
	./test-runtime-door
check: test-runtime-door

.PHONY: test-runtime-channel
test-runtime-channel: tests/test_runtime_channel.c src/runtime_channel.c src/runtime_channel.h src/runtime_poll.h src/runtime_stream.h src/runtime_peers.h src/runtime_io.h src/runtime_transfer.h src/runtime_socket.h src/ssh_transport.h src/session.h src/session_core.h src/connection_core.h src/terminal.h src/app_limits.h src/doors.h src/zmodem_host.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_runtime_channel.c src/runtime_channel.c -o test-runtime-channel
	./test-runtime-channel
check: test-runtime-channel

.PHONY: test-runtime-services
test-runtime-services: tests/test_runtime_services.c src/runtime_services.c src/runtime_services.h src/runtime_report.h src/runtime_userlog.h src/runtime_door.h src/runtime_peers.c src/runtime_peers.h src/runtime_io.h src/runtime_transfer.h src/runtime_socket.h src/session.h src/session_core.h src/connection_core.c src/connection_core.h src/connection_protocol.c src/connection_protocol.h src/operation.h src/app_limits.h src/content_limits.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_runtime_services.c src/runtime_services.c src/runtime_peers.c src/connection_core.c src/connection_protocol.c -lcrypto -o test-runtime-services
	./test-runtime-services
check: test-runtime-services

# Session-local notification policy, independent of stores, transport and rendering.
runtime test-adapters test-session-core test-session-ui-lifecycle: src/notification_core.h
.PHONY: test-notification-core
test-notification-core: tests/test_notification_core.c src/notification_core.c src/notification_core.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_notification_core.c src/notification_core.c -o test-notification-core
	./test-notification-core
check: test-notification-core

# Connector framing and bounded assembly have no UI, storage or socket dependency.
runtime test-adapters: src/connector_core.h
runtime test-adapters test-session-ui-lifecycle test-connector-core test-vault-bridge: src/binary_v1.h
.PHONY: test-connector-core
test-connector-core: tests/test_connector_core.c src/connector_core.c src/connector_core.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_connector_core.c src/connector_core.c -o test-connector-core
	./test-connector-core
check: test-connector-core test-connector-block

.PHONY: test-connector-block
test-connector-block: tests/test_connector_block.c src/connector_core.c src/connector_core.h src/content_limits.h src/binary_v1.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_connector_block.c -o test-connector-block
	./test-connector-block

# Terminal input/display policy is independent of Session and business Core.
runtime test-adapters: src/classic_input.h src/terminal_pager.h
runtime test-adapters memberctl test-record-bytes test-terminal-policy test-session-ui-lifecycle: src/terminal_limits.h
test-display-template test-display-catalog: src/terminal_limits.h src/terminal_cells.h
test-terminal-policy test-session-ui-lifecycle: src/terminal_cells.h
.PHONY: test-terminal-policy
test-terminal-policy: tests/test_terminal_policy.c src/classic_input.c src/classic_input.h src/command_word.h src/terminal_pager.c src/terminal_pager.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_terminal_policy.c src/classic_input.c src/terminal_pager.c -o test-terminal-policy
	./test-terminal-policy
check: test-terminal-policy

# Shared command words and decimal input for arguments, cursors and vault filenames.
test-editor-interface test-ktbbs-input test-mmm-numbers test-mmm-input test-vs-input: src/command_word.h
runtime test-adapters test-wwiv-input test-erika-k-input test-wani-bbs-input test-net-cock-input test-board-wani: src/command_word.h
runtime test-adapters test-connector-protocol test-batch-core test-editor-interface: src/decimal_input.h src/content_limits.h
runtime test-adapters test-connector-protocol test-member-core memberctl: src/member_login.h
test-adapters memberctl: src/member_keys.h
memberctl: src/hex_lower.h src/journal_retention.h
vaultctl test-vault-core test-upload-core test-transfer-connector test-vault-publication: src/decimal_input.h src/content_limits.h
test-userlog test-stage61-userlog test-download-store: src/decimal_input.h
test-erika-k-input test-mmm-input test-mmm-numbers test-wani-bbs-input test-board-wani: src/decimal_input.h src/content_limits.h
test-ktbbs-input test-vs-input: src/decimal_input.h src/content_limits.h

# Connector wire parsing and typed state snapshot (no Session/store dependency).
runtime test-adapters: src/connector_protocol.h
.PHONY: test-connector-protocol
test-link-core test-connector-protocol test-zhost: src/hex_lower.h
test-connector-protocol: tests/test_connector_protocol.c src/connector_protocol.c src/connector_protocol.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_connector_protocol.c src/connector_protocol.c $(LDLIBS) -lcrypto -o test-connector-protocol
	./test-connector-protocol
check: test-connector-protocol

# Editor command/presentation boundaries share the existing document Core.
runtime test-adapters: src/editor_commands.h src/editor_view.h
.PHONY: test-editor-interface
test-editor-interface: tests/test_editor_interface.c src/editor_commands.c src/editor_commands.h src/editor_view.c src/editor_view.h src/editor_core.c src/editor_core.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_editor_interface.c src/editor_commands.c src/editor_view.c src/editor_core.c $(LDLIBS) -lcrypto -o test-editor-interface
	./test-editor-interface
check: test-editor-interface

# Per-session file selection and individual completion receipts.
runtime test-adapters: src/batch_core.h src/batch_protocol.h src/session_batch_request.h src/session_vault_request.h
runtime test-adapters: src/session_profile_request.h src/session_mail_request.h
.PHONY: test-batch-core
test-batch-core: src/app_limits.h tests/test_batch_core.c src/batch_core.c src/batch_core.h src/batch_protocol.c src/batch_protocol.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_batch_core.c src/batch_core.c src/batch_protocol.c -o test-batch-core
	./test-batch-core
check: test-batch-core

runtime test-adapters: src/traversal_core.h src/traversal_protocol.h src/session_check_request.h
.PHONY: test-traversal-core
test-traversal-core: src/bounded_text.h src/mmm_scan_cursor.h src/mmm_notes.h src/article_core.h tests/test_traversal_core.c src/mmm_scan_cursor.c src/traversal_core.c src/traversal_core.h src/traversal_protocol.c src/traversal_protocol.h src/store_limits.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_traversal_core.c src/mmm_scan_cursor.c src/traversal_core.c src/traversal_protocol.c -o test-traversal-core
	./test-traversal-core
check: test-traversal-core

runtime test-adapters memberctl: src/member_index.h
runtime test-adapters memberctl test-record-bytes: src/member_record.h src/content_limits.h
runtime test-adapters test-session-ui-lifecycle test-ui-format test-display-catalog: src/member_removal.h
memberctl test-record-bytes test-member-accounts test-member-mutes test-member-core: src/member_removal.h
test-board-member-pages test-board-vs test-board-wani test-member-settings-store: src/member_removal.h
test-authentication-core test-session-core test-session-conference test-userlog: src/member_removal.h
test-board-article-pages test-board-mail-pages test-board-request test-board-job: src/member_removal.h
test-board-feature-store test-board-management test-board-subscriptions: src/member_removal.h
test-board-vault test-vault-queue test-vault-bridge test-worker-lifecycle test-link-adapter: src/member_removal.h
runtime test-adapters memberctl test-record-bytes test-session-core test-session-ui-lifecycle test-preference-core: src/preference_record.h
runtime test-adapters test-session-core test-session-ui-lifecycle: src/preference_core.h
.PHONY: test-preference-core
test-preference-core: tests/test_preference_core.c src/preference_core.c src/preference_core.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_preference_core.c src/preference_core.c -o test-preference-core
	./test-preference-core
check: test-preference-core

# Session mail navigation and draft response policy, independent of storage/UI.
test-board-mail-pages test-mail-navigation-core: src/bounded_text.h
runtime test-adapters test-mail-core: src/mail_query.h src/mail_navigation_core.h
.PHONY: test-mail-navigation-core
test-mail-navigation-core: tests/test_mail_navigation_core.c src/mail_navigation_core.c src/mail_navigation_core.h src/mail_query.h src/traversal_core.c src/traversal_core.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_mail_navigation_core.c src/mail_navigation_core.c src/traversal_core.c -o test-mail-navigation-core
	./test-mail-navigation-core
check: test-mail-navigation-core

runtime test-adapters: src/list_navigation_core.h src/list_navigation_protocol.h
.PHONY: test-list-navigation-core
test-list-navigation-core: src/command_word.h src/decimal_input.h src/content_limits.h
test-list-navigation-core: tests/test_list_navigation_core.c src/list_navigation_core.c src/list_navigation_core.h src/list_navigation_protocol.c src/list_navigation_protocol.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_list_navigation_core.c src/list_navigation_core.c src/list_navigation_protocol.c -o test-list-navigation-core
	./test-list-navigation-core
check: test-list-navigation-core

runtime test-adapters: src/message_flow_core.h
.PHONY: test-message-flow-core
test-message-flow-core: tests/test_message_flow_core.c src/message_flow_core.c src/message_flow_core.h src/app_limits.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_message_flow_core.c src/message_flow_core.c -o test-message-flow-core
	./test-message-flow-core
check: test-message-flow-core

runtime test-adapters: src/form_flow_core.h src/application_input.h
.PHONY: test-form-flow-core
test-form-flow-core: tests/test_form_flow_core.c src/form_flow_core.c src/form_flow_core.h src/member_fields.c src/member_fields.h src/content_limits.h src/date_filter.h src/utf8_scalar.h src/utf8_plain.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_form_flow_core.c src/form_flow_core.c src/member_fields.c -o test-form-flow-core
	./test-form-flow-core
check: test-form-flow-core

runtime test-adapters test-session-policy-core test-session-ui-lifecycle test-zhost: src/transfer_mode.h
runtime test-adapters test-session-policy-core test-session-ui-lifecycle test-zhost test-download-core test-download-store test-vault-bridge: src/transfer_protocol.h
runtime test-adapters: src/session_classic_internal.h
runtime test-adapters: src/session_policy_core.h src/session_transfer_keys.h src/session_transfer_input.h src/session_vault_input.h
.PHONY: test-session-policy-core test-session-boundaries
test-session-policy-core: src/download_protocol.h tests/test_session_policy_core.c src/session_policy_core.c src/session_policy_core.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_session_policy_core.c src/session_policy_core.c -o test-session-policy-core
	./test-session-policy-core
test-session-boundaries:
	$(PYTHON) tests/test_session_boundaries.py
	$(PYTHON) tests/test_session_operations_harness.py
check: test-session-policy-core test-session-boundaries

runtime test-adapters: src/session_core.h src/session_state.h

.PHONY: test-session-core
test-session-core: tests/test_session_core.c src/session_core.c src/session_core.h src/board.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_session_core.c src/session_core.c -o test-session-core
	./test-session-core
check: test-session-core

# Shared data contracts are independent of the worker lifecycle.
runtime test-adapters test-session-core: src/operation.h src/operation_pages.h src/preference_core.h src/preference_protocol.h
runtime test-adapters: src/session_wwiv.h src/wwiv_input.h src/wwiv_core.h src/vs_core.h src/session_vs.h src/vs_input.h src/net_cock_core.h src/board_subscriptions.h src/session_net_cock.h src/net_cock_input.h src/wani_core.h src/session_wani_bbs.h src/wani_bbs_input.h src/session_big_model.h src/big_model_input.h src/ktbbs_input.h src/session_mmm_internal.h src/mmm_scan_cursor.h src/mmm_notes.h src/mmm_notes_repository.h src/conference_core.h

runtime test-adapters: src/session_ui.h src/session_state.h src/session_io.h

# Public record shapes are shared with isolated Core/Session contract tests.
SESSION_CONTRACT_HEADERS= src/board_features.h src/registration_policy.h src/member_fields.h src/userlog_types.h src/vault_commands.h src/vault_types.h
runtime test-adapters test-session-core test-session-ui-lifecycle: $(SESSION_CONTRACT_HEADERS) src/session_core.h src/app_limits.h
test-authentication-core test-member-core: src/member_fields.h src/registration_policy.h
memberctl: src/registration_policy.h
test-transfer-connector: src/vault_commands.h
runtime vaultctl test-adapters test-transfer-connector test-vault-bridge: src/upload_status.h src/vault_types.h src/app_limits.h
runtime test-adapters test-transfer-connector test-vault-bridge test-download-core: src/vault_reply.h
runtime test-adapters vaultctl test-vault-core test-vault-publication test-upload-core test-transfer-connector test-download-core: src/hex_lower.h
runtime test-adapters test-vault-bridge test-userlog test-stage61-userlog test-download-core test-editor-interface test-ui-format test-connector-protocol: src/reply_text.h
test-article-core test-traversal-core test-userlog test-stage61-userlog: src/member_fields.h src/userlog_types.h
vaultctl memberctl dbconvert test-download-core test-vault-core test-vault-query-core test-vault-management-core test-mail-core test-upload-core test-transfer-connector test-vault-publication: src/vault_types.h src/app_limits.h


.PHONY: test-session-ui-lifecycle
test-session-ui-lifecycle: tests/test_session_ui_lifecycle.c src/session.c src/session_ui.c src/session_menu_layout.c src/session_core.c src/connector_core.c src/terminal_pager.c src/session_display.c src/session_display_lists.c src/session_display_settings.c $(DISPLAY_SOURCES) src/messages.c src/session.h src/session_ui.h src/session_io.h src/zmodem_host.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_session_ui_lifecycle.c src/session.c src/session_ui.c src/session_menu_layout.c src/session_core.c src/connector_core.c src/terminal_pager.c src/session_display.c src/session_display_lists.c src/session_display_settings.c $(DISPLAY_SOURCES) src/messages.c -lcrypto $(LDLIBS) -o test-session-ui-lifecycle
	./test-session-ui-lifecycle
check: test-session-ui-lifecycle

# Lightweight checks on every supported host; encrypted interoperability is
# added to existing Hosted Linux CI with libssh and OpenSSH, not LAN PR runners.
test-ssh-sources:
	$(PYTHON) tests/test_ssh_sources.py
	$(PYTHON) tests/test_freebsd_door_rc.py

check: test-ssh-sources

.PHONY: test-storage-relations
check: test-storage-relations test-storage-init
.PHONY: test-storage-init
test-storage-init:
	$(CC) $(CPPFLAGS) $(SQLITE_CFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_storage_init_failure.c -pthread -lcrypto $(SQLITE_LIBS) $(LDLIBS) -o test-storage-init
	$(PYTHON) -c "import pathlib, subprocess, tempfile; temp = tempfile.TemporaryDirectory(); subprocess.run(['./test-storage-init', str(pathlib.Path(temp.name)/'bbs.sqlite')], check=True); temp.cleanup()"

test-storage-relations test-storage-normalized: tests/storage_codec_fixture.h
test-record-bytes test-storage-relations: tests/record_frame_cases.h

test-storage-relations: tests/test_storage_relations.c src/storage_records.inc
	$(CC) $(CPPFLAGS) $(SQLITE_CFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_storage_relations.c -lcrypto $(SQLITE_LIBS) -o test-storage-relations
	./test-storage-relations
	$(PYTHON) tests/test_structured_relations.py
.PHONY: test-ui-selection
test-ui-selection: runtime
	$(PYTHON) tests/test_ui_selection.py ./runtime
check: test-ui-selection
# All Door launch paths rebuild when the opt-in isolation adapter changes.
runtime: src/door_isolation.inc src/door_handoff.inc src/door_service_client.inc
runtime: src/door_diagnostics.h

.PHONY: test-door-broker
check: test-door-broker
test-door-broker:
	$(PYTHON) tests/test_door_worker_diagnostics.py
	$(PYTHON) tests/test_door_diagnostics.py
	$(PYTHON) tests/test_door_broker.py
	$(PYTHON) tests/test_door_processes.py
	$(PYTHON) tests/test_door_solaris_admission.py
	$(PYTHON) tests/test_door_solaris_lifecycle.py
	$(PYTHON) tests/test_door_solaris_service.py
	$(PYTHON) tests/test_door_solaris_supervisor.py
	$(PYTHON) tests/test_door_solaris_slot.py
	$(PYTHON) tests/test_solaris_door_boundary.py
	$(PYTHON) tests/test_solaris_door_jail.py
	$(PYTHON) tests/test_door_isolation_admission.py
	$(PYTHON) tests/test_door_services.py

# Journal and SQLite readers must agree on fixed and compact record boundaries.
RECORD_FRAME_HEADERS = src/vault_frame.h src/vault_checksum.h src/board_frame.h src/event_frame.h src/mail_record.h src/member_frame.h src/content_limits.h src/record_bytes.h
test-record-bytes: src/member_frame.h
test-record-bytes test-board-thread test-board-deletions: src/board_frame.h src/record_bytes.h
test-board-deletions: src/board_record.h src/content_limits.h
test-member-accounts test-member-mutes: $(RECORD_FRAME_HEADERS)
runtime test-adapters dbconvert vaultctl memberctl generate-structured generate-scale generate-members: $(RECORD_FRAME_HEADERS)
test-vault-core test-vault-publication test-upload-core test-transfer-connector test-chat test-zhost: $(RECORD_FRAME_HEADERS)
test-userlog test-stage61-userlog test-activity-store test-download-store: $(RECORD_FRAME_HEADERS)
test-storage-init test-storage-relations test-storage-normalized test-profile-store: $(RECORD_FRAME_HEADERS)

# Native journals and their SQLite projections share the byte order and checksum.
test-record-bytes test-activity-store test-download-store test-storage-normalized: src/record_bytes.h
runtime dbconvert test-adapters vaultctl memberctl test-storage-normalized test-storage-relations: src/group_bits.h
test-vault-core test-upload-core test-transfer-connector test-chat test-zhost test-userlog test-stage61-userlog: src/group_bits.h
test-activity-store test-download-store generate-structured generate-scale generate-members: src/group_bits.h
test-member-accounts test-member-mutes test-member-core test-catalog-group-core: src/group_bits.h
# Generated schema descriptors and every storage consumer use the same codec.
runtime dbconvert test-adapters vaultctl test-vault-core test-upload-core test-transfer-connector test-chat test-zhost test-userlog test-stage61-userlog memberctl generate-structured generate-scale generate-members test-storage-relations: src/record_bytes.h src/storage_normalized.inc src/storage_normalized_fields.inc src/storage_vault.inc
.PHONY: test-storage-normalized
test-storage-normalized: tests/test_storage_normalized.c src/storage_records.inc src/storage_normalized.inc src/storage_normalized_fields.inc src/storage_vault.inc
	$(PYTHON) scripts/normalized_fields.py --check
	$(CC) $(CPPFLAGS) $(SQLITE_CFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_storage_normalized.c -lcrypto $(SQLITE_LIBS) -o test-storage-normalized
	./test-storage-normalized
	$(PYTHON) tests/test_storage_normalized.py
check: test-storage-normalized

# The authoritative codec changed: exercise scale/RSS once in existing check.
check: test-stage70-scale

.PHONY: test-conference-core test-conference test-session-conference
test-session-conference: tests/test_session_conference.c src/session_conference.c src/command_word.h src/decimal_input.h src/content_limits.h src/session.h src/session_ui.h src/session_internal.h src/session_display.h src/conference_core.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_session_conference.c src/session_conference.c $(LDLIBS) -o test-session-conference
	./test-session-conference

test-conference-core: tests/test_conference_core.c src/conference_core.c src/conference_core.h src/chat_core.c src/chat_core.h
	$(CC) $(CPPFLAGS) $(SQLITE_CFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_conference_core.c src/conference_core.c src/chat_core.c $(SQLITE_LIBS) -o test-conference-core
	./test-conference-core

test-conference: runtime dbconvert
	$(PYTHON) tests/test_conference.py ./runtime

check: test-conference-core test-conference test-session-conference

.PHONY: test-mmm-ui
runtime test-adapters: src/mmm_input.h
test-mmm-input test-mmm-numbers: src/app_limits.h src/bounded_text.h
test-mmm-ui: runtime
	$(PYTHON) tests/test_mmm_ui.py ./runtime
	$(PYTHON) tests/test_mash_ui.py ./runtime
check: test-mmm-ui

.PHONY: test-board-reachability
test-board-reachability: runtime
	$(PYTHON) tests/test_board_reachability.py ./runtime
	$(PYTHON) tests/test_board_reachability.py ./runtime --display-resources
check: test-board-reachability

.PHONY: test-registration-profiles
test-registration-profiles: runtime
	$(PYTHON) tests/test_automatic_registration.py ./runtime --profiles-only
check: test-registration-profiles

.PHONY: test-terminal-menu-layout
test-terminal-menu-layout: runtime vaultctl
	$(PYTHON) tests/test_terminal_menu_layout.py ./runtime
check: test-terminal-menu-layout

.PHONY: test-mmm-services
test-mmm-services: runtime vaultctl
	$(PYTHON) tests/test_mmm_services.py ./runtime ./vaultctl
	$(PYTHON) tests/test_mmm_services.py ./runtime ./vaultctl mash
check: test-mmm-services

.PHONY: test-mmm-traversal
test-mmm-traversal: runtime
	$(PYTHON) tests/test_mmm_traversal.py ./runtime
check: test-mmm-traversal

.PHONY: test-mmm-numbers
test-mmm-numbers: tests/test_mmm_numbers.c src/mmm_input.c src/mmm_input.h src/mmm_notes.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_mmm_numbers.c src/mmm_input.c $(LDLIBS) -o test-mmm-numbers
	./test-mmm-numbers
check: test-mmm-numbers

.PHONY: test-mmm-input
test-mmm-input: tests/test_mmm_input.c src/mmm_input.c src/mmm_input.h src/mmm_notes.h src/editor_core.c $(TERMINAL_SOURCES) $(TERMINAL_HEADERS) src/telnet.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_mmm_input.c src/mmm_input.c src/editor_core.c $(TERMINAL_SOURCES) src/telnet.c -lcrypto $(LDLIBS) $(ICONV_LIBS) -o test-mmm-input
	./test-mmm-input
check: test-mmm-input test-ktbbs test-big-model

.PHONY: test-big-model test-big-model-input
test-big-model: test-big-model-input runtime vaultctl dbconvert liner-notes-door-lock
	$(PYTHON) tests/test_big_model_ui.py ./runtime ./vaultctl ./dbconvert
	$(PYTHON) tests/test_big_model_menu_layout.py ./runtime

test-big-model-input: tests/test_big_model_input.c src/big_model_input.c src/big_model_input.h src/command_word.h src/chat_core.c src/date_filter.h src/date_display.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_big_model_input.c src/big_model_input.c src/chat_core.c -o test-big-model-input
	./test-big-model-input
.PHONY: test-ktbbs test-ktbbs-input
test-ktbbs: test-ktbbs-input runtime vaultctl dbconvert
	$(PYTHON) tests/test_ktbbs_ui.py ./runtime ./vaultctl ./dbconvert

test-ktbbs-input: tests/test_ktbbs_input.c src/ktbbs_input.c src/ktbbs_input.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_ktbbs_input.c src/ktbbs_input.c -o test-ktbbs-input
	./test-ktbbs-input

.PHONY: test-wani-bbs test-wani-bbs-input
test-wani-bbs: test-wani-bbs-input runtime liner-notes-door-lock vaultctl
	$(PYTHON) tests/test_wani_bbs_ui.py ./runtime
	$(PYTHON) tests/test_wani_menu_layout.py ./runtime

test-wani-bbs-input: tests/test_wani_bbs_input.c src/wani_bbs_input.c src/wani_bbs_input.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_wani_bbs_input.c src/wani_bbs_input.c -o test-wani-bbs-input
	./test-wani-bbs-input

check: test-wani-bbs

.PHONY: test-net-cock test-net-cock-input
test-net-cock: test-net-cock-input runtime vaultctl dbconvert liner-notes-door-lock
	$(PYTHON) tests/test_net_cock_ui.py ./runtime ./vaultctl ./dbconvert
	$(PYTHON) tests/test_net_cock_menu_layout.py ./runtime

test-net-cock-input: tests/test_net_cock_input.c src/net_cock_input.c src/net_cock_input.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_net_cock_input.c src/net_cock_input.c -o test-net-cock-input
	./test-net-cock-input

check: test-net-cock

.PHONY: test-vs test-vs-input
test-vs: test-vs-input runtime vaultctl dbconvert
	$(PYTHON) tests/test_vs_ui.py ./runtime
	$(PYTHON) tests/test_vs_menu_layout.py ./runtime

test-vs-input: tests/test_vs_input.c src/vs_input.c src/vs_input.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_vs_input.c src/vs_input.c -o test-vs-input
	./test-vs-input

check: test-vs

.PHONY: test-wwiv test-wwiv-input
test-wwiv: test-wwiv-input runtime vaultctl
	$(PYTHON) tests/test_wwiv_ui.py ./runtime ./vaultctl

test-wwiv-input: tests/test_wwiv_input.c src/wwiv_input.c src/wwiv_input.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_wwiv_input.c src/wwiv_input.c -o test-wwiv-input
	./test-wwiv-input

check: test-wwiv

.PHONY: test-erika-k test-erika-k-input
runtime test-adapters: src/session_erika_k.h src/erika_k_input.h src/erika_k_core.h
test-erika-k-input: tests/test_erika_k_input.c src/erika_k_input.c src/erika_k_input.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_erika_k_input.c src/erika_k_input.c -o test-erika-k-input
	./test-erika-k-input

test-erika-k: test-erika-k-input runtime vaultctl
	$(PYTHON) tests/test_erika_k_ui.py ./runtime ./vaultctl

check: test-erika-k

test-display-template: tests/test_display_template.c src/display_template.c src/display_template.h src/terminal_pager.c src/terminal_pager.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_display_template.c src/display_template.c src/terminal_pager.c -o test-display-template
	./test-display-template

.PHONY: test-ui-format
test-ui-format: tests/test_ui_format.c $(UI_FORMAT_SOURCES) src/ui.h src/messages.c src/menu.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_ui_format.c $(UI_FORMAT_SOURCES) src/messages.c src/menu.c -o test-ui-format
	./test-ui-format

check: test-ui-format

.PHONY: test-display-template test-display-catalog

test-display-catalog: tests/test_display_catalog.c $(DISPLAY_SOURCES) src/terminal_pager.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_display_catalog.c $(DISPLAY_SOURCES) src/terminal_pager.c -o test-display-catalog
	./test-display-catalog
test-display-resources: runtime vaultctl
	$(PYTHON) tests/display_menu_inventory.py --check
	$(PYTHON) tests/test_display_resources.py ./runtime

.PHONY: test-display-resources
check: test-display-template test-display-catalog test-display-resources test-terminal-codec test-terminal-charset

.PHONY: test-terminal-codec test-terminal-charset
test-terminal-codec: tests/test_terminal_charset.c $(TERMINAL_SOURCES) $(TERMINAL_HEADERS) src/telnet.c src/telnet.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -std=c11 -Wall -Wextra -Werror -Isrc tests/test_terminal_charset.c $(TERMINAL_SOURCES) src/telnet.c -lcrypto $(LDLIBS) $(ICONV_LIBS) -o test-terminal-codec
	./test-terminal-codec

test-terminal-charset: runtime
	$(PYTHON) tests/test_terminal_charset.py ./runtime

# Development only. Keep the pinned tools out of all, check and install.
.PHONY: quality-baseline
quality-baseline:
	$(PYTHON) -B scripts/quality/test_quality.py
	$(PYTHON) -B scripts/quality/test_format_sources.py
	$(PYTHON) -B scripts/quality/audit.py

.PHONY: test-api-docs api-docs api-docs-extra
test-api-docs:
	$(PYTHON) -B scripts/quality/test_api_docs.py

api-docs: test-api-docs
	$(PYTHON) -B scripts/quality/api_docs.py

api-docs-extra: test-api-docs
	$(PYTHON) -B scripts/quality/api_docs.py --extra-headers

.PHONY: behavior-check
behavior-check:
	$(PYTHON) -B scripts/quality/check_boundaries.py
	$(PYTHON) -B scripts/quality/check_behavior.py

# Explicit development commands. Compare in scratch space before touching tracked files.
.PHONY: format format-check
format:
	$(PYTHON) -B scripts/quality/format_sources.py --write

format-check:
	$(PYTHON) -B scripts/quality/format_sources.py
