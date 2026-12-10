#include "session_erika_k.h"
#include "chat.h"
#include "menu.h"
#include "registration_policy.h"
#include "session_policy_core.h"
#include "vault_commands.h"
#include <errno.h>
#include <openssl/crypto.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int key(ErikaCommand c,const char *word) { return !strcmp(c.key,word); }

const char *erika_date(uint64_t stamp,char out[32]) {
    time_t at=(time_t)stamp;
    if(stamp && at>0 && (uint64_t)at==stamp) {
        const struct tm *local=localtime(&at);
        if(local && strftime(out,32,"%Y/%m/%d %H:%M",local))return out;
    }
    return "-";
}

int erika_secret(const Session *s) {
    ErikaPrompt prompt=erika_view(s)->prompt;
    return prompt>=ERIKA_PASS_OLD && prompt<=ERIKA_PASS_REPEAT;
}

int erika_ready(const Session *s) {
    const ErikaUi *u=erika_view(s);
    return u->prompt==ERIKA_IDLE && !u->advance && !u->restore_settings;
}

int erika_prompt(Session *s) {
    const ErikaUi *u=erika_view(s);
    const MmmUi *m=&u->shared;
    if(u->restore_settings)return 1;
    if(!s->core.user && u->prompt==ERIKA_REGISTER_ID && !m->input)
        mmm_say(s,"New account ID> ","登録する会員ID> ");
    else if(m->input==INPUT_LOGIN || (!s->core.user && !m->input))mmm_say(s,"ID> ","会員ID / ID> ");
    else if(m->input==INPUT_PASSWORD)mmm_say(s,"Password> ","パスワード / Password> ");
    else if(m->input==INPUT_TITLE)mmm_say(s,"Title> ","題名 / Title> ");
    else if(m->input==INPUT_BODY) {
        if(!session_display_emit(s,DISPLAY_EDITOR_BODY_PROMPT))mmm_say(s,"Text> ","本文 / Text> ");
    } else if(m->input==INPUT_EDITOR) {
        if(!session_display_emit(s,DISPLAY_EDITOR_PROMPT))mmm_say(s,"Editor> ","編集 / Editor> ");
    }
    else if(m->input)return 0;
    else if(u->prompt==ERIKA_TELEGRAM) {
        if(!session_display_emit(s,DISPLAY_DIALOG_TELEGRAM_TEXT))mmm_say(s,"Telegram> ","電文 / Telegram> ");
    }
    else if(u->prompt==ERIKA_CALL_SCREEN)mmm_say(s,"CALL> ","CALL> ");
    else if(u->prompt==ERIKA_CHAT_PICK) {
        if(!session_display_emit(s,DISPLAY_DIALOG_CHAT_ROOM))mmm_say(s,"Room> ","部屋 / Room> ");
    }
    else if(u->prompt==ERIKA_BODY_MORE || u->prompt==ERIKA_THREAD_MORE) {
        if(!session_display_emit(s,DISPLAY_APPEND_PROMPT))
            mmm_say(s,"More [Enter/Q]> ","続き [Enter/Q]> ");
    } else if(u->prompt==ERIKA_PASS_OLD)mmm_say(s,"Current password> ","現在のパスワード> ");
    else if(u->prompt==ERIKA_PASS_NEW)mmm_say(s,"New password> ","新しいパスワード> ");
    else if(u->prompt==ERIKA_PASS_REPEAT)mmm_say(s,"Repeat new password> ","新しいパスワードの再入力> ");
    else if(u->prompt==ERIKA_MAIL_TO) {
        if(!session_display_emit(s,DISPLAY_DIALOG_MAIL_TO))mmm_say(s,"To> ","宛先 / To> ");
    } else if(u->prompt==ERIKA_DELETE_ARTICLE || u->prompt==ERIKA_DELETE_MAIL || u->prompt==ERIKA_DELETE_FILE) {
        if(!session_display_emit(s,DISPLAY_DELETE_CONFIRM))
            mmm_say(s,"Delete this item [Y/N]> ","この項目を削除しますか [Y/N]> ");
    }
    else if(u->advance) { /* The next bounded body starts after buffered output drains. */ }
    else if(m->screen==NOTES_SCREEN && m->parent) {
        char text[36];snprintf(text,sizeof(text),"(BJ\\%u) BOARD> ",m->parent);session_impl_queue_text(s,text);
    } else {
        static const char *const prompts[]={
            [MAIN_SCREEN]="MAIN> ",[NOTES_SCREEN]="BOARD> ",[BOARD_SCREEN]="BOARD> ",
            [INDEX_SCREEN]="INDEX> ",[OPEN_SCREEN]="APPEND> ",[MAIL_SCREEN]="MAIL> ",
            [FILER_SCREEN]="FILE> ",[CHAT_SCREEN]="CHAT #0> ",[TERM_SCREEN]="MODE> ",[GAMES_SCREEN]="GAME> ",
            [MANAGE_SCREEN]="ADMIN> ",[TALK_SCREEN]="TALK> "
        };
        if((unsigned)m->screen>=sizeof(prompts)/sizeof(prompts[0]) || !prompts[m->screen])return 0;
        session_impl_queue_text(s,prompts[m->screen]);
    }
    return 1;
}

