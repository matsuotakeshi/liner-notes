#define _POSIX_C_SOURCE 200809L
#include "session_big_model.h"
#include "chat.h"
#include "big_model_input.h"
#include "mmm_input.h"
#include "session_policy_core.h"
#include "terminal_pager.h"
#include <ctype.h>
#include <openssl/crypto.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static BigModelUi *big(Session *s) { return s->ui_binding.state; }
static const BigModelUi *big_view(const Session *s) { return s->ui_binding.state; }

int big_model_ready(const Session *s) { return big_view(s)->input==BIG_MODEL_READY; }
int big_model_secret(const Session *s) {
    BigModelInput input=big_view(s)->input;
    return input>=BIG_MODEL_OLD_PASSWORD && input<=BIG_MODEL_CONFIRM_PASSWORD;
}

int big_model_prompt(Session *s) {
    const BigModelUi *ui=big_view(s);
    if(ui->shared.input!=INPUT_NONE)return 0;
    if(!s->core.user)mmm_say(s,"ID > ","会員ID > ");
    else if(ui->input==BIG_MODEL_DESTINATION)mmm_say(s,"Task number (0 cancels) > ","送り先タスク番号 (0 中止) > ");
    else if(ui->input==BIG_MODEL_TELEGRAM)mmm_say(s,"Telegram (21 characters) > ","電文 (21文字) > ");
    else if(ui->input==BIG_MODEL_OLD_PASSWORD)mmm_say(s,"Current password > ","現在のパスワード > ");
    else if(ui->input==BIG_MODEL_NEW_PASSWORD)mmm_say(s,"New password > ","新しいパスワード > ");
    else if(ui->input==BIG_MODEL_CONFIRM_PASSWORD)mmm_say(s,"Confirm password > ","新しいパスワードの確認 > ");
    else if(ui->input==BIG_MODEL_TERM_DATE)mmm_say(s,"Date (YYYY-MM-DD or RESET) > ","日時 (YYYY-MM-DD または RESET) > ");
    else if(ui->page_body)mmm_say(s,"Space next page / Q stop > ","空白 次ページ / Q 中止 > ");
    else {
        static const char *const prompts[]={
            [MAIN_SCREEN]="BIG> ",[NOTES_SCREEN]="SIG> ",[BOARD_SCREEN]="BOARD> ",
            [INDEX_SCREEN]="LIST> ",[OPEN_SCREEN]="ARTICLE> ",[MAIL_SCREEN]="MAIL> ",
            [FILER_SCREEN]="FILES> ",[CHAT_SCREEN]="CHAT> ",[TERM_SCREEN]="SETUP> ",
            [GAMES_SCREEN]="GAMES> ",[NEW_SCREEN]="NEWS> ",[MANAGE_SCREEN]="SYSOP> ",
            [BIG_MODEL_EXT_SCREEN]="LINER> "
        };
        if(ui->shared.screen==TALK_SCREEN)return 0;
        session_impl_queue_text(s,prompts[ui->shared.screen]);
    }
    return 1;
}

static unsigned big_model_width(const Session *s) {
    return terminal_dimensions(s->connection.columns,s->connection.rows).columns-1;
}

static void big_model_rule(Session *s,unsigned width) {
    char rule[77];
    memset(rule,'=',width);
    memcpy(rule+width,"\r\n",3);
    session_impl_queue_text(s,rule);
}

static void big_model_frame(Session *s,const SessionMenuItem *items,unsigned count) {
    const int japanese=mmm_state(s)->language==LANGUAGE_JA;
    const unsigned available=big_model_width(s);
    const unsigned frame=available<74?available:74;
    unsigned widest=0;
    for(unsigned i=0;i<count;i++) {
        const unsigned cells=3+strlen(items[i].key)+terminal_text_width(japanese?items[i].ja:items[i].en);
        if(cells>widest)widest=cells;
    }

    unsigned columns=3;
    while(columns>1 && (frame-4-2*(columns-1))/columns<widest)columns--;
    const unsigned rows=(count+columns-1)/columns;
    const unsigned stride=(frame-4-2*(columns-1))/columns+2;
    big_model_rule(s,frame);
    for(unsigned row=0;row<rows;row++) {
        char line[4*74+3],*out=line;
        unsigned used=2;
        memcpy(out,"| ",2);out+=2;
        for(unsigned column=0;column<columns;column++) {
            const unsigned index=column*rows+row;
            const unsigned space=column+1<columns?stride:frame-1-used;
            unsigned cell=0;
            if(index<count) {
                const SessionMenuItem *item=&items[index];
                const char *label=japanese?item->ja:item->en;
                const unsigned key=3+strlen(item->key);
                const unsigned limit=space-(column+1<columns?2:1)-key;
                size_t bytes=terminal_wrap_prefix(label,strlen(label),limit);
                out+=sprintf(out,"[%s] %.*s",item->key,(int)bytes,label);
                cell=key+terminal_text_width(out-bytes);
            }
            unsigned pad=space-cell;
            memset(out,' ',pad);out+=pad;
            used+=cell+pad;
        }
        memcpy(out,"|\r\n",4);
        session_impl_queue_text(s,line);
    }
    big_model_rule(s,frame);
}

/* The Perl example reads down each column. At 80 columns the three
 * four-item groups fit the sample's 74-cell frame. */
static void big_model_main_frame(Session *s) {
    static const SessionMenuItem items[]={
        {"B","SIGs and boards","掲示板・SIG"},{"C","Chat","チャット"},
        {"E","Exit","終了"},{"H","Help","ヘルプ"},
        {"M","Mailbox","メールボックス"},{"N","New articles","新着記事探索"},
        {"O","New headlines","新着見出し"},{"P","Program library","ファイル保管庫"},
        {"T","Telegram","電報"},{"U","Terminal settings","端末環境設定"},
        {"W","Connections","接続者一覧"},{"X","Explore all SIGs","全SIG探索"}
    };
    big_model_frame(s,items,sizeof(items)/sizeof(items[0]));
}

