#include "session_display.h"
#include "session_io.h"
#include "session.h"
#include <stdlib.h>

static DisplayResources *resources;
static int use_ansi;

static void cleanup(void) {
    display_resources_free(resources);
    resources=NULL;
}

int session_display_configure(const SessionUiConfig *config,const char *standard,const char *local,int ansi) {
    const char *uis[SESSION_UI_MAX];
    for(unsigned i=0;i<config->count;i++)uis[i]=config->adapters[i]->name;
    int first=resources==NULL;
    if(!display_resources_load(&resources,standard,local,uis,config->count))return 0;
    if(first && atexit(cleanup)) { cleanup();return 0; }
    use_ansi=ansi;
    return 1;
}

int session_display_emit(Session *s,DisplayScreen screen) {
    if(!resources || s->connection.door || s->connection.zmodem ||
       s->connection.binary || s->connection.legacy_connector)return 0;
    SessionUiSnapshot ui=session_ui_snapshot(s);
    if(!ui.menu || ui.secret)return 0;
    DisplayContext view={
        .ui=session_ui_name(s),.language=language_code(ui.language),
        .user=s->core.user?s->core.username:"",
        .connection=s->core.id,.member=s->core.user!=0,
        .admin=s->core.user && s->core.admin,.sigop=s->core.user && s->core.sigop,
        .mail=board_feature_enabled("mail"),.chat=board_feature_enabled("chat"),
        .vault=board_feature_enabled("vault"),.caps={.ansi=use_ansi}
    };
    char text[DISPLAY_OUTPUT_MAX];
    if(!display_resources_render(resources,screen,&view,text,sizeof(text)))return 0;
    session_impl_queue_text(s,text);
    return 1;
}