static void main_menu(Session *s) {
    typedef struct { SessionMenuItem item; const char *feature; } Offered;
    static const Offered items[]={
        {{"1  BM","Boards / forums","ボード／フォーラム"},NULL},
        {{"2  FM","File library","ファイル保管庫"},"vault"},
        {{"3  MAIL","Mail","メール"},"mail"},
        {{"4  C","Telegram / chat","電報／チャット"},"chat"},
        {{"6  MODE","Settings","環境設定"},NULL},
        {{"7","Mail to SYSOP","SYSOP宛メール"},"mail"},
        {{"9  BYE","Disconnect","接続終了"},NULL},
        {{"A","Unread tour","自動運転"},NULL},
        {{"ASET","Tour order","自動運転設定"},NULL},
        {{"MA","Board map","ボードマップ"},NULL},
        {{"T","Unread index","未読検索"},NULL},
        {{"V","Access log","アクセス記録"},NULL},
        {{"H","Command help","コマンド一覧"},NULL}
    };
    SessionMenuItem shown[sizeof(items)/sizeof(items[0])];
    unsigned count=0;
    for(unsigned i=0;i<sizeof(items)/sizeof(items[0]);i++)
        if(!items[i].feature || board_feature_enabled(items[i].feature))shown[count++]=items[i].item;
    if(erika_view(s)->flags&ERIKA_ANSI)session_impl_queue_text(s,"\033[1m");
    session_menu_heading(s,"Liner Notes | ERIKA-K style","Liner Notes | 絵理香K版風");
    if(erika_view(s)->flags&ERIKA_ANSI)session_impl_queue_text(s,"\033[0m");
    session_menu_items(s,3,shown,count);
    mmm_extensions_hint(s);
    session_ui_menu_hint(s);
}

static void call_menu(Session *s) {
    if(session_display_emit(s,DISPLAY_TELEGRAM_MENU))return;
    session_menu_heading(s,"Telegram service","電報サービス");
    SESSION_MENU_ITEMS(s,2,{"Line #","Address a telegram","番号で宛先を選ぶ"},{"Enter","List connections","回線一覧"},
        {"P [text]","One-line profile","一行プロフィール"},{"S [ON|OFF]","Receive telegrams","電報受信"},
        {"A / B","Bell off / on","ベル OFF／ON"},{"X","Chat room","チャット選択"},{".","Return","戻る"},{"H","Help","ヘルプ"});
}