void big_model_menu(Session *s,int requested) {
    const BigModelUi *ui=big_view(s);
    if(!s->core.user) {
        session_menu_wrap(s,ui->shared.language==LANGUAGE_JA?
                          "BIG-Model | 会員IDを入力してください。入会は REGISTER ID。":
                          "BIG-Model | Enter your ID. REGISTER ID to apply.");
        return;
    }
    if(ui->quiet && !requested)return;
    if(mmm_custom_submenu(s,ui->shared.screen))return;
    switch(ui->shared.screen) {
    case MAIN_SCREEN:
        if(mmm_custom_main(s))return;
        mmm_say(s,"BIG-Model | Main\r\n","BIG-Model | 主メニュー\r\n");
        big_model_main_frame(s);
        mmm_say(s,"\r\nLiner Notes extensions\r\n","\r\nLiner Notes拡張\r\n");
        SESSION_MENU_ITEMS(s,2,{"+","Extensions","拡張メニュー"},{"TOPIC","Short notices","短文伝言板"},
            {"N resume","Resume suspended exploration","中断した探索を再開"});
        mmm_extensions_hint(s);
        session_ui_menu_hint(s);
        break;
    case NOTES_SCREEN:
        SESSION_MENU_ITEMS(s,2,{"NUM","Select","番号で選択"},{"L","More SIGs","続き"},
            {"0","Up or back","上位・戻る"},{"/","Main menu","主メニュー"});
        break;
    case BOARD_SCREEN: case INDEX_SCREEN: case OPEN_SCREEN:
        if(ui->shared.screen==OPEN_SCREEN) {
            SESSION_MENU_ITEMS(s,3,{"A","Reply","返信"},{"N / Enter","Next","次の記事"},{"P","Previous","前の記事"});
            if(ui->shared.note_parent)SESSION_MENU_ITEMS(s,2,{"G","Read parent","返信元"});
        } else {
            SESSION_MENU_ITEMS(s,2,{"N","Unread here","この板の未読"},{"X","Unread in SIG","配下の未読"});
        }
        SESSION_MENU_ITEMS(s,3,{"R [NUM]","List or read","一覧・本文"},{"L","List / more","一覧・続き"},
            {"W","Write","新規投稿"},{"S TERM","Find","検索"},
            {"!","Telegram","電報"},{"0","Back","戻る"},{"/","Main menu","主メニュー"});
        if(ui->shared.board_has_children)SESSION_MENU_ITEMS(s,3,{"B","Child boards","配下のボード"});
        break;
    case NEW_SCREEN:
        SESSION_MENU_ITEMS(s,3,{"NUM / R NUM","Read","本文"},{"Enter","Read next","次の記事"},
            {"L","More","続き"},{"Q","Suspend","中断"},{"!","Telegram","電報"},{"0","Back","戻る"});
        break;
    case MAIL_SCREEN:
        session_menu_heading(s,"BIG-Model | Mailbox","BIG-Model | メールボックス");
        SESSION_MENU_ITEMS(s,2,{"R [NUM]","Inbox / read","受信一覧・本文"},{"W USER","Send","送信"},
            {"N","Unread","未読"},{"A NUM","Reply","返信"},{"L","More","続き"},{"0","Back","戻る"},
            {"K NUM confirm","Delete","削除"});
        mmm_say(s,"\r\nLiner Notes extensions\r\n","\r\nLiner Notes拡張\r\n");
        SESSION_MENU_ITEMS(s,2,{"FIND","Find mail","メール検索"},{"FILES","Attachments","添付一覧"},
            {"UPLOAD","Attach a file","ファイル添付"},{"GET / GETALL","Get attachments","添付取得"},
            {"RESUME","Resume mail draft","メール下書き再開"},
            {"RESUMEBATCH","Resume batch upload","一括添付再開"});
        mmm_extensions_hint(s);
        break;
    case FILER_SCREEN:
        session_menu_heading(s,"BIG-Model | Program library","BIG-Model | ファイル保管庫");
        SESSION_MENU_ITEMS(s,2,{"L","List","一覧"},{"S PATTERN","Find","検索"},{"I NUM","Details","詳細"},
            {"D NUM","Download","取得"},{"U [DESC]","Upload","登録"},{"R","Resume","再開"},{"0","Back","戻る"});
        mmm_say(s,"\r\nLiner Notes extensions\r\n","\r\nLiner Notes拡張\r\n");
        SESSION_MENU_ITEMS(s,2,{"CD / DIRS","Directories","保存先"},{"PROTOCOL","Protocol","転送方式"},
            {"ADD / BATCH","Batch download","一括取得"},{"PUTBATCH","Batch upload","一括登録"},{"UNLOCK","Unlock","ロック解除"});
        mmm_extensions_hint(s);
        break;
    case CHAT_SCREEN:
        mmm_say(s,"Enter text to chat.\r\n","本文を入力して発言。\r\n");
        SESSION_MENU_ITEMS(s,2,{"!","Telegram","電報"},{"/who","Online","接続一覧"},{"/leave","Back","戻る"});
        break;
    case TERM_SCREEN: {
        static const SessionMenuItem settings[]={
            {"1","Menu mode","メニュー表示量"},{"2","Password","パスワード"},
            {"3","Profile","プロフィール"},{"4","Members","会員一覧"},
            {"5","Temporary date","探索日時仮設定"},{"6","Set scan list","探索対象登録"},
            {"7","Show scan list","探索リスト"},{"8","Show defaults","既定の探索対象"},
            {"9","Receive telegrams","電報受信"},{"10","Transfer protocol","転送方式"}
        };
        mmm_say(s,"BIG-Model | Terminal settings\r\n","BIG-Model | 端末環境設定\r\n");
        big_model_frame(s,settings,sizeof(settings)/sizeof(settings[0]));
        SESSION_MENU_ITEMS(s,2,{"6 #NUM ... / RESET","Set/reset list","探索対象登録・解除"},
            {"9 ON / OFF","Telegram setting","電報設定"},{"10 PROTOCOL","Protocol setting","転送方式設定"});
        SESSION_MENU_ITEMS(s,2,{"LANG","Language","言語"},{"SIZE","Terminal size","端末サイズ"},
            {"SET","Preferences","個人設定"},{"SAVE / LOAD","Save / load","保存・読込"},{"0","Back","戻る"});
        break;
    }
    case GAMES_SCREEN:
        SESSION_MENU_ITEMS(s,3,{"NUM","Play","番号で起動"},{"Enter","List","一覧"},{"0","Back","戻る"});
        break;
    case MANAGE_SCREEN: mmm_manage_menu(s);break;
    case TALK_SCREEN: mmm_conference_menu(s);break;
    case BIG_MODEL_EXT_SCREEN:
        session_menu_heading(s,"BIG-Model | Liner Notes extensions","BIG-Model | Liner Notes拡張");
        SESSION_MENU_ITEMS(s,2,{"TALK","Conference","一行会議"},{"GAMES","Door games","ゲーム"},
            {"DRAFT","Drafts","下書き"},{"0","Back","戻る"});
        if(s->core.admin || s->core.sigop)SESSION_MENU_ITEMS(s,2,{"MANAGE","Management","管理"});
        mmm_extensions_hint(s);
        break;
    default: break;
    }
}

