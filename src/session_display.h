#ifndef LINER_SESSION_DISPLAY_H
#define LINER_SESSION_DISPLAY_H

#include "session_ui.h"
#include "display_resources.h"

/* Configure once from Runtime before the event loop. */
int session_display_configure(const SessionUiConfig *,const char *,const char *,int);
int session_display_emit(Session *,DisplayScreen);
int session_display_emit_menu(Session *,DisplayScreen,const DisplayMenuView *);
int session_display_emit_doors(Session *,const DoorListing *,int with_heading);
int session_display_render(Session *,DisplayScreen,int ansi,char *,size_t);
int session_display_default_language(const char *,Language *,int allow_fallback);
void session_display_init_language(Session *);
int session_display_choose_language(Session *,const char *,Language *);
const char *session_display_language(const Session *,Language);
int session_display_language_list(Session *,const char *);
int session_display_language_save(Session *,const char *,Language);
void session_display_restore_language(Session *,const char *,Language *);

#endif