void erika_menu(Session *s,int requested) {
    const ErikaUi *u=erika_view(s);
    const MmmUi *m=&u->shared;
    if(!s->core.user) {
        mmm_say(s,"ERIKA-K style | Enter your ID.\r\n",
                  "絵理香K版風 | 会員IDを入力\r\n");
        if(members_registration_mode()!=2)mmm_say(s,"0 / 0 ID: register\r\n","0 / 0 ID: 入会登録\r\n");
        return;
    }
    if(u->prompt==ERIKA_CALL_SCREEN) { call_menu(s);return; }
    if(u->prompt==ERIKA_CHAT_PICK) {
        if(!session_display_emit(s,DISPLAY_CHAT_ROOM_MENU))
            SESSION_MENU_ITEMS(s,1,{"0","Enter the common chat room","共通チャットへ"},{"Enter","Cancel","中止"});
        return;
    }
    if(m->screen==INDEX_SCREEN && mmm_display_submenu(s,DISPLAY_ARTICLE_INDEX_MENU,
            &(DisplayMenuView){.reading={.more=u->index_next!=0,.title=m->board_title}}))return;
    if(m->screen!=FILER_SCREEN && mmm_custom_submenu(s,m->screen))return;
    switch(m->screen) {
    case MAIN_SCREEN:
        if((requested || !(u->flags&ERIKA_QUIET)) && !mmm_custom_main(s))main_menu(s);
        break;
    case NOTES_SCREEN:
        SESSION_MENU_ITEMS(s,2,{"Number","Select board / forum","ボード／フォーラム選択"},{"BJ #ID","Open by board ID","永続ボードIDで開く"},
            {"T / 00 / 0","Unread on selected board","選択中ボードの未読"},{"Enter","Parent menu","上位へ"},
            {"/","Main menu","主メニュー"},{"H / ?","Help","ヘルプ"});
        if(m->parent)mmm_say(s,"BX: parent board index\r\n","BX: 親ボードの記事一覧\r\n");
        if(m->next)mmm_say(s,"MORE: next boards\r\n","MORE: 次のボード一覧\r\n");
        break;
    case BOARD_SCREEN: case INDEX_SCREEN: case OPEN_SCREEN:
        SESSION_MENU_ITEMS(s,2,{"BX","Base index","ベース記事一覧"},{"BR ID [FROM]","Read thread","アペンド読書"},
            {"BW","New base article","新規記事"},{"APPEND","Reply to open base","表示中の記事に返信"},
            {"T","Unread threads","未読のある記事"},{"UP / /","Board list / main","ボード一覧／主メニュー"});
        if(m->screen==BOARD_SCREEN && m->board_has_children)mmm_say(s,"SUB: boards within this forum\r\n","SUB: フォーラム内のボード\r\n");
        if(m->screen==INDEX_SCREEN && u->index_next)mmm_say(s,"MORE: next index page\r\n","MORE: 記事一覧の続き\r\n");
        break;
    case MAIL_SCREEN:
        session_menu_heading(s,"Electronic mail","電子メール");
        SESSION_MENU_ITEMS(s,2,{"MX / UNREAD","Inbox / unread","受信／未読"},{"MR ID","Read","本文"},
            {"MW [ID]","Compose","新規作成"},{"REPLY ID","Reply","返信"},{"SENT","Sent mail","送信済み"},
            {"MKILL ID","Delete","削除"},{"MORE","Next page","続き"},{"LN / /","Extensions / main","拡張／主メニュー"});
        break;
    case FILER_SCREEN:
        if(mmm_display_submenu(s,DISPLAY_FILES_MENU,&(DisplayMenuView){.file_path=m->file_path}))return;
        session_menu_heading(s,"File library","ファイル保管庫");
        if(*m->file_path) { session_menu_wrap(s,m->file_path);session_impl_queue_text(s,"\r\n"); }
        SESSION_MENU_ITEMS(s,2,{"FJ PATH","Open folder","保管庫の移動"},{"FX","File index","ファイル一覧"},{"FR ID","Details","ファイル情報"},
            {"TEXT ID","Read text","テキスト閲覧"},{"FIND QUERY","Search","検索"},{"FW","Upload","登録"},
            {"GET ID","Download","取得"},{"ADD ID / BAT","Add / start batch","一括へ追加／開始"},
            {"PROTOCOL [NAME]","Transfer mode","転送方式"},{"MORE","Next page","続き"},{"LN / /","Extensions / main","拡張／主メニュー"});
        break;
    case CHAT_SCREEN: mmm_say(s,"Chat room 0 | ..: back to CALL\r\n","チャットルーム 0 | ..: 電報画面に戻る\r\n");break;
    case TERM_SCREEN:
        session_menu_heading(s,"Terminal / account settings","端末／会員設定");
        SESSION_MENU_ITEMS(s,2,{"LANG JA|EN","Language","表示言語"},{"SIZE COLS ROWS","Terminal size","端末サイズ"},
            {"PAGER ON|OFF","Page pauses","ページ停止"},{"ANSI ON|OFF","ANSI headings","ANSI見出し"},
            {"MENU FULL|QUIET","Menu verbosity","メニュー表示量"},{"SAVE / LOAD","Terminal preferences","端末設定保存／読込"},
            {"PROF","Profile","プロフィール"},{"PASS","Password","パスワード"},{"PROTOCOL","Transfer mode","転送方式"},
            {"CALL / /","Telegram settings / main","電報設定／主メニュー"});
        break;
    case GAMES_SCREEN: mmm_say(s,"Game number: start / /: main\r\n","番号: ゲーム開始 / /: 主メニュー\r\n");break;
    case MANAGE_SCREEN: mmm_manage_panel(s);break;
    case TALK_SCREEN: mmm_conference_menu(s);break;
    default:break;
    }
}

void erika_help(Session *s,const char *topic) {
    (void)topic;
    erika_menu(s,1);
    session_menu_wrap(s,mmm_local(s,"Liner Notes: APPEND/REPLY, DRAFT, LN, UI and the standard editor.\r\n",
                                  "Liner Notesによる補完: APPEND/REPLY、DRAFT、LN、UI、標準エディタ。\r\n"));
    session_menu_wrap(s,mmm_local(s,"Reserved: JUNK/5, broadcast telegrams, legacy ASET scripts and extra chat rooms.\r\n",
                                  "保留: JUNK/5、全員宛電報、旧ASETスクリプト、追加チャットルーム。\r\n"));
}