void big_model_help(Session *s,const char *topic) {
    (void)topic;
    big_model_menu(s,1);
    if(big_view(s)->shared.screen==MAIN_SCREEN)
        session_menu_wrap(s,mmm_state(s)->language==LANGUAGE_JA?
                          "H / ? ヘルプ。旧A/D/L/Q/Zの機能は利用できません。":
                          "H / ? shows this menu. Legacy A/D/L/Q/Z are unavailable.");
}


static void main_menu(Session *s) {
    BigModelUi *ui=big(s);
    ui->input=BIG_MODEL_READY;
    ui->shared.screen=MAIN_SCREEN;
    ui->shared.parent=ui->shared.depth=ui->shared.row_count=ui->shared.next=0;
    big_model_menu(s,0);
}

static void list_page(Session *s,uint32_t cursor);

static unsigned sender_width(const Session *s) {
    return big_model_width(s)<51?7:14;
}

static void article_columns(Session *s,unsigned digits) {
    char labels[80];
    snprintf(labels,sizeof(labels),"%-*s  %-8s %-8s  %-*s%s",
             (int)digits,"NUM","R.DATE","R.TIME",(int)sender_width(s),"SENDER",
             big_model_width(s)<51?"\r\n  CONTENTS":"  CONTENTS");
    session_menu_wrap(s,labels);
}

static void article_row(Session *s,unsigned digits,uint32_t id,uint64_t timestamp,
                        const char *author,const char *title,int full_title) {
    char date[9],clock[9];
    big_model_article_time(timestamp,date,clock);
    char sender[81];
    unsigned limit=sender_width(s);
    size_t bytes=terminal_wrap_prefix(author,strlen(author),limit);
    snprintf(sender,sizeof(sender),"%.*s",(int)bytes,author);
    unsigned gap=limit-terminal_text_width(sender);
    char row[320];
    int length=snprintf(row,sizeof(row),"%0*u%*s  %s %s  %s",
                        (int)big_model_number_width(id),id,(int)(digits-big_model_number_width(id)),"",date,clock,sender);
    if(length<0 || (size_t)length>=sizeof(row))return;
    char *contents=row+length;
    size_t remaining=sizeof(row)-(size_t)length;
    if(big_model_width(s)<51)snprintf(contents,remaining,"\r\n  %s",title);
    else {
        unsigned cells=big_model_width(s)-terminal_text_width(row)-gap-2;
        bytes=strlen(title);
        int shortened=!full_title && terminal_text_width(title)>cells;
        if(shortened)bytes=terminal_wrap_prefix(title,bytes,cells-1);
        snprintf(contents,remaining,"%*s  %.*s%s",(int)gap,"",(int)bytes,title,shortened?"~":"");
    }
    session_menu_wrap(s,row);
    if(full_title && strlen(sender)<strlen(author)) {
        snprintf(row,sizeof(row),"SENDER: %.*s",(int)(sizeof(row)-sizeof("SENDER: ")),author);
        session_menu_wrap(s,row);
    }
}

typedef struct {
    char number[16], date[9], clock[9], sender[48], title[81];
} BigArticleFields;

static DisplayListView article_layout(const Session *s,unsigned digits) {
    static const char padding[]="        ";
    unsigned limit=sender_width(s);
    return (DisplayListView){.compact=big_model_width(s)<51,
        .column_padding=padding+sizeof(padding)-1-(digits-3),
        .sender_padding=padding+sizeof(padding)-1-(limit-6)};
}

static DisplayListRow article_fields(const Session *s,unsigned digits,const ArticleSummary *article,
                                     uint64_t timestamp,const char *author,const char *title,
                                     int full_title,BigArticleFields *fields) {
    unsigned width=big_model_width(s),limit=sender_width(s);
    unsigned number=big_model_number_width(article->id);
    snprintf(fields->number,sizeof(fields->number),"%0*u%*s",(int)number,article->id,(int)(digits-number),"");
    big_model_article_time(timestamp,fields->date,fields->clock);
    size_t bytes=terminal_wrap_prefix(author,strlen(author),limit);
    memcpy(fields->sender,author,bytes);fields->sender[bytes]=0;
    const char *full_author=full_title && author[bytes]?author:NULL;
    int truncated=0;
    if(width>=51) {
        unsigned pad=limit-terminal_text_width(fields->sender);
        memset(fields->sender+bytes,' ',pad);
        fields->sender[bytes+pad]=0;
        unsigned remaining=width-digits-23-limit;
        if(!full_title && terminal_text_width(title)>remaining) {
            bytes=terminal_wrap_prefix(title,strlen(title),remaining-1);
            memcpy(fields->title,title,bytes);fields->title[bytes]=0;
            title=fields->title;truncated=1;
        }
    }
    return (DisplayListRow){.article=article,.number_text=fields->number,.title=title,
        .date=fields->date,.clock=fields->clock,.author=fields->sender,.full_author=full_author,.truncated=truncated};
}

