# v0.77 audit of terminal UI and Session boundaries

Baseline `e1f4c52f2851aabb511111c7d6084432c337bd0b`. The registry in `src/session_ui.c` contains ten adapters. This record covers source paths, local contract checks and their limits. The audit-wide CSV and release verification record track the final SHA and platforms.

## Adapter paths

| Adapter | Input, result and worker paths reviewed |
| --- | --- |
| RTBBS | `session_rtbbs.c` dispatches form and command handlers. `session_impl_submit` sends requests through the session port. Article, member and mailbox operations return typed results. `session_connector.c` and `session_web_view.c` also serve legacy RAW/connector forms. The read-only station feature checks in these files control presentation and routing. |
| MMM | `index_page`, `mmm_ui_read_article`, `browse_result` and `open_news_result` in `session_mmm.c` obtain notes and scan results through the worker. The article and note services apply board grants and membership. Lists and continuation cursors are private UI state. |
| MASH | The distinct MASH adapter maps `mash_menu_command` and the MASH parser to the shared MMM note and service operations. Its menu and command spellings select operations. Authentication and scan-list persistence follow the same worker paths as MMM. |
| KTBBS | `find_page`, `ktbbs_render_articles` and the body pager in `session_ktbbs.c` keep the screen's persistent IDs. Requests for a flat page and the subsequent body are independently handled by the worker and Article Core. |
| BIG-Model | `list_page`, `read_article`, `big_model_scanlist` and `save_scanlist` in `session_big_model.c` submit typed pages and the member's exploration-list edits. `board.c` dispatches them to `article_news_filtered`, `flat_scanlist` and `flat_scanlist_save`. |
| WANI-BBS | `list_articles` and `wani_result` distinguish flat boards, notes, notes pages and sequencer operations. `wani_settings_store.inc` uses Article and member services to authorize and persist the chosen action. The virtual path and display position stay in the adapter. |
| NET-COCK | `flat_page`, `scan_board`, `read_header` and `net_cock_result` keep headers, body navigation and read acknowledgements distinct. `net_cock_store.inc` uses `article_header`, `article_enter_board` and NET-COCK-scoped member checkpoints. |
| VS | `page`, `read_body`, `next_board` and `page_result` select the display order. `vs_store.inc` delegates related reading to `article_vs_thread`, flat reading to `article_browse_board` and durable pointers to the member service. |
| WWIV | `title_page`, `scan` and `wwiv_result` use the article/member worker operations. PDS navigation is in `session_wwiv_pds.c`, where directory entries, files and transfer completions come from shared services. The worker now asks Article Core for the complete authorized page including read markers. |
| ERIKA-K | `index_page`, `append_page`, `next_body` and `erika_tick` in `session_erika_k_board.c` use `article_append_page` and distinct body and read-mark requests. `ordered_thread` validates the root, board and each candidate's visibility. A request visits up to 256 IDs and returns at most eight rows. The pager submits a mark only after its final output drains. `session_erika_k.c` uses live presence snapshots and the shared chat path for targeted telegrams. |

## Findings and corrections

| Baseline location | Finding and change | Commit |
| --- | --- | --- |
| `session_auth.c`, `session_mmm.c`, `session_results.c`, `session.c` | Authentication callbacks registered chat identity and administrator state in multiple renderers. A successful common authentication result now establishes the chat participant. The runtime applies committed preferences. | `4a2ba76` |
| `session.c::session_logout`, RTBBS state | The active RTBBS adapter previously retained private form/reader fields across logout. The shared lifecycle now invokes the active adapter's logout cleanup, retaining only presentation settings needed at the next login. Inactive state is discarded. | `4a2ba76` |
| Adapter and operation headers | Reading records or station settings exposed private worker and storage APIs through transitive includes. Public record shapes, operation tags and read-only startup settings now carry only their required contracts. Grant clearing is private to Session Core. | `ca4796b` |
| `board.c::wwiv_execute`, `article_core.c` | WWIV assembled unread markers directly from the member store after receiving an article page. Unread filters could also skip the storage-health check on a seen row. Article Core returns an authorized annotated page or a typed error with cleared output. Listing leaves marks untouched. | `1c54872` |
| `session_chat.c`, `session_mmm.c::chat_kick` | A committed chat removal closed the targeted RTBBS connection. The other nine adapters returned to their menu. The common session dispatcher now disconnects the participant, delivers the notice and closes the selected connection. Runtime retains the member and chat-state filters. Other connections belonging to the member stay open. | `217859a` |
| `terminal_pager.c::terminal_wrap_prefix` | UTF-8 cell decoding used bytes past a caller-supplied text span when the span ended inside a multibyte character. The decoder respects the span for both reads and the returned prefix length. | `5713360` |
| `session_wwiv.c` | WWIV now delays a read mark until the transport drains the last page. The session retains subsequent input while awaiting delivery. | `63d1a1a` |

## Routing, guards and limits

- `session_core_submit` binds the operation's slot, session, member, credential epoch and grant arrays from the live session. The board worker checks account suspension and epoch before dispatch. Private services reauthorize the requested board, article, mailbox or vault object. The presentation number and a previously displayed entry do not grant access.
- `session_core_matches` checks active/closing state, slot and session identity. `session_core_receive` supplies a borrowed view over the current completion. The runtime handles account-wide epoch and preference updates independently of the requesting renderer. UI changes are gated on the active operation, transfer/editor/door and adapter lifecycle state.
- `tests/test_session_boundaries.py` starts from every `SESSION_SOURCES` input and recursively follows project includes. It checks forbidden storage headers and references to their declared symbols, domain-to-adapter dependencies, selected Core-owned identity/grant fields, and dispatch order. The only worker lifecycle includes allowed in this graph are in `session.c` and `session_ui.c`. Their uses are request submission and live conference-session binding. The shared chat API is the event-loop service for live participants and performs its own target-generation and preference checks.
- The source check examines ordinary C includes, declarations and identifier use. Runtime tests check ownership, failed operations, revocation, stale completions and projection cleanup. Port-specific preprocessor expansions and native transport behavior still require the corresponding builds and native tests.

## Local verification

Windows x64, MSYS2 UCRT64 GCC, C11 with warnings as errors. The Article Core, Member Core, Authentication Core, Vault Query Core, Mail Core, Traversal Core, terminal policy, Session Core, session lifecycle, WWIV input and ERIKA-K input test targets passed. All 11 Python session boundary checks passed. The new native adapter test exercises a committed chat removal with each registered adapter and verifies that the session rejects a subsequent completion.

The full adapter integration executable requires the project's POSIX file-locking and storage interfaces. UCRT compilation stopped at missing POSIX interfaces including `struct flock` and `F_SETLK`. Its full execution, live Telnet/SSH, multi-OS runs and release candidate verification are tracked separately in CI.