void erika_editor_help(Session *s) {
    if(session_display_emit(s,DISPLAY_EDITOR_HELP))return;
    session_menu_heading(s,"Liner Notes editor","Liner Notes標準エディタ");
    SESSION_MENU_ITEMS(s,2,{"l/p [range]","List lines / preview","行一覧／本文"},
        {"a/u","Add lines","行を追加"},{"i[number]","Insert","挿入"},{"d[range]","Delete","削除"},
        {"r[range] OLD NEW","Replace","置換"},{"s","Save draft","下書き保存"},
        {"w","Publish / send","投稿／送信"},{"q","Discard","破棄"});
}

static int save_flags(Session *s,unsigned mask,int set) {
    const ErikaUi *u=erika_view(s);
    OperationRequest *q=mmm_request(s,BOARD_ERIKA);
    if(!q)return 0;
    q->action=ERIKA_MODE_SAVE;q->number=set?u->flags|mask:u->flags&~mask;
    return mmm_submit(s,q,JOB_ERIKA_SETTINGS);
}

void erika_enter(Session *s,const OperationResult *result) {
    ErikaUi *u=erika_state(s);
    u->shared.screen=MAIN_SCREEN;
    u->prompt=ERIKA_IDLE;u->peer=0;u->peer_generation=0;
    erika_stop(s);
    u->restore_settings=1;
    if(result) {
        char text[96],date[32];
        snprintf(text,sizeof(text),mmm_local(s,"Previous access: %s\r\n","前回アクセス: %s\r\n"),
                 erika_date(s->core.previous_login,date));
        session_menu_wrap(s,text);
        if(result->mail_notice)mmm_say(s,"New mail is waiting.\r\n","未読メールがあります。\r\n");
        session_impl_queue_text(s,login_text(1));
        erika_restore_settings(s);
    }
}

void erika_restore_settings(Session *s) {
    ErikaUi *u=erika_state(s);
    if(!u->restore_settings || s->core.pending || !s->core.active || s->core.closing)return;
    /* The UI selector may still be saving the member's chosen adapter. */
    u->restore_settings=0;
    OperationRequest *q=mmm_request(s,BOARD_ERIKA);
    if(q) {
        q->action=ERIKA_MODE_LOAD;
        if(mmm_submit(s,q,JOB_ERIKA_SETTINGS))return;
    }
    erika_menu(s,0);mmm_prompt(s);
}

static void connections(Session *s) {
    ErikaUi *u=erika_state(s);
    chat_presence(s->core.id,s->core.user,0,&u->connections);
    if(session_display_emit_peers(s,u->connections.rows,u->connections.count,0))return;
    session_menu_heading(s,"Active connections","回線一覧");
    for(unsigned i=0;i<u->connections.count;i++) {
        const ChatPresenceRow *row=&u->connections.rows[i];
        char text[210];
        snprintf(text,sizeof(text),"#%02lu %-12s  %s  %s%s%s%s\r\n",row->connection,row->login,
                 row->in_chat?"CHAT #0":mmm_local(s,"Online","接続中"),
                 row->accepts_telegram?mmm_local(s,"RX on","受信可"):mmm_local(s,"RX off","受信不可"),
                 *row->memo?"  < ":"",row->memo,*row->memo?" >":"");
        session_menu_wrap(s,text);
    }
}

static void call_open(Session *s) {
    erika_stop(s);
    ErikaUi *u=erika_state(s);
    if(u->shared.screen!=CHAT_SCREEN)u->call_return=u->shared.screen;
    u->shared.screen=MAIN_SCREEN;
    u->prompt=ERIKA_CALL_SCREEN;
    u->peer=0;u->peer_generation=0;
    call_menu(s);connections(s);
}

static void receive_setting(Session *s,char *arg) {
    OperationRequest *q=mmm_request(s,'&');
    if(!q)return;
    ErikaCommand c=erika_k_command(arg);
    if(*c.argument || (*c.key && !key(c,"ON") && !key(c,"OFF"))) {
        mmm_bad_service_command(s);return;
    }
    q->action='p';
    q->number=key(c,"ON")?CHAT_PREF_RECEIVE_ON:key(c,"OFF")?CHAT_PREF_RECEIVE_OFF:CHAT_PREF_QUERY;
    mmm_submit(s,q,JOB_CHAT);
}