void big_model_header(Session *s,uint32_t id,uint64_t timestamp,const char *author,const char *title) {
    const unsigned digits=big_model_number_width(id);
    DisplayListView view=article_layout(s,digits);view.details=1;
    ArticleSummary article={.id=id};
    BigArticleFields fields;
    DisplayListRow row=article_fields(s,digits,&article,timestamp,author,title,1,&fields);
    if(session_display_emit_list(s,DISPLAY_ARTICLE_ROWS,view,&row,1))return;
    article_columns(s,digits);
    article_row(s,digits,id,timestamp,author,title,1);
}

void big_model_boards(Session *s,const ArticleBoardsPage *page) {
    MmmUi *m=mmm_state(s);
    char row[160];
    if(m->parent) {
        snprintf(row,sizeof(row),"BIG-Model | SIG #%u",m->parent);
        session_menu_wrap(s,row);
    } else mmm_say(s,"BIG-Model | Root SIG\r\n","BIG-Model | ルートSIG\r\n");
    for(unsigned i=0;i<page->count;i++) {
        const ArticleBoardRow *board=&page->rows[i];
        if(board->unread_known)
            snprintf(row,sizeof(row),"[%u] #%u %s%s  (%s %u)",i+1,board->id,board->title,
                     board->has_children?" [+]":"",
                     m->language==LANGUAGE_JA?"未読":"unread",board->unread);
        else snprintf(row,sizeof(row),"[%u] #%u %s%s",i+1,board->id,board->title,board->has_children?" [+]":"");
        session_menu_wrap(s,row);
    }
}

static void read_article(Session *s,uint32_t id) {
    BigModelUi *ui=big(s);
    if(ui->shared.screen!=OPEN_SCREEN)ui->article_return=ui->shared.screen;
    OperationRequest *q=mmm_request(s,'Z');
    if(!q)return;
    q->action=5;q->number=id;q->scope=ui->article_return==NEW_SCREEN?0:1;
    mmm_submit(s,q,JOB_READ);
}

void big_model_articles(Session *s,const ArticlePage *page,int read_first) {
    BigModelUi *ui=big(s);
    MmmUi *m=&ui->shared;
    if(read_first) {
        if(page->count)read_article(s,page->rows[0].id);
        else mmm_say(s,"No further visible articles.\r\n","これ以上表示できる記事はありません。\r\n");
        return;
    }
    if(ui->list==BIG_MODEL_NEWS && !page->count) {
        if(page->next) { list_page(s,page->next);return; }
        if(m->scan_custom && m->scan_at+1<m->scan_count) { m->scan_at++;list_page(s,0);return; }
    }
    m->screen=ui->list==BIG_MODEL_NEWS?NEW_SCREEN:INDEX_SCREEN;
    m->row_count=page->count;m->next=page->next;m->stream_at=0;
    unsigned digits=5;
    for(unsigned i=0;i<page->count;i++) {
        unsigned needed=big_model_number_width(page->rows[i].id);
        if(needed>digits)digits=needed;
        m->rows[i]=page->rows[i].id;
    }
    DisplayListView view=article_layout(s,digits);
    view.scan=ui->list==BIG_MODEL_NEWS;
    view.unread_only=ui->unread;
    view.scan_all=ui->scope==ARTICLE_ALL;
    view.scan_subtree=ui->scope==ARTICLE_SUBTREE;
    view.scan_position=m->scan_at+1;
    view.scan_total=m->scan_custom?m->scan_count:0;
    view.next=page->next || (view.scan && m->scan_custom && m->scan_at+1<m->scan_count);
    view.show_footer=1;
    DisplayListRow rows[DISPLAY_LIST_MAX];
    BigArticleFields fields[DISPLAY_LIST_MAX];
    for(unsigned i=0;i<page->count;i++) {
        const ArticleSummary *row=&page->rows[i];
        rows[i]=article_fields(s,digits,row,row->created,row->author,row->title,0,&fields[i]);
    }
    if(session_display_emit_list(s,DISPLAY_ARTICLE_ROWS,view,rows,page->count))return;
    if(ui->list==BIG_MODEL_NEWS) {
        if(ui->unread)mmm_say(s,"BIG-Model | Unread exploration\r\n","BIG-Model | 未読探索\r\n");
        else mmm_say(s,"BIG-Model | New headlines\r\n","BIG-Model | 新着見出し\r\n");
        if(m->scan_custom && m->scan_count) {
            char progress[90];
            snprintf(progress,sizeof(progress),m->language==LANGUAGE_JA?
                     "個人探索リスト %u / %u":"Exploration list %u / %u",
                     m->scan_at+1,m->scan_count);
            session_menu_wrap(s,progress);
        } else if(!m->scan_custom && ui->scope==ARTICLE_ALL)
            mmm_say(s,"All accessible SIGs\r\n","閲覧可能な全SIG\r\n");
        else if(!m->scan_custom && ui->scope==ARTICLE_SUBTREE)
            mmm_say(s,"Current SIG and its boards\r\n","現在のSIGと配下のボード\r\n");
        else if(!m->scan_custom)
            mmm_say(s,"Current board\r\n","現在のボード\r\n");
    }
    article_columns(s,digits);
    for(unsigned i=0;i<page->count;i++) {
        const ArticleSummary *row=&page->rows[i];
        article_row(s,digits,row->id,row->created,row->author,row->title,0);
    }
    if(ui->list==BIG_MODEL_NEWS)
        mmm_say(s,"Q: suspend / N resume at BIG>\r\n","Q 中断 / BIG> で N resume\r\n");
    if(!page->count)mmm_say(s,"No visible articles on this page.\r\n","このページに表示できる記事はありません。\r\n");
    if(page->next || (ui->list==BIG_MODEL_NEWS && m->scan_custom && m->scan_at+1<m->scan_count))mmm_say(s,"L shows the next page.\r\n","L で次ページを表示します。\r\n");
}

