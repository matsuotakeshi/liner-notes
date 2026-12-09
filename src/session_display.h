#ifndef LINER_SESSION_DISPLAY_H
#define LINER_SESSION_DISPLAY_H

#include "session_ui.h"
#include "display_resources.h"

/* Configure once from Runtime before the event loop. */
int session_display_configure(const SessionUiConfig *,const char *,const char *,int);
int session_display_emit(Session *,DisplayScreen);

#endif