static void call_input(Session *s,ErikaCommand c,char *line) {
    ErikaUi *u=erika_state(s);
    if(u->prompt==ERIKA_TELEGRAM) {
        if(*line && !chat_text_valid(line)) { mmm_bad_service_command(s);return; }
        u->prompt=ERIKA_CALL_SCREEN;
        if(*line)mmm_chat_submit(s,'D',u->peer,u->peer_generation,line);
        u->peer=0;u->peer_generation=0;
    } else if(u->prompt==ERIKA_CHAT_PICK) {
        if(!*c.key)u->prompt=ERIKA_CALL_SCREEN;
        else if(key(c,"0") && !*c.argument) {
            u->prompt=ERIKA_IDLE;
            mmm_chat_request(s,'J',0,"");
        } else mmm_bad_service_command(s);
    } else if((key(c,".") || key(c,"/")) && !*c.argument) {
        u->prompt=ERIKA_IDLE;
        u->shared.screen=key(c,".")?u->call_return:MAIN_SCREEN;
        erika_menu(s,0);
    }
    else if(!*c.key || key(c,"WHO"))connections(s);
    else if(key(c,"H") || key(c,"?") || key(c,"HELP"))erika_help(s,NULL);
    else if(key(c,"X") && !*c.argument) { u->prompt=ERIKA_CHAT_PICK;erika_menu(s,1); }
    else if(key(c,"P")) {
        if(*c.argument) {
            if(chat_memo(s->core.id,c.argument))mmm_say(s,"Profile updated for this connection.\r\n","この接続の一行プロフィールを更新しました。\r\n");
            else mmm_bad_service_command(s);
        } else connections(s);
    } else if(key(c,"S"))receive_setting(s,c.argument);
    else if((key(c,"A") || key(c,"B")) && !*c.argument)save_flags(s,ERIKA_BELL,key(c,"B"));
    else {
        const char *digits=c.key[0]=='#'?c.key+1:c.key;
        if(*digits && !*c.argument && digits[strspn(digits,"0123456789")]==0) {
            errno=0;
            unsigned long id=strtoul(digits,NULL,10);
            if(!errno && id!=s->core.id)for(unsigned i=0;i<u->connections.count;i++) {
                const ChatPresenceRow *row=&u->connections.rows[i];
                if(row->connection==id && row->accepts_telegram) {
                    u->peer=id;u->peer_generation=row->generation;u->prompt=ERIKA_TELEGRAM;
                    return;
                }
            }
        }
        mmm_say(s,"Line unavailable or receiving disabled. Enter refreshes the list.\r\n",
                  "宛先が使用できないか受信を停止しています。Enter で回線一覧を更新できます。\r\n");
    }
}

int erika_chat_notice(Session *s,const ChatEvent *event) {
    const ErikaUi *u=erika_view(s);
    if(u->shared.input || u->shared.application.step || erika_secret(s) ||
       u->prompt==ERIKA_TELEGRAM || u->advance || s->core.pending || s->connection.zmodem ||
       s->connection.zmodem_start || s->connection.binary || s->connection.door)return 0;
    char text[CHAT_TEXT+160];
    snprintf(text,sizeof(text),"\r\n#%02lu %s> %s%s\r\n",event->connection,event->name,event->text,
             u->flags&ERIKA_BELL?"\a":"");
    session_impl_queue_text(s,text);
    mmm_prompt(s);
    return s->core.active;
}

void erika_telegram_result(Session *s,int result) {
    if(result>0)mmm_say(s,"Telegram delivered.\r\n","電報を届けました。\r\n");
    else if(result==-3)mmm_say(s,"Telegram refused by the recipient.\r\n","宛先が電報を受け付けませんでした。\r\n");
    else if(result==-2)mmm_say(s,"Telegram not delivered. The line changed or is busy.\r\n","回線の変更または操作中のため電報を届けられませんでした。\r\n");
    else if(result==-1)mmm_say(s,"Please wait before sending another telegram.\r\n","時間をおいてから次の電報を送ってください。\r\n");
    else mmm_say(s,"Telegram rejected.\r\n","電報を送信できませんでした。\r\n");
}

static void home(Session *s) {
    ErikaUi *u=erika_state(s);
    erika_stop(s);u->shared.screen=MAIN_SCREEN;u->prompt=ERIKA_IDLE;
    erika_menu(s,0);
}

static int send_mail(Session *s,char *name) {
    if(!*name){erika_state(s)->prompt=ERIKA_MAIL_TO;return 1;}
    return mmm_ui_mail_command(s,"send",name);
}

static int mail_line(Session *s,ErikaCommand c) {
    MmmUi *m=mmm_state(s);
    uint32_t id;
    if(key(c,"MAIL") || key(c,"MX") || key(c,"3")) {
        if(*c.argument)return 0;
        m->screen=MAIL_SCREEN;return mmm_ui_mail_command(s,"inbox",c.argument);
    }
    if(key(c,"MR")) { m->screen=MAIL_SCREEN;return mmm_ui_mail_command(s,"read",c.argument); }
    if(key(c,"MW")) { m->screen=MAIL_SCREEN;return send_mail(s,c.argument); }
    if(key(c,"MKILL") && erika_k_number(c.argument,&id) && id) {
        m->screen=MAIL_SCREEN;ErikaUi *u=erika_state(s);u->target=id;u->prompt=ERIKA_DELETE_MAIL;return 1;
    }
    if(m->screen!=MAIL_SCREEN)return 0;
    if(key(c,"UNREAD"))return mmm_ui_mail_command(s,"unread",c.argument);
    if(key(c,"SENT"))return mmm_ui_mail_command(s,"sent",c.argument);
    if(key(c,"REPLY"))return mmm_ui_mail_command(s,"reply",c.argument);
    if(key(c,"MORE"))return mmm_ui_mail_command(s,"more",c.argument);
    return 0;
}