static void list_page(Session *s,uint32_t cursor) {
    BigModelUi *ui=big(s);
    if(ui->list==BIG_MODEL_BOARD) {
        mmm_ui_browse(s,BROWSE_FLAT_LIST,0,cursor,0,0);
        return;
    }
    OperationRequest *q=mmm_request(s,ui->list==BIG_MODEL_FIND?'Z':BOARD_NOTE_VIEW);
    if(!q)return;
    q->cursor=cursor;
    if(ui->list==BIG_MODEL_FIND) {
        q->action=3;q->scope=ARTICLE_HERE;
        strcpy(q->username,"*");strcpy(q->title,ui->query);
    } else {
        const MmmUi *m=&ui->shared;
        q->action='n';q->scope=ui->scope;q->board=ui->news_board;
        q->since=ui->since;q->until=ui->until;q->notes_unread=ui->unread;
        if(m->scan_custom && m->scan_at<m->scan_count) {
            q->board=m->scan_boards[m->scan_at];q->scope=ARTICLE_HERE;q->number=1;
        }
    }
    if(mmm_submit(s,q,JOB_BIG_MODEL_PAGE) && ui->list==BIG_MODEL_NEWS)ui->news_cursor=cursor;
}

void big_model_scanlist(Session *s,const MmmScanList *list) {
    if(!list->custom) {
        mmm_say(s,"Default: all accessible boards in article order.\r\n","既定: 閲覧可能な全ボードの記事番号順。\r\n");
        return;
    }
    for(unsigned i=0;i<list->count;i++) {
        char line[116];
        snprintf(line,sizeof(line),"#%u  %s\r\n",list->rows[i].board,list->rows[i].title);
        session_impl_queue_text(s,line);
    }
    if(!list->count)mmm_say(s,"No accessible boards in your list.\r\n","リストに閲覧可能なボードがありません。\r\n");
}

void big_model_window(Session *s,uint64_t since,uint64_t until,const MmmScanList *list) {
    BigModelUi *ui=big(s);
    MmmUi *m=&ui->shared;
    ui->since=ui->override_date?ui->override_since:s->core.previous_login?s->core.previous_login:since;
    ui->until=until;
    m->scan_at=0;m->scan_count=list?list->count:0;m->scan_custom=list && list->custom;
    for(unsigned i=0;i<m->scan_count;i++)m->scan_boards[i]=list->rows[i].board;
    if(m->scan_custom && !m->scan_count) {
        ArticlePage empty={0};
        big_model_articles(s,&empty,0);
    } else list_page(s,0);
}

static void news(Session *s,ArticleScope scope,int unread,int use_list) {
    BigModelUi *ui=big(s);
    OperationRequest *q=mmm_request(s,BOARD_NOTE_VIEW);
    if(!q)return;
    q->action='c';q->scope=use_list;
    if(mmm_submit(s,q,JOB_BIG_MODEL_WINDOW)) {
        ui->news_return=ui->shared.screen==MAIN_SCREEN?MAIN_SCREEN:BOARD_SCREEN;
        ui->news_suspended=0;ui->news_board=s->core.board;ui->scope=scope;ui->unread=unread;ui->list=BIG_MODEL_NEWS;
    }
}

void big_model_clear_page(Session *s) {
    BigModelUi *ui=big(s);
    if(ui->page_body) {
        OPENSSL_cleanse(ui->page_body,strlen(ui->page_body));
        free(ui->page_body);
    }
    ui->page_body=NULL;ui->page_offset=0;ui->page_id=ui->page_board=0;
}

static void body_page(Session *s) {
    BigModelUi *ui=big(s);
    char output[8192];
    int more=terminal_pager_render(ui->page_body,&ui->page_offset,s->connection.columns,
                                  s->connection.rows,output,sizeof(output));
    if(more>=0)session_impl_queue_text(s,output);
    if(more>0)return;
    uint32_t id=ui->page_id,board=ui->page_board;
    big_model_clear_page(s);
    OperationRequest *q=more==0?mmm_request(s,'s'):NULL;
    if(q) { q->board=board;q->number=id;mmm_submit(s,q,JOB_SEEN); }
}

int big_model_article_body(Session *s,const OperationContent *article,const char *body) {
    BigModelUi *ui=big(s);
    if(!ui->shared.pager)return 0;
    big_model_clear_page(s);
    size_t length=strlen(body);
    ui->page_body=malloc(length+1);
    if(!ui->page_body) {
        mmm_say(s,"Article page unavailable.\r\n","本文のページ表示を利用できません。\r\n");
        return 1;
    }
    memcpy(ui->page_body,body,length+1);
    ui->page_id=article->id;ui->page_board=article->board;
    body_page(s);
    return 1;
}

int big_model_keys(const Session *s) { return big_view(s)->page_body!=NULL; }

void big_model_key(Session *s,unsigned char ch) {
    if(ch==' ' || ch=='\r')body_page(s);
    else if(ch=='Q' || ch=='q' || ch==3)big_model_clear_page(s);
    mmm_prompt(s);
}

void big_model_destinations(Session *s) {
    BigModelUi *ui=big(s);
    ChatPresence peers;
    ui->recipient_count=0;
    unsigned visible=0;
    if(chat_presence(s->core.id,s->core.user,0,&peers)) {
        for(unsigned i=0;i<peers.count;i++) {
            const ChatPresenceRow *peer=&peers.rows[i];
            if(peer->connection==s->core.id || !*peer->login)continue;
            if(peer->accepts_telegram)ui->recipients[ui->recipient_count++]=*peer;
            peers.rows[visible++]=*peer;
        }
    }
    if(ui->recipient_count)ui->input=BIG_MODEL_DESTINATION;
    if(session_display_emit_peers(s,peers.rows,visible,1))return;
    mmm_say(s,"BIG-Model | Telegram recipients\r\n","BIG-Model | 電報の送り先\r\n");
    mmm_say(s,"TASK  LOGIN / NAME\r\n","TASK  会員ID / 名前\r\n");
    unsigned number=0;
    for(unsigned i=0;i<visible;i++) {
        const ChatPresenceRow *peer=&peers.rows[i];
        char row[164];
        if(peer->accepts_telegram)snprintf(row,sizeof(row),"[%u] %s  %s\r\n",++number,peer->login,peer->name);
        else snprintf(row,sizeof(row),"[-] %s  %s\r\n",peer->login,peer->name);
        session_menu_wrap(s,row);
    }
    if(!ui->recipient_count)mmm_say(s,"No eligible telegram recipients.\r\n","選択できる電報の送信先がありません。\r\n");
}

static void password_line(Session *s,char *line) {
    BigModelUi *ui=big(s);
    int mode=ui->input==BIG_MODEL_OLD_PASSWORD?'o':
             ui->input==BIG_MODEL_NEW_PASSWORD?'p':'c';
    size_t length=strlen(line);
    PasswordAction action=password_flow_action(mode,1,!strcmp(line,"/CANCEL"),length,
                                                !strcmp(line,ui->old_password),!strcmp(line,ui->new_password));
    if(action==PASSWORD_STORE_OLD) {
        memcpy(ui->old_password,line,length+1);ui->input=BIG_MODEL_NEW_PASSWORD;
    } else if(action==PASSWORD_STORE_NEW) {
        memcpy(ui->new_password,line,length+1);ui->input=BIG_MODEL_CONFIRM_PASSWORD;
    } else {
        if(action==PASSWORD_CHANGE) {
            OperationRequest *q=mmm_request(s,'k');
            if(q) {
                strcpy(q->password,ui->old_password);strcpy(q->new_password,ui->new_password);
                mmm_submit(s,q,JOB_BIG_MODEL_PASSWORD);
            }
        } else if(action!=PASSWORD_CANCEL)
            mmm_say(s,"Password not changed.\r\n","パスワードを変更できませんでした。\r\n");
        ui->input=BIG_MODEL_READY;
        OPENSSL_cleanse(ui->old_password,sizeof(ui->old_password));
        OPENSSL_cleanse(ui->new_password,sizeof(ui->new_password));
    }
    OPENSSL_cleanse(line,length);
}

static int input_line(Session *s,char *line) {
    BigModelUi *ui=big(s);
    if(ui->input==BIG_MODEL_READY)return 0;
    if(big_model_secret(s)) { password_line(s,line);return 1; }
    if(!strcmp(line,"/CANCEL") || (ui->input==BIG_MODEL_DESTINATION && !strcmp(line,"0"))) {
        ui->input=BIG_MODEL_READY;ui->recipient_count=0;
        memset(&ui->destination,0,sizeof(ui->destination));
        return 1;
    }
    uint32_t number;
    switch(ui->input) {
    case BIG_MODEL_DESTINATION:
        if(mmm_number(line,&number) && number<=ui->recipient_count) {
            ui->destination=ui->recipients[number-1];
            ui->input=BIG_MODEL_TELEGRAM;
        } else mmm_bad_service_command(s);
        break;
    case BIG_MODEL_TELEGRAM:
        if(big_model_telegram_valid(line)) {
            OperationRequest *q=mmm_request(s,'&');
            if(q) {
                q->action='D';q->chat_target=ui->destination.connection;q->chat_generation=ui->destination.generation;
                strcpy(q->body,line);mmm_submit(s,q,JOB_CHAT);
            }
            ui->input=BIG_MODEL_READY;ui->recipient_count=0;
            memset(&ui->destination,0,sizeof(ui->destination));
        } else mmm_say(s,"Enter 1–21 UTF-8 characters, or /CANCEL.\r\n","1〜21文字のUTF-8本文、または /CANCEL を入力してください。\r\n");
        break;
    case BIG_MODEL_TERM_DATE:
        if(!strcasecmp(line,"reset")) { ui->override_date=0;ui->input=BIG_MODEL_READY; }
        else if(big_model_date(line,&ui->override_since)) { ui->override_date=1;ui->input=BIG_MODEL_READY; }
        else mmm_bad_service_command(s);
        break;
    default: break;
    }
    return 1;
}

static void move_article(Session *s,int previous) {
    const BigModelUi *ui=big_view(s);
    uint32_t id=ui->shared.article;
    if(previous && id<=1) {
        mmm_say(s,"No earlier visible article.\r\n","これより前に表示できる記事はありません。\r\n");
        return;
    }
    mmm_ui_browse(s,BROWSE_FLAT_BODY,0,previous?id-1:id+1,previous,0);
}

static void board_line(Session *s,const char *line,int key,char *arg) {
    BigModelUi *ui=big(s);
    MmmUi *m=&ui->shared;
    uint32_t id;
    if(!strcmp(line,"0")) {
        if(m->screen==OPEN_SCREEN)m->screen=ui->article_return;
        else if(m->screen==BOARD_SCREEN)mmm_ui_boards(s,0);
        else m->screen=BOARD_SCREEN;
    } else if(mmm_number(line,&id) || (key=='R' && mmm_number(arg,&id)))read_article(s,id);
    else if(key=='R' || key=='L') {
        if(m->screen==INDEX_SCREEN && key=='L' && m->next)list_page(s,m->next);
        else if(m->screen==INDEX_SCREEN && key=='L')
            mmm_say(s,"End of list.\r\n","一覧の末尾です。\r\n");
        else { ui->list=BIG_MODEL_BOARD;list_page(s,0); }
    } else if(key=='B')mmm_ui_subboards(s,s->core.board);
    else if(key=='W')mmm_ui_prepare_post(s,0);
    else if(m->screen==OPEN_SCREEN && key=='A')mmm_ui_prepare_post(s,m->article);
    else if(m->screen==OPEN_SCREEN && key=='G' && m->note_parent)read_article(s,m->note_parent);
    else if(m->screen==OPEN_SCREEN && (key=='N' || key=='P' || !*line))move_article(s,key=='P');
    else if(key=='N' || key=='X')news(s,key=='X'?ARTICLE_SUBTREE:ARTICLE_HERE,1,0);
    else if(key=='S' && *arg && mmm_ui_text_valid(arg,80)) {
        ui->list=BIG_MODEL_FIND;strcpy(ui->query,arg);list_page(s,0);
    } else if(big_model_date(line,&ui->since)) {
        m->scan_custom=0;ui->news_suspended=0;ui->news_return=BOARD_SCREEN;ui->news_board=s->core.board;
        ui->list=BIG_MODEL_NEWS;ui->scope=ARTICLE_HERE;ui->until=0;ui->unread=0;list_page(s,0);
    } else mmm_bad_service_command(s);
}