static int file_line(Session *s,ErikaCommand c) {
    MmmUi *m=mmm_state(s);
    uint32_t id;
    if(key(c,"FM") || (key(c,"2") && m->screen==MAIN_SCREEN)) {
        if(*c.argument)return 0;
        m->screen=FILER_SCREEN;m->service_next=0;
        mmm_file_enter(s,m->file_path);
        return 1;
    }
    static const struct { const char *key,*action; } commands[]={
        {"FJ","cd"},{"FX","list"},{"FR","info"},{"FW","put"},{"BAT","batch"},
        {"FIND","find"},{"MORE","more"},{"ADD","add"},{"GET","get"},{"TEXT","text"},{"UNLOCK","unlock"}
    };
    for(unsigned i=0;i<sizeof(commands)/sizeof(commands[0]);i++) {
        if(!key(c,commands[i].key) || (i>=5 && m->screen!=FILER_SCREEN))continue;
        m->screen=FILER_SCREEN;
        return mmm_ui_filer_command(s,commands[i].action,c.argument);
    }
    if(key(c,"FKILL") && erika_k_number(c.argument,&id) && id) {
        m->screen=FILER_SCREEN;ErikaUi *u=erika_state(s);u->target=id;u->prompt=ERIKA_DELETE_FILE;
        return 1;
    }
    return 0;
}

static int settings(Session *s,ErikaCommand c) {
    ErikaCommand value=erika_k_command(c.argument);
    MmmUi *m=mmm_state(s);
    if(key(c,"LANG") && !*value.argument) {
        if(key(value,"JA"))m->language=LANGUAGE_JA;
        else if(key(value,"EN"))m->language=LANGUAGE_EN;
        else return 0;
        erika_menu(s,1);
    } else if((key(c,"PAGER") || key(c,"ANSI")) && !*value.argument && (key(value,"ON") || key(value,"OFF"))) {
        if(key(c,"ANSI"))return save_flags(s,ERIKA_ANSI,key(value,"ON"));
        m->pager=key(value,"ON");
    } else if(key(c,"MENU") && !*value.argument && (key(value,"FULL") || key(value,"QUIET")))
        return save_flags(s,ERIKA_QUIET,key(value,"QUIET"));
    else if(key(c,"SIZE"))return mmm_ui_term_command(s,"size",c.argument);
    else if(key(c,"SAVE") && !*c.argument)return mmm_ui_term_command(s,"save",c.argument);
    else if(key(c,"LOAD") && !*c.argument)return mmm_ui_term_command(s,"load",c.argument);
    else return 0;
    return 1;
}

static int confirm(Session *s,ErikaCommand c,char *line) {
    ErikaUi *u=erika_state(s);
    ErikaPrompt prompt=u->prompt;
    if(prompt==ERIKA_MAIL_TO) {
        u->prompt=ERIKA_IDLE;
        if(*c.key && !key(c,"/CANCEL") && !send_mail(s,line))mmm_bad_service_command(s);
    } else if(prompt==ERIKA_DELETE_ARTICLE || prompt==ERIKA_DELETE_MAIL || prompt==ERIKA_DELETE_FILE) {
        u->prompt=ERIKA_IDLE;
        if(key(c,"Y") && !*c.argument) {
            if(prompt==ERIKA_DELETE_MAIL)mmm_simple_operation(s,'m','D',u->target,JOB_MAIL);
            else if(prompt==ERIKA_DELETE_FILE)mmm_simple_operation(s,'Y',VAULT_CMD_DELETE,u->target,JOB_FILES);
            else {
                OperationRequest *q=mmm_request(s,'Z');
                if(q) { q->action=1;q->number=u->target;q->cursor=1;mmm_submit(s,q,JOB_NOTE_CHANGE); }
            }
        }
        u->target=0;
    } else return 0;
    return 1;
}