static void sig_line(Session *s,const char *line,int key) {
    MmmUi *m=mmm_state(s);
    uint32_t index;
    if(!strcmp(line,"0")) {
        if(m->depth) { m->parent=m->ancestors[--m->depth];mmm_ui_boards(s,0); }
        else main_menu(s);
    } else if(key=='L' && m->next)mmm_ui_boards(s,m->next);
    else if(mmm_number(line,&index) && index<=m->row_count) {
        char id[16];snprintf(id,sizeof(id),"#%u",m->rows[index-1]);
        mmm_ui_enter_board(s,id,OPEN_BOARD_MENU);
    } else mmm_bad_service_command(s);
}

static int save_scanlist(Session *s,char *arg) {
    OperationRequest *q=mmm_request(s,BOARD_NOTE_VIEW);
    if(!q)return 1;
    q->action='w';
    int valid=!strcasecmp(arg,"reset") || (*arg && mmm_scanlist_parse(arg,&q->mmm_scanlist));
    if(valid)mmm_submit(s,q,JOB_BIG_MODEL_LIST_SAVE);
    else free(q);
    return valid;
}

static int service(Session *s,char *line,int key,char *arg) {
    MmmUi *m=mmm_state(s);
    if(m->screen==MAIL_SCREEN) {
        if(key=='R')return mmm_ui_mail_command(s,*arg?"read":"inbox",arg);
        if(key=='W')return mmm_ui_mail_command(s,"send",arg);
        if(key=='N')return mmm_ui_mail_command(s,"unread",arg);
        if(key=='A')return mmm_ui_mail_command(s,"reply",arg);
        if(key=='K')return mmm_ui_mail_command(s,"delete",arg);
        if(key=='L')return mmm_ui_mail_command(s,"more",arg);
    } else if(m->screen==FILER_SCREEN) {
        if(key=='L')return mmm_ui_filer_command(s,"list",arg);
        if(key=='S')return mmm_ui_filer_command(s,"find",arg);
        if(key=='I')return mmm_ui_filer_command(s,"info",arg);
        if(key=='D')return mmm_ui_filer_command(s,"get",arg);
        if(key=='U')return mmm_ui_filer_command(s,"put",arg);
        if(key=='R')return mmm_ui_filer_command(s,"resume",arg);
    } else if(m->screen==TERM_SCREEN) {
        if(!strcmp(line,"1")) {
            mmm_simple_operation(s,'}','v',big(s)->quiet?MEMBER_MENU_STANDARD:MEMBER_MENU_EXPERT,JOB_BIG_MODEL_MENU);
            return 1;
        }
        if(!strcmp(line,"2")) { big(s)->input=BIG_MODEL_OLD_PASSWORD;return 1; }
        if(!strcmp(line,"3")) { mmm_profile(s,"");return 1; }
        if(!strcmp(line,"4")) {
            m->profile_scope=m->profile_group=0;m->profile_filter[0]=0;
            mmm_ui_profile_search(s,0);return 1;
        }
        if(!strcmp(line,"5")) { big(s)->input=BIG_MODEL_TERM_DATE;return 1; }
        if(key=='6' && *arg)return save_scanlist(s,arg);
        if(!strcmp(line,"7")) { mmm_simple_operation(s,BOARD_NOTE_VIEW,'d',0,JOB_BIG_MODEL_LIST);return 1; }
        if(!strcmp(line,"8")) { MmmScanList defaults={0};big_model_scanlist(s,&defaults);return 1; }
        if(!strncasecmp(line,"9 ",2)) {
            const char *mode=line+2;
            if(strcasecmp(mode,"ON") && strcasecmp(mode,"OFF"))return 0;
            mmm_chat_request(s,'P',0,!strcasecmp(mode,"ON")?"/TALK ON":"/TALK OFF");
            return 1;
        }
        if(!strncmp(line,"10 ",3))return mmm_ui_transfer_protocol(s,line+3);
    }
    char *end=line+strcspn(line," \t");
    int split=*end!=0;
    if(split)*end=0;
    for(char *p=line;*p;p++)*p=(char)tolower((unsigned char)*p);
    char *value=split?end+1:end;
    value+=strspn(value," \t");
    int ok=0;
    if((m->screen==MAIL_SCREEN || m->screen==FILER_SCREEN) && !strcmp(line,"protocol"))
        return mmm_ui_transfer_protocol(s,value);
    if(m->screen==MAIL_SCREEN)ok=mmm_ui_mail_command(s,line,value);
    if(m->screen==FILER_SCREEN)ok=mmm_ui_filer_command(s,line,value);
    if(m->screen==TERM_SCREEN)ok=mmm_ui_term_command(s,line,value);
    if(m->screen==MANAGE_SCREEN)ok=mmm_ui_manage_command(s,line,value);
    return ok;
}

static void friends(Session *s) {
    mmm_simple_operation(s,'&','O',0,JOB_BIG_MODEL_DESTINATIONS);
}

void big_model_line(Session *s,char *line) {
    BigModelUi *ui=big(s);
    MmmUi *m=&ui->shared;
    if(input_line(s,line))return;
    if(m->screen!=CHAT_SCREEN)line+=strspn(line," \t");
    if((m->screen==MAIN_SCREEN || !s->core.user) && !strncasecmp(line,"ui",2) &&
       (!line[2] || line[2]==' ' || line[2]=='\t')) {
        mmm_ui_choose_profile(s,line+2+strspn(line+2," \t"));
        return;
    }
    if(!s->core.user) {
        if(!*line || !strcmp(line,"?"))big_model_menu(s,1);
        else if(!strncasecmp(line,"register ",9))mmm_ui_auth_start(s,line+9,AUTH_REGISTER);
        else if(!strncasecmp(line,"login ",6))mmm_ui_auth_start(s,line+6,AUTH_LOGIN);
        else mmm_ui_auth_start(s,line,AUTH_LOGIN);
        return;
    }
    if(!strcmp(line,"?")) { big_model_help(s,"");return; }
    if((m->screen==BOARD_SCREEN || m->screen==INDEX_SCREEN || m->screen==OPEN_SCREEN ||
        m->screen==NEW_SCREEN || m->screen==CHAT_SCREEN) && !strcmp(line,"!")) { friends(s);return; }
    if(m->screen==CHAT_SCREEN) {
        if(!strcmp(line,"/leave")) { chat_leave(s->core.id);m->chatting=0;main_menu(s); }
        else if(!strcmp(line,"/who"))mmm_chat_request(s,'O',0,"");
        else if(chat_text_valid(line))mmm_chat_request(s,'S',0,line);
        else mmm_bad_service_command(s);
        return;
    }
    if(m->screen==TALK_SCREEN && strcmp(line,"0")) { mmm_conference_line(s,line);return; }
    if(m->screen==NEW_SCREEN && !strcasecmp(line,"q")) {
        ui->news_suspended=1;main_menu(s);return;
    }
    if((m->screen==GAMES_SCREEN || m->screen==MANAGE_SCREEN || m->screen==TALK_SCREEN) && !strcmp(line,"0")) {
        m->screen=BIG_MODEL_EXT_SCREEN;big_model_menu(s,1);return;
    }
    if(m->screen==NEW_SCREEN && !strcmp(line,"0") && ui->news_return==BOARD_SCREEN) {
        char name[16];snprintf(name,sizeof(name),"#%u",ui->news_board);
        mmm_ui_enter_board(s,name,OPEN_BOARD_MENU);return;
    }
    if(!strcmp(line,"/") || (!strcmp(line,"0") && m->screen!=NOTES_SCREEN &&
       m->screen!=BOARD_SCREEN && m->screen!=INDEX_SCREEN && m->screen!=OPEN_SCREEN)) {
        main_menu(s);return;
    }
    BigModelCommand command=big_model_command(line);
    char *arg=command.argument;
    int key=command.key;
    uint32_t id;
    if(m->screen==MAIN_SCREEN) {
        switch(key) {
        case 'B': mmm_ui_boards(s,0);return;
        case 'C': mmm_chat_request(s,'J',0,"");return;
        case 'E': mmm_off(s,1);return;
        case 'H': big_model_help(s,"");return;
        case 'M': m->screen=MAIL_SCREEN;big_model_menu(s,1);return;
        case 'N': case 'O': case 'X':
            if(key=='N' && ui->news_suspended && !strcasecmp(arg,"resume")) {
                ui->news_suspended=0;ui->list=BIG_MODEL_NEWS;list_page(s,ui->news_cursor);
            } else if(!*arg)news(s,ARTICLE_ALL,key!='O',key!='X');
            else mmm_bad_service_command(s);
            return;
        case 'P': m->screen=FILER_SCREEN;mmm_file_enter(s,"");return;
        case 'T': friends(s);return;
        case 'U': mmm_ui_open_setup(s);return;
        case 'W': mmm_chat_request(s,'O',0,"");return;
        case '+': m->screen=BIG_MODEL_EXT_SCREEN;big_model_menu(s,1);return;
        case 'A': case 'D': case 'L': case 'Q': case 'Z':
            mmm_say(s,"This original service is unavailable.\r\n","この旧機能は利用できません。\r\n");return;
        default: break;
        }
    } else if(m->screen==NOTES_SCREEN) { sig_line(s,line,key);return; }
    else if(m->screen==BOARD_SCREEN || m->screen==INDEX_SCREEN || m->screen==OPEN_SCREEN) {
        board_line(s,line,key,arg);return;
    } else if(m->screen==NEW_SCREEN) {
        if(mmm_number(line,&id) || (key=='R' && mmm_number(arg,&id))) {
            for(unsigned i=0;i<m->row_count;i++)if(m->rows[i]==id) { read_article(s,id);return; }
        } else if(!*line && m->stream_at<m->row_count) { read_article(s,m->rows[m->stream_at++]);return; }
        else if(key=='L' || !*line) {
            if(m->next) { list_page(s,m->next);return; }
            if(m->scan_custom && m->scan_at+1<m->scan_count) { m->scan_at++;list_page(s,0);return; }
        }
    } else if(m->screen==GAMES_SCREEN) {
        if(mmm_number(line,&id) || !*line) { mmm_games(s,*line?id:0);return; }
    } else if(m->screen==BIG_MODEL_EXT_SCREEN) {
        if(!strcasecmp(line,"games")) { mmm_games(s,0);return; }
        if(!strcasecmp(line,"talk")) { mmm_conference_enter(s,"");return; }
        if(!strcasecmp(line,"manage")) { m->screen=MANAGE_SCREEN;mmm_manage_menu(s);return; }
        if(!strncasecmp(line,"draft",5) && (!line[5] || line[5]==' ')) {
            mmm_ui_note_draft_command(s,line+5+strspn(line+5," "));return;
        }
    } else if(service(s,line,key,arg))return;
    mmm_bad_service_command(s);
}