void erika_password(Session *s,char *line) {
    ErikaUi *u=erika_state(s);
    int mode=u->prompt==ERIKA_PASS_OLD?'o':u->prompt==ERIKA_PASS_NEW?'p':'c';
    size_t size=strlen(line);
    PasswordAction action=password_flow_action(mode,1,!strcmp(line,"/CANCEL"),size,
                                                !strcmp(line,u->old_password),!strcmp(line,u->new_password));
    if(action==PASSWORD_STORE_OLD) {
        memcpy(u->old_password,line,size+1);u->prompt=ERIKA_PASS_NEW;
    } else if(action==PASSWORD_STORE_NEW) {
        memcpy(u->new_password,line,size+1);u->prompt=ERIKA_PASS_REPEAT;
    } else {
        if(action==PASSWORD_CHANGE) {
            OperationRequest *q=mmm_request(s,'k');
            if(q) {
                strcpy(q->password,u->old_password);strcpy(q->new_password,u->new_password);
                mmm_submit(s,q,JOB_ERIKA_ACTIVITY);
            }
        } else if(action!=PASSWORD_CANCEL)mmm_say(s,"Password not changed.\r\n","パスワードを変更できませんでした。\r\n");
        OPENSSL_cleanse(u->old_password,sizeof(u->old_password));
        OPENSSL_cleanse(u->new_password,sizeof(u->new_password));
        u->prompt=ERIKA_IDLE;
    }
    OPENSSL_cleanse(line,size);
}

int erika_sysop_editor_send(Session *s) {
    ErikaUi *u=erika_state(s);MmmUi *m=&u->shared;
    if(!u->sysop_mail)return 0;
    if(!*m->body)mmm_say(s,"Enter a body before saving.\r\n","本文を入力してください。\r\n");
    else {
        OperationRequest *q=mmm_request(s,'?');
        if(q) {
            q->action='M';strcpy(q->title,m->title);strcpy(q->body,m->body);
            mmm_submit(s,q,JOB_ERIKA_SYSOP_MAIL);
        }
    }
    return 1;
}

void erika_line(Session *s,char *line) {
    ErikaUi *u=erika_state(s);MmmUi *m=&u->shared;
    ErikaCommand c=erika_k_command(line);
    int noarg=!*c.argument;
    u->sysop_mail=0;
    if(!s->core.user) {
        if(u->prompt==ERIKA_REGISTER_ID) {
            u->prompt=ERIKA_IDLE;
            if(*c.key && !key(c,"/CANCEL"))mmm_ui_auth_start(s,line,AUTH_REGISTER);
        }
        else if(key(c,"0") && members_registration_mode()!=2) {
            if(noarg)u->prompt=ERIKA_REGISTER_ID;
            else mmm_ui_auth_start(s,c.argument,AUTH_REGISTER);
        }
        else if((key(c,"9") || key(c,"BYE")) && noarg)mmm_off(s,1);
        else if(key(c,"H") || key(c,"?") || key(c,"HELP"))erika_menu(s,1);
        else if(key(c,"LOGIN") || key(c,"REGISTER") || !*c.key)mmm_ui_shared_command(s,line);
        else if(noarg)mmm_ui_auth_start(s,line,AUTH_LOGIN);
        else mmm_bad_service_command(s);
        return;
    }
    if(erika_bookmark_line(s,c) || confirm(s,c,line))return;
    if(u->prompt==ERIKA_CALL_SCREEN || u->prompt==ERIKA_TELEGRAM || u->prompt==ERIKA_CHAT_PICK) {
        call_input(s,c,line);return;
    }
    if(m->screen==CHAT_SCREEN) {
        if(key(c,"..") || key(c,".") || key(c,"/") || key(c,"/LEAVE")) {
            m->chatting=0;chat_leave(s->core.id);call_open(s);
        } else mmm_ui_shared_command(s,line);
        return;
    }
    if(m->screen==TALK_SCREEN || m->screen==MANAGE_SCREEN || m->screen==GAMES_SCREEN) {
        if((key(c,"/") || key(c,".")) && noarg)home(s);
        else mmm_ui_shared_command(s,line);
        return;
    }
    if((key(c,"/") || key(c,"GUIDE")) && noarg) {
        home(s);
        if(key(c,"GUIDE") && (u->flags&ERIKA_QUIET))save_flags(s,ERIKA_QUIET,0);
    } else if((key(c,"H") || key(c,"HELP") || key(c,"?")) && noarg)erika_help(s,NULL);
    else if(key(c,"M") && noarg && m->screen==NOTES_SCREEN)mmm_ui_boards(s,0);
    else if(key(c,"BYE") && noarg)mmm_off(s,1);
    else if(key(c,"UI"))mmm_ui_choose_profile(s,c.argument);
    else if(key(c,"DRAFT"))mmm_ui_note_draft_command(s,c.argument);
    else if(key(c,"LOGOUT") || key(c,"TALK"))mmm_ui_shared_command(s,line);
    else if(m->screen==MAIN_SCREEN && noarg && key(c,"9"))mmm_off(s,1);
    else if(m->screen==MAIN_SCREEN && noarg && key(c,"1")) {
        m->parent=0;m->depth=0;u->map=0;mmm_ui_boards(s,0);
    } else if(board_feature_enabled("chat") && (key(c,"CALL") || key(c,"C") || key(c,"WHO") ||
              (m->screen==MAIN_SCREEN && key(c,"4"))) && noarg)call_open(s);
    else if(board_feature_enabled("chat") && key(c,"CHAT") && noarg) {
        u->call_return=m->screen;
        u->prompt=ERIKA_CHAT_PICK;erika_menu(s,1);
    } else if(board_feature_enabled("mail") && m->screen==MAIN_SCREEN && key(c,"7") && noarg) {
        mmm_clear_composition(m);u->sysop_mail=1;m->screen=MAIL_SCREEN;m->input=INPUT_TITLE;
    } else if((key(c,"MODE") || (m->screen==MAIN_SCREEN && key(c,"6"))) && noarg)mmm_ui_open_setup(s);
    else if(key(c,"PASS") && noarg)u->prompt=ERIKA_PASS_OLD;
    else if(key(c,"PROF"))mmm_profile(s,c.argument);
    else if(key(c,"MEMB") && noarg) { m->profile_scope=0;m->profile_filter[0]=0;mmm_ui_profile_search(s,0); }
    else if(key(c,"V") && (noarg || (key(erika_k_command(c.argument),"+") && u->activity_next))) {
        OperationRequest *q=mmm_request(s,'!');
        if(q) { q->action='u';q->cursor=noarg?0:u->activity_next;mmm_submit(s,q,JOB_ERIKA_ACTIVITY); }
    } else if(key(c,"PROTOCOL") && (m->screen==FILER_SCREEN || m->screen==TERM_SCREEN) &&
              mmm_ui_transfer_protocol(s,c.argument)) {}
    else if(m->screen==TERM_SCREEN && settings(s,c)) {}
    else if(board_feature_enabled("mail") && !(m->screen!=MAIN_SCREEN && key(c,"3")) && mail_line(s,c)) {}
    else if(board_feature_enabled("vault") && file_line(s,c)) {}
    else if((m->screen==MAIN_SCREEN || m->screen==NOTES_SCREEN || m->screen==BOARD_SCREEN ||
             m->screen==INDEX_SCREEN || m->screen==OPEN_SCREEN) && erika_board_line(s,c)) {}
    else mmm_bad_service_command(s);
}

void erika_result(Session *s,MmmJob job,const OperationResult *r,SessionResultView view) {
    ErikaUi *u=erika_state(s);
    if(erika_board_result(s,job,r,view))return;
    if(view.status!=SESSION_RESULT_OK) {
        if(job==JOB_ERIKA_SETTINGS)erika_menu(s,0);
        return;
    }
    if(job==JOB_ERIKA_SETTINGS && (r->service_action==ERIKA_MODE_LOAD || r->service_action==ERIKA_MODE_SAVE)) {
        unsigned old=u->flags;
        u->flags=r->service_number&ERIKA_MODE_MASK;
        if(r->service_action==ERIKA_MODE_LOAD)erika_menu(s,0);
        else if((old^u->flags)&ERIKA_BELL)
            mmm_say(s,u->flags&ERIKA_BELL?"Bell on.\r\n":"Bell off.\r\n",u->flags&ERIKA_BELL?"ベル ON\r\n":"ベル OFF\r\n");
        else {
            mmm_say(s,"Display settings saved.\r\n","表示設定を保存しました。\r\n");
            if((old&ERIKA_QUIET) && !(u->flags&ERIKA_QUIET) && u->shared.screen==MAIN_SCREEN)
                erika_menu(s,1);
        }
    } else if(job==JOB_ERIKA_SYSOP_MAIL) {
        u->sysop_mail=0;mmm_clear_composition(&u->shared);u->shared.input=INPUT_NONE;
        mmm_say(s,"Mail sent to SYSOP.\r\n","SYSOPへメールを送信しました。\r\n");
    } else if(job==JOB_ERIKA_ACTIVITY) {
        if(r->password_changed)mmm_say(s,"Password changed.\r\n","パスワードを変更しました。\r\n");
        if(view.page && view.page->kind==OPERATION_PAGE_USERTABLE) {
            const UserlogSessionPage *page=&view.page->data.usertable;
            session_menu_heading(s,"Access log","アクセス記録");
            u->activity_next=page->next;
            for(unsigned i=0;i<page->count;i++) {
                const UserlogSessionRow *row=&page->rows[i];
                char login[32],logout[32],text[148];
                snprintf(text,sizeof(text),"#%u  %s / %s  %s\r\n",row->connection,
                         erika_date(row->login_at,login),erika_date(row->logout_at,logout),row->transport);
                session_menu_wrap(s,text);
            }
            if(page->next)mmm_say(s,"V +: next page\r\n","V +: 続き\r\n");
        }
    }
}
